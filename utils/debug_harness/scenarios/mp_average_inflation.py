"""
Average inflation in multiplayer. The server loads a game saved the way older builds save it (without the baseline of
the average inflation) and takes the oldest year of its history as baseline. One client joins and gets the baseline
with the map. Then the server sends its map the way older builds do, and a second client joins: it has to find the
baseline by itself. All three must show the same average in the Economy graph, also a month later, without desyncs.
"""

import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from average_inflation import check_average, footer, footer_text, state, strip_colours  # noqa: E402
from mp import Cluster  # noqa: E402
from ottd import Instance  # noqa: E402
from variable_inflation import CONFIG, next_year, open_economy_graph  # noqa: E402


def join(ctx, cluster: Cluster, inst: Instance) -> None:
    cluster.clients.append(inst)
    ctx.instances.append(inst)
    inst.start("-n", f"127.0.0.1:{cluster.server_port}#254", wait=120)
    inst.bridge.wait_until(lambda b: (i := b.info())["networking"] and i["game_mode"] == "normal" and i["client_id"] != 0,
                           timeout=120, what=f"{inst.name} to join")
    cluster.write_state()


def run(ctx):
    # A single player game of three years, saved without the baseline.
    solo = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=CONFIG)
    b = solo.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    for _ in range(3):
        next_year(b)
    reference = state(b)
    b.old_inflation_save(True)
    b.save_game("old_inflation")
    saved = (ctx.out / "old_inflation.sav").resolve()  # The game runs in its own directory.
    written = solo.dir / "save" / "old_inflation.sav"
    # The file is written by a save thread, so it may be completed a little after the console reported the save.
    deadline, size = time.monotonic() + 60, -1
    while not written.is_file() or written.stat().st_size == 0 or written.stat().st_size != size:
        if time.monotonic() >= deadline:
            ctx.check(False, "the single player game is saved")
        size = written.stat().st_size if written.is_file() else -1
        b.step(1)
        time.sleep(0.5)
    shutil.copyfile(written, saved)
    solo.stop()
    ctx.instances.remove(solo)

    cluster = ctx.cluster(clients=1, save=str(saved), company="new", server_config=CONFIG)
    server = cluster.server.bridge
    st = state(server)
    ctx.check(st["history"] == reference["history"], "server: history of the saved game")
    ctx.check_eq((st["base_year"], st["base_prices"], st["base_payment"]), (1990, reference["base_prices"], reference["base_payment"]),
                 "server: the game is younger than the history, so the baseline found is the start of the game")

    # The second client gets a map without the baseline, like from a server of an older build.
    server.old_inflation_save(True)
    join(ctx, cluster, Instance("client2", mode="headless", root=cluster.root))
    clients = [c.bridge for c in cluster.clients]
    everyone = [("server", server), ("client1", clients[0]), ("client2", clients[1])]
    for c in clients:
        c.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
    for i, c in enumerate(clients):
        ctx.check(open_economy_graph(ctx, c), f"client{i + 1} opens Graphs > Economy")

    def compare(what: str) -> None:
        server.console("pause")
        for name, x in everyone:
            x.wait_until(lambda b: b.info()["pause_mode"] != 0, timeout=10, what=f"{name} paused")
        states = [state(x) for _, x in everyone]
        ctx.note(f"{what}: baseline {states[0]['base_year']}, {states[0]['months']} months, cost {states[0]['average_cost']}, income {states[0]['average_income']}")
        for (name, x), s in zip(everyone, states):
            ctx.check(s == states[0], f"{what}: {name} has the inflation state of the server")
        check_average(ctx, server, what, 1990)
        for i, c in enumerate(clients):
            c.wait_frames(2)
            ctx.check_eq(strip_colours(footer(c)), "Average yearly inflation " + footer_text(states[0]), f"{what}: footer of client{i + 1}")
        server.console("unpause")
        for name, x in everyone:
            x.wait_until(lambda b: b.info()["pause_mode"] == 0, timeout=10, what=f"{name} unpaused")

    compare("after joining")
    ctx.screenshot(clients[0], "client1_average")
    ctx.screenshot(clients[1], "client2_average_old_map")

    # A month later the average moved, the same for everyone.
    months = state(server)["months"]
    server.wait_until(lambda b: state(b)["months"] > months, timeout=300, what="next month")
    compare("a month later")

    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
