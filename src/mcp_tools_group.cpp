/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_group.cpp Tools of the MCP server about groups of vehicles and the rules for replacing them. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "autoreplace_base.h"
#include "company_base.h"
#include "company_func.h"
#include "engine_base.h"
#include "group.h"
#include "strings_func.h"
#include "tbtr_template_vehicle.h"
#include "tbtr_template_vehicle_func.h"

#include "table/strings.h"

#include "safeguards.h"

static std::string GroupName(const Group *g)
{
	return McpCleanText(GetString(STR_GROUP_NAME, g->index));
}

/** Describe the autoreplace rules which a company set for a group itself. */
McpJson McpReplaceRules(const Company *c, GroupID group)
{
	McpJson list = McpJson::array();
	for (const EngineRenew *er = c->engine_renew_list; er != nullptr; er = er->next) {
		if (er->group_id != group || !Engine::IsValidID(er->from) || !Engine::IsValidID(er->to)) continue;
		list.push_back({
			{"type", McpVehicleTypeName(Engine::Get(er->from)->type)},
			{"from", {{"engine_id", er->from.base()}, {"model", McpEngineName(er->from)}}},
			{"to", {{"engine_id", er->to.base()}, {"model", McpEngineName(er->to)}}},
			{"only_when_old", er->replace_when_old},
		});
	}
	return list;
}

/** Describe a train template. */
McpJson McpTrainTemplate(const TemplateVehicle *tv)
{
	McpJson units = McpJson::array();
	for (const TemplateVehicle *u = tv; u != nullptr; u = u->Next()) {
		if (u->IsArticulatedPart()) continue;
		McpJson unit = {{"engine_id", u->engine_type.base()}, {"model", McpEngineName(u->engine_type)}};
		if (u->IsRearDualheaded()) unit["rear_part_of_engine"] = true;
		if (u->cargo_cap != 0) {
			unit["cargo"] = McpCargoName(u->cargo_type);
			unit["capacity"] = u->cargo_cap;
		}
		units.push_back(std::move(unit));
	}
	return {
		{"template_id", tv->index.base()}, {"name", McpCleanText(tv->name)}, {"units", std::move(units)}, {"length_tiles", static_cast<double>(tv->GetRealLength()) / TILE_SIZE},
		{"max_speed", McpSpeed(tv->max_speed, VehicleType::Train)}, {"power_hp", tv->power},
		{"reuse_vehicles_in_depot", tv->IsSetReuseDepotVehicles()}, {"keep_remaining_vehicles", tv->IsSetKeepRemainingVehicles()}, {"refit_as_template", tv->IsSetRefitAsTemplate()}, {"only_when_old", tv->IsReplaceOldOnly()},
	};
}

McpJson McpGroup(const Group *g)
{
	const Company *c = Company::GetIfValid(g->owner);
	McpJson json = {{"id", g->index.base()}, {"name", GroupName(g)}, {"company", McpOwner(g->owner)}, {"type", McpVehicleTypeName(g->vehicle_type)}};
	if (const Group *parent = Group::GetIfValid(g->parent); parent != nullptr) json["parent"] = {{"id", parent->index.base()}, {"name", GroupName(parent)}};
	json["vehicles_with_subgroups"] = GetGroupNumVehicle(g->owner, g->index, g->vehicle_type);
	json["vehicles_without_subgroups"] = g->statistics.num_vehicle;

	McpJson engines = McpJson::object();
	for (const auto &[engine, count] : g->statistics.num_engines) {
		if (count != 0 && Engine::IsValidID(engine)) engines[McpEngineName(engine)] = count;
	}
	json["models_without_subgroups"] = std::move(engines);
	json["profit_last_year"] = {
		{"vehicles_older_than_two_years", GetGroupNumVehicleMinAge(g->owner, g->index, g->vehicle_type)},
		{"their_profit", McpMoney(GetGroupProfitLastYearMinAge(g->owner, g->index, g->vehicle_type))},
	};
	if (c != nullptr) {
		json["ignores_rules_for_all_vehicles"] = g->flags.Test(GroupFlag::ReplaceProtection);
		if (g->vehicle_type == VehicleType::Train) json["removes_wagons_to_keep_length"] = g->flags.Test(GroupFlag::ReplaceWagonRemoval);
		if (McpJson rules = McpReplaceRules(c, g->index); !rules.empty()) json["autoreplace_rules"] = std::move(rules);
	}
	if (g->vehicle_type == VehicleType::Train) {
		if (const TemplateVehicle *tv = GetTemplateVehicleByGroupIDRecursive(g->index); tv != nullptr) {
			json["replaced_by_template"] = McpTrainTemplate(tv);
			json["replaced_by_template"]["set_for_a_parent_group"] = GetTemplateIDByGroupID(g->index) != tv->index;
		}
	}
	return json;
}

static McpToolResult ListGroups(const McpArgs &args)
{
	std::optional<CompanyID> company = McpCompanyArg(args);
	const std::optional<VehicleType> type = McpVehicleTypeArg(args);
	if (!company.has_value()) {
		if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company, give the argument 'company'"};
		company = _local_company;
	}

	std::vector<const Group *> groups;
	for (const Group *g : Group::Iterate()) {
		if (g->owner != *company) continue;
		if (type.has_value() && g->vehicle_type != *type) continue;
		if (!McpNameMatches(args, GroupName(g))) continue;
		groups.push_back(g);
	}
	McpJson json = McpPage(args, "groups", groups, 50, McpGroup);

	const Company *c = Company::Get(*company);
	json["autorenew"] = {
		{"on", c->settings.engine_renew},
		{"months_after_maximum_age", c->settings.engine_renew_months},
		{"needed_money", McpMoney(c->settings.engine_renew_money)},
	};
	json["autoreplace_rules_for_all_vehicles"] = McpReplaceRules(c, ALL_GROUP);
	json["autoreplace_rules_for_vehicles_without_group"] = McpReplaceRules(c, DEFAULT_GROUP);
	return json;
}

static McpToolResult ListTrainTemplates(const McpArgs &args)
{
	std::optional<CompanyID> company = McpCompanyArg(args);
	if (!company.has_value()) {
		if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company, give the argument 'company'"};
		company = _local_company;
	}

	std::vector<const TemplateVehicle *> templates;
	for (const TemplateVehicle *tv : TemplateVehicle::Iterate()) {
		if (tv->Prev() == nullptr && tv->owner == *company) templates.push_back(tv);
	}
	return McpPage(args, "train_templates", templates, 50, [](const TemplateVehicle *tv) {
		McpJson json = McpTrainTemplate(tv);
		McpJson groups = McpJson::array();
		for (const Group *g : Group::Iterate()) {
			if (GetTemplateIDByGroupID(g->index) == tv->index) groups.push_back({{"id", g->index.base()}, {"name", GroupName(g)}});
		}
		json["used_by_groups"] = std::move(groups);
		return json;
	});
}

void McpAddGroupTools(std::vector<McpToolDef> &tools)
{
	std::vector<McpParam> params{
		McpCompanyParam("Groups of this company, the company of the player by default"),
		{"type", McpParamType::String, "Only groups of this type of vehicle", false, MCP_VEHICLE_TYPES},
		McpNameParam(),
	};
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_groups", "Vehicle groups",
			"List the vehicle groups of a company with their vehicles, models and profits, and the rules for replacing vehicles: autoreplace, train templates and autorenew. A rule of a group also holds for its subgroups.",
			std::move(params), ListGroups});

	std::vector<McpParam> template_params{McpCompanyParam("Templates of this company, the company of the player by default")};
	McpAddPageParams(template_params, 50, 200);
	tools.push_back({"list_train_templates", "Train templates",
			"List the train templates of a company: their engines and wagons, how trains are replaced with them, and the groups which use them. Templates which no group uses are only listed here.",
			std::move(template_params), ListTrainTemplates});
}
