"""Roads and tram tracks over every kind of slope through the MCP server, for the scenarios which test that."""

from __future__ import annotations

import itertools
import shutil
import struct
from pathlib import Path

from mcp_client import McpClient
from ottd import free_port

SIZE = 13
MIDDLE = SIZE // 2
SIDES = {"north-east": (-1, 0), "south-west": (1, 0), "north-west": (0, -1), "south-east": (0, 1)}
TURNS = [(a, b) for a in ("north-east", "south-west") for b in ("north-west", "south-east")]
STRAIGHTS = [("north-east", "south-west"), ("north-west", "south-east")]
# The corners of tiles which are raised, as the tile whose northern corner it is; twice for a steep slope.
SLOPES = {
    "one corner": [(0, 0)],
    "two corners": [(0, 0), (1, 0)],
    "two opposite corners": [(0, 0), (1, 1)],
    "three corners": [(0, 0), (1, 0), (0, 1)],
    "steep slope": [(0, 0), (0, 0)],
}
TRAM = {"road_type": "ELRL"}
TRAM_CONFIG = {"newgrf": {"harness_tram.grf": ""}}
# The land is cleared so often that the limits for companies would be reached.
NO_LIMITS = {"construction": {"clear_frame_burst": 1 << 30, "terraform_frame_burst": 1 << 30}}


def tram_grf() -> bytes:
    """A NewGRF which adds a tram, as the game has none of its own and only then allows tram tracks."""
    sprites = [
        struct.pack("<I", 2),
        b"\x08\x07HTRM" + b"Harness tram\0" + b"A tram for the tests\0",
        # Action 0 for one road vehicle: introduced in 1920, never outdated, and a tram.
        b"\x00\x01\x04\x01\x00" + b"\x00" + struct.pack("<H", 0) + b"\x03\xff" + b"\x04\xff" + b"\x1c\x01",
    ]
    return b"".join(struct.pack("<H", len(s)) + b"\xff" + s for s in sprites) + b"\0\0"


def add_tram_grf(folder: Path) -> None:
    """Put the NewGRF into the personal folder of an instance which is started with clean=False."""
    shutil.rmtree(folder / "data", ignore_errors=True)
    (folder / "data").mkdir(parents=True)
    (folder / "data" / "harness_tram.grf").write_bytes(tram_grf())


class Site:
    """A flat area on which roads are built and removed again."""

    def __init__(self, b, client: McpClient, x: int, y: int):
        self.b, self.client, self.x, self.y = b, client, x, y

    def snapshot(self) -> dict:
        return self.b.tiles(self.x, self.y, SIZE, SIZE)

    def money(self) -> int:
        return self.client.tool("get_company")["money"]

    def way(self, *points) -> str:
        return " ".join(f"{self.x + px},{self.y + py}" for px, py in points)

    def turn(self, tile, a: str, c: str) -> str:
        """A way of two tiles from one side to a tile, and two tiles to another side."""
        end = lambda side: (tile[0] + 2 * SIDES[side][0], tile[1] + 2 * SIDES[side][1])  # noqa: E731
        return self.way(end(a), tile, end(c))

    def possible(self, points: str, **arguments) -> bool:
        return self.client.tool("estimate_cost", tool="build_road_path", arguments={"points": points, **arguments})["possible"]

    def clear(self, border: int = 0) -> None:
        """Clear everything but a border."""
        last = SIZE - 1 - border
        self.client.tool_error("clear_tiles", x=self.x + border, y=self.y + border, to_x=self.x + last, to_y=self.y + last)

    def raise_land(self, slope: str) -> None:
        for cx, cy in SLOPES[slope]:
            self.client.tool("shape_land", x=self.x + MIDDLE + cx, y=self.y + MIDDLE + cy, action="raise")

    def flatten(self) -> None:
        self.clear()
        self.client.tool_error("shape_land", x=self.x, y=self.y, to_x=self.x + SIZE, to_y=self.y + SIZE, action="level")


def start(ctx, base: dict) -> Site:
    """A game in which the company can build roads and tram tracks."""
    from mcp_server_build import find_site
    port = free_port()
    config = {**base, **TRAM_CONFIG, **NO_LIMITS, "gui": {"mcp_server": "true", "mcp_server_port": port, "mcp_server_build": "true", "autosave_on_exit": "false"}}
    add_tram_grf(ctx.out / "instances" / "solo")
    b = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=config, clean=False).bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    site = Site(b, McpClient(port), *find_site(b, SIZE, SIZE))
    site.clear()
    return site


def try_way(site: Site, name: str, points: str, arguments: dict) -> dict:
    """Estimate a way at once and in two steps, build it, and compare. Returns the estimate; the land is cleared again."""
    client = site.client
    arguments = {"points": points, **arguments}
    legs = [{"tool": "build_road_path", "arguments": {**arguments, "points": " ".join(leg)}} for leg in itertools.pairwise(points.split())]
    before, funds = site.snapshot(), site.money()
    estimate = client.tool("estimate_cost", tool="build_road_path", arguments=arguments)
    batch = client.tool("estimate_batch", steps=legs)
    assert (site.snapshot(), site.money()) == (before, funds), f"{name}: an estimate changed something"
    if estimate["possible"]:
        result = client.tool("build_road_path", **arguments)
        paid = funds - site.money()
        assert result["done"] and result["cost"] == estimate["cost"] == paid, f"{name}: {estimate}, {result}, paid {paid}"
        site.clear(border=3)
        assert not any(t.get("type") == "road" for t in client.tool("find_tiles", x=site.x, y=site.y, width=SIZE, height=SIZE, type="road")["tiles"]), f"{name}: not cleared"
    else:
        error = client.tool_error("build_road_path", **arguments)
        assert error == estimate["reason"], f"{name}: {estimate}, but {error}"
        assert (site.snapshot(), site.money()) == (before, funds), f"{name}: refused, but something changed"
    plain = batch["possible"] and not any(step.get("assumed") for step in batch["steps"])
    assert plain == estimate["possible"], f"{name}: one step {estimate}, a step for each part {batch}"
    assert not plain or batch["cost"] == estimate["cost"], f"{name}: one step {estimate}, a step for each part {batch}"
    return estimate


def check_slopes(ctx, site: Site, what: str, arguments: dict) -> None:
    """All turns and straight ways over all tiles with raised corners."""
    corners = set()
    for slope in SLOPES:
        site.raise_land(slope)
        tiles = [(MIDDLE + dx, MIDDLE + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)]
        raised = {t: site.client.tool("get_tile", x=site.x + t[0], y=site.y + t[1]).get("raised_corners") for t in tiles}
        counts = {"turn": [0, 0], "straight": [0, 0]}
        for (tile, at), (a, c) in itertools.product(raised.items(), TURNS + STRAIGHTS):
            if not at:
                continue
            shape = "turn" if (a, c) in TURNS else "straight"
            estimate = try_way(site, f"{slope}, {at} at {tile}, {a} to {c}", site.turn(tile, a, c), arguments)
            counts[shape][estimate["possible"]] += 1
            if slope == "one corner":
                corners.add(at[0])
                if shape == "turn" and not estimate["possible"]:
                    expected = f"({site.x + tile[0]}, {site.y + tile[1]}): {what} cannot turn here, {at[0]} corner raised"
                    ctx.check_eq(estimate["reason"], expected, f"{a} to {c}")
        ctx.check(sum(counts["turn"]) >= 4 and sum(counts["straight"]) >= 2, f"{slope}: the estimates tell what happens (not possible, possible: {counts})")
        if slope == "one corner":
            ctx.check_eq(corners, {"north", "east", "south", "west"}, "each corner was raised")
            ctx.check(counts["turn"][0] > 0 and counts["straight"][0] == 0, "some turns are refused, no straight one is")
        site.flatten()
    estimate = try_way(site, "flat land", site.turn((MIDDLE, MIDDLE), *TURNS[0]), arguments)
    ctx.check(estimate["possible"], f"a turn on flat land, for the estimated cost ({estimate})")
