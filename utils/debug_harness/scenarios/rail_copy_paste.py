"""
Copy and paste of railways in single player, driven through the rail toolbar as a player does.

A small railway with every kind of piece (track, three kinds of signal, a depot, a bridge) is built with ordinary
commands, copied by dragging the copy tool over it and pasted elsewhere: as it is, after each rotation and mirror (with
the buttons and with the hotkeys of the paste window), on land where something is in the way, without money, and with
the rail type of the toolbar. Each paste is checked on the map (the ``tiles`` bridge command) and by copying the result
again, against transformations that rail_paste.py works out independently of the game.

Then the presets: saved for every game and for this game, pasted from the list, deleted, kept in a versioned file in the
personal directory, and filtered by game: a new game shows the presets of every game only, and loading the first game
(also after a restart of the program) shows its own again.
"""

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_paste as rp  # noqa: E402
import vehicle_list as vl  # noqa: E402
from transport import TUNNELBRIDGE, Builder, GameMap  # noqa: E402

SAMPLE_PIECES = 15   # 10 pieces of track, 3 signals, a depot and a bridge
SAVE = "rail_copy_paste"


def company_money(b) -> int:
    return b.obj("company", b.info()["local_company"], "money")["money"]


def check_area(ctx, b, clip: dict, x: int, y: int, what: str) -> None:
    """The map area at x, y holds exactly the railway of the clipboard."""
    ctx.check_eq(rp.rail_tiles(b, x - 1, y - 1, clip["w"] + 2, clip["h"] + 2),
                 {(px + 1, py + 1): v for (px, py), v in rp.expected_tiles(clip).items()}, f"{what}: the map has the railway, and nothing else")


def check_copy_back(ctx, b, gmap, clip: dict, x: int, y: int, what: str) -> None:
    """Copying the pasted railway gives the clipboard it was pasted from: signals, depot and bridge included."""
    again = rp.copy_area(b, gmap, x, y, clip["w"], clip["h"])
    ctx.check_eq(again, clip, f"{what}: a copy of the result is the clipboard that was pasted")


def paste_and_check(ctx, b, gmap, clip: dict, x: int, y: int, what: str) -> None:
    rp.start_paste(b)
    rp.point_paste(b, gmap, clip, x, y)
    st = rp.state(b)
    ctx.check_eq((st["fits"], st["blocked"]), (len(clip["pieces"]), 0), f"{what}: the preview says every piece fits")
    st = rp.paste_at(b, gmap, clip, x, y)
    ctx.check_eq((st["built"], st["already"], st["failed"], st["cancelled"]), (len(clip["pieces"]), 0, 0, 0), f"{what}: every piece is built")
    check_area(ctx, b, clip, x, y, what)


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "777", "-t", "1990"], lockstep=True)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(5)
    ctx.check(b.docmd("MoneyCheat", 0, 50_000_000)["success"], "money for the test")
    gmap = GameMap.fetch(b)
    areas = iter(rp.flat_areas(gmap, 8, 8, 10))
    sx, sy = next(areas)
    w, h = rp.SAMPLE_SIZE

    # ---- copy ----
    built = rp.build_sample(b, gmap, sx, sy)
    rp.open_toolbar(b)
    ctx.check(rp.toolbar(b) is not None, "the rail toolbar is open")
    ctx.check_eq(rp.clipboard(b), None, "nothing is copied at first")

    clip = rp.copy_area(b, gmap, sx, sy, w, h)
    ctx.check(clip is not None, "dragging the copy tool over the railway copies it")
    ctx.check_eq((clip["w"], clip["h"], len(clip["pieces"])), (w, h, SAMPLE_PIECES), "the clipboard has the area and its pieces")
    ctx.check_eq(rp.without_signal_dirs(clip), {rp.freeze(p) for p in built["pieces"]}, "the clipboard holds what was built: track, signals with type and variant, depot, bridge")
    dirs = {(dict(p)["x"], dict(p)["y"]): dict(p)["dirs"] for p in clip["pieces"] if dict(p)["kind"] == "signal"}
    ctx.check_eq({at: bin(d).count("1") for at, d in dirs.items()}, {(1, 2): 2, (3, 2): 1, (6, 0): 1},
                 "the block signal is two-way, the path signals face one way")
    ctx.check(len(b.find_windows(rp.PASTE)) == 1, "after a copy the paste tool is selected and its window is open")
    ctx.check("7 x 6" in rp.window_lines(b)[0] and str(SAMPLE_PIECES) in rp.window_lines(b)[0], f"the paste window tells what is copied ({rp.window_lines(b)[0]})")

    # ---- paste as copied ----
    px, py = next(areas)
    rp.point_paste(b, gmap, clip, px, py)
    st = rp.state(b)
    cost = st["cost"]
    ctx.check_eq(st["cursor"], gmap.tile(*rp.paste_cursor(clip, px, py)), "the preview follows the pointer")
    ctx.check_eq((st["fits"], st["present"], st["blocked"]), (SAMPLE_PIECES, 0, 0), "the preview says every piece fits on free flat land")
    ctx.check(cost > 0 and f"{cost:,}" in rp.window_lines(b)[1], f"the paste window shows the cost before the click ({rp.window_lines(b)[1]})")
    marks = rp.preview(b)
    ctx.check_eq({t: (m["fits"], m["blocked"]) for t, m in marks.items() if m["fits"] or m["blocked"]},
                 {gmap.tile(px + x, py + y): (bits, 0) for (x, y), (kind, _, bits) in rp.expected_tiles(clip).items() if bits},
                 "the preview draws each piece of track on its tile")
    ctx.check_eq({t for t, m in marks.items() if m["square"] == 1}, {gmap.tile(px + 2, py + 1)} | {gmap.tile(px + x, py + 4) for x in range(4)},
                 "the preview outlines the depot and the bridge from end to end")
    ctx.check_eq(rp.rail_tiles(b, px - 1, py - 1, w + 2, h + 2), {}, "pointing builds nothing")
    ctx.screenshot(b, "preview")

    money = company_money(b)
    st = rp.paste_at(b, gmap, clip, px, py)
    ctx.check_eq((st["total"], st["built"], st["already"], st["failed"], st["cancelled"]), (SAMPLE_PIECES, SAMPLE_PIECES, 0, 0, 0), "a click builds every piece")
    ctx.check_eq(money - company_money(b), cost, "the paste costs what the window said")
    ctx.check("Built: 15, already there: 0, failed: 0" in rp.window_lines(b)[3], f"the paste window ends with a summary ({rp.window_lines(b)[3]})")
    check_area(ctx, b, clip, px, py, "paste")
    ctx.screenshot(b, "pasted")

    # The same place again: nothing to pay, nothing fails, the map stays as it is.
    rp.point_paste(b, gmap, clip, px, py)
    ctx.check_eq(rp.state(b)["cost"], 0, "pasting over the same railway would cost nothing")
    money = company_money(b)
    st = rp.paste_at(b, gmap, clip, px, py)
    ctx.check(st["failed"] == 0 and st["already"] >= SAMPLE_PIECES - 3, f"pasting over the same railway: the pieces are there already ({st})")
    ctx.check_eq(company_money(b), money, "and it costs nothing")
    check_area(ctx, b, clip, px, py, "paste twice")
    check_copy_back(ctx, b, gmap, clip, px, py, "paste")

    # ---- rotations and mirrors ----
    inverse = {"rotate_left": "rotate_right", "rotate_right": "rotate_left", "mirror_x": "mirror_x", "mirror_y": "mirror_y"}
    for how, hotkey in (("rotate_right", False), ("rotate_left", True), ("mirror_x", False), ("mirror_y", True)):
        what = f"{how} ({'hotkey' if hotkey else 'button'})"
        rp.start_paste(b)
        rp.transform(b, how, hotkey)
        turned = rp.transform_clip(clip, how)
        ctx.check_eq(rp.clipboard(b), turned, f"{what}: the clipboard is transformed")
        tx, ty = next(areas)
        paste_and_check(ctx, b, gmap, turned, tx, ty, what)
        if how == "rotate_right":
            ctx.screenshot(b, "rotated")
        check_copy_back(ctx, b, gmap, turned, tx, ty, what)
        rp.start_paste(b)
        rp.transform(b, inverse[how], not hotkey)
        ctx.check_eq(rp.clipboard(b), clip, f"{what}: {inverse[how]} gives the copy back")

    # Several at once: a quarter turn and a mirror.
    rp.transform(b, "rotate_left")
    rp.transform(b, "mirror_y")
    turned = rp.transform_clip(rp.transform_clip(clip, "rotate_left"), "mirror_y")
    ctx.check_eq(rp.clipboard(b), turned, "rotate left, then mirror: the clipboard is transformed")
    tx, ty = next(areas)
    paste_and_check(ctx, b, gmap, turned, tx, ty, "rotate left, then mirror")
    check_copy_back(ctx, b, gmap, turned, tx, ty, "rotate left, then mirror")
    clip = turned

    # ---- something in the way, and no money ----
    bx, by = next(areas)
    blocked_track = next(dict(p) for p in clip["pieces"] if dict(p)["kind"] == "signal" and dict(p)["type"] == rp.SIGTYPE_PBS_ONEWAY)
    obstacle = gmap.tile(bx + blocked_track["x"], by + blocked_track["y"])
    ctx.check(b.docmd("BuildRoadDepot", obstacle, 0, 0)["success"], "a road depot is built where a piece of track with a signal would go")
    rp.start_paste(b)
    rp.point_paste(b, gmap, clip, bx, by)
    st = rp.state(b)
    ctx.check_eq((st["fits"], st["blocked"]), (SAMPLE_PIECES - 2, 2), "the preview says the track on that tile and its signal do not fit")
    marks = rp.preview(b)
    ctx.check_eq({t: m["blocked"] for t, m in marks.items() if m["blocked"] or m["square"] == 2}, {obstacle: 1 << blocked_track["track"]},
                 "the preview marks that piece of track as blocked, and no other")
    ctx.check("2 of 15 pieces do not fit" in rp.window_lines(b)[2], f"the paste window tells how many pieces do not fit ({rp.window_lines(b)[2]})")
    cost = st["cost"]
    ctx.check("not enough money" not in rp.window_lines(b)[1], "with money, the cost has no warning")
    ctx.screenshot(b, "preview_blocked")

    money = company_money(b)
    ctx.check(b.docmd("MoneyCheat", 0, -(money - cost // 20))["success"], "the company is made poor")
    rp.settle(b)
    b.step(40)   # the preview is refreshed twice a second
    rp.point_paste(b, gmap, clip, bx, by)
    ctx.check("not enough money" in rp.window_lines(b)[1], f"without money, the cost has a warning ({rp.window_lines(b)[1]})")
    poor = rp.state(b)
    ctx.check_eq((poor["fits"], poor["blocked"], poor["cost"]), (SAMPLE_PIECES - 2, 2, cost), "and the preview still tells what fits on the land, and the whole cost")
    ctx.screenshot(b, "preview_no_money")
    st = rp.paste_at(b, gmap, clip, bx, by)
    ctx.check(st["failed"] >= 2 and st["built"] + st["already"] + st["failed"] == SAMPLE_PIECES and st["built"] < SAMPLE_PIECES - 2 and not st["running"],
              f"a paste without enough money goes through all its pieces and ends: what can't be paid fails ({st})")
    ctx.check(not b.find_windows("ErrorMessage"), "the failed pieces open no error window")

    ctx.check(b.docmd("MoneyCheat", 0, 50_000_000)["success"], "the company gets money again")
    rp.settle(b)
    already = st["built"]
    st = rp.paste_at(b, gmap, clip, bx, by)
    ctx.check_eq((st["failed"], st["cancelled"]), (2, 0), "with money: the two blocked pieces fail")
    ctx.check(st["built"] + st["already"] == SAMPLE_PIECES - 2 and st["already"] >= already - 3, f"the pieces that fit are built, or were there from the paste before ({st})")
    ctx.check("failed: 2" in rp.window_lines(b)[3], f"the summary counts the failed pieces ({rp.window_lines(b)[3]})")
    expected = {(x + 1, y + 1): v for (x, y), v in rp.expected_tiles(clip).items() if (x, y) != (blocked_track["x"], blocked_track["y"])}
    ctx.check_eq(rp.rail_tiles(b, bx - 1, by - 1, clip["w"] + 2, clip["h"] + 2), expected, "the map has every piece but the blocked ones")
    ctx.screenshot(b, "pasted_around_obstacle")

    # ---- the rail type of the toolbar ----
    rp.open_toolbar(b, 1)
    rp.start_paste(b)
    b.click_widget(rp.PASTE, 0, rp.rpt("WID_RPT_RAILTYPE"))
    b.wait_frames(3)
    ctx.check_eq(sorted(vl.dropdown_items(b)), [0, 1], "the paste window offers the rail types as copied, or the rail type of the toolbar")
    vl.click_dropdown_item(b, 1)
    rp.settle(b)
    ctx.check_eq(rp.state(b)["mode"], 1, "the rail type of the toolbar is chosen")
    ex, ey = next(areas)
    paste_and_check(ctx, b, gmap, clip, ex, ey, "electrified")
    electrified = rp.copy_area(b, gmap, ex, ey, clip["w"], clip["h"])
    ctx.check_eq({dict(p)["railtype"] for p in electrified["pieces"]}, {"ELRL"}, "every piece is built with the rail type of the toolbar (electrified)")
    ctx.check_eq({tuple((k, "RAIL" if k == "railtype" else v) for k, v in p) for p in electrified["pieces"]}, clip["pieces"], "and is the copied railway otherwise")
    rp.start_paste(b)
    b.click_widget(rp.PASTE, 0, rp.rpt("WID_RPT_RAILTYPE"))
    b.wait_frames(3)
    vl.click_dropdown_item(b, 0)
    rp.settle(b)
    ctx.check_eq(rp.state(b)["mode"], 0, "back to the rail types as copied")

    # ---- a tunnel: both ends are copied, and it fits only where the hill is the same ----
    slopes = (3, 6, 9, 12)   # inclined: where a tunnel can start
    sites = [(x, y) for y in range(20, gmap.sy - 20) for x in range(20, gmap.sx - 20) if gmap.slope[gmap.tile(x, y)] in slopes and gmap.is_free(x, y)][:3000]
    tests = Builder(b, log=lambda text: None).test_many([("BuildTunnel", gmap.tile(x, y), rp.TRANSPORT_RAIL, 0) for x, y in sites])
    cost, (ux, uy) = min((r["cost"], at) for r, at in zip(tests, sites) if r["success"])
    ctx.check(b.docmd("BuildTunnel", gmap.tile(ux, uy), rp.TRANSPORT_RAIL, 0)["success"], f"a rail tunnel is built at {ux},{uy}")
    around = rp.rail_tiles(b, ux - 20, uy - 20, 41, 41)
    ends = sorted((x + ux - 20, y + uy - 20) for (x, y), v in around.items() if v[0] == TUNNELBRIDGE)
    ctx.check(len(ends) == 2 and (ux, uy) in ends and (ends[0][0] == ends[1][0] or ends[0][1] == ends[1][1]), f"it has two ends ({ends})")
    (x1, y1), (x2, y2) = ends
    tw, th = x2 - x1 + 1, y2 - y1 + 1
    rp.open_toolbar(b)
    tunnel = rp.copy_area(b, gmap, x1, y1, tw, th)
    ctx.check_eq(tunnel, {"w": tw, "h": th, "pieces": {rp.freeze({"kind": "tunnel", "x": 0, "y": 0, "x2": x2 - x1, "y2": y2 - y1, "railtype": "RAIL"})}},
                 "the copy of the area with both ends holds the tunnel")
    if max(tw, th) > 2:
        part = rp.copy_area(b, gmap, x1, y1, tw - (tw > 1), th - (th > 1))
        ctx.check_eq(part, tunnel, "an area with one end of the tunnel copies nothing: the clipboard stays")
        ctx.check(len(b.find_windows("ErrorMessage")) == 1, "and a message says there is no railway in the area")
        b.close_window("ErrorMessage", 0)
        rp.settle(b)
    for end in ends:
        ctx.check(b.docmd("LandscapeClear", gmap.tile(*end))["success"] or rp.rail_tiles(b, x1, y1, tw, th) == {}, "the tunnel is removed")
    ctx.check_eq(rp.rail_tiles(b, x1, y1, tw, th), {}, "the hill has no tunnel any more")

    rp.start_paste(b)
    rp.transform(b, "rotate_right")
    turned = rp.transform_clip(tunnel, "rotate_right")
    rp.point_paste(b, gmap, turned, x1, y1)
    st = rp.state(b)
    ctx.check_eq((st["fits"], st["blocked"]), (0, 1), "rotated, the tunnel does not fit in this hill")
    st = rp.paste_at(b, gmap, turned, x1, y1)
    ctx.check_eq((st["built"], st["failed"]), (0, 1), "and a paste builds nothing: the land is not changed")
    rp.transform(b, "rotate_left")
    rp.point_paste(b, gmap, tunnel, x1, y1)
    st = rp.state(b)
    ctx.check_eq((st["fits"], st["blocked"]), (1, 0), "as copied, the tunnel fits where it was")
    ctx.check(0 < st["cost"] <= cost, f"for the cost of the tunnel, less the land that is cleared already ({st['cost']} of {cost})")
    money, tunnel_cost = company_money(b), st["cost"]
    st = rp.paste_at(b, gmap, tunnel, x1, y1)
    ctx.check_eq((st["built"], st["failed"]), (1, 0), "and a paste builds it")
    ctx.check_eq(money - company_money(b), tunnel_cost, "for the cost the window said")
    ctx.check_eq(rp.rail_tiles(b, x1, y1, tw, th), {(0, 0): (TUNNELBRIDGE, 0, 0), (x2 - x1, y2 - y1): (TUNNELBRIDGE, 0, 0)}, "the tunnel is back, with both ends")
    ctx.check_eq(rp.copy_area(b, gmap, x1, y1, tw, th), tunnel, "and a copy of it is the clipboard that was pasted")
    ctx.screenshot(b, "tunnel")

    # ---- presets ----
    presets_file = inst.dir / "rail_presets.json"
    ctx.check(not presets_file.exists(), "there is no presets file before a preset is saved")
    gid = rp.game_id(b)
    ctx.check(gid != 0, f"the game has an id ({gid})")

    for _ in range(2):   # under the harness, the first click after a drop down list only ends that list
        if not b.find_windows(rp.PRESETS):
            b.click_widget(rp.PASTE, 0, rp.rpt("WID_RPT_PRESETS"))
            rp.settle(b)
    ctx.check(len(b.find_windows(rp.PRESETS)) == 1, "the paste window opens the presets window")
    ctx.check_eq(rp.presets_window(b)["rows"], [], "which is empty at first")

    rp.copy_area(b, gmap, sx, sy, w, h)
    original = rp.clipboard(b)
    win = rp.save_preset(b, "junction", "global")
    ctx.check_eq(win["rows"], [("junction", "global", w, h, SAMPLE_PIECES)], "the clipboard is saved as a preset for every game")
    rp.start_paste(b)
    rp.transform(b, "rotate_right")
    rotated = rp.clipboard(b)
    win = rp.save_preset(b, "yard 2", "game")
    ctx.check_eq(win["rows"], [("junction", "global", w, h, SAMPLE_PIECES), ("yard 2", "game", h, w, SAMPLE_PIECES)], "the rotated clipboard is saved as a preset for this game")
    ctx.screenshot(b, "presets")

    stored = json.loads(presets_file.read_text(encoding="utf-8"))
    ctx.check_eq(stored["version"], 1, "the presets file in the personal directory has a version")
    ctx.check_eq([(p["name"], p["scope"], p.get("game_id")) for p in stored["presets"]], [("junction", "global", None), ("yard 2", "game", gid)],
                 "it holds both presets; the one of this game carries the id of the game")
    ctx.check_eq([rp.clip_of(p) for p in stored["presets"]], [original, rotated], "and their pieces")

    # Paste a preset: copy something else first, so the clipboard has to come from the preset.
    small = rp.copy_area(b, gmap, sx, sy + 2, 3, 1)
    ctx.check_eq(len(small["pieces"]), 4, "another copy replaces the clipboard (3 pieces of track and a signal)")
    win = rp.select_preset(b, "junction", "global")
    ctx.check_eq(win["selected"], 0, "a click selects a preset")
    b.click_widget(rp.PRESETS, 0, rp.rpp("WID_RPP_LOAD"))
    rp.settle(b)
    ctx.check_eq(rp.clipboard(b), original, "'Paste' takes the preset as the clipboard")
    ctx.check(len(b.find_windows(rp.PASTE)) == 1, "and selects the paste tool")
    lx, ly = next(areas)
    paste_and_check(ctx, b, gmap, original, lx, ly, "preset")
    check_copy_back(ctx, b, gmap, original, lx, ly, "preset")

    # Save under the same name: replaced. Delete: gone, also from the file.
    small = rp.copy_area(b, gmap, sx, sy + 2, 3, 1)
    win = rp.save_preset(b, "junction", "global")
    ctx.check_eq(win["rows"][0], ("junction", "global", 3, 1, 4), "saving under the name of a preset replaces it")
    win = rp.save_preset(b, "scrap", "global")
    ctx.check_eq(len(win["rows"]), 3, "a third preset")
    rp.select_preset(b, "scrap", "global")
    b.click_widget(rp.PRESETS, 0, rp.rpp("WID_RPP_DELETE"))
    rp.settle(b)
    ctx.check_eq(rp.preset_names(b), [("junction", "global"), ("yard 2", "game")], "'Delete' removes the selected preset")
    ctx.check_eq([p["name"] for p in json.loads(presets_file.read_text(encoding="utf-8"))["presets"]], ["junction", "yard 2"], "also from the file")

    # ---- presets of this game: by the id of the game ----
    b.save_game(SAVE)
    b.console("newgame 4321")
    b.wait_until(lambda b: b.info()["game_mode"] == "normal" and rp.game_id(b) != gid, timeout=120, what="the new game")
    b.step(5)
    ctx.check(rp.game_id(b) not in (0, gid), "a new game has another id")
    ctx.check_eq(rp.preset_names(b), [("junction", "global")], "another game shows the presets of every game, not those of the first game")
    ctx.check_eq(rp.clipboard(b), small, "the clipboard is kept from one game to the next")
    win = rp.save_preset(b, "yard 2", "game")
    ctx.check_eq([(r[0], r[1]) for r in win["rows"]], [("junction", "global"), ("yard 2", "game")], "the new game saves a preset of its own under the same name")
    ctx.check_eq(win["rows"][1][2:], (3, 1, 4), "which is its own")
    b.close_window(rp.PRESETS, 0)

    # Bridge.load_game waits for an older game than the current one; here the game to load is the older-started one.
    b.console("list_saves")
    out = b.console(f"load {SAVE}")
    ctx.check(not out, f"the savegame of the first game is loaded ({out})")
    b.wait_until(lambda b: b.info()["game_mode"] == "normal" and rp.game_id(b) == gid, timeout=120, what="the savegame of the first game")
    b.step(5)
    ctx.check_eq(rp.game_id(b), gid, "loading the savegame of the first game gives its id back")
    win = rp.open_presets(b)
    ctx.check_eq(win["rows"], [("junction", "global", 3, 1, 4), ("yard 2", "game", h, w, SAMPLE_PIECES)], "and its own preset is listed again, not the one of the other game")
    ctx.check_eq(len(json.loads(presets_file.read_text(encoding="utf-8"))["presets"]), 3, "the file holds the presets of both games")

    # ---- the presets survive a restart of the program ----
    inst.stop()
    inst.start("-g", str(inst.dir / "save" / f"{SAVE}.sav"), prepare=False)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="the savegame after a restart")
    b.step(5)
    ctx.check_eq(rp.game_id(b), gid, "after a restart the savegame has the same id")
    ctx.check_eq(rp.clipboard(b), None, "the clipboard is not kept over a restart")
    ctx.check_eq(rp.open_presets(b)["rows"], [("junction", "global", 3, 1, 4), ("yard 2", "game", h, w, SAMPLE_PIECES)], "and the presets are read from the file")
    rp.open_toolbar(b)
    rp.select_preset(b, "yard 2", "game")
    b.click_widget(rp.PRESETS, 0, rp.rpp("WID_RPP_LOAD"))
    rp.settle(b)
    ctx.check_eq(rp.clipboard(b), rotated, "a preset saved before the restart is pasted as it was saved")

    # A presets file of a newer version is left alone.
    newer = json.loads(presets_file.read_text(encoding="utf-8"))
    newer["version"] = 99
    presets_file.write_text(json.dumps(newer), encoding="utf-8")
    b.close_window(rp.PRESETS, 0)
    ctx.check_eq(rp.open_presets(b)["rows"], [], "a presets file of a newer version is not read")
    b.click_widget(rp.PRESETS, 0, rp.rpp("WID_RPP_SAVE_GLOBAL"))
    rp.settle(b)
    if b.find_windows("QueryString"):
        b.text("lost")
        b.key("enter")
        rp.settle(b)
    ctx.check_eq(json.loads(presets_file.read_text(encoding="utf-8")), newer, "and is not overwritten")
