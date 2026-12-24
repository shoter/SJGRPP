/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_road.cpp Tools of the MCP server which find the way of road vehicles between two places, and build it. */

#include "stdafx.h"
#include "mcp_tools_road.h"
#include "mcp_tools_build.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "depot_map.h"
#include "engine_base.h"
#include "infrastructure_func.h"
#include "map_func.h"
#include "road.h"
#include "road_cmd.h"
#include "road_func.h"
#include "road_map.h"
#include "roadstop_base.h"
#include "roadveh.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_map.h"
#include "strings_func.h"
#include "track_func.h"
#include "tunnelbridge.h"
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"
#include "vehicle_func.h"
#include "pathfinder/pathfinder_func.h"

#include "table/strings.h"

#include <map>
#include <set>

#include "safeguards.h"

static constexpr uint8_t START_DIR = 4;             ///< Direction of nodes at which a search starts, as nothing has entered them.
static constexpr int64_t TILE_UNITS = 100;          ///< Cost of driving over a tile, in the unit of the penalties of the pathfinder of the game.
static constexpr uint EXACT_DISTANCE = 100;         ///< Up to this distance the cheapest way to build is found.
static constexpr uint MAX_NEW_BRIDGE = 20;          ///< Longest new bridge which is considered.
static constexpr DoCommandFlags TEST_FLAGS{DoCommandFlag::Auto, DoCommandFlag::NoWater};
static constexpr std::chrono::seconds VEHICLE_IN_WAY_TIME{15}; ///< How long to try again when a vehicle is in the way.

static McpPoint ToPoint(TileIndex tile)
{
	return {TileX(tile), TileY(tile)};
}

/** Whether a tile has road towards one of its sides. */
static bool HasRoadTo(TileIndex tile, DiagDirection side, RoadTramType rtt)
{
	return GetAnyRoadBits(tile, rtt, false).Any(DiagDirToRoadBits(side));
}

/** Whether a tile has a stop, a depot, a bridge or a tunnel, which roads can lead to but which itself is not built as a road. */
static bool IsRoadStructure(TileIndex tile)
{
	return IsTileType(tile, TileType::Station) || IsTileType(tile, TileType::TunnelBridge) || IsRoadDepotTile(tile);
}

/** Find the cheapest type of bridge of a length, without the tiles at the ends. */
static std::optional<BridgeType> CheapestBridge(uint length)
{
	std::optional<BridgeType> best;
	for (BridgeType type = 0; type < MAX_BRIDGES; type++) {
		if (CheckBridgeAvailability(type, length).Failed()) continue;
		if (!best.has_value() || GetBridgeSpec(type)->price < GetBridgeSpec(*best)->price) best = type;
	}
	return best;
}

static CommandCost TestBridge(TileIndex start, TileIndex end, RoadType rt, BridgeType type)
{
	return Command<Commands::BuildBridge>::Do(TEST_FLAGS, end, start, TransportType::Road, type, static_cast<uint8_t>(rt), BuildBridgeFlags::None);
}

McpRoadUser::McpRoadUser(RoadType type) : type(type), usable(GetRoadTypeInfo(type)->powered_roadtypes)
{
	this->usable.Set(type);
	if (!Company::IsValidID(_local_company)) return;
	if (HasRoadTypeAvail(_local_company, type)) {
		this->build_type = type;
		return;
	}
	for (RoadType rt : _sorted_roadtypes) {
		if (!this->usable.Test(rt) || !HasRoadTypeAvail(_local_company, rt)) continue;
		this->build_type = rt;
		return;
	}
}

std::string McpRoadPath::Corners() const
{
	std::vector<McpPoint> way;
	for (TileIndex tile : this->tiles) way.push_back(ToPoint(tile));
	return McpPointsToString(McpCorners(way));
}

/** Get the speed limit of an existing road on a tile in km-ish/h, 0 if there is none. */
static uint RoadSpeedLimit(TileIndex tile, RoadTramType rtt)
{
	if (!MayHaveRoad(tile) || !HasTileRoadType(tile, rtt)) return 0;
	uint limit = GetRoadTypeInfo(GetRoadType(tile, rtt))->max_speed / 2;
	if (IsBridgeTile(tile)) limit = std::min<uint>(limit == 0 ? UINT_MAX : limit, GetBridgeSpec(GetBridgeType(tile))->speed);
	return limit;
}

/**
 * Get the average speed of a vehicle which always drives as fast as it may.
 * @param max_speed Maximum speed of the vehicle in km-ish/h.
 */
uint McpRoadPath::AverageSpeed(const McpRoadUser &user, uint max_speed) const
{
	const uint build_limit = user.build_type == INVALID_ROADTYPE ? 0 : GetRoadTypeInfo(user.build_type)->max_speed / 2;
	double time = 0;
	for (size_t i = 0; i + 1 < this->tiles.size(); i++) {
		uint limit = RoadSpeedLimit(this->tiles[i], GetRoadTramType(user.type));
		if (limit == 0) limit = build_limit;
		time += static_cast<double>(DistanceManhattan(this->tiles[i], this->tiles[i + 1])) / std::max(1U, limit == 0 ? max_speed : std::min(max_speed, limit));
	}
	return time == 0 ? max_speed : std::max(1U, static_cast<uint>(this->length / time));
}

/* ---- Search ---- */

McpRoadPathFinder::McpRoadPathFinder(const McpRoadUser &user, McpRoadEnd from, McpRoadEnd to, bool may_build, size_t max_nodes) :
		user(user), from(std::move(from)), to(std::move(to)), may_build(may_build && user.build_type != INVALID_ROADTYPE && Company::IsValidID(_local_company)), max_nodes(max_nodes)
{
	for (TileIndex tile : this->to.tiles) this->goal_area.Add(tile);
	this->Start();
}

bool McpRoadPathFinder::IsEnd(TileIndex tile) const
{
	return std::ranges::find(this->to.tiles, tile) != this->to.tiles.end();
}

/** Get the distance to the area in which the ends are. */
uint McpRoadPathFinder::DistanceToGoal(TileIndex tile) const
{
	const TileArea &area = this->goal_area;
	auto outside = [](uint value, uint first, uint size) { return value < first ? first - value : value - std::min(value, first + size - 1); };
	return outside(TileX(tile), TileX(area.tile), area.w) + outside(TileY(tile), TileY(area.tile), area.h);
}

/** Begin a search. */
void McpRoadPathFinder::Start()
{
	this->search = {};
	this->search.max_nodes = this->max_nodes;
	this->search.get_links = [this](McpPathSearch::Node node, std::vector<McpPathSearch::Link> &links) { this->GetLinks(node, links); };
	this->search.is_goal = [this](McpPathSearch::Node node) { return (node & 7) != START_DIR && this->IsEnd(TileIndex{static_cast<uint32_t>(node >> 3)}); };
	this->search.get_estimate = [this](McpPathSearch::Node node) {
		return static_cast<int64_t>(this->DistanceToGoal(TileIndex{static_cast<uint32_t>(node >> 3)})) * TILE_UNITS * this->tile_cost * this->estimate_factor;
	};
	for (TileIndex tile : this->from.tiles) this->search.AddStart(static_cast<uint64_t>(tile.base()) << 3 | START_DIR);
}

/** Get the cost of building road on a tile, -1 if it is not possible. */
int64_t McpRoadPathFinder::BuildCost(TileIndex tile, RoadBits bits)
{
	if (!this->build) return -1;
	auto [it, is_new] = this->build_costs.try_emplace(static_cast<uint64_t>(tile.base()) << 4 | bits.base(), -1);
	if (!is_new) return it->second;

	const CommandCost result = Command<Commands::BuildRoad>::Do(TEST_FLAGS, tile, bits, this->user.build_type, DisallowedRoadDirections{}, TownID::Invalid(), BuildRoadFlags::NoCustomBridgeHeads);
	if (result.Succeeded()) {
		it->second = result.GetCost().base();
	} else if (McpIsVehicleInTheWay(result)) {
		/* It will drive on. */
		it->second = (RoadBuildCost(this->user.build_type) * 2).base();
	}
	return it->second;
}

/** Get the cost of what has to be built to leave a tile towards a side, 0 if nothing is missing, -1 if it is not possible. */
int64_t McpRoadPathFinder::LeaveCost(TileIndex tile, DiagDirection enter, DiagDirection exit)
{
	const RoadTramType rtt = GetRoadTramType(this->user.type);
	const bool usable = MayHaveRoad(tile) && HasTileRoadType(tile, rtt) && this->user.usable.Test(GetRoadType(tile, rtt));
	if (enter == DiagDirection::Invalid) {
		if (usable && HasRoadTo(tile, exit, rtt)) {
			const bool one_way = IsNormalRoadTile(tile) && GetDisallowedRoadDirections(tile).Any();
			if (!one_way || HasTrackdir(GetTrackdirBitsForRoad(tile, rtt), DiagDirToDiagTrackdir(exit))) return 0;
			return -1;
		}
		return IsRoadStructure(tile) ? -1 : this->BuildCost(tile, DiagDirToRoadBits(exit));
	}

	if (usable) {
		for (Trackdir td : SetTrackdirBitIterator(GetTrackdirBitsForRoad(tile, rtt) & DiagdirReachesTrackdirs(enter))) {
			if (TrackdirToExitdir(td) == exit) return 0;
		}
	}
	if (IsRoadStructure(tile)) return -1;
	return this->BuildCost(tile, DiagDirToRoadBits(ReverseDiagDir(enter)) | DiagDirToRoadBits(exit));
}

/** Get the cost of what has to be built to arrive at an end from a side, 0 if nothing is missing, -1 if it is not possible. */
int64_t McpRoadPathFinder::ArriveCost(TileIndex tile, DiagDirection enter)
{
	const RoadTramType rtt = GetRoadTramType(this->user.type);
	const DiagDirection side = ReverseDiagDir(enter);
	if (MayHaveRoad(tile) && HasTileRoadType(tile, rtt) && this->user.usable.Test(GetRoadType(tile, rtt)) && HasRoadTo(tile, side, rtt)) {
		const bool one_way = IsNormalRoadTile(tile) && GetDisallowedRoadDirections(tile).Any();
		return !one_way || HasTrackdir(GetTrackdirBitsForRoad(tile, rtt), DiagDirToDiagTrackdir(enter)) ? 0 : -1;
	}
	return IsRoadStructure(tile) ? -1 : this->BuildCost(tile, DiagDirToRoadBits(side));
}

/** Whether a tile can be entered from a neighbour at all. Its roads are checked when it is left. */
static bool CanEnter(TileIndex tile, DiagDirection dir, bool is_end)
{
	if (!IsValidTile(tile)) return false;
	if (IsRoadDepotTile(tile) || IsBayRoadStopTile(tile)) return is_end;
	if (!IsTileType(tile, TileType::TunnelBridge)) return true;
	if (GetTunnelBridgeTransportType(tile) != TransportType::Road) return false;
	return IsTunnel(tile) ? GetTunnelBridgeDirection(tile) == dir : GetTunnelBridgeDirection(tile) != ReverseDiagDir(dir);
}

/** Add the way over a new bridge which begins on a tile, if there is something to cross. */
void McpRoadPathFinder::AddBridge(TileIndex tile, DiagDirection dir, std::vector<McpPathSearch::Link> &links)
{
	const TileIndexDiffC step = TileIndexDiffCByDiagDir(dir);
	const uint longest = std::min<uint>(MAX_NEW_BRIDGE, _settings_game.construction.max_bridge_length) + 1;
	TileIndex end = AddTileIndexDiffCWrap(tile, step);
	for (uint length = 2; length <= longest && end != INVALID_TILE; length++) {
		end = AddTileIndexDiffCWrap(end, step);
		if (end == INVALID_TILE || !IsValidTile(end)) return;
		if (IsRoadStructure(end) || (MayHaveRoad(end) && !IsTileType(end, TileType::Railway))) continue;
		const std::optional<BridgeType> type = CheapestBridge(length - 1);
		if (!type.has_value()) return;
		const CommandCost result = TestBridge(tile, end, this->user.build_type, *type);
		if (result.Failed()) continue;

		const TileIndex next = AddTileIndexDiffCWrap(end, step);
		if (next == INVALID_TILE) return;
		const bool is_end = this->IsEnd(next);
		if (!CanEnter(next, dir, is_end)) continue;
		const int64_t arrive = is_end ? this->ArriveCost(next, dir) : 0;
		if (arrive < 0) continue;
		const int64_t cost = (length + 1) * TILE_UNITS * this->tile_cost + (result.GetCost().base() + arrive) * TILE_UNITS;
		links.push_back({static_cast<uint64_t>(next.base()) << 3 | to_underlying(dir), cost, length});
		return;
	}
}

void McpRoadPathFinder::GetLinks(McpPathSearch::Node node, std::vector<McpPathSearch::Link> &links)
{
	const TileIndex tile{static_cast<uint32_t>(node >> 3)};
	const bool start = (node & 7) == START_DIR;
	const DiagDirection enter = start ? DiagDirection::Invalid : static_cast<DiagDirection>(node & 7);
	/* The map can have changed since the tile was reached. */
	if (!IsValidTile(tile)) return;

	for (DiagDirection exit : EnumRange(DiagDirection::End)) {
		if (!start && exit == ReverseDiagDir(enter)) continue;
		const int64_t leave = this->LeaveCost(tile, enter, exit);
		if (leave < 0) continue;

		TileIndex next;
		const bool jump = IsTileType(tile, TileType::TunnelBridge) && GetTunnelBridgeDirection(tile) == exit;
		if (jump) {
			next = GetOtherTunnelBridgeEnd(tile);
		} else {
			next = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(exit));
			if (next == INVALID_TILE || !CanEnter(next, exit, this->IsEnd(next))) continue;
		}
		const bool is_end = this->IsEnd(next);
		const int64_t arrive = is_end ? this->ArriveCost(next, exit) : 0;
		if (arrive < 0) continue;

		const auto &settings = _settings_game.pf.yapf;
		int64_t units = DistanceManhattan(tile, next) * TILE_UNITS;
		if (!start && exit != enter) units += settings.road_curve_penalty;
		if (IsLevelCrossingTile(tile)) units += settings.road_crossing_penalty;
		if (!start && IsDriveThroughStopTile(tile)) units += settings.road_stop_penalty;
		links.push_back({static_cast<uint64_t>(next.base()) << 3 | to_underlying(exit), units * this->tile_cost + (leave + arrive) * TILE_UNITS});

		/* When the next tile cannot be crossed, a bridge can begin here. */
		if (this->build && !start && exit == enter && !is_end && !jump && !IsRoadStructure(tile) && !IsNormalRoadTile(tile) && this->LeaveCost(next, exit, exit) < 0) this->AddBridge(tile, exit, links);
	}
}

/** Describe the path which was found, and what is missing. */
void McpRoadPathFinder::MakePath()
{
	const std::vector<McpPathSearch::PathNode> nodes = this->search.GetPath();
	const RoadTramType rtt = GetRoadTramType(this->user.type);
	McpRoadPath result;
	std::vector<McpRoadPiece> bridges;
	std::vector<McpRoadPiece> roads;

	auto tile_of = [&](size_t i) { return TileIndex{static_cast<uint32_t>(nodes[i].node >> 3)}; };
	auto is_ramp = [&](size_t i) { return i + 1 < nodes.size() && nodes[i + 1].data != 0; };
	bool last_missing = false;
	/* Adds the road between two tiles next to each other, and the cost of what is built on a tile. */
	auto add_road = [&](TileIndex a, TileIndex b) {
		if (!last_missing) roads.push_back({{ToPoint(a)}});
		roads.back().points.push_back(ToPoint(b));
		last_missing = true;
	};
	Money open_cost = 0; // Of the tile between two roads, which belongs to the first of them.
	auto add_cost = [&](int64_t cost) {
		if (cost <= 0) return;
		result.cost += cost;
		if (last_missing) {
			roads.back().cost += cost;
			roads.back().tiles++;
		} else {
			open_cost += cost;
		}
	};

	result.tiles.push_back(tile_of(0));
	for (size_t i = 0; i + 1 < nodes.size(); i++) {
		const TileIndex tile = tile_of(i);
		const TileIndex next = tile_of(i + 1);
		const DiagDirection exit = static_cast<DiagDirection>(nodes[i + 1].node & 7);
		const DiagDirection enter = (nodes[i].node & 7) == START_DIR ? DiagDirection::Invalid : static_cast<DiagDirection>(nodes[i].node & 7);
		TileIndex leave_from = tile;
		if (nodes[i + 1].data != 0) {
			const uint length = nodes[i + 1].data;
			leave_from = tile + TileOffsByDiagDir(exit) * static_cast<int>(length);
			const std::optional<BridgeType> type = CheapestBridge(length - 1);
			const CommandCost cost = type.has_value() ? TestBridge(tile, leave_from, this->user.build_type, *type) : CMD_ERROR;
			McpRoadPiece bridge{{ToPoint(tile), ToPoint(leave_from)}, length + 1, cost.Succeeded() ? cost.GetCost() : Money{0}, type.value_or(BridgeType{0})};
			result.cost += bridge.cost;
			bridges.push_back(std::move(bridge));
			result.tiles.push_back(leave_from);
			last_missing = false;
		} else {
			add_cost(this->LeaveCost(tile, enter, exit));
		}

		const bool jump = nodes[i + 1].data == 0 && IsTileType(tile, TileType::TunnelBridge) && GetTunnelBridgeDirection(tile) == exit;
		const bool leaves = leave_from != tile || HasRoadTo(leave_from, exit, rtt);
		const bool arrives = is_ramp(i + 1) || HasRoadTo(next, ReverseDiagDir(exit), rtt);
		if (jump || (leaves && arrives)) {
			last_missing = false;
		} else {
			const bool begins = !last_missing;
			add_road(leave_from, next);
			if (begins && open_cost != 0) {
				roads.back().cost += open_cost;
				roads.back().tiles++;
			}
		}
		open_cost = 0;

		result.length += DistanceManhattan(tile, next);
		result.tiles.push_back(next);
		if (i + 2 == nodes.size()) add_cost(this->ArriveCost(next, exit));
	}

	for (McpRoadPiece &road : roads) road.points = McpCorners(road.points);
	/* Roads can only lead to a bridge which is already there. */
	result.missing = std::move(bridges);
	std::ranges::move(roads, std::back_inserter(result.missing));
	this->path = std::move(result);
}

/**
 * Continue the search.
 * @param deadline Time at which to stop until the next call.
 * @return Whether it is finished.
 */
bool McpRoadPathFinder::Step(std::chrono::steady_clock::time_point deadline)
{
	AutoRestoreBackup cur_company(_current_company, _local_company);
	auto out_of_time = [deadline]() { return std::chrono::steady_clock::now() >= deadline; };
	for (;;) {
		switch (this->search.Run(out_of_time)) {
			case McpPathSearch::Status::Running:
				return false;

			case McpPathSearch::Status::Found:
				this->connected = !this->build;
				this->MakePath();
				return true;

			case McpPathSearch::Status::TooLarge:
				if (this->build) {
					this->gave_up = true;
					return true;
				}
				[[fallthrough]];

			case McpPathSearch::Status::NotFound:
				if (this->build || !this->may_build) return true;
				break;
		}

		/* There is no way yet. Longer drives over existing roads have to be worth it, else half of the map is searched. */
		this->build = true;
		this->tile_cost = std::max<int64_t>(1, RoadBuildCost(this->user.build_type).base() / 2);
		uint distance = UINT_MAX;
		for (TileIndex tile : this->from.tiles) distance = std::min(distance, this->DistanceToGoal(tile));
		this->approximate = distance > EXACT_DISTANCE;
		this->estimate_factor = this->approximate ? 3 : 1;
		this->Start();
	}
}

/* ---- Arguments ---- */

/** Get for which road vehicles a path is, from 'vehicle_id', 'engine_id' or 'road_type'. */
McpRoadUser McpRoadUserArg(const McpArgs &args)
{
	const int given = (args.Has("vehicle_id") ? 1 : 0) + (args.Has("engine_id") ? 1 : 0) + (args.Has("road_type") ? 1 : 0);
	if (given > 1) throw McpToolError{"Give only one of 'vehicle_id', 'engine_id' and 'road_type'"};

	if (args.Has("vehicle_id")) {
		const Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("vehicle_id", 0))));
		if (v == nullptr || v->type != VehicleType::Road) throw McpToolError{fmt::format("There is no road vehicle with id {}, use list_vehicles", args.Int("vehicle_id", 0))};
		const RoadVehicle *rv = RoadVehicle::From(v)->First();
		McpRoadUser user(rv->roadtype);
		user.usable = rv->compatible_roadtypes;
		user.bus = rv->IsBus();
		return user;
	}
	if (args.Has("engine_id")) {
		const Engine *e = Engine::GetIfValid(EngineID(static_cast<uint16_t>(args.Int("engine_id", 0))));
		if (e == nullptr || !e->IsEnabled() || e->type != VehicleType::Road) throw McpToolError{fmt::format("There is no model of road vehicles with id {}, use list_engines", args.Int("engine_id", 0))};
		return McpRoadUser(e->VehInfo<RoadVehicleInfo>().roadtype);
	}
	if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company, so give 'vehicle_id' or 'engine_id'"};
	return McpRoadUser(McpRoadTypeArg(args));
}

/** Get an end of a path, from a tile or a station. */
McpRoadEnd McpRoadEndArg(const McpArgs &args, const std::string &prefix, const McpRoadUser &user)
{
	const std::string station = prefix + "_station_id", x = prefix + "_x", y = prefix + "_y";
	const bool tile_given = args.Has(x.c_str()) || args.Has(y.c_str());
	if (tile_given == args.Has(station.c_str()) || (tile_given && (!args.Has(x.c_str()) || !args.Has(y.c_str())))) throw McpToolError{fmt::format("Give either '{}', or '{}' with '{}'", station, x, y)};

	McpRoadEnd end;
	if (!tile_given) {
		const Station *st = Station::GetIfValid(StationID(static_cast<uint16_t>(args.Int(station.c_str(), 0))));
		if (st == nullptr) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", args.Int(station.c_str(), 0))};
		const RoadTramType rtt = GetRoadTramType(user.type);
		for (RoadStopType type : {RoadStopType::Bus, RoadStopType::Truck}) {
			if (user.bus.has_value() && *user.bus != (type == RoadStopType::Bus)) continue;
			for (const RoadStop *rs = st->GetPrimaryRoadStop(type); rs != nullptr; rs = rs->next) {
				if (HasTileRoadType(rs->xy, rtt) && user.usable.Test(GetRoadType(rs->xy, rtt))) end.tiles.push_back(rs->xy);
			}
		}
		if (end.tiles.empty()) throw McpToolError{fmt::format("The station {} has no {} for road vehicles of the type '{}'", st->index.base(), user.bus.has_value() ? (*user.bus ? "bus stop" : "truck stop") : "stop", McpText(GetRoadTypeInfo(user.type)->strings.name))};
		end.station = st->index;
		return end;
	}

	const TileIndex tile = McpTileArg(args, x.c_str(), y.c_str());
	switch (GetTileType(tile)) {
		case TileType::Clear:
		case TileType::Trees:
		case TileType::Road:
			break;

		case TileType::Station:
			if (IsAnyRoadStopTile(tile)) break;
			[[fallthrough]];

		default:
			throw McpToolError{fmt::format("({}, {}) can be no end of a road; give a stop, a depot, a tile with a road or a free tile", TileX(tile), TileY(tile))};
	}
	if (IsStationRoadStopTile(tile)) end.station = GetStationIndex(tile);
	end.tiles.push_back(tile);
	return end;
}

McpJson McpRoadEndToJson(const McpRoadEnd &end, TileIndex tile)
{
	McpJson json;
	McpSetTile(json, tile);
	if (const Station *st = Station::GetIfValid(end.station); st != nullptr) {
		json["station_id"] = st->index.base();
		json["station"] = McpCleanText(st->GetCachedName());
	}
	return json;
}

/** Describe what has to be built for a path. */
McpJson McpMissingRoadToJson(const McpRoadPath &path)
{
	McpJson pieces = McpJson::array();
	for (const McpRoadPiece &piece : path.missing) {
		McpJson json;
		if (piece.bridge.has_value()) {
			json = {{"what", "bridge"}, {"x", piece.points[0].first}, {"y", piece.points[0].second}, {"to_x", piece.points[1].first}, {"to_y", piece.points[1].second}, {"bridge_type", *piece.bridge}};
		} else {
			json = {{"what", "road"}, {"points", McpPointsToString(piece.points)}};
		}
		json["tiles"] = piece.tiles;
		json["cost"] = McpMoney(piece.cost);
		pieces.push_back(std::move(json));
	}
	return {{"cost", McpMoney(path.cost)}, {"pieces", std::move(pieces)}};
}

void McpAddRoadEndParams(std::vector<McpParam> &params)
{
	params.push_back({"from_station_id", McpParamType::Integer, "Station where it begins", false, {}, 0, UINT16_MAX});
	params.push_back(McpCoordinateParam("from_x", "Instead of a station: tile where it begins, a stop, a depot, a road or free land", false));
	params.push_back(McpCoordinateParam("from_y", "See from_x", false));
	params.push_back({"to_station_id", McpParamType::Integer, "Station where it ends", false, {}, 0, UINT16_MAX});
	params.push_back(McpCoordinateParam("to_x", "Instead of a station: tile where it ends", false));
	params.push_back(McpCoordinateParam("to_y", "See to_x", false));
}

/* ---- Find a path ---- */

/** Search for the way there and back. */
struct FindRoadPathJob final : McpToolJob {
	McpRoadUser user;
	McpRoadEnd from;
	McpRoadEnd to;
	std::unique_ptr<McpRoadPathFinder> there;
	std::unique_ptr<McpRoadPathFinder> back;

	FindRoadPathJob(const McpArgs &args) : user(McpRoadUserArg(args)), from(McpRoadEndArg(args, "from", user)), to(McpRoadEndArg(args, "to", user))
	{
		for (TileIndex tile : this->from.tiles) {
			if (std::ranges::find(this->to.tiles, tile) != this->to.tiles.end()) throw McpToolError{"Both ends are the same"};
		}
		this->there = std::make_unique<McpRoadPathFinder>(this->user, this->from, this->to, true);
	}

	bool Step(std::chrono::steady_clock::time_point deadline) override
	{
		if (this->back == nullptr) {
			if (!this->there->Step(deadline)) return false;
			this->Describe();
			if (!this->there->connected) return true;
			this->back = std::make_unique<McpRoadPathFinder>(this->user, this->to, this->from, false);
		}
		if (!this->back->Step(deadline)) return false;
		this->result["way_back"] = {{"connected", this->back->connected}};
		if (this->back->path.has_value()) this->result["way_back"]["length"] = this->back->path->length;
		return true;
	}

	/** Describe the way there. */
	void Describe()
	{
		this->result = {{"connected", this->there->connected}, {"road_type", McpText(GetRoadTypeInfo(this->user.type)->strings.name)}};
		if (!this->there->path.has_value()) {
			this->result["reason"] = this->there->gave_up ? "No road leads there, and the search for a way to build one became too large; try a place in between" :
					"No road leads there, and the company cannot build one: something is in the way, the slopes are wrong, or it may not build there";
			return;
		}

		const McpRoadPath &path = *this->there->path;
		const TileIndex start = path.tiles.front(), end = path.tiles.back();
		this->result["from"] = McpRoadEndToJson(this->from, start);
		this->result["to"] = McpRoadEndToJson(this->to, end);
		this->result["length"] = path.length;
		this->result["paid_distance"] = DistanceManhattan(start, end);
		this->result["corners"] = path.Corners();

		const RoadTramType rtt = GetRoadTramType(this->user.type);
		std::map<Owner, uint> owners;
		std::vector<McpPoint> crossings, one_way;
		uint speed = 0;
		for (TileIndex tile : path.tiles) {
			if (!MayHaveRoad(tile) || !HasTileRoadType(tile, rtt)) continue;
			owners[GetRoadOwner(tile, rtt)]++;
			if (IsLevelCrossingTile(tile)) crossings.push_back(ToPoint(tile));
			if (IsNormalRoadTile(tile) && GetDisallowedRoadDirections(tile).Any()) one_way.push_back(ToPoint(tile));
			if (const uint limit = RoadSpeedLimit(tile, rtt); limit != 0 && (speed == 0 || limit < speed)) speed = limit;
		}
		McpJson list = McpJson::array();
		for (const auto &[owner, tiles] : owners) list.push_back({{"owner", McpOwner(owner)}, {"tiles", tiles}});
		this->result["road_owners"] = std::move(list);
		if (speed != 0) this->result["lowest_speed_limit"] = McpSpeed(speed, VehicleType::Road);
		this->result["level_crossings"] = McpTileRows(crossings);
		this->result["one_way_roads"] = McpTileRows(one_way);
		if (this->there->connected) return;

		this->result["missing"] = McpMissingRoadToJson(path);
		this->result["note"] = std::string{"length and corners are those of the way after the missing pieces are built, in this order: build_bridge for bridges, build_road_path for roads"} +
				(this->there->approximate ? ". The distance is long, so there can be a cheaper way" : "");
	}
};

static McpToolResult FindRoadPath(const McpArgs &args)
{
	return std::make_unique<FindRoadPathJob>(args);
}

/* ---- Build a path ---- */

/** A straight part of a new road, and which halves of its tiles are missing. */
struct NewRoad {
	TileIndex start;
	DiagDirection dir;
	std::vector<RoadBits> missing;

	TileIndex Tile(size_t i) const { return this->start + TileOffsByDiagDir(this->dir) * static_cast<int>(i); }
};

/** Get the halves of a tile which a new road needs and which are not there. */
static RoadBits MissingBits(TileIndex tile, RoadBits bits, RoadTramType rtt)
{
	return RoadBits{bits}.Reset(GetAnyRoadBits(tile, rtt, false));
}

/**
 * Add the commands for a straight road from the centre of a tile to that of another one.
 * Stops, depots, bridges and tunnels at the ends are connected.
 */
static void AddStraightRoad(McpGameAction &action, std::vector<NewRoad> &roads, TileIndex start, TileIndex end, DiagDirection dir, RoadType rt)
{
	const RoadTramType rtt = GetRoadTramType(rt);
	const DiagDirection back = ReverseDiagDir(dir);
	auto check_structure = [&](TileIndex tile, DiagDirection side) {
		if (!IsRoadStructure(tile)) return false;
		if (!HasRoadTo(tile, side, rtt)) throw McpToolError{fmt::format("What is at ({}, {}) has no road of this kind to this side, so it cannot be connected here", TileX(tile), TileY(tile))};
		return true;
	};
	const bool from_structure = check_structure(start, dir);
	const bool to_structure = check_structure(end, back);
	const TileIndex first = from_structure ? start + TileOffsByDiagDir(dir) : start;
	const TileIndex last = to_structure ? end + TileOffsByDiagDir(back) : end;
	/* Two structures next to each other. */
	if (from_structure && first == end) return;

	NewRoad road{first, dir, {}};
	const int count = static_cast<int>(DistanceManhattan(first, last)) + 1;
	bool any = false;
	for (int i = 0; i < count; i++) {
		RoadBits bits;
		if (i > 0 || from_structure) bits.Set(DiagDirToRoadBits(back));
		if (i < count - 1 || to_structure) bits.Set(DiagDirToRoadBits(dir));
		/* On crossings both halves are built, and nothing on drive-through stops on the way. */
		const TileIndex tile = road.Tile(i);
		const RoadBits missing = MissingBits(tile, bits, rtt);
		road.missing.push_back(missing);
		any |= missing.Any();
	}

	const std::string what = fmt::format("({}, {}) to ({}, {})", TileX(start), TileY(start), TileX(end), TileY(end));
	if (any) {
		auto add = [&](TileIndex tile, RoadBits bits) {
			if (MissingBits(tile, bits, rtt).None()) return;
			action.Add<Commands::BuildRoad>(tile, false, bits, rt, DisallowedRoadDirections{}, TownID::Invalid(), BuildRoadFlags::NoCustomBridgeHeads);
			action.steps.back().what = what;
			action.steps.back().needed = [tile, bits, rtt]() { return MissingBits(tile, bits, rtt).Any(); };
		};
		if (first == last) {
			add(first, DiagDirToRoadBits(dir) | DiagDirToRoadBits(back));
		} else {
			action.Add<Commands::BuildRoadLong>(last, false, first, rt, DiagDirToAxis(dir), DisallowedRoadDirections{}, first < last, first > last, true);
			action.steps.back().what = what;
			action.steps.back().needed = [road, rtt]() {
				for (size_t i = 0; i < road.missing.size(); i++) {
					RoadBits bits;
					if (i > 0) bits.Set(DiagDirToRoadBits(ReverseDiagDir(road.dir)));
					if (i + 1 < road.missing.size()) bits.Set(DiagDirToRoadBits(road.dir));
					if (MissingBits(road.Tile(i), bits, rtt).Any()) return true;
				}
				return false;
			};
			if (from_structure) add(first, DiagDirToRoadBits(back));
			if (to_structure) add(last, DiagDirToRoadBits(dir));
		}
	}
	roads.push_back(std::move(road));
}

/** Remove what was built of new roads, after an action could not be completed. Gives the commands without waiting for them. */
static void RemoveNewRoads(const std::vector<NewRoad> &roads, RoadType rt)
{
	const RoadTramType rtt = GetRoadTramType(rt);
	for (const NewRoad &road : roads) {
		const DiagDirection back = ReverseDiagDir(road.dir);
		auto built = [&](size_t i, DiagDirection side) {
			if (i >= road.missing.size() || !road.missing[i].Any(DiagDirToRoadBits(side))) return false;
			const TileIndex tile = road.Tile(i);
			return HasRoadTo(tile, side, rtt) && GetRoadOwner(tile, rtt) == _local_company;
		};
		for (size_t i = 0; i < road.missing.size(); i++) {
			const bool first_back = built(i, back);
			if (!first_back && !built(i, road.dir)) continue;
			size_t last = i;
			while (built(last, road.dir) && built(last + 1, back)) last++;
			const bool last_forward = built(last, road.dir);
			/* The command takes the tiles from the north. */
			const bool southwards = road.dir == DiagDirection::SE || road.dir == DiagDirection::SW;
			const TileIndex north = southwards ? road.Tile(i) : road.Tile(last);
			const TileIndex south = southwards ? road.Tile(last) : road.Tile(i);
			const bool from_centre = southwards ? !first_back : !last_forward;
			const bool to_edge = southwards ? last_forward : first_back;
			Command<Commands::RemoveRoadLong>::Post(south, north, rt, DiagDirToAxis(road.dir), from_centre, to_edge);
			i = last;
		}
	}
}

static McpGameAction BuildRoadPath(const McpArgs &args)
{
	static constexpr size_t MAX_CORNERS = 200;
	const std::vector<TileIndex> points = McpParsePoints(args.Str("points"));
	if (points.size() > MAX_CORNERS) throw McpToolError{fmt::format("At most {} points are possible in one call", MAX_CORNERS)};
	const RoadType rt = McpRoadTypeArg(args);
	const RoadTramType rtt = GetRoadTramType(rt);

	McpGameAction action;
	std::vector<NewRoad> roads;
	for (size_t i = 0; i + 1 < points.size(); i++) {
		const TileIndex start = points[i], end = points[i + 1];
		for (TileIndex tile : {start, end}) {
			if (!IsValidTile(tile)) throw McpToolError{fmt::format("Tile ({}, {}) is at the edge of the map, where nothing can be built", TileX(tile), TileY(tile))};
		}
		const DiagDirection dir = DiagdirBetweenTiles(start, end);
		if (dir == DiagDirection::Invalid) throw McpToolError{fmt::format("({}, {}) and ({}, {}) are not different points with the same x or the same y; give all corners", TileX(start), TileY(start), TileX(end), TileY(end))};

		/* Existing bridges and tunnels are parts of the way. */
		TileIndex from = start;
		for (TileIndex tile = start; tile != end; tile += TileOffsByDiagDir(dir)) {
			if (!IsTileType(tile, TileType::TunnelBridge) || GetTunnelBridgeTransportType(tile) != TransportType::Road || GetTunnelBridgeDirection(tile) != dir) continue;
			const TileIndex other = GetOtherTunnelBridgeEnd(tile);
			if (!HasTileRoadType(tile, rtt)) throw McpToolError{fmt::format("The bridge or tunnel at ({}, {}) has no road of this kind", TileX(tile), TileY(tile))};
			if (DistanceManhattan(start, other) > DistanceManhattan(start, end)) throw McpToolError{fmt::format("({}, {}) is on a bridge or in a tunnel, which ends at ({}, {})", TileX(end), TileY(end), TileX(other), TileY(other))};
			if (from != tile) AddStraightRoad(action, roads, from, tile, dir, rt);
			from = tile = other;
			if (tile == end) break;
		}
		if (from != end) AddStraightRoad(action, roads, from, end, dir, rt);
	}
	if (action.steps.empty()) throw McpToolError{"All of this road is already there"};

	/* A corner is a part of both roads which meet there. */
	std::set<TileIndex> new_tiles;
	for (const NewRoad &road : roads) {
		for (size_t i = 0; i < road.missing.size(); i++) {
			if (road.missing[i].Any()) new_tiles.insert(road.Tile(i));
		}
	}
	const size_t tiles = new_tiles.size();

	action.all_or_nothing = true;
	action.retry_vehicle_in_way = VEHICLE_IN_WAY_TIME;
	auto removed = std::make_shared<bool>(false);
	action.clean_up = [roads, rt, removed](const std::vector<CommandCost> &results) {
		if (results.empty()) return;
		*removed = true;
		RemoveNewRoads(roads, rt);
	};
	action.describe_estimate = [rt, tiles, bend = points.size() > 2](McpJson &json) {
		json["road_type"] = McpText(GetRoadTypeInfo(rt)->strings.name);
		json["tiles_with_new_road"] = tiles;
		if (bend) json["note"] = "The real cost can be a little lower, because clearing the land of a corner is counted twice";
	};
	action.describe = [rt, tiles, removed](McpJson &json, const std::vector<CommandCost> &) {
		json["road_type"] = McpText(GetRoadTypeInfo(rt)->strings.name);
		if (*removed) {
			json["note"] = "What was already built is being removed again; the cost is without that";
		} else {
			json["tiles_with_new_road"] = tiles;
		}
	};
	return action;
}

/* ---- List of tools ---- */

void McpAddRoadTools(std::vector<McpToolDef> &tools)
{
	std::vector<McpParam> params;
	McpAddRoadEndParams(params);
	params.push_back({"vehicle_id", McpParamType::Integer, "Find the way for this road vehicle"});
	params.push_back({"engine_id", McpParamType::Integer, "Find the way for this model of road vehicle", false, {}, 0, UINT16_MAX});
	params.push_back(McpRoadTypeParam());
	tools.push_back({"find_road_path", "Way for road vehicles",
			"Find the way of road vehicles between two stations or tiles, over the roads of all owners: whether they are connected, the length to drive, the distance which is paid for, the corners, owners, level crossings and one-way roads. "
			"If they are not connected: the cheapest pieces which are missing, with coordinates and cost, also bridges. New tunnels are not considered. The time of year, slopes and queues do not matter.",
			std::move(params), FindRoadPath});

	McpAddActTool(tools, "build_road_path", "Build a road with corners",
			"Build a road or tram track along a list of corners, for example a missing piece from find_road_path. Parts which already exist, also bridges and tunnels, are used. A stop, depot or bridge at an end is connected. All or nothing: when a part is not possible, nothing is built. "
			"Waits some seconds when a vehicle is in the way.",
			{
				{"points", McpParamType::String, "The ends and all corners as x,y with a space between them: '10,20 10,35 22,35'", true},
				McpRoadTypeParam(),
			}, BuildRoadPath);
}
