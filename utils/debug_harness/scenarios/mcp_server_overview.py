"""
MCP server: the tools which give an overview of many things at once. Compares with the game and with the other tools:
the summary of vehicles, groups with their autoreplace rules and train template, news, industry types and chains, links
between stations, the site of a station before it is built, car ferries, and overseas stations.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from ottd import free_port  # noqa: E402
from overseas import CONFIG  # noqa: E402
from transport import Builder  # noqa: E402

TICKS_PER_DAY = 74
TRAIN, ROAD = 0, 1            # VehicleType
INVALID_GROUP = 0xFFFF
ALL_GROUP = 0xFFFD


def check_summary(ctx, client: McpClient) -> None:
    vehicles = client.all_pages("list_vehicles", "vehicles")
    keys = {"type": lambda v: v["type"], "company": lambda v: v["company"], "status": lambda v: v["status"], "model": lambda v: v["model"]}
    for by, key in keys.items():
        summary = client.all_pages("summarize_vehicles", "summary", group_by=by)
        expected: dict = {}
        for v in vehicles:
            part = expected.setdefault(key(v), [0, 0])
            part[0] += 1
            part[1] += v["profit_this_year"]
        got = {part[by]: [part["vehicles"], part["profit_this_year"]] for part in summary}
        same = got.keys() == expected.keys() and all(got[k][0] == expected[k][0] and abs(got[k][1] - expected[k][1]) <= expected[k][0] for k in got)
        ctx.check(same, f"summary by {by}: {got}")
    everything = client.tool("summarize_vehicles")
    ctx.check_eq(everything["all"]["vehicles"], len(vehicles), "all vehicles are counted")
    ctx.check_eq(everything["all"]["reached_maximum_age"], 0, "none reached its maximum age")
    ctx.check_eq(client.tool("summarize_vehicles", type="road")["all"]["vehicles"], len([v for v in vehicles if v["type"] == "road"]), "with the filters of the list of vehicles")
    ctx.check("Passengers" in {p["cargo"] for p in client.tool("summarize_vehicles", group_by="cargo")["summary"]}, "vehicles for passengers")
    ctx.check("all" not in client.tool("summarize_vehicles", company=0, status="crashed"), "nothing to add up when no vehicle is found")


def check_groups(ctx, b, client: McpClient, rail, road) -> None:
    def group(kind: int, parent: int = INVALID_GROUP) -> int:
        res = b.docmd("CreateGroup", 0, kind, parent)
        ctx.check(res["success"], f"create a group ({res.get('error')})")
        return int(res["result_data"])

    buses, express, trains = group(ROAD), 0, group(TRAIN)
    express = group(ROAD, buses)
    b.docmd("AddVehicleGroup", 0, buses, road.vehicles[0], False)
    b.docmd("AddVehicleGroup", 0, express, road.vehicles[1], False)
    b.docmd("AddVehicleGroup", 0, trains, rail.vehicles[0], False)
    models = client.all_pages("list_engines", "engines", type="road", cargo="Passengers")
    old = b.obj("vehicle", road.vehicles[0], "engine_type")["engine_type"]
    others = [m["id"] for m in client.all_pages("list_engines", "engines", type="road", include_unavailable=False) if m["id"] != old]
    res = b.docmd("SetAutoReplace", 0, buses, old, next((m["id"] for m in models if m["id"] != old), others[0]), True)
    replaced = res["success"]
    ctx.note(f"autoreplace rule: {res}")
    ctx.check(b.docmd("TemplateVehicleFromTrain", 0, rail.vehicles[0])["success"], "make a template from the train")
    template = 0
    ctx.check(b.docmd("IssueTemplateReplacement", 0, trains, template)["success"], "replace the trains of the group by the template")
    b.step(2)

    listed = {g["id"]: g for g in client.all_pages("list_groups", "groups")}
    ctx.check_eq(set(listed), {buses, express, trains}, "the groups of the company")
    ctx.check_eq((listed[buses]["vehicles_with_subgroups"], listed[buses]["vehicles_without_subgroups"], listed[express]["parent"]["id"]), (2, 1, buses), "a group and its subgroup")
    ctx.check_eq(sum(listed[buses]["models_without_subgroups"].values()), 1, "models in a group")
    if replaced:
        rule = listed[buses]["autoreplace_rules"][0]
        ctx.check(rule["from"]["engine_id"] == old and rule["only_when_old"], f"its autoreplace rule ({rule})")
        ctx.check("autoreplace_rules" not in listed[express], "which is not told again for the subgroup")
    used = listed[trains]["replaced_by_template"]
    train = client.tool("get_vehicle", id=rail.vehicles[0])
    ctx.check_eq([(u["model"], "rear_part_of_engine" in u) for u in used["units"]], [(u["model"], "rear_part_of_engine" in u) for u in train["units"] if "part_of_previous_unit" not in u], "the units of the train template")
    ctx.check_eq(used["set_for_a_parent_group"], False, "it is set for the group itself")
    ctx.check_eq([g["id"] for g in client.tool("list_groups", type="train")["groups"]], [trains], "groups of trains")
    parts = {(p["group"] or {}).get("id"): p["vehicles"] for p in client.tool("summarize_vehicles", type="road", group_by="group")["summary"]}
    ctx.check_eq((parts[buses], parts[express]), (1, 1), "summary by group")
    b.call("show", "trains", 0)
    b.wait_frames(4)
    ctx.screenshot(b, "train_group")
    for w in b.find_windows("TrainList"):
        b.close_window("TrainList", w["number"])


def check_news(ctx, b, client: McpClient, road) -> None:
    news = client.all_pages("list_news", "news")
    ctx.note(f"news: {[(n['type'], n['text']) for n in news[:4]]}")
    ctx.check(len(news) > 0 and all(n["text"] for n in news), "there are news")
    dates = [n["date"] for n in news]
    ctx.check(dates == sorted(dates, reverse=True), "newest first")
    arrivals = client.all_pages("list_news", "news", type="first_arrival_own_company")
    ctx.check_eq(arrivals, [n for n in news if n["type"] == "first_arrival_own_company"], "news of one type")
    stations = {a.get("station_id") for n in arrivals for a in n.get("about", [])}
    ctx.check(bool(stations & set(road.stations)), f"the first bus arrived at a stop ({stations})")
    recent = client.all_pages("list_news", "news", days=0)
    ctx.check_eq(recent, [n for n in news if n["date"] == b.info()["date"]], "news of today")


def check_industries(ctx, client: McpClient) -> None:
    industries = client.all_pages("list_industries", "industries")
    types = client.tool("list_industry_types")["industry_types"]
    counts = {t["type"]: t["number_on_map"] for t in types}
    ctx.check_eq({k: v for k, v in counts.items() if v}, {t: sum(i["type"] == t for i in industries) for t in {i["type"] for i in industries}}, "number of industries of each type")
    factory = next(t for t in types if t["type"] == "Factory")
    ctx.note(f"factory: {factory}")
    ctx.check_eq(set(factory["accepts"]), set(factory["made_from_100_units"]), "a factory makes something from each cargo it accepts")
    ctx.check(all(list(made) == ["Goods"] and 0 < made["Goods"] <= 100 for made in factory["made_from_100_units"].values()), "which is goods")
    ctx.check_eq({t["type"] for t in client.tool("list_industry_types", produces="Coal")["industry_types"]}, {t["type"] for t in types if "Coal" in t["produces"]}, "types which produce coal")

    mine = next(i for i in industries if "Coal" in i["produces"])
    chain = client.tool("get_industry_chain", id=mine["id"], max_distance=1000, limit=50)
    stations = [i for i in industries if "Coal" in i["accepts"]]
    links = chain["delivers_to"]["Coal"]
    ctx.check_eq({i["id"] for i in links["closest"]}, {i["id"] for i in stations}, "a coal mine delivers to all power stations")

    def centre(i) -> tuple[int, int]:
        area = client.tool("get_industry", id=i["id"])["area"]
        return area["x"] * 2 + area["width"], area["y"] * 2 + area["height"]

    here = centre(mine)
    expected = {i["id"]: sum(abs(p - q) // 2 for p, q in zip(here, centre(i))) for i in stations}
    ctx.check_eq({i["id"]: i["distance"] for i in links["closest"]}, expected, "with the distance")
    distances = [i["distance"] for i in links["closest"]]
    ctx.check(distances == sorted(distances), "closest first")
    near = client.tool("get_industry_chain", id=mine["id"], max_distance=distances[0], limit=1)["delivers_to"]["Coal"]
    ctx.check_eq((near["total"], len(near["closest"])), (distances.count(distances[0]), 1), "only within a distance, and not more than asked for")
    back = client.tool("get_industry_chain", id=links["closest"][0]["id"], max_distance=1000, limit=50)["supplied_by"]["Coal"]["closest"]
    entry = next(i for i in back if i["id"] == mine["id"])
    ctx.check_eq(entry["produced_last_month"], mine["produces"]["Coal"]["produced_last_month"], "the power station is supplied by the mine, with its production")


def check_links(ctx, client: McpClient, road) -> None:
    links = client.all_pages("list_links", "links")
    expected = set()
    for s in client.all_pages("list_stations", "stations"):
        for cargo, entry in client.tool("get_station", id=s["id"])["cargo"].items():
            expected |= {(cargo, s["id"], k["to_station_id"]) for k in entry.get("links", []) if k["capacity_per_month"] or k.get("travel_time_ticks") is not None}
    got = {(k["cargo"], k["from"]["id"], k["to"]["id"]) for k in links}
    ctx.check(len(links) > 0 and got == expected, f"the {len(links)} links of all stations")
    usage = [k["usage_per_month"] for k in links]
    ctx.check(usage == sorted(usage, reverse=True), "the busiest first")
    mine = client.all_pages("list_links", "links", station_id=road.stations[0], cargo="Passengers")
    ctx.check(len(mine) > 0 and all(road.stations[0] in (k["from"]["id"], k["to"]["id"]) and k["cargo"] == "Passengers" for k in mine), "links of a station and a cargo")
    share = [k["usage_percent"] for k in client.all_pages("list_links", "links", sort_by="usage_percent", descending=False)]
    ctx.check(share == sorted(share), "the emptiest first")


def check_site(ctx, b, client: McpClient, road) -> None:
    for s in road.stations:
        station = client.tool("get_station", id=s)
        site = client.tool("check_station_site", x=station["x"], y=station["y"], station_type="bus")
        ctx.check_eq(site["radius"], station["catchment_radius"], f"catchment at stop {s}")
        ctx.check_eq({c for c, a in site["accepts"].items() if a["accepted"]}, set(station["accepts"]), "the same cargo is accepted as at the stop")
        ctx.check_eq({i["id"] for i in site["industries_in_catchment"]}, {i["id"] for i in station["industries_in_catchment"]}, "the same industries are in the catchment")
        ctx.check(site["houses_in_catchment"] > 0 and "Passengers" in site["produces"] and site["tiles_not_free"] == 1, "houses give passengers, and the tile is in use")
        ctx.check_eq(site["local_authority"]["town_id"], station["town"]["id"], "local authority")
    mine = client.tool("list_industries", produces="Coal", limit=1)["industries"][0]
    site = client.tool("check_station_site", x=mine["x"] - 5, y=mine["y"], width=4, height=1, station_type="train")
    ctx.check("Coal" in site["produces"] and mine["id"] in {i["id"] for i in site["industries_in_catchment"]}, "a train station at a coal mine would get coal")
    ctx.check("radius" in client.tool_error("check_station_site", x=20, y=20, station_type="airport"), "the catchment of an airport has to be given")
    ctx.check("not inside" in client.tool_error("check_station_site", x=0, y=0, station_type="bus"), "a site outside of the map is explained")


def check_ferry(ctx, b, client: McpClient, ferry) -> None:
    bus = client.tool("get_vehicle", id=ferry.buses[0])
    ctx.check_eq([o.get("car_ferry", "")[:4] for o in bus["orders"]], ["wait", "leav", "wait", "leav"], "orders to board and to leave a ferry")
    seen = set()
    for _ in range(400):
        for v in ferry.buses:
            bus = client.tool("get_vehicle", id=v)
            if bus["status"] == "waiting for a car ferry":
                seen.add("waiting")
            if bus["status"] == "aboard a ferry" and "aboard" not in seen:
                seen.add("aboard")
                ship = client.tool("get_vehicle", id=bus["aboard_ferry"]["ship_id"])
                passengers = {p["id"]: p["leaves_at_station"]["id"] for p in ship["car_ferry"]["road_vehicles_aboard"]}
                ctx.check_eq(ship["id"], ferry.vehicles[0], "the bus is aboard the ferry")
                ctx.check(passengers.get(v) == bus["aboard_ferry"]["leaves_at_station"]["id"] and passengers[v] in ferry.stations, f"the ferry has it aboard, until station {passengers.get(v)}")
                ctx.check(len(passengers) <= ship["car_ferry"]["capacity_in_road_vehicles"], "there is room for it")
        if seen == {"waiting", "aboard"}:
            break
        b.step(TICKS_PER_DAY)
    ctx.check_eq(seen, {"waiting", "aboard"}, "a bus waited for the ferry and was aboard")


def check_overseas(ctx, b, client: McpClient) -> None:
    stations = client.all_pages("list_stations", "stations", kind="overseas")
    ctx.check_eq({s["id"] for s in stations}, set(Builder(b, log=ctx.note).overseas_stations()), "all overseas stations are found")
    ordinary = client.all_pages("list_stations", "stations", kind="ordinary")
    industry = client.all_pages("list_stations", "stations", kind="industry")
    ctx.check_eq(len(stations) + len(ordinary) + len(industry), client.tool("list_stations")["total"], "each station is of one kind")
    free = client.tool("get_station", id=next(s["id"] for s in stations if s["company"] is None))["overseas"]
    ctx.note(f"overseas: {free}")
    ctx.check(free["control_by_own_company"]["possible"] and all(p["per_month"] > 0 and p["most_it_stores"] >= p["per_month"] for p in free["production"].values()), "a free station can be controlled")
    sid = next(s["id"] for s in stations if s["company"] is None)
    money = b.obj("company", 0, "money")["money"]
    ctx.check(b.docmd("OverseasStationControl", 0, sid, True)["success"], "take control")
    ctx.check_eq(money - b.obj("company", 0, "money")["money"], free["control_by_own_company"]["price"], "for the price which was told")
    b.step(2)
    ctx.check("control_by_own_company" not in client.tool("get_station", id=sid)["overseas"], "then it is the own station")


def run(ctx):
    port = free_port()
    config = {**CONFIG, "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
              "difficulty": {**CONFIG["difficulty"], "industry_density": 4},
              "locale": {"currency": "GBP"},
              "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false"}}
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=config)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    for _ in range(10):
        b.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    towns = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]

    def apart(pair) -> int:
        return sum(abs(p - q) for p, q in zip(*pair))

    pairs = sorted(((s, t) for n, s in enumerate(towns) for t in towns[n + 1:] if apart((s, t)) >= 15), key=apart)
    road = builder.build_road_route(*pairs[0], vehicles=3)
    rail = None
    for pair in pairs[:8]:
        try:
            rail = builder.build_rail_route(*pair)
            break
        except Exception as e:  # noqa: BLE001  A pair of towns without room for a railway.
            ctx.note(f"no railway: {e}")
    ferry = builder.build_car_ferry_route(towns[0])
    b.step(90 * TICKS_PER_DAY)

    client = McpClient(port)
    check_summary(ctx, client)
    check_groups(ctx, b, client, rail, road)
    check_news(ctx, b, client, road)
    check_industries(ctx, client)
    check_links(ctx, client, road)
    check_site(ctx, b, client, road)
    check_overseas(ctx, b, client)
    check_ferry(ctx, b, client, ferry)
