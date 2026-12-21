/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file variable_inflation.cpp Inflation rates that change from year to year, and their history. */

#include "stdafx.h"
#include "variable_inflation.h"
#include "economy_func.h"
#include "economy_type.h"
#include "core/overflowsafe_type.hpp"
#include "settings_type.h"
#include "date_func.h"
#include "core/random_func.hpp"
#include "window_func.h"

#include <algorithm>
#include <cmath>

#include "safeguards.h"

VariableInflation _variable_inflation;

/**
 * Add an entry to the end of the history, dropping the oldest entry when the history is full.
 * @param entry The entry to add.
 */
void VariableInflation::AddHistory(const InflationHistoryEntry &entry)
{
	if (this->history_count == INFLATION_HISTORY_YEARS) {
		std::move(this->history.begin() + 1, this->history.end(), this->history.begin());
		this->history_count--;
	}
	this->history[this->history_count++] = entry;
}

/**
 * Compute the inflation rate for the next year.
 * The rate changes with the given chance by #INFLATION_RATE_STEP. The closer it is to the
 * minimum, the more likely it goes up; the closer to the maximum, the more likely it goes down.
 * @param rate Current rate, in tenths of a percent.
 * @param min_rate Minimum rate, in tenths of a percent.
 * @param max_rate Maximum rate, in tenths of a percent.
 * @param chance Chance of a change, in percent.
 * @param random Random bits: the low 16 decide whether the rate changes, the high 16 the direction.
 * @return The new rate, within [min_rate, max_rate].
 */
uint16_t ChangeInflationRate(uint16_t rate, uint16_t min_rate, uint16_t max_rate, uint chance, uint32_t random)
{
	if (max_rate < min_rate) max_rate = min_rate;
	rate = Clamp(rate, min_rate, max_rate);
	if (max_rate == min_rate) return rate;

	if (((GB(random, 0, 16) * 100U) >> 16) >= chance) return rate;

	/* Chance of going up: (max - rate) / (max - min). */
	uint span = max_rate - min_rate;
	bool up = ((GB(random, 16, 16) * span) >> 16) < static_cast<uint>(max_rate - rate);
	if (up) return static_cast<uint16_t>(std::min<uint>(rate + INFLATION_RATE_STEP, max_rate));
	return static_cast<uint16_t>(std::max<int>(rate - INFLATION_RATE_STEP, min_rate));
}

/**
 * Apply one month of inflation.
 * Approximation for (100 + rate)% ** (1 / 12) - 100%, scaled by 65536; only good for small rates.
 * @param inflation Cumulative inflation; 16 bit fractional part.
 * @param rate Yearly rate in tenths of a percent.
 * @return The new cumulative inflation.
 */
uint64_t ApplyMonthlyInflation(uint64_t inflation, uint16_t rate)
{
	return inflation + ((inflation * rate * 54 / 10) >> 16);
}

/**
 * Convert a cumulative inflation factor to the increase since the start, in tenths of a percent.
 * @param inflation Cumulative inflation; 16 bit fractional part.
 * @return Increase in tenths of a percent, e.g. 340 for prices 1.34 times the start.
 */
int64_t CumulativeInflationPercentTenths(uint64_t inflation)
{
	return ((static_cast<int64_t>(inflation) - (1 << 16)) * 1000) >> 16;
}

/**
 * Get the cumulative cost inflation as it was some calendar months ago.
 * The known points are the start of each year in the history and the present; between two known points the
 * inflation is interpolated linearly. A month before the oldest history entry gets the inflation of that entry,
 * as nothing older is known.
 * @param vi Inflation history.
 * @param current Cumulative cost inflation now; 16 bit fractional part.
 * @param cur_year Current calendar year.
 * @param cur_month Current calendar month, 0..11.
 * @param months_ago Number of calendar months to go back from the start of the current month.
 * @return Cumulative cost inflation at that time; 16 bit fractional part.
 */
uint64_t InflationPricesAt(const VariableInflation &vi, uint64_t current, int32_t cur_year, uint cur_month, uint months_ago)
{
	const int64_t now = static_cast<int64_t>(cur_year) * 12 + cur_month;
	const int64_t target = now - months_ago;
	if (target >= now) return current;

	/* Walk back from the present; 'next' is the closest known point after the target. */
	int64_t next_time = now;
	int64_t next_value = static_cast<int64_t>(current);
	for (uint i = vi.history_count; i-- > 0;) {
		const InflationHistoryEntry &e = vi.history[i];
		const int64_t time = static_cast<int64_t>(e.year) * 12;
		if (time >= next_time) continue;

		const int64_t value = static_cast<int64_t>(e.inflation_prices);
		if (time <= target) return static_cast<uint64_t>(value + (next_value - value) * (target - time) / (next_time - time));

		next_time = time;
		next_value = value;
	}
	return static_cast<uint64_t>(next_value);
}

/**
 * Convert an amount of money of some time to the money of another time, by applying the cost inflation between them.
 * @param value Amount of money.
 * @param from Cumulative cost inflation at the time of the amount; 16 bit fractional part.
 * @param to Cumulative cost inflation at the time to convert to; 16 bit fractional part.
 * @return The amount times to / from, rounded towards zero; the limit of the type when it does not fit.
 */
int64_t ConvertMoneyByInflation(int64_t value, uint64_t from, uint64_t to)
{
	if (from == 0 || from == to) return value;
	const int64_t f = static_cast<int64_t>(std::min<uint64_t>(from, MAX_INFLATION));
	const int64_t t = static_cast<int64_t>(std::min<uint64_t>(to, MAX_INFLATION));
	/* Split the division, so that only a result which does not fit can overflow; that one is capped. */
	OverflowSafeInt64 result = value / f;
	result *= t;
	result += value % f * t / f;
	return result.base();
}

/**
 * Get the average yearly inflation rate between two cumulative inflation factors, taking compounding into account:
 * the fixed yearly rate which turns \a base into \a current in the given time.
 * This is for display only; it uses floating point and must not be used for the game state.
 * @param base Cumulative inflation at the start of the period; 16 bit fractional part.
 * @param current Cumulative inflation at the end of the period; 16 bit fractional part.
 * @param months Length of the period in calendar months.
 * @return Average rate in hundredths of a percent per year, e.g. 395 for 3.95%; 0 when the period is empty or the base unknown.
 */
int32_t AverageInflationRate(uint64_t base, uint64_t current, uint months)
{
	if (base == 0 || current == 0 || months == 0) return 0;
	const double yearly = std::pow(static_cast<double>(current) / static_cast<double>(base), 12.0 / months);
	const double rate = (yearly - 1.0) * 10000.0;
	return static_cast<int32_t>(std::lround(std::clamp(rate, -10000.0, 9999999.0)));
}

/**
 * Get the number of calendar months since the start of the year the average inflation is measured from.
 * @param base_year Calendar year of the baseline.
 * @param cur_year Current calendar year.
 * @param cur_month Current calendar month, 0..11.
 * @return Number of months; 0 when the baseline is not in the past.
 */
uint InflationBaselineMonths(int32_t base_year, int32_t cur_year, uint cur_month)
{
	const int64_t months = (static_cast<int64_t>(cur_year) - base_year) * 12 + cur_month;
	return static_cast<uint>(Clamp<int64_t>(months, 0, UINT32_MAX));
}

/**
 * Convert a number of economy months to the number of calendar months which pass in the same time.
 * @param economy_months Number of economy months.
 * @param wallclock Whether the economy runs in wallclock units, where an economy month is a minute.
 * @param minutes_per_calendar_year Length of a calendar year in minutes when in wallclock units; 0 when the calendar is frozen.
 * @return Number of calendar months, rounded to the nearest.
 */
uint EconomyToCalendarMonths(uint economy_months, bool wallclock, uint minutes_per_calendar_year)
{
	if (!wallclock) return economy_months;
	if (minutes_per_calendar_year == 0) return 0;
	return (economy_months * 12 + minutes_per_calendar_year / 2) / minutes_per_calendar_year;
}

/** Set up the inflation rates of a new game from the old fixed rates. */
void InitVariableInflation()
{
	const EconomySettings &s = _settings_game.economy;
	uint16_t cost = _economy.infl_amount * 10;
	uint16_t income = _economy.infl_amount_pr * 10;
	if (s.inflation_change_chance > 0) {
		cost = Clamp<uint16_t>(cost, s.inflation_cost_min * 10, std::max(s.inflation_cost_min, s.inflation_cost_max) * 10);
		income = Clamp<uint16_t>(income, s.inflation_income_min * 10, std::max(s.inflation_income_min, s.inflation_income_max) * 10);
	}
	_variable_inflation = {};
	_variable_inflation.cost_rate = cost;
	_variable_inflation.income_rate = income;
}

/** Record the inflation state at the start of the current year. */
void RecordInflationHistory()
{
	InflationHistoryEntry entry;
	entry.year = CalTime::CurYear().base();
	entry.cost_rate = _variable_inflation.cost_rate;
	entry.income_rate = _variable_inflation.income_rate;
	entry.inflation_prices = _economy.inflation_prices;
	entry.inflation_payment = _economy.inflation_payment;

	/* Replace an entry of the same year, e.g. when the game starts. */
	if (_variable_inflation.history_count > 0 && _variable_inflation.history[_variable_inflation.history_count - 1].year == entry.year) {
		_variable_inflation.history[_variable_inflation.history_count - 1] = entry;
	} else {
		_variable_inflation.AddHistory(entry);
	}
	InvalidateWindowData(WindowClass::EconomyGraph, 0);
}

/** Measure the average inflation from the present: the start of a new game. */
void SetInflationBaseline()
{
	_variable_inflation.base_year = CalTime::CurYear().base();
	_variable_inflation.base_prices = _economy.inflation_prices;
	_variable_inflation.base_payment = _economy.inflation_payment;
}

/**
 * Make sure there is a baseline for the average inflation, after loading a game.
 * A game saved before the baseline was kept gets the oldest year of its history, which is the start of the game
 * when the game is younger than the history; without history the present is used.
 */
void EnsureInflationBaseline()
{
	if (_variable_inflation.base_prices != 0 && _variable_inflation.base_payment != 0) return;

	if (_variable_inflation.history_count > 0 && _variable_inflation.history[0].inflation_prices != 0 && _variable_inflation.history[0].inflation_payment != 0) {
		const InflationHistoryEntry &e = _variable_inflation.history[0];
		_variable_inflation.base_year = e.year;
		_variable_inflation.base_prices = e.inflation_prices;
		_variable_inflation.base_payment = e.inflation_payment;
	} else {
		SetInflationBaseline();
	}
}

/** At the start of each calendar year, possibly change the inflation rates, and record the history. */
void VariableInflationYearlyLoop()
{
	const EconomySettings &s = _settings_game.economy;
	if (!s.inflation) return;

	if (s.inflation_change_chance > 0) {
		_variable_inflation.cost_rate = ChangeInflationRate(_variable_inflation.cost_rate, s.inflation_cost_min * 10, s.inflation_cost_max * 10, s.inflation_change_chance, Random());
		_variable_inflation.income_rate = ChangeInflationRate(_variable_inflation.income_rate, s.inflation_income_min * 10, s.inflation_income_max * 10, s.inflation_change_chance, Random());
		_economy.infl_amount = static_cast<uint8_t>(_variable_inflation.cost_rate / 10);
		_economy.infl_amount_pr = static_cast<uint8_t>(_variable_inflation.income_rate / 10);
	}
	RecordInflationHistory();
}
