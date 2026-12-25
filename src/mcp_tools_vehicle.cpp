/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_vehicle.cpp Tools of the MCP server about vehicles. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "aircraft.h"
#include "car_ferry.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "date_func.h"
#include "depot_base.h"
#include "engine_base.h"
#include "group.h"
#include "map_func.h"
#include "order_base.h"
#include "order_serialisation.h"
#include "overseas.h"
#include "roadveh.h"
#include "ship.h"
#include "station_base.h"
#include "strings_func.h"
#include "train.h"
#include "used_vehicle.h"
#include "vehicle_base.h"
#include "vehicle_func.h"
#include "waypoint_base.h"

#include "table/strings.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "safeguards.h"

static std::string VehicleName(const Vehicle *v)
{
	return McpCleanText(GetString(STR_VEHICLE_NAME, v->index));
}

static std::string EngineName(EngineID engine)
{
	return McpCleanText(GetString(STR_ENGINE_NAME, PackEngineNameDParam(engine, EngineNameContext::VehicleDetails)));
}

/** The fields of vehicles in lists. */
static const std::vector<std::string_view> VEHICLE_FIELDS{"name", "type", "company", "model", "group", "status", "destination", "x", "y", "speed", "max_speed", "cargo", "profit_this_year", "profit_last_year",
		"age_years", "years_left", "average_load_percent", "reliability_percent", "distance"};
static const std::vector<std::string_view> VEHICLE_BRIEF_FIELDS{"name", "status", "x", "y", "cargo", "profit_this_year", "profit_last_year", "distance"};

/** The fields of a single vehicle which lists do not have. */
static const std::vector<std::string_view> VEHICLE_DETAIL_FIELDS{"profit_lifetime", "running_cost_per_year", "running_cost_per_year_moving", "built_year", "age_days", "max_age_years", "breakdowns_since_last_service", "days_since_last_service",
		"service_interval", "former_owners", "overseas_trip", "car_ferry", "aboard_ferry", "power_hp", "weight_t", "tractive_effort_kn", "length_tiles", "last_station", "value", "units", "orders", "dispatch_schedules",
		"current_order_index", "orders_shared_with_vehicles", "timetable", "pending_order_change"};
static const std::vector<std::string_view> VEHICLE_DETAIL_BRIEF_FIELDS{"name", "status", "destination", "x", "y", "cargo", "profit_this_year", "profit_last_year", "current_order_index", "last_station", "pending_order_change"};

/** Get what a vehicle is doing, in the order in which the vehicle window decides it. */
std::string_view McpVehicleStatus(const Vehicle *v)
{
	if (v->vehstatus.Test(VehState::Crashed)) return "crashed";
	if (IsRoadVehicleAboardFerry(v)) return "aboard a ferry";
	if (v->IsOverseas()) return "overseas";
	if (v->breakdown_ctr == 1 || (v->type == VehicleType::Train && Train::From(v)->flags.Any(VehicleRailFlagsIsBroken))) return "broken down";
	if (v->IsStoppedInDepot()) return "stopped in depot";
	if (v->vehstatus.Test(VehState::Stopped)) return v->cur_speed == 0 ? "stopped" : "stopping";
	if (v->IsInDepot() && v->IsWaitingForUnbunching()) return "waiting in depot to unbunch";
	if (v->type == VehicleType::Train && Train::From(v)->flags.Test(VehicleRailFlag::Stuck) && !v->current_order.IsType(OT_LOADING)) return Train::From(v)->flags.Test(VehicleRailFlag::WaitingRestriction) ? "waiting for a routing restriction" : "waiting for a free path";
	if (v->type == VehicleType::Aircraft && Aircraft::From(v)->flags.Test(VehicleAirFlag::DestinationTooFar) && !v->current_order.IsType(OT_LOADING)) return "destination too far away";

	switch (v->current_order.GetType()) {
		case OT_LOADING:
		case OT_LOADING_ADVANCE:
			return IsRoadVehicleWaitingForFerry(v) ? "waiting for a car ferry" : "loading or unloading";
		case OT_GOTO_STATION:
			return v->vehicle_flags.Test(VehicleFlag::PathfinderLost) ? "cannot find the way to a station" : "heading for a station";
		case OT_GOTO_DEPOT:
			return v->vehicle_flags.Test(VehicleFlag::PathfinderLost) ? "cannot find the way to a depot" : "heading for a depot";
		case OT_GOTO_WAYPOINT:
			return v->vehicle_flags.Test(VehicleFlag::PathfinderLost) ? "cannot find the way to a waypoint" : "heading for a waypoint";
		case OT_WAITING:
			return "waiting";
		case OT_LEAVESTATION:
			return "leaving a station";
		default:
			return v->GetNumManualOrders() == 0 ? "no orders" : "running";
	}
}

/** Describe where a vehicle is going to, if it is known. */
static McpJson VehicleDestination(const Vehicle *v)
{
	McpJson json;
	switch (v->current_order.GetType()) {
		case OT_GOTO_STATION:
		case OT_GOTO_WAYPOINT:
		case OT_LOADING:
		case OT_LOADING_ADVANCE: {
			const BaseStation *st = BaseStation::GetIfValid(v->current_order.GetDestination().ToStationID());
			if (st == nullptr) return nullptr;
			json = {{"type", Waypoint::IsExpected(st) ? "waypoint" : "station"}, {"id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}};
			McpSetTile(json, st->xy);
			return json;
		}

		case OT_GOTO_DEPOT: {
			/* The orders of aircraft have the station of the hangar as the depot. */
			if (v->type == VehicleType::Aircraft) {
				const Station *st = Station::GetIfValid(v->current_order.GetDestination().ToStationID());
				if (st == nullptr) return nullptr;
				json = {{"type", "hangar"}, {"station_id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}};
				McpSetTile(json, st->xy);
				return json;
			}
			const Depot *d = Depot::GetIfValid(v->current_order.GetDestination().ToDepotID());
			if (d == nullptr) return nullptr;
			json = {{"type", "depot"}, {"id", d->index.base()}, {"name", McpCleanText(GetString(STR_DEPOT_NAME, v->type, d->index))}};
			McpSetTile(json, d->xy);
			return json;
		}

		default:
			return nullptr;
	}
}

/** Describe the cargo of a whole vehicle: the amount and the capacity by cargo. */
static McpJson VehicleCargo(const Vehicle *front)
{
	std::map<CargoType, std::pair<uint, uint>> cargoes;
	for (const Vehicle *u = front; u != nullptr; u = u->Next()) {
		if (u->cargo_cap == 0 || !IsValidCargoType(u->cargo_type)) continue;
		auto &[carried, capacity] = cargoes[u->cargo_type];
		carried += u->cargo.StoredCount();
		capacity += u->cargo_cap;
	}

	McpJson json = McpJson::object();
	for (const auto &[cargo, amounts] : cargoes) json[McpCargoName(cargo)] = {{"carried", amounts.first}, {"capacity", amounts.second}};
	return json;
}

static McpJson GroupToJson(const Vehicle *v)
{
	const Group *g = Group::GetIfValid(v->group_id);
	if (g == nullptr) return nullptr;
	return {{"id", g->index.base()}, {"name", McpCleanText(GetString(STR_GROUP_NAME, g->index))}};
}

/** Get the years until a vehicle reaches its maximum age, negative when it is older. */
static double YearsLeft(const Vehicle *v)
{
	return std::round((v->max_age - v->age).base() * 10.0 / DAYS_IN_YEAR) / 10;
}

/** Get how full a vehicle leaves its stations on average, if that is known. */
static std::optional<uint> AverageLoad(const Vehicle *v)
{
	/* 0 and 1 are for unknown averages, the percentages start at 16. */
	const uint8_t occupancy = v->GetOrderOccupancyAverage();
	return occupancy >= 16 ? std::optional<uint>{occupancy - 16} : std::nullopt;
}

/** Get the amount of cargo in a whole vehicle, also what is reserved for it while it loads. */
uint McpVehicleCarried(const Vehicle *v)
{
	uint count = 0;
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) count += u->cargo.TotalCount();
	return count;
}

McpJson McpVehicleBrief(const Vehicle *v)
{
	McpJson json = {
		{"id", v->index.base()},
		{"name", VehicleName(v)},
		{"type", McpVehicleTypeName(v->type)},
		{"company", McpOwner(v->owner)},
		{"model", EngineName(v->engine_type)},
	};
	if (McpJson group = GroupToJson(v); !group.is_null()) json["group"] = std::move(group);
	json["status"] = McpVehicleStatus(v);
	if (McpJson destination = VehicleDestination(v); !destination.is_null()) json["destination"] = std::move(destination);
	if (!v->IsOverseas()) McpSetTile(json, v->tile);
	json["speed"] = McpSpeed(v->GetDisplaySpeed(), v->type);
	json["max_speed"] = McpSpeed(v->GetDisplayMaxSpeed(), v->type);
	json["cargo"] = VehicleCargo(v);
	json["profit_this_year"] = McpMoney(v->GetDisplayProfitThisYear());
	json["profit_last_year"] = McpMoney(v->GetDisplayProfitLastYear());
	json["age_years"] = DateDeltaToYearDelta(v->age).base();
	json["years_left"] = YearsLeft(v);
	if (const std::optional<uint> load = AverageLoad(v); load.has_value()) json["average_load_percent"] = *load;
	json["reliability_percent"] = ToPercent16(v->reliability);
	return json;
}

/** Whether a vehicle belongs in the lists: the front of a vehicle of a company, no train templates and no wagons without engine. */
static bool IsListedVehicle(const Vehicle *v)
{
	return v->type < VehicleType::CompanyEnd && v->IsPrimaryVehicle() && !(v->type == VehicleType::Train && Train::From(v)->IsVirtual());
}

/** Get where a vehicle is, INVALID_TILE if it is nowhere on the map. */
static TileIndex VehiclePosition(const Vehicle *v)
{
	return v->IsOverseas() ? INVALID_TILE : v->tile;
}

/** Whether a vehicle has a station or waypoint in its orders. */
static bool HasOrderTo(const Vehicle *v, StationID station)
{
	if (v->orders == nullptr) return false;
	for (const Order *o : v->Orders()) {
		if ((o->IsType(OT_GOTO_STATION) || o->IsType(OT_GOTO_WAYPOINT) || o->IsType(OT_IMPLICIT)) && o->GetDestination().ToStationID() == station) return true;
	}
	return false;
}

/** Get the value by which vehicles are sorted. */
static int64_t SortValue(const Vehicle *v, std::string_view sort)
{
	if (sort == "profit_this_year") return v->GetDisplayProfitThisYear().base();
	if (sort == "profit_last_year") return v->GetDisplayProfitLastYear().base();
	if (sort == "age") return v->age.base();
	if (sort == "reliability") return v->reliability;
	if (sort == "max_speed") return v->GetDisplayMaxSpeed();
	if (sort == "years_left") return (v->max_age - v->age).base();
	if (sort == "average_load") return AverageLoad(v).value_or(UINT8_MAX);
	return v->index.base();
}

/** Get the vehicles which the arguments of a tool ask for. */
static std::vector<const Vehicle *> FindVehicles(const McpArgs &args, const McpNear &near)
{
	const std::optional<VehicleType> type = McpVehicleTypeArg(args);
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const std::optional<int64_t> group = args.OptInt("group_id");
	const std::optional<int64_t> station = args.OptInt("station_id");
	const std::string status = args.Str("status");

	std::vector<const Vehicle *> vehicles;
	for (const Vehicle *v : Vehicle::IterateFrontOnly()) {
		if (!IsListedVehicle(v)) continue;
		if (type.has_value() && v->type != *type) continue;
		if (company.has_value() && v->owner != *company) continue;
		if (group.has_value() && !GroupIsInGroup(v->group_id, GroupID(static_cast<uint16_t>(*group)))) continue;
		if (station.has_value() && !HasOrderTo(v, StationID(static_cast<uint16_t>(*station)))) continue;
		if (cargo.has_value()) {
			const Vehicle *u = v;
			while (u != nullptr && (u->cargo_cap == 0 || u->cargo_type != *cargo)) u = u->Next();
			if (u == nullptr) continue;
		}
		if (!status.empty() && McpVehicleStatus(v).find(status) == std::string_view::npos) continue;
		if (!near.Contains(VehiclePosition(v))) continue;
		if (args.Has("max_years_left") && YearsLeft(v) > args.Int("max_years_left", 0)) continue;
		if (args.Has("name") && !McpNameMatches(args, VehicleName(v))) continue;
		vehicles.push_back(v);
	}

	return vehicles;
}

static McpToolResult ListVehicles(const McpArgs &args)
{
	const McpNear near(args);
	std::vector<const Vehicle *> vehicles = FindVehicles(args, near);
	const std::string sort = args.Str("sort_by", near.IsGiven() ? "distance" : "id");
	McpSort(vehicles, args.Bool("descending", false), [&](const Vehicle *v) { return sort == "distance" ? int64_t{near.Distance(VehiclePosition(v))} : SortValue(v, sort); });
	return McpPage(args, "vehicles", vehicles, 50, [&](const Vehicle *v) {
		McpJson json = McpVehicleBrief(v);
		near.AddDistance(json, VehiclePosition(v));
		McpKeepFields(json, args, VEHICLE_BRIEF_FIELDS);
		return json;
	});
}

/** Get the cargo of which a vehicle can carry most. */
static CargoType MainCargo(const Vehicle *front)
{
	std::map<CargoType, uint> capacities;
	for (const Vehicle *u = front; u != nullptr; u = u->Next()) {
		if (u->cargo_cap != 0 && IsValidCargoType(u->cargo_type)) capacities[u->cargo_type] += u->cargo_cap;
	}
	auto it = std::ranges::max_element(capacities, {}, [](const auto &item) { return item.second; });
	return it == capacities.end() ? INVALID_CARGO : it->first;
}

/** What is counted for a part of the vehicles. */
struct VehicleSummary {
	McpJson key;               ///< What the vehicles have in common.
	uint count = 0;            ///< Number of vehicles.
	uint loss = 0;             ///< Vehicles older than two years which lost money last year.
	uint too_old = 0;          ///< Vehicles which reached their maximum age.
	Money profit_this_year = 0; ///< Sum of the profits.
	Money profit_last_year = 0; ///< Sum of the profits of last year.
	Money running_cost = 0;    ///< Sum of the running costs per year.
	uint64_t reliability = 0;  ///< Sum of the reliabilities.
	int64_t age = 0;           ///< Sum of the ages in days.
	uint load = 0;             ///< Sum of the average loads which are known.
	uint load_count = 0;       ///< Number of vehicles with a known average load.

	void Add(const Vehicle *v)
	{
		this->count++;
		if (v->economy_age >= VEHICLE_PROFIT_MIN_AGE && v->GetDisplayProfitLastYear() < 0) this->loss++;
		if (v->age >= v->max_age) this->too_old++;
		this->profit_this_year += v->GetDisplayProfitThisYear();
		this->profit_last_year += v->GetDisplayProfitLastYear();
		this->running_cost += v->GetDisplayRunningCost();
		this->reliability += v->reliability;
		this->age += v->age.base();
		if (const std::optional<uint> load = AverageLoad(v); load.has_value()) {
			this->load += *load;
			this->load_count++;
		}
	}

	McpJson ToJson() const
	{
		McpJson json = this->key;
		json["vehicles"] = this->count;
		json["profit_this_year"] = McpMoney(this->profit_this_year);
		json["profit_last_year"] = McpMoney(this->profit_last_year);
		json["running_cost_per_year"] = McpMoney(this->running_cost);
		json["lost_money_last_year"] = this->loss;
		json["reached_maximum_age"] = this->too_old;
		json["average_age_years"] = std::round(this->age * 10.0 / this->count / DAYS_IN_YEAR) / 10;
		json["average_reliability_percent"] = ToPercent16(static_cast<uint16_t>(this->reliability / this->count));
		if (this->load_count != 0) json["average_load_percent"] = this->load / this->load_count;
		return json;
	}
};

static McpToolResult SummarizeVehicles(const McpArgs &args)
{
	const std::vector<const Vehicle *> vehicles = FindVehicles(args, McpNear(args));
	const std::string by = args.Str("group_by", "type");

	auto key = [&](const Vehicle *v) -> McpJson {
		if (by == "company") return {{"company", McpOwner(v->owner)}, {"name", McpCompanyName(v->owner)}};
		if (by == "cargo") {
			const CargoType cargo = MainCargo(v);
			return {{"cargo", IsValidCargoType(cargo) ? McpJson(McpCargoName(cargo)) : McpJson(nullptr)}};
		}
		if (by == "model") return {{"engine_id", v->engine_type.base()}, {"model", McpEngineName(v->engine_type)}, {"type", McpVehicleTypeName(v->type)}};
		if (by == "status") return {{"status", McpVehicleStatus(v)}};
		if (by == "group") return {{"group", GroupToJson(v)}, {"company", McpOwner(v->owner)}, {"type", McpVehicleTypeName(v->type)}};
		return {{"type", McpVehicleTypeName(v->type)}};
	};

	VehicleSummary total{McpJson::object()};
	std::map<std::string, VehicleSummary> parts;
	for (const Vehicle *v : vehicles) {
		McpJson json = key(v);
		VehicleSummary &part = parts[json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)];
		if (part.count == 0) part.key = std::move(json);
		part.Add(v);
		total.Add(v);
	}

	std::vector<const VehicleSummary *> sorted;
	for (const auto &[_, part] : parts) sorted.push_back(&part);
	McpSort(sorted, true, [](const VehicleSummary *part) { return part->count; });
	McpJson json = McpPage(args, "summary", sorted, 50, [](const VehicleSummary *part) { return part->ToJson(); });
	if (total.count != 0) json["all"] = total.ToJson();
	return json;
}

/** Describe a car ferry, or the trip of a road vehicle on one; nothing for other vehicles. */
static void AddCarFerry(McpJson &json, const Vehicle *v)
{
	auto station = [](StationID id) -> McpJson {
		const Station *st = Station::GetIfValid(id);
		if (st == nullptr) return nullptr;
		return {{"id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}};
	};

	if (IsCarFerry(v)) {
		/* The list holds each part of articulated vehicles. */
		McpJson aboard = McpJson::array();
		for (VehicleID id : Ship::From(v)->ferry_vehicles) {
			const Vehicle *rv = Vehicle::GetIfValid(id);
			if (rv == nullptr || rv->First() != rv) continue;
			aboard.push_back({{"id", rv->index.base()}, {"name", VehicleName(rv)}, {"company", McpOwner(rv->owner)}, {"leaves_at_station", station(RoadVehicle::From(rv)->ferry_dest)}});
		}
		json["car_ferry"] = {{"road_vehicles_aboard", std::move(aboard)}, {"capacity_in_road_vehicles", GetCarFerryCapacity(v)}};
	} else if (IsRoadVehicleAboardFerry(v)) {
		const RoadVehicle *rv = RoadVehicle::From(v);
		json["aboard_ferry"] = {{"ship_id", rv->ferry_carrier.base()}, {"leaves_at_station", station(rv->ferry_dest)}};
	}
}

/** Export the orders and dispatch schedules of a vehicle which has a list of orders, with the details which McpAddOrderDetails adds. */
static McpJson ExportOrders(const Vehicle *v)
{
	/* The format of the export of orders, see docs/order_list_serialisation_reference.md. */
	McpJson json = McpJson::parse(OrderListToJSONString(v->orders));
	if (!json.contains("orders")) json["orders"] = McpJson::array();
	McpJson &orders = json["orders"];
	if (orders.size() == v->GetNumOrders()) {
		for (VehicleOrderID i = 0; i < v->GetNumOrders(); i++) McpAddOrderDetails(orders[i], *v->GetOrder(i), v);
	}
	for (McpJson &order : orders) {
		if (auto it = order.find("max-speed"); it != order.end() && it->is_number_unsigned()) *it = McpSpeed(it->get<uint>(), v->type);
	}
	return json;
}

/** Get the orders of a vehicle, in the form in which get_vehicle has them. */
McpJson McpOrdersToJson(const Vehicle *v)
{
	return v->orders == nullptr ? McpJson::array() : std::move(ExportOrders(v)["orders"]);
}

static McpToolResult GetVehicle(const McpArgs &args)
{
	const Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("id", 0))));
	if (v == nullptr || v->type >= VehicleType::CompanyEnd) throw McpToolError{fmt::format("There is no vehicle with id {}, use list_vehicles", args.Int("id", 0))};
	v = v->First();

	McpJson json = McpVehicleBrief(v);
	json["profit_lifetime"] = McpMoney(v->GetDisplayProfitLifetime());
	json["running_cost_per_year"] = McpMoney(v->GetDisplayRunningCost());
	json["running_cost_per_year_moving"] = McpMoney(McpRunningCostMoving(v));
	json["built_year"] = v->build_year.base();
	json["age_days"] = v->age.base();
	json["max_age_years"] = DateDeltaToYearDelta(v->max_age).base();
	json["breakdowns_since_last_service"] = v->breakdowns_since_last_service;
	json["days_since_last_service"] = (EconTime::CurDate() - v->date_of_last_service).base();
	json["service_interval"] = {{"value", v->GetServiceInterval()}, {"unit", v->vehicle_flags.Test(VehicleFlag::ServiceIntervalIsPercent) ? "percent" : "days"}};

	if (const VehicleOwnerInfo *info = GetVehicleOwnerInfo(v->index); info != nullptr && !info->history.empty()) {
		McpJson owners = McpJson::array();
		for (const VehicleOwnerRecord &record : info->history) {
			owners.push_back({{"company", McpCleanText(record.GetCompanyName())}, {"from", McpDate(record.start)}, {"until", McpDate(record.end)}});
		}
		json["former_owners"] = std::move(owners);
	}
	if (v->IsOverseas()) {
		if (const Station *st = Station::GetIfValid(v->overseas_station); st != nullptr && st->IsOverseas()) {
			json["overseas_trip"] = {{"station_id", st->index.base()}, {"country", McpText(GetOverseasCountry(st->overseas->country).name)}, {"days_left", GetOverseasDaysLeft(v)}};
		}
	}
	AddCarFerry(json, v);
	if (v->IsGroundVehicle()) {
		const GroundVehicleCache *cache = v->GetGroundVehicleCache();
		json["power_hp"] = cache->cached_power;
		json["weight_t"] = cache->cached_weight;
		json["tractive_effort_kn"] = cache->cached_max_te / 1000;
		json["length_tiles"] = static_cast<double>(cache->cached_total_length) / TILE_SIZE;
	}
	if (const Station *st = Station::GetIfValid(v->last_station_visited); st != nullptr) {
		json["last_station"] = {{"id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}};
	}

	Money value = 0;
	McpJson units = McpJson::array();
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
		value += u->value;
		/* The shadow and the rotor of aircraft. */
		if (u->type == VehicleType::Aircraft && u != v && u->cargo_cap == 0) continue;
		McpJson unit = {{"id", u->index.base()}};
		/* The second part of an aircraft is only the place for its mail. */
		if (u->type != VehicleType::Aircraft || u == v) unit["model"] = EngineName(u->engine_type);
		if (u->IsGroundVehicle() && u->IsArticulatedPart()) unit["part_of_previous_unit"] = true;
		if (u->type == VehicleType::Train && Train::From(u)->IsRearDualheaded()) unit["rear_part_of_engine"] = true;
		if (u->cargo_cap != 0) {
			unit["cargo"] = McpCargoName(u->cargo_type);
			unit["carried"] = u->cargo.StoredCount();
			unit["capacity"] = u->cargo_cap;
			if (u->cargo.StoredCount() != 0) {
				if (const Station *st = Station::GetIfValid(u->cargo.GetFirstStation()); st != nullptr) unit["cargo_from_station"] = McpCleanText(st->GetCachedName());
			}
		}
		units.push_back(std::move(unit));
	}
	json["value"] = McpMoney(value);
	json["units"] = std::move(units);

	if (v->orders != nullptr) {
		McpJson orders = ExportOrders(v);
		json["orders"] = std::move(orders["orders"]);
		if (orders.contains("schedules")) json["dispatch_schedules"] = std::move(orders["schedules"]);
		json["current_order_index"] = v->cur_real_order_index;

		McpJson shared = McpJson::array();
		for (const Vehicle *u = v->FirstShared(); u != nullptr; u = u->NextShared()) {
			if (u != v) shared.push_back(u->index.base());
		}
		if (!shared.empty()) json["orders_shared_with_vehicles"] = std::move(shared);

		json["timetable"] = {{"complete", v->orders->IsCompleteTimetable()}, {"started", v->vehicle_flags.Test(VehicleFlag::TimetableStarted)}, {"late_ticks", v->lateness_counter}};
		McpJson &timetable = json["timetable"];
		timetable["automated"] = v->vehicle_flags.Test(VehicleFlag::AutomateTimetable);
		timetable["keeps_vehicles_apart"] = v->vehicle_flags.Test(VehicleFlag::TimetableSeparation);
		timetable["autofill_running"] = v->vehicle_flags.Test(VehicleFlag::AutofillTimetable);
		timetable["scheduled_dispatch"] = v->vehicle_flags.Test(VehicleFlag::ScheduledDispatch);
		if (!v->vehicle_flags.Test(VehicleFlag::TimetableStarted) && v->timetable_start > _state_ticks) timetable["starts_in_ticks"] = (v->timetable_start - _state_ticks).base();
		if (v->orders->IsCompleteTimetable()) json["timetable"]["duration_ticks"] = v->orders->GetTimetableTotalDuration();
	} else {
		json["orders"] = McpJson::array();
	}
	if (McpJson pending = McpPendingOrderChange(v); !pending.is_null()) json["pending_order_change"] = std::move(pending);
	McpKeepFields(json, args, VEHICLE_DETAIL_BRIEF_FIELDS);
	return json;
}

/* ---- Lists of orders ---- */

/** Vehicles which share their orders. */
struct OrderListSummary {
	const Vehicle *first; ///< The first one of them.
	std::vector<const Vehicle *> vehicles{};
	std::map<EngineID, uint> models{};
	CargoTypes cargoes{};
	Money profit_this_year = 0;
	Money profit_last_year = 0;
	uint stopped = 0;
	uint load = 0;       ///< Sum of the average loads which are known.
	uint load_count = 0; ///< Number of vehicles with a known average load.
};

static McpToolResult ListOrderLists(const McpArgs &args)
{
	const std::optional<VehicleType> type = McpVehicleTypeArg(args);
	std::optional<CompanyID> company = McpCompanyArg(args);
	if (!company.has_value() && Company::IsValidID(_local_company)) company = _local_company;
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const std::optional<int64_t> station = args.OptInt("station_id");

	std::vector<OrderListSummary> lists;
	for (const Vehicle *v : Vehicle::IterateFrontOnly()) {
		if (!IsListedVehicle(v) || v->orders == nullptr || v->FirstShared() != v) continue;
		if (type.has_value() && v->type != *type) continue;
		if (company.has_value() && v->owner != *company) continue;
		if (station.has_value() && !HasOrderTo(v, StationID(static_cast<uint16_t>(*station)))) continue;

		OrderListSummary list{v};
		for (const Vehicle *u = v; u != nullptr; u = u->NextShared()) {
			list.vehicles.push_back(u);
			list.models[u->engine_type]++;
			for (const Vehicle *w = u; w != nullptr; w = w->Next()) {
				if (w->cargo_cap != 0 && IsValidCargoType(w->cargo_type)) list.cargoes.Set(w->cargo_type);
			}
			list.profit_this_year += u->GetDisplayProfitThisYear();
			list.profit_last_year += u->GetDisplayProfitLastYear();
			if (u->vehstatus.Test(VehState::Stopped)) list.stopped++;
			if (const std::optional<uint> load = AverageLoad(u); load.has_value()) {
				list.load += *load;
				list.load_count++;
			}
		}
		if (cargo.has_value() && !list.cargoes.Test(*cargo)) continue;
		lists.push_back(std::move(list));
	}

	std::vector<const OrderListSummary *> sorted;
	for (const OrderListSummary &list : lists) sorted.push_back(&list);
	const std::string sort = args.Str("sort_by", "vehicles");
	McpSort(sorted, !args.Bool("ascending", false), [&](const OrderListSummary *list) -> int64_t {
		if (sort == "profit_this_year") return list->profit_this_year.base();
		if (sort == "profit_last_year") return list->profit_last_year.base();
		if (sort == "profit_per_vehicle") return list->profit_last_year.base() / static_cast<int64_t>(list->vehicles.size());
		if (sort == "average_load") return list->load_count == 0 ? -1 : list->load / list->load_count;
		return static_cast<int64_t>(list->vehicles.size());
	});

	return McpPage(args, "order_lists", sorted, 50, [&](const OrderListSummary *list) {
		McpJson json = {{"type", McpVehicleTypeName(list->first->type)}};
		if (!company.has_value()) json["company"] = McpOwner(list->first->owner);
		McpJson ids = McpJson::array();
		for (const Vehicle *v : list->vehicles) ids.push_back(v->index.base());
		json["vehicles"] = list->vehicles.size();
		json["vehicle_ids"] = std::move(ids);
		McpJson models = McpJson::object();
		for (const auto &[engine, count] : list->models) models[McpEngineName(engine)] = count;
		json["models"] = std::move(models);

		McpJson stops = McpJson::array();
		for (const Order *o : list->first->Orders()) {
			if (!o->IsType(OT_GOTO_STATION)) continue;
			const Station *st = Station::GetIfValid(o->GetDestination().ToStationID());
			if (st == nullptr) continue;
			McpJson stop = {{"id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}};
			if (std::ranges::find(stops, stop) == stops.end()) stops.push_back(std::move(stop));
		}
		json["stations"] = std::move(stops);
		json["cargo"] = McpCargoNames(list->cargoes);
		json["number_of_orders"] = list->first->GetNumOrders();
		json["profit_this_year"] = McpMoney(list->profit_this_year);
		json["profit_last_year"] = McpMoney(list->profit_last_year);
		if (list->load_count != 0) json["average_load_percent"] = list->load / list->load_count;
		if (list->stopped != 0) json["stopped"] = list->stopped;
		return json;
	});
}

void McpAddVehicleTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> SORTS{"id", "profit_this_year", "profit_last_year", "age", "reliability", "max_speed", "years_left", "average_load"};
	static const std::vector<std::string_view> SUMMARIES{"type", "company", "cargo", "model", "group", "status"};

	std::vector<McpParam> params{
		McpCompanyParam("Only vehicles of this company"),
		{"type", McpParamType::String, "Only this type of vehicle", false, MCP_VEHICLE_TYPES},
		McpCargoParam("Only vehicles which can carry this cargo now"),
		{"station_id", McpParamType::Integer, "Only vehicles with this station or waypoint in their orders", false, {}, 0, UINT16_MAX},
		{"group_id", McpParamType::Integer, "Only vehicles in this group or its subgroups", false, {}, 0, UINT16_MAX},
		{"status", McpParamType::String, "Only vehicles whose status contains this text, for example 'stopped', 'broken down', 'crashed', 'loading', 'cannot find', 'no orders', 'free path', 'routing restriction', 'ferry'"},
		McpNameParam(),
		{"max_years_left", McpParamType::Integer, "Only vehicles which reach their maximum age in this many years or have reached it, 0 for only the latter", false, {}, 0, 1000},
	};
	McpAddNearParams(params);

	std::vector<McpParam> summary_params = params;
	summary_params.push_back({"group_by", McpParamType::String, "What the vehicles of a part have in common, their type by default. cargo is the one of which a vehicle can carry most; group is the vehicle group without its subgroups", false, SUMMARIES});
	McpAddPageParams(summary_params, 50, 200);
	tools.push_back({"summarize_vehicles", "Summary of vehicles",
			"Count vehicles and add up their profits, running costs, ages and loads, split by company, type, cargo, model, group or status. Takes the same filters as list_vehicles. Use this for questions about many vehicles. "
			"lost_money_last_year only counts vehicles which are at least two years old.",
			std::move(summary_params), SummarizeVehicles});

	params.push_back({"sort_by", McpParamType::String, "Order of the results, by id by default", false, SORTS});
	params.push_back({"descending", McpParamType::Boolean, "Largest value first"});
	McpAddFieldParams(params, VEHICLE_FIELDS, VEHICLE_BRIEF_FIELDS);
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_vehicles", "Vehicles",
			"List the trains, road vehicles, ships and aircraft of all companies or a selection of them, with position, status, destination, cargo, profit, age, years until the maximum age, average load and reliability. "
			"The profit of last year is 0 for new vehicles and only of a part of the year for vehicles built in it. "
			"A train is one result; wagons standing in a depot without an engine are not listed.",
			std::move(params), ListVehicles});

	std::vector<std::string_view> detail_fields = VEHICLE_FIELDS;
	std::erase(detail_fields, "distance");
	detail_fields.insert(detail_fields.end(), VEHICLE_DETAIL_FIELDS.begin(), VEHICLE_DETAIL_FIELDS.end());
	std::vector<McpParam> detail_params{McpIdParam("Id of the vehicle, from list_vehicles")};
	McpAddFieldParams(detail_params, detail_fields, VEHICLE_DETAIL_BRIEF_FIELDS);
	tools.push_back({"get_vehicle", "Vehicle details",
			"Get everything about one vehicle: all its units (engines and wagons) with their cargo, orders, timetable, vehicles with shared orders, costs, value, service and power. Times in orders are in ticks; cargo ids in orders are those of list_cargoes. Orders which jump to another one have jump_to_index and the condition as add_orders takes it.",
			std::move(detail_params), GetVehicle});

	static const std::vector<std::string_view> LIST_SORTS{"vehicles", "profit_this_year", "profit_last_year", "profit_per_vehicle", "average_load"};
	std::vector<McpParam> list_params{
		McpCompanyParam("Only lists of this company, the one of the player by default"),
		{"type", McpParamType::String, "Only this type of vehicle", false, MCP_VEHICLE_TYPES},
		McpCargoParam("Only lists with vehicles which can carry this cargo now"),
		{"station_id", McpParamType::Integer, "Only lists with this station or waypoint", false, {}, 0, UINT16_MAX},
		{"sort_by", McpParamType::String, "What comes first: most vehicles by default. profit_per_vehicle is that of last year", false, LIST_SORTS},
		{"ascending", McpParamType::Boolean, "Smallest value first"},
	};
	McpAddPageParams(list_params, 50, 200);
	tools.push_back({"list_order_lists", "Order lists",
			"List the routes of a company: one row for each list of orders with all vehicles which share it, their models, stations, cargo, summed profit and average load. The shortest overview of what a company runs.",
			std::move(list_params), ListOrderLists});
}
