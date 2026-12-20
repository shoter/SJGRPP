/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste.h Copy and paste of railways: the copied layout, its rotation and the presets file. */

#ifndef RAIL_COPY_PASTE_H
#define RAIL_COPY_PASTE_H

#include "rail_type.h"
#include "track_type.h"
#include "direction_type.h"
#include "signal_type.h"
#include "tile_type.h"
#include "company_type.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** What a piece of a copied rail layout is. The order is the order in which a plan builds them. */
enum class RailPieceKind : uint8_t {
	Tunnel, ///< A rail tunnel; at the entrance with the lower coordinates.
	Bridge, ///< A rail bridge; at the head with the lower coordinates.
	Track,  ///< One track bit of plain rail (also the rail of a level crossing and the extra track of a custom bridge head).
	Depot,  ///< A rail depot.
	Signal, ///< The signals on one track of a plain rail tile.
};

/** One piece of a copied rail layout, at an offset from the north corner of the layout. */
struct RailLayoutPiece {
	RailPieceKind kind = RailPieceKind::Track;
	uint16_t x = 0;                                 ///< X offset in the layout.
	uint16_t y = 0;                                 ///< Y offset in the layout.
	RailTypeLabel railtype{};                       ///< Label of the rail type (not of signals).
	Track track = TRACK_X;                          ///< Track of a track or of signals.
	DiagDirection dir = DiagDirection::NE;          ///< Depot: entrance; bridge/tunnel: from this end towards the other end.
	uint16_t length = 0;                            ///< Bridge/tunnel: distance to the other end, in tiles.
	uint16_t bridge_type = 0;                       ///< Bridge: type of the bridge.
	SignalType sigtype = SignalType::Block;         ///< Signal: type.
	SignalVariant sigvar = SignalVariant::Electric; ///< Signal: electric or semaphore.
	uint8_t style = 0;                              ///< Signal: style (0 = default).
	uint8_t signal_bits = 0;                        ///< Signal: bit 0 a signal for TrackToTrackdir(track), bit 1 for the reverse trackdir.

	bool operator==(const RailLayoutPiece &other) const = default;

	/** Get the offset of the other end of a bridge or tunnel. */
	std::pair<int, int> OtherEnd() const;
};

/** A copied rail layout: the pieces inside a rectangle of w x h tiles. */
struct RailLayout {
	uint16_t w = 0; ///< Width (along the x axis) in tiles.
	uint16_t h = 0; ///< Height (along the y axis) in tiles.
	std::vector<RailLayoutPiece> pieces;

	bool Empty() const { return this->pieces.empty(); }
	bool operator==(const RailLayout &other) const = default;
	void Sort();
};

/** A named layout kept in the presets file. */
struct RailPreset {
	std::string name;
	uint32_t game_id = 0; ///< Unique id of the game the preset belongs to; 0 for a global preset.
	RailLayout layout;

	bool operator==(const RailPreset &other) const = default;
};

/** Version of the presets file format written by this build. */
static constexpr uint RAIL_PRESETS_FILE_VERSION = 1;

/* Rotation by quarter turns anticlockwise as seen on the screen: north-east becomes north-west. */
DiagDirection RotateDiagDir(DiagDirection dir, int quarter_turns);
Track RotateTrack(Track track, int quarter_turns);
Trackdir RotateTrackdir(Trackdir td, int quarter_turns);
RailLayout RotateRailLayout(const RailLayout &layout, int quarter_turns);

std::string SerialiseRailPresets(const std::vector<RailPreset> &presets);
std::optional<std::vector<RailPreset>> ParseRailPresets(std::string_view text);
std::vector<size_t> VisibleRailPresets(const std::vector<RailPreset> &presets, uint32_t game_id);

/* Map dependent parts. */
RailLayout CopyRailLayout(TileIndex corner1, TileIndex corner2, CompanyID owner);
uint32_t CurrentRailPresetGameId();
std::vector<RailPreset> &GetRailPresets();
bool SaveRailPresets();
void ReloadRailPresets();

/** The layout last copied or loaded from a preset. */
extern RailLayout _rail_clipboard;
/** Name of the layout in the clipboard (preset name, or empty when copied from the map). */
extern std::string _rail_clipboard_name;

#endif /* RAIL_COPY_PASTE_H */
