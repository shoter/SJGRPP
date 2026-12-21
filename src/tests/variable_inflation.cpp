/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file variable_inflation.cpp Test the yearly change of inflation rates and their history. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../core/bitmath_func.hpp"
#include "../variable_inflation.h"
#include "../economy_type.h"

#include "../safeguards.h"

/** Random bits for ChangeInflationRate: change roll and direction roll, each 0..65535. */
static uint32_t Rnd(uint16_t change_roll, uint16_t direction_roll)
{
	return change_roll | (static_cast<uint32_t>(direction_roll) << 16);
}

TEST_CASE("ChangeInflationRate - chance of a change")
{
	/* Change roll 0 is below any non-zero chance. */
	CHECK(ChangeInflationRate(50, 30, 80, 80, Rnd(0, 0)) != 50);
	/* Chance 0: never changes. */
	CHECK(ChangeInflationRate(50, 30, 80, 0, Rnd(0, 0)) == 50);
	/* 80%: rolls below 80% of 65536 change, rolls at or above do not. */
	CHECK(ChangeInflationRate(50, 30, 80, 80, Rnd(52428, 0)) != 50);
	CHECK(ChangeInflationRate(50, 30, 80, 80, Rnd(52429, 0)) == 50);
	CHECK(ChangeInflationRate(50, 30, 80, 80, Rnd(65535, 0)) == 50);
	/* 100%: always changes. */
	CHECK(ChangeInflationRate(50, 30, 80, 100, Rnd(65535, 0)) != 50);
}

TEST_CASE("ChangeInflationRate - steps of 0.5%")
{
	CHECK(ChangeInflationRate(50, 30, 80, 100, Rnd(0, 0)) == 55);
	CHECK(ChangeInflationRate(50, 30, 80, 100, Rnd(0, 65535)) == 45);
}

TEST_CASE("ChangeInflationRate - direction depends on distance to the limits")
{
	/* At the minimum it always goes up, at the maximum always down. */
	for (uint32_t roll : {0u, 30000u, 65535u}) {
		CHECK(ChangeInflationRate(30, 30, 80, 100, Rnd(0, roll)) == 35);
		CHECK(ChangeInflationRate(80, 30, 80, 100, Rnd(0, roll)) == 75);
	}

	/* Count up-moves over all direction rolls: probability of up = (max - rate) / (max - min). */
	auto up_share = [](uint16_t rate) {
		uint up = 0;
		for (uint32_t roll = 0; roll < 65536; roll++) {
			if (ChangeInflationRate(rate, 30, 80, 100, Rnd(0, roll)) > rate) up++;
		}
		return up;
	};
	/* Exact shares of 65536 rolls, up to rounding of one roll. */
	auto near = [](uint value, uint expected) { return value + 1 >= expected && value <= expected + 1; };
	CHECK(near(up_share(55), 65536 / 2));
	CHECK(near(up_share(40), 65536 * 4 / 5));
	CHECK(near(up_share(70), 65536 / 5));
}

TEST_CASE("ChangeInflationRate - stays within the limits")
{
	/* A step never leaves the range. */
	CHECK(ChangeInflationRate(32, 30, 80, 100, Rnd(0, 65535)) >= 30);
	CHECK(ChangeInflationRate(78, 30, 80, 100, Rnd(0, 0)) <= 80);
	/* A rate outside the range (e.g. after a settings change) is clamped first. */
	CHECK(ChangeInflationRate(100, 30, 80, 0, Rnd(0, 0)) == 80);
	CHECK(ChangeInflationRate(10, 30, 80, 0, Rnd(0, 0)) == 30);
	/* Min above max: max is treated as min. */
	CHECK(ChangeInflationRate(50, 60, 40, 100, Rnd(0, 0)) == 60);
	/* Equal limits: fixed rate. */
	CHECK(ChangeInflationRate(50, 40, 40, 100, Rnd(0, 0)) == 40);
}

TEST_CASE("ApplyMonthlyInflation")
{
	/* Whole percent rates give the same result as the original formula. */
	for (uint64_t infl : {uint64_t{1} << 16, uint64_t{3} << 15, uint64_t{123456789}}) {
		for (uint8_t pct : {0, 2, 4, 8}) {
			CHECK(ApplyMonthlyInflation(infl, pct * 10) == infl + ((infl * pct * 54) >> 16));
		}
	}
	/* Twelve months at 5% is about 5%. */
	uint64_t infl = 1 << 16;
	for (int i = 0; i < 12; i++) infl = ApplyMonthlyInflation(infl, 50);
	CHECK(infl > (1 << 16) * 1048 / 1000);
	CHECK(infl < (1 << 16) * 1052 / 1000);
}

TEST_CASE("CumulativeInflationPercentTenths")
{
	CHECK(CumulativeInflationPercentTenths(1 << 16) == 0);
	CHECK(CumulativeInflationPercentTenths(2 << 16) == 1000);
	CHECK(CumulativeInflationPercentTenths(3 << 15) == 500);
}

TEST_CASE("VariableInflation history keeps the last 16 years")
{
	VariableInflation vi;
	for (int32_t year = 1950; year < 1950 + 20; year++) {
		InflationHistoryEntry e;
		e.year = year;
		vi.AddHistory(e);
	}
	CHECK(vi.history_count == INFLATION_HISTORY_YEARS);
	CHECK(vi.history[0].year == 1954);
	CHECK(vi.history[INFLATION_HISTORY_YEARS - 1].year == 1969);
}

/** History with the start of 2000, 2001 and 2002 at 1.0, 1.12 and 1.24 times the start. */
static VariableInflation RealTermsHistory()
{
	VariableInflation vi;
	const uint64_t values[] = {100 << 16, 112 << 16, 124 << 16};
	for (int i = 0; i < 3; i++) {
		InflationHistoryEntry e;
		e.year = 2000 + i;
		e.inflation_prices = values[i] / 100;
		vi.AddHistory(e);
	}
	return vi;
}

TEST_CASE("InflationPricesAt - known points and interpolation")
{
	const VariableInflation vi = RealTermsHistory();
	const uint64_t y2000 = vi.history[0].inflation_prices;
	const uint64_t y2001 = vi.history[1].inflation_prices;
	const uint64_t y2002 = vi.history[2].inflation_prices;
	/* Now: July 2002 (month 6), at 1.30 times the start. */
	const uint64_t now = (130 << 16) / 100;

	/* The present. */
	CHECK(InflationPricesAt(vi, now, 2002, 6, 0) == now);
	/* Start of the years in the history. */
	CHECK(InflationPricesAt(vi, now, 2002, 6, 6) == y2002);
	CHECK(InflationPricesAt(vi, now, 2002, 6, 18) == y2001);
	CHECK(InflationPricesAt(vi, now, 2002, 6, 30) == y2000);
	/* Within the current year: between the start of the year and the present. */
	CHECK(InflationPricesAt(vi, now, 2002, 6, 3) == y2002 + (now - y2002) * 3 / 6);
	CHECK(InflationPricesAt(vi, now, 2002, 6, 1) == y2002 + (now - y2002) * 5 / 6);
	/* Within an earlier year: between the starts of two years. */
	CHECK(InflationPricesAt(vi, now, 2002, 6, 12) == y2001 + (y2002 - y2001) * 6 / 12);
	CHECK(InflationPricesAt(vi, now, 2002, 6, 27) == y2000 + (y2001 - y2000) * 3 / 12);
}

TEST_CASE("InflationPricesAt - edges of the history")
{
	const VariableInflation vi = RealTermsHistory();
	const uint64_t now = (130 << 16) / 100;

	/* Older than the history: the oldest known inflation. */
	CHECK(InflationPricesAt(vi, now, 2002, 6, 31) == vi.history[0].inflation_prices);
	CHECK(InflationPricesAt(vi, now, 2002, 6, 500) == vi.history[0].inflation_prices);

	/* In January the entry of the current year is the present; the month before lies in the year before. */
	CHECK(InflationPricesAt(vi, vi.history[2].inflation_prices, 2002, 0, 0) == vi.history[2].inflation_prices);
	CHECK(InflationPricesAt(vi, vi.history[2].inflation_prices, 2002, 0, 1) == vi.history[1].inflation_prices + (vi.history[2].inflation_prices - vi.history[1].inflation_prices) * 11 / 12);

	/* A year missing from the history is bridged. */
	VariableInflation gap;
	gap.AddHistory(vi.history[0]);
	gap.AddHistory(vi.history[2]);
	CHECK(InflationPricesAt(gap, now, 2002, 6, 18) == vi.history[0].inflation_prices + (vi.history[2].inflation_prices - vi.history[0].inflation_prices) * 12 / 24);

	/* No history: only the present is known. */
	CHECK(InflationPricesAt(VariableInflation{}, now, 2002, 6, 40) == now);

	/* Inflation lowered by a cheat or script. */
	const uint64_t lower = (118 << 16) / 100;
	CHECK(InflationPricesAt(vi, lower, 2002, 6, 3) == vi.history[2].inflation_prices - (vi.history[2].inflation_prices - lower) * 3 / 6);
}

TEST_CASE("ConvertMoneyByInflation")
{
	/* No inflation between the two times. */
	CHECK(ConvertMoneyByInflation(1000, 1 << 16, 1 << 16) == 1000);
	CHECK(ConvertMoneyByInflation(1000, 5 << 16, 5 << 16) == 1000);
	/* To later money: the amount rises. */
	CHECK(ConvertMoneyByInflation(1000, 1 << 16, 2 << 16) == 2000);
	CHECK(ConvertMoneyByInflation(-1000, 1 << 16, 2 << 16) == -2000);
	CHECK(ConvertMoneyByInflation(1000, 2 << 16, 3 << 16) == 1500);
	CHECK(ConvertMoneyByInflation(0, 1 << 16, 9 << 16) == 0);
	/* To earlier money: the amount falls. */
	CHECK(ConvertMoneyByInflation(1000, 2 << 16, 1 << 16) == 500);
	CHECK(ConvertMoneyByInflation(1500, 3 << 15, 1 << 16) == 1000);
	/* Rounds towards zero. */
	CHECK(ConvertMoneyByInflation(1001, 2 << 16, 1 << 16) == 500);
	CHECK(ConvertMoneyByInflation(-1001, 2 << 16, 1 << 16) == -500);
	CHECK(ConvertMoneyByInflation(100, 3 << 16, 4 << 16) == 133);
	CHECK(ConvertMoneyByInflation(-100, 3 << 16, 4 << 16) == -133);
	/* Unknown inflation leaves the amount as it is. */
	CHECK(ConvertMoneyByInflation(1000, 0, 2 << 16) == 1000);
	/* Large amounts: exact while the result fits, capped when it does not. */
	CHECK(ConvertMoneyByInflation(INT64_C(4000000000000000000), 4 << 16, 1 << 16) == INT64_C(1000000000000000000));
	CHECK(ConvertMoneyByInflation(INT64_C(4000000000000000000), 4 << 16, 8 << 16) == INT64_C(8000000000000000000));
	CHECK(ConvertMoneyByInflation(INT64_C(4000000000000000000), 1 << 16, (UINT64_C(1) << 31) - 1) == INT64_MAX);
	CHECK(ConvertMoneyByInflation(INT64_C(-4000000000000000000), 1 << 16, (UINT64_C(1) << 31) - 1) == INT64_MIN);
	CHECK(ConvertMoneyByInflation(INT64_MAX, (UINT64_C(1) << 31) - 1, 1 << 16) == INT64_MAX / ((INT64_C(1) << 31) - 1) * 65536 + INT64_MAX % ((INT64_C(1) << 31) - 1) * 65536 / ((INT64_C(1) << 31) - 1));
}

TEST_CASE("EconomyToCalendarMonths")
{
	/* Calendar units: economy and calendar months are the same. */
	CHECK(EconomyToCalendarMonths(7, false, 0) == 7);
	CHECK(EconomyToCalendarMonths(7, false, 30) == 7);
	/* Wallclock units: an economy month is a minute. */
	CHECK(EconomyToCalendarMonths(7, true, 12) == 7);
	CHECK(EconomyToCalendarMonths(72, true, 24) == 36);
	CHECK(EconomyToCalendarMonths(6, true, 1) == 72);
	CHECK(EconomyToCalendarMonths(1, true, 24) == 1);
	CHECK(EconomyToCalendarMonths(1, true, 25) == 0);
	/* Frozen calendar: no calendar time passes. */
	CHECK(EconomyToCalendarMonths(72, true, 0) == 0);
}

TEST_CASE("AverageInflationRate - compounding")
{
	const uint64_t one = 1 << 16;
	/* Nothing changed: 0%. */
	CHECK(AverageInflationRate(one, one, 12) == 0);
	CHECK(AverageInflationRate(one, one, 500) == 0);
	/* One year: the rise of that year. */
	CHECK(AverageInflationRate(one, one * 105 / 100, 12) == 500);
	/* Doubling in 10 years is 7.18% a year, not 10%. */
	CHECK(AverageInflationRate(one, 2 * one, 120) == 718);
	/* 3.2 times the start after 30 years: 3.95% a year. */
	CHECK(AverageInflationRate(one, one * 32 / 10, 360) == 395);
	/* Only the ratio counts, not the base itself. */
	CHECK(AverageInflationRate(5 * one, 10 * one, 120) == 718);
	CHECK(AverageInflationRate(one * 7 / 2, one * 7 / 2 * 32 / 10, 360) == 395);
	/* Part of a year is scaled up to a year: 1% in 3 months is 4.06% a year. */
	CHECK(AverageInflationRate(one, one * 101 / 100, 3) == 406);
	/* Inflation lowered by a cheat or script: negative. */
	CHECK(AverageInflationRate(2 * one, one, 120) == -670);
}

TEST_CASE("AverageInflationRate - matches the monthly inflation")
{
	/* A fixed rate applied every month gives about that rate as the average, however long the game. */
	for (uint16_t rate : {20, 40, 55, 80}) {
		for (uint months : {1u, 12u, 60u, 240u, 600u}) {
			uint64_t infl = uint64_t{1} << 16;
			for (uint i = 0; i < months; i++) infl = ApplyMonthlyInflation(infl, rate);
			const int32_t average = AverageInflationRate(uint64_t{1} << 16, infl, months);
			CAPTURE(rate, months, average);
			/* The monthly formula is an approximation, which is a little above the nominal rate: 8% a year gives 8.2%. */
			CHECK(average >= rate * 10 - 3);
			CHECK(average <= rate * 10 + 22);
		}
	}

	/* Ten years at 3% and ten at 7% average to about 5%. */
	uint64_t infl = uint64_t{1} << 16;
	for (uint i = 0; i < 120; i++) infl = ApplyMonthlyInflation(infl, 30);
	for (uint i = 0; i < 120; i++) infl = ApplyMonthlyInflation(infl, 70);
	const int32_t average = AverageInflationRate(uint64_t{1} << 16, infl, 240);
	CHECK(average >= 495);
	CHECK(average <= 512);
}

TEST_CASE("AverageInflationRate - nothing to measure")
{
	const uint64_t one = 1 << 16;
	/* No time passed. */
	CHECK(AverageInflationRate(one, 2 * one, 0) == 0);
	/* Unknown baseline or inflation. */
	CHECK(AverageInflationRate(0, 2 * one, 120) == 0);
	CHECK(AverageInflationRate(one, 0, 120) == 0);
	/* A jump of the inflation in one month stays within the limits. */
	CHECK(AverageInflationRate(one, MAX_INFLATION, 1) == 9999999);
	CHECK(AverageInflationRate(MAX_INFLATION, one, 1) == -10000);
}

TEST_CASE("InflationBaselineMonths")
{
	CHECK(InflationBaselineMonths(1990, 1990, 0) == 0);
	CHECK(InflationBaselineMonths(1990, 1990, 7) == 7);
	CHECK(InflationBaselineMonths(1990, 1991, 0) == 12);
	CHECK(InflationBaselineMonths(1990, 2020, 5) == 365);
	/* A baseline in the future (the date was changed by a cheat). */
	CHECK(InflationBaselineMonths(1990, 1989, 11) == 0);
	CHECK(InflationBaselineMonths(1990, 1950, 0) == 0);
}

TEST_CASE("EnsureInflationBaseline - games without a saved baseline")
{
	const VariableInflation backup = _variable_inflation;

	/* A saved baseline is kept, also when the history starts later. */
	_variable_inflation = RealTermsHistory();
	_variable_inflation.history[0].inflation_payment = 1 << 16;
	_variable_inflation.base_year = 1950;
	_variable_inflation.base_prices = 3 << 15;
	_variable_inflation.base_payment = 5 << 14;
	EnsureInflationBaseline();
	CHECK(_variable_inflation.base_year == 1950);
	CHECK(_variable_inflation.base_prices == 3 << 15);
	CHECK(_variable_inflation.base_payment == 5 << 14);

	/* No baseline, as in a game saved by an older build: the oldest year of the history. */
	_variable_inflation = RealTermsHistory();
	for (uint i = 0; i < _variable_inflation.history_count; i++) _variable_inflation.history[i].inflation_payment = (1 << 16) + i * 1000;
	EnsureInflationBaseline();
	CHECK(_variable_inflation.base_year == 2000);
	CHECK(_variable_inflation.base_prices == _variable_inflation.history[0].inflation_prices);
	CHECK(_variable_inflation.base_payment == _variable_inflation.history[0].inflation_payment);

	/* A second call changes nothing, also after the history moved on. */
	const VariableInflation first = _variable_inflation;
	for (int32_t year = 2003; year < 2030; year++) {
		InflationHistoryEntry e;
		e.year = year;
		e.inflation_prices = e.inflation_payment = 9 << 16;
		_variable_inflation.AddHistory(e);
	}
	EnsureInflationBaseline();
	CHECK(_variable_inflation.history[0].year != 2000);
	CHECK(_variable_inflation.base_year == first.base_year);
	CHECK(_variable_inflation.base_prices == first.base_prices);
	CHECK(_variable_inflation.base_payment == first.base_payment);

	_variable_inflation = backup;
}
