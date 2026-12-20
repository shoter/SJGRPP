/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste_func.h Copy and paste of railways: what the rest of the game calls. */

#ifndef RAIL_COPY_PASTE_FUNC_H
#define RAIL_COPY_PASTE_FUNC_H

#include "command_type.h"
#include "rail_type.h"
#include "tile_type.h"
#include "track_type.h"

struct Window;

/** How the preview of a paste marks a tile. */
struct RailPastePreviewTile {
	/** The outline of the whole tile: depots, bridges, tunnels, and signals that can not be built. */
	enum class Square : uint8_t {
		None,    ///< No outline.
		Fits,    ///< What comes here can be built.
		Blocked, ///< What comes here can not be built.
	};

	TrackBits fits = TRACK_BIT_NONE;    ///< Pieces of track that can be built, or are there already.
	TrackBits blocked = TRACK_BIT_NONE; ///< Pieces of track that can not be built.
	Square square = Square::None;       ///< Outline of the tile.
};

bool IsRailPastePreviewActive();
const RailPastePreviewTile *GetRailPastePreviewTile(TileIndex tile);

bool RailCopyArea(TileIndex start, TileIndex end);
void RailPasteAt(TileIndex tile);
void RailPastePump();
void RailPasteReset();
void RailPasteOnCommandResult(Commands cmd, TileIndex tile, const CommandCost &result);

void ShowRailPasteWindow(Window *parent);
void ShowRailPresetsWindow();

/* In rail_gui.cpp. */
RailType GetRailToolbarRailType();
void ActivateRailPasteTool();

#endif /* RAIL_COPY_PASTE_FUNC_H */
