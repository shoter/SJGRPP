"""
MCP server in multiplayer: a client builds stops with designs and takes many pictures, for which its game draws parts of the
map which no player looks at. All games have to have the same stops, and the clients have to stay in sync.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import station_grf as grf  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, find_site  # noqa: E402
from mcp_server_designs import decode_png  # noqa: E402
from ottd import free_port  # noqa: E402

PICTURES = 30
TICKS_AFTERWARDS = 500  # a desync shows up within the 100 ticks between two checks


def run(ctx):
    port = free_port()
    cluster = ctx.cluster(clients=2, seed=4242, company="new", debug="desync=2", server_config={**CONFIG, "newgrf": {grf.FILE: ""}}, content=grf.make_content(ctx.out / "content"))
    server = cluster.server.bridge
    first, second = [c.bridge for c in cluster.clients]
    for c in (first, second):
        c.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
    for setting, value in (("mcp_server_port", port), ("mcp_server", 1), ("mcp_server_build", 1)):
        first.console(f"setting gui.{setting} {value}")
    first.wait_frames(5)
    client = McpClient(port)
    client.tool("change_loan", action="increase", maximum=True)

    x, y = find_site(first, 9, 3)
    client.tool("build_road", x=x, y=y + 1, to_x=x + 8, to_y=y + 1)
    common = {"y": y, "type": "bus", "direction": "south-east"}
    built = client.tool("build_road_stop", x=x, design={"class_id": grf.CLASS, "index": grf.MAST}, **common)
    copied = client.tool("build_road_stop", x=x + 7, copy_design_from={"x": x, "y": y}, separate_station=True, **common)
    ctx.check_eq((built["design"], copied["design"]), (grf.design(grf.MAST),) * 2, "both stops have the design")

    # Vehicles which drive around, so that there is something which changes.
    client.tool("build_depot", x=x + 4, y=y, type="road", direction="south-east")
    bus = next(e for e in client.tool("list_engines", type="road", limit=200)["engines"] if e["cargo"] == "Passengers")
    ids = client.tool("buy_vehicles", engine_id=bus["id"], count=2, depot_x=x + 4, depot_y=y)["vehicle_ids"]
    for vehicle in ids:
        client.tool("add_orders", vehicle_id=vehicle, orders=[{"station_id": s["station_id"]} for s in (built, copied)])
    client.tool("start_stop_vehicles", vehicle_ids=ids, action="start")
    server.wait_ticks(100)

    seen = set()
    for i in range(PICTURES):
        info, png = client.image("get_screenshot", x=x + 4, y=y + 1, zoom=("normal", "in_2x", "out_2x")[i % 3], transparent_buildings=i % 2 == 1)
        seen.add(decode_png(png)[2])
        server.wait_ticks(5)
    ctx.check(len(seen) > 6, f"the buses move in the pictures ({len(seen)} different ones)")
    server.wait_ticks(TICKS_AFTERWARDS)

    fields = [[b.obj("vehicle", v, "random_bits", "reliability_spd_dec") for v in ids] for b in (server, first, second)]
    ctx.check(fields[0] == fields[1] == fields[2], f"the vehicles are the same everywhere ({fields[0]})")
    tiles = [[b.console(f"dump_tile {(y << 7) + x + dx}") for dx in (0, 7)] for b in (server, first, second)]
    ctx.check(all(tiles[0]) and tiles[0] == tiles[1] == tiles[2], f"the stops are the same everywhere ({tiles[0]})")
