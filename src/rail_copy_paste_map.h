/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste_map.h Copy and paste of railways: the parts that read the map, send commands and use files. */

#ifndef RAIL_COPY_PASTE_MAP_H
#define RAIL_COPY_PASTE_MAP_H

#include "rail_copy_paste.h"
#include "company_type.h"
#include "tile_type.h"

extern RailClipboard _rail_clipboard;

RailClipboard CopyRailArea(TileIndex start, TileIndex end, Owner owner);
TileIndex RailPasteTile(TileIndex origin, uint x, uint y);

/** Builds a paste on the map with the ordinary build commands of the local company. */
struct RailPasteMapExecutor : RailPasteExecutor {
	TileIndex origin;   ///< North corner of the paste.
	CompanyID company;  ///< Company that pastes.

	RailPasteMapExecutor(TileIndex origin, CompanyID company) : origin(origin), company(company) {}
	bool IsBuilt(const RailClipItem &item) override;
	bool Post(const RailClipItem &item) override;
};

uint32_t GetRailPresetGameId();
std::string GetRailPresetsPath();
RailPresetsParseResult LoadRailPresetsFile();
bool SaveRailPresetsFile(const std::vector<RailPreset> &presets);

void ShowRailCopyPasteWindow();

#endif /* RAIL_COPY_PASTE_MAP_H */
