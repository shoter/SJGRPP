/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file station_gui.h Contains enums and function declarations connected with stations GUI. */

#ifndef STATION_GUI_H
#define STATION_GUI_H

#include "core/geometry_type.hpp"
#include "tilearea_type.h"
#include "window_type.h"
#include "company_type.h"
#include "industry_type.h"

struct Station;
struct CargoSpec;


/** Types of cargo to display for station coverage. */
enum StationCoverageType : uint8_t {
	SCT_PASSENGERS_ONLY,     ///< Draw only passenger class cargoes.
	SCT_NON_PASSENGERS_ONLY, ///< Draw all non-passenger class cargoes.
	SCT_ALL,                 ///< Draw all cargoes.
};

int DrawStationCoverageAreaText(const Rect &r, StationCoverageType sct, int rad, bool supplies);
void CheckRedrawStationCoverage(Window *w);
void CheckRedrawRailWaypointCoverage(Window *w);
void CheckRedrawRoadWaypointCoverage(Window *w);

using StationPickerCmdProc = std::function<bool(bool test, StationID to_join)>;

void ShowSelectStationIfNeeded(TileArea ta, StationPickerCmdProc proc);
void ShowSelectRailWaypointIfNeeded(TileArea ta, StationPickerCmdProc proc);
void ShowSelectRoadWaypointIfNeeded(TileArea ta, StationPickerCmdProc proc);

/** The kinds of stations the list of neutral stations can be limited to. Other values are the #IndustryType of the industry of the station. */
enum NeutralStationKind : int {
	NSK_ALL = 0x100,      ///< Every neutral station.
	NSK_OVERSEAS = 0x101, ///< Overseas stations.
};

/**
 * Whether a station belongs in the list of neutral stations: the stations no company built.
 * Overseas stations stay in the list while a company controls them.
 * @param owner Owner of the station.
 * @param overseas Whether it is an overseas station.
 * @return True iff the station is listed.
 */
inline bool IsNeutralListStation(Owner owner, bool overseas)
{
	return overseas || owner == OWNER_NONE;
}

/**
 * Whether a neutral station passes the kind filter of the list of neutral stations.
 * @param kind A #NeutralStationKind, or the #IndustryType the industry of the station must have.
 * @param overseas Whether it is an overseas station.
 * @param industry Type of the industry the station belongs to, #IT_INVALID if none.
 * @return True iff the station is shown.
 */
inline bool NeutralStationMatchesKind(int kind, bool overseas, IndustryType industry)
{
	if (kind == NSK_ALL) return true;
	if (kind == NSK_OVERSEAS) return overseas;
	return !overseas && industry != IT_INVALID && kind == industry;
}

/**
 * Whether a neutral station counts as served by a company, for the 'Served by me' filter of the list of neutral stations.
 * Ratings belong to the station, not to a company, so the company must also use the station.
 * @param used_by_company Whether the company controls the station or has vehicles with orders to it.
 * @param has_rating Whether a cargo has a rating at the station.
 * @param best_rating The highest rating of the cargoes with a rating, 0 to 255.
 * @return True iff the company uses the station and the best rating is over 1%.
 */
inline bool IsNeutralStationServed(bool used_by_company, bool has_rating, uint8_t best_rating)
{
	return used_by_company && has_rating && best_rating * 100 > 255;
}

void GuiShowStationRatingTooltip(Window *parent, const Station *st, const CargoSpec *cs);

#endif /* STATION_GUI_H */
