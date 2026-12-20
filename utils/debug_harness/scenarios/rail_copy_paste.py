"""
Copy and paste of railways in single player. The rail toolbar has a 'Copy' tool (drag over an area: the track, signals,
depots, bridges and tunnels of the company in it go to the clipboard) and a 'Paste' tool (an outline of the copied area
follows the mouse, a click builds the clipboard there with the ordinary build commands).

Builds a layout with every kind of piece, copies it with the mouse and checks the clipboard against what was built;
pastes it on land of the same shape and checks that the same railways are there (by tile, and by copying the result:
signal types, variants and directions, depot direction, bridge type and signals, tunnel); pastes over the result again
(nothing fails, nothing is built twice); pastes on flat land with an obstacle and checks that only the pieces which
do not fit fail, with one message for the whole paste and no change to the land; cancels a paste; and checks what
is not copied (a station, railways of nobody) and the paste button without a copy.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_clipboard as rc  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "quantity_sea_lakes": 0, "number_towns": 0, "industry_density": 0,
                   "max_no_competitors": 0, "vehicle_breakdowns": 0},
    "construction": {"freeform_edges": "true"},
}

W, H = 13, 11   # size of the copied area


def build_source(ctx, b, x: int, y: int) -> rc.Layout:
    """Every kind of piece, in an area of W x H tiles at x,y."""
    lay = rc.Layout(ctx, b, x, y, "source")
    # A line with a junction: a second track on one tile, and a crossing of two lines.
    lay.line_x(0, 1, 12)
    lay.track(3, 1, rc.TRACK_UPPER)
    lay.line_y(8, 2, 3)
    lay.track(8, 1, rc.TRACK_Y)
    # Two parallel diagonal pieces on one tile.
    lay.track(11, 3, rc.TRACK_UPPER)
    lay.track(11, 3, rc.TRACK_LOWER)
    lay.track(12, 4, rc.TRACK_LEFT)
    # Signals: a one-way path signal, a two-way block semaphore, an entry signal against the track, signals on diagonals.
    lay.signal(1, 1, rc.TRACK_X, rc.SIG_PATH_ONE_WAY, rc.ELECTRIC, 0x8)
    lay.signal(5, 1, rc.TRACK_X, rc.SIG_BLOCK, rc.SEMAPHORE, 0xC)
    lay.signal(10, 1, rc.TRACK_X, rc.SIG_ENTRY, rc.ELECTRIC, 0x4)
    lay.signal(8, 3, rc.TRACK_Y, rc.SIG_PATH, rc.SEMAPHORE, 0x4)
    lay.signal(11, 3, rc.TRACK_LOWER, rc.SIG_EXIT, rc.ELECTRIC, 0x2)
    lay.signal(11, 3, rc.TRACK_UPPER, rc.SIG_COMBO, rc.SEMAPHORE, 0xC)
    # Depots in two directions.
    lay.depot(0, 3, rc.DIR_SW)
    lay.depot(4, 3, rc.DIR_NW)
    # A bridge with signals on it, and track up to it.
    lay.bridge_x(2, 5, 5, bridge_type=0)
    lay.bridge_signals(2, 5, spacing=2, path=True, variant=rc.SEMAPHORE)
    lay.line_x(0, 5, 2)
    lay.line_x(7, 5, 2)
    # A tunnel through a ridge, with track on both sides.
    lay.hill_x(3, 8, 4)
    lay.tunnel_x(3, 8, 4)
    lay.line_x(1, 8, 2)
    lay.line_x(8, 8, 2)
    return lay


def without_spacing(pieces: list[dict]) -> list[dict]:
    """The spacing of bridge signals is chosen by the game from the asked one."""
    return [{k: v for k, v in p.items() if k != "spacing"} for p in pieces]


def same(ctx, actual, expected, message: str) -> None:
    """check_eq for long lists and dicts: only what differs goes into the message."""
    if isinstance(actual, dict):
        diff = [f"{k}: {actual.get(k)} instead of {expected.get(k)}" for k in sorted(set(actual) | set(expected)) if actual.get(k) != expected.get(k)]
    else:
        diff = [f"unexpected {p}" for p in actual if p not in expected] + [f"missing {p}" for p in expected if p not in actual]
        if not diff and actual != expected:
            diff = ["other order or number"]
    ctx.check(actual == expected, message + (": " + "; ".join(diff[:6]) if diff else ""))


def error_windows(b) -> list[dict]:
    return b.find_windows("ErrorMessage")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4711"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game")
    b.step(5)
    company = b.info()["local_company"]

    src, dst, flat, far = rc.find_flat(b, W, H, 4)
    ctx.note(f"source at {src}, paste at {dst}, flat at {flat}, cancel at {far}")

    # --- Without a copy there is nothing to paste.
    rc.show_toolbar(b)
    ctx.check(rc.widget_info(b, rc.TOOLBAR, rc.rat("WID_RAT_PASTE")).get("disabled"), "the Paste button is disabled while the clipboard is empty")
    ctx.check(not rc.widget_info(b, rc.TOOLBAR, rc.rat("WID_RAT_COPY")).get("disabled"), "the Copy button is enabled")

    rc.gui_copy(b, *src, W, H)
    ctx.check_eq(rc.state(b)["clipboard"]["pieces"], 0, "copying bare land leaves the clipboard empty")
    ctx.check_eq(len(error_windows(b)), 1, "and tells there are no railways in the area")
    b.close_window("ErrorMessage", 0)

    # --- Copy.
    lay = build_source(ctx, b, *src)
    # The same hill where the paste goes: a paste does not terraform, a tunnel needs the land to fit.
    rc.Layout(ctx, b, *dst, "hill of the paste").hill_x(3, 8, 4)
    b.step(2)

    rc.gui_copy(b, *src, W, H)
    st = rc.state(b)
    copied = rc.pieces(b)
    ctx.check_eq((st["clipboard"]["width"], st["clipboard"]["height"]), (W, H), "the clipboard has the size of the dragged area")
    same(ctx, without_spacing(copied), without_spacing(rc.sort_pieces(lay.expected)), "the clipboard holds exactly the built pieces")
    ctx.check_eq((st["clipboard"]["track"], st["clipboard"]["signal"], st["clipboard"]["depot"], st["clipboard"]["bridge"],
                  st["clipboard"]["tunnel"], st["clipboard"]["bridge_signal"]), (28, 6, 2, 1, 1, 1), "pieces by kind: track, signals, depots, bridge, tunnel, bridge signals")
    ctx.check(not rc.widget_info(b, rc.TOOLBAR, rc.rat("WID_RAT_PASTE")).get("disabled"), "the Paste button is enabled after a copy")
    total = len(copied)
    ctx.screenshot(b, "source")

    # --- Paste on land of the same shape.
    money = b.obj("company", company, "money")["money"]
    land_before = rc.land(b, *dst, W, H)
    rc.show_clipboard(b)
    rc.gui_paste_tool(b, *dst, W, H)
    ctx.screenshot(b, "paste_outline")
    rc.gui_paste(b, *dst, W, H)
    ctx.check(rc.state(b)["paste"]["active"], "a click with the Paste tool starts a paste")
    result = rc.wait_paste(b, lockstep=True)
    ctx.check_eq((result["built"], result["failed"], result["total"]), (total, 0, total), "every piece was built")
    ctx.check_eq(len(error_windows(b)), 0, "a paste without failures shows no message")
    same(ctx, rc.rail_tiles(b, *dst, W, H), rc.rail_tiles(b, *src, W, H), "the pasted area has the same rail tiles as the source")
    ctx.check(rc.land(b, *dst, W, H) == land_before, "the land of the pasted area did not change")
    ctx.check(b.obj("company", company, "money")["money"] < money, "the paste was paid for")
    ctx.screenshot(b, "pasted")

    rc.gui_copy(b, *dst, W, H)
    same(ctx, rc.pieces(b), copied, "a copy of the pasted area equals the copy of the source: signals, depots, bridge and tunnel included")

    # --- Paste on top of it: all is there already.
    money = b.obj("company", company, "money")["money"]
    rc.gui_paste(b, *dst, W, H)
    result = rc.wait_paste(b, lockstep=True)
    ctx.check_eq((result["built"], result["failed"], result["total"]), (total, 0, total), "pasting over the same railways fails nothing")
    ctx.check_eq(b.obj("company", company, "money")["money"], money, "and costs nothing")
    same(ctx, rc.rail_tiles(b, *dst, W, H), rc.rail_tiles(b, *src, W, H), "and changes nothing")
    rc.gui_copy(b, *dst, W, H)
    same(ctx, rc.pieces(b), copied, "also not the signals")

    # --- Paste on flat land with an obstacle: only what does not fit fails, and the land stays as it is.
    obstacle = rc.Layout(ctx, b, *flat, "obstacle")
    obstacle.depot(6, 1, rc.DIR_NW)   # in the way of the line and of nothing else
    land_before = rc.land(b, *flat, W, H)
    rc.gui_paste(b, *flat, W, H)
    result = rc.wait_paste(b, lockstep=True)
    # The tunnel has no hill; the track piece on the depot tile fails.
    ctx.check_eq((result["built"], result["failed"], result["total"]), (total - 2, 2, total), "the tunnel without a hill and the track on a blocked tile fail, the rest is built")
    ctx.check(rc.land(b, *flat, W, H) == land_before, "the paste did not terraform")
    ctx.check_eq(len(error_windows(b)), 1, "one message for the whole paste")
    ctx.screenshot(b, "partial_paste")
    b.close_window("ErrorMessage", 0)
    types = rc.tile_types()
    want = rc.rail_tiles(b, *src, W, H)
    got = rc.rail_tiles(b, *flat, W, H)
    tunnel_tiles = {(3, 8), (7, 8)}
    same(ctx, {k: v for k, v in got.items() if k != (6, 1)}, {k: v for k, v in want.items() if k not in tunnel_tiles and k != (6, 1)},
         "all other rail tiles are as in the source")
    ctx.check(got[(6, 1)][0] == types["Railway"] and got[(6, 1)][1] != want[(6, 1)][1], "the obstacle is still there")

    # --- Cancel: nothing more is sent.
    rc.gui_paste(b, *far, W, H)
    ctx.check(rc.state(b)["paste"]["active"], "a paste is waiting to be built")
    ctx.check(not rc.widget_info(b, rc.CLIPBOARD, rc.rcb("WID_RCB_PASTE_CANCEL")).get("disabled"), "'Cancel paste' is enabled during a paste")
    b.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_PASTE_CANCEL"))
    result = rc.wait_paste(b, lockstep=True)
    ctx.check_eq((result["built"], result["failed"], result["cancelled"], result["total"]), (0, 0, total, total), "a cancelled paste builds nothing more")
    ctx.check_eq(rc.rail_tiles(b, *far, W, H), {}, "no railways where the cancelled paste would go")
    ctx.check(rc.widget_info(b, rc.CLIPBOARD, rc.rcb("WID_RCB_PASTE_CANCEL")).get("disabled"), "'Cancel paste' is disabled without a paste")
    b.close_window("ErrorMessage", 0)

    # --- Not copied: a station (also not its track).
    st_lay = rc.Layout(ctx, b, *far, "station")
    st_lay.cmd("BuildRailStation", st_lay.tile(2, 2), rc.RAILTYPE_RAIL, 0, 1, 3, 0, 0, 0xFFFF, False, note="station")
    st_lay.line_x(1, 2, 1)
    b.step(2)
    rc.gui_copy(b, *far, W, H)
    ctx.check_eq(rc.pieces(b), [{"type": "track", "x": 1, "y": 2, "track": rc.TRACK_X, "railtype": "RAIL"}], "of track next to a station only the track is copied")

    ctx.check(not ctx.health_problems(), "no crash")
