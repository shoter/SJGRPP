/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_construction.cpp Tools of the MCP server which remove and convert what was built, and build bridges, tunnels, waypoints and waterways. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "bridge.h"
#include "bridge_map.h"
#include "company_func.h"
#include "landscape_cmd.h"
#include "map_func.h"
#include "newgrf_roadstop.h"
#include "newgrf_station.h"
#include "rail.h"
#include "rail_cmd.h"
#include "road.h"
#include "road_cmd.h"
#include "road_func.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_cmd.h"
#include "station_map.h"
#include "tunnel_map.h"
#include "tunnelbridge.h"
#include "tunnelbridge_cmd.h"
#include "water_cmd.h"
#include "waypoint_base.h"
#include "waypoint_cmd.h"
#include "waypoint_func.h"

#include <set>

#include "safeguards.h"

static const std::vector<std::string_view> AXES{"x", "y"}; ///< In the order of #Axis.

/* ---- Remove ---- */

static McpGameAction RemoveRail(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	const Track track = McpTrackArg(args, start, end);

	McpGameAction action;
	action.Add<Commands::RemoveRailLong>(end, false, start, track);
	return action;
}

/** Get any road or tram type the company can build: to remove one, only the difference between road and tram matters. */
static RoadType AnyRoadType(bool tram)
{
	for (RoadType rt : _sorted_roadtypes) {
		if (RoadTypeIsTram(rt) == tram && HasRoadTypeAvail(_local_company, rt)) return rt;
	}
	throw McpToolError{tram ? "The company cannot build tram tracks, so it cannot remove any" : "The company cannot build roads, so it cannot remove any"};
}

static McpGameAction RemoveRoad(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	const RoadType rt = AnyRoadType(args.Bool("tram", false));
	const bool single = start == end;
	if (!single && TileX(start) != TileX(end) && TileY(start) != TileY(end)) throw McpToolError{"A road goes from one tile to another one with the same x or the same y"};
	if (single != args.Has("axis")) throw McpToolError{"Give 'axis' for a single tile, and only then"};

	const Axis axis = single ? static_cast<Axis>(McpIndexOf(AXES, args.Str("axis"))) : (TileY(start) == TileY(end) ? Axis::X : Axis::Y);
	/* The same halves of the end tiles as in build_road. */
	const bool southwards = start < end;
	const bool whole = single || args.Bool("whole_end_tiles", false);

	McpGameAction action;
	action.Add<Commands::RemoveRoadLong>(end, false, start, rt, axis, southwards != whole && !single, southwards == whole || single);
	return action;
}

static McpGameAction RemoveSignals(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	const Track track = McpTrackArg(args, start, end);
	const RemoveSignalFlags flags = args.Bool("with_routing_restrictions", false) ? RemoveSignalFlags::None : RemoveSignalFlags::NoRemoveRestricted;

	McpGameAction action;
	action.Add<Commands::RemoveSignalLong>(start, false, end, track, SignalDragFlags::None, flags);
	return action;
}

static McpGameAction RemoveStationPart(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	const TileArea area = McpActionAreaArg(start, end);
	if (area.w > UINT8_MAX || area.h > UINT8_MAX) throw McpToolError{fmt::format("The area can be at most {} tiles long and wide", UINT8_MAX)};
	const bool keep_track = args.Bool("keep_track", false);

	bool rail = false, rail_waypoint = false, road = false, road_waypoint = false;
	std::set<TileIndex> others; // One tile of each dock, airport and buoy: they can only be removed as a whole.
	for (TileIndex tile : area) {
		if (!IsTileType(tile, TileType::Station)) continue;
		const BaseStation *st = BaseStation::GetByTile(tile);
		if (st->owner != _local_company && !IsBuoy(tile)) throw McpToolError{fmt::format("The station at ({}, {}) does not belong to the company", TileX(tile), TileY(tile))};

		switch (GetStationType(tile)) {
			case StationType::Rail: rail = true; break;
			case StationType::RailWaypoint: rail_waypoint = true; break;
			case StationType::Bus:
			case StationType::Truck: road = true; break;
			case StationType::RoadWaypoint: road_waypoint = true; break;
			case StationType::Airport: others.insert(Station::From(st)->airport.tile); break;
			case StationType::Buoy: others.insert(tile); break;
			case StationType::Dock:
				/* The part on the slope stands for both. */
				if (IsDockWaterPart(tile)) {
					for (DiagDirection dir : EnumRange(DiagDirection::End)) {
						const TileIndex land = tile + TileOffsByDiagDir(dir);
						if (IsValidTile(land) && IsDockTile(land) && !IsDockWaterPart(land) && GetDockDirection(land) == ReverseDiagDir(dir)) others.insert(land);
					}
				} else {
					others.insert(tile);
				}
				break;

			default: throw McpToolError{fmt::format("The station at ({}, {}) cannot be removed", TileX(tile), TileY(tile))};
		}
	}

	McpGameAction action;
	if (rail) action.Add<Commands::RemoveFromRailStation>(start, false, end, keep_track);
	if (rail_waypoint) action.Add<Commands::RemoveFromRailWaypoint>(start, false, end, keep_track);
	if (road) action.Add<Commands::RemoveRoadStop>(area.tile, false, static_cast<uint8_t>(area.w), static_cast<uint8_t>(area.h), RoadStopType::Bus, !keep_track);
	if (road_waypoint) action.Add<Commands::RemoveFromRoadWaypoint>(start, false, end);
	for (TileIndex tile : others) action.Add<Commands::LandscapeClear>(tile, false);
	if (action.steps.empty()) throw McpToolError{"There is no part of a station here"};

	action.describe = [area](McpJson &json, const std::vector<CommandCost> &) {
		uint left = 0;
		for (TileIndex tile : area) {
			if (IsTileType(tile, TileType::Station)) left++;
		}
		json["station_tiles_left_in_area"] = left;
	};
	return action;
}

/* ---- Convert ---- */

static McpGameAction ConvertRail(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	McpActionAreaArg(start, end);
	const RailType rt = McpRailTypeArg(args);

	McpGameAction action;
	action.Add<Commands::ConvertRail>(end, false, start, rt, false);
	action.describe = [rt](McpJson &json, const std::vector<CommandCost> &) { json["rail_type"] = McpText(GetRailTypeInfo(rt)->strings.name); };
	return action;
}

static McpGameAction ConvertRoad(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	McpActionAreaArg(start, end);
	const RoadType rt = McpRoadTypeArg(args);

	McpGameAction action;
	action.Add<Commands::ConvertRoad>(end, false, start, rt, false);
	action.describe = [rt](McpJson &json, const std::vector<CommandCost> &) { json["road_type"] = McpText(GetRoadTypeInfo(rt)->strings.name); };
	return action;
}

/* ---- Bridges and tunnels ---- */

/** Describe a type of bridge. */
static McpJson BridgeTypeToJson(BridgeType type)
{
	const BridgeSpec *spec = GetBridgeSpec(type);
	return {{"bridge_type", type}, {"name", McpText(spec->material)}, {"speed_limit", McpSpeed(spec->speed, VehicleType::Train)}};
}

/** Get the types of bridges which can have a length, without the tiles at the ends. */
static std::vector<BridgeType> PossibleBridgeTypes(uint length)
{
	std::vector<BridgeType> types;
	for (BridgeType type = 0; type < MAX_BRIDGES; type++) {
		if (CheckBridgeAvailability(type, length).Succeeded()) types.push_back(type);
	}
	return types;
}

static McpGameAction BuildBridge(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpTileArg(args, "to_x", "to_y");
	if (start == end || (TileX(start) != TileX(end) && TileY(start) != TileY(end))) throw McpToolError{"A bridge goes from one tile to another one with the same x or the same y"};
	const std::string use = args.Str("for");

	McpGameAction action;
	if (use == "ships") {
		action.Add<Commands::BuildBridge>(end, false, start, TransportType::Water, BridgeType{0}, uint8_t{0}, BuildBridgeFlags::None);
		return action;
	}

	const std::vector<BridgeType> types = PossibleBridgeTypes(GetTunnelBridgeLength(start, end));
	if (types.empty()) throw McpToolError{fmt::format("There is no bridge for a length of {} tiles yet; bridges can have at most {} tiles between their ends in this game", DistanceManhattan(start, end) + 1, _settings_game.construction.max_bridge_length)};
	BridgeType type;
	if (args.Has("bridge_type")) {
		type = static_cast<BridgeType>(args.Int("bridge_type", 0));
		if (std::ranges::find(types, type) == types.end()) {
			std::string names;
			for (BridgeType t : types) names += fmt::format("{}{} ({}, {})", names.empty() ? "" : ", ", t, McpText(GetBridgeSpec(t)->material), McpSpeed(GetBridgeSpec(t)->speed, VehicleType::Train));
			throw McpToolError{fmt::format("The bridge type {} is not possible for this length, possible are (name, speed limit): {}", type, names)};
		}
	} else {
		type = *std::ranges::max_element(types, {}, [](BridgeType t) { return GetBridgeSpec(t)->speed; });
	}

	if (use == "trains") {
		action.Add<Commands::BuildBridge>(end, false, start, TransportType::Rail, type, static_cast<uint8_t>(McpRailTypeArg(args)), BuildBridgeFlags::None);
	} else {
		action.Add<Commands::BuildBridge>(end, false, start, TransportType::Road, type, static_cast<uint8_t>(McpRoadTypeArg(args)), BuildBridgeFlags::None);
	}
	action.describe = [type](McpJson &json, const std::vector<CommandCost> &) { json["bridge"] = BridgeTypeToJson(type); };
	action.describe_estimate = [type, types](McpJson &json) {
		json["bridge"] = BridgeTypeToJson(type);
		McpJson possible = McpJson::array();
		for (BridgeType t : types) possible.push_back(BridgeTypeToJson(t));
		json["possible_bridges"] = std::move(possible);
	};
	return action;
}

/** Describe where a tunnel ends. */
static void DescribeTunnel(McpJson &json, TileIndex start, TileIndex end)
{
	json["other_end"] = McpJson::object();
	McpSetTile(json["other_end"], end);
	json["length"] = DistanceManhattan(start, end) + 1;
}

static McpGameAction BuildTunnel(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const bool rail = args.Str("for") == "trains";

	McpGameAction action;
	action.Add<Commands::BuildTunnel>(start, false, rail ? TransportType::Rail : TransportType::Road, rail ? static_cast<uint8_t>(McpRailTypeArg(args)) : static_cast<uint8_t>(McpRoadTypeArg(args)));
	action.describe = [start](McpJson &json, const std::vector<CommandCost> &) {
		if (IsTunnelTile(start)) DescribeTunnel(json, start, GetOtherTunnelEnd(start));
	};
	action.describe_estimate = [start](McpJson &json) {
		if (_build_tunnel_endtile != INVALID_TILE) DescribeTunnel(json, start, _build_tunnel_endtile);
	};
	return action;
}

/* ---- Waypoints ---- */

/** Describe the waypoint on a tile. */
static void DescribeWaypoint(McpJson &json, TileIndex tile)
{
	if (!IsTileType(tile, TileType::Station)) return;
	const Waypoint *wp = Waypoint::GetIfValid(GetStationIndex(tile));
	if (wp == nullptr) return;
	json["waypoint_id"] = wp->index.base();
	json["waypoint"] = McpCleanText(wp->GetCachedName());
}

static McpGameAction BuildWaypoint(const McpArgs &args)
{
	const TileIndex tile = McpTileArg(args);
	const std::string use = args.Str("for");

	McpGameAction action;
	McpJson design;
	if (use == "ships") {
		if (args.Has("design") || args.Has("copy_design_from")) throw McpToolError{"Buoys have no designs", true};
		action.Add<Commands::BuildBuoy>(tile, false);
	} else {
		const bool rail = use == "trains";
		const Axis axis = rail ? GetAxisForNewWaypoint(tile) : GetAxisForNewRoadWaypoint(tile);
		if (axis == Axis::Invalid) throw McpToolError{rail ? "A waypoint for trains needs a tile with a single straight railway track, without a crossing or a switch" : "A waypoint for road vehicles needs a tile with a straight road, without a junction"};
		if (rail) {
			const StationSpec *spec = McpRailWaypointDesignArg(args, tile);
			design = McpDesignToJson(spec);
			action.Add<Commands::BuildRailWaypoint>(tile, false, axis, uint8_t{1}, uint8_t{1}, spec != nullptr ? spec->class_index : STAT_CLASS_WAYP, spec != nullptr ? spec->index : uint16_t{0}, StationID::Invalid(), false);
		} else {
			const RoadStopSpec *spec = McpRoadWaypointDesignArg(args, tile);
			design = McpDesignToJson(spec);
			action.Add<Commands::BuildRoadWaypoint>(tile, false, axis, uint8_t{1}, uint8_t{1}, spec != nullptr ? spec->class_index : ROADSTOP_CLASS_WAYP, spec != nullptr ? spec->index : uint16_t{0}, StationID::Invalid(), false);
		}
	}
	if (!design.is_null()) action.describe_estimate = [design](McpJson &json) { json["design"] = design; };
	action.describe = [tile](McpJson &json, const std::vector<CommandCost> &) {
		DescribeWaypoint(json, tile);
		McpAddBuiltDesign(json, tile);
	};
	return action;
}

/* ---- Waterways ---- */

static McpGameAction BuildCanal(const McpArgs &args)
{
	const TileIndex start = McpTileArg(args);
	const TileIndex end = McpEndTileArg(args);
	McpActionAreaArg(start, end);

	McpGameAction action;
	action.Add<Commands::BuildCanal>(end, false, start, WaterClass::Canal, false);
	return action;
}

static McpGameAction BuildLock(const McpArgs &args)
{
	McpGameAction action;
	action.Add<Commands::BuildLock>(McpTileArg(args), false);
	return action;
}

/* ---- List of tools ---- */

void McpAddConstructionTools(std::vector<McpToolDef> &tools)
{
	const McpParam track{"track", McpParamType::String, "Track on the first tile, needed for a single tile and for a diagonal line; see build_rail", false, MCP_TRACKS};
	McpParam to_rail_type = McpRailTypeParam();
	to_rail_type.description = "Name of the new rail type";
	to_rail_type.required = true;
	McpParam to_road_type = McpRoadTypeParam();
	to_road_type.description = "Name of the new road type, or of the new tram type to convert tram tracks";
	to_road_type.required = true;

	McpAddActTool(tools, "remove_rail", "Remove a railway",
			"Remove a straight or diagonal piece of railway and its signals, and nothing else on these tiles: the same arguments as for build_rail remove what it built. Tiles without this track are left out. For stations use remove_station_part, for bridges, tunnels and depots clear_tiles.",
			McpLineParams("First tile", "Last tile, the first one by default", false, {track}), RemoveRail, true);

	McpAddActTool(tools, "remove_road", "Remove a road",
			"Remove a straight piece of road or tram track, and nothing else on these tiles: the same arguments as for build_road remove what it built. Roads of towns can be removed too, which annoys the town.",
			McpLineParams("Tile at one end", "Tile at the other end, with the same x or the same y; the first one by default", false, {
				{"axis", McpParamType::String, "Only for a single tile: which road is removed, 'x' for the one between north-east and south-west", false, AXES},
				{"tram", McpParamType::Boolean, "Remove tram tracks instead of the road"},
				{"whole_end_tiles", McpParamType::Boolean, "Remove up to the outer edges of the first and the last tile instead of their centres"},
			}), RemoveRoad, true);

	McpAddActTool(tools, "remove_signals", "Remove signals",
			"Remove the signals along a straight or diagonal railway, for both directions. The track stays.",
			McpLineParams("First tile", "Last tile, the first one by default", false, {
				track,
				{"with_routing_restrictions", McpParamType::Boolean, "Also remove signals with routing restrictions, which are lost then; by default this stops at such a signal"},
			}), RemoveSignals, true);

	McpAddActTool(tools, "remove_station_part", "Remove a part of a station",
			"Remove platforms, bus and truck stops, waypoints, docks, buoys and airports of the company in an area. Of platforms and stops only the tiles in the area are removed, everything else as a whole.",
			McpLineParams("The tile, or a corner of the area", "Opposite corner of the area", false, {
				{"keep_track", McpParamType::Boolean, "Keep the rails of platforms and the road of drive-through stops"},
			}), RemoveStationPart, true);

	McpAddActTool(tools, "convert_rail", "Convert a railway",
			"Change the rail type of everything in an area: tracks, stations, depots, bridges and tunnels, for example to electrified rail. Tiles where it is not possible are left out, such as those with a train which cannot use the new type.",
			McpLineParams("The tile, or a corner of the area", "Opposite corner of the area", false, {std::move(to_rail_type)}), ConvertRail);

	McpAddActTool(tools, "convert_road", "Convert a road",
			"Change the type of the roads, or of the tram tracks, in an area. Tiles where it is not possible are left out.",
			McpLineParams("The tile, or a corner of the area", "Opposite corner of the area", false, {std::move(to_road_type)}), ConvertRoad);

	const std::vector<std::string_view> uses{"trains", "road vehicles", "ships"};
	McpAddActTool(tools, "build_bridge", "Build a bridge",
			"Build a bridge for a railway or a road, or an aqueduct for ships. Both ends must be at the same height; the track goes on at the tiles behind them. Over an existing bridge of the same rail or road type, it is replaced by the new type. estimate_cost lists the possible types of bridges.",
			McpLineParams("Tile of one end", "Tile of the other end, with the same x or the same y", true, {
				{"for", McpParamType::String, "Who uses it", true, uses},
				{"bridge_type", McpParamType::Integer, "Number of the type of bridge, by default the fastest one, which is often the most expensive", false, {}, 0, MAX_BRIDGES - 1},
				McpRailTypeParam(), McpRoadTypeParam(),
			}), BuildBridge);

	McpAddActTool(tools, "build_tunnel", "Build a tunnel",
			"Build a tunnel for a railway or a road, from a tile with a slope straight into the hill until it comes out at the same height. estimate_cost tells where it ends.",
			McpTileParams("Tile of the entrance: a slope with its lower edge towards the approaching track", {
				{"for", McpParamType::String, "Who uses it", true, {"trains", "road vehicles"}},
				McpRailTypeParam(), McpRoadTypeParam(),
			}), BuildTunnel);

	std::vector<McpParam> waypoint_params = McpTileParams("Tile of the waypoint", {{"for", McpParamType::String, "Who uses it; 'ships' for a buoy", true, uses}});
	McpAddDesignParams(waypoint_params, "waypoint");
	McpAddActTool(tools, "build_waypoint", "Build a waypoint or a buoy",
			"Build a waypoint on an existing straight railway or road, or a buoy on water. add_orders can send vehicles over it. Next to another waypoint of the same direction it becomes a part of that one.",
			std::move(waypoint_params), BuildWaypoint);

	McpAddActTool(tools, "build_canal", "Build a canal",
			"Turn flat land into canals, on a tile or in a whole area. Nothing is built when a tile is not flat or when something is in the way.",
			McpLineParams("The tile, or a corner of the area", "Opposite corner of the area", false), BuildCanal);

	McpAddActTool(tools, "build_lock", "Build a lock",
			"Build a lock, with which ships get from one height to the next. It has three tiles: the slope and the tiles before and behind it.",
			McpTileParams("Tile of the slope in the middle"), BuildLock);
}
