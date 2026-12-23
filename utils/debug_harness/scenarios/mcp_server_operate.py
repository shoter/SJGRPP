"""
MCP server: the tools which operate vehicles. An assistant builds a bus line from nothing to the first income: orders,
starting, clones. Then orders are changed, copied and deleted, vehicles are sent to depots, refitted and sold, and the
units of trains are arranged. The results are compared with the state of the game.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_server_build import CONFIG, build, find_site, money, start  # noqa: E402

STOPPED = 1 << 1  # VehState::Stopped


def orders_of(client, vehicle: int) -> list[dict]:
    return client.tool("get_vehicle", id=vehicle)["orders"]


def run(ctx):
    b, client = start(ctx, CONFIG, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    stopped = lambda v: bool(b.obj("vehicle", v, "vehstatus")["vehstatus"] & STOPPED)  # noqa: E731

    # A bus line: road, two stops, a depot, a bus.
    x, y = find_site(b, 14, 5)
    client.tool("build_road", x=x, y=y + 1, to_x=x + 13, to_y=y + 1)
    stops = [client.tool("build_road_stop", x=x + i, y=y, type="bus", direction="south-east", separate_station=True)["station_id"] for i in (1, 12)]
    client.tool("build_depot", x=x + 6, y=y, type="road", direction="south-east")
    depot = {"depot_x": x + 6, "depot_y": y}
    bus_model = client.tool("list_engines", type="road", cargo="Passengers")["engines"][0]
    bus = client.tool("buy_vehicles", engine_id=bus_model["id"], **depot)["vehicle_ids"][0]

    # Orders.
    result = build(ctx, client, "add_orders", vehicle_id=bus, orders=[
        {"station_id": stops[0]}, {"station_id": stops[1], "unload": "transfer", "load": "none"}, {**depot, "depot_action": "service if needed"}])
    ctx.check_eq((result["number_of_orders"], result["cost"]), (3, 0), "three orders, for free")
    listed = orders_of(client, bus)
    ctx.check_eq([o.get("destination-id") for o in listed[:2]], stops, f"to the two stops ({listed})")
    build(ctx, client, "add_orders", vehicle_id=bus, position=1, orders=[{"nearest_depot": True}])
    ctx.check_eq([o["type"] for o in orders_of(client, bus)], [listed[0]["type"], listed[2]["type"], listed[1]["type"], listed[2]["type"]], "a new order in the second place")
    build(ctx, client, "delete_orders", vehicle_id=bus, order_index=1)
    ctx.check_eq(orders_of(client, bus), listed, "it is deleted again")

    build(ctx, client, "add_orders", vehicle_id=bus, position=3, orders=[{"station_id": stops[1]}, {"station_id": stops[0]}])
    ctx.check_eq([o.get("destination-id") for o in orders_of(client, bus)[3:]], [stops[1], stops[0]], "several orders at a position keep their sequence")
    for _ in range(2):
        client.tool("delete_orders", vehicle_id=bus, order_index=3)

    build(ctx, client, "edit_order", vehicle_id=bus, order_index=1, load="if available", unload="if accepted")
    plain = orders_of(client, bus)
    how = lambda order: {k: v for k, v in order.items() if not k.startswith("destination")}  # noqa: E731
    ctx.check(how(listed[1]) != how(listed[0]) == how(plain[1]), f"the second stop is an ordinary one now ({listed[1]} -> {plain[1]})")
    result = client.tool("edit_order", vehicle_id=bus, order_index=1, unload="if accepted")
    ctx.check(result["done"] and orders_of(client, bus) == plain, "setting what is already set is no error")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=2, move_to=0)
    ctx.check_eq(orders_of(client, bus), [plain[2], plain[0], plain[1]], "the depot comes first")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=0, depot_action="stop")
    ctx.check(orders_of(client, bus)[0] != plain[2], "and the bus would stop there")
    build(ctx, client, "delete_orders", vehicle_id=bus, order_index=0)

    for what, arguments in (("exactly one of", [{"station_id": stops[0], "nearest_depot": True}]), ("exactly one of", [{"load": "none"}]), ("no station", [{"station_id": 60000}]),
                            ("Only orders to stations", [{"nearest_depot": True, "load": "none"}]), ("Only orders to depots", [{"station_id": stops[0], "depot_action": "stop"}])):
        ctx.check(what in (client.tool_error("add_orders", vehicle_id=bus, orders=arguments) or ""), f"refused: {what}")
    ctx.check("first one has the index 0" in (client.tool_error("delete_orders", vehicle_id=bus, order_index=2) or ""), "no such order")
    ctx.check("Only orders to depots" in (client.tool_error("edit_order", vehicle_id=bus, order_index=0, depot_action="stop") or ""), "a station has no depot action")
    ctx.check(client.tool_error("edit_order", vehicle_id=bus, order_index=0), "nothing to change")
    ctx.check_eq(len(orders_of(client, bus)), 2, "the orders are as before")

    # Clones: shared and copied orders.
    result = build(ctx, client, "clone_vehicle", vehicle_id=bus, count=2, **depot)
    shared = result["vehicle_ids"]
    ctx.check_eq((len(shared), result["cost"]), (2, 2 * bus_model["price"]), "two clones for the price of two buses")
    copy = client.tool("clone_vehicle", vehicle_id=bus, share_orders=False, **depot)["vehicle_ids"][0]
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=0, load="full load of any cargo")
    ctx.check(orders_of(client, shared[0]) == orders_of(client, bus) != orders_of(client, copy), "a change is for the shared orders, not for the copy")
    result = build(ctx, client, "share_or_copy_orders", vehicle_ids=[copy], from_vehicle_id=bus, action="share")
    ctx.check_eq((result["shared_by_vehicles"], orders_of(client, copy)), (4, orders_of(client, bus)), "now four share them")
    build(ctx, client, "delete_orders", vehicle_id=copy, all=True)
    ctx.check_eq((orders_of(client, copy), len(orders_of(client, bus))), ([], 2), "all orders of one vehicle are deleted, the others keep theirs")
    build(ctx, client, "share_or_copy_orders", vehicle_ids=[copy], from_vehicle_id=bus, action="copy")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=0, load="if available")
    ctx.check(orders_of(client, copy) != orders_of(client, bus), "a copy is not shared")
    ctx.check("its own orders" in (client.tool_error("share_or_copy_orders", vehicle_ids=[bus], from_vehicle_id=bus, action="share") or ""), "not from itself")

    # Starting is not a toggle.
    fleet = [bus, *shared]
    result = client.tool("start_stop_vehicles", vehicle_ids=[bus], action="start")
    ctx.check(result["done"] and not stopped(bus), f"started ({result['vehicles']})")
    result = client.tool("start_stop_vehicles", vehicle_ids=fleet, action="start")
    ctx.check(result["done"] and not any(stopped(v) for v in fleet), "all are started, also the one which already was")
    ctx.check(client.tool("start_stop_vehicles", vehicle_ids=fleet, action="start")["done"] and not any(stopped(v) for v in fleet), "again: nothing changes")
    estimate = client.tool("estimate_cost", tool="start_stop_vehicles", arguments={"vehicle_ids": fleet, "action": "stop"})
    ctx.check(estimate["possible"] and not any(stopped(v) for v in fleet), "an estimate stops nothing")
    visited = set()
    for _ in range(60):
        b.step(37)
        visited |= {client.tool("get_vehicle", id=bus).get("last_station", {}).get("id")}
        if set(stops) <= visited:
            break
    ctx.check(set(stops) <= visited, f"the bus goes to both stops ({visited})")
    ctx.screenshot(b, "bus_line")

    # To the depot.
    result = client.tool("send_to_depot", vehicle_ids=fleet, action="service")
    ctx.check(result["done"], f"sent for a service ({result['vehicles']})")
    ctx.check(client.tool("send_to_depot", vehicle_ids=fleet, action="service")["done"], "sending again does not cancel it")
    to_depot = lambda v: client.tool("get_vehicle", id=v).get("destination", {}).get("type") == "depot"  # noqa: E731
    going = [v for v in fleet if to_depot(v)]
    client.tool("send_to_depot", vehicle_ids=fleet, action="cancel")
    ctx.check(going and not any(to_depot(v) for v in going), f"{len(going)} are on their way, and then cancelled")
    client.tool("send_to_depot", vehicle_ids=fleet, **depot)
    ctx.check(_until(b, lambda: all(stopped(v) for v in fleet)), "they stop in the depot")
    result = client.tool("send_to_depot", vehicle_ids=fleet)
    ctx.check(result["done"] and all(stopped(v) for v in fleet), "they are already there")

    # Selling: some in the depot, one which comes back.
    before = money(client)
    result = build(ctx, client, "sell_vehicles", vehicle_ids=shared)
    ctx.check(result["sold"] == 2 and result["cost"] < 0 and money(client) == before - result["cost"], f"two are sold ({result})")
    ctx.check("no vehicle with id" in (client.tool_error("sell_vehicles", vehicle_ids=[shared[0]]) or ""), "they are gone")
    client.tool("start_stop_vehicles", vehicle_ids=[bus], action="start")
    b.step(60)
    error = client.tool_error("sell_vehicles", vehicle_ids=[copy, bus])
    ctx.check(error is None, f"a list of which only the first can be sold is no error: {error}")
    ctx.check("no vehicle" in (client.tool_error("get_vehicle", id=copy) or "no vehicle") and client.tool("get_vehicle", id=bus)["id"] == bus, "the one in the depot is sold, the other one drives on")
    client.tool("send_to_depot", vehicle_ids=[bus], action="sell")
    ctx.check(_until(b, lambda: str(bus) not in map(str, b.objs("vehicle"))), "sold on arrival")

    # Trains.
    tx, ty = find_site(b, 3, 3, [(x, y, 14, 5)])
    client.tool("build_depot", x=tx, y=ty, type="train", direction="south-west")
    rail = {"depot_x": tx, "depot_y": ty}
    engines = [e for e in client.tool("list_engines", type="train", limit=200)["engines"] if "Rail" in " ".join(e["rail_types"])]
    wagon = next(e for e in engines if e["wagon"] and e["cargo"] == "Coal")
    loco = next(e for e in engines if not e["wagon"] and e["capacity"] == 0)
    train = client.tool("buy_vehicles", engine_id=loco["id"], **rail)["vehicle_ids"][0]
    wagons = client.tool("buy_vehicles", engine_id=wagon["id"], count=3, **rail)["vehicle_ids"]
    units = lambda v: [u["id"] for u in client.tool("get_vehicle", id=v)["units"]]  # noqa: E731
    for w in wagons:
        if w not in units(train):
            build(ctx, client, "arrange_train", unit_id=w, after_unit_id=units(train)[-1])
    ctx.check_eq(units(train), [train, *wagons], "the wagons are behind the engine")
    result = build(ctx, client, "arrange_train", unit_id=wagons[2], after_unit_id=train)
    ctx.check_eq((result["train"]["units"], units(train)), ([train, wagons[2], wagons[0], wagons[1]],) * 2, "the last wagon is the first one now")
    second = client.tool("buy_vehicles", engine_id=loco["id"], use_free_wagons=False, **rail)["vehicle_ids"][0]
    result = build(ctx, client, "arrange_train", unit_id=wagons[0], after_unit_id=second, with_following_units=True)
    ctx.check_eq((units(train), units(second), result["old_train"]["units"]), ([train, wagons[2]], [second, wagons[0], wagons[1]], [train, wagons[2]]), "two wagons go to another train")
    ctx.check("is a part of" in (client.tool_error("sell_vehicles", vehicle_ids=[wagons[0]]) or ""), "a wagon does not sell its train")
    ctx.check("whole vehicle" in (client.tool_error("start_stop_vehicles", vehicle_ids=[wagons[0]], action="start") or ""), "a wagon cannot be started")
    build(ctx, client, "sell_vehicles", vehicle_ids=[wagons[0]], only_these_units=True)
    ctx.check_eq(units(second), [second, wagons[1]], "only that wagon is sold")
    build(ctx, client, "sell_vehicles", vehicle_ids=[second])
    ctx.check("no vehicle with id" in (client.tool_error("start_stop_vehicles", vehicle_ids=[second], action="stop") or ""), "a train is sold with its wagon")

    # Refit.
    refit = next((e for e in client.tool("list_engines", limit=200)["engines"] if e["type"] in ("road", "train") and not e["wagon"] and set(e["refittable_to"]) - {e["cargo"]}), None)
    if refit is None:
        ctx.note("no road vehicle or train can be refitted")
    else:
        cargo = next(c for c in refit["refittable_to"] if c != refit["cargo"])
        v = client.tool("buy_vehicles", engine_id=refit["id"], **(depot if refit["type"] == "road" else rail))["vehicle_ids"][0]
        result = build(ctx, client, "refit_vehicles", vehicle_ids=[v], cargo=cargo)
        ctx.check(result["vehicles"][0]["capacity"] > 0 and any(u.get("cargo") == cargo for u in client.tool("get_vehicle", id=v)["units"]), f"refitted to {cargo}")
    ctx.check("can carry" in (client.tool_error("refit_vehicles", vehicle_ids=[train], cargo="Passengers") or ""), "a coal train cannot carry passengers")

    # Vehicles of others and lists.
    ctx.check("twice" in (client.tool_error("start_stop_vehicles", vehicle_ids=[train, train], action="stop") or ""), "not twice in a list")
    ctx.check("must be a list" in (client.tool_error("start_stop_vehicles", vehicle_ids=train, action="stop") or ""), "a list is needed")
    problems = [line for line in b.console("check_caches") if "mismatch" in line.lower()]
    ctx.check(not problems, "the caches match the map")


def _until(b, condition, days: int = 80) -> bool:
    """Run the game until something is true."""
    for _ in range(days):
        if condition():
            return True
        b.step(37)
    return condition()
