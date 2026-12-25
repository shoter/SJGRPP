"""
MCP server: tram tracks with every turn, and straight on, over every kind of slope. The estimate, also of two steps which meet in
the corner, has to tell what building does, for the same price, and what is refused must not cost anything.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import road_corners  # noqa: E402
from mcp_server_build import CONFIG  # noqa: E402


def run(ctx):
    road_corners.check_slopes(ctx, road_corners.start(ctx, CONFIG), "a tram track", road_corners.TRAM)
