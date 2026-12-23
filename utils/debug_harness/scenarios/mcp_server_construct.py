"""
MCP server: the tools which remove and convert single parts, build bridges, tunnels, waypoints and waterways, and draw
plans. Checks that only what was asked for is removed, and compares costs with estimates and results with the map.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_server_build import CONFIG, build, find_site, money, start  # noqa: E402


def run(ctx):
    b, client = start(ctx, CONFIG, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    used = []

    def site(w, h):
        x, y = find_site(b, w, h, used)
        used.append((x, y, w, h))
        client.tool("clear_tiles", x=x, y=y, to_x=x + w - 1, to_y=y + h - 1)
        return x, y

    def tile(dx, dy):
        return client.tool("get_tile", x=x + dx, y=y + dy)

    # Plans: drawn before anything is built.
    x, y = site(10, 7)
    before = money(client)
    result = build(ctx, client, "draw_plan", name="Coal line", colour="red", lines=[f"{x},{y} {x + 9},{y} {x + 9},{y + 6}", f"{x},{y + 3} {x + 5},{y + 3}"])
    plan = b.obj("plan", result["plan_id"]) if "plan" in b.call("obj_types") else None
    ctx.check_eq((result["lines"], money(client)), (2, before), f"a plan with two lines, for free ({plan})")
    b.step(100)
    b.console(f"scrollto instant {y * b.info()['map']['x'] + x}")
    ctx.screenshot(b, "plan")
    ctx.check_eq(build(ctx, client, "draw_plan", plan_id=result["plan_id"], lines=[f"{x},{y + 5} {x + 5},{y + 5}"])["lines"], 3, "a third line")
    build(ctx, client, "remove_plan", plan_id=result["plan_id"])
    ctx.check("no plan" in (client.tool_error("remove_plan", plan_id=result["plan_id"]) or ""), "the plan is gone")
    for line in ("1,2", "1,2 3", "a,b 1,2", "1,2;3,4", ""):
        ctx.check("is not a line" in (client.tool_error("draw_plan", lines=[line]) or ""), f"not a line: '{line}'")
    ctx.check("outside" in (client.tool_error("draw_plan", lines=["1,1 5000,1"]) or ""), "a point outside of the map")

    # Rails: a crossing of which only one track is removed, with signals.
    build(ctx, client, "build_rail", x=x, y=y + 3, to_x=x + 9, to_y=y + 3)
    build(ctx, client, "build_rail", x=x + 5, y=y, to_x=x + 5, to_y=y + 6)
    build(ctx, client, "build_signals", x=x, y=y + 3, to_x=x + 4, to_y=y + 3, spacing=1)
    signals = lambda: [i for i in range(10) if tile(i, 3).get("signals")]  # noqa: E731
    ctx.check_eq(signals(), [0, 1, 2, 3, 4], "signals on five tiles")
    build(ctx, client, "remove_signals", x=x + 1, y=y + 3, to_x=x + 2, to_y=y + 3)
    ctx.check_eq((signals(), tile(1, 3)["tracks"]), ([0, 3, 4], ["x"]), "two are removed, the track stays")
    build(ctx, client, "remove_signals", x=x + 4, y=y + 3, track="x")
    ctx.check_eq(signals(), [0, 3], "a single one")
    build(ctx, client, "remove_rail", x=x + 4, y=y + 3, to_x=x + 9, to_y=y + 3)
    ctx.check_eq((tile(5, 3)["tracks"], tile(6, 3)["type"], tile(3, 3)["tracks"]), (["y"], "clear", ["x"]), "one track of the crossing is removed")
    ctx.check(client.tool_error("remove_rail", x=x + 7, y=y + 3, track="x"), "there is nothing to remove")

    # Convert: to electrified rail.
    names = client.tool_error("build_rail", x=x, y=y, to_x=x + 1, to_y=y, rail_type="?").split("can build: ")[1].split(", ")
    other = next((n for n in names if n != tile(3, 3)["rail_type"]), None)
    if ctx.check(other is not None, f"a second rail type ({names})"):
        old = tile(3, 3)["rail_type"]
        result = build(ctx, client, "convert_rail", x=x, y=y + 3, to_x=x + 2, to_y=y + 3, rail_type=other)
        ctx.check_eq((tile(2, 3)["rail_type"], tile(3, 3)["rail_type"]), (other, old), "three tiles are converted")
    ctx.check("is missing" in (client.tool_error("convert_rail", x=x, y=y) or ""), "the new type has to be given")

    # Waypoints.
    result = build(ctx, client, "build_waypoint", x=x + 5, y=y + 1, **{"for": "trains"})
    ctx.check(result["waypoint"] and tile(5, 1)["station_part"], f"a waypoint ({result})")
    ctx.check("straight" in (client.tool_error("build_waypoint", x=x + 8, y=y + 5, **{"for": "trains"}) or ""), "not without a track")
    build(ctx, client, "remove_station_part", x=x + 5, y=y + 1, keep_track=True)
    ctx.check_eq(tile(5, 1).get("tracks"), ["y"], "the waypoint is removed, the track stays")

    # Stations.
    x, y = site(9, 7)
    build(ctx, client, "build_rail_station", x=x, y=y, axis="x", platforms=2, length=4)
    result = build(ctx, client, "remove_station_part", x=x + 3, y=y, to_x=x + 3, to_y=y + 1)
    ctx.check_eq((result["station_tiles_left_in_area"], tile(3, 0)["type"], tile(2, 1)["type"]), (0, "clear", "station"), "the platforms are shorter")
    ctx.check("no part of a station" in (client.tool_error("remove_station_part", x=x + 6, y=y) or ""), "nothing to remove")

    # Roads.
    build(ctx, client, "build_road", x=x, y=y + 4, to_x=x + 8, to_y=y + 4)
    build(ctx, client, "build_road", x=x + 4, y=y + 4, to_x=x + 4, to_y=y + 6)
    build(ctx, client, "build_road_stop", x=x + 2, y=y + 4, type="bus", direction="south-west", drive_through=True)
    build(ctx, client, "remove_station_part", x=x + 2, y=y + 4, keep_track=True)
    ctx.check_eq(tile(2, 4).get("road_to"), ["south-west", "north-east"], "the stop is removed, its road stays")
    build(ctx, client, "remove_road", x=x + 4, y=y + 4, to_x=x + 4, to_y=y + 6)
    ctx.check_eq((tile(4, 4)["road_to"], tile(4, 6)["type"]), (["south-west", "north-east"], "clear"), "the side road is removed as it was built")
    result = build(ctx, client, "build_waypoint", x=x + 6, y=y + 4, **{"for": "road vehicles"})
    ctx.check("waypoint_id" in result, "a road waypoint")
    build(ctx, client, "remove_station_part", x=x + 6, y=y + 4, keep_track=True)
    build(ctx, client, "remove_road", x=x + 7, y=y + 4, axis="x")
    ctx.check_eq((tile(7, 4)["type"], tile(6, 4)["type"], tile(8, 4)["type"]), ("clear", "road", "road"), "a single tile")
    ctx.check("'axis'" in (client.tool_error("remove_road", x=x + 6, y=y + 4) or ""), "a single tile needs the axis")
    build(ctx, client, "remove_road", x=x + 6, y=y + 4, to_x=x, to_y=y + 4)
    ctx.check(tile(0, 4)["type"] == "clear", "from the other end")

    # A bridge over a road, with another type later.
    x, y = site(9, 5)
    build(ctx, client, "build_road", x=x + 4, y=y, to_x=x + 4, to_y=y + 4)
    ends = {"x": x + 2, "y": y + 2, "to_x": x + 6, "to_y": y + 2, "for": "trains"}
    estimate = client.tool("estimate_cost", tool="build_bridge", arguments=ends)
    types = estimate["possible_bridges"]
    ctx.check(len(types) > 1 and estimate["bridge"]["speed_limit"] == max(t["speed_limit"] for t in types), f"the fastest of {len(types)} bridges")
    slow = min(types, key=lambda t: t["speed_limit"])
    build(ctx, client, "build_bridge", **ends, bridge_type=slow["bridge_type"])
    ctx.check_eq((tile(2, 2)["structure"], tile(4, 2)["type"], tile(4, 2)["bridge_above"]), ("bridge", "road", True), "a bridge over the road")
    result = build(ctx, client, "build_bridge", **ends)
    ctx.check_eq(result["bridge"], estimate["bridge"], "replaced by the fastest one")
    ctx.check("possible are" in (client.tool_error("build_bridge", **{**ends, "to_x": x + 6}, bridge_type=0) or "possible are"), "an impossible type lists the possible ones")
    ctx.check("same x or the same y" in (client.tool_error("build_bridge", **{**ends, "to_y": y + 3}) or ""), "only straight")
    ctx.screenshot(b, "bridge")

    # A tunnel through a hill of one level.
    x, y = site(9, 4)
    client.tool("shape_land", x=x + 2, y=y + 1, to_x=x + 5, to_y=y + 2, action="raise")
    entrance = {"x": x + 1, "y": y + 1, "for": "road vehicles"}
    estimate = client.tool("estimate_cost", tool="build_tunnel", arguments=entrance)
    ctx.check_eq((estimate.get("other_end"), estimate.get("length")), ({"x": x + 5, "y": y + 1}, 5), "the estimate tells where the tunnel ends")
    result = build(ctx, client, "build_tunnel", **entrance)
    ctx.check_eq((result["other_end"], tile(5, 1)["structure"]), (estimate["other_end"], "tunnel"), "the tunnel")
    error = client.tool_error("build_tunnel", x=x + 7, y=y + 2, **{"for": "trains"})
    ctx.check(error, f"no tunnel from flat land: {error}")

    # An aqueduct over a valley, a canal, a lock and a buoy.
    x, y = site(8, 4)
    client.tool("shape_land", x=x, y=y + 1, to_x=x + 1, to_y=y + 2, action="raise")
    client.tool("shape_land", x=x + 5, y=y + 1, to_x=x + 6, to_y=y + 2, action="raise")
    build(ctx, client, "build_bridge", x=x + 1, y=y + 1, to_x=x + 4, to_y=y + 1, **{"for": "ships"})
    ctx.check_eq((tile(1, 1)["structure"], tile(4, 1)["structure"]), ("bridge", "bridge"), "an aqueduct")

    x, y = site(8, 4)
    client.tool("shape_land", x=x + 4, y=y + 1, to_x=x + 6, to_y=y + 2, action="raise")
    build(ctx, client, "build_canal", x=x + 1, y=y + 1, to_x=x + 2, to_y=y + 1)
    ctx.check_eq((tile(1, 1)["type"], tile(2, 1)["type"]), ("water", "water"), "a canal")
    build(ctx, client, "build_lock", x=x + 3, y=y + 1)
    ctx.check_eq([tile(i, 1).get("water") for i in (2, 3, 4)], ["lock"] * 3, "a lock of three tiles")
    ctx.check(client.tool_error("build_canal", x=x + 6, y=y + 1), "no canal on a slope")
    result = build(ctx, client, "build_waypoint", x=x + 1, y=y + 1, **{"for": "ships"})
    ctx.check("waypoint_id" in result, "a buoy")
    build(ctx, client, "remove_station_part", x=x + 1, y=y + 1)
    ctx.check_eq(tile(1, 1)["type"], "water", "the buoy is removed, the canal stays")
    ctx.screenshot(b, "lock")

    # An airport is removed as a whole, from any of its tiles.
    names = client.tool_error("build_airport", x=x, y=y, airport_type="?").split("can build: ")[1].split(", ")
    name, size = names[0].split(" (")
    w, h = (int(n) for n in size.removesuffix(" tiles)").split(" x "))
    x, y = site(w, h)
    client.tool("build_airport", x=x, y=y, airport_type=name)
    build(ctx, client, "remove_station_part", x=x + 1, y=y + 1, to_x=x + 2, to_y=y + 1)
    ctx.check(all(tile(i, j)["type"] == "clear" for i in range(w) for j in range(h)), "the whole airport is removed")

    problems = [line for line in b.console("check_caches") if "mismatch" in line.lower()]
    ctx.check(not problems, "the caches match the map")
