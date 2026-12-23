/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_info.cpp Tools of the MCP server about news and the chains of industries. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "cargotype.h"
#include "company_func.h"
#include "engine_base.h"
#include "industry.h"
#include "industry_chain_links.h"
#include "industrytype.h"
#include "newgrf_industries.h"
#include "news_gui.h"
#include "news_type.h"
#include "sector_func.h"
#include "settings_type.h"
#include "station_base.h"
#include "strings_func.h"
#include "town.h"
#include "vehicle_base.h"

#include "table/strings.h"

#include "safeguards.h"

/* ---- News ---- */

static const std::vector<std::string_view> NEWS_TYPES{
	"first_arrival_own_company", "first_arrival_other_company", "accident", "accident_other_company", "company", "industry_opens", "industry_closes", "economy",
	"production_change_served_by_own_company", "production_change_served_by_others", "production_change_not_served", "advice", "new_vehicle", "acceptance", "cargo_flow", "subsidy", "general",
};

/** Describe what a news item is about, if that still exists. */
static void AddNewsReference(McpJson &list, const NewsReference &reference)
{
	McpJson json;
	if (const TileIndex *tile = std::get_if<TileIndex>(&reference); tile != nullptr) {
		if (!IsValidTile(*tile)) return;
		McpSetTile(json, *tile);
	} else if (const VehicleID *vehicle = std::get_if<VehicleID>(&reference); vehicle != nullptr) {
		const Vehicle *v = Vehicle::GetIfValid(*vehicle);
		if (v == nullptr) return;
		json = {{"vehicle_id", v->index.base()}};
	} else if (const StationID *station = std::get_if<StationID>(&reference); station != nullptr) {
		const Station *st = Station::GetIfValid(*station);
		if (st == nullptr) return;
		json = {{"station_id", st->index.base()}};
		McpSetTile(json, st->xy);
	} else if (const IndustryID *industry = std::get_if<IndustryID>(&reference); industry != nullptr) {
		const Industry *i = Industry::GetIfValid(*industry);
		if (i == nullptr) return;
		json = {{"industry_id", i->index.base()}};
		McpSetTile(json, i->location.tile);
	} else if (const TownID *town = std::get_if<TownID>(&reference); town != nullptr) {
		const Town *t = Town::GetIfValid(*town);
		if (t == nullptr) return;
		json = {{"town_id", t->index.base()}};
		McpSetTile(json, t->xy);
	} else if (const EngineID *engine = std::get_if<EngineID>(&reference); engine != nullptr) {
		if (!Engine::IsValidID(*engine)) return;
		json = {{"engine_id", engine->base()}};
	} else {
		return;
	}
	list.push_back(std::move(json));
}

static McpToolResult ListNews(const McpArgs &args)
{
	assert(NEWS_TYPES.size() == to_underlying(NewsType::End));
	const std::string type = args.Str("type");

	std::vector<const NewsItem *> items;
	for (const NewsItem &item : GetNews()) {
		if (!type.empty() && NEWS_TYPES[to_underlying(item.type)] != type) continue;
		if (args.Has("days") && (CalTime::CurDate() - item.date).base() > args.Int("days", 0)) continue;
		items.push_back(&item);
	}
	return McpPage(args, "news", items, 30, [](const NewsItem *item) {
		McpJson json = {{"date", McpDate(item->date)}, {"type", NEWS_TYPES[to_underlying(item->type)]}, {"text", McpCleanText(item->GetStatusText())}};
		McpJson about = McpJson::array();
		AddNewsReference(about, item->ref1);
		AddNewsReference(about, item->ref2);
		if (!about.empty()) json["about"] = std::move(about);
		return json;
	});
}

/* ---- Industries ---- */

static McpToolResult ListIndustryTypes(const McpArgs &args)
{
	const std::string produces = args.Str("produces");
	const std::string accepts = args.Str("accepts");
	const CargoType produced = produces.empty() ? INVALID_CARGO : McpFindCargo(produces);
	const CargoType accepted = accepts.empty() ? INVALID_CARGO : McpFindCargo(accepts);

	McpJson list = McpJson::array();
	for (IndustryType type : _sorted_industry_types) {
		const IndustrySpec *spec = GetIndustrySpec(type);
		if (!spec->enabled) continue;
		if (IsValidCargoType(produced) && std::ranges::find(spec->produced_cargo, produced) == spec->produced_cargo.end()) continue;
		if (IsValidCargoType(accepted) && std::ranges::find(spec->accepts_cargo, accepted) == spec->accepts_cargo.end()) continue;

		McpJson outputs = McpJson::array();
		for (CargoType cargo : spec->produced_cargo) {
			if (IsValidCargoType(cargo)) outputs.push_back(McpCargoName(cargo));
		}
		McpJson inputs = McpJson::array();
		for (CargoType cargo : spec->accepts_cargo) {
			if (IsValidCargoType(cargo)) inputs.push_back(McpCargoName(cargo));
		}
		McpJson json = {
			{"type", McpText(spec->name)}, {"produces", std::move(outputs)}, {"accepts", std::move(inputs)}, {"raw_material_industry", spec->IsRawIndustry()},
			{"number_on_map", Industry::GetIndustryTypeCount(type)}, {"price", McpMoney(spec->GetConstructionCost())},
			{"can_be_funded", GetIndustryProbabilityCallback(type, IndustryAvailabilityCallType::UserCreation, 1) > 0},
		};

		/* What arrives is turned into other cargoes, unless a NewGRF calculates that itself. */
		if (!spec->callback_mask.Test(IndustryCallbackMask::ProductionCargoArrival) && !spec->callback_mask.Test(IndustryCallbackMask::Production256Ticks)) {
			McpJson conversion = McpJson::object();
			for (size_t in = 0; in < spec->accepts_cargo.size(); in++) {
				if (!IsValidCargoType(spec->accepts_cargo[in])) continue;
				McpJson result = McpJson::object();
				for (size_t out = 0; out < spec->produced_cargo.size(); out++) {
					if (!IsValidCargoType(spec->produced_cargo[out]) || spec->input_cargo_multiplier[in][out] == 0) continue;
					result[McpCargoName(spec->produced_cargo[out])] = spec->input_cargo_multiplier[in][out] * 100 / 256;
				}
				if (!result.empty()) conversion[McpCargoName(spec->accepts_cargo[in])] = std::move(result);
			}
			if (!conversion.empty()) json["made_from_100_units"] = std::move(conversion);
		} else {
			json["production_calculated_by_newgrf"] = true;
		}
		list.push_back(std::move(json));
	}
	return McpJson{{"industry_types", std::move(list)}};
}

/** Describe the industries at the other end of the cargoes of an industry. */
static McpJson ChainSide(const std::vector<IndustryChainCargoLink> &links, size_t limit)
{
	McpJson json = McpJson::object();
	for (const IndustryChainCargoLink &link : links) {
		std::vector<IndustryChainEntry> entries;
		for (const IndustryChainTypeGroup &group : link.groups) entries.insert(entries.end(), group.entries.begin(), group.entries.end());
		McpSort(entries, false, [](const IndustryChainEntry &entry) { return entry.distance; });

		McpJson list = McpJson::array();
		for (size_t n = 0; n < std::min(limit, entries.size()); n++) {
			const Industry *i = Industry::Get(entries[n].industry);
			McpJson entry = {{"id", i->index.base()}, {"name", McpCleanText(i->GetCachedName())}, {"type", McpText(GetIndustrySpec(i->type)->name)}, {"distance", entries[n].distance}};
			McpSetTile(entry, i->location.tile);
			for (const auto &p : i->Produced()) {
				if (p.cargo != link.cargo) continue;
				entry["produced_last_month"] = p.history[LAST_MONTH].production;
				entry["transported_last_month"] = p.history[LAST_MONTH].transported;
			}
			list.push_back(std::move(entry));
		}
		json[McpCargoName(link.cargo)] = {{"total", entries.size()}, {"closest", std::move(list)}};
	}
	return json;
}

static McpToolResult GetIndustryChain(const McpArgs &args)
{
	const Industry *self = Industry::GetIfValid(IndustryID(static_cast<uint16_t>(args.Int("id", 0))));
	if (self == nullptr) throw McpToolError{fmt::format("There is no industry with id {}, use list_industries", args.Int("id", 0))};
	const CompanyID own_sectors = McpOwnSectorsArg(args);
	const uint max_distance = static_cast<uint>(args.Int("max_distance", INDUSTRY_CHAIN_DISTANCE_DEFAULT));

	std::vector<IndustryChainSource> others;
	for (const Industry *i : Industry::Iterate()) {
		if (i == self) continue;
		if (own_sectors != CompanyID::Invalid() && !CompanyHasSectorRightsInArea(i->location, own_sectors)) continue;
		others.push_back(MakeIndustryChainSource(i));
	}
	std::vector<CargoType> accepted;
	for (const auto &a : self->Accepted()) accepted.push_back(a.cargo);
	std::vector<CargoType> produced;
	for (const auto &p : self->Produced()) produced.push_back(p.cargo);
	const IndustryChainLinks links = BuildIndustryChainLinks(MakeIndustryChainSource(self), accepted, produced, others, max_distance);

	const size_t limit = args.Int("limit", 5);
	return McpJson{
		{"id", self->index.base()}, {"name", McpCleanText(self->GetCachedName())}, {"max_distance", max_distance},
		{"supplied_by", ChainSide(links.inputs, limit)}, {"delivers_to", ChainSide(links.outputs, limit)},
		{"note", "houses and overseas stations can also accept cargo, see check_station_site and list_stations"},
	};
}

void McpAddInfoTools(std::vector<McpToolDef> &tools)
{
	std::vector<McpParam> params{
		{"type", McpParamType::String, "Only this type of news", false, NEWS_TYPES},
		{"days", McpParamType::Integer, "Only news of the last days"},
	};
	McpAddPageParams(params, 30, 200);
	tools.push_back({"list_news", "News", "List the news of the game, newest first: accidents, new and closing industries, production changes, new vehicles, advice about own vehicles, subsidies and more. Only news since the game was started or loaded are known.", std::move(params), ListNews});

	tools.push_back({"list_industry_types", "Industry types",
			"List the types of industries of this game: what they produce and accept, what they make from 100 units of delivered cargo, their number on the map and the price of funding one.",
			{
				{"produces", McpParamType::String, "Only types which produce this cargo (name or label, see list_cargoes)"},
				{"accepts", McpParamType::String, "Only types which accept this cargo (name or label, see list_cargoes)"},
			}, ListIndustryTypes});

	tools.push_back({"get_industry_chain", "Industry chain",
			"Find where the cargo of an industry can be delivered to and which industries can supply it, closest first, with production and distance.",
			{
				McpIdParam("Id of the industry, from list_industries"),
				{"max_distance", McpParamType::Integer, "Only industries at most this many tiles away, 500 by default", false, {}, INDUSTRY_CHAIN_DISTANCE_MIN, INDUSTRY_CHAIN_DISTANCE_MAX},
				McpOwnSectorsParam(),
				{"limit", McpParamType::Integer, "Maximum number of industries for each cargo, 5 by default", false, {}, 1, 50},
			}, GetIndustryChain});
}
