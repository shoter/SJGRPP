"""
MCP server in multiplayer: a client builds, buys vehicles and changes its loan through it. The results come back from the
server, two assistants can work at the same time, everyone stays in sync, and what the server refuses is reported.
"""

import sys
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, find_site  # noqa: E402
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
    first.wait_frames(5)
    client = McpClient(port)
    ctx.check("does not allow" in (client.tool_error("change_loan", action="increase", maximum=True) or ""), "refused until the player allows it")
    first.console("setting gui.mcp_server_build 1")

    own = first.info()["local_company"]
    company = client.tool("get_company")
    result = client.tool("change_loan", action="increase", maximum=True)
    ctx.check_eq((result["done"], result["loan"]), (True, company["max_loan"]), "the loan, after the server executed it")

    x, y = find_site(first, 9, 4)
    cost = client.tool("estimate_cost", tool="build_road", arguments={"x": x, "y": y + 1, "to_x": x + 7, "to_y": y + 1})["cost"]
    result = client.tool("build_road", x=x, y=y + 1, to_x=x + 7, to_y=y + 1)
    ctx.check_eq((result["done"], result["cost"]), (True, cost), "a road for the estimated cost")
    result = client.tool("build_depot", x=x + 2, y=y, type="road", direction="south-east")
    ctx.check(result["done"] and result["connected_to_road"], "a depot, with a second command for its connection")
    bus = min(client.tool("list_engines", type="road", cargo="Passengers")["engines"], key=lambda e: e["price"])

    # Two assistants at the same time.
    other = McpClient(port)
    results: dict[str, dict] = {}
    calls = {
        "vehicles": lambda: client.tool("buy_vehicles", engine_id=bus["id"], depot_x=x + 2, depot_y=y, count=3),
        "stop": lambda: other.tool("build_road_stop", x=x + 4, y=y, type="bus", direction="south-east"),
    }
    threads = [threading.Thread(target=lambda name=name, call=call: results.update({name: call()})) for name, call in calls.items()]
    for t in threads:
        t.start()
    for t in threads:
        t.join(60)
    ctx.check(results.keys() == calls.keys() and all(r["done"] for r in results.values()), f"both are done ({results})")
    ids = results["vehicles"]["vehicle_ids"]
    server.wait_ticks(5)
    ctx.check_eq([server.obj("vehicle", v, "owner")["owner"] for v in ids], [own] * 3, "the server has the vehicles")
    ctx.check_eq(server.obj("station", results["stop"]["station_id"], "owner")["owner"], own, "and the station")

    used = client.tool("list_used_vehicles", type="road")["used_vehicles"]
    if used:
        cheapest = used[0]
        result = client.tool("buy_used_vehicle", id=cheapest["id"], depot_x=x + 2, depot_y=y)
        ctx.check_eq((result["done"], result["cost"], len(result["vehicle_ids"])), (True, cheapest["price"], 1), "a used vehicle")
    else:
        ctx.note("no used road vehicle for sale")

    # Refused things, and a pause while a client asks for more.
    error = client.tool_error("build_road", x=x, y=y + 1, to_x=x + 7, to_y=y + 1)
    ctx.check("already" in (error or "").lower(), f"already built: {error}")
    server.console("pause")
    for b in (server, first, second):
        b.wait_until(lambda b: b.info()["pause_mode"] != 0, timeout=10, what="paused")
    ctx.check("paused" in (client.tool_error("buy_land", x=x, y=y + 3) or ""), "not while paused")
    states = [b.obj("globals", None, "tick_counter") for b in (server, first, second)]
    ctx.check(states[0] == states[1] == states[2], f"everyone is at the same tick ({states})")
    for name, b in (("server", server), ("client with MCP server", first), ("client without", second)):
        ctx.check(not [line for line in b.console("check_caches") if "mismatch" in line.lower()], f"caches of the {name} match the map")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
