"""
MCP server in multiplayer: while a client builds a long road with many corners, another company builds on its last tile. What
was built is removed again, also on slopes, where the game builds more than it was asked for, and nothing else is: a road
which was there stays, and the reported cost is the change of the money. With a road and with a tram track.
"""

import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import road_corners  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, find_site  # noqa: E402
from mp import Cluster  # noqa: E402
from ottd import free_port  # noqa: E402
from road_corners import MIDDLE, SIZE, TRAM  # noqa: E402


def run(ctx):
    # A long month, so that nothing else is paid during the test.
    config = {**CONFIG, **road_corners.TRAM_CONFIG, "economy": {"day_length_factor": 50}}
    cluster = Cluster(clients=2, session="cluster", root=ctx.out / "instances", seed=4242, company="new", debug="desync=2", server_config=config)
    ctx.clusters.append(cluster)
    ctx.instances += cluster.instances
    for inst in cluster.instances:
        inst.clean = False
        road_corners.add_tram_grf(inst.dir)
    cluster.start()
    clients = []
    for c in cluster.clients:
        b, port = c.bridge, free_port()
        b.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
        for setting in (f"mcp_server_port {port}", "mcp_server 1", "mcp_server_build 1"):
            b.console(f"setting gui.{setting}")
        b.wait_frames(5)
        clients.append(McpClient(port))
        clients[-1].tool("change_loan", action="increase", maximum=True)
    client, other = clients
    b = cluster.clients[0].bridge
    site = road_corners.Site(b, client, *find_site(b, SIZE, SIZE))
    x, y = site.x, site.y
    site.raise_land("one corner")

    # A straight road over the slope, then two rows in which every tile is a corner, so that it takes many commands.
    points = [(1, MIDDLE), (11, MIDDLE), (11, 8)]
    for i in range(11, 1, -1):
        points += [(i, 8 + i % 2), (i - 1, 8 + i % 2)]
    points += [(1, 11)]
    for i in range(1, 11):
        points += [(i, 11 + (i + 1) % 2), (i + 1, 11 + (i + 1) % 2)]
    points = [p for i, p in enumerate(points) if i == 0 or p != points[i - 1]]
    ex, ey = x + points[-1][0], y + points[-1][1]
    for name, key, arguments in (("road", "road_to", {}), ("tram track", "tram_to", TRAM)):
        # Something which was there: a piece of the way, and a road which only touches it.
        client.tool("build_road", x=x + 8, y=y + MIDDLE, to_x=x + 10, to_y=y + MIDDLE, **arguments)
        client.tool("build_road", x=x + 3, y=y + MIDDLE, to_x=x + 3, to_y=y + MIDDLE - 2, **arguments)
        estimate = client.tool("estimate_cost", tool="build_road_path", arguments={"points": site.way(*points), **arguments})
        ctx.check(estimate["possible"], f"{name}: possible at first ({estimate})")
        roads = lambda: [client.tool("get_tile", x=x + i, y=y + j).get(key) for j in range(SIZE) for i in range(SIZE)]  # noqa: E731, B023
        before, funds = roads(), site.money()

        answer: dict = {}
        worker = McpClient(client.port)
        thread = threading.Thread(target=lambda: answer.update(worker.tool("build_road_path", points=site.way(*points), **arguments)))  # noqa: B023
        thread.start()
        deadline = time.monotonic() + 20
        while key not in other.tool("get_tile", x=x + 1, y=y + MIDDLE) and time.monotonic() < deadline:
            pass
        other.tool("build_depot", x=ex, y=ey, type="train", direction="north-west")
        thread.join(40)
        ctx.check(answer and not answer["done"], f"{name}: it failed on the way ({answer})")
        ctx.check(f"({ex}, {ey})" in answer["error"], "the error names the tile")
        ctx.check(answer["charged_for_building"] > 0 and "left_behind" not in answer, "something was built and removed")
        ctx.check_eq(answer["cost"], funds - site.money(), "the cost is the change of the money")
        ctx.check_eq((answer["net_total"], answer["charged_for_building"] + answer["charged_for_removal"]), (answer["cost"],) * 2, "building and removing together")
        ctx.check(roads() == before, "the roads are as before")
        ctx.screenshot(b, name.replace(" ", "_"))
        other.tool("clear_tiles", x=ex, y=ey)
        client.tool("clear_tiles", x=x, y=y, to_x=x + SIZE - 1, to_y=y + MIDDLE)

    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
