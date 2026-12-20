"""
The library of rail blueprints, driven like a player: the clipboard is saved as global and as 'this game' presets,
the list is shown by scope, sorted, filtered by name and by folder; presets are renamed, moved and copied between the
scopes, put in folders, deleted, exported as text and imported again (text that is no blueprint is refused with a
message). A double click loads a preset into the paste tool. The presets are kept in a file in the personal directory;
the ones of a game are listed in that game only - also after it was saved, another game was played and it was loaded
again, and after the program was started again - and a file of a newer version is left alone.
"""

import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_blueprint as rb  # noqa: E402
from custom_colour import widget  # noqa: E402

W, H = rb.SAMPLE_SIZE
GLOBAL = "0" * 16
CONFIRM = "ConfirmPopupQuery"


def confirm(b, yes: bool) -> None:
    b.click_widget(CONFIRM, 0, widget("misc_widget.h", "enum QueryWidgets", "WID_Q_YES" if yes else "WID_Q_NO"))
    b.wait_frames(3)


def wait_game(b, what: str, key_not: str | None = None) -> None:
    b.wait_until(lambda b: b.info()["game_mode"] == "normal" and (key_not is None or rb.game_key(b) != key_not), timeout=120, what=what)
    b.step(2)


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=rb.CONFIG)
    b = inst.bridge
    wait_game(b, "game start")
    b.docmd("MoneyCheat", 0, 50_000_000)
    preset_file = inst.dir / rb.PRESET_FILE
    key_a = rb.game_key(b)
    ctx.check(key_a != GLOBAL and len(key_a) == 16, f"the game has an id ({key_a})")

    a_src, a_paste = rb.flat_areas(b, 10, 10, 2)
    rb.build_sample(b, *a_src)
    src = rb.capture(b, *a_src, W, H)

    # ---- saving ----
    rb.open_library(b)
    ctx.check_eq(rb.library(b)["ids"], [], "the library starts empty")
    ctx.check(not preset_file.exists(), "and no file was written yet")
    ctx.check(rb.disabled(b, rb.LIBRARY, rb.rbl("WID_RBL_SAVE")), "nothing to save before something was copied")
    ctx.check(all(rb.disabled(b, rb.LIBRARY, rb.rbl(n)) for n in ("WID_RBL_LOAD", "WID_RBL_RENAME", "WID_RBL_DELETE", "WID_RBL_EXPORT")),
              "and nothing to build, rename, delete or export before a preset is selected")

    rb.copy_area(b, *a_src, W, H)
    terminus = rb.save_clipboard(b, "Terminus", this_game=False)
    ctx.check_eq(rb.presets(b)[terminus], {"name": "Terminus", "folder": "", "game": GLOBAL, "w": W, "h": H, "pieces": 29}, "saved as a global preset")
    ctx.check_eq(rb.library(b)["selected"], terminus, "the new preset is selected")
    text = preset_file.read_text(encoding="utf-8")
    ctx.check(text.startswith("SJGRPP rail blueprints, version 1\n"), "the file of presets starts with its version")
    ctx.check("name=Terminus\n" in text and f"game={GLOBAL}\n" in text and "data=SJRB1-" in text, "and holds the preset")

    time.sleep(1.1)                                 # the presets are dated by the second
    b.key("r")                                      # the paste tool is active: turn the clipboard
    b.wait_frames(2)
    junction = rb.save_clipboard(b, "Junction east", this_game=True)
    ctx.check_eq(rb.presets(b)[junction], {"name": "Junction east", "folder": "", "game": key_a, "w": H, "h": W, "pieces": 29},
                 "the turned clipboard saved as a preset of this game")

    time.sleep(1.1)
    rb.copy_area(b, a_src[0] + 1, a_src[1], 2, 1)   # two tiles of track with a signal each
    pair = rb.save_clipboard(b, "Signal pair", this_game=True)
    ctx.check_eq((rb.presets(b)[pair]["w"], rb.presets(b)[pair]["h"], rb.presets(b)[pair]["pieces"]), (2, 1, 4), "a small copy saved as well")

    # ---- scopes, sorting, filter ----
    ctx.check_eq(rb.listed(b), ["Junction east", "Signal pair", "Terminus"], "'All' lists the presets by name")
    rb.click(b, "WID_RBL_SCOPE_GLOBAL")
    ctx.check_eq(rb.listed(b), ["Terminus"], "'Global' lists the global presets")
    rb.click(b, "WID_RBL_SCOPE_GAME")
    ctx.check_eq(rb.listed(b), ["Junction east", "Signal pair"], "'This game' lists the presets of this game")
    rb.click(b, "WID_RBL_SCOPE_ALL")

    rb.click(b, "WID_RBL_SORT_ORDER")
    ctx.check_eq(rb.listed(b), ["Terminus", "Signal pair", "Junction east"], "the sort button reverses the order")
    rb.click(b, "WID_RBL_SORT_ORDER")
    rb.pick(b, "WID_RBL_SORT_CRITERIA", rb.SORT_DATE)
    ctx.check_eq(rb.listed(b), ["Terminus", "Junction east", "Signal pair"], "sorted by date: oldest first")
    rb.pick(b, "WID_RBL_SORT_CRITERIA", rb.SORT_SIZE)
    ctx.check_eq(rb.listed(b), ["Signal pair", "Junction east", "Terminus"], "sorted by size: smallest first")
    rb.pick(b, "WID_RBL_SORT_CRITERIA", rb.SORT_NAME)

    rb.set_filter(b, "JUNC")
    ctx.check_eq(rb.listed(b), ["Junction east"], "the filter keeps the names with the text, whatever the case")
    rb.set_filter(b, "i")
    ctx.check_eq(rb.listed(b), ["Junction east", "Signal pair", "Terminus"], "a text that is in every name keeps them all")
    rb.set_filter(b, "zzz")
    ctx.check_eq(rb.listed(b), [], "and a text that is in no name keeps none")
    rb.set_filter(b, "")
    ctx.check_eq(len(rb.listed(b)), 3, "without filter text every preset is listed again")

    # ---- rename, move, copy ----
    rb.select(b, terminus)
    ctx.check_eq(rb.library(b)["selected"], terminus, "a click selects a preset")
    rb.click(b, "WID_RBL_RENAME")
    rb.type_text(b, "Terminus 4 tracks")
    ctx.check_eq(rb.presets(b)[terminus]["name"], "Terminus 4 tracks", "renamed")
    ctx.check("name=Terminus 4 tracks\n" in preset_file.read_text(encoding="utf-8"), "the new name is in the file")

    rb.click(b, "WID_RBL_MOVE_SCOPE")
    ctx.check_eq(rb.presets(b)[terminus]["game"], key_a, "moved from the global presets to this game")
    rb.click(b, "WID_RBL_SCOPE_GLOBAL")
    ctx.check_eq(rb.listed(b), [], "so there is no global preset left")
    rb.click(b, "WID_RBL_SCOPE_ALL")
    rb.select(b, terminus)
    rb.click(b, "WID_RBL_MOVE_SCOPE")
    ctx.check_eq(rb.presets(b)[terminus]["game"], GLOBAL, "and moved back to the global presets")

    rb.select(b, junction)
    rb.click(b, "WID_RBL_COPY_SCOPE")
    copies = [i for i, p in rb.presets(b).items() if p["name"] == "Junction east"]
    ctx.check_eq(len(copies), 2, "a preset of this game copied to the global ones")
    junction_global = next(i for i in copies if i != junction)
    ctx.check_eq(rb.presets(b)[junction_global], {**rb.presets(b)[junction], "game": GLOBAL}, "the copy is the same blueprint, global")

    # ---- folders ----
    rb.select(b, terminus)
    rb.pick(b, "WID_RBL_FOLDER", rb.FOLDER_NEW)
    rb.type_text(b, "Stations")
    ctx.check_eq(rb.presets(b)[terminus]["folder"], "Stations", "put in a new folder")
    rb.select(b, pair)
    rb.click(b, "WID_RBL_FOLDER")
    rb.click_dropdown_item(b, rb.folder_result(b, "WID_RBL_FOLDER", "Stations"))
    ctx.check_eq(rb.presets(b)[pair]["folder"], "Stations", "another preset put in that folder from the list of folders")
    rb.click(b, "WID_RBL_FOLDER_FILTER")
    rb.click_dropdown_item(b, rb.folder_result(b, "WID_RBL_FOLDER_FILTER", "Stations"))
    ctx.check_eq(rb.listed(b), ["Signal pair", "Terminus 4 tracks"], "the list shows one folder")
    ctx.screenshot(b, "library_folder")
    rb.pick(b, "WID_RBL_FOLDER_FILTER", rb.FOLDER_NONE)
    ctx.check_eq(rb.listed(b), ["Junction east", "Junction east"], "or the presets without folder")
    rb.pick(b, "WID_RBL_FOLDER_FILTER", rb.FOLDER_ALL)
    ctx.check_eq(len(rb.listed(b)), 4, "or all of them")
    rb.select(b, pair)
    rb.pick(b, "WID_RBL_FOLDER", rb.FOLDER_NONE)
    ctx.check_eq(rb.presets(b)[pair]["folder"], "", "a preset taken out of its folder")

    # ---- export and import ----
    rb.select(b, terminus)
    b.call("rail_clipboard", "something else")
    rb.click(b, "WID_RBL_EXPORT")
    exported = b.call("rail_clipboard")
    ctx.check(exported.startswith("SJRB1-") and len(exported) < 400, f"export puts a short text in the clipboard ({len(exported)} characters)")
    ctx.check(rb.library(b)["exported"], "and the window says so")

    before = rb.presets(b)
    rb.click(b, "WID_RBL_IMPORT")
    new = set(rb.presets(b)) - set(before)
    ctx.check_eq(len(new), 1, "import makes a preset of the text in the clipboard")
    imported = new.pop()
    ctx.check_eq(rb.presets(b)[imported], {**before[terminus], "folder": ""}, "with the name and the railway of the exported one")
    ctx.check_eq(rb.library(b)["selected"], imported, "and selects it")

    count = len(rb.presets(b))
    b.call("rail_clipboard", "  " + exported[:40] + "  " + exported[40:] + " ")
    rb.click(b, "WID_RBL_IMPORT")
    ctx.check_eq(len(rb.presets(b)), count + 1, "spaces in the text do not matter")
    count += 1
    imported_again = rb.library(b)["selected"]

    changed = exported[:50] + ("A" if exported[50] != "A" else "B") + exported[51:]
    bad = {
        "nothing": "",
        "other text": "Meet me at the station at 5",
        "cut off": exported[:-7],
        "a changed character": changed,
        "text added": exported + "AAAA",
        "only the prefix": "SJRB1-",
        "characters that are not allowed": exported[:30] + "!?" + exported[32:],
        "a long row of one character": "SJRB1-" + "A" * 5000,
        "a blueprint of a later version": "SJRB2-" + exported[6:],
    }
    for what, value in bad.items():
        shown = rb.message(b)[0]
        b.call("rail_clipboard", value)
        rb.click(b, "WID_RBL_IMPORT")
        ctx.check(len(rb.presets(b)) == count and rb.message(b)[0] == shown + 1 and rb.close_messages(b) == 1,
                  f"import refuses {what} with a message ({rb.message(b)[1]})")
    ctx.check("newer version" in rb.message(b)[1], "the message for a later version says so")

    # ---- delete ----
    rb.select(b, imported_again)
    rb.click(b, "WID_RBL_DELETE")
    confirm(b, True)
    count -= 1
    rb.select(b, imported)
    rb.click(b, "WID_RBL_DELETE")
    ctx.check_eq(len(b.find_windows(CONFIRM)), 1, "delete asks first")
    confirm(b, False)
    ctx.check(imported in rb.presets(b), "'No' keeps the preset")
    rb.click(b, "WID_RBL_DELETE")
    confirm(b, True)
    ctx.check(imported not in rb.presets(b) and len(rb.presets(b)) == count - 1, "'Yes' deletes it")
    ctx.check_eq(rb.library(b)["selected"], 0, "and nothing is selected any more")

    # ---- load: double click, then paste ----
    b.key("escape")
    b.wait_frames(3)
    ctx.check(not b.find_windows(rb.PASTE), "the paste tool is not active")
    rb.double_click(b, junction)
    cb = rb.clipboard(b)
    ctx.check_eq((cb["preset"], cb["w"], cb["h"], cb["pieces"]), (junction, H, W, 29), "a double click loads the preset into the clipboard")
    ctx.check(len(b.find_windows(rb.PASTE)) == 1 and rb.lowered(b, rb.TOOLBAR, rb.rat("WID_RAT_PASTE")), "and starts the paste tool")
    rb.look_at(b, a_paste[0] + 3, a_paste[1] + 4)
    x, y = rb.screen_of(b, *a_paste)
    b.move(x, y)
    b.wait_frames(3)
    rb.select(b, junction)
    ctx.screenshot(b, "library")
    status = rb.paste_at(b, *a_paste, look=False)
    ctx.check_eq((status["state"], status["built"], status["failed"]), (rb.FINISHED, 29, 0), "the loaded preset is pasted")
    expected, w, h = rb.rotate_items(src["items"], W, H, 1)
    ctx.check(rb.canonical(rb.capture(b, *a_paste, w, h)["items"]) == rb.canonical(expected), "and is the railway that was saved")
    b.step(3)
    ctx.screenshot(b, "library_pasted")

    b.close_window(rb.LIBRARY, 0)
    b.wait_frames(2)
    rb.open_library(b)
    ctx.check_eq(rb.library(b)["selected"], junction, "the library opens with the preset that was used last")
    rb.select(b, terminus)
    rb.click(b, "WID_RBL_LOAD")
    ctx.check_eq(rb.clipboard(b)["preset"], terminus, "'Build' loads the selected preset")
    ctx.check(rb.clipboard(b)["text"] == src["text"], "which is the railway that was copied first")

    # ---- the presets of a game are listed in that game only ----
    names_a = ["Junction east", "Junction east", "Signal pair", "Terminus 4 tracks"]
    ctx.check_eq(rb.listed(b), names_a, "game A lists its presets and the global ones")
    file_before = preset_file.read_text(encoding="utf-8")
    b.save_game("blueprints_a")

    b.console("newgame 777")
    wait_game(b, "another game", key_not=key_a)
    key_b = rb.game_key(b)
    ctx.check(key_b not in (key_a, GLOBAL), f"another game has another id ({key_b})")
    rb.open_library(b)
    ctx.check_eq(rb.listed(b), ["Junction east", "Terminus 4 tracks"], "game B lists the global presets only")
    rb.click(b, "WID_RBL_SCOPE_GAME")
    ctx.check_eq(rb.listed(b), [], "and has no presets of its own")
    ctx.check_eq(len(rb.presets(b)), 4, "the presets of game A are still in the file")
    ctx.check(rb.clipboard(b)["text"] == src["text"], "the clipboard is kept for the session, so a railway can be taken to another game")
    only_b = rb.save_clipboard(b, "Only in B", this_game=True)
    ctx.check_eq(rb.presets(b)[only_b]["game"], key_b, "a preset saved for game B")
    ctx.check_eq(rb.listed(b), ["Only in B"], "is listed there")

    b.load_game("blueprints_a")
    wait_game(b, "game A loaded", key_not=key_b)
    ctx.check_eq(rb.game_key(b), key_a, "the loaded game has the id it was saved with")
    rb.open_library(b)
    rb.click(b, "WID_RBL_SCOPE_ALL")
    ctx.check_eq(rb.listed(b), names_a, "game A lists its presets again, and not the one of game B")
    rb.click(b, "WID_RBL_SCOPE_GAME")
    ctx.check_eq(rb.listed(b), ["Junction east", "Signal pair"], "'This game' shows the ones of game A")

    # ---- the program started again ----
    all_before = rb.presets(b)
    inst.stop()
    inst.start("-g", str(inst.dir / "save" / "blueprints_a.sav"), prepare=False)
    b = inst.bridge
    wait_game(b, "game A after a restart")
    ctx.check_eq(rb.game_key(b), key_a, "after a restart the game still has its id")
    ctx.check_eq(list(rb.presets(b).values()), list(all_before.values()), "and every preset is still there")
    rb.open_library(b)
    ctx.check_eq(rb.listed(b), names_a, "the library lists the presets of game A and the global ones")
    ctx.check_eq(rb.library(b)["selected"], 0, "the preset used last is remembered for a session only")
    ctx.check(rb.clipboard(b)["pieces"] == 0, "and so is the clipboard")

    # ---- a file of a newer version ----
    newer = "SJGRPP rail blueprints, version 9\n[preset]\nname=From the future\ndata=whatever\n"
    preset_file.write_text(newer, encoding="utf-8", newline="")
    b.call("rail_blueprints_reload")
    b.wait_frames(2)
    ctx.check_eq(rb.presets(b), {}, "a file of a newer version is not read")
    rb.copy_area(b, *a_src, W, H)
    rb.click(b, "WID_RBL_SAVE")
    rb.click_dropdown_item(b, 0)
    rb.type_text(b, "Mine")
    ctx.check(rb.close_messages(b) == 1 and not rb.presets(b), f"and saving says that it cannot be done ({rb.message(b)[1]})")
    ctx.check(preset_file.read_text(encoding="utf-8") == newer, "the file is left as it was")

    preset_file.write_text(file_before, encoding="utf-8", newline="")
    b.call("rail_blueprints_reload")
    b.wait_frames(2)
    ctx.check_eq(sorted(p["name"] for p in rb.presets(b).values()), names_a, "the file of this version is read again")

    ctx.check(not ctx.health_problems(), "no crash or error in the log")
