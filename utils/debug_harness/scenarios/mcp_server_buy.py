"""
MCP server: buying new and used vehicles. Builds depots and an airport through the MCP server and buys vehicles of each
type in them: several at once, a train with wagons, with a refit, used ones, and what cannot be bought.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_server_build import CONFIG, build, find_site, money, start  # noqa: E402
from used_vehicles import FULL_MARKET, refill_market_until  # noqa: E402


def run(ctx):
    b, client = start(ctx, {**CONFIG, "vehicle": FULL_MARKET}, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)

    x, y = find_site(b, 8, 5)
    client.tool("build_depot", x=x, y=y, type="road", direction="south-west")
    client.tool("build_depot", x=x + 2, y=y, type="train", direction="south-west")
    road = {"depot_x": x, "depot_y": y}
    rail = {"depot_x": x + 2, "depot_y": y}

    # Several road vehicles, and a refit.
    bus = client.tool("list_engines", type="road", cargo="Passengers")["engines"][0]
    result = build(ctx, client, "buy_vehicles", engine_id=bus["id"], count=3, **road)
    ctx.check_eq((result["times_done"], result["cost"], len(set(result["vehicle_ids"]))), (3, 3 * bus["price"], 3), "three buses for three times the price")
    v = client.tool("get_vehicle", id=result["vehicle_ids"][0])
    ctx.check_eq((v["model"] if "model" in v else bus["name"], v["x"], v["y"]), (bus["name"], x, y), "in the depot")
    refit = next((e for e in client.tool("list_engines", limit=200)["engines"] if e["type"] in ("road", "train") and len(set(e["refittable_to"]) - {e["cargo"]}) > 0), None)
    if refit is not None:
        cargo = next(c for c in refit["refittable_to"] if c != refit["cargo"])
        build(ctx, client, "buy_vehicles", engine_id=refit["id"], cargo=cargo, **(road if refit["type"] == "road" else rail))
    else:
        ctx.note("no road vehicle or train can be refitted")

    # A train: wagons first.
    engines = [e for e in client.tool("list_engines", type="train", limit=200)["engines"] if "Rail" in " ".join(e["rail_types"])]
    wagon = next(e for e in engines if e["wagon"] and e["cargo"] == "Coal")
    loco = next(e for e in engines if not e["wagon"] and e["capacity"] == 0)
    build(ctx, client, "buy_vehicles", engine_id=wagon["id"], count=4, **rail)
    result = build(ctx, client, "buy_vehicles", engine_id=loco["id"], **rail)
    train = client.tool("get_vehicle", id=result["vehicle_ids"][0])
    ctx.check_eq(len(train["units"]), 5, "the engine took the four wagons")

    # An aircraft in the hangar the airport tells.
    names = client.tool_error("build_airport", x=x, y=y, airport_type="?").split("can build: ")[1].split(", ")
    name, size = names[0].split(" (")
    w, h = (int(n) for n in size.removesuffix(" tiles)").split(" x "))
    ax, ay = find_site(b, w, h, [(x, y, 8, 5)])
    hangar = client.tool("build_airport", x=ax, y=ay, airport_type=name)["hangars"][0]
    plane = client.tool("list_engines", type="aircraft")["engines"][0]
    result = build(ctx, client, "buy_vehicles", engine_id=plane["id"], depot_x=hangar["x"], depot_y=hangar["y"])
    ctx.check_eq(client.tool("get_vehicle", id=result["vehicle_ids"][0])["type"], "aircraft", "an aircraft")

    # Used vehicles.
    found = refill_market_until(b, lambda _: client.tool("list_used_vehicles", type="road")["total"] > 0)
    if ctx.check(found, "used road vehicles are for sale"):
        used = client.tool("list_used_vehicles", type="road", sort_by="age", descending=True)["used_vehicles"][0]
        result = build(ctx, client, "buy_used_vehicle", id=used["id"], **road)
        ctx.check_eq(result["cost"], used["price"], "for the price of the list")
        v = client.tool("get_vehicle", id=result["vehicle_ids"][0])
        ctx.check_eq(b.obj("vehicle", v["id"], "age")["age"] // 365, used["age_years"], "with its age")
        ctx.check("any more" in (client.tool_error("buy_used_vehicle", id=used["id"], **road) or ""), "it is no longer for sale")

    # What cannot be bought.
    before = money(client)
    ctx.check("is for vehicles of the type" in (client.tool_error("buy_vehicles", engine_id=bus["id"], **rail) or ""), "not in the wrong depot")
    ctx.check("no depot" in (client.tool_error("buy_vehicles", engine_id=bus["id"], depot_x=x + 5, depot_y=y) or ""), "not without a depot")
    ctx.check("cannot carry" in (client.tool_error("buy_vehicles", engine_id=bus["id"], cargo="Coal", **road) or ""), "not for a cargo it cannot carry")
    ctx.check("no model" in (client.tool_error("buy_vehicles", engine_id=60000, **road) or ""), "not an unknown model")
    ctx.check_eq(money(client), before, "nothing was paid")

    # Money for two of five.
    b.docmd("MoneyCheat", 0, -b.obj("company", 0, "money")["money"])
    price = b.docmd("BuildVehicle", y * b.info()["map"]["x"] + x, bus["id"], False, 255, 0, test=True)["cost"]
    b.docmd("MoneyCheat", 0, 2 * price + price // 2)
    estimate = client.tool("estimate_cost", tool="buy_vehicles", arguments={"engine_id": bus["id"], "count": 5, **road})
    ctx.check(estimate["possible"] and not estimate["affordable"], f"five are too expensive ({estimate})")
    result = client.tool("buy_vehicles", engine_id=bus["id"], count=5, **road)
    ctx.check_eq((result["done"], result["times_done"], len(result["vehicle_ids"])), (False, 2, 2), f"two were bought: {result.get('error')}")
    ctx.check("cash" in result["error"].lower(), "and the reason is told")
    problems = [line for line in b.console("check_caches") if "mismatch" in line.lower()]
    ctx.check(not problems, "the caches match the map")
