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
#include "map_func.h"
#include "order_base.h"
#include "overseas.h"
#include "roadstop_base.h"
#include "roadveh.h"
#include "ship.h"
#include "station_base.h"
#include "strings_func.h"
#include "used_vehicle.h"
#include "vehicle_base.h"
#include "water_map.h"

#include "table/strings.h"

#include <map>

#include "safeguards.h"

/* ---- Cargo payment calculator ---- */

/** Get the tiles of a station on which vehicles of a type load and unload. */
static std::vector<TileIndex> LoadingTiles(const Station *st, VehicleType type, bool bus)
{
	std::vector<TileIndex> tiles;
	switch (type) {
		case VehicleType::Train:
			if (st->train_station.tile == INVALID_TILE) break;
			for (TileIndex tile : st->train_station) {
				if (st->TileBelongsToRailStation(tile)) tiles.push_back(tile);
			}
			break;

		case VehicleType::Road:
			for (const RoadStop *rs = st->GetPrimaryRoadStop(bus ? RoadStopType::Bus : RoadStopType::Truck); rs != nullptr; rs = rs->next) tiles.push_back(rs->xy);
			break;

		case VehicleType::Ship:
			if (st->docking_station.tile == INVALID_TILE) break;
			for (TileIndex tile : st->docking_station) {
				if (IsValidTile(tile) && IsDockingTile(tile) && IsShipDestinationTile(tile, st->index)) tiles.push_back(tile);
			}
			break;

		case VehicleType::Aircraft:
			if (st->airport.tile == INVALID_TILE) break;
			for (TileIndex tile : st->airport) {
				if (st->TileBelongsToAirport(tile)) tiles.push_back(tile);
			}
			break;

		default: break;
	}
	if (tiles.empty()) throw McpToolError{fmt::format("The station {} has no place where vehicles of the type '{}'{} can load", st->index.base(), McpVehicleTypeName(type), type == VehicleType::Road ? (bus ? " with passengers" : " with freight") : "")};
	return tiles;
}

/** The distances which can be paid for between two stations. */
struct PaidDistance {
	uint min = UINT_MAX;
	uint max = 0;
	uint average = 0;

	/** Compare all tiles on which vehicles can load and unload. Cargo to or from an overseas country is also paid for the distance to the country. */
	PaidDistance(const Station *from, const Station *to, VehicleType type, bool bus)
	{
		static constexpr size_t MAX_TILES = 200;
		const std::vector<TileIndex> from_tiles = LoadingTiles(from, type, bus);
		const std::vector<TileIndex> to_tiles = LoadingTiles(to, type, bus);
		uint64_t sum = 0;
		uint64_t count = 0;
		for (size_t i = 0; i < from_tiles.size(); i += from_tiles.size() / MAX_TILES + 1) {
			for (size_t j = 0; j < to_tiles.size(); j += to_tiles.size() / MAX_TILES + 1) {
				const uint distance = DistanceManhattan(from_tiles[i], to_tiles[j]);
				this->min = std::min(this->min, distance);
				this->max = std::max(this->max, distance);
				sum += distance;
				count++;
			}
		}
		this->average = static_cast<uint>((sum + count / 2) / count);
		for (const Station *st : {from, to}) {
			if (!st->IsOverseas()) continue;
			const uint more = GetOverseasStationVirtualDistance(st);
			this->min += more;
			this->max += more;
			this->average += more;
		}
	}

	void AddRange(McpJson &json) const
	{
		if (this->min != this->max) json["distance_range"] = {{"shortest", this->min}, {"longest", this->max}};
	}
};

static const Station *PaymentStationArg(const McpArgs &args, const char *name)
{
	const Station *st = Station::GetIfValid(StationID(static_cast<uint16_t>(args.Int(name, 0))));
	if (st == nullptr) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", args.Int(name, 0))};
	return st;
}

static McpJson PaymentStationToJson(const Station *st)
{
	return {{"id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}};
}

/** Calculate what a vehicle gets for a full load on each part of its orders, or between two stations. */
static McpJson CalculateVehiclePayment(const McpArgs &args, const Vehicle *v, CargoPaymentCalculation &calculation)
{
	calculation.vehicle_type = v->type;
	if (!args.Has("speed")) calculation.speed = std::max(1U, McpSpeed(v->GetDisplayMaxSpeed() * MCP_AVERAGE_SPEED_PERCENT / 100, v->type));
	const bool bus = v->type == VehicleType::Road && RoadVehicle::From(v)->IsBus();

	std::map<CargoType, uint> capacities;
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
		if (u->cargo_cap != 0 && IsValidCargoType(u->cargo_type)) capacities[u->cargo_type] += u->cargo_cap;
	}
	if (const std::optional<CargoType> cargo = McpCargoArg(args); cargo.has_value()) {
		const auto it = capacities.find(*cargo);
		const uint capacity = it == capacities.end() ? 0 : it->second;
		if (capacity == 0 && !args.Has("amount")) throw McpToolError{fmt::format("The vehicle {} does not carry {}; give 'amount' to calculate it anyway", v->index.base(), McpCargoName(*cargo))};
		capacities = {{*cargo, capacity}};
	}
	if (capacities.empty()) throw McpToolError{fmt::format("The vehicle {} carries no cargo", v->index.base())};

	/** A trip from a station to the next one. */
	struct Leg {
		const Station *from;
		const Station *to;
		bool operator==(const Leg &) const = default;
	};
	std::vector<Leg> legs;
	if (args.Has("from_station_id")) {
		legs.push_back({PaymentStationArg(args, "from_station_id"), PaymentStationArg(args, "to_station_id")});
	} else {
		std::vector<const Order *> stops;
		for (const Order *o : v->Orders()) {
			if (o->IsType(OT_GOTO_STATION) && !(o->GetNonStopType() & ONSF_NO_STOP_AT_DESTINATION_STATION) && Station::IsValidID(o->GetDestination().ToStationID())) stops.push_back(o);
		}
		for (size_t i = 0; i < stops.size(); i++) {
			const Order *next = stops[(i + 1) % stops.size()];
			if (stops[i]->GetLoadType() == OrderLoadType::NoLoad || next->GetUnloadType() == OrderUnloadType::NoUnload) continue;
			const Leg leg{Station::Get(stops[i]->GetDestination().ToStationID()), Station::Get(next->GetDestination().ToStationID())};
			if (leg.from != leg.to && std::ranges::find(legs, leg) == legs.end()) legs.push_back(leg);
		}
		if (legs.empty()) throw McpToolError{fmt::format("The vehicle {} has no orders which take cargo from one station to another", v->index.base())};
	}

	McpJson list = McpJson::array();
	for (const auto &[cargo, capacity] : capacities) {
		/* Stations which have never had the cargo only count when no other one does. */
		const bool any_known = std::ranges::any_of(legs, [cargo = cargo](const Leg &leg) { return leg.from->goods[cargo].HasRating(); });
		for (const Leg &leg : legs) {
			if (any_known && !leg.from->goods[cargo].HasRating()) continue;
			const PaidDistance paid(leg.from, leg.to, v->type, bus);
			calculation.cargo = cargo;
			calculation.amount = args.Has("amount") ? static_cast<uint>(args.Int("amount", 0)) : capacity;
			calculation.distance = paid.average;
			calculation.Calculate();
			McpJson json = {
				{"from", PaymentStationToJson(leg.from)}, {"to", PaymentStationToJson(leg.to)}, {"cargo", McpCargoName(cargo)}, {"amount", calculation.amount},
				{"distance_paid_for", calculation.distance}, {"distance_travelled", calculation.Travelled()}, {"travel_time_ticks", calculation.ticks},
				{"income", McpMoney(calculation.income)}, {"percent_of_full_payment", calculation.rate_share},
			};
			paid.AddRange(json);
			list.push_back(std::move(json));
		}
	}
	return {
		{"vehicle_id", v->index.base()}, {"speed", calculation.speed}, {"deliveries", std::move(list)},
		{"note", fmt::format("income of one full load at a constant speed, {}without loading, breakdowns, running costs and subsidies; the way is as long as the distance unless travelled_distance is given (find_road_path tells it), and the distance is that between the tiles where the vehicle stops",
				args.Has("speed") ? "" : fmt::format("{}% of the maximum, ", MCP_AVERAGE_SPEED_PERCENT))},
	};
}

static McpToolResult CalculateCargoPayment(const McpArgs &args)
{
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const bool stations = args.Has("from_station_id") || args.Has("to_station_id");
	if (stations && (!args.Has("from_station_id") || !args.Has("to_station_id"))) throw McpToolError{"Give both 'from_station_id' and 'to_station_id'"};
	if (args.Has("distance") && (stations || args.Has("vehicle_id"))) throw McpToolError{"Give either 'distance', or two stations or a vehicle"};

	CargoPaymentCalculation calculation;
	calculation.amount = args.Int("amount", 100);
	calculation.same_distance = !args.Has("travelled_distance");
	calculation.travelled = args.Int("travelled_distance", 0);
	calculation.speed = args.Int("speed", 0);

	if (args.Has("vehicle_id")) {
		const Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("vehicle_id", 0))));
		if (v == nullptr || v->type >= VehicleType::CompanyEnd) throw McpToolError{fmt::format("There is no vehicle with id {}, use list_vehicles", args.Int("vehicle_id", 0))};
		return CalculateVehiclePayment(args, v->First(), calculation);
	}

	if (!args.Has("type") || !args.Has("speed")) throw McpToolError{"Argument 'type' or 'speed' is missing; both are needed without a 'vehicle_id'"};
	if (!stations && !args.Has("distance")) throw McpToolError{"Give 'distance', two stations or a 'vehicle_id'"};
	calculation.vehicle_type = *McpVehicleTypeArg(args);

	std::optional<PaidDistance> paid;
	const Station *from = nullptr;
	const Station *to = nullptr;
	if (stations) {
		from = PaymentStationArg(args, "from_station_id");
		to = PaymentStationArg(args, "to_station_id");
		const bool bus = cargo.has_value() ? IsCargoInClass(*cargo, CargoClass::Passengers) : from->GetPrimaryRoadStop(RoadStopType::Truck) == nullptr;
		paid.emplace(from, to, calculation.vehicle_type, bus);
	}
	calculation.distance = paid.has_value() ? paid->average : static_cast<uint>(args.Int("distance", 0));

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
	McpJson json = {
		{"amount", calculation.amount},
		{"distance_paid_for", calculation.distance},
		{"distance_travelled", calculation.Travelled()},
		{"travel_time", {{"ticks", calculation.ticks}, {"days_of_74_ticks", calculation.ticks / DAY_TICKS}}},
		{"deliveries", std::move(list)},
		{"note", "income of one delivery at a constant speed, without loading, slopes, breakdowns, running costs and subsidies"},
	};
	if (paid.has_value()) {
		json["from"] = PaymentStationToJson(from);
		json["to"] = PaymentStationToJson(to);
		paid->AddRange(json);
	}
	return json;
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
			"Calculate the income of a delivery from the amount, the distance and the speed of the vehicle, like the calculator of the Cargo Payment Rates window. Without 'cargo' all cargoes are calculated, best paid first. "
			"Instead of the distance give two stations, or only a vehicle for a full load on each part of its orders: then the distance is that between the tiles where vehicles really load and unload, not between the signs of the stations.",
			{
				McpCargoParam("The cargo, all cargoes if it is not given"),
				{"amount", McpParamType::Integer, "Units of cargo, 100 by default, with vehicle_id a full load", false, {}, 1, 1000000},
				{"distance", McpParamType::Integer, "Distance between the stations in tiles along the axes, which is what is paid for; not needed with two stations or a vehicle", false, {}, 0, MAX_DISTANCE},
				{"travelled_distance", McpParamType::Integer, "Distance the vehicle travels, if its way is longer", false, {}, 0, 10 * MAX_DISTANCE},
				{"type", McpParamType::String, "Type of the vehicle; not needed with vehicle_id", false, MCP_VEHICLE_TYPES},
				{"speed", McpParamType::Integer, fmt::format("Average speed of the vehicle, in the unit get_game_info tells; with vehicle_id {}% of its maximum by default", MCP_AVERAGE_SPEED_PERCENT), false, {}, 1, 10000},
				{"from_station_id", McpParamType::Integer, "Station where the cargo is loaded", false, {}, 0, UINT16_MAX},
				{"to_station_id", McpParamType::Integer, "Station where it is unloaded", false, {}, 0, UINT16_MAX},
				{"vehicle_id", McpParamType::Integer, "Vehicle which delivers it; sets the type, the cargo and the amount"},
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
