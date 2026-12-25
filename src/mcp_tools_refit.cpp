/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_refit.cpp The tool of the MCP server which lists the refits of a vehicle, and choosing one of them for the tools which refit. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "cargotype.h"
#include "command_func.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "economy_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "ground_vehicle.hpp"
#include "map_func.h"
#include "ship.h"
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

/** Get the first part of a vehicle which is refitted to a cargo, nullptr if there is none. The mail which an aircraft carries next to its cargo is none. */
static const Vehicle *PartFor(const Vehicle *v, CargoType cargo)
{
	if (v->type == VehicleType::Aircraft) return v->cargo_type == cargo ? v : nullptr;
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

/** Fill in what a vehicle can do as it is now. */
static void Measure(McpRefitVariant &variant, Vehicle *v, CargoType cargo)
{
	variant.capacity = CapacityOf(v, cargo);
	variant.running_cost = McpRunningCostMoving(v);
	for (Vehicle *u = v; u != nullptr; u = u->Next()) {
		if (u->cargo_cap != 0 && u->cargo_type == cargo) {
			variant.loading_speed += GetLoadAmount(u);
			if (!variant.cargo_age_period.has_value()) variant.cargo_age_period = u->vcache.cached_cargo_age_period;
		}
		if (u->type == VehicleType::Train) {
			variant.weight += Train::From(u)->GetWeightWithoutCargo();
			if (u->cargo_cap != 0) variant.cargo_weight += CargoSpec::Get(u->cargo_type)->WeightOfNUnitsInTrain(u->cargo_cap);
		} else if (u->type == VehicleType::Road) {
			if (u->cargo_cap != 0) variant.cargo_weight += CargoSpec::Get(u->cargo_type)->WeightOfNUnits(u->cargo_cap);
		}
	}
	if (v->IsGroundVehicle()) {
		const GroundVehicleCache &cache = *v->GetGroundVehicleCache();
		if (v->type == VehicleType::Road) variant.weight = cache.cached_weight; // It is empty.
		variant.length = cache.cached_total_length;
		variant.power = cache.cached_power;
		variant.tractive_effort = cache.cached_max_te;
	}
}

/**
 * Get the variants in which a new vehicle can carry cargoes, by looking at one which is only built for a moment. It does not have to be on sale.
 * @param cargoes The cargoes, which it must be able to carry. #INVALID_CARGO stands for the vehicle as it is built.
 * @param depot Where it would be bought.
 * @param[out] variants The variants for each of the cargoes.
 * @return Price of the vehicle without a refit, or why it cannot be built there.
 */
CommandCost McpTestEngine(const Engine *e, const std::vector<CargoType> &cargoes, TileIndex depot, std::vector<std::vector<McpRefitVariant>> &variants)
{
	AutoRestoreBackup cur_company(_current_company, _local_company);
	const auto inspect = [&](Vehicle *v) {
		const uint8_t count = McpUnitsToRefit(e);
		const auto refit = [&](DoCommandFlags flags, CargoType cargo, uint8_t subtype) { return CmdRefitVehicle(flags, v->index, cargo, subtype, false, false, count); };
		/* First all prices, as they depend on what the vehicle carried before. */
		for (CargoType cargo : cargoes) {
			std::vector<McpRefitVariant> &list = variants.emplace_back(cargo == INVALID_CARGO ? std::vector<McpRefitVariant>(1) : ListVariants(v, cargo));
			for (McpRefitVariant &variant : list) {
				variant.is_default = variant.subtype == 0;
				if (cargo == INVALID_CARGO || (variant.subtype == v->cargo_subtype && cargo == e->GetDefaultCargoType())) continue;
				if (const CommandCost cost = refit(DoCommandFlag::QueryCost, cargo, variant.subtype); cost.Succeeded()) variant.cost = cost.GetCost();
			}
		}
		/* Then what it can do as it is bought, as some models carry something else after a refit to the cargo which they had before. */
		const auto is_unchanged = [&, subtype = v->cargo_subtype](CargoType cargo, const McpRefitVariant &variant) {
			return cargo == INVALID_CARGO || (cargo == e->GetDefaultCargoType() && variant.subtype == 0 && subtype == 0);
		};
		for (size_t i = 0; i < cargoes.size(); i++) {
			for (McpRefitVariant &variant : variants[i]) {
				if (is_unchanged(cargoes[i], variant)) Measure(variant, v, cargoes[i]);
			}
		}
		for (size_t i = 0; i < cargoes.size(); i++) {
			for (McpRefitVariant &variant : variants[i]) {
				if (is_unchanged(cargoes[i], variant)) continue;
				refit({DoCommandFlag::Execute, DoCommandFlag::AutoReplace}, cargoes[i], variant.subtype);
				Measure(variant, v, cargoes[i]);
			}
		}
	};
	variants.clear();
	return InspectNewVehicle(depot, e->index, inspect);
}

/**
 * Get the variants in which a new vehicle can carry a cargo.
 * @param depot Where it would be bought.
 * @param[out] price Price of the vehicle without a refit.
 * @throws McpToolError when it cannot be built there, or cannot carry the cargo.
 */
std::vector<McpRefitVariant> McpEngineRefitVariants(const Engine *e, CargoType cargo, TileIndex depot, Money *price)
{
	if (cargo == INVALID_CARGO || McpEngineCapacity(e, cargo) == 0) throw McpToolError{fmt::format("'{}' cannot carry {}", McpEngineName(e->index), cargo == INVALID_CARGO ? "cargo" : McpCargoName(cargo))};
	std::vector<std::vector<McpRefitVariant>> variants;
	CommandCost cost = McpTestEngine(e, {cargo}, depot, variants);
	if (cost.Failed()) throw McpToolError{fmt::format("'{}' cannot be bought at ({}, {}): {}", McpEngineName(e->index), TileX(depot), TileY(depot), McpFailureText(cost))};
	if (price != nullptr) *price = cost.GetCost();
	return std::move(variants.front());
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
	params.push_back({"refit_capacity", McpParamType::Integer, "For models with several refits for the same cargo, such as trams with more or fewer wagons: take the one with exactly this capacity, see get_engine. " + otherwise, false, {}, 0, INT32_MAX});
	params.push_back({"refit_subtype", McpParamType::Integer, "Instead of refit_capacity: the subtype of the refit, from get_engine or list_refit_options", false, {}, 0, UINT8_MAX});
}

/** Add the variants for a cargo, or for none with #INVALID_CARGO. */
void McpRefitGroups::Add(CargoType cargo, McpJson variants)
{
	auto it = std::ranges::find(this->groups, variants, &std::pair<CargoTypes, McpJson>::second);
	if (it == this->groups.end()) it = this->groups.insert(this->groups.end(), {CargoTypes{}, std::move(variants)});
	if (cargo != INVALID_CARGO) it->first.Set(cargo);
}

/** Get the list for the client, in the order in which the cargoes were added. */
McpJson McpRefitGroups::ToJson() const
{
	McpJson list = McpJson::array();
	for (const auto &[cargoes, variants] : this->groups) list.push_back({{"cargoes", McpCargoNames(cargoes)}, {"variants", variants}});
	return list;
}

/* ---- The tool ---- */

static McpToolResult ListRefitOptions(const McpArgs &args)
{
	const Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("vehicle_id", 0))));
	if (v == nullptr || !IsCompanyBuildableVehicleType(v) || !v->IsPrimaryVehicle()) throw McpToolError{fmt::format("There is no vehicle with id {}, use list_vehicles", args.Int("vehicle_id", 0))};

	/* What it carries now comes first; trains can carry several cargoes. */
	std::vector<CargoType> cargoes;
	McpJson current = McpJson::array();
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
		if (u->cargo_cap == 0 || std::ranges::find(cargoes, u->cargo_type) != cargoes.end()) continue;
		cargoes.push_back(u->cargo_type);
		McpJson item = {{"cargo", McpCargoName(u->cargo_type)}};
		item.update(McpRefitState(v, u->cargo_type));
		current.push_back(std::move(item));
	}

	if (const std::optional<CargoType> asked = McpCargoArg(args); asked.has_value()) {
		cargoes = {*asked};
	} else {
		CargoTypes possible{};
		for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
			for (CargoType cargo : u->GetEngine()->info.refit_mask) {
				if (!possible.Test(cargo) && McpEngineCapacity(u->GetEngine(), cargo) != 0) possible.Set(cargo);
			}
		}
		/* Such as the mail of an aircraft, which it carries next to the cargo of the refit. */
		std::erase_if(cargoes, [&](CargoType cargo) {
			for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
				if (McpEngineCapacity(u->GetEngine(), cargo) != 0) return false;
			}
			return true;
		});
		for (CargoType cargo : possible) {
			if (std::ranges::find(cargoes, cargo) == cargoes.end()) cargoes.push_back(cargo);
		}
		if (cargoes.empty()) throw McpToolError{fmt::format("The vehicle {} cannot carry any cargo", v->index.base())};
	}

	McpRefitGroups groups;
	for (CargoType cargo : cargoes) {
		McpJson variants = McpJson::array();
		for (const McpRefitVariant &variant : McpVehicleRefitVariants(v, cargo)) {
			/* As in get_engine: some trucks have bodies with which they carry nothing of certain cargoes. */
			if (variant.capacity == 0 && !variant.is_default && !variant.is_present) continue;
			McpJson item = {{"subtype", variant.subtype}, {"capacity", variant.capacity}, {"refit_cost", McpMoney(variant.cost)}};
			if (!variant.text.empty()) item["text"] = variant.text;
			if (variant.is_default) item["default"] = true;
			if (variant.is_present) item["present"] = true;
			variants.push_back(std::move(item));
		}
		groups.Add(cargo, std::move(variants));
	}
	return McpJson{{"vehicle_id", v->index.base()}, {"engine_id", v->engine_type.base()}, {"model", McpEngineName(v->engine_type)}, {"current", std::move(current)}, {"refit_options", groups.ToJson()}};
}

void McpAddRefitTools(std::vector<McpToolDef> &tools)
{
	tools.push_back({"list_refit_options", "Refits of a vehicle",
			"List the refits of an existing vehicle, for all cargoes or for one. It can be anywhere; only refit_vehicles needs it stopped in a depot. Some have several for the same cargo, such as trams with 4, 9 or 15 wagons, with other capacities. 'current' is what it carries now. Cargoes with the same refits are one entry. 'present' is the refit it has now, 'default' the one it gets without a choice: that which fits best to the present one. Choose with 'refit_capacity' or 'refit_subtype' in refit_vehicles. Lengths and running costs of the refits, and models without a vehicle, are in get_engine.",
			{
				{"vehicle_id", McpParamType::Integer, "Id of the vehicle, from list_vehicles", true},
				McpCargoParam("Only the refits for this cargo; all cargoes by default"),
			}, ListRefitOptions});
}
