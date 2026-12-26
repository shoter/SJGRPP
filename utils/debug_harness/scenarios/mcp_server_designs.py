"""
MCP server: the looks of stations. The tools tell which design a stop has, build others with the same or a chosen design,
refuse designs which do not fit without building or paying anything, list the designs, and give pictures of the map which
are drawn without moving the view of the player.
"""

import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import station_grf as grf  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, build, find_site, money  # noqa: E402
from ottd import free_port  # noqa: E402

DEFAULT = {"newgrf": False}


def decode_png(data: bytes) -> tuple[int, int, bytes]:
    """Width, height and the pixels (RGB or numbers of colours) of a PNG as the game writes it, without filters."""
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "a PNG file"
    pos, chunks = 8, {}
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        chunks[kind] = chunks.get(kind, b"") + data[pos + 8:pos + 8 + length]
        pos += length + 12
    width, height, _, colour_type = struct.unpack(">IIBB", chunks[b"IHDR"][:10])
    line = width * (3 if colour_type == 2 else 1) + 1
    raw = zlib.decompress(chunks[b"IDAT"])
    assert len(raw) == line * height and b"IEND" in chunks, "a complete picture"
    return width, height, b"".join(raw[y * line + 1:(y + 1) * line] for y in range(height))


def start(ctx, name: str, content: Path, newgrf: dict, args: list[str]):
    port = free_port()
    config = {**CONFIG, "newgrf": newgrf, "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false", "mcp_server_build": "true"}}
    b = ctx.solo(name, args=args, lockstep=True, config=config, content=content).bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    return b, McpClient(port)


def run(ctx):
    content = grf.make_content(ctx.out / "content")
    b, client = start(ctx, "solo", content, {grf.FILE: ""}, ["-g", "-G", "4242"])
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    x, y = find_site(b, 14, 8)
    client.tool("build_road", x=x, y=y + 1, to_x=x + 13, to_y=y + 1)

    def stop(dx: int, **arguments) -> dict:
        return {"x": x + dx, "y": y, "type": "truck", "direction": "south-east", "separate_station": True, **arguments}

    def look(tx: int, ty: int) -> tuple:
        tile = client.tool("get_tile", x=tx, y=ty)
        return tile.get("station_part"), tile.get("drive_through"), tile.get("direction"), tile.get("design")

    def chosen(index: int, class_id: str = grf.CLASS) -> dict:
        return {"class_id": class_id, "index": index}

    # What a tile tells.
    result = build(ctx, client, "build_road_stop", **stop(0))
    ctx.check_eq(result["design"], DEFAULT, "without a design it has the default graphics")
    ctx.check_eq(look(x, y), ("truck stop", False, "south-east", DEFAULT), "a bay with the default graphics")
    mast = grf.design(grf.MAST)
    result = build(ctx, client, "build_road_stop", **stop(2, design=chosen(grf.MAST)))
    ctx.check_eq((result["design"], result["connected_to_road"]), (mast, True), "a stop with a chosen design")
    ctx.check_eq(look(x + 2, y), ("truck stop", False, "south-east", mast), "the tile tells it")
    for dx, direction, told in ((4, "south-west", "north-east"), (5, "north-east", "north-east")):
        client.tool("build_road_stop", x=x + dx, y=y + 1, type="bus", direction=direction, drive_through=True)
        ctx.check_eq(look(x + dx, y + 1), ("bus stop", True, told, DEFAULT), f"a drive-through stop towards {direction} has one of its two sides")
    area = {"x": x, "y": y, "width": 6, "height": 2}
    full = [t for t in client.tool("get_tiles", **area)["tiles"] if t["type"] == "station"]
    ctx.check(len(full) == 4 and all({"drive_through", "direction", "design"} <= set(t) for t in full), "an area has the same fields")
    ctx.check(not any({"drive_through", "direction", "design"} & set(t) for t in client.tool("get_tiles", brief=True, **area)["tiles"]), "but not when it is brief")

    # Copying a design.
    source = {"x": x + 2, "y": y}
    estimate = client.tool("estimate_cost", tool="build_road_stop", arguments=stop(7, type="bus", copy_design_from=source))
    ctx.check_eq((estimate["possible"], estimate["design"]), (True, mast), "the estimate tells the design")
    result = build(ctx, client, "build_road_stop", **stop(7, type="bus", copy_design_from=source))
    ctx.check_eq(look(x + 7, y), ("bus stop", False, "south-east", mast), "only the look is copied, not the type")
    ctx.check_eq(client.tool("build_road_stop", x=x + 9, y=y + 1, type="truck", direction="north-east", drive_through=True, copy_design_from=source)["design"], mast, "also for a drive-through stop")
    build(ctx, client, "build_road_stop", **stop(8, copy_design_from={"x": x, "y": y}))
    ctx.check_eq(look(x + 8, y)[3], DEFAULT, "the default graphics can be copied")
    ctx.check_eq(client.tool("build_road_stop", **stop(1))["design"], DEFAULT, "the design of the last stop is not used again")

    # Designs which do not fit.
    before = money(client)
    for expected, arguments in (
            ("not for bus stops", {"type": "bus", "drive_through": True, "design": chosen(grf.TRUCK_LANE)}),
            ("not for truck stops", {"design": chosen(grf.BUS_BAY)}),
            ("drive-through stops, not for bays", {"design": chosen(grf.TRUCK_LANE)}),
            ("only for tram tracks", {"design": chosen(grf.TRAM_HALT)}),
            ("not available now", {"design": chosen(grf.FUTURE)}),
            ("only the designs 0 to 4", {"design": chosen(5)}),
            ("There is no class 'WAYP'", {"design": chosen(0, "WAYP")}),
            ("There is no class 'NONE'", {"design": chosen(0, "NONE")}),
            ("either 'design' or 'copy_design_from'", {"design": chosen(grf.MAST), "copy_design_from": source}),
            ("There is no bus or truck stop at", {"copy_design_from": {"x": x + 3, "y": y + 1}}),
            ("'copy_design_from.y' is missing", {"copy_design_from": {"x": x}}),
            ("Unknown argument 'design.name'", {"design": {**chosen(0), "name": "Mast stop"}})):
        arguments = stop(12, **arguments)
        error = client.tool_error("build_road_stop", **arguments) or ""
        ctx.check(expected in error, f"refused: {error}")
        ctx.check_eq(client.tool_error("estimate_cost", tool="build_road_stop", arguments=arguments), error, "the estimate says the same")
    ctx.check(money(client) == before and client.tool("get_tile", x=x + 12, y=y)["type"] in ("clear", "trees"), "nothing was built or paid")

    # Several actions: a design can be copied from a stop which an earlier step builds.
    road = {"tool": "build_road", "arguments": {"x": x, "y": y + 4, "to_x": x + 6, "to_y": y + 4}}
    first = {"tool": "build_road_stop", "arguments": {**stop(1, design=chosen(grf.MAST)), "y": y + 3}}
    second = {"tool": "build_road_stop", "arguments": {**stop(4, copy_design_from={"x": x + 1, "y": y + 3}), "y": y + 3}}
    wrong = {"tool": "build_road_stop", "arguments": {**stop(5, design=chosen(grf.BUS_BAY)), "y": y + 3}}
    lost = {"tool": "build_road_stop", "arguments": {**stop(5, copy_design_from={"x": x + 6, "y": y + 3}), "y": y + 3}}
    batch = client.tool("estimate_batch", steps=[road, first, second])
    ctx.check(batch["possible"] and batch["steps"][2].get("assumed"), f"the copy is assumed to be possible ({batch['steps'][2]})")
    for bad, text in ((wrong, "not for truck stops"), (lost, "There is no bus or truck stop")):
        batch = client.tool("estimate_batch", steps=[road, first, bad])
        ctx.check(not batch["possible"] and text in batch["steps"][2]["reason"], f"but not a wrong design ({batch['steps'][2]})")
    batch = client.tool("execute_batch", steps=[road, first, second])
    ctx.check(batch["done"] and [s.get("design") for s in batch["steps"]] == [None, mast, mast], f"both get the design ({batch})")
    batch = client.tool("execute_batch", steps=[wrong])
    ctx.check(not batch["done"] and "not for truck stops" in batch["error"] and batch["cost"] == 0, f"a wrong one is not built ({batch})")

    # Railway stations and waypoints.
    rail = grf.RAIL_CLASS
    station = {"x": x + 8, "y": y + 3, "axis": "x", "length": 2}
    error = client.tool_error("build_rail_station", platforms=2, design=chosen(0, rail), **station) or ""
    ctx.check("does not allow 2 platforms" in error, f"refused: {error}")
    result = build(ctx, client, "build_rail_station", platforms=1, design=chosen(0, rail), **station)
    ctx.check_eq((result["design"]["name"], look(x + 9, y + 3)), (grf.RAIL_NAME, ("train station", None, None, result["design"])), "a railway station with a design")
    result = build(ctx, client, "build_rail_station", platforms=1, copy_design_from={"x": x + 8, "y": y + 3}, separate_station=True, **{**station, "y": y + 5})
    ctx.check_eq(result["design"]["name"], grf.RAIL_NAME, "and a copy of it")
    result = build(ctx, client, "build_waypoint", x=x + 11, y=y + 1, **{"for": "road vehicles"}, design=chosen(1, "WAYP"))
    ctx.check_eq((result["design"]["name"], look(x + 11, y + 1)[3]), ("Road beacon", result["design"]), "a waypoint with a design")
    ctx.check("no designs" in (client.tool_error("build_waypoint", x=x, y=y, **{"for": "ships"}, design=chosen(0, "WAYP")) or ""), "a buoy has none")

    # The list.
    designs = client.all_pages("list_station_designs", "designs", limit=3)
    own = {d["name"]: d for d in designs if d.get("grf_id") == grf.GRF_ID}
    ctx.check_eq(set(own), {s[0] for s in grf.STOPS} | {grf.RAIL_NAME}, "all designs of the NewGRF")
    ctx.check_eq([(d["kind"], d["class_id"], d["index"]) for d in designs if not d["newgrf"]],
                 [("road stop", "DFLT", 0), ("waypoint", "WAYP", 0), ("rail station", "DFLT", 0), ("waypoint", "WAYP", 0)], "and the default ones")
    for name, types, forms, on, available in (("Mast stop", ["bus", "truck"], ["bay", "drive-through"], ["road", "tram tracks"], True),
                                              ("Truck lane", ["truck"], ["drive-through"], ["road", "tram tracks"], True),
                                              ("Tram halt", ["bus", "truck"], ["bay", "drive-through"], ["tram tracks"], False),
                                              ("Future stop", ["bus", "truck"], ["bay", "drive-through"], ["road", "tram tracks"], False),
                                              ("Bus bay", ["bus"], ["bay", "drive-through"], ["road"], True)):
        d = own[name]
        ctx.check_eq((d["stop_types"], d["forms"], d["on"], d["available"]), (types, forms, on, available), f"what '{name}' allows")
    ctx.check_eq({k: own["Mast stop"][k] for k in mast}, mast, "the same fields as of a tile")
    ctx.check_eq(own[grf.RAIL_NAME]["platforms_not_allowed"], grf.PLATFORMS_NOT_ALLOWED, "the limits of a railway station")

    def names(**filters) -> list[str]:
        return [d["name"] for d in client.tool("list_station_designs", **filters)["designs"] if d["newgrf"]]

    ctx.check_eq(names(type="bus", available_only=True), ["Mast stop", "Bus bay"], "for buses, available now")
    ctx.check_eq(names(type="truck", drive_through=False), ["Mast stop", "Tram halt", "Future stop"], "bays for trucks")
    ctx.check_eq(names(kind="waypoint"), ["Road beacon"], "waypoints")
    ctx.check_eq(names(kind="rail station"), [grf.RAIL_NAME], "railway stations")
    ctx.check_eq((names(name="lane"), len(names(name="harness stops"))), (["Truck lane"], 5), "by the name of the design or of the class")

    # Pictures. The view of the player looks somewhere else and stays there.
    b.console("setting gui.mcp_server_build 0")
    b.console("scrollto instant 5 5")
    b.wait_frames(3)
    view = b.tile_screen(x, y)
    pictures = {}
    for label, dx in (("default", 0), ("mast", 2)):
        info, png = client.image("get_screenshot", x=x + dx, y=y, zoom="in_2x")
        width, height, pixels = decode_png(png)
        ctx.check_eq((info, width, height), ({"x": x + dx, "y": y, "width": 640, "height": 480, "zoom": "in_2x"}, 640, 480), "a picture of the usual size")
        ctx.check(len({pixels[i:i + 3] for i in range(0, len(pixels), 3)}) > 20, "with something on it")
        pictures[label] = pixels
        (ctx.out / f"{label}.png").write_bytes(png)
    ctx.check(pictures["default"] != pictures["mast"], "the stops look different")
    ctx.check_eq(b.tile_screen(x, y), view, "the view of the player did not move")
    sizes = {zoom: decode_png(client.image("get_screenshot", x=x, y=y, width=200, height=100, zoom=zoom)[1]) for zoom in ("in_4x", "in_2x", "normal", "out_2x", "out_4x")}
    ctx.check(all(p[:2] == (200, 100) for p in sizes.values()) and len({p[2] for p in sizes.values()}) == 5, "all zoom levels")
    large = decode_png(client.image("get_screenshot", x=1, y=1, width=1600, height=1600, zoom="out_4x")[1])
    ctx.check_eq(large[:2], (1600, 1600), "the largest picture, at the edge of the map")
    town = client.tool("list_towns")["towns"][0]
    solid, transparent = (decode_png(client.image("get_screenshot", x=town["x"], y=town["y"], transparent_buildings=t)[1])[2] for t in (False, True))
    ctx.check(solid != transparent, "houses can be transparent")
    b.console("setting gui.zoom_min 2")
    ctx.check_eq(client.image("get_screenshot", x=x, y=y, zoom="in_4x")[0]["zoom"], "normal", "the limit of the player for the zoom")
    b.console("setting gui.zoom_min 0")
    ctx.check("must be from 64 to 1600" in (client.tool_error("get_screenshot", x=x, y=y, width=1601) or ""), "not larger")
    b.console("setting gui.mcp_server_build 1")

    # Without the NewGRF.
    save = (ctx.out / "designs").absolute()
    b.console(f"save {save}")
    empty = grf.make_content(ctx.out / "content_without")
    (empty / "newgrf" / grf.FILE).unlink()
    b, client = start(ctx, "without", empty, {}, ["-g", f"{save}.sav"])
    design = client.tool("get_tile", x=x + 2, y=y)["design"]
    ctx.check_eq({k: design.get(k) for k in ("newgrf", "grf_id", "missing")}, {"newgrf": True, "grf_id": grf.GRF_ID, "missing": True}, "the NewGRF of a stop is missing")
    ctx.check_eq(look(x, y)[3], DEFAULT, "others still have the default graphics")
    error = client.tool_error("build_road_stop", **stop(12, copy_design_from=source)) or ""
    ctx.check("is missing" in error and client.tool("get_tile", x=x + 12, y=y)["type"] in ("clear", "trees"), f"it cannot be copied: {error}")
