"""
Presets of the railway clipboard. The 'Presets' button of the rail toolbar opens the railway clipboard window: it shows
what is in the clipboard, and a list of presets of one of two scopes, 'All games' and 'This game'. 'Save' stores the
clipboard under a name, 'Load' (or a double click) puts a preset into the clipboard, 'Delete' removes it. All presets
are in one file in the personal directory of the player, rail_presets.json; those of 'This game' carry the unique id
of the game, which is part of the savegame.

Checks saving in both scopes and what the file holds (version, scope), that the same name in two scopes is two
presets, loading by button and by double click and pasting a loaded preset, that a new game shows the global presets
and not those of the other game, that loading the savegame brings its presets back, deleting, and that the presets
are still there after the game was closed and started again.
"""

import json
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

W, H = 8, 4
ROWS = 6   # rows of the list when the window opens


def build_junction(ctx, b, x: int, y: int) -> rc.Layout:
    lay = rc.Layout(ctx, b, x, y, "junction")
    lay.line_x(0, 1, 8)
    lay.track(4, 1, rc.TRACK_Y)
    lay.track(4, 2, rc.TRACK_Y)
    lay.signal(1, 1, rc.TRACK_X, rc.SIG_PATH_ONE_WAY, rc.ELECTRIC, 0x8)
    lay.signal(6, 1, rc.TRACK_X, rc.SIG_BLOCK, rc.SEMAPHORE, 0xC)
    lay.depot(4, 3, rc.DIR_NW)
    return lay


def build_siding(ctx, b, x: int, y: int) -> rc.Layout:
    lay = rc.Layout(ctx, b, x, y, "siding")
    lay.line_x(0, 0, 5)
    lay.line_x(0, 2, 5)
    return lay


def presets_file(inst) -> Path:
    files = list(Path(inst.dir).rglob("rail_presets.json"))
    return files[0] if files else Path(inst.dir) / "rail_presets.json"


def read_file(inst) -> dict:
    return json.loads(presets_file(inst).read_text(encoding="utf-8"))


def scope(b, game: bool) -> None:
    b.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_SCOPE_GAME" if game else "WID_RCB_SCOPE_GLOBAL"))
    b.wait_frames(1)


def save_as(b, name: str) -> None:
    """'Save', type the name, Enter."""
    b.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_SAVE"))
    b.wait_frames(2)
    if not b.find_windows("QueryString"):
        raise RuntimeError("no window asks for the name of the preset")
    for _ in range(40):   # the name of the selected preset is filled in
        b.key("backspace")
    b.text(name)
    b.key("enter")
    b.wait_frames(2)


def click_row(b, row: int, double: bool = False) -> None:
    """Click on a row of the list of presets."""
    lst = rc.widget_info(b, rc.CLIPBOARD, rc.rcb("WID_RCB_LIST"))
    x = lst["x"] + 20
    y = lst["y"] + (2 * row + 1) * lst["height"] // (2 * ROWS)
    b.click(x, y)
    if double:
        b.click(x, y)
    b.wait_frames(1)


def shown(b) -> int:
    """Number of presets in the list of the window."""
    return rc.widget_info(b, rc.CLIPBOARD, rc.rcb("WID_RCB_SCROLLBAR"))["scroll"]["count"]


def enabled(b, name: str) -> bool:
    return not rc.widget_info(b, rc.CLIPBOARD, rc.rcb(name)).get("disabled")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4712"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game")
    b.step(5)

    at_junction, at_siding, at_paste = rc.find_flat(b, W, H, 3)
    build_junction(ctx, b, *at_junction)
    build_siding(ctx, b, *at_siding)
    b.step(2)
    game_id = rc.state(b)["game_id"]
    ctx.check(game_id != 0, f"the game has a unique id ({game_id})")

    # --- The window, without a copy.
    rc.show_clipboard(b)
    ctx.check(len(b.find_windows(rc.CLIPBOARD)) == 1, "the 'Presets' button of the rail toolbar opens the railway clipboard window")
    ctx.check(not enabled(b, "WID_RCB_SAVE") and not enabled(b, "WID_RCB_LOAD") and not enabled(b, "WID_RCB_DELETE"),
              "with an empty clipboard and no presets, Save, Load and Delete are disabled")
    ctx.check_eq(shown(b), 0, "the list is empty")
    ctx.check(not presets_file(inst).exists(), "there is no presets file yet")

    # --- Save in both scopes.
    rc.gui_copy(b, *at_junction, W, H)
    junction = rc.pieces(b)
    ctx.check(len(junction) == 13 and enabled(b, "WID_RCB_SAVE"), f"the junction is in the clipboard ({len(junction)} pieces) and Save is enabled")

    save_as(b, "Junction")
    st = rc.state(b)
    ctx.check_eq((st["global"], st["game"]), (["Junction"], []), "saved with 'All games' shown: a global preset")
    ctx.check_eq(shown(b), 1, "the list shows it")
    data = read_file(inst)
    ctx.check_eq(data["version"], 1, "the presets file has a version")
    ctx.check_eq([(p["name"], p["game_id"], p["width"], p["height"], len(p["pieces"])) for p in data["presets"]],
                 [("Junction", 0, W, H, 13)], "the file holds the preset, with game id 0 for a global one")
    ctx.check(rc.sort_pieces(data["presets"][0]["pieces"]) == junction, "with the pieces of the clipboard")

    scope(b, game=True)
    ctx.check_eq(shown(b), 0, "'This game' shows no presets yet")
    save_as(b, "Yard")
    st = rc.state(b)
    ctx.check_eq((st["global"], st["game"]), (["Junction"], ["Yard"]), "saved with 'This game' shown: a preset of this game")
    ctx.check_eq(sorted((p["name"], p["game_id"]) for p in read_file(inst)["presets"]), [("Junction", 0), ("Yard", game_id)],
                 "in the file it carries the unique id of the game")

    # The same name in the other scope is another preset.
    rc.gui_copy(b, *at_siding, W, H)
    siding = rc.pieces(b)
    ctx.check(len(siding) == 10 and siding != junction, "the siding is in the clipboard")
    scope(b, game=False)
    save_as(b, "Yard")
    st = rc.state(b)
    ctx.check_eq((st["global"], st["game"]), (["Junction", "Yard"], ["Yard"]), "'Yard' saved in 'All games' too")
    ctx.check_eq(shown(b), 2, "'All games' lists two presets")
    by_scope = {(p["name"], p["game_id"]): len(p["pieces"]) for p in read_file(inst)["presets"]}
    ctx.check_eq(by_scope, {("Junction", 0): 13, ("Yard", 0): 10, ("Yard", game_id): 13}, "the two 'Yard' presets hold different railways")
    b.move(640, 400)   # no tooltip over the window in the screenshot
    b.wait_frames(1)
    ctx.screenshot(b, "presets")

    # --- Load, and paste what was loaded.
    click_row(b, 0)   # sorted by name: Junction, Yard
    ctx.check(enabled(b, "WID_RCB_LOAD") and enabled(b, "WID_RCB_DELETE"), "with a preset selected, Load and Delete are enabled")
    b.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_LOAD"))
    b.wait_frames(1)
    ctx.check(rc.pieces(b) == junction, "'Load' puts the selected preset into the clipboard")
    rc.gui_paste(b, *at_paste, W, H)
    result = rc.wait_paste(b, lockstep=True)
    ctx.check_eq((result["built"], result["failed"]), (13, 0), "the loaded preset is pasted")
    ctx.check(rc.rail_tiles(b, *at_paste, W, H) == rc.rail_tiles(b, *at_junction, W, H), "and gives the railways it was saved from")

    click_row(b, 1, double=True)
    ctx.check(rc.pieces(b) == siding, "a double click on a preset loads it")

    # --- Another game: the global presets, not those of the first game.
    b.save_game("rail_presets")
    b.console("newgame")
    b.wait_until(lambda b: b.info()["game_mode"] == "normal" and rc.state(b)["game_id"] not in (0, game_id), timeout=120, what="new game")
    b.step(5)
    st = rc.state(b)
    ctx.check_eq((st["global"], st["game"]), (["Junction", "Yard"], []), "a new game has the global presets and none of its own")
    rc.show_clipboard(b)
    ctx.check_eq(shown(b), 2, "its window lists the global presets")
    scope(b, game=True)
    ctx.check_eq(shown(b), 0, "and nothing under 'This game'")

    # --- The savegame brings its presets back: the unique id is saved with the game.
    b.load_game("rail_presets")
    b.step(5)
    st = rc.state(b)
    ctx.check_eq(st["game_id"], game_id, "the loaded game has the unique id it was saved with")
    ctx.check_eq((st["global"], st["game"]), (["Junction", "Yard"], ["Yard"]), "and so its own presets again")
    rc.show_clipboard(b)
    scope(b, game=True)
    ctx.check_eq(shown(b), 1, "'This game' lists the preset")
    click_row(b, 0)
    b.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_LOAD"))
    b.wait_frames(1)
    ctx.check(rc.pieces(b) == junction, "the 'Yard' of this game is the junction, not the global 'Yard'")

    # --- Delete.
    scope(b, game=False)
    click_row(b, 1)
    b.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_DELETE"))
    b.wait_frames(1)
    st = rc.state(b)
    ctx.check_eq((st["global"], st["game"]), (["Junction"], ["Yard"]), "'Delete' removes the selected preset, of the shown scope only")
    ctx.check_eq(sorted((p["name"], p["game_id"]) for p in read_file(inst)["presets"]), [("Junction", 0), ("Yard", game_id)], "also from the file")
    ctx.check(not enabled(b, "WID_RCB_LOAD") and not enabled(b, "WID_RCB_DELETE"), "nothing is selected after that")

    # --- The presets outlive the program.
    b.save_game("rail_presets")
    inst.stop()
    again = ctx.solo(name="solo", args=["-g", str(Path(inst.dir) / "save" / "rail_presets.sav")], lockstep=True, config=CONFIG, clean=False)
    b = again.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game after restart")
    b.step(5)
    st = rc.state(b)
    ctx.check_eq((st["game_id"], st["global"], st["game"]), (game_id, ["Junction"], ["Yard"]), "after a restart of the game the presets are still there")
    ctx.check_eq(st["clipboard"]["pieces"], 0, "the clipboard itself starts empty")
    rc.show_clipboard(b)
    click_row(b, 0, double=True)
    ctx.check(rc.pieces(b) == junction, "and a preset loads as it was saved")

    ctx.check(not ctx.health_problems(), "no crash")
