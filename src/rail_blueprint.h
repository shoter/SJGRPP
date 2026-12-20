/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_blueprint.h Copy and paste of railways: the blueprint (what was copied), its rotation and its text form.
 *
 * Everything here is client side. A blueprint is taken from the map of the local player and is built again with the
 * ordinary build commands, so nothing of it is in a savegame, a command or a network packet.
 */

#ifndef RAIL_BLUEPRINT_H
#define RAIL_BLUEPRINT_H

#include "company_type.h"
#include "direction_type.h"
#include "tile_type.h"
#include "tilearea_type.h"
#include "track_type.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

static constexpr uint RAIL_BLUEPRINT_MAX_SIZE = 256;                ///< Longest side of a blueprint, in tiles.
static constexpr uint RAIL_BLUEPRINT_MAX_ITEMS = 20000;             ///< Most pieces in a blueprint.
static constexpr uint RAIL_BLUEPRINT_MAX_RAILTYPES = 64;            ///< Most rail types in a blueprint.
static constexpr uint RAIL_BLUEPRINT_MAX_NAME_CHARS = 48;           ///< Longest name of a blueprint, preset or folder, in characters.
static constexpr size_t RAIL_BLUEPRINT_MAX_NAME_BYTES = RAIL_BLUEPRINT_MAX_NAME_CHARS * 4; ///< Longest name in bytes.
static constexpr size_t RAIL_BLUEPRINT_MAX_TEXT_LENGTH = 256 * 1024; ///< Longest text form of a blueprint, in bytes.

/** The start of the text form of a blueprint; the digit is the version of the format. */
static constexpr std::string_view RAIL_BLUEPRINT_TEXT_PREFIX = "SJRB1-";

/** What a piece of a blueprint is. The values are part of the text form. */
enum class RailBlueprintItemType : uint8_t {
	Track  = 0, ///< One track piece on a tile.
	Signal = 1, ///< The signals on one track piece of a tile.
	Depot  = 2, ///< A rail depot.
	Bridge = 3, ///< A rail bridge, both ends.
	Tunnel = 4, ///< A rail tunnel, both ends.
	End,
};

/** One piece of a blueprint. */
struct RailBlueprintItem {
	RailBlueprintItemType type = RailBlueprintItemType::Track;
	uint16_t x = 0;          ///< Tile of the piece, from the northern corner of the blueprint. For a bridge or tunnel: its start.
	uint16_t y = 0;
	uint8_t railtype = 0;    ///< Index in RailBlueprint::railtypes. Not used by signals.
	uint8_t dir = 0;         ///< Track and Signal: the #Track. Depot: the #DiagDirection of the exit. Bridge and Tunnel: the #DiagDirection from the start to the end.
	uint16_t length = 0;     ///< Bridge and Tunnel: the number of tiles from the start to the end (1 for adjacent ends).
	uint8_t sig_type = 0;    ///< Signal: the #SignalType.
	uint8_t sig_variant = 0; ///< Signal: the #SignalVariant.
	uint8_t sig_style = 0;   ///< Signal: the style of the signal (0: the default one).
	uint8_t sig_dirs = 0;    ///< Signal: bit 0: a signal along TrackToTrackdir(track), bit 1: a signal along the reverse of it.
	uint8_t bridge_type = 0; ///< Bridge: the #BridgeType.

	Track GetTrack() const { return static_cast<Track>(this->dir); }
	DiagDirection GetDiagDir() const { return static_cast<DiagDirection>(this->dir); }

	/** Whether the piece covers two tiles and what is between them. */
	bool IsSpan() const { return this->type == RailBlueprintItemType::Bridge || this->type == RailBlueprintItemType::Tunnel; }

	uint16_t EndX() const;
	uint16_t EndY() const;

	auto operator<=>(const RailBlueprintItem &) const = default;
};

/** A copied piece of railway: what the copy tool takes, what the paste tool builds and what a preset stores. */
struct RailBlueprint {
	std::string name;                     ///< Name, only used by the text form.
	uint16_t width = 0;                   ///< Size along the X axis of the map, in tiles.
	uint16_t height = 0;                  ///< Size along the Y axis of the map, in tiles.
	std::vector<uint32_t> railtypes;      ///< Labels of the rail types the pieces use, big endian ('RAIL', 'ELRL', ...).
	std::vector<RailBlueprintItem> items; ///< The pieces, see Normalise() for their order.

	bool IsEmpty() const { return this->items.empty(); }
	uint CountPieces() const { return static_cast<uint>(this->items.size()); }
	uint CountItems(RailBlueprintItemType type) const;

	void Normalise();
	bool IsValid() const;
	RailBlueprint Rotated(uint quarter_turns) const;

	bool operator==(const RailBlueprint &) const = default;
};

Track RotateRailBlueprintTrack(Track track);
Trackdir RotateRailBlueprintTrackdir(Trackdir trackdir);
uint GetRailBlueprintPasteStage(RailBlueprintItemType type);
std::vector<uint32_t> GetRailBlueprintPasteOrder(const RailBlueprint &bp);

std::string EncodeRailBlueprint(const RailBlueprint &bp);
std::optional<RailBlueprint> DecodeRailBlueprint(std::string_view text, std::string *error = nullptr);
std::string SanitiseRailBlueprintName(std::string_view name);

/** What a line of the schematic drawing of a blueprint stands for. */
enum class RailBlueprintSketchKind : uint8_t {
	Track,       ///< A track piece.
	Bridge,      ///< A bridge, from end to end.
	Tunnel,      ///< A tunnel, from end to end.
	Depot,       ///< A depot: from the centre of its tile to its exit.
	Signal,      ///< A signal: a short line from the track to the side the signal stands on.
};

/** A line of the schematic drawing of a blueprint. Positions are in quarter tiles from the northern corner. */
struct RailBlueprintSketchLine {
	RailBlueprintSketchKind kind;
	int16_t x1, y1, x2, y2;

	auto operator<=>(const RailBlueprintSketchLine &) const = default;
};

std::vector<RailBlueprintSketchLine> SketchRailBlueprint(const RailBlueprint &bp);

/* The part that needs the map. */
RailBlueprint CaptureRailBlueprint(const TileArea &area, CompanyID company);
uint64_t GetRailBlueprintGameKey();
uint64_t MakeRailBlueprintGameKey(uint32_t generation_seed, uint32_t unique_id);

#endif /* RAIL_BLUEPRINT_H */
