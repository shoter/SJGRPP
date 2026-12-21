/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file used_vehicle.cpp Test the age limit of used vehicles generated at the start of the game. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../used_vehicle.h"

#include "../safeguards.h"

static CalTime::DateDelta Days(int32_t days) { return CalTime::DateDelta{days}; }

TEST_CASE("GetUsedVehicleMaxAgeYears - limited by the time since introduction")
{
	/* 15 year lifespan, as Engine::GetLifeLengthInDays counts it. */
	const CalTime::DateDelta life = Days(15 * DAYS_IN_LEAP_YEAR);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(0)) == 0);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(DAYS_IN_YEAR - 1)) == 0);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(DAYS_IN_YEAR)) == 1);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(3 * DAYS_IN_YEAR + 200)) == 3);
}

TEST_CASE("GetUsedVehicleMaxAgeYears - limited by the lifespan")
{
	CHECK(GetUsedVehicleMaxAgeYears(Days(15 * DAYS_IN_LEAP_YEAR), Days(40 * DAYS_IN_YEAR)) == 15);
	CHECK(GetUsedVehicleMaxAgeYears(Days(1 * DAYS_IN_LEAP_YEAR), Days(40 * DAYS_IN_YEAR)) == 1);
	CHECK(GetUsedVehicleMaxAgeYears(Days(0), Days(40 * DAYS_IN_YEAR)) == 0);
}

TEST_CASE("GetUsedVehicleMaxAgeYears - engine introduced in the future")
{
	/* Engines available before their introduction date (e.g. via cheats or NewGRF) must not give a negative age. */
	CHECK(GetUsedVehicleMaxAgeYears(Days(15 * DAYS_IN_LEAP_YEAR), Days(-500)) == 0);
}

TEST_CASE("GetUsedVehicleDiscountPercent - percent of the price of a new vehicle")
{
	CHECK(GetUsedVehicleDiscountPercent(100000, 100000) == 0);
	CHECK(GetUsedVehicleDiscountPercent(95000, 100000) == 5);
	CHECK(GetUsedVehicleDiscountPercent(65000, 100000) == 35);
	CHECK(GetUsedVehicleDiscountPercent(25000, 100000) == 75);
	CHECK(GetUsedVehicleDiscountPercent(274944, 366592) == 25);
}

TEST_CASE("GetUsedVehicleDiscountPercent - rounds to the nearest percent")
{
	CHECK(GetUsedVehicleDiscountPercent(9951, 10000) == 0);
	CHECK(GetUsedVehicleDiscountPercent(9950, 10000) == 1);
	CHECK(GetUsedVehicleDiscountPercent(6551, 10000) == 34);
	CHECK(GetUsedVehicleDiscountPercent(6550, 10000) == 35);
	CHECK(GetUsedVehicleDiscountPercent(1, 3) == 67);
}

TEST_CASE("GetUsedVehicleDiscountPercent - stays between 0 and 100")
{
	/* A used vehicle is never shown as more expensive than a new one. */
	CHECK(GetUsedVehicleDiscountPercent(120000, 100000) == 0);
	/* Models that cost nothing, or have a negative price from a NewGRF, have no discount. */
	CHECK(GetUsedVehicleDiscountPercent(0, 0) == 0);
	CHECK(GetUsedVehicleDiscountPercent(-50, -100) == 0);
	CHECK(GetUsedVehicleDiscountPercent(0, 100000) == 100);
	CHECK(GetUsedVehicleDiscountPercent(-5, 100000) == 100);
	/* Large prices do not overflow. */
	CHECK(GetUsedVehicleDiscountPercent(Money{INT64_C(30000000000000000)}, Money{INT64_C(40000000000000000)}) == 25);
}

TEST_CASE("GetUsedVehicleRefitCargo - the cargo the list is filtered by")
{
	CHECK(GetUsedVehicleRefitCargo(CargoType{0}) == CargoType{0});
	CHECK(GetUsedVehicleRefitCargo(CargoType{5}) == CargoType{5});
	CHECK(GetUsedVehicleRefitCargo(CargoType{NUM_CARGO - 1}) == CargoType{NUM_CARGO - 1});
}

TEST_CASE("GetUsedVehicleRefitCargo - no refit without a cargo")
{
	/* 'All cargo types' and 'None' leave the vehicle as it is. */
	CHECK(GetUsedVehicleRefitCargo(CargoFilterCriteria::CF_ANY) == INVALID_CARGO);
	CHECK(GetUsedVehicleRefitCargo(CargoFilterCriteria::CF_NONE) == INVALID_CARGO);
	CHECK(GetUsedVehicleRefitCargo(INVALID_CARGO) == INVALID_CARGO);
}
