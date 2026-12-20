"""
Copy and paste of railways in multiplayer: a dedicated server with stricter command limits than the defaults
(network.commands_per_frame 1, network.max_commands_in_queue 4) and two clients. Client 1 builds the layout of
rail_copy_paste.py, copies it with YOINK and pastes it with PLOP! The paste is a queue of the normal build commands sent
at most one every three ticks with at most four on their way at once; it must finish with every piece built, without the
client being dropped for flooding the server and without a desync. The server and client 2 must see the pasted area
exactly like the source, and all three must agree on the unique id of the game that tags the presets of 'this game'.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rail_copy_paste import (AREA_H, AREA_W, CONFIG, area_tiles, build_layout, copy_area, find_free_area,  # noqa: E402
                             paste_at, prepare_land, scroll_to, state)

SERVER_CONFIG = {**CONFIG, "network": {"commands_per_frame": 1, "max_commands_in_queue": 4}}


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config=SERVER_CONFIG, client_config=CONFIG)
    paste_in_cluster(ctx, cluster, "")


def paste_in_cluster(ctx, cluster, label: str, shot: str = "mp_", with_watch: tuple[bool, bool, bool] = (True, True, True)) -> None:
    """
    Client 1 (always a build with the feature) builds, copies and pastes. label prefixes the checks, shot the
    screenshots; with_watch tells which of server, client 1 and client 2 are builds with the feature (the others
    cannot report the unique id of the game).
    """
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    ctx.check_eq(server.console("setting network.max_commands_in_queue")[0].split("'")[3], "4", f"{label}the server drops clients with 4 commands waiting")

    c1.docmd("MoneyCheat", 0, 50_000_000)
    mx = c1.info()["map"]["x"]
    src = find_free_area(c1, AREA_W, AREA_H, [])
    dst = find_free_area(c1, AREA_W, AREA_H, [src])
    ctx.note(f"source area at {src}, destination at {dst}")
    prepare_land(c1, mx, *src)
    prepare_land(c1, mx, *dst)
    build_layout(c1, mx, *src)
    c1.wait_ticks(5)

    ids = {name: state(b)["game_id"] for (name, b), has in zip((("server", server), ("client1", c1), ("client2", c2)), with_watch) if has}
    ctx.check(len(set(ids.values())) == 1, f"{label}server and clients share the unique id of the game ({ids})")

    c1.call("show", "rail_copy_paste")
    c1.wait_frames(2)
    copy_area(c1, mx, src[0], src[1], AREA_W, AREA_H)
    clip = state(c1)
    ctx.note(f"clipboard: {clip['raw']}")
    ctx.check_eq(clip["items"], 46, f"{label}client 1 copied the layout")

    paste_at(c1, mx, *dst)
    c1.wait_ticks(20)
    ctx.screenshot(c1, f"{shot}derby_running")
    c1.wait_until(lambda b: state(b)["paste"] is not None and state(b)["paste"]["state"] != "running", timeout=180,
                  what="paste to finish")
    result = state(c1)["paste"]
    ctx.note(f"paste: {result}")
    ctx.check_eq(result["state"], "finished", f"{label}the paste finished")
    ctx.check_eq((result["built"], result["failed"]), (46, 0), f"{label}every piece was built")
    ctx.check(result["max_unconfirmed"] <= 4, f"{label}at most four commands were on their way at once ({result['max_unconfirmed']})")
    ctx.check(result["max_per_tick"] <= 1, f"{label}at most one command was sent at a time ({result['max_per_tick']})")
    scroll_to(c1, mx, dst[0] + AREA_W // 2, dst[1] + AREA_H // 2)
    ctx.screenshot(c1, f"{shot}pasted")

    info = c1.info()
    ctx.check(info["networking"] and info["client_id"] != 0, f"{label}client 1 is still connected")
    server_log = "\n".join(line["text"] for line in server.log(0, 100000)["lines"])
    ctx.check("too many commands" not in server_log.lower(), f"{label}the server never complained about too many commands")

    server.wait_ticks(10)
    c2.wait_ticks(10)
    src_server = area_tiles(server, *src)
    for name, b in (("server", server), ("client2", c2)):
        tiles = area_tiles(b, *dst)
        diffs = [i for i in range(len(tiles)) if tiles[i] != src_server[i]]
        ctx.check(not diffs, f"{label}{name} sees the pasted area exactly like the source ({len(diffs)} different tiles)")

    problems = cluster.health()
    ctx.check(not problems, f"{label}no desync or disconnect: " + "; ".join(problems[:5]))
