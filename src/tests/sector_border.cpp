/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file sector_border.cpp Tests for the sector borders, as drawn on the smallmap. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../map_func.h"
#include "../sector_func.h"

#include "../safeguards.h"

static const SectorBorderSides NO_BORDER{};
static const SectorBorderSides SOUTH_WEST{SectorBorderSide::SouthWest};
static const SectorBorderSides SOUTH_EAST{SectorBorderSide::SouthEast};
static const SectorBorderSides BOTH{SectorBorderSide::SouthWest, SectorBorderSide::SouthEast};

/**
 * A 64 by 64 map with three sectors:
 * sector 0 where x < 16, sector 1 where x >= 16 and y < 32, sector 2 where x >= 16 and y >= 32.
 */
static void MakeThreeSectors()
{
	AllocateMap(64, 64);
	InitializeSectorMap();
	for (uint y = 0; y < Map::SizeY(); y++) {
		for (uint x = 0; x < Map::SizeX(); x++) {
			SetTileSector(TileXY(x, y), SectorID(x < 16 ? 0 : (y < 32 ? 1 : 2)));
		}
	}
}

static void ClearSectors()
{
	InitializeSectorMap();
	DeallocateMap();
}

TEST_CASE("Sector borders - no sectors, no borders")
{
	AllocateMap(64, 64);
	InitializeSectorMap();
	CHECK(GetSectorBorderSides(TileXY(15, 31)) == NO_BORDER);
	CHECK(GetSectorBorderSides(TileXY(0, 0)) == NO_BORDER);
	ClearSectors();
}

TEST_CASE("Sector borders - sides of a tile")
{
	MakeThreeSectors();

	/* Inside a sector. */
	CHECK(GetSectorBorderSides(TileXY(5, 5)) == NO_BORDER);
	CHECK(GetSectorBorderSides(TileXY(40, 10)) == NO_BORDER);
	CHECK(GetSectorBorderSides(TileXY(40, 50)) == NO_BORDER);

	/* The border is reported by the tile before it, not by the tile after it. */
	CHECK(GetSectorBorderSides(TileXY(15, 5)) == SOUTH_WEST);
	CHECK(GetSectorBorderSides(TileXY(16, 5)) == NO_BORDER);
	CHECK(GetSectorBorderSides(TileXY(40, 31)) == SOUTH_EAST);
	CHECK(GetSectorBorderSides(TileXY(40, 32)) == NO_BORDER);

	/* Where the three sectors meet. */
	CHECK(GetSectorBorderSides(TileXY(15, 31)) == SOUTH_WEST);
	CHECK(GetSectorBorderSides(TileXY(16, 31)) == SOUTH_EAST);
	CHECK(GetSectorBorderSides(TileXY(15, 32)) == SOUTH_WEST);

	/* The edge of the map is not a border. */
	CHECK(GetSectorBorderSides(TileXY(63, 10)) == NO_BORDER);
	CHECK(GetSectorBorderSides(TileXY(40, 63)) == NO_BORDER);
	CHECK(GetSectorBorderSides(TileXY(63, 63)) == NO_BORDER);

	ClearSectors();
}

TEST_CASE("Sector borders - every border is reported exactly once")
{
	MakeThreeSectors();

	uint south_west = 0;
	uint south_east = 0;
	for (uint y = 0; y < Map::SizeY(); y++) {
		for (uint x = 0; x < Map::SizeX(); x++) {
			const SectorBorderSides sides = GetSectorBorderSides(TileXY(x, y));
			if (sides.Test(SectorBorderSide::SouthWest)) south_west++;
			if (sides.Test(SectorBorderSide::SouthEast)) south_east++;
		}
	}
	CHECK(south_west == 64); // The line x = 16, over the whole height of the map.
	CHECK(south_east == 48); // The line y = 32, where x >= 16.

	ClearSectors();
}

TEST_CASE("Sector borders - tiles without a sector")
{
	MakeThreeSectors();
	SetTileSector(TileXY(5, 5), SectorID::Invalid());

	CHECK(GetSectorBorderSides(TileXY(5, 5)) == BOTH);
	CHECK(GetSectorBorderSides(TileXY(4, 5)) == SOUTH_WEST);
	CHECK(GetSectorBorderSides(TileXY(5, 4)) == SOUTH_EAST);

	ClearSectors();
}

TEST_CASE("Sector borders - zoomed out map")
{
	MakeThreeSectors();

	/* With one pixel for 8 by 8 tiles, the block is compared with the blocks next to it. */
	CHECK(GetSectorBorderSides(TileXY(8, 0), 8) == SOUTH_WEST);
	CHECK(GetSectorBorderSides(TileXY(0, 0), 8) == NO_BORDER);
	CHECK(GetSectorBorderSides(TileXY(16, 24), 8) == SOUTH_EAST);
	CHECK(GetSectorBorderSides(TileXY(8, 24), 8) == SOUTH_WEST);
	CHECK(GetSectorBorderSides(TileXY(16, 32), 8) == NO_BORDER);

	/* The last block has no neighbour. */
	CHECK(GetSectorBorderSides(TileXY(56, 24), 8) == SOUTH_EAST);
	CHECK(GetSectorBorderSides(TileXY(56, 56), 8) == NO_BORDER);

	ClearSectors();
}
