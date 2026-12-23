/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_world.cpp Tools of the MCP server about the settings of the game, goals and story of a script, and departures. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "company_base.h"
#include "company_func.h"
#include "core/format.hpp"
#include "date_func.h"
#include "departures_func.h"
#include "depot_base.h"
#include "goal_base.h"
#include "league_base.h"
#include "order_base.h"
#include "settings_internal.h"
#include "settings_type.h"
#include "station_base.h"
#include "story_base.h"
#include "strings_func.h"
#include "vehicle_base.h"
#include "sl/saveload.h"

#include "table/strings.h"

#include "safeguards.h"

/* ---- Settings ---- */

/** A setting and the object it is in. */
struct FoundSetting {
	const SettingDesc *desc;
	void *object;
};

/** Get the value of a setting as the settings window shows it. */
static std::string SettingText(const IntSettingDesc *desc, int32_t value)
{
	auto [param1, param2] = desc->GetValueParams(value);
	return McpCleanText(GetString(STR_JUST_STRING1, param1, param2));
}

/** Get the name of a setting in the settings window, without its value. */
static std::string SettingTitle(const IntSettingDesc *desc)
{
	std::string title = McpCleanText(GetString(desc->GetTitle(), STR_EMPTY, 0, 0));
	while (!title.empty() && (title.back() == ' ' || title.back() == ':')) title.pop_back();
	return title;
}

static bool HasSettingText(const SettingDesc *desc)
{
	return desc->IsIntSetting() && desc->AsIntSetting()->str != STR_NULL;
}

/** Get the value of a setting as it is in the configuration file. */
static McpJson SettingValue(const FoundSetting &setting)
{
	if (setting.desc->IsIntSetting()) {
		const IntSettingDesc *desc = setting.desc->AsIntSetting();
		if (desc->IsBoolSetting()) return desc->Read(setting.object) != 0;
	}
	format_buffer buffer;
	setting.desc->FormatValue(buffer, setting.object);
	return McpCleanText(static_cast<std::string_view>(buffer));
}

static McpToolResult GetSettings(const McpArgs &args)
{
	const std::string text = args.Str("name");
	const bool changed = args.Bool("only_changed", false);

	std::vector<FoundSetting> settings;
	IterateSettingsTables([&](const SettingTable &table, void *object) {
		/* Only what belongs to the game, nothing of the computer of the player. */
		const bool company = object == &_settings_client.company;
		if (object != &_settings_game && !company) return;
		if (company) {
			if (!Company::IsValidID(_local_company)) return;
			object = &Company::Get(_local_company)->settings;
		}
		for (const SettingDesc *desc : table) {
			if (desc->name == nullptr || *desc->name == '\0') continue;
			if (desc->flags.Any({SettingFlag::Private, SettingFlag::Secret, SettingFlag::NotInConfig})) continue;
			/* Settings which are only read from old savegames. */
			if (!SlIsObjectCurrentlyValid(desc->save.version_from, desc->save.version_to, desc->save.ext_feature_test)) continue;
			/* Values of the interface which savegames contain. */
			if (std::string_view(desc->name).starts_with("gui.")) continue;
			if (desc->GetType() != (company ? ST_COMPANY : ST_GAME)) continue;
			if (changed && desc->IsDefaultValue(object)) continue;
			if (!text.empty() && !McpNameMatches(args, desc->name) && (!HasSettingText(desc) || !McpNameMatches(args, SettingTitle(desc->AsIntSetting())))) continue;
			settings.push_back({desc, object});
		}
	});

	const bool help = args.Bool("help", false);
	return McpPage(args, "settings", settings, 50, [&](const FoundSetting &setting) {
		McpJson json = {{"name", setting.desc->name}, {"value", SettingValue(setting)}};
		if (setting.desc->flags.Test(SettingFlag::PerCompany)) json["of_own_company"] = true;
		if (setting.desc->IsDefaultValue(setting.object)) json["is_default"] = true;
		if (!HasSettingText(setting.desc)) return json;

		const IntSettingDesc *desc = setting.desc->AsIntSetting();
		json["text"] = SettingTitle(desc);
		if (desc->IsBoolSetting()) {
			if (!json.contains("is_default")) json["default"] = desc->GetDefaultValue() != 0;
		} else if (desc->str_val != STR_NULL || desc->flags.Test(SettingFlag::Enum) || desc->get_value_params_cb != nullptr) {
			json["value_text"] = SettingText(desc, desc->Read(setting.object));
			if (!json.contains("is_default")) json["default_text"] = SettingText(desc, desc->GetDefaultValue());
		}
		if (help && desc->GetHelp() != STR_NULL) json["help"] = McpText(desc->GetHelp());
		return json;
	});
}

/* ---- Goals, story book and league tables ---- */

/** Describe the thing a goal or a row of a league table is linked to. */
template <typename Type>
static void AddTarget(McpJson &json, Type type, uint32_t id)
{
	switch (type) {
		case Type::Tile:
			if (IsValidTile(TileIndex(id))) McpSetTile(json, TileIndex(id));
			break;
		case Type::Industry: json["industry_id"] = id; break;
		case Type::Town: json["town_id"] = id; break;
		case Type::Company: json["target_company"] = McpCompanyName(CompanyID(static_cast<uint8_t>(id))); break;
		case Type::StoryPage: json["story_page_id"] = id; break;
		default: break;
	}
}

static McpJson ForCompany(CompanyID company)
{
	return company == CompanyID::Invalid() ? McpJson("everyone") : McpCompanyName(company);
}

static McpJson GoalToJson(const Goal *goal)
{
	McpJson json = {{"id", goal->index.base()}, {"for", ForCompany(goal->company)}, {"text", McpCleanText(goal->text.GetDecodedString())}, {"completed", goal->completed}};
	if (!goal->progress.empty()) json["progress"] = McpCleanText(goal->progress.GetDecodedString());
	AddTarget(json, goal->type, goal->dst);
	return json;
}

static McpToolResult GetScriptInfo(const McpArgs &args)
{
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const std::string part = args.Str("part");
	auto is_for = [&](CompanyID of) { return !company.has_value() || of == CompanyID::Invalid() || of == *company; };

	std::vector<const Goal *> goals;
	for (const Goal *goal : Goal::Iterate()) {
		if (is_for(goal->company)) goals.push_back(goal);
	}

	std::vector<const StoryPage *> pages;
	for (const StoryPage *page : StoryPage::Iterate()) {
		if (is_for(page->company)) pages.push_back(page);
	}
	std::ranges::sort(pages, {}, &StoryPage::sort_value);
	auto page_to_json = [](const StoryPage *page) {
		std::vector<const StoryPageElement *> elements;
		for (const StoryPageElement *element : StoryPageElement::Iterate()) {
			if (element->page == page->index) elements.push_back(element);
		}
		std::ranges::sort(elements, {}, &StoryPageElement::sort_value);
		McpJson contents = McpJson::array();
		for (const StoryPageElement *element : elements) {
			McpJson json;
			switch (element->type) {
				case StoryPageElementType::Text: json["type"] = "text"; break;
				case StoryPageElementType::Location:
					json["type"] = "place";
					if (IsValidTile(TileIndex(element->referenced_id))) McpSetTile(json, TileIndex(element->referenced_id));
					break;
				case StoryPageElementType::Goal:
					json["type"] = "goal";
					json["goal_id"] = element->referenced_id;
					break;
				default: json["type"] = "button"; break;
			}
			if (!element->text.empty()) json["text"] = McpCleanText(element->text.GetDecodedString());
			contents.push_back(std::move(json));
		}
		return McpJson{{"id", page->index.base()}, {"for", ForCompany(page->company)}, {"title", McpCleanText(page->title.GetDecodedString())}, {"date", McpDate(page->date)}, {"contents", std::move(contents)}};
	};

	std::vector<const LeagueTable *> tables;
	for (const LeagueTable *table : LeagueTable::Iterate()) tables.push_back(table);
	auto table_to_json = [](const LeagueTable *table) {
		std::vector<const LeagueTableElement *> elements;
		for (const LeagueTableElement *element : LeagueTableElement::Iterate()) {
			if (element->table == table->index) elements.push_back(element);
		}
		std::ranges::stable_sort(elements, std::greater{}, &LeagueTableElement::rating);
		McpJson rows = McpJson::array();
		for (const LeagueTableElement *element : elements) {
			McpJson row = {{"text", McpCleanText(element->text.GetDecodedString())}, {"score", McpCleanText(element->score.GetDecodedString())}};
			if (element->company != CompanyID::Invalid()) row["company"] = McpCompanyName(element->company);
			AddTarget(row, element->link.type, element->link.target);
			rows.push_back(std::move(row));
		}
		McpJson json = {{"id", table->index.base()}, {"title", McpCleanText(table->title.GetDecodedString())}};
		if (!table->header.empty()) json["header"] = McpCleanText(table->header.GetDecodedString());
		json["rows"] = std::move(rows);
		if (!table->footer.empty()) json["footer"] = McpCleanText(table->footer.GetDecodedString());
		return json;
	};

	if (part == "goals") return McpPage(args, "goals", goals, 50, GoalToJson);
	if (part == "story_book") return McpPage(args, "story_book", pages, 10, page_to_json);
	if (part == "league_tables") return McpPage(args, "league_tables", tables, 5, table_to_json);

	/* The begin of each part. */
	if (args.Has("offset") || args.Has("limit")) throw McpToolError{"The arguments 'offset' and 'limit' need the argument 'part'"};
	return McpJson{
		{"goals", McpPage(args, "goals", goals, 20, GoalToJson)},
		{"story_book", McpPage(args, "story_book", pages, 3, page_to_json)},
		{"league_tables", McpPage(args, "league_tables", tables, 3, table_to_json)},
	};
}

/* ---- Departures ---- */

/** Get the name of a stop of a departure. */
static std::string StopName(const CallAtTargetID &target)
{
	if (target.IsStationID()) {
		const BaseStation *st = BaseStation::GetIfValid(target.GetStationID());
		return st == nullptr ? "" : McpCleanText(st->GetCachedName());
	}
	return "a depot";
}

static McpToolResult ListDepartures(const McpArgs &args)
{
	const Station *st = Station::GetIfValid(StationID(static_cast<uint16_t>(args.Int("station_id", 0))));
	if (st == nullptr) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", args.Int("station_id", 0))};
	const bool arrivals = args.Bool("arrivals", false);

	/* The same as the departure board of the station. */
	DepartureOrderDestinationDetector source;
	SetBit(source.order_type_mask, OT_GOTO_STATION);
	source.destination = st->index;

	std::vector<const Vehicle *> vehicles;
	for (const Vehicle *v : Vehicle::IterateFrontOnly()) {
		if (v->type >= VehicleType::CompanyEnd || !v->IsPrimaryVehicle() || v != v->FirstShared()) continue;
		bool found = false;
		for (const Order *order : v->Orders()) found |= source.OrderMatches(order);
		if (!found) continue;
		for (const Vehicle *u = v; u != nullptr; u = u->NextShared()) vehicles.push_back(u);
	}

	DepartureCallingSettings settings;
	settings.SetViaMode(true, true);
	settings.SetCargoFilter(true, true);
	settings.SetSmartTerminusEnabled(_settings_client.gui.departure_smart_terminus);
	const DepartureList list = MakeDepartureList(DSM_LIVE, source, vehicles, arrivals ? D_ARRIVAL : D_DEPARTURE, settings);

	std::vector<const Departure *> departures;
	for (const auto &d : list) departures.push_back(d.get());
	McpJson result = McpPage(args, "departures", departures, 20, [&](const Departure *d) {
		McpJson json = {
			{"in_ticks", (d->scheduled_tick - _state_ticks).base()},
			{"vehicle", {{"id", d->vehicle->index.base()}, {"name", McpCleanText(GetString(STR_VEHICLE_NAME, d->vehicle->index))}, {"type", McpVehicleTypeName(d->vehicle->type)}, {"company", McpOwner(d->vehicle->owner)}}},
			{arrivals ? "from" : "to", StopName(d->terminus.target)},
		};
		if (d->lateness > 0) json["late_ticks"] = d->lateness;
		McpJson calls = McpJson::array();
		for (const CallAt &call : d->calling_at) calls.push_back(StopName(call.target));
		if (!calls.empty()) json[arrivals ? "called_at" : "calls_at"] = std::move(calls);
		json["state"] = d->status == D_ARRIVED ? "at the station" : d->status == D_CANCELLED ? "cancelled" : d->status == D_SCHEDULED ? "scheduled" : "on the way";
		return json;
	});
	result["vehicles_calling_here"] = vehicles.size();
	result["note"] = "like the departure board: only vehicles whose times are known from their timetable are listed; 74 ticks are a day without day length";
	return result;
}

void McpAddWorldTools(std::vector<McpToolDef> &tools)
{
	std::vector<McpParam> params{
		{"name", McpParamType::String, "Only settings with this text in their name, for example 'inflation' or 'vehicle.'"},
		{"only_changed", McpParamType::Boolean, "Only settings which do not have their default value"},
		{"help", McpParamType::Boolean, "Also tell what the settings do"},
	};
	McpAddPageParams(params, 50, 200);
	tools.push_back({"get_settings", "Settings of the game", "Read the settings which belong to this game and to the company of the player: economy, difficulty, vehicles, stations, cargo distribution and more. Settings of the computer and of the network are not included.", std::move(params), GetSettings});

	static const std::vector<std::string_view> PARTS{"goals", "story_book", "league_tables"};
	std::vector<McpParam> script_params{
		McpCompanyParam("Only goals and pages for this company or for everyone"),
		{"part", McpParamType::String, "Read only this, in full", false, PARTS},
	};
	McpAddPageParams(script_params, 10, 200);
	tools.push_back({"get_script_info", "Goals, story and league tables", "Read what the script of the game (game script or scenario) tells the players: goals with their progress, the pages of the story book, and league tables. Without 'part' only the first of each are told.",
			std::move(script_params), GetScriptInfo});

	params = {
		{"station_id", McpParamType::Integer, "Id of the station, from list_stations", true},
		{"arrivals", McpParamType::Boolean, "List arrivals instead of departures"},
	};
	McpAddPageParams(params, 20, 100);
	tools.push_back({"list_departures", "Departures", "List the next departures from or arrivals at a station, as its departure board shows them.", std::move(params), ListDepartures});
}
