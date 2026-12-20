/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard.h Copy and paste of railways: the clipboard, its transformations, its history and the presets. */

#ifndef RAIL_CLIPBOARD_H
#define RAIL_CLIPBOARD_H

#include "bridge.h"
#include "company_type.h"
#include "direction_type.h"
#include "map_type.h"
#include "rail_type.h"
#include "signal_type.h"
#include "track_type.h"

#include <deque>
#include <optional>
#include <string>
#include <vector>

/** One piece of plain track. */
struct RailClipTrack {
	uint16_t x = 0;           ///< Column, relative to the north corner of the clipboard.
	uint16_t y = 0;           ///< Row, relative to the north corner of the clipboard.
	Track track = TRACK_X;    ///< The track.
	RailTypeLabel label{};    ///< Rail type of the track.

	bool operator==(const RailClipTrack &) const = default;
};

/** The signals on one track of a plain rail tile. */
struct RailClipSignal {
	uint16_t x = 0;
	uint16_t y = 0;
	Track track = TRACK_X;
	bool along = false;       ///< Signal for trains going along TrackToTrackdir(track).
	bool against = false;     ///< Signal for trains going the other way.
	SignalType type = SignalType::Block;
	SignalVariant variant = SignalVariant::Electric;
	uint8_t style = 0;        ///< Signal style (0: default).

	bool operator==(const RailClipSignal &) const = default;
};

/** A rail depot. */
struct RailClipDepot {
	uint16_t x = 0;
	uint16_t y = 0;
	DiagDirection dir = DiagDirection::NE; ///< Direction of the exit.
	RailTypeLabel label{};

	bool operator==(const RailClipDepot &) const = default;
};

/** A rail bridge or tunnel, with the signals in it if it has them. */
struct RailClipTunnelBridge {
	uint16_t sx = 0, sy = 0;  ///< One end.
	uint16_t ex = 0, ey = 0;  ///< The other end.
	bool bridge = false;      ///< Bridge (else tunnel).
	BridgeType bridge_type = 0;
	RailTypeLabel label{};
	bool signals = false;     ///< Signals are simulated in it.
	bool entrance_at_start = true; ///< The signal entrance is at (sx, sy) (else at (ex, ey)); both for bidirectional ones.
	bool pbs = false;
	bool semaphore = false;
	bool bidi = false;        ///< Bidirectional path signals.
	uint8_t style = 0;
	uint8_t spacing = 0;

	bool operator==(const RailClipTunnelBridge &) const = default;
};

/** The railways of a rectangle. */
struct RailClipboard {
	uint16_t w = 0;           ///< Width (along the x axis of the map), in tiles.
	uint16_t h = 0;           ///< Height (along the y axis of the map), in tiles.
	std::vector<RailClipTrack> tracks;
	std::vector<RailClipSignal> signals;
	std::vector<RailClipDepot> depots;
	std::vector<RailClipTunnelBridge> tunnelbridges;

	/** The number of pieces: tracks, signals of a track, depots, bridges or tunnels, and signals in a bridge or tunnel. */
	size_t PieceCount() const;
	bool Empty() const { return this->PieceCount() == 0; }
	void Normalise();
	void Sort();

	bool operator==(const RailClipboard &) const = default;
};

/* Transformations; rotation: steps of 90 degrees clockwise on the screen, mirror: along the x axis, done before the rotation. */
DiagDirection RailClipRotateDiagDir(DiagDirection d, uint rotation, bool mirror);
Track RailClipTransformTrack(Track t, uint rotation, bool mirror);
Trackdir RailClipTransformTrackdir(Trackdir td, uint rotation, bool mirror);
RailClipboard TransformRailClipboard(const RailClipboard &clip, uint rotation, bool mirror);

/* Text form, used in the preset file. */
std::string SerialiseRailClipboard(const RailClipboard &clip);
bool ParseRailClipboardLine(RailClipboard &clip, std::string_view line);

/** The copies of this session, newest first. */
class RailClipboardHistory {
public:
	static constexpr size_t MAX_ENTRIES = 8;

	void Push(RailClipboard clip);
	const RailClipboard *Current() const { return this->entries.empty() ? nullptr : &this->entries[this->current]; }
	void Cycle(int step);
	size_t Size() const { return this->entries.size(); }
	size_t CurrentIndex() const { return this->current; }
	void Clear() { this->entries.clear(); this->current = 0; }

private:
	std::deque<RailClipboard> entries;
	size_t current = 0;
};

/** A saved clipboard in one of the quick slots. */
struct RailPreset {
	uint8_t slot = 1;         ///< 1..9.
	std::string scope;        ///< Empty: global, else the key of the game it belongs to.
	std::string name;
	RailClipboard clip;

	bool operator==(const RailPreset &) const = default;
};

/** All presets of the preset file. */
struct RailPresetStore {
	static constexpr uint FILE_VERSION = 1;
	static constexpr uint8_t SLOTS = 9;

	std::vector<RailPreset> presets;
	uint file_version = FILE_VERSION; ///< Version of the file read; a newer file is never written over.

	const RailPreset *Visible(uint8_t slot, std::string_view game_key) const;
	RailPreset *Visible(uint8_t slot, std::string_view game_key);
	void Store(uint8_t slot, std::string_view game_key, const RailClipboard &clip, std::string_view default_name, bool global);
	bool Clear(uint8_t slot, std::string_view game_key);
	bool ToggleScope(uint8_t slot, std::string_view game_key);
	bool Rename(uint8_t slot, std::string_view game_key, std::string_view name);

	std::string Serialise() const;
	static RailPresetStore Parse(std::string_view text);
};

std::string RailClipGameKey(uint32_t unique_id, uint32_t seed);
std::string CurrentRailClipGameKey();

/* Map access. */
RailClipboard CaptureRailClipboard(TileIndex start, TileIndex end, CompanyID company);
size_t CountPresentRailClipPieces(const RailClipboard &clip, int ox, int oy, CompanyID company);

#endif /* RAIL_CLIPBOARD_H */
