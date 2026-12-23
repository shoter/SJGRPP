"""
MCP server: timetables and scheduled dispatch. Times are set, measured and cleared through the MCP server, and buses really
leave a stop at the departures of a schedule.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import vehicle_list as vl  # noqa: E402
from custom_colour import widget  # noqa: E402
from mcp_server_build import CONFIG, build, bus_line, find_site, open_group_list, start  # noqa: E402

TICKS = 50  # per minute


def run(ctx):
    config = {**CONFIG, "difficulty": {**CONFIG["difficulty"], "vehicle_breakdowns": 0}}
    b, client = start(ctx, config, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    ctx.check_eq(client.tool("get_game_info")["time"]["timetable_unit"], "day", "the timetable is in days by default")
    b.console("setting game_time.time_in_minutes 1")
    b.console(f"setting game_time.ticks_per_minute {TICKS}")
    time = client.tool("get_game_info")["time"]
    ctx.check_eq((time["timetable_unit"], time["ticks_per_timetable_unit"]), ("minute", TICKS), f"the unit of the timetable ({time})")
    x, y = find_site(b, 14, 5)
    stops, depot = bus_line(client, x, y)
    model = client.tool("list_engines", type="road", cargo="Passengers")["engines"][0]
    bus, other = client.tool("buy_vehicles", engine_id=model["id"], count=2, **depot)["vehicle_ids"]
    ctx.check("has no orders" in (client.tool_error("control_timetable", vehicle_id=bus, automate=True) or ""), "orders come first")
    client.tool("add_orders", vehicle_id=bus, orders=[{"station_id": s} for s in stops])
    client.tool("share_or_copy_orders", vehicle_ids=[other], from_vehicle_id=bus, action="share")
    vehicle = lambda v=bus: client.tool("get_vehicle", id=v)  # noqa: E731
    orders = lambda: vehicle()["orders"]  # noqa: E731
    client.tool("control_timetable", vehicle_id=bus, automate=False, keep_vehicles_apart=False, scheduled_dispatch=False)

    # Times.
    result = build(ctx, client, "edit_timetable", vehicle_id=bus, orders=[
        {"order_index": 0, "travel_ticks": 800, "wait_ticks": 100}, {"order_index": 1, "travel_ticks": 700, "wait_ticks": 150, "keep_wait_time": True, "leave": "as soon as possible", "max_speed": 40}])
    ctx.check_eq((result["timetable_complete"], result["duration_ticks"], result["vehicles_with_these_orders"]), (True, 1750, 2), "a complete timetable")
    first, second = orders()
    ctx.check_eq([(o["travel-time"], o["wait-time"]) for o in (first, second)], [(800, 100), (700, 150)], "the times of the orders")
    ctx.check(second["wait-fixed"] and "wait-fixed" not in first and abs(second["max-speed"] - 40) <= 1 and "max-speed" not in first, f"only the second order has the other settings ({second})")
    build(ctx, client, "edit_timetable", vehicle_id=bus, orders=[{"order_index": 1, "wait_ticks": -1, "max_speed": 0, "leave": "when timetabled", "keep_wait_time": False}])
    ctx.check({"wait-time", "max-speed", "wait-fixed", "timetable-leave-type"}.isdisjoint(orders()[1]), f"and they are cleared again ({orders()[1]})")
    ctx.check(not vehicle()["timetable"]["complete"], "the timetable is not complete any more")
    for what, arguments in (("give at least one", [{"order_index": 0}]), ("first one has the index 0", [{"order_index": 9, "wait_ticks": 1}])):
        ctx.check(what in (client.tool_error("edit_timetable", vehicle_id=bus, orders=arguments) or ""), f"refused: {what}")

    # Starting, automation.
    error = client.tool_error("control_timetable", vehicle_id=bus, start_in_ticks=0, all_sharing_vehicles=True)
    ctx.check("start_in_ticks" in (error or ""), f"an incomplete timetable cannot be started for all ({error})")
    client.tool("edit_timetable", vehicle_id=bus, orders=[{"order_index": 1, "wait_ticks": 250}])
    build(ctx, client, "control_timetable", vehicle_id=bus, start_in_ticks=1000, all_sharing_vehicles=True)
    starts = sorted(vehicle(v)["timetable"]["starts_in_ticks"] for v in (bus, other))
    ctx.check(990 <= starts[0] <= 1000 and starts[1] - starts[0] == 925, f"the starts are spread over the round of 1850 ticks ({starts})")
    result = build(ctx, client, "control_timetable", vehicle_id=bus, automate=True, keep_vehicles_apart=True)
    ctx.check(result["automated"] and result["keep_vehicles_apart"] and vehicle(other)["timetable"]["automated"], "automated, for both vehicles")
    ctx.check("note" in client.tool("edit_timetable", vehicle_id=bus, orders=[{"order_index": 0, "wait_ticks": 100}]), "a warning that the time will be changed")
    ctx.check("autofill" in (client.tool_error("control_timetable", vehicle_id=bus, autofill=True) or ""), "no autofill of an automated timetable")
    ctx.check("cannot both be on" in (client.tool_error("control_timetable", vehicle_id=bus, scheduled_dispatch=True) or ""), "not spread in two ways")
    ctx.check("keep_vehicles_apart" in (client.tool_error("create_dispatch_schedule", vehicle_id=bus) or ""), "nor by a new schedule")
    result = build(ctx, client, "control_timetable", vehicle_id=bus, keep_vehicles_apart=False, scheduled_dispatch=True)
    ctx.check(result["scheduled_dispatch"] and not result["keep_vehicles_apart"], "from one to the other in a single call")
    build(ctx, client, "control_timetable", vehicle_id=bus, automate=False, scheduled_dispatch=False, clear_times=True)
    ctx.check(all("travel-time" not in o and "wait-time" not in o for o in orders()), "all times are cleared")
    build(ctx, client, "control_timetable", vehicle_id=bus, autofill=True)
    client.tool("start_stop_vehicles", vehicle_ids=[bus], action="start")
    for _ in range(100):
        b.step(74)
        if vehicle()["timetable"]["complete"]:
            break
    ctx.check(vehicle()["timetable"]["complete"], f"the bus measured its times ({[o.get('travel-time') for o in orders()]})")
    client.tool("control_timetable", vehicle_id=bus, autofill=False, forget_lateness=True, all_sharing_vehicles=True)

    # A schedule, for orders without any times.
    client.tool("control_timetable", vehicle_id=bus, clear_times=True)
    ctx.check("wait-time" not in orders()[0], "the first order has no wait time")
    day = 24 * 60 * TICKS
    result = build(ctx, client, "create_dispatch_schedule", vehicle_id=bus, enable=False)
    ctx.check_eq((result["schedule"]["duration_ticks"], result["schedule"]["started_at_clock"], result["scheduled_dispatch"]), (day, "00:00", False), "by default a day from midnight")
    ctx.check("note" in result, "it says that no order uses it")
    period = 1000
    result = build(ctx, client, "create_dispatch_schedule", vehicle_id=bus, name="Every 20 minutes", duration_ticks=3 * period, start_in_ticks=0, every_ticks=period, first_departure=100, departures=[150], order_index=0)
    schedule = result["schedule"]
    ctx.check_eq((schedule["schedule_index"], schedule["departures"], schedule["used_by_order_index"], result["scheduled_dispatch"]), (1, [100, 150, 1100, 2100], 0, True), "regular and single departures, used by the first order")
    listed = vehicle()
    ctx.check_eq((listed["dispatch_schedules"][1]["slots"], listed["orders"][0]["schedule-index"]), (schedule["departures"], 1), "get_vehicle shows the same")
    build(ctx, client, "delete_dispatch_schedule", vehicle_id=bus, schedule_index=0)
    ctx.check_eq(orders()[0]["schedule-index"], 0, "the other schedule moves up")
    cls, number = open_group_list(b, "ROADVEHS")
    panel = b.widgets(cls, number)
    rows = next(w for w in panel["widgets"] if w["index"] == vl.gl_widget("WID_GL_LIST_VEHICLE"))
    b.click(rows["x"] + rows["width"] // 2, rows["y"] + 12)
    b.wait_frames(3)
    b.close_window(cls, number)
    shown = b.find_windows("VehicleView")[0]["number"]
    b.click_widget("VehicleView", shown, widget("vehicle_widget.h", "enum VehicleViewWidgets", "WID_VV_SHOW_ORDERS"), "shift")
    b.wait_frames(5)
    ctx.screenshot(b, "schedule")

    warning = client.tool("edit_timetable", vehicle_id=bus, orders=[{"order_index": 0, "wait_ticks": -1}])
    ctx.check("no wait time" in warning["note"], "a warning when the schedule would be ignored")
    result = client.tool("edit_dispatch_schedule", vehicle_id=bus, schedule_index=0, order_index=0)
    ctx.check("note" not in result and orders()[0]["wait-time"] == 0, "using the schedule sets the wait time which it needs")
    ctx.check("is off" in client.tool("control_timetable", vehicle_id=bus, scheduled_dispatch=False)["note"], "a warning when scheduled dispatch is off")
    client.tool("control_timetable", vehicle_id=bus, scheduled_dispatch=True)
    result = build(ctx, client, "edit_dispatch_schedule", vehicle_id=bus, schedule_index=0, remove_departures=[150], max_delay_ticks=20, name="Regular")
    ctx.check_eq((result["schedule"]["departures"], result["schedule"]["max_delay_ticks"], result["schedule"]["name"]), ([100, 1100, 2100], 20, "Regular"), "changed")
    for what, tool, arguments in (("no departure at", "edit_dispatch_schedule", {"remove_departures": [7]}), ("not before the end", "edit_dispatch_schedule", {"departures": [3 * period]}),
                                  ("at most 513", "edit_dispatch_schedule", {"every_ticks": 1}), ("at least one thing", "edit_dispatch_schedule", {}), ("has 1 schedules", "delete_dispatch_schedule", {"schedule_index": 1})):
        error = client.tool_error(tool, **{"vehicle_id": bus, "schedule_index": 0, **arguments})
        ctx.check(what in (error or ""), f"{tool} refused: {error}")

    # The buses really leave at these times. The first time at the stop does not count: one bus was already there before it
    # had a schedule, and the other one still has the start of the timetable from above.
    client.tool("start_stop_vehicles", vehicle_ids=[bus, other], action="start")
    now = lambda: client.tool("get_game_info")["time"]["current_tick"]  # noqa: E731
    origin = now() - result["schedule"]["started_ticks_ago"]
    left = {bus: [], other: []}
    waiting = {bus: False, other: False}
    for _ in range(1500):
        b.step(10)
        for v in waiting:
            state = vehicle(v)
            now_waiting = state.get("last_station", {}).get("id") == stops[0] and "loading" in state["status"]
            if waiting[v] and not now_waiting:
                left[v].append((now() - origin) % period)
            waiting[v] = now_waiting
        if all(len(times) >= 3 for times in left.values()):
            break
    ctx.check(all(len(times) >= 3 for times in left.values()), f"both buses leave the first stop several times ({left})")
    ctx.check(all(100 <= t <= 100 + 20 + 10 for times in left.values() for t in times[1:]), f"at the departures ({left})")

    build(ctx, client, "edit_dispatch_schedule", vehicle_id=bus, schedule_index=0, not_used_by_orders=True, remove_all_departures=True, forget_last_departure=True, duration_ticks=5000, departures=[4000])
    ctx.check_eq((vehicle()["dispatch_schedules"][0]["slots"], "schedule-index" in orders()[0]), ([4000], False), "emptied, and no order uses it")
