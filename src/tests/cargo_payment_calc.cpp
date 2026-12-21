/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file cargo_payment_calc.cpp Test the calculations of the cargo payment calculator. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../cargo_payment_calc.h"

#include <vector>

#include "../safeguards.h"

TEST_CASE("GetCargoCalcTransitTicks - trains, road vehicles and ships")
{
	/* A tile is 16 steps of 192 progress, the vehicles move speed * 3/2 progress per tick: 2048 / speed ticks per tile. */
	for (VehicleType type : { VehicleType::Train, VehicleType::Road, VehicleType::Ship }) {
		CHECK(GetCargoCalcTransitTicks(type, 1, 2048, 1) == 1);
		CHECK(GetCargoCalcTransitTicks(type, 1, 100, 1) == 21);
		CHECK(GetCargoCalcTransitTicks(type, 100, 100, 1) == 2048);
		CHECK(GetCargoCalcTransitTicks(type, 100, 200, 1) == 1024);
		CHECK(GetCargoCalcTransitTicks(type, 200, 100, 1) == 4096);
		/* The plane speed factor is for aircraft only. */
		CHECK(GetCargoCalcTransitTicks(type, 100, 100, 4) == 2048);
	}
}

TEST_CASE("GetCargoCalcTransitTicks - aircraft")
{
	/* A step is 256 progress and an aircraft moves twice per tick: 2048 / speed ticks per tile at plane speed 1. */
	CHECK(GetCargoCalcTransitTicks(VehicleType::Aircraft, 100, 100, 1) == 2048);
	CHECK(GetCargoCalcTransitTicks(VehicleType::Aircraft, 100, 800, 1) == 256);
	/* Aircraft move at 1/plane_speed of their speed. */
	CHECK(GetCargoCalcTransitTicks(VehicleType::Aircraft, 100, 800, 4) == 1024);
	CHECK(GetCargoCalcTransitTicks(VehicleType::Aircraft, 100, 800, 0) == 256);
}

TEST_CASE("GetCargoCalcTransitTicks - edge cases")
{
	CHECK(GetCargoCalcTransitTicks(VehicleType::Train, 0, 100, 1) == 0);
	CHECK(GetCargoCalcTransitTicks(VehicleType::Train, 0, 0, 1) == 0);
	/* A vehicle which stands still never arrives. */
	CHECK(GetCargoCalcTransitTicks(VehicleType::Train, 1, 0, 1) == UINT32_MAX);
	CHECK(GetCargoCalcTransitTicks(VehicleType::Aircraft, 1, 0, 1) == UINT32_MAX);
	/* Huge distances do not overflow. */
	CHECK(GetCargoCalcTransitTicks(VehicleType::Train, 999999, 1, 1) == 2047997952u);
	CHECK(GetCargoCalcTransitTicks(VehicleType::Train, 3000000, 1, 1) == UINT32_MAX);
	CHECK(GetCargoCalcTransitTicks(VehicleType::Train, 999999, 2048, 1) == 999999);
	CHECK(GetCargoCalcTransitTicks(VehicleType::Aircraft, UINT32_MAX, 1, 255) == UINT32_MAX);
}

TEST_CASE("GetCargoCalcTransitPeriods - whole cargo aging periods of 185 ticks")
{
	CHECK(GetCargoCalcTransitPeriods(0) == 0);
	CHECK(GetCargoCalcTransitPeriods(184) == 0);
	CHECK(GetCargoCalcTransitPeriods(185) == 1);
	CHECK(GetCargoCalcTransitPeriods(2048) == 11);
	CHECK(GetCargoCalcTransitPeriods(UINT32_MAX) == UINT16_MAX);
}

TEST_CASE("GetCargoCalcIncomePerTile")
{
	CHECK(GetCargoCalcIncomePerTile(3705, 100) == 37);
	CHECK(GetCargoCalcIncomePerTile(3705, 1) == 3705);
	CHECK(GetCargoCalcIncomePerTile(3705, 1000) == 3);
	CHECK(GetCargoCalcIncomePerTile(0, 100) == 0);
	/* A vehicle which did not travel. */
	CHECK(GetCargoCalcIncomePerTile(3705, 0) == 3705);
	CHECK(GetCargoCalcIncomePerTile(INT64_C(5000000000000), 999999) == INT64_C(5000005));
}

TEST_CASE("GetCargoCalcRateShare")
{
	CHECK(GetCargoCalcRateShare(1000, 1000) == 100);
	CHECK(GetCargoCalcRateShare(870, 1000) == 87);
	CHECK(GetCargoCalcRateShare(875, 1000) == 88);
	CHECK(GetCargoCalcRateShare(874, 1000) == 87);
	CHECK(GetCargoCalcRateShare(1, 1000) == 0);
	CHECK(GetCargoCalcRateShare(5, 1000) == 1);
	/* Rounding of the parts never gives more than everything. */
	CHECK(GetCargoCalcRateShare(1001, 1000) == 100);
	CHECK(GetCargoCalcRateShare(0, 1000) == 0);
	CHECK(GetCargoCalcRateShare(0, 0) == 0);
	CHECK(GetCargoCalcRateShare(100, 0) == 0);
	CHECK(GetCargoCalcRateShare(-5, 1000) == 0);
	CHECK(GetCargoCalcRateShare(INT64_C(4000000000000), INT64_C(8000000000000)) == 50);
}

TEST_CASE("GetCargoCalcIncome - an amount which fits is paid at once")
{
	std::vector<uint> parts;
	auto income = [&parts](uint part) { parts.push_back(part); return Money(part * 3); };

	CHECK(GetCargoCalcIncome(100, 100, income) == 300);
	CHECK(parts == std::vector<uint>{100});

	parts.clear();
	CHECK(GetCargoCalcIncome(0, 100, income) == 0);
	CHECK(parts.empty());

	parts.clear();
	CHECK(GetCargoCalcIncome(5, 0, income) == 15);
	CHECK(parts == std::vector<uint>{5});
}

TEST_CASE("GetCargoCalcIncome - a large amount is paid in parts which do not overflow")
{
	std::vector<uint> parts;
	auto income = [&parts](uint part) { parts.push_back(part); return Money(part * 3); };

	/* 2^32 / 512 / 100000 tiles = 83 units at once. */
	CHECK(GetCargoCalcIncome(1000, 100000, income) == 3000);
	CHECK(parts == std::vector<uint>{83, 1000 % 83});
	for (uint part : parts) CHECK(static_cast<uint64_t>(part) * 100000 * CARGO_CALC_MAX_TIME_FACTOR <= UINT32_MAX);

	/* No rest when the amount is a multiple of the part. */
	parts.clear();
	CHECK(GetCargoCalcIncome(830, 100000, income) == 2490);
	CHECK(parts == std::vector<uint>{83});

	/* The largest numbers of the calculator. */
	parts.clear();
	CHECK(GetCargoCalcIncome(999999, 999999, income) == 2999997);
	for (uint part : parts) CHECK(static_cast<uint64_t>(part) * 999999 * CARGO_CALC_MAX_TIME_FACTOR <= UINT32_MAX);
}
