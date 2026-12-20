"""
Helpers of the rail blueprint scenarios (copy and paste of railways, the library of blueprints): building a sample
railway with normal commands, driving the copy and paste tools and the library window like a player, and reading what
the game copied (``rail_capture``) and what the paste queue did (watch ``rail_blueprint.paste``).
"""

from __future__ import annotations

import time

from custom_colour import widget
from transport import GameMap
from vehicle_list import click_dropdown_item, dropdown_items

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "quantity_sea_lakes": 0, "number_towns": 1, "industry_density": 1, "max_no_competitors": 0,
                   "vehicle_breakdowns": 0},
}

TOOLBAR = "BuildToolbar"
PASTE = "RailPaste"
LIBRARY = "RailBlueprints"

# RailBlueprintItemType
TRACK, SIGNAL, DEPOT, BRIDGE, TUNNEL = range(5)
# Track
TRACK_X, TRACK_Y, TRACK_UPPER, TRACK_LOWER, TRACK_LEFT, TRACK_RIGHT = range(6)
# DiagDirection
NE, SE, SW, NW = range(4)
# SignalType / SignalVariant
SIG_BLOCK, SIG_ENTRY, SIG_EXIT, SIG_COMBO, SIG_PATH, SIG_PATH_ONE_WAY = range(6)
SIG_ELECTRIC, SIG_SEMAPHORE = range(2)
# RailPasteState
IDLE, RUNNING, FINISHED, NO_MONEY, CANCELLED, ABORTED = range(6)
# RailBlueprintScope: also the order of the scope buttons
SCOPE_ALL, SCOPE_GLOBAL, SCOPE_GAME = range(3)
# RailBlueprintSort
SORT_NAME, SORT_DATE, SORT_SIZE = range(3)
# Results of the folder drop down lists of the library
FOLDER_ALL, FOLDER_NONE, FOLDER_NEW = -2, -4, -3
SLOPE_ELEVATED = 15
TRANSPORT_RAIL = 0

PRESET_FILE = "rail_blueprints.txt"

_ROTATE_TRACK = {TRACK_X: TRACK_Y, TRACK_Y: TRACK_X, TRACK_UPPER: TRACK_RIGHT, TRACK_RIGHT: TRACK_LOWER, TRACK_LOWER: TRACK_LEFT,
                 TRACK_LEFT: TRACK_UPPER}
# Tracks whose first direction becomes the second direction of the turned track.
_SWAPS_DIRECTION = {TRACK_Y, TRACK_LEFT, TRACK_RIGHT}
_STEP = {NE: (-1, 0), SE: (0, 1), SW: (1, 0), NW: (0, -1)}


def rat(name: str) -> int:
    return widget("rail_widget.h", "enum RailToolbarWidgets", name)


def rp(name: str) -> int:
    return widget("rail_widget.h", "enum RailPasteWidgets", name)


def rbl(name: str) -> int:
    return widget("rail_widget.h", "enum RailBlueprintLibraryWidgets", name)


# ---- what was copied ----

def item_key(item: dict) -> tuple:
    return (item["type"], item["x"], item["y"], item["dir"], item["length"], item["railtype"], item["sig_type"], item["sig_variant"],
            item["sig_dirs"], item["bridge_type"])


def items_of(capture: dict) -> list[tuple]:
    return sorted(item_key(i) for i in capture["items"])


def capture(b, x: int, y: int, w: int, h: int) -> dict:
    """What the copy tool takes from an area: {"w", "h", "pieces", "items", "text"}, trimmed to the railway in it."""
    return b.call("rail_capture", x, y, w, h)


def rotate_items(items: list[dict], width: int, height: int, turns: int = 1) -> tuple[list[dict], int, int]:
    """
    A blueprint turned by quarter turns clockwise, worked out here and not by the game. On the map +x is to the south
    west and +y to the south east, so a clockwise turn takes a tile (x, y) to (y, width - 1 - x).
    """
    for _ in range(turns % 4):
        out = []
        for it in items:
            n = dict(it)
            n["x"], n["y"] = it["y"], width - 1 - it["x"]
            if it["type"] in (TRACK, SIGNAL):
                n["dir"] = _ROTATE_TRACK[it["dir"]]
                if it["type"] == SIGNAL and it["dir"] in _SWAPS_DIRECTION and it["sig_dirs"] in (1, 2):
                    n["sig_dirs"] = 3 - it["sig_dirs"]
            else:
                n["dir"] = (it["dir"] + 1) & 3
            out.append(n)
        items, width, height = out, height, width
    return items, width, height


def span_end(item: dict) -> tuple[int, int]:
    dx, dy = _STEP[item["dir"]]
    return item["x"] + dx * item["length"], item["y"] + dy * item["length"]


def canonical(items: list[dict]) -> list[tuple]:
    """Items in a form that does not depend on which end of a bridge or tunnel is called its start."""
    out = []
    for it in items:
        if it["type"] in (BRIDGE, TUNNEL):
            ends = sorted([(it["x"], it["y"]), span_end(it)])
            out.append((it["type"], ends[0], ends[1], it["railtype"], it["bridge_type"] if it["type"] == BRIDGE else 0))
        else:
            out.append(item_key(it))
    return sorted(out)


# ---- land and a sample railway ----

def flat_areas(b, w: int, h: int, count: int, gap: int = 3, margin: int = 6) -> list[tuple[int, int]]:
    """North corners of free flat areas of w x h tiles, of the same height and apart from each other."""
    gmap = GameMap.fetch(b)
    found: list[tuple[int, int]] = []
    height = None
    for y in range(margin, gmap.sy - margin - h, 2):
        for x in range(margin, gmap.sx - margin - w, 2):
            if any(abs(x - fx) < w + gap and abs(y - fy) < h + gap for fx, fy in found):
                continue
            if not all(gmap.is_free(x + dx, y + dy, flat=True) for dy in range(-1, h + 1) for dx in range(-1, w + 1)):
                continue
            z = gmap.height[gmap.tile(x, y)]
            if height is not None and z != height:
                continue
            height = z
            found.append((x, y))
            if len(found) == count:
                return found
    raise RuntimeError(f"only {len(found)} of {count} flat areas of {w}x{h} tiles on this map")


class Site:
    """Builds with normal commands at an offset on the map."""

    def __init__(self, b, x: int, y: int):
        self.b, self.x, self.y = b, x, y
        self.mx = b.info()["map"]["x"]

    def tile(self, dx: int, dy: int) -> int:
        return (self.y + dy) * self.mx + self.x + dx

    def cmd(self, name: str, dx: int, dy: int, *fields) -> dict:
        res = self.b.docmd(name, self.tile(dx, dy), *fields)
        if not res["success"]:
            raise RuntimeError(f"{name} at {dx},{dy} failed: {res.get('error')}")
        return res

    def track(self, dx: int, dy: int, track: int, railtype: int = 0) -> None:
        self.cmd("BuildSingleRail", dx, dy, railtype, track, 0)

    def signal(self, dx: int, dy: int, track: int, sig_type: int = SIG_PATH, variant: int = SIG_ELECTRIC, clicks: int = 1) -> None:
        """A signal; every further 'click' on it cycles its direction like a click of the signal tool does."""
        for _ in range(clicks):
            # track, type, variant, style, spacing, flags, cycle start, cycle stop, signals to copy
            self.cmd("BuildSingleSignal", dx, dy, track, sig_type, variant, 0, 0, 0, 0, 0, 0)

    def depot(self, dx: int, dy: int, direction: int, railtype: int = 0) -> None:
        self.cmd("BuildTrainDepot", dx, dy, railtype, direction)

    def bridge(self, dx1: int, dy1: int, dx2: int, dy2: int, bridge_type: int = 0, railtype: int = 0) -> None:
        self.cmd("BuildBridge", dx2, dy2, self.tile(dx1, dy1), TRANSPORT_RAIL, bridge_type, railtype, 0)

    def hill(self, dx: int, dy: int) -> None:
        """Raise one tile by one level: the tiles around it become slopes a tunnel can start in."""
        self.cmd("TerraformLand", dx, dy, SLOPE_ELEVATED, True)

    def tunnel(self, dx: int, dy: int, railtype: int = 0) -> None:
        self.cmd("BuildTunnel", dx, dy, TRANSPORT_RAIL, railtype)


SAMPLE_SIZE = (8, 6)


def build_sample(b, x: int, y: int) -> None:
    """
    A railway of 8 x 6 tiles with one of everything a copy takes: straight track with signals of several kinds, a
    curve, two tracks on one tile with a signal each, a junction, two depots and a bridge.
    """
    s = Site(b, x, y)
    for dx in range(0, 6):
        s.track(dx, 0, TRACK_X)
    s.track(6, 0, TRACK_RIGHT)                      # the curve from the line along X to the line along Y
    for dy in range(1, 4):
        s.track(6, dy, TRACK_Y)
    s.depot(6, 4, NW)
    s.track(5, 0, TRACK_LOWER)                      # a junction: a branch to the south
    s.track(5, 1, TRACK_UPPER)
    s.track(4, 1, TRACK_X)
    s.depot(3, 1, SW)
    s.track(1, 2, TRACK_UPPER)                      # two tracks on one tile
    s.track(1, 2, TRACK_LOWER)
    s.track(7, 5, TRACK_LEFT)
    s.bridge(0, 4, 3, 4)
    s.track(4, 4, TRACK_X)

    s.signal(1, 0, TRACK_X, SIG_PATH_ONE_WAY)                     # one way
    s.signal(3, 0, TRACK_X, SIG_PATH_ONE_WAY, clicks=2)           # the other way
    s.signal(2, 0, TRACK_X, SIG_BLOCK, SIG_SEMAPHORE)             # both ways
    s.signal(6, 2, TRACK_Y, SIG_ENTRY, clicks=2)
    s.signal(6, 3, TRACK_Y, SIG_EXIT, SIG_SEMAPHORE, clicks=3)
    s.signal(1, 2, TRACK_UPPER, SIG_PATH)
    s.signal(1, 2, TRACK_LOWER, SIG_PATH_ONE_WAY, clicks=2)
    s.signal(7, 5, TRACK_LEFT, SIG_COMBO, clicks=2)
    s.signal(4, 4, TRACK_X, SIG_PATH)


# ---- the tools ----

def open_toolbar(b) -> None:
    if not b.find_windows(TOOLBAR):
        b.key("a")
        b.wait_frames(3)
        # 'A' also starts the autorail tool: stop it, a click on the map would build.
        b.click_widget(TOOLBAR, 0, rat("WID_RAT_AUTORAIL"))
        b.wait_frames(2)


def screen_of(b, x: int, y: int) -> tuple[int, int]:
    pos = b.tile_screen(x, y)
    return pos["x"], pos["y"]


def look_at(b, x: int, y: int) -> None:
    """
    Scroll so that a tile is in the lower left part of the screen: the toolbar, the paste window and the library open
    in the middle and on the right, and a click or a drag on the map must not land on them.
    """
    m = b.info()["map"]
    cx, cy = min(max(x - 8, 1), m["x"] - 2), min(max(y + 3, 1), m["y"] - 2)
    b.console(f"scrollto instant {cy * m['x'] + cx}")
    b.wait_frames(3)


def lowered(b, cls: str, wid: int, number: int = 0) -> bool:
    return any(w.get("index") == wid and w.get("lowered") for w in b.widgets(cls, number)["widgets"])


def disabled(b, cls: str, wid: int, number: int = 0) -> bool:
    return any(w.get("index") == wid and w.get("disabled") for w in b.widgets(cls, number)["widgets"])


def copy_area(b, x: int, y: int, w: int, h: int) -> None:
    """Copy with the tool of the rail toolbar: click the button and drag over the area."""
    open_toolbar(b)
    look_at(b, x + w // 2, y + h // 2)
    b.click_widget(TOOLBAR, 0, rat("WID_RAT_COPY"))
    b.wait_frames(2)
    x1, y1 = screen_of(b, x, y)
    x2, y2 = screen_of(b, x + w - 1, y + h - 1)
    b.drag(x1, y1, x2, y2, 12)
    b.wait_frames(3)


def clipboard(b) -> dict:
    w, h, pieces, rotation, preset, text = b.get("rail_blueprint.clipboard")["rail_blueprint.clipboard"].split("|", 5)
    return {"w": int(w), "h": int(h), "pieces": int(pieces), "rotation": int(rotation), "preset": int(preset), "text": text}


def paste_status(b) -> dict:
    names = ("state", "total", "done", "built", "skipped", "failed", "in_flight", "max_in_flight", "sent", "steps", "paused")
    return dict(zip(names, (int(v) for v in b.get("rail_blueprint.paste")["rail_blueprint.paste"].split("|"))))


def start_paste_tool(b) -> None:
    open_toolbar(b)
    if not b.find_windows(PASTE):
        b.click_widget(TOOLBAR, 0, rat("WID_RAT_PASTE"))
        b.wait_frames(3)


def click_tile(b, x: int, y: int) -> None:
    sx, sy = screen_of(b, x, y)
    b.move(sx, sy)
    b.wait_frames(2)
    b.click(sx, sy)
    b.wait_frames(2)


def wait_paste(b, timeout: float = 120.0, lockstep: bool = True) -> dict:
    """Wait until the paste queue is done; in lockstep the game is stepped meanwhile."""
    deadline = time.monotonic() + timeout
    while True:
        status = paste_status(b)
        if status["state"] != RUNNING:
            return status
        if time.monotonic() > deadline:
            raise RuntimeError(f"paste still running after {timeout} s: {status}")
        if lockstep:
            b.step(1)
        else:
            time.sleep(0.05)


def paste_at(b, x: int, y: int, lockstep: bool = True, look: bool = True) -> dict:
    """Paste the clipboard with its north corner at a tile, like a click with the paste tool, and wait for the end."""
    start_paste_tool(b)
    if look:
        cb = clipboard(b)
        look_at(b, x + cb["w"] // 2, y + cb["h"] // 2)
    click_tile(b, x, y)
    return wait_paste(b, lockstep=lockstep)


def message(b) -> tuple[int, str]:
    """Number of messages the feature has shown so far, and the text of the last one."""
    count, text = b.get("rail_blueprint.message")["rail_blueprint.message"].split("|", 1)
    return int(count), text


def close_messages(b) -> int:
    """Close the message windows, returns how many there were."""
    windows = b.find_windows("ErrorMessage")
    for w in windows:
        b.close_window("ErrorMessage", w["number"])
    b.wait_frames(2)
    return len(windows)


# ---- the library window ----

def open_library(b) -> None:
    if not b.find_windows(LIBRARY):
        open_toolbar(b)
        b.click_widget(TOOLBAR, 0, rat("WID_RAT_BLUEPRINTS"))
        b.wait_frames(3)


def library(b) -> dict:
    """What the library window shows: scope, sort, folder filter, selected preset and the ids listed, in order."""
    raw = b.get("rail_blueprint.library")["rail_blueprint.library"]
    if not raw:
        return {}
    scope, sort, desc, folder, selected, exported, ids = raw.split("|", 6)
    return {"scope": int(scope), "sort": int(sort), "descending": desc == "1", "folder": folder, "selected": int(selected),
            "exported": exported == "1", "ids": [int(i) for i in ids.split(",") if i]}


def presets(b) -> dict[int, dict]:
    """Every preset of the file, of every game: id -> {"name", "folder", "game", "w", "h", "pieces"}."""
    out = {}
    for entry in filter(None, b.get("rail_blueprint.presets")["rail_blueprint.presets"].split(";")):
        pid, name, folder, game, w, h, pieces = entry.split("|")
        out[int(pid)] = {"name": name, "folder": folder, "game": game, "w": int(w), "h": int(h), "pieces": int(pieces)}
    return out


def listed(b) -> list[str]:
    """Names of the presets the library lists, in order."""
    all_presets = presets(b)
    return [all_presets[i]["name"] for i in library(b)["ids"]]


def preset_id(b, name: str, game: str | None = None) -> int:
    ids = [i for i, p in presets(b).items() if p["name"] == name and (game is None or p["game"] == game)]
    if len(ids) != 1:
        raise RuntimeError(f"{len(ids)} presets named '{name}'")
    return ids[0]


def widget_rect(b, cls: str, wid: int, number: int = 0) -> dict:
    return next(w for w in b.widgets(cls, number)["widgets"] if w.get("index") == wid)


def row_position(b, pid: int) -> tuple[int, int]:
    """Screen position of the row of a preset in the list of the library."""
    lib = library(b)
    row = lib["ids"].index(pid)
    lst = widget_rect(b, LIBRARY, rbl("WID_RBL_LIST"))
    scroll = widget_rect(b, LIBRARY, rbl("WID_RBL_SCROLLBAR"))["scroll"]
    line = (lst["height"] - 4) // max(1, scroll["capacity"])
    return lst["x"] + lst["width"] // 3, lst["y"] + 2 + line * (row - scroll["position"]) + line // 2


def close_tooltip(b) -> None:
    """A tool tip takes the click that closes it: get rid of it before clicking where it may be."""
    for w in b.find_windows("ToolTips"):
        b.close_window("ToolTips", w["number"])
    b.wait_frames(1)


def select(b, pid: int) -> None:
    close_tooltip(b)
    x, y = row_position(b, pid)
    b.click(x, y)
    b.wait_frames(2)


def double_click(b, pid: int) -> None:
    close_tooltip(b)
    x, y = row_position(b, pid)
    b.click(x, y)
    b.click(x, y)
    b.wait_frames(3)


def click(b, name: str) -> None:
    b.click_widget(LIBRARY, 0, rbl(name))
    b.wait_frames(3)


def type_text(b, text: str, clear: int = 60) -> None:
    """Replace the text of the open query window and confirm."""
    for _ in range(clear):
        b.key("backspace")
    b.text(text)
    b.key("enter")
    b.wait_frames(3)


def save_clipboard(b, name: str, this_game: bool) -> int:
    """'Save clipboard' of the library: pick where, type the name. Returns the id of the new preset."""
    before = set(presets(b))
    click(b, "WID_RBL_SAVE")
    click_dropdown_item(b, 1 if this_game else 0)
    type_text(b, name)
    new = set(presets(b)) - before
    if len(new) != 1:
        raise RuntimeError(f"saving '{name}' made {len(new)} presets")
    return new.pop()


def pick(b, button: str, result: int) -> None:
    """Open the drop down list of a button of the library and pick an item."""
    click(b, button)
    click_dropdown_item(b, result)


def folder_result(b, button: str, folder: str) -> int:
    """Result of a folder in the open folder drop down list: the folders are listed by name."""
    folders = sorted({p["folder"] for p in presets(b).values() if p["folder"] and p["game"] in ("0" * 16, game_key(b))}, key=str.lower)
    return folders.index(folder)


def game_key(b) -> str:
    return b.get("rail_blueprint.game_key")["rail_blueprint.game_key"]


def set_filter(b, text: str) -> None:
    lib = widget_rect(b, LIBRARY, rbl("WID_RBL_FILTER"))
    b.click(lib["x"] + lib["width"] // 2, lib["y"] + lib["height"] // 2)
    b.wait_frames(2)
    for _ in range(40):
        b.key("backspace")
    if text:
        b.text(text)
    b.wait_frames(3)


__all__ = [name for name in dir() if not name.startswith("_")] + ["dropdown_items"]
