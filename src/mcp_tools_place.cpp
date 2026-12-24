/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_place.cpp Tools of the MCP server about towns, industries and stations. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "mcp_path_search.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "date_func.h"
#include "economy_func.h"
#include "industry.h"
#include "map_func.h"
#include "newgrf_airport.h"
#include "newgrf_industries.h"
#include "overseas.h"
#include "sector_func.h"
#include "station_base.h"
#include "station_func.h"
#include "strings_func.h"
#include "tile_cmd.h"
#include "tilearea_type.h"
#include "town.h"
#include "vehicle_base.h"
#include "waypoint_base.h"
#include "linkgraph/linkgraph.h"
#include "misc/history_func.hpp"

#include "table/strings.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "safeguards.h"

/** Add the sector of a tile to a description, if the map has sectors. */
static void SetSector(McpJson &json, TileIndex tile)
{
	if (tile == INVALID_TILE) return;
	if (const SectorID sector = GetTileSector(tile); sector != SectorID::Invalid()) json["sector_id"] = sector.base();
}

static McpJson AreaToJson(const TileArea &area)
{
	McpJson json;
	McpSetTile(json, area.tile);
	json["width"] = area.w;
	json["height"] = area.h;
	return json;
}

static McpJson StationsNear(const StationList &stations)
{
	McpJson list = McpJson::array();
	for (const Station *st : stations) {
		list.push_back({{"id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}, {"company", McpOwner(st->owner)}});
	}
	return list;
}

/* ---- Towns ---- */

/** Get what a town thinks of a company, in the words of the town window. */
std::string McpTownRating(const Town *t, CompanyID company)
{
	if (!t->have_ratings.Test(company)) return "none yet";
	const int rating = t->ratings[company];
	if (rating > RATING_EXCELLENT) return McpText(STR_CARGO_RATING_OUTSTANDING);
	if (rating > RATING_VERYGOOD) return McpText(STR_CARGO_RATING_EXCELLENT);
	if (rating > RATING_GOOD) return McpText(STR_CARGO_RATING_VERY_GOOD);
	if (rating > RATING_MEDIOCRE) return McpText(STR_CARGO_RATING_GOOD);
	if (rating > RATING_POOR) return McpText(STR_CARGO_RATING_MEDIOCRE);
	if (rating > RATING_VERYPOOR) return McpText(STR_CARGO_RATING_POOR);
	if (rating > RATING_APPALLING) return McpText(STR_CARGO_RATING_VERY_POOR);
	return McpText(STR_CARGO_RATING_APPALLING);
}

/** What a company can pay the authority of a town for, in the order of #TownAction. */
const std::vector<std::string_view> MCP_TOWN_ACTIONS{
	"small_advertising_campaign", "medium_advertising_campaign", "large_advertising_campaign", "road_reconstruction", "statue", "fund_new_buildings", "exclusive_transport_rights", "bribe",
};

/** Describe what the company of the player can pay the authority of a town for. */
static McpJson TownActionsToJson(const Town *t)
{
	const TownActions available = GetMaskOfTownActions(_local_company, t);
	McpJson list = McpJson::array();
	for (size_t i = 0; i < MCP_TOWN_ACTIONS.size(); i++) {
		const TownAction action = static_cast<TownAction>(i);
		list.push_back({{"action", MCP_TOWN_ACTIONS[i]}, {"price", McpMoney(_price[Price::TownAction] * GetTownActionCost(action) >> 8)}, {"available_now", available.Test(action)}});
	}
	return list;
}

static McpJson TownBrief(const Town *t)
{
	McpJson json = {
		{"id", t->index.base()},
		{"name", McpCleanText(GetString(STR_TOWN_NAME, t->index))},
	};
	McpSetTile(json, t->xy);
	SetSector(json, t->xy);
	json["population"] = t->cache.population;
	json["houses"] = t->cache.num_houses;
	json["city"] = t->larger_town;
	json["growing"] = t->flags.Test(TownFlag::IsGrowing) && t->growth_rate != TOWN_GROWTH_RATE_NONE;

	McpJson supplied = McpJson::object();
	for (const auto &s : t->supplied) {
		if (!IsValidCargoType(s.cargo) || s.history[LAST_MONTH].production == 0) continue;
		supplied[McpCargoName(s.cargo)] = {{"produced", s.history[LAST_MONTH].production}, {"transported", s.history[LAST_MONTH].transported}, {"transported_percent", ToPercent8(s.history[LAST_MONTH].PctTransported())}};
	}
	json["last_month"] = std::move(supplied);
	return json;
}

static McpToolResult ListTowns(const McpArgs &args)
{
	const McpNear near(args);
	const CompanyID own_sectors = McpOwnSectorsArg(args);
	std::vector<const Town *> towns;
	for (const Town *t : Town::Iterate()) {
		if (!near.Contains(t->xy)) continue;
		if (own_sectors != CompanyID::Invalid() && !CompanyHasSectorRightsInArea(TileArea(t->xy, 1, 1), own_sectors)) continue;
		if (args.Has("min_population") && t->cache.population < args.Int("min_population", 0)) continue;
		if (args.Has("sector_id") && GetTileSector(t->xy).base() != args.Int("sector_id", 0)) continue;
		if (!McpNameMatches(args, McpCleanText(GetString(STR_TOWN_NAME, t->index)))) continue;
		towns.push_back(t);
	}
	const std::string sort = args.Str("sort_by", near.IsGiven() ? "distance" : "population");
	if (sort == "population") McpSort(towns, true, [](const Town *t) { return t->cache.population; });
	if (sort == "distance") McpSort(towns, false, [&](const Town *t) { return near.Distance(t->xy); });
	return McpPage(args, "towns", towns, 50, [&](const Town *t) {
		McpJson json = TownBrief(t);
		near.AddDistance(json, t->xy);
		if (Company::IsValidID(_local_company)) json["rating_of_own_company"] = McpTownRating(t, _local_company);
		return json;
	});
}

static McpToolResult GetTown(const McpArgs &args)
{
	const Town *t = Town::GetIfValid(TownID(static_cast<uint16_t>(args.Int("id", 0))));
	if (t == nullptr) throw McpToolError{fmt::format("There is no town with id {}, use list_towns", args.Int("id", 0))};

	McpJson json = TownBrief(t);
	if (t->growth_rate != TOWN_GROWTH_RATE_NONE) json["days_per_new_house"] = RoundDivSU(t->growth_rate + 1, DAY_TICKS);
	json["months_of_funded_growth_left"] = t->fund_buildings_months;
	json["months_of_road_works_left"] = t->road_build_months;
	json["churches"] = t->church_count;
	json["stadiums"] = t->stadium_count;
	json["airport_noise"] = {{"now", t->noise_reached}, {"max", t->MaxTownNoise()}};

	McpJson accepted = McpJson::object();
	for (const auto &a : t->accepted) {
		if (IsValidCargoType(a.cargo) && a.history[LAST_MONTH].accepted != 0) accepted[McpCargoName(a.cargo)] = a.history[LAST_MONTH].accepted;
	}
	json["delivered_to_town_last_month"] = std::move(accepted);

	static constexpr std::string_view EFFECTS[] = {"none", "passengers", "mail", "goods", "water", "food"};
	static_assert(lengthof(EFFECTS) == to_underlying(TownAcceptanceEffect::End));
	McpJson goals = McpJson::object();
	for (TownAcceptanceEffect effect = TownAcceptanceEffect::Begin; effect != TownAcceptanceEffect::End; effect++) {
		const uint32_t goal = t->goal[effect];
		if (goal == 0) continue;
		McpJson entry = {{"delivered_last_month", t->received[effect].old_act}, {"delivered_this_month", t->received[effect].new_act}};
		if (goal == TOWN_GROWTH_WINTER) {
			entry["needed"] = "any amount, above the snow line in winter";
		} else if (goal == TOWN_GROWTH_DESERT) {
			entry["needed"] = "any amount, in the desert";
		} else {
			entry["needed"] = goal;
		}
		goals[std::string{EFFECTS[to_underlying(effect)]}] = std::move(entry);
	}
	if (!goals.empty()) json["cargo_needed_to_grow"] = std::move(goals);

	McpJson ratings = McpJson::array();
	for (const Company *c : Company::Iterate()) {
		if (!t->have_ratings.Test(c->index)) continue;
		McpJson rating = {{"company", c->index.base()}, {"rating", t->ratings[c->index]}, {"meaning", McpTownRating(t, c->index)}};
		if (t->statues.Test(c->index)) rating["statue"] = true;
		if (t->unwanted[c->index] != 0) rating["unwanted_months"] = t->unwanted[c->index];
		ratings.push_back(std::move(rating));
	}
	json["company_ratings"] = {{"scale", "-1000 (appalling) to 1000 (outstanding)"}, {"ratings", std::move(ratings)}};
	if (Company::IsValidID(_local_company)) json["actions_for_own_company"] = TownActionsToJson(t);
	if (t->exclusivity != CompanyID::Invalid()) json["exclusive_rights"] = {{"company", McpOwner(t->exclusivity)}, {"months_left", t->exclusive_counter}};
	json["stations_near"] = StationsNear(t->stations_near);
	if (!t->text.empty()) json["text"] = McpCleanText(t->text.GetDecodedString());
	return json;
}

/* ---- Industries ---- */

/** The fields of a single industry. */
static const std::vector<std::string_view> INDUSTRY_DETAIL_FIELDS{"name", "type", "x", "y", "sector_id", "produces", "accepts", "area", "town", "built", "built_by_company", "raw_material_industry", "production_level_percent", "closing",
		"last_year_with_production", "own_station_id", "only_supplied_by_company", "only_served_by_company", "stations_near", "text"};
static const std::vector<std::string_view> INDUSTRY_BRIEF_FIELDS{"name", "x", "y", "produces", "accepts"};

/**
 * Get the stockpile of a cargo of an industry, how it changes, and when the industry refuses more.
 * @param i The industry.
 * @param cargo A cargo which it accepts.
 */
McpStockpile McpGetStockpile(const Industry *i, CargoType cargo)
{
	McpStockpile pile;
	/* The callbacks of a NewGRF read the stockpile from the industry, so to find the limit other values are put there for a moment. */
	Industry *ind = Industry::Get(i->index);
	const int index = ind->GetCargoAcceptedIndex(cargo);
	if (index < 0) return pile;
	auto &accepted = ind->accepted[index];
	pile.waiting = accepted.waiting;
	pile.refused = IndustryTemporarilyRefusesCargo(ind, cargo);
	if (GetIndustrySpec(ind->type)->callback_mask.Test(IndustryCallbackMask::RefuseCargo)) {
		auto refuses = [&](uint amount) {
			accepted.waiting = static_cast<uint16_t>(amount);
			return IndustryTemporarilyRefusesCargo(ind, cargo);
		};
		uint low = 0, high = UINT16_MAX;
		if (!refuses(low) && refuses(high)) {
			while (high - low > 1) {
				const uint middle = (low + high) / 2;
				(refuses(middle) ? high : low) = middle;
			}
			pile.full_at = high;
		}
		accepted.waiting = static_cast<uint16_t>(pile.waiting);
	}

	/* The difference of the averages of the last two whole months. */
	if (accepted.history != nullptr && IsValidHistory(ind->valid_history, HISTORY_MONTH, 1)) {
		pile.change = static_cast<int>((*accepted.history)[LAST_MONTH].waiting) - static_cast<int>((*accepted.history)[LAST_MONTH + 1].waiting);
	}
	return pile;
}

/** Add on which tiles of an industry each cargo is accepted. */
static void AddAcceptingTiles(McpJson &json, const Industry *i)
{
	std::map<CargoType, std::vector<McpPoint>> tiles;
	uint count = 0;
	for (TileIndex tile : i->location) {
		if (!i->TileBelongsToIndustry(tile)) continue;
		count++;
		CargoArray acceptance{};
		CargoTypes always{};
		AddAcceptedCargo(tile, acceptance, always);
		for (const auto &a : i->Accepted()) {
			if (IsValidCargoType(a.cargo) && acceptance[a.cargo] != 0) tiles[a.cargo].emplace_back(TileX(tile), TileY(tile));
		}
	}
	for (const auto &a : i->Accepted()) {
		if (!IsValidCargoType(a.cargo)) continue;
		McpJson &entry = json["accepts"][McpCargoName(a.cargo)]["accepting_tiles"];
		if (tiles[a.cargo].size() == count) {
			entry = "all";
		} else {
			entry = McpTileRows(tiles[a.cargo]);
		}
	}
}

static McpJson IndustryBrief(const Industry *i)
{
	McpJson json = {
		{"id", i->index.base()},
		{"name", McpCleanText(i->GetCachedName())},
		{"type", McpText(GetIndustrySpec(i->type)->name)},
	};
	McpSetTile(json, i->location.tile);
	SetSector(json, i->location.tile);

	McpJson produced = McpJson::object();
	for (const auto &p : i->Produced()) {
		if (!IsValidCargoType(p.cargo)) continue;
		const auto &last = p.history[LAST_MONTH];
		produced[McpCargoName(p.cargo)] = {{"produced_last_month", last.production}, {"transported_last_month", last.transported}, {"transported_percent", ToPercent8(last.PctTransported())}};
	}
	json["produces"] = std::move(produced);

	McpJson accepted = McpJson::object();
	for (const auto &a : i->Accepted()) {
		if (!IsValidCargoType(a.cargo)) continue;
		accepted[McpCargoName(a.cargo)] = {{"delivered_last_month", a.history == nullptr ? 0 : (*a.history)[LAST_MONTH].accepted}, {"waiting", a.waiting}};
	}
	json["accepts"] = std::move(accepted);
	return json;
}

static McpToolResult ListIndustries(const McpArgs &args)
{
	const std::optional<CargoType> produces = args.Has("produces") ? std::optional<CargoType>{McpFindCargo(args.Str("produces"))} : std::nullopt;
	const std::optional<CargoType> accepts = args.Has("accepts") ? std::optional<CargoType>{McpFindCargo(args.Str("accepts"))} : std::nullopt;

	const McpNear near(args);
	const CompanyID own_sectors = McpOwnSectorsArg(args);

	/* What an industry produced last month and how much of it was left, of the cargo in 'produces' or of all. */
	auto production = [&](const Industry *i) {
		std::pair<uint, uint> sum{};
		for (const auto &p : i->Produced()) {
			if (!IsValidCargoType(p.cargo) || (produces.has_value() && p.cargo != *produces)) continue;
			sum.first += p.history[LAST_MONTH].production;
			sum.second += p.history[LAST_MONTH].production - std::min(p.history[LAST_MONTH].production, p.history[LAST_MONTH].transported);
		}
		return sum;
	};

	std::vector<const Industry *> industries;
	for (const Industry *i : Industry::Iterate()) {
		if (produces.has_value() && !i->IsCargoProduced(*produces)) continue;
		if (accepts.has_value() && !i->IsCargoAccepted(*accepts)) continue;
		if (!near.Contains(i->location.tile)) continue;
		if (own_sectors != CompanyID::Invalid() && !CompanyHasSectorRightsInArea(i->location, own_sectors)) continue;
		if (args.Has("min_production") && production(i).first < args.Int("min_production", 0)) continue;
		if (args.Has("sector_id") && GetTileSector(i->location.tile).base() != args.Int("sector_id", 0)) continue;
		if (args.Bool("not_served", false)) {
			bool produces_cargo = false;
			bool transported = false;
			for (const auto &p : i->Produced()) {
				if (!IsValidCargoType(p.cargo)) continue;
				produces_cargo = true;
				if (p.history[LAST_MONTH].transported != 0) transported = true;
			}
			if (!produces_cargo || transported) continue;
		}
		if (!McpNameMatches(args, McpCleanText(i->GetCachedName()))) continue;
		industries.push_back(i);
	}
	const std::string sort = args.Str("sort_by", near.IsGiven() ? "distance" : "id");
	if (sort == "distance") McpSort(industries, false, [&](const Industry *i) { return near.Distance(i->location.tile); });
	if (sort == "production") McpSort(industries, true, [&](const Industry *i) { return production(i).first; });
	if (sort == "not_transported") McpSort(industries, true, [&](const Industry *i) { return production(i).second; });
	return McpPage(args, "industries", industries, 50, [&](const Industry *i) {
		McpJson json = IndustryBrief(i);
		near.AddDistance(json, i->location.tile);
		return json;
	});
}

static McpToolResult GetIndustry(const McpArgs &args)
{
	const Industry *i = Industry::GetIfValid(IndustryID(static_cast<uint16_t>(args.Int("id", 0))));
	if (i == nullptr) throw McpToolError{fmt::format("There is no industry with id {}, use list_industries", args.Int("id", 0))};
	const IndustrySpec *spec = GetIndustrySpec(i->type);

	McpJson json = IndustryBrief(i);
	json["area"] = AreaToJson(i->location);
	if (i->town != nullptr) json["town"] = {{"id", i->town->index.base()}, {"name", McpCleanText(GetString(STR_TOWN_NAME, i->town->index))}};
	json["built"] = McpDate(i->construction_date);
	if (i->founder < MAX_COMPANIES) json["built_by_company"] = McpOwner(i->founder);
	json["raw_material_industry"] = spec->IsRawIndustry();
	json["production_level_percent"] = i->prod_level * 100 / PRODLEVEL_DEFAULT;
	if (i->prod_level == PRODLEVEL_CLOSURE) json["closing"] = true;
	json["last_year_with_production"] = i->last_prod_year.base();
	for (const auto &a : i->Accepted()) {
		if (!IsValidCargoType(a.cargo)) continue;
		McpJson &entry = json["accepts"][McpCargoName(a.cargo)];
		entry["days_since_last_delivery"] = a.last_accepted == EconTime::Date{} ? McpJson(nullptr) : McpJson((EconTime::CurDate() - a.last_accepted).base());
		const McpStockpile pile = McpGetStockpile(i, a.cargo);
		entry["stockpile_change_per_month"] = pile.change.has_value() ? McpJson(*pile.change) : McpJson(nullptr);
		entry["full_at"] = pile.full_at.has_value() ? McpJson(*pile.full_at) : McpJson(nullptr);
		const std::optional<double> months = McpMonthsUntilFull(pile.waiting, pile.full_at, pile.change.value_or(0));
		entry["months_until_full"] = months.has_value() ? McpJson(*months) : McpJson(nullptr);
		if (pile.refused) entry["refused_now"] = true;
	}
	AddAcceptingTiles(json, i);
	if (i->neutral_station != nullptr) json["own_station_id"] = i->neutral_station->index.base();
	if (i->exclusive_supplier < MAX_COMPANIES) json["only_supplied_by_company"] = McpOwner(i->exclusive_supplier);
	if (i->exclusive_consumer < MAX_COMPANIES) json["only_served_by_company"] = McpOwner(i->exclusive_consumer);
	json["stations_near"] = StationsNear(i->stations_near);
	if (!i->text.empty()) json["text"] = McpCleanText(i->text.GetDecodedString());
	McpKeepFields(json, args, INDUSTRY_BRIEF_FIELDS);
	return json;
}

/* ---- Stations ---- */

static McpJson Facilities(const BaseStation *st)
{
	static constexpr std::pair<StationFacility, std::string_view> NAMES[] = {
		{StationFacility::Train, "train"}, {StationFacility::TruckStop, "truck"}, {StationFacility::BusStop, "bus"}, {StationFacility::Airport, "airport"}, {StationFacility::Dock, "dock"},
	};
	McpJson list = McpJson::array();
	for (const auto &[facility, name] : NAMES) {
		if (st->facilities.Test(facility)) list.push_back(name);
	}
	return list;
}

/** Get how full the storage of a station is, in percent. Overseas stations have their own limit. */
static uint StoragePercent(const Station *st)
{
	return st->IsOverseas() ? 0 : static_cast<uint>(static_cast<uint64_t>(st->GetTotalCargoWaiting()) * 100 / std::max<uint>(1, st->GetCargoCapacity()));
}

/** Get the lowest rating of a station, 256 if it has none. */
static uint LowestRating(const Station *st)
{
	uint lowest = 256;
	for (const GoodsEntry &ge : st->goods) {
		if (ge.HasRating()) lowest = std::min<uint>(lowest, ge.rating);
	}
	return lowest;
}

/** Describe how the rating of a cargo comes about, like the tooltip of the rating in the station window. */
static McpJson RatingParts(const Station *st, const CargoSpec *cs, const GoodsEntry &ge)
{
	auto percent = [](int rating) { return static_cast<int>(std::lround(rating * 100.0 / 255)); };
	auto part = [&](int rating, int max) { return McpJson{{"percent", percent(rating)}, {"max_percent", percent(max)}}; };

	McpJson json = {{"moves_towards_percent", percent(GetTargetRating(st, cs, &ge))}};
	int newgrf_rating = 0;
	if (cs->callback_mask.Test(CargoCallbackMask::StationRatingCalc) && GetNewGrfRating(st, cs, &ge, &newgrf_rating)) {
		json["calculated_by_newgrf"] = {{"percent", percent(newgrf_rating)}};
	} else {
		json["speed_of_last_vehicle"] = part(GetSpeedRating(&ge), 42);
		json["time_since_last_pickup"] = part(GetWaitTimeRating(cs, &ge), 130);
		json["waiting_cargo"] = part(GetWaitingCargoRating(st, &ge), 40);
	}
	json["statue"] = part(GetStatueRating(st), 26);
	json["age_of_last_vehicle"] = part(GetVehicleAgeRating(&ge), 33);
	return json;
}

/** The fields of stations in lists, and those which only a single one has. */
static const std::vector<std::string_view> STATION_FIELDS{"name", "type", "company", "facilities", "x", "y", "sector_id", "cargo", "storage", "distance"};
static const std::vector<std::string_view> STATION_DETAIL_FIELDS{"built", "town", "train_station_area", "station_tiles", "catchment_radius", "airport", "belongs_to_industry_id", "overseas", "accepts", "loading_vehicles", "industries_in_catchment"};
static const std::vector<std::string_view> STATION_BRIEF_FIELDS{"name", "x", "y", "cargo", "accepts", "distance"};

static McpJson StationBrief(const BaseStation *base)
{
	McpJson json = {
		{"id", base->index.base()},
		{"name", McpCleanText(base->GetCachedName())},
		{"type", Waypoint::IsExpected(base) ? "waypoint" : "station"},
		{"company", McpOwner(base->owner)},
		{"facilities", Facilities(base)},
	};
	McpSetTile(json, base->xy);
	SetSector(json, base->xy);
	if (!Station::IsExpected(base)) return json;

	const Station *st = Station::From(base);
	McpJson cargoes = McpJson::object();
	for (const CargoSpec *cs : _sorted_cargo_specs) {
		const GoodsEntry &ge = st->goods[cs->Index()];
		if (!ge.HasRating() && ge.CargoTotalCount() == 0) continue;
		McpJson entry = {{"waiting", ge.CargoTotalCount()}};
		if (ge.HasRating()) entry["rating_percent"] = ToPercent8(ge.rating);
		cargoes[McpText(cs->name)] = std::move(entry);
	}
	json["cargo"] = std::move(cargoes);
	if (!st->IsOverseas()) json["storage"] = {{"used", st->GetTotalCargoWaiting()}, {"capacity", st->GetCargoCapacity()}, {"percent", StoragePercent(st)}};
	return json;
}

static McpToolResult ListStations(const McpArgs &args)
{
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const std::string facility = args.Str("facility");
	const std::string kind = args.Str("kind");

	const McpNear near(args);
	const std::string sort = args.Str("sort_by", near.IsGiven() ? "distance" : "id");

	std::vector<const BaseStation *> stations;
	for (const BaseStation *st : BaseStation::Iterate()) {
		const bool waypoint = Waypoint::IsExpected(st);
		if (waypoint && !args.Bool("include_waypoints", false)) continue;
		if (!near.Contains(st->xy)) continue;
		if (kind == "overseas" && (waypoint || !Station::From(st)->IsOverseas())) continue;
		if (kind == "industry" && (waypoint || Station::From(st)->industry == nullptr)) continue;
		if (kind == "ordinary" && !waypoint && (Station::From(st)->IsOverseas() || Station::From(st)->industry != nullptr)) continue;
		if (args.Bool("full_only", false) && (waypoint || StoragePercent(Station::From(st)) < 100)) continue;
		if (company.has_value() && st->owner != *company) continue;
		if (args.Has("town_id") && (st->town == nullptr || st->town->index.base() != args.Int("town_id", 0))) continue;
		if (args.Has("sector_id") && GetTileSector(st->xy).base() != args.Int("sector_id", 0)) continue;
		if (cargo.has_value() && (waypoint || (!Station::From(st)->goods[*cargo].HasRating() && Station::From(st)->goods[*cargo].CargoTotalCount() == 0))) continue;
		if (!facility.empty()) {
			const McpJson facilities = Facilities(st);
			if (std::ranges::find(facilities, McpJson(facility)) == facilities.end()) continue;
		}
		if (!McpNameMatches(args, McpCleanText(st->GetCachedName()))) continue;
		stations.push_back(st);
	}
	if (sort == "distance") McpSort(stations, false, [&](const BaseStation *st) { return near.Distance(st->xy); });
	if (sort == "waiting") McpSort(stations, true, [&](const BaseStation *st) -> uint {
		if (!Station::IsExpected(st)) return 0;
		return cargo.has_value() ? Station::From(st)->goods[*cargo].CargoTotalCount() : Station::From(st)->GetTotalCargoWaiting();
	});
	if (sort == "storage") McpSort(stations, true, [](const BaseStation *st) { return Station::IsExpected(st) ? StoragePercent(Station::From(st)) : 0; });
	if (sort == "lowest_rating") McpSort(stations, false, [&](const BaseStation *st) -> uint {
		if (!Station::IsExpected(st)) return 256;
		if (!cargo.has_value()) return LowestRating(Station::From(st));
		const GoodsEntry &ge = Station::From(st)->goods[*cargo];
		return ge.HasRating() ? ge.rating : 256;
	});
	return McpPage(args, "stations", stations, 50, [&](const BaseStation *st) {
		McpJson json = StationBrief(st);
		near.AddDistance(json, st->xy);
		McpKeepFields(json, args, STATION_BRIEF_FIELDS);
		return json;
	});
}

/** Describe amounts by station, largest first. */
static McpJson AmountsByStation(const std::map<StationID, uint> &amounts)
{
	static constexpr size_t MAX_STATIONS = 50;

	std::vector<std::pair<StationID, uint>> sorted(amounts.begin(), amounts.end());
	std::ranges::stable_sort(sorted, std::ranges::greater{}, &std::pair<StationID, uint>::second);
	if (sorted.size() > MAX_STATIONS) sorted.resize(MAX_STATIONS);

	McpJson list = McpJson::array();
	for (const auto &[id, amount] : sorted) {
		const Station *st = Station::GetIfValid(id);
		list.push_back({{"station_id", st == nullptr ? McpJson(nullptr) : McpJson(id.base())}, {"name", st == nullptr ? std::string{"any"} : McpCleanText(st->GetCachedName())}, {"amount", amount}});
	}
	return list;
}

/** Describe an overseas station: its country, what it trades and who may use it. */
static McpJson OverseasToJson(const Station *st)
{
	const OverseasCountry &country = GetOverseasCountry(st->overseas->country);
	McpJson products = McpJson::object();
	for (OverseasProduct product : {OverseasProduct::Passengers, OverseasProduct::Mail, OverseasProduct::Cargo}) {
		const CargoType cargo = GetOverseasProductCargo(st, product);
		if (IsValidCargoType(cargo)) products[McpCargoName(cargo)] = {{"per_month", GetOverseasStationMonthlyProduction(st, product)}, {"most_it_stores", GetOverseasStationStockpileLimit(st, product)}};
	}
	McpJson json = {
		{"country", McpText(country.name)}, {"population_millions", country.population}, {"distance_km", country.distance_km}, {"paid_distance_tiles", GetOverseasStationVirtualDistance(st)},
		{"produces", McpCargoName(st->overseas->cargo)}, {"accepts", McpCargoName(st->overseas->accepted_cargo)}, {"production", std::move(products)},
		{"note", "only vehicles of the company which controls the station may use it"},
	};
	if (Company::IsValidID(_local_company) && st->owner != _local_company) {
		const StringID error = GetOverseasControlError(st, _local_company);
		json["control_by_own_company"] = {{"possible", error == STR_NULL}, {"price", McpMoney(GetOverseasControlPrice(_local_company))}};
		if (error != STR_NULL) json["control_by_own_company"]["reason"] = McpText(error);
	}
	return json;
}

static McpToolResult GetStation(const McpArgs &args)
{
	const BaseStation *base = BaseStation::GetIfValid(StationID(static_cast<uint16_t>(args.Int("id", 0))));
	if (base == nullptr) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", args.Int("id", 0))};

	McpJson json = StationBrief(base);
	json["built"] = McpDate(base->build_date);
	if (base->town != nullptr) json["town"] = {{"id", base->town->index.base()}, {"name", McpCleanText(GetString(STR_TOWN_NAME, base->town->index))}};
	if (base->train_station.tile != INVALID_TILE) json["train_station_area"] = AreaToJson(base->train_station);
	if (!Station::IsExpected(base)) {
		McpKeepFields(json, args, STATION_BRIEF_FIELDS);
		return json;
	}

	const Station *st = Station::From(base);
	json["station_tiles"] = st->station_tiles;
	json["catchment_radius"] = st->GetCatchmentRadius();
	if (st->airport.tile != INVALID_TILE) {
		json["airport"] = AreaToJson(st->airport);
		json["airport"]["name"] = McpText(st->airport.GetSpec()->name);
	}
	if (st->industry != nullptr) json["belongs_to_industry_id"] = st->industry->index.base();
	if (st->IsOverseas()) {
		json["overseas"] = OverseasToJson(st);
	}

	McpJson accepts = McpJson::array();
	for (const CargoSpec *cs : _sorted_cargo_specs) {
		const GoodsEntry &ge = st->goods[cs->Index()];
		const std::string name = McpText(cs->name);
		if (ge.status.Test(GoodsEntry::State::Acceptance)) accepts.push_back(name);

		McpJson links = McpJson::array();
		if (const LinkGraph *lg = LinkGraph::GetIfValid(ge.link_graph); lg != nullptr && ge.node != INVALID_NODE) {
			lg->IterateEdgesFromNode(ge.node, [&](NodeID, NodeID to, const LinkGraph::ConstEdge &edge) {
				const Station *other = Station::GetIfValid((*lg)[to].Station());
				if (other == nullptr) return;
				McpJson link = {{"to_station_id", other->index.base()}, {"name", McpCleanText(other->GetCachedName())}, {"capacity_per_month", lg->Monthly(edge.Capacity())}, {"usage_per_month", lg->Monthly(edge.Usage())}};
				if (edge.Capacity() != 0) link["travel_time_ticks"] = edge.TravelTime();
				links.push_back(std::move(link));
			});
		}
		if (!json["cargo"].contains(name) && links.empty()) continue;

		McpJson &entry = json["cargo"][name];
		if (ge.HasVehicleEverTriedLoading()) {
			entry["days_of_74_ticks_since_last_pickup"] = ge.time_since_pickup * STATION_RATING_TICKS / DAY_TICKS;
			entry["age_of_last_vehicle_years"] = ge.last_age;
		}
		if (ge.HasRating() && !st->IsOverseas()) entry["rating_parts"] = RatingParts(st, cs, ge);
		std::map<StationID, uint> by_origin;
		std::map<StationID, uint> by_next_hop;
		for (const auto &[next, packets] : *ge.ConstCargoList().Packets()) {
			for (const CargoPacket *cp : packets) {
				by_origin[cp->GetFirstStation()] += cp->Count();
				by_next_hop[next] += cp->Count();
			}
		}
		if (!by_origin.empty()) {
			entry["waiting_by_origin"] = AmountsByStation(by_origin);
			entry["waiting_by_next_station"] = AmountsByStation(by_next_hop);
		}
		if (!links.empty()) entry["links"] = std::move(links);
	}
	json["accepts"] = std::move(accepts);

	McpJson loading = McpJson::array();
	for (const Vehicle *v : st->loading_vehicles) loading.push_back({{"id", v->index.base()}, {"name", McpCleanText(GetString(STR_VEHICLE_NAME, v->index))}});
	json["loading_vehicles"] = std::move(loading);

	McpJson industries = McpJson::array();
	for (const Industry *i : Industry::Iterate()) {
		if (std::ranges::find(i->stations_near, st) != i->stations_near.end()) industries.push_back({{"id", i->index.base()}, {"name", McpCleanText(i->GetCachedName())}});
	}
	json["industries_in_catchment"] = std::move(industries);
	McpKeepFields(json, args, STATION_BRIEF_FIELDS);
	return json;
}

/* ---- Links between stations ---- */

/** A link between two stations. */
struct StationLink {
	CargoType cargo;     ///< Its cargo.
	const Station *from; ///< Station where it starts.
	const Station *to;   ///< Station where it ends.
	uint capacity;       ///< Capacity per month.
	uint usage;          ///< Transported amount per month.
	uint32_t time;       ///< Travel time in ticks.

	uint UsagePercent() const { return this->capacity == 0 ? 0 : static_cast<uint>(static_cast<uint64_t>(this->usage) * 100 / this->capacity); }
};

static McpToolResult ListLinks(const McpArgs &args)
{
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const std::optional<int64_t> station = args.OptInt("station_id");

	std::vector<StationLink> links;
	for (const LinkGraph *lg : LinkGraph::Iterate()) {
		if (cargo.has_value() && lg->Cargo() != *cargo) continue;
		for (NodeID node = 0; node < lg->Size(); node++) {
			const Station *from = Station::GetIfValid((*lg)[node].Station());
			if (from == nullptr) continue;
			lg->IterateEdgesFromNode(node, [&](NodeID, NodeID other, const LinkGraph::ConstEdge &edge) {
				const Station *to = Station::GetIfValid((*lg)[other].Station());
				if (to == nullptr || edge.Capacity() == 0) return;
				if (company.has_value() && from->owner != *company && to->owner != *company) return;
				if (station.has_value() && from->index.base() != *station && to->index.base() != *station) return;
				links.push_back({lg->Cargo(), from, to, lg->Monthly(edge.Capacity()), lg->Monthly(edge.Usage()), edge.TravelTime()});
			});
		}
	}

	const std::string sort = args.Str("sort_by", "usage");
	McpSort(links, args.Bool("descending", true), [&](const StationLink &link) -> uint {
		if (sort == "usage_percent") return link.UsagePercent();
		if (sort == "capacity") return link.capacity;
		if (sort == "travel_time") return link.time;
		if (sort == "distance") return DistanceManhattan(link.from->xy, link.to->xy);
		return link.usage;
	});
	return McpPage(args, "links", links, 50, [](const StationLink &link) {
		auto end = [](const Station *st) { return McpJson{{"id", st->index.base()}, {"name", McpCleanText(st->GetCachedName())}, {"company", McpOwner(st->owner)}}; };
		return McpJson{
			{"cargo", McpCargoName(link.cargo)}, {"from", end(link.from)}, {"to", end(link.to)}, {"distance", DistanceManhattan(link.from->xy, link.to->xy)},
			{"usage_per_month", link.usage}, {"capacity_per_month", link.capacity}, {"usage_percent", link.UsagePercent()}, {"travel_time_ticks", link.time},
		};
	});
}

/* ---- Site of a station ---- */

static McpToolResult CheckStationSite(const McpArgs &args)
{
	const std::string kind = args.Str("station_type");
	const int64_t x = args.Int("x", 0);
	const int64_t y = args.Int("y", 0);
	const int64_t w = args.Int("width", 1);
	const int64_t h = args.Int("height", 1);
	/* The tiles at the borders are not part of the map. */
	if (x < 1 || y < 1 || x + w >= Map::SizeX() || y + h >= Map::SizeY()) throw McpToolError{fmt::format("The area is not inside of the map, which has {} x {} tiles", Map::SizeX(), Map::SizeY())};
	const TileArea area(TileXY(static_cast<uint>(x), static_cast<uint>(y)), static_cast<uint8_t>(w), static_cast<uint8_t>(h));

	uint radius = CA_UNMODIFIED;
	if (args.Has("radius")) {
		radius = static_cast<uint>(args.Int("radius", 0));
	} else if (_settings_game.station.modified_catchment) {
		if (kind == "airport") throw McpToolError{"The catchment of airports depends on the airport, give the argument 'radius' (3 for the smallest to 10 for the largest)"};
		radius = kind == "train" ? CA_TRAIN : kind == "truck" ? CA_TRUCK : kind == "bus" ? CA_BUS : CA_DOCK;
	}

	const CargoArray produced = GetProductionAroundTiles(area.tile, area.w, area.h, radius);
	const CargoArray accepted = GetAcceptanceAroundTiles(area.tile, area.w, area.h, radius).first;
	McpJson accepts = McpJson::object();
	McpJson produces = McpJson::array();
	for (const CargoSpec *cs : _sorted_cargo_specs) {
		/* Buses only transport passengers, and trucks everything else. */
		const bool passengers = cs->classes.Test(CargoClass::Passengers);
		if ((kind == "bus" && !passengers) || (kind == "truck" && passengers)) continue;
		if (produced[cs->Index()] != 0) produces.push_back(McpText(cs->name));
		if (accepted[cs->Index()] != 0) accepts[McpText(cs->name)] = {{"eighths", accepted[cs->Index()]}, {"accepted", accepted[cs->Index()] >= 8}};
	}

	std::vector<const Industry *> found;
	uint houses = 0;
	uint obstacles = 0;
	for (TileIndex tile : TileArea(area).Expand(radius)) {
		if (IsTileType(tile, TileType::House)) houses++;
		if (!IsTileType(tile, TileType::Industry)) continue;
		const Industry *i = Industry::GetByTile(tile);
		if (i->neutral_station != nullptr && !_settings_game.station.serve_neutral_industries) continue;
		if (std::ranges::find(found, i) == found.end()) found.push_back(i);
	}
	for (TileIndex tile : area) {
		if (!IsTileType(tile, TileType::Clear) && !IsTileType(tile, TileType::Trees)) obstacles++;
	}
	McpJson industries = McpJson::array();
	for (const Industry *i : found) {
		McpJson industry = IndustryBrief(i);
		industry["stations_near"] = i->stations_near.size();
		industries.push_back(std::move(industry));
	}

	McpJson json = {
		{"area", AreaToJson(area)}, {"radius", radius}, {"produces", std::move(produces)}, {"accepts", std::move(accepts)}, {"houses_in_catchment", houses}, {"industries_in_catchment", std::move(industries)},
		{"tiles_not_free", obstacles},
	};
	SetSector(json, area.tile);
	if (const Town *town = ClosestTownFromTile(area.tile, _settings_game.economy.dist_local_authority); town != nullptr) {
		json["local_authority"] = {{"town_id", town->index.base()}, {"name", McpCleanText(GetString(STR_TOWN_NAME, town->index))}};
		if (Company::IsValidID(_local_company)) json["local_authority"]["rating_of_own_company"] = McpTownRating(town, _local_company);
	}
	if (AreSectorsEnabled() && Company::IsValidID(_local_company)) {
		bool allowed = true;
		for (TileIndex tile : area) allowed &= CompanyHasSectorRightsInArea(TileArea(tile, 1, 1), _local_company);
		json["own_company_may_build_here"] = allowed;
	}
	json["note"] = "a cargo is accepted from 8 eighths on; whether the station can really be built (slopes, permission of the town) is not checked";
	return json;
}

void McpAddPlaceTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> TOWN_SORTS{"population", "id", "distance"};
	static const std::vector<std::string_view> INDUSTRY_SORTS{"id", "distance", "production", "not_transported"};
	static const std::vector<std::string_view> STATION_SORTS{"id", "distance", "waiting", "storage", "lowest_rating"};
	static const std::vector<std::string_view> STATION_KINDS{"ordinary", "overseas", "industry"};
	static const std::vector<std::string_view> LINK_SORTS{"usage", "usage_percent", "capacity", "travel_time", "distance"};
	static const std::vector<std::string_view> SITE_KINDS{"train", "truck", "bus", "airport", "dock"};
	static const std::vector<std::string_view> FACILITIES{"train", "truck", "bus", "airport", "dock"};
	const McpParam sector{"sector_id", McpParamType::Integer, "Only those in this sector", false, {}, 0, UINT8_MAX};

	std::vector<McpParam> town_params{
		McpNameParam(),
		{"min_population", McpParamType::Integer, "Only towns with at least this many inhabitants"},
		sector,
		{"sort_by", McpParamType::String, "Order of the results, largest population first by default", false, TOWN_SORTS},
	};
	town_params.push_back(McpOwnSectorsParam());
	McpAddNearParams(town_params);
	McpAddPageParams(town_params, 50, 200);
	tools.push_back({"list_towns", "Towns", "List the towns with position, population, houses and the cargo produced and transported last month.", std::move(town_params), ListTowns});
	tools.push_back({"get_town", "Town details",
			"Get everything about one town: growth and the cargo it needs to grow, ratings of the companies, prices of what its authority offers (advertising, statue, ...), deliveries, stations near. The history of its cargo is in get_graph.",
			{McpIdParam("Id of the town, from list_towns")}, GetTown});

	std::vector<McpParam> industry_params{
		McpNameParam(),
		{"produces", McpParamType::String, "Only industries which produce this cargo (name or label, see list_cargoes)"},
		{"accepts", McpParamType::String, "Only industries which accept this cargo (name or label, see list_cargoes)"},
		{"not_served", McpParamType::Boolean, "Only industries which produce cargo, but from which nothing was transported last month"},
		sector,
	};
	industry_params.push_back({"min_production", McpParamType::Integer, "Only industries which produced at least this much last month, of the cargo in 'produces' or of all cargoes"});
	industry_params.push_back({"sort_by", McpParamType::String, "Order of the results: production and not_transported (amount left over last month) with the largest first, distance with the closest first", false, INDUSTRY_SORTS});
	industry_params.push_back(McpOwnSectorsParam());
	McpAddNearParams(industry_params);
	McpAddPageParams(industry_params, 50, 200);
	tools.push_back({"list_industries", "Industries", "List the industries (mines, factories, power stations, ...) with position and the cargo they produce and accept.", std::move(industry_params), ListIndustries});
	std::vector<McpParam> industry_detail_params{McpIdParam("Id of the industry, from list_industries")};
	McpAddFieldParams(industry_detail_params, INDUSTRY_DETAIL_FIELDS, INDUSTRY_BRIEF_FIELDS);
	tools.push_back({"get_industry", "Industry details",
			"Get everything about one industry: production, transported cargo, last deliveries, production level, stations near, and for each accepted cargo the stockpile, how it changes in a month, when it is full and refuses more, and the tiles which accept it. "
			"months_until_full is null when the stockpile does not grow or has no limit. The history of its cargo is in get_graph.",
			std::move(industry_detail_params), GetIndustry});

	std::vector<McpParam> station_params{
		McpCompanyParam("Only stations of this company"),
		McpNameParam(),
		McpCargoParam("Only stations with a rating for or with waiting units of this cargo"),
		{"facility", McpParamType::String, "Only stations with this facility", false, FACILITIES},
		{"town_id", McpParamType::Integer, "Only stations which belong to this town", false, {}, 0, UINT16_MAX},
		sector,
		{"include_waypoints", McpParamType::Boolean, "Also list waypoints and buoys"},
	};
	station_params.push_back({"kind", McpParamType::String, "Only overseas stations (trade with a country), only stations which belong to an industry (such as oil rigs), or only the others", false, STATION_KINDS});
	station_params.push_back({"full_only", McpParamType::Boolean, "Only stations whose storage is full; those reject new cargo and lose rating"});
	station_params.push_back({"sort_by", McpParamType::String, "Order of the results: waiting (amount of the cargo in 'cargo' or of all) and storage (part in use) with the largest first, lowest_rating with the worst first", false, STATION_SORTS});
	McpAddNearParams(station_params);
	McpAddPageParams(station_params, 50, 200);
	McpAddFieldParams(station_params, STATION_FIELDS, STATION_BRIEF_FIELDS);
	tools.push_back({"list_stations", "Stations", "List the stations with position, facilities, waiting cargo, ratings and how full the storage is. The storage is shared by all cargoes; a full station rejects new cargo and loses rating.", std::move(station_params), ListStations});
	std::vector<std::string_view> station_fields = STATION_FIELDS;
	std::erase(station_fields, "distance");
	station_fields.insert(station_fields.end(), STATION_DETAIL_FIELDS.begin(), STATION_DETAIL_FIELDS.end());
	std::vector<McpParam> station_detail_params{McpIdParam("Id of the station, from list_stations")};
	McpAddFieldParams(station_detail_params, station_fields, STATION_BRIEF_FIELDS);
	tools.push_back({"get_station", "Station details",
			"Get everything about one station: accepted cargo, ratings and what they consist of, waiting cargo by origin and next station, links to other stations with their capacity and usage, loading vehicles, industries in the catchment area. The history of its waiting cargo is in get_graph.",
			std::move(station_detail_params), GetStation});

	std::vector<McpParam> link_params{
		McpCompanyParam("Only links from or to stations of this company"),
		McpCargoParam("Only links of this cargo"),
		{"station_id", McpParamType::Integer, "Only links from or to this station", false, {}, 0, UINT16_MAX},
		{"sort_by", McpParamType::String, "Order of the results, by usage by default. usage_percent finds overloaded and empty connections", false, LINK_SORTS},
		{"descending", McpParamType::Boolean, "Largest value first, true by default"},
	};
	McpAddPageParams(link_params, 50, 200);
	tools.push_back({"list_links", "Links between stations",
			"List the connections on which vehicles transport cargo between stations, with the amount, the capacity and the travel time, for the whole map. Each direction is a link of its own. Find the busiest, the overloaded or the empty ones with sort_by.",
			std::move(link_params), ListLinks});

	tools.push_back({"check_station_site", "Site of a station",
			"Tell what a station at a place would get and accept, before it is built: the cargoes in its catchment, houses, industries with their production, local authority and building rights.",
			{
				{"x", McpParamType::Integer, "Tile of the north corner of the station", true, {}, 0, 1 << 20},
				{"y", McpParamType::Integer, "Tile of the north corner of the station", true, {}, 0, 1 << 20},
				{"width", McpParamType::Integer, "Tiles along x, 1 by default", false, {}, 1, 64},
				{"height", McpParamType::Integer, "Tiles along y, 1 by default", false, {}, 1, 64},
				{"station_type", McpParamType::String, "Type of the station, it sets the size of the catchment", true, SITE_KINDS},
				{"radius", McpParamType::Integer, "Catchment in tiles, if it is not that of the type", false, {}, 0, MAX_CATCHMENT},
			}, CheckStationSite});
}
