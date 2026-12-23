"""
MCP server: the tools which help to decide what to build or buy. Compares with the game: the cargo payment calculator
(against the calculator window), the used vehicle market, distances to a place, sort orders, filters by own sectors,
capacities after a refit (against a refitted ship), storage and rating parts of stations, average load and years left of
vehicles, prices of town actions (against a campaign which is paid for), sharing fees, and infrastructure costs (against
what the company pays).
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from ottd import free_port  # noqa: E402
from transport import Builder  # noqa: E402
from used_market import prices  # noqa: E402
from vehicle_list import click_dropdown_item  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 3, "max_no_competitors": 0, "vehicle_breakdowns": 0, "industry_density": 4},
    "economy": {"inflation": "false", "infrastructure_maintenance": "true"},
    "locale": {"currency": "GBP", "units_velocity": "metric"},
}
TICKS_PER_DAY = 74
ROAD = 1                   # VehicleType::Road
CHT_INFLATION_COST = 8
PROPERTY = 6               # ExpensesType::Property
WID_TN_GRAPHS = 12
GRMN_CARGO_PAYMENT_RATES = -6
WID_CPR_CALCULATOR = 22


def start(ctx, name: str, config: dict):
    port = free_port()
    inst = ctx.solo(name=name, args=["-g", "-G", "4242"], lockstep=True,
                    config={**config, "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false"}})
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2 * TICKS_PER_DAY)
    return b, McpClient(port)


def increasing(values: list) -> bool:
    return values == sorted(values)


def decreasing(values: list) -> bool:
    return values == sorted(values, reverse=True)


def check_calculator(ctx, b, client: McpClient) -> None:
    shown = [int(v) for v in b.get("cargo_payment_calculator")["cargo_payment_calculator"].split(":")]
    cargo, vehicle_type, amount, distance, travelled, speed, _, ticks, _, income, _, per_tile, share = shown
    kinds = ["train", "road", "ship", "aircraft"]
    label = next(c["label"] for c in client.tool("list_cargoes")["cargoes"] if c["id"] == cargo)
    result = client.tool("calculate_cargo_payment", cargo=label, amount=amount, distance=distance, type=kinds[vehicle_type], speed=speed)
    answer = result["deliveries"][0]
    ctx.note(f"calculator: {result}")
    ctx.check_eq((answer["income"], answer["income_per_tile_travelled"], answer["percent_of_full_payment"], result["travel_time"]["ticks"]),
                 (income, per_tile, share, ticks), "the same income and time as the calculator window")
    ctx.check_eq(result["distance_travelled"], travelled, "the vehicle travels the distance between the stations by default")

    b.click_widget("MainToolbar", 0, WID_TN_GRAPHS)
    b.wait_frames(2)
    click_dropdown_item(b, GRMN_CARGO_PAYMENT_RATES)
    b.step(2)
    b.click_widget("CargoPaymentRatesGraph", 0, WID_CPR_CALCULATOR)
    b.wait_frames(4)
    b.close_window("CargoPaymentRatesGraph", 0)
    b.wait_frames(2)
    ctx.screenshot(b, "calculator")
    for w in b.find_windows("CargoPaymentCalculator"):
        b.close_window("CargoPaymentCalculator", w["number"])

    everything = client.tool("calculate_cargo_payment", distance=100, type="road", speed=56)["deliveries"]
    ctx.check(len(everything) >= 11 and decreasing([d["income"] for d in everything]), "without a cargo all are compared, best paid first")
    detour = client.tool("calculate_cargo_payment", distance=100, travelled_distance=300, type="road", speed=56, cargo="PASS")["deliveries"][0]
    direct = next(d for d in everything if d["cargo"] == "Passengers")
    ctx.check(detour["income"] < direct["income"], f"a detour takes longer and pays less ({direct['income']} and {detour['income']})")
    ctx.check("missing" in client.tool_error("calculate_cargo_payment", distance=100), "the vehicle type and the speed are needed")


def check_used_vehicles(ctx, b, client: McpClient) -> None:
    market = prices(b)
    listed = client.all_pages("list_used_vehicles", "used_vehicles", limit=7, include_unusable=True)
    ctx.check(len(listed) > 0, f"the market has {len(listed)} used vehicles")
    ctx.check_eq({v["id"]: {"price": v["price"], "new_price": v["price_when_new"], "discount": v["discount_percent"]} for v in listed}, market, "all of them are listed with their prices and discounts")
    ctx.check(increasing([v["price"] for v in listed]), "the cheapest first")
    usable = client.all_pages("list_used_vehicles", "used_vehicles")
    ctx.check({v["id"] for v in usable} <= set(market), f"{len(usable)} of them can be used by the company")
    discounts = [v["discount_percent"] for v in client.all_pages("list_used_vehicles", "used_vehicles", sort_by="discount", descending=True)]
    ctx.check(len(discounts) == len(usable) and decreasing(discounts), "sorted by discount")
    limit = listed[len(listed) // 2]["price"]
    ctx.check_eq({v["id"] for v in client.all_pages("list_used_vehicles", "used_vehicles", max_price=limit, include_unusable=True)}, {i for i, p in market.items() if p["price"] <= limit}, "those up to a price")
    young = client.all_pages("list_used_vehicles", "used_vehicles", max_age_years=3, include_unusable=True)
    ctx.check_eq({v["id"] for v in young}, {v["id"] for v in listed if v["age_years"] <= 3}, "those up to an age")
    ctx.check(all(v["type"] == "ship" for v in client.tool("list_used_vehicles", type="ship", include_unusable=True)["used_vehicles"]), "only ships")
    b.console("setting vehicle.used_vehicle_market false")
    ctx.check("no market" in client.tool_error("list_used_vehicles"), "a game without the market is explained")
    b.console("setting vehicle.used_vehicle_market true")


def check_near(ctx, b, client: McpClient, road) -> None:
    x, y = 100, 90
    mx = b.info()["map"]["x"]

    def distance(item) -> int:
        return abs(item["x"] - x) + abs(item["y"] - y)

    for tool, key in (("list_towns", "towns"), ("list_industries", "industries"), ("list_stations", "stations"), ("list_vehicles", "vehicles")):
        everything = client.all_pages(tool, key)
        near = client.all_pages(tool, key, near_x=x, near_y=y)
        ctx.check(len(near) == len(everything) and all(i["distance"] == distance(i) for i in near) and increasing([i["distance"] for i in near]), f"{tool}: distance to a place, the closest first")
        limit = near[len(near) // 2]["distance"]
        some = client.all_pages(tool, key, near_x=x, near_y=y, max_distance=limit)
        ctx.check_eq([i["id"] for i in some], [i["id"] for i in near if i["distance"] <= limit], f"{tool}: only those within {limit} tiles")
        ctx.check(all("distance" not in i for i in everything), f"{tool}: no distance without a place")
    ctx.check("both" in client.tool_error("list_towns", near_x=5), "half a place is explained")
    ctx.check("needs" in client.tool_error("list_towns", max_distance=5), "a distance without a place is explained")
    ctx.check("outside of the map" in client.tool_error("list_towns", near_x=mx, near_y=0), "a place outside of the map is explained")

    industries = client.all_pages("list_industries", "industries", produces="Coal", sort_by="production")
    amounts = [i["produces"]["Coal"]["produced_last_month"] for i in industries]
    ctx.check(len(amounts) > 1 and decreasing(amounts), f"coal mines by production ({amounts})")
    ctx.check_eq(len(client.all_pages("list_industries", "industries", produces="Coal", min_production=amounts[0])), amounts.count(amounts[0]), "only the largest")
    left = [i["produces"]["Coal"]["produced_last_month"] - i["produces"]["Coal"]["transported_last_month"] for i in client.all_pages("list_industries", "industries", produces="Coal", sort_by="not_transported")]
    ctx.check(decreasing(left), "coal mines by what is left")


def check_engines(ctx, b, client: McpClient, builder: Builder, depot: int) -> None:
    coal = next(c["id"] for c in client.tool("list_cargoes")["cargoes"] if c["label"] == "COAL")
    ships = client.all_pages("list_engines", "engines", type="ship", cargo="Coal", sort_by="capacity", descending=True)
    ship = next(e for e in ships if e["cargo"] != "Coal")
    promised = ship["capacity_after_refit"]
    capacities = [e["capacity_after_refit"]["capacity"] if "capacity_after_refit" in e else e["capacity"] for e in ships]
    ctx.check(decreasing(capacities), f"ships by the capacity for coal ({capacities})")
    vehicle = int(builder.cmd("BuildVehicle", depot, ship["id"], False, coal, 0)["result_data"])
    raw = b.obj("vehicle", vehicle, "cargo_cap", "cargo_type")
    ctx.check_eq((promised["cargo"], promised["capacity"], raw["cargo_type"]), ("Coal", raw["cargo_cap"], coal), f"a {ship['name']} for coal has the capacity which was told")
    ctx.check("capacity_after_refit" not in client.tool("list_engines", type="ship")["engines"][0], "without a cargo there is no refit")
    costs = [e["price"] for e in client.all_pages("list_engines", "engines", sort_by="price")]
    ctx.check(increasing(costs), "models by price")
    wagons = [e for e in client.all_pages("list_engines", "engines", type="train") if e["wagon"]]
    ctx.check(len(wagons) > 0 and all(w["max_speed"] == "no limit" or w["max_speed"] > 0 for w in wagons), "a wagon without a speed limit is told as such")


def check_stations(ctx, b, client: McpClient, road) -> None:
    per_tile = int(b.console("setting station.capacity_per_tile")[0].split("'")[3])
    for s in road.stations:
        station = client.tool("get_station", id=s)
        storage = station["storage"]
        waiting = sum(c["waiting"] for c in station["cargo"].values())
        ctx.check(storage["used"] >= waiting and storage["capacity"] == per_tile and storage["percent"] == storage["used"] * 100 // storage["capacity"], f"storage of station {s} of one tile for {per_tile}: {storage}, waiting {waiting}")
        for name, cargo in station["cargo"].items():
            parts = cargo.get("rating_parts")
            if parts is None:
                continue
            total = sum(p["percent"] for k, p in parts.items() if k != "moves_towards_percent")
            ctx.check(abs(max(total, 0) - parts["moves_towards_percent"]) <= 2, f"the parts of the rating of {name} add up ({total} and {parts['moves_towards_percent']})")
            ctx.check(all(p["percent"] <= p["max_percent"] for k, p in parts.items() if k != "moves_towards_percent"), "no part is above its maximum")

    listed = client.all_pages("list_stations", "stations", sort_by="waiting", cargo="Passengers")
    ctx.check(len(listed) > 1 and decreasing([s["cargo"]["Passengers"]["waiting"] for s in listed]), "stations by waiting passengers")
    worst = client.all_pages("list_stations", "stations", sort_by="lowest_rating", cargo="Passengers")
    ctx.check(increasing([s["cargo"]["Passengers"].get("rating_percent", 101) for s in worst]), "stations by rating of passengers")
    ctx.check_eq(client.tool("list_stations", full_only=True)["total"], 0, "no station is full")
    b.console("setting station.capacity_per_tile 100")
    for v in road.vehicles:
        b.docmd("StartStopVehicle", 0, v, False)
    b.step(60 * TICKS_PER_DAY)
    full = client.all_pages("list_stations", "stations", full_only=True, sort_by="storage")
    ctx.check(len(full) > 0 and all(s["storage"]["used"] >= s["storage"]["capacity"] for s in full), f"with a small storage and stopped buses {len(full)} stations are full")
    for v in road.vehicles:
        b.docmd("StartStopVehicle", 0, v, False)
    b.console(f"setting station.capacity_per_tile {per_tile}")


def check_vehicles(ctx, b, client: McpClient, road) -> None:
    for v in client.tool("list_vehicles", type="road")["vehicles"]:
        raw = b.obj("vehicle", v["id"], "age", "max_age")
        ctx.check(abs(v["years_left"] - (raw["max_age"] - raw["age"]) / 365) < 0.06, f"years left of vehicle {v['id']}: {v['years_left']}")
    ctx.check(any("average_load_percent" in v for v in client.tool("list_vehicles", type="road")["vehicles"]), "the average load of a bus is known")
    ages = [v["years_left"] for v in client.all_pages("list_vehicles", "vehicles", sort_by="years_left")]
    ctx.check(increasing(ages), "vehicles by years left")
    ctx.check_eq(client.tool("list_vehicles", max_years_left=int(max(ages)) + 1)["total"], len(ages), "all vehicles have at most that many years left")
    ctx.check_eq(client.tool("list_vehicles", max_years_left=1)["total"], 0, "none has only one")


def check_towns(ctx, b, client: McpClient, town: int) -> None:
    actions = {a["action"]: a for a in client.tool("get_town", id=town)["actions_for_own_company"]}
    ctx.check_eq(len(actions), 8, "what the authority of a town offers")
    ctx.check(actions["small_advertising_campaign"]["available_now"] and actions["small_advertising_campaign"]["price"] < actions["large_advertising_campaign"]["price"], "campaigns can be paid for")
    money = b.obj("company", 0, "money")["money"]
    ctx.check(b.docmd("DoTownAction", 0, town, 0)["success"], "start a small advertising campaign")
    ctx.check_eq(money - b.obj("company", 0, "money")["money"], actions["small_advertising_campaign"]["price"], "it costs what was told")
    ctx.check(b.docmd("DoTownAction", 0, town, 4)["success"], "build a statue")
    b.step(2)
    ctx.check(not next(a for a in client.tool("get_town", id=town)["actions_for_own_company"] if a["action"] == "statue")["available_now"], "a second statue is not available")
    ctx.check(all(t["rating_of_own_company"] for t in client.tool("list_towns")["towns"]), "each town tells what it thinks of the company")


def check_costs(ctx, b, client: McpClient) -> None:
    ctx.check(b.docmd("CheatSetting", 0, CHT_INFLATION_COST, 100 << 16)["success"], "prices are 100 times higher, so that the costs are large numbers")
    company = client.tool("get_company", company=0)
    cost = company["infrastructure_cost_per_month"]
    ctx.note(f"infrastructure: {cost}")
    ctx.check(cost["charged"] and cost["road_and_tram"] > 0 and cost["stations"] > 0, "roads and stations cost money")
    ctx.check_eq(sum(cost[k] for k in ("rail", "signals", "road_and_tram", "canals", "stations", "airports")), cost["total"], "the parts add up")

    # Step to the end of the month: the company pays the total, which is asked just before.
    paid = 0
    date = b.info()["date"]
    while paid == 0:
        before = b.obj("company", 0, "yearly_expenses")["yearly_expenses"][PROPERTY]
        b.step(10)
        if b.info()["date"][:7] != date[:7]:
            paid = b.obj("company", 0, "yearly_expenses")["yearly_expenses"][PROPERTY] - before
            break
    ctx.check_eq(paid, cost["total"], "that is what the company pays at the end of the month")

    b.console("setting economy.infrastructure_sharing[1] 1")
    b.console("setting economy.sharing_fee[1] 5000")
    b.console("setting economy.sharing_fee_max[1] 9000")
    b.console("setting economy.sharing_fee_notice_days 10")
    b.console("setting economy.sharing_fee_inflation 0")
    standard = client.tool("get_game_info")["economy"]["infrastructure_sharing"]["road_vehicles"]
    ctx.check_eq((standard["allowed"], standard["standard_fee"], standard["highest_fee"]), (True, 5000, 9000), "standard sharing fees")
    ctx.check(b.docmd("SetCompanySharingFee", 0, ROAD, True, 7000)["success"], "announce a higher own fee")
    b.step(2)
    fee = client.tool("get_company", company=0)["sharing_fees_charged_to_others"]["road_vehicles"]
    ctx.check_eq((fee["fee"], fee["announced_fee"]), (5000, 7000), f"the higher fee waits for the notice ({fee})")
    ctx.check(9 <= fee["days_until_announced_fee"] <= 10, "for ten days")
    b.step(11 * TICKS_PER_DAY)
    fee = client.tool("get_company", company=0)["sharing_fees_charged_to_others"]["road_vehicles"]
    ctx.check_eq((fee["fee"], fee["own_fee_instead_of_standard_fee"], "announced_fee" in fee), (7000, True, False), "then it is charged")


def check_sectors(ctx) -> None:
    b, client = start(ctx, "sectors", {**CONFIG, "economy": {"sectors": "true", "sector_size": 2048, "sector_price_per_tile": 100}})
    b.docmd("MoneyCheat", 0, 10_000_000)
    ctx.check_eq(client.tool("list_towns", own_sectors_only=True)["total"], 0, "without building rights there is no town to serve")
    towns = client.all_pages("list_towns", "towns")
    sector = next(t["sector_id"] for t in towns if t.get("sector_id") is not None)
    ctx.check(b.docmd("BuySectorRights", 0, sector)["success"], f"buy sector {sector}")
    b.step(2)
    ctx.check_eq([t["id"] for t in client.all_pages("list_towns", "towns", own_sectors_only=True)], [t["id"] for t in towns if t.get("sector_id") == sector], "towns in the own sector")
    mine = {i["id"] for i in client.all_pages("list_industries", "industries", own_sectors_only=True)}
    ctx.check({i["id"] for i in client.all_pages("list_industries", "industries", sector_id=sector)} <= mine, f"industries which reach into the own sector ({len(mine)})")
    ctx.check(len(mine) < len(client.all_pages("list_industries", "industries")), "but not all industries")
    ctx.check("subsidies" in client.tool("list_subsidies", own_sectors_only=True), "subsidies in the own sectors")


def run(ctx):
    b, client = start(ctx, "main", CONFIG)
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 50_000_000)
    check_calculator(ctx, b, client)
    check_used_vehicles(ctx, b, client)

    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    ids = sorted(b.objs("town"), key=lambda t: b.obj("town", t, "xy")["xy"])
    places = {t: (xy % mx, xy // mx) for t, xy in ((t, b.obj("town", t, "xy")["xy"]) for t in ids)}

    def apart(pair) -> int:
        return sum(abs(p - q) for p, q in zip(places[pair[0]], places[pair[1]]))

    pair = min(((s, t) for s in ids for t in ids if s < t and apart((s, t)) >= 15), key=apart)
    road = builder.build_road_route(places[pair[0]], places[pair[1]], vehicles=3)
    ship = builder.build_ship_route(places[pair[0]], vehicles=1)
    b.step(100 * TICKS_PER_DAY)
    client.close()
    client = McpClient(client.port)

    check_near(ctx, b, client, road)
    check_engines(ctx, b, client, builder, ship.depot_tile)
    check_stations(ctx, b, client, road)
    check_vehicles(ctx, b, client, road)
    check_towns(ctx, b, client, pair[0])
    check_costs(ctx, b, client)
    check_sectors(ctx)
