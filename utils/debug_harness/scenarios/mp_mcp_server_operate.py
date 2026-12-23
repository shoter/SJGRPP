"""
MCP server in multiplayer: a client runs a bus line and draws a plan through it. Commands which only differ in their
details, such as many orders, get their own results also when the player and two assistants give them at the same time.
"""

import sys
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, find_site  # noqa: E402
from ottd import free_port  # noqa: E402

STOPPED = 1 << 1  # VehState::Stopped


def run(ctx):
    port = free_port()
    cluster = ctx.cluster(clients=2, seed=4242, company="new", debug="desync=2", server_config=CONFIG)
    server = cluster.server.bridge
    first, second = [c.bridge for c in cluster.clients]
    for c in (first, second):
        c.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
    first.console(f"setting gui.mcp_server_port {port}")
    first.console("setting gui.mcp_server 1")
    first.console("setting gui.mcp_server_build 1")
    first.wait_frames(5)
    client, other = McpClient(port), McpClient(port)
    client.tool("change_loan", action="increase", maximum=True)

    x, y = find_site(first, 9, 4)
    client.tool("build_road", x=x, y=y + 1, to_x=x + 8, to_y=y + 1)
    stops = [client.tool("build_road_stop", x=x + i, y=y, type="bus", direction="south-east", separate_station=True)["station_id"] for i in (1, 7)]
    client.tool("build_depot", x=x + 4, y=y, type="road", direction="south-east")
    depot = {"depot_x": x + 4, "depot_y": y}
    model = min(client.tool("list_engines", type="road", cargo="Passengers")["engines"], key=lambda e: e["price"])
    bus, second_bus = client.tool("buy_vehicles", engine_id=model["id"], count=2, **depot)["vehicle_ids"]

    # Two assistants and the player add orders at once: the same command, each time without a tile.
    results: dict[str, dict] = {}
    calls = {
        "first": lambda: client.tool("add_orders", vehicle_id=bus, orders=[{"station_id": s} for s in stops * 5]),
        "second": lambda: other.tool("add_orders", vehicle_id=second_bus, orders=[{"station_id": s, "load": "none"} for s in stops * 4]),
    }
    threads = [threading.Thread(target=lambda name=name, call=call: results.update({name: call()})) for name, call in calls.items()]
    for t in threads:
        t.start()
    for _ in range(6):
        first.order(second_bus, "station", stops[0])
    for t in threads:
        t.join(60)
    ctx.check(results.keys() == calls.keys() and all(r["done"] for r in results.values()), f"both are done ({results})")
    server.wait_ticks(5)
    count = {v: len(client.tool("get_vehicle", id=v)["orders"]) for v in (bus, second_bus)}
    ctx.check_eq(count, {bus: 10, second_bus: 14}, "no order is lost or doubled")

    # Start, clone and plan.
    result = client.tool("start_stop_vehicles", vehicle_ids=[bus, second_bus], action="start")
    ctx.check(result["done"], "started")
    server.wait_ticks(5)
    ctx.check_eq([server.obj("vehicle", v, "vehstatus")["vehstatus"] & STOPPED for v in (bus, second_bus)], [0, 0], "also on the server")
    clone = client.tool("clone_vehicle", vehicle_id=bus, **depot)
    ctx.check(clone["done"] and len(clone["vehicle_ids"]) == 1 and clone["cost"] == model["price"], f"a clone ({clone})")
    plan = client.tool("draw_plan", name="Zażółć \u0007plan", colour="orange", lines=[f"{x},{y} {x + 8},{y}", f"{x},{y + 3} {x + 8},{y + 3}"])
    ctx.check_eq((plan["done"], plan["lines"]), (True, 2), "a plan of several commands, with a name which the server cleans")
    ctx.check(client.tool("remove_plan", plan_id=plan["plan_id"])["done"], "it is removed")
    sold = client.tool("sell_vehicles", vehicle_ids=clone["vehicle_ids"])
    ctx.check(sold["done"] and sold["cost"] < 0, "the clone is sold")

    # An assistant which goes away while it waits: the result of its command is not taken for that of the next try.
    for _ in range(5):
        gone = McpClient(port, timeout=0.02)
        try:
            gone.tool("add_orders", vehicle_id=bus, orders=[{"nearest_depot": True}])
        except (TimeoutError, OSError):
            pass
        gone.close()
        before = len(client.tool("get_vehicle", id=bus)["orders"])
        result = client.tool("add_orders", vehicle_id=bus, orders=[{"nearest_depot": True}])
        ctx.check(result["done"] and result["number_of_orders"] == len(client.tool("get_vehicle", id=bus)["orders"]) > before, f"the result is that of the own command ({before}: {result})")

    server.wait_ticks(20)
    for name, b in (("server", server), ("client with MCP server", first), ("client without", second)):
        ctx.check(not [line for line in b.console("check_caches") if "mismatch" in line.lower()], f"caches of the {name} match the map")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
