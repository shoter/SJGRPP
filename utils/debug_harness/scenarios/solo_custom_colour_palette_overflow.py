"""
Custom colour palette cache overflow: every distinct custom colour that is drawn gets a generated recolour palette
(GetCustomColourPalette() in src/custom_colour.cpp). At most MAX_CUSTOM_COLOUR_PALETTES (4096) of them are kept; when
the cache is full it is cleared and the palette sprite ids are handed out again from the start. The overflow resets
the cached palettes of vehicles, but the template-based train replacement keeps a palette id per template vehicle
(TemplateVehicle::colourmap), which is only refreshed when the template images are invalidated (e.g. by a company
colour change, but not by the overflow).

The company gets a custom colour and a template of its train is shown in the template replacement window. Then a
group's custom livery is cycled through more than 4096 distinct colours, with a train of that group drawn in the
train list each time, so that the cache overflows and the palette ids are reused for group colours. Afterwards the
game must still be running and the template must still be drawn exactly as in the control screenshot taken before
with the same company colour.
"""

import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import check_alive, custom_colour, set_custom_colour  # noqa: E402
from ottd import Instance  # noqa: E402
from transport import INVALID_CARGO, RAILTYPE_RAIL, GameMap  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 6, "map_y": 6, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 2, "max_no_competitors": 0, "vehicle_breakdowns": 0},
    # Draw often. Every colour has to be drawn before the next one is set, see FRAMES_PER_COLOUR.
    "gui": {"refresh_rate": 250},
}
RESOLUTION = (800, 600)

MAX_CUSTOM_COLOUR_PALETTES = 4096  # src/custom_colour.cpp
# Group colours drawn before the company colour is set, so that the template's palette is not one of the first ids.
WARMUP_COLOURS = 64
# Group colours drawn after the company colour was set: enough to fill the cache (one palette per colour) and to then
# hand out the template's palette id again (it is about WARMUP_COLOURS), with a margin for colours that were not drawn.
OVERFLOW_COLOURS = MAX_CUSTOM_COLOUR_PALETTES + 512
# A slow machine may draw fewer of the colours. More are cycled until the game reports that the cache did overflow and
# was filled again past the template's palette id, at most this many.
EXTRA_COLOURS = 4 * MAX_CUSTOM_COLOUR_PALETTES
# Palettes which have to exist again after the overflow, so that the template's old palette id was handed out again.
REFILLED = WARMUP_COLOURS + 64
# Recolour tables the sprite cache may gain while the colours are cycled: generated palettes are not stored there.
RECOLOUR_TABLE_GROWTH = 64
# The generated palettes use two sets of tables in turn.
PALETTE_TABLE_BYTES = 2 * MAX_CUSTOM_COLOUR_PALETTES * 256
BATCH = 256
# Frames to wait after each colour change. A command is replied to before the frame that draws its result, and when
# the next command follows right away, about half of the colours are never drawn (measured); two frames are enough.
FRAMES_PER_COLOUR = 2

TEMPLATE_HOTKEY = "CTRL+SHIFT+F11"  # bound to the main toolbar's "template_replacement" hotkey (unbound by default) in hotkeys.cfg
VEH_TRAIN = 0
INVALID_GROUP = 0xFFFF

COMPANY = custom_colour(255, 0, 255)  # the colour checked in the end
OTHER = custom_colour(0, 160, 0)      # only to show that the checked pixels follow the company colour


def read_png(path: str) -> tuple[int, int, list[tuple[int, int, int]]]:
    """Decode an 8 bit, non-interlaced PNG (RGB, RGBA or palette) into (width, height, RGB pixels)."""
    data = Path(path).read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"{path} is no PNG"
    pos, idat, plte = 8, b"", b""
    width = height = colour_type = 0
    while pos < len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        kind, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height = int.from_bytes(body[0:4], "big"), int.from_bytes(body[4:8], "big")
            depth, colour_type, interlace = body[8], body[9], body[12]
            assert depth == 8 and interlace == 0 and colour_type in (2, 3, 6), f"unsupported PNG {body.hex()}"
        elif kind == b"PLTE":
            plte = body
        elif kind == b"IDAT":
            idat += body
    bpp = {2: 3, 3: 1, 6: 4}[colour_type]
    raw = zlib.decompress(idat)
    stride = width * bpp
    prev = bytearray(stride)
    pixels: list[tuple[int, int, int]] = []
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], (prev[i - bpp] if i >= bpp else 0)
            if f == 1:
                line[i] = (line[i] + a) & 0xFF
            elif f == 2:
                line[i] = (line[i] + b) & 0xFF
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
        prev = line
        if colour_type == 3:
            pixels += [tuple(plte[3 * v:3 * v + 3]) for v in line]
        else:
            pixels += [tuple(line[i:i + 3]) for i in range(0, stride, bpp)]
    return width, height, pixels


def crop(shot: tuple[int, int, list], rect: tuple[int, int, int, int]) -> list[tuple[int, int, int]]:
    width, _, pixels = shot
    left, top, right, bottom = rect
    return [pixels[y * width + x] for y in range(top, bottom) for x in range(left, right)]


def differing(a: list, b: list) -> int:
    return sum(1 for p, q in zip(a, b) if p != q)


def distinct_colours(count: int, avoid: set[int]):
    """count different custom colours, none of them in avoid."""
    seen = set(avoid)
    i = 0
    while count > 0:
        i += 1
        rgb = (i * 2654435761) & 0xFFFFFF
        colour = custom_colour(rgb >> 16, (rgb >> 8) & 0xFF, rgb & 0xFF)
        if colour in seen:
            continue
        seen.add(colour)
        count -= 1
        yield colour


def cycle_group_colours(ctx, b, group: int, colours: list[int], what: str) -> None:
    """Give the group each colour in turn. Every command is replied to after a redraw, so each colour is drawn."""
    failed = []
    t0 = time.monotonic()
    for start in range(0, len(colours), BATCH):
        lines = []
        for colour in colours[start:start + BATCH]:
            lines += [f"docmd SetGroupLivery 0 {group} 1 0 {colour}", f"wait_frames {FRAMES_PER_COLOUR}"]
        responses = b.batch(lines, timeout=300)
        for line, resp in zip(lines[::2], responses[::2]):
            if not resp.get("ok") or not resp["result"]["success"]:
                failed.append((line, resp))
    ctx.note(f"{what}: {len(colours)} colour changes took {time.monotonic() - t0:.1f}s")
    ctx.check(not failed, f"{what}: all {len(colours)} group colour changes succeeded" + (f": {failed[:3]}" if failed else ""))


def start_instance(ctx) -> Instance:
    inst = Instance("solo", mode="headless", root=ctx.out / "instances", lockstep=True, resolution=RESOLUTION, config=CONFIG)
    ctx.instances.append(inst)
    inst.prepare()
    (inst.dir / "hotkeys.cfg").write_text(f"[maintoolbar]\ntemplate_replacement = {TEMPLATE_HOTKEY}\n", encoding="utf-8")
    inst.clean = False
    inst.start("-g", "-G", "7")
    return inst


def build_depot(b) -> int:
    """A train depot on flat land, as far away from the towns as possible so the main view does not show it."""
    gmap = GameMap.fetch(b)
    sites = [(x, y) for y in range(4, gmap.sy - 4) for x in range(4, gmap.sx - 4) if gmap.is_free(x, y, flat=True)]
    towns = [b.obj("town", t, "xy")["xy"] for t in b.objs("town")]
    sites.sort(key=lambda s: -min(abs(s[0] - t % gmap.sx) + abs(s[1] - t // gmap.sx) for t in towns))
    for x, y in sites[:200]:
        for direction in range(4):
            res = b.docmd("BuildTrainDepot", gmap.tile(x, y), RAILTYPE_RAIL, direction)
            if res["success"]:
                return gmap.tile(x, y)
    raise RuntimeError("no site for a train depot")


def window_by_class(b, cls: str) -> dict:
    return next(w for w in b.windows() if w["class_name"] == cls)


def run(ctx):
    inst = start_instance(ctx)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.console("setting smooth_scroll off")
    ctx.check(b.docmd("MoneyCheat", 0, 100_000_000)["success"], "money for the train")

    depot = build_depot(b)
    engine = max((e for e in b.engines("rail") if not e["wagon"] and not e["multihead"] and e["railtypes"] & 1),
                 key=lambda e: (e["intro_year"], e["max_speed"]))
    res = b.docmd("BuildVehicle", depot, engine["id"], False, INVALID_CARGO, 0)
    ctx.check(res["success"], f"train built in depot {depot} ({res.get('error')})")
    train = int(res["result_data"])
    res = b.docmd("CreateGroup", 0, VEH_TRAIN, INVALID_GROUP)
    ctx.check(res["success"], f"group created ({res.get('error')})")
    group = int(res["result_data"])
    ctx.check(b.docmd("AddVehicleGroup", 0, group, train, False)["success"], "train added to the group")
    res = b.docmd("TemplateVehicleFromTrain", 0, train)
    ctx.check(res["success"], f"template made from the train ({res.get('error')})")

    # The train list draws the group's train (in the group colour), the template window draws the template (in the
    # company colour, templates do not belong to a group).
    b.call("show", "trains", 0)
    b.wait_frames(3)
    b.key("F11", "ctrl", "shift")
    b.wait_frames(3)
    tmpl = window_by_class(b, "TemplateReplacementGuiMain")
    trains = window_by_class(b, "TrainList")
    # Put the two windows next to each other.
    b.drag(tmpl["left"] + 30, tmpl["top"] + 5, 30, 40, 5)
    b.wait_frames(3)
    tmpl = window_by_class(b, "TemplateReplacementGuiMain")
    # The train list on top of the right part of the template window, with its vehicle column on the screen.
    b.drag(trains["left"] + 30, trains["top"] + 5, RESOLUTION[0] - 420 + 30, 45, 5)
    b.wait_frames(3)
    # Mouse away from the windows (no tooltips), main view on the north corner of the map: mostly void, quick to draw.
    b.move(RESOLUTION[0] - 10, RESOLUTION[1] - 40)
    b.console("scrollto 0")
    b.wait_frames(3)
    tmpl = window_by_class(b, "TemplateReplacementGuiMain")
    matrices = [w for w in b.widgets("TemplateReplacementGuiMain", tmpl.get("number", 0))["widgets"] if w["type_name"] == "WWT_MATRIX"]
    bottom = max(matrices, key=lambda w: w["y"])
    ctx.note(f"windows: {[(w['class_name'], w['left'], w['top'], w['width'], w['height']) for w in b.windows()]}; bottom matrix {bottom}")
    # The first template: the left part of the first row, where the vehicle is drawn.
    rect = (bottom["x"] + 1, bottom["y"] + 1, bottom["x"] + min(bottom["width"] - 2, 160), bottom["y"] + min(bottom["height"] - 2, 30))

    def template_pixels(label: str) -> list:
        b.wait_frames(3)
        return crop(read_png(ctx.screenshot(b, label)), rect)

    colours = list(distinct_colours(WARMUP_COLOURS + OVERFLOW_COLOURS + EXTRA_COLOURS, {COMPANY, OTHER}))

    def counters() -> dict:
        names = ("custom_colour.palettes", "custom_colour.palette_flushes", "custom_colour.palette_table_bytes",
                 "spritecache.recolour_tables")
        values = b.get(*names)
        return {name.split(".")[1]: int(values[name]) for name in names}

    # Some palettes before the company colour is set, so that its palette does not get one of the first ids: the ids
    # handed out right after an overflow would otherwise likely go to the same palettes again.
    cycle_group_colours(ctx, b, group, colours[:WARMUP_COLOURS], f"warm-up: {WARMUP_COLOURS} group colours")

    set_custom_colour(ctx, b, OTHER, "other company colour")
    other = template_pixels("other_company_colour")
    set_custom_colour(ctx, b, COMPANY, "company colour")
    control = template_pixels("control_company_colour")
    changed = differing(control, other)
    ctx.check(changed > 20, f"control: the checked template pixels follow the company colour ({changed} pixels differ)")

    before = counters()
    used = WARMUP_COLOURS + OVERFLOW_COLOURS
    cycle_group_colours(ctx, b, group, colours[WARMUP_COLOURS:used], f"overflow: {OVERFLOW_COLOURS} group colours")
    # The template check below means nothing unless the cache really overflowed and the palette ids were handed out
    # again up to the template's old id. Keep going until the game says so.
    while used < len(colours) and not ((now := counters())["palette_flushes"] > before["palette_flushes"] and now["palettes"] >= REFILLED):
        cycle_group_colours(ctx, b, group, colours[used:used + BATCH], f"overflow: {BATCH} more group colours")
        used += BATCH
    now = counters()
    ctx.note(f"counters before the overflow {before}, after {used - WARMUP_COLOURS} colours {now}")
    ctx.check(now["palette_flushes"] > before["palette_flushes"],
              f"the palette cache overflowed ({now['palette_flushes'] - before['palette_flushes']} times)")
    ctx.check(now["palettes"] >= REFILLED, f"the palette ids were handed out again past the template's old id ({now['palettes']} palettes)")
    growth = now["recolour_tables"] - before["recolour_tables"]
    ctx.check(growth <= RECOLOUR_TABLE_GROWTH,
              f"cycling {used - WARMUP_COLOURS} colours does not fill the sprite cache with recolour tables ({growth} more tables)")
    ctx.check(now["palette_table_bytes"] <= PALETTE_TABLE_BYTES,
              f"the generated palettes use a bounded amount of memory ({now['palette_table_bytes']} bytes)")
    check_alive(ctx, [inst], "after the palette cache overflowed")
    after = template_pixels("after_overflow")
    diff = differing(control, after)
    ok = ctx.check(diff == 0, f"after the palette cache overflowed the template is still drawn in the company colour ({diff} pixels differ)",
                   soft=True)

    # Control: a company colour change refreshes the template images, after that the template must look as before.
    set_custom_colour(ctx, b, OTHER, "other company colour again")
    set_custom_colour(ctx, b, COMPANY, "company colour again")
    again = template_pixels("company_colour_set_again")
    ctx.check(differing(control, again) == 0, "control: after setting the company colour again the template looks as before")
    check_alive(ctx, [inst], "at the end")
    ctx.check(ok, "the template kept its company colour through the palette cache overflow")
