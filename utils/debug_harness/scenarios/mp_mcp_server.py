"""
MCP server in multiplayer: a client which runs it gives the data of all companies and stays in sync with the server
and with a client which does not run it. A dedicated server ignores the setting.
"""

import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from mcp_client import McpClient, port_open  # noqa: E402
from ottd import free_port  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 7, "map_y": 7, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 2, "max_no_competitors": 0, "industry_density": 2},
}


def run(ctx):
    server_port = free_port()
    port = free_port()
    config = {**CONFIG, "gui": {"mcp_server": "true", "mcp_server_port": server_port, "autosave_on_exit": "false"}}
    cluster = ctx.cluster(clients=2, seed=4242, company="new", debug="desync=2", server_config=config)
    server = cluster.server.bridge
    first, second = [c.bridge for c in cluster.clients]
    for c in (first, second):
        c.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")

    ctx.check(not port_open(server_port), "a dedicated server ignores the setting")
    ctx.check(not port_open(port), "the client does not listen before the setting is on")
    first.console(f"setting gui.mcp_server_port {port}")
    first.console("setting gui.mcp_server 1")
    first.wait_frames(5)
    ctx.check(port_open(port), "the client starts its server while connected")
    shown = " ".join(second.console("setting gui.mcp_server"))
    ctx.check("'off'" in shown or "'0'" in shown or "'false'" in shown, f"the setting of the other client did not change ({shown})")

    client = McpClient(port)
    client.initialize()
    info = client.tool("get_game_info")
    ctx.check_eq(info["multiplayer"], "client", "the client says that it is connected to a server")
    ctx.check_eq(info.get("server_address"), f"127.0.0.1:{cluster.server_port}", "and gives the address of that server")
    companies = client.tool("list_companies")["companies"]
    ctx.check_eq(sorted(c["id"] for c in companies), sorted(server.objs("company")), "the client gives the companies of all players")
    other = second.info()["local_company"]
    ctx.check_eq(client.tool("get_company", company=other)["id"], other, "also the details of the company of another player")
    ctx.check_eq(len(client.tool("get_graph", graph="income")["series"]), len(companies), "and their graphs")

    # Use every tool all the time while the game runs.
    towns = [t["id"] for t in client.all_pages("list_towns", "towns")]
    industries = [i["id"] for i in client.all_pages("list_industries", "industries")]
    calls = 0
    end = time.monotonic() + 20
    while time.monotonic() < end:
        for name in ("get_game_info", "list_companies", "list_cargoes", "list_subsidies", "list_sectors", "list_engines", "list_vehicles", "list_stations", "get_map_overview"):
            client.tool(name)
        client.tool("find_tiles", type="house")
        client.tool("get_tiles", x=calls % 90, y=calls % 80, width=32, height=32)
        client.tool("get_town", id=towns[calls % len(towns)])
        client.tool("get_graph", graph="town_cargo", id=towns[calls % len(towns)])
        client.tool("get_industry", id=industries[calls % len(industries)])
        calls += 14
    ctx.note(f"{calls} calls in 20 seconds")

    server.console("pause")
    for b in (server, first, second):
        b.wait_until(lambda b: b.info()["pause_mode"] != 0, timeout=10, what="paused")
    states = [b.obj("globals", None, "tick_counter") for b in (server, first, second)]
    ctx.check(states[0] == states[1] == states[2], f"everyone is at the same tick ({states})")
    for name, b in (("server", server), ("client with MCP server", first), ("client without", second)):
        problems = [line for line in b.console("check_caches") if "mismatch" in line.lower()]
        ctx.check(not problems, f"caches of the {name} match the map")

    first.console("part")
    first.wait_until(lambda b: not b.info()["networking"], timeout=30, what="client left")
    ctx.check("No game" in (client.tool_error("get_company", company=0) or ""), "in the main menu the tools say that no game runs")
    ctx.check("server_address" not in client.tool("get_game_info"), "and no address of a server is given")
    first.console("newgame")
    first.wait_until(lambda b: b.info()["game_mode"] == "normal" and not b.info()["networking"], timeout=60, what="single player game")
    info = client.tool("get_game_info")
    ctx.check_eq(info["multiplayer"], "no", "the client plays alone now")
    ctx.check("server_address" not in info, "the address of the server which it left is not given in a game of its own")
    problems = [p for p in cluster.health() if "client1" not in p]
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
