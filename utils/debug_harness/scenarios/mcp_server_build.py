"""
MCP server: the tools which build. Everything is refused until the player allows it, except the estimates, which must not
change anything. Then the loan, roads, rails, signals, depots, stations, docks, airports and land are changed through the
MCP server, and the costs and the results are compared with the estimates and with the state of the game.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import vehicle_list as vl  # noqa: E402
from custom_colour import widget  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from ottd import free_port  # noqa: E402
from transport import GameMap, spiral  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 7, "map_y": 7, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 1, "max_no_competitors": 0, "industry_density": 1, "quantity_sea_lakes": 1},
}
BUILD_TOOLS = {"add_orders", "arrange_train", "build_airport", "build_bridge", "build_canal", "build_depot",
               "build_dock", "build_lock", "build_rail", "build_rail_station", "build_road", "build_road_path", "build_road_stop",
               "build_signals", "build_tunnel", "build_waypoint", "buy_land", "buy_trains_from_template",
               "buy_used_vehicle", "buy_vehicles", "change_loan", "clear_tiles", "clone_vehicle",
               "control_timetable", "convert_rail", "convert_road", "create_dispatch_schedule", "create_group",
               "create_train_template", "delete_dispatch_schedule", "delete_group", "delete_orders",
               "delete_train_template", "draw_plan", "edit_dispatch_schedule", "edit_group", "edit_order", "edit_order_list",
               "edit_timetable", "edit_train_template", "execute_batch", "move_to_group", "pay_town", "refit_vehicles",
               "remove_plan", "remove_rail", "remove_road", "remove_signals", "remove_station_part", "rename", "replace_destination",
               "sell_vehicles", "send_to_depot", "set_autoreplace", "shape_land", "share_or_copy_orders", "skip_to_order",
               "start_stop_vehicles", "use_train_template"}


def find_site(b, w: int, h: int, avoid=()) -> tuple[int, int]:
    """The northern corner of a flat, free area away from the areas in 'avoid', closest to the middle of the map."""
    gmap = GameMap.fetch(b)
    for x, y in spiral(gmap.sx // 2, gmap.sy // 2, 0, gmap.sx // 2):
        if any(x < ax + aw + 1 and ax < x + w + 1 and y < ay + ah + 1 and ay < y + h + 1 for ax, ay, aw, ah in avoid):
            continue
        if all(gmap.is_free(x + i, y + j, flat=True) for i in range(w) for j in range(h)):
            return x, y
    raise AssertionError(f"no free site of {w} x {h}")


def start(ctx, config, **gui):
    port = free_port()
    config = {**config, "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false", **gui}}
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=config)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    return b, McpClient(port)


def bus_line(client: McpClient, x: int, y: int) -> tuple[list[int], dict]:
    """A road of 14 tiles with two stops and a depot, on a site of 14 x 2; returns the stations and the depot."""
    client.tool("build_road", x=x, y=y + 1, to_x=x + 13, to_y=y + 1)
    stops = [client.tool("build_road_stop", x=x + i, y=y, type="bus", direction="south-east", separate_station=True)["station_id"] for i in (1, 12)]
    client.tool("build_depot", x=x + 6, y=y, type="road", direction="south-east")
    return stops, {"depot_x": x + 6, "depot_y": y}


def open_group_list(b, vehicles: str) -> tuple[str, int]:
    """Open the list of vehicles with the groups through the toolbar ("TRAINS", "ROADVEHS"); returns the class and number of the window."""
    b.click_widget("MainToolbar", 0, widget("toolbar_widget.h", "enum ToolbarNormalWidgets", f"WID_TN_{vehicles}"))
    b.wait_frames(3)
    vl.click_dropdown_item(b, min(vl.dropdown_items(b)))
    window = vl.windows(b)[-1]
    return window["class"], window["number"]


def money(client: McpClient) -> int:
    return client.tool("get_company")["money"]


def build(ctx, client: McpClient, tool: str, /, **arguments) -> dict:
    """Estimate, check that this changed nothing, build, and compare the cost."""
    before = money(client)
    estimate = client.tool("estimate_cost", tool=tool, arguments=arguments)
    ctx.check(estimate["possible"] and money(client) == before, f"{tool}: estimate {estimate}")
    result = client.tool(tool, **arguments)
    ctx.check(result["done"] and before - money(client) == result["cost"], f"{tool}: {result}")
    if "note" not in estimate:
        ctx.check_eq(result["cost"], estimate["cost"], f"{tool}: costs as estimated")
    return result


def run(ctx):
    b, client = start(ctx, CONFIG)
    tools = {t["name"]: t for t in client.rpc("tools/list")["tools"]}
    ctx.check_eq({n for n, t in tools.items() if not t["annotations"]["readOnlyHint"]}, BUILD_TOOLS | {"join_last_game"}, "the tools which are not read only")
    ctx.check_eq(set(tools["estimate_cost"]["inputSchema"]["properties"]["tool"]["enum"]), BUILD_TOOLS, "all which change the game can be estimated")

    # Not allowed yet.
    company = client.tool("get_company")
    error = client.tool_error("change_loan", action="increase", amount=1)
    ctx.check("does not allow" in (error or ""), f"building is refused by default ({error})")
    estimate = client.tool("estimate_cost", tool="change_loan", arguments={"action": "decrease", "maximum": True})
    ctx.check(estimate["possible"], "an estimate is allowed")
    ctx.check_eq(client.tool("get_company")["loan"], company["loan"], "and changes nothing")
    b.console("setting gui.mcp_server_build 1")

    # Loan.
    error = client.tool_error("change_loan", action="decrease", amount=1)
    ctx.check("multiple of" in (error or ""), f"wrong amount: {error}")
    step = int(error.rsplit(" ", 1)[1])
    result = client.tool("change_loan", action="decrease", amount=step)
    ctx.check_eq((result["loan"], result["money"]), (company["loan"] - step, company["money"] - step), "a part of the loan is paid back")
    result = client.tool("change_loan", action="increase", maximum=True)
    ctx.check_eq((result["loan"], result["money"]), (company["max_loan"], company["money"] - company["loan"] + company["max_loan"]), "the largest loan")
    ctx.check("at most" in (client.tool_error("change_loan", action="increase", amount=step) or ""), "not more than that")
    ctx.check(client.tool_error("change_loan", action="increase") and client.tool_error("change_loan", action="increase", amount=step, maximum=True), "either an amount or the maximum")
    result = client.tool("change_loan", action="decrease", maximum=True)
    ctx.check(result["loan"] < company["max_loan"] and result["money"] < step, f"pays back what is possible ({result})")
    x, y = find_site(b, 2, 1)
    estimate = client.tool("estimate_cost", tool="build_rail_station", arguments={"x": x, "y": y, "axis": "x", "platforms": 1, "length": 2})
    b.docmd("MoneyCheat", 0, -b.obj("company", 0, "money")["money"])
    poor = client.tool("estimate_cost", tool="build_rail_station", arguments={"x": x, "y": y, "axis": "x", "platforms": 1, "length": 2})
    ctx.check(estimate["possible"] and poor["possible"] and not poor["affordable"], f"possible but too expensive ({poor})")
    error = client.tool_error("build_rail_station", x=x, y=y, axis="x", platforms=1, length=2)
    ctx.check("cash" in (error or "").lower(), f"no money: {error}")
    ctx.check(client.tool("get_tile", x=x, y=y)["type"] in ("clear", "trees"), "nothing was built")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)

    # Roads: a bend, with a depot and stops next to it.
    used = []
    x, y = find_site(b, 9, 7)
    used.append((x, y, 9, 7))
    result = build(ctx, client, "build_road", x=x, y=y + 1, to_x=x + 6, to_y=y + 1)
    ctx.check(result["road_type"], "the road type is told")
    build(ctx, client, "build_road", x=x + 6, y=y + 5, to_x=x + 6, to_y=y + 1)
    tile = lambda dx, dy: client.tool("get_tile", x=x + dx, y=y + dy)  # noqa: E731
    ctx.check_eq(tile(0, 1)["road_to"], ["south-west"], "the road begins in the centre of the tile")
    ctx.check_eq(tile(3, 1)["road_to"], ["south-west", "north-east"], "a straight road")
    ctx.check_eq(tile(6, 1)["road_to"], ["south-east", "north-east"], "the bend")
    ctx.check_eq(tile(6, 5)["road_to"], ["north-west"], "the other end")
    ctx.check("already" in (client.tool_error("build_road", x=x, y=y + 1, to_x=x + 6, to_y=y + 1) or "").lower(), "it is already there")
    ctx.check(client.tool_error("build_road", x=x, y=y, to_x=x + 2, to_y=y + 2), "only straight")
    ctx.check("can build" in (client.tool_error("build_road", x=x, y=y, to_x=x + 2, to_y=y, road_type="Glass") or ""), "an unknown road type lists the known ones")

    result = build(ctx, client, "build_depot", x=x + 2, y=y, type="road", direction="south-east")
    ctx.check(result["connected_to_road"] and "north-west" in tile(2, 1)["road_to"], "the depot is connected with the road")
    result = build(ctx, client, "build_road_stop", x=x + 4, y=y, type="bus", direction="south-east")
    ctx.check(result["connected_to_road"], "the stop too")
    stop = result["station_id"]
    ctx.check_eq(tile(4, 0)["station_part"], "bus stop", "bus stop")
    result = build(ctx, client, "build_road_stop", x=x + 6, y=y + 3, type="truck", direction="north-west", drive_through=True, join_station_id=stop)
    ctx.check_eq((result["station_id"], tile(6, 3)["station_part"]), (stop, "truck stop"), "a drive-through stop on the road joins the same station")
    result = build(ctx, client, "build_road_stop", x=x + 5, y=y, type="bus", direction="south-east", separate_station=True)
    ctx.check(result["station_id"] != stop, "a separate station next to it")
    lonely = build(ctx, client, "build_depot", x=x, y=y + 4, type="road", direction="south-west")
    ctx.check(not lonely["connected_to_road"], "a depot without a road says so")

    # Rails: station, line, curve, diagonal, depot and signals.
    x, y = find_site(b, 14, 8, used)
    used.append((x, y, 14, 8))
    result = build(ctx, client, "build_rail_station", x=x, y=y, axis="x", platforms=2, length=3)
    station = client.tool("get_station", id=result["station_id"])
    ctx.check(all(tile(i, j)["station_id"] == station["id"] for i in range(3) for j in range(2)), "2 platforms of 3 tiles")
    result = build(ctx, client, "build_rail", x=x + 3, y=y, to_x=x + 10, to_y=y)
    ctx.check(result["rail_type"] and tile(7, 0)["tracks"] == ["x"], "a straight railway")
    build(ctx, client, "build_rail", x=x + 11, y=y, track="right")
    ctx.check_eq(tile(11, 0)["tracks"], ["right"], "a curve")
    build(ctx, client, "build_rail", x=x + 11, y=y + 1, to_x=x + 11, to_y=y + 6)
    ctx.check_eq(tile(11, 4)["tracks"], ["y"], "goes on in the other direction")
    build(ctx, client, "build_rail", x=x + 3, y=y + 5, to_x=x + 5, to_y=y + 3, track="lower")
    ctx.check_eq((tile(3, 5)["tracks"], tile(5, 3)["tracks"]), (["lower"], ["lower"]), "a diagonal railway")
    ctx.check("one y down" in (client.tool_error("build_rail", x=x + 3, y=y + 3, to_x=x + 5, to_y=y + 5, track="lower") or ""), "the error tells how a diagonal line goes")
    result = build(ctx, client, "build_depot", x=x + 8, y=y + 1, type="train", direction="north-west")
    ctx.check("note" in result and "depot_id" in tile(8, 1), "a train depot")
    ctx.check(client.tool_error("build_rail", x=x + 3, y=y, to_x=x + 3, to_y=y + 7, track="x"), "a track in the wrong direction")

    build(ctx, client, "build_signals", x=x + 3, y=y, to_x=x + 10, to_y=y, spacing=3)
    signals = [i for i in range(3, 11) if tile(i, 0).get("signals")]
    ctx.check_eq(signals, [3, 6, 9], "signals with this spacing")
    ctx.check_eq((tile(3, 0)["signal_details"][0]["type"], list(tile(3, 0)["signal_details"][0]["for_trains_leaving_to"])), ("path", ["south-west"]), "for trains in the direction of the call")
    build(ctx, client, "build_signals", x=x + 11, y=y + 5, to_x=x + 11, to_y=y + 4, type="one-way path", spacing=20)
    one = [j for j in range(1, 7) if tile(11, j).get("signals")]
    ctx.check_eq((one, tile(11, 5)["signal_details"][0]["type"], list(tile(11, 5)["signal_details"][0]["for_trains_leaving_to"])), ([5], "one-way path", ["north-west"]), "a single signal")

    # Land.
    x, y = find_site(b, 4, 4, used)
    used.append((x, y, 4, 4))
    result = build(ctx, client, "buy_land", x=x, y=y, to_x=x + 1, to_y=y + 1)
    ctx.check_eq((result["bought_tiles_in_area"], tile(1, 1)["type"], tile(1, 1)["owner"]), (4, "object", 0), "4 tiles were bought")
    ctx.check_eq(build(ctx, client, "buy_land", x=x + 3, y=y + 3)["bought_tiles_in_area"], 1, "a single tile")
    result = build(ctx, client, "clear_tiles", x=x, y=y, to_x=x + 3, to_y=y + 3)
    ctx.check_eq((result["clear_tiles_in_area"], result["tiles_in_area"], tile(1, 1)["type"]), (16, 16, "clear"), "everything is cleared")
    height = tile(1, 1)["height"]
    result = build(ctx, client, "shape_land", x=x + 1, y=y + 1, to_x=x + 2, to_y=y + 2, action="raise")
    ctx.check_eq((result["height_at_start"], tile(1, 1)["height"], "raised_corners" in tile(1, 1)), (height + 1, height + 1, False), "one flat tile is higher")
    result = build(ctx, client, "shape_land", x=x, y=y, to_x=x + 3, to_y=y + 3, action="level")
    ctx.check(tile(1, 1)["height"] == height and "raised_corners" not in tile(0, 0), "level again")
    ctx.check(client.tool_error("shape_land", x=x, y=y, action="level"), "levelling needs an area")

    # Airport, ship depot and dock.
    error = client.tool_error("build_airport", x=x, y=y, airport_type="?")
    ctx.check("Commuter (5 x 4 tiles)" in (error or ""), f"the airports: {error}")
    x, y = find_site(b, 5, 4, used)
    result = build(ctx, client, "build_airport", x=x, y=y, airport_type="commuter")
    hangar = result["hangars"][0]
    ctx.check_eq(client.tool("get_tile", **hangar)["station_id"], result["station_id"], f"the hangar is a part of the airport ({hangar})")

    gmap = GameMap.fetch(b)
    sea = [(x, y) for y in range(4, gmap.sy - 4) for x in range(4, gmap.sx - 4) if gmap.is_sea(x, y)]
    depot = next(((x, y) for x, y in sea if gmap.is_sea(x + 1, y)), None)
    if ctx.check(depot is not None, "there is water"):
        build(ctx, client, "build_depot", x=depot[0], y=depot[1], type="ship", direction="north-east")
        ctx.check_eq(client.tool("get_tile", x=depot[0], y=depot[1])["water"], "ship depot", "a ship depot")
    coast = sorted({(x + dx, y + dy) for x, y in sea for dx, dy in ((0, 1), (1, 0), (0, -1), (-1, 0))})
    possible = next(({"x": x, "y": y} for x, y in coast if gmap.slope[gmap.tile(x, y)] in (3, 6, 9, 12)
                     and client.tool("estimate_cost", tool="build_dock", arguments={"x": x, "y": y})["possible"]), None)
    if ctx.check(possible is not None, "there is a place for a dock"):
        result = build(ctx, client, "build_dock", **possible)
        ctx.check_eq(client.tool("get_tile", **possible)["station_id"], result["station_id"], "a dock")

    # What is not possible says why.
    town = client.tool("list_towns", limit=1)["towns"][0]
    impossible = client.tool("estimate_cost", tool="build_rail_station", arguments={"x": town["x"], "y": town["y"], "axis": "x", "platforms": 1, "length": 1})
    ctx.check(not impossible["possible"] and impossible["reason"], f"a station in the centre of a town: {impossible}")
    ctx.check("Unknown argument" in (client.tool_error("estimate_cost", tool="buy_land", arguments={"z": 1}) or ""), "the arguments of an estimate are checked")
    ctx.check("must be an object" in (client.tool_error("estimate_cost", tool="buy_land", arguments=3) or ""), "they have to be an object")
    ctx.check("outside" in (client.tool_error("buy_land", x=5000, y=5) or ""), "a tile outside of the map")

    b.console("pause")
    b.wait_frames(2)
    ctx.check("paused" in (client.tool_error("buy_land", x=used[0][0], y=used[0][1] + 6) or ""), "not while paused, with the default settings")
    ctx.check(client.tool("estimate_cost", tool="buy_land", arguments={"x": used[0][0], "y": used[0][1] + 6})["possible"], "but an estimate is")
    problems = [line for line in b.console("check_caches") if "mismatch" in line.lower()]
    ctx.check(not problems, "the caches match the map")
