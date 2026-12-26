/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_tile.cpp Tools of the MCP server about the tiles of the map. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "mcp_path_search.h"
#include "bridge_map.h"
#include "cargotype.h"
#include "clear_map.h"
#include "depot_map.h"
#include "industry.h"
#include "industry_map.h"
#include "landscape.h"
#include "map_func.h"
#include "object_map.h"
#include "rail.h"
#include "rail_map.h"
#include "road.h"
#include "road_map.h"
#include "sector_func.h"
#include "slope_func.h"
#include "station_base.h"
#include "station_map.h"
#include "strings_func.h"
#include "tile_cmd.h"
#include "tile_map.h"
#include "town.h"
#include "town_map.h"
#include "tree_map.h"
#include "tunnelbridge_map.h"
#include "water_map.h"

#include "table/strings.h"

#include <algorithm>
#include <array>

#include "safeguards.h"

static const std::vector<std::string_view> TILE_TYPES{"clear", "railway", "road", "house", "trees", "station", "water", "void", "industry", "tunnel_bridge", "object"};

static constexpr int64_t MAX_AREA_TILES = 1024; ///< Largest number of tiles of an area with full details.

/** Get the names of the set bits of a mask. */
static McpJson BitNames(uint bits, std::initializer_list<std::string_view> names)
{
	McpJson list = McpJson::array();
	uint bit = 0;
	for (std::string_view name : names) {
		if (HasBit(bits, bit++)) list.push_back(name);
	}
	return list;
}

static bool HasOwner(TileType type)
{
	return type != TileType::House && type != TileType::Industry && type != TileType::Void;
}

/** Describe a tile shortly: what it is, how high it is, and what it belongs to. */
static McpJson TileBrief(TileIndex tile)
{
	const TileType type = GetTileType(tile);
	McpJson json = {{"x", TileX(tile)}, {"y", TileY(tile)}, {"type", TILE_TYPES[to_underlying(type)]}};
	if (type == TileType::Void) return json;

	const auto [slope, height] = GetTileSlopeZ(tile);
	json["height"] = height;
	if (slope != SLOPE_FLAT) {
		json["raised_corners"] = BitNames(slope, {"west", "south", "east", "north"});
		if (IsSteepSlope(slope)) json["steep"] = true;
	}
	if (HasOwner(type)) {
		if (McpJson owner = McpOwner(GetTileOwner(tile)); !owner.is_null()) json["owner"] = std::move(owner);
	}

	switch (type) {
		case TileType::House: json["town_id"] = GetTownIndex(tile).base(); break;
		case TileType::Industry: json["industry_id"] = GetIndustryIndex(tile).base(); break;
		case TileType::Station: json["station_id"] = GetStationIndex(tile).base(); break;
		default: break;
	}
	return json;
}

/** Add what is only of interest for tiles of a certain type. */
static void AddTypeDetails(McpJson &json, TileIndex tile)
{
	auto track_names = [](TrackBits bits) { return BitNames(bits, {"x", "y", "upper", "lower", "left", "right"}); };
	auto road_names = [](RoadBits bits) { return BitNames(bits.base(), {"north-west", "south-west", "south-east", "north-east"}); };

	switch (GetTileType(tile)) {
		case TileType::Clear: {
			static constexpr std::string_view GROUNDS[] = {"grass", "rough", "rocks", "fields", "snow", "desert"};
			static_assert(lengthof(GROUNDS) == to_underlying(ClearGround::End));
			json["ground"] = GROUNDS[to_underlying(GetClearGround(tile))];
			break;
		}

		case TileType::Trees:
			json["trees"] = GetTreeCount(tile);
			break;

		case TileType::Railway:
			if (IsRailDepot(tile)) {
				json["depot_id"] = GetDepotIndex(tile).base();
			} else {
				json["tracks"] = track_names(GetTrackBits(tile));
				json["signals"] = HasSignals(tile);
				if (HasSignals(tile)) json["signal_details"] = McpSignals(tile);
			}
			break;

		case TileType::Road:
			if (IsRoadDepot(tile)) {
				json["depot_id"] = GetDepotIndex(tile).base();
			} else if (IsLevelCrossing(tile)) {
				json["level_crossing"] = true;
			} else {
				if (const RoadBits bits = GetRoadBits(tile, RoadTramType::Road); bits.Any()) json["road_to"] = road_names(bits);
				if (const RoadBits bits = GetRoadBits(tile, RoadTramType::Tram); bits.Any()) json["tram_to"] = road_names(bits);
			}
			break;

		case TileType::House:
			json["finished"] = IsHouseCompleted(tile);
			if (IsHouseCompleted(tile)) json["house_age_years"] = GetHouseAge(tile).base();
			break;

		case TileType::Water: {
			static constexpr std::string_view KINDS[] = {"water", "coast", "lock", "ship depot", "rocks", "rocks on the coast"};
			static constexpr std::string_view CLASSES[] = {"sea", "canal", "river", "none"};
			json["water"] = KINDS[to_underlying(GetWaterTileType(tile))];
			json["water_class"] = CLASSES[to_underlying(GetWaterClass(tile))];
			if (IsShipDepot(tile)) json["depot_id"] = GetDepotIndex(tile).base();
			break;
		}

		case TileType::Station: {
			static constexpr std::string_view KINDS[] = {"train station", "airport", "truck stop", "bus stop", "oil rig", "dock", "buoy", "rail waypoint", "road waypoint", "overseas"};
			static_assert(lengthof(KINDS) == to_underlying(StationType::End));
			json["station_part"] = KINDS[to_underlying(GetStationType(tile))];
			if (const BaseStation *st = BaseStation::GetIfValid(GetStationIndex(tile)); st != nullptr) json["station"] = McpCleanText(st->GetCachedName());
			McpAddStationDesign(json, tile);
			break;
		}

		case TileType::Industry:
			json["industry"] = McpCleanText(Industry::GetByTile(tile)->GetCachedName());
			json["finished"] = IsIndustryCompleted(tile);
			break;

		case TileType::TunnelBridge: {
			static constexpr std::string_view TRANSPORT[] = {"rail", "road", "water"};
			json["structure"] = IsBridge(tile) ? "bridge" : "tunnel";
			const uint transport = to_underlying(GetTunnelBridgeTransportType(tile));
			if (transport < lengthof(TRANSPORT)) json["transport"] = TRANSPORT[transport];
			json["other_end"] = McpJson::object();
			McpSetTile(json["other_end"], GetOtherTunnelBridgeEnd(tile));
			if (GetTunnelBridgeTransportType(tile) == TransportType::Rail) json["signals"] = IsTunnelBridgeWithSignalSimulation(tile);
			break;
		}

		default:
			break;
	}
}

/** Describe everything about a tile, like the land information window. */
static McpJson TileFull(TileIndex tile)
{
	McpJson json = TileBrief(tile);
	if (GetTileType(tile) == TileType::Void) return json;

	TileDesc td{};
	GetTileDesc(tile, td);
	json["description"] = McpCleanText(GetString(td.str, td.dparam[0], td.dparam[1], td.dparam[2], td.dparam[3]));
	AddTypeDetails(json, tile);

	/* The first owner is the owner of the tile; the others are those of roads, rails and tram tracks on it. */
	McpJson owners = McpJson::array();
	for (size_t i = 1; i < td.owner.size(); i++) {
		if (td.owner_type[i] == STR_NULL) continue;
		std::string_view what;
		switch (td.owner_type[i].base()) {
			case STR_LAND_AREA_INFORMATION_RAIL_OWNER.base(): what = "rail"; break;
			case STR_LAND_AREA_INFORMATION_ROAD_OWNER.base(): what = "road"; break;
			case STR_LAND_AREA_INFORMATION_TRAM_OWNER.base(): what = "tram"; break;
			default: what = "other"; break;
		}
		owners.push_back({{"of", what}, {"owner", McpOwner(td.owner[i])}});
	}
	if (!owners.empty()) json["other_owners"] = std::move(owners);

	auto set_text = [&](const char *key, StringID str) {
		if (str != STR_NULL) json[key] = McpText(str);
	};
	auto set_speed = [&](const char *key, uint speed, VehicleType type) {
		if (speed != 0) json[key] = McpSpeed(speed, type);
	};
	if (td.build_date != CalTime::INVALID_DATE) json["built"] = McpDate(td.build_date);
	set_text("station_class", td.station_class);
	set_text("station_design", td.station_name);
	set_text("airport_type", td.airport_name);
	set_text("airport_part", td.airport_tile_name);
	set_text("rail_type", td.railtype);
	set_speed("rail_speed_limit", td.rail_speed, VehicleType::Train);
	set_text("second_rail_type", td.railtype2);
	set_speed("second_rail_speed_limit", td.rail_speed2, VehicleType::Train);
	set_text("road_type", td.roadtype);
	set_speed("road_speed_limit", td.road_speed, VehicleType::Road);
	set_text("tram_type", td.tramtype);
	set_speed("tram_speed_limit", td.tram_speed, VehicleType::Road);
	if (td.grf.has_value()) json["newgrf"] = McpCleanText(*td.grf);
	if (IsBridgeAbove(tile)) json["bridge_above"] = true;
	if (_settings_game.game_creation.landscape == LandscapeType::Tropic) {
		static constexpr std::string_view ZONES[] = {"normal", "desert", "rainforest"};
		json["climate_zone"] = ZONES[to_underlying(GetTropicZone(tile))];
	}

	CargoArray acceptance{};
	CargoTypes always_accepted{};
	AddAcceptedCargo(tile, acceptance, always_accepted);
	McpJson accepted = McpJson::object();
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		if (acceptance[cs->Index()] > 0) accepted[McpText(cs->name)] = acceptance[cs->Index()];
	}
	if (!accepted.empty()) json["cargo_acceptance_in_eighths"] = std::move(accepted);

	if (const SectorID sector = GetTileSector(tile); sector != SectorID::Invalid()) json["sector_id"] = sector.base();
	if (const Town *t = ClosestTownFromTile(tile, _settings_game.economy.dist_local_authority); t != nullptr) {
		json["local_authority"] = {{"town_id", t->index.base()}, {"name", McpCleanText(GetString(STR_TOWN_NAME, t->index))}};
	}
	return json;
}

/** An area of the map. */
struct Area {
	uint x;
	uint y;
	uint w;
	uint h;

	McpJson ToJson() const { return {{"x", this->x}, {"y", this->y}, {"width", this->w}, {"height", this->h}}; }
};

/** Get the area arguments, limited to the map; the whole map if there are none. */
static Area AreaArg(const McpArgs &args)
{
	const int64_t x = args.Int("x", 0);
	const int64_t y = args.Int("y", 0);
	if (x >= Map::SizeX() || y >= Map::SizeY()) throw McpToolError{fmt::format("Tile ({}, {}) is outside of the map, which has {} x {} tiles", x, y, Map::SizeX(), Map::SizeY())};
	const int64_t w = std::min<int64_t>(args.Int("width", Map::SizeX()), Map::SizeX() - x);
	const int64_t h = std::min<int64_t>(args.Int("height", Map::SizeY()), Map::SizeY() - y);
	return {static_cast<uint>(x), static_cast<uint>(y), static_cast<uint>(w), static_cast<uint>(h)};
}

static McpToolResult GetTile(const McpArgs &args)
{
	const Area area = AreaArg(args);
	return TileFull(TileXY(area.x, area.y));
}

static McpToolResult GetTiles(const McpArgs &args)
{
	const Area area = AreaArg(args);
	if (static_cast<int64_t>(area.w) * area.h > MAX_AREA_TILES) {
		throw McpToolError{fmt::format("The area has {} tiles, at most {} are possible; read it in parts or use find_tiles or get_map_overview", static_cast<int64_t>(area.w) * area.h, MAX_AREA_TILES)};
	}
	const bool brief = args.Bool("brief", false);
	McpJson tiles = McpJson::array();
	for (uint y = area.y; y < area.y + area.h; y++) {
		for (uint x = area.x; x < area.x + area.w; x++) tiles.push_back(brief ? TileBrief(TileXY(x, y)) : TileFull(TileXY(x, y)));
	}
	return McpJson{{"area", area.ToJson()}, {"tiles", std::move(tiles)}};
}

/* ---- Tools which read the whole map ---- */

/** Work on all tiles of an area, spread over several frames. */
struct AreaJob : McpToolJob {
	const Area area; ///< The area.
	uint row = 0;    ///< Next row to do.

	AreaJob(const Area &area) : area(area) {}

	/** Read a tile. */
	virtual void ReadTile(TileIndex tile, uint x, uint y) = 0;

	/** Make the result after all tiles were read. */
	virtual void Finish() = 0;

	bool Step(std::chrono::steady_clock::time_point deadline) override
	{
		while (this->row < this->area.h) {
			const uint y = this->area.y + this->row;
			TileIndex tile = TileXY(this->area.x, y);
			for (uint x = this->area.x; x < this->area.x + this->area.w; x++, tile++) this->ReadTile(tile, x, y);
			this->row++;
			if (std::chrono::steady_clock::now() >= deadline) break;
		}
		if (this->row < this->area.h) return false;
		this->Finish();
		return true;
	}
};

static constexpr size_t MAX_SEGMENT_TILES = 100'000; ///< Largest number of tiles for rows, which are all made in one frame.

/** Search for tiles. */
struct FindTilesJob final : AreaJob {
	std::optional<TileType> type;
	std::optional<int64_t> company;
	std::optional<int64_t> town;
	std::optional<int64_t> industry;
	std::optional<int64_t> station;
	std::optional<int64_t> sector;
	int64_t min_height;
	int64_t max_height;
	bool flat;
	bool buildable;
	bool as_segments; ///< Give rows instead of single tiles.
	size_t offset;
	size_t limit;

	size_t total = 0;
	std::vector<TileIndex> found;
	std::vector<McpPoint> all; ///< All tiles, for the rows.

	FindTilesJob(const McpArgs &args) : AreaJob(AreaArg(args)),
			company(args.OptInt("company")), town(args.OptInt("town_id")), industry(args.OptInt("industry_id")), station(args.OptInt("station_id")), sector(args.OptInt("sector_id")),
			min_height(args.Int("min_height", 0)), max_height(args.Int("max_height", UINT8_MAX)), flat(args.Bool("flat", false)), buildable(args.Bool("free", false)), as_segments(args.Bool("as_segments", false)),
			offset(args.Int("offset", 0)), limit(args.Int("limit", 100))
	{
		if (args.Has("type")) this->type = static_cast<TileType>(std::ranges::find(TILE_TYPES, args.Str("type")) - TILE_TYPES.begin());
	}

	/** Whether a tile is owned by the company, also if only the road, the rails or the tram tracks on it are. */
	bool IsOwned(TileIndex tile, TileType tt) const
	{
		if (HasOwner(tt) && GetTileOwner(tile).base() == *this->company) return true;
		if (!MayHaveRoad(tile)) return false;
		for (RoadTramType rtt : {RoadTramType::Road, RoadTramType::Tram}) {
			if (HasTileRoadType(tile, rtt) && GetRoadOwner(tile, rtt).base() == *this->company) return true;
		}
		return false;
	}

	void ReadTile(TileIndex tile, uint, uint) override
	{
		const TileType tt = GetTileType(tile);
		if (tt == TileType::Void && this->type != TileType::Void) return;
		if (this->type.has_value() && tt != *this->type) return;
		if (this->buildable && tt != TileType::Clear && tt != TileType::Trees) return;
		if (this->town.has_value() && (tt != TileType::House || GetTownIndex(tile).base() != *this->town)) return;
		if (this->industry.has_value() && (tt != TileType::Industry || GetIndustryIndex(tile).base() != *this->industry)) return;
		if (this->station.has_value() && (tt != TileType::Station || GetStationIndex(tile).base() != *this->station)) return;
		if (this->sector.has_value() && GetTileSector(tile).base() != *this->sector) return;
		if (this->company.has_value() && !this->IsOwned(tile, tt)) return;
		if (this->flat || this->min_height > 0 || this->max_height < UINT8_MAX) {
			const auto [slope, height] = GetTileSlopeZ(tile);
			if (this->flat && slope != SLOPE_FLAT) return;
			if (height < this->min_height || height > this->max_height) return;
		}

		if (this->as_segments) {
			if (this->all.size() == MAX_SEGMENT_TILES) throw McpToolError{fmt::format("More than {} tiles match, which is too many for 'as_segments'; give a smaller area or more filters", MAX_SEGMENT_TILES)};
			this->all.emplace_back(TileX(tile), TileY(tile));
			return;
		}
		if (this->total >= this->offset && this->found.size() < this->limit) this->found.push_back(tile);
		this->total++;
	}

	/** Give the tiles as rows. */
	void FinishSegments()
	{
		const std::vector<std::string> rows = McpTileRows(this->all);
		const size_t first = std::min(this->offset, rows.size());
		const size_t count = std::min(this->limit, rows.size() - first);
		this->result = {{"area", this->area.ToJson()}, {"tiles", this->all.size()}, {"total", rows.size()}, {"offset", first}, {"count", count}};
		if (first + count < rows.size()) this->result["next_offset"] = first + count;
		this->result["segments"] = std::vector<std::string>(rows.begin() + first, rows.begin() + first + count);
	}

	void Finish() override
	{
		if (this->as_segments) return this->FinishSegments();
		McpJson tiles = McpJson::array();
		for (TileIndex tile : this->found) tiles.push_back(TileBrief(tile));
		this->result = {{"area", this->area.ToJson()}, {"total", this->total}, {"offset", this->offset}, {"count", this->found.size()}};
		if (this->offset + this->found.size() < this->total && !this->found.empty()) this->result["next_offset"] = this->offset + this->found.size();
		this->result["tiles"] = std::move(tiles);
	}
};

static McpToolResult FindTiles(const McpArgs &args)
{
	return std::make_unique<FindTilesJob>(args);
}

/** Summary of an area in cells of several tiles. */
struct OverviewJob final : AreaJob {
	/** Sums of the tiles of a cell. */
	struct Cell {
		std::array<uint32_t, to_underlying(TileType::End)> types{};
		uint64_t height = 0;
	};

	uint cell_size;
	uint columns;
	uint rows;
	std::vector<Cell> cells;
	std::array<uint32_t, OWNER_END.base()> owners{};

	OverviewJob(const McpArgs &args) : AreaJob(AreaArg(args))
	{
		const uint largest = std::max(this->area.w, this->area.h);
		this->cell_size = args.Int("cell_size", std::max<uint>(1, CeilDiv(largest, 32)));
		if (CeilDiv(largest, this->cell_size) > 128) throw McpToolError{fmt::format("The cells are too small for this area, use a cell_size of at least {}", CeilDiv(largest, 128))};
		this->columns = CeilDiv(this->area.w, this->cell_size);
		this->rows = CeilDiv(this->area.h, this->cell_size);
		this->cells.resize(this->columns * this->rows);
	}

	void ReadTile(TileIndex tile, uint x, uint y) override
	{
		Cell &cell = this->cells[(y - this->area.y) / this->cell_size * this->columns + (x - this->area.x) / this->cell_size];
		const TileType tt = GetTileType(tile);
		cell.types[to_underlying(tt)]++;
		cell.height += TileHeight(tile);
		if (HasOwner(tt)) {
			if (const Owner owner = GetTileOwner(tile); owner < MAX_COMPANIES) this->owners[owner.base()]++;
		}
	}

	void Finish() override
	{
		static constexpr char SYMBOLS[] = {'.', '=', '+', 'H', 't', 'S', '~', ' ', 'I', 'B', 'O'};
		static_assert(lengthof(SYMBOLS) == to_underlying(TileType::End));

		std::array<uint64_t, to_underlying(TileType::End)> totals{};
		McpJson terrain = McpJson::array();
		McpJson heights = McpJson::array();
		McpJson built = McpJson::array();
		for (uint row = 0; row < this->rows; row++) {
			std::string symbols;
			McpJson height_row = McpJson::array();
			McpJson built_row = McpJson::array();
			for (uint column = 0; column < this->columns; column++) {
				const Cell &cell = this->cells[row * this->columns + column];
				uint32_t count = 0;
				for (size_t i = 0; i < cell.types.size(); i++) {
					count += cell.types[i];
					totals[i] += cell.types[i];
				}
				auto of = [&](TileType tt) { return cell.types[to_underlying(tt)]; };
				symbols.push_back(SYMBOLS[std::ranges::max_element(cell.types) - cell.types.begin()]);
				height_row.push_back(cell.height / count);
				built_row.push_back((count - of(TileType::Clear) - of(TileType::Trees) - of(TileType::Water) - of(TileType::Void)) * 100 / count);
			}
			terrain.push_back(std::move(symbols));
			heights.push_back(std::move(height_row));
			built.push_back(std::move(built_row));
		}

		McpJson types = McpJson::object();
		for (size_t i = 0; i < totals.size(); i++) types[std::string{TILE_TYPES[i]}] = totals[i];
		McpJson companies = McpJson::array();
		for (size_t i = 0; i < this->owners.size(); i++) {
			if (this->owners[i] != 0) companies.push_back({{"company", i}, {"tiles", this->owners[i]}});
		}

		McpJson legend = McpJson::object();
		for (size_t i = 0; i < totals.size(); i++) legend[std::string(1, SYMBOLS[i])] = TILE_TYPES[i];
		this->result = {
			{"area", this->area.ToJson()},
			{"cell_size", this->cell_size},
			{"note", "each row is a step of cell_size in y, each column a step of cell_size in x, both starting at the northern corner of the area"},
			{"tiles_by_type", std::move(types)},
			{"tiles_by_company", std::move(companies)},
			{"most_common_type_legend", std::move(legend)},
			{"most_common_type", std::move(terrain)},
			{"average_height", std::move(heights)},
			{"percent_built_on", std::move(built)},
		};
	}
};

static McpToolResult GetMapOverview(const McpArgs &args)
{
	return std::make_unique<OverviewJob>(args);
}

/** Add the parameters of an area. */
static void AddAreaParams(std::vector<McpParam> &params, bool required)
{
	static constexpr int64_t MAX = 1 << 20;
	params.push_back({"x", McpParamType::Integer, "X coordinate of the northern corner of the area", required, {}, 0, MAX});
	params.push_back({"y", McpParamType::Integer, "Y coordinate of the northern corner of the area", required, {}, 0, MAX});
	params.push_back({"width", McpParamType::Integer, "Size of the area in the x direction", required, {}, 1, MAX});
	params.push_back({"height", McpParamType::Integer, "Size of the area in the y direction", required, {}, 1, MAX});
}

void McpAddTileTools(std::vector<McpToolDef> &tools)
{
	tools.push_back({"get_tile", "Tile",
			"Get everything about one tile of the map: what is on it, height and slope, owners, tracks, roads, speed limits, date of construction, form, direction and design of stations, cargo acceptance, town and sector.",
			{
				{"x", McpParamType::Integer, "X coordinate", true, {}, 0, 1 << 20},
				{"y", McpParamType::Integer, "Y coordinate", true, {}, 0, 1 << 20},
			}, GetTile});

	std::vector<McpParam> area_params;
	AddAreaParams(area_params, true);
	area_params.push_back({"brief", McpParamType::Boolean, "Only type, height, slope, owner and ids of each tile"});
	tools.push_back({"get_tiles", "Tiles of an area",
			fmt::format("Get everything about each tile of an area of at most {} tiles (for example 32 x 32), row by row. Use 'brief' for larger areas to keep the result small.", MAX_AREA_TILES),
			std::move(area_params), GetTiles});

	std::vector<McpParam> find_params{
		{"type", McpParamType::String, "Only tiles of this type", false, TILE_TYPES},
		McpCompanyParam("Only tiles with something owned by this company"),
		{"town_id", McpParamType::Integer, "Only houses of this town", false, {}, 0, UINT16_MAX},
		{"industry_id", McpParamType::Integer, "Only tiles of this industry", false, {}, 0, UINT16_MAX},
		{"station_id", McpParamType::Integer, "Only tiles of this station or waypoint", false, {}, 0, UINT16_MAX},
		{"sector_id", McpParamType::Integer, "Only tiles in this sector", false, {}, 0, UINT8_MAX},
		{"min_height", McpParamType::Integer, "Lowest height", false, {}, 0, UINT8_MAX},
		{"max_height", McpParamType::Integer, "Largest height", false, {}, 0, UINT8_MAX},
		{"flat", McpParamType::Boolean, "Only flat tiles"},
		{"free", McpParamType::Boolean, "Only tiles with nothing but grass, fields, rocks or trees"},
		{"as_segments", McpParamType::Boolean, "Give rows of tiles such as 'y=1776, x 921..1008' instead of single tiles, much shorter for roads and tracks. offset and limit then count rows, and nothing else is told about the tiles"},
	};
	AddAreaParams(find_params, false);
	McpAddPageParams(find_params, 100, 1000);
	tools.push_back({"find_tiles", "Search tiles",
			"Search the whole map or an area for tiles with certain properties. Gives the number of tiles and the first of them.",
			std::move(find_params), FindTiles});

	std::vector<McpParam> overview_params;
	AddAreaParams(overview_params, false);
	overview_params.push_back({"cell_size", McpParamType::Integer, "Tiles per side of a cell, by default so that the area has 32 cells per side", false, {}, 1, 4096});
	tools.push_back({"get_map_overview", "Map overview",
			"Get a coarse map of the whole map or an area: for each cell the most common type of tile, the average height and how much is built on, and the number of tiles by type and by company.",
			std::move(overview_params), GetMapOverview});
}
