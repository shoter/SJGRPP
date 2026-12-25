/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_operate.cpp Tools of the MCP server which operate vehicles: starting, cloning, depots, selling, refits and the units of trains. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "company_func.h"
#include "depot_base.h"
#include "depot_map.h"
#include "engine_base.h"
#include "network/network_type.h"
#include "order_base.h"
#include "train.h"
#include "train_cmd.h"
#include "vehicle_base.h"
#include "vehicle_cmd.h"
#include "vehicle_func.h"

#include "safeguards.h"

/* ---- Vehicles ---- */

/**
 * Get a vehicle of the company.
 * @param id Id of the vehicle.
 * @param unit Whether it can also be a part of a train or a free wagon.
 */
Vehicle *McpOwnVehicle(int64_t id, bool unit)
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

Vehicle *McpVehicleArg(const McpArgs &args, const char *name)
{
	return McpOwnVehicle(args.Int(name, 0));
}

/** Get the ids of the vehicles in a list. */
std::vector<VehicleID> McpVehiclesArg(const McpArgs &args, bool unit)
{
	std::vector<VehicleID> ids;
	for (const auto &item : args.List("vehicle_ids")) {
		const VehicleID id = McpOwnVehicle(item.get<int64_t>(), unit)->index;
		if (std::ranges::find(ids, id) != ids.end()) throw McpToolError{fmt::format("The vehicle {} is in the list twice", id.base())};
		ids.push_back(id);
	}
	return ids;
}

/** Name a vehicle in errors, as only one of many can be the reason. */
std::string McpWhatVehicle(VehicleID id)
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

/* ---- Operation ---- */

static McpGameAction StartStopVehicles(const McpArgs &args)
{
	const bool stop = args.Str("action") == "stop";
	const std::vector<VehicleID> ids = McpVehiclesArg(args);

	McpGameAction action;
	for (VehicleID id : ids) {
		action.Add<Commands::StartStopVehicle>(TileIndex{0}, false, id, false);
		action.steps.back().what = McpWhatVehicle(id);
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
	if (const Vehicle *other = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("vehicle_id", 0)))); other != nullptr && IsCompanyBuildableVehicleType(other) && other->owner != _local_company && other->IsPrimaryVehicle()) {
		throw McpToolError{fmt::format("The vehicle {} belongs to company {}, and the game only lets a company clone its own vehicles. get_vehicle tells its model, cargo and orders, and list_refit_options its refit: buy the same with buy_vehicles", other->index.base(), other->owner.base())};
	}
	const Vehicle *v = McpVehicleArg(args);
	const std::string name = fmt::format("vehicle {}", v->index.base());
	TileIndex depot;
	if (args.Has("depot_id")) {
		if (args.Has("depot_x") || args.Has("depot_y")) throw McpToolError{"Give either 'depot_id', or 'depot_x' with 'depot_y'"};
		const Depot *d = Depot::GetIfValid(DepotID(static_cast<uint16_t>(args.Int("depot_id", 0))));
		if (d == nullptr) throw McpToolError{fmt::format("There is no depot with id {}; the destination of a vehicle which goes to a depot has its id, and hangars have none", args.Int("depot_id", 0))};
		const nlohmann::json at = {{"depot_x", TileX(d->xy)}, {"depot_y", TileY(d->xy)}};
		depot = McpDepotArg(McpArgs{at}, v->type, name);
	} else {
		if (!args.Has("depot_x") || !args.Has("depot_y")) throw McpToolError{"Give either 'depot_id', or 'depot_x' with 'depot_y'"};
		depot = McpDepotArg(args, v->type, name);
	}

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
	action.steps.back().what = McpWhatVehicle(v->index);
}

static McpGameAction SendToDepot(const McpArgs &args)
{
	const std::string name = args.Str("action", "stop");
	const bool cancel = name == "cancel";
	const bool specific = args.Has("depot_x") || args.Has("depot_y");
	if (specific && cancel) throw McpToolError{"'cancel' has no depot"};
	const std::vector<VehicleID> ids = McpVehiclesArg(args);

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
		action.steps.back().what = McpWhatVehicle(id);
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
	for (VehicleID id : McpVehiclesArg(args, true)) {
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
	const std::vector<VehicleID> ids = McpVehiclesArg(args);
	const bool choose = McpHasRefitChoice(args);

	McpGameAction action;
	McpJson expected = McpJson::array();
	for (VehicleID id : ids) {
		const std::vector<McpRefitVariant> variants = McpVehicleRefitVariants(Vehicle::Get(id), cargo);
		/* Without a choice the game takes for each unit what fits best to its present refit, as for clones and refits by orders. */
		uint8_t subtype = UINT8_MAX;
		const McpRefitVariant *variant = nullptr;
		if (choose) {
			variant = &McpChooseRefit(args, variants, McpWhatVehicle(id));
			subtype = variant->subtype;
		} else if (const auto it = std::ranges::find(variants, true, &McpRefitVariant::is_default); it != variants.end()) {
			variant = &*it;
		}
		if (variant != nullptr) expected.push_back({{"id", id.base()}, {"capacity", variant->capacity}, {"refit_subtype", variant->subtype}});
		action.Add<Commands::RefitVehicle>(TileIndex{0}, false, id, cargo, subtype, false, false, uint8_t{0});
		action.steps.back().what = McpWhatVehicle(id);
	}
	action.expect = [cargo, expected]() -> McpJson { return {{"cargo", McpCargoName(cargo)}, {"vehicles", expected}}; };
	action.describe = [ids, cargo](McpJson &json, const std::vector<CommandCost> &) {
		McpJson vehicles = McpJson::array();
		for (VehicleID id : ids) {
			const Vehicle *v = Vehicle::GetIfValid(id);
			if (v == nullptr) continue;
			McpJson vehicle = {{"id", id.base()}};
			vehicle.update(McpRefitState(v, cargo));
			vehicles.push_back(std::move(vehicle));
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
	const Vehicle *unit = McpOwnVehicle(args.Int("unit_id", 0), true);
	if (unit->type != VehicleType::Train) throw McpToolError{fmt::format("{} is not a part of a train", unit->index.base())};
	const Vehicle *after = nullptr;
	if (args.Has("after_unit_id")) {
		after = McpOwnVehicle(args.Int("after_unit_id", 0), true);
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

/** The parameter which #McpVehiclesArg reads. */
McpParam McpVehicleIdsParam(std::string description, bool required)
{
	return {"vehicle_ids", McpParamType::List, std::move(description), required, {}, 1, MCP_MAX_VEHICLES, {{"", McpParamType::Integer, ""}}};
}

void McpAddOperateTools(std::vector<McpToolDef> &tools)
{
	const McpParam vehicle_id{"vehicle_id", McpParamType::Integer, "Id of the vehicle", true};
	const McpParam depot_x = McpCoordinateParam("depot_x", "Tile of the depot or hangar", true);
	const McpParam depot_y = McpCoordinateParam("depot_y", "See depot_x", true);
	McpParam cargo = McpCargoParam("The new cargo");
	cargo.required = true;

	McpAddActTool(tools, "start_stop_vehicles", "Start or stop vehicles",
			"Start or stop vehicles, in a depot or on their way. Vehicles which are already started or stopped stay so.",
			{
				McpVehicleIdsParam("Ids of the vehicles"),
				{"action", McpParamType::String, "What to do", true, {"start", "stop"}},
			}, StartStopVehicles);

	McpAddActTool(tools, "clone_vehicle", "Clone a vehicle",
			"Buy new vehicles which are like an existing one, with the same units, cargo, size of the refit and orders. Only vehicles of the own company can be cloned. The easiest way to put more vehicles on a route.",
			{
				vehicle_id,
				{"depot_id", McpParamType::Integer, "Id of the depot in which they are built", false, {}, 0, UINT16_MAX},
				McpCoordinateParam("depot_x", "Instead of depot_id: tile of the depot or hangar", false),
				McpCoordinateParam("depot_y", "See depot_x", false),
				{"count", McpParamType::Integer, "Number of new vehicles, 1 by default", false, {}, 1, MCP_MAX_VEHICLES},
				{"share_orders", McpParamType::Boolean, "Share the orders with the existing vehicle, true by default; otherwise they are copied"},
			}, CloneVehicle);

	McpAddActTool(tools, "send_to_depot", "Send vehicles to a depot",
			"Send vehicles to the nearest depot or to a certain one. They arrive after some time; get_vehicle tells the status.",
			{
				McpVehicleIdsParam("Ids of the vehicles"),
				{"action", McpParamType::String, "What they do there, 'stop' by default: wait there stopped, only get a service, or be sold on arrival. 'cancel' lets them go on with their orders", false, {"stop", "service", "sell", "cancel"}},
				McpCoordinateParam("depot_x", "Tile of a certain depot or hangar", false),
				McpCoordinateParam("depot_y", "See depot_x", false),
			}, SendToDepot, true);

	McpAddActTool(tools, "sell_vehicles", "Sell vehicles",
			"Sell vehicles which are stopped in a depot. A train is sold with all its wagons.",
			{
				McpVehicleIdsParam("Ids of the vehicles, of units of trains, or of free wagons"),
				{"only_these_units", McpParamType::Boolean, "Of trains, sell only the engines and wagons with these ids instead of whole trains"},
			}, SellVehicles, true);

	std::vector<McpParam> refit_params{McpVehicleIdsParam("Ids of the vehicles"), std::move(cargo)};
	McpAddRefitParams(refit_params, "Without it a vehicle keeps its present size, if there is the same one for the new cargo");
	McpAddActTool(tools, "refit_vehicles", "Refit vehicles",
			"Refit vehicles, which are stopped in a depot, to another cargo or to another size for the same cargo. In a train all units which can carry it are refitted. Nothing is refitted when one of the vehicles does not have the wanted size.",
			std::move(refit_params), RefitVehicles);

	McpAddActTool(tools, "arrange_train", "Arrange the units of a train",
			"Move an engine or a wagon to another place in its train or into another train in the same depot, where both have to be stopped. get_vehicle lists the units.",
			{
				{"unit_id", McpParamType::Integer, "Id of the engine or wagon to move", true},
				{"after_unit_id", McpParamType::Integer, "Id of the unit behind which it is put. Without it, an engine becomes a train of its own, and a wagon goes to a train in the depot to which it fits"},
				{"with_following_units", McpParamType::Boolean, "Also move all units behind it"},
			}, ArrangeTrain);
}
