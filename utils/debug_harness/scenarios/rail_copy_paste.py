"""
Copy and paste of railways, from the keyboard (variant: keyboard flow).

Builds a test layout (straight runs, a curve, path and block signals one and two way, a depot, a bridge with signals in
it) with game commands, then only uses keys and the mouse on the map: Shift+C and a drag copies it, Shift+V puts it
under the cursor and a click pastes it. Checks that a copy of the pasted area is the same as the copy of the original,
also turned with '.' and ',' and mirrored with 'F'; that Ctrl+click keeps the tool for another paste; the history of the
last copies with Tab and Shift+Tab; that a paste over existing track reports the pieces it could not build in the status
line without an error window; that closing the status line stops a paste; the quick slots: Alt+1 saves, Shift+1 loads
and starts the paste tool, the slots window switches a slot between global and this game, the file in the personal dir,
a slot of this game is there after a save and load of the game and gone in a new game, a global one stays.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from rail_copy_paste import (LAYOUT_H, LAYOUT_PIECES, LAYOUT_W, build_layout, click_tile, copy_area, find_flat_places,  # noqa: E402
                             hover, look_at, start_paste, wait_paste, watch, watch_int)
from custom_colour import widget  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 2, "max_no_competitors": 0, "vehicle_breakdowns": 0,
                   "infinite_money": "true", "quantity_sea_lakes": 0},
    "construction": {"freeform_edges": "true"},
}


def rat(name: str) -> int:
    return widget("rail_widget.h", "enum RailToolbarWidgets", name)


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", what="game start")
    b.step(5)
    mx = b.info()["map"]["x"]

    size = max(LAYOUT_W, LAYOUT_H) + 1
    places = find_flat_places(b, size, size, 7)
    ctx.check(len(places) == 7, f"the map has 7 flat places for the layout ({places})")
    src, plain, turned, mirrored, stamp1, stamp2, spare = places
    ctx.note(f"places: {places}")

    build_layout(ctx, b, *src, mx)
    b.step(2)

    # --- Copy: Shift+C and a drag one tile around the layout; the clipboard is trimmed to the pieces.
    look_at(b, src[0] + 3, src[1] + 3, mx)
    copy_area(b, src[0] - 1, src[1] - 1, src[0] + LAYOUT_W, src[1] + LAYOUT_H)
    ctx.check_eq(watch_int(b, "history"), 1, "Shift+C and a drag copy the area")
    ctx.check_eq(watch_int(b, "pieces"), LAYOUT_PIECES, "the copy has the track, signals, depot, bridge and the signals in it")
    ctx.check_eq(watch(b, "size"), f"{LAYOUT_W}x{LAYOUT_H}", "the copy is trimmed to its pieces")
    ctx.check("Copied 17 pieces" in watch(b, "status"), f"the status line says what was copied ({watch(b, 'status')})")
    status = b.find_windows("RailClipboardStatus")
    ctx.check(len(status) == 1, "the status line is a small window, not an error message")
    ctx.check_eq(watch_int(b, "tool"), 0, "the copy tool ends after one copy")
    original = watch(b, "clipboard")
    ctx.note(original)

    def paste(place, *keys, flags=()):
        before = watch_int(b, "finished")
        look_at(b, place[0] + 3, place[1] + 3, mx)
        start_paste(b, *keys)
        transformed = watch(b, "transformed")
        click_tile(b, place[0], place[1], *flags)
        wait_paste(b, True, before)
        return transformed

    def copy_back(place, w, h):
        look_at(b, place[0] + 3, place[1] + 3, mx)
        copy_area(b, place[0] - 1, place[1] - 1, place[0] + w, place[1] + h)
        return watch(b, "clipboard")

    # --- Paste with a preview under the cursor.
    look_at(b, plain[0] + 3, plain[1] + 3, mx)
    start_paste(b)
    ctx.check_eq(watch_int(b, "tool"), 1, "Shift+V starts the paste tool")
    hover(b, *plain)
    ctx.screenshot(b, "paste_preview")
    b.key("escape")
    b.wait_frames(1)
    ctx.check_eq(watch_int(b, "tool"), 0, "Escape ends the paste tool")

    paste(plain)
    ctx.check_eq((watch_int(b, "last_pieces"), watch_int(b, "last_failed")), (LAYOUT_PIECES, 0), "the paste builds all pieces")
    ctx.check("Pasted 17 pieces" in watch(b, "status"), f"the status line gives the result ({watch(b, 'status')})")
    ctx.check_eq(copy_back(plain, LAYOUT_W, LAYOUT_H), original, "a copy of the pasted area is the same as the copy of the original")
    ctx.screenshot(b, "pasted")

    # --- Turned a quarter clockwise ('.') and back and forth (',' undoes '.').
    t = paste(turned, "period", "period", "comma")
    ctx.check_eq(watch(b, "size"), f"{LAYOUT_H}x{LAYOUT_W}", "'.' turns the paste tool, ',' turns it back")
    ctx.check(t != original, "the turned clipboard differs from the original")
    ctx.check_eq(watch_int(b, "last_failed"), 0, "the turned paste builds all pieces")
    ctx.check_eq(copy_back(turned, LAYOUT_H, LAYOUT_W), t, "a copy of the turned paste is the turned clipboard")
    ctx.screenshot(b, "pasted_turned")

    # --- Mirrored ('F'), of the copy just made of the turned paste: a new copy starts unturned.
    m = paste(mirrored, "f")
    ctx.check_eq((watch_int(b, "rotation"), watch_int(b, "mirror")), (0, 1), "a new copy starts unturned, 'F' mirrors it")
    ctx.check(m != original and m != t, "the mirrored clipboard differs from the others")
    ctx.check_eq(watch_int(b, "last_failed"), 0, "the mirrored paste builds all pieces")
    ctx.check_eq(copy_back(mirrored, LAYOUT_H, LAYOUT_W), m, "a copy of the mirrored paste is the mirrored clipboard")

    # --- History: Tab goes to the next older copy, Shift+Tab back; four copies by now.
    ctx.check_eq(watch_int(b, "history"), 4, "the history keeps the copies of this session")
    look_at(b, spare[0] + 3, spare[1] + 3, mx)
    start_paste(b)
    newest = watch(b, "clipboard")
    b.key("tab")
    b.wait_frames(1)
    ctx.check_eq(watch_int(b, "history_index"), 1, "Tab chooses the next older copy")
    ctx.check_eq(watch(b, "clipboard"), t, "the next older copy is the copy of the turned paste")
    ctx.check_eq(watch(b, "size"), f"{LAYOUT_H}x{LAYOUT_W}", "the preview follows the chosen copy")
    hover(b, *spare)
    ctx.screenshot(b, "history_preview")
    b.key("tab", "shift")
    b.wait_frames(1)
    ctx.check_eq((watch_int(b, "history_index"), watch(b, "clipboard")), (0, newest), "Shift+Tab goes back to the newer copy")
    for _ in range(3):
        b.key("tab")
    ctx.check_eq(watch(b, "clipboard"), original, "three Tabs reach the first copy")

    # --- Ctrl+click pastes and keeps the tool: two stamps.
    before = watch_int(b, "finished")
    look_at(b, stamp1[0] + 3, stamp1[1] + 3, mx)
    click_tile(b, *stamp1, "ctrl")
    ctx.check_eq(watch_int(b, "tool"), 1, "Ctrl+click keeps the paste tool")
    look_at(b, stamp2[0] + 3, stamp2[1] + 3, mx)
    click_tile(b, *stamp2)
    ctx.check_eq(watch_int(b, "tool"), 0, "a click without Ctrl ends it")
    wait_paste(b, True, before + 1)
    ctx.check_eq(watch_int(b, "finished"), before + 2, "both stamps were pasted")
    ctx.check_eq(watch_int(b, "last_failed"), 0, "the stamps build all pieces")

    # --- A paste over the first paste, one tile east and two south: the depot and the signalled track are in the way
    # of the x run, the bridge in the way of the depot; what fails is counted in the status line.
    windows_before = {w["class"] for w in b.windows()}
    before = watch_int(b, "finished")
    look_at(b, plain[0] + 3, plain[1] + 3, mx)
    start_paste(b)
    click_tile(b, plain[0] + 1, plain[1] + 2)
    wait_paste(b, True, before)
    failed = watch_int(b, "last_failed")
    ctx.check(0 < failed < LAYOUT_PIECES, f"pieces in the way fail ({failed} of {LAYOUT_PIECES})")
    ctx.check(f"{failed} could not be built" in watch(b, "status"), f"the status line counts them ({watch(b, 'status')})")
    new_windows = {w["class"] for w in b.windows()} - windows_before
    ctx.check(not new_windows, f"no error window opens ({new_windows})")
    ctx.screenshot(b, "paste_failures")

    # --- Closing the status line stops a paste (8 commands per tick in single player: the layout needs 2 ticks).
    look_at(b, spare[0] + 3, spare[1] + 3, mx)
    start_paste(b)
    click_tile(b, *spare)
    b.wait_frames(2)
    ctx.check(watch_int(b, "steps_left") > 0, f"the paste waits for the next tick ({watch(b, 'steps_left')} commands left)")
    b.close_window("RailClipboardStatus", 0)
    b.wait_frames(1)
    ctx.check_eq((watch_int(b, "jobs"), watch_int(b, "steps_left")), (0, 0), "closing the status line stops the paste")

    # --- Quick slots: Alt+1 saves the clipboard, Shift+1 loads it.
    preset_file = inst.dir / "rail_presets.txt"
    b.key("1", "alt")
    b.wait_frames(1)
    ctx.check(preset_file.exists(), "Alt+1 writes the presets file in the personal dir")
    text = preset_file.read_text(encoding="utf-8")
    ctx.check(text.startswith("sjgrpp_rail_presets 1\n") and "\npreset 1 global " in text, f"slot 1 is global at first ({text.splitlines()[:2]})")
    game_key = watch(b, "game_key")
    ctx.check(game_key.startswith("uid:"), f"the game has a unique id ({game_key})")

    # Another copy, so that loading the slot changes the clipboard.
    copy_area(b, spare[0], spare[1], spare[0] + 1, spare[1])
    look_at(b, turned[0] + 3, turned[1] + 3, mx)
    copy_area(b, turned[0], turned[1], turned[0] + LAYOUT_H - 1, turned[1] + LAYOUT_W - 1)
    b.key("2", "alt")
    b.wait_frames(1)
    b.key("1", "shift")
    b.wait_frames(1)
    ctx.check_eq(watch(b, "clipboard"), original, "Shift+1 loads slot 1")
    ctx.check_eq(watch_int(b, "tool"), 1, "and starts the paste tool")
    b.key("escape")

    # The slots window: Shift+S. Switch slot 1 to 'this game'.
    b.key("s", "shift")
    b.wait_frames(2)
    slots = b.find_windows("RailClipboardSlots")
    ctx.check_eq(len(slots), 1, "Shift+S opens the slots window")
    ctx.screenshot(b, "slots_window")
    x, y = (int(v) for v in watch(b, "slot1_scope").split(","))
    b.click(x, y)
    b.wait_frames(1)
    text = preset_file.read_text(encoding="utf-8")
    ctx.check(f"\npreset 1 {game_key} " in text, "the scope button switches slot 1 to this game")
    ctx.check("\npreset 2 global " in text, "slot 2 stays global")
    # A click on an empty slot saves the clipboard in it; a click on a full one loads it and starts the paste tool.
    x, y = (int(v) for v in watch(b, "slot3_name").split(","))
    b.click(x, y)
    b.wait_frames(1)
    ctx.check("\npreset 3 global " in preset_file.read_text(encoding="utf-8"), "a click on an empty slot saves the clipboard in it")
    x, y = (int(v) for v in watch(b, "slot1_name").split(","))
    b.click(x, y)
    b.wait_frames(2)
    ctx.check_eq((watch(b, "clipboard"), watch_int(b, "tool")), (original, 1), "a click on slot 1 loads it and starts the paste tool")
    b.key("escape")
    b.wait_frames(1)
    ctx.screenshot(b, "slots_window_this_game")

    # A save and load keeps the game's id: slot 1 is still there.
    b.save_game("rail_clip_test")
    b.load_game("rail_clip_test")
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", what="loaded")
    ctx.check_eq(watch(b, "game_key"), game_key, "the id of the game is the same after a save and load")
    b.key("f7", "shift")  # rail toolbar
    b.wait_frames(2)
    b.key("1", "shift")
    b.wait_frames(1)
    ctx.check_eq(watch(b, "clipboard"), original, "slot 1 of this game loads after a save and load")
    b.key("escape")

    # A new game: slot 1 belongs to the other game, slot 2 is global.
    b.console("newgame")
    b.wait_until(lambda b: b.info()["game_mode"] == "normal" and watch(b, "game_key") != game_key, timeout=120, what="new game")
    b.step(2)
    b.key("f7", "shift")
    b.wait_frames(2)
    b.key("1", "shift")
    b.wait_frames(1)
    ctx.check("Slot 1 is empty" in watch(b, "status"), f"slot 1 of the other game is not there in a new game ({watch(b, 'status')})")
    ctx.check_eq(watch_int(b, "tool"), 0, "an empty slot does not start the paste tool")
    b.key("2", "shift")
    b.wait_frames(1)
    ctx.check_eq(watch_int(b, "pieces"), LAYOUT_PIECES, "global slot 2 loads in the new game")
    ctx.check_eq(watch_int(b, "tool"), 1, "and starts the paste tool")
    b.key("escape")
