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
#include "date_func.h"
#include "depot_base.h"
#include "engine_base.h"
#include "group.h"
#include "map_func.h"
#include "order_base.h"
#include "order_serialisation.h"
#include "overseas.h"
#include "roadveh.h"
#include "station_base.h"
#include "strings_func.h"
#include "train.h"
#include "used_vehicle.h"
#include "vehicle_base.h"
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

/** Get what a vehicle is doing, in the order in which the vehicle window decides it. */
static std::string_view VehicleStatus(const Vehicle *v)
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
			return "loading or unloading";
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

static McpJson VehicleBrief(const Vehicle *v)
{
	McpJson json = {
		{"id", v->index.base()},
		{"name", VehicleName(v)},
		{"type", McpVehicleTypeName(v->type)},
		{"company", McpOwner(v->owner)},
		{"model", EngineName(v->engine_type)},
	};
	if (McpJson group = GroupToJson(v); !group.is_null()) json["group"] = std::move(group);
	json["status"] = VehicleStatus(v);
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

static McpToolResult ListVehicles(const McpArgs &args)
{
	const std::optional<VehicleType> type = McpVehicleTypeArg(args);
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const std::optional<int64_t> group = args.OptInt("group_id");
	const std::optional<int64_t> station = args.OptInt("station_id");
	const std::string status = args.Str("status");
	const McpNear near(args);
	auto position = [](const Vehicle *v) { return v->IsOverseas() ? INVALID_TILE : v->tile; };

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
		if (!status.empty() && VehicleStatus(v).find(status) == std::string_view::npos) continue;
		if (!near.Contains(position(v))) continue;
		if (args.Has("max_years_left") && YearsLeft(v) > args.Int("max_years_left", 0)) continue;
		if (args.Has("name") && !McpNameMatches(args, VehicleName(v))) continue;
		vehicles.push_back(v);
	}

	const std::string sort = args.Str("sort_by", near.IsGiven() ? "distance" : "id");
	McpSort(vehicles, args.Bool("descending", false), [&](const Vehicle *v) { return sort == "distance" ? int64_t{near.Distance(position(v))} : SortValue(v, sort); });
	return McpPage(args, "vehicles", vehicles, 50, [&](const Vehicle *v) {
		McpJson json = VehicleBrief(v);
		near.AddDistance(json, position(v));
		return json;
	});
}

static McpToolResult GetVehicle(const McpArgs &args)
{
	const Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("id", 0))));
	if (v == nullptr || v->type >= VehicleType::CompanyEnd) throw McpToolError{fmt::format("There is no vehicle with id {}, use list_vehicles", args.Int("id", 0))};
	v = v->First();

	McpJson json = VehicleBrief(v);
	json["profit_lifetime"] = McpMoney(v->GetDisplayProfitLifetime());
	json["running_cost_per_year"] = McpMoney(v->GetDisplayRunningCost());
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
		/* The format of the export of orders, see docs/order_list_serialisation_reference.md. */
		McpJson orders = McpJson::parse(OrderListToJSONString(v->orders));
		json["orders"] = orders.contains("orders") ? std::move(orders["orders"]) : McpJson::array();
		for (McpJson &order : json["orders"]) {
			if (auto it = order.find("max-speed"); it != order.end() && it->is_number_unsigned()) *it = McpSpeed(it->get<uint>(), v->type);
		}
		if (orders.contains("schedules")) json["dispatch_schedules"] = std::move(orders["schedules"]);
		json["current_order_index"] = v->cur_real_order_index;

		McpJson shared = McpJson::array();
		for (const Vehicle *u = v->FirstShared(); u != nullptr; u = u->NextShared()) {
			if (u != v) shared.push_back(u->index.base());
		}
		if (!shared.empty()) json["orders_shared_with_vehicles"] = std::move(shared);

		json["timetable"] = {{"complete", v->orders->IsCompleteTimetable()}, {"started", v->vehicle_flags.Test(VehicleFlag::TimetableStarted)}, {"late_ticks", v->lateness_counter}};
		if (v->orders->IsCompleteTimetable()) json["timetable"]["duration_ticks"] = v->orders->GetTimetableTotalDuration();
	} else {
		json["orders"] = McpJson::array();
	}
	return json;
}

void McpAddVehicleTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> SORTS{"id", "profit_this_year", "profit_last_year", "age", "reliability", "max_speed", "years_left", "average_load"};

	std::vector<McpParam> params{
		McpCompanyParam("Only vehicles of this company"),
		{"type", McpParamType::String, "Only this type of vehicle", false, MCP_VEHICLE_TYPES},
		McpCargoParam("Only vehicles which can carry this cargo now"),
		{"station_id", McpParamType::Integer, "Only vehicles with this station or waypoint in their orders", false, {}, 0, UINT16_MAX},
		{"group_id", McpParamType::Integer, "Only vehicles in this group or its subgroups", false, {}, 0, UINT16_MAX},
		{"status", McpParamType::String, "Only vehicles whose status contains this text, for example 'stopped', 'broken down', 'crashed', 'loading', 'cannot find', 'no orders', 'free path', 'routing restriction'"},
		McpNameParam(),
		{"max_years_left", McpParamType::Integer, "Only vehicles which reach their maximum age in this many years or have reached it, 0 for only the latter", false, {}, 0, 1000},
		{"sort_by", McpParamType::String, "Order of the results, by id by default", false, SORTS},
		{"descending", McpParamType::Boolean, "Largest value first"},
	};
	McpAddNearParams(params);
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_vehicles", "Vehicles",
			"List the trains, road vehicles, ships and aircraft of all companies or a selection of them, with position, status, destination, cargo, profit, age, years until the maximum age, average load and reliability. "
			"The profit of last year is 0 for new vehicles and only of a part of the year for vehicles built in it. "
			"A train is one result; wagons standing in a depot without an engine are not listed.",
			std::move(params), ListVehicles});

	tools.push_back({"get_vehicle", "Vehicle details",
			"Get everything about one vehicle: all its units (engines and wagons) with their cargo, orders, timetable, vehicles with shared orders, costs, value, service and power. Times in orders are in ticks; cargo ids in orders are those of list_cargoes.",
			{McpIdParam("Id of the vehicle, from list_vehicles")}, GetVehicle});
}
