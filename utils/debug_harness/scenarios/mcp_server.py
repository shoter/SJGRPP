"""
MCP server: AI assistants on this computer can read the game when the setting is on.

Checks that nothing listens by default, that the setting starts and stops the server and that the port can be changed
while playing, that a port in use gives an error window, that requests of web pages are refused, that clients with and
without the handshake work, and compares the results of the tools with the state of the game: companies, vehicles,
orders, towns, industries, stations, graphs and tiles. Ends with a screenshot of the settings.
"""

import socket
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from graph_growth import GRMN_INCOME_GRAPH, GRMN_OPERATING_PROFIT_GRAPH, amounts  # noqa: E402
from mcp_client import STATELESS_VERSION, VERSION, McpClient, port_open  # noqa: E402
from ottd import free_port  # noqa: E402
from transport import Builder  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 7, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 3, "max_no_competitors": 0, "vehicle_breakdowns": 0, "industry_density": 4},
    "economy": {"inflation": "true"},
    "locale": {"currency": "GBP", "units_velocity": "metric"},
}

TILE_TYPES = ["clear", "railway", "road", "house", "trees", "station", "water", "void", "industry", "tunnel_bridge", "object"]
WID_GO_TAB_ADVANCED = 4  # GameOptionsWidgets


def setting(b, name: str, value) -> None:
    b.console(f"setting {name} {value}")
    b.step(1)
    b.wait_frames(3)


def check_server(ctx, b, port: int) -> McpClient:
    """The setting, the port and who may connect."""
    ctx.check(not port_open(port), "nothing listens while the setting is off, which is the default")

    setting(b, "gui.mcp_server_port", port)
    ctx.check(not port_open(port), "the port alone does not start the server")
    setting(b, "gui.mcp_server", 1)
    ctx.check(port_open(port), "the setting starts the server")
    client = McpClient(port)
    ctx.check_eq(client.initialize()["protocolVersion"], VERSION, "a client with a handshake can connect")

    second = free_port()
    setting(b, "gui.mcp_server_port", second)
    ctx.check(port_open(second) and not port_open(port), "changing the port moves the server")
    setting(b, "gui.mcp_server", 0)
    ctx.check(not port_open(second), "turning the setting off stops the server")

    with socket.socket() as other:
        if sys.platform != "win32":
            # The server used this port a moment ago; without this Linux does not give it to another socket yet.
            other.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        other.bind(("127.0.0.1", port))
        other.listen()
        setting(b, "gui.mcp_server_port", port)
        setting(b, "gui.mcp_server", 1)
        ctx.check_eq(len(b.find_windows("ErrorMessage")), 1, "a port of another program gives an error window")
        ctx.screenshot(b, "port_in_use")
        b.close_window("ErrorMessage", 0)
        b.wait_frames(10)
        ctx.check_eq(len(b.find_windows("ErrorMessage")), 0, "and only one")
    setting(b, "gui.mcp_server", 0)
    setting(b, "gui.mcp_server", 1)
    ctx.check(port_open(port), "turning it on again works when the port is free")

    ping = {"jsonrpc": "2.0", "id": 1, "method": "ping"}
    client = McpClient(port)
    ctx.check_eq(client.request(ping)[0], 200, "a program on this computer may ask")
    ctx.check_eq(client.request(ping, {"Origin": "https://example.com"})[0], 403, "a web page may not")
    ctx.check_eq(client.request(ping, {"Host": "example.com"})[0], 403, "another host name may not")
    ctx.check_eq(client.request(None, method="GET")[0], 405, "GET is not supported")

    # Many clients at once, one of which sends nothing.
    with socket.create_connection(("127.0.0.1", port)):
        clients = [McpClient(port) for _ in range(10)]
        dates = {c.tool("get_game_info")["date"] for c in clients}
        ctx.check_eq(dates, {b.info()["date"]}, "ten clients get answers next to a silent one")
        for c in clients:
            c.close()
    return client


def check_protocol(ctx, client: McpClient) -> None:
    client.initialize()
    tools = client.rpc("tools/list")["tools"]
    names = {t["name"] for t in tools}
    ctx.note(f"tools: {', '.join(sorted(names))}")
    acting = {t["name"] for t in tools if not t["annotations"]["readOnlyHint"]}
    ctx.check(acting and all(n.split("_")[0] in ("build", "buy", "change", "clear", "shape") for n in acting), f"only the tools which build or buy are not read only ({sorted(acting)})")
    discovered = client.stateless("server/discover")
    ctx.check(STATELESS_VERSION in discovered["supportedVersions"], "a client without a handshake can connect")
    ctx.check(client.stateless("tools/list")["tools"] == tools, "both get the same tools")
    result = client.stateless("tools/call", {"name": "get_game_info", "arguments": {}})
    ctx.check(result["resultType"] == "complete" and not result.get("isError"), "both can use the tools")

    ctx.check("missing" in client.tool_error("get_tile", x=1), "a missing argument is explained")
    ctx.check("Unknown argument" in client.tool_error("get_tile", x=1, y=1, z=1), "an unknown argument is explained")
    ctx.check("must be from" in client.tool_error("list_towns", limit=100000), "a value out of range is explained")
    ctx.check("cargoes are" in client.tool_error("list_vehicles", cargo="Bananas"), "an unknown cargo is explained")
    ctx.check("outside of the map" in client.tool_error("get_tile", x=5000, y=0), "a tile outside of the map is explained")
    ctx.check("at most" in client.tool_error("get_tiles", x=0, y=0, width=100, height=100), "a too large area is explained")
    for name in ("get_vehicle", "get_town", "get_industry", "get_station"):
        ctx.check("There is no" in client.tool_error(name, id=60000), f"{name} explains an id which does not exist")


def check_economy(ctx, b, client: McpClient) -> None:
    info = client.tool("get_game_info")
    ctx.check_eq(info["date"], b.info()["date"], "date of the game")
    company = client.tool("get_company", company=0)
    listed = client.all_pages("list_companies", "companies") if "total" in client.tool("list_companies") else client.tool("list_companies")["companies"]
    ctx.check_eq([c["id"] for c in listed], b.objs("company"), "all companies are listed")
    ctx.check(b.obj("company", 0, "money")["money"] in company.values(), f"money of the company ({company.get('money')})")
    ctx.check(len(client.tool("list_cargoes")["cargoes"]) >= 11, "the cargoes of the climate are listed")
    engines = client.all_pages("list_engines", "engines")
    ctx.check_eq({e["id"] for e in b.engines()} - {e["id"] for e in engines}, set(), "every engine the company can build is listed")
    client.tool("list_subsidies")
    client.tool("list_sectors")


def check_vehicles(ctx, b, client: McpClient, rail, road) -> None:
    vehicles = client.all_pages("list_vehicles", "vehicles", limit=3)
    ctx.check_eq(sorted(v["id"] for v in vehicles), sorted(rail.vehicles + road.vehicles), "all vehicles are listed, over several pages")
    ctx.check_eq([v["id"] for v in client.tool("list_vehicles", type="train")["vehicles"]], rail.vehicles, "the trains are listed")
    ctx.check_eq(client.tool("list_vehicles", station_id=road.stations[0])["total"], len(road.vehicles), "vehicles by station")
    ctx.check_eq(client.tool("list_vehicles", company=5)["total"] if client.tool_error("list_vehicles", company=5) is None else 0, 0, "no vehicles of a company which does not exist")

    for vid in rail.vehicles + road.vehicles:
        v = client.tool("get_vehicle", id=vid)
        raw = b.obj("vehicle", vid, "tile", "profit_this_year", "profit_last_year", "age", "cur_real_order_index")
        mx = b.info()["map"]["x"]
        ctx.check_eq((v["x"], v["y"]), (raw["tile"] % mx, raw["tile"] // mx), f"position of vehicle {vid}")
        ctx.check_eq((v["profit_this_year"], v["profit_last_year"]), (raw["profit_this_year"] >> 8, raw["profit_last_year"] >> 8), f"profit of vehicle {vid}")
        ctx.check_eq((v["age_days"], v["current_order_index"]), (raw["age"], raw["cur_real_order_index"]), f"age and current order of vehicle {vid}")
        stations = (rail if vid in rail.vehicles else road).stations
        ctx.check_eq([o["destination-id"] for o in v["orders"]], stations, f"orders of vehicle {vid}")
    train = client.tool("get_vehicle", id=rail.vehicles[0])
    chain, unit = [], rail.vehicles[0]
    while unit is not None:
        chain.append(unit)
        following = b.obj("vehicle", unit, "next")["next"]
        unit = following["id"] if following else None
    ctx.check_eq([u["id"] for u in train["units"]], chain, "units of the train")
    ctx.check_eq(len([u for u in train["units"] if "rear_part_of_engine" not in u]), 4, "an engine and three wagons")
    ctx.check_eq(client.tool("get_vehicle", id=train["units"][2]["id"])["id"], train["id"], "the id of a wagon gives its train")
    ctx.check_eq(set(client.tool("get_vehicle", id=road.vehicles[0])["orders_shared_with_vehicles"]), set(road.vehicles[1:]), "buses with shared orders")

    best = client.tool("list_vehicles", sort_by="profit_this_year", descending=True)["vehicles"]
    profits = [v["profit_this_year"] for v in best]
    ctx.check_eq(profits, sorted(profits, reverse=True), "vehicles sorted by profit")

    b.docmd("StartStopVehicle", 0, rail.vehicles[0], False)
    b.step(200)
    ctx.check_eq([v["id"] for v in client.tool("list_vehicles", status="stopped")["vehicles"]], rail.vehicles, "the stopped train is found by its status")
    b.docmd("StartStopVehicle", 0, rail.vehicles[0], False)
    b.step(5)


def check_places(ctx, b, client: McpClient, rail, road) -> None:
    towns = client.all_pages("list_towns", "towns", limit=2)
    ctx.check_eq(sorted(t["id"] for t in towns), sorted(b.objs("town")), "all towns are listed")
    mx = b.info()["map"]["x"]
    for t in towns:
        raw = b.obj("town", t["id"], "xy")
        ctx.check(t["y"] * mx + t["x"] == raw["xy"] and t["population"] > 0, f"position and population of {t['name']}")
    served = [t for t in (client.tool("get_town", id=t["id"]) for t in towns) if any(s["id"] == road.stations[0] for s in t["stations_near"])]
    ctx.check(len(served) >= 1 and any(c["transported"] > 0 for c in served[0]["last_month"].values()), "the town of the first bus stop has transported cargo")
    ctx.check_eq(client.tool("list_towns", name=towns[0]["name"].upper())["towns"][0]["id"], towns[0]["id"], "a town is found by name")

    industries = client.all_pages("list_industries", "industries")
    ctx.check_eq(sorted(i["id"] for i in industries), sorted(b.objs("industry")), "all industries are listed")
    for i in industries[:5]:
        full = client.tool("get_industry", id=i["id"])
        raw = b.obj("industry", i["id"], "location.tile", "location.w", "location.h")
        ctx.check_eq((full["y"] * mx + full["x"], full["area"]["width"], full["area"]["height"]), (raw["location.tile"], raw["location.w"], raw["location.h"]), f"area of {i['name']}")
    coal = client.all_pages("list_industries", "industries", produces="Coal")
    ctx.check_eq([i["id"] for i in coal], [i["id"] for i in industries if "Coal" in i["produces"]], "industries by cargo")

    unserved = client.all_pages("list_industries", "industries", not_served=True)
    ctx.check_eq([i["id"] for i in unserved], [i["id"] for i in industries if i["produces"] and not any(p["transported_last_month"] for p in i["produces"].values())],
                 "industries which are not served are those with cargo to transport")

    stations = client.all_pages("list_stations", "stations")
    ctx.check_eq(sorted(s["id"] for s in stations if s["company"] == 0), sorted(rail.stations + road.stations), "all stations are listed")
    stop = client.tool("get_station", id=road.stations[0])
    ctx.check(stop["cargo"]["Passengers"]["rating_percent"] > 0, "the bus stop has a rating for passengers")
    ctx.check_eq([k["to_station_id"] for k in stop["cargo"]["Passengers"]["links"]], [road.stations[1]], "the bus stop has a link to the other one")
    waiting = stop["cargo"]["Passengers"]
    ctx.check_eq(sum(o["amount"] for o in waiting.get("waiting_by_origin", [])), waiting["waiting"], "the waiting passengers by origin add up")


def check_graphs(ctx, b, client: McpClient, towns: list[int], industry: int, station: int) -> None:
    income = client.tool("get_graph", graph="income")
    ctx.note(f"income: {income['periods']} {income['series'][0]['values']}")
    ctx.check_eq(income["periods"], ["1990-Q1", "1990-Q2"], "two finished quarters in August of the first year")
    raw = amounts(b, GRMN_INCOME_GRAPH, "IncomeGraph")
    ctx.check_eq(income["series"][0]["values"], raw, "the same income as in the window of the graph")
    profit = client.tool("get_graph", graph="operating_profit")["series"][0]["values"]
    ctx.check_eq(profit, amounts(b, GRMN_OPERATING_PROFIT_GRAPH, "OperatingProfitGraph"), "the same operating profit as in the window of the graph")
    ctx.check(raw[1] > 0, "the company has an income")
    real = client.tool("get_graph", graph="income", real_terms=True)["series"][0]["values"]
    ctx.check(real[1] >= raw[1], f"income in the money of today ({real})")
    for graph in ("operating_profit", "delivered_cargo", "performance_history", "company_value", "operating_profit_growth", "income_growth"):
        values = client.tool("get_graph", graph=graph, company=0)["series"][0]["values"]
        ctx.check(len(values) == 2 and all((v is None) == graph.endswith("growth") for v in values), f"graph {graph}: {values}")
    passengers = client.tool("get_graph", graph="delivered_cargo", cargo="PASS")["series"][0]["values"]
    ctx.check(passengers[1] > 0, f"passengers were delivered ({passengers})")

    rates = client.tool("get_graph", graph="cargo_payment_rates")
    coal = next(s["values"] for s in rates["series"] if s["cargo"] == "Coal")
    ctx.check(len(coal) == 21 and coal[0] > 0 and coal == sorted(coal, reverse=True), f"coal pays less for slow transport ({coal[0]} to {coal[-1]})")
    far = client.tool("get_graph", graph="cargo_payment_rates", cargo="Coal", distance=200)["series"]
    huge = client.tool("get_graph", graph="cargo_payment_rates", cargo="Coal", amount=10000, distance=8000)["series"][0]["values"]
    ctx.check(abs(huge[0] / (far[0]["values"][0] * 1000 * 40) - 1) < 0.01, f"the payment of a huge delivery is not cut off ({huge[0]})")
    ctx.check(len(far) == 1 and far[0]["values"][0] > 5 * coal[0], "and more for a longer distance")

    for scale, last in (("month", "1990-07"), ("quarter", "1990-Q2"), ("year", "1989")):
        graph = client.tool("get_graph", graph="town_cargo", id=towns[0], scale=scale)
        ctx.check_eq((len(graph["periods"]), graph["periods"][-1]), (24, last), f"periods of a town graph by {scale}")
        ctx.check(all(len(s["values"]) == 24 for s in graph["series"]), "a value for each period")
    monthly = client.tool("get_graph", graph="town_cargo", id=towns[0])["series"]
    produced = next(s["values"] for s in monthly if (s["cargo"], s["what"]) == ("Passengers", "produced"))
    ctx.check_eq(produced[-1], client.tool("get_town", id=towns[0])["last_month"]["Passengers"]["produced"], "last value of the town graph is that of last month")
    ctx.check(produced[0] is None and produced[-3] > 0, "months before the start of the game have no value")
    ctx.check(len(client.tool("get_graph", graph="industry_cargo", id=industry)["series"]) > 0, "graph of an industry")
    ctx.check("id" in client.tool_error("get_graph", graph="industry_cargo"), "a missing id is explained")
    history = client.tool("get_graph", graph="station_cargo", id=station)["series"]
    ctx.check(any(s["cargo"] == "Passengers" and len(s["values"]) == 24 for s in history), "history of the waiting passengers of a station")
    ctx.check("now" in client.tool("get_graph", graph="inflation"), "graph of the inflation")


def check_tiles(ctx, b, client: McpClient, rail) -> None:
    info = b.info()["map"]
    mx, my = info["x"], info["y"]
    raw = b.tiles()
    types = raw["type"]
    overview = client.tool("get_map_overview")
    counts = {name: types.count(i) for i, name in enumerate(TILE_TYPES)}
    ctx.check_eq(overview["tiles_by_type"], counts, "number of tiles of each type on the map")
    ctx.check_eq((len(overview["most_common_type"]), len(overview["most_common_type"][0])), (16, 32), "the overview has a cell per 8 tiles")
    ctx.check_eq((len(overview["average_height"]), len(overview["percent_built_on"][0])), (16, 32), "also for heights and buildings")
    small = client.tool("get_map_overview", x=16, y=16, width=20, height=10, cell_size=10)
    ctx.check_eq((sum(small["tiles_by_type"].values()), small["average_height"].__len__()), (200, 1), "overview of an area")

    # Every tile of the map with all details; also a check that no kind of tile is a problem.
    mismatches = 0
    for y in range(0, my, 32):
        for x in range(0, mx, 32):
            for t in client.tool("get_tiles", x=x, y=y, width=32, height=32)["tiles"]:
                mismatches += t["type"] != TILE_TYPES[types[t["y"] * mx + t["x"]]]
    ctx.check_eq(mismatches, 0, f"the type of each of the {mx * my} tiles, read in areas of 32 x 32")

    for name in ("house", "industry", "station", "railway", "water"):
        found = client.tool("find_tiles", type=name, limit=1000)
        expected = [i for i, t in enumerate(types) if t == TILE_TYPES.index(name)]
        ctx.check_eq((found["total"], [t["y"] * mx + t["x"] for t in found["tiles"]]), (len(expected), expected[:1000]), f"search for tiles of type {name}")
    page = client.tool("find_tiles", type="house", limit=5, offset=5)
    ctx.check_eq([t["y"] * mx + t["x"] for t in page["tiles"]], [i for i, t in enumerate(types) if t == 3][5:10], "second page of a search")
    owned = client.tool("find_tiles", company=0, type="railway", limit=1000)["tiles"]
    ctx.check(len(owned) > 0 and all(t["owner"] == 0 for t in owned), "search for the rails of the company")
    free = client.tool("find_tiles", free=True, flat=True, limit=50)["tiles"]
    ctx.check(len(free) == 50 and all(t["type"] in ("clear", "trees") and "raised_corners" not in t for t in free), "search for flat free tiles")

    depot = client.tool("get_tile", x=rail.depot_tile % mx, y=rail.depot_tile // mx)
    ctx.note(f"depot tile: {depot}")
    ctx.check(depot["type"] == "railway" and depot["owner"] == 0 and "depot_id" in depot, "the tile of the train depot")
    house = client.tool("find_tiles", type="house", limit=1)["tiles"][0]
    house = client.tool("get_tile", x=house["x"], y=house["y"])
    ctx.check("town_id" in house and house["description"], f"the tile of a house: {house['description']}")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "6262"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")

    port = free_port()
    client = check_server(ctx, b, port)
    check_protocol(ctx, client)

    # A train and three buses, for some months.
    b.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    txy = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]
    ox, oy = txy[0]
    txy.sort(key=lambda p: (p[0] - ox) ** 2 + (p[1] - oy) ** 2)
    road = builder.build_road_route(txy[0], txy[1], vehicles=3)
    rail = builder.build_rail_route(txy[0], txy[1])
    while not b.info()["date"].startswith("1990-08"):
        b.step(500)
    b.step(500)

    client.close()  # The game closes connections which were idle for some minutes.
    client = McpClient(port)
    check_economy(ctx, b, client)
    check_vehicles(ctx, b, client, rail, road)
    check_places(ctx, b, client, rail, road)
    town = next(t["id"] for t in client.all_pages("list_towns", "towns") if (t["x"], t["y"]) == txy[0])
    check_graphs(ctx, b, client, [town], client.tool("list_industries")["industries"][0]["id"], road.stations[0])
    check_tiles(ctx, b, client, rail)

    # Another game: the server stays, with the state of the new game.
    b.save_game("mcp")
    before = client.tool("get_game_info")["date"]
    b.step(1000)
    b.load_game("mcp")
    ctx.check_eq(client.tool("get_game_info")["date"], before, "after loading a game its state is given")

    for w in b.windows():
        if "Debug" in w["class_name"]:
            b.close_window(w["class"], w["number"])
    b.console("setting gui.settings_restriction_mode 0")
    b.call("show", "game_options")
    b.step(5)
    window = b.find_windows("GameOptions")[0]
    b.click_widget("GameOptions", window["number"], WID_GO_TAB_ADVANCED)
    b.step(5)
    b.text("mcp server")
    b.step(5)
    window = b.find_windows("GameOptions")[0]
    b.click(window["left"] + window["width"] // 2, window["top"] + 131)  # A setting: shows its help text below.
    b.step(5)
    ctx.screenshot(b, "settings")
