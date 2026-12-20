"""
Copy and paste of railways in multiplayer: a dedicated server and two clients. A client copies its railway and pastes
it several times in a row, also turned; the paste queue sends normal build commands a few at a time, so the client is
not kicked, also when the server allows fewer commands than by default, and the server and the other client end up
with the same railway (no desync). Stopping a paste, and losing the company while one is being built, end the queue
cleanly. The server and both clients work out the same id for the game, which is what 'this game' presets are kept by,
and a client cannot copy the railway of another company.
"""

import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_blueprint as rb  # noqa: E402

W, H = rb.SAMPLE_SIZE
PIECES = 29
MAX_IN_FLIGHT = 4             # RAIL_PASTE_MAX_IN_FLIGHT
INTERVAL = 0.030              # RAIL_PASTE_INTERVAL_MS


def queue_pastes(b, targets: list[tuple[tuple[int, int], int]]) -> float:
    """Click the paste tool on several places, turning the clipboard by quarter turns before each; returns the start time."""
    rb.start_paste_tool(b)
    start = time.monotonic()
    for (x, y), turns in targets:
        for _ in range(turns):
            b.key("r")
        b.wait_frames(1)
        cb = rb.clipboard(b)
        rb.look_at(b, x + cb["w"] // 2, y + cb["h"] // 2)
        rb.click_tile(b, x, y)
    return start


def watch_paste(b, timeout: float = 180.0) -> tuple[dict, int]:
    """Poll the queue until it is done: the last status and the most commands seen in flight."""
    seen = 0
    deadline = time.monotonic() + timeout
    while True:
        status = rb.paste_status(b)
        seen = max(seen, status["in_flight"])
        if status["state"] != rb.RUNNING:
            return status, seen
        if time.monotonic() > deadline:
            raise RuntimeError(f"paste still running: {status}")
        time.sleep(0.01)


def rails(b, area: tuple[int, int], w: int, h: int) -> tuple:
    t = b.tiles(area[0], area[1], w, h)
    return t["type"], t["owner"], t["sub"], t["bits"]


def same_everywhere(ctx, cluster, areas: list[tuple[int, int]], what: str) -> None:
    """The server and every client have the same tiles in the areas, after the clients caught up."""
    server = cluster.server.bridge
    server.wait_ticks(60, timeout_ms=30000)
    for c in cluster.clients:
        c.bridge.wait_ticks(60, timeout_ms=30000)
    for area in areas:
        expected = rails(server, area, 10, 10)
        for c in cluster.clients:
            ctx.check(rails(c.bridge, area, 10, 10) == expected, f"{what}: {c.name} has the same tiles as the server at {area}")


def connected(ctx, cluster, what: str) -> None:
    clients = "\n".join(cluster.server.bridge.console("clients"))
    ctx.check(all(c.name in clients for c in cluster.clients), f"{what}: the server still lists both clients")
    for c in cluster.clients:
        ctx.check(c.alive() and c.bridge.info()["networking"], f"{what}: {c.name} is still in the game")
    problems = cluster.health()
    ctx.check(not problems, f"{what}: no desync, kick or error in the logs: " + "; ".join(problems[:5]))


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config=rb.CONFIG)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    co1, co2 = c1.info()["local_company"], c2.info()["local_company"]
    server.docmd("MoneyCheatAdmin", 0, 50_000_000, as_company=co1)
    server.docmd("MoneyCheatAdmin", 0, 50_000_000, as_company=co2)

    key = rb.game_key(server)
    ctx.check(key != "0" * 16, f"the game has an id ({key})")
    ctx.check_eq((rb.game_key(c1), rb.game_key(c2)), (key, key), "both clients work out the id of the game of the server")

    areas = rb.flat_areas(c1, 10, 10, 13)
    a_src = areas[0]
    rb.build_sample(c1, *a_src)
    src = rb.capture(c1, *a_src, W, H)
    ctx.check_eq(src["pieces"], PIECES, "client1 built the sample railway")

    # ---- a client cannot copy what is not its own ----
    c2.wait_ticks(30, timeout_ms=20000)
    ctx.check_eq(rb.capture(c2, *a_src, W, H)["pieces"], 0, "nothing of the railway of client1 is there to copy for client2")
    rb.copy_area(c2, *a_src, W, H)
    ctx.check(rb.clipboard(c2)["pieces"] == 0 and rb.close_messages(c2) == 1, f"the copy tool of client2 says so ({rb.message(c2)[1]})")
    c2.key("escape")

    # ---- paste four times in a row, with the limits of the server as they are by default ----
    rb.copy_area(c1, *a_src, W, H)
    ctx.check(rb.clipboard(c1)["text"] == src["text"], "client1 copied its railway")
    targets = [(areas[1], 0), (areas[2], 1), (areas[3], 1), (areas[4], 1)]
    start = queue_pastes(c1, targets)
    ctx.screenshot(c1, "paste_in_progress")
    status, seen = watch_paste(c1)
    elapsed = time.monotonic() - start
    total = PIECES * len(targets)
    ctx.note(f"default limits: {status}, {elapsed:.1f} s, {status['sent'] / elapsed:.1f} commands/s, most in flight seen {seen}")
    ctx.check_eq((status["state"], status["total"], status["built"], status["failed"]), (rb.FINISHED, total, total, 0),
                 "four pastes in a row built every piece")
    ctx.check_eq(status["sent"], total, "one command per piece")
    ctx.check(status["max_in_flight"] <= MAX_IN_FLIGHT and seen <= MAX_IN_FLIGHT,
              f"never more than {MAX_IN_FLIGHT} commands waited for the server ({status['max_in_flight']})")
    ctx.check_eq(status["steps"], status["sent"], "never more than one command per step of the queue")
    ctx.check(elapsed >= status["sent"] * INTERVAL * 0.9, f"so not faster than one command per {INTERVAL * 1000:.0f} ms ({elapsed:.1f} s for {status['sent']})")
    ctx.check_eq(rb.close_messages(c1), 0, "no message: nothing failed")
    ctx.screenshot(c1, "paste_finished")

    turn = 0
    for area, turns in targets:
        turn += turns
        expected, w, h = rb.rotate_items(src["items"], W, H, turn)
        ctx.check(rb.canonical(rb.capture(c1, *area, w, h)["items"]) == rb.canonical(expected), f"the paste at {area} is the railway turned {turn} times")
    same_everywhere(ctx, cluster, areas[:5], "default limits")
    connected(ctx, cluster, "default limits")
    ctx.screenshot(c2, "other_client")

    # ---- a server that allows far fewer commands ----
    server.console("setting network.commands_per_frame 1")
    server.console("setting network.max_commands_in_queue 6")
    targets = [(areas[5], 1), (areas[6], 0), (areas[7], 0)]
    start = queue_pastes(c1, targets)
    status, seen = watch_paste(c1)
    elapsed = time.monotonic() - start
    total = PIECES * len(targets)
    ctx.note(f"strict limits: {status}, {elapsed:.1f} s, most in flight seen {seen}")
    ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, total, 0),
                 "with 1 command per frame and a queue of 6 on the server every piece is built too")
    ctx.check(status["max_in_flight"] <= MAX_IN_FLIGHT, f"never more than {MAX_IN_FLIGHT} commands waited for the server ({status['max_in_flight']})")
    same_everywhere(ctx, cluster, areas[5:8], "strict limits")
    connected(ctx, cluster, "strict limits")
    server.console("setting network.commands_per_frame 2")
    server.console("setting network.max_commands_in_queue 16")

    # ---- stop building ----
    queue_pastes(c1, [(areas[8], 0), (areas[9], 0), (areas[10], 0)])
    c1.click_widget(rb.PASTE, 0, rb.rp("WID_RP_CANCEL"))
    c1.wait_frames(2)
    status = rb.paste_status(c1)
    ctx.check_eq((status["state"], status["in_flight"]), (rb.CANCELLED, 0), "'Stop building' ends the queue")
    ctx.check(status["done"] < status["total"], f"before everything was built ({status['done']} of {status['total']})")
    time.sleep(1.0)
    ctx.check_eq(rb.paste_status(c1)["state"], rb.CANCELLED, "and it stays stopped")
    built = sum(rb.capture(c1, *a, W, H)["pieces"] for a in areas[8:11])
    ctx.check(built < 3 * PIECES, f"the rest was not built ({built} of {3 * PIECES} pieces are there)")
    same_everywhere(ctx, cluster, areas[8:11], "stopped paste")
    connected(ctx, cluster, "stopped paste")

    # ---- the company is gone while a paste is being built ----
    queue_pastes(c1, [(areas[11], 0), (areas[12], 0)])
    c1.console("join 255")                          # become a spectator
    c1.wait_until(lambda b: b.info()["local_company"] != co1, timeout=20, what="client1 to become a spectator")
    time.sleep(0.5)
    status = rb.paste_status(c1)
    ctx.check_eq((status["state"], status["in_flight"]), (rb.ABORTED, 0), "the queue ends when the player has no company any more")
    ctx.check(not c1.find_windows(rb.PASTE), "and the paste window is closed")
    same_everywhere(ctx, cluster, areas[11:13], "spectator")
    connected(ctx, cluster, "spectator")
