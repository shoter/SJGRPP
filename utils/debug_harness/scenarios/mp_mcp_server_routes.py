"""
MCP server in multiplayer: a client builds a line next to a town with one list of steps and a road with corners, waits for
its bus, and gives it other orders which it only takes when it has unloaded. A road which cannot be completed is removed
again. Everything goes through the server, without a desync.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG  # noqa: E402
from ottd import free_port  # noqa: E402
from transport import GameMap, spiral  # noqa: E402

W, H = 14, 6


def run(ctx):
    config = {**CONFIG, "difficulty": {**CONFIG["difficulty"], "vehicle_breakdowns": 0}}
    ports = [free_port(), free_port()]
    cluster = ctx.cluster(clients=2, seed=4242, company="new", debug="desync=2", server_config=config)
    server = cluster.server.bridge
    bridges = [c.bridge for c in cluster.clients]
    for b, port in zip(bridges, ports):
        b.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
        b.console(f"setting gui.mcp_server_port {port}")
        b.console("setting gui.mcp_server 1")
    bridges[0].console("setting gui.mcp_server_build 1")
    bridges[0].wait_frames(5)
    client, viewer = McpClient(ports[0]), McpClient(ports[1])
    client.tool("change_loan", action="increase", maximum=True)

    # A site where one end has many houses around it.
    town = client.tool("list_towns")["towns"][0]
    gmap = GameMap.fetch(bridges[0])
    houses = [(t["x"], t["y"]) for t in client.all_pages("find_tiles", "tiles", type="house", limit=200)]
    sites = [(x, y) for x, y in spiral(town["x"], town["y"], 0, 45) if all(gmap.is_free(x + i, y + j, flat=True) for i in range(W) for j in range(H))]
    around = lambda x, y: sum(abs(hx - x) <= 3 and abs(hy - y) <= 3 for hx, hy in houses)  # noqa: E731
    busy, x, y, near, far = max((around(x + near, y), x, y, near, far) for x, y in sites for near, far in ((1, 12), (12, 1)))
    ctx.check(busy > 0, f"{busy} houses around the first stop")
    model = min(client.tool("list_engines", type="road", cargo="Passengers")["engines"], key=lambda e: e["price"])
    stop = lambda i: {"tool": "build_road_stop", "arguments": {"x": x + i, "y": y, "type": "bus", "direction": "south-east", "separate_station": True}}  # noqa: E731
    depot = {"depot_x": x + 6, "depot_y": y}
    steps = [
        {"tool": "build_road_path", "arguments": {"points": f"{x},{y + 1} {x + 13},{y + 1}"}}, stop(near), stop(far),
        {"tool": "build_depot", "arguments": {"x": x + 6, "y": y, "type": "road", "direction": "south-east"}},
        {"tool": "buy_vehicles", "arguments": {"engine_id": model["id"], "count": 2, **depot}},
        {"tool": "add_orders", "arguments": {"vehicle_id": "$5.vehicle_ids[0]", "orders": [{"station_id": "$2.station_id", "load": "full load of any cargo"}, {"station_id": "$3.station_id", "unload": "transfer", "load": "none"}]}},
        {"tool": "add_orders", "arguments": {"vehicle_id": "$5.vehicle_ids[1]", "orders": [{"station_id": "$3.station_id"}, {"station_id": "$2.station_id"}, {"nearest_depot": True}]}},
        {"tool": "start_stop_vehicles", "arguments": {"vehicle_ids": ["$5.vehicle_ids[0]"], "action": "start"}},
    ]
    ctx.check(client.tool("estimate_batch", steps=steps)["possible"], "the estimate")
    result = client.tool("execute_batch", steps=steps)
    ctx.check(result["done"] and result["steps_done"] == len(steps), f"a line with one call ({result})")
    company = client.tool("get_company")["id"]
    bus, other = sorted(v["id"] for v in client.tool("list_vehicles", company=company)["vehicles"])
    a, c = [o["destination-id"] for o in client.tool("get_vehicle", id=bus)["orders"]]

    # A road with corners, and one which cannot be completed.
    ctx.check(client.tool("build_road_path", points=f"{x + 3},{y + 1} {x + 3},{y + 3} {x + 9},{y + 3} {x + 9},{y + 1}")["done"], "a road with corners")
    ctx.check(viewer.tool("find_road_path", from_x=x + 5, from_y=y + 3, to_station_id=c)["connected"], "the other client finds the way over it")
    client.tool("build_depot", x=x + 8, y=y + 5, type="train", direction="north-west")
    error = client.tool_error("build_road_path", points=f"{x + 1},{y + 5} {x + 12},{y + 5}")
    ctx.check(error, f"not possible: {error}")
    server.wait_ticks(20)
    ctx.check(client.tool("get_tile", x=x + 2, y=y + 5)["type"] in ("clear", "trees"), "and nothing is left of it")

    # The bus with passengers keeps its orders until it has unloaded.
    carried = lambda: sum(c["carried"] for c in client.tool("get_vehicle", id=bus, fields=["cargo"])["cargo"].values())  # noqa: E731
    bridges[0].wait_until(lambda b: carried() > 0, timeout=90, what="passengers")
    client.tool("skip_to_order", vehicle_id=bus, order_index=1)
    ctx.check_eq(client.tool("wait_for", vehicle_ids=[bus], vehicle_event="order", order_index=1)["event"], "vehicle", "the bus goes on")
    ctx.check(carried() > 0, "with passengers")
    result = client.tool("share_or_copy_orders", vehicle_ids=[bus], from_vehicle_id=other, action="share", when="empty", start_at_index=1)
    pending = client.tool("get_vehicle", id=bus)
    ctx.check(len(pending["orders"]) == 2 and pending["pending_order_change"]["from_vehicle_id"] == other, f"it keeps its orders ({result})")
    ctx.check_eq(client.tool("wait_for", vehicle_ids=[bus], vehicle_event="unloaded", timeout_seconds=55)["event"], "vehicle", "it unloads")
    bridges[0].wait_until(lambda b: "pending_order_change" not in client.tool("get_vehicle", id=bus), timeout=30, what="the new orders")
    changed = client.tool("get_vehicle", id=bus)
    ctx.check(len(changed["orders"]) == 3 and changed["current_order_index"] in (1, 2), f"then it has the new ones ({changed['current_order_index']})")

    server.wait_ticks(100)
    ctx.check_eq([len(viewer.tool("get_vehicle", id=v)["orders"]) for v in (bus, other)], [3, 3], "the other client sees the same orders")
    row = viewer.tool("list_order_lists", company=company)["order_lists"]
    ctx.check_eq([sorted(r["vehicle_ids"]) for r in row], [[bus, other]], "as one shared list")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
