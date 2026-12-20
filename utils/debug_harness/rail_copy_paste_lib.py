"""
Helpers of the harness scenarios of the railway copy and paste tool with construction plans (rail_copy_paste*.py):
a flat place on the map, a sample railway built with ordinary commands, driving the Copy / Paste tools and the plans
and presets windows through the GUI, reading the plans through the debug bridge, and a Python model of the layout
format and of its rotation to compare what was built with what was copied.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

from custom_colour import widget

CONFIG = {
    "game_creation": {"map_x": 7, "map_y": 7, "landscape": "temperate", "starting_year": 1990},
    "difficulty": {"terrain_type": 0, "number_towns": 0, "max_no_competitors": 0, "industry_density": 0,
                   "vehicle_breakdowns": 0},
    # The size tooltip of a drag stays where the previous mouse event put it: a drag of the harness, which jumps,
    # can land on it, which a real mouse never does.
    "gui": {"measure_tooltip": "false"},
}

TT_CLEAR, TT_RAILWAY, TT_ROAD, TT_HOUSE, TT_TREES = 0, 1, 2, 3, 4
TRACK_X, TRACK_Y, TRACK_UPPER, TRACK_LOWER, TRACK_LEFT, TRACK_RIGHT = range(6)
NE, SE, SW, NW = range(4)
RAILTYPE_RAIL = 0
TRANSPORT_RAIL = 0

# Plan and piece states (rail_plan.h).
PLACED, BUILDING, PAUSED, WAITING_MONEY, DONE, DONE_FAILURES = range(6)
KIND_TUNNEL, KIND_BRIDGE, KIND_TRACK, KIND_DEPOT, KIND_SIGNAL = range(5)


def rat(name: str) -> int:
    return widget("rail_widget.h", "enum RailToolbarWidgets", name)


def rpl(name: str) -> int:
    return widget("rail_widget.h", "enum RailPlanWidgets", name)


def rpr(name: str) -> int:
    return widget("rail_widget.h", "enum RailPresetWidgets", name)


# ---- map ----

def find_flat_area(b, w: int, h: int, avoid: list[tuple[int, int, int, int]] = (), margin: int = 3) -> tuple[int, int]:
    """North corner of a w x h rectangle of flat, clear (or tree) tiles at one height, away from the given rectangles."""
    info = b.info()
    mx, my = info["map"]["x"], info["map"]["y"]
    data = b.tiles()
    t, height, slope = data["type"], data["height"], data["slope"]

    def ok(x, y):
        i = y * mx + x
        return t[i] in (TT_CLEAR, TT_TREES) and slope[i] == 0

    for y0 in range(margin, my - h - margin):
        for x0 in range(margin, mx - w - margin):
            if any(not (x0 + w + 2 <= ax or ax + aw + 2 <= x0 or y0 + h + 2 <= ay or ay + ah + 2 <= y0) for ax, ay, aw, ah in avoid):
                continue
            z = height[y0 * mx + x0]
            if all(ok(x, y) and height[y * mx + x] == z for y in range(y0, y0 + h) for x in range(x0, x0 + w)):
                return x0, y0
    raise RuntimeError(f"no flat {w}x{h} area on the map")


def tile(b, x: int, y: int) -> int:
    return y * b.info()["map"]["x"] + x


def signal_copy_bits(track: int, bits: int) -> int:
    """signals_copy of the BuildSignal command for the signal bits of a layout piece (bit 0: TrackToTrackdir)."""
    along = {0: 0x8, 1: 0x8, 2: 0x8, 3: 0x2, 4: 0x4, 5: 0x1}  # SignalAlongTrackdir(TrackToTrackdir(track))
    against = {0: 0x4, 1: 0x4, 2: 0x4, 3: 0x1, 4: 0x8, 5: 0x2}
    out = 0
    if bits & 1:
        out |= along[track]
    if bits & 2:
        out |= against[track]
    return out


def build_sample(b, x0: int, y0: int) -> None:
    """
    A small railway in a 9 x 7 area: two parallel lines along X with a crossover, signals of several types and
    directions, a depot and a bridge over flat land.
    """
    def cmd(name, x, y, *fields):
        res = b.docmd(name, tile(b, x, y), *fields)
        if not res["success"]:
            raise RuntimeError(f"{name} at {x},{y}: {res.get('error')}")

    for x in range(x0, x0 + 8):
        cmd("BuildSingleRail", x, y0 + 1, RAILTYPE_RAIL, TRACK_X, 0)
        cmd("BuildSingleRail", x, y0 + 2, RAILTYPE_RAIL, TRACK_X, 0)
    cmd("BuildSingleRail", x0 + 3, y0 + 1, RAILTYPE_RAIL, TRACK_LOWER, 0)
    cmd("BuildSingleRail", x0 + 4, y0 + 2, RAILTYPE_RAIL, TRACK_UPPER, 0)
    # Signals: one-way path signal one way, block signals both ways, a path signal the other way.
    cmd("BuildSingleSignal", x0 + 1, y0 + 1, TRACK_X, 5, 0, 0, 0, 0, 0, 0, signal_copy_bits(TRACK_X, 1))
    cmd("BuildSingleSignal", x0 + 6, y0 + 2, TRACK_X, 0, 1, 0, 0, 0, 0, 0, signal_copy_bits(TRACK_X, 3))
    cmd("BuildSingleSignal", x0 + 6, y0 + 1, TRACK_X, 4, 0, 0, 0, 0, 0, 0, signal_copy_bits(TRACK_X, 2))
    # Depot facing the line, with its track.
    cmd("BuildSingleRail", x0 + 1, y0 + 3, RAILTYPE_RAIL, TRACK_Y, 0)
    cmd("BuildTrainDepot", x0 + 1, y0 + 4, RAILTYPE_RAIL, NW)
    # A bridge over flat land.
    res = b.docmd("BuildBridge", tile(b, x0 + 5, y0 + 5), tile(b, x0 + 1, y0 + 5), TRANSPORT_RAIL, 0, RAILTYPE_RAIL, 0)
    if not res["success"]:
        raise RuntimeError(f"bridge: {res.get('error')}")


# ---- layouts ----

@dataclass(frozen=True, order=True)
class Piece:
    kind: str
    x: int
    y: int
    rest: tuple


@dataclass
class Layout:
    w: int
    h: int
    name: str = ""
    pieces: list[Piece] = field(default_factory=list)

    def key(self):
        return self.w, self.h, sorted(self.pieces)


def parse_layout(text: str) -> Layout | None:
    """The first preset of the presets file format (the 'rail_clipboard' watch)."""
    layout = None
    for line in text.splitlines():
        if line.startswith("preset "):
            parts = line.split(" ", 4)
            layout = Layout(int(parts[2]), int(parts[3]), parts[4] if len(parts) > 4 else "")
        elif layout is not None and line == "end":
            return layout
        elif layout is not None and line and not line.startswith(("#", "version")):
            words = line.split()
            layout.pieces.append(Piece(words[0], int(words[1]), int(words[2]), tuple(words[3:])))
    return layout


def clipboard(b) -> Layout | None:
    return parse_layout(b.get("rail_clipboard")["rail_clipboard"])


ROT_DIR = {NE: NW, NW: SW, SW: SE, SE: NE}
ROT_TRACK = {TRACK_X: TRACK_Y, TRACK_Y: TRACK_X, TRACK_UPPER: TRACK_LEFT, TRACK_LEFT: TRACK_LOWER,
             TRACK_LOWER: TRACK_RIGHT, TRACK_RIGHT: TRACK_UPPER}
DIR_DELTA = {NE: (-1, 0), SE: (0, 1), SW: (1, 0), NW: (0, -1)}
# Exit directions of the trackdir of a track (TrackToTrackdir) and of its reverse.
TRACK_EXITS = {TRACK_X: (NE, SW), TRACK_Y: (SE, NW), TRACK_UPPER: (NE, NW), TRACK_LOWER: (SE, SW),
               TRACK_LEFT: (SW, NW), TRACK_RIGHT: (SE, NE)}


def rotate(layout: Layout, turns: int) -> Layout:
    """Independent model of RotateRailLayout: a quarter turn moves (x, y) of a w x h layout to (h - 1 - y, x)."""
    out = layout
    for _ in range(turns % 4):
        nxt = Layout(out.h, out.w, out.name)
        for p in out.pieces:
            x, y = out.h - 1 - p.y, p.x
            rest = list(p.rest)
            if p.kind == "track":
                rest[1] = str(ROT_TRACK[int(rest[1])])
            elif p.kind in ("depot", "bridge", "tunnel"):
                rest[1] = str(ROT_DIR[int(rest[1])])
            elif p.kind == "signal":
                track = int(rest[0])
                new_track = ROT_TRACK[track]
                bits = int(rest[4])
                new_bits = 0
                for bit in (0, 1):
                    if bits & (1 << bit):
                        exit_dir = ROT_DIR[TRACK_EXITS[track][bit]]
                        new_bits |= 1 << TRACK_EXITS[new_track].index(exit_dir)
                rest[0] = str(new_track)
                rest[4] = str(new_bits)
            nxt.pieces.append(Piece(p.kind, x, y, tuple(rest)))
        out = nxt
    return out


def canonical(layout: Layout) -> tuple:
    """A layout as a comparable value: bridges and tunnels by their two ends, whichever end they were copied from."""
    out = []
    for p in layout.pieces:
        if p.kind in ("bridge", "tunnel"):
            dx, dy = DIR_DELTA[int(p.rest[1])]
            length = int(p.rest[2])
            ends = tuple(sorted(((p.x, p.y), (p.x + dx * length, p.y + dy * length))))
            out.append((p.kind, ends, (p.rest[0], p.rest[2]) + tuple(p.rest[3:])))
        else:
            out.append((p.kind, ((p.x, p.y),), p.rest))
    return layout.w, layout.h, tuple(sorted(out))


# ---- plans ----

def plans(b) -> list[dict]:
    out = []
    for item in filter(None, b.get("rail_plan.plans")["rail_plan.plans"].split(";")):
        f = item.split("|")
        out.append({"id": int(f[0]), "state": int(f[1]), "total": int(f[2]), "done": int(f[3]), "failed": int(f[4]),
                    "pending": int(f[5]), "in_flight": int(f[6]), "origin": int(f[7]), "w": int(f[8]), "h": int(f[9]),
                    "cost": int(f[10])})
    return out


def plan(b, plan_id: int) -> dict:
    return next(p for p in plans(b) if p["id"] == plan_id)


def failures(b) -> list[dict]:
    out = []
    for item in filter(None, b.get("rail_plan.failures")["rail_plan.failures"].split(";")):
        f = item.split(":")
        out.append({"plan": int(f[0]), "kind": int(f[1]), "tile": int(f[2]), "error": int(f[3])})
    return out


def stat(b, name: str) -> int:
    return int(b.get(f"rail_plan.{name}")[f"rail_plan.{name}"])


# ---- GUI ----

def rail_toolbar(b) -> None:
    if not b.find_windows("BuildToolbar"):
        b.call("show", "rail_toolbar")
        b.wait_frames(2)


def drop_tooltips(b) -> None:
    """Move the mouse away so a hover tooltip of the last click does not catch the next one."""
    if b.find_windows("ToolTips"):
        b.move(5, 700)
        b.wait_frames(2)


def click(b, cls: str, wid: int, number: int = 0) -> None:
    drop_tooltips(b)
    b.click_widget(cls, number, wid)
    b.wait_frames(2)


def screen_of(b, x: int, y: int) -> tuple[int, int]:
    """Screen position inside the tile (just below its north corner), checked with screen_tile."""
    p = b.tile_screen(x, y)
    for dy in (6, 4, 8, 10, 2):
        t = b.screen_tile(p["x"], p["y"] + dy)
        if t and t.get("tx") == x and t.get("ty") == y:
            return p["x"], p["y"] + dy
    raise RuntimeError(f"tile {x},{y} not found on the screen near {p}")


def look_at(b, x: int, y: int) -> None:
    b.console(f"scrollto instant {x} {y}")
    b.wait_frames(3)


def drag_tiles(b, x1: int, y1: int, x2: int, y2: int) -> None:
    sx1, sy1 = screen_of(b, x1, y1)
    sx2, sy2 = screen_of(b, x2, y2)
    b.drag(sx1, sy1, sx2, sy2, 4)
    b.wait_frames(3)


def click_tile(b, x: int, y: int) -> None:
    sx, sy = screen_of(b, x, y)
    b.move(sx, sy)
    b.wait_frames(2)
    b.click(sx, sy)
    b.wait_frames(3)


def copy_area(b, x1: int, y1: int, x2: int, y2: int) -> None:
    """Copy with the Copy tool of the rail toolbar; afterwards the paste tool is active."""
    rail_toolbar(b)
    look_at(b, (x1 + x2) // 2, (y1 + y2) // 2)
    click(b, "BuildToolbar", rat("WID_RAT_COPY"))
    drag_tiles(b, x1, y1, x2, y2)


def paste_at(b, x: int, y: int, rotations: int = 0) -> None:
    """Place the clipboard with the Paste tool (which must be active), its north corner at (x, y)."""
    for _ in range(rotations):
        b.key("o")
        b.wait_frames(2)
    look_at(b, x, y)
    click_tile(b, x, y)


def window(b, cls: str) -> dict | None:
    wins = b.find_windows(cls)
    return wins[0] if wins else None


def widget_rect(b, cls: str, wid: int, number: int = 0) -> dict:
    return next(w for w in b.widgets(cls, number)["widgets"] if w.get("index") == wid)


def click_row(b, cls: str, list_wid: int, row: int, visible_rows: int = 6, *flags: str) -> None:
    """Click a row of a list panel that shows visible_rows rows at its initial size."""
    drop_tooltips(b)
    r = widget_rect(b, cls, list_wid)
    step = (r["height"] - 2) // visible_rows
    b.click(r["x"] + r["width"] // 2, r["y"] + 1 + row * step + step // 2, *flags)
    b.wait_frames(2)


def type_query(b, text: str) -> None:
    """Fill in the open query string window."""
    b.wait_until(lambda b: bool(b.find_windows("QueryString")), timeout=10, what="query window")
    for _ in range(40):
        b.key("backspace")
    b.text(text)
    b.key("enter")
    b.wait_frames(3)


def presets_visible(b) -> list[tuple[str, str]]:
    out = []
    for item in filter(None, b.get("rail_presets.visible")["rail_presets.visible"].split(";")):
        name, game = item.rsplit("|", 1)
        out.append((name, game))
    return out


def rail_tiles(b, x: int, y: int, w: int, h: int) -> int:
    return sum(1 for t in b.tiles(x, y, w, h)["type"] if t == TT_RAILWAY)


def close_windows(b, cls: str) -> None:
    for w in b.find_windows(cls):
        box = next(x for x in b.widgets(cls, w["number"])["widgets"] if x.get("role") == "closebox")
        b.click(box["x"] + box["width"] // 2, box["y"] + box["height"] // 2)
        b.wait_frames(2)
