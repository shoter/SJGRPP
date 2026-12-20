/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_growth.h Year-on-year growth of the quarterly figures of a company. */

#ifndef COMPANY_GROWTH_H
#define COMPANY_GROWTH_H

#include "core/overflowsafe_type.hpp"

#include <optional>

/** Number of quarters in a year. */
static constexpr uint GROWTH_QUARTERS_PER_YEAR = 4;

/** Number of quarters of history needed for one year-on-year growth figure: a year and the year before it. */
static constexpr uint GROWTH_QUARTERS_NEEDED = 2 * GROWTH_QUARTERS_PER_YEAR;

/**
 * Get the change of an amount from one year to the next, in percent of the amount of the first year.
 * The change is relative to the absolute amount of the first year, so that going from a loss to a smaller loss or to
 * a profit is growth.
 * @param current The amount of the later year.
 * @param previous The amount of the year before it.
 * @return The change in whole percent, rounded towards zero; nothing when the amount of the year before is zero.
 */
inline std::optional<int64_t> YearOnYearGrowthPercent(int64_t current, int64_t previous)
{
	if (previous == 0) return std::nullopt;

	OverflowSafeInt64 base = previous;
	if (base < 0) base = -base;

	OverflowSafeInt64 change = current;
	change -= previous;
	change *= 100;
	return (change / base).base();
}

/**
 * Get the number of year-on-year growth figures which a history of quarters gives.
 * @param valid_quarters Number of quarters in the history.
 * @return Number of quarters for which YearOnYearGrowthPercentAt can give a figure.
 */
inline uint YearOnYearGrowthFigures(uint valid_quarters)
{
	return valid_quarters < GROWTH_QUARTERS_NEEDED ? 0 : valid_quarters - GROWTH_QUARTERS_NEEDED + 1;
}

/**
 * Get the year-on-year growth at a quarter of a history of quarterly amounts: the sum of the four quarters ending
 * with that quarter, compared with the sum of the four quarters before those.
 * @param valid_quarters Number of quarters in the history.
 * @param quarter The quarter, 0 for the newest one.
 * @param quarter_value Function giving the amount of a quarter of the history, 0 for the newest one.
 * @return The change in whole percent; nothing when the history is too short or the year before sums to zero.
 */
template <typename F>
std::optional<int64_t> YearOnYearGrowthPercentAt(uint valid_quarters, uint quarter, F &&quarter_value)
{
	if (quarter >= YearOnYearGrowthFigures(valid_quarters)) return std::nullopt;

	OverflowSafeInt64 current = 0;
	OverflowSafeInt64 previous = 0;
	for (uint i = 0; i < GROWTH_QUARTERS_PER_YEAR; i++) {
		current += OverflowSafeInt64(quarter_value(quarter + i));
		previous += OverflowSafeInt64(quarter_value(quarter + GROWTH_QUARTERS_PER_YEAR + i));
	}
	return YearOnYearGrowthPercent(current.base(), previous.base());
}

#endif /* COMPANY_GROWTH_H */
