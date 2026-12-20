"""
Copy and paste of railways (the 'Rail Duplicator 3000', '?!' button at the end of the rail toolbar).

A layout of track, curves, a junction, signals (one way, two way, path, semaphore), a depot, a bridge, a tunnel and a
signalled bridge is built on prepared land. The scenario copies it with the YOINK button by dragging over the land,
checks the clipboard, pastes it with PLOP! onto land of the same shape and waits for the Grand Paste Derby to finish.
The pasted area must be the same as the source tile by tile (track bits, signals, depot, bridge and tunnel ends) and
no piece may fail. A second paste half over the edge of the map must report the pieces off the map as failed and
nothing else. Presets: the clipboard is saved in the inner orbit (this game) and the outer orbit (every game) of the
Cosmos of Saved Ideas, the presets file is checked, the clipboard is forgotten and a planet is swallowed back into
it. A new game shows only the outer orbit; loading the first game again shows both, so the unique id of the game is
kept by the savegame.
"""

import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import widget  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 7, "map_y": 7, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 1, "max_no_competitors": 0, "industry_density": 0},
    "construction": {"build_on_slopes": "true", "terraform_per_64k_frames": 4194303, "terraform_frame_burst": 4096,
                     "clear_per_64k_frames": 4194303, "clear_frame_burst": 4096},
}

# Size of the copied area and the tile types of the tiles() bridge call.
AREA_W, AREA_H = 14, 10
MP_RAILWAY, MP_TUNNELBRIDGE, MP_CLEAR, MP_TREES = 1, 9, 0, 4
RAIL_TILE_DEPOT = 3
TRACK_X, TRACK_Y, TRACK_UPPER, TRACK_LOWER, TRACK_LEFT, TRACK_RIGHT = range(6)
DIAGDIR_NE, DIAGDIR_SE, DIAGDIR_SW, DIAGDIR_NW = range(4)
SIGTYPE_BLOCK, SIGTYPE_PBS, SIGTYPE_PBS_ONEWAY = 0, 4, 5
SIG_ELECTRIC, SIG_SEMAPHORE = 0, 1
TRANSPORT_RAIL = 0
SLOPE_N = 8
SCG_CURRENT_GROUP = 0
ROAD_X, ROADTYPE_ROAD, INVALID_TOWN = 2 | 8, 0, 0xFFFF
PRESETS_FILE = "rail_copy_paste_presets.txt"
KINDS = ["track", "depot", "bridge", "tunnel", "signal", "bridge_signal"]


def rcp(name: str) -> int:
    return widget("rail_copy_paste_widget.h", "enum RailCopyPasteWidgets", name)


def rpc(name: str) -> int:
    return widget("rail_copy_paste_widget.h", "enum RailPresetCosmosWidgets", name)


def rpd(name: str) -> int:
    return widget("rail_copy_paste_widget.h", "enum RailPasteDerbyWidgets", name)


def state(b) -> dict:
    """The 'railclip.state' watch: clipboard size and counts, game id and the paste in progress."""
    raw = b.get("railclip.state")["railclip.state"]
    parts = raw.split("|")
    m = re.match(r"clip=(\d+)x(\d+):(\d+),(.*)", parts[0])
    out = {"raw": raw, "w": int(m[1]), "h": int(m[2]), "items": int(m[3]),
           "counts": dict(zip(KINDS, (int(c) for c in m[4].split(",")))),
           "game_id": parts[1].split("=")[1], "paste": None}
    if parts[2] != "no_paste":
        paste = {"state": parts[2]}
        for kv in parts[3:]:
            k, v = kv.split("=")
            paste[k] = int(v)
        out["paste"] = paste
    return out


def planets(b) -> list[dict]:
    raw = b.get("railclip.planets")["railclip.planets"]
    out = []
    for entry in raw.split(";"):
        if not entry:
            continue
        m = re.match(r"(\d+):(\d):(.*)@(-?\d+),(-?\d+)$", entry)
        out.append({"index": int(m[1]), "global": m[2] == "1", "name": m[3], "x": int(m[4]), "y": int(m[5])})
    return out


def find_free_area(b, w: int, h: int, avoid: list[tuple[int, int]], margin: int = 4) -> tuple[int, int]:
    """North corner of a w x h area of clear land or trees, away from the given corners."""
    info = b.info()["map"]
    mx, my = info["x"], info["y"]
    t = b.tiles()
    types = t["type"]
    for y0 in range(margin, my - h - margin, 3):
        for x0 in range(margin, mx - w - margin, 3):
            if any(abs(x0 - ax) < w + 4 and abs(y0 - ay) < h + 4 for ax, ay in avoid):
                continue
            if all(types[(y0 + y) * mx + x0 + x] in (MP_CLEAR, MP_TREES) for y in range(-1, h + 1) for x in range(-1, w + 1)):
                return x0, y0
    raise RuntimeError("no free area")


def level_land(b, mx: int, x0: int, y0: int) -> None:
    res = b.docmd("LevelLand", (y0 + AREA_H) * mx + x0 + AREA_W, y0 * mx + x0, False, 0)
    assert res["success"], res


def prepare_land(b, mx: int, x0: int, y0: int) -> None:
    """Level the area and raise a ridge for a tunnel along x: the corners x0+4..x0+8, y0+8..y0+10 go one level up."""
    level_land(b, mx, x0, y0)
    for x in range(4, 9):
        for y in range(8, 11):
            res = b.docmd("TerraformLand", (y0 + y) * mx + x0 + x, SLOPE_N, True)
            assert res["success"], res


def build_layout(b, mx: int, x0: int, y0: int) -> None:
    """Build the source layout (relative to the north corner x0, y0)."""
    def tile(x, y):
        return (y0 + y) * mx + x0 + x

    def ok(res, what):
        assert res["success"], (what, res)

    rail = 0
    # Two straight lines along x and a crossing line along y.
    for x in range(0, AREA_W):
        ok(b.docmd("BuildSingleRail", tile(x, 1), rail, TRACK_X, 0), "x line 1")
        ok(b.docmd("BuildSingleRail", tile(x, 3), rail, TRACK_X, 0), "x line 3")
    for y in range(0, 7):
        if y in (1, 3):
            continue
        ok(b.docmd("BuildSingleRail", tile(5, y), rail, TRACK_Y, 0), "y line")
    # A curve and a diagonal pair.
    ok(b.docmd("BuildSingleRail", tile(9, 5), rail, TRACK_UPPER, 0), "curve upper")
    ok(b.docmd("BuildSingleRail", tile(9, 5), rail, TRACK_LOWER, 0), "curve lower")
    ok(b.docmd("BuildSingleRail", tile(10, 5), rail, TRACK_LEFT, 0), "curve left")
    # Signals: one way block, two way block, one way path, semaphore.
    ok(b.docmd("BuildSingleSignal", tile(2, 1), TRACK_X, SIGTYPE_BLOCK, SIG_ELECTRIC, 0, 1, 0, SCG_CURRENT_GROUP, 0, 0x8), "one way block")
    ok(b.docmd("BuildSingleSignal", tile(8, 1), TRACK_X, SIGTYPE_BLOCK, SIG_ELECTRIC, 0, 1, 0, SCG_CURRENT_GROUP, 0, 0xC), "two way block")
    ok(b.docmd("BuildSingleSignal", tile(2, 3), TRACK_X, SIGTYPE_PBS_ONEWAY, SIG_ELECTRIC, 0, 1, 0, SCG_CURRENT_GROUP, 0, 0x4), "one way path")
    ok(b.docmd("BuildSingleSignal", tile(11, 3), TRACK_X, SIGTYPE_BLOCK, SIG_SEMAPHORE, 0, 1, 0, SCG_CURRENT_GROUP, 0, 0x4), "semaphore")
    # A depot facing north east, at the end of a line.
    ok(b.docmd("BuildTrainDepot", tile(0, 5), rail, DIAGDIR_SE), "depot")
    ok(b.docmd("BuildSingleRail", tile(0, 6), rail, TRACK_Y, 0), "depot track")
    # A bridge along y over the second line, from (12, 2) to (12, 4)... over the line at (12, 3).
    ok(b.docmd("BuildBridge", tile(12, 4), tile(12, 2), TRANSPORT_RAIL, 0, rail, 0), "bridge")
    # A signalled bridge along y at x = 7, rows 5..7, with path signals one way.
    ok(b.docmd("BuildBridge", tile(7, 7), tile(7, 5), TRANSPORT_RAIL, 0, rail, 0), "signal bridge")
    ok(b.docmd("BuildSingleSignal", tile(7, 5), TRACK_Y, SIGTYPE_PBS_ONEWAY, SIG_ELECTRIC, 0, 4, 0, SCG_CURRENT_GROUP, 0, 0), "bridge signals")
    # A tunnel through the ridge along x, from (3, 8) to (8, 8).
    ok(b.docmd("BuildTunnel", tile(3, 8), TRANSPORT_RAIL, rail), "tunnel")


def area_tiles(b, x0: int, y0: int, w: int = AREA_W, h: int = AREA_H) -> list[tuple]:
    """Rail and tunnel/bridge tiles of an area as (type, owner, sub, bits, dump); other tiles as None."""
    t = b.tiles(x0, y0, w, h)
    out = []
    for i in range(w * h):
        if t["type"][i] not in (MP_RAILWAY, MP_TUNNELBRIDGE):
            out.append(None)
            continue
        dump = tile_dump(b, x0 + i % w, y0 + i // w)
        if t["type"][i] == MP_TUNNELBRIDGE or t["sub"][i] == RAIL_TILE_DEPOT:
            dump = dump[:1] + dump[2:]  # m2 is the index of the depot or tunnel in its pool
        out.append((t["type"][i], t["owner"][i], t["sub"][i], t["bits"][i], dump))
    return out


def tile_dump(b, x: int, y: int) -> tuple:
    """Map bits of a tile that describe its railway: tile type byte and m2, m3, m5, m6 and m8 (not the owner in m1,
    nor m4 and m7 with the ground, fences and signal states)."""
    line = " ".join(b.console(f"dump_tile {x} {y}"))
    m = re.search(r"type: (\w+) .*data: (\w+) (\w+) (\w+) (\w+) (\w+) (\w+) (\w+) (\w+)", line)
    return (m[1], m[3], m[4], m[6], m[7], m[9])


def screen_of(b, tx: int, ty: int) -> tuple[int, int]:
    p = b.tile_screen(tx, ty)
    return p["x"], p["y"]


def scroll_to(b, mx: int, x: int, y: int) -> None:
    b.console(f"scrollto instant {y * mx + x}")
    b.wait_frames(3)


def copy_area(b, mx: int, x0: int, y0: int, w: int, h: int) -> None:
    """Press YOINK and drag over the area."""
    b.click_widget("RailCopyPaste", 0, rcp("WID_RCP_COPY"))
    scroll_to(b, mx, x0 + w // 2, y0 + h // 2)
    a = screen_of(b, x0, y0)
    c = screen_of(b, x0 + w - 1, y0 + h - 1)
    b.drag(a[0], a[1], c[0], c[1], 12)
    b.wait_frames(2)


def paste_at(b, mx: int, x0: int, y0: int) -> None:
    """Press PLOP! and click the north corner."""
    b.click_widget("RailCopyPaste", 0, rcp("WID_RCP_PASTE"))
    scroll_to(b, mx, x0, y0)
    p = screen_of(b, x0, y0)
    b.click(p[0], p[1])
    b.wait_frames(2)


def run_paste(b, max_ticks: int = 3000) -> dict:
    ticks = 0
    while ticks < max_ticks:
        b.step(5)
        b.wait_frames(1)
        ticks += 5
        s = state(b)
        if s["paste"] and s["paste"]["state"] != "running":
            return s["paste"]
    raise RuntimeError(f"paste did not finish: {state(b)}")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.docmd("MoneyCheat", 0, 50_000_000)
    mx = b.info()["map"]["x"]

    src = find_free_area(b, AREA_W, AREA_H, [])
    dst = find_free_area(b, AREA_W, AREA_H, [src])
    ctx.note(f"source area at {src}, destination at {dst}")
    prepare_land(b, mx, *src)
    prepare_land(b, mx, *dst)
    build_layout(b, mx, *src)
    b.step(2)

    # The '?!' button at the end of the rail toolbar opens the Rail Duplicator.
    b.key("F7", "shift")
    b.wait_frames(3)
    ctx.check(bool(b.find_windows("BuildToolbar")), "the rail toolbar opens")
    b.click_widget("BuildToolbar", 0, widget("rail_widget.h", "enum RailToolbarWidgets", "WID_RAT_COPY_PASTE"))
    b.wait_frames(3)
    ctx.check(bool(b.find_windows("RailCopyPaste")), "the '?!' button of the rail toolbar opens the Rail Duplicator")
    toolbar = b.find_windows("BuildToolbar")[0]
    ctx.screenshot(b, "rail_toolbar")
    b.close_window("BuildToolbar", toolbar["number"])

    copy_area(b, mx, src[0], src[1], AREA_W, AREA_H)
    s = state(b)
    ctx.note(f"clipboard: {s['raw']}")
    ctx.check_eq((s["w"], s["h"]), (AREA_W, AREA_H), "the clipboard has the size of the dragged area")
    expected = {"track": 2 * AREA_W + 5 + 3 + 1 + 0, "depot": 1, "bridge": 2, "tunnel": 1, "signal": 4, "bridge_signal": 1}
    ctx.check_eq(s["counts"], expected, "the clipboard holds every piece of the layout")
    ctx.screenshot(b, "copied")

    before = area_tiles(b, *dst)
    paste_at(b, mx, *dst)
    ctx.screenshot(b, "derby_running")
    result = run_paste(b)
    ctx.note(f"paste: {result}")
    ctx.check_eq(result["state"], "finished", "the paste finished")
    ctx.check_eq(result["failed"], 0, "no piece failed")
    ctx.check_eq(result["built"], s["items"], "every piece was built")
    ctx.check(result["max_per_tick"] <= 4, f"single player paste sends at most 4 commands a tick ({result['max_per_tick']})")
    src_tiles = area_tiles(b, *src)
    dst_tiles = area_tiles(b, *dst)
    diffs = [(i % AREA_W, i // AREA_W, src_tiles[i], dst_tiles[i]) for i in range(len(src_tiles)) if src_tiles[i] != dst_tiles[i]]
    ctx.check(not diffs, f"the pasted area equals the source tile by tile ({diffs[:5]})")
    ctx.check(before != dst_tiles, "the destination changed")
    ctx.screenshot(b, "derby_finished")
    b.close_window("RailPasteDerby", 0)
    # The source on the left, the copy on the right.
    scroll_to(b, mx, (src[0] + dst[0] + AREA_W) // 2, src[1] + AREA_H // 2 + 2)
    ctx.screenshot(b, "pasted")

    # Pasting onto the finished copy again sends nothing: every piece is already there.
    paste_at(b, mx, *dst)
    again = run_paste(b)
    ctx.check_eq((again["built"], again["failed"], again["sent"]), (s["items"], 0, 0), "pasting onto an identical layout sends no command")
    b.close_window("RailPasteDerby", 0)

    blocked = find_free_area(b, AREA_W, AREA_H, [src, dst])
    check_failures(ctx, b, mx, blocked, s["items"])
    b.close_window("RailPasteDerby", 0)

    check_presets(ctx, b, inst, mx, s["items"])


def name_planet(b, button: str, name: str) -> None:
    """Press a launch button of the cosmos and type the name of the planet."""
    b.click_widget("RailPresetCosmos", 0, rpc(button))
    b.wait_frames(2)
    b.text(name)
    b.key("enter")
    b.wait_frames(3)


def visible_planets(b) -> list[tuple[str, bool]]:
    return sorted((p["name"], p["global"]) for p in planets(b))


def open_cosmos(b) -> None:
    b.click_widget("RailCopyPaste", 0, rcp("WID_RCP_COSMOS"))
    b.wait_frames(3)


def presets_file(inst) -> list[dict]:
    """The presets file of the personal directory: [{"game_id", "name", "items"}]."""
    text = (inst.dir / PRESETS_FILE).read_text(encoding="utf-8")
    lines = [line for line in text.splitlines() if line and not line.startswith("#")]
    assert lines[0] == "version 1", lines[0]
    out = []
    for line in lines[1:]:
        if line.startswith("preset "):
            out.append({"game_id": line.split()[1], "name": None, "items": 0})
        elif line.startswith("name "):
            out[-1]["name"] = line[5:]
        elif line.startswith("i "):
            out[-1]["items"] += 1
    return out


def check_failures(ctx, b, mx: int, area: tuple[int, int], total: int) -> None:
    """Paste onto level land without the ridge and with a road along x on two tiles of the first line: the two tracks
    there and the tunnel must fail, everything else must be built."""
    level_land(b, mx, *area)
    for x in (0, 1):
        res = b.docmd("BuildRoad", (area[1] + 1) * mx + area[0] + x, ROAD_X, ROADTYPE_ROAD, 0, INVALID_TOWN, 0)
        ctx.check(res["success"], f"road on the destination tile {x} ({res.get('error')})")
    paste_at(b, mx, *area)
    result = run_paste(b)
    ctx.note(f"paste onto blocked land: {result}")
    ctx.check_eq(result["state"], "finished", "the paste onto blocked land finished")
    ctx.check_eq(result["failed"], 3, "two tracks blocked by road and the tunnel without its hill failed")
    ctx.check_eq(result["built"], total - 3, "everything else was built")
    scroll_to(b, mx, area[0] + AREA_W // 2, area[1] + AREA_H // 2)
    ctx.screenshot(b, "derby_with_ditch")


def check_presets(ctx, b, inst, mx: int, items: int) -> None:
    game_a = state(b)["game_id"]
    open_cosmos(b)
    ctx.check(bool(b.find_windows("RailPresetCosmos")), "THE COSMOS opens the presets")
    ctx.check_eq(planets(b), [], "no presets yet")

    name_planet(b, "WID_RPC_LAUNCH_INNER", "Junction of doom")
    name_planet(b, "WID_RPC_LAUNCH_OUTER", "Everywhere Express")
    ctx.check_eq(visible_planets(b), [("Everywhere Express", True), ("Junction of doom", False)], "two planets: inner and outer orbit")
    stored = presets_file(inst)
    ctx.check_eq([(p["name"], p["game_id"], p["items"]) for p in stored],
                 [("Junction of doom", game_a, items), ("Everywhere Express", "00000000", items)],
                 "the presets file holds both, the inner one tagged with the id of this game")

    b.click_widget("RailCopyPaste", 0, rcp("WID_RCP_FORGET"))
    b.wait_frames(2)
    ctx.check_eq(state(b)["items"], 0, "FORGET EVERYTHING empties the clipboard")

    # Aim at the planet: the cosmos stops turning while the mouse is inside it.
    first = next(p for p in planets(b) if p["name"] == "Junction of doom")
    b.move(first["x"], first["y"])
    b.wait_frames(3)
    target = next(p for p in planets(b) if p["name"] == "Junction of doom")
    b.click(target["x"], target["y"])
    b.wait_frames(2)
    b.click_widget("RailPresetCosmos", 0, rpc("WID_RPC_SWALLOW"))
    b.wait_frames(2)
    ctx.check_eq(state(b)["items"], items, "SWALLOW INTO THE SUN loads the planet into the clipboard")
    b.move(target["x"], target["y"])
    b.wait_frames(2)
    ctx.screenshot(b, "cosmos")

    b.save_game("game_a")
    saved_ticks = b.info()["tick_counter"]
    b.console("newgame")
    b.wait_until(lambda b: state(b)["game_id"] != game_a and b.info()["game_mode"] == "normal", timeout=120, what="new game")
    b.call("show", "rail_copy_paste")
    b.wait_frames(2)
    open_cosmos(b)
    ctx.check_eq(visible_planets(b), [("Everywhere Express", True)], "another game sees only the outer orbit")
    ctx.screenshot(b, "cosmos_other_game")

    # load_game() waits for the tick counter to go back to the time of the save: let the new game run past it.
    b.step(saved_ticks + 200)
    b.load_game("game_a")
    ctx.check_eq(state(b)["game_id"], game_a, "the savegame keeps the unique id of the game")
    b.call("show", "rail_copy_paste")
    b.wait_frames(2)
    open_cosmos(b)
    ctx.check_eq(visible_planets(b), [("Everywhere Express", True), ("Junction of doom", False)], "the saved game sees both orbits again")

    # Supernova of the outer planet.
    outer = next(p for p in planets(b) if p["global"])
    b.move(outer["x"], outer["y"])
    b.wait_frames(3)
    outer = next(p for p in planets(b) if p["global"])
    b.click(outer["x"], outer["y"])
    b.wait_frames(2)
    b.click_widget("RailPresetCosmos", 0, rpc("WID_RPC_SUPERNOVA"))
    b.wait_frames(2)
    b.key("enter")
    b.wait_frames(3)
    ctx.check_eq(visible_planets(b), [("Junction of doom", False)], "SUPERNOVA deletes the planet after asking")
    ctx.check_eq([p["name"] for p in presets_file(inst)], ["Junction of doom"], "the presets file lost the planet too")
