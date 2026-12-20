"""
Copy and paste of railways in multiplayer, on a server with the default command limits (2 commands per frame, at most
16 queued per client before the kick).

A client builds the test layout, copies it with Shift+C and stamps it three times in a row with Ctrl+click and a last
click, then a turned copy: the pastes go out paced (at most 4 commands in flight), the client is not kicked, nothing
fails, a copy of each paste is the same as the original, and the map is the same on the server and both clients.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from rail_copy_paste import (LAYOUT_H, LAYOUT_PIECES, LAYOUT_W, build_layout, click_tile, copy_area, find_flat_places,  # noqa: E402
                             look_at, start_paste, wait_paste, watch, watch_int)

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 2, "max_no_competitors": 0, "vehicle_breakdowns": 0,
                   "infinite_money": "true", "quantity_sea_lakes": 0},
}


def rail_tiles(b) -> list[tuple]:
    t = b.tiles()
    return [(i, t["type"][i], t["owner"][i], t["sub"][i], t["bits"][i]) for i in range(t["w"] * t["h"]) if t["type"][i] in (1, 9)]


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config=CONFIG)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    for b in (c1, c2):
        b.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
    mx = server.info()["map"]["x"]
    cps = server.console("setting commands_per_frame")
    queue = server.console("setting max_commands_in_queue")
    ctx.note(f"server limits: {cps} / {queue}")

    size = max(LAYOUT_W, LAYOUT_H) + 1
    places = find_flat_places(c1, size, size, 5)
    ctx.check(len(places) == 5, f"the map has 5 flat places ({places})")
    src, *stamps, turned = places

    build_layout(ctx, c1, *src, mx)
    c1.wait_ticks(10, timeout_ms=30000)

    c1.key("f7", "shift")  # rail toolbar
    c1.wait_frames(2)
    look_at(c1, src[0] + 3, src[1] + 3, mx)
    copy_area(c1, src[0] - 1, src[1] - 1, src[0] + LAYOUT_W, src[1] + LAYOUT_H)
    ctx.check_eq(watch_int(c1, "pieces"), LAYOUT_PIECES, "the client copied the layout")
    original = watch(c1, "clipboard")

    # Three stamps: Ctrl+click, Ctrl+click, click; all queued at once.
    before = watch_int(c1, "finished")
    start_paste(c1)
    for i, place in enumerate(stamps):
        look_at(c1, place[0] + 3, place[1] + 3, mx)
        click_tile(c1, *place, *(("ctrl",) if i < len(stamps) - 1 else ()))
    now = c1.get("rail_clip.jobs", "rail_clip.finished")  # one read: the game does not run in between
    jobs, finished = int(now["rail_clip.jobs"]), int(now["rail_clip.finished"])
    ctx.check_eq(jobs + finished - before, 3, "the three stamps are queued (or done)")
    ctx.check(jobs >= 2, f"the later stamps wait for the first one ({jobs} waiting)")
    ctx.screenshot(c1, "mp_paste_running")
    wait_paste(c1, False, before + 2, timeout_steps=600)
    ctx.check_eq(watch_int(c1, "finished"), before + 3, "all three stamps were pasted")
    ctx.check_eq(watch_int(c1, "last_failed"), 0, "nothing failed")
    sent = watch_int(c1, "sent")
    max_in_flight = watch_int(c1, "max_in_flight")
    ctx.note(f"commands sent: {sent}, most in flight: {max_in_flight}")
    ctx.check(0 < max_in_flight <= 4, f"at most 4 commands were in flight ({max_in_flight})")
    ctx.check(c1.info()["local_company"] != 255 and c1.info()["game_mode"] == "normal", "the client is still in the game")

    # A turned paste.
    before = watch_int(c1, "finished")
    look_at(c1, turned[0] + 3, turned[1] + 3, mx)
    start_paste(c1, "period")
    t = watch(c1, "transformed")
    click_tile(c1, *turned)
    wait_paste(c1, False, before)
    ctx.check_eq(watch_int(c1, "last_failed"), 0, "the turned paste builds all pieces")

    c1.wait_ticks(20, timeout_ms=30000)
    for i, place in enumerate(stamps):
        look_at(c1, place[0] + 3, place[1] + 3, mx)
        copy_area(c1, place[0] - 1, place[1] - 1, place[0] + LAYOUT_W, place[1] + LAYOUT_H)
        ctx.check_eq(watch(c1, "clipboard"), original, f"stamp {i + 1} is the same as the original")
    look_at(c1, turned[0] + 3, turned[1] + 3, mx)
    copy_area(c1, turned[0] - 1, turned[1] - 1, turned[0] + LAYOUT_H, turned[1] + LAYOUT_W)
    ctx.check_eq(watch(c1, "clipboard"), t, "the turned paste is the turned clipboard")
    ctx.screenshot(c1, "mp_pasted")

    server.wait_ticks(20, timeout_ms=30000)
    for b in (c1, c2):
        b.wait_ticks(5, timeout_ms=30000)
    on_server = rail_tiles(server)
    ctx.check(len(on_server) >= 5 * 15, f"the server has the railways ({len(on_server)} tiles)")
    ctx.check(rail_tiles(c1) == on_server, "client 1 has the same railways as the server")
    ctx.check(rail_tiles(c2) == on_server, "client 2 has the same railways as the server")
    problems = cluster.health()
    ctx.check(not problems, f"no desync, kick or crash ({problems})")
