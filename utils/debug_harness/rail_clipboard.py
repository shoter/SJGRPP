"""
Helpers for the scenarios of railway copy and paste: build a layout with game commands and know which clipboard
pieces it must give, drive the Copy and Paste tools of the rail toolbar with the mouse, and read the state of the
clipboard, the paste and the presets from the game (watches `rail_clipboard.state` and `rail_clipboard.pieces`).
"""

from __future__ import annotations

import json
import re

from ottd import parse_enum

TRACK_X, TRACK_Y, TRACK_UPPER, TRACK_LOWER, TRACK_LEFT, TRACK_RIGHT = range(6)
DIR_NE, DIR_SE, DIR_SW, DIR_NW = range(4)
SIG_BLOCK, SIG_ENTRY, SIG_EXIT, SIG_COMBO, SIG_PATH, SIG_PATH_ONE_WAY = range(6)
ELECTRIC, SEMAPHORE = 0, 1
TRANSPORT_RAIL = 0
RAILTYPE_RAIL = 0
SLOPE_N = 8
# Bits of the two signals of a track in the map, see _signal_on_track.
SIGNALS_ON_TRACK = {TRACK_X: 0xC, TRACK_Y: 0xC, TRACK_UPPER: 0xC, TRACK_LOWER: 0x3, TRACK_LEFT: 0xC, TRACK_RIGHT: 0x3}
BRIDGE_SIGNALS_ENTRANCE, BRIDGE_SIGNALS_EXIT, BRIDGE_SIGNALS_BIDI = 1, 2, 3

TOOLBAR = "BuildToolbar"
CLIPBOARD = "RailClipboard"


def rat(name: str) -> int:
    return parse_enum("widgets/rail_widget.h", "enum RailToolbarWidgets")[name]


def rcb(name: str) -> int:
    return parse_enum("widgets/rail_widget.h", "enum RailClipboardWidgets")[name]


def tile_types() -> dict[str, int]:
    """TileType of tile_type.h."""
    names = ["Clear", "Railway", "Road", "House", "Trees", "Station", "Water", "Void", "Industry", "TunnelBridge", "Object"]
    return {name: i for i, name in enumerate(names)}


def state(b) -> dict:
    """The clipboard, the running (or last) paste and the preset names, from the watch `rail_clipboard.state`."""
    text = b.get("rail_clipboard.state")["rail_clipboard.state"]
    out: dict = {}
    for section in ("clipboard", "paste"):
        part = re.search(section + r": ([^;]*)", text)[1]
        out[section] = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", part)}
    size = re.search(r"clipboard: (\d+)x(\d+)", text)
    out["clipboard"]["width"], out["clipboard"]["height"] = int(size[1]), int(size[2])
    out["game_id"] = int(re.search(r"game_id=(\d+)", text)[1])
    for scope in ("global", "game"):
        names = re.search(scope + r"=\[([^\]]*)\]", text)[1]
        out[scope] = names.split("|") if names else []
    return out


def sort_pieces(pieces: list[dict]) -> list[dict]:
    return sorted(pieces, key=lambda p: (p["y"], p["x"], p["type"], p.get("track", 0)))


def pieces(b) -> list[dict]:
    """The pieces in the clipboard, as they are written to the presets file, in a fixed order."""
    return sort_pieces(json.loads(b.get("rail_clipboard.pieces")["rail_clipboard.pieces"]))


def map_size(b) -> int:
    return b.info()["map"]["x"]


def find_flat(b, w: int, h: int, count: int, gap: int = 4) -> list[tuple[int, int]]:
    """Find `count` flat areas of w x h tiles of bare land or trees, not touching each other: [(x, y)] of their northern corners."""
    types = tile_types()
    usable = {types["Clear"], types["Trees"]}
    mx = map_size(b)
    t = b.tiles()
    ok = [t["type"][i] in usable and t["slope"][i] == 0 and t["height"][i] > 0 for i in range(mx * mx)]
    # run[i]: number of usable tiles from i towards +x.
    run = [0] * (mx * mx)
    for y in range(mx):
        n = 0
        for x in range(mx - 1, -1, -1):
            n = n + 1 if ok[y * mx + x] else 0
            run[y * mx + x] = n
    found: list[tuple[int, int]] = []
    fw, fh = w + 2, h + 2   # a border of flat land around, so the slopes of a hill built inside stay inside
    for y in range(2, mx - fh - 2):
        x = 2
        while x < mx - fw - 2:
            if all(run[(y + dy) * mx + x] >= fw for dy in range(fh)) and \
                    all(abs(x - fx) >= fw + gap or abs(y - fy) >= fh + gap for fx, fy in found):
                found.append((x, y))
                if len(found) == count:
                    return [(fx + 1, fy + 1) for fx, fy in found]
                x += fw + gap
            else:
                x += 1
    raise RuntimeError(f"only {len(found)} of {count} flat areas of {w}x{h} tiles found")


class Layout:
    """Builds railways with game commands at an origin, and collects the clipboard pieces a copy of them must give."""

    def __init__(self, ctx, b, x: int, y: int, what: str = "layout"):
        self.ctx, self.b, self.x, self.y, self.what = ctx, b, x, y, what
        self.mx = map_size(b)
        self.expected: list[dict] = []

    def tile(self, dx: int, dy: int) -> int:
        return (self.y + dy) * self.mx + self.x + dx

    def cmd(self, name: str, tile: int, *fields, note: str = "") -> dict:
        res = self.b.docmd(name, tile, *fields)
        if not res["success"]:
            self.ctx.check(False, f"{self.what}: {name} {note or fields} at {tile % self.mx},{tile // self.mx}: {res.get('error')}")
        return res

    def track(self, dx: int, dy: int, track: int, expect: bool = True) -> None:
        self.cmd("BuildSingleRail", self.tile(dx, dy), RAILTYPE_RAIL, track, 0)
        if expect:
            self.expected.append({"type": "track", "x": dx, "y": dy, "track": track, "railtype": "RAIL"})

    def line_x(self, dx: int, dy: int, length: int) -> None:
        for i in range(length):
            self.track(dx + i, dy, TRACK_X)

    def line_y(self, dx: int, dy: int, length: int) -> None:
        for i in range(length):
            self.track(dx, dy + i, TRACK_Y)

    def signal(self, dx: int, dy: int, track: int, sigtype: int, variant: int, signals: int) -> None:
        """`signals`: the present signals of the track, a subset of SIGNALS_ON_TRACK[track]."""
        self.cmd("BuildSingleSignal", self.tile(dx, dy), track, sigtype, variant, 0, 0, 0, 0, 0, signals)
        self.expected.append({"type": "signal", "x": dx, "y": dy, "track": track, "signal_type": sigtype,
                              "signal_variant": variant, "signal_style": 0, "signals": signals})

    def depot(self, dx: int, dy: int, direction: int) -> None:
        self.cmd("BuildTrainDepot", self.tile(dx, dy), RAILTYPE_RAIL, direction)
        self.expected.append({"type": "depot", "x": dx, "y": dy, "dir": direction, "railtype": "RAIL"})

    def bridge_x(self, dx: int, dy: int, length: int, bridge_type: int = 0) -> None:
        """A bridge along the X axis over `length` tiles, heads included."""
        self.cmd("BuildBridge", self.tile(dx + length - 1, dy), self.tile(dx, dy), TRANSPORT_RAIL, bridge_type, RAILTYPE_RAIL, 0)
        self.expected.append({"type": "bridge", "x": dx, "y": dy, "x2": dx + length - 1, "y2": dy,
                              "bridge_type": bridge_type, "railtype": "RAIL"})

    def bridge_signals(self, dx: int, dy: int, spacing: int, path: bool, variant: int) -> None:
        """One-way signals on the bridge or tunnel which starts at dx,dy and goes towards +x, with the entrance there."""
        # On a bridge without signals the command makes the clicked end the entrance.
        sigtype = SIG_PATH_ONE_WAY if path else SIG_BLOCK
        self.cmd("BuildSingleSignal", self.tile(dx, dy), TRACK_X, sigtype, variant, 0, spacing, 0, 0, 0, 0)
        self.expected.append({"type": "bridge_signal", "x": dx, "y": dy, "dir": DIR_SW, "signal_type": 1 if path else 0,
                              "signal_variant": variant, "signal_style": 0, "signals": BRIDGE_SIGNALS_ENTRANCE, "spacing": spacing})

    def hill_x(self, dx: int, dy: int, length: int) -> None:
        """Raise a ridge so that a tunnel fits from dx,dy to dx+length,dy."""
        for vy in (dy, dy + 1):
            for vx in range(dx + 1, dx + length + 1):
                self.cmd("TerraformLand", self.tile(vx, vy), SLOPE_N, True, note="raise")

    def tunnel_x(self, dx: int, dy: int, length: int) -> None:
        """A tunnel from dx,dy to dx+length,dy; needs hill_x() there."""
        self.cmd("BuildTunnel", self.tile(dx, dy), TRANSPORT_RAIL, RAILTYPE_RAIL)
        self.expected.append({"type": "tunnel", "x": dx, "y": dy, "x2": dx + length, "y2": dy, "railtype": "RAIL"})


def show_toolbar(b) -> None:
    if not b.find_windows(TOOLBAR):
        b.call("show", "rail_toolbar", RAILTYPE_RAIL)
        b.wait_frames(2)


def show_clipboard(b) -> None:
    """Open the clipboard window with the 'Presets' button of the rail toolbar."""
    show_toolbar(b)
    if not b.find_windows(CLIPBOARD):
        b.click_widget(TOOLBAR, 0, rat("WID_RAT_CLIPBOARD"))
        b.wait_frames(2)


def widget_info(b, cls: str, widget: int) -> dict:
    return next(w for w in b.widgets(cls, 0)["widgets"] if w.get("index") == widget)


def look_at(b, x: int, y: int, w: int, h: int) -> None:
    """Scroll the main view to the middle of an area."""
    b.console(f"scrollto instant {(y + h // 2) * map_size(b) + x + w // 2}")
    b.wait_frames(2)


def screen_of(b, x: int, y: int) -> tuple[int, int]:
    p = b.tile_screen(x, y)
    if not p["on_screen"]:
        raise RuntimeError(f"tile {x},{y} is not on the screen")
    return p["x"], p["y"]


def gui_copy(b, x: int, y: int, w: int, h: int) -> None:
    """Copy an area with the Copy tool: press the button, drag from one corner of the area to the opposite one."""
    show_toolbar(b)
    look_at(b, x, y, w, h)
    if not widget_info(b, TOOLBAR, rat("WID_RAT_COPY")).get("lowered"):
        b.click_widget(TOOLBAR, 0, rat("WID_RAT_COPY"))
        b.wait_frames(1)
    x1, y1 = screen_of(b, x, y)
    x2, y2 = screen_of(b, x + w - 1, y + h - 1)
    # Small steps: the tooltip with the size of the area appears below the mouse, and a step which lands on it
    # is a mouse position outside of the map, which ends the drag without an area.
    b.drag(x1, y1, x2, y2, max(10, (abs(x2 - x1) + abs(y2 - y1)) // 4))
    b.wait_frames(2)


def gui_paste_tool(b, x: int, y: int, w: int, h: int) -> tuple[int, int]:
    """Take the Paste tool and hold the mouse over the tile the northern corner goes to. Returns that screen position."""
    show_toolbar(b)
    look_at(b, x, y, w, h)
    if not widget_info(b, TOOLBAR, rat("WID_RAT_PASTE")).get("lowered"):
        b.click_widget(TOOLBAR, 0, rat("WID_RAT_PASTE"))
        b.wait_frames(1)
    px, py = screen_of(b, x, y)
    b.move(px, py)
    b.wait_frames(2)
    return px, py


def gui_paste(b, x: int, y: int, w: int, h: int) -> None:
    """Paste the clipboard with its northern corner on a tile: press the button, click on the tile."""
    px, py = gui_paste_tool(b, x, y, w, h)
    b.click(px, py)
    b.wait_frames(1)


def wait_paste(b, lockstep: bool, timeout_ticks: int = 20000) -> dict:
    """Let the game run until the paste is finished; returns its result."""
    waited = 0
    while state(b)["paste"]["active"]:
        if waited >= timeout_ticks:
            raise RuntimeError(f"paste still not finished after {waited} ticks: {state(b)['paste']}")
        if lockstep:
            b.step(5)
        else:
            b.wait_ticks(5, timeout_ms=30000)
        waited += 5
    return state(b)["paste"]


def rail_tiles(b, x: int, y: int, w: int, h: int) -> dict[tuple[int, int], tuple[int, int, int, int]]:
    """The tiles with railway of an area: {(dx, dy): (type, sub type, track bits, owner)}."""
    types = tile_types()
    rail = {types["Railway"], types["TunnelBridge"]}
    t = b.tiles(x, y, w, h)
    out = {}
    for dy in range(h):
        for dx in range(w):
            i = dy * w + dx
            if t["type"][i] in rail:
                out[(dx, dy)] = (t["type"][i], t["sub"][i], t["bits"][i], t["owner"][i])
    return out


def land(b, x: int, y: int, w: int, h: int) -> list[tuple[int, int]]:
    """Height and slope of every tile of an area."""
    t = b.tiles(x, y, w, h)
    return list(zip(t["height"], t["slope"]))
