"""
MCP server: conditional orders and everything else orders can have. Each condition is set through the MCP server and read
back in the same form, buses really follow counters and conditions, and the details of orders, whole lists of orders and
destinations are changed.
"""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import vehicle_list as vl  # noqa: E402
from custom_colour import widget  # noqa: E402
from mcp_server_build import CONFIG, build, bus_line, find_site, open_group_list, start  # noqa: E402

TRAIN, ROAD = 0, 1


def create_slot(b, client, vehicles: int, name: str, group: int = 0xFFFF) -> int:
    b.docmd_hex("CreateTraceRestrictSlot", 0, struct.pack("<BH", vehicles, group) + name.encode() + b"\0" + bytes([1, 0]))
    return client.tool("list_slots", name=name)["slots"][0]["id"]


def create_counter(b, client, name: str) -> int:
    b.docmd_hex("CreateTraceRestrictCounter", 0, name.encode() + b"\0\0")
    return client.tool("list_counters", name=name)["counters"][0]["id"]


def show_orders(ctx, b, label: str) -> None:
    """A picture of the orders of the first road vehicle in the list."""
    cls, number = open_group_list(b, "ROADVEHS")
    rows = next(w for w in b.widgets(cls, number)["widgets"] if w["index"] == vl.gl_widget("WID_GL_LIST_VEHICLE"))
    b.click(rows["x"] + rows["width"] // 2, rows["y"] + 12)
    b.wait_frames(3)
    b.close_window(cls, number)
    shown = b.find_windows("VehicleView")[0]["number"]
    b.click_widget("VehicleView", shown, widget("vehicle_widget.h", "enum VehicleViewWidgets", "WID_VV_SHOW_ORDERS"))
    b.wait_frames(5)
    ctx.screenshot(b, label)
    b.close_window("VehicleOrders", shown)
    b.close_window("VehicleView", shown)


def run(ctx):
    config = {**CONFIG, "difficulty": {**CONFIG["difficulty"], "vehicle_breakdowns": 0}, "vehicle": {"road_vehicle_queueing": "true"}}
    b, client = start(ctx, config, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    x, y = find_site(b, 14, 5)
    stops, depot = bus_line(client, x, y)
    third = client.tool("build_road_stop", x=x + 9, y=y, type="bus", direction="south-east", separate_station=True)["station_id"]
    model = client.tool("list_engines", type="road", cargo="Passengers")["engines"][0]
    bus, other, single = client.tool("buy_vehicles", engine_id=model["id"], count=3, **depot)["vehicle_ids"]
    # Without the labels of jumps, which are random each time.
    orders = lambda v=bus: [{k: o[k] for k in o if k not in ("jump-from", "jump-to")} for o in client.tool("get_vehicle", id=v)["orders"]]  # noqa: E731
    refused = lambda what, tool, **arguments: ctx.check(what in (client.tool_error(tool, **arguments) or ""), f"{tool} refused: {what} ({client.tool_error(tool, **arguments)})")  # noqa: E731

    b.docmd("CreateTraceRestrictSlotGroup", 0, ROAD, 0xFFFF, "Buses")
    probe = create_slot(b, client, ROAD, "Bay", 0)
    group = client.tool("list_slots", name="Bay")["slots"][0]["slot_group_id"]
    train_slot = create_slot(b, client, TRAIN, "Junction")
    counter = create_counter(b, client, "Rounds")

    # New orders of all kinds in one call. The targets of jumps are places in the finished list.
    always = {"variable": "always"}
    result = build(ctx, client, "add_orders", vehicle_id=bus, orders=[
        {"station_id": stops[0]}, {"counter_id": counter, "counter_action": "increase", "counter_value": 1},
        {"condition": {"variable": "counter", "counter_id": counter, "compare": ">=", "value": 3}, "jump_to": 4, "colour": "red"},
        {"station_id": stops[1]}, {"slot_id": probe, "slot_action": "try to acquire"}, {"station_id": third},
        {"slot_id": probe, "slot_action": "release"}, {"release_slot_group_id": group}, {"label": "Départ"}, {"show_via_id": third}, {"hide_via_id": third}])
    ctx.check_eq(result["number_of_orders"], 11, "all orders are there")
    listed = orders()
    ctx.check_eq([o["type"] for o in listed], ["go-to-station", "counter", "conditional", "go-to-station", "slot", "go-to-station", "slot", "slot-group", "label", "label", "label"], "their kinds")
    ctx.check_eq((listed[1]["counter-id"], listed[1]["counter-value"], listed[4]["slot-id"], listed[7]["slot-group-id"], listed[8]["label-text"]), (counter, 1, probe, group, "Départ"), "and what they are about")
    ctx.check_eq((listed[2]["jump_to_index"], listed[2]["condition"], listed[2]["colour"]), (4, {"variable": "counter", "counter_id": counter, "compare": ">=", "value": 3}, "red"), "the conditional order")
    show_orders(ctx, b, "conditional_orders")

    # The bus skips the second stop from the third round on.
    client.tool("start_stop_vehicles", vehicle_ids=[bus], action="start")
    visited = []
    for _ in range(600):
        b.step(20)
        last = client.tool("get_vehicle", id=bus).get("last_station", {}).get("id")
        if last is not None and visited[-1:] != [last]:
            visited.append(last)
        if len(visited) >= 11:
            break
    ctx.check_eq(visited[:11], [stops[0], stops[1], third] * 2 + [stops[0], third] * 2 + [stops[0]], "the bus follows the counter and the condition")
    ctx.check(client.tool("list_counters")["counters"][0]["value"] in (4, 5), "the orders have changed the counter")
    client.tool("send_to_depot", vehicle_ids=[bus])
    client.tool("delete_orders", vehicle_id=bus, all=True)

    # Inserted in the middle: the targets are places in the finished list, and other jumps still go to the same orders.
    client.tool("add_orders", vehicle_id=bus, orders=[{"station_id": stops[0]}, {"condition": always, "jump_to": 2}, {"station_id": stops[1]}])
    client.tool("add_orders", vehicle_id=bus, position=1, orders=[{"condition": always, "jump_to": 4}, {"label": "a"}, {"condition": always, "jump_to": 2}])
    ctx.check_eq([o.get("jump_to_index") for o in orders()], [None, 4, None, 2, 5, None], "targets of jumps")
    ctx.check_eq([o.get("label-text", o.get("destination-id")) for o in orders()], [stops[0], None, "a", None, None, stops[1]], "in the right sequence")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=4, jump_to=0)
    ctx.check_eq(orders()[4]["jump_to_index"], 0, "another target")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=4, condition={"variable": "load_percent", "compare": "<", "value": 50}, move_to=1)
    ctx.check_eq((orders()[1]["condition"], orders()[1]["jump_to_index"]), ({"variable": "load_percent", "compare": "<", "value": 50}, 0), "changed and moved in one call")

    # Every condition, one after the other in the same order: nothing of the one before is left.
    client.tool("create_dispatch_schedule", vehicle_id=bus, enable=False)
    station, via = {"station_id": stops[0]}, {"via_station_id": stops[1]}
    conditions = [{"variable": v, "compare": c, "value": n} for v, c, n in (
        ("load_percent", ">", 99), ("reliability_percent", "<=", 40), ("max_reliability_percent", "!=", 0), ("max_speed", ">=", 56), ("age_years", "==", 12), ("remaining_years", "<", 2),
        ("clock_minute", "<", 30), ("clock_hour", ">=", 23), ("clock_time", "<", 1430), ("day_of_month", "==", 31), ("month", ">", 6), ("late_ticks", ">", 5000), ("early_ticks", "<=", 60000))]
    conditions += [{"variable": "cargo_load_percent", "compare": "==", "value": 100, "cargo": "Mail"}, {"variable": "percent_of_times", "value": 25},
                   {"variable": "cargo_waiting", "is": False, "cargo": "Passengers", **station}, {"variable": "cargo_accepted", "is": True, "cargo": "Mail", **station},
                   {"variable": "cargo_waiting_amount", "compare": ">", "value": 40000, "cargo": "Mail", **station, **via}, {"variable": "cargo_waiting_amount", "compare": "<", "value": 7, "cargo": "Passengers", **station},
                   {"variable": "cargo_waiting_percent_of_capacity", "compare": ">=", "value": 150, "cargo": "Passengers", **station, **via, "after_refit": True},
                   {"variable": "cargo_waiting_percent_of_capacity", "compare": "<", "value": 50, "cargo": "Passengers", **station, "after_refit": False},
                   {"variable": "needs_service", "is": True}, {"variable": "in_slot_group", "is": False, "slot_group_id": group}, {"variable": "counter", "compare": "!=", "value": 65535, "counter_id": counter}, always]
    conditions += [{"variable": v, "is": i, "slot_id": probe} for v in ("slot_full", "slot_empty", "in_slot", "in_slot_or_acquires_it") for i in (True, False)]
    conditions += [{"variable": "slot_full", "is": True, "slot_id": train_slot}]
    conditions += [{"variable": v, "is": i, "schedule_index": 0, "departure": d, **n} for v, i, d, n in (
        ("departure_is_first", True, "next", {}), ("departure_is_last", False, "last", {}), ("departure_has_tag", True, "of this vehicle", {"value": 4}),
        ("departure_has_route", True, "next", {"value": 9}), ("departure_has_tag", False, "last", {"value": 1}))]
    wrong = []
    for condition in conditions:
        client.tool("edit_order", vehicle_id=bus, order_index=1, condition=condition)
        read = orders()[1]["condition"]
        if read != condition:
            wrong.append((condition, read))
    ctx.check(not wrong, f"{len(conditions)} conditions are read as they were set {wrong or ''}")
    wrong = []
    client.tool("delete_orders", vehicle_id=single, all=True) if orders(single) else None
    simple = [c for c in conditions if "schedule_index" not in c]
    client.tool("add_orders", vehicle_id=single, orders=[{"station_id": stops[0]}, *({"condition": c, "jump_to": 0} for c in simple)])
    ctx.check_eq([o["condition"] for o in orders(single)[1:]], simple, "the same in new orders")
    names = {n for t in client.rpc("tools/list")["tools"] if t["name"] == "add_orders" for n in t["inputSchema"]["properties"]["orders"]["items"]["properties"]["condition"]["properties"]["variable"]["enum"]}
    ctx.check_eq(names - {c["variable"] for c in conditions}, {"free_platforms", "driving_backwards"}, "all conditions but those for trains were tried")

    before = orders()
    for what, condition in (("needs 'value'", {"variable": "load_percent", "compare": "<"}), ("has no 'cargo'", {"variable": "always", "cargo": "Mail"}), ("from 0 to 100", {"variable": "load_percent", "compare": "<", "value": 101}),
                            ("Only trains", {"variable": "driving_backwards"}), ("is for vehicles of the type 'train'", {"variable": "in_slot", "slot_id": train_slot}), ("no slot with id", {"variable": "slot_full", "slot_id": 999}),
                            ("no counter with id", {"variable": "counter", "compare": "<", "value": 1, "counter_id": 999}), ("can only be compared", {"variable": "late_ticks", "compare": "==", "value": 1}),
                            ("hours * 100", {"variable": "clock_time", "compare": "<", "value": 1275}), ("another station", {"variable": "cargo_waiting_amount", "compare": "<", "value": 1, "cargo": "Mail", **station, "via_station_id": stops[0]}),
                            ("has 1 dispatch schedules", {"variable": "departure_is_first", "schedule_index": 1}), ("must be one of", {"variable": "weather"}), ("'condition.variable' is missing", {"value": 1})):
        refused(what, "edit_order", vehicle_id=bus, order_index=1, condition=condition)
    for what, order in (("needs 'jump_to'", {"condition": always}), ("cannot jump to itself", {"condition": always, "jump_to": len(before)}), ("at most", {"condition": always, "jump_to": 60}), ("exactly one of", {"condition": always, "station_id": stops[0]}),
                        ("needs 'slot_action'", {"slot_id": probe}), ("needs 'counter_action'", {"counter_id": counter}), ("at most 63 bytes", {"label": "x" * 64}), ("Only trains", {"station_id": stops[0], "platform_position": "middle"}),
                        ("does not stop", {"station_id": stops[0], "stop_here": False, "load": "none"}), ("Only conditional orders", {"station_id": stops[0], "jump_to": 0}), ("cannot be 'full load of any", {"station_id": stops[0], "load": "full load of any cargo", "load_by_cargo": [{"cargo": "Mail", "load": "none"}]})):
        refused(what, "add_orders", vehicle_id=bus, orders=[order])
    refused("Only conditional orders", "edit_order", vehicle_id=bus, order_index=0, jump_to=1)
    ctx.check_eq(orders(), before, "nothing was changed by what was refused")

    # The time of a jump.
    build(ctx, client, "edit_timetable", vehicle_id=bus, orders=[{"order_index": 1, "jump_ticks": 300}])
    ctx.check_eq(orders()[1]["jump-taken-travel-time"], 300, "a conditional order has a time for the jump")
    refused("only has 'jump_ticks'", "edit_timetable", vehicle_id=bus, orders=[{"order_index": 1, "wait_ticks": 1}])
    refused("only conditional orders", "edit_timetable", vehicle_id=bus, orders=[{"order_index": 0, "jump_ticks": 1}])

    # Details of orders to stations.
    client.tool("delete_orders", vehicle_id=bus, all=True)
    client.tool("add_orders", vehicle_id=bus, orders=[
        {"station_id": stops[0], "load": "full load of all cargoes", "load_by_cargo": [{"cargo": "Mail", "load": "none", "unload": "transfer"}], "travel_direction": "south-east", "car_ferry": "board"},
        {"station_id": stops[1], "stop_here": False, "non_stop": True}, {"station_id": third}])
    cargoes = {c["name"]: str(c["id"]) for c in client.tool("list_cargoes")["cargoes"]}
    first, second, last = orders()
    rules = first["load-by-cargo-type"]
    ctx.check(rules[cargoes["Mail"]] == {"load": "no-load", "unload": "transfer"} and rules[cargoes["Passengers"]].keys() == {"load"} and "load" not in first, f"rules for mail, a full load for the others ({rules})")
    ctx.check(first["stop-direction"] and "board" in first["car_ferry"], f"direction and ferry ({first})")
    ctx.check(second["stopping-pattern"] != last.get("stopping-pattern"), f"the second station is only passed ({second})")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=0, load_by_cargo=[{"cargo": "Passengers", "load": "if available"}], car_ferry="none", travel_direction="any")
    first = orders()[0]
    ctx.check(cargoes["Passengers"] not in first["load-by-cargo-type"] and first["load-by-cargo-type"][cargoes["Mail"]] == rules[cargoes["Mail"]] and {"car_ferry", "stop-direction"}.isdisjoint(first), f"only this rule is changed ({first})")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=0, load="none", unload="unload all", colour="light blue")
    first = orders()[0]
    ctx.check_eq((first["load"], first["unload"], "load-by-cargo-type" in first, first["colour"]), ("no-load", "unload", False, "light-blue"), "one rule for all again")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=1, stop_here=True, load="full load of any cargo", load_by_cargo=[{"cargo": "Mail", "unload": "none"}])
    second = orders()[1]
    ctx.check(second["load"] == "full-load-any" and second["load-by-cargo-type"] == {cargoes["Mail"]: {"unload": "no-unload"}}, f"stops, with rules ({second})")
    build(ctx, client, "edit_order", vehicle_id=bus, order_index=0, colour="default", load="if available", unload="if accepted")
    ctx.check({"colour", "load", "unload"}.isdisjoint(orders()[0]), "back to the default")
    client.tool("add_orders", vehicle_id=bus, orders=[{"label": "old"}])
    client.tool("edit_order", vehicle_id=bus, order_index=3, label="new")
    ctx.check_eq(orders()[3]["label-text"], "new", "another text")
    client.tool("delete_orders", vehicle_id=bus, order_index=3)

    # Whole lists.
    ids = lambda v=bus: [o.get("destination-id") for o in orders(v)]  # noqa: E731
    build(ctx, client, "edit_order_list", vehicle_id=bus, action="reverse", route_colour="red")
    ctx.check_eq(ids(), [third, stops[1], stops[0]], "reversed")
    build(ctx, client, "edit_order_list", vehicle_id=bus, action="append reversed")
    ctx.check_eq(ids(), [third, stops[1], stops[0], stops[1]], "with the way back")
    build(ctx, client, "edit_order_list", vehicle_id=bus, action="duplicate", order_index=1)
    ctx.check_eq((ids(), orders()[1]["load"], orders()[2]["load"]), ([third, stops[1], stops[1], stops[0], stops[1]], "full-load-any", "full-load-any"), "an order is there twice")
    refused("'order_index' is needed", "edit_order_list", vehicle_id=bus, action="duplicate")
    refused("at least one of", "edit_order_list", vehicle_id=bus)
    client.tool("share_or_copy_orders", vehicle_ids=[other], from_vehicle_id=bus, action="share")
    refused("shares its orders", "share_or_copy_orders", vehicle_ids=[other], from_vehicle_id=bus, action="insert")
    build(ctx, client, "share_or_copy_orders", vehicle_ids=[other], from_vehicle_id=bus, action="copy")
    client.tool("delete_orders", vehicle_id=other, order_index=0)
    ctx.check_eq((len(ids()), len(ids(other))), (5, 4), "not shared any more, with the orders kept")
    client.tool("delete_orders", vehicle_id=single, all=True)
    client.tool("add_orders", vehicle_id=single, orders=[{"station_id": stops[0]}, {"condition": always, "jump_to": 0}])
    build(ctx, client, "share_or_copy_orders", vehicle_ids=[other], from_vehicle_id=single, action="insert", position=1)
    ctx.check_eq((ids(other), orders(other)[2]["jump_to_index"]), ([stops[1], stops[0], None, stops[1], stops[0], stops[1]], 1), "the orders of another bus in the middle, with the jump among them")
    build(ctx, client, "skip_to_order", vehicle_id=other, order_index=3)
    ctx.check_eq((client.tool("get_vehicle", id=other)["current_order_index"], client.tool("skip_to_order", vehicle_id=other, order_index=3)["done"]), (3, True), "skipped, and again is no error")

    # Another destination for all: many orders, so that the list has to grow in memory while it is changed.
    client.tool("add_orders", vehicle_id=other, orders=[{"station_id": stops[1], "load": "none"}] * 40)
    jump = orders(other)[2]
    counts = {v: ids(v).count(stops[1]) for v in (bus, other)}
    old = {v: orders(v) for v in (bus, other)}
    result = build(ctx, client, "replace_destination", type="road", from_station_id=stops[1], to_station_id=third)
    ctx.check_eq(result["vehicles_changed"], 2, "two buses go to another stop")
    for v in (bus, other):
        ctx.check(stops[1] not in ids(v) and ids(v).count(third) >= counts[v] and [o.get("load") for o in orders(v)] == [o.get("load") for o in old[v]], f"bus {v}: {counts[v]} orders have the new destination, and load as before")
    ctx.check_eq(orders(other)[2]["jump_to_index"], jump["jump_to_index"], "the jump still goes to the same order")
    refused("No vehicle", "replace_destination", type="road", from_station_id=stops[1], to_station_id=third)
    refused("not for vehicles", "replace_destination", type="train", from_station_id=stops[0], to_station_id=third)
    refused("both waypoints", "replace_destination", type="road", from_station_id=stops[0], to_depot_x=depot["depot_x"], to_depot_y=depot["depot_y"])

    refused("cannot be refitted at a station", "add_orders", vehicle_id=bus, orders=[{"station_id": third, "refit_to": "any available"}])
    refused("can carry", "add_orders", vehicle_id=bus, orders=[{**depot, "refit_to": "Coal"}])
    ctx.check(not [line for line in b.console("check_caches") if "mismatch" in line.lower()], "the caches match")
