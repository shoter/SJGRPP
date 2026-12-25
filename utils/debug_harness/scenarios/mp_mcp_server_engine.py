"""
MCP server in multiplayer: a client asks 50 times for everything about models, for which its game builds a vehicle for a
moment, also of models which are not on sale. Nothing of that may reach the server, and the client has to stay in sync.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import refit_grf  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, find_site  # noqa: E402
from ottd import free_port  # noqa: E402

CALLS = 50
TICKS_AFTERWARDS = 1000  # a desync shows up within the 100 ticks between two checks, or when random numbers are used


def run(ctx):
    port = free_port()
    config = {**CONFIG, "newgrf": {refit_grf.FILE: ""}, "game_creation": {**CONFIG["game_creation"], "starting_year": 1965}}
    cluster = ctx.cluster(clients=2, seed=4242, company="new", debug="desync=2", server_config=config, content=refit_grf.make_content(ctx.out / "content"))
    server = cluster.server.bridge
    first, second = [c.bridge for c in cluster.clients]
    for c in (first, second):
        c.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
    for setting, value in (("mcp_server_port", port), ("mcp_server", 1), ("mcp_server_build", 1)):
        first.console(f"setting gui.{setting} {value}")
    first.wait_frames(5)
    client = McpClient(port)
    client.tool("change_loan", action="increase", maximum=True)

    x, y = find_site(first, 9, 4)
    client.tool("build_road", x=x, y=y + 1, to_x=x + 8, to_y=y + 1)
    client.tool("build_depot", x=x + 4, y=y, type="road", direction="south-east")
    models = client.all_pages("list_engines", "engines", type="road", include_unavailable=True)
    model = next(e for e in models if e["name"] == refit_grf.NAME)
    server.wait_ticks(10)

    def state(b) -> tuple:
        """The vehicles of the game and the statistics of the company."""
        return len(b.objs("vehicle")), b.obj("company", 0, "money", "infrastructure")

    before = [state(b) for b in (server, first, second)]
    kinds = set()
    for i in range(CALLS):
        info = client.tool("get_engine", engine_id=model["id"] if i % 2 == 0 else models[i % len(models)]["id"])
        kinds.add((info["refit_source"], info["availability"]["state"] == "on_sale"))
        if i % 2 == 0 and [v["capacity"] for v in info["refit_options"][0]["variants"]] != list(refit_grf.CAPACITIES):
            ctx.check(False, f"the refits of the model ({info['refit_options']})")
    ctx.check(kinds == {("test_build", True), ("test_build", False)}, f"models on sale and others were tested ({kinds})")
    ctx.check_eq([state(b)[0] for b in (server, first, second)], [s[0] for s in before], "no vehicle was left anywhere")
    server.wait_ticks(TICKS_AFTERWARDS)

    # Commands with random numbers, for which all games have to have the same state.
    depot = {"depot_x": x + 4, "depot_y": y}
    plain = next(e for e in client.tool("list_engines", type="road", limit=200)["engines"] if e["cargo"] == "Mail")
    result = client.tool("buy_vehicles", engine_id=plain["id"], count=2, **depot)
    ctx.check(result["done"], f"vehicles can still be bought ({result})")
    server.wait_ticks(200)
    ids = result["vehicle_ids"]
    seen = [[b.obj("vehicle", v, "random_bits", "reliability", "unitnumber") for v in ids] for b in (server, first, second)]
    ctx.check(seen[0] == seen[1] == seen[2], f"they are the same everywhere ({seen[0]})")
