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
#include "order_type.h"
#include "rail_type.h"
#include "road_type.h"
#include "station_type.h"
#include "tilearea_type.h"
#include "track_type.h"

struct RoadStopSpec;
struct StationSpec;

static constexpr std::string_view MCP_DIRECTION_HELP = "north-east is towards smaller x, south-west towards larger x, north-west towards smaller y, south-east towards larger y";

static constexpr int64_t MCP_MAX_VEHICLES = 100; ///< Largest number of vehicles for one call.

extern const std::vector<std::string_view> MCP_DIRECTIONS;
extern const std::vector<std::string_view> MCP_TRACKS;

/** A choice of a parameter, and its value in the game. */
template <typename T>
struct McpChoice {
	std::string_view name;
	T value;
};

/** Get the allowed values of a parameter. */
template <typename T, size_t N>
std::vector<std::string_view> McpChoiceNames(const McpChoice<T> (&choices)[N])
{
	std::vector<std::string_view> names;
	for (const McpChoice<T> &choice : choices) names.push_back(choice.name);
	return names;
}

/** Get the value of an argument, which was already checked to be one of the names. */
template <typename T, size_t N>
T McpChoiceArg(const McpChoice<T> (&choices)[N], const std::string &name)
{
	return std::ranges::find(choices, name, &McpChoice<T>::name)->value;
}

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
Vehicle *McpOwnVehicle(int64_t id, bool unit = false);
Vehicle *McpVehicleArg(const McpArgs &args, const char *name = "vehicle_id");
std::vector<VehicleID> McpVehiclesArg(const McpArgs &args, bool unit = false);
VehicleOrderID McpOrderArg(const McpArgs &args, const char *name, const Vehicle *v);
std::vector<TileIndex> McpParsePoints(const std::string &text);
const Engine *McpBuyableEngineArg(const McpArgs &args);
std::string McpNewNameArg(const McpArgs &args, uint max_length_chars, const char *key = "name");

/** Whether a new station part joins an existing station, as in the commands. */
struct McpJoinArg {
	StationID station = StationID::Invalid(); ///< Station to join.
	bool adjacent = false;                    ///< Whether other stations next to it are ignored.

	McpJoinArg(const McpArgs &args);
};

/** A refit of a vehicle for a cargo; some models have several for the same one. */
struct McpRefitVariant {
	uint8_t subtype = 0;                 ///< Subtype of the cargo in the refit command.
	std::string text{};                  ///< How the model calls it, empty if it has only this one.
	uint capacity = 0;                   ///< What the whole vehicle can carry then.
	Money cost = 0;                      ///< Cost of the refit.
	bool is_default = false;             ///< Whether it is used when none is chosen.
	bool is_present = false;             ///< Whether an existing vehicle has it now.
	uint length = 0;                     ///< Length, in the units of vehicles; 0 if it is not known.
	std::optional<Money> running_cost{}; ///< Running costs per year, if they are known.

	/* Only of models, and power and weight only of trains and road vehicles. */
	uint loading_speed = 0;                     ///< Cargo which is loaded in a step.
	std::optional<uint16_t> cargo_age_period{}; ///< Time in which the cargo ages, see EngineInfo::cargo_age_period.
	uint weight = 0;                            ///< Weight without cargo in t.
	uint cargo_weight = 0;                      ///< Weight of the cargo of a full vehicle in t.
	uint power = 0;                             ///< Power in hp.
	uint tractive_effort = 0;                   ///< Maximum tractive effort in N.
};

/* Refits. */
std::vector<McpRefitVariant> McpVehicleRefitVariants(const Vehicle *vehicle, CargoType cargo);
CommandCost McpTestEngine(const Engine *e, const std::vector<CargoType> &cargoes, TileIndex depot, std::vector<std::vector<McpRefitVariant>> &variants);
std::vector<McpRefitVariant> McpEngineRefitVariants(const Engine *e, CargoType cargo, TileIndex depot, Money *price = nullptr);
uint8_t McpUnitsToRefit(const Engine *e);
bool McpHasRefitChoice(const McpArgs &args);
const McpRefitVariant &McpChooseRefit(const McpArgs &args, const std::vector<McpRefitVariant> &variants, const std::string &what);
void McpAddRefitParams(std::vector<McpParam> &params, const std::string &otherwise);
McpJson McpRefitState(const Vehicle *v, CargoType cargo, bool only_unit = false);

/* Designs of stations; nullptr stands for the default graphics. */
McpJson McpDesignToJson(const RoadStopSpec *spec);
McpJson McpDesignToJson(const StationSpec *spec);
const RoadStopSpec *McpRoadStopDesignArg(const McpArgs &args, RoadStopType type, bool drive_through, RoadType rt);
const RoadStopSpec *McpRoadWaypointDesignArg(const McpArgs &args, TileIndex tile);
const StationSpec *McpRailStationDesignArg(const McpArgs &args, uint platforms, uint length, RailType rt);
const StationSpec *McpRailWaypointDesignArg(const McpArgs &args, TileIndex tile);
void McpAddDesignParams(std::vector<McpParam> &params, std::string_view what);
void McpAddBuiltDesign(McpJson &json, TileIndex tile);

/* Parameters. */
McpParam McpCoordinateParam(std::string_view name, std::string description, bool required);
std::vector<McpParam> McpTileParams(std::string description, std::vector<McpParam> more = {});
std::vector<McpParam> McpLineParams(std::string from, std::string to, bool to_required, std::vector<McpParam> more = {});
McpParam McpRailTypeParam();
McpParam McpRoadTypeParam();
McpParam McpVehicleIdsParam(std::string description, bool required = true);

void McpAddActTool(std::vector<McpToolDef> &tools, std::string_view name, std::string_view title, std::string description, std::vector<McpParam> params, std::function<McpGameAction(const McpArgs &)> act, bool destructive = false);
void McpDescribeStation(McpJson &json, const TileArea &area);
void McpDescribeNewVehicles(McpJson &json, const std::vector<CommandCost> &results);
std::string McpWhatVehicle(VehicleID id);

#endif /* MCP_TOOLS_BUILD_H */
