"""
Smallmap: the 'Hide unsectored' button of the industry map hides the industries outside the sectors the company owns
building rights in, and the screenshot button is an icon button in the button column instead of a text button below.

Checks where the two buttons are, that the screenshot button saves a screenshot, that with no rights every industry is
hidden, that buying a sector with an industry brings that one back, that with rights everywhere nothing is hidden,
and that the button is disabled in a game without sectors.
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import read_png, widget  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 4, "max_no_competitors": 0, "vehicle_breakdowns": 0, "industry_density": 4},
    "economy": {"sectors": "true", "sector_size": 2048, "sector_price_per_tile": 100},
}
NO_SECTORS = {**CONFIG, "economy": {"sectors": "false"}}


def wid(name: str) -> int:
    return widget("smallmap_widget.h", "enum SmallMapWidgets", name)


def sector_of(b, tile: int) -> int:
    return int(re.search(r"sector (-?\d+)", " ".join(b.console(f"sectors {tile}")))[1])


def sector_ids(b) -> list[int]:
    return [int(m[1]) for line in b.console("sectors") if (m := re.match(r"^\s*(\d+): '", line))]


def open_industry_map(b, step) -> tuple[int, dict]:
    """Open the smallmap in industry mode; returns the window number and its visible widgets by index."""
    b.call("show", "smallmap")
    step()
    num = b.find_windows("SmallMap")[0]["number"]
    b.click_widget("SmallMap", num, wid("WID_SM_INDUSTRIES"))
    step()
    # Show the whole map: zoom out, and centre it on the middle of the map.
    mx, my = b.info()["map"]["x"], b.info()["map"]["y"]
    b.console(f"scrollto {(my // 2) * mx + mx // 2}")
    step()
    for _ in range(3):
        b.click_widget("SmallMap", num, wid("WID_SM_ZOOM_OUT"))
        step()
    b.click_widget("SmallMap", num, wid("WID_SM_CENTERMAP"))
    step()
    return num, widgets_of(b, num)


def widgets_of(b, num: int) -> dict:
    return {w["index"]: w for w in b.widgets("SmallMap", num)["widgets"] if "index" in w and w["width"] > 0 and w["height"] > 0}


def map_pixels(ctx, b, num: int, label: str) -> list:
    """The pixels of the map of the smallmap, in a new screenshot."""
    area = widgets_of(b, num)[wid("WID_SM_MAP")]
    width, _, pixels = read_png(ctx.screenshot(b, label))
    return [pixels[y * width + x] for y in range(area["y"], area["y"] + area["height"]) for x in range(area["x"], area["x"] + area["width"])]


def industry_sectors(b) -> dict[int, set[int]]:
    """For every industry, the sectors of the corners of its location: it is shown when the company owns one of them."""
    mx = b.info()["map"]["x"]
    out = {}
    for i in b.objs("industry"):
        loc = b.obj("industry", i, "location.tile", "location.w", "location.h")
        t, w, h = loc["location.tile"], loc["location.w"], loc["location.h"]
        out[i] = {sector_of(b, c) for c in (t, t + w - 1, t + (h - 1) * mx, t + (h - 1) * mx + w - 1)}
    return out


def run(ctx):
    hide = wid("WID_SM_HIDE_UNSECTORED")
    shot = wid("WID_SM_SCREENSHOT")

    inst = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    company = b.info().get("local_company", 0)
    industries = industry_sectors(b)
    ctx.check(len(industries) >= 4, f"the map has industries ({len(industries)})")

    num, widgets = open_industry_map(b, lambda: b.step(2))

    # Where the buttons are.
    area, heat, served = widgets[wid("WID_SM_MAP")], widgets[wid("WID_SM_SHOW_HEAT")], widgets[wid("WID_SM_HIDE_SERVED")]
    ctx.check(shot in widgets and widgets[shot]["x"] >= area["x"] + area["width"] and widgets[shot]["y"] < area["y"] + area["height"],
              f"the screenshot button is in the button column right of the map ({widgets.get(shot)})")
    ctx.check("text" not in widgets[shot] or widgets[shot]["width"] <= 2 * widgets[wid("WID_SM_ZOOM_IN")]["width"], "the screenshot button is an icon button")
    bottom = [w for w in widgets.values() if w["y"] >= heat["y"] and w.get("text")]
    ctx.note(str([w["text"] for w in sorted(bottom, key=lambda w: w["x"])]))
    ctx.check(not any("Screenshot" in w["text"] for w in bottom), "no screenshot button in the bottom row")
    ctx.check(hide in widgets and "Hide unsectored" in widgets[hide]["text"], f"there is a 'Hide unsectored' button ({widgets.get(hide, {}).get('text')})")
    ctx.check_eq(widgets[hide]["x"] + widgets[hide]["width"], heat["x"], "it is directly left of the density button")
    ctx.check_eq(served["x"] + served["width"], widgets[hide]["x"], "and directly right of 'Hide served'")
    ctx.check(not widgets[hide]["disabled"] and not widgets[hide]["lowered"], "it is enabled and off by default")

    # The screenshot button saves a screenshot of the map.
    seq = b.log(0)["last_seq"]
    b.click_widget("SmallMap", num, shot)
    b.step(3)
    saved = [line["text"] for line in b.log(seq)["lines"] if "Screenshot successfully saved" in line["text"]]
    ctx.check(len(saved) == 1, f"a click on the screenshot button saves a screenshot ({saved})")

    # No rights anywhere: hiding the unsectored industries hides them all.
    full = map_pixels(ctx, b, num, "all_industries")
    b.click_widget("SmallMap", num, wid("WID_SM_DISABLE_ALL"))
    b.step(2)
    none = map_pixels(ctx, b, num, "no_industries")
    b.click_widget("SmallMap", num, wid("WID_SM_ENABLE_ALL"))
    b.step(2)
    ctx.check(full != none, "industries are drawn in the map")

    b.click_widget("SmallMap", num, hide)
    b.step(2)
    ctx.check(widgets_of(b, num)[hide]["lowered"], "a click lowers the button")
    ctx.check(map_pixels(ctx, b, num, "hide_no_rights") == none, "without building rights anywhere, every industry is hidden")

    # Rights in one sector with an industry: that industry is back, the ones elsewhere stay hidden.
    first = next(iter(sorted(next(iter(industries.values())))))
    res = b.docmd("BuySectorRights", 0, first)
    ctx.check(res["success"], f"buy sector {first}: {res.get('error')}")
    b.step(2)
    shown = [i for i, secs in industries.items() if first in secs]
    hidden = [i for i in industries if i not in shown]
    ctx.note(f"sector {first}: industries shown {shown}, hidden {hidden}")
    ctx.check(len(shown) >= 1 and len(hidden) >= 1, "some industries are in the sector and some are not")
    one = map_pixels(ctx, b, num, "hide_one_sector")
    ctx.check(one != none, "the industries in the bought sector are shown")
    ctx.check(one != full, "the industries in the other sectors are still hidden")

    # The button off: everything is shown again.
    b.click_widget("SmallMap", num, hide)
    b.step(2)
    ctx.check(not widgets_of(b, num)[hide]["lowered"], "a second click raises the button")
    ctx.check(map_pixels(ctx, b, num, "hide_off") == full, "with the button off every industry is shown")
    b.click_widget("SmallMap", num, hide)
    b.step(2)

    # Rights everywhere: nothing is hidden.
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 10_000_000)
    for s in sector_ids(b):
        if s != first:
            res = b.docmd("BuySectorRights", 0, s)
            ctx.check(res["success"], f"buy sector {s}: {res.get('error')}")
    b.step(2)
    ctx.check(map_pixels(ctx, b, num, "hide_all_rights") == full, "with building rights everywhere no industry is hidden")
    ctx.note(f"company {company} owns every sector")

    # A game without sectors: the button is disabled and hides nothing.
    inst2 = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=NO_SECTORS, name="no_sectors")
    b2 = inst2.bridge
    b2.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    num2, _ = open_industry_map(b2, lambda: b2.step(2))
    before = map_pixels(ctx, b2, num2, "no_sectors")
    ctx.check(widgets_of(b2, num2)[hide]["disabled"], "the button is disabled in a game without sectors")
    b2.click_widget("SmallMap", num2, hide)
    b2.step(2)
    ctx.check(not widgets_of(b2, num2)[hide]["lowered"], "a click on the disabled button does nothing")
    ctx.check(map_pixels(ctx, b2, num2, "no_sectors_after_click") == before, "and no industry is hidden")
