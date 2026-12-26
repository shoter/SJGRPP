"""
Station window: below the accepted cargo it shows the cargo at the station and the most it can hold ('Capacity: 60 / 500').

Checks the numbers against the cargo and the tiles of the station, after a change of the setting for the storage per tile,
with a station of two tiles and while the cargo changes, that the line fits in the window, and that an overseas station,
which has no limited storage, does not show it.
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import widget  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from ottd import free_port  # noqa: E402
from transport import ROADSTOP_BUS, ROADTYPE_ROAD, Builder  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 3, "max_no_competitors": 0, "vehicle_breakdowns": 0},
    "economy": {"overseas_stations": 4, "inflation": "false"},
}
PER_TILE = 500             # default of station.capacity_per_tile
TICKS_PER_DAY = 74


def capacity_line(b, station: int) -> str:
    """The text of the capacity line of an open station window, without colour codes; empty if it has none."""
    b.wait_frames(2)
    for item in filter(None, b.get("station_view.storage")["station_view.storage"].split(";")):
        number, text = item.split(":", 1)
        if int(number) == station:
            return re.sub("[\ue000-\uf8ff]", "", text)
    raise AssertionError(f"the window of station {station} is not open")


def numbers(b, station: int) -> tuple[int, int]:
    match = re.fullmatch(r"Capacity: ([\d,]+) / ([\d,]+)", capacity_line(b, station))
    assert match is not None, capacity_line(b, station)
    return int(match[1].replace(",", "")), int(match[2].replace(",", ""))


def show(b, station: int) -> None:
    b.call("show", "station", sorted(b.objs("station")).index(station))
    b.wait_frames(3)


def run(ctx):
    port = free_port()
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config={**CONFIG, "gui": {"mcp_server": "true", "mcp_server_port": port}})
    b = inst.bridge
    client = McpClient(port)
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2)

    builder = Builder(b, log=lambda *_: None)
    builder.give_money(100_000_000)
    gmap = builder.fresh_map()
    towns = sorted((b.obj("town", t, "xy")["xy"] for t in b.objs("town")), key=lambda t: gmap.xy(t))
    road = builder.build_road_route(gmap.xy(towns[0]), gmap.xy(towns[1]), vehicles=2)
    station = road.stations[0]

    show(b, station)
    ctx.check_eq(numbers(b, station), (0, PER_TILE), "a new station of one tile is empty")

    b.step(40 * TICKS_PER_DAY)
    used, capacity = numbers(b, station)
    ctx.check(used > 0 and capacity == PER_TILE, f"passengers wait at the station ({used} of {capacity})")
    accept = next(w for w in b.widgets("StationView", station)["widgets"] if w.get("index") == widget("station_widget.h", "enum StationViewWidgets", "WID_SV_ACCEPT_RATING_LIST"))
    ctx.check(accept["height"] >= 20, f"the panel has room for two lines ({accept['height']} pixels)")
    ctx.screenshot(b, "station_window")

    b.console("setting station.capacity_per_tile 2000")
    b.step(1)
    ctx.check_eq(numbers(b, station)[1], 2000, "the setting changes the capacity in the window")

    # A second tile doubles it.
    tile = b.obj("station", station, "xy")["xy"]
    x, y = gmap.xy(tile)
    sites = [("BuildRoadStop", gmap.tile(x + dx, y + dy), 1, 1, ROADSTOP_BUS, drive_through, direction, ROADTYPE_ROAD, 0, 0, station, True)
             for dx in range(-5, 6) for dy in range(-5, 6) if gmap.inside(x + dx, y + dy) and (dx, dy) != (0, 0)
             for drive_through, direction in ((True, 0), (True, 1), (False, 0), (False, 1), (False, 2), (False, 3))]
    results = builder.test_many(sites)
    ctx.note(f"errors of the sites: {sorted({str(r.get('error')) for r in results})}")
    site = next((s for s, r in zip(sites, results) if r["success"]), None)
    built = site is not None and builder.cmd(*site)["success"]
    ctx.check(built, "a second stop is added to the station")
    ctx.check_eq(numbers(b, station)[1], 4000, "two tiles hold twice as much")

    # The amount is all cargo at the station, and follows it while buses load and passengers arrive.
    amounts = set()
    for _ in range(12):
        b.step(5 * TICKS_PER_DAY)
        cargo = client.tool("get_station", id=station)["cargo"]
        waiting = sum(c["waiting"] for c in cargo.values())
        used = numbers(b, station)[0]
        ctx.check_eq(used, waiting, "the window shows the sum of the cargo at the station")
        amounts.add(used)
    ctx.check(len(amounts) > 3, f"the amount changes with the cargo ({sorted(amounts)})")
    ctx.screenshot(b, "two_tiles")

    b.click_widget("StationView", station, widget("station_widget.h", "enum StationViewWidgets", "WID_SV_ACCEPTS_RATINGS"))
    b.wait_frames(2)
    ctx.screenshot(b, "ratings")

    overseas = sorted(builder.overseas_stations())[0]
    show(b, overseas)
    ctx.check_eq(capacity_line(b, overseas), "", "an overseas station has no capacity line")
    ctx.screenshot(b, "overseas")
