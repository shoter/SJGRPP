/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_build.h Things shared by the tools of the MCP server which change the game. */

#ifndef MCP_TOOLS_BUILD_H
#define MCP_TOOLS_BUILD_H

#include "mcp_tools_internal.h"
#include "rail_type.h"
#include "road_type.h"
#include "station_type.h"
#include "tilearea_type.h"
#include "track_type.h"

static constexpr std::string_view MCP_DIRECTION_HELP = "north-east is towards smaller x, south-west towards larger x, north-west towards smaller y, south-east towards larger y";

extern const std::vector<std::string_view> MCP_TRACKS;

/* Arguments. */
size_t McpIndexOf(const std::vector<std::string_view> &values, const std::string &value);
TileIndex McpTileArg(const McpArgs &args, const char *name_x, const char *name_y);
TileIndex McpTileArg(const McpArgs &args);
TileIndex McpEndTileArg(const McpArgs &args);
TileArea McpActionAreaArg(TileIndex start, TileIndex end);
RailType McpRailTypeArg(const McpArgs &args);
RoadType McpRoadTypeArg(const McpArgs &args);
Track McpTrackArg(const McpArgs &args, TileIndex start, TileIndex end);
TileIndex McpDepotArg(const McpArgs &args, VehicleType vehicle_type, const std::string &name);

/** Whether a new station part joins an existing station, as in the commands. */
struct McpJoinArg {
	StationID station = StationID::Invalid(); ///< Station to join.
	bool adjacent = false;                    ///< Whether other stations next to it are ignored.

	McpJoinArg(const McpArgs &args);
};

/* Parameters. */
McpParam McpCoordinateParam(std::string_view name, std::string description, bool required);
std::vector<McpParam> McpTileParams(std::string description, std::vector<McpParam> more = {});
std::vector<McpParam> McpLineParams(std::string from, std::string to, bool to_required, std::vector<McpParam> more = {});
McpParam McpRailTypeParam();
McpParam McpRoadTypeParam();

void McpAddActTool(std::vector<McpToolDef> &tools, std::string_view name, std::string_view title, std::string description, std::vector<McpParam> params, std::function<McpGameAction(const McpArgs &)> act, bool destructive = false);
void McpDescribeStation(McpJson &json, const TileArea &area);

#endif /* MCP_TOOLS_BUILD_H */
