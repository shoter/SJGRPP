"""
Custom (RGB) company colours survive "reload_newgrfs". A custom colour is drawn with a recolour sprite that is
generated at runtime and gets a sprite id beyond the loaded sprites; vehicles cache that palette id in
Vehicle::colourmap. Reloading the NewGRFs resets the sprite cache and the generated palettes, so a vehicle which still
holds the old id draws with a sprite that does not exist any more (fallback: dark blue) or with whatever palette got
that id after the reload.

The company gets a custom default colour (lime) and a different custom colour for its buses (magenta), so the bus
palette is used by the bus only and is not regenerated as a side effect of drawing a station or depot. A stopped bus
is shown zoomed in; the bus pixels in cyan and in magenta are recorded before the reload (control). After
"reload_newgrfs" and a few ticks the game must be alive and the bus pixels must still be the magenta ones. Then the
bus colour is set to cyan again, which must look like the cyan control (setting a colour resets the vehicle palette
caches, so this passes even while the reload bug exists).
"""

import struct
import sys
import zlib
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import PALETTE, SMALL_MAP, check_alive, console, nearest_palette_colour, palette_colour, run_of, shades_of  # noqa: E402
from ottd import parse_enum  # noqa: E402
from transport import Builder  # noqa: E402

CONFIG = {k: dict(v) for k, v in SMALL_MAP.items()}
CONFIG["gui"] = {"newgrf_developer_tools": "true", "smooth_scroll": "false"}  # reload_newgrfs is a developer tool

# Custom colours are colours of the palette. The two bus colours are part of long palette runs (the same colour from
# dark to light), whose colours are the shades the bus is drawn with.
LIME = nearest_palette_colour(0, 230, 0)
MAGENTA_INDEX = 141  # a violet, of the run 135..142
CYAN_INDEX = 150     # a blue, of the run 143..152
MAGENTA = palette_colour(MAGENTA_INDEX)
CYAN = palette_colour(CYAN_INDEX)
VEH_HIDDEN = 1 << 0  # VehState::Hidden
VEH_STOPPED = 1 << 1  # VehState::Stopped
MIN_PIXELS = 30  # the bus zoomed in has a few hundred company coloured pixels


# ---- minimal PNG reader (CI has no Pillow) ----

def read_png(path: str) -> list[tuple[int, int, int]]:
    """RGB of every pixel of an 8 bit, non-interlaced PNG (palette, RGB or RGBA), as a flat list."""
    data = Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path} is not a PNG file")
    pos, idat, palette = 8, b"", None
    width = height = colour_type = 0
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, depth, colour_type, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
            if depth != 8 or interlace != 0 or colour_type not in (2, 3, 6):
                raise ValueError(f"unsupported PNG {path}: depth {depth}, colour type {colour_type}, interlace {interlace}")
        elif kind == b"PLTE":
            palette = [tuple(chunk[i:i + 3]) for i in range(0, len(chunk), 3)]
        elif kind == b"IDAT":
            idat += chunk
        elif kind == b"IEND":
            break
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
        if colour_type == 3:
            pixels += [palette[v] for v in line]
        else:
            pixels += [tuple(line[i:i + 3]) for i in range(0, stride, bpp)]
        prev = line
    return pixels


def bus_pixels(before, after) -> list[int]:
    """Positions of the pixels which changed between two screenshots of the same view: the recoloured bus."""
    return [i for i, (p, q) in enumerate(zip(before, after)) if p != q]


def matching(mask: list[int], expected, actual) -> int:
    return sum(1 for i in mask if expected[i] == actual[i])


def colours_at(mask: list[int], pixels) -> list:
    return Counter(pixels[i] for i in mask).most_common(4)


# ---- game setup ----

def show_bus(ctx, b, bus: int, depot_tile: int, stations: list[int]) -> None:
    """Run until the bus is on the road away from its depot, stop it there and zoom the main view in on it."""
    station_tiles = {b.obj("station", s, "xy")["xy"] for s in stations}
    for _ in range(400):
        v = b.obj("vehicle", bus, "tile", "vehstatus")
        if not v["vehstatus"] & VEH_HIDDEN and v["tile"] != depot_tile and v["tile"] not in station_tiles:
            break
        b.step(5)
    else:
        raise RuntimeError("the bus never left its depot")
    res = b.docmd("StartStopVehicle", 0, bus, False)
    ctx.check(res["success"], f"bus {bus} stopped on the road ({res.get('error')})")
    b.step(20)
    ctx.check(b.obj("vehicle", bus, "vehstatus")["vehstatus"] & VEH_STOPPED != 0, "bus is stopped")

    for w in b.windows():
        if w["class_name"] not in ("MainWindow", "MainToolbar", "Statusbar"):
            b.close_window(w["class"], w.get("number", 0))
    tile = b.obj("vehicle", bus, "tile")["tile"]
    b.console(f"scrollto {tile}")
    b.wait_frames(2)
    width, height = b.info()["screen"]["width"], b.info()["screen"]["height"]
    for _ in range(2):
        b.wheel(width // 2, height // 2, -1)
        b.wait_frames(2)
    b.console(f"scrollto {tile}")
    b.wait_frames(4)


def shot(ctx, b, label: str) -> list[tuple[int, int, int]]:
    b.wait_frames(3)
    return read_png(ctx.screenshot(b, label))


def set_colour(ctx, b, scheme: int, colour: int, what: str) -> None:
    res = b.docmd("SetCompanyColour", 0, scheme, True, 0, colour)
    ctx.check(res["success"], f"{what}: primary colour set to custom #{colour & 0xFFFFFF:06X} ({res.get('error')})")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=CONFIG, debug="sprite=1")
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    schemes = parse_enum("livery.h", "enum class LiveryScheme", "LiveryScheme")
    default_scheme, bus_scheme = schemes["Default"], schemes["Bus"]

    # Company colour: custom lime (stations, depot, toolbar icon). The bus scheme is not in use yet.
    set_colour(ctx, b, default_scheme, LIME, "default livery")

    builder = Builder(b, log=ctx.note)
    builder.give_money(50_000_000)
    mx = b.info()["map"]["x"]
    towns = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]
    dist = lambda p: abs(p[0][0] - p[1][0]) + abs(p[0][1] - p[1][1])  # noqa: E731
    pair = min(((a, c) for i, a in enumerate(towns) for c in towns[i + 1:] if dist((a, c)) >= 12), key=dist)
    route = builder.build_road_route(*pair, vehicles=1)
    bus = route.vehicles[0]
    show_bus(ctx, b, bus, route.depot_tile, route.stations)

    # Control, before the reload: the bus pixels in magenta and in cyan. Then back to magenta.
    preset = shot(ctx, b, "bus_company_colour")
    set_colour(ctx, b, bus_scheme, CYAN, "bus livery")
    b.step(1)
    cyan = shot(ctx, b, "bus_cyan_control")
    set_colour(ctx, b, bus_scheme, MAGENTA, "bus livery")
    b.step(1)
    magenta = shot(ctx, b, "bus_magenta_control")
    mask = bus_pixels(preset, magenta)
    ctx.note(f"bus pixels: {len(mask)}; company colour {colours_at(mask, preset)}, cyan {colours_at(mask, cyan)}, "
             f"magenta {colours_at(mask, magenta)}")
    ctx.check(len(mask) >= MIN_PIXELS, f"control: setting a custom bus colour recolours the bus ({len(mask)} pixels)")
    # The bus is drawn with the colours of the palette run of its colour only, the picked colour itself among them.
    for label, index, pixels in (("violet", MAGENTA_INDEX, magenta), ("blue", CYAN_INDEX, cyan)):
        drawn = Counter(pixels[i] for i in mask)
        run = {PALETTE[i] for i in run_of(index)}
        shades = {PALETTE[i] for i in shades_of(index)}
        outside = {c: n for c, n in drawn.items() if c not in run}
        ctx.check(not outside, f"the {label} bus (palette colour {index}) is drawn with colours of its palette run only"
                  + (f"; others: {outside}" if outside else f" ({len(drawn)} of them)"))
        ctx.check(set(drawn) <= shades, f"the {label} bus uses the eight shades around its colour ({sorted(set(drawn) - shades)} are not)")
        ctx.check(drawn[PALETTE[index]] > 0, f"the {label} bus shows palette colour {index} itself ({drawn[PALETTE[index]]} pixels)")
    differ = len(mask) - matching(mask, cyan, magenta)
    ctx.check(differ >= len(mask) * 9 // 10, f"control: the bus looks different in cyan and magenta ({differ} of {len(mask)} pixels)")

    # Reload the NewGRFs (and with them all sprites) and let the game run and redraw.
    seq = b.last_log_seq()
    console(ctx, b, "solo", "reload_newgrfs")
    check_alive(ctx, [inst], "after reload_newgrfs")
    t0 = b.info()["tick_counter"]
    b.step(20)
    ctx.check_eq(b.info()["tick_counter"] - t0, 20, "game runs after reload_newgrfs")
    missing = [line["text"] for line in b.log(since=seq)["lines"] if "non-existing sprite" in line.get("text", "")]
    if missing:
        ctx.note(f"sprite cache warnings after the reload: {Counter(missing).most_common(3)}")
    after = shot(ctx, b, "bus_after_reload")
    same = matching(mask, magenta, after)
    reload_ok = ctx.check(same >= len(mask) * 95 // 100,
                          f"after reload_newgrfs the bus is still drawn in its custom colour ({same} of {len(mask)} bus pixels "
                          f"unchanged; now {colours_at(mask, after)}, was {colours_at(mask, magenta)})", soft=True)

    # A custom colour set after the reload is drawn like before the reload.
    set_colour(ctx, b, bus_scheme, CYAN, "bus livery after reload")
    b.step(1)
    cyan_after = shot(ctx, b, "bus_cyan_after_reload")
    same = matching(mask, cyan, cyan_after)
    ctx.check(same >= len(mask) * 95 // 100,
              f"a custom colour set after the reload is drawn like before it ({same} of {len(mask)} bus pixels as in the cyan "
              f"control; now {colours_at(mask, cyan_after)})")

    check_alive(ctx, [inst], "end")
    ctx.check(reload_ok, "the bus kept its custom colour across reload_newgrfs (see the check above)")
