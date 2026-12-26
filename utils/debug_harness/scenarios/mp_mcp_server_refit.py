"""
MCP server in multiplayer: a client lists the refits of a model, for which the game builds a vehicle for a moment, buys
vehicles of a certain size and refits them. The server and the other client have to stay in sync with that.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import refit_grf  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, find_site  # noqa: E402
from ottd import free_port  # noqa: E402


def run(ctx):
    port = free_port()
    config = {**CONFIG, "newgrf": {refit_grf.FILE: ""}, "vehicle": {"never_expire_vehicles": "true"}}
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
    depot = {"depot_x": x + 4, "depot_y": y}
    model = next(e for e in client.tool("list_engines", type="road", limit=200)["engines"] if e["name"] == refit_grf.NAME)
    truck = {"engine_id": model["id"], "cargo": "Wood"}

    def capacities(ids: list[int]) -> dict:
        """The capacities by vehicle, on the server and on the clients."""
        found = {}
        for name, b in (("server", server), ("first", first), ("second", second)):
            for v in ids:
                total, part = 0, v
                while part is not None:
                    fields = b.obj("vehicle", part, "cargo_cap", "next")
                    total += fields["cargo_cap"]
                    part = fields["next"]["id"] if fields["next"] else None
                found[name, v] = total
        return found

    for _ in range(5):
        options = client.tool("get_engine", **truck)["refit_options"][0]["variants"]
        ctx.check_eq([o["capacity"] for o in options], list(refit_grf.CAPACITIES), "the refits of the model")
        server.wait_ticks(10)

    arguments = {**truck, **depot, "refit_capacity": 60, "count": 2}
    estimate = client.tool("estimate_cost", tool="buy_vehicles", arguments=arguments)
    result = client.tool("buy_vehicles", **arguments)
    ctx.check_eq((result["done"], result["times_done"], result["capacity"], result["cost"]), (True, 2, 60, estimate["cost"]), "two large vehicles, for the estimated price")
    ids = result["vehicle_ids"]
    refitted = client.tool("refit_vehicles", vehicle_ids=ids[:1], cargo="Coal")
    ctx.check_eq((refitted["vehicles"][0]["capacity"], refitted["vehicles"][0]["refit_subtype"]), (60, 2), "another cargo, the same size")
    refitted = client.tool("refit_vehicles", vehicle_ids=ids[1:], cargo="Wood", refit_capacity=20)
    ctx.check_eq(refitted["vehicles"][0]["capacity"], 20, "a small one")
    server.wait_ticks(10)
    found = capacities(ids)
    ctx.check_eq(found, {(name, v): capacity for name in ("server", "first", "second") for v, capacity in zip(ids, (60, 20))}, "the same everywhere")

    # A vehicle of somebody else.
    first.console("setting gui.mcp_server 0")
    first.wait_frames(5)
    other_port = free_port()
    for setting, value in (("mcp_server_port", other_port), ("mcp_server", 1), ("mcp_server_build", 1)):
        second.console(f"setting gui.{setting} {value}")
    second.wait_frames(5)
    other = McpClient(other_port)
    error = other.tool_error("clone_vehicle", vehicle_id=ids[0], **depot)
    ctx.check("only lets a company clone its own" in (error or ""), f"a competitor cannot clone it: {error}")
    options = other.tool("list_refit_options", vehicle_id=ids[0], cargo="Coal")["refit_options"][0]["variants"]
    ctx.check_eq([o["capacity"] for o in options if o.get("present")], [60], "but can see its size")
    for _ in range(20):
        listed = other.tool("list_refit_options", vehicle_id=ids[0])
        ctx.check_eq([g["cargoes"] for g in listed["refit_options"]], [["Coal"], ["Wood"]], "and all cargoes")
        server.wait_ticks(5)
    ctx.check_eq(capacities(ids), found, "the lists change nothing, on no side")

    server.wait_ticks(300)
    for name, b in (("server", server), ("client which asked", first), ("other client", second)):
        ctx.check(not [line for line in b.console("check_caches") if "mismatch" in line.lower()], f"caches of the {name} match the map")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
