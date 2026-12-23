/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_town.cpp Tools of the MCP server which pay the authorities of towns and rename things. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "company_base.h"
#include "company_cmd.h"
#include "company_func.h"
#include "depot_base.h"
#include "depot_cmd.h"
#include "group.h"
#include "group_cmd.h"
#include "network/network.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_cmd.h"
#include "strings_func.h"
#include "tbtr_template_vehicle.h"
#include "tbtr_template_vehicle_cmd.h"
#include "tile_map.h"
#include "town.h"
#include "town_cmd.h"
#include "vehicle_base.h"
#include "vehicle_cmd.h"
#include "waypoint_base.h"
#include "waypoint_cmd.h"

#include "table/strings.h"

#include "safeguards.h"

/* ---- Authorities ---- */

static McpGameAction PayTown(const McpArgs &args)
{
	const TownID id(static_cast<uint16_t>(args.Int("town_id", 0)));
	const Town *t = Town::GetIfValid(id);
	if (t == nullptr) throw McpToolError{fmt::format("There is no town with id {}, use list_towns", id.base())};

	assert(MCP_TOWN_ACTIONS.size() == to_underlying(TownAction::End));
	const std::string name = args.Str("action");
	const TownAction town_action = static_cast<TownAction>(McpIndexOf(MCP_TOWN_ACTIONS, name));
	if (const TownActions available = GetMaskOfTownActions(_local_company, t); !available.Test(town_action)) {
		std::string names;
		for (size_t i = 0; i < MCP_TOWN_ACTIONS.size(); i++) {
			if (available.Test(static_cast<TownAction>(i))) names += fmt::format("{}{}", names.empty() ? "" : ", ", MCP_TOWN_ACTIONS[i]);
		}
		std::string_view reason = "it is turned off in this game, already done, not needed, or much too expensive for the company";
		if (_settings_game.economy.bribe && t->unwanted[_local_company] != 0) reason = "a bribe was discovered, and the authority does not talk to the company for some months";
		throw McpToolError{fmt::format("'{}' is not possible now: {}. Possible: {}", name, reason, names.empty() ? "nothing" : names)};
	}

	McpGameAction action;
	action.Add<Commands::TownAction>(t->xy, false, id, town_action);
	action.describe = [id, town_action, before = t->ratings[_local_company], unwanted = t->unwanted[_local_company]](McpJson &json, const std::vector<CommandCost> &) {
		const Town *t = Town::GetIfValid(id);
		if (t == nullptr) return;
		json["town"] = McpCleanText(GetString(STR_TOWN_NAME, id));
		json["rating"] = {{"before", before}, {"now", t->ratings[_local_company]}, {"meaning", McpTownRating(t, _local_company)}};
		if (town_action == TownAction::Bribe) json["bribe_discovered"] = t->unwanted[_local_company] > unwanted;
	};
	return action;
}

/* ---- Names ---- */

/** What can be renamed. */
enum class RenameKind : uint8_t {
	Vehicle,
	Group,
	TrainTemplate,
	Station,
	Waypoint,
	Depot,
	Town,
	Company,
	President,
};

static constexpr McpChoice<RenameKind> RENAME_CHOICES[] = {
	{"vehicle", RenameKind::Vehicle}, {"group", RenameKind::Group}, {"train_template", RenameKind::TrainTemplate}, {"station", RenameKind::Station}, {"waypoint", RenameKind::Waypoint},
	{"depot", RenameKind::Depot}, {"town", RenameKind::Town}, {"company", RenameKind::Company}, {"president", RenameKind::President},
};

static McpGameAction Rename(const McpArgs &args)
{
	const std::string what = args.Str("what");
	const RenameKind kind = McpChoiceArg(RENAME_CHOICES, what);
	const bool has_id = kind != RenameKind::Company && kind != RenameKind::President;
	if (has_id != args.Has("id")) throw McpToolError{has_id ? "Argument 'id' is missing" : "The own company and its president have no 'id'"};
	const int64_t number = args.Int("id", 0);
	if (kind != RenameKind::Vehicle && number > UINT16_MAX) throw McpToolError{fmt::format("There is no {} with id {}", what, number)};
	const uint16_t id = static_cast<uint16_t>(number);
	auto check = [&](bool valid) {
		if (!valid) throw McpToolError{fmt::format("The company has no {} with id {}", what, number)};
	};

	const TileIndex tile{0};
	McpGameAction action;
	std::function<std::string()> get_name; // Only called right after renaming.
	switch (kind) {
		case RenameKind::Vehicle: {
			const VehicleID vehicle = McpOwnVehicle(number)->index;
			action.Add<Commands::RenameVehicle>(tile, false, vehicle, McpNewNameArg(args, MAX_LENGTH_VEHICLE_NAME_CHARS));
			get_name = [vehicle]() { return Vehicle::IsValidID(vehicle) ? GetString(STR_VEHICLE_NAME, vehicle) : std::string{}; };
			break;
		}

		case RenameKind::Group: {
			const Group *g = Group::GetIfValid(GroupID(id));
			check(g != nullptr && g->owner == _local_company);
			action.Add<Commands::AlterGroup>(tile, false, AlterGroupMode::Rename, g->index, GroupID::Invalid(), McpNewNameArg(args, MAX_LENGTH_GROUP_NAME_CHARS));
			get_name = [group = g->index]() { return Group::IsValidID(group) ? GetString(STR_GROUP_NAME, group) : std::string{}; };
			break;
		}

		case RenameKind::TrainTemplate: {
			const TemplateVehicle *tv = TemplateVehicle::GetIfValid(TemplateID(id));
			check(tv != nullptr && tv->owner == _local_company && tv->Prev() == nullptr);
			action.Add<Commands::RenameTemplate>(tile, false, tv->index, McpNewNameArg(args, MAX_LENGTH_GROUP_NAME_CHARS));
			get_name = [tmpl = tv->index]() { return TemplateVehicle::IsValidID(tmpl) ? TemplateVehicle::Get(tmpl)->name : std::string{}; };
			break;
		}

		case RenameKind::Station: {
			const Station *st = Station::GetIfValid(StationID(id));
			check(st != nullptr && st->owner == _local_company && !st->IsOverseas());
			action.Add<Commands::RenameStation>(tile, false, st->index, false, McpNewNameArg(args, MAX_LENGTH_STATION_NAME_CHARS));
			get_name = [station = st->index]() { return Station::IsValidID(station) ? GetString(STR_STATION_NAME, station) : std::string{}; };
			break;
		}

		case RenameKind::Waypoint: {
			/* Buoys belong to nobody, and everybody can rename them. */
			const Waypoint *wp = Waypoint::GetIfValid(StationID(id));
			check(wp != nullptr && (wp->owner == _local_company || wp->owner == OWNER_NONE));
			action.Add<Commands::RenameWaypoint>(tile, false, wp->index, McpNewNameArg(args, MAX_LENGTH_STATION_NAME_CHARS));
			get_name = [waypoint = wp->index]() { return Waypoint::IsValidID(waypoint) ? GetString(STR_WAYPOINT_NAME, waypoint) : std::string{}; };
			break;
		}

		case RenameKind::Depot: {
			const Depot *d = Depot::GetIfValid(DepotID(id));
			check(d != nullptr && IsTileOwner(d->xy, _local_company));
			action.Add<Commands::RenameDepot>(tile, false, d->index, McpNewNameArg(args, MAX_LENGTH_DEPOT_NAME_CHARS));
			get_name = [depot = d->index]() {
				const Depot *d = Depot::GetIfValid(depot);
				return d != nullptr ? GetString(STR_DEPOT_NAME, GetDepotVehicleType(d->xy), depot) : std::string{};
			};
			break;
		}

		case RenameKind::Town: {
			const TownID town(id);
			if (!Town::IsValidID(town)) throw McpToolError{fmt::format("There is no town with id {}, use list_towns", number)};
			const std::string name = McpNewNameArg(args, MAX_LENGTH_TOWN_NAME_CHARS);
			if (IsNonAdminNetworkClient()) {
				if (!_settings_game.difficulty.rename_towns_in_multiplayer) throw McpToolError{"The server does not allow players to rename towns"};
				action.Add<Commands::RenameTownNonAdmin>(tile, false, town, name);
			} else {
				action.Add<Commands::RenameTown>(tile, false, town, name);
			}
			get_name = [town]() { return Town::IsValidID(town) ? GetString(STR_TOWN_NAME, town) : std::string{}; };
			break;
		}

		case RenameKind::Company:
			action.Add<Commands::RenameCompany>(tile, false, McpNewNameArg(args, MAX_LENGTH_COMPANY_NAME_CHARS));
			get_name = []() { return Company::IsValidID(_local_company) ? GetString(STR_COMPANY_NAME, _local_company) : std::string{}; };
			break;

		case RenameKind::President:
			action.Add<Commands::RenamePresident>(tile, false, McpNewNameArg(args, MAX_LENGTH_PRESIDENT_NAME_CHARS));
			get_name = []() { return Company::IsValidID(_local_company) ? GetString(STR_PRESIDENT_NAME, _local_company) : std::string{}; };
			break;
	}
	action.describe = [get_name](McpJson &json, const std::vector<CommandCost> &) { json["name"] = McpCleanText(get_name()); };
	return action;
}

/* ---- List of tools ---- */

void McpAddTownTools(std::vector<McpToolDef> &tools)
{
	McpAddActTool(tools, "pay_town", "Pay a town authority",
			"Pay the authority of a town for something. Advertising improves the ratings of the stations of the company near the town for a while, a statue does so for good; money for new buildings lets the town grow; road works block its streets for months. "
			"A bribe improves the rating of the company in the town, but can be discovered: then the rating becomes bad and the authority refuses everything for months. get_town tells the prices and what is possible now.",
			{
				{"town_id", McpParamType::Integer, "Id of the town, from list_towns", true, {}, 0, UINT16_MAX},
				{"action", McpParamType::String, "What to pay for", true, MCP_TOWN_ACTIONS},
			}, PayTown, true);

	McpAddActTool(tools, "rename", "Rename something",
			"Give a new name to something of the company, or to a town. Other players see the names.",
			{
				{"what", McpParamType::String, "What to rename; company and president are the own ones", true, McpChoiceNames(RENAME_CHOICES)},
				{"id", McpParamType::Integer, "Its id. That of a depot is in get_tile. Not for company and president"},
				{"name", McpParamType::String, "The new name; empty for the name which the game gives", true},
			}, Rename);
}
