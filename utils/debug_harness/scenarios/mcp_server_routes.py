"""
MCP server: roads and routes. The way between two stops is found before and after the missing road is built, a road with
corners is built all or nothing, also while a vehicle is in the way, and routes, payments and stockpiles are told as they are.
"""

import struct
import sys
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, build, find_site, money, start  # noqa: E402

W, H = 24, 8


def run(ctx):
    config = {**CONFIG, "difficulty": {**CONFIG["difficulty"], "vehicle_breakdowns": 0, "number_towns": 2, "industry_density": 4}}
    b, client = start(ctx, config, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    x, y = find_site(b, W, H)
    client.tool("clear_tiles", x=x, y=y, to_x=x + W - 1, to_y=y + H - 1)
    refused = lambda what, tool, **arguments: ctx.check(what in (client.tool_error(tool, **arguments) or ""), f"{tool} refused: {what} ({client.tool_error(tool, **arguments)})")  # noqa: E731
    tile = lambda dx, dy: client.tool("get_tile", x=x + dx, y=y + dy)  # noqa: E731

    # Two roads with a stop each, a gap between them, and rails which cross the gap.
    client.tool("build_road", x=x, y=y + 1, to_x=x + 8, to_y=y + 1)
    client.tool("build_road", x=x + 14, y=y + 1, to_x=x + 22, to_y=y + 1)
    client.tool("build_rail", x=x + 11, y=y, to_x=x + 11, to_y=y + 3)
    a, c = [client.tool("build_road_stop", x=x + i, y=y, type="bus", direction="south-east", separate_station=True)["station_id"] for i in (1, 21)]
    client.tool("build_depot", x=x + 6, y=y, type="road", direction="south-east")
    depot = {"depot_x": x + 6, "depot_y": y}
    ends = {"from_station_id": a, "to_station_id": c}
    before = client.tool("find_road_path", **ends)
    ctx.check_eq((before["connected"], before["paid_distance"], before["length"]), (False, 20, 22), f"not connected yet ({before})")
    pieces = before["missing"]["pieces"]
    ctx.check_eq([(p["what"], p["points"]) for p in pieces], [("road", f"{x + 8},{y + 1} {x + 14},{y + 1}")], "exactly the gap is missing")
    result = build(ctx, client, "build_road_path", points=pieces[0]["points"])
    ctx.check_eq((result["cost"], before["missing"]["cost"]), (pieces[0]["cost"], pieces[0]["cost"]), "for the price which was told")
    after = client.tool("find_road_path", **ends)
    ctx.check_eq((after["connected"], after["length"], after["way_back"]), (True, 22, {"connected": True, "length": 22}), "connected in both directions")
    ctx.check_eq(after["corners"], f"{x + 1},{y} {x + 1},{y + 1} {x + 21},{y + 1} {x + 21},{y}", "only the corners")
    ctx.check_eq(after["level_crossings"], [f"x={x + 11}, y={y + 1}"], "the level crossing")
    ctx.check_eq(after["road_owners"], [{"owner": client.tool("get_company")["id"], "tiles": 23}], "the owner of all of it")
    ctx.check_eq(client.tool("find_road_path", from_x=x + 6, from_y=y, to_station_id=c)["connected"], True, "from the depot")
    refused("Give either", "find_road_path", from_x=x, to_station_id=c)
    refused("no station", "find_road_path", from_station_id=60000, to_station_id=c)
    refused("same", "find_road_path", from_station_id=c, to_station_id=c)

    # A one-way road: there but not back.
    b.docmd_hex("BuildRoad", (y + 1) * b.info()["map"]["x"] + x + 16, struct.pack("<BBBHB", 0b1010, 0, 1, 0xFFFF, 0))
    ways = [client.tool("find_road_path", from_station_id=f, to_station_id=t) for f, t in ((a, c), (c, a))]
    ctx.check_eq(sorted(w["connected"] for w in ways), [False, True], "a one-way road can be used in one direction")
    ctx.check_eq(next(w for w in ways if w["connected"])["way_back"]["connected"], False, "and the way back is missing")
    ctx.check_eq(next(w for w in ways if w["connected"])["one_way_roads"], [f"x={x + 16}, y={y + 1}"], "which is told")
    client.tool("remove_road", x=x + 15, y=y + 1, to_x=x + 17, to_y=y + 1)
    build(ctx, client, "build_road_path", points=f"{x + 14},{y + 1} {x + 18},{y + 1}")

    # Corners, and all or nothing.
    result = build(ctx, client, "build_road_path", points=f"{x + 3},{y + 1} {x + 3},{y + 5} {x + 9},{y + 5} {x + 9},{y + 1}")
    ctx.check_eq(result["tiles_with_new_road"], 15, "a road with two corners and junctions at both ends")
    ctx.check_eq([sorted(tile(i, 5)["road_to"]) for i in (3, 9)], [["north-west", "south-west"], ["north-east", "north-west"]], "the corners")
    refused("already", "build_road_path", points=f"{x + 3},{y + 5} {x + 9},{y + 5}")
    refused("same x", "build_road_path", points=f"{x + 3},{y + 5} {x + 9},{y + 6}")
    client.tool("build_depot", x=x + 16, y=y + 4, type="train", direction="north-west")
    before = money(client)
    refused("", "build_road_path", points=f"{x + 12},{y + 3} {x + 12},{y + 4} {x + 20},{y + 4}")
    ctx.check_eq((tile(12, 3)["type"] in ("clear", "trees"), tile(13, 4)["type"] in ("clear", "trees"), money(client)), (True, True, before), "nothing of it was built")

    # A bus stands where a junction is built: it waits until the bus drives on.
    model = min(client.tool("list_engines", type="road", cargo="Passengers")["engines"], key=lambda e: e["price"])
    bus = client.tool("buy_vehicles", engine_id=model["id"], **depot)["vehicle_ids"][0]
    client.tool("add_orders", vehicle_id=bus, orders=[{"station_id": a}, {"station_id": c}])
    client.tool("start_stop_vehicles", vehicle_ids=[bus], action="start")
    for _ in range(400):
        b.step(3)
        v = client.tool("get_vehicle", id=bus, fields=["x", "y"])
        if v["y"] == y + 1 and x + 14 < v["x"] < x + 20:
            break
    client.tool("start_stop_vehicles", vehicle_ids=[bus], action="stop")
    b.step(30)
    v = client.tool("get_vehicle", id=bus, fields=["x", "y", "status"])
    ctx.check(set(v) == {"id", "x", "y", "status"} and v["status"] == "stopped", f"the bus stands on the road ({v})")
    junction = f"{v['x']},{y + 1} {v['x']},{y + 3}"
    estimate = client.tool("estimate_cost", tool="build_road_path", arguments={"points": junction})
    ctx.check(not estimate["possible"] and "waits" in estimate.get("note", ""), f"in the way ({estimate})")
    answer: dict = {}
    thread = threading.Thread(target=lambda: answer.update(client.tool("build_road_path", points=junction)))
    thread.start()
    b.step(5)
    thread.join(1)
    ctx.check(thread.is_alive(), "the tool waits")
    other = McpClient(client.port)
    other.tool("start_stop_vehicles", vehicle_ids=[bus], action="start")
    for _ in range(100):
        b.step(5)
        if not thread.is_alive():
            break
    thread.join(20)
    ctx.check(answer.get("done"), f"built when the bus has gone ({answer})")

    # What is paid: the tiles of the stops, not the signs of the stations.
    paid = client.tool("calculate_cargo_payment", type="road", speed=50, cargo="Passengers", **ends)
    ctx.check_eq((paid["distance_paid_for"], "distance_range" in paid), (20, False), "one stop at each end")
    client.tool("build_road_stop", x=x + 2, y=y, type="bus", direction="south-east", join_station_id=a)
    paid = client.tool("calculate_cargo_payment", type="road", speed=50, cargo="Passengers", **ends)
    ctx.check_eq(paid["distance_range"], {"shortest": 19, "longest": 20}, "two stops at one of them")
    for_bus = client.tool("calculate_cargo_payment", vehicle_id=bus)
    ctx.check({(d["from"]["id"], d["to"]["id"]) for d in for_bus["deliveries"]} <= {(a, c), (c, a)} and for_bus["deliveries"][0]["amount"] == model["capacity"], f"a full bus ({for_bus})")
    refused("Give 'distance'", "calculate_cargo_payment", type="road", speed=50)

    # A route: the parts of the estimate belong together.
    truck = client.tool("list_engines", type="road", cargo="Coal")["engines"][0]
    route = client.tool("evaluate_route", from_x=x + 1, from_y=y + 5, to_x=x + 20, to_y=y + 6, engine_id=truck["id"], cargo_per_month=200)
    costs = route["costs"]
    ctx.check_eq(costs["total"], costs["road"] + costs["stops"] + costs["depot"] + costs["vehicles"], f"the total cost ({route})")
    ctx.check(costs["road"] > 0 and costs["stops"] > 0 and costs["depot"] == 0 and costs["existing_depot"]["x"] == x + 6, "road and stops are missing, a depot is there")
    ctx.check_eq(route["profit_per_year"], route["income_per_year"] - route["running_costs_per_year"], "the profit")
    way = client.tool("find_road_path", from_x=x + 1, from_y=y + 5, to_x=x + 20, to_y=y + 6, engine_id=truck["id"])
    ctx.check_eq((route["length"], costs["road"]), (way["length"], way["missing"]["cost"]), "the way is that of find_road_path")
    route = client.tool("evaluate_route", engine_id=model["id"], cargo_per_month=100, return_cargo="Passengers", return_cargo_per_month=100, **ends)
    ctx.check(route["connected"] and route["costs"]["road"] == route["costs"]["stops"] == 0 and "return_cargo" in route, "a route on existing roads")
    refused("cannot carry Coal", "evaluate_route", engine_id=model["id"], cargo="Coal", **ends)

    # New routes, with what has to be built.
    routes = client.tool("find_routes", include_infrastructure_cost=True, min_length=10, limit=20)["routes"]
    ctx.check(routes and all(r["infrastructure"]["cost"] > 0 for r in routes), f"{len(routes)} routes with the cost of infrastructure")
    for r in routes:
        invested = r["infrastructure"]["cost"] + r["price_of_vehicles"]
        ctx.check(abs(r["return_on_investment_percent"] - r["profit_per_year"] * 100 / invested) <= 1.1, f"the return counts it ({r['vehicle']['type']}, {r['infrastructure']})", soft=True)
    ctx.check(all("infrastructure" not in r for r in client.tool("find_routes", min_length=10)["routes"]), "not by default")

    # Tiles as rows.
    area = {"x": x, "y": y, "width": W, "height": H, "type": "road"}
    total = client.tool("find_tiles", **area)["total"]
    rows = client.tool("find_tiles", as_segments=True, **area)
    ctx.check(rows["tiles"] == total and rows["total"] == len(rows["segments"]) < 10, f"{total} tiles in {rows['segments']}")
    ctx.check(f"y={y + 1}, x {x}..{x + 22}" in rows["segments"], "the long road is one row")

    # Several things at once, and stockpiles.
    industries = client.tool("list_industries")["industries"]
    taker = next(i for i in industries if i["accepts"])
    many = client.tool("get_many", vehicle_ids=[bus, 60000], station_ids=[a, c], industry_ids=[taker["id"]])
    ctx.check_eq(([v.get("id") for v in many["vehicles"]], "error" in many["vehicles"][1], [s["id"] for s in many["stations"]]), ([bus, 60000], True, [a, c]), "all of them, and an error for the one which is not there")
    ctx.check("orders" not in many["vehicles"][0] and "orders" in client.tool("get_many", vehicle_ids=[bus], full=True)["vehicles"][0], "brief unless full")
    for cargo, entry in client.tool("get_industry", id=taker["id"])["accepts"].items():
        ctx.check({"stockpile_change_per_month", "full_at", "months_until_full", "accepting_tiles"} <= set(entry) and entry["accepting_tiles"], f"{cargo}: {entry}")

    # Everything a tool can tell can be asked for by name.
    tools = {t["name"]: t["inputSchema"]["properties"] for t in client.rpc("tools/list")["tools"]}
    for name, arguments, key in (("get_vehicle", {"id": bus}, None), ("get_station", {"id": a}, None), ("get_industry", {"id": taker["id"]}, None), ("get_company", {}, None),
                                 ("list_vehicles", {"near_x": x, "near_y": y}, "vehicles"), ("list_stations", {"near_x": x, "near_y": y}, "stations")):
        known = set(tools[name]["fields"]["items"]["enum"])
        result = client.tool(name, **arguments)
        result = result[key][0] if key else result
        ctx.check(set(result) - {"id"} <= known, f"{name}: all fields have names {set(result) - known}")
        brief = client.tool(name, brief=True, **arguments)
        brief = brief[key][0] if key else brief
        ctx.check(set(brief) < set(result), f"{name}: brief is shorter")
    refused("must be one of", "get_vehicle", id=bus, fields=["colour"])

    b.console(f"scrollto instant {(y + 3) * b.info()['map']['x'] + x + 10}")
    b.step(20)
    ctx.screenshot(b, "roads")
