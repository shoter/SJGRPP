"""
Copy and paste of railways on a dedicated server with two clients, with the server's default limits for the commands
of a client (network.commands_per_frame = 2, network.max_commands_in_queue = 16: a client with more commands waiting is
dropped with "too many commands").

Client 1 copies a railway and pastes it several times, up to 60 pieces in one paste: more than the server's queue holds.
The paste sends ordinary build commands one at a time (the next one when the server has executed the one before), so the
scenario checks that never more than one was on its way, that the client is still connected afterwards, that nobody
desynced, and that the server and the other client have exactly the railway the paste built. While a paste runs, client
1 also builds by hand and the other client builds too. A paste is cancelled half-way and finished by a second paste, and
a piece that another company blocks fails without stopping the rest.
"""

import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_paste as rp  # noqa: E402
from transport import GameMap  # noqa: E402

SAMPLE_PIECES = 15


def setting(b, name: str) -> int:
    return int(b.console(f"setting {name}")[0].split("'")[3])


def same_everywhere(ctx, bridges: dict, x: int, y: int, w: int, h: int, expected: dict, what: str) -> None:
    for name, b in bridges.items():
        ctx.check_eq(rp.rail_tiles(b, x, y, w, h), expected, f"{what}: {name} has the railway of the paste, and nothing else")


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=777, company="new", resolution=(1600, 1000))   # room for 16 x 16 tiles
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    everyone = {"the server": server, "client 1": c1, "client 2": c2}

    per_frame, max_queue = setting(server, "commands_per_frame"), setting(server, "max_commands_in_queue")
    ctx.check_eq((per_frame, max_queue), (2, 16), "the server has the default limits for the commands of a client")
    ids = {name: rp.game_id(b) for name, b in everyone.items()}
    ctx.check(len(set(ids.values())) == 1 and ids["the server"] != 0, f"the server and its clients have the same id of the game, for the presets of this game ({ids})")

    gmap = GameMap.fetch(c1)
    (ax, ay), (bx, by) = rp.flat_areas(gmap, 16, 16, 2)
    (dx, dy), (mx, my), (ox, oy) = rp.flat_areas(gmap, 8, 8, 3, avoid=[(ax, ay, 16, 16), (bx, by, 16, 16)])
    w, h = rp.SAMPLE_SIZE

    # ---- a first paste ----
    rp.build_sample(c1, gmap, ax, ay)
    rp.open_toolbar(c1)
    clip = rp.copy_area(c1, gmap, ax, ay, w, h)
    ctx.check_eq(len(clip["pieces"]), SAMPLE_PIECES, "client 1 copies its railway")
    rp.point_paste(c1, gmap, clip, ax + 8, ay)
    ctx.check_eq((rp.state(c1)["fits"], rp.state(c1)["blocked"]), (SAMPLE_PIECES, 0), "the preview says every piece fits")
    st = rp.paste_at(c1, gmap, clip, ax + 8, ay)
    ctx.check_eq((st["built"], st["already"], st["failed"], st["cancelled"]), (SAMPLE_PIECES, 0, 0, 0), "the paste builds every piece on the server")
    ctx.check_eq(st["sent"], SAMPLE_PIECES, "with one command for each piece")
    ctx.check_eq(st["max_in_flight"], 1, "and never more than one command on its way to the server")
    c2.wait_ticks(5, timeout_ms=10000)
    same_everywhere(ctx, everyone, ax + 8, ay, w, h, rp.expected_tiles(clip), "first paste")

    # ---- larger pastes: 30 pieces, then 60, which is far more than the server's queue of 16 ----
    row = rp.copy_area(c1, gmap, ax, ay, 16, h)
    ctx.check_eq(len(row["pieces"]), 2 * SAMPLE_PIECES, "both railways are copied as one")
    st = rp.paste_at(c1, gmap, row, ax, ay + 8)
    ctx.check_eq((st["built"], st["failed"], st["max_in_flight"]), (2 * SAMPLE_PIECES, 0, 1), "a paste of 30 pieces: all built, one command at a time")

    block = rp.copy_area(c1, gmap, ax, ay, 16, 16)
    pieces = len(block["pieces"])
    ctx.check_eq(pieces, 4 * SAMPLE_PIECES, "the four railways are copied as one")
    ctx.check(pieces > 3 * max_queue, f"which is more than three times the server's queue ({pieces} pieces, queue of {max_queue})")

    # Start the large paste and, while it runs, build by hand as client 1 and as client 2.
    sent_before = rp.state(c1)["sent"]
    pt = rp.point_paste(c1, gmap, block, bx, by)
    ctx.check_eq(rp.state(c1)["fits"], pieces, "the preview says the 60 pieces fit")
    ctx.screenshot(c1, "client1_preview")
    started = time.monotonic()
    frame_start = server.info()["frame_counter"] if "frame_counter" in server.info() else None
    c1.click(*pt)
    c1.wait_until(lambda b: rp.state(b)["running"] and rp.state(b)["built"] >= 3, timeout=30, interval=0.02, what="the paste to start")
    ctx.screenshot(c1, "client1_progress")
    running = rp.state(c1)
    ctx.check(running["running"] == 1 and 0 < running["built"] < pieces, f"the paste takes its time: {running['built']} of {pieces} pieces after the first moments")
    ctx.check("Building:" in rp.window_lines(c1)[3], f"the paste window shows the progress ({rp.window_lines(c1)[3]})")

    by_hand = [c1.docmd("BuildSingleRail", gmap.tile(mx + i, my), 0, 0, 0) for i in range(4)]
    ctx.check(all(r["success"] for r in by_hand), "while the paste runs, client 1 builds four pieces of track by hand")
    ctx.check(rp.state(c1)["running"] == 1 or rp.state(c1)["built"] == pieces, "and the paste goes on")
    others = [c2.docmd("BuildSingleRail", gmap.tile(ox + i, oy), 0, 0, 0) for i in range(4)]
    ctx.check(all(r["success"] for r in others), "client 2 builds four pieces of track of its own meanwhile")

    st = rp.wait_paste(c1)
    seconds = time.monotonic() - started
    ctx.check_eq((st["total"], st["built"], st["already"], st["failed"], st["cancelled"]), (pieces, pieces, 0, 0, 0), "the paste of 60 pieces builds every piece")
    ctx.check_eq(st["sent"] - sent_before, pieces, "with one command for each piece")
    ctx.check_eq(st["max_in_flight"], 1, "and never more than one command on its way, so far below the limit that gets a client dropped")
    ctx.note(f"60 pieces took {seconds:.1f} s: {pieces / seconds:.1f} commands per second (server limits: {per_frame} per frame, {max_queue} waiting)"
             + (f", {server.info()['frame_counter'] - frame_start} frames" if frame_start is not None else ""))
    ctx.check("Built: 60, already there: 0, failed: 0" in rp.window_lines(c1)[3], f"the paste window ends with the summary ({rp.window_lines(c1)[3]})")
    ctx.screenshot(c1, "client1_done")
    c2.wait_ticks(5, timeout_ms=10000)
    same_everywhere(ctx, everyone, bx, by, 16, 16, rp.expected_tiles(block), "paste of 60 pieces")
    same_everywhere(ctx, everyone, mx, my, 4, 1, {(i, 0): (1, 0, 1) for i in range(4)}, "built by hand during the paste")

    # A copy of the result, made by client 1, is the clipboard: signals, depots and bridges included.
    again = rp.copy_area(c1, gmap, bx, by, 16, 16)
    ctx.check_eq(again, block, "a copy of the pasted 60 pieces is the clipboard they were pasted from")

    # ---- cancel ----
    target = rp.copy_area(c1, gmap, ax, ay, w, h)
    rp.start_paste(c1)
    rp.transform(c1, "mirror_x")
    mirrored = rp.transform_clip(target, "mirror_x")
    ctx.check_eq(rp.clipboard(c1), mirrored, "the first railway is copied again and mirrored")
    pt = rp.point_paste(c1, gmap, mirrored, dx, dy)
    c1.click(*pt)
    c1.wait_until(lambda b: rp.state(b)["built"] >= 2 or not rp.state(b)["running"], timeout=30, interval=0.01, what="the paste to start")
    c1.click_widget(rp.PASTE, 0, rp.rpt("WID_RPT_CANCEL"))
    st = rp.wait_paste(c1)
    ctx.check(st["cancelled"] > 0 and st["built"] >= 2, f"'Cancel' stops a running paste: the rest is not built ({st})")
    ctx.check_eq(st["built"] + st["already"] + st["failed"] + st["cancelled"], SAMPLE_PIECES, "every piece is accounted for")
    ctx.check("cancelled:" in rp.window_lines(c1)[3], f"the summary counts the cancelled pieces ({rp.window_lines(c1)[3]})")
    c1.wait_ticks(5, timeout_ms=10000)
    partly = rp.rail_tiles(server, dx, dy, w, h)
    ctx.check(0 < len(partly) < len(rp.expected_tiles(mirrored)), f"the server has a part of the railway ({len(partly)} of {len(rp.expected_tiles(mirrored))} tiles)")
    built_first = st["built"]

    # Another company blocks a piece; then the same paste again finishes what was cancelled.
    depot = next(dict(p) for p in mirrored["pieces"] if dict(p)["kind"] == "depot")
    blocker = gmap.tile(dx + depot["x"], dy + depot["y"])
    if (depot["x"], depot["y"]) not in partly:
        ctx.check(c2.docmd("BuildSingleRail", blocker, 0, 0, 0)["success"], "client 2 builds track where the depot of the paste would go")
        c1.wait_ticks(40, timeout_ms=20000)
        rp.point_paste(c1, gmap, mirrored, dx, dy)
        ctx.check_eq(rp.state(c1)["blocked"], 1, "the preview of client 1 says the depot does not fit")
        ctx.check_eq(rp.preview(c1)[blocker]["square"], 2, "and marks its tile as blocked")
        ctx.screenshot(c1, "client1_blocked_by_other_company")
        st = rp.paste_at(c1, gmap, mirrored, dx, dy)
        ctx.check_eq((st["failed"], st["cancelled"]), (1, 0), "the paste goes on past the piece that fails")
        ctx.check(st["built"] + st["already"] == SAMPLE_PIECES - 1 and st["already"] >= built_first - 3, f"and builds what the cancelled paste left ({st})")
        expected = {at: v for at, v in rp.expected_tiles(mirrored).items() if at != (depot["x"], depot["y"])}
        expected[(depot["x"], depot["y"])] = (1, 0, 1)
        c2.wait_ticks(5, timeout_ms=10000)
        same_everywhere(ctx, everyone, dx, dy, w, h, expected, "cancelled, then finished around the track of client 2")
    else:
        st = rp.paste_at(c1, gmap, mirrored, dx, dy)
        ctx.check_eq((st["failed"], st["cancelled"]), (0, 0), "the same paste again finishes what was cancelled")
        c2.wait_ticks(5, timeout_ms=10000)
        same_everywhere(ctx, everyone, dx, dy, w, h, rp.expected_tiles(mirrored), "cancelled, then finished")
    ctx.check_eq(rp.state(c1)["max_in_flight"], 1, "in all pastes together, never more than one command was on its way")

    # ---- still connected, in sync ----
    server.wait_ticks(150, timeout_ms=30000)
    clients_out = "\n".join(server.console("clients"))
    ctx.check("client1" in clients_out and "client2" in clients_out, "both clients are still connected to the server")
    ctx.check(c1.info()["networking"] and c2.info()["networking"], "and say so themselves")
    companies = server.objs("company")
    c1.wait_ticks(1, timeout_ms=10000)
    c2.wait_ticks(1, timeout_ms=10000)
    problems = cluster.health()
    ctx.check(not problems, "no desync, kick or disconnect messages: " + "; ".join(problems[:5]))
    ctx.check_eq(len(companies), 2, "both companies exist")
    whole = {name: rp.rail_tiles(b, 0, 0, gmap.sx, gmap.sy) for name, b in everyone.items()}
    ctx.check(whole["client 1"] == whole["the server"] == whole["client 2"], f"the railway of the whole map is the same on the server and both clients ({len(whole['the server'])} tiles)")
