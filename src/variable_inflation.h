/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file variable_inflation.h Inflation rates that change from year to year, and their history. */

#ifndef VARIABLE_INFLATION_H
#define VARIABLE_INFLATION_H

#include <array>

/** Step by which an inflation rate changes at the start of a year, in tenths of a percent. */
static constexpr uint16_t INFLATION_RATE_STEP = 5;

/** Number of years of inflation history that are kept. */
static constexpr uint INFLATION_HISTORY_YEARS = 16;

/** Inflation state of one year. */
struct InflationHistoryEntry {
	int32_t year = 0;                ///< Calendar year this entry is for.
	uint16_t cost_rate = 0;          ///< Cost inflation rate during the year, in tenths of a percent.
	uint16_t income_rate = 0;        ///< Income inflation rate during the year, in tenths of a percent.
	uint64_t inflation_prices = 0;   ///< Cumulative cost inflation at the start of the year; 16 bit fractional part.
	uint64_t inflation_payment = 0;  ///< Cumulative income inflation at the start of the year; 16 bit fractional part.
};

/** Current inflation rates and their history. */
struct VariableInflation {
	uint16_t cost_rate = 0;   ///< Current cost inflation rate, in tenths of a percent per year.
	uint16_t income_rate = 0; ///< Current income inflation rate, in tenths of a percent per year.
	std::array<InflationHistoryEntry, INFLATION_HISTORY_YEARS> history{}; ///< History, oldest first.
	uint8_t history_count = 0; ///< Number of valid entries in #history.

	int32_t base_year = 0;     ///< Calendar year the average inflation is measured from: the start of the game, or the oldest known year of a game from before the baseline was kept.
	uint64_t base_prices = 0;  ///< Cumulative cost inflation at the start of #base_year; 16 bit fractional part. 0 when unknown.
	uint64_t base_payment = 0; ///< Cumulative income inflation at the start of #base_year; 16 bit fractional part. 0 when unknown.

	void AddHistory(const InflationHistoryEntry &entry);
};

extern VariableInflation _variable_inflation;
extern bool _variable_inflation_old_save;

uint16_t ChangeInflationRate(uint16_t rate, uint16_t min_rate, uint16_t max_rate, uint chance, uint32_t random);
uint64_t ApplyMonthlyInflation(uint64_t inflation, uint16_t rate);
int64_t CumulativeInflationPercentTenths(uint64_t inflation);
uint64_t InflationPricesAt(const VariableInflation &vi, uint64_t current, int32_t cur_year, uint cur_month, uint months_ago);
int64_t ConvertMoneyByInflation(int64_t value, uint64_t from, uint64_t to);
int32_t AverageInflationRate(uint64_t base, uint64_t current, uint months);
uint InflationBaselineMonths(int32_t base_year, int32_t cur_year, uint cur_month);
uint EconomyToCalendarMonths(uint economy_months, bool wallclock, uint minutes_per_calendar_year);

void InitVariableInflation();
void RecordInflationHistory();
void SetInflationBaseline();
void EnsureInflationBaseline();
void VariableInflationYearlyLoop();

#endif /* VARIABLE_INFLATION_H */
