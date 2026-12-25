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
static constexpr uint MAX_CONFLICTS = 20;           ///< How often a path is searched again because it crosses itself where that is not possible.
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

	const CommandCost result = McpTestRoadTile(tile, bits, this->user.build_type);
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

/**
 * Check the tiles which the path crosses more than once. Each time was tested on its own, but a slope can allow a road in both
 * directions and no crossing of them. If there is such a tile, the search has to be done again without this crossing.
 * @return Whether there was one.
 */
bool McpRoadPathFinder::AvoidConflict()
{
	const RoadTramType rtt = GetRoadTramType(this->user.type);
	const std::vector<McpPathSearch::PathNode> nodes = this->search.GetPath();
	robin_hood::unordered_flat_map<uint32_t, RoadBits> visited;
	for (size_t i = 0; i < nodes.size(); i++) {
		const TileIndex tile{static_cast<uint32_t>(nodes[i].node >> 3)};
		const uint8_t enter = nodes[i].node & 7;
		if (i + 1 < nodes.size() && nodes[i + 1].data != 0) continue; // A new bridge begins here.
		RoadBits bits;
		if (enter != START_DIR) bits.Set(DiagDirToRoadBits(ReverseDiagDir(static_cast<DiagDirection>(enter))));
		if (i + 1 < nodes.size()) bits.Set(DiagDirToRoadBits(static_cast<DiagDirection>(nodes[i + 1].node & 7)));

		auto [it, is_new] = visited.try_emplace(tile.base(), bits);
		if (is_new) continue;
		const RoadBits all = it->second | bits;
		if (IsRoadStructure(tile) || GetAnyRoadBits(tile, rtt, false).All(all)) continue;
		const CommandCost result = McpTestRoadTile(tile, all, this->user.build_type);
		if (result.Succeeded() || McpIsVehicleInTheWay(result)) continue;
		/* Only what has to be built can be avoided. */
		const RoadBits avoid = GetAnyRoadBits(tile, rtt, false).All(bits) ? it->second : bits;
		this->build_costs[static_cast<uint64_t>(tile.base()) << 4 | avoid.base()] = -1;
		return true;
	}
	return false;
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
				if (this->build && this->AvoidConflict()) {
					if (++this->conflicts > MAX_CONFLICTS) {
						this->gave_up = true;
						return true;
					}
					this->Start();
					continue;
				}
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

/** Get the halves of a tile which a new road needs and which are not there. */
static RoadBits MissingBits(TileIndex tile, RoadBits bits, RoadTramType rtt)
{
	return RoadBits{bits}.Reset(GetAnyRoadBits(tile, rtt, false));
}

/** Add what a road needs on a tile. A tile where several parts of the road meet is only once in the list, with all of its halves. */
static void AddRoadTile(std::vector<McpRoadTile> &tiles, robin_hood::unordered_flat_map<uint32_t, size_t> &index, TileIndex tile, RoadBits bits)
{
	auto [it, is_new] = index.try_emplace(tile.base(), tiles.size());
	if (is_new) {
		tiles.push_back({tile, bits});
	} else {
		tiles[it->second].bits.Set(bits);
	}
}

/**
 * Get what a road along corners needs on each tile, without looking at what is there.
 * @param points The ends and corners.
 * @param whole_ends Whether it goes on to the outer edges of the tiles at its ends.
 * @return The tiles, empty if the corners are not on straight lines.
 */
std::vector<McpRoadTile> McpRoadTiles(const std::vector<TileIndex> &points, bool whole_ends)
{
	std::vector<McpRoadTile> tiles;
	robin_hood::unordered_flat_map<uint32_t, size_t> index;
	for (size_t i = 0; i + 1 < points.size(); i++) {
		const DiagDirection dir = DiagdirBetweenTiles(points[i], points[i + 1]);
		if (dir == DiagDirection::Invalid) return {};
		const RoadBits ahead = DiagDirToRoadBits(dir), back = DiagDirToRoadBits(ReverseDiagDir(dir));
		for (TileIndex tile = points[i];; tile += TileOffsByDiagDir(dir)) {
			RoadBits bits;
			if (tile != points[i] || (whole_ends && i == 0)) bits.Set(back);
			if (tile != points[i + 1] || (whole_ends && i + 2 == points.size())) bits.Set(ahead);
			AddRoadTile(tiles, index, tile, bits);
			if (tile == points[i + 1]) break;
		}
	}
	return tiles;
}

/** Describe the slope of a tile: which of its corners are raised. */
static std::string SlopeText(TileIndex tile)
{
	static constexpr std::pair<Slope, std::string_view> CORNERS[] = {{SLOPE_N, "north"}, {SLOPE_E, "east"}, {SLOPE_S, "south"}, {SLOPE_W, "west"}};
	const Slope slope = GetTileSlope(tile);
	if (slope == SLOPE_FLAT) return "flat land";
	const Slope corners = IsSteepSlope(slope) ? SlopeWithOneCornerRaised(GetHighestSlopeCorner(slope)) : slope;
	std::string text;
	for (const auto &[corner, name] : CORNERS) {
		if ((corners & corner) != SLOPE_FLAT) text += fmt::format("{}{}", text.empty() ? "" : " and ", name);
	}
	if (IsSteepSlope(slope)) return fmt::format("steep slope with the {} corner highest", text);
	return text + (IsSlopeWithOneCornerRaised(slope) ? " corner raised" : " corners raised");
}

/**
 * Test a road on one tile with the command of the game, with everything the road needs there at once. A tile can allow each
 * half or each direction on its own, but not all of them together, so testing the parts of a road one after the other is not enough.
 */
CommandCost McpTestRoadTile(TileIndex tile, RoadBits bits, RoadType rt)
{
	return Command<Commands::BuildRoad>::Do(TEST_FLAGS, tile, bits, rt, DisallowedRoadDirections{}, TownID::Invalid(), BuildRoadFlags::NoCustomBridgeHeads);
}

/**
 * Describe why a road is not possible on a tile.
 * @param result The result of #McpTestRoadTile.
 * @param tile The tile.
 * @param bits Everything the road needs there.
 * @param rt Type of the road.
 */
std::string McpRoadTileError(CommandCost &result, TileIndex tile, RoadBits bits, RoadType rt)
{
	const std::string where = fmt::format("({}, {}): ", TileX(tile), TileY(tile));
	if (result.GetErrorMessage() != STR_ERROR_LAND_SLOPED_IN_WRONG_DIRECTION || IsTileType(tile, TileType::Railway)) return fmt::format("{}{} ({})", where, McpFailureText(result), SlopeText(tile));

	const RoadTramType rtt = GetRoadTramType(rt);
	bits.Set(GetAnyRoadBits(tile, rtt, false));
	const std::string_view what = CountBits(bits) == 1 ? "end" : CountBits(bits) > 2 ? "have a junction" : IsStraightRoad(bits) ? "go straight on" : "turn";
	const bool other = GetAnyRoadBits(tile, OtherRoadTramType(rtt), false).Any();
	return fmt::format("{}{} cannot {} here{}, {}", where, rtt == RoadTramType::Tram ? "a tram track" : "a road", what,
			!other ? "" : rtt == RoadTramType::Tram ? " together with the road which is there" : " together with the tram track which is there", SlopeText(tile));
}

/** Remembers what the commands of a new road have changed, to be able to undo exactly that. */
class RoadUndo {
	/** A tile before a command was given. */
	struct Tile {
		TileIndex tile;
		RoadBits could_add; ///< What the command can add there.
		RoadBits before;    ///< What was there.
		RoadType type;      ///< Type of the road which was there.
	};

	/** A command. */
	struct Part {
		std::vector<Tile> tiles;
		bool failed = false;
		bool succeeded = false;
	};

	const RoadType rt;
	const RoadTramType rtt;
	std::map<size_t, Part> parts; ///< The commands which were given.

	/** Call a function for each tile with what was added there. */
	template <typename F>
	void ForEach(F func) const
	{
		for (const auto &[_, part] : this->parts) {
			if (part.failed) continue;
			for (const Tile &t : part.tiles) {
				const RoadBits now = GetAnyRoadBits(t.tile, this->rtt, false);
				if (now.None()) continue;
				/* A half of somebody else on a tile which was empty, or while the result is not known, is not from here. */
				if ((t.before.None() || !part.succeeded) && GetRoadOwner(t.tile, this->rtt) != _local_company) continue;
				func(t, (now & t.could_add).Reset(t.before));
			}
		}
	}

public:
	RoadUndo(RoadType rt) : rt(rt), rtt(GetRoadTramType(rt)) {}

	/** A command is given now. */
	void OnGive(size_t step, const std::vector<McpRoadTile> &tiles)
	{
		Part part;
		for (const auto &[tile, bits] : tiles) {
			/* On slopes, crossings and stops the game completes a half to a straight road. */
			const bool road = MayHaveRoad(tile) && HasTileRoadType(tile, this->rtt);
			part.tiles.push_back({tile, bits | MirrorRoadBits(bits), GetAnyRoadBits(tile, this->rtt, false), road ? GetRoadType(tile, this->rtt) : INVALID_ROADTYPE});
		}
		this->parts[step] = std::move(part);
	}

	/** The result of a command is known. */
	void OnResult(size_t step, bool success)
	{
		this->parts[step].succeeded = success;
		this->parts[step].failed = !success;
	}

	/** Get the tiles on which something is left. */
	std::vector<McpPoint> Left() const
	{
		std::set<McpPoint> tiles;
		this->ForEach([&](const Tile &t, RoadBits added) {
			if (added.Any() || (t.before.Any() && GetRoadType(t.tile, this->rtt) != t.type)) tiles.insert(ToPoint(t.tile));
		});
		return {tiles.begin(), tiles.end()};
	}

	/** Get the commands which remove what is there. */
	std::vector<McpActionStep> Steps() const
	{
		McpGameAction action;
		std::map<TileIndex, RoadBits> added_bits;
		this->ForEach([&](const Tile &t, RoadBits added) {
			if (added.Any()) {
				added_bits[t.tile] = added;
			} else if (t.before.Any() && GetRoadType(t.tile, this->rtt) != t.type) {
				/* A better type of road also replaces what was on the tile. */
				action.Add<Commands::ConvertRoad>(t.tile, true, t.tile, t.type, false);
			}
		});

		for (const Axis axis : {Axis::X, Axis::Y}) {
			/* The command takes the tiles from the north. */
			const RoadBits south = DiagDirToRoadBits(AxisToDiagDir(axis));
			const RoadBits north = MirrorRoadBits(south);
			std::set<TileIndex> done;
			for (const auto &[first, bits] : added_bits) {
				if (!bits.Any(north | south) || done.contains(first)) continue;
				TileIndex last = first;
				while (added_bits[last].Any(south)) {
					const auto next = added_bits.find(last + TileOffsByAxis(axis));
					if (next == added_bits.end() || !next->second.Any(north)) break;
					last = next->first;
					done.insert(last);
				}
				action.Add<Commands::RemoveRoadLong>(last, true, first, this->rt, axis, !bits.Any(north), added_bits[last].Any(south));
			}
		}
		return std::move(action.steps);
	}
};

/**
 * Add what a straight road needs on its tiles, from the centre of a tile to that of another one.
 * Stops, depots, bridges and tunnels at the ends are connected.
 */
static void AddStraightRoad(std::vector<McpRoadTile> &tiles, robin_hood::unordered_flat_map<uint32_t, size_t> &index, TileIndex start, TileIndex end, DiagDirection dir, RoadTramType rtt)
{
	const DiagDirection back = ReverseDiagDir(dir);
	auto check_structure = [&](TileIndex tile, DiagDirection side) {
		if (!IsRoadStructure(tile)) return;
		if (!HasRoadTo(tile, side, rtt)) throw McpToolError{fmt::format("What is at ({}, {}) has no road of this kind to this side, so it cannot be connected here", TileX(tile), TileY(tile))};
	};
	check_structure(start, dir);
	check_structure(end, back);
	for (TileIndex tile = start;; tile += TileOffsByDiagDir(dir)) {
		RoadBits bits;
		if (tile != start) bits.Set(DiagDirToRoadBits(back));
		if (tile != end) bits.Set(DiagDirToRoadBits(dir));
		AddRoadTile(tiles, index, tile, bits);
		if (tile == end) break;
	}
}

/** Get what the road of the arguments of build_road_path needs on each tile, using bridges and tunnels which are there. */
static std::vector<McpRoadTile> RoadPathTiles(const std::vector<TileIndex> &points, RoadTramType rtt)
{
	std::vector<McpRoadTile> tiles;
	robin_hood::unordered_flat_map<uint32_t, size_t> index;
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
			if (from != tile) AddStraightRoad(tiles, index, from, tile, dir, rtt);
			from = tile = other;
			if (tile == end) break;
		}
		if (from != end) AddStraightRoad(tiles, index, from, end, dir, rtt);
	}
	return tiles;
}

/**
 * Add the commands which build a road. Every tile is a part of only one command, which builds all halves the road needs there,
 * so testing the commands also tests corners and crossings as they will be, and every tile is cleared and paid once.
 */
static void AddRoadCommands(McpGameAction &action, const std::vector<McpRoadTile> &tiles, RoadType rt, const std::shared_ptr<RoadUndo> &undo)
{
	const RoadTramType rtt = GetRoadTramType(rt);
	/* What is added to the road of somebody else cannot always be removed again, so do that when the rest is there. */
	std::vector<McpActionStep> on_foreign_roads;
	auto is_foreign = [rtt](const McpRoadTile &t) {
		return MayHaveRoad(t.tile) && HasTileRoadType(t.tile, rtt) && GetRoadOwner(t.tile, rtt) != _local_company && MissingBits(t.tile, t.bits, rtt).Any();
	};
	size_t next_id = 0;
	auto is_missing = [&](size_t i) { return MissingBits(tiles[i].tile, tiles[i].bits, rtt).Any(); };
	for (size_t i = 0; i < tiles.size(); i++) {
		if (!is_missing(i)) continue;

		/* Straight roads are built with one command. */
		size_t last = i;
		DiagDirection dir = DiagDirection::Invalid;
		if (i + 1 < tiles.size() && DistanceManhattan(tiles[i].tile, tiles[i + 1].tile) == 1) dir = DiagdirBetweenTiles(tiles[i].tile, tiles[i + 1].tile);
		if (dir != DiagDirection::Invalid) {
			const RoadBits axis = AxisToRoadBits(DiagDirToAxis(dir));
			const RoadBits ahead = DiagDirToRoadBits(dir), back = DiagDirToRoadBits(ReverseDiagDir(dir));
			auto is_straight = [&](size_t j) { return axis.All(tiles[j].bits); };
			while (is_straight(last) && last + 1 < tiles.size() && tiles[last + 1].tile == tiles[last].tile + TileOffsByDiagDir(dir) &&
					is_straight(last + 1) && tiles[last].bits.Any(ahead) && tiles[last + 1].bits.Any(back)) last++;
			while (!is_missing(last)) last--;
		}

		const std::vector<McpRoadTile> part(tiles.begin() + i, tiles.begin() + last + 1);
		const auto &[first_tile, first_bits] = part.front();
		const auto &[last_tile, last_bits] = part.back();
		if (part.size() == 1) {
			action.Add<Commands::BuildRoad>(first_tile, false, first_bits, rt, DisallowedRoadDirections{}, TownID::Invalid(), BuildRoadFlags::NoCustomBridgeHeads);
		} else {
			/* The command counts the halves of the tiles from the north. */
			const bool southwards = first_tile < last_tile;
			const bool whole_start = CountBits(first_bits) == 2, whole_end = CountBits(last_bits) == 2;
			action.Add<Commands::BuildRoadLong>(last_tile, false, first_tile, rt, DiagDirToAxis(dir), DisallowedRoadDirections{}, southwards != whole_start, southwards == whole_end, true);
		}

		McpActionStep &step = action.steps.back();
		const size_t id = next_id++;
		step.what = fmt::format("({}, {}) to ({}, {})", TileX(first_tile), TileY(first_tile), TileX(last_tile), TileY(last_tile));
		step.needed = [part, rtt]() { return std::ranges::any_of(part, [rtt](const McpRoadTile &t) { return MissingBits(t.tile, t.bits, rtt).Any(); }); };
		step.explain = [part, rt, rtt]() -> std::string {
			AutoRestoreBackup cur_company(_current_company, _local_company);
			for (const auto &[tile, bits] : part) {
				if (MissingBits(tile, bits, rtt).None()) continue;
				CommandCost result = McpTestRoadTile(tile, bits, rt);
				if (result.Failed()) return McpRoadTileError(result, tile, bits, rt);
			}
			return {};
		};
		step.on_give = [undo, id, part]() { undo->OnGive(id, part); };
		step.on_result = [undo, id](bool success) { undo->OnResult(id, success); };
		if (std::ranges::any_of(part, is_foreign)) {
			on_foreign_roads.push_back(std::move(step));
			action.steps.pop_back();
		}
		i = last;
	}
	std::ranges::move(on_foreign_roads, std::back_inserter(action.steps));
}

static McpGameAction BuildRoadPath(const McpArgs &args)
{
	static constexpr size_t MAX_CORNERS = 200;
	const std::vector<TileIndex> points = McpParsePoints(args.Str("points"));
	if (points.size() > MAX_CORNERS) throw McpToolError{fmt::format("At most {} points are possible in one call", MAX_CORNERS)};
	const RoadType rt = McpRoadTypeArg(args);
	const std::vector<McpRoadTile> road = RoadPathTiles(points, GetRoadTramType(rt));

	McpGameAction action;
	auto undo = std::make_shared<RoadUndo>(rt);
	AddRoadCommands(action, road, rt, undo);
	if (action.steps.empty()) throw McpToolError{"All of this road is already there"};

	const size_t tiles = std::ranges::count_if(road, [rtt = GetRoadTramType(rt)](const McpRoadTile &t) { return MissingBits(t.tile, t.bits, rtt).Any(); });
	action.all_or_nothing = true;
	action.retry_vehicle_in_way = VEHICLE_IN_WAY_TIME;
	action.undo = [undo]() { return undo->Steps(); };
	action.describe_estimate = [rt, tiles](McpJson &json) {
		json["road_type"] = McpText(GetRoadTypeInfo(rt)->strings.name);
		json["tiles_with_new_road"] = tiles;
	};
	action.describe = [rt, tiles, undo](McpJson &json, const std::vector<CommandCost> &) {
		json["road_type"] = McpText(GetRoadTypeInfo(rt)->strings.name);
		if (json["done"].get<bool>()) {
			json["tiles_with_new_road"] = tiles;
		} else if (const std::vector<McpPoint> left = undo->Left(); !left.empty()) {
			json["left_behind"] = McpTileRows(left);
			json["note"] = "Not all of the new road could be removed again: 'left_behind' tells where some of it still is. 'cost' and 'net_total' are what was charged for building and removing together";
		} else {
			json["note"] = "The new road was removed again. 'cost' and 'net_total' are what was charged for building and removing together";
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
			"Build a road or tram track along a list of corners, for example a missing piece from find_road_path. Parts which already exist, also bridges and tunnels, are used. A stop, depot or bridge at an end is connected. Every tile is tested first with everything the road needs there, such as both halves of a corner: when one is not possible, nothing is built and nothing is paid, and the error names the tile. "
			"Waits some seconds when a vehicle is in the way. If building still fails on the way, for example because somebody else was faster, exactly what was built is removed again; "
			"building and removing cost money, which the result tells, and trees and fields which were cleared do not come back.",
			{
				{"points", McpParamType::String, "The ends and all corners as x,y with a space between them: '10,20 10,35 22,35'", true},
				McpRoadTypeParam(),
			}, BuildRoadPath);
}
