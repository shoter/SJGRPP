"""
Copy and paste of railways, single player: a railway with track, signals of several kinds, depots and a bridge is
copied with the copy tool of the rail toolbar and pasted with the paste tool, as it is and turned by one, two and three
quarter turns; each copy is compared piece by piece with the original (the turned ones with a turn worked out in this
test). A paste over what is there already builds nothing twice, a paste on land that does not fit counts what failed
in one message and leaves the land as it is, a paste without enough money stops and can be finished later, and a
tunnel is pasted into a hill of the same shape only. Track under a level crossing is copied without the road, a paste
waits while the game is paused, and the hotkeys start the tools.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_blueprint as rb  # noqa: E402

W, H = rb.SAMPLE_SIZE


CLEAR, RAILWAY, ROAD = 0, 1, 2   # TileType
ROAD_Y = 5                       # RoadBits: north west and south east
NO_TOWN = 0xFFFF


def tile_types(b, area: tuple[int, int]) -> list[int]:
    return b.tiles(area[0], area[1], 4, 3)["type"]


def land(b, x: int, y: int, w: int, h: int) -> tuple[list[int], list[int]]:
    t = b.tiles(x, y, w, h)
    return t["height"], t["slope"]


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=rb.CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2)
    b.docmd("MoneyCheat", 0, 50_000_000)

    areas = rb.flat_areas(b, 10, 10, 14)
    a_src, a_same, a_rot1, a_rot2, a_rot3, a_blocked, a_money, a_hill1, a_hill2, a_hill3, a_flat, a_cross1, a_cross2, a_cross3 = areas
    ctx.note(f"areas {areas}")

    # ---- the toolbar ----
    rb.open_toolbar(b)
    ids = {w["index"] for w in b.widgets(rb.TOOLBAR, 0)["widgets"]}
    ctx.check({rb.rat("WID_RAT_COPY"), rb.rat("WID_RAT_PASTE"), rb.rat("WID_RAT_BLUEPRINTS")} <= ids,
              "the rail toolbar has the copy, paste and blueprints buttons")
    b.click_widget(rb.TOOLBAR, 0, rb.rat("WID_RAT_PASTE"))
    b.wait_frames(3)
    ctx.check(not b.find_windows(rb.PASTE), "paste with nothing copied does not start the paste tool")
    ctx.check("nothing to paste" in rb.message(b)[1].lower(), f"it says that nothing was copied yet ({rb.message(b)[1]})")
    rb.close_messages(b)
    ctx.check(len(b.find_windows(rb.LIBRARY)) == 1, "and opens the blueprints to pick one")
    b.close_window(rb.LIBRARY, 0)

    # ---- copy ----
    rb.build_sample(b, *a_src)
    src = rb.capture(b, *a_src, W, H)
    kinds = {i["type"] for i in src["items"]}
    ctx.check_eq(kinds, {rb.TRACK, rb.SIGNAL, rb.DEPOT, rb.BRIDGE}, "the sample railway has track, signals, depots and a bridge")
    ctx.check_eq((src["w"], src["h"], src["pieces"]), (W, H, 29), "size and pieces of the sample railway")

    rb.copy_area(b, a_src[0] - 1, a_src[1] - 1, W + 2, H + 2)     # a larger area: the copy is cut to the railway in it
    cb = rb.clipboard(b)
    ctx.check(cb["text"] == src["text"], "the copy tool copied the railway of the area")
    ctx.check_eq((cb["w"], cb["h"], cb["pieces"]), (W, H, 29), "the copy is as large as the railway, not as the area dragged")
    ctx.check(len(b.find_windows(rb.PASTE)) == 1, "after a copy the paste tool is ready")
    ctx.check(rb.lowered(b, rb.TOOLBAR, rb.rat("WID_RAT_PASTE")), "the paste button is down")

    # ---- paste ----
    rb.look_at(b, a_same[0] + W // 2, a_same[1] + H // 2)
    x, y = rb.screen_of(b, *a_same)
    b.move(x, y)
    b.wait_frames(3)
    ctx.screenshot(b, "paste_preview")
    status = rb.paste_at(b, *a_same)
    ctx.check_eq((status["state"], status["built"], status["skipped"], status["failed"]), (rb.FINISHED, 29, 0, 0), "paste built every piece")
    ctx.check_eq(rb.close_messages(b), 0, "a paste that worked shows no message")
    dst = rb.capture(b, *a_same, W, H)
    ctx.check(rb.items_of(dst) == rb.items_of(src), "the pasted railway is the copied one, piece by piece")
    ctx.check(dst["text"] == src["text"], "and its text form is the same")
    b.step(3)
    ctx.screenshot(b, "paste_finished")

    status = rb.paste_at(b, *a_same)
    ctx.check_eq((status["state"], status["built"], status["skipped"], status["failed"]), (rb.FINISHED, 0, 29, 0),
                 "pasting over the same railway builds nothing and fails nothing")
    ctx.check(rb.items_of(rb.capture(b, *a_same, W, H)) == rb.items_of(src), "and leaves every signal as it was")

    # ---- turned ----
    # One turn with the hotkey, one with the button of the paste window, one with the other hotkey.
    turns = [(a_rot1, lambda: b.key("r")), (a_rot2, lambda: b.click_widget(rb.PASTE, 0, rb.rp("WID_RP_ROTATE_RIGHT"))),
             (a_rot3, lambda: b.key("r", "ctrl"))]
    for turn, (area, rotate) in enumerate(turns, start=1):
        rb.start_paste_tool(b)
        rotate()
        b.wait_frames(2)
        cb = rb.clipboard(b)
        expected, w, h = rb.rotate_items(src["items"], W, H, turn)
        ctx.check_eq((cb["rotation"], cb["w"], cb["h"]), (turn, w, h), f"turn {turn}: the clipboard is turned")
        status = rb.paste_at(b, *area)
        ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, 29, 0), f"turn {turn}: paste built every piece")
        dst = rb.capture(b, *area, w, h)
        ctx.check_eq((dst["w"], dst["h"]), (w, h), f"turn {turn}: size of the pasted railway")
        ctx.check(rb.canonical(dst["items"]) == rb.canonical(expected), f"turn {turn}: the pasted railway is the copied one turned")
        if turn == 1:
            b.step(3)
            ctx.screenshot(b, "paste_turned")
    b.click_widget(rb.PASTE, 0, rb.rp("WID_RP_ROTATE_LEFT"))
    b.wait_frames(2)
    ctx.check_eq(rb.clipboard(b)["rotation"], 2, "'Turn left' turns back")
    b.key("r", "ctrl", "shift")
    b.key("r", "ctrl", "shift")
    b.wait_frames(2)
    cb = rb.clipboard(b)
    ctx.check((cb["rotation"], cb["text"]) == (0, src["text"]), "four quarter turns give the copied railway again")

    # ---- land that does not fit: no terraforming, one message ----
    site = rb.Site(b, *a_blocked)
    site.depot(2, 0, rb.SE)        # where the blueprint has track and a signal
    site.hill(6, 2)                # and a hill under its line along Y
    before = land(b, a_blocked[0] - 2, a_blocked[1] - 2, W + 4, H + 4)
    status = rb.paste_at(b, *a_blocked)
    ctx.check_eq(status["state"], rb.FINISHED, "a paste on land that does not fit goes on to the end")
    ctx.check(status["failed"] >= 2, f"the pieces that cannot be built are counted ({status['failed']})")
    ctx.check_eq(status["built"] + status["skipped"] + status["failed"], status["total"], "every piece is built or counted")
    ctx.check(status["built"] >= 15, f"the other pieces are built ({status['built']})")
    ctx.check_eq(len(b.find_windows("ErrorMessage")), 1, "one message for the whole paste")
    ctx.screenshot(b, "paste_failed_pieces")
    rb.close_messages(b)
    ctx.check(f"{status['failed']} of 29" in rb.message(b)[1], f"it counts the pieces that failed ({rb.message(b)[1]})")
    ctx.check(land(b, a_blocked[0] - 2, a_blocked[1] - 2, W + 4, H + 4) == before, "paste does not change the land")

    # ---- not enough money: stop, finish later ----
    money = b.obj("company", 0, "money")["money"]
    b.docmd("MoneyCheat", 0, -(money - 1500))
    status = rb.paste_at(b, *a_money)
    ctx.check_eq(status["state"], rb.NO_MONEY, "without money the paste stops")
    ctx.check(0 < status["built"] < 29, f"after building what the company could pay ({status['built']})")
    ctx.check_eq(rb.close_messages(b), 1, "one message says so")
    ctx.check("money" in rb.message(b)[1].lower(), f"the message is about money ({rb.message(b)[1]})")
    ctx.check(b.obj("company", 0, "money")["money"] >= 0, "the company did not go below zero")
    paid = status["built"]
    b.docmd("MoneyCheat", 0, 10_000_000)
    status = rb.paste_at(b, *a_money)
    ctx.check_eq((status["state"], status["skipped"], status["built"], status["failed"]), (rb.FINISHED, paid, 29 - paid, 0),
                 "pasting again builds the rest only")
    ctx.check(rb.items_of(rb.capture(b, *a_money, W, H)) == rb.items_of(src), "and the railway is complete")

    # ---- a tunnel ----
    hill = rb.Site(b, *a_hill1)
    hill.hill(1, 0)
    hill.tunnel(0, 0)
    tunnel = rb.capture(b, *a_hill1, 3, 1)
    ctx.check_eq([(i["type"], i["length"]) for i in tunnel["items"]], [(rb.TUNNEL, 2)], "a tunnel through a hill")
    rb.copy_area(b, *a_hill1, 3, 1)
    ctx.check(rb.clipboard(b)["text"] == tunnel["text"], "the copy tool copied the tunnel")

    rb.Site(b, *a_hill2).hill(1, 0)
    status = rb.paste_at(b, *a_hill2)
    ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, 1, 0), "the tunnel is pasted into a hill of the same shape")
    ctx.check(rb.canonical(rb.capture(b, *a_hill2, 3, 1)["items"]) == rb.canonical(tunnel["items"]), "and is the same tunnel")

    rb.Site(b, *a_hill3).hill(0, 1)                 # the hill for the tunnel turned by a quarter turn
    b.key("r")
    b.wait_frames(2)
    status = rb.paste_at(b, *a_hill3)
    ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, 1, 0), "the turned tunnel is pasted into a turned hill")
    expected, w, h = rb.rotate_items(tunnel["items"], 3, 1, 1)
    ctx.check(rb.canonical(rb.capture(b, *a_hill3, w, h)["items"]) == rb.canonical(expected), "and is the tunnel turned")

    before = land(b, a_flat[0] - 2, a_flat[1] - 2, 8, 8)
    status = rb.paste_at(b, *a_flat)
    ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, 0, 1), "on flat land the tunnel is not built")
    ctx.check(rb.close_messages(b) == 1 and "1 of 1" in rb.message(b)[1], f"and a message says so ({rb.message(b)[1]})")
    ctx.check(land(b, a_flat[0] - 2, a_flat[1] - 2, 8, 8) == before, "the land stays flat")

    # ---- a level crossing: the track is copied, the road is not; pasting track over a road makes a crossing ----
    cross = rb.Site(b, *a_cross1)
    for dx in range(4):
        cross.track(dx, 1, rb.TRACK_X)
    for dy in range(3):
        cross.cmd("BuildRoad", 2, dy, ROAD_Y, 0, 0, NO_TOWN, 0)
    ctx.check_eq(tile_types(b, a_cross1), [CLEAR, CLEAR, ROAD, CLEAR, RAILWAY, RAILWAY, ROAD, RAILWAY, CLEAR, CLEAR, ROAD, CLEAR],
                 "a road crosses a track")
    rb.copy_area(b, *a_cross1, 4, 3)
    cb = rb.clipboard(b)
    ctx.check_eq((cb["w"], cb["h"], cb["pieces"]), (4, 1, 4), "the copy has the track, also the piece under the road")
    status = rb.paste_at(b, *a_cross2)
    ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, 4, 0), "it is pasted")
    ctx.check_eq(tile_types(b, a_cross2)[:4], [RAILWAY] * 4, "as plain track: the road is not copied")
    for dy in range(3):
        rb.Site(b, *a_cross3).cmd("BuildRoad", 1, dy - 1, ROAD_Y, 0, 0, NO_TOWN, 0)
    status = rb.paste_at(b, *a_cross3)
    ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, 4, 0), "pasted over a road")
    ctx.check_eq(tile_types(b, a_cross3)[:4], [RAILWAY, ROAD, RAILWAY, RAILWAY], "the track crosses the road there")
    status = rb.paste_at(b, *a_cross3)
    ctx.check_eq((status["built"], status["skipped"], status["failed"]), (0, 4, 0), "and pasting it again builds nothing")

    # ---- a paused game: the queue waits ----
    b.console("pause")
    rb.start_paste_tool(b)
    rb.look_at(b, a_cross3[0], a_cross3[1] + 4)
    rb.click_tile(b, a_cross3[0], a_cross3[1] + 4)
    b.wait_frames(20)
    status = rb.paste_status(b)
    ctx.check_eq((status["state"], status["paused"], status["done"]), (rb.RUNNING, 1, 0), "while the game is paused nothing is built")
    b.console("unpause")
    status = rb.wait_paste(b)
    ctx.check_eq((status["state"], status["built"]), (rb.FINISHED, 4), "and the paste goes on when the game does")

    # ---- every kind of tile can be in the area ----
    m = b.info()["map"]
    whole = rb.capture(b, 0, 0, m["x"], m["y"])
    ctx.check(whole["pieces"] > 200, f"the whole map can be copied from: {whole['pieces']} pieces, {whole['w']} x {whole['h']} tiles")

    # ---- hotkeys, and nothing to copy ----
    b.key("escape")
    b.wait_frames(3)
    ctx.check(not b.find_windows(rb.PASTE), "leaving the paste tool closes its window")
    b.key("c", "ctrl", "shift")
    b.wait_frames(3)
    ctx.check(rb.lowered(b, rb.TOOLBAR, rb.rat("WID_RAT_COPY")), "Ctrl+Shift+C starts the copy tool")
    b.key("v", "ctrl", "shift")
    b.wait_frames(3)
    ctx.check(len(b.find_windows(rb.PASTE)) == 1, "Ctrl+Shift+V starts the paste tool")
    b.key("b", "ctrl", "shift")
    b.wait_frames(3)
    ctx.check(len(b.find_windows(rb.LIBRARY)) == 1, "Ctrl+Shift+B opens the blueprints")
    b.close_window(rb.LIBRARY, 0)

    text = rb.clipboard(b)["text"]
    rb.copy_area(b, a_flat[0], a_flat[1], 4, 4)
    ctx.check(rb.close_messages(b) == 1, f"copying an area without own railway says so ({rb.message(b)[1]})")
    ctx.check(rb.clipboard(b)["text"] == text, "and keeps what was copied before")

    ctx.check(not ctx.health_problems(), "no crash or error in the log")
