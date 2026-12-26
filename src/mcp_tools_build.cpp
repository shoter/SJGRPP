/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_build.cpp Tools of the MCP server which change the game: buying vehicles, building, land and the loan. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "mcp_tools_internal.h"
#include "airport.h"
#include "company_base.h"
#include "company_func.h"
#include "depot_map.h"
#include "engine_base.h"
#include "engine_func.h"
#include "landscape_cmd.h"
#include "map_func.h"
#include "misc_cmd.h"
#include "newgrf_airport.h"
#include "newgrf_roadstop.h"
#include "newgrf_station.h"
#include "object_cmd.h"
#include "object_map.h"
#include "object_type.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_map.h"
#include "road.h"
#include "road_cmd.h"
#include "road_func.h"
#include "road_map.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_cmd.h"
#include "station_map.h"
#include "string_func.h"
#include "strings_func.h"
#include "terraform_cmd.h"
#include "tilearea_type.h"
#include "used_vehicle.h"
#include "vehicle_base.h"
#include "vehicle_cmd.h"
#include "water_cmd.h"

#include "table/strings.h"

#include <array>
#include <memory>

#include "safeguards.h"

const std::vector<std::string_view> MCP_DIRECTIONS{"north-east", "south-east", "south-west", "north-west"}; ///< In the order of #DiagDirection.
static const std::vector<std::string_view> AXES{"x", "y"};                                                  ///< In the order of #Axis.
const std::vector<std::string_view> MCP_TRACKS{"x", "y", "upper", "lower", "left", "right"};                ///< In the order of #Track.

static constexpr int64_t MAX_ACTION_TILES = 128 * 128; ///< Largest area for one call.

/* ---- Arguments ---- */

/** Get the number of a value in the list of allowed values. */
size_t McpIndexOf(const std::vector<std::string_view> &values, const std::string &value)
{
	return std::ranges::find(values, value) - values.begin();
}

TileIndex McpTileArg(const McpArgs &args, const char *name_x, const char *name_y)
{
	const int64_t x = args.Int(name_x, 0);
	const int64_t y = args.Int(name_y, 0);
	if (x >= Map::SizeX() || y >= Map::SizeY()) throw McpToolError{fmt::format("Tile ({}, {}) is outside of the map, which has {} x {} tiles", x, y, Map::SizeX(), Map::SizeY())};
	const TileIndex tile = TileXY(static_cast<uint>(x), static_cast<uint>(y));
	if (!IsValidTile(tile)) throw McpToolError{fmt::format("Tile ({}, {}) is at the edge of the map, where nothing can be built", x, y)};
	return tile;
}

TileIndex McpTileArg(const McpArgs &args)
{
	return McpTileArg(args, "x", "y");
}

/** Get the other end of a line or the other corner of an area: the first tile when it is not given. */
TileIndex McpEndTileArg(const McpArgs &args)
{
	if (args.Has("to_x") != args.Has("to_y")) throw McpToolError{"Give both 'to_x' and 'to_y', or none of them for a single tile"};
	return args.Has("to_x") ? McpTileArg(args, "to_x", "to_y") : McpTileArg(args);
}

/** Check that an area is not too large. */
TileArea McpActionAreaArg(TileIndex start, TileIndex end)
{
	const TileArea area(start, end);
	if (static_cast<int64_t>(area.w) * area.h > MAX_ACTION_TILES) throw McpToolError{fmt::format("The area has {} tiles, at most {} are possible in one call", static_cast<int64_t>(area.w) * area.h, MAX_ACTION_TILES)};
	return area;
}

static DiagDirection DirectionArg(const McpArgs &args)
{
	return static_cast<DiagDirection>(McpIndexOf(MCP_DIRECTIONS, args.Str("direction")));
}

/**
 * Find a rail or road type by name or label.
 * Without a name, take the one of which the company has the most, or else the first one of the build menu.
 * @param key Name of the argument.
 * @param sorted The types, in the order of the build menu.
 * @param available Function which tells whether the company can build a type.
 * @param get_info Function which gets the description of a type.
 * @param built Function which gets how much the company has of a type.
 */
template <typename T, typename Favail, typename Finfo, typename Fbuilt>
static T FindTrackType(const McpArgs &args, const char *key, const std::vector<T> &sorted, Favail available, Finfo get_info, Fbuilt built)
{
	const std::string name = args.Str(key);
	std::optional<T> best;
	std::string names;
	for (T type : sorted) {
		if (!available(type)) continue;
		const std::string type_name = McpText(get_info(type)->strings.name);
		if (!name.empty() && (StrEqualsIgnoreCase(type_name, name) || StrEqualsIgnoreCase(get_info(type)->label.AsString(), name))) return type;
		names += (names.empty() ? "" : ", ") + type_name;
		if (!best.has_value() || built(type) > built(*best)) best = type;
	}
	if (!name.empty()) throw McpToolError{fmt::format("The company cannot build '{}', it can build: {}", name, names.empty() ? "nothing" : names)};
	if (!best.has_value()) throw McpToolError{"The company cannot build anything of this kind yet"};
	return *best;
}

RailType McpRailTypeArg(const McpArgs &args)
{
	const Company *c = Company::Get(_local_company);
	return FindTrackType(args, "rail_type", _sorted_railtypes, [](RailType rt) { return HasRailTypeAvail(_local_company, rt); },
			[](RailType rt) { return GetRailTypeInfo(rt); }, [c](RailType rt) { return c->infrastructure.rail[rt]; });
}

/** Get the road or tram type. Tram types have to be asked for by name. */
RoadType McpRoadTypeArg(const McpArgs &args)
{
	const Company *c = Company::Get(_local_company);
	const bool named = args.Has("road_type");
	return FindTrackType(args, "road_type", _sorted_roadtypes, [named](RoadType rt) { return HasRoadTypeAvail(_local_company, rt) && (named || RoadTypeIsRoad(rt)); },
			[](RoadType rt) { return GetRoadTypeInfo(rt); }, [c](RoadType rt) { return c->infrastructure.road[rt]; });
}

McpJoinArg::McpJoinArg(const McpArgs &args)
{
	if (args.Has("join_station_id")) {
		if (args.Bool("separate_station", false)) throw McpToolError{"Give either 'join_station_id' or 'separate_station'"};
		this->station = StationID(static_cast<uint16_t>(args.Int("join_station_id", 0)));
		const Station *st = Station::GetIfValid(this->station);
		if (st == nullptr || st->owner != _local_company) throw McpToolError{fmt::format("The company has no station with id {}, use list_stations", args.Int("join_station_id", 0))};
		this->adjacent = true;
	} else if (args.Bool("separate_station", false)) {
		this->station = NEW_STATION;
		this->adjacent = true;
	}
}

/** Get the depot in which a vehicle is bought. */
TileIndex McpDepotArg(const McpArgs &args, VehicleType vehicle_type, const std::string &name)
{
	const TileIndex tile = McpTileArg(args, "depot_x", "depot_y");
	if (!IsDepotTile(tile)) throw McpToolError{fmt::format("There is no depot or hangar at ({}, {}); build_depot builds one, and build_airport tells where the hangars of an airport are", TileX(tile), TileY(tile))};
	if (const VehicleType type = GetDepotVehicleType(tile); type != vehicle_type) {
		throw McpToolError{fmt::format("The depot at ({}, {}) is for vehicles of the type '{}', but '{}' is of the type '{}'", TileX(tile), TileY(tile), McpVehicleTypeName(type), name, McpVehicleTypeName(vehicle_type))};
	}
	return tile;
}

/** Get the cargo to refit a new vehicle to. */
static CargoType RefitArg(const McpArgs &args, const Engine *e)
{
	const std::optional<CargoType> cargo = McpCargoArg(args);
	if (!cargo.has_value() || *cargo == e->GetDefaultCargoType()) return INVALID_CARGO;
	if (McpEngineCapacity(e, *cargo) == 0) throw McpToolError{fmt::format("'{}' cannot carry {}", McpEngineName(e->index), McpCargoName(*cargo))};
	return *cargo;
}

/**
 * Get a name for something in the game.
 * @param max_length_chars Maximum length of such names, including the end.
 */
std::string McpNewNameArg(const McpArgs &args, uint max_length_chars, const char *key)
{
	std::string name = StrMakeValid(args.Str(key));
	if (Utf8StringLength(name) >= max_length_chars) throw McpToolError{fmt::format("The name can have at most {} characters", max_length_chars - 1)};
	return name;
}

/* ---- Results ---- */

/** Describe the station which is now in an area. */
void McpDescribeStation(McpJson &json, const TileArea &area)
{
	for (TileIndex tile : area) {
		if (!IsTileType(tile, TileType::Station)) continue;
		const Station *st = Station::GetIfValid(GetStationIndex(tile));
		if (st == nullptr || st->owner != _local_company) continue;
		json["station_id"] = st->index.base();
		json["station"] = McpCleanText(st->GetCachedName());
		return;
	}
}

/** Add the design of what was built on a tile, as it is there now. */
void McpAddBuiltDesign(McpJson &json, TileIndex tile)
{
	if (!IsTileType(tile, TileType::Station)) return;
	McpJson look;
	McpAddStationDesign(look, tile);
	if (look.contains("design")) json["design"] = look["design"];
}

/** Add the ids of the vehicles which were bought. */
void McpDescribeNewVehicles(McpJson &json, const std::vector<CommandCost> &results)
{
	McpJson ids = McpJson::array();
	for (const CommandCost &result : results) {
		if (const auto id = result.GetResultData<VehicleID>(); id.has_value()) ids.push_back(id->base());
	}
	json["vehicle_ids"] = std::move(ids);
	json["note"] = "The vehicles are stopped in the depot and have no orders: use add_orders, then start_stop_vehicles";
}

/**
 * Connect a depot or a stop with the road in front of it, as the game does when a player builds one.
 * Does nothing when there is no road, or when it is already connected.
 */
static void AddRoadConnection(McpGameAction &action, TileIndex tile, DiagDirection dir, RoadType rt)
{
	const TileIndex front = tile + TileOffsByDiagDir(dir);
	const RoadBits bits = DiagDirToRoadBits(ReverseDiagDir(dir));
	if (!IsValidTile(front) || !IsNormalRoadTile(front)) return;
	const RoadBits present = GetRoadBits(front, GetRoadTramType(rt));
	if (present.None() || present.Any(bits)) return;
	action.Add<Commands::BuildRoad>(front, true, bits, rt, DisallowedRoadDirections{}, TownID::Invalid(), BuildRoadFlags{});
}

/** Whether the road in front of a tile leads to it. */
static bool IsConnectedToRoad(TileIndex tile, DiagDirection dir, RoadType rt)
{
	return GetAnyRoadBits(tile + TileOffsByDiagDir(dir), GetRoadTramType(rt), false).Any(DiagDirToRoadBits(ReverseDiagDir(dir)));
}

/* ---- Loan ---- */

static McpGameAction ChangeLoan(const McpArgs &args)
{
	const Company *c = Company::Get(_local_company);
	const bool increase = args.Str("action") == "increase";
	const bool all = args.Bool("maximum", false);
	if (all == args.Has("amount")) throw McpToolError{"Give either 'amount' or 'maximum'"};

	const LoanCommand mode = all ? LoanCommand::Max : LoanCommand::Amount;
	Money amount = 0;
	if (!all) {
		const int64_t interval = McpMoney(LOAN_INTERVAL);
		const int64_t shown = args.Int("amount", 0);
		if (shown % interval != 0) throw McpToolError{fmt::format("The amount must be a multiple of {}", interval)};
		amount = Money(LOAN_INTERVAL) * (shown / interval);
		if (increase && c->current_loan + amount > c->GetMaxLoan()) throw McpToolError{fmt::format("The loan is {} and can be at most {}", McpMoney(c->current_loan), McpMoney(c->GetMaxLoan()))};
		if (!increase && amount > c->current_loan) throw McpToolError{fmt::format("The loan is only {}", McpMoney(c->current_loan))};
	}

	McpGameAction action;
	if (increase) {
		action.Add<Commands::IncreaseLoan>(TileIndex{0}, false, mode, amount);
	} else {
		action.Add<Commands::DecreaseLoan>(TileIndex{0}, false, mode, amount);
	}
	action.describe = [](McpJson &json, const std::vector<CommandCost> &) {
		const Company *c = Company::GetIfValid(_local_company);
		if (c == nullptr) return;
		json["loan"] = McpMoney(c->current_loan);
		json["max_loan"] = McpMoney(c->GetMaxLoan());
	};
	return action;
}

/* ---- Vehicles ---- */

/** Get the model which is to be bought, checking that the company can do that. */
const Engine *McpBuyableEngineArg(const McpArgs &args)
{
	const EngineID engine(static_cast<uint16_t>(args.Int("engine_id", 0)));
	const Engine *e = Engine::GetIfValid(engine);
	if (e == nullptr || !e->IsEnabled() || e->type >= VehicleType::CompanyEnd) throw McpToolError{fmt::format("There is no model with id {}, use list_engines", engine.base())};
	if (!IsEngineBuildable(engine, e->type, _local_company)) throw McpToolError{fmt::format("'{}' cannot be bought by the company; get_engine tells why, list_engines what can be bought", McpEngineName(engine))};
	return e;
}

/** Buys vehicles one after the other and gives each a certain refit before the next one is bought, see #McpGameAction::then. */
struct BuyAndRefit {
	EngineID engine;
	TileIndex depot;
	bool use_free_wagons;
	CargoType cargo;
	uint8_t subtype;                       ///< Subtype of the refit.
	uint8_t units;                         ///< Number of units to refit.
	uint left;                             ///< Number of vehicles which are not refitted yet.
	std::shared_ptr<VehicleID> unfinished; ///< The vehicle which was bought and is not refitted yet.

	void AddPurchase(McpGameAction &action) const
	{
		action.Add<Commands::BuildVehicle>(this->depot, false, this->engine, this->use_free_wagons, INVALID_CARGO, ClientID::Invalid);
	}

	void operator()(McpGameAction &action, const std::vector<CommandCost> &results) const
	{
		const auto id = results.back().GetResultData<VehicleID>();
		if (!id.has_value()) return;
		*this->unfinished = *id;
		action.Add<Commands::RefitVehicle>(TileIndex{0}, false, *id, this->cargo, this->subtype, false, false, this->units);
		action.steps.back().what = "Refit";
		action.steps.back().on_result = [unfinished = this->unfinished](bool success) {
			if (success) *unfinished = VehicleID::Invalid();
		};
		if (this->left <= 1) return;
		this->AddPurchase(action);
		BuyAndRefit next = *this;
		next.left--;
		action.then = std::move(next);
	}
};

/** Get the command which sells a vehicle again that was bought, but could not be refitted. */
static std::vector<McpActionStep> SellUnfinished(VehicleID id)
{
	const Vehicle *v = Vehicle::GetIfValid(id);
	if (v == nullptr || v->owner != _local_company) return {};
	McpGameAction sale;
	sale.Add<Commands::SellVehicle>(v->tile, false, id, SellVehicleFlags::None, ClientID::Invalid);
	return std::move(sale.steps);
}

static McpGameAction BuyVehicles(const McpArgs &args)
{
	const Engine *e = McpBuyableEngineArg(args);
	const TileIndex depot = McpDepotArg(args, e->type, McpEngineName(e->index));
	const CargoType refit = RefitArg(args, e);
	const CargoType cargo = refit != INVALID_CARGO ? refit : e->GetDefaultCargoType();
	const bool use_free_wagons = args.Bool("use_free_wagons", true);
	const uint count = static_cast<uint>(args.Int("count", 1));

	McpRefitVariant chosen;
	Money price = 0;
	if (McpHasRefitChoice(args)) chosen = McpChooseRefit(args, McpEngineRefitVariants(e, cargo, depot, &price), fmt::format("'{}'", McpEngineName(e->index)));

	McpGameAction action;
	if (chosen.subtype == 0) {
		action.Add<Commands::BuildVehicle>(depot, false, e->index, use_free_wagons, refit, ClientID::Invalid);
		action.repeat = count;
	} else {
		/* The command which buys a vehicle only knows the first refit for a cargo. */
		const BuyAndRefit purchase{e->index, depot, use_free_wagons, cargo, chosen.subtype, McpUnitsToRefit(e), count, std::make_shared<VehicleID>(VehicleID::Invalid())};
		purchase.AddPurchase(action);
		action.then = purchase;
		action.undo = [unfinished = purchase.unfinished]() { return SellUnfinished(*unfinished); };
		action.estimate_extra = chosen.cost * count + price * (count - 1);
	}

	const bool carries = cargo != INVALID_CARGO && McpEngineCapacity(e, cargo) != 0;
	if (carries) {
		action.expect = [engine = e->index, cargo, depot, subtype = chosen.subtype]() -> McpJson {
			try {
				for (const McpRefitVariant &variant : McpEngineRefitVariants(Engine::Get(engine), cargo, depot)) {
					if (variant.subtype == subtype) return {{"cargo", McpCargoName(cargo)}, {"capacity", variant.capacity}, {"refit_subtype", subtype}};
				}
			} catch (const McpToolError &) {
				/* Without this the estimate is still right. */
			}
			return nullptr;
		};
	}
	action.describe = [cargo, carries, count, by_steps = chosen.subtype != 0](McpJson &json, const std::vector<CommandCost> &results) {
		McpDescribeNewVehicles(json, results);
		if (by_steps) {
			/* The results are also those of the refits, and a vehicle which could not be refitted was sold again. */
			McpJson ids = McpJson::array();
			for (const McpJson &id : json["vehicle_ids"]) {
				if (const Vehicle *v = Vehicle::GetIfValid(VehicleID(id.get<uint32_t>())); v != nullptr && v->owner == _local_company) ids.push_back(id);
			}
			json["vehicle_ids"] = std::move(ids);
			if (count > 1) json["times_done"] = json["vehicle_ids"].size();
		}
		if (!carries || json["vehicle_ids"].empty()) return;
		const Vehicle *v = Vehicle::GetIfValid(VehicleID(json["vehicle_ids"][0].get<uint32_t>()));
		if (v == nullptr) return;
		json["cargo"] = McpCargoName(cargo);
		/* New wagons join the free ones in the depot, and engines take them. */
		json.update(McpRefitState(v, cargo, true));
	};
	return action;
}

static McpGameAction BuyUsedVehicle(const McpArgs &args)
{
	if (!IsUsedVehicleMarketEnabled()) throw McpToolError{"This game has no market for used vehicles"};
	const uint32_t id = static_cast<uint32_t>(args.Int("id", 0));
	const UsedVehicleListing *listing = GetUsedVehicleListing(id);
	const Engine *e = listing == nullptr ? nullptr : Engine::GetIfValid(listing->engine);
	if (e == nullptr) throw McpToolError{fmt::format("There is no used vehicle with id {} for sale (any more), use list_used_vehicles", id)};
	const TileIndex depot = McpDepotArg(args, e->type, McpEngineName(e->index));

	UsedVehiclePurchaseOptions options;
	options.cargo = RefitArg(args, e);
	if (!options.CanBeSent()) throw McpToolError{"The server runs an older version, on which a used vehicle cannot be bought with a refit; leave out 'cargo'"};

	McpGameAction action;
	action.Add<Commands::BuyUsedVehicle>(depot, false, id, options, ClientID::Invalid);
	action.describe = McpDescribeNewVehicles;
	return action;
}

/* ---- Roads and rails ---- */

static McpGameAction BuildRoad(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpTileArg(args, "to_x", "to_y");
	if (start == end || (TileX(start) != TileX(end) && TileY(start) != TileY(end))) throw McpToolError{"A road goes from one tile to another one with the same x or the same y; build a bend with two calls which share a tile"};
	const RoadType rt = McpRoadTypeArg(args);
	const Axis axis = TileY(start) == TileY(end) ? Axis::X : Axis::Y;
	const bool whole = args.Bool("whole_end_tiles", false);

	/* The command counts the halves of the tiles from the north. */
	const bool southwards = start < end;
	McpGameAction action;
	action.Add<Commands::BuildRoadLong>(end, false, start, rt, axis, DisallowedRoadDirections{}, southwards != whole, southwards == whole, true);
	action.describe = [rt](McpJson &json, const std::vector<CommandCost> &) { json["road_type"] = McpText(GetRoadTypeInfo(rt)->strings.name); };
	return action;
}

/** Get the track in the first tile of a line. */
Track McpTrackArg(const McpArgs &args, TileIndex start, TileIndex end)
{
	const bool line_x = TileY(start) == TileY(end);
	const bool line_y = TileX(start) == TileX(end);
	if (args.Has("track")) {
		const Track track = static_cast<Track>(McpIndexOf(MCP_TRACKS, args.Str("track")));
		if ((track == TRACK_X && !line_x) || (track == TRACK_Y && !line_y)) throw McpToolError{"The track 'x' stays at the same y, and the track 'y' stays at the same x"};
		const int dx = static_cast<int>(TileX(end)) - static_cast<int>(TileX(start));
		const int dy = static_cast<int>(TileY(end)) - static_cast<int>(TileY(start));
		if ((track == TRACK_UPPER || track == TRACK_LOWER) && abs(dx + dy) > 1) throw McpToolError{"A diagonal line of 'upper' and 'lower' tracks goes one y down for each x up, or the other way round"};
		if ((track == TRACK_LEFT || track == TRACK_RIGHT) && abs(dx - dy) > 1) throw McpToolError{"A diagonal line of 'left' and 'right' tracks goes one y up for each x up, or both down"};
		return track;
	}
	if (line_x == line_y) throw McpToolError{"Give 'track' for a single tile and for a diagonal line"};
	return line_x ? TRACK_X : TRACK_Y;
}

static McpGameAction BuildRail(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	const Track track = McpTrackArg(args, start, end);
	const RailType rt = McpRailTypeArg(args);

	McpGameAction action;
	action.Add<Commands::BuildRailLong>(end, false, start, rt, track, BuildRailTrackFlags::None, true);
	action.describe = [rt](McpJson &json, const std::vector<CommandCost> &) { json["rail_type"] = McpText(GetRailTypeInfo(rt)->strings.name); };
	return action;
}

/** A signal which can be built with build_signals. */
struct SignalChoice {
	std::string_view name;
	SignalType type;
};

static constexpr SignalChoice SIGNAL_CHOICES[] = {
	{"path", SignalType::Path}, {"one-way path", SignalType::PathOneWay}, {"block", SignalType::Block},
	{"entry presignal", SignalType::Entry}, {"exit presignal", SignalType::Exit}, {"combo presignal", SignalType::Combo},
};

static McpGameAction BuildSignals(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpTileArg(args, "to_x", "to_y");
	if (start == end) throw McpToolError{"Give a second tile further along the track: the signals are for trains which drive from the first to the second tile"};
	const Track track = McpTrackArg(args, start, end);
	const std::string name = args.Str("type", "path");
	const SignalType type = std::ranges::find(SIGNAL_CHOICES, name, &SignalChoice::name)->type;
	const SignalVariant variant = args.Bool("semaphore", false) ? SignalVariant::Semaphore : SignalVariant::Electric;

	McpGameAction action;
	action.Add<Commands::BuildSignalLong>(start, false, end, track, type, variant, uint8_t{0}, false, SignalDragFlags::None, static_cast<uint8_t>(args.Int("spacing", _settings_client.gui.drag_signals_density)));
	return action;
}

/* ---- Depots ---- */

static McpGameAction BuildDepot(const McpArgs &args)
{
	const TileIndex tile = McpTileArg(args);
	const std::string type = args.Str("type");
	const DiagDirection dir = DirectionArg(args);
	McpGameAction action;

	if (type == "ship") {
		action.Add<Commands::BuildShipDepot>(tile, false, DiagDirToAxis(dir));
		return action;
	}

	if (type == "train") {
		action.Add<Commands::BuildRailDepot>(tile, false, McpRailTypeArg(args), dir);
		action.describe = [](McpJson &json, const std::vector<CommandCost> &) { json["note"] = "Connect the depot with build_rail on the tile in front of it"; };
		return action;
	}

	const RoadType rt = McpRoadTypeArg(args);
	action.Add<Commands::BuildRoadDepot>(tile, false, rt, dir);
	AddRoadConnection(action, tile, dir, rt);
	action.describe = [tile, dir, rt](McpJson &json, const std::vector<CommandCost> &) { json["connected_to_road"] = IsConnectedToRoad(tile, dir, rt); };
	return action;
}

/* ---- Stations ---- */

static McpGameAction BuildRailStation(const McpArgs &args)
{
	const TileIndex tile = McpTileArg(args);
	const McpJoinArg join(args);
	const Axis axis = static_cast<Axis>(McpIndexOf(AXES, args.Str("axis")));
	const uint8_t platforms = static_cast<uint8_t>(args.Int("platforms", 1));
	const uint8_t length = static_cast<uint8_t>(args.Int("length", 1));
	const uint w = axis == Axis::X ? length : platforms;
	const uint h = axis == Axis::X ? platforms : length;
	if (std::max(w, h) > _settings_game.station.station_spread) throw McpToolError{fmt::format("A station can be at most {} tiles long and wide in this game", _settings_game.station.station_spread)};
	if (TileAddWrap(tile, w - 1, h - 1) == INVALID_TILE) throw McpToolError{"The station would reach over the edge of the map"};

	const RailType rt = McpRailTypeArg(args);
	const StationSpec *spec = McpRailStationDesignArg(args, platforms, length, rt);

	McpGameAction action;
	action.Add<Commands::BuildRailStation>(tile, false, rt, axis, platforms, length, spec != nullptr ? spec->class_index : STAT_CLASS_DFLT, spec != nullptr ? spec->index : uint16_t{0}, join.station, join.adjacent);
	action.describe_estimate = [design = McpDesignToJson(spec)](McpJson &json) { json["design"] = design; };
	action.describe = [area = TileArea(tile, w, h)](McpJson &json, const std::vector<CommandCost> &) {
		McpDescribeStation(json, area);
		McpAddBuiltDesign(json, area.tile);
	};
	return action;
}

static McpGameAction BuildRoadStop(const McpArgs &args)
{
	const TileIndex tile = McpTileArg(args);
	const McpJoinArg join(args);
	const RoadType rt = McpRoadTypeArg(args);
	const DiagDirection dir = DirectionArg(args);
	const bool drive_through = args.Bool("drive_through", RoadTypeIsTram(rt));
	if (!drive_through && RoadTypeIsTram(rt)) throw McpToolError{"Trams can only use drive-through stops"};
	const RoadStopType type = args.Str("type") == "bus" ? RoadStopType::Bus : RoadStopType::Truck;
	const RoadStopSpec *spec = McpRoadStopDesignArg(args, type, drive_through, rt);

	McpGameAction action;
	action.Add<Commands::BuildRoadStop>(tile, false, uint8_t{1}, uint8_t{1}, type, drive_through, dir, rt, spec != nullptr ? spec->class_index : ROADSTOP_CLASS_DFLT, spec != nullptr ? spec->index : uint16_t{0}, join.station, join.adjacent);
	/* Some designs are not connected, also when a player builds them. */
	if (spec == nullptr || !spec->flags.Test(RoadStopSpecFlag::NoAutoRoadConnection)) {
		AddRoadConnection(action, tile, dir, rt);
		if (drive_through) AddRoadConnection(action, tile, ReverseDiagDir(dir), rt);
	}
	action.describe_estimate = [design = McpDesignToJson(spec)](McpJson &json) { json["design"] = design; };
	action.describe = [tile, dir, rt, drive_through](McpJson &json, const std::vector<CommandCost> &) {
		McpDescribeStation(json, TileArea(tile, 1, 1));
		json["connected_to_road"] = IsConnectedToRoad(tile, dir, rt) || (drive_through && IsConnectedToRoad(tile, ReverseDiagDir(dir), rt));
		McpAddBuiltDesign(json, tile);
	};
	return action;
}

static McpGameAction BuildDock(const McpArgs &args)
{
	const TileIndex tile = McpTileArg(args);
	const McpJoinArg join(args);
	McpGameAction action;
	action.Add<Commands::BuildDock>(tile, false, join.station, join.adjacent);
	action.describe = [tile](McpJson &json, const std::vector<CommandCost> &) { McpDescribeStation(json, TileArea(tile, 1, 1)); };
	return action;
}

static McpGameAction BuildAirport(const McpArgs &args)
{
	const TileIndex tile = McpTileArg(args);
	const McpJoinArg join(args);
	const std::string name = args.Str("airport_type");

	const AirportSpec *spec = nullptr;
	std::string names;
	for (uint8_t i = 0; i < NUM_AIRPORTS; i++) {
		const AirportSpec *as = AirportSpec::Get(i);
		if (!as->IsAvailable() || as->layouts.empty()) continue;
		const std::string as_name = McpText(as->name);
		if (StrEqualsIgnoreCase(as_name, name)) spec = as;
		names += fmt::format("{}{} ({} x {} tiles)", names.empty() ? "" : ", ", as_name, as->size_x, as->size_y);
	}
	if (spec == nullptr) throw McpToolError{fmt::format("There is no airport '{}', the company can build: {}", name, names.empty() ? "none yet" : names)};
	if (!spec->IsWithinMapBounds(0, tile)) throw McpToolError{"The airport would reach over the edge of the map"};

	McpGameAction action;
	action.Add<Commands::BuildAirport>(tile, false, spec->GetIndex(), uint8_t{0}, join.station, join.adjacent);
	action.describe = [area = TileArea(tile, spec->size_x, spec->size_y)](McpJson &json, const std::vector<CommandCost> &) {
		McpDescribeStation(json, area);
		if (!json.contains("station_id")) return;
		const Station *st = Station::Get(StationID(json["station_id"].get<uint16_t>()));
		McpJson hangars = McpJson::array();
		for (uint i = 0; st->airport.HasHangar() && i < st->airport.GetNumHangars(); i++) {
			McpJson hangar;
			McpSetTile(hangar, st->airport.GetHangarTile(i));
			hangars.push_back(std::move(hangar));
		}
		json["hangars"] = std::move(hangars);
	};
	return action;
}

/* ---- Land ---- */

static McpGameAction BuyLand(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	const TileArea area = McpActionAreaArg(start, end);

	McpGameAction action;
	if (start == end) {
		action.Add<Commands::BuildObject>(start, false, OBJECT_OWNED_LAND, uint8_t{0});
	} else {
		action.Add<Commands::PurchaseLandArea>(end, false, start, false);
	}
	action.describe = [area](McpJson &json, const std::vector<CommandCost> &) {
		uint owned = 0;
		for (TileIndex tile : area) {
			if (IsTileType(tile, TileType::Object) && IsObjectType(tile, OBJECT_OWNED_LAND) && IsTileOwner(tile, _local_company)) owned++;
		}
		json["bought_tiles_in_area"] = owned;
		json["tiles_in_area"] = area.w * area.h;
	};
	return action;
}

static McpGameAction ClearTiles(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	const TileArea area = McpActionAreaArg(start, end);

	McpGameAction action;
	action.Add<Commands::ClearArea>(end, false, start, false);
	action.describe = [area](McpJson &json, const std::vector<CommandCost> &) {
		uint clear = 0;
		for (TileIndex tile : area) {
			if (IsTileType(tile, TileType::Clear)) clear++;
		}
		json["clear_tiles_in_area"] = clear;
		json["tiles_in_area"] = area.w * area.h;
	};
	return action;
}

static McpGameAction ShapeLand(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	McpActionAreaArg(start, end);
	const std::string name = args.Str("action");
	const LevelMode mode = name == "level" ? LevelMode::Level : (name == "raise" ? LevelMode::Raise : LevelMode::Lower);
	if (mode == LevelMode::Level && start == end) throw McpToolError{"Give 'to_x' and 'to_y' to level land: the corner at (x, y) sets the height of all others"};
	if (mode == LevelMode::Lower && TileHeight(start) == 0) throw McpToolError{"The land is already at sea level"};

	McpGameAction action;
	action.Add<Commands::LevelLand>(end, false, start, false, mode);
	action.describe = [start](McpJson &json, const std::vector<CommandCost> &) { json["height_at_start"] = TileHeight(start); };
	return action;
}

/* ---- Parameters ---- */

McpParam McpCoordinateParam(std::string_view name, std::string description, bool required)
{
	return {name, McpParamType::Integer, std::move(description), required, {}, 0, 1 << 20};
}

/** Make the parameters of a tool which works on one tile. */
std::vector<McpParam> McpTileParams(std::string description, std::vector<McpParam> more)
{
	std::vector<McpParam> params{McpCoordinateParam("x", std::move(description), true), McpCoordinateParam("y", "See x", true)};
	std::ranges::move(more, std::back_inserter(params));
	return params;
}

/** Make the parameters of a tool which works on a line or an area. */
std::vector<McpParam> McpLineParams(std::string from, std::string to, bool to_required, std::vector<McpParam> more)
{
	std::vector<McpParam> params{McpCoordinateParam("x", std::move(from), true), McpCoordinateParam("y", "See x", true),
			McpCoordinateParam("to_x", std::move(to), to_required), McpCoordinateParam("to_y", "See to_x", to_required)};
	std::ranges::move(more, std::back_inserter(params));
	return params;
}

McpParam McpRailTypeParam()
{
	return {"rail_type", McpParamType::String, "Name of the rail type, by default the one of which the company has the most"};
}

McpParam McpRoadTypeParam()
{
	return {"road_type", McpParamType::String, "Name of the road or tram type, by default the type of road of which the company has the most"};
}

/** Add a tool which changes the game. */
void McpAddActTool(std::vector<McpToolDef> &tools, std::string_view name, std::string_view title, std::string description, std::vector<McpParam> params, std::function<McpGameAction(const McpArgs &)> act, bool destructive)
{
	McpToolDef tool{name, title, std::move(description), std::move(params), {}};
	tool.act = std::move(act);
	tool.destructive = destructive;
	tools.push_back(std::move(tool));
}

/* ---- List of tools ---- */

void McpAddBuildTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> SIGNAL_NAMES = []() {
		std::vector<std::string_view> names;
		for (const SignalChoice &choice : SIGNAL_CHOICES) names.push_back(choice.name);
		return names;
	}();

	auto add = [&tools](std::string_view name, std::string_view title, std::string description, std::vector<McpParam> params, std::function<McpGameAction(const McpArgs &)> act, bool destructive = false) {
		McpAddActTool(tools, name, title, std::move(description), std::move(params), std::move(act), destructive);
	};
	auto with_design = [](std::vector<McpParam> params, std::string_view what) {
		McpAddDesignParams(params, what);
		return params;
	};
	auto with_join = [](std::vector<McpParam> params) {
		params.push_back({"join_station_id", McpParamType::Integer, "Make it a part of this station of the company, also when it is not next to it", false, {}, 0, UINT16_MAX});
		params.push_back({"separate_station", McpParamType::Boolean, "Make a new station even when it is next to another one; by default it joins a station next to it"});
		return params;
	};
	const McpParam rail_type = McpRailTypeParam();
	const McpParam road_type = McpRoadTypeParam();

	add("change_loan", "Take or repay a loan",
			"Increase or decrease the loan of the company of the player. get_company tells the loan and its maximum.",
			{
				{"action", McpParamType::String, "What to do", true, {"increase", "decrease"}},
				{"amount", McpParamType::Integer, "How much to borrow or to pay back, in the currency of the game; only multiples of a certain amount are possible, which the error tells", false, {}, 1, INT64_MAX},
				{"maximum", McpParamType::Boolean, "Instead of an amount: borrow, or pay back, as much as possible"},
			}, ChangeLoan);

	std::vector<McpParam> buy_params{
		{"engine_id", McpParamType::Integer, "Id of the model, from list_engines", true, {}, 0, UINT16_MAX},
		McpCoordinateParam("depot_x", "Tile of the depot or hangar", true), McpCoordinateParam("depot_y", "See depot_x", true),
		{"count", McpParamType::Integer, "Number of vehicles, 1 by default", false, {}, 1, MCP_MAX_VEHICLES},
		McpCargoParam("Refit the vehicles to this cargo"),
		{"use_free_wagons", McpParamType::Boolean, "Whether an engine takes the free wagons in the depot, true by default"},
	};
	McpAddRefitParams(buy_params, "The first one by default");
	add("buy_vehicles", "Buy new vehicles",
			"Buy one or more new vehicles of a model in a depot or hangar. They stay there, stopped and without orders; add_orders and start_stop_vehicles get them going, and clone_vehicle buys more of them. For a train, buy the wagons first and then the engine: the engine takes the free wagons in the depot.",
			std::move(buy_params), BuyVehicles);

	add("buy_used_vehicle", "Buy a used vehicle",
			"Buy a used vehicle from the market, in a depot or hangar. It stays there, stopped and without orders.",
			{
				McpIdParam("Id of the vehicle for sale, from list_used_vehicles"),
				McpCoordinateParam("depot_x", "Tile of the depot or hangar", true), McpCoordinateParam("depot_y", "See depot_x", true),
				McpCargoParam("Refit the vehicle to this cargo"),
			}, BuyUsedVehicle);

	add("build_road", "Build a road",
			"Build a straight piece of road or tram track, from the centre of one tile to the centre of another. Two pieces which share a tile make a bend or a junction. Nothing is built when something is in the way.",
			McpLineParams("Tile at one end", "Tile at the other end, with the same x or the same y", true, {
				road_type,
				{"whole_end_tiles", McpParamType::Boolean, "Build to the outer edges of the first and the last tile instead of their centres"},
			}), BuildRoad);

	add("build_rail", "Build a railway",
			"Build a straight or diagonal railway. Nothing is built when something is in the way. For a curve, build the corner tile with a call of its own: on it, 'upper' joins the north-west and north-east edges, 'lower' the south-west and south-east edges, 'left' the north-west and south-west edges, 'right' the north-east and south-east edges; 'x' joins the north-east and south-west edges, 'y' the north-west and south-east edges. " + std::string{MCP_DIRECTION_HELP} + ".",
			McpLineParams("First tile", "Last tile, the first one by default", false, {
				{"track", McpParamType::String, "Track on the first tile. Not needed for a line with the same x or the same y. A diagonal line alternates from tile to tile: between upper and lower where y falls while x rises, between left and right where both rise", false, MCP_TRACKS},
				rail_type,
			}), BuildRail);

	add("build_signals", "Build signals",
			"Build signals along a straight or diagonal railway, for trains which drive from the first tile to the second one. Block signals and presignals are built for both directions. There is always one on the first tile; for a single signal, let the second tile be the next one. If the first tile already has a signal, the new ones are copies of it.",
			McpLineParams("First tile", "A tile further along the track", true, {
				{"track", McpParamType::String, "Track on the first tile, only needed for a diagonal line", false, MCP_TRACKS},
				{"type", McpParamType::String, "Type of the signals, path by default", false, SIGNAL_NAMES},
				{"spacing", McpParamType::Integer, "Number of tiles from one signal to the next, by default as in the settings of the player", false, {}, 1, MAX_SIGNAL_DRAG_DISTANCE},
				{"semaphore", McpParamType::Boolean, "Build semaphores instead of light signals"},
			}), BuildSignals);

	add("build_depot", "Build a depot",
			"Build a depot for trains, road vehicles or ships. Aircraft use the hangars of airports. A road depot is connected with the road in front of it.",
			McpTileParams("Tile of the depot; for ships the northern one of its two water tiles", {
				{"type", McpParamType::String, "For which vehicles", true, {"train", "road", "ship"}},
				{"direction", McpParamType::String, "Side of the exit: " + std::string{MCP_DIRECTION_HELP} + ". A ship depot has exits on two sides", true, MCP_DIRECTIONS},
				rail_type, road_type,
			}), BuildDepot);

	add("build_rail_station", "Build a railway station",
			"Build a railway station, or add platforms to one. check_station_site tells what a station would get.",
			with_design(with_join(McpTileParams("Northern corner: the tile with the smallest x and y", {
				{"axis", McpParamType::String, "Direction of the tracks: 'x' for trains which come from smaller or larger x", true, AXES},
				{"platforms", McpParamType::Integer, "Number of platforms", true, {}, 1, 255},
				{"length", McpParamType::Integer, "Length of the platforms in tiles; a tile has room for two short wagons", true, {}, 1, 255},
				rail_type,
			})), "railway station"), BuildRailStation);

	add("build_road_stop", "Build a bus or truck stop",
			"Build a stop for buses, trucks or trams. It is connected with the road next to it. A drive-through stop can also be built on an existing straight road. check_station_site tells what a station would get. It has the default graphics unless a design is given; a design which does not allow the type, the form or the road type is an error.",
			with_design(with_join(McpTileParams("Tile of the stop", {
				{"type", McpParamType::String, "bus for passengers, truck for other cargo", true, {"bus", "truck"}},
				{"direction", McpParamType::String, "Side of the entrance; of a drive-through stop, one of its two: " + std::string{MCP_DIRECTION_HELP}, true, MCP_DIRECTIONS},
				{"drive_through", McpParamType::Boolean, "Vehicles drive through instead of turning around; always so for trams"},
				road_type,
			})), "bus or truck stop"), BuildRoadStop);

	add("build_dock", "Build a dock",
			"Build a dock for ships on a slope at the coast, with free water in front of it. The slope sets its direction.",
			with_join(McpTileParams("Tile of the slope", {})), BuildDock);

	add("build_airport", "Build an airport",
			"Build an airport. The result tells where its hangars are, in which aircraft are bought.",
			with_join(McpTileParams("Northern corner: the tile with the smallest x and y", {
				{"airport_type", McpParamType::String, "Name of the airport; with an unknown name the error lists the possible ones and their sizes", true},
			})), BuildAirport);

	add("buy_land", "Buy land",
			"Buy land, so that nobody else can build on it. Tiles of an area which cannot be bought are left out.",
			McpLineParams("The tile, or a corner of the area", "Opposite corner of the area", false, {}), BuyLand);

	add("clear_tiles", "Clear land",
			"Destroy what is on a tile or in an area: trees, roads, rails, stations, houses. Destroying houses and trees annoys the town. Tiles which cannot be cleared are left out. This cannot be undone.",
			McpLineParams("The tile, or a corner of the area", "Opposite corner of the area", false, {}), ClearTiles, true);

	add("shape_land", "Raise, lower or level land",
			"Change the height of land. A height is that of the northern corner of a tile, so to make a building site of w x h tiles flat, the area has to be one tile larger: from (x, y) to (x + w, y + h).",
			McpLineParams("A corner of the area; its height is what the others are compared with", "Opposite corner of the area, the same tile by default", false, {
				{"action", McpParamType::String, "level: all get the height of (x, y); raise and lower: all get one more or one less than the height of (x, y)", true, {"level", "raise", "lower"}},
			}), ShapeLand, true);
}
