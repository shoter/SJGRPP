"""
MCP server: the tools for planning and for finding out what goes wrong. The estimates of new routes are compared with
the lists of industries and towns and with the cargo payment calculator; a train is made to wait for another train, for
a slot and for a routing restriction; and settings, goals, the story book, league tables and departures are read.
"""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from mcp_client import McpClient, McpToolFailed  # noqa: E402
from ottd import free_port  # noqa: E402
from transport import AXIS_X, TRACK_FOR_EDGES, Builder, axis_of, reverse  # noqa: E402

TICKS_PER_DAY = 74
SIGNAL_PATH_TYPE = 4
DEITY = 0x1F                   # OWNER_DEITY, for the commands of game scripts
EVERYONE = 0xFF
TRIT_PF_DENY, TRIT_SLOT = 1, 6  # TraceRestrictItemType


class RecordingBuilder(Builder):
    """Remembers the tiles of the last railway."""

    steps: list = []

    def _build_track(self, *args, **kwargs):
        self.steps = super()._build_track(*args, **kwargs)
        return self.steps


def check_routes(ctx, client: McpClient) -> None:
    result = client.tool("find_routes", limit=100)
    routes = result["routes"]
    ctx.check(result["estimate"] and len(routes) > 5, f"{len(routes)} routes of {result['compared']} compared")
    profits = [r["profit_per_year"] for r in routes]
    ctx.check(profits == sorted(profits, reverse=True) and profits[-1] > 0, "the most profitable first")
    ctx.check(all(20 <= r["distance"] <= 300 for r in routes), "within the default lengths")
    ctx.check(all(abs(r["income_per_year"] - r["running_costs_per_year"] - r["profit_per_year"]) <= 2 for r in routes), "profit is income without running costs")
    sources = [(r["cargo"], r["from"].get("industry_id"), r["from"].get("town_id")) for r in routes]
    ctx.check_eq(len(set(sources)), len(sources), "one destination for each cargo of a place")

    industries = {i["id"]: i for i in client.all_pages("list_industries", "industries")}
    towns = {t["id"]: t for t in client.all_pages("list_towns", "towns")}
    from_industry = [r for r in routes if "industry_id" in r["from"]]
    ctx.check(from_industry and any("cargo_back_per_month" in r for r in routes), "routes of industries, and between towns in both directions")
    for r in from_industry[:20]:
        made = industries[r["from"]["industry_id"]]["produces"][r["cargo"]]
        left = made["produced_last_month"] - made["transported_last_month"]
        ctx.check_eq(r["cargo_per_month"], left * 60 // 100, f"cargo of {r['from']['name']}")
        to = r["to"]
        ctx.check("town_id" in to or r["cargo"] in industries[to["industry_id"]]["accepts"], f"{to['name']} accepts it")
        ctx.check_eq(abs(r["from"]["x"] - to["x"]) + abs(r["from"]["y"] - to["y"]), r["distance"], "distance")

    for r in from_industry[:5]:
        v = r["vehicle"]
        travelled = r["distance"] if v["type"] == "aircraft" else r["distance"] * 120 // 100
        paid = client.tool("calculate_cargo_payment", type=v["type"], cargo=r["cargo"], amount=v["capacity"], distance=r["distance"],
                           travelled_distance=travelled, speed=max(1, v["max_speed"] * 75 // 100))["deliveries"][0]["income"]
        cargo = min(r["cargo_per_month"] * 12, v["capacity"] * r["round_trips_per_year"] * r["vehicles"])
        expected = paid * cargo / v["capacity"]
        ctx.check(abs(expected - r["income_per_year"]) <= 0.05 * expected + 5, f"income of {r['cargo']} by {v['model']}: {r['income_per_year']}, the calculator says {expected:.0f}")

    everything = client.tool("find_routes", limit=100, all_destinations=True)["routes"]
    ctx.check_eq(everything[0], routes[0], "the best is the same with all destinations")
    coal = client.tool("find_routes", cargo="Coal", type="road", max_length=120, max_vehicles=3)["routes"]
    ctx.check(coal and all(r["cargo"] == "Coal" and r["vehicle"]["type"] == "road" and r["distance"] <= 120 and r["vehicles"] <= 3 for r in coal), "limited to a cargo, a type of vehicle, a length and a number of vehicles")
    back = client.tool("find_routes", sort_by="return_on_investment")["routes"]
    values = [r["return_on_investment_percent"] for r in back]
    ctx.check(values == sorted(values, reverse=True), "by return on investment")
    x, y = routes[-1]["from"]["x"], routes[-1]["from"]["y"]
    near = client.tool("find_routes", near_x=x, near_y=y, max_distance=10)["routes"]
    ctx.check(near and all(any(abs(r[e]["x"] - x) + abs(r[e]["y"] - y) <= 10 for e in ("from", "to")) for r in near), "close to a place")
    train = client.tool("find_routes", type="train", limit=1)["routes"][0]["vehicle"]
    ctx.check(train["wagons"]["number"] > 0 and train["capacity"] > 0, f"a train with wagons ({train})")
    ctx.note(f"best route: {routes[0]}")
    for args in ({"min_length": 50, "max_length": 20}, {"cargo": "Coal", "type": "aircraft", "max_distance": 5}):
        try:
            client.tool("find_routes", **args)
            ctx.check(False, f"refused: {args}")
        except McpToolFailed as e:
            ctx.check(True, f"refused: {e}")
    ctx.check(all(t["id"] in towns for r in routes for t in [{"id": r["to"].get("town_id", next(iter(towns)))}]), "the towns exist")


def check_train(ctx, b, client: McpClient, builder: RecordingBuilder, rail) -> None:
    mx = b.info()["map"]["x"]
    first = rail.vehicles[0]
    steps = builder.steps
    at = next(i for i, s in enumerate(steps) if i >= 3 and s.d_in == s.d_out and client.tool("get_tile", x=s.x, y=s.y)["type"] == "railway")
    step = steps[at]
    tile = step.y * mx + step.x
    track = TRACK_FOR_EDGES[frozenset((reverse(step.d_in), step.d_out))]
    beyond = {(s.x, s.y) for s in steps[at + 6:]}

    def position() -> tuple[int, int]:
        v = client.tool("get_vehicle", id=first)
        return v["x"], v["y"]

    target = {(s.x, s.y) for s in steps[at + 6:at + 12]}
    for _ in range(3000):
        b.step(8)
        if position() in target:
            break
    ctx.check(position() in beyond, f"the first train is on its way ({position()})")
    b.docmd("StartStopVehicle", 0, first, False)
    b.step(TICKS_PER_DAY)
    ctx.check_eq(client.tool("explain_train", id=first)["status"], "stopped", "it is stopped")

    # A path signal for trains to the second station.
    leaving = {0: "north-east", 1: "south-east", 2: "south-west", 3: "north-west"}[step.d_out]
    for _ in range(3):
        details = client.tool("get_tile", x=step.x, y=step.y).get("signal_details")
        if details and list(details[0]["for_trains_leaving_to"]) == [leaving]:
            break
        res = b.docmd("BuildSingleSignal", tile, track, SIGNAL_PATH_TYPE, 0, 0, 0, 0, 0, 0, 0)
        ctx.check(res["success"], f"build or turn the signal ({res.get('error')})")
    details = client.tool("get_tile", x=step.x, y=step.y)["signal_details"]
    ctx.check_eq((details[0]["type"], details[0]["for_trains_leaving_to"], details[0]["track"]), ("path", {leaving: "red"}, "x" if axis_of(step.d_out) == AXIS_X else "y"), "the signal")

    second = builder.clone_vehicle(rail.depot_tile, first)
    for _ in range(400):
        b.step(TICKS_PER_DAY)
        if client.tool("get_vehicle", id=second)["status"].startswith("waiting for a"):
            break
    waits = client.tool("explain_train", id=second)
    ctx.check(waits["status"] == "waiting for a free path" and waits["waits_for_ticks"] > 0, f"the second train waits ({waits['status']})")
    signal = waits["signals_ahead"][0]
    ctx.check_eq((signal["x"], signal["y"], signal["light"], signal["after_signals"]), (step.x, step.y, "red", 0), "in front of the signal")
    ctx.check(first in [t["id"] for t in waits["trains_ahead"]], f"and the first train is in the way ({waits['trains_ahead']})")
    ctx.check("routing_restriction" not in signal, "without a routing restriction")

    # A slot in which there is only room for the first train.
    res = b.docmd_hex("CreateTraceRestrictSlot", 0, struct.pack("<BH", 0, 0xFFFF) + b"Single track\0" + bytes([1, 0]))  # room for one, no command to follow
    ctx.check(res["success"], f"create a slot ({res.get('error')})")
    slot = client.tool("list_slots")["slots"][0]
    ctx.check_eq((slot["name"], slot["occupied"], slot["room_for"], slot["vehicle_type"]), ("Single track", 0, 1, "train"), "the slot")
    ctx.check(b.docmd("AddVehicleTraceRestrictSlot", 0, slot["id"], first)["success"], "put the first train into it")
    ctx.check_eq([v["id"] for v in client.tool("list_slots", full=True)["slots"][0]["vehicles"]], [first], "which fills it")
    ctx.check_eq([s["name"] for s in client.tool("explain_train", id=first)["is_in_slots"]], ["Single track"], "the slots of a train")
    res = b.docmd("ProgramSignalTraceRestrict", tile, track, 0, 0, TRIT_SLOT | slot["id"] << 16, "")
    ctx.check(res["success"], f"the signal needs the slot ({res.get('error')})")
    b.step(TICKS_PER_DAY)
    rule = client.tool("explain_train", id=second)["signals_ahead"][0]["routing_restriction"]
    ctx.check(len(rule["program"]) == 1 and "Single track" in rule["program"][0], f"the program ({rule['program']})")
    ctx.check(any("'Single track' is full" in e for e in rule["effect_on_this_train"]), f"the slot is full ({rule['effect_on_this_train']})")
    ctx.check_eq([v["id"] for v in rule["slots"][0]["vehicles"]], [first], "and who is in it")
    ctx.check_eq(client.tool("list_slots", full=True)["total"], 1, "asking does not change the slot")
    ctx.check_eq(client.tool("get_tile", x=step.x, y=step.y)["signal_details"][0]["routing_restriction"]["program"], rule["program"], "the tile tells the same program")

    res = b.docmd("ProgramSignalTraceRestrict", tile, track, 1, 0, TRIT_PF_DENY, "")
    ctx.check(res["success"], f"the signal forbids all trains to pass ({res.get('error')})")
    b.step(TICKS_PER_DAY)
    rule = client.tool("explain_train", id=second)["signals_ahead"][0]["routing_restriction"]
    ctx.check("the train may not go this way" in rule["effect_on_this_train"], f"a forbidden way ({rule})")

    res = b.docmd_hex("CreateTraceRestrictCounter", 0, b"Trains today\0\0")
    ctx.check(res["success"], f"create a counter ({res.get('error')})")
    counter = client.tool("list_counters")["counters"][0]
    b.docmd("AlterTraceRestrictCounter", 0, counter["id"], 1, 7, "")
    counter = client.tool("list_counters", name="trains")["counters"][0]
    ctx.check_eq((counter["name"], counter["value"]), ("Trains today", 7), "the counter")

    b.call("show", "vehicle", second)
    b.step(2)
    ctx.screenshot(b, "waiting_train")
    try:
        client.tool("explain_train", id=999999)
        ctx.check(False, "refused: no such train")
    except McpToolFailed as e:
        ctx.check(True, f"refused: {e}")


def check_settings(ctx, b, client: McpClient) -> None:
    listed = client.all_pages("get_settings", "settings")
    settings = {s["name"]: s for s in listed}
    ctx.check_eq(len(settings), len(listed), "each setting once")
    ctx.check(len(settings) > 300, f"{len(settings)} settings")
    bad = [n for n in settings if n.startswith(("network.", "gui.")) or "password" in n or "secret" in n or "key" in n.split("_")]
    ctx.check_eq(bad, [], "nothing of the network or of the computer")
    ctx.check_eq(settings["economy.inflation"]["value"], False, "inflation is off")
    ctx.check_eq(settings["difficulty.industry_density"]["value"], "4", "the number of industries of this game")
    ctx.check("text" in settings["difficulty.industry_density"] and settings["difficulty.industry_density"]["value_text"], "with the text of the settings window")
    ctx.check(not any("parameter" in s.get("text", "") or s.get("text", "").endswith(":") for s in settings.values()), "whole texts")
    ctx.check(settings["engine_renew"]["of_own_company"], "settings of the company")
    ctx.check_eq((settings["economy.inflation"]["text"], settings["economy.inflation"].get("default")), ("Inflation", None if settings["economy.inflation"].get("is_default") else True), "a setting which is on or off")
    changed = {s["name"] for s in client.all_pages("get_settings", "settings", only_changed=True)}
    ctx.check_eq(changed, {n for n, s in settings.items() if not s.get("is_default")}, "only those which were changed")
    found = client.tool("get_settings", name="inflation", help=True)["settings"]
    ctx.check(found and all("inflation" in (s["name"] + s.get("text", "")).lower() for s in found) and any("help" in s for s in found), "search with explanations")


def check_script(ctx, b, client: McpClient) -> None:
    parts = ("goals", "story_book", "league_tables")
    ctx.check_eq([client.tool("get_script_info")[p]["total"] for p in parts], [0, 0, 0], "no script yet")

    def deity(name: str, *fields) -> int:
        res = b.docmd(name, 0, *fields, as_company=DEITY)
        ctx.check(res["success"], f"{name} ({res.get('error')})")
        return int(res.get("result_data") or 0)

    town = client.tool("list_towns", limit=1)["towns"][0]["id"]
    deity("CreateGoal", 0, 3, town, "Grow the town")
    deity("CreateGoal", EVERYONE, 0, 0, "Have fun")
    page = deity("CreateStoryPage", EVERYONE, "Chapter one")
    deity("CreateStoryPageElement", 0, page, 0, 0, "Once upon a time")
    table = deity("CreateLeagueTable", "Best players", "Top", "Bottom")
    info = {p: client.all_pages("get_script_info", p, part=p) for p in parts}
    ctx.check_eq({p: client.tool("get_script_info")[p][p] for p in parts}, info, "all parts at once")
    ctx.check_eq([(g["text"], g["for"] == "everyone", g["completed"], g.get("town_id")) for g in info["goals"]], [("Grow the town", False, False, town), ("Have fun", True, False, None)], "goals")
    ctx.check_eq([(p["title"], [(c["type"], c["text"]) for c in p["contents"]]) for p in info["story_book"]], [("Chapter one", [("text", "Once upon a time")])], "the story book")
    ctx.check_eq([(t["id"], t["title"], t["header"], t["footer"], t["rows"]) for t in info["league_tables"]], [(table, "Best players", "Top", "Bottom", [])], "a league table")


def check_departures(ctx, b, client: McpClient, road) -> None:
    station = road.stations[0]
    result = client.tool("list_departures", station_id=station)
    ctx.check_eq(result["vehicles_calling_here"], len(road.vehicles), "the buses which call here")
    departures = result["departures"]
    ctx.check(departures, f"departures ({result})")
    names = {client.tool("get_station", id=s)["name"] for s in road.stations}
    for d in departures:
        ctx.check(d["vehicle"]["id"] in road.vehicles and d["to"] in names, f"departure {d}")
    arrivals = client.tool("list_departures", station_id=station, arrivals=True)["departures"]
    ctx.check(all("from" in d for d in arrivals), f"{len(arrivals)} arrivals")


def run(ctx):
    port = free_port()
    config = {"game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
              "difficulty": {"industry_density": 4, "number_towns": 2, "max_no_competitors": 0, "terrain_type": 0, "quantity_sea_lakes": 0, "vehicle_breakdowns": 0},
              "economy": {"inflation": "false"},
              "locale": {"currency": "GBP"},
              "pf": {"reverse_at_signals": "false"},
              "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false"}}
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=config)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    for _ in range(10):
        b.docmd("MoneyCheat", 0, 50_000_000)
    builder = RecordingBuilder(b, log=print)
    mx = b.info()["map"]["x"]
    towns = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]

    def apart(pair) -> int:
        return sum(abs(p - q) for p, q in zip(*pair))

    pairs = sorted(((s, t) for n, s in enumerate(towns) for t in towns[n + 1:] if apart((s, t)) >= 25), key=apart)
    rail = None
    for pair in pairs[:8]:
        try:
            rail = builder.build_rail_route(*pair)
            break
        except Exception as e:  # noqa: BLE001  A pair of towns without room for a railway.
            ctx.note(f"no railway: {e}")
    client = McpClient(port)
    check_train(ctx, b, client, builder, rail)
    road = builder.build_road_route(*pairs[0], vehicles=2)
    for v in road.vehicles:
        ctx.check(b.docmd("AutofillTimetable", 0, v, True, False)["success"], "fill in the timetable")
    b.step(60 * TICKS_PER_DAY)
    check_routes(ctx, client)
    check_settings(ctx, b, client)
    check_script(ctx, b, client)
    check_departures(ctx, b, client, road)
