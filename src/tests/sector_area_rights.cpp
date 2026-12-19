/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file sector_area_rights.cpp Tests for 'is this area in the sectors of a company', as used to hide industries on the smallmap. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../map_func.h"
#include "../sector_base.h"
#include "../sector_func.h"
#include "../tilearea_type.h"

#include "../safeguards.h"

static const CompanyID FIRST{0};
static const CompanyID SECOND{1};

/**
 * A 64 by 64 map with sector 0 where x < 16, sector 1 where 16 <= x < 32, sector 2 where 32 <= x < 48 and no sector
 * where x >= 48. The first company owns rights in sector 0, both companies in sector 1, nobody in sector 2.
 */
static void MakeSectors()
{
	AllocateMap(64, 64);
	InitializeSectorMap();
	_sector_pool.CleanPool();
	REQUIRE(Sector::CanAllocateItem(3)); // Builds with full asserts insist on this check before items are created.
	for (uint i = 0; i < 3; i++) Sector::Create();
	for (uint y = 0; y < Map::SizeY(); y++) {
		for (uint x = 0; x < Map::SizeX(); x++) {
			SetTileSector(TileXY(x, y), x < 48 ? SectorID(x / 16) : SectorID::Invalid());
		}
	}
	Sector::Get(SectorID(0))->rights.Set(FIRST);
	Sector::Get(SectorID(1))->rights.Set(FIRST);
	Sector::Get(SectorID(1))->rights.Set(SECOND);
}

static void ClearSectors()
{
	_sector_pool.CleanPool();
	InitializeSectorMap();
	DeallocateMap();
}

TEST_CASE("Sector rights in an area - map without sectors")
{
	AllocateMap(64, 64);
	InitializeSectorMap();
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(4, 4), 3, 3), FIRST));
	DeallocateMap();
}

TEST_CASE("Sector rights in an area - inside one sector")
{
	MakeSectors();

	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(4, 4), 3, 3), FIRST));
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(4, 4), 3, 3), SECOND));

	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(20, 4), 3, 3), FIRST));
	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(20, 4), 3, 3), SECOND));

	/* A sector nobody owns rights in. */
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(36, 4), 3, 3), FIRST));
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(36, 4), 3, 3), SECOND));

	/* Tiles without a sector. */
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(52, 4), 3, 3), FIRST));

	/* A single tile, and the corner of the map. */
	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(0, 0), 1, 1), FIRST));
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(61, 61), 3, 3), FIRST));

	ClearSectors();
}

TEST_CASE("Sector rights in an area - on a border")
{
	MakeSectors();

	/* One corner in an owned sector is enough, whichever corner it is. */
	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(14, 4), 4, 4), SECOND));  // Sectors 0 and 1: the far corners.
	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(30, 4), 4, 4), SECOND));  // Sectors 1 and 2: the near corners.
	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(30, 4), 4, 4), FIRST));
	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(31, 4), 2, 1), FIRST));

	/* Sector 2 and no sector. */
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(46, 4), 4, 4), FIRST));

	/* Just past the border. */
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(32, 4), 4, 4), FIRST));
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(15, 4), 1, 1), SECOND));
	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(16, 4), 1, 1), SECOND));

	ClearSectors();
}

TEST_CASE("Sector rights in an area - rights given up")
{
	MakeSectors();

	CHECK(CompanyHasSectorRightsInArea(TileArea(TileXY(4, 4), 3, 3), FIRST));
	Sector::Get(SectorID(0))->rights.Reset(FIRST);
	CHECK_FALSE(CompanyHasSectorRightsInArea(TileArea(TileXY(4, 4), 3, 3), FIRST));

	ClearSectors();
}
