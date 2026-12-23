"""
MCP server in multiplayer: a client makes groups, a train template, a timetable and a schedule, and renames things, while a
second assistant does the same. Everything arrives at the server and at the other client without a desync.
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

    x, y = find_site(first, 14, 2)
    stops, depot = bus_line(client, x, y)
    model = min(client.tool("list_engines", type="road", cargo="Passengers")["engines"], key=lambda e: e["price"])
    buses = client.tool("buy_vehicles", engine_id=model["id"], count=2, **depot)["vehicle_ids"]
    for v in buses:
        client.tool("add_orders", vehicle_id=v, orders=[{"station_id": s} for s in stops])

    # Two assistants at once: each gets the ids of what it made itself.
    engines = client.tool("list_engines", type="train", limit=200)["engines"]
    loco = next(e for e in engines if not e["wagon"] and "Rail" in " ".join(e["rail_types"]))
    wagon = next(e for e in engines if e["wagon"] and e["rail_types"] == loco["rail_types"])
    results: dict[str, dict] = {}

    def work(name: str, c: McpClient, bus: int, wagons: int) -> None:
        results[name] = {
            "group": c.tool("create_group", name=f"Group {name}", vehicle_ids=[bus]),
            "template": c.tool("create_train_template", name=f"Template {name}", units=[{"engine_id": loco["id"]}, {"engine_id": wagon["id"], "count": wagons}]),
            "timetable": c.tool("control_timetable", vehicle_id=bus, keep_vehicles_apart=False),
            "schedule": c.tool("create_dispatch_schedule", vehicle_id=bus, name=f"Schedule {name}", duration_ticks=5000, every_ticks=1000, order_index=0),
        }

    vehicles = set(server.objs("vehicle"))
    threads = [threading.Thread(target=work, args=a) for a in (("A", client, buses[0], 2), ("B", other, buses[1], 3))]
    for t in threads:
        t.start()
    for t in threads:
        t.join(100)
    ctx.check_eq(set(results), {"A", "B"}, "both assistants are done")
    for name, bus, wagons in (("A", buses[0], 2), ("B", buses[1], 3)):
        r = results[name]
        ctx.check(all(part["done"] for part in r.values()), f"{name}: everything is done")
        ctx.check_eq((r["group"]["group"]["name"], r["group"]["group"]["vehicles_without_subgroups"]), (f"Group {name}", 1), f"{name}: its own group")
        units = [u["engine_id"] for u in r["template"]["train_template"]["units"]]
        ctx.check_eq((r["template"]["train_template"]["name"], units.count(wagon["id"])), (f"Template {name}", wagons), f"{name}: its own template")
        ctx.check_eq((r["schedule"]["schedule"]["name"], r["schedule"]["schedule"]["departures"]), (f"Schedule {name}", [0, 1000, 2000, 3000, 4000]), f"{name}: its own schedule")
    server.wait_ticks(5)
    ctx.check_eq(set(server.objs("vehicle")), vehicles, "no virtual train is left on the server")

    # Names and towns.
    town = client.tool("list_towns")["towns"][0]["id"]
    ctx.check_eq(client.tool("rename", what="station", id=stops[0], name="Zażółć")["name"], "Zażółć", "a station is renamed")
    error = client.tool_error("rename", what="town", id=town, name="Mine")
    if error is not None:
        ctx.check("does not allow" in error, f"the server decides whether towns can be renamed ({error})")
    paid = client.tool("pay_town", town_id=town, action="small_advertising_campaign")
    ctx.check(paid["done"] and paid["cost"] > 0, f"a campaign ({paid})")
    client.tool("control_timetable", vehicle_id=buses[0], automate=True)
    client.tool("start_stop_vehicles", vehicle_ids=buses, action="start")

    server.wait_ticks(300)
    for name, b in (("server", server), ("client with MCP server", first), ("client without", second)):
        ctx.check(not [line for line in b.console("check_caches") if "mismatch" in line.lower()], f"caches of the {name} match the map")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
