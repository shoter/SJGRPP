/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_place.cpp Tools of the MCP server about towns, industries and stations. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "cargotype.h"
#include "company_base.h"
#include "date_func.h"
#include "industry.h"
#include "map_func.h"
#include "newgrf_airport.h"
#include "overseas.h"
#include "sector_func.h"
#include "station_base.h"
#include "strings_func.h"
#include "tilearea_type.h"
#include "town.h"
#include "vehicle_base.h"
#include "waypoint_base.h"
#include "linkgraph/linkgraph.h"

#include "table/strings.h"

#include <algorithm>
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
	std::vector<const Town *> towns;
	for (const Town *t : Town::Iterate()) {
		if (args.Has("min_population") && t->cache.population < args.Int("min_population", 0)) continue;
		if (args.Has("sector_id") && GetTileSector(t->xy).base() != args.Int("sector_id", 0)) continue;
		if (!McpNameMatches(args, McpCleanText(GetString(STR_TOWN_NAME, t->index)))) continue;
		towns.push_back(t);
	}
	if (args.Str("sort_by", "population") == "population") {
		std::ranges::stable_sort(towns, std::ranges::greater{}, [](const Town *t) { return t->cache.population; });
	}
	return McpPage(args, "towns", towns, 50, TownBrief);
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
		McpJson rating = {{"company", c->index.base()}, {"rating", t->ratings[c->index]}};
		if (t->statues.Test(c->index)) rating["statue"] = true;
		if (t->unwanted[c->index] != 0) rating["unwanted_months"] = t->unwanted[c->index];
		ratings.push_back(std::move(rating));
	}
	json["company_ratings"] = {{"scale", "-1000 (appalling) to 1000 (outstanding)"}, {"ratings", std::move(ratings)}};
	if (t->exclusivity != CompanyID::Invalid()) json["exclusive_rights"] = {{"company", McpOwner(t->exclusivity)}, {"months_left", t->exclusive_counter}};
	json["stations_near"] = StationsNear(t->stations_near);
	if (!t->text.empty()) json["text"] = McpCleanText(t->text.GetDecodedString());
	return json;
}

/* ---- Industries ---- */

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

	std::vector<const Industry *> industries;
	for (const Industry *i : Industry::Iterate()) {
		if (produces.has_value() && !i->IsCargoProduced(*produces)) continue;
		if (accepts.has_value() && !i->IsCargoAccepted(*accepts)) continue;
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
	return McpPage(args, "industries", industries, 50, IndustryBrief);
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
		if (IsValidCargoType(a.cargo)) json["accepts"][McpCargoName(a.cargo)]["days_since_last_delivery"] = a.last_accepted == EconTime::Date{} ? McpJson(nullptr) : McpJson((EconTime::CurDate() - a.last_accepted).base());
	}
	if (i->neutral_station != nullptr) json["own_station_id"] = i->neutral_station->index.base();
	if (i->exclusive_supplier < MAX_COMPANIES) json["only_supplied_by_company"] = McpOwner(i->exclusive_supplier);
	if (i->exclusive_consumer < MAX_COMPANIES) json["only_served_by_company"] = McpOwner(i->exclusive_consumer);
	json["stations_near"] = StationsNear(i->stations_near);
	if (!i->text.empty()) json["text"] = McpCleanText(i->text.GetDecodedString());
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
	return json;
}

static McpToolResult ListStations(const McpArgs &args)
{
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const std::string facility = args.Str("facility");

	std::vector<const BaseStation *> stations;
	for (const BaseStation *st : BaseStation::Iterate()) {
		const bool waypoint = Waypoint::IsExpected(st);
		if (waypoint && !args.Bool("include_waypoints", false)) continue;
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
	return McpPage(args, "stations", stations, 50, StationBrief);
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

static McpToolResult GetStation(const McpArgs &args)
{
	const BaseStation *base = BaseStation::GetIfValid(StationID(static_cast<uint16_t>(args.Int("id", 0))));
	if (base == nullptr) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", args.Int("id", 0))};

	McpJson json = StationBrief(base);
	json["built"] = McpDate(base->build_date);
	if (base->town != nullptr) json["town"] = {{"id", base->town->index.base()}, {"name", McpCleanText(GetString(STR_TOWN_NAME, base->town->index))}};
	if (base->train_station.tile != INVALID_TILE) json["train_station_area"] = AreaToJson(base->train_station);
	if (!Station::IsExpected(base)) return json;

	const Station *st = Station::From(base);
	json["station_tiles"] = st->station_tiles;
	json["catchment_radius"] = st->GetCatchmentRadius();
	if (st->airport.tile != INVALID_TILE) {
		json["airport"] = AreaToJson(st->airport);
		json["airport"]["name"] = McpText(st->airport.GetSpec()->name);
	}
	if (st->industry != nullptr) json["belongs_to_industry_id"] = st->industry->index.base();
	if (st->IsOverseas()) {
		const OverseasCountry &country = GetOverseasCountry(st->overseas->country);
		json["overseas"] = {{"country", McpText(country.name)}, {"distance_km", country.distance_km}, {"paid_distance_tiles", GetOverseasStationVirtualDistance(st)},
				{"produces", McpCargoName(st->overseas->cargo)}, {"accepts", McpCargoName(st->overseas->accepted_cargo)}};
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
			entry["days_since_last_pickup"] = ge.time_since_pickup * STATION_RATING_TICKS / DAY_TICKS;
			entry["age_of_last_vehicle_years"] = ge.last_age;
		}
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
	return json;
}

void McpAddPlaceTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> TOWN_SORTS{"population", "id"};
	static const std::vector<std::string_view> FACILITIES{"train", "truck", "bus", "airport", "dock"};
	const McpParam sector{"sector_id", McpParamType::Integer, "Only those in this sector", false, {}, 0, UINT8_MAX};

	std::vector<McpParam> town_params{
		McpNameParam(),
		{"min_population", McpParamType::Integer, "Only towns with at least this many inhabitants"},
		sector,
		{"sort_by", McpParamType::String, "Order of the results, largest population first by default", false, TOWN_SORTS},
	};
	McpAddPageParams(town_params, 50, 200);
	tools.push_back({"list_towns", "Towns", "List the towns with position, population, houses and the cargo produced and transported last month.", std::move(town_params), ListTowns});
	tools.push_back({"get_town", "Town details",
			"Get everything about one town: growth and the cargo it needs to grow, ratings of the companies, deliveries, stations near. The history of its cargo is in get_graph.",
			{McpIdParam("Id of the town, from list_towns")}, GetTown});

	std::vector<McpParam> industry_params{
		McpNameParam(),
		{"produces", McpParamType::String, "Only industries which produce this cargo (name or label, see list_cargoes)"},
		{"accepts", McpParamType::String, "Only industries which accept this cargo (name or label, see list_cargoes)"},
		{"not_served", McpParamType::Boolean, "Only industries which produce cargo, but from which nothing was transported last month"},
		sector,
	};
	McpAddPageParams(industry_params, 50, 200);
	tools.push_back({"list_industries", "Industries", "List the industries (mines, factories, power stations, ...) with position and the cargo they produce and accept.", std::move(industry_params), ListIndustries});
	tools.push_back({"get_industry", "Industry details",
			"Get everything about one industry: production, transported cargo, stockpiles, last deliveries, production level, stations near. The history of its cargo is in get_graph.",
			{McpIdParam("Id of the industry, from list_industries")}, GetIndustry});

	std::vector<McpParam> station_params{
		McpCompanyParam("Only stations of this company"),
		McpNameParam(),
		McpCargoParam("Only stations with a rating for or with waiting units of this cargo"),
		{"facility", McpParamType::String, "Only stations with this facility", false, FACILITIES},
		{"town_id", McpParamType::Integer, "Only stations which belong to this town", false, {}, 0, UINT16_MAX},
		sector,
		{"include_waypoints", McpParamType::Boolean, "Also list waypoints and buoys"},
	};
	McpAddPageParams(station_params, 50, 200);
	tools.push_back({"list_stations", "Stations", "List the stations with position, facilities, waiting cargo and ratings.", std::move(station_params), ListStations});
	tools.push_back({"get_station", "Station details",
			"Get everything about one station: accepted cargo, waiting cargo by origin and next station, links to other stations with their capacity and usage, loading vehicles, industries in the catchment area. The history of its waiting cargo is in get_graph.",
			{McpIdParam("Id of the station, from list_stations")}, GetStation});
}
