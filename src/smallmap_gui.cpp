/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file smallmap_gui.cpp GUI that shows a small map of the world with metadata like owner or height. */

#include "stdafx.h"
#include "custom_colour.h"
#include "core/backup_type.hpp"
#include "clear_map.h"
#include "industry.h"
#include "station_map.h"
#include "landscape.h"
#include "tree_map.h"
#include "viewport_func.h"
#include "town.h"
#include "tunnelbridge_map.h"
#include "core/endian_func.hpp"
#include "vehicle_base.h"
#include "sound_func.h"
#include "window_func.h"
#include "company_base.h"
#include "screenshot.h"
#include "sector_func.h"
#include "guitimer_func.h"
#include "zoom_func.h"
#include "object_map.h"
#include "newgrf_object.h"
#include "strings_func.h"
#include "blitter/factory.hpp"
#include "dropdown_func.h"

#include "smallmap_colours.h"
#include "smallmap_gui.h"
#include "core/enum_type.hpp"

#include "widgets/smallmap_widget.h"

#include "table/heightmap_colours.h"
#include "table/strings.h"

#include <bitset>
#include <cmath>
#include <utility>
#include <limits>
#include <array>

#include "safeguards.h"

static constexpr PixelColour SECTOR_BORDER_COLOUR = PC_LIGHT_YELLOW; ///< Colour of the sector borders on the smallmap.
static constexpr uint32_t SECTOR_BORDER_COLOURS = SECTOR_BORDER_COLOUR.p | (SECTOR_BORDER_COLOUR.p << 8); ///< Border colour for two adjacent smallmap pixels.

static int _smallmap_industry_count; ///< Number of used industries
static int _smallmap_company_count;  ///< Number of entries in the owner legend.
static int _smallmap_cargo_count;    ///< Number of cargos in the link stats legend.

/** Link stat colours shown in legenda. */
static const uint8_t _linkstat_colours_in_legenda[] = {0, 1, 3, 5, 7, 9, 11};

/** Macro for ordinary entry of LegendAndColour */
#define MK(a, b) {b, a, IT_INVALID, 0, CompanyID::Invalid(), true, false, false}

/** Macro for a height legend entry with configurable colour. */
#define MC(col_break) {STR_TINY_BLACK_HEIGHT, {}, IT_INVALID, 0, CompanyID::Invalid(), true, false, col_break}

/** Macro for non-company owned property entry of LegendAndColour */
#define MO(a, b) {b, a, IT_INVALID, 0, CompanyID::Invalid(), true, false, false}

/** Macro used for forcing a rebuild of the owner legend the first time it is used. */
#define MOEND() {STR_NULL, {}, IT_INVALID, 0, OWNER_NONE, true, true, false}

/** Macro for end of list marker in arrays of LegendAndColour */
#define MKEND() {STR_NULL, {}, IT_INVALID, 0, CompanyID::Invalid(), true, true, false}

/**
 * Macro for break marker in arrays of LegendAndColour.
 * It will have valid data, though
 */
#define MS(a, b) {b, a, IT_INVALID, 0, CompanyID::Invalid(), true, false, true}

/** Legend text giving the colours to look for on the minimap */
static LegendAndColour _legend_land_contours[] = {
	MK(PC_BLACK,           STR_SMALLMAP_LEGENDA_ROADS),
	MK(PC_GREY,            STR_SMALLMAP_LEGENDA_RAILROADS),
	MK(PC_LIGHT_BLUE,      STR_SMALLMAP_LEGENDA_STATIONS_AIRPORTS_DOCKS),
	MK(PC_DARK_RED,        STR_SMALLMAP_LEGENDA_BUILDINGS_INDUSTRIES),
	MK(PC_WHITE,           STR_SMALLMAP_LEGENDA_VEHICLES),

	/* Placeholders for the colours and heights of the legend.
	 * The following values are set at BuildLandLegend() based
	 * on each colour scheme and the maximum map height. */
	MC(true),
	MC(false),
	MC(false),
	MC(false),
	MC(false),
	MC(false),
	MC(true),
	MC(false),
	MC(false),
	MC(false),
	MC(false),
	MC(false),
	MKEND()
};

static const LegendAndColour _legend_vehicles[] = {
	MK(PC_RED,             STR_SMALLMAP_LEGENDA_TRAINS),
	MK(PC_YELLOW,          STR_SMALLMAP_LEGENDA_ROAD_VEHICLES),
	MK(PC_LIGHT_BLUE,      STR_SMALLMAP_LEGENDA_SHIPS),
	MK(PC_WHITE,           STR_SMALLMAP_LEGENDA_AIRCRAFT),

	MS(PC_BLACK,           STR_SMALLMAP_LEGENDA_TRANSPORT_ROUTES),
	MK(PC_DARK_RED,        STR_SMALLMAP_LEGENDA_BUILDINGS_INDUSTRIES),
	MKEND()
};

static const LegendAndColour _legend_routes[] = {
	MK(PC_BLACK,           STR_SMALLMAP_LEGENDA_ROADS),
	MK(PC_GREY,            STR_SMALLMAP_LEGENDA_RAILROADS),
	MK(PC_DARK_RED,        STR_SMALLMAP_LEGENDA_BUILDINGS_INDUSTRIES),

	MS(PC_VERY_DARK_BROWN, STR_SMALLMAP_LEGENDA_RAILROAD_STATION),
	MK(PC_ORANGE,          STR_SMALLMAP_LEGENDA_TRUCK_LOADING_BAY),
	MK(PC_YELLOW,          STR_SMALLMAP_LEGENDA_BUS_STATION),
	MK(PC_RED,             STR_SMALLMAP_LEGENDA_AIRPORT_HELIPORT),
	MK(PC_LIGHT_BLUE,      STR_SMALLMAP_LEGENDA_DOCK),
	MKEND()
};

static const LegendAndColour _legend_vegetation[] = {
	MK(PC_ROUGH_LAND,      STR_SMALLMAP_LEGENDA_ROUGH_LAND),
	MK(PC_GRASS_LAND,      STR_SMALLMAP_LEGENDA_GRASS_LAND),
	MK(PC_BARE_LAND,       STR_SMALLMAP_LEGENDA_BARE_LAND),
	MK(PC_RAINFOREST,      STR_SMALLMAP_LEGENDA_RAINFOREST),
	MK(PC_FIELDS,          STR_SMALLMAP_LEGENDA_FIELDS),
	MK(PC_TREES,           STR_SMALLMAP_LEGENDA_TREES),

	MS(PC_GREEN,           STR_SMALLMAP_LEGENDA_FOREST),
	MK(PC_GREY,            STR_SMALLMAP_LEGENDA_ROCKS),
	MK(PC_ORANGE,          STR_SMALLMAP_LEGENDA_DESERT),
	MK(PC_LIGHT_BLUE,      STR_SMALLMAP_LEGENDA_SNOW),
	MK(PC_BLACK,           STR_SMALLMAP_LEGENDA_TRANSPORT_ROUTES),
	MK(PC_DARK_RED,        STR_SMALLMAP_LEGENDA_BUILDINGS_INDUSTRIES),
	MKEND()
};

LegendAndColour _legend_land_owners[NUM_NO_COMPANY_ENTRIES + MAX_COMPANIES + 1] = {
	MO(PC_WATER,           STR_SMALLMAP_LEGENDA_WATER),
	MO({},                 STR_SMALLMAP_LEGENDA_NO_OWNER), // This colour will vary depending on settings.
	MO(PC_DARK_RED,        STR_SMALLMAP_LEGENDA_TOWNS),
	MO(PC_DARK_GREY,       STR_SMALLMAP_LEGENDA_INDUSTRIES),
	/* The legend will be terminated the first time it is used. */
	MOEND(),
};

#undef MK
#undef MC
#undef MS
#undef MO
#undef MOEND
#undef MKEND

/** Legend entries for the link stats view. */
static LegendAndColour _legend_linkstats[NUM_CARGO + lengthof(_linkstat_colours_in_legenda) + 1];
/**
 * Allow room for all industries, plus a terminator entry
 * This is required in order to have the industry slots all filled up
 */
LegendAndColour _legend_from_industries[NUM_INDUSTRYTYPES + 1];
/** For connecting industry type to position in industries list(small map legend) */
uint _industry_to_list_pos[NUM_INDUSTRYTYPES];
/** The string bounding box width for each industry type in the smallmap */
static uint16_t _industry_to_name_string_width[NUM_INDUSTRYTYPES];
/** Show heightmap in industry and owner mode of smallmap window. */
bool _smallmap_show_heightmap = false;
/** Highlight a specific industry type */
static IndustryType _smallmap_industry_highlight = IT_INVALID;
/** State of highlight blinking */
static bool _smallmap_industry_highlight_state;
/** For connecting company ID to position in owner list (small map legend) */
TypedIndexContainer<std::array<uint32_t, MAX_COMPANIES>, CompanyID> _company_to_list_pos;

static void NotifyAllViewports(ViewportMapType map_type)
{
	for (Window *w : Window::Iterate()) {
		if (w->viewport != nullptr) {
			if (w->viewport->zoom >= ZoomLevel::DrawMap && w->viewport->map_type == map_type) {
				ClearViewportLandPixelCache(w->viewport);
				w->InvalidateData();
			}
		}
	}
}

void UpdateSmallMapSelectedIndustries()
{
	extern const std::bitset<NUM_INDUSTRYTYPES> &GetIndustryLinkDisplayIndustries();
	const std::bitset<NUM_INDUSTRYTYPES> &displayed_industries = GetIndustryLinkDisplayIndustries();
	for (int i = 0; i != _smallmap_industry_count; i++) {
		_legend_from_industries[i].show_on_map = displayed_industries.test(_legend_from_industries[i].type);
	}

	NotifyAllViewports(VPMT_INDUSTRY);

	/* Only notify the smallmap window if it exists. In particular, do not
	 * bring it to the front to prevent messing up any nice layout of the user. */
	InvalidateWindowClassesData(WindowClass::SmallMap, 0);
}

/**
 * Fills an array for the industries legends.
 */
void BuildIndustriesLegend()
{
	uint j = 0;

	/* Add each name */
	for (IndustryType ind : _sorted_industry_types) {
		const IndustrySpec *indsp = GetIndustrySpec(ind);
		if (indsp->enabled) {
			_legend_from_industries[j].legend = indsp->name;
			_legend_from_industries[j].colour = indsp->map_colour;
			_legend_from_industries[j].type = ind;
			_legend_from_industries[j].show_on_map = true;
			_legend_from_industries[j].col_break = false;
			_legend_from_industries[j].end = false;

			/* Store widget number for this industry type. */
			_industry_to_list_pos[ind] = j;
			j++;
		}
	}
	/* Terminate the list */
	_legend_from_industries[j].end = true;

	/* Store number of enabled industries */
	_smallmap_industry_count = j;
}

/**
 * Populate legend table for the link stat view.
 */
void BuildLinkStatsLegend()
{
	/* Clear the legend */
	std::fill(std::begin(_legend_linkstats), std::end(_legend_linkstats), LegendAndColour{});

	uint i = 0;
	for (; i < _sorted_cargo_specs.size(); ++i) {
		const CargoSpec *cs = _sorted_cargo_specs[i];

		_legend_linkstats[i].legend = cs->name;
		_legend_linkstats[i].colour = cs->legend_colour;
		_legend_linkstats[i].type = cs->Index();
		_legend_linkstats[i].show_on_map = true;
	}

	_legend_linkstats[i].col_break = true;
	_smallmap_cargo_count = i;

	for (; i < _smallmap_cargo_count + lengthof(_linkstat_colours_in_legenda); ++i) {
		_legend_linkstats[i].legend = STR_EMPTY;
		_legend_linkstats[i].colour = LinkGraphOverlay::LINK_COLOURS[_settings_client.gui.linkgraph_colours][_linkstat_colours_in_legenda[i - _smallmap_cargo_count]];
		_legend_linkstats[i].show_on_map = true;
	}

	_legend_linkstats[_smallmap_cargo_count].legend = STR_LINKGRAPH_LEGEND_UNUSED;
	_legend_linkstats[i - 1].legend = STR_LINKGRAPH_LEGEND_OVERLOADED;
	_legend_linkstats[(_smallmap_cargo_count + i - 1) / 2].legend = STR_LINKGRAPH_LEGEND_SATURATED;
	_legend_linkstats[i].end = true;
}

/** Legend to use for each \c SmallMapType. */
static const EnumIndexArray<std::span<const LegendAndColour>, SmallMapType, SmallMapType::End> _legend_table{
	_legend_land_contours,
	_legend_vehicles,
	_legend_from_industries,
	_legend_linkstats,
	_legend_routes,
	_legend_vegetation,
	_legend_land_owners,
};

/** Available colour schemes for height maps. */
SmallMapColourScheme _heightmap_schemes[] = {
	{{}, _green_map_heights,      MKCOLOUR_XXXX(PixelColour{0x54})}, ///< Green colour scheme.
	{{}, _dark_green_map_heights, MKCOLOUR_XXXX(PixelColour{0x62})}, ///< Dark green colour scheme.
	{{}, _violet_map_heights,     MKCOLOUR_XXXX(PixelColour{0x81})}, ///< Violet colour scheme.
};

/**
 * (Re)build the colour tables for the legends.
 */
void BuildLandLegend()
{
	/* The smallmap window has never been initialized, so no need to change the legend. */
	if (_heightmap_schemes[0].height_colours.empty()) return;

	/*
	 * The general idea of this function is to fill the legend with an appropriate evenly spaced
	 * selection of height levels. All entries with STR_TINY_BLACK_HEIGHT are reserved for this.
	 * At the moment there are twelve of these.
	 *
	 * The table below defines up to which height level a particular delta in the legend should be
	 * used. One could opt for just dividing the maximum height and use that as delta, but that
	 * creates many "ugly" legend labels, e.g. once every 950 meter. As a result, this table will
	 * reduce the number of deltas to 7: every 100m, 200m, 300m, 500m, 750m, 1000m and 1250m. The
	 * deltas are closer together at the lower numbers because going from 12 entries to just 4, as
	 * would happen when replacing 200m and 300m by 250m, would mean the legend would be short and
	 * that might not be considered appropriate.
	 *
	 * The current method yields at least 7 legend entries and at most 12. It can be increased to
	 * 8 by adding a 150m and 400m option, but especially 150m creates ugly heights.
	 *
	 * It tries to evenly space the legend items over the two columns that are there for the legend.
	 */

	/* Table for delta; if max_height is less than the first column, use the second column as value. */
	uint deltas[][2] = { { 24, 2 }, { 48, 4 }, { 72, 6 }, { 120, 10 }, { 180, 15 }, { 240, 20 }, { MAX_TILE_HEIGHT + 1, 25 }};
	uint i = 0;
	for (; _settings_game.construction.map_height_limit >= deltas[i][0]; i++) {
		/* Nothing to do here. */
	}
	uint delta = deltas[i][1];

	int total_entries = (_settings_game.construction.map_height_limit / delta) + 1;
	int rows = CeilDiv(total_entries, 2);
	int j = 0;

	for (i = 0; i < lengthof(_legend_land_contours) - 1 && j < total_entries; i++) {
		if (_legend_land_contours[i].legend != STR_TINY_BLACK_HEIGHT) continue;

		_legend_land_contours[i].col_break = j % rows == 0;
		_legend_land_contours[i].end = false;
		_legend_land_contours[i].height = j * delta;
		_legend_land_contours[i].colour = PixelColour{static_cast<uint8_t>(_heightmap_schemes[_settings_client.gui.smallmap_land_colour].height_colours[_legend_land_contours[i].height])};
		j++;
	}
	_legend_land_contours[i].end = true;
}

/**
 * Completes the array for the owned property legend.
 */
void BuildOwnerLegend()
{
	_legend_land_owners[1].colour = PixelColour{static_cast<uint8_t>(_heightmap_schemes[_settings_client.gui.smallmap_land_colour].default_colour)};

	int i = NUM_NO_COMPANY_ENTRIES;
	for (const Company *c : Company::Iterate()) {
		_legend_land_owners[i].colour = GetCompanyColourGradient(c->index, Shade::Light);
		_legend_land_owners[i].company = c->index;
		_legend_land_owners[i].show_on_map = true;
		_legend_land_owners[i].col_break = false;
		_legend_land_owners[i].end = false;
		_company_to_list_pos[c->index] = i;
		i++;
	}

	/* Terminate the list */
	_legend_land_owners[i].end = true;

	/* Store maximum amount of owner legend entries. */
	_smallmap_company_count = i;
}

/**
 * Test if a water tile is a dry coast tile, i.e. no half water.
 * @param tile The tile.
 * @return true iff the tile is a dry coast tile.
 */
static bool IsDryCoast(TileIndex tile)
{
	if (!IsTileType(tile, TileType::Water)) return false;
	if (IsNonFloodingWaterTile(tile)) return false; // Quick exit for normal bulk water
	return IsCoast(tile) && !IsSlopeWithOneCornerRaised(GetTileSlope(tile));
}

static TileType GetSmallMapTileType(TileIndex tile, TileType t)
{
	if (t == TileType::Water && IsDryCoast(tile)) {
		return TileType::Clear;
	}
	if (t == TileType::Object && GetObjectHasViewportMapViewOverride(tile)) {
		ObjectViewportMapType vmtype = OVMT_DEFAULT;
		const ObjectSpec *spec = ObjectSpec::GetByTile(tile);
		if (spec->ctrl_flags.Test(ObjectCtrlFlag::ViewportMapTypeSet)) vmtype = spec->vport_map_type;
		if (vmtype == OVMT_CLEAR && spec->ctrl_flags.Test(ObjectCtrlFlag::UseLandGround)) {
			if (IsTileOnWater(tile) && GetObjectGroundType(tile) != OBJECT_GROUND_SHORE) {
				vmtype = OVMT_WATER;
			}
		}
		switch (vmtype) {
			case OVMT_DEFAULT:
				break;

			case OVMT_TREES:
				t = TileType::Trees;
				break;

			case OVMT_HOUSE:
				t = TileType::House;
				break;

			case OVMT_WATER:
				t = TileType::Water;
				break;

			default:
				t = TileType::Clear;
				break;
		}
	}
	return t;
}

/**
 * Return the colour a tile would be displayed with in the small map in mode "Contour".
 * @param tile The tile of which we would like to get the colour.
 * @param t    Effective tile type of the tile (see #SmallMapWindow::GetTileColours).
 * @return The colour of tile in the small map in mode "Contour"
 */
static inline uint32_t GetSmallMapContoursPixels(TileIndex tile, TileType t)
{
	const SmallMapColourScheme *cs = &_heightmap_schemes[_settings_client.gui.smallmap_land_colour];
	return ApplyMask(cs->height_colours[TileHeight(tile)], _smallmap_contours_andor[GetSmallMapTileType(tile, t)]);
}

/**
 * Return the colour a tile would be displayed with in the small map in mode "Vehicles".
 *
 * @param tile The tile of which we would like to get the colour.
 * @param t    Effective tile type of the tile (see #SmallMapWindow::GetTileColours).
 * @return The colour of tile in the small map in mode "Vehicles"
 */
static inline uint32_t GetSmallMapVehiclesPixels(TileIndex tile, TileType t)
{
	const SmallMapColourScheme *cs = &_heightmap_schemes[_settings_client.gui.smallmap_land_colour];
	return ApplyMask(cs->default_colour, _smallmap_vehicles_andor[GetSmallMapTileType(tile, t)]);
}

/**
 * Return the colour a tile would be displayed with in the small map in mode "Industries".
 *
 * @param tile The tile of which we would like to get the colour.
 * @param t    Effective tile type of the tile (see #SmallMapWindow::GetTileColours).
 * @return The colour of tile in the small map in mode "Industries"
 */
static inline uint32_t GetSmallMapIndustriesPixels(TileIndex tile, TileType t)
{
	const SmallMapColourScheme *cs = &_heightmap_schemes[_settings_client.gui.smallmap_land_colour];
	return ApplyMask(_smallmap_show_heightmap ? cs->height_colours[TileHeight(tile)] : cs->default_colour, _smallmap_vehicles_andor[GetSmallMapTileType(tile, t)]);
}

/** Colour stops of the industry density heatmap: share of the peak density, RGB colour and opacity (0-255), low to high. */
struct IndustryHeatStop {
	float at;
	uint8_t r, g, b, alpha;
};
static const IndustryHeatStop _industry_heat_stops[] = {
	{0.00f, 0x2C, 0x7B, 0xB6, 0}, {0.08f, 0x2C, 0x7B, 0xB6, 110}, {0.30f, 0x00, 0xA6, 0xCA, 145}, {0.50f, 0x7F, 0xDC, 0x8A, 170},
	{0.70f, 0xF9, 0xD0, 0x57, 190}, {0.85f, 0xF2, 0x9E, 0x2E, 205}, {1.00f, 0xD7, 0x19, 0x1C, 220},
};

static constexpr uint INDUSTRY_HEAT_LEVELS = 32; ///< Number of distinct heat levels drawn.

/** For each heat level, the palette colour closest to each palette colour with that level's heat colour laid over it. */
static std::array<std::array<uint8_t, 256>, INDUSTRY_HEAT_LEVELS> _industry_heat_blend;
static bool _industry_heat_blend_built = false;

/** Build #_industry_heat_blend from the current palette. */
static void BuildIndustryHeatBlend()
{
	_industry_heat_blend_built = true;
	for (uint level = 0; level < INDUSTRY_HEAT_LEVELS; level++) {
		const float at = static_cast<float>(level) / (INDUSTRY_HEAT_LEVELS - 1);
		size_t upper = 1;
		while (upper < std::size(_industry_heat_stops) - 1 && _industry_heat_stops[upper].at < at) upper++;
		const IndustryHeatStop &from = _industry_heat_stops[upper - 1];
		const IndustryHeatStop &to = _industry_heat_stops[upper];
		const float t = std::clamp((at - from.at) / (to.at - from.at), 0.0f, 1.0f);
		auto mix = [t](float a, float b) { return a + (b - a) * t; };
		const float r = mix(from.r, to.r), g = mix(from.g, to.g), b = mix(from.b, to.b);
		const float alpha = mix(from.alpha, to.alpha) / 255.0f;

		for (uint base = 0; base < 256; base++) {
			const Colour &c = _cur_palette.palette[base];
			const float br = c.r + (r - c.r) * alpha, bg = c.g + (g - c.g) * alpha, bb = c.b + (b - c.b) * alpha;
			uint best = base;
			float best_dist = std::numeric_limits<float>::max();
			for (uint i = 1; i < PALETTE_ANIM_START; i++) {
				const Colour &p = _cur_palette.palette[i];
				const float dist = (p.r - br) * (p.r - br) + (p.g - bg) * (p.g - bg) + (p.b - bb) * (p.b - bb);
				if (dist < best_dist) {
					best_dist = dist;
					best = i;
				}
			}
			_industry_heat_blend[level][base] = static_cast<uint8_t>(best);
		}
	}
}

/**
 * Lay the industry density heatmap colour over the colours of a tile.
 * @param colours Colours of the tile, one palette index per byte.
 * @param heat Share of the peak density, in range 0..1.
 * @return The blended colours.
 */
static inline uint32_t BlendIndustryHeat(uint32_t colours, float heat)
{
	const uint level = std::min<uint>(static_cast<uint>(heat * (INDUSTRY_HEAT_LEVELS - 1) + 0.5f), INDUSTRY_HEAT_LEVELS - 1);
	if (level == 0) return colours;
	const auto &blend = _industry_heat_blend[level];
	return blend[GB(colours, 0, 8)] | (blend[GB(colours, 8, 8)] << 8) | (blend[GB(colours, 16, 8)] << 16) | (static_cast<uint32_t>(blend[GB(colours, 24, 8)]) << 24);
}

/**
 * Check whether any company serves an industry: cargo was transported from it or delivered to it, this or last month.
 * @param ind Industry to check.
 * @return True if the industry is served.
 */
static bool IsIndustryServed(const Industry *ind)
{
	for (const auto &p : ind->Produced()) {
		if (!IsValidCargoType(p.cargo)) continue;
		if (p.history[THIS_MONTH].transported > 0 || p.history[LAST_MONTH].transported > 0) return true;
	}

	EconTime::YearMonthDay ymd = EconTime::CurYMD();
	EconTime::Date last_month_start = ymd.month == 0
			? EconTime::ConvertYMDToDate(ymd.year - 1, 11, 1)
			: EconTime::ConvertYMDToDate(ymd.year, ymd.month - 1, 1);
	for (const auto &a : ind->Accepted()) {
		if (!IsValidCargoType(a.cargo)) continue;
		if (a.history != nullptr) {
			if ((*a.history)[THIS_MONTH].accepted > 0 || (*a.history)[LAST_MONTH].accepted > 0) return true;
		} else if (a.last_accepted >= last_month_start) {
			return true;
		}
	}
	return false;
}

/**
 * Can industries outside the sectors of the local company be hidden?
 * @return True when the game has sectors and the local client plays in a company; spectators own no sectors.
 */
static bool CanHideUnsectoredIndustries()
{
	return AreSectorsEnabled() && Company::IsValidID(_local_company);
}

/**
 * Check whether an industry passes the industry filters of the smallmap.
 * @param ind Industry to check.
 * @return True if the industry should be displayed.
 */
bool SmallMapWindow::IsIndustryShown(const Industry *ind)
{
	if (!_legend_from_industries[_industry_to_list_pos[ind->type]].show_on_map) return false;
	if (SmallMapWindow::hide_served_industries && IsIndustryServed(ind)) return false;
	return !(SmallMapWindow::hide_unsectored_industries && CanHideUnsectoredIndustries() && !CompanyHasSectorRightsInArea(ind->location, _local_company));
}

/** Recompute the industry density heatmap from the currently displayed industries. */
void SmallMapWindow::RecomputeIndustryHeat() const
{
	this->heat_dirty = false;
	if (!_industry_heat_blend_built) BuildIndustryHeatBlend();
	this->heat_w = std::max<uint>(1, Map::SizeX() >> HEAT_CELL_SHIFT);
	this->heat_h = std::max<uint>(1, Map::SizeY() >> HEAT_CELL_SHIFT);
	this->heat.assign(static_cast<size_t>(this->heat_w) * this->heat_h, 0.0f);
	this->heat_max = 0.0f;

	/* Each industry adds a quartic bump, 1 at its footprint's centre and 0 at the radius, measured to each cell's centre. */
	const float radius = SmallMapWindow::industry_heat_radius;
	const float cell_size = 1 << HEAT_CELL_SHIFT;
	for (const Industry *ind : Industry::Iterate()) {
		if (!IsIndustryShown(ind)) continue;
		const float cx = TileX(ind->location.tile) + ind->location.w / 2.0f;
		const float cy = TileY(ind->location.tile) + ind->location.h / 2.0f;
		const int first_x = std::max(0, static_cast<int>(std::floor((cx - radius) / cell_size)));
		const int last_x = std::min<int>(this->heat_w - 1, static_cast<int>(std::floor((cx + radius) / cell_size)));
		const int first_y = std::max(0, static_cast<int>(std::floor((cy - radius) / cell_size)));
		const int last_y = std::min<int>(this->heat_h - 1, static_cast<int>(std::floor((cy + radius) / cell_size)));
		for (int y = first_y; y <= last_y; y++) {
			const float dy = ((y + 0.5f) * cell_size - cy) / radius;
			for (int x = first_x; x <= last_x; x++) {
				const float dx = ((x + 0.5f) * cell_size - cx) / radius;
				const float u = dx * dx + dy * dy;
				if (u >= 1) continue;
				float &cell = this->heat[static_cast<size_t>(y) * this->heat_w + x];
				cell += (1 - u) * (1 - u);
				this->heat_max = std::max(this->heat_max, cell);
			}
		}
	}
}

/**
 * Return the colour a tile would be displayed with in the small map in mode "Routes".
 *
 * @param tile The tile of which we would like to get the colour.
 * @param t    Effective tile type of the tile (see #SmallMapWindow::GetTileColours).
 * @return The colour of tile  in the small map in mode "Routes"
 */
static inline uint32_t GetSmallMapRoutesPixels(TileIndex tile, TileType t)
{
	switch (t) {
		case TileType::Station:
			switch (GetStationType(tile)) {
				case StationType::Rail:    return MKCOLOUR_XXXX(PC_VERY_DARK_BROWN);
				case StationType::Airport: return MKCOLOUR_XXXX(PC_RED);
				case StationType::Truck:   return MKCOLOUR_XXXX(PC_ORANGE);
				case StationType::Bus:     return MKCOLOUR_XXXX(PC_YELLOW);
				case StationType::Dock:    return MKCOLOUR_XXXX(PC_LIGHT_BLUE);
				default:              return MKCOLOUR_FFFF;
			}

		case TileType::Railway: {
			AndOr andor = {
				MKCOLOUR_0XX0(GetRailTypeInfo(GetRailType(tile))->map_colour),
				_smallmap_contours_andor[t].mand
			};

			const SmallMapColourScheme &cs = _heightmap_schemes[_settings_client.gui.smallmap_land_colour];
			return ApplyMask(cs.default_colour, andor);
		}

		case TileType::Road: {
			const RoadTypeInfo *rti = nullptr;
			if (GetRoadTypeRoad(tile) != INVALID_ROADTYPE) {
				rti = GetRoadTypeInfo(GetRoadTypeRoad(tile));
			} else {
				rti = GetRoadTypeInfo(GetRoadTypeTram(tile));
			}
			if (rti != nullptr) {
				AndOr andor = {
					MKCOLOUR_0XX0(rti->map_colour),
					_smallmap_contours_andor[t].mand
				};

				const SmallMapColourScheme &cs = _heightmap_schemes[_settings_client.gui.smallmap_land_colour];
				return ApplyMask(cs.default_colour, andor);
			}
			[[fallthrough]];
		}

		default:
			/* Ground colour */
			const SmallMapColourScheme &cs = _heightmap_schemes[_settings_client.gui.smallmap_land_colour];
			return ApplyMask(cs.default_colour, _smallmap_contours_andor[GetSmallMapTileType(tile, t)]);
	}
}

/**
 * Return the colour a tile would be displayed with in the small map in mode "link stats".
 *
 * @param tile The tile of which we would like to get the colour.
 * @param t    Effective tile type of the tile (see #SmallMapWindow::GetTileColours).
 * @return The colour of tile in the small map in mode "link stats"
 */
static inline uint32_t GetSmallMapLinkStatsPixels(TileIndex tile, TileType t)
{
	return _smallmap_show_heightmap ? GetSmallMapContoursPixels(tile, t) : GetSmallMapRoutesPixels(tile, t);
}

static constexpr EnumIndexArray<uint32_t, ClearGround, ClearGround::MaxSize> _vegetation_clear_bits = {
	MKCOLOUR_XXXX(PC_GRASS_LAND), ///< full grass
	MKCOLOUR_XXXX(PC_ROUGH_LAND), ///< rough land
	MKCOLOUR_XXXX(PC_GREY),       ///< rocks
	MKCOLOUR_XXXX(PC_FIELDS),     ///< fields
	MKCOLOUR_XXXX(PC_LIGHT_BLUE), ///< snow
	MKCOLOUR_XXXX(PC_ORANGE),     ///< desert
	MKCOLOUR_XXXX(PC_GRASS_LAND), ///< unused
	MKCOLOUR_XXXX(PC_GRASS_LAND), ///< unused
};

/**
 * Return the colour a tile would be displayed with in the smallmap in mode "Vegetation".
 *
 * @param tile The tile of which we would like to get the colour.
 * @param t    Effective tile type of the tile (see #SmallMapWindow::GetTileColours).
 * @return The colour of tile  in the smallmap in mode "Vegetation"
 */
static inline uint32_t GetSmallMapVegetationPixels(TileIndex tile, TileType t)
{
	switch (t) {
		case TileType::Clear:
			if (IsClearGround(tile, ClearGround::Grass)) {
				if (GetClearDensity(tile) < 3) return MKCOLOUR_XXXX(PC_BARE_LAND);
				if (GetTropicZone(tile) == TropicZone::Rainforest) return MKCOLOUR_XXXX(PC_RAINFOREST);
			}
			return _vegetation_clear_bits[IsSnowTile(tile) ? ClearGround::Snow : GetClearGround(tile)];

		case TileType::Water:
			if (IsDryCoast(tile)) return (GetTropicZone(tile) == TropicZone::Rainforest) ? MKCOLOUR_XXXX(PC_RAINFOREST) : MKCOLOUR_XXXX(PC_GRASS_LAND);
			return ApplyMask(MKCOLOUR_XXXX(PC_GRASS_LAND), _smallmap_vehicles_andor[t]);

		case TileType::Industry:
			return IsTileForestIndustry(tile) ? MKCOLOUR_XXXX(PC_GREEN) : MKCOLOUR_XXXX(PC_DARK_RED);

		case TileType::Trees:
			if (GetTreeGround(tile) == TreeGround::SnowOrDesert || GetTreeGround(tile) == TreeGround::RoughSnow) {
				return (_settings_game.game_creation.landscape == LandscapeType::Arctic) ? MKCOLOUR_XYYX(PC_LIGHT_BLUE, PC_TREES) : MKCOLOUR_XYYX(PC_ORANGE, PC_TREES);
			}
			return (GetTropicZone(tile) == TropicZone::Rainforest) ? MKCOLOUR_XYYX(PC_RAINFOREST, PC_TREES) : MKCOLOUR_XYYX(PC_GRASS_LAND, PC_TREES);

		case TileType::Object: {
			if (!GetObjectHasViewportMapViewOverride(tile)) return ApplyMask(MKCOLOUR_XXXX(PC_GRASS_LAND), _smallmap_vehicles_andor[t]);
			ObjectViewportMapType vmtype = OVMT_DEFAULT;
			const ObjectSpec *spec = ObjectSpec::GetByTile(tile);
			if (spec->ctrl_flags.Test(ObjectCtrlFlag::ViewportMapTypeSet)) vmtype = spec->vport_map_type;

			switch (vmtype) {
				case OVMT_CLEAR:
					if (spec->ctrl_flags.Test(ObjectCtrlFlag::UseLandGround)) {
						if (IsTileOnWater(tile) && GetObjectGroundType(tile) != OBJECT_GROUND_SHORE) {
							t = TileType::Water;
						} else {
							switch (GetObjectGroundType(tile)) {
								case OBJECT_GROUND_GRASS:
									if (GetObjectGroundDensity(tile) < 3) return MKCOLOUR_XXXX(PC_BARE_LAND);
									if (GetTropicZone(tile) == TropicZone::Rainforest) return MKCOLOUR_XXXX(PC_RAINFOREST);
									return _vegetation_clear_bits[ClearGround::Grass];

								case OBJECT_GROUND_SNOW_DESERT:
									return _vegetation_clear_bits[_settings_game.game_creation.landscape == LandscapeType::Tropic ? ClearGround::Desert : ClearGround::Snow];

								case OBJECT_GROUND_SHORE:
									t = TileType::Water;
									break;

								default:
									/* This should never be reached, just draw as normal as a fallback */
									break;
							}
						}
					} else {
						return MKCOLOUR_XXXX(PC_BARE_LAND);
					}
					break;
				case OVMT_GRASS:
					if (GetTropicZone(tile) == TropicZone::Rainforest) return MKCOLOUR_XXXX(PC_RAINFOREST);
					return _vegetation_clear_bits[ClearGround::Grass];
				case OVMT_ROUGH:
					return _vegetation_clear_bits[ClearGround::Rough];
				case OVMT_ROCKS:
					return _vegetation_clear_bits[ClearGround::Rocks];
				case OVMT_FIELDS:
					return _vegetation_clear_bits[ClearGround::Fields];
				case OVMT_SNOW:
					return _vegetation_clear_bits[ClearGround::Snow];
				case OVMT_DESERT:
					return _vegetation_clear_bits[ClearGround::Desert];
				case OVMT_TREES: {
					const TreeGround tg = (TreeGround)GB(spec->vport_map_subtype, 0, 4);
					if (tg == TreeGround::SnowOrDesert || tg == TreeGround::RoughSnow) {
						return (_settings_game.game_creation.landscape == LandscapeType::Arctic) ? MKCOLOUR_XYYX(PC_LIGHT_BLUE, PC_TREES) : MKCOLOUR_XYYX(PC_ORANGE, PC_TREES);
					}
					return (GetTropicZone(tile) == TropicZone::Rainforest) ? MKCOLOUR_XYYX(PC_RAINFOREST, PC_TREES) : MKCOLOUR_XYYX(PC_GRASS_LAND, PC_TREES);
				}
				case OVMT_HOUSE:
					t = TileType::House;
					break;
				case OVMT_WATER:
					t = TileType::Water;
					break;

				default:
					break;
			}
			return ApplyMask(MKCOLOUR_XXXX(PC_GRASS_LAND), _smallmap_vehicles_andor[t]);
		}

		default:
			return ApplyMask(MKCOLOUR_XXXX(PC_GRASS_LAND), _smallmap_vehicles_andor[t]);
	}
}

/**
 * Return the colour a tile would be displayed with in the small map in mode "Owner".
 *
 * @param tile The tile of which we would like to get the colour.
 * @param t    Effective tile type of the tile (see #SmallMapWindow::GetTileColours).
 * @return The colour of tile in the small map in mode "Owner"
 */
static inline uint32_t GetSmallMapOwnerPixels(TileIndex tile, TileType t)
{
	Owner o;

	switch (t) {
		case TileType::Industry: return MKCOLOUR_XXXX(PC_DARK_GREY);
		case TileType::House:    return MKCOLOUR_XXXX(PC_DARK_RED);
		case TileType::Road:
			o = GetRoadOwner(tile, HasRoadTypeRoad(tile) ? RoadTramType::Road : RoadTramType::Tram);
			break;

		default:
			o = GetTileOwner(tile);
			break;
	}

	if ((o < MAX_COMPANIES && !_legend_land_owners[_company_to_list_pos[o]].show_on_map) || o == OWNER_NONE || o == OWNER_WATER) {
		if (t == TileType::Water && !IsDryCoast(tile)) return MKCOLOUR_XXXX(PC_WATER);
		const SmallMapColourScheme *cs = &_heightmap_schemes[_settings_client.gui.smallmap_land_colour];
		return _smallmap_show_heightmap ? cs->height_colours[TileHeight(tile)] : cs->default_colour;
	} else if (o == OWNER_TOWN) {
		return MKCOLOUR_XXXX(PC_DARK_RED);
	}

	assert_msg(o < MAX_COMPANIES, "smallmap: unexpected owner {} of tile {}", o, tile);
	return MKCOLOUR_XXXX(_legend_land_owners[_company_to_list_pos[o]].colour);
}

/** Vehicle colours in #SmallMapType::Vehicles mode. Indexed by #VehicleType. */
static constexpr VehicleTypeIndexArray<PixelColour, VehicleType::End> _vehicle_type_colours = {
	PC_RED, PC_YELLOW, PC_LIGHT_BLUE, PC_WHITE, PC_BLACK, PC_RED
};


/** Notify the industry chain window to stop sending newly selected industries. */
/* static */ void SmallMapWindow::BreakIndustryChainLink()
{
	InvalidateWindowClassesData(WindowClass::IndustryCargoes, NUM_INDUSTRYTYPES);
}

inline Point SmallMapWindow::TileToPixel(int tx, int ty) const
{
	return {
		(ty - tx) * 2 / this->zoom + this->scroll_x,
		(ty + tx) / this->zoom + this->scroll_y,
	};
}

/**
 * Determine the tile relative to the base tile of the smallmap, and the pixel position at
 * that tile for a point in the smallmap.
 * @param px       Horizontal coordinate of the pixel.
 * @param py       Vertical coordinate of the pixel.
 */
inline Point SmallMapWindow::PixelToTile(int px, int py) const
{
	px -= this->scroll_x;
	py -= this->scroll_y;

	return {
		(py * 2 - px) * this->zoom / 4,
		(py * 2 + px) * this->zoom / 4,
	};
}

/**
 * Initialize or change the zoom level.
 * @param change  Way to change the zoom level.
 * @param zoom_pt Position to keep fixed while zooming.
 * @pre \c *zoom_pt should contain a point in the smallmap display when zooming in or out.
 */
void SmallMapWindow::SetZoomLevel(ZoomLevelChange change, const Point *zoom_pt)
{
	static const int tile_zoomlevels[] = {1, 1, 1, 2, 4, 6, 8}; // Available zoom levels. Bigger number means more zoom-out (further away).
	static const int ui_zoomlevels[] = {4, 2, 1, 1, 1, 1, 1};
	static const int MIN_ZOOM_INDEX = 0;
	static const int MAX_ZOOM_INDEX = lengthof(tile_zoomlevels) - 1;

	int new_index, cur_index;
	Point tile;
	switch (change) {
		case ZoomLevelChange::Init:
			cur_index = - 1; // Definitely different from new_index.
			new_index = Clamp((int)_gui_zoom, MIN_ZOOM_INDEX, MAX_ZOOM_INDEX);
			tile.x = tile.y = 0;
			break;

		case ZoomLevelChange::ZoomIn:
		case ZoomLevelChange::ZoomOut:
			for (cur_index = MIN_ZOOM_INDEX; cur_index <= MAX_ZOOM_INDEX; cur_index++) {
				if (this->tile_zoom == tile_zoomlevels[cur_index] && this->ui_zoom == ui_zoomlevels[cur_index]) break;
			}
			assert(cur_index <= MAX_ZOOM_INDEX);

			tile = this->PixelToTile(zoom_pt->x, zoom_pt->y);
			new_index = Clamp(cur_index + ((change == ZoomLevelChange::ZoomIn) ? -1 : 1), MIN_ZOOM_INDEX, MAX_ZOOM_INDEX);
			break;

		default: NOT_REACHED();
	}

	if (new_index != cur_index) {
		this->tile_zoom = tile_zoomlevels[new_index];
		this->ui_zoom = ui_zoomlevels[new_index];
		this->zoom = this->tile_zoom * TILE_SIZE / this->ui_zoom;
		if (cur_index >= 0) {
			Point new_tile = this->TileToPixel(tile.x, tile.y);
			this->scroll_x += zoom_pt->x - new_tile.x;
			this->scroll_y += zoom_pt->y - new_tile.y;
		}
		this->SetWidgetDisabledState(WID_SM_ZOOM_IN,  this->ui_zoom == ui_zoomlevels[MIN_ZOOM_INDEX]);
		this->SetWidgetDisabledState(WID_SM_ZOOM_OUT, this->tile_zoom == tile_zoomlevels[MAX_ZOOM_INDEX]);
		this->SetDirty();
	}
}

/**
 * Decide which colours to show to the user for a group of tiles.
 * @param ta Tile area to investigate.
 * @return Colours to display.
 */
inline uint32_t SmallMapWindow::GetTileColours(const TileArea &ta) const
{
	int importance = 0;
	TileIndex tile = INVALID_TILE; // Position of the most important tile.
	TileType et = TileType::Void;         // Effective tile type at that position.

	for (TileIndex ti : ta) {
		TileType ttype = GetTileType(ti);

		switch (ttype) {
			case TileType::TunnelBridge: {
				TransportType tt = GetTunnelBridgeTransportType(ti);

				switch (tt) {
					case TransportType::Rail: ttype = TileType::Railway; break;
					case TransportType::Road: ttype = TileType::Road;    break;
					default:             ttype = TileType::Water;   break;
				}
				break;
			}

			case TileType::Industry:
				/* Special handling of industries while in "Industries" smallmap view. */
				if (this->map_type == SmallMapType::Industries) {
					/* If industry is allowed to be seen, use its colour on the map.
					 * This has the highest priority above any value in _tiletype_importance. */
					IndustryType type = Industry::GetByTile(ti)->type;
					if (IsIndustryShown(Industry::GetByTile(ti))) {
						if (type == _smallmap_industry_highlight) {
							if (_smallmap_industry_highlight_state) return MKCOLOUR_XXXX(PC_WHITE);
						} else {
							return GetIndustrySpec(type)->map_colour.p * 0x01010101;
						}
					}
					/* Otherwise make it disappear */
					ttype = IsTileOnWater(ti) ? TileType::Water : TileType::Clear;
				}
				break;

			default:
				break;
		}

		if (_tiletype_importance[ttype] > importance) {
			importance = _tiletype_importance[ttype];
			tile = ti;
			et = ttype;
		}
	}

	switch (this->map_type) {
		case SmallMapType::Contour:
			return GetSmallMapContoursPixels(tile, et);

		case SmallMapType::Vehicles:
			return GetSmallMapVehiclesPixels(tile, et);

		case SmallMapType::Industries: {
			uint32_t colours = GetSmallMapIndustriesPixels(tile, et);
			if (SmallMapWindow::show_industry_heat && tile != INVALID_TILE && this->heat_max > 0) {
				float h = this->heat[static_cast<size_t>(std::min<uint>(TileY(tile) >> HEAT_CELL_SHIFT, this->heat_h - 1)) * this->heat_w + std::min<uint>(TileX(tile) >> HEAT_CELL_SHIFT, this->heat_w - 1)];
				colours = BlendIndustryHeat(colours, h / this->heat_max);
			}
			return colours;
		}

		case SmallMapType::LinkStats:
			return GetSmallMapLinkStatsPixels(tile, et);

		case SmallMapType::Routes:
			return GetSmallMapRoutesPixels(tile, et);

		case SmallMapType::Vegetation:
			return GetSmallMapVegetationPixels(tile, et);

		case SmallMapType::Owners:
			return GetSmallMapOwnerPixels(tile, et);

		default: NOT_REACHED();
	}
}

/**
 * Draws one column of tiles of the small map in a certain mode onto the screen buffer, skipping the shifted rows in between.
 *
 * @param dst Pointer to a part of the screen buffer to write to.
 * @param xc The X coordinate of the first tile in the column.
 * @param yc The Y coordinate of the first tile in the column
 * @param pitch Number of pixels to advance in the screen buffer each time a pixel is written.
 * @param reps Number of lines to draw
 * @param start_pos Position of first pixel to draw.
 * @param end_pos Position of last pixel to draw (exclusive).
 * @param blitter current blitter
 * @note If pixel position is below \c 0, skip drawing.
 */
void SmallMapWindow::DrawSmallMapColumn(void *dst, uint xc, uint yc, int pitch, int reps, int start_pos, int end_pos, int y, int end_y, Blitter *blitter) const
{
	void *dst_ptr_abs_end = blitter->MoveTo(_screen.dst_ptr, 0, _screen.height);
	uint min_xy = _settings_game.construction.freeform_edges ? 1 : 0;
	/* Zoomed in, the borders are drawn as lines by DrawSectorBorders() instead. */
	const bool sector_borders = SmallMapWindow::show_sector_borders && MapHasSectors() && this->ui_zoom == 1;

	int hidden_x = std::max(0, -start_pos);
	int hidden_idx = hidden_x / this->ui_zoom;
	int hidden_mod = hidden_x % this->ui_zoom;

	do {
		/* Check if the tile (xc,yc) is within the map range */
		if (xc >= Map::MaxX() || yc >= Map::MaxY()) continue;

		/* Check if the dst pointer points to a pixel inside the screen buffer */
		if (dst < _screen.dst_ptr) continue;
		if (dst >= dst_ptr_abs_end) continue;

		/* Construct tilearea covered by (xc, yc, xc + this->zoom, yc + this->zoom) such that it is within min_xy limits. */
		TileArea ta;
		if (min_xy == 1 && (xc == 0 || yc == 0)) {
			if (this->tile_zoom == 1) continue; // The tile area is empty, don't draw anything.
			ta = TileArea(TileXY(std::max(min_xy, xc), std::max(min_xy, yc)), this->tile_zoom - (xc == 0), this->tile_zoom - (yc == 0));
		} else {
			ta = TileArea(TileXY(xc, yc), this->tile_zoom, this->tile_zoom);
		}
		ta.ClampToMap(); // Clamp to map boundaries (may contain TileType::Void tiles!).

		uint32_t tile_colours = this->GetTileColours(ta);
		/* Without zooming in, a tile is a row of 4 pixels, with its +X neighbour below its left half and its +Y neighbour
		 * below its right half. A sector border towards a neighbour therefore is that half of the tile. */
		uint32_t border_colours = tile_colours;
		if (sector_borders) {
			const SectorBorderSides sides = GetSectorBorderSides(TileXY(xc, yc), this->tile_zoom);
			if (sides.Test(SectorBorderSide::SouthWest)) border_colours = (border_colours & 0xFFFF0000) | SECTOR_BORDER_COLOURS;
			if (sides.Test(SectorBorderSide::SouthEast)) border_colours = (border_colours & 0x0000FFFF) | (SECTOR_BORDER_COLOURS << 16);
		}
		auto get_val_colour = [](uint32_t colours, uint8_t idx) -> PixelColour {
			return PixelColour{static_cast<uint8_t>(colours >> (idx * 8))};
		};
		if (this->ui_zoom == 1) {
			int idx = std::max(0, -start_pos);
			if (y >= 0 && y < end_y) {
				for (int pos = std::max(0, start_pos); pos < end_pos; pos++) {
					blitter->SetPixel(dst, idx, 0, get_val_colour(border_colours, idx));
					idx++;
				}
			}
		} else {
			auto ndst = dst;
			auto ny = y;
			for (auto i = 0; i < this->ui_zoom; i++) {
				if (ny >= 0 && ny < end_y) {
					int idx = hidden_idx;
					int j = hidden_mod;
					int x = hidden_x;
					for (int pos = std::max(0, start_pos); pos < end_pos; pos++) {
						blitter->SetPixel(ndst, x, 0, get_val_colour(tile_colours, idx));
						j++;
						x++;
						if (j == this->ui_zoom) {
							idx++;
							j = 0;
						}
					}
				}
				ndst = blitter->MoveTo(ndst, pitch, 0);
				ny++;
			}
		}
	/* Switch to next tile in the column */
	} while (xc += this->tile_zoom, yc += this->tile_zoom, dst = blitter->MoveTo(dst, pitch * this->ui_zoom * 2, 0), y += 2 * this->ui_zoom, --reps != 0);
}

/**
 * Adds vehicles to the smallmap.
 * @param dpi the part of the smallmap to be drawn into
 * @param blitter current blitter
 */
void SmallMapWindow::DrawVehicles(const DrawPixelInfo *dpi, Blitter *blitter) const
{
	for (const Vehicle *v : Vehicle::Iterate()) {
		if (v->type == VehicleType::Effect) continue;
		if (v->vehstatus.Any({VehState::Hidden, VehState::Unclickable})) continue;

		/* Remap into flat coordinates. */
		Point pt = this->TileToPixel(v->x_pos & ~TILE_UNIT_MASK, v->y_pos & ~TILE_UNIT_MASK);

		int y = pt.y - dpi->top;
		int x = pt.x - 1 * this->ui_zoom - dpi->left; // Offset X coordinate.
		if (!IsInsideMM(y, -this->ui_zoom + 1, dpi->height)) continue; // y is out of bounds.

		/* Calculate pointer to pixel and the colour */
		PixelColour colour = (this->map_type == SmallMapType::Vehicles) ? _vehicle_type_colours[v->type] : PC_WHITE;

		/* And draw either one or two pixels depending on clipping */
		auto min_i = std::max(0, -y);
		auto max_i = std::min(this->ui_zoom, dpi->height - y);
		auto min_j = std::max(0, -x);
		auto max_j = std::min(2 * this->ui_zoom, dpi->width - x);
		if (min_i < max_i && min_j < max_j) {
			blitter->DrawRectAt(dpi->dst_ptr, x + min_j, y + min_i, max_j - min_j, max_i - min_i, colour);
		}
	}
}

/**
 * Adds town names to the smallmap.
 * @param dpi the part of the smallmap to be drawn into
 */
void SmallMapWindow::DrawTowns(const DrawPixelInfo *dpi, const int vertical_padding) const
{
	for (const Town *t : Town::Iterate()) {
		/* Remap the town coordinate */
		Point pt = this->TileToPixel(TileX(t->xy) * TILE_SIZE, TileY(t->xy) * TILE_SIZE);
		int x = pt.x - (t->cache.sign.width_small >> 1);
		int y = pt.y + vertical_padding;

		/* Check if the town sign is within bounds */
		if (x + t->cache.sign.width_small > dpi->left &&
				x < dpi->left + dpi->width &&
				y + GetCharacterHeight(FontSize::Small) > dpi->top &&
				y < dpi->top + dpi->height) {
			/* And draw it. */
			DrawString(x, x + t->cache.sign.width_small, y, GetString(STR_SMALLMAP_TOWN, t->index));
		}
	}
}

/**
 * Outlines the footprints of the shown industries, white over black.
 * @param dpi the part of the smallmap to be drawn into
 */
void SmallMapWindow::DrawIndustryOutlines(const DrawPixelInfo *dpi) const
{
	const int offset = 2 * this->ui_zoom;
	for (const PixelColour colour : {PC_BLACK, PC_WHITE}) {
		const int width = colour.p == PC_BLACK.p ? 3 : 1;
		for (const Industry *i : Industry::Iterate()) {
			if (!IsIndustryShown(i)) continue;
			if (i->type == _smallmap_industry_highlight && !_smallmap_industry_highlight_state) continue;

			const int x0 = TileX(i->location.tile), y0 = TileY(i->location.tile);
			const int x1 = x0 + i->location.w, y1 = y0 + i->location.h;
			Point corners[4] = {
				this->TileToPixel(x0 * TILE_SIZE, y0 * TILE_SIZE), this->TileToPixel(x1 * TILE_SIZE, y0 * TILE_SIZE),
				this->TileToPixel(x1 * TILE_SIZE, y1 * TILE_SIZE), this->TileToPixel(x0 * TILE_SIZE, y1 * TILE_SIZE),
			};
			int left = INT_MAX, right = INT_MIN, top = INT_MAX, bottom = INT_MIN;
			for (Point &pt : corners) {
				pt.x += offset;
				left = std::min(left, pt.x); right = std::max(right, pt.x);
				top = std::min(top, pt.y); bottom = std::max(bottom, pt.y);
			}
			if (right < dpi->left - 2 || left > dpi->left + dpi->width + 2 || bottom < dpi->top - 2 || top > dpi->top + dpi->height + 2) continue;
			for (int c = 0; c < 4; c++) {
				const Point &a = corners[c], &b = corners[(c + 1) % 4];
				GfxDrawLine(a.x, a.y, b.x, b.y, colour, width);
			}
		}
	}
}

/**
 * Draws the sector borders on a zoomed in smallmap, as lines along the edges of the tiles.
 * Without zooming in, a tile is too small for that and DrawSmallMapColumn() colours the pixels at the border.
 * @param dpi the part of the smallmap to be drawn into
 */
void SmallMapWindow::DrawSectorBorders(const DrawPixelInfo *dpi) const
{
	/* The tiles in the drawn part of the smallmap, which is a diamond of tiles. */
	const Point corners[4] = {
		this->PixelToTile(dpi->left, dpi->top), this->PixelToTile(dpi->left + dpi->width, dpi->top),
		this->PixelToTile(dpi->left, dpi->top + dpi->height), this->PixelToTile(dpi->left + dpi->width, dpi->top + dpi->height),
	};
	int min_x = INT_MAX, max_x = INT_MIN, min_y = INT_MAX, max_y = INT_MIN;
	for (const Point &pt : corners) {
		min_x = std::min(min_x, pt.x); max_x = std::max(max_x, pt.x);
		min_y = std::min(min_y, pt.y); max_y = std::max(max_y, pt.y);
	}
	const int margin = 2;
	min_x = std::max(min_x / (int)TILE_SIZE - margin, 0);
	min_y = std::max(min_y / (int)TILE_SIZE - margin, 0);
	max_x = std::min(max_x / (int)TILE_SIZE + margin, (int)Map::MaxX());
	max_y = std::min(max_y / (int)TILE_SIZE + margin, (int)Map::MaxY());

	const int offset = 2 * this->ui_zoom;
	const int width = this->ui_zoom / 2;
	auto draw_edge = [&](int x0, int y0, int x1, int y1) {
		const Point a = this->TileToPixel(x0 * TILE_SIZE, y0 * TILE_SIZE);
		const Point b = this->TileToPixel(x1 * TILE_SIZE, y1 * TILE_SIZE);
		GfxDrawLine(a.x + offset, a.y, b.x + offset, b.y, SECTOR_BORDER_COLOUR, width);
	};

	for (int y = min_y; y <= max_y; y++) {
		for (int x = min_x; x <= max_x; x++) {
			const SectorBorderSides sides = GetSectorBorderSides(TileXY(x, y));
			if (sides.Test(SectorBorderSide::SouthWest)) draw_edge(x + 1, y, x + 1, y + 1);
			if (sides.Test(SectorBorderSide::SouthEast)) draw_edge(x, y + 1, x + 1, y + 1);
		}
	}
}

/**
 * Adds industry names to the smallmap.
 * @param dpi the part of the smallmap to be drawn into
 */
void SmallMapWindow::DrawIndustryNames(const DrawPixelInfo *dpi, const int vertical_padding) const
{
	if (this->map_type != SmallMapType::Industries) return;

	for (const Industry *i : Industry::Iterate()) {
		const LegendAndColour &tbl = _legend_from_industries[_industry_to_list_pos[i->type]];
		if (!IsIndustryShown(i)) continue;

		/* Industry names blink together with their blobs in the smallmap. */
		const bool is_blinking = i->type == _smallmap_industry_highlight && !_smallmap_industry_highlight_state;
		if (is_blinking) continue;

		if (_industry_to_name_string_width[i->type] == 0) {
			_industry_to_name_string_width[i->type] = GetStringBoundingBox(tbl.legend, FontSize::Small).width;
		}
		const uint16_t &legend_text_width = _industry_to_name_string_width[i->type];

		/* Remap the industry coordinate */
		const TileIndex &tile = i->location.GetCenterTile();
		const Point pt = this->TileToPixel(TileX(tile) * TILE_SIZE, TileY(tile) * TILE_SIZE);
		const int x = pt.x - (legend_text_width / 2);
		const int y = pt.y + vertical_padding;

		/* Check if the industry name is within bounds */
		if (x + legend_text_width > dpi->left &&
				x < dpi->left + dpi->width &&
				y + GetCharacterHeight(FontSize::Small) > dpi->top &&
				y < dpi->top + dpi->height) {

			/* And draw it. */
			DrawString(x, x + legend_text_width, y, tbl.legend, TextColour::White, AlignmentH::Start, false, FontSize::Small);
		}
	}
}

/**
 * Adds map indicators to the smallmap.
 */
void SmallMapWindow::DrawMapIndicators() const
{
	/* Find main viewport. */
	const Viewport *vp = GetMainWindow()->viewport;

	Point upper_left_smallmap_coord  = InverseRemapCoords2(vp->virtual_left, vp->virtual_top);
	Point lower_right_smallmap_coord = InverseRemapCoords2(vp->virtual_left + vp->virtual_width - 1, vp->virtual_top + vp->virtual_height - 1);

	Point upper_left = this->TileToPixel(upper_left_smallmap_coord.x, upper_left_smallmap_coord.y);
	Point lower_right = this->TileToPixel(lower_right_smallmap_coord.x, lower_right_smallmap_coord.y);

	SmallMapWindow::DrawVertMapIndicator(upper_left.x, upper_left.y, lower_right.y);
	SmallMapWindow::DrawVertMapIndicator(lower_right.x, upper_left.y, lower_right.y);

	SmallMapWindow::DrawHorizMapIndicator(upper_left.x, lower_right.x, upper_left.y);
	SmallMapWindow::DrawHorizMapIndicator(upper_left.x, lower_right.x, lower_right.y);
}

/**
 * Draws the small map.
 *
 * Basically, the small map is draw column of pixels by column of pixels. The pixels
 * are drawn directly into the screen buffer. The final map is drawn in multiple passes.
 * The passes are:
 * <ol><li>The colours of tiles in the different modes.</li>
 * <li>Town names (optional)</li></ol>
 *
 * @param dpi pointer to pixel to write onto
 */
void SmallMapWindow::DrawSmallMap(DrawPixelInfo *dpi, bool draw_indicators) const
{
	Blitter *blitter = BlitterFactory::GetCurrentBlitter();
	AutoRestoreBackup dpi_backup(_cur_dpi, dpi);

	if (this->map_type == SmallMapType::Industries && SmallMapWindow::show_industry_heat && (this->heat_dirty || this->heat.empty())) {
		this->RecomputeIndustryHeat();
	}

	/* Clear it */
	const PixelColour map_clear_color = (_settings_game.construction.map_edge_mode == MapEdgeMode::InfiniteWater) ? PC_WATER : PC_BLACK;
	GfxFillRect(dpi->left, dpi->top, dpi->left + dpi->width - 1, dpi->top + dpi->height - 1, map_clear_color);

	/* Which tile is displayed at (dpi->left, dpi->top)? */
	Point tile = this->PixelToTile(dpi->left, dpi->top);
	int tile_x = tile.x / (int)TILE_SIZE + this->tile_zoom;
	int tile_y = tile.y / (int)TILE_SIZE - 2 * this->tile_zoom;
	tile_x -= tile_x % this->tile_zoom;
	tile_y -= tile_y % this->tile_zoom;
	Point tile_pos = this->TileToPixel(tile_x * TILE_SIZE, tile_y * TILE_SIZE);
	int dx = tile_pos.x - dpi->left;
	int dy = tile_pos.y - dpi->top;

	int x = dx - 2 * this->ui_zoom;
	int y = dy;
	void *ptr = blitter->MoveTo(dpi->dst_ptr, x, y);
	bool even = true;

	for (;;) {
		/* Distance from left edge */
		if (x > -4 * this->ui_zoom) {
			if (x >= dpi->width) break; // Exit the loop.

			int end_pos = std::min(dpi->width, x + 4 * this->ui_zoom);
			int reps = (dpi->height - y + 3 * this->ui_zoom - 1) / 2 / this->ui_zoom; // Number of lines.
			if (reps > 0) {
				this->DrawSmallMapColumn(ptr, tile_x, tile_y, dpi->pitch, reps, x, end_pos, y, dpi->height, blitter);
			}
		}
		if (even) {
			tile_y += this->tile_zoom;
			y += this->ui_zoom;
			ptr = blitter->MoveTo(ptr, 0, this->ui_zoom);
		} else {
			tile_x -= this->tile_zoom;
			y -= this->ui_zoom;
			ptr = blitter->MoveTo(ptr, 0, -this->ui_zoom);
		}
		even = !even;
		ptr = blitter->MoveTo(ptr, 2 * this->ui_zoom, 0);
		x += 2 * this->ui_zoom;
	}

	/* Draw vehicles */
	if (this->map_type == SmallMapType::Contour || this->map_type == SmallMapType::Vehicles) this->DrawVehicles(dpi, blitter);

	/* Draw link stat overlay */
	if (this->map_type == SmallMapType::LinkStats) {
		this->overlay->PrepareDraw();
		this->overlay->Draw(BlitterFactory::GetCurrentBlitter(), dpi);
	}

	/* Draw sector borders, when the tiles are big enough for lines */
	if (SmallMapWindow::show_sector_borders && MapHasSectors() && this->ui_zoom > 1) this->DrawSectorBorders(dpi);

	const int map_labels_vertical_padding = ScaleGUITrad(2);

	/* Draw town names */
	if (this->show_towns) this->DrawTowns(dpi, map_labels_vertical_padding);

	/* Outline the industries the density is made of, so they stand out from it. */
	if (this->map_type == SmallMapType::Industries && SmallMapWindow::show_industry_heat) this->DrawIndustryOutlines(dpi);

	/* Draw industry names */
	if (this->show_ind_names) this->DrawIndustryNames(dpi, map_labels_vertical_padding);

	/* Draw map indicators */
	if (draw_indicators) this->DrawMapIndicators();
}

/**
 * Function to set up widgets depending on the information being shown on the smallmap.
 */
void SmallMapWindow::SetupWidgetData()
{
	StringID legend_tooltip;
	StringID enable_all_tooltip;
	StringID disable_all_tooltip;
	int industry_names_select_plane;
	int select_buttons_plane;
	switch (this->map_type) {
		case SmallMapType::Industries:
			legend_tooltip = STR_SMALLMAP_TOOLTIP_INDUSTRY_SELECTION;
			enable_all_tooltip = STR_SMALLMAP_TOOLTIP_ENABLE_ALL_INDUSTRIES;
			disable_all_tooltip = STR_SMALLMAP_TOOLTIP_DISABLE_ALL_INDUSTRIES;
			industry_names_select_plane = 0;
			select_buttons_plane = 0;
			break;

		case SmallMapType::Owners:
			legend_tooltip = STR_SMALLMAP_TOOLTIP_COMPANY_SELECTION;
			enable_all_tooltip = STR_SMALLMAP_TOOLTIP_ENABLE_ALL_COMPANIES;
			disable_all_tooltip = STR_SMALLMAP_TOOLTIP_DISABLE_ALL_COMPANIES;
			industry_names_select_plane = SZSP_NONE;
			select_buttons_plane = 0;
			break;

		case SmallMapType::LinkStats:
			legend_tooltip = STR_SMALLMAP_TOOLTIP_CARGO_SELECTION;
			enable_all_tooltip = STR_SMALLMAP_TOOLTIP_ENABLE_ALL_CARGOS;
			disable_all_tooltip = STR_SMALLMAP_TOOLTIP_DISABLE_ALL_CARGOS;
			industry_names_select_plane = SZSP_NONE;
			select_buttons_plane = 0;
			break;

		default:
			legend_tooltip = STR_NULL;
			enable_all_tooltip = STR_NULL;
			disable_all_tooltip = STR_NULL;
			industry_names_select_plane = SZSP_NONE;
			select_buttons_plane = 1;
			break;
	}

	this->GetWidget<NWidgetCore>(WID_SM_LEGEND)->SetToolTip(legend_tooltip);
	this->GetWidget<NWidgetCore>(WID_SM_ENABLE_ALL)->SetStringTip(STR_SMALLMAP_ENABLE_ALL, enable_all_tooltip);
	this->GetWidget<NWidgetCore>(WID_SM_DISABLE_ALL)->SetStringTip(STR_SMALLMAP_DISABLE_ALL, disable_all_tooltip);
	this->GetWidget<NWidgetStacked>(WID_SM_SHOW_IND_NAMES_SEL)->SetDisplayedPlane(industry_names_select_plane);
	this->GetWidget<NWidgetStacked>(WID_SM_SELECT_BUTTONS)->SetDisplayedPlane(select_buttons_plane);
}

SmallMapWindow::SmallMapWindow(WindowDesc &desc, int window_number) : Window(desc), refresh(GUITimer())
{
	_smallmap_industry_highlight = IT_INVALID;
	this->overlay = std::make_unique<LinkGraphOverlay>(this, WID_SM_MAP, CargoTypes{}, this->GetOverlayCompanyMask(), 1);
	this->CreateNestedTree();
	this->LowerWidget(WID_SM_CONTOUR + to_underlying(this->map_type));

	this->RebuildColourIndexIfNecessary();

	this->SetWidgetLoweredState(WID_SM_SHOW_HEIGHT, _smallmap_show_heightmap);

	this->SetWidgetLoweredState(WID_SM_TOGGLETOWNNAME, this->show_towns);
	this->SetWidgetLoweredState(WID_SM_SHOW_IND_NAMES, this->show_ind_names);
	this->SetWidgetLoweredState(WID_SM_SHOW_SECTORS, SmallMapWindow::show_sector_borders);
	this->SetWidgetLoweredState(WID_SM_HIDE_SERVED, SmallMapWindow::hide_served_industries);
	this->SetWidgetLoweredState(WID_SM_HIDE_UNSECTORED, SmallMapWindow::hide_unsectored_industries);
	this->SetWidgetLoweredState(WID_SM_SHOW_HEAT, SmallMapWindow::show_industry_heat);

	this->SetupWidgetData();
	this->FinishInitNested(window_number);

	this->SetZoomLevel(ZoomLevelChange::Init, nullptr);
	this->SmallMapCenterOnCurrentPos();
	this->SetOverlayCargoMask();
	this->refresh.SetInterval(this->GetRefreshPeriod());
}

/* virtual */ void SmallMapWindow::Close([[maybe_unused]] int data)
{
	this->BreakIndustryChainLink();
	this->Window::Close();
}

/**
 * Rebuilds the colour indices used for fast access to the smallmap contour colours based on the heightlevel.
 */
void SmallMapWindow::RebuildColourIndexIfNecessary()
{
	/* Rebuild colour indices if necessary. */
	if (SmallMapWindow::map_height_limit == _settings_game.construction.map_height_limit) return;

	for (auto &heightmap_scheme : _heightmap_schemes) {
		/* The heights go from 0 up to and including maximum. */
		size_t heights = _settings_game.construction.map_height_limit + 1;
		heightmap_scheme.height_colours.resize(heights);

		for (size_t z = 0; z < heights; z++) {
			size_t access_index = (heightmap_scheme.height_colours_base.size() * z) / heights;

			/* Choose colour by mapping the range (0..max heightlevel) on the complete colour table. */
			heightmap_scheme.height_colours[z] = heightmap_scheme.height_colours_base[access_index];
		}
	}

	SmallMapWindow::map_height_limit = _settings_game.construction.map_height_limit;
	BuildLandLegend();
}

/* virtual */ std::string SmallMapWindow::GetWidgetString(WidgetID widget, StringID stringid) const
{
	switch (widget) {
		case WID_SM_CAPTION:
			return GetString(STR_SMALLMAP_CAPTION, STR_SMALLMAP_TYPE_CONTOURS + to_underlying(this->map_type));

		case WID_SM_HEAT_RADIUS:
			return GetString(STR_SMALLMAP_HEAT_RADIUS, SmallMapWindow::industry_heat_radius);

		default:
			return this->Window::GetWidgetString(widget, stringid);
	}
}

/* virtual */ void SmallMapWindow::OnInit()
{
	uint min_width = 0;
	this->min_number_of_columns = INDUSTRY_MIN_NUMBER_OF_COLUMNS;
	this->min_number_of_fixed_rows = lengthof(_linkstat_colours_in_legenda);
	for (SmallMapType i : EnumRange(SmallMapType::End)) {
		uint height = 0;
		uint num_columns = 1;
		for (const LegendAndColour &tbl : _legend_table[i]) {
			if (tbl.end) break;
			std::string str;
			if (i == SmallMapType::Industries) {
				str = GetString(STR_SMALLMAP_INDUSTRY, tbl.legend, IndustryPool::MAX_SIZE);
			} else if (i == SmallMapType::LinkStats) {
				str = GetString(STR_SMALLMAP_LINKSTATS, tbl.legend);
			} else if (i == SmallMapType::Owners) {
				if (tbl.company != CompanyID::Invalid()) {
					if (!Company::IsValidID(tbl.company)) {
						/* Rebuild the owner legend. */
						BuildOwnerLegend();
						this->OnInit();
						return;
					}
					/* Non-fixed legend entries for the owner view. */
					str = GetString(STR_SMALLMAP_COMPANY, tbl.company);
				} else {
					str = GetString(tbl.legend);
				}
			} else {
				if (tbl.col_break) {
					this->min_number_of_fixed_rows = std::max(this->min_number_of_fixed_rows, height);
					height = 0;
					num_columns++;
				}
				height++;
				if (i == SmallMapType::Contour) {
					str = GetString(tbl.legend, tbl.height * TILE_HEIGHT_STEP);
				} else {
					str = GetString(tbl.legend);
				}
			}
			min_width = std::max(GetStringBoundingBox(str).width, min_width);
		}
		this->min_number_of_fixed_rows = std::max(this->min_number_of_fixed_rows, height);
		this->min_number_of_columns = std::max(this->min_number_of_columns, num_columns);
	}

	/* Width of the legend blob. */
	this->legend_width = (GetCharacterHeight(FontSize::Small) - ScaleGUITrad(1)) * 9 / 6;

	/* The width of a column is the minimum width of all texts + the size of the blob + some spacing */
	this->column_width = min_width + WidgetDimensions::scaled.hsep_normal + this->legend_width + WidgetDimensions::scaled.framerect.Horizontal();

	/* Cached string widths of industry names in the smallmap. Calculation is deferred to DrawIndustryNames(). */
	std::fill(std::begin(_industry_to_name_string_width), std::end(_industry_to_name_string_width), 0);
}

/* virtual */ void SmallMapWindow::OnPaint()
{
	this->SetWidgetDisabledState(WID_SM_SHOW_SECTORS, !MapHasSectors());
	this->SetWidgetDisabledState(WID_SM_HIDE_UNSECTORED, !CanHideUnsectoredIndustries());
	if (this->map_type == SmallMapType::Owners) {
		for (const LegendAndColour &tbl : _legend_table[this->map_type]) {
			if (tbl.end) break;
			if (tbl.company != CompanyID::Invalid() && !Company::IsValidID(tbl.company)) {
				/* Rebuild the owner legend. */
				BuildOwnerLegend();
				this->InvalidateData(1);
				break;
			}
		}
	}

	this->DrawWidgets();
}

/**
 * Draw a string legend.
 * @param text Rect to draw text in.
 * @param icon Rect to fill icon outline if not highlighted.
 * @param highlight Whether legend should be highlighted.
 * @param string String to draw.
 */
void SmallMapWindow::DrawLegend(const Rect &text, const Rect &icon, bool highlight, std::string_view string) const
{
	if (!highlight) {
		/* Simply draw the string, not the black border of the legend colour.
		 * This will enforce the idea of the disabled item */
		DrawString(text, string, TextColour::Grey);
	} else {
		DrawString(text, string, TextColour::Black);
		GfxFillRect(icon, PC_BLACK); // Outer border of the legend colour
	}
}

/**
 * Draw the icon of the 'show sector borders' button: a piece of map divided by the borders of three sectors.
 * There is no sprite for it in the base graphics, so it is drawn from lines.
 * @param r The rectangle of the button.
 */
static void DrawSectorBordersIcon(const Rect &r)
{
	static const int ICON_SIZE = 18; ///< Size of the icon in unscaled pixels.
	/** The borders, as lines in unscaled pixels within the icon. */
	static const Rect16 borders[] = {
		{1, 6, 8, 9},
		{8, 9, 16, 4},
		{8, 9, 10, 16},
	};

	const int unit = ScaleGUITrad(1);
	const int size = ICON_SIZE * unit;
	const int left = CentreBounds(r.left, r.right, size);
	const int top = CentreBounds(r.top, r.bottom, size);

	GfxFillRect(left, top, left + size - 1, top + size - 1, PC_BLACK);
	GfxFillRect(left + unit, top + unit, left + size - unit - 1, top + size - unit - 1, PC_GRASS_LAND);
	for (const Rect16 &line : borders) {
		GfxDrawLine(left + line.left * unit + unit / 2, top + line.top * unit + unit / 2, left + line.right * unit + unit / 2, top + line.bottom * unit + unit / 2, SECTOR_BORDER_COLOUR, unit);
	}
}

/**
 * Draw the icon of the 'screenshot' button: a camera.
 * There is no sprite for it in the base graphics, so it is drawn from rectangles.
 * @param r The rectangle of the button.
 */
static void DrawScreenshotIcon(const Rect &r)
{
	static const int ICON_SIZE = 18; ///< Size of the icon in unscaled pixels.
	/** The camera, as filled rectangles in unscaled pixels within the icon, drawn in this order. */
	static const std::pair<Rect16, PixelColour> parts[] = {
		{{5, 2, 10, 4}, PC_BLACK},        // Viewfinder, outline.
		{{6, 3, 9, 4}, PC_GREY},          // Viewfinder.
		{{1, 4, 16, 14}, PC_BLACK},       // Body, outline.
		{{2, 5, 15, 13}, PC_DARK_GREY},   // Body.
		{{2, 5, 15, 5}, PC_GREY},         // Body, light from above.
		{{13, 6, 14, 7}, PC_LIGHT_YELLOW}, // Flash.
		{{6, 6, 11, 13}, PC_BLACK},       // Lens, outline.
		{{5, 7, 12, 12}, PC_BLACK},       // Lens, outline.
		{{7, 7, 10, 12}, PC_GREY},        // Lens, ring.
		{{6, 8, 11, 11}, PC_GREY},        // Lens, ring.
		{{7, 8, 10, 11}, PC_DARK_BLUE},   // Lens, glass.
		{{8, 8, 9, 9}, PC_LIGHT_BLUE},    // Lens, reflection.
	};

	const int unit = ScaleGUITrad(1);
	const int left = CentreBounds(r.left, r.right, ICON_SIZE * unit);
	const int top = CentreBounds(r.top, r.bottom, ICON_SIZE * unit);
	for (const auto &[part, colour] : parts) {
		GfxFillRect(left + part.left * unit, top + part.top * unit, left + (part.right + 1) * unit - 1, top + (part.bottom + 1) * unit - 1, colour);
	}
}

/* virtual */ void SmallMapWindow::DrawWidget(const Rect &r, WidgetID widget) const
{
	switch (widget) {
		case WID_SM_MAP: {
			Rect ir = r.Shrink(WidgetDimensions::scaled.bevel);
			DrawPixelInfo new_dpi;
			if (!FillDrawPixelInfo(&new_dpi, ir)) return;
			this->DrawSmallMap(&new_dpi);
			break;
		}

		case WID_SM_SHOW_SECTORS:
			DrawSectorBordersIcon(r);
			break;

		case WID_SM_SCREENSHOT:
			DrawScreenshotIcon(r);
			break;

		case WID_SM_LEGEND: {
			uint columns = this->GetNumberColumnsLegend(r.Width());
			uint number_of_rows = this->GetNumberRowsLegend(columns);
			bool rtl = _current_text_dir == TD_RTL;
			uint i = 0; // Row counter for industry legend.
			uint row_height = GetCharacterHeight(FontSize::Small);
			int padding = ScaleGUITrad(1);

			Rect origin = r.WithWidth(this->column_width, rtl).Shrink(WidgetDimensions::scaled.framerect).WithHeight(row_height);
			Rect text = origin.Indent(this->legend_width + WidgetDimensions::scaled.hsep_normal, rtl);
			Rect icon = origin.WithWidth(this->legend_width, rtl).Shrink(0, padding, 0, 0);

			for (const LegendAndColour &tbl : _legend_table[this->map_type]) {
				if (tbl.end) break;
				if (tbl.col_break || ((this->map_type == SmallMapType::Industries || this->map_type == SmallMapType::Owners || this->map_type == SmallMapType::LinkStats) && i++ >= number_of_rows)) {
					/* Column break needed, continue at top, COLUMN_WIDTH pixels
					 * (one "row") to the right. */
					int x = rtl ? -(int)this->column_width : this->column_width;
					int y = origin.top - text.top;
					text = text.Translate(x, y);
					icon = icon.Translate(x, y);
					i = 1;
				}

				PixelColour legend_colour = tbl.colour;

				switch (this->map_type) {
					case SmallMapType::Industries:
						/* Industry name must be formatted, since it's not in tiny font in the specs.
						 * So, draw with a parameter and use the STR_SMALLMAP_INDUSTRY string, which is tiny font */
						if (tbl.show_on_map && tbl.type == _smallmap_industry_highlight) {
							legend_colour = _smallmap_industry_highlight_state ? PC_WHITE : PC_BLACK;
						}
						this->DrawLegend(text, icon, tbl.show_on_map, GetString(STR_SMALLMAP_INDUSTRY, tbl.legend, Industry::GetIndustryTypeCount(tbl.type)));
						break;

					case SmallMapType::LinkStats:
						this->DrawLegend(text, icon, tbl.show_on_map, GetString(STR_SMALLMAP_LINKSTATS, tbl.legend));
						break;

					case SmallMapType::Owners:
						if (tbl.company != CompanyID::Invalid()) {
							this->DrawLegend(text, icon, tbl.show_on_map, GetString(STR_SMALLMAP_COMPANY, tbl.company));
							break;
						}
						[[fallthrough]];

					default:
						/* Anything that is not an industry or a company is using normal process */
						GfxFillRect(icon, PC_BLACK);
						if (this->map_type == SmallMapType::Contour) {
							DrawString(text, GetString(tbl.legend, tbl.height * TILE_HEIGHT_STEP));
						} else {
							DrawString(text, tbl.legend);
						}
						break;
				}
				GfxFillRect(icon.Shrink(WidgetDimensions::scaled.bevel), legend_colour); // Legend colour

				text = text.Translate(0, row_height);
				icon = icon.Translate(0, row_height);
			}
		}
	}
}

/**
 * Select a new map type.
 * @param map_type New map type.
 */
void SmallMapWindow::SwitchMapType(SmallMapType map_type)
{
	uint columns = this->GetNumberColumnsLegend(this->GetWidget<NWidgetCore>(WID_SM_LEGEND)->GetCurrentRect().Width());
	int old_height = this->GetLegendHeight(columns);

	this->RaiseWidget(WID_SM_CONTOUR + to_underlying(this->map_type));
	this->map_type = map_type;
	this->LowerWidget(WID_SM_CONTOUR + to_underlying(this->map_type));

	int new_height = this->GetLegendHeight(columns);

	if (new_height != old_height) {
		this->ReInit(0, new_height - old_height);
	}

	this->SetupWidgetData();

	if (map_type == SmallMapType::LinkStats) this->overlay->SetDirty();
	if (map_type != SmallMapType::Industries) this->BreakIndustryChainLink();
	this->ReInit();
	this->refresh.SetInterval(this->GetRefreshPeriod());
}

/**
 * Get the number of rows in the legend from the number of columns. Those
 * are at least min_number_of_fixed_rows and possibly more if there are so
 * many cargoes, industry types or companies that they won't fit in the
 * available space.
 * @param columns Number of columns in the legend.
 * @return Number of rows needed for everything to fit in.
 */
inline uint SmallMapWindow::GetNumberRowsLegend(uint columns) const
{
	/* Reserve one column for link colours */
	uint num_rows = this->min_number_of_fixed_rows;
	if (this->map_type == SmallMapType::LinkStats) num_rows = std::max(num_rows, CeilDiv(_smallmap_cargo_count, columns - 1));
	if (this->map_type == SmallMapType::Industries) num_rows = std::max(num_rows, CeilDiv(std::max(_smallmap_industry_count, _smallmap_company_count), columns));
	return num_rows;
}

/**
 * Select and toggle a legend item. When CTRL is pressed, disable all other
 * items in the group defined by begin_legend_item and end_legend_item and
 * keep the clicked one enabled even if it was already enabled before. If
 * the other items in the group are all disabled already and CTRL is pressed
 * enable them instead.
 * @param click_pos the index of the item being selected
 * @param legend the legend from which we select
 * @param end_legend_item index one past the last item in the group to be inverted
 * @param begin_legend_item index of the first item in the group to be inverted
 */
void SmallMapWindow::SelectLegendItem(int click_pos, LegendAndColour *legend, int end_legend_item, int begin_legend_item)
{
	if (_ctrl_pressed) {
		/* Disable all, except the clicked one */
		bool changes = false;
		for (int i = begin_legend_item; i != end_legend_item; i++) {
			bool new_state = (i == click_pos);
			if (legend[i].show_on_map != new_state) {
				changes = true;
				legend[i].show_on_map = new_state;
			}
		}
		if (!changes) {
			/* Nothing changed? Then show all (again). */
			for (int i = begin_legend_item; i != end_legend_item; i++) {
				legend[i].show_on_map = true;
			}
		}
	} else {
		legend[click_pos].show_on_map = !legend[click_pos].show_on_map;
	}

	if (this->map_type == SmallMapType::Industries) this->BreakIndustryChainLink();
}

/**
 * Set the link graph overlay cargo mask from the legend.
 */
void SmallMapWindow::SetOverlayCargoMask()
{
	CargoTypes cargo_mask{};
	for (int i = 0; i != _smallmap_cargo_count; ++i) {
		if (_legend_linkstats[i].show_on_map) cargo_mask.Set(static_cast<CargoType>(_legend_linkstats[i].type));
	}
	this->overlay->SetCargoMask(cargo_mask);
}

/**
 * Determines the mouse position on the legend.
 * @param pt Mouse position.
 * @return Legend item under the mouse.
 */
int SmallMapWindow::GetPositionOnLegend(Point pt)
{
	const NWidgetBase *wi = this->GetWidget<NWidgetBase>(WID_SM_LEGEND);
	uint line = (pt.y - wi->pos_y - WidgetDimensions::scaled.framerect.top) / GetCharacterHeight(FontSize::Small);
	uint columns = this->GetNumberColumnsLegend(wi->current_x);
	uint number_of_rows = this->GetNumberRowsLegend(columns);
	if (line >= number_of_rows) return -1;

	bool rtl = _current_text_dir == TD_RTL;
	int x = pt.x - wi->pos_x;
	if (rtl) x = wi->current_x - x;
	uint column = (x - WidgetDimensions::scaled.framerect.left) / this->column_width;

	return (column * number_of_rows) + line;
}

/* virtual */ void SmallMapWindow::OnMouseOver([[maybe_unused]] Point pt, WidgetID widget)
{
	IndustryType new_highlight = IT_INVALID;
	if (widget == WID_SM_LEGEND && this->map_type == SmallMapType::Industries) {
		int industry_pos = GetPositionOnLegend(pt);
		if (industry_pos >= 0 && industry_pos < _smallmap_industry_count) {
			new_highlight = _legend_from_industries[industry_pos].type;
		}
	}
	if (new_highlight != _smallmap_industry_highlight) {
		_smallmap_industry_highlight = new_highlight;
		this->refresh.SetInterval(this->GetRefreshPeriod());
		_smallmap_industry_highlight_state = true;
		this->SetDirty();
	}
}

/* virtual */ void SmallMapWindow::OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count)
{
	switch (widget) {
		case WID_SM_MAP: { // Map window
			if (click_count > 0) this->mouse_capture_widget = widget;

			const NWidgetBase *wid = this->GetWidget<NWidgetBase>(WID_SM_MAP);
			Window *w = GetMainWindow();
			pt = this->PixelToTile(pt.x - wid->pos_x, pt.y - wid->pos_y);
			ScrollWindowTo(pt.x, pt.y, -1, w);
			this->SetDirty();
			break;
		}

		case WID_SM_ZOOM_IN:
		case WID_SM_ZOOM_OUT: {
			const NWidgetBase *wid = this->GetWidget<NWidgetBase>(WID_SM_MAP);
			Point zoom_pt = { (int)wid->current_x / 2, (int)wid->current_y / 2};
			this->SetZoomLevel((widget == WID_SM_ZOOM_IN) ? ZoomLevelChange::ZoomIn : ZoomLevelChange::ZoomOut, &zoom_pt);
			SndClickBeep();
			break;
		}

		case WID_SM_CONTOUR:    // Show land contours
		case WID_SM_VEHICLES:   // Show vehicles
		case WID_SM_INDUSTRIES: // Show industries
		case WID_SM_LINKSTATS:  // Show route map
		case WID_SM_ROUTES:     // Show transport routes
		case WID_SM_VEGETATION: // Show vegetation
		case WID_SM_OWNERS:     // Show land owners
			this->SwitchMapType((SmallMapType)(widget - WID_SM_CONTOUR));
			SndClickBeep();
			break;

		case WID_SM_CENTERMAP: // Center the smallmap again
			this->SmallMapCenterOnCurrentPos();
			this->HandleButtonClick(WID_SM_CENTERMAP);
			SndClickBeep();
			break;

		case WID_SM_TOGGLETOWNNAME: // Toggle town names
			this->show_towns = !this->show_towns;
			this->SetWidgetLoweredState(WID_SM_TOGGLETOWNNAME, this->show_towns);

			this->SetDirty();
			SndClickBeep();
			break;

		case WID_SM_SHOW_SECTORS: // Toggle sector borders
			SmallMapWindow::show_sector_borders = !SmallMapWindow::show_sector_borders;
			this->SetWidgetLoweredState(WID_SM_SHOW_SECTORS, SmallMapWindow::show_sector_borders);
			this->SetDirty();
			if (_settings_client.sound.click_beep) SndPlayFx(SND_15_BEEP);
			break;

		case WID_SM_HIDE_SERVED: // Toggle hiding of served industries
			SmallMapWindow::hide_served_industries = !SmallMapWindow::hide_served_industries;
			this->SetWidgetLoweredState(WID_SM_HIDE_SERVED, SmallMapWindow::hide_served_industries);
			this->heat_dirty = true;
			this->SetDirty();
			break;

		case WID_SM_HIDE_UNSECTORED: // Toggle hiding of industries outside the sectors of the local company
			SmallMapWindow::hide_unsectored_industries = !SmallMapWindow::hide_unsectored_industries;
			this->SetWidgetLoweredState(WID_SM_HIDE_UNSECTORED, SmallMapWindow::hide_unsectored_industries);
			this->heat_dirty = true;
			this->SetDirty();
			break;

		case WID_SM_SHOW_HEAT: // Toggle industry density heatmap
			SmallMapWindow::show_industry_heat = !SmallMapWindow::show_industry_heat;
			this->SetWidgetLoweredState(WID_SM_SHOW_HEAT, SmallMapWindow::show_industry_heat);
			this->heat_dirty = true;
			this->SetDirty();
			break;

		case WID_SM_HEAT_RADIUS: {
			DropDownList list;
			for (uint16_t radius : HEAT_RADII) {
				list.push_back(MakeDropDownListStringItem(GetString(STR_SMALLMAP_HEAT_RADIUS_ITEM, radius), radius));
			}
			ShowDropDownList(this, std::move(list), SmallMapWindow::industry_heat_radius, WID_SM_HEAT_RADIUS);
			break;
		}

		case WID_SM_SHOW_IND_NAMES: // Toggle industry names
			this->show_ind_names = !this->show_ind_names;
			this->SetWidgetLoweredState(WID_SM_SHOW_IND_NAMES, this->show_ind_names);

			this->SetDirty();
			SndClickBeep();
			break;

		case WID_SM_LEGEND: // Legend
			if (this->map_type == SmallMapType::Industries || this->map_type == SmallMapType::LinkStats || this->map_type == SmallMapType::Owners) {
				int click_pos = this->GetPositionOnLegend(pt);
				if (click_pos < 0) break;

				/* If industry type small map*/
				if (this->map_type == SmallMapType::Industries) {
					/* If click on industries label, find right industry type and enable/disable it. */
					if (click_pos < _smallmap_industry_count) {
						this->SelectLegendItem(click_pos, _legend_from_industries, _smallmap_industry_count);
						NotifyAllViewports(VPMT_INDUSTRY);
					}
				} else if (this->map_type == SmallMapType::LinkStats) {
					if (click_pos < _smallmap_cargo_count) {
						this->SelectLegendItem(click_pos, _legend_linkstats, _smallmap_cargo_count);
						this->SetOverlayCargoMask();
					}
				} else if (this->map_type == SmallMapType::Owners) {
					if (click_pos < _smallmap_company_count) {
						this->SelectLegendItem(click_pos, _legend_land_owners, _smallmap_company_count, NUM_NO_COMPANY_ENTRIES);
						NotifyAllViewports(VPMT_OWNER);
					}
				}
				this->SetDirty();
			}
			break;

		case WID_SM_ENABLE_ALL:
		case WID_SM_DISABLE_ALL: {
			LegendAndColour *tbl = nullptr;
			switch (this->map_type) {
				case SmallMapType::Industries:
					tbl = _legend_from_industries;
					NotifyAllViewports(VPMT_INDUSTRY);
					this->BreakIndustryChainLink();
					break;
				case SmallMapType::Owners:
					tbl = &(_legend_land_owners[NUM_NO_COMPANY_ENTRIES]);
					NotifyAllViewports(VPMT_OWNER);
					break;
				case SmallMapType::LinkStats:
					tbl = _legend_linkstats;
					break;
				default:
					NOT_REACHED();
			}
			for (;!tbl->end && tbl->legend != STR_LINKGRAPH_LEGEND_UNUSED; ++tbl) {
				tbl->show_on_map = (widget == WID_SM_ENABLE_ALL);
			}
			if (this->map_type == SmallMapType::LinkStats) this->SetOverlayCargoMask();
			this->SetDirty();
			break;
		}

		case WID_SM_SHOW_HEIGHT: // Enable/disable showing of heightmap.
			_smallmap_show_heightmap = !_smallmap_show_heightmap;
			this->SetWidgetLoweredState(WID_SM_SHOW_HEIGHT, _smallmap_show_heightmap);
			this->SetDirty();
			break;

		case WID_SM_SCREENSHOT:
			TakeScreenshot();
			break;
	}
}

/**
 * Some data on this window has become invalid.
 * @param data Information about the changed data.
 * - data = 0: Displayed industries at the industry chain window have changed.
 * - data = 1: Companies have changed.
 * - data = 2: Cheat changing the maximum heightlevel has been used, rebuild our heightlevel-to-colour index
 * @param gui_scope Whether the call is done from GUI scope. You may not do everything when not in GUI scope. See #InvalidateWindowData() for details.
 */
/* virtual */ void SmallMapWindow::OnInvalidateData(int data, bool gui_scope)
{
	if (!gui_scope) return;

	switch (data) {
		case 1:
			/* The owner legend has already been rebuilt. */
			this->ReInit();
			break;

		case 0: {
			if (this->map_type != SmallMapType::Industries) this->SwitchMapType(SmallMapType::Industries);
			break;
		}

		case 2:
			this->RebuildColourIndexIfNecessary();
			break;

		default: NOT_REACHED();
	}
	this->SetDirty();
}

/* virtual */ bool SmallMapWindow::OnRightClick([[maybe_unused]] Point pt, WidgetID widget)
{
	if (widget != WID_SM_MAP || _scrolling_viewport) return false;

	_scrolling_viewport = this;
	return true;
}

/* virtual */ void SmallMapWindow::OnMouseWheel(int wheel, WidgetID widget)
{
	if (widget != WID_SM_MAP) return;
	if (_settings_client.gui.scrollwheel_scrolling != ScrollWheelScrolling::Off) {
		const NWidgetBase *wid = this->GetWidget<NWidgetBase>(WID_SM_MAP);
		int cursor_x = _cursor.pos.x - this->left - wid->pos_x;
		int cursor_y = _cursor.pos.y - this->top  - wid->pos_y;
		Point pt = {cursor_x, cursor_y};
		this->SetZoomLevel((wheel < 0) ? ZoomLevelChange::ZoomIn : ZoomLevelChange::ZoomOut, &pt);
	}
}

/* virtual */ void SmallMapWindow::OnDropdownSelect(WidgetID widget, int index, int)
{
	if (widget != WID_SM_HEAT_RADIUS) return;
	SmallMapWindow::industry_heat_radius = static_cast<uint16_t>(index);
	this->heat_dirty = true;
	this->SetDirty();
}

/* virtual */ void SmallMapWindow::OnRealtimeTick(uint delta_ms)
{
	if (_pause_mode.Any()) delta_ms = this->PausedAdjustRefreshTimeDelta(delta_ms);

	/* Update the window every now and then */
	if (!this->refresh.Elapsed(delta_ms)) return;

	if (this->map_type == SmallMapType::LinkStats) {
		CompanyMask company_mask = this->GetOverlayCompanyMask();
		if (this->overlay->GetCompanyMask() != company_mask) {
			this->overlay->SetCompanyMask(company_mask);
		} else {
			this->overlay->SetDirty();
		}
	}
	_smallmap_industry_highlight_state = !_smallmap_industry_highlight_state;
	this->heat_dirty = true;

	this->refresh.SetInterval(this->GetRefreshPeriod());
	this->SetDirty();
}

uint SmallMapWindow::GetRefreshPeriod() const
{
	if (_smallmap_industry_highlight != IT_INVALID) return BLINK_PERIOD;

	switch (map_type) {
		case SmallMapType::Contour:
		case SmallMapType::Vehicles:
			return FORCE_REFRESH_PERIOD_VEH * (1 + (this->tile_zoom / 2));

		case SmallMapType::LinkStats:
			return FORCE_REFRESH_PERIOD_LINK_GRAPH * (1 + (this->tile_zoom / 6));

		default:
			return FORCE_REFRESH_PERIOD * (1 + (this->tile_zoom / 6));
	}
}

uint SmallMapWindow::PausedAdjustRefreshTimeDelta(uint delta_ms) const
{
	if (_smallmap_industry_highlight != IT_INVALID) return delta_ms;

	switch (map_type) {
		case SmallMapType::Contour:
		case SmallMapType::Vehicles:
			return CeilDivT<uint>(delta_ms, 4);

		case SmallMapType::LinkStats:
			return delta_ms;

		default:
			return CeilDivT<uint>(delta_ms, 2);
	}
}

/* virtual */ void SmallMapWindow::OnScroll(Point delta)
{
	if (_settings_client.gui.scroll_mode == ViewportScrollMode::ViewportRMBFixed || _settings_client.gui.scroll_mode == ViewportScrollMode::MapRMBFixed) _cursor.fix_at = true;

	this->scroll_x -= delta.x;
	this->scroll_y -= delta.y;
	this->SetDirty();
}

/**
 * Center the small map on the current center of the viewport.
 */
void SmallMapWindow::SmallMapCenterOnCurrentPos()
{
	const Viewport *vp = GetMainWindow()->viewport;
	Point viewport_center = InverseRemapCoords2(vp->virtual_left + vp->virtual_width / 2, vp->virtual_top + vp->virtual_height / 2);

	const NWidgetBase *wid = this->GetWidget<NWidgetBase>(WID_SM_MAP);
	auto pt = this->TileToPixel(viewport_center.x, viewport_center.y);
	this->scroll_x += std::max(0, (int)wid->current_x / 2 - 2) - pt.x;
	this->scroll_y +=  wid->current_y / 2 - pt.y;
	this->SetDirty();
}

/**
 * Get the center of the given station as point on the screen in the smallmap window.
 * @param st Station to find in the smallmap.
 * @return Point with coordinates of the station.
 */
Point SmallMapWindow::GetStationMiddle(const Station *st) const
{
	int x = (st->rect.right + st->rect.left + 1) * TILE_SIZE / 2;
	int y = (st->rect.bottom + st->rect.top + 1) * TILE_SIZE / 2;
	Point ret = this->TileToPixel(x, y);

	/* Same magic 3 as in DrawVehicles; that's where I got it from.
	 * No idea what it is, but without it the result looks bad.
	 */
	ret.x -= 3;
	return ret;
}

/**
 * Take a screenshot of the contents of the smallmap window, at the current zoom level and mode
 * This calls MakeSmallMapScreenshot which uses ScreenshotCallbackHandler as the screenshot callback
 */
void SmallMapWindow::TakeScreenshot()
{
	int32_t width = (((Map::MaxX() + Map::MaxY()) * 2) * this->ui_zoom) / this->tile_zoom;
	int32_t height = ((Map::MaxX() + Map::MaxY() + 1) * this->ui_zoom) / this->tile_zoom;

	int32_t saved_scroll_x = this->scroll_x;
	int32_t saved_scroll_y = this->scroll_y;
	MakeSmallMapScreenshot(width, height, this);
	this->scroll_x = saved_scroll_x;
	this->scroll_y = saved_scroll_y;
}

/**
 * Callback called by the screenshot code to draw a section of the smallmap to the output buffer
 * @param buf Videobuffer with same bitdepth as current blitter
 * @param y First line to render
 * @param pitch Pitch of the videobuffer
 * @param n Number of lines to render
 */
void SmallMapWindow::ScreenshotCallbackHandler(void *buf, uint y, uint pitch, uint n)
{
	DrawPixelInfo dpi;
	AutoRestoreBackup dpi_backup(_cur_dpi, &dpi);

	/* We are no longer rendering to the screen */
	AutoRestoreBackup screen_backup(_screen, AutoRestoreBackupNoNewValueTag{});
	AutoRestoreBackup screen_disable_anim_backup(_screen_disable_anim, true);

	_screen.dst_ptr = buf;
	_screen.width = pitch;
	_screen.height = n;
	_screen.pitch = pitch;

	dpi.dst_ptr = buf;
	dpi.height = n;
	dpi.width = (((Map::MaxX() + Map::MaxY()) * 2) * this->ui_zoom) / this->tile_zoom;
	dpi.pitch = pitch;
	dpi.zoom = ZoomLevel::Min;
	dpi.left = 0;
	dpi.top = y;

	this->scroll_x = (dpi.width / 2) - ((16 * ((int)Map::SizeY() - (int)Map::SizeX())) / this->zoom);
	this->scroll_y = 0;

	/* make the screenshot */
	this->DrawSmallMap(&dpi, false);
}

SmallMapType SmallMapWindow::map_type = SmallMapType::Contour;
bool SmallMapWindow::show_towns = true;
bool SmallMapWindow::show_ind_names = false;
bool SmallMapWindow::show_sector_borders = false;
bool SmallMapWindow::hide_served_industries = false;
bool SmallMapWindow::hide_unsectored_industries = false;
bool SmallMapWindow::show_industry_heat = false;
uint16_t SmallMapWindow::industry_heat_radius = 128;
int SmallMapWindow::map_height_limit = -1;

/**
 * Custom container for smallmap buttons.
 * This container can switch from a 1-column to a 2-column layout depending on the given height.
 */
class NWidgetSmallmapButtons : public NWidgetContainer {
	/** Smallmap button definitions. */
	static constexpr std::tuple<WidgetID, WidgetType, SpriteID, StringID> buttons[] = {
		{WID_SM_ZOOM_IN, WWT_PUSHIMGBTN, SPR_IMG_ZOOMIN, STR_TOOLBAR_TOOLTIP_ZOOM_THE_VIEW_IN},
		{WID_SM_ZOOM_OUT, WWT_PUSHIMGBTN, SPR_IMG_ZOOMOUT, STR_TOOLBAR_TOOLTIP_ZOOM_THE_VIEW_OUT},
		{WID_SM_CENTERMAP, WWT_PUSHIMGBTN, SPR_IMG_SMALLMAP, STR_SMALLMAP_CENTER_TOOLTIP},
		{WID_SM_TOGGLETOWNNAME, WWT_IMGBTN, SPR_IMG_TOWN, STR_SMALLMAP_TOOLTIP_TOGGLE_TOWN_NAMES_ON_OFF},
		{WID_SM_SCREENSHOT, WWT_PUSHIMGBTN, SPR_EMPTY, STR_SMALLMAP_SCREENSHOT}, // The icon is drawn by the window.
		{WID_SM_BLANK, WWT_IMGBTN, SPR_EMPTY, STR_NULL}, // Optional spacer in 2-column layout only.
		{INVALID_WIDGET, WWT_PANEL, SPR_EMPTY, STR_NULL}, // Resizable spacer between top and bottom halves.
		{WID_SM_SHOW_SECTORS, WWT_IMGBTN, SPR_EMPTY, STR_SMALLMAP_TOOLTIP_TOGGLE_SECTOR_BORDERS}, // The icon is drawn by the window.
		{WID_SM_LINKSTATS, WWT_IMGBTN, SPR_IMG_CARGOFLOW, STR_SMALLMAP_TOOLTIP_SHOW_LINK_STATS_ON_MAP},
		{WID_SM_ROUTES, WWT_IMGBTN, SPR_IMG_SHOW_ROUTES, STR_SMALLMAP_TOOLTIP_SHOW_TRANSPORT_ROUTES_ON},
		{WID_SM_VEGETATION, WWT_IMGBTN, SPR_IMG_PLANTTREES, STR_SMALLMAP_TOOLTIP_SHOW_VEGETATION_ON_MAP},
		{WID_SM_OWNERS, WWT_IMGBTN, SPR_IMG_COMPANY_GENERAL, STR_SMALLMAP_TOOLTIP_SHOW_LAND_OWNERS_ON_MAP},
		{WID_SM_CONTOUR, WWT_IMGBTN, SPR_IMG_SHOW_COUNTOURS, STR_SMALLMAP_TOOLTIP_SHOW_LAND_CONTOURS_ON_MAP},
		{WID_SM_VEHICLES, WWT_IMGBTN, SPR_IMG_SHOW_VEHICLES, STR_SMALLMAP_TOOLTIP_SHOW_VEHICLES_ON_MAP},
		{WID_SM_INDUSTRIES, WWT_IMGBTN, SPR_IMG_INDUSTRY, STR_SMALLMAP_TOOLTIP_SHOW_INDUSTRIES_ON_MAP},
	};

	uint num_buttons; ///< The number of buttons excluding spacers.
	Dimension button; ///< The size of a button.

public:
	/**
	 * Construct a new NWidgetSmallmapButtons object
	 */
	NWidgetSmallmapButtons() : NWidgetContainer(NWID_VERTICAL)
	{
		for (const auto &[widget, tp, sprite, string] : buttons) {
			if (widget == INVALID_WIDGET) {
				auto leaf = std::make_unique<NWidgetBackground>(WWT_PANEL, Colours::Brown, widget);
				this->Add(std::move(leaf));
			} else {
				auto leaf = std::make_unique<NWidgetLeaf>(tp, Colours::Brown, widget, WidgetData{.sprite = sprite}, string);
				leaf->SetToolbarMinimalSize(1);
				this->Add(std::move(leaf));
			}
		}
	}

	void SetupSmallestSize(Window *w) override
	{
		this->button.width = 0;
		this->button.height = 0;

		this->num_buttons = 0;
		for (const auto &child_wid : this->children) {
			child_wid->SetupSmallestSize(w);
			this->button.width = std::max(this->button.width, child_wid->smallest_y + child_wid->padding.Vertical());
			this->button.height = std::max(this->button.height, child_wid->smallest_x + child_wid->padding.Horizontal());
			WidgetID index = child_wid->GetIndex();
			if (index != INVALID_WIDGET && index != WID_SM_BLANK) ++this->num_buttons;
		}

		this->smallest_x = this->button.width * 2;
		this->smallest_y = this->button.height * CeilDiv(this->num_buttons, 2);
		this->fill_x = 0;
		this->fill_y = 1;
		this->resize_x = 0;
		this->resize_y = 1;
	}

	std::pair<uint, uint> GetPreferredSizeForSize(uint given_width, uint given_height) override
	{
		if (given_height >= this->num_buttons * this->button.height) return {this->button.width, given_height};
		return {given_width, given_height};
	}

	void AssignSizePosition(SizingType sizing, int x, int y, uint given_width, uint given_height, bool rtl) override
	{
		assert(given_width >= this->button.width && given_height >= this->smallest_y);

		this->pos_x = x;
		this->pos_y = y;
		this->current_x = given_width;
		this->current_y = given_height;

		uint child_x = 0;
		uint child_y = 0;
		uint remaining = CeilDiv(this->num_buttons, this->smallest_x == this->current_x ? 2 : 1);

		for (auto &child : this->children) {
			if (child->type == WWT_PANEL) {
				/* Spacer widget needs to fill the remaining space. */
				uint height = given_height - child_y - (remaining * this->button.height);
				child->AssignSizePosition(sizing, x, y + child_y, given_width, height, rtl);
				child_y += height;
			} else if (given_width == this->button.width && child->GetIndex() == WID_SM_BLANK) {
				/* Blank button only appears in 2-column layout. */
				child->AssignSizePosition(sizing, x + child_x, y + child_y, 0, 0, rtl);
			} else {
				child->AssignSizePosition(sizing, x + child_x, y + child_y, child->smallest_x, child->smallest_y, rtl);
				child_x += child->current_x;
				if (child_x >= given_width) {
					child_x = 0;
					child_y += child->current_y;
					--remaining;
				}
			}
		}
	}

	/**
	 * Create NWidgetSMallmapButtons widget.
	 * @return Pointer to created NWidget.
	 */
	static std::unique_ptr<NWidgetBase> Make()
	{
		return std::make_unique<NWidgetSmallmapButtons>();
	}
};

/**
 * Custom container class for displaying smallmap with a vertically resizing legend panel.
 * The legend panel has a smallest height that depends on its width. Standard containers cannot handle this case.
 *
 * @note The container assumes it has two children, the first is the display, the second is the bar with legends and selection image buttons.
 *       Both children should be both horizontally and vertically resizable and horizontally fillable.
 *       The bar should have a minimal size with a zero-size legends display. Child padding is not supported.
 */
class NWidgetSmallmapDisplay : public NWidgetContainer {
	const SmallMapWindow *smallmap_window = nullptr; ///< Window manager instance.
public:
	NWidgetSmallmapDisplay() : NWidgetContainer(NWID_CUSTOM) {}

	void SetupSmallestSize(Window *w) override
	{
		assert(this->children.size() == 2);
		NWidgetBase *display = this->children.front().get();
		NWidgetBase *bar = this->children.back().get();

		display->SetupSmallestSize(w);
		bar->SetupSmallestSize(w);

		this->smallmap_window = dynamic_cast<SmallMapWindow *>(w);
		assert(this->smallmap_window != nullptr);
		this->smallest_x = std::max(display->smallest_x, bar->smallest_x + smallmap_window->GetMinLegendWidth());
		this->smallest_y = display->smallest_y + std::max(bar->smallest_y, smallmap_window->GetLegendHeight(smallmap_window->min_number_of_columns));
		this->fill_x = std::max(display->fill_x, bar->fill_x);
		this->fill_y = (display->fill_y == 0 && bar->fill_y == 0) ? 0 : std::min(display->fill_y, bar->fill_y);
		this->resize_x = std::max(display->resize_x, bar->resize_x);
		this->resize_y = std::min(display->resize_y, bar->resize_y);
		this->ApplyAspectRatio();
	}

	void AssignSizePosition(SizingType sizing, int x, int y, uint given_width, uint given_height, bool rtl) override
	{
		this->pos_x = x;
		this->pos_y = y;
		this->current_x = given_width;
		this->current_y = given_height;

		assert(this->children.size() == 2);
		NWidgetBase *display = this->children.front().get();
		NWidgetBase *bar = this->children.back().get();

		if (sizing == SizingType::Smallest) {
			this->smallest_x = given_width;
			this->smallest_y = given_height;
			/* Make display and bar exactly equal to their minimal size. */
			display->AssignSizePosition(SizingType::Smallest, x, y, display->smallest_x, display->smallest_y, rtl);
			bar->AssignSizePosition(SizingType::Smallest, x, y + display->smallest_y, bar->smallest_x, bar->smallest_y, rtl);
		}

		uint bar_height = std::max(bar->smallest_y, this->smallmap_window->GetLegendHeight(this->smallmap_window->GetNumberColumnsLegend(given_width - bar->smallest_x)));
		uint display_height = given_height - bar_height;
		display->AssignSizePosition(SizingType::Resize, x, y, given_width, display_height, rtl);
		bar->AssignSizePosition(SizingType::Resize, x, y + display_height, given_width, bar_height, rtl);
	}
};

/** Widget parts of the smallmap display and image buttons. */
static constexpr std::initializer_list<NWidgetPart> _nested_smallmap_display = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Brown, WID_SM_MAP_BORDER),
			NWidget(WWT_INSET, Colours::Brown, WID_SM_MAP), SetFill(1, 1), SetResize(1, 1), SetPadding(2, 2, 2, 2), EndContainer(),
		EndContainer(),
		NWidgetFunction(NWidgetSmallmapButtons::Make),
	EndContainer(),
};

/** Widget parts of the smallmap legend bar. */
static constexpr std::initializer_list<NWidgetPart> _nested_smallmap_bar = {
	NWidget(WWT_PANEL, Colours::Brown, WID_SM_LEGEND), SetFill(1, 0), SetResize(1, 1),
	EndContainer(),
};

static std::unique_ptr<NWidgetBase> SmallMapDisplay()
{
	std::unique_ptr<NWidgetBase> map_display = std::make_unique<NWidgetSmallmapDisplay>();

	map_display = MakeNWidgets(_nested_smallmap_display, std::move(map_display));
	map_display = MakeNWidgets(_nested_smallmap_bar, std::move(map_display));
	return map_display;
}

static constexpr std::initializer_list<NWidgetPart> _nested_smallmap_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Brown),
		NWidget(WWT_CAPTION, Colours::Brown, WID_SM_CAPTION),
		NWidget(WWT_SHADEBOX, Colours::Brown),
		NWidget(WWT_DEFSIZEBOX, Colours::Brown),
		NWidget(WWT_STICKYBOX, Colours::Brown),
	EndContainer(),
	NWidgetFunction(SmallMapDisplay), // Smallmap display and legend bar + image buttons.
	/* Bottom button row and resize box. */
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_SELECTION, Colours::Invalid, WID_SM_SELECT_BUTTONS),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_PUSHTXTBTN, Colours::Brown, WID_SM_ENABLE_ALL), SetStringTip(STR_SMALLMAP_ENABLE_ALL),
				NWidget(WWT_PUSHTXTBTN, Colours::Brown, WID_SM_DISABLE_ALL), SetStringTip(STR_SMALLMAP_DISABLE_ALL),
				NWidget(WWT_TEXTBTN, Colours::Brown, WID_SM_SHOW_HEIGHT), SetStringTip(STR_SMALLMAP_SHOW_HEIGHT, STR_SMALLMAP_TOOLTIP_SHOW_HEIGHT),

				/* 'show industry names' button and container. Only shown for the industry map type. */
				NWidget(NWID_SELECTION, Colours::Invalid, WID_SM_SHOW_IND_NAMES_SEL),
					NWidget(NWID_HORIZONTAL),
						NWidget(WWT_TEXTBTN, Colours::Brown, WID_SM_SHOW_IND_NAMES), SetStringTip(STR_SMALLMAP_SHOW_INDUSTRY_NAMES, STR_SMALLMAP_TOOLTIP_SHOW_INDUSTRY_NAMES),
						NWidget(WWT_TEXTBTN, Colours::Brown, WID_SM_HIDE_SERVED), SetStringTip(STR_SMALLMAP_HIDE_SERVED, STR_SMALLMAP_TOOLTIP_HIDE_SERVED),
						NWidget(WWT_TEXTBTN, Colours::Brown, WID_SM_HIDE_UNSECTORED), SetStringTip(STR_SMALLMAP_HIDE_UNSECTORED, STR_SMALLMAP_TOOLTIP_HIDE_UNSECTORED),
						NWidget(WWT_TEXTBTN, Colours::Brown, WID_SM_SHOW_HEAT), SetStringTip(STR_SMALLMAP_SHOW_HEAT, STR_SMALLMAP_TOOLTIP_SHOW_HEAT),
						NWidget(WWT_DROPDOWN, Colours::Brown, WID_SM_HEAT_RADIUS), SetToolTip(STR_SMALLMAP_TOOLTIP_HEAT_RADIUS),
					EndContainer(),
				EndContainer(),

				NWidget(WWT_PANEL, Colours::Brown), SetFill(1, 0), SetResize(1, 0),
				EndContainer(),
			EndContainer(),
			NWidget(WWT_PANEL, Colours::Brown), SetFill(1, 0), SetResize(1, 0),
			EndContainer(),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, Colours::Brown),
	EndContainer(),
};

/** Window definition for the smallmap window. */
static WindowDesc _smallmap_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "smallmap", 0, 0,
	WindowClass::SmallMap, WindowClass::None,
	{},
	_nested_smallmap_widgets
);

/**
 * Show the smallmap window.
 */
void ShowSmallMap()
{
	AllocateWindowDescFront<SmallMapWindow>(_smallmap_desc, 0);
}

/**
 * Scrolls the main window to given coordinates.
 * @param x x coordinate
 * @param y y coordinate
 * @param z z coordinate; -1 to scroll to terrain height
 * @param instant scroll instantly (meaningful only when smooth_scrolling is active)
 * @return did the viewport position change?
 */
bool ScrollMainWindowTo(int x, int y, int z, bool instant)
{
	bool res = ScrollWindowTo(x, y, z, GetMainWindow(), instant);

	/* If a user scrolls to a tile (via what way what so ever) and already is on
	 * that tile (e.g.: pressed twice), move the smallmap to that location,
	 * so you directly see where you are on the smallmap. */

	if (res) return res;

	SmallMapWindow *w = dynamic_cast<SmallMapWindow*>(FindWindowById(WindowClass::SmallMap, 0));
	if (w != nullptr) w->SmallMapCenterOnCurrentPos();

	return res;
}
