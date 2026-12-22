"""
Subsidies window: in a game with sectors the window has an 'Only my sectors' button. With the button down, only the
subsidies with both the source and the destination in sectors the company owns building rights in are listed.

Offers three subsidies (both ends in sector A, from A to another sector B, and both ends outside A) and checks the
button, that all three are listed by default, that with no rights none is listed, that buying A lists the one inside A,
that buying B adds the one from A to B, that a click on a line of the filtered list goes to that subsidy, that the
button up lists everything again, that the choice is kept when the window is opened again, and that a game without
sectors has no such button.
"""

import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import widget  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 3, "max_no_competitors": 0, "vehicle_breakdowns": 0, "industry_density": 4},
    "economy": {"sectors": "true", "sector_size": 2048, "sector_price_per_tile": 100},
}
NO_SECTORS = {**CONFIG, "economy": {"sectors": "false"}}

OWNER_DEITY = 31
SOURCE_INDUSTRY, SOURCE_TOWN = 0, 1
PASSENGERS = 0


def wid(name: str) -> int:
    return widget("subsidy_widget.h", "enum SubsidyListWidgets", name)


def sector_of(b, tile: int) -> int:
    return int(re.search(r"sector (-?\d+)", " ".join(b.console(f"sectors {tile}")))[1])


def read_ends(b) -> list[dict]:
    """The towns and industries of the map: what a subsidy can run between, with the sectors of their corners."""
    mx = b.info()["map"]["x"]
    ends = []
    for t in b.objs("town"):
        tile = b.obj("town", t, "xy")["xy"]
        ends.append({"type": SOURCE_TOWN, "id": t, "tile": tile, "sectors": {sector_of(b, tile)}})
    for i in b.objs("industry"):
        loc = b.obj("industry", i, "location.tile", "location.w", "location.h")
        t, w, h = loc["location.tile"], loc["location.w"], loc["location.h"]
        ends.append({"type": SOURCE_INDUSTRY, "id": i, "tile": t,
                     "sectors": {sector_of(b, c) for c in (t, t + w - 1, t + (h - 1) * mx, t + (h - 1) * mx + w - 1)}})
    return ends


def state(b) -> dict:
    """The subsidies window: the button and the listed subsidies."""
    on, usable, shown, offered, awarded = b.get("subsidy_list.window")["subsidy_list.window"].split("|")
    ids = lambda text: [int(x) for x in text.split(",") if x]  # noqa: E731
    return {"on": on == "1", "usable": usable == "1", "shown": shown == "1", "offered": ids(offered), "awarded": ids(awarded)}


def widgets_of(b) -> dict:
    return {w["index"]: w for w in b.widgets("SubsidyList", 0)["widgets"] if w.get("index", -1) >= 0 and w["width"] > 0 and w["height"] > 0}


def offer(ctx, b, src: dict, dst: dict, what: str) -> int:
    """Offer a subsidy like a game script does; returns its id."""
    before = set(state(b)["offered"])
    payload = struct.pack("<BHBHB", PASSENGERS, src["id"], src["type"], dst["id"], dst["type"])
    res = b.call("docmd_hex", "as", OWNER_DEITY, "CreateSubsidy", 0, payload.hex())
    ctx.check(res["success"], f"offer a subsidy {what}: {res.get('error')}")
    b.step(2)
    new = set(state(b)["offered"]) - before
    ctx.check_eq(len(new), 1, f"the subsidy {what} is listed")
    return new.pop()


def shot(ctx, b, label: str) -> None:
    """A screenshot without the cursor and its tooltip over the window."""
    b.call("move", 900, 500)
    b.step(2)
    ctx.screenshot(b, label)


def open_list(b) -> None:
    b.call("show", "subsidies")
    b.step(2)


def run(ctx):
    button = wid("WID_SUL_OWN_SECTORS")
    panel = wid("WID_SUL_PANEL")
    scrollbar = wid("WID_SUL_SCROLLBAR")

    inst = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    mx = b.info()["map"]["x"]

    # Sector A with two towns or industries, and two more in two other sectors B and C.
    ends = [e for e in read_ends(b) if len(e["sectors"]) == 1 and -1 not in e["sectors"]]
    by_sector: dict[int, list[dict]] = {}
    for e in ends:
        by_sector.setdefault(next(iter(e["sectors"])), []).append(e)
    sector_a = next(s for s, es in sorted(by_sector.items()) if len(es) >= 2)
    sector_b, sector_c = [s for s in sorted(by_sector) if s != sector_a][:2]
    a1, a2 = by_sector[sector_a][:2]
    b1, c1 = by_sector[sector_b][0], by_sector[sector_c][0]
    ctx.note(f"sectors A {sector_a}, B {sector_b}, C {sector_c}")

    open_list(b)
    ctx.check_eq(state(b)["offered"], [], "no subsidies at the start of the game")

    # The button.
    widgets = widgets_of(b)
    ctx.check(button in widgets and "Only my sectors" in widgets[button]["text"], f"there is an 'Only my sectors' button ({widgets.get(button, {}).get('text')})")
    ctx.check(widgets[button]["y"] + widgets[button]["height"] <= widgets[panel]["y"], "it is above the list")
    st = state(b)
    ctx.check(st["shown"] and st["usable"] and not st["on"], "it is enabled and off by default")
    ctx.check(not widgets[button]["disabled"] and not widgets[button]["lowered"], "and drawn like that")

    # Offered in this order, so that the first line of the filtered list is not the first subsidy.
    outside = offer(ctx, b, b1, c1, "from sector B to sector C")
    inside = offer(ctx, b, a1, a2, "inside sector A")
    crossing = offer(ctx, b, a1, b1, "from sector A to sector B")
    everything = sorted([outside, inside, crossing])
    ctx.check_eq(state(b)["offered"], everything, "with the button up every subsidy is listed")
    ctx.check_eq(widgets_of(b)[scrollbar]["scroll"]["count"], 7, "two titles, an empty line, three subsidies and one 'None'")
    shot(ctx, b, "all_subsidies")

    # No rights anywhere: nothing is listed.
    b.click_widget("SubsidyList", 0, button)
    b.step(2)
    st = state(b)
    ctx.check(st["on"] and widgets_of(b)[button]["lowered"], "a click lowers the button")
    ctx.check_eq(st["offered"], [], "without building rights anywhere no subsidy is listed")
    ctx.check_eq(widgets_of(b)[scrollbar]["scroll"]["count"], 5, "the list is two titles, an empty line and two times 'None'")
    shot(ctx, b, "no_rights")

    # Rights in A: only the subsidy with both ends in A.
    res = b.docmd("BuySectorRights", 0, sector_a)
    ctx.check(res["success"], f"buy sector A: {res.get('error')}")
    b.step(2)
    ctx.check_eq(state(b)["offered"], [inside], "with rights in A only the subsidy inside A is listed, without opening the window again")
    ctx.check_eq(widgets_of(b)[scrollbar]["scroll"]["count"], 5, "the list is one line shorter than two subsidies")
    shot(ctx, b, "sector_a")

    # A click on the first subsidy of the filtered list goes to that subsidy, not to the first one of the game.
    far = b1["tile"]
    b.console(f"scrollto instant {far}")
    b.step(5)
    b.wait_frames(2)
    area = widgets_of(b)[panel]
    line = (area["height"] - 4) // widgets_of(b)[scrollbar]["scroll"]["capacity"]
    centre = (b.info()["screen"]["width"] // 2, b.info()["screen"]["height"] // 2)

    def off_centre(e: dict) -> int:
        pt = b.tile_screen(e["tile"] % mx, e["tile"] // mx)
        return abs(pt["x"] - centre[0]) + abs(pt["y"] - centre[1])

    ctx.check(off_centre(b1) < 200, f"the main view is at the source of the hidden subsidy ({off_centre(b1)} pixels from the centre)")
    b.click(area["x"] + 60, area["y"] + 2 + line + line // 2)
    for _ in range(200):   # The main view scrolls there smoothly.
        if off_centre(a1) < 200:
            break
        b.step(2)
        b.wait_frames(2)
    ctx.check(off_centre(a1) < 200, f"a click on the first listed subsidy shows its source ({off_centre(a1)} pixels from the centre)")
    ctx.check(off_centre(b1) > 200, f"and not the source of the hidden subsidy before it ({off_centre(b1)} pixels from the centre)")

    # Rights in B as well: the subsidy from A to B joins; the one from B to C stays hidden.
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 10_000_000)
    res = b.docmd("BuySectorRights", 0, sector_b)
    ctx.check(res["success"], f"buy sector B: {res.get('error')}")
    b.step(2)
    ctx.check_eq(state(b)["offered"], sorted([inside, crossing]), "with rights in A and B the subsidy from A to B is listed too, the one to C is not")
    shot(ctx, b, "sectors_a_b")

    # The choice is kept when the window is opened again.
    b.close_window("SubsidyList", 0)
    b.step(2)
    open_list(b)
    st = state(b)
    ctx.check(st["on"] and widgets_of(b)[button]["lowered"], "the button is still down in a window opened again")
    ctx.check_eq(st["offered"], sorted([inside, crossing]), "and the list is still filtered")

    # The button up: everything again.
    b.click_widget("SubsidyList", 0, button)
    b.step(2)
    st = state(b)
    ctx.check(not st["on"] and not widgets_of(b)[button]["lowered"], "a second click raises the button")
    ctx.check_eq(st["offered"], everything, "and every subsidy is listed again")

    # Rights in C too: everything is listed with the button down.
    b.click_widget("SubsidyList", 0, button)
    res = b.docmd("BuySectorRights", 0, sector_c)
    ctx.check(res["success"], f"buy sector C: {res.get('error')}")
    b.step(2)
    ctx.check_eq(state(b)["offered"], everything, "with rights in A, B and C all three are listed with the button down")

    # A game without sectors: no button, and nothing is hidden.
    inst2 = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=NO_SECTORS, name="no_sectors")
    b2 = inst2.bridge
    b2.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    open_list(b2)
    ends2 = read_ends(b2)
    first = offer(ctx, b2, ends2[0], ends2[1], "in a game without sectors")
    widgets2 = widgets_of(b2)
    st2 = state(b2)
    ctx.check(button not in widgets2 and not st2["shown"], "a game without sectors has no 'Only my sectors' button")
    ctx.check_eq(st2["offered"], [first], "and its subsidies are listed")
    ctx.check(widgets2[panel]["y"] < widgets[panel]["y"], "the list starts directly below the title bar")
    shot(ctx, b2, "no_sectors")
