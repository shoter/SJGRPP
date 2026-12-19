"""
Smallmap: the 'sector borders' button draws the borders of the sectors over the map, in every map mode.

Checks that the button is there and off by default, that switching it on draws border pixels and switching it off
removes them again, that the borders are drawn zoomed in and out and in the other map modes, and that the button is
disabled on a map without sectors.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import PALETTE, read_png, widget  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 4, "max_no_competitors": 0, "vehicle_breakdowns": 0},
    "economy": {"sectors": "true", "sector_size": 2048, "sector_price_per_tile": 100},
}
NO_SECTORS = {**CONFIG, "economy": {"sectors": "false"}}

BORDER = tuple(PALETTE[0x44])  # PC_LIGHT_YELLOW, SECTOR_BORDER_COLOUR in src/smallmap_gui.cpp


def wid(name: str) -> int:
    return widget("smallmap_widget.h", "enum SmallMapWidgets", name)


def open_smallmap(b) -> tuple[int, dict]:
    b.call("show", "smallmap")
    b.step(2)
    win = b.find_windows("SmallMap")[0]
    return win["number"], {w["index"]: w for w in b.widgets("SmallMap", win["number"])["widgets"] if "index" in w}


def border_pixels(ctx, b, num: int, label: str) -> int:
    """Number of pixels of the border colour in the map of the smallmap, in a new screenshot."""
    area = next(w for w in b.widgets("SmallMap", num)["widgets"] if w.get("index") == wid("WID_SM_MAP"))
    width, _, pixels = read_png(ctx.screenshot(b, label))
    return sum(1 for y in range(area["y"], area["y"] + area["height"]) for x in range(area["x"], area["x"] + area["width"])
               if pixels[y * width + x] == BORDER)


def run(ctx):
    button = wid("WID_SM_SHOW_SECTORS")

    inst = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    count = int(b.console("sectors")[0].split()[0])
    ctx.check(count > 10, f"the map has sectors ({count})")

    num, widgets = open_smallmap(b)
    ctx.check(button in widgets, "the smallmap has a sector borders button")
    ctx.check(not widgets[button]["disabled"], "the button is enabled on a map with sectors")
    ctx.check(not widgets[button]["lowered"], "sector borders are off by default")

    def lowered() -> bool:
        return next(w for w in b.widgets("SmallMap", num)["widgets"] if w.get("index") == button)["lowered"]

    off = border_pixels(ctx, b, num, "contour_borders_off")
    b.click_widget("SmallMap", num, button)
    b.step(2)
    ctx.check(lowered(), "a click lowers the button")
    on = border_pixels(ctx, b, num, "contour_borders_on")
    ctx.check(on >= off + 300, f"borders are drawn in the map ({off} -> {on} pixels of the border colour)")

    for mode in ("WID_SM_VEHICLES", "WID_SM_INDUSTRIES", "WID_SM_LINKSTATS", "WID_SM_ROUTES", "WID_SM_VEGETATION", "WID_SM_OWNERS"):
        b.click_widget("SmallMap", num, wid(mode))
        b.step(2)
        n = border_pixels(ctx, b, num, f"{mode[7:].lower()}_borders_on")
        ctx.check(n >= 300, f"borders are drawn in the {mode[7:].lower()} map ({n} pixels)")
    b.click_widget("SmallMap", num, wid("WID_SM_CONTOUR"))

    b.click_widget("SmallMap", num, wid("WID_SM_ZOOM_OUT"))
    b.step(2)
    zoomed_out = border_pixels(ctx, b, num, "zoomed_out_borders_on")
    ctx.check(zoomed_out >= 300, f"zoomed out the borders are still drawn ({zoomed_out} pixels)")
    for _ in range(3):
        b.click_widget("SmallMap", num, wid("WID_SM_ZOOM_IN"))
        b.step(2)
    zoomed_in = border_pixels(ctx, b, num, "zoomed_in_borders_on")
    ctx.check(zoomed_in >= 100, f"zoomed in the borders are still drawn ({zoomed_in} pixels)")
    for _ in range(2):
        b.click_widget("SmallMap", num, wid("WID_SM_ZOOM_OUT"))
        b.step(2)

    b.click_widget("SmallMap", num, button)
    b.step(2)
    ctx.check(not lowered(), "a second click raises the button")
    ctx.check_eq(border_pixels(ctx, b, num, "contour_borders_off_again"), off, "the borders are gone again")

    # The choice is kept when the smallmap is closed and opened again.
    b.click_widget("SmallMap", num, button)
    close_box = next(w for w in b.widgets("SmallMap", num)["widgets"] if w.get("role") == "closebox")
    b.click(close_box["x"] + close_box["width"] // 2, close_box["y"] + close_box["height"] // 2)
    b.step(2)
    ctx.check(len(b.find_windows("SmallMap")) == 0, "smallmap closed")
    num, widgets = open_smallmap(b)
    ctx.check(widgets[button]["lowered"], "the choice is kept when the smallmap is opened again")

    # A map without sectors: nothing to show, the button is disabled and nothing is drawn.
    inst2 = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=NO_SECTORS, name="no_sectors")
    b2 = inst2.bridge
    b2.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    num2, widgets2 = open_smallmap(b2)
    ctx.check(widgets2[button]["disabled"], "the button is disabled on a map without sectors")
    b2.click_widget("SmallMap", num2, button)
    b2.step(2)
    ctx.check(not next(w for w in b2.widgets("SmallMap", num2)["widgets"] if w.get("index") == button)["lowered"],
              "a click on the disabled button does nothing")
    ctx.screenshot(b2, "no_sectors")
