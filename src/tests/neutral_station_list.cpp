/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file neutral_station_list.cpp Test which stations the list of neutral stations shows, and its kind filter. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include <functional>

#include "../station_type.h"
#include "../station_gui.h"

#include "../safeguards.h"

static constexpr Owner COMPANY{3};
static constexpr IndustryType OIL_RIG = 5;
static constexpr IndustryType FISHING_GROUNDS = 40;

TEST_CASE("Neutral station list - which stations are listed")
{
	/* Stations of industries have no owner. */
	CHECK(IsNeutralListStation(OWNER_NONE, false));
	/* Overseas stations are listed with and without a company in control. */
	CHECK(IsNeutralListStation(OWNER_NONE, true));
	CHECK(IsNeutralListStation(COMPANY, true));
	/* Stations of companies are not. */
	CHECK_FALSE(IsNeutralListStation(COMPANY, false));
	CHECK_FALSE(IsNeutralListStation(Owner::Begin(), false));
	CHECK_FALSE(IsNeutralListStation(OWNER_TOWN, false));
}

TEST_CASE("Neutral station list - served by the company")
{
	/* Used by the company and a rating over 1%: 3 of 255 is the first value over it. */
	CHECK(IsNeutralStationServed(true, true, 255));
	CHECK(IsNeutralStationServed(true, true, 175));
	CHECK(IsNeutralStationServed(true, true, 3));
	CHECK_FALSE(IsNeutralStationServed(true, true, 2));
	CHECK_FALSE(IsNeutralStationServed(true, true, 0));
	/* No cargo has a rating: nothing was ever picked up there. */
	CHECK_FALSE(IsNeutralStationServed(true, false, 175));
	/* The rating is of another company: this one does not use the station. */
	CHECK_FALSE(IsNeutralStationServed(false, true, 255));
	CHECK_FALSE(IsNeutralStationServed(false, false, 0));
}

TEST_CASE("Neutral station list - kind filter")
{
	SECTION("all kinds shows every neutral station") {
		CHECK(NeutralStationMatchesKind(NSK_ALL, true, IT_INVALID));
		CHECK(NeutralStationMatchesKind(NSK_ALL, false, OIL_RIG));
		CHECK(NeutralStationMatchesKind(NSK_ALL, false, FISHING_GROUNDS));
		CHECK(NeutralStationMatchesKind(NSK_ALL, false, IT_INVALID));
	}

	SECTION("overseas shows only overseas stations") {
		CHECK(NeutralStationMatchesKind(NSK_OVERSEAS, true, IT_INVALID));
		CHECK_FALSE(NeutralStationMatchesKind(NSK_OVERSEAS, false, OIL_RIG));
		CHECK_FALSE(NeutralStationMatchesKind(NSK_OVERSEAS, false, IT_INVALID));
	}

	SECTION("an industry type shows only the stations of that type of industry") {
		CHECK(NeutralStationMatchesKind(OIL_RIG, false, OIL_RIG));
		CHECK_FALSE(NeutralStationMatchesKind(OIL_RIG, false, FISHING_GROUNDS));
		CHECK(NeutralStationMatchesKind(FISHING_GROUNDS, false, FISHING_GROUNDS));
		CHECK_FALSE(NeutralStationMatchesKind(OIL_RIG, true, IT_INVALID));
		CHECK_FALSE(NeutralStationMatchesKind(OIL_RIG, true, OIL_RIG));
		CHECK_FALSE(NeutralStationMatchesKind(OIL_RIG, false, IT_INVALID));
		/* Industry type 0 is a valid type, not "all". */
		CHECK(NeutralStationMatchesKind(0, false, 0));
		CHECK_FALSE(NeutralStationMatchesKind(0, false, OIL_RIG));
	}
}
