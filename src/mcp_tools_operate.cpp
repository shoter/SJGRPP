/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_operate.cpp Tools of the MCP server which operate vehicles: orders, starting, cloning, depots, selling, refits and the units of trains. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "company_func.h"
#include "depot_base.h"
#include "depot_map.h"
#include "engine_base.h"
#include "order_base.h"
#include "order_cmd.h"
#include "settings_type.h"
#include "station_base.h"
#include "train.h"
#include "train_cmd.h"
#include "vehicle_base.h"
#include "vehicle_cmd.h"
#include "vehicle_func.h"
#include "waypoint_base.h"

#include "safeguards.h"

static constexpr int64_t MAX_VEHICLES = 100; ///< Largest number of vehicles for one call.
static constexpr int64_t MAX_ORDERS = 100;   ///< Largest number of orders for one call.

/** A choice of a parameter, and its value in the game. */
template <typename T>
struct Choice {
	std::string_view name;
	T value;
};

static constexpr Choice<OrderLoadType> LOAD_CHOICES[] = {
	{"if available", OrderLoadType::LoadIfPossible}, {"full load of all cargoes", OrderLoadType::FullLoad}, {"full load of any cargo", OrderLoadType::FullLoadAny}, {"none", OrderLoadType::NoLoad},
};
static constexpr Choice<OrderUnloadType> UNLOAD_CHOICES[] = {
	{"if accepted", OrderUnloadType::UnloadIfPossible}, {"unload all", OrderUnloadType::Unload}, {"transfer", OrderUnloadType::Transfer}, {"none", OrderUnloadType::NoUnload},
};
static constexpr Choice<OrderDepotAction> DEPOT_CHOICES[] = {
	{"always go", DA_ALWAYS_GO}, {"service if needed", DA_SERVICE}, {"stop", DA_STOP}, {"unbunch", DA_UNBUNCH}, {"sell", DA_SELL},
};

template <typename T, size_t N>
static std::vector<std::string_view> ChoiceNames(const Choice<T> (&choices)[N])
{
	std::vector<std::string_view> names;
	for (const Choice<T> &choice : choices) names.push_back(choice.name);
	return names;
}

/** Get the value of an argument, which was already checked to be one of the names. */
template <typename T, size_t N>
static T ChoiceArg(const Choice<T> (&choices)[N], const std::string &name)
{
	return std::ranges::find(choices, name, &Choice<T>::name)->value;
}

/* ---- Vehicles ---- */

/**
 * Get a vehicle of the company.
 * @param id Id of the vehicle.
 * @param unit Whether it can also be a part of a train or a free wagon.
 */
static Vehicle *GetOwnVehicle(int64_t id, bool unit = false)
{
	Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(id)));
	if (v == nullptr || !IsCompanyBuildableVehicleType(v) || v->owner != _local_company || (v->type == VehicleType::Train && Train::From(v)->IsVirtual())) {
		throw McpToolError{fmt::format("The company has no vehicle with id {}, use list_vehicles", id)};
	}
	if (v->type == VehicleType::Train ? (!unit && !v->IsPrimaryVehicle()) : !v->IsPrimaryVehicle()) {
		throw McpToolError{fmt::format("{} is a part of the vehicle {}, or a wagon without an engine; give the id of a whole vehicle", id, v->First()->index.base())};
	}
	return v;
}

static Vehicle *VehicleArg(const McpArgs &args, const char *name = "vehicle_id")
{
	return GetOwnVehicle(args.Int(name, 0));
}

/** Get the ids of the vehicles in a list. */
static std::vector<VehicleID> VehiclesArg(const McpArgs &args, bool unit = false)
{
	std::vector<VehicleID> ids;
	for (const auto &item : args.List("vehicle_ids")) {
		const VehicleID id = GetOwnVehicle(item.get<int64_t>(), unit)->index;
		if (std::ranges::find(ids, id) != ids.end()) throw McpToolError{fmt::format("The vehicle {} is in the list twice", id.base())};
		ids.push_back(id);
	}
	return ids;
}

/** Name a vehicle in errors, as only one of many can be the reason. */
static std::string WhatVehicle(VehicleID id)
{
	return fmt::format("Vehicle {}", id.base());
}

/** Describe what the vehicles do now. */
static void DescribeStatus(McpJson &json, const std::vector<VehicleID> &ids)
{
	McpJson vehicles = McpJson::array();
	for (VehicleID id : ids) {
		const Vehicle *v = Vehicle::GetIfValid(id);
		if (v == nullptr) continue;
		McpJson vehicle = {{"id", id.base()}, {"status", McpVehicleStatus(v)}, {"orders", v->GetNumManualOrders()}};
		vehicles.push_back(std::move(vehicle));
	}
	json["vehicles"] = std::move(vehicles);
}

/* ---- Orders ---- */

/** Whether a new order of a vehicle passes stations without stopping, by default as in the settings of the player. */
static bool NonStopArg(const McpArgs &args, const Vehicle *v)
{
	if (!v->IsGroundVehicle()) return false;
	return args.Bool("non_stop", _settings_client.gui.new_nonstop || _settings_game.order.nonstop_only);
}

/** Make an order from its description. */
static Order MakeOrder(const McpArgs &args, const Vehicle *v)
{
	const bool depot = args.Has("depot_x") || args.Has("depot_y");
	const bool nearest = args.Bool("nearest_depot", false);
	if (args.Has("station_id") + args.Has("waypoint_id") + depot + nearest != 1) throw McpToolError{"Each order needs exactly one of 'station_id', 'waypoint_id', 'depot_x' with 'depot_y', and 'nearest_depot'"};
	if (!args.Has("station_id") && (args.Has("load") || args.Has("unload"))) throw McpToolError{"Only orders to stations have 'load' and 'unload'"};
	if (!depot && !nearest && args.Has("depot_action")) throw McpToolError{"Only orders to depots have a 'depot_action'"};
	if (!v->IsGroundVehicle() && args.Bool("non_stop", false)) throw McpToolError{"Only trains and road vehicles have 'non_stop'"};

	const bool non_stop = NonStopArg(args, v);
	Order order;
	if (args.Has("station_id")) {
		const StationID id(static_cast<uint16_t>(args.Int("station_id", 0)));
		if (!Station::IsValidID(id)) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", id.base())};
		order.MakeGoToStation(id);
		order.SetLoadType(ChoiceArg(LOAD_CHOICES, args.Str("load", "if available")));
		order.SetUnloadType(ChoiceArg(UNLOAD_CHOICES, args.Str("unload", "if accepted")));
		order.SetNonStopType(non_stop ? ONSF_NO_STOP_AT_INTERMEDIATE_STATIONS : ONSF_STOP_EVERYWHERE);
		order.SetStopLocation(v->type == VehicleType::Train ? _settings_client.gui.stop_location : OrderStopLocation::FarEnd);
		return order;
	}

	if (args.Has("waypoint_id")) {
		const StationID id(static_cast<uint16_t>(args.Int("waypoint_id", 0)));
		if (!Waypoint::IsValidID(id)) throw McpToolError{fmt::format("There is no waypoint with id {}", id.base())};
		order.MakeGoToWaypoint(id);
		order.SetNonStopType(non_stop ? ONSF_NO_STOP_AT_ANY_STATION : ONSF_STOP_EVERYWHERE);
		return order;
	}

	DestinationID destination = nearest ? DestinationID(DepotID::Invalid()) : GetDepotDestinationIndex(McpDepotArg(args, v->type, fmt::format("vehicle {}", v->index.base())));
	const OrderDepotAction depot_action = ChoiceArg(DEPOT_CHOICES, args.Str("depot_action", "always go"));
	OrderDepotTypeFlags type{OrderDepotTypeFlag::PartOfOrders};
	OrderDepotActionFlags action = nearest ? ODATFB_NEAREST_DEPOT : ODATF_SERVICE_ONLY;
	switch (depot_action) {
		case DA_SERVICE: type.Set(OrderDepotTypeFlag::Service); break;
		case DA_STOP: action |= ODATFB_HALT; break;
		case DA_UNBUNCH: action |= ODATFB_UNBUNCH; break;
		case DA_SELL: action |= ODATFB_HALT | ODATFB_SELL; break;
		default: break;
	}
	order.MakeGoToDepot(destination, type, non_stop ? ONSF_NO_STOP_AT_INTERMEDIATE_STATIONS : ONSF_STOP_EVERYWHERE, action);
	return order;
}

/** Describe the orders of a vehicle after they were changed. */
static void DescribeOrders(McpJson &json, VehicleID id)
{
	const Vehicle *v = Vehicle::GetIfValid(id);
	if (v == nullptr) return;
	json["number_of_orders"] = v->GetNumOrders();
	if (v->IsOrderListShared()) json["shared_by_vehicles"] = v->orders->GetNumVehicles();
}

static McpGameAction AddOrders(const McpArgs &args)
{
	const Vehicle *v = VehicleArg(args);
	const int64_t position = args.Int("position", v->GetNumOrders());
	if (position > v->GetNumOrders()) throw McpToolError{fmt::format("The vehicle has {} orders, so the position can be at most {}", v->GetNumOrders(), v->GetNumOrders())};

	McpGameAction action;
	/* Appended orders have no index, so that orders which the player adds at the same time do not matter. */
	const VehicleOrderID index = args.Has("position") ? static_cast<VehicleOrderID>(position) : INVALID_VEH_ORDER_ID;
	size_t number = 0;
	for (const auto &item : args.List("orders")) {
		const Order order = MakeOrder(McpArgs{item}, v);
		action.AddPayload<Commands::InsertOrder>(TileIndex{0}, false, InsertOrderCmdData(v->index, index, order));
		action.steps.back().what = fmt::format("orders[{}]", number++);
	}
	/* In the middle, the last one comes first and all get the same index, so that each is possible without the ones before it, as an estimate needs. */
	if (args.Has("position")) std::ranges::reverse(action.steps);
	action.describe = [id = v->index](McpJson &json, const std::vector<CommandCost> &) { DescribeOrders(json, id); };
	return action;
}

/** Get the index of an order of a vehicle. */
static VehicleOrderID OrderArg(const McpArgs &args, const char *name, const Vehicle *v)
{
	const int64_t index = args.Int(name, 0);
	if (index >= v->GetNumOrders()) throw McpToolError{fmt::format("The vehicle has {} orders, and the first one has the index 0", v->GetNumOrders())};
	return static_cast<VehicleOrderID>(index);
}

static McpGameAction EditOrder(const McpArgs &args)
{
	const Vehicle *v = VehicleArg(args);
	const VehicleID id = v->index;
	const VehicleOrderID index = OrderArg(args, "order_index", v);
	const Order *order = v->GetOrder(index);

	McpGameAction action;
	auto modify = [&](ModifyOrderFlags flag, uint16_t value, std::string_view what) {
		action.Add<Commands::ModifyOrder>(TileIndex{0}, false, id, index, flag, value, INVALID_CARGO, std::string{});
		action.steps.back().what = what;
	};
	auto only_for = [&](const char *name, OrderType type, const char *kind) {
		if (args.Has(name) && !order->IsType(type)) throw McpToolError{fmt::format("Only orders to {} have '{}'", kind, name)};
		return args.Has(name);
	};

	if (args.Has("non_stop")) {
		if (!v->IsGroundVehicle() || !(order->IsType(OT_GOTO_STATION) || order->IsType(OT_GOTO_DEPOT) || order->IsType(OT_GOTO_WAYPOINT))) throw McpToolError{"Only orders of trains and road vehicles to stations, waypoints and depots have 'non_stop'"};
		/* Whether the vehicle stops at the destination itself stays as it is. */
		const uint8_t destination = order->GetNonStopType() & ONSF_NO_STOP_AT_DESTINATION_STATION;
		modify(MOF_NON_STOP, destination | (args.Bool("non_stop", false) ? ONSF_NO_STOP_AT_INTERMEDIATE_STATIONS : ONSF_STOP_EVERYWHERE), "non_stop");
	}
	/* The command refuses to set what is already set. */
	if (only_for("unload", OT_GOTO_STATION, "stations")) {
		const OrderUnloadType unload = ChoiceArg(UNLOAD_CHOICES, args.Str("unload"));
		modify(MOF_UNLOAD, to_underlying(unload), "unload");
		action.steps.back().needed = [id, index, unload]() {
			const Vehicle *v = Vehicle::GetIfValid(id);
			return v == nullptr || index >= v->GetNumOrders() || v->GetOrder(index)->GetUnloadType() != unload;
		};
	}
	if (only_for("load", OT_GOTO_STATION, "stations")) modify(MOF_LOAD, to_underlying(ChoiceArg(LOAD_CHOICES, args.Str("load"))), "load");
	if (only_for("depot_action", OT_GOTO_DEPOT, "depots")) modify(MOF_DEPOT_ACTION, ChoiceArg(DEPOT_CHOICES, args.Str("depot_action")), "depot_action");
	if (args.Has("move_to")) {
		const VehicleOrderID target = OrderArg(args, "move_to", v);
		if (target != index) {
			action.Add<Commands::MoveOrder>(TileIndex{0}, false, id, index, target, uint16_t{1});
			action.steps.back().what = "move_to";
		}
	}
	if (action.steps.empty()) throw McpToolError{"Give at least one thing to change"};
	action.describe = [id](McpJson &json, const std::vector<CommandCost> &) { DescribeOrders(json, id); };
	return action;
}

static McpGameAction DeleteOrders(const McpArgs &args)
{
	const Vehicle *v = VehicleArg(args);
	const bool all = args.Bool("all", false);
	if (all == args.Has("order_index")) throw McpToolError{"Give either 'order_index' or 'all'"};

	McpGameAction action;
	action.Add<Commands::DeleteOrder>(TileIndex{0}, false, v->index, all ? INVALID_VEH_ORDER_ID : OrderArg(args, "order_index", v));
	action.describe = [id = v->index](McpJson &json, const std::vector<CommandCost> &) { DescribeOrders(json, id); };
	return action;
}

static McpGameAction ShareOrCopyOrders(const McpArgs &args)
{
	const Vehicle *from = VehicleArg(args, "from_vehicle_id");
	const bool share = args.Str("action") == "share";
	const std::vector<VehicleID> ids = VehiclesArg(args);

	McpGameAction action;
	for (VehicleID id : ids) {
		const Vehicle *v = Vehicle::Get(id);
		if (v == from) throw McpToolError{"A vehicle cannot get its own orders: take 'from_vehicle_id' out of 'vehicle_ids'"};
		if (v->type != from->type) throw McpToolError{fmt::format("Vehicle {} is of another type", id.base())};
		action.Add<Commands::CloneOrder>(TileIndex{0}, false, share ? CO_SHARE : CO_COPY, id, from->index);
		action.steps.back().what = WhatVehicle(id);
		if (share) {
			action.steps.back().needed = [id, from_id = from->index]() {
				const Vehicle *v = Vehicle::GetIfValid(id);
				const Vehicle *from = Vehicle::GetIfValid(from_id);
				return v == nullptr || from == nullptr || v->FirstShared() != from->FirstShared();
			};
		}
	}
	action.describe = [id = from->index](McpJson &json, const std::vector<CommandCost> &) { DescribeOrders(json, id); };
	return action;
}

/* ---- Operation ---- */

static McpGameAction StartStopVehicles(const McpArgs &args)
{
	const bool stop = args.Str("action") == "stop";
	const std::vector<VehicleID> ids = VehiclesArg(args);

	McpGameAction action;
	for (VehicleID id : ids) {
		action.Add<Commands::StartStopVehicle>(TileIndex{0}, false, id, false);
		action.steps.back().what = WhatVehicle(id);
		/* The command changes from one to the other, so it must not be given to a vehicle which is already as wanted. */
		action.steps.back().needed = [id, stop]() {
			const Vehicle *v = Vehicle::GetIfValid(id);
			return v == nullptr || v->vehstatus.Test(VehState::Stopped) != stop;
		};
	}
	action.describe = [ids](McpJson &json, const std::vector<CommandCost> &) { DescribeStatus(json, ids); };
	return action;
}

static McpGameAction CloneVehicle(const McpArgs &args)
{
	const Vehicle *v = VehicleArg(args);
	const TileIndex depot = McpDepotArg(args, v->type, fmt::format("vehicle {}", v->index.base()));

	McpGameAction action;
	action.Add<Commands::CloneVehicle>(depot, false, v->index, args.Bool("share_orders", true));
	action.repeat = static_cast<uint>(args.Int("count", 1));
	action.describe = [](McpJson &json, const std::vector<CommandCost> &results) {
		McpJson ids = McpJson::array();
		for (const CommandCost &result : results) {
			if (const auto id = result.GetResultData<VehicleID>(); id.has_value()) ids.push_back(id->base());
		}
		json["vehicle_ids"] = std::move(ids);
		json["note"] = "The vehicles are stopped in the depot, use start_stop_vehicles";
	};
	return action;
}

/** Add the command which sells a vehicle in a depot. */
static void AddSale(McpGameAction &action, const Vehicle *v, bool whole)
{
	action.Add<Commands::SellVehicle>(v->tile, false, v->index, SellVehicleFlags::ToUsedMarket | (whole ? SellVehicleFlags::SellChain : SellVehicleFlags::None), ClientID::Invalid);
	action.steps.back().what = WhatVehicle(v->index);
}

static McpGameAction SendToDepot(const McpArgs &args)
{
	const std::string name = args.Str("action", "stop");
	const bool cancel = name == "cancel";
	const bool specific = args.Has("depot_x") || args.Has("depot_y");
	if (specific && cancel) throw McpToolError{"'cancel' has no depot"};
	const std::vector<VehicleID> ids = VehiclesArg(args);

	DepotCommandFlags flags{cancel ? DepotCommandFlag::Cancel : DepotCommandFlag::DontCancel};
	OrderDepotActionFlags wanted = ODATFB_HALT;
	if (name == "service") {
		flags.Set(DepotCommandFlag::Service);
		wanted = ODATF_SERVICE_ONLY;
	} else if (name == "sell") {
		flags.Set(DepotCommandFlag::Sell);
		wanted = ODATFB_HALT | ODATFB_SELL;
	}
	if (specific) flags.Set(DepotCommandFlag::Specific);

	McpGameAction action;
	for (VehicleID id : ids) {
		const Vehicle *v = Vehicle::Get(id);
		const TileIndex depot = specific ? McpDepotArg(args, v->type, fmt::format("vehicle {}", id.base())) : INVALID_TILE;
		if (name == "sell" && v->IsStoppedInDepot()) {
			AddSale(action, v, true);
			continue;
		}
		action.Add<Commands::SendVehicleToDepot>(TileIndex{0}, false, id, flags, depot);
		action.steps.back().what = WhatVehicle(id);
		action.steps.back().needed = [id, cancel, specific, wanted]() {
			const Vehicle *v = Vehicle::GetIfValid(id);
			if (v == nullptr) return true;
			const bool going = v->current_order.IsType(OT_GOTO_DEPOT);
			if (cancel) return going;
			if (v->IsStoppedInDepot()) return false;
			return specific || !going || (v->current_order.GetDepotActionType() & (ODATFB_HALT | ODATFB_SELL)) != wanted;
		};
	}
	action.describe = [ids](McpJson &json, const std::vector<CommandCost> &) { DescribeStatus(json, ids); };
	return action;
}

static McpGameAction SellVehicles(const McpArgs &args)
{
	const bool single = args.Bool("only_these_units", false);

	McpGameAction action;
	for (VehicleID id : VehiclesArg(args, true)) {
		const Vehicle *v = Vehicle::Get(id);
		if (!single && v != v->First()) throw McpToolError{fmt::format("{} is a part of the train {}: give 'only_these_units' to sell this part alone, or the id of the train to sell all of it", id.base(), v->First()->index.base())};
		AddSale(action, v, !single);
	}
	action.describe = [](McpJson &json, const std::vector<CommandCost> &results) {
		json["sold"] = results.size();
		json["note"] = "A negative cost is money the company got";
	};
	return action;
}

static McpGameAction RefitVehicles(const McpArgs &args)
{
	const CargoType cargo = *McpCargoArg(args);
	const std::vector<VehicleID> ids = VehiclesArg(args);

	McpGameAction action;
	for (VehicleID id : ids) {
		bool possible = false;
		for (const Vehicle *u = Vehicle::Get(id); u != nullptr && !possible; u = u->Next()) possible = McpEngineCapacity(u->GetEngine(), cargo) != 0;
		if (!possible) throw McpToolError{fmt::format("No part of the vehicle {} can carry {}", id.base(), McpCargoName(cargo))};
		action.Add<Commands::RefitVehicle>(TileIndex{0}, false, id, cargo, uint8_t{0}, false, false, uint8_t{0});
		action.steps.back().what = WhatVehicle(id);
	}
	action.describe = [ids, cargo](McpJson &json, const std::vector<CommandCost> &) {
		McpJson vehicles = McpJson::array();
		for (VehicleID id : ids) {
			uint capacity = 0;
			for (const Vehicle *u = Vehicle::GetIfValid(id); u != nullptr; u = u->Next()) {
				if (u->cargo_type == cargo) capacity += u->cargo_cap;
			}
			vehicles.push_back({{"id", id.base()}, {"capacity", capacity}});
		}
		json["cargo"] = McpCargoName(cargo);
		json["vehicles"] = std::move(vehicles);
	};
	return action;
}

/** Describe the train or the row of free wagons a unit is in now. */
static McpJson TrainToJson(const Vehicle *front)
{
	McpJson units = McpJson::array();
	for (const Vehicle *u = front; u != nullptr; u = u->Next()) {
		if (!u->IsArticulatedPart()) units.push_back(u->index.base());
	}
	return {{"id", front->index.base()}, {"has_engine_in_front", front->IsPrimaryVehicle()}, {"units", std::move(units)}};
}

static McpGameAction ArrangeTrain(const McpArgs &args)
{
	const Vehicle *unit = GetOwnVehicle(args.Int("unit_id", 0), true);
	if (unit->type != VehicleType::Train) throw McpToolError{fmt::format("{} is not a part of a train", unit->index.base())};
	const Vehicle *after = nullptr;
	if (args.Has("after_unit_id")) {
		after = GetOwnVehicle(args.Int("after_unit_id", 0), true);
		if (after->type != VehicleType::Train) throw McpToolError{fmt::format("{} is not a part of a train", after->index.base())};
		if (after->First()->tile != unit->First()->tile) throw McpToolError{"Both have to be in the same depot"};
		if (after == unit) throw McpToolError{"A unit cannot be put behind itself"};
	}
	const VehicleID old_train = unit->First() == unit ? VehicleID::Invalid() : unit->First()->index;

	McpGameAction action;
	action.Add<Commands::MoveRailVehicle>(unit->tile, false, unit->index, after == nullptr ? VehicleID::Invalid() : after->index, args.Bool("with_following_units", false) ? MoveRailVehicleFlags::MoveChain : MoveRailVehicleFlags::None);
	action.describe = [id = unit->index, old_train](McpJson &json, const std::vector<CommandCost> &) {
		const Vehicle *v = Vehicle::GetIfValid(id);
		if (v == nullptr) return;
		json["train"] = TrainToJson(v->First());
		if (const Vehicle *old = Vehicle::GetIfValid(old_train); old != nullptr && old->First() != v->First()) json["old_train"] = TrainToJson(old->First());
	};
	return action;
}

/* ---- List of tools ---- */

void McpAddOperateTools(std::vector<McpToolDef> &tools)
{
	const McpParam vehicle_id{"vehicle_id", McpParamType::Integer, "Id of the vehicle", true};
	auto vehicle_ids = [](std::string description) {
		return McpParam{"vehicle_ids", McpParamType::List, std::move(description), true, {}, 1, MAX_VEHICLES, {{"", McpParamType::Integer, ""}}};
	};
	const McpParam load{"load", McpParamType::String, "How to load at a station, 'if available' by default. A full load waits until the vehicle is full", false, ChoiceNames(LOAD_CHOICES)};
	const McpParam unload{"unload", McpParamType::String, "How to unload at a station, 'if accepted' by default. 'transfer' leaves the cargo there for other vehicles", false, ChoiceNames(UNLOAD_CHOICES)};
	const McpParam depot_action{"depot_action", McpParamType::String, "What to do at a depot, 'always go' (for a service) by default. 'unbunch' waits there to spread the vehicles with the same orders", false, ChoiceNames(DEPOT_CHOICES)};
	const McpParam non_stop{"non_stop", McpParamType::Boolean, "Pass other stations on the way without stopping, only for trains and road vehicles; by default as in the settings of the player"};
	const McpParam depot_x = McpCoordinateParam("depot_x", "Tile of the depot or hangar", true);
	const McpParam depot_y = McpCoordinateParam("depot_y", "See depot_x", true);
	McpParam cargo = McpCargoParam("The new cargo");
	cargo.required = true;

	McpAddActTool(tools, "add_orders", "Add orders",
			"Add one or more orders to a vehicle: to stations, waypoints or depots. The vehicle repeats its orders from the first to the last. Vehicles with shared orders all get them. Start a stopped vehicle afterwards with start_stop_vehicles.",
			{
				vehicle_id,
				{"orders", McpParamType::List, "The orders, each with one destination", true, {}, 1, MAX_ORDERS, {
					{"station_id", McpParamType::Integer, "Go to this station", false, {}, 0, UINT16_MAX},
					{"waypoint_id", McpParamType::Integer, "Go over this waypoint or buoy", false, {}, 0, UINT16_MAX},
					McpCoordinateParam("depot_x", "Go to the depot or hangar on this tile", false),
					McpCoordinateParam("depot_y", "See depot_x", false),
					{"nearest_depot", McpParamType::Boolean, "Go to the nearest depot"},
					load, unload, depot_action, non_stop,
				}},
				{"position", McpParamType::Integer, "Index which the first new order gets, 0 for the start; by default they come after the existing orders", false, {}, 0, UINT16_MAX},
			}, AddOrders);

	McpAddActTool(tools, "edit_order", "Change an order",
			"Change how a vehicle loads, unloads or passes stations in one of its orders, what it does at a depot, or move the order to another place in the list. For another destination, add a new order and delete the old one. get_vehicle lists the orders. Changes all vehicles which share the orders.",
			{
				vehicle_id,
				{"order_index", McpParamType::Integer, "Index of the order, 0 for the first one", true, {}, 0, UINT16_MAX},
				load, unload, depot_action,
				{"non_stop", McpParamType::Boolean, "Pass other stations on the way without stopping, only for trains and road vehicles"},
				{"move_to", McpParamType::Integer, "New index of the order", false, {}, 0, UINT16_MAX},
			}, EditOrder);

	McpAddActTool(tools, "delete_orders", "Delete orders",
			"Delete one order, for all vehicles which share the orders, or all orders of one vehicle, which then does not share them any more.",
			{
				vehicle_id,
				{"order_index", McpParamType::Integer, "Index of the order, 0 for the first one", false, {}, 0, UINT16_MAX},
				{"all", McpParamType::Boolean, "Delete all orders of this vehicle"},
			}, DeleteOrders, true);

	McpAddActTool(tools, "share_or_copy_orders", "Share or copy orders",
			"Give vehicles the orders of another vehicle of the same type, in place of their own orders. When shared, a later change is a change for all of them.",
			{
				vehicle_ids("Ids of the vehicles which get the orders"),
				{"from_vehicle_id", McpParamType::Integer, "Id of the vehicle which has the orders", true},
				{"action", McpParamType::String, "What to do", true, {"share", "copy"}},
			}, ShareOrCopyOrders, true);

	McpAddActTool(tools, "start_stop_vehicles", "Start or stop vehicles",
			"Start or stop vehicles, in a depot or on their way. Vehicles which are already started or stopped stay so.",
			{
				vehicle_ids("Ids of the vehicles"),
				{"action", McpParamType::String, "What to do", true, {"start", "stop"}},
			}, StartStopVehicles);

	McpAddActTool(tools, "clone_vehicle", "Clone a vehicle",
			"Buy new vehicles which are like an existing one, with the same units, cargo and orders. The easiest way to put more vehicles on a route.",
			{
				vehicle_id, depot_x, depot_y,
				{"count", McpParamType::Integer, "Number of new vehicles, 1 by default", false, {}, 1, MAX_VEHICLES},
				{"share_orders", McpParamType::Boolean, "Share the orders with the existing vehicle, true by default; otherwise they are copied"},
			}, CloneVehicle);

	McpAddActTool(tools, "send_to_depot", "Send vehicles to a depot",
			"Send vehicles to the nearest depot or to a certain one. They arrive after some time; get_vehicle tells the status.",
			{
				vehicle_ids("Ids of the vehicles"),
				{"action", McpParamType::String, "What they do there, 'stop' by default: wait there stopped, only get a service, or be sold on arrival. 'cancel' lets them go on with their orders", false, {"stop", "service", "sell", "cancel"}},
				McpCoordinateParam("depot_x", "Tile of a certain depot or hangar", false),
				McpCoordinateParam("depot_y", "See depot_x", false),
			}, SendToDepot, true);

	McpAddActTool(tools, "sell_vehicles", "Sell vehicles",
			"Sell vehicles which are stopped in a depot. A train is sold with all its wagons.",
			{
				vehicle_ids("Ids of the vehicles, of units of trains, or of free wagons"),
				{"only_these_units", McpParamType::Boolean, "Of trains, sell only the engines and wagons with these ids instead of whole trains"},
			}, SellVehicles, true);

	McpAddActTool(tools, "refit_vehicles", "Refit vehicles",
			"Refit vehicles, which are stopped in a depot, to another cargo. In a train all units which can carry it are refitted.",
			{vehicle_ids("Ids of the vehicles"), std::move(cargo)}, RefitVehicles);

	McpAddActTool(tools, "arrange_train", "Arrange the units of a train",
			"Move an engine or a wagon to another place in its train or into another train in the same depot, where both have to be stopped. get_vehicle lists the units.",
			{
				{"unit_id", McpParamType::Integer, "Id of the engine or wagon to move", true},
				{"after_unit_id", McpParamType::Integer, "Id of the unit behind which it is put. Without it, an engine becomes a train of its own, and a wagon goes to a train in the depot to which it fits"},
				{"with_following_units", McpParamType::Boolean, "Also move all units behind it"},
			}, ArrangeTrain);
}
