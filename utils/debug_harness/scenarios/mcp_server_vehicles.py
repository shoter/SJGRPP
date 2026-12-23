"""
MCP server: ships, aircraft, overseas stations and car ferries. Builds an air route, a line to an overseas station and
a car ferry with buses, and reads all vehicles and stations through the MCP server until each special state (vehicle
overseas, bus aboard a ferry, aircraft and ships under way) was seen, comparing them with the game.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_client import McpClient  # noqa: E402
from ottd import free_port  # noqa: E402
from overseas import CONFIG  # noqa: E402
from transport import Builder  # noqa: E402

NO_VEHICLE = 0xFFFFF


def run(ctx):
    port = free_port()
    config = {**CONFIG, "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
              "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false"}}
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=config)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    for _ in range(10):
        b.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    towns = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]
    far = max(towns, key=lambda p: abs(p[0] - towns[0][0]) + abs(p[1] - towns[0][1]))

    air = builder.build_air_route(towns[0], far)
    overseas = builder.build_overseas_route(towns[0])
    ferry = builder.build_car_ferry_route(towns[0])

    client = McpClient(port)
    ctx.check_eq(client.tool("list_vehicles", type="aircraft")["total"], len(air.vehicles), "the setting of openttd.cfg starts the server; the aircraft are listed")
    station = client.tool("get_station", id=overseas.overseas)
    ctx.note(f"overseas station: {station['overseas']}")
    ctx.check(station["overseas"]["country"] and station["overseas"]["distance_km"] > 0, "country and distance of the overseas station")
    tile = client.tool("get_tile", x=station["x"], y=station["y"])
    ctx.check_eq((tile["type"], tile["station_part"]), ("station", "overseas"), "tile of the overseas station")
    airport = client.tool("get_station", id=air.stations[0])
    ctx.check("airport" in airport["facilities"] and airport["airport"]["name"], f"the airport ({airport['airport']})")

    seen: dict[str, dict] = {}
    for _ in range(300):
        for brief in client.all_pages("list_vehicles", "vehicles"):
            if brief["status"] not in seen:
                full = client.tool("get_vehicle", id=brief["id"])
                raw = b.obj("vehicle", brief["id"], "ferry_carrier", "overseas_station")
                seen[brief["status"]] = {**full, "raw": raw}
        if {"overseas", "aboard a ferry"} <= seen.keys() and any(v["type"] == "aircraft" and v["speed"] > 0 for v in client.tool("list_vehicles", type="aircraft")["vehicles"]):
            break
        b.step(74)
    ctx.note(f"seen: {sorted(seen)}")

    trip = seen.get("overseas")
    if ctx.check(trip is not None, "a vehicle was overseas"):
        ctx.check_eq(trip["overseas_trip"]["station_id"], trip["raw"]["overseas_station"], "it is there through its overseas station")
        ctx.check(trip["overseas_trip"]["days_left"] >= 0 and "x" not in trip, f"with the days until it is back, and it is nowhere on the map ({trip['overseas_trip']})")
    aboard = seen.get("aboard a ferry")
    if ctx.check(aboard is not None, "a bus was aboard the car ferry"):
        ctx.check(aboard["type"] == "road" and aboard["raw"]["ferry_carrier"] in ferry.vehicles, "it is a road vehicle on the ferry")
    aircraft = client.tool("get_vehicle", id=air.vehicles[0])
    ctx.check(1 <= len(aircraft["units"]) <= 2, f"an aircraft has no units for its shadow and rotor ({aircraft['units']})")
    ctx.check(client.tool("list_vehicles", type="ship")["total"] >= 1, "the ships are listed")
