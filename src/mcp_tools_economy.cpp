/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_economy.cpp Tools of the MCP server which help to decide: the cargo payment calculator and the used vehicle market. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "cargo_payment_calc.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "date_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "strings_func.h"
#include "used_vehicle.h"

#include "table/strings.h"

#include "safeguards.h"

/* ---- Cargo payment calculator ---- */

static McpToolResult CalculateCargoPayment(const McpArgs &args)
{
	const std::optional<CargoType> cargo = McpCargoArg(args);

	CargoPaymentCalculation calculation;
	calculation.vehicle_type = *McpVehicleTypeArg(args);
	calculation.amount = args.Int("amount", 100);
	calculation.distance = args.Int("distance", 0);
	calculation.same_distance = !args.Has("travelled_distance");
	calculation.travelled = args.Int("travelled_distance", 0);
	calculation.speed = args.Int("speed", 0);

	std::vector<std::pair<Money, McpJson>> results;
	for (const CargoSpec *cs : _sorted_standard_cargo_specs) {
		if (cargo.has_value() && cs->Index() != *cargo) continue;
		calculation.cargo = cs->Index();
		calculation.Calculate();
		results.emplace_back(calculation.income, McpJson{
			{"cargo", McpText(cs->name)},
			{"income", McpMoney(calculation.income)},
			{"income_per_tile_travelled", McpMoney(calculation.income_per_tile)},
			{"percent_of_full_payment", calculation.rate_share},
		});
	}
	std::ranges::stable_sort(results, [](const auto &a, const auto &b) { return a.first > b.first; });

	McpJson list = McpJson::array();
	for (auto &[income, json] : results) list.push_back(std::move(json));
	return McpJson{
		{"amount", calculation.amount},
		{"distance_paid_for", calculation.distance},
		{"distance_travelled", calculation.Travelled()},
		{"travel_time", {{"ticks", calculation.ticks}, {"days_of_74_ticks", calculation.ticks / DAY_TICKS}}},
		{"deliveries", std::move(list)},
		{"note", "income of one delivery at a constant speed, without loading, slopes, breakdowns, running costs and subsidies"},
	};
}

/* ---- Used vehicles ---- */

/** Get the years until a used vehicle reaches the maximum age of its model. */
static int UsedVehicleYearsLeft(const UsedVehicleListing &listing)
{
	return (Engine::Get(listing.engine)->GetLifeLengthInDays() - listing.age).base() / DAYS_IN_YEAR;
}

static McpJson UsedVehicleToJson(const UsedVehicleListing *listing, std::optional<CargoType> asked)
{
	const Engine *e = Engine::Get(listing->engine);
	McpJson json = {
		{"id", listing->id},
		{"model", McpCleanText(GetString(STR_ENGINE_NAME, PackEngineNameDParam(e->index, EngineNameContext::Generic)))},
		{"engine_id", e->index.base()},
		{"type", McpVehicleTypeName(e->type)},
		{"age_years", listing->age.base() / DAYS_IN_YEAR},
		{"years_left", UsedVehicleYearsLeft(*listing)},
		{"price", McpMoney(listing->GetPrice())},
		{"price_when_new", McpMoney(e->GetCost())},
		{"discount_percent", listing->GetDiscountPercent()},
		{"reliability_percent", ToPercent16(listing->GetReliability())},
		{"max_speed", McpSpeed(e->GetDisplayMaxSpeed(), e->type)},
		{"running_cost_per_year", McpMoney(e->GetDisplayRunningCost())},
		{"cargo", McpCargoName(e->GetDefaultCargoType())},
		{"capacity", McpEngineCapacity(e, e->GetDefaultCargoType())},
	};
	if (asked.has_value() && *asked != e->GetDefaultCargoType()) json["capacity_after_refit"] = {{"cargo", McpCargoName(*asked)}, {"capacity", McpEngineCapacity(e, *asked)}};
	if (!listing->name.empty()) json["name"] = McpCleanText(listing->name);
	json["model_still_sold_new"] = Company::IsValidID(_local_company) && IsEngineBuildable(e->index, e->type, _local_company);
	if (!listing->history.empty()) {
		McpJson owners = McpJson::array();
		for (const VehicleOwnerRecord &record : listing->history) owners.push_back(McpCleanText(record.GetCompanyName()));
		json["former_owners"] = std::move(owners);
	}
	return json;
}

static McpToolResult ListUsedVehicles(const McpArgs &args)
{
	if (!IsUsedVehicleMarketEnabled()) throw McpToolError{"This game has no market for used vehicles"};

	const std::optional<VehicleType> type = McpVehicleTypeArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const bool all = args.Bool("include_unusable", false) || !Company::IsValidID(_local_company);

	std::vector<const UsedVehicleListing *> listings;
	for (const UsedVehicleListing &listing : _used_vehicle_market.listings) {
		const Engine *e = Engine::GetIfValid(listing.engine);
		if (e == nullptr || !e->IsEnabled()) continue;
		if (type.has_value() && e->type != *type) continue;
		if (cargo.has_value() && McpEngineCapacity(e, *cargo) == 0) continue;
		if (!all && !IsUsedEngineBuildable(e->index, e->type, _local_company)) continue;
		if (args.Has("max_age_years") && listing.age.base() / DAYS_IN_YEAR > args.Int("max_age_years", 0)) continue;
		if (args.Has("max_price") && McpMoney(listing.GetPrice()) > args.Int("max_price", 0)) continue;
		if (args.Has("name") && !McpNameMatches(args, McpCleanText(GetString(STR_ENGINE_NAME, PackEngineNameDParam(e->index, EngineNameContext::Generic))))) continue;
		listings.push_back(&listing);
	}

	const std::string sort = args.Str("sort_by", "price");
	McpSort(listings, args.Bool("descending", false), [&](const UsedVehicleListing *listing) -> int64_t {
		if (sort == "age") return listing->age.base();
		if (sort == "discount") return listing->GetDiscountPercent();
		if (sort == "reliability") return listing->GetReliability();
		if (sort == "max_speed") return Engine::Get(listing->engine)->GetDisplayMaxSpeed();
		return listing->GetPrice().base();
	});
	return McpPage(args, "used_vehicles", listings, 50, [&](const UsedVehicleListing *listing) { return UsedVehicleToJson(listing, cargo); });
}

void McpAddEconomyTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> SORTS{"price", "age", "discount", "reliability", "max_speed"};
	static constexpr int64_t MAX_DISTANCE = 1 << 14;

	tools.push_back({"calculate_cargo_payment", "Cargo payment calculator",
			"Calculate the income of a delivery from the amount, the distance and the speed of the vehicle, like the calculator of the Cargo Payment Rates window. Without 'cargo' all cargoes are calculated, best paid first.",
			{
				McpCargoParam("The cargo, all cargoes if it is not given"),
				{"amount", McpParamType::Integer, "Units of cargo, 100 by default", false, {}, 1, 1000000},
				{"distance", McpParamType::Integer, "Distance between the stations in tiles along the axes, which is what is paid for", true, {}, 0, MAX_DISTANCE},
				{"travelled_distance", McpParamType::Integer, "Distance the vehicle travels, if its way is longer", false, {}, 0, 10 * MAX_DISTANCE},
				{"type", McpParamType::String, "Type of the vehicle", true, MCP_VEHICLE_TYPES},
				{"speed", McpParamType::Integer, "Average speed of the vehicle, in the unit get_game_info tells", true, {}, 1, 10000},
			}, CalculateCargoPayment});

	std::vector<McpParam> params{
		{"type", McpParamType::String, "Only this type of vehicle", false, MCP_VEHICLE_TYPES},
		McpCargoParam("Only vehicles which can carry this cargo, also after a refit"),
		McpNameParam(),
		{"max_age_years", McpParamType::Integer, "Only vehicles which are at most this old"},
		{"max_price", McpParamType::Integer, "Only vehicles which cost at most this much", false, {}, 0, INT64_MAX},
		{"include_unusable", McpParamType::Boolean, "Also list vehicles for which the company of the player has no fitting rails or roads"},
		{"sort_by", McpParamType::String, "Order of the results, cheapest first by default", false, SORTS},
		{"descending", McpParamType::Boolean, "Largest value first"},
	};
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_used_vehicles", "Used vehicles",
			"List the used vehicles for sale with age, price, discount, reliability and former owners. Models which are no longer sold as new can still be bought here. Wagons are never for sale.",
			std::move(params), ListUsedVehicles});
}
