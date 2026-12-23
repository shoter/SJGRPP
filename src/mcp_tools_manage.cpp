/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_manage.cpp Tools of the MCP server which manage many vehicles: groups, autoreplace rules and train templates. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "autoreplace_base.h"
#include "autoreplace_cmd.h"
#include "autoreplace_func.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "group.h"
#include "group_cmd.h"
#include "tbtr_template_vehicle.h"
#include "tbtr_template_vehicle_cmd.h"
#include "tbtr_template_vehicle_func.h"
#include "train.h"
#include "vehicle_base.h"
#include "vehicle_cmd.h"

#include "safeguards.h"

static constexpr int64_t MAX_TEMPLATE_UNITS = 100; ///< Largest number of engines and wagons in a new template.

/** Get the last result of a certain type. */
template <typename T>
static std::optional<T> FindResult(const std::vector<CommandCost> &results)
{
	for (auto it = results.rbegin(); it != results.rend(); ++it) {
		if (const auto id = it->GetResultData<T>(); id.has_value()) return id;
	}
	return std::nullopt;
}

/* ---- Groups ---- */

/** Get a group of the company. */
static const Group *GroupArg(const McpArgs &args, const char *name = "group_id")
{
	const int64_t id = args.Int(name, 0);
	const Group *g = Group::GetIfValid(GroupID(static_cast<uint16_t>(id)));
	if (g == nullptr || g->owner != _local_company) throw McpToolError{fmt::format("The company has no group with id {}, use list_groups", id)};
	return g;
}

/** Check that vehicles can be in a group for a type of vehicle. */
static void CheckGroupType(const std::vector<VehicleID> &ids, VehicleType type)
{
	for (VehicleID id : ids) {
		if (const VehicleType own = Vehicle::Get(id)->type; own != type) throw McpToolError{fmt::format("Vehicle {} is of the type '{}', but the group is for the type '{}'", id.base(), McpVehicleTypeName(own), McpVehicleTypeName(type))};
	}
}

/** Add the commands which put vehicles into a group. */
static void AddMoves(McpGameAction &action, const std::vector<VehicleID> &ids, GroupID group, bool shared)
{
	for (VehicleID id : ids) {
		action.Add<Commands::AddVehicleToGroup>(TileIndex{0}, false, group, id, shared);
		action.steps.back().what = McpWhatVehicle(id);
	}
}

static void DescribeGroup(McpJson &json, GroupID group)
{
	if (const Group *g = Group::GetIfValid(group); g != nullptr) json["group"] = McpGroup(g);
}

static McpGameAction CreateGroup(const McpArgs &args)
{
	const std::string name = McpNewNameArg(args, MAX_LENGTH_GROUP_NAME_CHARS);
	const std::vector<VehicleID> ids = args.Has("vehicle_ids") ? McpVehiclesArg(args) : std::vector<VehicleID>{};
	const Group *parent = args.Has("parent_group_id") ? GroupArg(args, "parent_group_id") : nullptr;
	const bool shared = args.Bool("with_shared_orders", false);

	std::optional<VehicleType> type = McpVehicleTypeArg(args);
	if (!type.has_value() && parent != nullptr) type = parent->vehicle_type;
	if (!type.has_value() && !ids.empty()) type = Vehicle::Get(ids.front())->type;
	if (!type.has_value()) throw McpToolError{"Give the 'type' of the vehicles, a 'parent_group_id' or 'vehicle_ids'"};
	if (parent != nullptr && parent->vehicle_type != *type) throw McpToolError{fmt::format("The parent group is for the type '{}'", McpVehicleTypeName(parent->vehicle_type))};
	CheckGroupType(ids, *type);

	McpGameAction action;
	action.Add<Commands::CreateGroup>(TileIndex{0}, false, *type, parent == nullptr ? GroupID::Invalid() : parent->index);
	action.then = [name, ids, shared](McpGameAction &a, const std::vector<CommandCost> &results) {
		const auto group = FindResult<GroupID>(results);
		if (!group.has_value()) return;
		if (!name.empty()) a.Add<Commands::AlterGroup>(TileIndex{0}, false, AlterGroupMode::Rename, *group, GroupID::Invalid(), name);
		AddMoves(a, ids, *group, shared);
	};
	action.describe = [](McpJson &json, const std::vector<CommandCost> &results) {
		if (const auto group = FindResult<GroupID>(results); group.has_value()) DescribeGroup(json, *group);
	};
	return action;
}

static McpGameAction EditGroup(const McpArgs &args)
{
	const Group *g = GroupArg(args);
	const bool top = args.Bool("top_level", false);
	if (top && args.Has("parent_group_id")) throw McpToolError{"Give either 'parent_group_id' or 'top_level'"};
	const bool recursive = args.Bool("also_subgroups", false);

	McpGameAction action;
	if (top || args.Has("parent_group_id")) {
		const Group *parent = top ? nullptr : GroupArg(args, "parent_group_id");
		if (parent != nullptr && parent->vehicle_type != g->vehicle_type) throw McpToolError{fmt::format("The parent group is for the type '{}'", McpVehicleTypeName(parent->vehicle_type))};
		action.Add<Commands::AlterGroup>(TileIndex{0}, false, AlterGroupMode::SetParent, g->index, parent == nullptr ? GroupID::Invalid() : parent->index, std::string{});
		action.steps.back().what = "parent_group_id";
	}
	if (args.Has("ignore_rules_for_all_vehicles")) {
		action.Add<Commands::SetGroupFlag>(TileIndex{0}, false, g->index, GroupFlag::ReplaceProtection, args.Bool("ignore_rules_for_all_vehicles", false), recursive);
	}
	if (args.Has("remove_wagons_to_keep_length")) {
		if (g->vehicle_type != VehicleType::Train) throw McpToolError{"Only groups of trains have 'remove_wagons_to_keep_length'"};
		action.Add<Commands::SetGroupFlag>(TileIndex{0}, false, g->index, GroupFlag::ReplaceWagonRemoval, args.Bool("remove_wagons_to_keep_length", false), recursive);
	}
	if (action.steps.empty()) throw McpToolError{"Give at least one thing to change; use rename for the name"};
	action.describe = [id = g->index](McpJson &json, const std::vector<CommandCost> &) { DescribeGroup(json, id); };
	return action;
}

static McpGameAction MoveToGroup(const McpArgs &args)
{
	const bool none = args.Bool("no_group", false);
	if (none == args.Has("group_id")) throw McpToolError{"Give either 'group_id' or 'no_group'"};
	const std::vector<VehicleID> ids = McpVehiclesArg(args);
	GroupID group = DEFAULT_GROUP;
	if (!none) {
		const Group *g = GroupArg(args);
		CheckGroupType(ids, g->vehicle_type);
		group = g->index;
	}

	McpGameAction action;
	AddMoves(action, ids, group, args.Bool("with_shared_orders", false));
	action.describe = [group](McpJson &json, const std::vector<CommandCost> &) { DescribeGroup(json, group); };
	return action;
}

static McpGameAction DeleteGroup(const McpArgs &args)
{
	McpGameAction action;
	action.Add<Commands::DeleteGroup>(TileIndex{0}, false, GroupArg(args)->index);
	return action;
}

/* ---- Autoreplace ---- */

static McpGameAction SetAutoreplace(const McpArgs &args)
{
	const Company *c = Company::Get(_local_company);
	const bool ungrouped = args.Bool("vehicles_without_group", false);
	if (ungrouped && args.Has("group_id")) throw McpToolError{"Give either 'group_id' or 'vehicles_without_group', or none of them for all vehicles"};
	const Group *g = args.Has("group_id") ? GroupArg(args) : nullptr;
	const GroupID group = g != nullptr ? g->index : (ungrouped ? DEFAULT_GROUP : ALL_GROUP);

	auto engine_arg = [&args](const char *name) {
		const EngineID id(static_cast<uint16_t>(args.Int(name, 0)));
		const Engine *e = Engine::GetIfValid(id);
		if (e == nullptr || e->type >= VehicleType::CompanyEnd) throw McpToolError{fmt::format("There is no model with id {}, use list_engines", id.base())};
		return e;
	};
	const Engine *from = engine_arg("from_engine_id");
	if (g != nullptr && g->vehicle_type != from->type) throw McpToolError{fmt::format("The group is for the type '{}', but '{}' is of the type '{}'", McpVehicleTypeName(g->vehicle_type), McpEngineName(from->index), McpVehicleTypeName(from->type))};

	const bool remove = args.Bool("remove", false);
	if (remove == args.Has("to_engine_id")) throw McpToolError{"Give either 'to_engine_id' or 'remove'"};
	EngineID to = EngineID::Invalid();
	if (remove) {
		const EngineRenew *er = c->engine_renew_list;
		while (er != nullptr && (er->from != from->index || er->group_id != group)) er = er->next;
		if (er == nullptr) throw McpToolError{fmt::format("There is no rule for '{}' here; list_groups lists the rules", McpEngineName(from->index))};
	} else {
		to = engine_arg("to_engine_id")->index;
		if (!IsEngineBuildable(to, from->type, _local_company)) throw McpToolError{fmt::format("'{}' cannot be bought by the company, or is of another type of vehicle than '{}'", McpEngineName(to), McpEngineName(from->index))};
		if (!CheckAutoreplaceValidity(from->index, to, _local_company)) {
			throw McpToolError{fmt::format("'{}' cannot replace '{}': both have to run on the same tracks or roads, carry a common cargo, and be of the same kind (engine or wagon, bus or tram, aeroplane or helicopter)", McpEngineName(to), McpEngineName(from->index))};
		}
	}

	McpGameAction action;
	action.Add<Commands::SetAutoreplace>(TileIndex{0}, false, group, from->index, to, args.Bool("only_when_old", false));
	action.describe = [group, from = from->index](McpJson &json, const std::vector<CommandCost> &) {
		const Company *c = Company::GetIfValid(_local_company);
		if (c == nullptr) return;
		json["autoreplace_rules_here"] = McpReplaceRules(c, group);
		json["vehicles_of_the_old_model_here"] = GetGroupNumEngines(_local_company, group, from);
		json["money_which_is_kept"] = McpMoney(c->settings.engine_renew_money);
		json["note"] = "Vehicles are replaced when they visit a depot, as long as the company has the price and the money which is kept";
	};
	return action;
}

/* ---- Train templates ---- */

/** Get a train template of the company. */
static const TemplateVehicle *TemplateArg(const McpArgs &args)
{
	const int64_t id = args.Int("template_id", 0);
	const TemplateVehicle *tv = TemplateVehicle::GetIfValid(TemplateID(static_cast<uint16_t>(id)));
	if (tv == nullptr || tv->owner != _local_company || tv->Prev() != nullptr) throw McpToolError{fmt::format("The company has no train template with id {}, use list_train_templates", id)};
	return tv;
}

static void DescribeTemplate(McpJson &json, TemplateID id)
{
	if (const TemplateVehicle *tv = TemplateVehicle::GetIfValid(id); tv != nullptr) json["train_template"] = McpTrainTemplate(tv);
}

/** The flags of a template which are in the arguments. */
static std::vector<std::pair<TemplateReplacementFlag, bool>> TemplateFlagsArg(const McpArgs &args)
{
	static constexpr std::pair<const char *, TemplateReplacementFlag> FLAGS[] = {
		{"reuse_vehicles_in_depot", TemplateReplacementFlag::ReuseDepotVehicles},
		{"keep_remaining_vehicles", TemplateReplacementFlag::KeepRemaining},
		{"refit_as_template", TemplateReplacementFlag::RefitAsTemplate},
		{"only_when_old", TemplateReplacementFlag::ReplaceOldOnly},
	};
	std::vector<std::pair<TemplateReplacementFlag, bool>> flags;
	for (const auto &[name, flag] : FLAGS) {
		if (args.Has(name)) flags.emplace_back(flag, args.Bool(name, false));
	}
	return flags;
}

static void AddTemplateFlags(McpGameAction &action, TemplateID id, const std::vector<std::pair<TemplateReplacementFlag, bool>> &flags)
{
	for (const auto &[flag, value] : flags) action.Add<Commands::ChangeTemplateFlag>(TileIndex{0}, false, id, flag, value);
}

/** An engine or a wagon of a new template. */
struct TemplateUnit {
	EngineID engine;
	CargoType cargo; ///< Cargo to refit to, or INVALID_CARGO.
};

static std::vector<TemplateUnit> TemplateUnitsArg(const McpArgs &args)
{
	std::vector<TemplateUnit> units;
	for (const auto &item : args.List("units")) {
		const McpArgs unit{item};
		const EngineID engine(static_cast<uint16_t>(unit.Int("engine_id", 0)));
		if (!Engine::IsValidID(engine) || !IsEngineBuildable(engine, VehicleType::Train, _local_company)) throw McpToolError{fmt::format("The company cannot buy an engine or wagon with id {}, use list_engines", engine.base())};
		const Engine *e = Engine::Get(engine);
		if (units.empty() && e->VehInfo<RailVehicleInfo>().railveh_type == RailVehicleType::Wagon) throw McpToolError{"The first unit has to be an engine"};
		const std::optional<CargoType> cargo = McpCargoArg(unit);
		if (cargo.has_value() && McpEngineCapacity(e, *cargo) == 0) throw McpToolError{fmt::format("'{}' cannot carry {}", McpEngineName(engine), McpCargoName(*cargo))};
		units.insert(units.end(), unit.Int("count", 1), {engine, cargo.value_or(INVALID_CARGO)});
		if (units.size() > MAX_TEMPLATE_UNITS) throw McpToolError{fmt::format("A template can have at most {} engines and wagons", MAX_TEMPLATE_UNITS)};
	}
	return units;
}

static McpGameAction CreateTrainTemplate(const McpArgs &args)
{
	if (args.Has("units") == args.Has("from_vehicle_id")) throw McpToolError{"Give either 'units' or 'from_vehicle_id'"};
	const std::string name = McpNewNameArg(args, MAX_LENGTH_GROUP_NAME_CHARS);

	auto configure = [name, flags = TemplateFlagsArg(args)](McpGameAction &a, const std::vector<CommandCost> &results) {
		const auto id = FindResult<TemplateID>(results);
		if (!id.has_value()) return;
		if (!name.empty()) a.Add<Commands::RenameTemplate>(TileIndex{0}, false, *id, name);
		AddTemplateFlags(a, *id, flags);
	};

	McpGameAction action;
	action.describe = [](McpJson &json, const std::vector<CommandCost> &results) {
		if (const auto id = FindResult<TemplateID>(results); id.has_value()) DescribeTemplate(json, *id);
	};
	if (args.Has("from_vehicle_id")) {
		const Vehicle *v = McpVehicleArg(args, "from_vehicle_id");
		if (v->type != VehicleType::Train) throw McpToolError{fmt::format("Vehicle {} is not a train", v->index.base())};
		action.Add<Commands::CloneTemplateFromTrain>(TileIndex{0}, false, v->index);
		action.then = configure;
		return action;
	}

	/* Like in the window for templates: put together a virtual train, make a template of it, and remove it again. */
	const std::vector<TemplateUnit> units = TemplateUnitsArg(args);
	action.Add<Commands::BuildVirtualRailVehicle>(TileIndex{0}, false, units.front().engine, units.front().cargo, ClientID::Invalid, VehicleID::Invalid());
	action.steps.back().what = McpEngineName(units.front().engine);
	action.then = [units, configure](McpGameAction &a, const std::vector<CommandCost> &results) {
		const auto train = results.empty() ? std::nullopt : results.front().GetResultData<VehicleID>();
		if (!train.has_value()) return;
		for (size_t i = 1; i < units.size(); i++) {
			a.Add<Commands::BuildVirtualRailVehicle>(TileIndex{0}, false, units[i].engine, units[i].cargo, ClientID::Invalid, *train);
			a.steps.back().what = McpEngineName(units[i].engine);
		}
		a.Add<Commands::ReplaceTemplate>(TileIndex{0}, false, INVALID_TEMPLATE, *train);
		a.Add<Commands::DeleteVirtualTrain>(TileIndex{0}, true, *train);
		a.then = configure;
	};
	action.clean_up = [](const std::vector<CommandCost> &results) {
		const auto id = results.empty() ? std::nullopt : results.front().GetResultData<VehicleID>();
		if (!id.has_value()) return;
		if (const Train *t = Train::GetIfValid(*id); t != nullptr && t->IsVirtual() && t->owner == _local_company) Command<Commands::DeleteVirtualTrain>::Post(*id);
	};
	return action;
}

static McpGameAction EditTrainTemplate(const McpArgs &args)
{
	const TemplateID id = TemplateArg(args)->index;
	McpGameAction action;
	AddTemplateFlags(action, id, TemplateFlagsArg(args));
	if (action.steps.empty()) throw McpToolError{"Give at least one thing to change; use rename for the name"};
	action.describe = [id](McpJson &json, const std::vector<CommandCost> &) { DescribeTemplate(json, id); };
	return action;
}

static McpGameAction DeleteTrainTemplate(const McpArgs &args)
{
	McpGameAction action;
	action.Add<Commands::DeleteTemplateVehicle>(TileIndex{0}, false, TemplateArg(args)->index);
	return action;
}

static McpGameAction UseTrainTemplate(const McpArgs &args)
{
	const Group *g = GroupArg(args);
	if (g->vehicle_type != VehicleType::Train) throw McpToolError{"Only groups of trains can use a train template"};
	const bool stop = args.Bool("stop", false);
	if (stop == args.Has("template_id")) throw McpToolError{"Give either 'template_id' or 'stop'"};

	McpGameAction action;
	if (stop) {
		if (GetTemplateIDByGroupID(g->index) == INVALID_TEMPLATE) throw McpToolError{"No template is set for this group itself; a parent group can have one, see list_groups"};
		action.Add<Commands::DeleteTemplateReplacement>(TileIndex{0}, false, g->index);
	} else {
		action.Add<Commands::IssueTemplateReplacement>(TileIndex{0}, false, g->index, TemplateArg(args)->index);
	}
	action.describe = [id = g->index](McpJson &json, const std::vector<CommandCost> &) { DescribeGroup(json, id); };
	return action;
}

static McpGameAction BuyTrainsFromTemplate(const McpArgs &args)
{
	const TemplateVehicle *tv = TemplateArg(args);
	const TileIndex depot = McpDepotArg(args, VehicleType::Train, "a train template");

	McpGameAction action;
	action.Add<Commands::CloneVehicleFromTemplate>(depot, false, tv->index);
	action.repeat = static_cast<uint>(args.Int("count", 1));
	action.describe = McpDescribeNewVehicles;
	return action;
}

/* ---- List of tools ---- */

void McpAddManageTools(std::vector<McpToolDef> &tools)
{
	auto id_param = [](std::string_view name, std::string description, bool required) {
		return McpParam{name, McpParamType::Integer, std::move(description), required, {}, 0, UINT16_MAX};
	};
	const McpParam group_id = id_param("group_id", "Id of a group of the company, from list_groups", true);
	const McpParam template_id = id_param("template_id", "Id of a train template of the company, from list_train_templates", true);
	const McpParam shared{"with_shared_orders", McpParamType::Boolean, "Also all vehicles which share orders with these"};
	auto with_flags = [](std::vector<McpParam> params) {
		params.push_back({"reuse_vehicles_in_depot", McpParamType::Boolean, "Use engines and wagons which stand in the depot before new ones are bought, false by default"});
		params.push_back({"keep_remaining_vehicles", McpParamType::Boolean, "Leave engines and wagons which are not needed any more in the depot instead of selling them, false by default"});
		params.push_back({"refit_as_template", McpParamType::Boolean, "Refit to the cargo of the template, true by default; otherwise the trains keep their cargo"});
		params.push_back({"only_when_old", McpParamType::Boolean, "Only replace trains which are old, false by default"});
		return params;
	};

	McpAddActTool(tools, "create_group", "Create a vehicle group",
			"Create a group of vehicles, optionally inside another group and with vehicles in it. Groups can have their own autoreplace rules and train templates. A vehicle is in at most one group.",
			{
				{"name", McpParamType::String, "Name of the group"},
				{"type", McpParamType::String, "Type of the vehicles, not needed with parent_group_id or vehicle_ids", false, MCP_VEHICLE_TYPES},
				id_param("parent_group_id", "Make it a part of this group", false),
				McpVehicleIdsParam("Ids of vehicles to put into it", false),
				shared,
			}, CreateGroup);

	McpAddActTool(tools, "edit_group", "Change a vehicle group",
			"Move a group into another group, or change how autoreplace treats it. Use rename for its name, set_autoreplace for its rules and use_train_template for its template.",
			{
				group_id,
				id_param("parent_group_id", "Make it a part of this group", false),
				{"top_level", McpParamType::Boolean, "Take it out of its parent group"},
				{"ignore_rules_for_all_vehicles", McpParamType::Boolean, "Whether the autoreplace rules for all vehicles of the company do not hold for this group"},
				{"remove_wagons_to_keep_length", McpParamType::Boolean, "Whether autoreplace removes wagons when a train would become longer"},
				{"also_subgroups", McpParamType::Boolean, "Set the two rules above also for all groups inside this one"},
			}, EditGroup);

	McpAddActTool(tools, "move_to_group", "Put vehicles into a group",
			"Put vehicles into a group, or take them out of their group. They leave the group in which they are.",
			{
				McpVehicleIdsParam("Ids of the vehicles"),
				id_param("group_id", "Id of the group, from list_groups", false),
				{"no_group", McpParamType::Boolean, "Take the vehicles out of their groups"},
				shared,
			}, MoveToGroup);

	McpAddActTool(tools, "delete_group", "Delete a vehicle group",
			"Delete a group, all groups inside it, and their autoreplace rules. The vehicles stay and are then in no group.",
			{group_id}, DeleteGroup, true);

	McpAddActTool(tools, "set_autoreplace", "Set an autoreplace rule",
			"Let vehicles of one model be replaced by another model when they visit a depot, or remove such a rule. This costs money later: each replacement is paid when it happens. A rule for a group goes before the one for all vehicles. For whole trains, use_train_template is often better.",
			{
				id_param("from_engine_id", "Id of the model to replace, from list_engines or get_vehicle", true),
				id_param("to_engine_id", "Id of the new model, from list_engines. The same model renews old vehicles", false),
				{"remove", McpParamType::Boolean, "Remove the rule for from_engine_id instead"},
				id_param("group_id", "Only for this group and those inside it, by default for all vehicles of the company", false),
				{"vehicles_without_group", McpParamType::Boolean, "Only for vehicles which are in no group"},
				{"only_when_old", McpParamType::Boolean, "Only replace vehicles which are old, false by default"},
			}, SetAutoreplace, true);

	McpParam unit_count{"count", McpParamType::Integer, "Number of these behind each other, 1 by default", false, {}, 1, MAX_TEMPLATE_UNITS};
	McpAddActTool(tools, "create_train_template", "Create a train template",
			"Describe a train, which can then be bought with buy_trains_from_template or with which the trains of a group are replaced by use_train_template. Costs nothing.",
			with_flags({
				{"name", McpParamType::String, "Name of the template"},
				{"from_vehicle_id", McpParamType::Integer, "Copy this train of the company"},
				{"units", McpParamType::List, "Instead of that: the engines and wagons, from the front to the end", false, {}, 1, MAX_TEMPLATE_UNITS, {
					id_param("engine_id", "Id of the engine or wagon, from list_engines", true), std::move(unit_count), McpCargoParam("Refit to this cargo"),
				}},
			}), CreateTrainTemplate);

	McpAddActTool(tools, "edit_train_template", "Change a train template",
			"Change how trains are replaced with a template. For other engines or wagons, make a new template. Use rename for its name.",
			with_flags({template_id}), EditTrainTemplate, true);

	McpAddActTool(tools, "delete_train_template", "Delete a train template",
			"Delete a train template. Groups which use it do not replace their trains any more; the trains stay.",
			{template_id}, DeleteTrainTemplate, true);

	McpAddActTool(tools, "use_train_template", "Use a train template for a group",
			"Let all trains of a group, and of the groups inside it, be rebuilt like a template when they visit a depot, or stop that. This costs money later: each train is paid when it is replaced.",
			{
				group_id,
				id_param("template_id", "Id of the template, from list_train_templates", false),
				{"stop", McpParamType::Boolean, "Do not replace the trains of this group with a template any more"},
			}, UseTrainTemplate, true);

	McpAddActTool(tools, "buy_trains_from_template", "Buy trains from a template",
			"Buy one or more trains as a template describes them. They stay in the depot, stopped and without orders.",
			{
				template_id, McpCoordinateParam("depot_x", "Tile of the depot", true), McpCoordinateParam("depot_y", "See depot_x", true),
				{"count", McpParamType::Integer, "Number of trains, 1 by default", false, {}, 1, MCP_MAX_VEHICLES},
			}, BuyTrainsFromTemplate);
}
