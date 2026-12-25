"""
MCP server: roads with corners on slopes together with other things: a batch, steps which meet in a corner, roads and tram
tracks which are there, crossings, and find_road_path, which must not lead across a slope twice.
"""

import itertools
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import road_corners  # noqa: E402
from mcp_server_build import CONFIG, build  # noqa: E402
from road_corners import MIDDLE, SIDES, SIZE, TRAM, TURNS  # noqa: E402


def run(ctx):
    site = road_corners.start(ctx, CONFIG)
    b, client, x, y, way = site.b, site.client, site.x, site.y, site.way
    state = lambda: (site.snapshot(), site.money())  # noqa: E731

    # The tile of the report: only the east corner is raised.
    site.raise_land("one corner")
    tile = (MIDDLE, MIDDLE - 1)
    ctx.check_eq(client.tool("get_tile", x=x + tile[0], y=y + tile[1])["raised_corners"], ["east"], "the slope")
    points = next(p for p in (site.turn(tile, a, c) for a, c in TURNS) if not site.possible(p))
    expected = f"({x + tile[0]}, {y + tile[1]}): a road cannot turn here, east corner raised"
    before = state()
    result = client.tool("execute_batch", steps=[{"tool": "build_road_path", "arguments": {"points": points}}])
    ctx.check_eq((result["done"], result["cost"], result["error"]), (False, 0, expected), "a batch refuses it")
    ctx.check(state() == before, "nothing is built or paid")

    # Two steps which meet there.
    first, corner, last = points.split()
    xy = lambda point: tuple(map(int, point.split(",")))  # noqa: E731
    line = lambda a, c: {"tool": "build_road", "arguments": {"x": xy(a)[0], "y": xy(a)[1], "to_x": xy(c)[0], "to_y": xy(c)[1]}}  # noqa: E731
    batch = client.tool("estimate_batch", steps=[line(first, corner), line(corner, last)])
    ctx.check(not batch["possible"] and batch["steps"][0]["possible"] and expected in batch["steps"][1]["reason"], f"build_road is tested together too ({batch['steps'][1]})")
    lower = {"tool": "shape_land", "arguments": {"x": x + MIDDLE, "y": y + MIDDLE, "action": "lower"}}
    batch = client.tool("estimate_batch", steps=[lower, line(first, corner), line(corner, last)])
    ctx.check(batch["steps"][2].get("assumed") and expected in batch["steps"][2]["because"], f"assumed when the land is changed before ({batch['steps'][2]})")
    batch = client.tool("estimate_batch", steps=[line(first, corner), {"tool": "build_road_path", "arguments": {"points": f"{corner} {last}", **TRAM}}])
    ctx.check(batch["steps"][1].get("assumed") and corner.replace(",", ", ") in batch["steps"][1]["because"], f"a tram track on a road of an earlier step ({batch['steps'][1]})")

    # A turn off a road which is there.
    client.tool("build_road", **line(first, corner)["arguments"])
    before = state()
    ctx.check_eq(client.tool_error("build_road_path", points=f"{corner} {last}"), expected, "the halves which are there count")
    ctx.check(state() == before, "nothing is built or paid")
    b.console(f"scrollto instant {(y + tile[1]) * b.info()['map']['x'] + x + tile[0]}")
    b.step(20)
    ctx.screenshot(b, "slope")
    site.flatten()

    # Flat land: junctions, and a way which crosses itself.
    result = build(ctx, client, "build_road_path", points=way((1, 1), (6, 1), (6, 6), (3, 6), (3, 0)))
    ctx.check_eq(result["tiles_with_new_road"], 19, "a crossing is one tile")
    build(ctx, client, "build_road_path", points=way((6, 3), (9, 3), (9, 6), (6, 6)))
    ctx.check_eq(sorted(client.tool("get_tile", x=x + 6, y=y + 3)["road_to"]), ["north-west", "south-east", "south-west"], "a junction with a road which was there")
    batch = client.tool("estimate_batch", steps=[{"tool": "build_road_path", "arguments": {"points": way((1, 9), (5, 9))}}] * 2)
    ctx.check(not batch["possible"] and "already" in batch["steps"][1]["reason"], f"the same road twice ({batch['steps'][1]})")
    site.flatten()

    # Where a road cannot turn, a way straight over the slope, round, and across it is not possible either.
    site.raise_land("one corner")
    (tx, ty), a, c = next(((MIDDLE + dx, MIDDLE + dy), a, c) for dx in (-1, 0) for dy in (-1, 0) for a, c in TURNS if not site.possible(site.turn((MIDDLE + dx, MIDDLE + dy), a, c)))
    (ax, ay), (cx, cy) = SIDES[a], SIDES[c]
    at = lambda i, j: (tx + i * ax + j * cx, ty + i * ay + j * cy)  # noqa: E731
    free = {at(i, 0) for i in range(-2, 4)} | {at(0, j) for j in range(-2, 4)} | {at(-2, -1), at(-2, -2), at(-1, -2)}
    for i, j in itertools.product(range(SIZE), repeat=2):
        if (i, j) not in free:
            client.tool_error("build_rail", x=x + i, y=y + j, track="upper")
    round_trip = way(at(3, 0), at(-2, 0), at(-2, -2), at(0, -2), at(0, 3))
    ctx.check(not site.possible(round_trip), "the way across itself is refused")
    (sx, sy), (ex, ey) = at(3, 0), at(0, 3)
    found = client.tool("find_road_path", from_x=x + sx, from_y=y + sy, to_x=x + ex, to_y=y + ey)
    roads = [p["points"] for p in found.get("missing", {}).get("pieces", []) if p["what"] == "road"]
    ctx.check(round_trip not in roads and all(site.possible(p) for p in roads), f"find_road_path only returns what can be built ({found})")
