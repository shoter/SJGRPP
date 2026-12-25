/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_engine.cpp The tool of the MCP server which tells everything about one vehicle model, also when it is not on sale. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "company_base.h"
#include "company_func.h"
#include "depot_base.h"
#include "depot_map.h"
#include "engine_base.h"
#include "engine_func.h"
#include "map_func.h"
#include "newgrf_config.h"
#include "rail.h"
#include "road.h"
#include "settings_type.h"
#include "station_base.h"
#include "timer/timer_game_calendar.h"

#include "table/strings.h"

#include "safeguards.h"

/** Get a date, or null if there is none. */
static McpJson OptionalDate(std::optional<CalTime::Date> date)
{
	if (!date.has_value()) return nullptr;
	return McpDate(*date);
}

/** Whether the tracks for a model are available to a company. */
static bool HasTracksFor(const Engine *e, const Company *c)
{
	if (e->type == VehicleType::Train) return GetAllCompatibleRailTypes(e->VehInfo<RailVehicleInfo>().railtypes).Any(c->avail_railtypes);
	if (e->type == VehicleType::Road) return GetRoadTypeInfo(e->VehInfo<RoadVehicleInfo>().roadtype)->powered_roadtypes.Any(c->avail_roadtypes);
	return true;
}

/** Tell whether and when a model can be bought. */
static McpJson Availability(const Engine *e)
{
	const Company *own = Company::GetIfValid(_local_company);
	const std::optional<CalTime::Date> sale = GetExpectedGeneralSaleDate(e);
	const bool own_can_buy = own != nullptr && IsEngineBuildable(e->index, e->type, own->index) && !IsVehicleTypeDisabled(e->type, false);

	std::string_view state = "on_sale";
	std::string reason;
	if (IsVehicleTypeDisabled(e->type, false)) {
		state = "not_buildable";
		reason = "The settings of the game do not allow vehicles of this type";
	} else if (!e->flags.Test(EngineFlag::Available)) {
		if (e->company_avail.Any() || e->flags.Test(EngineFlag::ExclusivePreview)) {
			state = "preview";
			if (own_can_buy) {
				reason = "The company accepted the exclusive preview and can buy it before the others";
			} else if (own != nullptr && e->preview_company == own->index) {
				reason = "The company is offered an exclusive preview now, the player can accept it in the game";
			} else {
				reason = "One company at a time is offered an exclusive preview, the others have to wait for the general sale";
			}
		} else {
			state = "not_yet";
			if (!sale.has_value()) reason = "It will never be on sale, as the settings of the game stop the introduction of new models before";
		}
	} else if (e->company_avail.None()) {
		const int months = GetEngineSaleMonths(e);
		if (GetEngineSaleAge(e) >= months) {
			state = "retired";
			reason = months > 0 ? fmt::format("Its time on the market is over: models expire in this game, and all companies could buy this one for about {}", months < 24 ? fmt::format("{} months", months) : fmt::format("{} years", (months + 6) / 12)) :
					"It was never sold: models expire in this game, and its NewGRF retires this one before its introduction";
		} else {
			state = "not_buildable";
			reason = "It was taken off the market before its time, for example by a script of the game";
		}
	} else if (own != nullptr && !own_can_buy) {
		state = "not_buildable";
		reason = HasTracksFor(e, own) ? "Other companies can buy it, but the own one was forbidden to" : "The company cannot build the tracks or roads it needs yet";
	}

	McpJson json = {
		{"state", state},
		{"introduced", McpDate(e->intro_date)},
		{"general_sale_expected", OptionalDate(sale)},
		{"retires_expected", state == "retired" ? McpJson(nullptr) : OptionalDate(GetExpectedRetireDate(e))},
		{"own_company_can_buy", own_can_buy},
	};
	if (!reason.empty()) json["reason"] = std::move(reason);
	return json;
}

/** Get the names of the rail, road or tram types on which a model can drive by its own power. */
static McpJson CompatibleTracks(const Engine *e)
{
	McpJson list = McpJson::array();
	if (e->type == VehicleType::Train) {
		const RailTypes types = e->VehInfo<RailVehicleInfo>().railtypes;
		for (RailType rt : EnumRange(RAILTYPE_END)) {
			if (HasPowerOnRail(types, rt)) list.push_back(McpText(GetRailTypeInfo(rt)->strings.name));
		}
	} else if (e->type == VehicleType::Road) {
		const RoadTypes types = GetRoadTypeInfo(e->VehInfo<RoadVehicleInfo>().roadtype)->powered_roadtypes;
		for (RoadType rt : EnumRange(ROADTYPE_END)) {
			if (types.Test(rt)) list.push_back(McpText(GetRoadTypeInfo(rt)->strings.name));
		}
	}
	return list;
}

/** What a test found out. */
struct EngineTest {
	std::vector<std::vector<McpRefitVariant>> variants; ///< The variants for each cargo, empty if the test was not possible.
	std::string note;                                   ///< Why it was not possible.
};

/** Build a model for a moment, in the depot of the arguments or in whatever depot of the company that is possible. */
static EngineTest TestEngine(const McpArgs &args, const Engine *e, const std::vector<CargoType> &cargoes)
{
	EngineTest test;
	const bool chosen = args.Has("depot_x") || args.Has("depot_y");
	if (!Company::IsValidID(_local_company)) {
		if (chosen) throw McpToolError{"The player has no company, so there is no depot in which a vehicle could be tested"};
		test.note = "The refits, lengths and costs of a model are measured with a vehicle in a depot, and the player has no company";
		return test;
	}

	std::string error;
	auto attempt = [&](TileIndex tile) {
		CommandCost cost = McpTestEngine(e, cargoes, tile, test.variants);
		if (cost.Succeeded()) return true;
		test.variants.clear();
		if (error.empty()) error = McpFailureText(cost);
		return false;
	};

	if (chosen) {
		const TileIndex tile = McpDepotArg(args, e->type, McpEngineName(e->index));
		if (!attempt(tile)) throw McpToolError{fmt::format("'{}' cannot be built at ({}, {}): {}", McpEngineName(e->index), TileX(tile), TileY(tile), error)};
		return test;
	}

	if (e->type == VehicleType::Aircraft) {
		for (const Station *st : Station::Iterate()) {
			if (st->owner != _local_company || !st->facilities.Test(StationFacility::Airport)) continue;
			for (uint i = 0; i < st->airport.GetNumHangars(); i++) {
				if (attempt(st->airport.GetHangarTile(i))) return test;
			}
		}
	} else {
		for (const Depot *d : Depot::Iterate()) {
			if (!IsDepotTile(d->xy) || !IsTileOwner(d->xy, _local_company) || GetDepotVehicleType(d->xy) != e->type) continue;
			if (attempt(d->xy)) return test;
		}
	}
	test.note = "The refits, lengths and costs of a model are measured with a vehicle in a depot, and the company has no depot or hangar for this one";
	if (!error.empty()) test.note += fmt::format(" (in the first one of this type: {})", error);
	test.note += "; build one to know them. The capacities are those of the purchase window, purchase_text may tell of others";
	return test;
}

/**
 * Describe a variant.
 * @param one_cargo Whether the client asked for one cargo; only then the weight of the cargo is told, as it is another one for each.
 */
static McpJson VariantToJson(const McpRefitVariant &variant, const Engine *e, bool one_cargo)
{
	McpJson json = {
		{"subtype", variant.subtype},
		{"text", variant.text.empty() ? McpJson(nullptr) : McpJson(variant.text)},
		{"capacity", variant.capacity},
		{"length_tiles", variant.length == 0 ? McpJson(nullptr) : McpJson(static_cast<double>(variant.length) / TILE_SIZE)},
		{"running_cost_per_year", variant.running_cost.has_value() ? McpJson(McpMoney(*variant.running_cost)) : McpJson(nullptr)},
		{"refit_cost", McpMoney(variant.cost)},
	};
	if (e->IsGroundVehicle()) {
		json["weight_empty_t"] = variant.weight;
		if (one_cargo) json["weight_loaded_t"] = variant.weight + variant.cargo_weight;
		if (variant.power != 0) {
			json["power_hp"] = variant.power;
			json["tractive_effort_kn"] = variant.tractive_effort / 1000;
		}
	}
	if (variant.loading_speed != 0) json["loading_speed"] = variant.loading_speed;
	if (variant.cargo_age_period.has_value() && *variant.cargo_age_period != CARGO_AGING_TICKS) json["cargo_aging_period"] = *variant.cargo_age_period;
	if (variant.is_default) json["default"] = true;
	return json;
}

static McpToolResult GetEngine(const McpArgs &args)
{
	const EngineID engine(static_cast<uint16_t>(args.Int("engine_id", 0)));
	const Engine *e = Engine::GetIfValid(engine);
	if (e == nullptr || !e->IsEnabled() || e->type >= VehicleType::CompanyEnd) throw McpToolError{fmt::format("There is no model with id {} in this game, use list_engines", engine.base())};

	const std::optional<CargoType> asked = McpCargoArg(args);
	std::vector<CargoType> cargoes;
	if (asked.has_value()) {
		if (McpEngineCapacity(e, *asked) == 0) throw McpToolError{fmt::format("'{}' cannot carry {}, also not after a refit", McpEngineName(engine), McpCargoName(*asked))};
		cargoes.push_back(*asked);
	} else {
		/* The own cargo comes first. */
		const CargoType own = e->GetDefaultCargoType();
		if (own != INVALID_CARGO && McpEngineCapacity(e, own) != 0) cargoes.push_back(own);
		for (CargoType cargo : e->info.refit_mask) {
			if (cargo != own && McpEngineCapacity(e, cargo) != 0) cargoes.push_back(cargo);
		}
		/* Something without cargo, such as a locomotive, also has a length and costs. */
		if (cargoes.empty()) cargoes.push_back(INVALID_CARGO);
	}

	McpJson json = McpEngineToJson(e, asked);
	json["purchase_text"] = McpPurchaseText(engine).empty() ? McpJson(nullptr) : McpJson(McpPurchaseText(engine));
	json["availability"] = Availability(e);

	const EngineTest test = TestEngine(args, e, cargoes);
	const bool tested = !test.variants.empty();

	/* Cargoes with the same variants are one entry. */
	std::vector<std::pair<CargoTypes, McpJson>> groups;
	bool several = false;
	for (size_t i = 0; i < cargoes.size(); i++) {
		McpJson variants = McpJson::array();
		if (tested) {
			for (const McpRefitVariant &variant : test.variants[i]) {
				/* Some trucks have bodies for certain cargoes, with which they carry nothing of the others. */
				if (variant.capacity == 0 && !variant.is_default) continue;
				variants.push_back(VariantToJson(variant, e, asked.has_value()));
			}
		} else {
			variants.push_back({{"subtype", 0}, {"text", nullptr}, {"capacity", cargoes[i] == INVALID_CARGO ? 0 : McpEngineCapacity(e, cargoes[i])}, {"length_tiles", nullptr},
					{"running_cost_per_year", nullptr}, {"refit_cost", nullptr}, {"default", true}});
		}
		several |= variants.size() > 1;
		auto it = std::ranges::find(groups, variants, &std::pair<CargoTypes, McpJson>::second);
		if (it == groups.end()) it = groups.insert(groups.end(), {CargoTypes{}, std::move(variants)});
		if (cargoes[i] != INVALID_CARGO) it->first.Set(cargoes[i]);
	}
	if (tested && !asked.has_value()) json["has_refit_variants"] = several;

	McpJson options = McpJson::array();
	for (auto &[group, variants] : groups) options.push_back({{"cargoes", McpCargoNames(group)}, {"variants", std::move(variants)}});
	json["refit_options"] = std::move(options);
	json["refit_source"] = tested ? "test_build" : "grf_text";
	if (!tested) json["note"] = test.note;

	json["reliability_decay_percent_per_day"] = std::round(static_cast<double>((e->reliability_spd_dec << 5) >> (5 - _settings_game.difficulty.reliability_decay_speed)) * 100'000 / 65'536) / 1000;
	if (e->IsGroundVehicle()) json["drives_on"] = CompatibleTracks(e);
	if (const GRFConfig *grf = GetGRFConfig(e->GetGRFID()); grf != nullptr) json["newgrf"] = McpCleanText(grf->GetName());
	if (const Engine *parent = Engine::GetIfValid(e->info.variant_id); parent != nullptr) json["variant_of"] = {{"id", parent->index.base()}, {"name", McpEngineName(parent->index)}};
	return json;
}

void McpAddEngineTools(std::vector<McpToolDef> &tools)
{
	tools.push_back({"get_engine", "Vehicle model",
			"Get everything about one vehicle model before buying it, also when it is not on sale yet or any more: the fields of list_engines, whether and when it can be bought, and all refits with capacity, length, running costs while driving, weight and power. "
			"Some models have several refits for the same cargo, such as trams with 4, 9 or 15 wagons: choose with 'refit_capacity' or 'refit_subtype' in buy_vehicles. "
			"refit_source is 'test_build' when the game measured this with a vehicle which is only there for a moment and costs nothing; that needs a suitable depot of the company. Otherwise it is 'grf_text', and only purchase_text and the capacity of the purchase window are known. "
			"'introduced' is when companies are offered previews; all can buy it from general_sale_expected. loading_speed is the cargo loaded in each step. cargo_aging_period is only given when it is not the usual 185: with more, the cargo loses value slower, and 0 is never. refit_cost is that of a new vehicle. Refits with which it could carry nothing are left out.",
			{
				{"engine_id", McpParamType::Integer, "Id of the model, from list_engines", true, {}, 0, UINT16_MAX},
				McpCargoParam("Only the refits for this cargo, then also with the weight of a full vehicle; all cargoes by default"),
				McpCoordinateParam("depot_x", "Tile of the depot or hangar for the test, a suitable one of the company by default", false),
				McpCoordinateParam("depot_y", "See depot_x", false),
			}, GetEngine});
}
