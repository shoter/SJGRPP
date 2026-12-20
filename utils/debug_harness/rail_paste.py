"""
Helpers for the scenarios of railway copy and paste (the copy and paste tools of the rail toolbar, the paste window and
the presets window).

The tools are driven as a player does: the buttons of the windows are clicked and the map is dragged and clicked. What
the game then holds is read through the watches of src/rail_copy_paste_gui.cpp and through the ``tiles`` bridge command.

A clipboard is handled here as a set of pieces in the notation of the presets file. The transformations of this module
are written independently of the game: a rotation or a mirror is a linear map of the tile coordinates, and the sides of
a tile, the pieces of track and the directions of signals follow from it.
"""

from __future__ import annotations

import json

from ottd import Bridge, parse_enum
from transport import DELTA, NE, NW, RAILWAY, SE, SW, TRACK_FOR_EDGES, TUNNELBRIDGE, GameMap

TOOLBAR = "BuildToolbar"
PASTE = "RailPaste"
PRESETS = "RailPresets"

RAIL_TILE_NORMAL, RAIL_TILE_SIGNALS, RAIL_TILE_DEPOT = 0, 1, 3  # RailTileType (sub value of RAILWAY tiles)
SIGTYPE_BLOCK, SIGTYPE_PBS, SIGTYPE_PBS_ONEWAY = 0, 4, 5        # SignalType
SIG_ELECTRIC, SIG_SEMAPHORE = 0, 1                              # SignalVariant
TRANSPORT_RAIL = 0

SIDES_OF_TRACK = {track: edges for edges, track in TRACK_FOR_EDGES.items()}
DIR_OF_DELTA = {delta: d for d, delta in DELTA.items()}

# The transformations as linear maps of a step (dx, dy) on the map. NE is -x, SE is +y, SW is +x, NW is -y, and on the
# screen they follow each other clockwise: a quarter turn to the right takes a step to the NE to a step to the SE.
TRANSFORMS = {
    "rotate_right": lambda dx, dy: (dy, -dx),
    "rotate_left": lambda dx, dy: (-dy, dx),
    "mirror_x": lambda dx, dy: (-dx, dy),
    "mirror_y": lambda dx, dy: (dx, -dy),
}
TRANSFORM_WIDGETS = {"rotate_left": "WID_RPT_ROTATE_LEFT", "rotate_right": "WID_RPT_ROTATE_RIGHT",
                     "mirror_x": "WID_RPT_MIRROR_X", "mirror_y": "WID_RPT_MIRROR_Y"}
TRANSFORM_KEYS = {"rotate_left": "comma", "rotate_right": "period", "mirror_x": "m", "mirror_y": "n"}

STATE_FIELDS = ("w", "h", "pieces", "mode", "cursor", "fits", "present", "blocked", "cost", "running", "total", "built",
                "already", "failed", "cancelled", "pending", "in_flight", "sent", "max_in_flight")


def rat(name: str) -> int:
    return parse_enum("widgets/rail_widget.h", "enum RailToolbarWidgets")[name]


def rpt(name: str) -> int:
    return parse_enum("widgets/rail_widget.h", "enum RailPasteWidgets")[name]


def rpp(name: str) -> int:
    return parse_enum("widgets/rail_widget.h", "enum RailPresetsWidgets")[name]


# ---- what the game holds ----

def state(b: Bridge) -> dict[str, int]:
    """The clipboard, the preview under the pointer and the counters of the paste."""
    return dict(zip(STATE_FIELDS, (int(v) for v in b.get("rail_paste.state")["rail_paste.state"].split("|"))))


def game_id(b: Bridge) -> int:
    return int(b.get("rail_paste.game_id")["rail_paste.game_id"])


def clipboard(b: Bridge) -> dict | None:
    """The clipboard as {"w", "h", "pieces": set of pieces}; None when nothing is copied."""
    presets = json.loads(b.get("rail_paste.clipboard")["rail_paste.clipboard"])["presets"]
    return clip_of(presets[0]) if presets else None


def clip_of(preset: dict) -> dict:
    return {"w": preset["width"], "h": preset["height"], "pieces": {freeze(p) for p in preset["pieces"]}}


def freeze(piece: dict) -> tuple:
    """A piece as a sorted tuple of (field, value); a bridge or tunnel has its ends in a fixed order."""
    piece = dict(piece)
    if "x2" in piece:
        (piece["x"], piece["y"]), (piece["x2"], piece["y2"]) = sorted([(piece["x"], piece["y"]), (piece["x2"], piece["y2"])])
    return tuple(sorted(piece.items()))


def window_lines(b: Bridge) -> list[str]:
    """The lines of the paste window without their colour codes: clipboard, cost, fit, and the text of the progress bar."""
    text = b.get("rail_paste.window")["rail_paste.window"]
    return ["".join(c for c in line if not 0xE000 <= ord(c) <= 0xF8FF) for line in text.split("|")]


def preview(b: Bridge) -> dict[int, dict]:
    """The marks of the preview: tile -> {"fits": track bits, "blocked": track bits, "square": 0 none, 1 fits, 2 blocked}."""
    out = {}
    for item in b.get("rail_paste.preview")["rail_paste.preview"].split():
        tile, fits, blocked, square = (int(v) for v in item.split(":"))
        out[tile] = {"fits": fits, "blocked": blocked, "square": square}
    return out


def presets_window(b: Bridge) -> dict:
    """The presets window: the selected row, the height of a row and the rows as (name, scope, w, h, pieces)."""
    head, _, rows = b.get("rail_paste.presets_window")["rail_paste.presets_window"].partition("|")
    selected, line_height = (int(v) for v in head.split(","))
    out = []
    for row in filter(None, rows.split(";")):
        name, scope, w, h, pieces = row.rsplit(",", 4)
        out.append((name, scope, int(w), int(h), int(pieces)))
    return {"selected": selected, "line_height": line_height, "rows": out}


# ---- transformations, written independently of the game ----

def transform_dir(d: int, how: str) -> int:
    return DIR_OF_DELTA[TRANSFORMS[how](*DELTA[d])]


def transform_clip(clip: dict, how: str) -> dict:
    """What a clipboard becomes after a rotation or a mirror."""
    f = TRANSFORMS[how]
    corners = [f(x, y) for x in (0, clip["w"] - 1) for y in (0, clip["h"] - 1)]
    min_x, min_y = min(c[0] for c in corners), min(c[1] for c in corners)

    def pos(x: int, y: int) -> tuple[int, int]:
        tx, ty = f(x, y)
        return tx - min_x, ty - min_y

    def track(t: int) -> int:
        return TRACK_FOR_EDGES[frozenset(transform_dir(d, how) for d in SIDES_OF_TRACK[t])]

    pieces = set()
    for frozen in clip["pieces"]:
        p = dict(frozen)
        p["x"], p["y"] = pos(p["x"], p["y"])
        if "x2" in p:
            p["x2"], p["y2"] = pos(p["x2"], p["y2"])
        if "track" in p:
            p["track"] = track(p["track"])
        if "dir" in p:
            p["dir"] = transform_dir(p["dir"], how)
        if "dirs" in p:
            p["dirs"] = sum(1 << transform_dir(d, how) for d in (NE, SE, SW, NW) if p["dirs"] & (1 << d))
        pieces.add(freeze(p))
    w, h = (clip["h"], clip["w"]) if how.startswith("rotate") else (clip["w"], clip["h"])
    return {"w": w, "h": h, "pieces": pieces}


def expected_tiles(clip: dict) -> dict[tuple[int, int], tuple]:
    """What the ``tiles`` bridge command shows of a clipboard: position in the area -> (tile type, rail tile type, track bits)."""
    out: dict[tuple[int, int], tuple] = {}
    signals = {(dict(p)["x"], dict(p)["y"]) for p in clip["pieces"] if dict(p)["kind"] == "signal"}
    for frozen in clip["pieces"]:
        p = dict(frozen)
        at = (p["x"], p["y"])
        if p["kind"] == "track":
            bits = out.get(at, (RAILWAY, 0, 0))[2] | (1 << p["track"])
            out[at] = (RAILWAY, RAIL_TILE_SIGNALS if at in signals else RAIL_TILE_NORMAL, bits)
        elif p["kind"] == "depot":
            out[at] = (RAILWAY, RAIL_TILE_DEPOT, 0)
        elif p["kind"] in ("bridge", "tunnel"):
            out[at] = out[(p["x2"], p["y2"])] = (TUNNELBRIDGE, 0, 0)
    return out


def rail_tiles(b: Bridge, x: int, y: int, w: int, h: int) -> dict[tuple[int, int], tuple]:
    """The railway of a map area, as expected_tiles gives it."""
    data = b.tiles(x, y, w, h)
    out = {}
    for i, tile_type in enumerate(data["type"]):
        if tile_type == RAILWAY:
            out[(i % w, i // w)] = (RAILWAY, data["sub"][i], data["bits"][i])
        elif tile_type == TUNNELBRIDGE:
            out[(i % w, i // w)] = (TUNNELBRIDGE, 0, 0)
    return out


# ---- the map ----

def flat_areas(gmap: GameMap, w: int, h: int, count: int, margin: int = 2,
               avoid: list[tuple[int, int, int, int]] | None = None) -> list[tuple[int, int]]:
    """North corners of flat, free areas of w x h tiles that touch neither each other nor the areas (x, y, w, h) to avoid."""
    found: list[tuple[int, int]] = []
    taken = list(avoid or [])
    for y in range(12, gmap.sy - h - 12, 2):
        for x in range(12, gmap.sx - w - 12, 2):
            if any(x < tx + tw + margin and tx < x + w + margin and y < ty + th + margin and ty < y + h + margin for tx, ty, tw, th in taken):
                continue
            level = gmap.height[gmap.tile(x, y)]
            if all(gmap.is_free(tx, ty, flat=True) and gmap.height[gmap.tile(tx, ty)] == level
                   for ty in range(y - 1, y + h + 1) for tx in range(x - 1, x + w + 1)):
                found.append((x, y))
                taken.append((x, y, w, h))
                if len(found) == count:
                    return found
    raise RuntimeError(f"only {len(found)} flat areas of {w} x {h} on this map, {count} needed")


SAMPLE_SIZE = (7, 6)


def build_sample(b: Bridge, gmap: GameMap, ax: int, ay: int) -> dict:
    """
    Build a small railway with every kind of piece on flat land, with ordinary build commands, and return what a copy of
    its 7 x 6 area has to hold (the directions of the signals are left out: "dirs" is None).

        y=0  . . . . . . U        U: upper and lower track on one tile, a path signal on the upper one
        y=1  . . D . . . .        D: depot with its exit to the south-east
        y=2  X S X P X R .        X: track along X, S: two-way block semaphore, P: one-way path signal, R: curve
        y=3  . . . . . Y .        Y: track along Y
        y=4  B = = B . Y .        B = = B: bridge along X
        y=5  . . . . . . .
    """
    def cmd(name: str, x: int, y: int, *fields) -> None:
        res = b.docmd(name, gmap.tile(ax + x, ay + y), *fields)
        if not res["success"]:
            raise RuntimeError(f"{name} at {x},{y} of the sample failed: {res.get('error')}")

    pieces = []

    def track(x: int, y: int, t: int) -> None:
        cmd("BuildSingleRail", x, y, 0, t, 0)
        pieces.append({"kind": "track", "x": x, "y": y, "railtype": "RAIL", "track": t})

    def signal(x: int, y: int, t: int, sigtype: int, variant: int) -> None:
        cmd("BuildSingleSignal", x, y, t, sigtype, variant, 0, 1, 0, 0, 0, 0)
        pieces.append({"kind": "signal", "x": x, "y": y, "railtype": "RAIL", "track": t, "type": sigtype, "variant": variant,
                       "style": 0, "dirs": None})

    for x in range(5):
        track(x, 2, 0)
    track(5, 2, 5)
    track(5, 3, 1)
    track(5, 4, 1)
    track(6, 0, 2)
    track(6, 0, 3)
    signal(1, 2, 0, SIGTYPE_BLOCK, SIG_SEMAPHORE)
    signal(3, 2, 0, SIGTYPE_PBS_ONEWAY, SIG_ELECTRIC)
    signal(6, 0, 2, SIGTYPE_PBS, SIG_ELECTRIC)
    cmd("BuildTrainDepot", 2, 1, 0, SE)
    pieces.append({"kind": "depot", "x": 2, "y": 1, "railtype": "RAIL", "dir": SE})
    cmd("BuildBridge", 3, 4, gmap.tile(ax, ay + 4), TRANSPORT_RAIL, 0, 0, 0)
    pieces.append({"kind": "bridge", "x": 0, "y": 4, "railtype": "RAIL", "x2": 3, "y2": 4, "bridge_type": 0})
    return {"w": SAMPLE_SIZE[0], "h": SAMPLE_SIZE[1], "pieces": pieces}


def without_signal_dirs(clip: dict) -> set:
    return {tuple((k, None if k == "dirs" else v) for k, v in p) for p in clip["pieces"]}


# ---- the tools ----

def settle(b: Bridge) -> None:
    """Let the game take the input: in lockstep it only runs when stepped."""
    if b.info().get("lockstep"):
        b.step(2)
    b.wait_frames(3)


def toolbar(b: Bridge) -> dict | None:
    found = b.find_windows(TOOLBAR)
    return found[0] if found else None


def open_toolbar(b: Bridge, railtype: int = 0) -> dict:
    b.call("show", "rail_toolbar", railtype)
    settle(b)
    return toolbar(b)


def widget_rect(b: Bridge, cls: str, number: int, index: int) -> dict:
    return next(w for w in b.widgets(cls, number)["widgets"] if w.get("index") == index)


def look_at(b: Bridge, gmap: GameMap, x: int, y: int, w: int, h: int) -> None:
    """Scroll the map so that an area is on the screen below the windows of the tools."""
    shift = 4 if w + h <= 16 else 1   # a large area needs the whole screen
    b.console(f"scrollto {gmap.tile(max(x + w // 2 - shift, 1), max(y + h // 2 - shift, 1))}")
    # The map scrolls there smoothly: wait until it stands still.
    last = None
    for _ in range(200):
        settle(b)
        now = b.tile_screen(x, y)
        if now == last:
            return
        last = now
    raise RuntimeError(f"the map keeps scrolling to {x},{y}")


def tile_point(b: Bridge, x: int, y: int) -> tuple[int, int]:
    """The screen position of the middle of a tile, which has to be on the map and not under a window."""
    pt = b.tile_screen(x, y)
    for w in b.windows():
        if w["class_name"] != "MainWindow" and w["left"] <= pt["x"] < w["left"] + w["width"] and w["top"] <= pt["y"] < w["top"] + w["height"]:
            raise RuntimeError(f"tile {x},{y} is under the window {w['class_name']}")
    hit = b.screen_tile(pt["x"], pt["y"])
    if hit is None or (hit["tx"], hit["ty"]) != (x, y):
        raise RuntimeError(f"tile {x},{y} is not on the screen at {pt}: {hit}")
    return pt["x"], pt["y"]


def copy_area(b: Bridge, gmap: GameMap, x: int, y: int, w: int, h: int, hotkey: bool = False) -> dict | None:
    """Copy an area with the copy tool of the rail toolbar, by dragging over the map. Returns the clipboard."""
    number = toolbar(b)["number"]
    look_at(b, gmap, x, y, w, h)
    if hotkey:
        b.key("c", "shift")
    else:
        b.click_widget(TOOLBAR, number, rat("WID_RAT_COPY"))
    settle(b)
    x1, y1 = tile_point(b, x, y)
    x2, y2 = tile_point(b, x + w - 1, y + h - 1)
    b.move(x1, y1)
    settle(b)
    # In small steps: the tooltip with the size of the selection hangs below the pointer, and a pointer that jumps
    # onto it is not over the map.
    b.drag(x1, y1, x2, y2, max(10, (abs(x2 - x1) + abs(y2 - y1)) // 6))
    settle(b)
    return clipboard(b)


def start_paste(b: Bridge) -> None:
    """Select the paste tool, unless it is selected already."""
    if not b.find_windows(PASTE):
        b.click_widget(TOOLBAR, toolbar(b)["number"], rat("WID_RAT_PASTE"))
        settle(b)


def transform(b: Bridge, how: str, hotkey: bool = False) -> None:
    if hotkey:
        b.key(TRANSFORM_KEYS[how])
    else:
        b.click_widget(PASTE, 0, rpt(TRANSFORM_WIDGETS[how]))
    settle(b)


def paste_cursor(clip: dict, x: int, y: int) -> tuple[int, int]:
    """The tile to point at to paste a clipboard with its north corner at x, y: the middle of the area."""
    return x + clip["w"] // 2, y + clip["h"] // 2


def point_paste(b: Bridge, gmap: GameMap, clip: dict, x: int, y: int) -> tuple[int, int]:
    """Point the paste tool at the map so that the clipboard's north corner is at x, y. Returns the screen position."""
    look_at(b, gmap, x, y, clip["w"], clip["h"])
    pt = tile_point(b, *paste_cursor(clip, x, y))
    b.move(*pt)
    settle(b)
    return pt


def wait_paste(b: Bridge, timeout: float = 120.0) -> dict:
    """Wait for the paste to end, and return the state."""
    if b.info().get("lockstep"):
        for _ in range(2000):
            if not state(b)["running"]:
                break
            b.step(1)
    else:
        b.wait_until(lambda b: not state(b)["running"], timeout=timeout, interval=0.05, what="the paste to end")
    return state(b)


def paste_at(b: Bridge, gmap: GameMap, clip: dict, x: int, y: int) -> dict:
    """Paste the clipboard with its north corner at x, y, and return the state once the paste has ended."""
    pt = point_paste(b, gmap, clip, x, y)
    b.click(*pt)
    settle(b)
    return wait_paste(b)


# ---- presets ----

def open_presets(b: Bridge) -> dict:
    if not b.find_windows(PRESETS):
        b.call("show", "rail_presets")
        settle(b)
    return presets_window(b)


def save_preset(b: Bridge, name: str, scope: str) -> dict:
    """Save the clipboard as a preset with the buttons of the presets window; scope is "global" or "game"."""
    open_presets(b)
    b.click_widget(PRESETS, 0, rpp("WID_RPP_SAVE_GLOBAL" if scope == "global" else "WID_RPP_SAVE_GAME"))
    settle(b)
    if not b.find_windows("QueryString"):
        raise RuntimeError("saving a preset does not ask for its name")
    b.text(name)
    b.key("enter")
    settle(b)
    return presets_window(b)


def select_preset(b: Bridge, name: str, scope: str) -> dict:
    """Click the row of a preset in the list."""
    win = open_presets(b)
    row = next(i for i, r in enumerate(win["rows"]) if r[0] == name and r[1] == scope)
    rect = widget_rect(b, PRESETS, 0, rpp("WID_RPP_LIST"))
    b.click(rect["x"] + rect["width"] // 2, rect["y"] + row * win["line_height"] + win["line_height"] // 2 + 1)
    settle(b)
    return presets_window(b)


def preset_names(b: Bridge) -> list[tuple[str, str]]:
    return [(r[0], r[1]) for r in open_presets(b)["rows"]]
