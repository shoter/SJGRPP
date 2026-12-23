"""
MCP server in multiplayer: a client makes conditional orders and changes details, lists and destinations of orders, while a
second assistant adds orders to the same bus. Server and clients get the same orders, without a desync.
"""

import sys
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, bus_line, find_site  # noqa: E402
from ottd import free_port  # noqa: E402


def run(ctx):
    ports = [free_port(), free_port()]
    cluster = ctx.cluster(clients=2, seed=4242, company="new", debug="desync=2", server_config=CONFIG)
    server = cluster.server.bridge
    first, second = [c.bridge for c in cluster.clients]
    for b, port in ((first, ports[0]), (second, ports[1])):
        b.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
        b.console(f"setting gui.mcp_server_port {port}")
        b.console("setting gui.mcp_server 1")
    first.console("setting gui.mcp_server_build 1")
    first.wait_frames(5)
    client, other, viewer = McpClient(ports[0]), McpClient(ports[0]), McpClient(ports[1])
    client.tool("change_loan", action="increase", maximum=True)

    x, y = find_site(first, 14, 2)
    stops, depot = bus_line(client, x, y)
    model = min(client.tool("list_engines", type="road", cargo="Passengers")["engines"], key=lambda e: e["price"])
    bus = client.tool("buy_vehicles", engine_id=model["id"], **depot)["vehicle_ids"][0]
    client.tool("add_orders", vehicle_id=bus, orders=[{"station_id": s} for s in stops])

    # Two assistants append to the same list at once: each condition belongs to its own order, and jumps to the order of the same call.
    results: dict[str, dict] = {}

    def work(name: str, c: McpClient, percent: int) -> None:
        results[name] = c.tool("add_orders", vehicle_id=bus, orders=[
            {"condition": {"variable": "load_percent", "compare": ">", "value": percent}, "jump_to": 3}, {"label": name},
            {"condition": {"variable": "cargo_waiting_amount", "compare": "<", "value": percent, "cargo": "Passengers", "station_id": stops[0]}, "jump_to": 0}])

    threads = [threading.Thread(target=work, args=a) for a in (("A", client, 11), ("B", other, 22))]
    for t in threads:
        t.start()
    for t in threads:
        t.join(100)
    ctx.check_eq({n: r["done"] for n, r in results.items()}, {"A": True, "B": True}, "both assistants are done")
    orders = client.tool("get_vehicle", id=bus)["orders"]
    ctx.check_eq(len(orders), 8, "all orders are there")
    percents = {"A": 11, "B": 22}
    values = sorted(o["condition"]["value"] for o in orders if "condition" in o)
    ctx.check_eq(values, [11, 11, 22, 22], "with the values of both")
    labels = {o["label-text"]: i for i, o in enumerate(orders) if "label-text" in o}
    for name, percent in percents.items():
        jump = next(o for o in orders if o.get("condition", {}).get("variable") == "load_percent" and o["condition"]["value"] == percent)
        ctx.check_eq(jump["jump_to_index"], labels[name], f"{name}: jumps to its own label")

    ctx.check(client.tool("edit_order", vehicle_id=bus, order_index=1, load="full load of all cargoes", load_by_cargo=[{"cargo": "Mail", "load": "none"}])["done"], "rules for single cargoes")
    ctx.check(client.tool("edit_order_list", vehicle_id=bus, action="duplicate", order_index=0)["done"], "an order is duplicated")
    ctx.check_eq(client.tool("replace_destination", type="road", from_station_id=stops[0], to_station_id=stops[1])["vehicles_changed"], 1, "another destination")
    client.tool("start_stop_vehicles", vehicle_ids=[bus], action="start")
    ctx.check(client.tool("skip_to_order", vehicle_id=bus, order_index=2)["done"], "skipped to an order")

    server.wait_ticks(300)
    strip = lambda orders: [{k: v for k, v in o.items() if k not in ("jump-to", "jump-from")} for o in orders]  # noqa: E731  (random labels)
    ctx.check_eq(strip(viewer.tool("get_vehicle", id=bus)["orders"]), strip(client.tool("get_vehicle", id=bus)["orders"]), "the other client has the same orders")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
