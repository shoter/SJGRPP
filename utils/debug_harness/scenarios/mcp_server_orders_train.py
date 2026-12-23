"""
MCP server: orders which only trains have (conditions about platforms and the direction, the place at the platform, reversing
at waypoints), and refits on the way.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_server_build import CONFIG, build, bus_line, find_site, start  # noqa: E402
from mcp_server_orders import TRAIN, create_slot  # noqa: E402


def run(ctx):
    b, client = start(ctx, CONFIG, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    train_slot = create_slot(b, client, TRAIN, "Junction")
    orders = lambda v: client.tool("get_vehicle", id=v)["orders"]  # noqa: E731
    refused = lambda what, tool, **arguments: ctx.check(what in (client.tool_error(tool, **arguments) or ""), f"{tool} refused: {what} ({client.tool_error(tool, **arguments)})")  # noqa: E731

    # Trains: conditions, the place at the platform, waypoints, refits.
    tx, ty = find_site(b, 9, 3)
    client.tool("build_rail_station", x=tx + 4, y=ty, axis="x", platforms=1, length=4)
    platform = client.tool("get_tile", x=tx + 4, y=ty)["station_id"]
    client.tool("build_rail", x=tx + 1, y=ty, to_x=tx + 3, to_y=ty)
    client.tool("build_waypoint", x=tx + 2, y=ty, **{"for": "trains"})
    client.tool("build_depot", x=tx, y=ty, type="train", direction="south-west")
    rail = {"depot_x": tx, "depot_y": ty}
    waypoint = client.tool("get_tile", x=tx + 2, y=ty)["station_id"]
    engines = [e for e in client.tool("list_engines", type="train", limit=200)["engines"] if "Rail" in " ".join(e["rail_types"])]
    train = client.tool("buy_vehicles", engine_id=next(e for e in engines if not e["wagon"])["id"], **rail)["vehicle_ids"][0]
    wanted = [{"variable": "free_platforms", "compare": ">", "value": 0, "station_id": platform}, {"variable": "driving_backwards", "is": True}, {"variable": "in_slot", "is": True, "slot_id": train_slot}]
    build(ctx, client, "add_orders", vehicle_id=train, orders=[{"station_id": platform, "platform_position": "middle"}, {"waypoint_id": waypoint, "reverse": True}, *({"condition": c, "jump_to": 0} for c in wanted)])
    listed = orders(train)
    ctx.check_eq((listed[0]["platform_position"], listed[1]["waypoint-reverse"], [o["condition"] for o in listed[2:]]), ("middle", True, wanted), "orders of a train")
    build(ctx, client, "edit_order", vehicle_id=train, order_index=0, platform_position="near end")
    build(ctx, client, "edit_order", vehicle_id=train, order_index=1, reverse=False)
    ctx.check_eq((orders(train)[0]["platform_position"], "waypoint-reverse" in orders(train)[1]), ("near end", False), "changed")

    x, y = find_site(b, 14, 5, [(tx, ty, 9, 3)])
    _, depot = bus_line(client, x, y)
    refit = next((e for e in client.tool("list_engines", limit=200)["engines"] if e["type"] in ("road", "train") and not e["wagon"] and set(e["refittable_to"]) - {e["cargo"]}), None)
    if refit is None:
        ctx.note("no road vehicle or train can be refitted")
    else:
        cargo = next(c for c in refit["refittable_to"] if c != refit["cargo"])
        place = depot if refit["type"] == "road" else rail
        v = client.tool("buy_vehicles", engine_id=refit["id"], **place)["vehicle_ids"][0]
        build(ctx, client, "add_orders", vehicle_id=v, orders=[{**place, "refit_to": cargo}])
        ctx.check_eq(orders(v)[0]["refit_to"], cargo, f"a refit to {cargo} on the way")
        refused("needs the 'depot_action'", "add_orders", vehicle_id=v, orders=[{**place, "refit_to": cargo, "depot_action": "stop"}])
        refused("Only at stations", "add_orders", vehicle_id=v, orders=[{**place, "refit_to": "any available"}])
        build(ctx, client, "edit_order", vehicle_id=v, order_index=0, refit_to="none")
        ctx.check("refit_to" not in orders(v)[0], "and no refit any more")
    ctx.check(not [line for line in b.console("check_caches") if "mismatch" in line.lower()], "the caches match")
