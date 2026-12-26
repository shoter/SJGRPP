/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


/** @file mcp_tools_design.cpp The looks of stations for the tools of the MCP server: which design a tile has, choosing one, listing them, and pictures of the map. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "mcp_tools_internal.h"
#include "base_station_base.h"
#include "company_base.h"
#include "company_func.h"
#include "map_func.h"
#include "newgrf_callbacks.h"
#include "newgrf_commons.h"
#include "newgrf_config.h"
#include "newgrf_roadstop.h"
#include "newgrf_station.h"
#include "rail.h"
#include "rail_map.h"
#include "road.h"
#include "road_map.h"
#include "screenshot.h"
#include "settings_type.h"
#include "station_map.h"
#include "string_func.h"
#include "strings_func.h"
#include "transparency.h"
#include "zoom_type.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr int64_t MIN_IMAGE_SIZE = 64;   ///< Smallest width and height of a picture.
static constexpr int64_t MAX_IMAGE_SIZE = 1600; ///< Largest width and height of a picture; assistants make larger ones smaller anyway.

/** What a class of designs is for. */
template <typename Tclass>
static constexpr bool IS_ROAD = std::is_same_v<Tclass, RoadStopClass>;

/* ---- Describing designs ---- */

/** Add the NewGRF which a design belongs to. */
static void AddGrf(McpJson &json, GrfID grfid)
{
	json["grf_id"] = grfid.AsString();
	if (const GRFConfig *config = GetGRFConfig(grfid); config != nullptr) json["grf_name"] = McpCleanText(config->GetName());
}

/** Get the name of a design, as in the build window. */
template <typename Tclass>
static std::string DesignName(const Tclass &cls, const typename Tclass::spec_type *spec)
{
	if (spec != nullptr) return McpText(spec->name);
	if (IsWaypointClass(cls)) return McpText(STR_STATION_CLASS_WAYP_WAYPOINT);
	return McpText(IS_ROAD<Tclass> ? STR_STATION_CLASS_DFLT_ROADSTOP : STR_STATION_CLASS_DFLT_STATION);
}

/** Describe one of the designs of a class. */
template <typename Tclass>
static McpJson DesignToJson(const Tclass &cls, uint16_t index)
{
	const auto *spec = cls.GetSpec(index);
	McpJson json;
	json["newgrf"] = spec != nullptr;
	if (spec != nullptr && spec->grf_prop.HasGrfFile()) AddGrf(json, spec->grf_prop.grfid);
	json["class_id"] = cls.global_id.AsString();
	json["class_name"] = McpText(cls.name);
	json["index"] = index;
	json["name"] = DesignName(cls, spec);
	return json;
}

/** Describe the design of something which is or will be built; \c nullptr for the default graphics. */
template <typename Tclass>
static McpJson DesignToJson(const typename Tclass::spec_type *spec)
{
	if (spec != nullptr) return DesignToJson(*Tclass::Get(spec->class_index), spec->index);
	McpJson json;
	json["newgrf"] = false;
	return json;
}

McpJson McpDesignToJson(const RoadStopSpec *spec)
{
	return DesignToJson<RoadStopClass>(spec);
}

McpJson McpDesignToJson(const StationSpec *spec)
{
	return DesignToJson<StationClass>(spec);
}

/** Get the NewGRF of the design of a tile when it is not loaded, so that the game shows the default graphics instead. */
static std::optional<GrfID> MissingGrf(TileIndex tile)
{
	const BaseStation *st = BaseStation::GetByTile(tile);
	auto find = [](const auto &list, uint index) -> std::optional<GrfID> {
		if (index >= list.size() || list[index].spec != nullptr) return std::nullopt;
		return list[index].grfid;
	};
	if (IsAnyRoadStopTile(tile)) return IsCustomRoadStopSpecIndex(tile) ? find(st->roadstop_speclist, GetCustomRoadStopSpecIndex(tile)) : std::nullopt;
	return IsCustomStationSpecIndex(tile) ? find(st->speclist, GetCustomStationSpecIndex(tile)) : std::nullopt;
}

/** Add how a tile of a station looks: its form and direction if it is a bus or truck stop, and its design if it can have one. */
void McpAddStationDesign(McpJson &json, TileIndex tile)
{
	const bool road = IsAnyRoadStopTile(tile);
	if (!road && !HasStationRail(tile)) return;

	if (IsStationRoadStopTile(tile)) {
		const bool drive_through = IsDriveThroughStopTile(tile);
		json["drive_through"] = drive_through;
		const DiagDirection dir = drive_through ? AxisToDiagDir(GetDriveThroughStopAxis(tile)) : GetBayRoadStopDir(tile);
		json["direction"] = MCP_DIRECTIONS[to_underlying(drive_through ? std::min(dir, ReverseDiagDir(dir)) : dir)];
	}

	if (const std::optional<GrfID> grfid = MissingGrf(tile); grfid.has_value()) {
		McpJson design;
		design["newgrf"] = true;
		AddGrf(design, *grfid);
		design["missing"] = true;
		json["design"] = std::move(design);
	} else {
		json["design"] = road ? McpDesignToJson(GetRoadStopSpec(tile)) : McpDesignToJson(GetStationSpec(tile));
	}
}

/* ---- What designs allow ---- */

/** Whether a NewGRF does not offer a design now, for example because it is for another time. */
static bool IsOffered(const RoadStopSpec *spec, StationType type, RoadType rt)
{
	if (spec == nullptr || !spec->callback_mask.Test(RoadStopCallbackMask::Avail)) return true;
	const uint16_t result = GetRoadStopCallback(CBID_STATION_AVAILABILITY, 0, 0, spec, nullptr, INVALID_TILE, rt, type, 0);
	return result == CALLBACK_FAILED || Convert8bitBooleanCallback(spec->grf_prop.grffile, CBID_STATION_AVAILABILITY, result);
}

/** @copydoc IsOffered(const RoadStopSpec *, StationType, RoadType) */
static bool IsOffered(const StationSpec *spec, RailType rt)
{
	if (spec == nullptr || !spec->callback_mask.Test(StationCallbackMask::Avail)) return true;
	const uint16_t result = GetStationCallback(CBID_STATION_AVAILABILITY, 0, 0, spec, nullptr, INVALID_TILE, rt);
	return result == CALLBACK_FAILED || Convert8bitBooleanCallback(spec->grf_prop.grffile, CBID_STATION_AVAILABILITY, result);
}

static bool AllowsRoadType(const RoadStopSpec *spec, RoadType rt)
{
	return spec == nullptr || !spec->flags.Test(RoadTypeIsTram(rt) ? RoadStopSpecFlag::RoadOnly : RoadStopSpecFlag::TramOnly);
}

static bool AllowsStopType(const RoadStopSpec *spec, RoadStopType type)
{
	return spec == nullptr || spec->stop_type == ROADSTOPTYPE_ALL || spec->stop_type == (type == RoadStopType::Bus ? ROADSTOPTYPE_PASSENGER : ROADSTOPTYPE_FREIGHT);
}

/** Make the error for a design which cannot be used. */
template <typename Tclass>
static McpToolError Refuse(const typename Tclass::spec_type *spec, std::string_view reason)
{
	const Tclass &cls = *Tclass::Get(spec->class_index);
	return {fmt::format("The design '{}' (class_id {}, index {}) {}", DesignName(cls, spec), cls.global_id.AsString(), spec->index, reason), true};
}

static void CheckRoadType(const RoadStopSpec *spec, RoadType rt)
{
	if (AllowsRoadType(spec, rt)) return;
	throw Refuse<RoadStopClass>(spec, fmt::format("is only for {}, not for the road type '{}'", RoadTypeIsTram(rt) ? "roads" : "tram tracks", McpText(GetRoadTypeInfo(rt)->strings.name)));
}

static constexpr std::string_view NOT_OFFERED = "is not available now: its NewGRF does not offer it for this date, type or place";

/* ---- Choosing a design ---- */

/**
 * Get the design which was chosen in the arguments.
 * @param waypoint Whether it is for a waypoint.
 * @param what What has such designs, for errors.
 * @param is_source Function which tells whether the design of a tile can be copied.
 * @param get_spec Function which gets the design of a tile.
 * @return The design, \c nullptr for the default graphics.
 */
template <typename Tclass, typename Fsource, typename Fspec>
static const typename Tclass::spec_type *DesignArg(const McpArgs &args, bool waypoint, std::string_view what, Fsource is_source, Fspec get_spec)
{
	if (args.Has("copy_design_from")) {
		if (args.Has("design")) throw McpToolError{"Give either 'design' or 'copy_design_from'", true};
		const TileIndex tile = McpTileArg(McpArgs{args.Object("copy_design_from")});
		if (!is_source(tile)) throw McpToolError{fmt::format("There is no {} at ({}, {}), so its design cannot be copied", what, TileX(tile), TileY(tile)), true};
		if (const std::optional<GrfID> grfid = MissingGrf(tile); grfid.has_value()) {
			throw McpToolError{fmt::format("The design of the {} at ({}, {}) cannot be copied: its NewGRF {} is missing", what, TileX(tile), TileY(tile), grfid->AsString()), true};
		}
		return get_spec(tile);
	}
	if (!args.Has("design")) return nullptr;

	const McpArgs design{args.Object("design")};
	const std::string class_id = design.Str("class_id");
	const int64_t index = design.Int("index", 0);
	for (const Tclass &cls : Tclass::Classes()) {
		if (cls.global_id.AsString() != class_id || IsWaypointClass(cls) != waypoint) continue;
		if (index < cls.GetSpecCount()) return cls.GetSpec(static_cast<uint>(index));
		throw McpToolError{fmt::format("The class '{}' has only the designs 0 to {}; list_station_designs lists them", class_id, cls.GetSpecCount() - 1), true};
	}
	throw McpToolError{fmt::format("There is no class '{}' with designs for a {}; list_station_designs lists them", class_id, what), true};
}

/** Get the design for a bus or truck stop, checking that it can be built like that. */
const RoadStopSpec *McpRoadStopDesignArg(const McpArgs &args, RoadStopType type, bool drive_through, RoadType rt)
{
	const RoadStopSpec *spec = DesignArg<RoadStopClass>(args, false, "bus or truck stop", IsStationRoadStopTile, GetRoadStopSpec);
	if (spec == nullptr) return nullptr;
	if (!AllowsStopType(spec, type)) throw Refuse<RoadStopClass>(spec, type == RoadStopType::Bus ? "is not for bus stops, only for truck stops" : "is not for truck stops, only for bus stops");
	if (!drive_through && spec->flags.Test(RoadStopSpecFlag::DriveThroughOnly)) throw Refuse<RoadStopClass>(spec, "is only for drive-through stops, not for bays; give 'drive_through': true");
	CheckRoadType(spec, rt);
	if (!IsOffered(spec, type == RoadStopType::Bus ? StationType::Bus : StationType::Truck, rt)) throw Refuse<RoadStopClass>(spec, NOT_OFFERED);
	return spec;
}

/** Get the design for platforms of a railway station, checking that it can be built like that. */
const StationSpec *McpRailStationDesignArg(const McpArgs &args, uint platforms, uint length, RailType rt)
{
	const StationSpec *spec = DesignArg<StationClass>(args, false, "railway station", IsRailStationTile, GetStationSpec);
	if (spec == nullptr) return nullptr;
	if (HasBit(spec->disallowed_platforms, static_cast<uint8_t>(std::min(platforms - 1, 7U)))) throw Refuse<StationClass>(spec, fmt::format("does not allow {} platforms", platforms));
	if (HasBit(spec->disallowed_lengths, static_cast<uint8_t>(std::min(length - 1, 7U)))) throw Refuse<StationClass>(spec, fmt::format("does not allow platforms with a length of {} tiles", length));
	if (!IsOffered(spec, rt)) throw Refuse<StationClass>(spec, NOT_OFFERED);
	return spec;
}

/** Get the design for a waypoint on a road. */
const RoadStopSpec *McpRoadWaypointDesignArg(const McpArgs &args, TileIndex tile)
{
	const RoadStopSpec *spec = DesignArg<RoadStopClass>(args, true, "waypoint for road vehicles", IsRoadWaypointTile, GetRoadStopSpec);
	if (spec == nullptr) return nullptr;
	const RoadType road = GetRoadTypeRoad(tile);
	const RoadType rt = road != INVALID_ROADTYPE ? road : GetRoadTypeTram(tile);
	CheckRoadType(spec, rt);
	if (!IsOffered(spec, StationType::RoadWaypoint, rt)) throw Refuse<RoadStopClass>(spec, NOT_OFFERED);
	return spec;
}

/** Get the design for a waypoint on a railway. */
const StationSpec *McpRailWaypointDesignArg(const McpArgs &args, TileIndex tile)
{
	const StationSpec *spec = DesignArg<StationClass>(args, true, "waypoint for trains", IsRailWaypointTile, GetStationSpec);
	if (!IsOffered(spec, GetRailType(tile))) throw Refuse<StationClass>(spec, NOT_OFFERED);
	return spec;
}

/** Add the parameters with which a tool takes a design. */
void McpAddDesignParams(std::vector<McpParam> &params, std::string_view what)
{
	params.push_back({"copy_design_from", McpParamType::Object, fmt::format("Make it look like the {} on this tile, of any company. Only the look is copied, everything else comes from the other arguments", what), false, {}, 0, 0, {
		McpCoordinateParam("x", "X coordinate", true), McpCoordinateParam("y", "Y coordinate", true),
	}});
	params.push_back({"design", McpParamType::Object, "Instead of that: a design from list_station_designs. Without either, it gets the default graphics", false, {}, 0, 0, {
		{"class_id", McpParamType::String, "Id of the class of the design", true},
		{"index", McpParamType::Integer, "Number of the design in its class", true, {}, 0, UINT16_MAX},
	}});
}

/* ---- List of designs ---- */

static const std::vector<std::string_view> DESIGN_KINDS{"road stop", "rail station", "waypoint"};

/** A design in a list. */
struct ListedDesign {
	bool road;
	uint cls;       ///< Index of the class.
	uint16_t index; ///< Index in the class.
};

/** Road and rail types which the company can build, or everybody when the player has no company. */
struct BuildableTypes {
	std::vector<RoadType> road;
	std::vector<RailType> rail;

	BuildableTypes()
	{
		const bool company = Company::IsValidID(_local_company);
		for (RoadType rt : _sorted_roadtypes) {
			if (HasRoadTypeAvail(company ? _local_company : OWNER_DEITY, rt)) this->road.push_back(rt);
		}
		for (RailType rt : _sorted_railtypes) {
			if (company ? HasRailTypeAvail(_local_company, rt) : !_railtypes_hidden_mask.Test(rt)) this->rail.push_back(rt);
		}
	}
};

/** Get as what a design of a road stop can be built. */
static std::vector<StationType> StopTypes(const RoadStopClass &cls, const RoadStopSpec *spec)
{
	if (IsWaypointClass(cls)) return {StationType::RoadWaypoint};
	std::vector<StationType> types;
	if (AllowsStopType(spec, RoadStopType::Bus)) types.push_back(StationType::Bus);
	if (AllowsStopType(spec, RoadStopType::Truck)) types.push_back(StationType::Truck);
	return types;
}

static McpToolResult ListStationDesigns(const McpArgs &args)
{
	const std::string kind = args.Str("kind");
	std::optional<StationType> type;
	if (args.Has("type")) type = args.Str("type") == "bus" ? StationType::Bus : StationType::Truck;
	const bool only_road_stops = type.has_value() || args.Has("drive_through");
	const bool available_only = args.Bool("available_only", false);
	const BuildableTypes buildable;

	/* As the type which was asked for, or as anything it can be. */
	auto road_available = [&](const RoadStopClass &cls, const RoadStopSpec *spec) {
		return std::ranges::any_of(StopTypes(cls, spec), [&](StationType as) {
			return (!type.has_value() || as == *type) && std::ranges::any_of(buildable.road, [&](RoadType rt) { return AllowsRoadType(spec, rt) && IsOffered(spec, as, rt); });
		});
	};
	auto rail_available = [&](const StationSpec *spec) {
		return std::ranges::any_of(buildable.rail, [&](RailType rt) { return IsOffered(spec, rt); });
	};

	std::vector<ListedDesign> designs;
	auto add_class = [&]<typename Tclass>(const Tclass &cls, std::string_view cls_kind) {
		if (!kind.empty() && kind != cls_kind) return;
		if (only_road_stops && cls_kind != "road stop") return;
		const bool class_matches = McpNameMatches(args, McpText(cls.name));
		for (uint16_t i = 0; i < cls.GetSpecCount(); i++) {
			const auto *spec = cls.GetSpec(i);
			if (!class_matches && !McpNameMatches(args, DesignName(cls, spec))) continue;
			if constexpr (IS_ROAD<Tclass>) {
				if (type.has_value() && std::ranges::count(StopTypes(cls, spec), *type) == 0) continue;
				if (!args.Bool("drive_through", true) && spec != nullptr && spec->flags.Test(RoadStopSpecFlag::DriveThroughOnly)) continue;
				if (available_only && !road_available(cls, spec)) continue;
			} else {
				if (available_only && !rail_available(spec)) continue;
			}
			designs.push_back({IS_ROAD<Tclass>, static_cast<uint>(cls.Index().base()), i});
		}
	};
	for (const RoadStopClass &cls : RoadStopClass::Classes()) add_class(cls, IsWaypointClass(cls) ? "waypoint" : "road stop");
	for (const StationClass &cls : StationClass::Classes()) add_class(cls, IsWaypointClass(cls) ? "waypoint" : "rail station");

	return McpPage(args, "designs", designs, 50, [&](const ListedDesign &design) {
		McpJson json;
		if (design.road) {
			const RoadStopClass &cls = RoadStopClass::Classes()[design.cls];
			const RoadStopSpec *spec = cls.GetSpec(design.index);
			const bool waypoint = IsWaypointClass(cls);
			json["kind"] = waypoint ? "waypoint" : "road stop";
			if (waypoint) json["for"] = "road vehicles";
			json.update(DesignToJson(cls, design.index));
			if (!waypoint) {
				McpJson types = McpJson::array();
				for (StationType t : StopTypes(cls, spec)) types.push_back(t == StationType::Bus ? "bus" : "truck");
				json["stop_types"] = std::move(types);
				json["forms"] = McpJson::array();
				if (spec == nullptr || !spec->flags.Test(RoadStopSpecFlag::DriveThroughOnly)) json["forms"].push_back("bay");
				json["forms"].push_back("drive-through");
			}
			json["on"] = McpJson::array();
			if (spec == nullptr || !spec->flags.Test(RoadStopSpecFlag::TramOnly)) json["on"].push_back("road");
			if (spec == nullptr || !spec->flags.Test(RoadStopSpecFlag::RoadOnly)) json["on"].push_back("tram tracks");
			json["available"] = road_available(cls, spec);
			return json;
		}

		const StationClass &cls = StationClass::Classes()[design.cls];
		const StationSpec *spec = cls.GetSpec(design.index);
		const bool waypoint = IsWaypointClass(cls);
		json["kind"] = waypoint ? "waypoint" : "rail station";
		if (waypoint) json["for"] = "trains";
		json.update(DesignToJson(cls, design.index));
		auto add_disallowed = [&json](const char *key, uint8_t mask) {
			if (mask == 0) return;
			json[key] = McpJson::array();
			for (uint i = 0; i < 7; i++) {
				if (HasBit(mask, i)) json[key].push_back(i + 1);
			}
			if (HasBit(mask, 7)) json[key].push_back("8 or more");
		};
		if (spec != nullptr && !waypoint) {
			add_disallowed("platforms_not_allowed", spec->disallowed_platforms);
			add_disallowed("lengths_not_allowed", spec->disallowed_lengths);
		}
		json["available"] = rail_available(spec);
		return json;
	});
}

/* ---- Pictures ---- */

static constexpr McpChoice<ZoomLevel> ZOOM_CHOICES[] = {
	{"in_4x", ZoomLevel::In4x}, {"in_2x", ZoomLevel::In2x}, {"normal", ZoomLevel::Normal}, {"out_2x", ZoomLevel::Out2x}, {"out_4x", ZoomLevel::Out4x},
};

static McpToolResult GetScreenshot(const McpArgs &args)
{
	const TileIndex tile = McpTileArg(args);
	const uint width = static_cast<uint>(args.Int("width", 640));
	const uint height = static_cast<uint>(args.Int("height", 480));
	/* The game only has sprites for the zoom levels in the settings of the player. */
	const ZoomLevel zoom = Clamp(McpChoiceArg(ZOOM_CHOICES, args.Str("zoom", "normal")), _settings_client.gui.zoom_min, _settings_client.gui.zoom_max);

	/* Signs, text effects and vehicles in tunnels are as the player sees them. The rest does not depend on the view of the player. */
	TransparencyOptions transparency = _transparency_opt & TransparencyOptions{TransparencyOption::Signs, TransparencyOption::Loading, TransparencyOption::Tunnels};
	if (args.Bool("transparent_buildings", false)) transparency.Set({TransparencyOption::Trees, TransparencyOption::Houses, TransparencyOption::Industries, TransparencyOption::Structures});

	McpToolImage image;
	if (!MakeTileImage(image.png, tile, width, height, zoom, transparency)) throw McpToolError{"This game cannot make pictures: it was built without PNG support or runs without graphics"};
	McpSetTile(image.info, tile);
	image.info["width"] = width;
	image.info["height"] = height;
	image.info["zoom"] = std::ranges::find(ZOOM_CHOICES, zoom, &McpChoice<ZoomLevel>::value)->name;
	return image;
}

/* ---- List of tools ---- */

void McpAddDesignTools(std::vector<McpToolDef> &tools)
{
	std::vector<McpParam> params{
		{"kind", McpParamType::String, "Only designs for this", false, DESIGN_KINDS},
		{"type", McpParamType::String, "Only designs of road stops which can be built as this type", false, {"bus", "truck"}},
		{"drive_through", McpParamType::Boolean, "Only designs of road stops which can be built as a drive-through stop, or with false as a bay"},
		{"name", McpParamType::String, "Only designs with this text in their name or in the name of their class"},
		{"available_only", McpParamType::Boolean, "Only designs which the company can build now"},
	};
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_station_designs", "Designs of stations",
			"List the designs with which bus and truck stops, railway stations and waypoints can be built: the default graphics and those of the NewGRFs. build_road_stop, build_rail_station and build_waypoint take 'class_id' and 'index' as 'design'. get_tile tells the design of what is there, and get_screenshot shows how it looks.",
			std::move(params), ListStationDesigns});

	tools.push_back({"get_screenshot", "Picture of the map",
			"Get a picture of the map around a tile, for example to see how a station looks. It is drawn for the assistant only: the view of the player does not move, and windows are not in it. In the picture x grows to the bottom left and y to the bottom right; with the zoom 'normal' a tile is 64 pixels wide and 32 high.",
			McpTileParams("Tile in the centre", {
				{"width", McpParamType::Integer, "Width in pixels, 640 by default", false, {}, MIN_IMAGE_SIZE, MAX_IMAGE_SIZE},
				{"height", McpParamType::Integer, "Height in pixels, 480 by default", false, {}, MIN_IMAGE_SIZE, MAX_IMAGE_SIZE},
				{"zoom", McpParamType::String, "How large things are, 'normal' by default. The result tells the one which was used, as the player can limit them in the settings", false, McpChoiceNames(ZOOM_CHOICES)},
				{"transparent_buildings", McpParamType::Boolean, "Draw houses, industries, trees and objects transparent, to see a station behind them. Stations and depots stay solid"},
			}), GetScreenshot});
}
