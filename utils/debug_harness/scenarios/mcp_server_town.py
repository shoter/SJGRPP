"""
MCP server: paying the authorities of towns, and renaming. The costs are compared with the prices which get_town tells, and
the effects with the state of the game.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_server_build import CONFIG, build, bus_line, find_site, start  # noqa: E402

BRIBE_DISCOVERED = "bribe_discovered"


def run(ctx):
    b, client = start(ctx, CONFIG, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    town = client.tool("list_towns")["towns"][0]["id"]
    get = lambda: client.tool("get_town", id=town)  # noqa: E731
    actions = lambda: {a["action"]: a for a in get()["actions_for_own_company"]}  # noqa: E731

    # Every action costs what get_town says.
    for name in ("small_advertising_campaign", "medium_advertising_campaign", "large_advertising_campaign", "statue", "fund_new_buildings"):
        price = actions()[name]
        ctx.check(price["available_now"], f"{name} is possible")
        result = build(ctx, client, "pay_town", town_id=town, action=name)
        ctx.check_eq(result["cost"], price["price"], f"{name}: the price of get_town")
    ctx.check(get()["months_of_funded_growth_left"] > 0, "the town grows")
    error = client.tool_error("pay_town", town_id=town, action="statue")
    ctx.check("not possible now" in (error or "") and "small_advertising_campaign" in error, f"only one statue ({error})")
    ctx.check(client.tool_error("estimate_cost", tool="pay_town", arguments={"town_id": town, "action": "statue"}), "an estimate says so too")
    ctx.check("no town" in (client.tool_error("pay_town", town_id=5000, action="bribe") or ""), "no such town")

    # Bribes, until one is discovered (1 of 14) or the rating cannot get better.
    outcomes = []
    for _ in range(12):
        if not actions()["bribe"]["available_now"]:
            break
        result = client.tool("pay_town", town_id=town, action="bribe")
        better = result["rating"]["now"] >= result["rating"]["before"]
        ctx.check(result["done"] and better != result[BRIBE_DISCOVERED], f"a bribe: {result['rating']}, discovered: {result[BRIBE_DISCOVERED]}")
        outcomes.append(result[BRIBE_DISCOVERED])
        b.step(1)
    ctx.check(outcomes, f"{len(outcomes)} bribes")
    error = client.tool_error("pay_town", town_id=town, action="bribe")
    if outcomes[-1]:
        ctx.check("a bribe was discovered" in (error or ""), f"the authority is angry: {error}")

    # Names.
    x, y = find_site(b, 14, 5)
    stops, depot = bus_line(client, x, y)
    model = client.tool("list_engines", type="road", cargo="Passengers")["engines"][0]
    bus = client.tool("buy_vehicles", engine_id=model["id"], **depot)["vehicle_ids"][0]
    group = client.tool("create_group", vehicle_ids=[bus])["group"]["id"]
    depot_id = client.tool("get_tile", x=depot["depot_x"], y=depot["depot_y"])["depot_id"]
    own = client.tool("get_game_info")["own_company"]["id"]
    names = {
        "vehicle": (bus, lambda: client.tool("get_vehicle", id=bus)["name"]), "group": (group, lambda: client.tool("list_groups")["groups"][0]["name"]),
        "station": (stops[0], lambda: client.tool("get_station", id=stops[0])["name"]), "depot": (depot_id, None), "town": (town, lambda: get()["name"]),
        "company": (None, lambda: client.tool("get_company", company=own)["name"]), "president": (None, None),
    }
    for what, (number, read) in names.items():
        arguments = {"what": what, **({} if number is None else {"id": number})}
        before = read() if read else None
        result = build(ctx, client, "rename", name=f"Żółty {what}", **arguments)
        ctx.check(f"Żółty {what}" in result["name"] and (read is None or f"Żółty {what}" in read()), f"{what}: {result['name']}")
        if what not in ("company", "president"):
            result = build(ctx, client, "rename", name="", **arguments)
            ctx.check(what not in result["name"] and (read is None or read() == before), f"{what}: the old name is back ({result['name']})")
    client.tool("rename", what="station", id=stops[0], name="Central")
    ctx.check("unique" in (client.tool_error("rename", what="station", id=stops[1], name="Central") or "").lower(), "names of stations are unique")
    for text, arguments in (("no station", {"what": "station", "id": 60000}), ("no vehicle", {"what": "vehicle", "id": 60000}), ("'id' is missing", {"what": "town"}), ("have no 'id'", {"what": "company", "id": 0}),
                            ("no depot with id", {"what": "depot", "id": 70000})):
        error = client.tool_error("rename", name="x", **arguments)
        ctx.check(text in (error or ""), f"rename refused: {error}")
    ctx.check("at most 31" in (client.tool_error("rename", what="town", id=town, name="n" * 40) or ""), "a name can be too long")
    ctx.screenshot(b, "statue_and_names")
