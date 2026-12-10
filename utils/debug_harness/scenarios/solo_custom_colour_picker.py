"""
Custom company colours are colours of the game's palette, picked from a grid of swatches.

The picker window (company window > Colour Scheme > colour dropdown > "Custom...") shows every palette colour which
can be picked exactly once, each as it is in the palette, and above them the chosen colour with the eight shades
vehicles and buildings are drawn with. For a colour of a long palette run (the same colour from dark to light) the
shades are its neighbours in that run, so everything on screen is a colour of that run and the picked colour itself is
shown exactly. A picked colour becomes the company's colour as it is.

A sign of the company is drawn in the picked colour itself, not in the nearest of the 16 preset colours.

The colour commands refuse every RGB value which is not a palette colour and accept every colour of the grid.
"""

import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (DEFAULT_LIVERY, PALETTE, PICKABLE, SMALL_MAP, check_alive, company_colours, custom_colour, open_colour_picker,  # noqa: E402
                           palette_colour, pick_colour, picker_cell, picker_grid, read_png, rgb_of, run_of, shades_of, widget,
                           window_names)

CONFIG = {k: dict(v) for k, v in SMALL_MAP.items()}
CONFIG["gui"] = {"smooth_scroll": "false"}

PICKED = 42      # a dark red, third colour of the run 40..49
SECONDARY = 150  # a blue of the run 143..152
SIGN_COLOUR = 100


def custom_of(b, company: int, primary: bool = True) -> int:
    return company_colours(b)[company]["custom1" if primary else "custom2"]


def picker_widget(b, name: str) -> dict:
    index = widget("custom_colour_widget.h", "enum CustomColourPickerWidgets", name)
    return next(w for w in b.widgets("CustomColourPicker", 0)["widgets"] if w.get("index") == index)


def picker_shot(ctx, b, label: str):
    """Screenshot with the mouse cursor away from the picker window."""
    b.move(5, 300)
    b.wait_frames(3)
    return read_png(ctx.screenshot(b, label))


def pixel(shot, x: int, y: int) -> tuple:
    width, _, pixels = shot
    return pixels[y * width + x]


def check_grid(ctx, b, shot, what: str) -> None:
    """Every colour of the grid is drawn as it is in the palette."""
    wrong = []
    for index in PICKABLE:
        x, y = picker_cell(b, index)
        if pixel(shot, x, y) != PALETTE[index]:
            wrong.append((index, PALETTE[index], pixel(shot, x, y)))
    ctx.check(not wrong, f"{what}: all {len(PICKABLE)} colours of the grid are drawn as they are in the palette"
              + (f"; wrong (index, palette, drawn): {wrong[:5]}" if wrong else ""))


def check_preview(ctx, b, shot, index: int, what: str) -> None:
    """The preview shows the colour itself on the left and its eight shades, dark to light, on the right."""
    preview = picker_widget(b, "WID_CCP_PREVIEW")
    y = preview["y"] + preview["height"] // 2
    ctx.check_eq(pixel(shot, preview["x"] + preview["width"] // 5, y), PALETTE[index], f"{what}: the preview shows the colour itself")
    # The shades take the right three fifths of the preview; sample the middle of each of the eight.
    left = preview["x"] + preview["width"] * 2 // 5 + 3
    right = preview["x"] + preview["width"] - 3
    drawn = [pixel(shot, left + (right - left) * (2 * i + 1) // 16, y) for i in range(8)]
    ctx.check_eq(drawn, [PALETTE[i] for i in shades_of(index)], f"{what}: the preview shows the eight shades, neighbours in the palette run")
    ctx.check_eq(drawn[4], PALETTE[index], f"{what}: the fifth shade is the colour itself")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "5151"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(5)
    company = b.info()["local_company"]

    # ---- the grid ----
    open_colour_picker(b, company)
    columns, rows = picker_grid(b)
    cells = [i for row in rows for i in row]
    ctx.check_eq(len(cells), 202, "the picker offers 202 colours")
    ctx.check_eq(sorted(cells), sorted(PICKABLE), "the picker offers every usable palette colour exactly once")
    ctx.check(all(len(row) <= columns for row in rows), f"no row is longer than the grid is wide ({columns} columns)")
    long_rows = [row for row in rows if len(run_of(row[0])) >= 8 and row == [i for i in run_of(row[0]) if i in PICKABLE]]
    ctx.check(len(long_rows) >= 16, f"{len(long_rows)} rows are a whole palette run, from dark to light")
    lum = [[sum(w * v for w, v in zip((299, 587, 114), PALETTE[i])) for i in row] for row in long_rows]
    ctx.check(all(a < b_ for row in lum for a, b_ in zip(row, row[1:])), "each of these rows gets lighter from left to right")

    pick_colour(b, PICKED, ok=False)
    shot = picker_shot(ctx, b, "picker")
    check_grid(ctx, b, shot, "picker")
    check_preview(ctx, b, shot, PICKED, f"palette colour {PICKED}")
    ctx.check_eq(custom_of(b, company), 0, "clicking a colour does not change the company colour before OK")

    # A colour at the dark end of its run: the shades stop at the end of the run.
    pick_colour(b, run_of(PICKED)[0], ok=False)
    check_preview(ctx, b, picker_shot(ctx, b, "picker_darkest_of_run"), run_of(PICKED)[0], "darkest colour of the run")

    # ---- OK applies the colour as it is ----
    pick_colour(b, PICKED)
    b.step(3)
    ctx.check(not any(n == "CustomColourPicker" for n, _ in window_names(b)), "OK closes the picker")
    ctx.check_eq(custom_of(b, company), palette_colour(PICKED), f"the company's primary colour is palette colour {PICKED} as it is")

    # The dropdown of the secondary colour is only there with NewGRF vehicles in two company colours: use the command.
    ctx.check(b.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, False, 0, palette_colour(SECONDARY))["success"], "secondary colour set")
    b.step(3)
    ctx.check_eq(custom_of(b, company, primary=False), palette_colour(SECONDARY), f"the company's secondary colour is palette colour {SECONDARY}")
    ctx.check_eq(custom_of(b, company), palette_colour(PICKED), "the primary colour is unchanged")

    # Opened again, the picker starts at the current colour.
    open_colour_picker(b, company)
    shot = picker_shot(ctx, b, "picker_reopened")
    check_preview(ctx, b, shot, PICKED, "picker opened again")
    b.click_widget("CustomColourPicker", 0, widget("custom_colour_widget.h", "enum CustomColourPickerWidgets", "WID_CCP_CANCEL"))
    b.wait_frames(3)
    ctx.check(not any(n == "CustomColourPicker" for n, _ in window_names(b)), "Cancel closes the picker")
    ctx.check_eq(custom_of(b, company), palette_colour(PICKED), "Cancel changes nothing")
    for cls, number in list(window_names(b)):
        if cls in ("Company", "CompanyLivery"):
            b.close_window(cls, number)

    # ---- commands ----
    for label, colour in (("#000000", custom_colour(0, 0, 0)), ("#FFFFFF", custom_colour(255, 255, 255)), ("#123456", custom_colour(0x12, 0x34, 0x56)),
                          ("the first colour of the company colour remap area", custom_colour(*PALETTE[198])),
                          ("#FCFCFC without the custom colour bit", 0x00FCFCFC), ("#FCFCFC with high bits", 0xFFFCFCFC)):
        if rgb_of(colour) in [PALETTE[i] for i in PICKABLE] and colour >> 24 == 1:
            continue  # the remap area colour happens to be a usable colour too
        for primary in (True, False):
            res = b.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, primary, 0, colour)
            ctx.check(not res["success"], f"{label} is refused as {'primary' if primary else 'secondary'} colour")
    ctx.check_eq(custom_of(b, company), palette_colour(PICKED), "the refused colours changed nothing")
    refused = [i for i in PICKABLE if not b.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, False, 0, palette_colour(i))["success"]]
    ctx.check(not refused, "every colour of the grid is accepted by the colour command" + (f"; refused: {refused}" if refused else ""))
    res = b.docmd("CreateGroup", 0, 0, 0xFFFF)
    ctx.check(res["success"], "train group created")
    group = int(res.get("result_data", 0))
    ctx.check(not b.docmd("SetGroupLivery", 0, group, True, 0, custom_colour(0x12, 0x34, 0x56))["success"], "#123456 is refused as group colour")
    ctx.check(b.docmd("SetGroupLivery", 0, group, True, 0, palette_colour(SIGN_COLOUR))["success"], "a palette colour is accepted as group colour")

    # ---- a sign of the company is drawn in the colour itself ----
    size = b.info()["map"]
    tile = (size["y"] // 2) * size["x"] + size["x"] // 2
    b.console(f"scrollto {tile}")
    b.wait_frames(3)
    without = read_png(ctx.screenshot(b, "no_sign"))
    res = b.docmd("PlaceSign", tile, "Custom colour sign")
    ctx.check(res["success"], f"sign placed ({res.get('error')})")
    b.step(2)
    for index in (PICKED, SIGN_COLOUR):
        ctx.check(b.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, True, 0, palette_colour(index))["success"], f"company colour set to palette colour {index}")
        b.step(2)
        b.wait_frames(3)
        shot = read_png(ctx.screenshot(b, f"sign_colour_{index}"))
        changed = Counter(q for p, q in zip(without[2], shot[2]) if p != q)
        shades = shades_of(index)
        # DrawFrameRect: interior in the light shade (the colour itself), bevel in the dark and the lightest shade.
        expected = {PALETTE[shades[2]], PALETTE[shades[4]], PALETTE[shades[6]]}  # Shade::Dark, Light, Lightest
        ctx.note(f"sign pixels for palette colour {index}: {changed.most_common(5)}")
        ctx.check(changed and changed.most_common(1)[0][0] == PALETTE[index] and changed[PALETTE[index]] >= 200,
                  f"the sign is filled with palette colour {index} itself ({changed[PALETTE[index]]} pixels)")
        ctx.check(all(changed[c] > 0 for c in expected), "the bevel of the sign uses the dark and the lightest shade of the run")
    check_alive(ctx, [inst], "at the end")
