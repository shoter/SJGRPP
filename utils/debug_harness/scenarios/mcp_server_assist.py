"""
MCP server: fewer calls for an assistant which runs a company. A whole bus line is priced and built with one list of steps,
wait_for tells when something happens, order lists are told as one row, orders change without turning loaded vehicles
around, and a depot order refits a vehicle on its visit.
"""

import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, build, find_site, money, start  # noqa: E402


def while_running(b, client: McpClient, tool: str, /, ticks: int = 5, limit: float = 60, **arguments) -> dict:
    """Call a tool which waits while the game goes on."""
    answer: dict = {}

    def call() -> None:
        try:
            answer.update(McpClient(client.port).tool(tool, **arguments))
        except Exception as e:  # noqa: BLE001  (told by the check of the caller)
            answer["failed"] = str(e)

    thread = threading.Thread(target=call)
    thread.start()
    end = time.monotonic() + limit
    while thread.is_alive() and time.monotonic() < end:
        b.step(ticks)
    thread.join(5)
    return answer


def run(ctx):
    config = {**CONFIG, "difficulty": {**CONFIG["difficulty"], "vehicle_breakdowns": 0}}
    b, client = start(ctx, config, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    refused = lambda what, tool, **arguments: ctx.check(what in (client.tool_error(tool, **arguments) or "no error"), f"{tool} refused: {what} ({client.tool_error(tool, **arguments)})")  # noqa: E731
    model = min(client.tool("list_engines", type="road", cargo="Passengers")["engines"], key=lambda e: e["price"])
    used = []

    def site(w, h):
        x, y = find_site(b, w, h, used)
        used.append((x, y, w, h))
        return x, y

    # A whole line in one call.
    x, y = site(14, 2)
    stop = lambda i: {"tool": "build_road_stop", "arguments": {"x": x + i, "y": y, "type": "bus", "direction": "south-east", "separate_station": True}}  # noqa: E731
    steps = [
        {"tool": "build_road_path", "arguments": {"points": f"{x},{y + 1} {x + 13},{y + 1}"}}, stop(1), stop(12),
        {"tool": "build_depot", "arguments": {"x": x + 6, "y": y, "type": "road", "direction": "south-east"}},
        {"tool": "buy_vehicles", "arguments": {"engine_id": model["id"], "count": 2, "depot_x": x + 6, "depot_y": y}},
        {"tool": "add_orders", "arguments": {"vehicle_id": "$5.vehicle_ids[0]", "orders": [{"station_id": "$2.station_id"}, {"station_id": "$3.station_id"}]}},
        {"tool": "share_or_copy_orders", "arguments": {"vehicle_ids": ["$5.vehicle_ids[1]"], "from_vehicle_id": "$5.vehicle_ids[0]", "action": "share"}},
        {"tool": "start_stop_vehicles", "arguments": {"vehicle_ids": ["$5.vehicle_ids[0]"], "action": "start"}},
    ]
    before = money(client)
    estimate = client.tool("estimate_batch", steps=steps)
    ctx.check(estimate["possible"] and len(estimate["steps"]) == 8 and estimate["cost"] > 2 * model["price"], f"the price of all ({estimate})")
    ctx.check_eq((money(client), client.tool("get_tile", x=x + 3, y=y + 1)["type"] in ("clear", "trees")), (before, True), "the estimate changes nothing")
    refused("step", "estimate_batch", steps=[{"tool": "rename", "arguments": {"vehicle_id": "$1.id"}}])
    refused("missing", "estimate_batch", steps=[{"tool": "build_road_path", "arguments": {}}])
    refused("must be", "execute_batch", steps=[{"tool": "execute_batch", "arguments": {"steps": []}}])
    result = client.tool("execute_batch", steps=steps, max_cost=estimate["cost"] * 2)
    ctx.check(result["done"] and result["steps_done"] == 8, f"all is done ({result})")
    ctx.check_eq(result["cost"], before - money(client), "the cost is what was paid")
    ctx.check(abs(result["cost"] - estimate["cost"]) <= estimate["cost"] * 0.25, f"about as estimated ({estimate['cost']} and {result['cost']})")
    first, second = sorted(client.tool("get_company", fields=["name"]) and [v["id"] for v in client.tool("list_vehicles")["vehicles"]])
    a, c = [o["destination-id"] for o in client.tool("get_vehicle", id=first)["orders"]]
    depot = next(iter({(v["x"], v["y"]) for v in client.tool("list_vehicles", fields=["x", "y"])["vehicles"]}))
    ctx.check_eq(depot, (x + 6, y), "the vehicles are there")

    # It stops at the first error, and before the limit of the cost.
    result = client.tool("execute_batch", steps=[
        {"tool": "rename", "arguments": {"what": "vehicle", "id": second, "name": "Step 1"}},
        {"tool": "build_road_path", "arguments": {"points": f"{x},{y + 1} {x + 13},{y + 1}"}},
        {"tool": "rename", "arguments": {"what": "vehicle", "id": second, "name": "Step 3"}}])
    ctx.check_eq((result["done"], result["steps_done"], client.tool("get_vehicle", id=second)["name"]), (False, 1, "Step 1"), f"stopped at the second step ({result})")
    ctx.check("already" in str(result), "and tells why")
    before = money(client)
    result = client.tool("execute_batch", max_cost=model["price"] + 10, steps=[{"tool": "buy_vehicles", "arguments": {"engine_id": model["id"], "depot_x": x + 6, "depot_y": y}}] * 2)
    ctx.check_eq((result["done"], result["steps_done"], before - money(client)), (False, 1, model["price"]), f"not more than the limit ({result})")
    client.tool("sell_vehicles", vehicle_ids=[max(v["id"] for v in client.tool("list_vehicles")["vehicles"])])

    # Waiting.
    refused("Give at least one", "wait_for")
    refused("order_index", "wait_for", vehicle_ids=[first], vehicle_event="order")
    result = while_running(b, client, "wait_for", vehicle_ids=[first], vehicle_event="order", order_index=1)
    ctx.check(result.get("event") == "vehicle" and result["vehicles"][0]["current_order_index"] == 1, f"it is on the way to the second stop ({result})")
    result = while_running(b, client, "wait_for", vehicle_ids=[first, second], vehicle_event="in depot")
    ctx.check(result.get("event") == "vehicle" and [v["event_happened"] for v in result["vehicles"]] == [False, True], f"one is in the depot already ({result})")
    ctx.check_eq(while_running(b, client, "wait_for", money_at_least=1)["event"], "money", "there is enough money")
    ctx.check_eq(while_running(b, client, "wait_for", money_at_least=10**12, timeout_seconds=1)["event"], "timeout", "not so much")
    year, month, _ = result["date"].split("-")
    until = f"{int(year) + (month == '12')}-{int(month) % 12 + 1:02}-05"
    result = while_running(b, client, "wait_for", date=until, ticks=37)
    ctx.check(result.get("event") == "date" and result["date"] >= until, f"until {until} ({result})")

    # One row for both vehicles.
    client.tool("start_stop_vehicles", vehicle_ids=[second], action="start")
    lists = client.tool("list_order_lists")
    row = lists["order_lists"][0]
    ctx.check_eq((lists["total"], sorted(row["vehicle_ids"])), (1, sorted([first, second])), f"one row ({row})")
    ctx.check(all(k in row for k in ("models", "stations", "cargo", "profit_this_year", "profit_last_year")), "with all about them")
    ctx.check_eq([s["id"] for s in row["stations"]], [a, c], "and the stations")

    # Orders of several vehicles.
    result = build(ctx, client, "skip_to_order", vehicle_ids=[first, second], order_index=0)
    ctx.check_eq([client.tool("get_vehicle", id=v)["current_order_index"] for v in (first, second)], [0, 0], "both go on with the first order")
    client.tool("skip_to_order", vehicle_id=first, order_index=1)
    copy = client.tool("clone_vehicle", vehicle_id=first, depot_id=client.tool("get_tile", x=x + 6, y=y)["depot_id"], share_orders=False)["vehicle_ids"][0]
    ctx.check(copy not in (first, second), "a clone in a depot given by its id")
    client.tool("skip_to_order", vehicle_id=copy, order_index=1)
    result = client.tool("share_or_copy_orders", vehicle_ids=[copy], from_vehicle_id=first, action="share")
    ctx.check_eq((result["vehicles"][0]["order_index_kept"], client.tool("get_vehicle", id=copy)["current_order_index"]), (True, 1), "equal orders: the index is kept")
    result = client.tool("share_or_copy_orders", vehicle_ids=[copy], from_vehicle_id=first, action="copy", start_at_index=0)
    ctx.check_eq((result["vehicles"][0]["order_index_kept"], client.tool("get_vehicle", id=copy)["current_order_index"]), (False, 0), "it begins where it is told")
    refused("order", "share_or_copy_orders", vehicle_ids=[copy], from_vehicle_id=first, action="copy", start_at_index=7)

    # A vehicle with cargo first unloads..
    client.tool("add_orders", vehicle_id=copy, orders=[{"label": "new"}])
    result = client.tool("share_or_copy_orders", vehicle_ids=[second], from_vehicle_id=copy, action="copy", when="empty")
    ctx.check_eq(len(client.tool("get_vehicle", id=second)["orders"]), 3, f"an empty vehicle changes at once ({result})")

    # Refit on the visit of a depot.
    b.docmd("MoneyCheat", 0, 20_000_000)
    airports = []
    for _ in range(2):
        ax, ay = site(5, 4)
        airports.append(client.tool("build_airport", x=ax, y=ay, airport_type="commuter"))
    plane = min((e for e in client.tool("list_engines", type="aircraft", limit=200)["engines"] if set(e["refittable_to"]) - {e["cargo"]}), key=lambda e: e["price"])
    cargo = next(k for k in plane["refittable_to"] if k not in (plane["cargo"], "Mail"))
    hangars = [airport["hangars"][0] for airport in airports]
    v = client.tool("buy_vehicles", engine_id=plane["id"], depot_x=hangars[0]["x"], depot_y=hangars[0]["y"])["vehicle_ids"][0]
    refused("it can carry: Passengers", "add_orders", vehicle_id=v, orders=[{"depot_x": hangars[1]["x"], "depot_y": hangars[1]["y"], "refit_cargo": "Coal"}])
    result = build(ctx, client, "add_orders", vehicle_id=v, orders=[{"station_id": airports[0]["station_id"]}, {"depot_x": hangars[1]["x"], "depot_y": hangars[1]["y"], "refit_cargo": cargo}])
    ctx.check_eq((result["vehicles_with_these_orders"], result["orders"][1]["refit_to"]), (1, cargo), "the result has the new orders")
    ctx.check_eq(client.tool("get_vehicle", id=v)["orders"][1]["refit_to"], cargo, "get_vehicle shows the refit")
    result = client.tool("edit_order", vehicle_id=v, order_index=1, refit_cargo="none")
    ctx.check("refit_to" not in result["orders"][0], "without a refit again")
    client.tool("edit_order", vehicle_id=v, order_index=1, refit_cargo=cargo)
    client.tool("skip_to_order", vehicle_id=v, order_index=1)
    ctx.check_eq({u["cargo"] for u in client.tool("get_vehicle", id=v)["units"] if u.get("capacity")} & {cargo}, set(), "not refitted yet")
    client.tool("start_stop_vehicles", vehicle_ids=[v], action="start")
    result = while_running(b, client, "wait_for", vehicle_ids=[v], vehicle_event="order", order_index=0, ticks=20)
    units = client.tool("get_vehicle", id=v)["units"]
    ctx.check(cargo in {u.get("cargo") for u in units}, f"refitted to {cargo} on its visit ({result}, {units})")

    # Plans with markers.
    x, y = site(8, 6)
    result = build(ctx, client, "draw_plan", name="Stops", colour="red", markers=[{"type": "stop", "x": x + 1, "y": y + 1}, {"type": "depot", "x": x + 5, "y": y + 1}])
    client.tool("draw_plan", name="Line", colour="blue", lines=[f"{x},{y + 4} {x + 6},{y + 4}"])
    b.console(f"scrollto instant {(y + 3) * b.info()['map']['x'] + x + 3}")
    b.step(20)
    ctx.screenshot(b, "markers")
    plans = client.tool("list_plans")["plans"]
    ctx.check_eq([(p["name"], p["colour"], len(p["lines"]) > 0) for p in plans], [("Stops", "red", True), ("Line", "blue", True)], f"both plans ({plans})")
    refused("", "draw_plan", name="Nothing", colour="red")
    build(ctx, client, "remove_plan", all=True)
    ctx.check_eq(client.tool("list_plans")["plans"], [], "all plans are gone")
