/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_copy_paste.h Copy and paste of railways: the clipboard, its presets file and the paced paste job.
 *
 * Everything here is client side. A paste is a queue of the ordinary build commands (rail, depot, bridge, tunnel,
 * signal) which is sent a few at a time; nothing is added to the savegame or the network protocol.
 */

#ifndef RAIL_COPY_PASTE_H
#define RAIL_COPY_PASTE_H

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** What a piece of the clipboard is. */
enum class RailClipKind : uint8_t {
	Track,         ///< One track of a plain rail tile or an extra track of a custom bridge head.
	Depot,         ///< A rail depot.
	Bridge,        ///< A rail bridge, from (x, y) to (end_x, end_y).
	Tunnel,        ///< A rail tunnel, from (x, y) to (end_x, end_y).
	Signal,        ///< The signals on one track of a plain rail tile.
	BridgeSignal,  ///< Signals on a bridge or in a tunnel (signal simulation), set at the end (x, y).
	End,
};

/** Number of #RailClipKind values. */
static constexpr size_t RAIL_CLIP_KIND_COUNT = static_cast<size_t>(RailClipKind::End);

/** Phases of a paste: a phase starts when everything of the previous one is on the map or has failed. */
enum class RailPastePhase : uint8_t {
	TunnelsBridges, ///< Bridges and tunnels first: custom bridge heads carry extra tracks.
	TracksDepots,   ///< Then tracks and depots.
	Signals,        ///< Signals last, they need their track.
	End,
};

/** Phase in which a piece of the clipboard is built. */
RailPastePhase GetRailPastePhase(RailClipKind kind);

/** One piece of the clipboard; positions are relative to the north corner of the copied area. */
struct RailClipItem {
	RailClipKind kind = RailClipKind::Track;
	uint16_t x = 0;              ///< X offset of the tile.
	uint16_t y = 0;              ///< Y offset of the tile.
	uint16_t end_x = 0;          ///< X offset of the other end of a bridge or tunnel.
	uint16_t end_y = 0;          ///< Y offset of the other end of a bridge or tunnel.
	uint32_t railtype = 0;       ///< Rail type label.
	uint8_t track = 0;           ///< Track (track, signals) or DiagDirection (depot).
	uint8_t bridge_type = 0;     ///< Bridge type of a bridge.
	uint8_t signal_type = 0;     ///< SignalType of signals; for bridge signals 1 means path signals.
	uint8_t signal_variant = 0;  ///< SignalVariant of signals.
	uint8_t signal_style = 0;    ///< Signal style of signals.
	uint8_t signal_bits = 0;     ///< Present signal bits of the track (signals) or signal spacing (bridge signals).
	bool bidirectional = false;  ///< Bridge signals in both directions.

	bool operator==(const RailClipItem &) const = default;
};

/** The copied railway of a rectangular area. */
struct RailClipboard {
	uint16_t width = 0;               ///< Width of the area along the x axis, in tiles.
	uint16_t height = 0;              ///< Height of the area along the y axis, in tiles.
	std::vector<RailClipItem> items;  ///< The pieces, in the order they were copied.

	bool IsEmpty() const { return this->items.empty(); }
	std::array<uint, RAIL_CLIP_KIND_COUNT> CountKinds() const;

	bool operator==(const RailClipboard &) const = default;
};

/** A saved clipboard. */
struct RailPreset {
	std::string name;        ///< Name given by the player.
	uint32_t game_id = 0;    ///< Unique id of the game it belongs to, 0 for a preset of every game.
	RailClipboard clipboard;

	bool IsGlobal() const { return this->game_id == 0; }
	bool operator==(const RailPreset &) const = default;
};

/** Version of the presets file format written by this build. */
static constexpr uint RAIL_PRESETS_FILE_VERSION = 1;

/** Result of reading a presets file. */
struct RailPresetsParseResult {
	bool ok = false;                  ///< The file could be read; when false, it must not be overwritten.
	uint version = 0;                 ///< Version found in the file.
	std::vector<RailPreset> presets;  ///< The presets that were read.
};

std::string SerialiseRailPresets(const std::vector<RailPreset> &presets);
RailPresetsParseResult ParseRailPresets(std::string_view text);
std::vector<size_t> VisibleRailPresets(const std::vector<RailPreset> &presets, uint32_t game_id);
std::string SanitiseRailPresetName(std::string_view name);

/** One command of a paste. */
struct RailPasteStep {
	RailClipItem item;
	RailPastePhase phase = RailPastePhase::TunnelsBridges;
};

std::vector<RailPasteStep> PlanRailPaste(const RailClipboard &clipboard);

/** How fast a paste may send commands. */
struct RailPastePacing {
	uint ticks_per_command;   ///< Game ticks between two commands (when commands_per_tick is 1).
	uint commands_per_tick;   ///< Commands per game tick (when ticks_per_command is 1).
	uint max_unconfirmed;     ///< Commands sent but not yet seen on the map at the same time.
	uint confirm_timeout;     ///< Ticks after which a sent command that is not on the map counts as failed.

	static RailPastePacing ForNetwork(bool networking);
};

/** What a paste job needs from the game; replaced by a fake in the unit tests. */
struct RailPasteExecutor {
	virtual ~RailPasteExecutor() = default;
	/** Is the piece already on the map, as it should be? */
	virtual bool IsBuilt(const RailClipItem &item) = 0;
	/** Send the command for the piece; false when it failed straight away (it is not sent then). */
	virtual bool Post(const RailClipItem &item) = 0;
};

/** State of a paste: the queue of commands, sent at the pace of #RailPastePacing. */
class RailPasteJob {
public:
	/** Counters of one kind of piece. */
	struct Progress {
		uint total = 0;    ///< Pieces of this kind in the paste.
		uint built = 0;    ///< Pieces seen on the map, including the ones that were already there.
		uint failed = 0;   ///< Pieces that could not be built.
	};

	RailPasteJob(std::vector<RailPasteStep> steps, RailPastePacing pacing);

	void Tick(RailPasteExecutor &executor, uint ticks = 1);
	void Cancel();

	bool IsFinished() const { return this->finished; }
	bool IsCancelled() const { return this->cancelled; }
	RailPastePhase GetPhase() const { return this->phase; }
	const Progress &GetProgress(RailClipKind kind) const { return this->progress[static_cast<size_t>(kind)]; }
	uint GetTotal() const { return static_cast<uint>(this->steps.size()); }
	uint GetBuilt() const;
	uint GetFailed() const;
	uint GetSent() const { return this->sent; }
	uint GetUnconfirmed() const { return static_cast<uint>(this->unconfirmed.size()); }
	uint GetMaxUnconfirmedSeen() const { return this->max_unconfirmed_seen; }
	uint GetMaxCommandsInOneTick() const { return this->max_commands_in_one_tick; }

private:
	struct Unconfirmed {
		size_t step;   ///< Index of the step.
		uint age;      ///< Ticks since it was sent.
	};

	std::vector<RailPasteStep> steps;
	RailPastePacing pacing;
	std::array<Progress, RAIL_CLIP_KIND_COUNT> progress{};
	std::vector<Unconfirmed> unconfirmed;
	size_t next = 0;                     ///< Next step to send.
	RailPastePhase phase = RailPastePhase::TunnelsBridges;
	uint ticks_since_command = 0;        ///< Ticks since the last command was sent.
	uint sent = 0;                       ///< Commands sent.
	uint max_unconfirmed_seen = 0;
	uint max_commands_in_one_tick = 0;
	bool finished = false;
	bool cancelled = false;

	Progress &ProgressOf(size_t step) { return this->progress[static_cast<size_t>(this->steps[step].item.kind)]; }
	void Confirm(RailPasteExecutor &executor, uint ticks);
	void AdvancePhase();
};

#endif /* RAIL_COPY_PASTE_H */
