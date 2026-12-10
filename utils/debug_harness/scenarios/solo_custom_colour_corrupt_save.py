"""
Custom colours from a damaged or an old savegame. The colour commands only accept CUSTOM_COLOUR_NONE or bit 24 plus
the RGB value of a colour of the game's palette, and always store the nearest preset colour next to a custom colour;
loading a savegame reads both fields as they are. Games saved before custom colours were limited to the palette hold
any RGB value: such a colour is replaced by a palette colour which is not in use, the same one on every load. This scenario saves a game uncompressed (savegame_format "none"), patches the custom colour fields of the company's
default livery and of a group livery to values no command can produce, loads each patched save, lets the game run while
the company, livery and graph windows draw the colours, saves again and reads the stored state back from that save.

Every case must leave the game running without crash files, and the colours it ends up with must be ones a command
could have produced: CUSTOM_COLOUR_NONE or a palette colour (bit 24 + RGB) with the nearest preset colour next to it.
Controls: the unpatched save and a save patched to another palette colour load and show that colour, which proves that
the patching hits the right bytes and that palette colours are kept as they are.
"""

import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (DEFAULT_LIVERY, PALETTE, PICKABLE, SMALL_MAP, check_alive, crash_summary, custom_colour,  # noqa: E402
                           palette_colour, widget)

# Four different palette colours; the fields are found in the uncompressed save by their values (stored big-endian).
COMPANY_PRIMARY = palette_colour(42)
COMPANY_SECONDARY = palette_colour(100)
GROUP_PRIMARY = palette_colour(150)
GROUP_SECONDARY = palette_colour(180)
PICKABLE_RGB = {PALETTE[i] for i in PICKABLE}

VALID_BIT = 1 << 24
OBJECT_HQ = 4  # src/object_type.h
MASK = (1 << 25) - 1

COLOUR_NAMES = ["Dark Blue", "Pale Green", "Pink", "Yellow", "Red", "Light Blue", "Green", "Dark Green", "Blue", "Cream",
                "Mauve", "Purple", "Orange", "Brown", "Grey", "White"]

# _preset_colour_rgb in src/custom_colour.cpp.
PRESET_RGB = [(40, 92, 164), (96, 136, 108), (204, 104, 124), (232, 184, 16), (224, 0, 0), (80, 140, 160), (92, 156, 52),
              (104, 124, 76), (56, 144, 232), (204, 128, 96), (100, 100, 136), (120, 88, 224), (252, 176, 48),
              (152, 132, 92), (148, 149, 148), (232, 232, 232)]


def is_custom(c: int) -> bool:
    return bool(c & VALID_BIT)


def is_valid_custom(c: int) -> bool:
    """IsValidCustomColour() in src/custom_colour_type.h."""
    return c == 0 or (is_custom(c) and (c & ~MASK) == 0)


def rgb(c: int) -> tuple[int, int, int]:
    return (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF


def nearest_preset(c: int) -> int:
    """GetNearestPresetColour() in src/custom_colour.cpp."""
    def distance(a, b):
        avgr = (a[0] + b[0]) // 2
        dr, dg, db = a[0] - b[0], a[1] - b[1], a[2] - b[2]
        return (512 + avgr) * dr * dr + 1024 * dg * dg + (767 - avgr) * db * db
    best, best_distance = 0, None
    for i, preset in enumerate(PRESET_RGB):
        d = distance(rgb(c), preset)
        if best_distance is None or d < best_distance:
            best, best_distance = i, d
    return best


def be32(v: int) -> bytes:
    return v.to_bytes(4, "big")


def describe(colour: int, custom: int) -> str:
    return f"colour {colour} ({COLOUR_NAMES[colour] if colour < len(COLOUR_NAMES) else '?'}), custom 0x{custom:08X}"


def sane(colour: int, custom: int) -> str:
    """Empty if a colour command could have produced this preset/custom colour pair, else what is wrong with it."""
    if colour >= len(COLOUR_NAMES):
        return f"preset colour {colour} out of range"
    if not is_valid_custom(custom):
        if not is_custom(custom):
            return f"custom value 0x{custom:08X} is neither CUSTOM_COLOUR_NONE nor a custom colour (bit 24 clear)"
        return f"custom value 0x{custom:08X} has bits above bit 24 set"
    if is_custom(custom) and rgb(custom) not in PICKABLE_RGB:
        return f"custom #{custom & 0xFFFFFF:06X} is not a colour of the palette"
    if is_custom(custom) and colour != nearest_preset(custom):
        return (f"preset colour {COLOUR_NAMES[colour]} is not the nearest preset ({COLOUR_NAMES[nearest_preset(custom)]}) "
                f"of custom #{custom & 0xFFFFFF:06X}")
    return ""


class Record:
    """
    Position of a livery in an uncompressed savegame. A livery is saved as in_use (u8), colour1 (u8), colour2 (u8),
    custom1 (u32), custom2 (u32); `pos` is the offset of custom1.
    """

    def __init__(self, pos: int):
        self.pos = pos

    def read(self, data: bytes) -> dict:
        p = self.pos
        return {"in_use": data[p - 3], "colour1": data[p - 2], "colour2": data[p - 1],
                "custom1": int.from_bytes(data[p:p + 4], "big"), "custom2": int.from_bytes(data[p + 4:p + 8], "big")}


def find_record(data: bytes, chunk: bytes, custom1: int | None, custom2: int | None, fallback: int | None = None) -> Record | None:
    """
    The first livery in a chunk whose custom1 and/or custom2 have the given values. Within the company chunk the default
    livery is saved first; the group chunk holds the one group of the test.
    """
    start = data.find(chunk)
    if start < 0:
        return None
    if custom1 is not None and custom2 is not None:
        pos = data.find(be32(custom1) + be32(custom2), start)
        return Record(pos) if pos >= 0 else None
    if custom2 is not None:
        pos = data.find(be32(custom2), start)
        return Record(pos - 4) if pos >= 0 else None
    if custom1 is not None:
        pos = data.find(be32(custom1), start)
        if pos >= 0:
            return Record(pos)
    return Record(start + fallback) if fallback is not None else None


def wait_file(path: Path, timeout: float = 60.0) -> bytes:
    """Saving runs in a thread: wait until the file is there and no longer grows."""
    deadline = time.monotonic() + timeout
    last = -1
    while time.monotonic() < deadline:
        if path.exists():
            size = path.stat().st_size
            if size == last and size > 0:
                return path.read_bytes()
            last = size
        time.sleep(0.3)
    raise TimeoutError(f"savegame {path} was not written")


# (name, target, field, value, preset patch). target: the company's "company" default livery or the "group" livery;
# field: "custom1" or "custom2" (None: unpatched); preset patch "nearest" also stores the nearest preset colour, like
# the colour commands do.
CASES = [
    ("control_unpatched", "company", None, None, None),
    ("control_valid_custom", "company", "custom1", palette_colour(60), "nearest"),
    # Colours of a game saved before custom colours were limited to the palette. The second load of the same save has
    # to give the same replacement colours.
    ("primary_not_palette", "company", "custom1", custom_colour(0xAB, 0xCD, 0xEF), "nearest"),
    ("primary_not_palette_again", "company", "custom1", custom_colour(0xAB, 0xCD, 0xEF), "nearest"),
    ("secondary_not_palette", "company", "custom2", custom_colour(0x00, 0x00, 0x00), "nearest"),
    ("group_not_palette", "group", "custom1", custom_colour(0x12, 0x34, 0x56), "nearest"),
    ("group_not_palette_again", "group", "custom1", custom_colour(0x12, 0x34, 0x56), "nearest"),
    ("primary_bit24_clear", "company", "custom1", 0x00ABCDEF, None),
    ("primary_high_bits", "company", "custom1", 0xFFABCDEF, None),
    ("primary_bit31_only_rgb", "company", "custom1", 0x81ABCDEF, None),
    ("primary_high_bit_no_rgb", "company", "custom1", 0x80000000, None),
    ("primary_all_ones", "company", "custom1", 0xFFFFFFFF, None),
    ("primary_preset_mismatch", "company", "custom1", palette_colour(183), None),
    ("secondary_bit24_clear", "company", "custom2", 0x00FEDCBA, None),
    ("secondary_high_bits", "company", "custom2", 0xFEFEDCBA | VALID_BIT, None),
    ("group_bit24_clear", "group", "custom1", 0x00123456, None),
    ("group_high_bits", "group", "custom1", 0xFF123456, None),
    ("group_secondary_all_ones", "group", "custom2", 0xFFFFFFFF, None),
]
SCREENSHOT_CASES = {"control_valid_custom", "primary_high_bits", "primary_bit24_clear", "group_high_bits", "primary_not_palette"}


def originals(target: str) -> tuple[int, int]:
    return (COMPANY_PRIMARY, COMPANY_SECONDARY) if target == "company" else (GROUP_PRIMARY, GROUP_SECONDARY)


def chunk_of(target: str) -> bytes:
    return b"PLYR" if target == "company" else b"GRPS"


def locate(data: bytes, target: str, field: str | None, fallback: int) -> Record | None:
    """Find the patched livery again: by the field that was not patched, else at the offset it had in the patched save."""
    c1, c2 = originals(target)
    if field == "custom1":
        return find_record(data, chunk_of(target), None, c2, fallback)
    if field == "custom2":
        return find_record(data, chunk_of(target), c1, None, fallback)
    return find_record(data, chunk_of(target), c1, c2, fallback)


def close_windows(b) -> None:
    for w in b.windows():
        if w["class_name"] in ("Company", "CompanyLivery", "OperatingProfitGraph", "DropdownMenu", "GraphLegend", "SmallMap", "ExtraViewport"):
            try:
                b.close_window(w["class_name"], w.get("number", 0))
            except Exception:  # noqa: BLE001
                pass
    b.wait_frames(2)


def open_colour_windows(b, company: int, hq_tile: int | None) -> None:
    """
    Open windows which draw the company colours: the company window, its livery window (colour squares of every
    scheme, then of the train group), the operating profit graph, the smallmap owner view and a viewport on the company
    headquarters (drawn with the company palette). The bridge cannot read
    the livery window's colour names (they are not widget strings), so this only exercises the drawing.
    """
    close_windows(b)
    b.call("show", "company", company)
    b.wait_frames(3)
    b.click_widget("Company", company, widget("company_widget.h", "enum CompanyWidgets", "WID_C_COLOUR_SCHEME"))
    b.wait_frames(3)
    if not b.find_windows("CompanyLivery"):
        raise RuntimeError(f"livery window did not open: {[w['class_name'] for w in b.windows()]}")
    b.click_widget("CompanyLivery", company, widget("company_widget.h", "enum SelectCompanyLiveryWidgets", "WID_SCL_GROUPS_RAIL"))
    b.wait_frames(3)
    matrix = next(w for w in b.widgets("CompanyLivery", company)["widgets"]
                  if w["index"] == widget("company_widget.h", "enum SelectCompanyLiveryWidgets", "WID_SCL_MATRIX"))
    b.click(matrix["x"] + matrix["width"] // 2, matrix["y"] + 6)  # select the group
    for window in ("operating_profit_graph", "smallmap"):
        b.call("show", window)
    b.wait_frames(3)
    b.click_widget("SmallMap", 0, widget("smallmap_widget.h", "enum SmallMapWidgets", "WID_SM_OWNERS"))
    if hq_tile is not None:
        b.call("show", "viewport", hq_tile)
    b.wait_frames(3)


def build_hq(b) -> int | None:
    """Build the company headquarters on the first free spot around the map centre; its tile, or None."""
    size = b.info()["map"]
    cx, cy = size["x"] // 2, size["y"] // 2
    for r in range(2, 60, 3):
        for dx, dy in ((r, 0), (-r, 0), (0, r), (0, -r), (r, r), (-r, -r), (r, -r), (-r, r)):
            tile = (cy + dy) * size["x"] + cx + dx
            if b.docmd("BuildObject", tile, OBJECT_HQ, 0, test=True)["success"]:
                return tile if b.docmd("BuildObject", tile, OBJECT_HQ, 0)["success"] else None
    return None


def run(ctx):
    cfg = {k: dict(v) for k, v in SMALL_MAP.items()}
    cfg["misc"] = {"savegame_format": "none"}
    inst = ctx.solo(args=["-g", "-G", "5151"], lockstep=True, config=cfg)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    company = b.info()["local_company"]
    save_dir = inst.dir / "save"

    # A company with custom primary and secondary colours and a train group with its own custom colours.
    for primary, colour in ((True, COMPANY_PRIMARY), (False, COMPANY_SECONDARY)):
        res = b.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, primary, 0, colour)
        ctx.check(res["success"], f"company {'primary' if primary else 'secondary'} colour set to #{colour & 0xFFFFFF:06X}")
    res = b.docmd("CreateGroup", 0, 0, 0xFFFF)
    ctx.check(res["success"], "train group created")
    group = res.get("result_data", 0)
    for primary, colour in ((True, GROUP_PRIMARY), (False, GROUP_SECONDARY)):
        res = b.docmd("SetGroupLivery", 0, group, primary, 0, colour)
        ctx.check(res["success"], f"group {'primary' if primary else 'secondary'} colour set to #{colour & 0xFFFFFF:06X}")
    hq_tile = build_hq(b)
    ctx.check(hq_tile is not None, f"company headquarters built (tile {hq_tile})")
    b.step(10)

    b.save_game("base")
    base = wait_file(save_dir / "base.sav")
    ctx.check(base[:4] == b"OTTN", f"base save is uncompressed (tag {base[:4]!r})")
    records = {t: find_record(base, chunk_of(t), *originals(t)) for t in ("company", "group")}
    ctx.check(all(records.values()), f"custom colour fields found in the base save: {dict((t, r and r.pos) for t, r in records.items())}")
    for t, r in records.items():
        state = r.read(base)
        ctx.check(state["custom1"] == originals(t)[0] and state["custom2"] == originals(t)[1], f"{t} livery decoded from the base save: {state}")
        ctx.check(not sane(state["colour1"], state["custom1"]) and not sane(state["colour2"], state["custom2"]),
                  f"{t} livery in the base save is sane (checks the nearest preset port): {sane(state['colour1'], state['custom1'])}"
                  f"{sane(state['colour2'], state['custom2'])}")

    failures = []
    converted = {}
    for name, target, field, value, colour_patch in CASES:
        what = f"[{name}]"
        rec = records[target]
        data = bytearray(base)
        if field is not None:
            off = rec.pos if field == "custom1" else rec.pos + 4
            data[off:off + 4] = be32(value)
            if colour_patch == "nearest":
                data[rec.pos - (2 if field == "custom1" else 1)] = nearest_preset(value)
        patched_state = rec.read(bytes(data))
        ctx.note(f"{what} {target} livery as saved: {patched_state}")
        (save_dir / f"{name}.sav").write_bytes(bytes(data))

        try:
            b.load_game(name)
            loaded = True
        except Exception as e:  # noqa: BLE001
            loaded = False
            ctx.note(f"{what} load did not complete: {e!r}")
        if not inst.alive():
            failures.append(f"{what} crashed on load: {crash_summary(inst)}")
            check_alive(ctx, [inst], f"{what} after loading", settle=1.0)
            break
        if not loaded:
            # Refusing the damaged save is a sane outcome, as long as the game survives it.
            check_alive(ctx, [inst], f"{what} after the refused load", settle=1.0)
            ctx.note(f"{what} the save was refused; game mode {b.info()['game_mode']}")
            b.wait_until(lambda b: b.info()["game_mode"] in ("normal", "menu"), timeout=60, what="game after a refused load")
            continue

        b.step(100)
        check_alive(ctx, [inst], f"{what} 100 ticks after loading")
        try:
            open_colour_windows(b, company, hq_tile)
        except Exception as e:  # noqa: BLE001
            ctx.check(False, f"{what} company and livery windows open: {e!r}", soft=True)
            failures.append(f"{what} GUI: {e!r}")
        b.step(20)
        if name in SCREENSHOT_CASES:
            ctx.screenshot(b, name)
        check_alive(ctx, [inst], f"{what} company, livery and graph windows drawn")
        if not inst.alive():
            failures.append(f"{what} crashed while drawing: {crash_summary(inst)}")
            break
        close_windows(b)

        b.save_game(f"{name}_resaved")
        resaved = wait_file(save_dir / f"{name}_resaved.sav")
        rec_after = locate(resaved, target, field, rec.pos - base.find(chunk_of(target)))
        if rec_after is None:
            ctx.check(False, f"{what} livery found again in the re-saved game", soft=True)
            failures.append(f"{what} livery not found in the re-saved game")
            continue
        state = rec_after.read(resaved)
        ctx.note(f"{what} {target} livery after loading and saving again: {state}")

        problems = [p for p in (sane(state["colour1"], state["custom1"]), sane(state["colour2"], state["custom2"])) if p]
        ok = ctx.check(not problems, f"{what} {target} colours after loading are ones a command could set: "
                       f"primary {describe(state['colour1'], state['custom1'])}, secondary {describe(state['colour2'], state['custom2'])}"
                       + (f": {'; '.join(problems)}" if problems else ""), soft=True)
        if not ok:
            failures.append(f"{what} {'; '.join(problems)}")

        if "_not_palette" in name:
            # An old RGB colour is replaced by a palette colour, by the same one whenever the save is loaded.
            now = state[field]
            used = set(originals("company") + originals("group")) - {originals(target)[0 if field == "custom1" else 1]}
            ctx.check(is_custom(now) and rgb(now) in PICKABLE_RGB and now != value,
                      f"{what} #{value & 0xFFFFFF:06X}, which is not in the palette, became the palette colour #{now & 0xFFFFFF:06X}")
            ctx.check(now not in used, f"{what} the new colour #{now & 0xFFFFFF:06X} is not one of the other colours in use")
            first = converted.setdefault(name.removesuffix("_again"), now)
            if name.endswith("_again"):
                ctx.check_eq(now, first, f"{what} loading the same save again gives the same colour")
            other = "custom2" if field == "custom1" else "custom1"
            ctx.check_eq(state[other], patched_state[other], f"{what} the other colour of the livery, a palette colour, is kept")

        if name.startswith("control"):
            ctx.check_eq((state["custom1"], state["custom2"]), (patched_state["custom1"], patched_state["custom2"]),
                         f"{what} the colours survive loading and saving unchanged")

    ctx.check(not failures, f"every damaged custom colour is cleaned up or survives as a valid colour: {failures}")
    check_alive(ctx, [inst], "end of the test")
