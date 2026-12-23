/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_graph.cpp Tool of the MCP server which gives the data of the graph windows. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "cargo_payment_calc.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_growth.h"
#include "date_func.h"
#include "economy_func.h"
#include "industry.h"
#include "settings_type.h"
#include "station_base.h"
#include "strings_func.h"
#include "town.h"
#include "unit_conversion.h"
#include "variable_inflation.h"
#include "misc/history_func.hpp"

#include "table/strings.h"

#include <algorithm>

#include "safeguards.h"

static constexpr uint GRAPH_POINTS = 24; ///< Number of points of the graphs with a history.

/**
 * Get the name of a finished period of the economy calendar.
 * @param months Length of the period in months.
 * @param age Age of the period, 0 for the last finished one.
 * @return Year with month or quarter.
 */
static std::string PeriodName(uint months, uint age)
{
	const int current = EconTime::CurYear().base() * 12 + EconTime::CurMonth();
	const int start = (current / static_cast<int>(months) - 1 - static_cast<int>(age)) * static_cast<int>(months);
	const int year = start / 12;
	if (start < 0) return "before the start";
	if (months == 1) return fmt::format("{:04}-{:02}", year, start % 12 + 1);
	if (months == 3) return fmt::format("{:04}-Q{}", year, start % 12 / 3 + 1);
	return fmt::format("{:04}", year);
}

/** Get the names of all periods of a graph, oldest first. */
static McpJson PeriodNames(uint months, uint count)
{
	McpJson list = McpJson::array();
	for (uint age = count; age-- > 0;) list.push_back(PeriodName(months, age));
	return list;
}

/* ---- Graphs of companies ---- */

/** Get the cost inflation at the end of a quarter, like the graph windows do for amounts in today's money. */
static uint64_t QuarterInflation(uint quarter)
{
	const uint months = EconomyToCalendarMonths(EconTime::CurMonth() % 3 + 3 * quarter, EconTime::UsingWallclockUnits(), _settings_game.economy.minutes_per_calendar_year);
	return InflationPricesAt(_variable_inflation, _economy.inflation_prices, CalTime::CurYear().base(), CalTime::CurMonth(), months);
}

static McpJson CompanyGraph(const McpArgs &args, const std::string &graph)
{
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const bool is_money = graph == "operating_profit" || graph == "income" || graph == "company_value";
	const bool real_terms = args.Bool("real_terms", false);
	if (real_terms && !is_money) throw McpToolError{"The argument 'real_terms' is only for operating_profit, income and company_value"};
	if (cargo.has_value() && graph != "delivered_cargo") throw McpToolError{"The argument 'cargo' is not for this graph of companies"};

	auto value = [&](const Company *c, uint quarter) -> McpJson {
		const CompanyEconomyEntry &e = c->old_economy[quarter];
		auto money = [&](Money amount) {
			return McpMoney(real_terms ? Money{ConvertMoneyByInflation(amount.base(), QuarterInflation(quarter), _economy.inflation_prices)} : amount);
		};
		auto growth = [&](auto &&quarter_value) -> McpJson {
			const std::optional<int64_t> percent = YearOnYearGrowthPercentAt(c->num_valid_stat_ent, quarter, quarter_value);
			return percent.has_value() ? McpJson(*percent) : McpJson(nullptr);
		};

		if (graph == "operating_profit") return money(e.income + e.expenses);
		if (graph == "income") return money(e.income);
		if (graph == "company_value") return money(e.company_value);
		if (graph == "performance_history") return e.performance_history;
		if (graph == "delivered_cargo") return cargo.has_value() ? static_cast<int64_t>(e.delivered_cargo[*cargo]) : e.delivered_cargo.GetSum<OverflowSafeInt64>().base();
		if (graph == "operating_profit_growth") return growth([c](uint q) { return (c->old_economy[q].income + c->old_economy[q].expenses).base(); });
		return growth([c](uint q) { return c->old_economy[q].income.base(); });
	};

	uint quarters = 0;
	for (const Company *c : Company::Iterate()) {
		if (!company.has_value() || c->index == *company) quarters = std::max<uint>(quarters, c->num_valid_stat_ent);
	}
	quarters = std::min<uint>(quarters, GRAPH_POINTS);

	McpJson series = McpJson::array();
	for (const Company *c : Company::Iterate()) {
		if (company.has_value() && c->index != *company) continue;
		McpJson values = McpJson::array();
		for (uint quarter = quarters; quarter-- > 0;) values.push_back(quarter < c->num_valid_stat_ent ? value(c, quarter) : McpJson(nullptr));
		series.push_back({{"company", c->index.base()}, {"name", McpCompanyName(c->index)}, {"values", std::move(values)}});
	}

	std::string_view unit = "units of cargo";
	if (is_money) unit = real_terms ? "money, in the money of today" : "money";
	if (graph == "performance_history") unit = "points out of 1000";
	if (graph.ends_with("_growth")) unit = "percent, last four quarters compared with the four before";
	return {{"graph", graph}, {"unit", unit}, {"periods", PeriodNames(3, quarters)}, {"series", std::move(series)}};
}

/* ---- Graphs of towns and industries ---- */

/** A range of the history of towns and industries. */
struct HistoryScale {
	uint months;               ///< Length of a period.
	const HistoryRange &range; ///< The range.
};

static HistoryScale ScaleArg(const McpArgs &args)
{
	const std::string scale = args.Str("scale", "month");
	if (scale == "quarter") return {3, HISTORY_QUARTER};
	if (scale == "year") return {12, HISTORY_YEAR};
	return {1, HISTORY_MONTH};
}

/**
 * Get one line of a graph, oldest value first.
 * @param history The history, may be nullptr if everything is zero.
 * @param valid_history Which periods have data.
 * @param scale The periods.
 * @param member The value to show.
 */
template <typename T, typename Tmember>
static McpJson HistoryLine(const HistoryData<T> *history, ValidHistoryMask valid_history, const HistoryScale &scale, Tmember T::*member)
{
	McpJson values = McpJson::array();
	for (uint age = GRAPH_POINTS; age-- > 0;) {
		T entry{};
		const bool valid = history != nullptr ? GetHistory(*history, valid_history, scale.range, age, entry) : IsValidHistory(valid_history, scale.range, age);
		values.push_back(valid ? McpJson(entry.*member) : McpJson(nullptr));
	}
	return values;
}

/** Add a line to a graph of cargoes. */
static void AddCargoLine(McpJson &series, CargoType cargo, std::string_view what, McpJson values, McpJson current)
{
	McpJson line = {{"cargo", McpCargoName(cargo)}, {"what", what}, {"values", std::move(values)}};
	if (!current.is_null()) line["this_month_until_now"] = std::move(current);
	series.push_back(std::move(line));
}

static int64_t RequiredId(const McpArgs &args, std::string_view what)
{
	if (!args.Has("id")) throw McpToolError{fmt::format("Give the id of the {} in the argument 'id'", what)};
	return args.Int("id", 0);
}

static McpJson IndustryGraph(const McpArgs &args)
{
	const int64_t id = RequiredId(args, "industry");
	const Industry *i = Industry::GetIfValid(IndustryID(static_cast<uint16_t>(id)));
	if (i == nullptr) throw McpToolError{fmt::format("There is no industry with id {}, use list_industries", id)};
	const HistoryScale scale = ScaleArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);

	McpJson series = McpJson::array();
	for (const auto &p : i->Produced()) {
		if (!IsValidCargoType(p.cargo) || (cargo.has_value() && p.cargo != *cargo)) continue;
		AddCargoLine(series, p.cargo, "produced", HistoryLine(&p.history, i->valid_history, scale, &Industry::ProducedHistory::production), p.history[THIS_MONTH].production);
		AddCargoLine(series, p.cargo, "transported", HistoryLine(&p.history, i->valid_history, scale, &Industry::ProducedHistory::transported), p.history[THIS_MONTH].transported);
	}
	for (const auto &a : i->Accepted()) {
		if (!IsValidCargoType(a.cargo) || (cargo.has_value() && a.cargo != *cargo)) continue;
		AddCargoLine(series, a.cargo, "delivered", HistoryLine(a.history.get(), i->valid_history, scale, &Industry::AcceptedHistory::accepted), a.history == nullptr ? 0 : (*a.history)[THIS_MONTH].accepted);
		AddCargoLine(series, a.cargo, "waiting_on_average", HistoryLine(a.history.get(), i->valid_history, scale, &Industry::AcceptedHistory::waiting), nullptr);
	}
	return {{"graph", "industry_cargo"}, {"industry", McpCleanText(i->GetCachedName())}, {"unit", "units of cargo"}, {"periods", PeriodNames(scale.months, GRAPH_POINTS)}, {"series", std::move(series)}};
}

static McpJson TownGraph(const McpArgs &args)
{
	const int64_t id = RequiredId(args, "town");
	const Town *t = Town::GetIfValid(TownID(static_cast<uint16_t>(id)));
	if (t == nullptr) throw McpToolError{fmt::format("There is no town with id {}, use list_towns", id)};
	const HistoryScale scale = ScaleArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);

	McpJson series = McpJson::array();
	for (const auto &s : t->supplied) {
		if (!IsValidCargoType(s.cargo) || (cargo.has_value() && s.cargo != *cargo)) continue;
		AddCargoLine(series, s.cargo, "produced", HistoryLine(&s.history, t->valid_history, scale, &Town::SuppliedHistory::production), s.history[THIS_MONTH].production);
		AddCargoLine(series, s.cargo, "transported", HistoryLine(&s.history, t->valid_history, scale, &Town::SuppliedHistory::transported), s.history[THIS_MONTH].transported);
	}
	for (const auto &a : t->accepted) {
		if (!IsValidCargoType(a.cargo) || (cargo.has_value() && a.cargo != *cargo)) continue;
		AddCargoLine(series, a.cargo, "delivered", HistoryLine(&a.history, t->valid_history, scale, &Town::AcceptedHistory::accepted), a.history[THIS_MONTH].accepted);
	}
	return {{"graph", "town_cargo"}, {"town", McpCleanText(GetString(STR_TOWN_NAME, t->index))}, {"unit", "units of cargo"}, {"periods", PeriodNames(scale.months, GRAPH_POINTS)}, {"series", std::move(series)}};
}

/* ---- Other graphs ---- */

static McpJson StationGraph(const McpArgs &args)
{
	const int64_t id = RequiredId(args, "station");
	const Station *st = Station::GetIfValid(StationID(static_cast<uint16_t>(id)));
	if (st == nullptr) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", id)};
	const std::optional<CargoType> cargo = McpCargoArg(args);

	/* The history has an entry for each cargo of the station, in the order of the ids. */
	McpJson series = McpJson::array();
	size_t index = 0;
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		if (!st->station_cargo_history_cargoes.Test(cs->Index())) continue;
		const auto &history = st->station_cargo_history[index++];
		if (cargo.has_value() && cs->Index() != *cargo) continue;
		McpJson values = McpJson::array();
		for (uint i = 0; i < MAX_STATION_CARGO_HISTORY_DAYS; i++) {
			values.push_back(RXDecompressUint(history[(st->station_cargo_history_offset + i) % MAX_STATION_CARGO_HISTORY_DAYS]));
		}
		series.push_back({{"cargo", McpText(cs->name)}, {"values", std::move(values)}});
	}
	return {{"graph", "station_cargo"}, {"station", McpCleanText(st->GetCachedName())}, {"unit", "waiting units of cargo"},
			{"periods", fmt::format("{} values, one every second day, oldest first", MAX_STATION_CARGO_HISTORY_DAYS)}, {"series", std::move(series)}};
}

static McpJson PaymentGraph(const McpArgs &args)
{
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const uint amount = args.Int("amount", 10);
	const uint distance = args.Int("distance", 20);
	static constexpr uint POINTS = 20;
	static constexpr uint PERIODS_PER_POINT = 4; ///< A cargo aging period is two and a half days.

	McpJson days = McpJson::array();
	for (uint i = 0; i <= POINTS; i++) days.push_back(i * 10 * (EconTime::UsingWallclockUnits() ? 2 : 1));

	McpJson series = McpJson::array();
	for (const CargoSpec *cs : _sorted_standard_cargo_specs) {
		if (cargo.has_value() && cs->Index() != *cargo) continue;
		McpJson values = McpJson::array();
		for (uint i = 0; i <= POINTS; i++) {
			/* Large deliveries are paid in parts, their income does not fit into the calculation. */
			values.push_back(McpMoney(GetCargoCalcIncome(amount, distance, [&](uint part) { return GetTransportedGoodsIncome(part, distance, i * PERIODS_PER_POINT, cs->Index()); })));
		}
		series.push_back({{"cargo", McpText(cs->name)}, {"values", std::move(values)}});
	}
	return {{"graph", "cargo_payment_rates"}, {"unit", "money"}, {"amount", amount}, {"distance_tiles", distance},
			{EconTime::UsingWallclockUnits() ? "seconds_in_transit" : "days_in_transit", std::move(days)}, {"series", std::move(series)}};
}

static McpJson InflationGraph()
{
	const VariableInflation &vi = _variable_inflation;
	McpJson years = McpJson::array();
	for (uint i = 0; i < vi.history_count; i++) {
		const InflationHistoryEntry &e = vi.history[i];
		years.push_back({
			{"year", e.year},
			{"cost_inflation_percent", e.cost_rate / 10.0},
			{"income_inflation_percent", e.income_rate / 10.0},
			{"cumulative_cost_inflation_percent", CumulativeInflationPercentTenths(e.inflation_prices) / 10.0},
			{"cumulative_income_inflation_percent", CumulativeInflationPercentTenths(e.inflation_payment) / 10.0},
		});
	}
	return {
		{"graph", "inflation"},
		{"enabled", _settings_game.economy.inflation},
		{"now", {
			{"cumulative_cost_inflation_percent", CumulativeInflationPercentTenths(_economy.inflation_prices) / 10.0},
			{"cumulative_income_inflation_percent", CumulativeInflationPercentTenths(_economy.inflation_payment) / 10.0},
		}},
		{"years", std::move(years)},
	};
}

static McpToolResult GetGraph(const McpArgs &args)
{
	const std::string graph = args.Str("graph");
	if (graph == "industry_cargo") return IndustryGraph(args);
	if (graph == "town_cargo") return TownGraph(args);
	if (graph == "station_cargo") return StationGraph(args);
	if (graph == "cargo_payment_rates") return PaymentGraph(args);
	if (graph == "inflation") return InflationGraph();
	return CompanyGraph(args, graph);
}

void McpAddGraphTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> GRAPHS{
		"operating_profit", "income", "delivered_cargo", "performance_history", "company_value", "operating_profit_growth", "income_growth",
		"cargo_payment_rates", "industry_cargo", "town_cargo", "station_cargo", "inflation",
	};
	static const std::vector<std::string_view> SCALES{"month", "quarter", "year"};

	tools.push_back({"get_graph", "Graphs",
			"Get the data of a graph of the game. Values are listed oldest first, null where there is no data. "
			"Companies, by quarter: operating_profit, income, delivered_cargo, performance_history, company_value, operating_profit_growth, income_growth. "
			"By month, quarter or year, for the thing in 'id': industry_cargo, town_cargo. Every second day: station_cargo (waiting cargo of the station in 'id'). "
			"cargo_payment_rates: the payment by time in transit. inflation: the inflation by year.",
			{
				{"graph", McpParamType::String, "The graph", true, GRAPHS},
				McpCompanyParam("Only this company, for graphs of companies"),
				McpCargoParam("Only this cargo, for graphs with cargo"),
				{"id", McpParamType::Integer, "Id of the industry, town or station, for graphs of one of them", false, {}, 0, UINT16_MAX},
				{"scale", McpParamType::String, "Length of the periods of industry_cargo and town_cargo, month by default", false, SCALES},
				{"real_terms", McpParamType::Boolean, "Convert past amounts of operating_profit, income and company_value to the money of today"},
				{"amount", McpParamType::Integer, "Units of cargo for cargo_payment_rates, 10 by default", false, {}, 1, 10000},
				{"distance", McpParamType::Integer, "Distance in tiles for cargo_payment_rates, 20 by default", false, {}, 1, 8192},
			}, GetGraph});
}
