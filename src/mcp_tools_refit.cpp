/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_refit.cpp The tool of the MCP server which lists the refits of a vehicle, and choosing one of them for the tools which refit. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "aircraft.h"
#include "articulated_vehicles.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "depot_base.h"
#include "depot_map.h"
#include "engine_base.h"
#include "engine_func.h"
#include "ground_vehicle.hpp"
#include "map_func.h"
#include "ship.h"
#include "station_base.h"
#include "strings_func.h"
#include "train.h"
#include "vehicle_base.h"
#include "vehicle_cmd.h"
#include "vehicle_func.h"
#include "vehicle_gui.h"

#include "table/strings.h"

#include "safeguards.h"

/** Whether a part of a train belongs to a unit: the unit itself, its articulated parts, and the other end of an engine with two. */
static bool IsPartOfUnit(const Vehicle *part, const Vehicle *unit)
{
	if (part->type != VehicleType::Train) return true;
	const Train *t = Train::From(part)->GetFirstEnginePart();
	return t == unit || (t->IsRearDualheaded() && t->other_multiheaded_part == unit);
}

/**
 * Get what a vehicle can carry of a cargo as it is now.
 * @param only_unit Of trains, count only the unit \a v and not those behind it.
 */
static uint CapacityOf(const Vehicle *v, CargoType cargo, bool only_unit = false)
{
	uint capacity = 0;
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
		if (u->cargo_type == cargo && (!only_unit || IsPartOfUnit(u, v))) capacity += u->cargo_cap;
	}
	return capacity;
}

/** Get the first part of a vehicle which is made for a cargo, nullptr if there is none. */
static const Vehicle *PartFor(const Vehicle *v, CargoType cargo)
{
	while (v != nullptr && (v->cargo_type != cargo || !v->GetEngine()->CanCarryCargo())) v = v->Next();
	return v;
}

/** Get the running costs of a vehicle per year while it drives; they are lower while it stands. */
Money McpRunningCostMoving(const Vehicle *v)
{
	AutoRestoreBackup speed(const_cast<Vehicle *>(v)->cur_speed, uint16_t{1});
	return v->GetDisplayRunningCost();
}

/**
 * Describe what a vehicle can carry of a cargo as it is now, with the subtype of its refit.
 * @param only_unit Of trains, tell this only about the unit \a v and not about those behind it.
 */
McpJson McpRefitState(const Vehicle *v, CargoType cargo, bool only_unit)
{
	McpJson json = {{"capacity", CapacityOf(v, cargo, only_unit)}};
	if (const Vehicle *part = PartFor(v, cargo); part != nullptr) {
		json["refit_subtype"] = part->cargo_subtype;
		if (const std::string text = McpText(GetCargoSubtypeText(part)); !text.empty()) json["refit_text"] = text;
	}
	return json;
}

/** Get the subtypes to which a vehicle can be refitted; one without a text when the player has no choice. */
static std::vector<McpRefitVariant> ListVariants(Vehicle *v, CargoType cargo)
{
	std::vector<McpRefitVariant> variants;
	for (const auto &[subtype, text] : GetRefitSubtypes(v, cargo)) variants.push_back({subtype, McpText(text)});
	if (variants.empty()) variants.push_back({});
	return variants;
}

/**
 * Get the variants in which an existing vehicle can carry a cargo.
 * @throws McpToolError when it cannot be refitted at all.
 */
std::vector<McpRefitVariant> McpVehicleRefitVariants(const Vehicle *vehicle, CargoType cargo)
{
	Vehicle *v = Vehicle::Get(vehicle->index);
	bool possible = false;
	for (const Vehicle *u = v; u != nullptr && !possible; u = u->Next()) possible = McpEngineCapacity(u->GetEngine(), cargo) != 0;
	if (!possible) throw McpToolError{fmt::format("No part of the vehicle {} can carry {}", v->index.base(), McpCargoName(cargo))};

	/* What the refit keeps or chooses by itself. */
	const Vehicle *first = v;
	while (first != nullptr && !(first->GetEngine()->CanCarryCargo() && first->GetEngine()->info.refit_mask.Test(cargo))) first = first->Next();
	const uint8_t kept = first == nullptr ? 0 : GetBestFittingSubType(first, Vehicle::Get(first->index), cargo);
	const Vehicle *present = PartFor(v, cargo);

	/* The details of all companies can be read. */
	AutoRestoreBackup cur_company(_current_company, v->owner);
	std::vector<McpRefitVariant> variants = ListVariants(v, cargo);
	for (McpRefitVariant &variant : variants) {
		CommandCost cost = Command<Commands::RefitVehicle>::Do(DoCommandFlag::QueryCost, v->index, cargo, variant.subtype, false, false, 0);
		if (cost.Failed()) throw McpToolError{fmt::format("{}: {}", McpWhatVehicle(v->index), McpFailureText(cost))};
		variant.capacity = _returned_refit_capacity;
		variant.cost = cost.GetCost();
		variant.is_default = variant.subtype == kept;
		variant.is_present = present != nullptr && present->cargo_subtype == variant.subtype;
	}
	return variants;
}

/**
 * Get the variants in which a new vehicle can carry a cargo, by looking at one which is only built for a moment.
 * @param depot Where it would be bought.
 * @param[out] price Price of the vehicle without a refit.
 * @throws McpToolError when it cannot be bought there, or cannot carry the cargo.
 */
std::vector<McpRefitVariant> McpEngineRefitVariants(const Engine *e, CargoType cargo, TileIndex depot, Money *price)
{
	if (cargo == INVALID_CARGO || McpEngineCapacity(e, cargo) == 0) throw McpToolError{fmt::format("'{}' cannot carry {}", McpEngineName(e->index), cargo == INVALID_CARGO ? "cargo" : McpCargoName(cargo))};

	AutoRestoreBackup cur_company(_current_company, _local_company);
	std::vector<McpRefitVariant> variants;
	const auto inspect = [&](Vehicle *v) {
		variants = ListVariants(v, cargo);
		const uint8_t count = McpUnitsToRefit(e);
		const auto refit = [&](DoCommandFlags flags, uint8_t subtype) { return CmdRefitVehicle(flags, v->index, cargo, subtype, false, false, count); };
		/* First all prices, as they depend on what the vehicle carried before. */
		for (McpRefitVariant &variant : variants) {
			variant.is_default = variant.subtype == 0;
			if (variant.subtype == v->cargo_subtype && cargo == e->GetDefaultCargoType()) continue;
			if (const CommandCost cost = refit(DoCommandFlag::QueryCost, variant.subtype); cost.Succeeded()) variant.cost = cost.GetCost();
		}
		for (McpRefitVariant &variant : variants) {
			refit({DoCommandFlag::Execute, DoCommandFlag::AutoReplace}, variant.subtype);
			variant.capacity = CapacityOf(v, cargo);
			variant.running_cost = McpRunningCostMoving(v);
			if (v->IsGroundVehicle()) variant.length = v->GetGroundVehicleCache()->cached_total_length;
		}
	};
	CommandCost cost = InspectNewVehicle(depot, e->index, inspect);
	if (cost.Failed()) throw McpToolError{fmt::format("'{}' cannot be bought at ({}, {}): {}", McpEngineName(e->index), TileX(depot), TileY(depot), McpFailureText(cost))};
	if (price != nullptr) *price = cost.GetCost();
	return variants;
}

/** Get the number of units to refit after buying a model, as the game does: free wagons which a train took stay as they are, all parts of ships are refitted. */
uint8_t McpUnitsToRefit(const Engine *e)
{
	return e->type == VehicleType::Ship ? 0 : 1;
}

/** Whether the arguments choose a variant of a refit. */
bool McpHasRefitChoice(const McpArgs &args)
{
	if (args.Has("refit_capacity") && args.Has("refit_subtype")) throw McpToolError{"Give either 'refit_capacity' or 'refit_subtype', not both"};
	return args.Has("refit_capacity") || args.Has("refit_subtype");
}

/**
 * Get the variant which the arguments choose.
 * @param variants The possible ones.
 * @param what Name of the vehicle for the error.
 * @throws McpToolError when there is no such variant.
 */
const McpRefitVariant &McpChooseRefit(const McpArgs &args, const std::vector<McpRefitVariant> &variants, const std::string &what)
{
	const bool by_capacity = args.Has("refit_capacity");
	const int64_t wanted = args.Int(by_capacity ? "refit_capacity" : "refit_subtype", 0);

	/* Several variants can have the same capacity, for example with other colours. */
	const McpRefitVariant *found = nullptr;
	for (const McpRefitVariant &variant : variants) {
		if ((by_capacity ? variant.capacity : variant.subtype) != wanted) continue;
		if (found == nullptr || variant.is_default) found = &variant;
	}
	if (found != nullptr) return *found;

	std::string possible;
	std::vector<uint> seen;
	for (const McpRefitVariant &variant : variants) {
		const uint value = by_capacity ? variant.capacity : variant.subtype;
		if (std::ranges::find(seen, value) != seen.end()) continue;
		seen.push_back(value);
		possible += fmt::format("{}{}", possible.empty() ? "" : ", ", value);
	}
	throw McpToolError{fmt::format("{} has no refit with the {} {}; possible: {}", what, by_capacity ? "capacity" : "subtype", wanted, possible)};
}

/** The parameters which #McpChooseRefit reads. */
void McpAddRefitParams(std::vector<McpParam> &params, const std::string &otherwise)
{
	params.push_back({"refit_capacity", McpParamType::Integer, "For models with several refits for the same cargo, such as trams with more or fewer wagons: take the one with exactly this capacity, see list_refit_options. " + otherwise, false, {}, 0, INT32_MAX});
	params.push_back({"refit_subtype", McpParamType::Integer, "Instead of refit_capacity: the subtype of the refit, from list_refit_options", false, {}, 0, UINT8_MAX});
}

/* ---- The tool ---- */

/** Get the variants of a new vehicle, in whatever depot of the company it can be bought. */
static std::vector<McpRefitVariant> VariantsInAnyDepot(const Engine *e, CargoType cargo)
{
	std::string error;
	auto attempt = [&](TileIndex tile) -> std::vector<McpRefitVariant> {
		try {
			return McpEngineRefitVariants(e, cargo, tile);
		} catch (const McpToolError &failure) {
			if (error.empty()) error = failure.message;
			return {};
		}
	};

	if (e->type == VehicleType::Aircraft) {
		for (const Station *st : Station::Iterate()) {
			if (st->owner != _local_company || !st->facilities.Test(StationFacility::Airport)) continue;
			for (uint i = 0; i < st->airport.GetNumHangars(); i++) {
				if (auto variants = attempt(st->airport.GetHangarTile(i)); !variants.empty()) return variants;
			}
		}
	} else {
		for (const Depot *d : Depot::Iterate()) {
			if (!IsDepotTile(d->xy) || !IsTileOwner(d->xy, _local_company) || GetDepotVehicleType(d->xy) != e->type) continue;
			if (auto variants = attempt(d->xy); !variants.empty()) return variants;
		}
	}
	if (!error.empty()) throw McpToolError{std::move(error)};
	throw McpToolError{fmt::format("The variants of a model are only known where it can be bought, and the company has no depot or hangar for '{}'; build one, or give 'vehicle_id' of an existing vehicle", McpEngineName(e->index))};
}

static McpToolResult ListRefitOptions(const McpArgs &args)
{
	if (args.Has("engine_id") == args.Has("vehicle_id")) throw McpToolError{"Give either 'engine_id' or 'vehicle_id'"};
	const std::optional<CargoType> asked = McpCargoArg(args);

	McpJson json;
	CargoType cargo = asked.value_or(INVALID_CARGO);
	std::vector<McpRefitVariant> variants;
	if (args.Has("vehicle_id")) {
		if (args.Has("depot_x") || args.Has("depot_y")) throw McpToolError{"The depot is only for 'engine_id'"};
		const Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("vehicle_id", 0))));
		if (v == nullptr || !IsCompanyBuildableVehicleType(v) || !v->IsPrimaryVehicle()) throw McpToolError{fmt::format("There is no vehicle with id {}, use list_vehicles", args.Int("vehicle_id", 0))};
		for (const Vehicle *u = v; u != nullptr && cargo == INVALID_CARGO; u = u->Next()) {
			if (u->cargo_cap != 0) cargo = u->cargo_type;
		}
		if (cargo == INVALID_CARGO) throw McpToolError{fmt::format("The vehicle {} carries nothing now, give the 'cargo'", v->index.base())};
		variants = McpVehicleRefitVariants(v, cargo);
		json["vehicle_id"] = v->index.base();
	} else {
		if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company; only the refits of existing vehicles are known, give 'vehicle_id'"};
		const Engine *e = McpBuyableEngineArg(args);
		if (cargo == INVALID_CARGO) cargo = e->GetDefaultCargoType();
		if (args.Has("depot_x") || args.Has("depot_y")) {
			variants = McpEngineRefitVariants(e, cargo, McpDepotArg(args, e->type, McpEngineName(e->index)));
		} else {
			variants = VariantsInAnyDepot(e, cargo);
		}
		json["engine_id"] = e->index.base();
	}

	json["cargo"] = McpCargoName(cargo);
	McpJson list = McpJson::array();
	for (const McpRefitVariant &variant : variants) {
		McpJson item = {{"subtype", variant.subtype}, {"capacity", variant.capacity}, {"refit_cost", McpMoney(variant.cost)}};
		if (!variant.text.empty()) item["text"] = variant.text;
		if (variant.length != 0) item["length_tiles"] = static_cast<double>(variant.length) / TILE_SIZE;
		if (variant.running_cost.has_value()) item["running_cost_per_year"] = McpMoney(*variant.running_cost);
		if (variant.is_default) item["default"] = true;
		if (variant.is_present) item["present"] = true;
		list.push_back(std::move(item));
	}
	json["refit_options"] = std::move(list);
	return json;
}

void McpAddRefitTools(std::vector<McpToolDef> &tools)
{
	tools.push_back({"list_refit_options", "Refits for a cargo",
			"List the refits of a model or of an existing vehicle for one cargo. Some models have several for the same cargo, such as trams with 4, 9 or 15 wagons, with other capacities, lengths and running costs. 'default' is what a refit does without a choice: the first one for new vehicles, for existing ones the one which fits best to the present one. Choose with 'refit_capacity' or 'refit_subtype' in buy_vehicles and refit_vehicles. Length and running costs are only known for models.",
			{
				{"engine_id", McpParamType::Integer, "Id of a model which can be bought, from list_engines", false, {}, 0, UINT16_MAX},
				{"vehicle_id", McpParamType::Integer, "Instead of engine_id: id of an existing vehicle"},
				McpCargoParam("The cargo, by default that of the model or of the vehicle"),
				McpCoordinateParam("depot_x", "For engine_id: tile of the depot or hangar in which it would be bought, any of the company by default", false),
				McpCoordinateParam("depot_y", "See depot_x", false),
			}, ListRefitOptions});
}
