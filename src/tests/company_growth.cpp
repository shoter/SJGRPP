/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_growth.cpp Test the year-on-year growth of the quarterly figures of a company. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../company_growth.h"

#include <vector>

#include "../safeguards.h"

TEST_CASE("YearOnYearGrowthPercent - change in percent of the year before")
{
	CHECK(YearOnYearGrowthPercent(150, 100) == 50);
	CHECK(YearOnYearGrowthPercent(100, 100) == 0);
	CHECK(YearOnYearGrowthPercent(75, 100) == -25);
	CHECK(YearOnYearGrowthPercent(300, 100) == 200);
	CHECK(YearOnYearGrowthPercent(0, 100) == -100);
	/* A profit turning into a loss is a fall of more than 100%. */
	CHECK(YearOnYearGrowthPercent(-50, 100) == -150);
}

TEST_CASE("YearOnYearGrowthPercent - rounds towards zero")
{
	CHECK(YearOnYearGrowthPercent(1004, 1000) == 0);
	CHECK(YearOnYearGrowthPercent(1019, 1000) == 1);
	CHECK(YearOnYearGrowthPercent(996, 1000) == 0);
	CHECK(YearOnYearGrowthPercent(981, 1000) == -1);
	CHECK(YearOnYearGrowthPercent(2, 3) == -33);
	CHECK(YearOnYearGrowthPercent(5, 3) == 66);
}

TEST_CASE("YearOnYearGrowthPercent - loss in the year before")
{
	/* A smaller loss is growth, a larger loss is not. */
	CHECK(YearOnYearGrowthPercent(-50, -100) == 50);
	CHECK(YearOnYearGrowthPercent(-150, -100) == -50);
	CHECK(YearOnYearGrowthPercent(-100, -100) == 0);
	/* From a loss to a profit of the same size. */
	CHECK(YearOnYearGrowthPercent(100, -100) == 200);
	CHECK(YearOnYearGrowthPercent(0, -100) == 100);
}

TEST_CASE("YearOnYearGrowthPercent - nothing to compare with")
{
	CHECK(YearOnYearGrowthPercent(100, 0) == std::nullopt);
	CHECK(YearOnYearGrowthPercent(-100, 0) == std::nullopt);
	CHECK(YearOnYearGrowthPercent(0, 0) == std::nullopt);
}

TEST_CASE("YearOnYearGrowthPercent - extreme amounts do not overflow")
{
	CHECK(YearOnYearGrowthPercent(INT64_MAX, 1) == INT64_MAX);
	CHECK(YearOnYearGrowthPercent(INT64_MIN, 1) == INT64_MIN);
	CHECK(YearOnYearGrowthPercent(INT64_MAX, INT64_MIN) == 1);
	CHECK(YearOnYearGrowthPercent(INT64_MIN, INT64_MAX) == -1);
	CHECK(YearOnYearGrowthPercent(INT64_MAX, INT64_MAX) == 0);
	CHECK(YearOnYearGrowthPercent(1'000'000'000'000'000, 1'000'000'000'000) == 99'900);
}

TEST_CASE("YearOnYearGrowthFigures - eight quarters give the first figure")
{
	CHECK(YearOnYearGrowthFigures(0) == 0);
	CHECK(YearOnYearGrowthFigures(4) == 0);
	CHECK(YearOnYearGrowthFigures(7) == 0);
	CHECK(YearOnYearGrowthFigures(8) == 1);
	CHECK(YearOnYearGrowthFigures(9) == 2);
	CHECK(YearOnYearGrowthFigures(24) == 17);
}

TEST_CASE("YearOnYearGrowthPercentAt - four quarters against the four before them")
{
	/* Newest quarter first. */
	const std::vector<int64_t> history = {400, 300, 200, 100, 100, 100, 100, 100, 50, 0, -250, 40};
	auto value = [&](uint quarter) { return history.at(quarter); };
	const uint valid = static_cast<uint>(history.size());

	/* 1000 after 400. */
	CHECK(YearOnYearGrowthPercentAt(valid, 0, value) == 150);
	/* 300 + 200 + 100 + 100 = 700 after 100 + 100 + 100 + 50 = 350. */
	CHECK(YearOnYearGrowthPercentAt(valid, 1, value) == 100);
	/* 500 after 250. */
	CHECK(YearOnYearGrowthPercentAt(valid, 2, value) == 100);
	/* 400 after 100 + 50 + 0 - 250 = -100: relative to the size of the loss. */
	CHECK(YearOnYearGrowthPercentAt(valid, 3, value) == 500);
	/* 400 after 50 + 0 - 250 + 40 = -160. */
	CHECK(YearOnYearGrowthPercentAt(valid, 4, value) == 350);
	/* The year before is not complete. */
	CHECK(YearOnYearGrowthPercentAt(valid, 5, value) == std::nullopt);
	CHECK(YearOnYearGrowthPercentAt(valid, 11, value) == std::nullopt);
	CHECK(YearOnYearGrowthPercentAt(valid, 100, value) == std::nullopt);
}

TEST_CASE("YearOnYearGrowthPercentAt - short or empty history")
{
	const std::vector<int64_t> history = {10, 20, 30, 40, 5, 5, 5, 5};
	auto value = [&](uint quarter) { return history.at(quarter); };

	CHECK(YearOnYearGrowthPercentAt(0, 0, value) == std::nullopt);
	CHECK(YearOnYearGrowthPercentAt(7, 0, value) == std::nullopt);
	CHECK(YearOnYearGrowthPercentAt(8, 0, value) == 400);
	CHECK(YearOnYearGrowthPercentAt(8, 1, value) == std::nullopt);
}

TEST_CASE("YearOnYearGrowthPercentAt - year before sums to zero")
{
	const std::vector<int64_t> no_income = {10, 20, 30, 40, 0, 0, 0, 0};
	CHECK(YearOnYearGrowthPercentAt(8, 0, [&](uint quarter) { return no_income.at(quarter); }) == std::nullopt);

	const std::vector<int64_t> cancels_out = {10, 20, 30, 40, 70, -70, 5, -5};
	CHECK(YearOnYearGrowthPercentAt(8, 0, [&](uint quarter) { return cancels_out.at(quarter); }) == std::nullopt);
}
