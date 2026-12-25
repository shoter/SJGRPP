/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_road.h Search for the way of road vehicles between two places, for the MCP server. */

#ifndef MCP_TOOLS_ROAD_H
#define MCP_TOOLS_ROAD_H

#include "mcp_path_search.h"
#include "mcp_tools_internal.h"
#include "bridge.h"
#include "direction_type.h"
#include "road_type.h"
#include "station_type.h"
#include "tilearea_type.h"
#include "vehicle_type.h"

/** For which vehicles a road path is. */
struct McpRoadUser {
	RoadType type = INVALID_ROADTYPE;       ///< Road type of the vehicles.
	RoadTypes usable{};                     ///< Road types on which they can drive.
	RoadType build_type = INVALID_ROADTYPE; ///< What to build where a road is missing, invalid if the company can build none.
	std::optional<bool> bus{};              ///< Whether they use bus or truck stops, if that is known.

	McpRoadUser() = default;
	McpRoadUser(RoadType type);
};

/** An end of a road path. */
struct McpRoadEnd {
	std::vector<TileIndex> tiles;           ///< Any of these tiles.
	StationID station = StationID::Invalid(); ///< The station they belong to, if it was given.
};

/** Something which has to be built for a road path. */
struct McpRoadPiece {
	std::vector<McpPoint> points; ///< The points of a road, or the two ends of a bridge.
	uint tiles = 0;               ///< Number of tiles on which something is built.
	Money cost = 0;
	std::optional<BridgeType> bridge{};
};

/** A way for road vehicles. */
struct McpRoadPath {
	std::vector<TileIndex> tiles;       ///< The tiles, without those on bridges and in tunnels.
	uint length = 0;                    ///< Length in tiles.
	std::vector<McpRoadPiece> missing;  ///< What has to be built first, in this order.
	Money cost = 0;                     ///< Cost of that.

	std::string Corners() const;
	uint AverageSpeed(const McpRoadUser &user, uint max_speed) const;
};

/** Finds the way of road vehicles, over existing roads if there is one, else the cheapest one with new roads. */
class McpRoadPathFinder {
	McpRoadUser user;
	McpRoadEnd from;
	McpRoadEnd to;
	TileArea goal_area;
	bool build = false;       ///< Whether new roads are considered now.
	bool may_build;           ///< Whether they are considered if there is no way without.
	int64_t tile_cost = 1;    ///< What driving over a tile counts, compared with the cost of building.
	int64_t estimate_factor = 1;
	uint conflicts = 0;       ///< How often the search was done again because of #AvoidConflict.
	McpPathSearch search;
	robin_hood::unordered_flat_map<uint64_t, int64_t> build_costs; ///< Known costs of road pieces, -1 when they cannot be built.

	void Start();
	void GetLinks(McpPathSearch::Node node, std::vector<McpPathSearch::Link> &links);
	void AddBridge(TileIndex tile, DiagDirection dir, std::vector<McpPathSearch::Link> &links);
	int64_t BuildCost(TileIndex tile, RoadBits bits);
	int64_t LeaveCost(TileIndex tile, DiagDirection enter, DiagDirection exit);
	int64_t ArriveCost(TileIndex tile, DiagDirection enter);
	bool IsEnd(TileIndex tile) const;
	bool AvoidConflict();
	void MakePath();

public:
	bool connected = false;           ///< Whether there is a way over existing roads.
	bool gave_up = false;             ///< Whether the search for new roads became too large.
	bool approximate = false;         ///< Whether there can be a cheaper way to build.
	std::optional<McpRoadPath> path;  ///< The way, if there is one.
	size_t max_nodes;                 ///< Largest number of nodes of a search.

	McpRoadPathFinder(const McpRoadUser &user, McpRoadEnd from, McpRoadEnd to, bool may_build, size_t max_nodes = 1'500'000);
	McpRoadPathFinder(const McpRoadPathFinder &) = delete;
	bool Step(std::chrono::steady_clock::time_point deadline);
	uint DistanceToGoal(TileIndex tile) const;
};

/** What a road needs on a tile. */
struct McpRoadTile {
	TileIndex tile;
	RoadBits bits; ///< All halves, also those which are already there.
};

std::vector<McpRoadTile> McpRoadTiles(const std::vector<TileIndex> &points, bool whole_ends);
CommandCost McpTestRoadTile(TileIndex tile, RoadBits bits, RoadType rt);
std::string McpRoadTileError(CommandCost &result, TileIndex tile, RoadBits bits, RoadType rt);

McpRoadUser McpRoadUserArg(const McpArgs &args);
McpRoadEnd McpRoadEndArg(const McpArgs &args, const std::string &prefix, const McpRoadUser &user);
McpJson McpRoadEndToJson(const McpRoadEnd &end, TileIndex tile);
McpJson McpMissingRoadToJson(const McpRoadPath &path);
void McpAddRoadEndParams(std::vector<McpParam> &params);

#endif /* MCP_TOOLS_ROAD_H */
