"""
Custom (RGB) company colours survive joining, saving and loading. Three clients found a company each: company A gets
custom colours (magenta / black) plus a custom bus livery, company B gets black / white plus a steam livery that mixes a
preset and a custom colour and a road vehicle group with a custom livery, company C keeps preset colours as control.
A spectator and a client that joins company A directly come in later (map download), then every instance saves its own
game and the liveries in those saves are compared: everyone must see exactly the colours of the server. The server's
save is then loaded by a new dedicated server, clients join companies A and B and as spectator, and finally the same
save is loaded in single player: the colours must equal those before the save, nobody may crash or desync.

The colours are read from the savegames each instance writes (the debug bridge does not descend into the livery
sub-structures), with a small reader for the table chunks PLYR (company liveries) and GRPS (group liveries). Nobody
chats or gives money, so the console colour of custom coloured companies is not involved.
"""

from __future__ import annotations

import lzma
import shutil
import struct
import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (BLACK, DEFAULT_LIVERY, SMALL_MAP, SPECTATOR, WHITE, check_alive, company_of, nearest_palette_colour,  # noqa: E402
                           open_company_window, widget)
from mp import Cluster  # noqa: E402
from ottd import Instance  # noqa: E402

CONFIG = {k: dict(v) for k, v in SMALL_MAP.items()}
CONFIG["network"] = {"max_companies": 15}

LIVERY_SCHEMES = 23  # LiveryScheme::End
STEAM, BUS = 1, 14  # LiveryScheme::Steam, LiveryScheme::Bus
RED, YELLOW, GREEN = 4, 3, 6  # Colours
PRIMARY, SECONDARY = 1, 2  # Livery::Flags
ROAD = 1  # VehicleType::Road
INVALID_GROUP = 0xFFFF

MAGENTA = nearest_palette_colour(255, 0, 255)
LIME = nearest_palette_colour(0, 255, 0)
SKY = nearest_palette_colour(0x20, 0xC0, 0xF0)
RUST = nearest_palette_colour(0x80, 0x40, 0x00)
NAVY = nearest_palette_colour(0x11, 0x22, 0x33)
PASTEL = nearest_palette_colour(0xAB, 0xCD, 0xEF)
RUN_TICKS = 300

# ---- custom colour model (port of custom_colour.cpp, to know the preset colour the game must store) ----

PRESET_RGB = [(40, 92, 164), (96, 136, 108), (204, 104, 124), (232, 184, 16), (224, 0, 0), (80, 140, 160), (92, 156, 52),
              (104, 124, 76), (56, 144, 232), (204, 128, 96), (100, 100, 136), (120, 88, 224), (252, 176, 48),
              (152, 132, 92), (148, 149, 148), (232, 232, 232)]


def nearest_preset(colour: int) -> int:
    """GetNearestPresetColour()."""
    r1, g1, b1 = (colour >> 16) & 0xFF, (colour >> 8) & 0xFF, colour & 0xFF

    def distance(rgb):
        r2, g2, b2 = rgb
        avgr = (r1 + r2) // 2
        return (512 + avgr) * (r1 - r2) ** 2 + 1024 * (g1 - g2) ** 2 + (767 - avgr) * (b1 - b2) ** 2

    return min(range(len(PRESET_RGB)), key=lambda i: (distance(PRESET_RGB[i]), i))


# ---- savegame reader: just enough to read table chunks of the uncompressed/zlib/lzma format ----

FILE_SIZES = {1: 1, 2: 1, 3: 2, 4: 2, 5: 4, 6: 4, 7: 8, 8: 8, 9: 2}  # SLE_FILE_I8 .. SLE_FILE_STRINGID
FILE_SIGNED = {1, 3, 5, 7}
FILE_STRING, FILE_STRUCT, HAS_LENGTH = 10, 11, 0x10


def _gamma(buf: bytes, pos: int) -> tuple[int, int]:
    first = buf[pos]
    extra = 0
    while extra < 5 and first & (0x80 >> extra):
        extra += 1
    if extra > 4:
        raise ValueError(f"bad gamma at {pos}")
    value = first & (0x7F >> extra)
    for i in range(extra):
        value = (value << 8) | buf[pos + 1 + i]
    return value, pos + 1 + extra


def _table_header(buf: bytes, pos: int) -> tuple[list, int]:
    """Field list [(type, name, sub header)]; headers of sub-structures follow depth first."""
    fields = []
    while True:
        t = buf[pos]
        pos += 1
        if t == 0:
            break
        n, pos = _gamma(buf, pos)
        fields.append([t, buf[pos:pos + n].decode("utf-8"), None])
        pos += n
    for f in fields:
        if f[0] & 0xF == FILE_STRUCT:
            f[2], pos = _table_header(buf, pos)
    return fields, pos


def _scalar(buf: bytes, pos: int, t: int) -> tuple[int, int]:
    size = FILE_SIZES[t]
    return int.from_bytes(buf[pos:pos + size], "big", signed=t in FILE_SIGNED), pos + size


def _table_object(buf: bytes, pos: int, fields: list) -> tuple[dict, int]:
    obj = {}
    for t, name, sub in fields:
        base = t & 0xF
        if not t & HAS_LENGTH:
            obj[name], pos = _scalar(buf, pos, base)
            continue
        n, pos = _gamma(buf, pos)
        if base == FILE_STRUCT:
            items = []
            for _ in range(n):
                item, pos = _table_object(buf, pos, sub)
                items.append(item)
            obj[name] = items
        elif base == FILE_STRING:
            obj[name] = buf[pos:pos + n].decode("utf-8", errors="replace")
            pos += n
        else:
            values = []
            for _ in range(n):
                v, pos = _scalar(buf, pos, base)
                values.append(v)
            obj[name] = values
    return obj, pos


def read_table_chunks(path: Path, wanted: set[str]) -> dict[str, dict[int, dict]]:
    """Chunk id -> {index: object} for the wanted table chunks of a savegame."""
    data = path.read_bytes()
    tag, body = data[:4], data[8:]
    if tag == b"OTTX":
        body = lzma.decompress(body)
    elif tag == b"OTTZ":
        body = zlib.decompress(body)
    elif tag != b"OTTN":
        raise ValueError(f"{path.name}: unsupported savegame format {tag!r}")
    out: dict[str, dict[int, dict]] = {}
    pos = 0
    while True:
        cid = body[pos:pos + 4]
        pos += 4
        if cid == b"\0\0\0\0":
            break
        name = cid.decode("latin-1")
        m = body[pos]
        pos += 1
        ext = 0
        if m & 0xF == 0xF:  # ChunkType::ExtendedHeader
            ext = struct.unpack(">I", body[pos:pos + 4])[0]
            m = body[pos + 4]
            pos += 5
        ctype = m & 0xF
        if ctype == 0:  # Riff
            length = ((body[pos] << 16) | ((m >> 4) << 24)) + struct.unpack(">H", body[pos + 1:pos + 3])[0]
            pos += 3
            if ext & 1:  # SLCEHF_BIG_RIFF
                length |= struct.unpack(">I", body[pos:pos + 4])[0] << 28
                pos += 4
            pos += length
            continue
        if ctype not in (1, 2, 3, 4):
            raise ValueError(f"{path.name}: chunk {name} has unknown type {ctype}")
        table, sparse = ctype in (3, 4), ctype in (2, 4)
        header = None
        if table:
            n, pos = _gamma(buf=body, pos=pos)
            if name in wanted:
                header, end = _table_header(body, pos)
                if end != pos + n - 1:
                    raise ValueError(f"{path.name}: {name} header length mismatch")
            pos += n - 1
        objects: dict[int, dict] = {}
        index = -1
        while True:
            n, pos = _gamma(body, pos)
            if n == 0:
                break
            end = pos + n - 1
            if sparse:
                index, pos = _gamma(body, pos)
            else:
                index += 1
            if header is not None and end > pos:
                obj, p = _table_object(body, pos, header)
                if p != end:
                    raise ValueError(f"{path.name}: {name}[{index}] read {p - pos} of {end - pos} bytes")
                objects[index] = obj
            pos = end
        if name in wanted:
            out[name] = objects
    missing = wanted - set(out)
    if missing:
        raise ValueError(f"{path.name}: chunks {sorted(missing)} not found")
    return out


LIVERY_FIELDS = ("in_use", "colour1", "colour2", "custom1", "custom2")


def colours_in_save(path: Path) -> dict:
    """{"companies": {id: {"colour", "liveries": [livery dict per scheme]}}, "groups": {id: {owner, livery dict}}}."""
    chunks = read_table_chunks(path, {"PLYR", "GRPS"})
    companies = {cid: {"colour": c["colour"], "liveries": [{k: l[k] for k in LIVERY_FIELDS} for l in c["liveries"]]}
                 for cid, c in chunks["PLYR"].items()}
    groups = {}
    for gid, g in chunks["GRPS"].items():
        groups[gid] = {"owner": g["owner"], **{k: g[f"livery.{k}"] for k in LIVERY_FIELDS}}
    return {"companies": companies, "groups": groups}


# ---- scenario ----

def set_colour(ctx, b, scheme: int, primary: bool, colour: int, custom: int, what: str) -> None:
    res = b.docmd("SetCompanyColour", 0, scheme, primary, colour, custom)
    ctx.check(res["success"], f"{what}: {'primary' if primary else 'secondary'} colour of scheme {scheme} set ({res.get('error')})")


def livery(primary: int, secondary: int, in_use: int = 0) -> dict:
    """Expected livery: a custom colour (bit 24 set) or a preset colour index for each of both colours."""
    def split(c):
        return (nearest_preset(c), c) if c >> 24 else (c, 0)
    (c1, k1), (c2, k2) = split(primary), split(secondary)
    return {"in_use": in_use, "colour1": c1, "colour2": c2, "custom1": k1, "custom2": k2}


def join(ctx, cluster: Cluster, inst: Instance, suffix: str) -> None:
    cluster.clients.append(inst)
    ctx.instances.append(inst)
    inst.start("-n", f"127.0.0.1:{cluster.server_port}{suffix}", wait=120)
    inst.bridge.wait_until(lambda b: (i := b.info())["networking"] and i["game_mode"] == "normal" and i["client_id"] != 0,
                           timeout=120, what=f"{inst.name} to join")
    cluster.write_state()


def save_colours(ctx, inst: Instance, name: str) -> dict:
    """Save the game on the instance and read the colours from the file. The file is written by a save thread, so
    it may appear or be completed a little after the console reported the save."""
    path = inst.dir / "save" / f"{name}.sav"
    if path.exists():
        path.unlink()
    inst.bridge.save_game(name)
    deadline = time.monotonic() + 60
    while True:
        try:
            if path.is_file() and path.stat().st_size > 0:
                return colours_in_save(path)
            error = "file not written"
        except (ValueError, EOFError, IndexError, lzma.LZMAError, zlib.error, struct.error) as e:
            error = repr(e)
        if time.monotonic() > deadline:
            ctx.check(False, f"{inst.name} saved its game as {path.name} and it can be read: {error}")
        time.sleep(0.2)


def compare_all(ctx, instances: list[Instance], reference: dict, phase: str, save_name: str) -> None:
    """Every instance saves its game; the colours in each save must equal the reference."""
    for inst in instances:
        seen = save_colours(ctx, inst, save_name)
        for cid, ref in reference["companies"].items():
            got = seen["companies"].get(cid)
            ctx.check(got is not None, f"{phase}: {inst.name} knows company {cid}")
            ctx.check_eq(got["colour"], ref["colour"], f"{phase}: {inst.name} company {cid} colour")
            bad = [s for s in range(LIVERY_SCHEMES) if got["liveries"][s] != ref["liveries"][s]]
            ctx.check(not bad, f"{phase}: {inst.name} has the {LIVERY_SCHEMES} liveries of company {cid} like the reference"
                      + (f"; differing schemes {bad}: {[(got['liveries'][s], ref['liveries'][s]) for s in bad[:3]]}" if bad else ""))
        ctx.check_eq(sorted(seen["companies"]), sorted(reference["companies"]), f"{phase}: {inst.name} has the same companies")
        ctx.check_eq(seen["groups"], reference["groups"], f"{phase}: {inst.name} group liveries")


def screenshot_liveries(ctx, b, company: int, label: str) -> None:
    """Screenshot of the company window and the colour scheme window of the client's own company."""
    open_company_window(b, company)
    b.click_widget("Company", company, widget("company_widget.h", "enum CompanyWidgets", "WID_C_COLOUR_SCHEME"))
    b.wait_frames(5)
    ctx.screenshot(b, label)


def check_health(ctx, cluster: Cluster, what: str) -> None:
    check_alive(ctx, cluster.instances, what)
    problems = cluster.health()
    ctx.check(not problems, f"{what}: no desync/disconnect messages" + (": " + "; ".join(problems[:5]) if problems else ""))


def run(ctx):
    # ---- 1. three companies, colours set while the clients are connected ----
    cluster = ctx.cluster(clients=3, seed=5151, company="new", server_config=CONFIG)
    server = cluster.server.bridge
    c1, c2, c3 = (c.bridge for c in cluster.clients)
    co_a, co_b, co_c = company_of(c1), company_of(c2), company_of(c3)
    ctx.check(len({co_a, co_b, co_c}) == 3, f"three companies founded ({co_a}, {co_b}, {co_c})")

    set_colour(ctx, c1, DEFAULT_LIVERY, True, 0, MAGENTA, "company A")
    set_colour(ctx, c1, DEFAULT_LIVERY, False, 0, BLACK, "company A")
    set_colour(ctx, c1, BUS, True, 0, SKY, "company A")
    set_colour(ctx, c1, BUS, False, 0, RUST, "company A")
    set_colour(ctx, c2, DEFAULT_LIVERY, True, 0, BLACK, "company B")
    set_colour(ctx, c2, DEFAULT_LIVERY, False, 0, WHITE, "company B")
    set_colour(ctx, c2, STEAM, True, RED, 0, "company B")
    set_colour(ctx, c2, STEAM, False, 0, LIME, "company B")
    set_colour(ctx, c3, DEFAULT_LIVERY, True, GREEN, 0, "company C")
    set_colour(ctx, c3, DEFAULT_LIVERY, False, YELLOW, 0, "company C")
    res = c2.docmd("CreateGroup", 0, ROAD, INVALID_GROUP)
    ctx.check(res["success"], f"company B created a road vehicle group ({res.get('error')})")
    group = res.get("result_data")  # the new group's id
    for primary, custom in ((True, NAVY), (False, PASTEL)):
        res = c2.docmd("SetGroupLivery", 0, group, primary, 0, custom)
        ctx.check(res["success"], f"company B group {group}: {'primary' if primary else 'secondary'} livery colour set ({res.get('error')})")

    # ---- 2. late joiners: a spectator and a client joining company A (map download with custom colours) ----
    join(ctx, cluster, Instance("client4", mode="headless", root=cluster.root), "#255")
    join(ctx, cluster, Instance("client5", mode="headless", root=cluster.root), f"#{co_a + 1}")
    c4, c5 = cluster.clients[3].bridge, cluster.clients[4].bridge
    ctx.check_eq(c4.info()["local_company"], SPECTATOR, "client4 joined as spectator")
    ctx.check_eq(c5.info()["local_company"], co_a, "client5 joined the custom coloured company A directly")
    check_alive(ctx, cluster.instances, "late clients joined", settle=2.0)
    server.wait_ticks(RUN_TICKS, timeout_ms=60000)
    check_health(ctx, cluster, f"{RUN_TICKS} ticks after the late joins")

    # The server's own colours, checked against what was set.
    reference = save_colours(ctx, cluster.server, "cc_reference")
    comp = reference["companies"]
    ctx.check_eq(sorted(comp), sorted([co_a, co_b, co_c]), "the server's save has the three companies")
    expected = {
        (co_a, DEFAULT_LIVERY): livery(MAGENTA, BLACK, PRIMARY),  # Default gets Primary as soon as another scheme is in use
        (co_a, STEAM): livery(MAGENTA, BLACK),  # unused schemes follow the default livery
        (co_a, BUS): livery(SKY, RUST, PRIMARY | SECONDARY),
        (co_b, DEFAULT_LIVERY): livery(BLACK, WHITE, PRIMARY),
        (co_b, STEAM): livery(RED, LIME, PRIMARY | SECONDARY),
        (co_b, BUS): livery(BLACK, WHITE),
        (co_c, DEFAULT_LIVERY): livery(GREEN, YELLOW),
        (co_c, BUS): livery(GREEN, YELLOW),
    }
    for (cid, scheme), want in expected.items():
        ctx.check_eq(comp[cid]["liveries"][scheme], want, f"server: company {cid} livery scheme {scheme}")
    for cid, primary in ((co_a, MAGENTA), (co_b, BLACK)):
        ctx.check_eq(comp[cid]["colour"], nearest_preset(primary), f"server: company {cid} colour is the preset nearest to its custom colour")
    ctx.check_eq(comp[co_c]["colour"], GREEN, "server: company C keeps its preset colour")
    ctx.check_eq(reference["groups"].get(group), {"owner": co_b, **livery(NAVY, PASTEL, PRIMARY | SECONDARY)},
                 f"server: group {group} livery")

    compare_all(ctx, cluster.clients, reference, "before save", "cc_view")
    check_health(ctx, cluster, "saves on every instance")
    screenshot_liveries(ctx, c5, co_a, "client5_company_a_liveries")

    # ---- 3. a new server loads the server's save, clients join ----
    saved = (ctx.out / "cc_reference.sav").resolve()  # The game runs in its own directory.
    shutil.copyfile(cluster.server.dir / "save" / "cc_reference.sav", saved)
    cluster.stop()
    ctx.clusters.remove(cluster)
    for inst in cluster.instances:
        ctx.instances.remove(inst)

    reload = Cluster(clients=0, session="reload", root=ctx.out / "instances", save=str(saved), server_config=CONFIG)
    ctx.clusters.append(reload)
    ctx.instances += reload.instances
    reload.start()
    after = save_colours(ctx, reload.server, "cc_loaded")
    ctx.check_eq(after, reference, "loaded server: colours equal those before the save")
    join(ctx, reload, Instance("rclient1", mode="headless", root=reload.root), f"#{co_a + 1}")
    join(ctx, reload, Instance("rclient2", mode="headless", root=reload.root), f"#{co_b + 1}")
    join(ctx, reload, Instance("rclient3", mode="headless", root=reload.root), "#255")
    for inst, want in zip(reload.clients, (co_a, co_b, SPECTATOR)):
        ctx.check_eq(inst.bridge.info()["local_company"], want, f"{inst.name} joined company {want} of the loaded game")
    check_alive(ctx, reload.instances, "clients joined the loaded game", settle=2.0)
    reload.server.bridge.wait_ticks(RUN_TICKS, timeout_ms=60000)
    check_health(ctx, reload, f"{RUN_TICKS} ticks after loading")
    compare_all(ctx, reload.instances, reference, "after load", "cc_view")
    check_health(ctx, reload, "saves after loading")
    screenshot_liveries(ctx, reload.clients[1].bridge, co_b, "loaded_rclient2_company_b_liveries")

    # ---- 4. single player load of the same save ----
    solo = ctx.solo("solo", args=["-g", str(saved)], lockstep=True)
    b = solo.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=60, what="single player game")
    b.step(RUN_TICKS)
    compare_all(ctx, [solo], reference, "single player", "cc_solo")
    check_alive(ctx, [solo], "single player load")
