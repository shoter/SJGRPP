"""
Helpers of the copy and paste of railways scenarios: a test layout built with game commands, flat places for it,
and the keyboard and mouse steps of the copy and paste tools of the rail toolbar.
"""

from __future__ import annotations

CLEAR, TREES = 0, 4
TRACK_X, TRACK_Y, TRACK_UPPER, TRACK_LOWER, TRACK_LEFT, TRACK_RIGHT = range(6)
SIG_BLOCK, SIG_PATH = 0, 4
DIR_NE, DIR_SE, DIR_SW, DIR_NW = range(4)

# Size of the test layout: 7 x 5 tiles.
LAYOUT_W, LAYOUT_H = 7, 5
# Pieces: 6 + 1 + 4 track, 3 signals, a depot, a bridge and its signals.
LAYOUT_PIECES = 17


def watch(b, name: str) -> str:
    return b.get(f"rail_clip.{name}")[f"rail_clip.{name}"]


def watch_int(b, name: str) -> int:
    return int(watch(b, name))


def find_flat_places(b, w: int, h: int, count: int, margin: int = 2) -> list[tuple[int, int]]:
    """Places (north corner x, y) of w x h flat, level, clear or wooded land, apart from each other."""
    t = b.tiles()
    mx, my = t["w"], t["h"]
    ok = [t["slope"][i] == 0 and t["type"][i] in (CLEAR, TREES) for i in range(mx * my)]
    height = t["height"]
    places: list[tuple[int, int]] = []
    taken: list[tuple[int, int, int, int]] = []
    W, H = w + 2 * margin, h + 2 * margin
    for y in range(4, my - H - 4, 3):
        for x in range(4, mx - W - 4, 3):
            if any(not (x + W <= a or a + c <= x or y + H <= bb or bb + d <= y) for a, bb, c, d in taken):
                continue
            z = height[y * mx + x]
            if all(ok[(y + j) * mx + x + i] and height[(y + j) * mx + x + i] == z for j in range(H) for i in range(W)):
                places.append((x + margin, y + margin))
                taken.append((x, y, W, H))
                if len(places) == count:
                    return places
    return places


def build_layout(ctx, b, ox: int, oy: int, mx: int) -> None:
    """
    The test layout at (ox, oy):
        x run (0..5, 0), lower curve (6, 0), y run (6, 1..4), one way path signal (2, 0),
        two way block signal (6, 2), one way block signal (6, 3), depot (1, 2) facing NW,
        bridge (1, 4) -> (4, 4) along x with block signals in it.
    """
    def tile(x, y):
        return (oy + y) * mx + ox + x

    def do(what, *args):
        res = b.docmd(*args)
        ctx.check(res["success"], f"layout: {what} ({res.get('error')})")

    do("x run", "BuildRailroadTrack", tile(5, 0), tile(0, 0), 0, TRACK_X, 0, False)
    do("curve", "BuildSingleRail", tile(6, 0), 0, TRACK_LOWER, 0)
    do("y run", "BuildRailroadTrack", tile(6, 4), tile(6, 1), 0, TRACK_Y, 0, False)
    do("path signal", "BuildSingleSignal", tile(2, 0), TRACK_X, SIG_PATH, 0, 0, 0, 0, 0, 0, 0)
    do("block signal", "BuildSingleSignal", tile(6, 2), TRACK_Y, SIG_BLOCK, 0, 0, 0, 0, 0, 0, 0)
    do("one way block signal", "BuildSingleSignal", tile(6, 3), TRACK_Y, SIG_BLOCK, 0, 0, 0, 0, 0, 1, 0)
    do("depot", "BuildTrainDepot", tile(1, 2), 0, DIR_NW)
    do("bridge", "BuildBridge", tile(4, 4), tile(1, 4), 0, 0, 0, 0)
    do("signals in the bridge", "BuildSingleSignal", tile(1, 4), TRACK_X, SIG_BLOCK, 0, 0, 2, 0, 0, 0, 0)


def screen(b, x: int, y: int) -> tuple[int, int]:
    p = b.tile_screen(x, y)
    return p["x"], p["y"]


def look_at(b, x: int, y: int, mx: int) -> None:
    b.console(f"scrollto instant {y * mx + x}")
    b.wait_frames(2)


def copy_area(b, x0: int, y0: int, x1: int, y1: int) -> None:
    """Shift+C, then drag over the tiles from (x0, y0) to (x1, y1)."""
    b.key("c", "shift")
    b.wait_frames(1)
    p0, p1 = screen(b, x0, y0), screen(b, x1, y1)
    b.move(*p0)
    b.wait_frames(1)
    b.mouse_down(*p0)
    b.wait_frames(1)
    for i in range(1, 5):
        b.move(p0[0] + (p1[0] - p0[0]) * i // 4, p0[1] + (p1[1] - p0[1]) * i // 4)
        b.wait_frames(1)
    b.mouse_up(*p1)
    b.wait_frames(2)


def start_paste(b, *keys: str) -> None:
    """Shift+V, then the keys of the paste tool (period, comma, f, tab ...)."""
    b.key("v", "shift")
    b.wait_frames(1)
    for k in keys:
        if k == "shift+tab":
            b.key("tab", "shift")
        else:
            b.key(k)
        b.wait_frames(1)


def hover(b, x: int, y: int) -> None:
    p = screen(b, x, y)
    b.move(p[0], p[1])
    b.wait_frames(2)


def click_tile(b, x: int, y: int, *flags: str) -> None:
    p = screen(b, x, y)
    b.move(p[0], p[1])
    b.wait_frames(1)
    b.click(p[0], p[1], *flags)
    b.wait_frames(1)


def wait_paste(b, solo: bool, finished_before: int, timeout_steps: int = 400) -> None:
    """Run the game until the pastes are done."""
    for _ in range(timeout_steps):
        if watch_int(b, "jobs") == 0 and watch_int(b, "finished") > finished_before:
            return
        if solo:
            b.step(2)
        else:
            b.wait_ticks(4, timeout_ms=30000)
    raise AssertionError(f"paste did not finish: {watch(b, 'status')}")
