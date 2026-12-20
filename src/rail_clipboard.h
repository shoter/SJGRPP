/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_clipboard.h Copy and paste of railways: the clipboard, its presets and the queue which builds a paste.
 *
 * Everything here is local to the player: a copy reads the map, a paste issues the ordinary build commands
 * (rail, signal, depot, bridge, tunnel) a few at a time, and presets are a file in the personal directory.
 * Nothing is added to commands, network packets or savegames.
 */

#ifndef RAIL_CLIPBOARD_H
#define RAIL_CLIPBOARD_H

#include "command_type.h"
#include "company_type.h"
#include "tile_type.h"

#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** Kinds of pieces of a railway clipboard. */
enum class RailClipboardPieceType : uint8_t {
	Track,        ///< One track piece of a tile.
	Depot,        ///< A rail depot.
	Bridge,       ///< A rail bridge, with both ends.
	Tunnel,       ///< A rail tunnel, with both ends.
	Signal,       ///< The signals of one track piece of a tile.
	BridgeSignal, ///< The signals of a bridge or tunnel.
	End,
};

/** Which way the signals of a bridge or tunnel face. */
enum RailClipboardBridgeSignals : uint8_t {
	RCBS_ENTRANCE = 1, ///< Trains enter at the first end.
	RCBS_EXIT     = 2, ///< Trains enter at the other end.
	RCBS_BIDI     = 3, ///< Signalled in both directions.
};

/** One piece of a railway clipboard. Positions are offsets from the northern corner of the copied area. */
struct RailClipboardPiece {
	RailClipboardPieceType type = RailClipboardPieceType::Track;
	uint16_t x = 0;             ///< X offset of the tile.
	uint16_t y = 0;             ///< Y offset of the tile.
	uint16_t x2 = 0;            ///< Bridge, tunnel: X offset of the other end.
	uint16_t y2 = 0;            ///< Bridge, tunnel: Y offset of the other end.
	uint32_t railtype = 0;      ///< Label of the rail type, so a preset also fits a game with other rail type numbers.
	uint8_t track = 0;          ///< Track, signal: the #Track.
	uint8_t dir = 0;            ///< Depot: the #DiagDirection of its exit. Bridge signal: the direction of the first end.
	uint8_t bridge_type = 0;    ///< Bridge: the #BridgeType.
	uint8_t signal_type = 0;    ///< Signal: the #SignalType. Bridge signal: 1 for path signals.
	uint8_t signal_variant = 0; ///< Signal: the #SignalVariant.
	uint8_t signal_style = 0;   ///< Signal: the signal style.
	uint8_t signals = 0;        ///< Signal: the present signals of the track. Bridge signal: #RailClipboardBridgeSignals.
	uint8_t spacing = 0;        ///< Bridge signal: the signal spacing.

	bool operator==(const RailClipboardPiece &) const = default;
};

/** The copied railways of a rectangle of land. */
struct RailClipboard {
	uint16_t width = 0;  ///< Size of the copied area along the X axis, in tiles.
	uint16_t height = 0; ///< Size of the copied area along the Y axis, in tiles.
	std::vector<RailClipboardPiece> pieces;

	bool Empty() const { return this->pieces.empty(); }
	bool operator==(const RailClipboard &) const = default;
};

/** A named, saved clipboard. */
struct RailPreset {
	std::string name;
	uint32_t game_id = 0; ///< Unique id of the game the preset belongs to, 0 for a global preset.
	RailClipboard clipboard;

	bool IsGlobal() const { return this->game_id == 0; }
	bool operator==(const RailPreset &) const = default;
};

/** The presets of the player. */
struct RailPresetStore {
	static constexpr uint FILE_VERSION = 1; ///< Version of the file format.

	std::vector<RailPreset> presets;

	std::vector<const RailPreset *> List(uint32_t game_id) const;
	const RailPreset *Find(std::string_view name, uint32_t game_id) const;
	void Add(std::string_view name, uint32_t game_id, const RailClipboard &clipboard);
	bool Remove(std::string_view name, uint32_t game_id);

	std::string ToText() const;
	bool FromText(std::string_view text);

	bool LoadFile(const std::string &path);
	bool SaveFile(const std::string &path) const;
};

/**
 * Order of building. A step is only sent when every step of an earlier phase was executed, as its test
 * needs what the earlier phase builds: track on a bridge head needs the bridge, a signal needs its track.
 */
enum class RailPastePhase : uint8_t {
	Base,     ///< Track, depots, bridges and tunnels.
	HeadTrack, ///< Track on bridge heads.
	Signals,  ///< Signals.
	End,
};

/** One command of a paste. */
struct RailPasteStep {
	RailPastePhase phase = RailPastePhase::Base;
	uint piece = 0; ///< Index of the piece in the clipboard.
	uint x = 0;     ///< X of the tile.
	uint y = 0;     ///< Y of the tile.
	uint x2 = 0;    ///< Bridge, tunnel: X of the other end.
	uint y2 = 0;    ///< Bridge, tunnel: Y of the other end.
};

/** The steps of a paste, and the pieces which do not fit on the map. */
struct RailPastePlan {
	std::vector<RailPasteStep> steps;
	uint outside_map = 0; ///< Number of pieces left out as they are outside of the map.
};

RailPastePlan PlanRailPaste(const RailClipboard &clipboard, uint origin_x, uint origin_y, uint map_size_x, uint map_size_y);

/** How fast a paste may send commands. */
struct RailPastePacing {
	uint max_per_tick;   ///< Maximum number of commands to send in one tick of the queue.
	uint max_in_flight;  ///< Maximum number of commands sent of which the result is not known yet.

	/** Single player: commands are executed at once. */
	static constexpr RailPastePacing SinglePlayer() { return { 16, 16 }; }
	/** The server of a network game: its own commands are not limited, but they do wait for the next frame. */
	static constexpr RailPastePacing NetworkServer() { return { 4, 8 }; }
	/**
	 * A client of a network game. The server drops a client with 16 (network.max_commands_in_queue) commands waiting,
	 * takes 2 (network.commands_per_frame) of them per frame, and reads 8 bytes (network.bytes_per_frame) of a client
	 * per frame, so about one command in three frames. At most one command per frame of the server, and at most four
	 * which the server did not send back yet, stay far below the first two and follow the speed of the third.
	 */
	static constexpr RailPastePacing NetworkClient() { return { 1, 4 }; }
};

/** What to do with a step of a paste. */
enum class RailPasteResolve : uint8_t {
	Command,    ///< Send its command.
	Impossible, ///< It can not be built at all; nothing is sent and it counts as failed.
	Present,    ///< The piece is on the map already; nothing is sent and it counts as built.
};

/** Turns the steps of a paste into commands; the game does this with the real commands, a test with its own. */
struct RailPasteSender {
	virtual ~RailPasteSender() = default;

	/**
	 * Find the command of a step.
	 * @param step The step.
	 * @param[out] cmd The command.
	 * @param[out] tile The tile of the command.
	 * @return What to do with the step.
	 */
	virtual RailPasteResolve Resolve(const RailPasteStep &step, Commands &cmd, TileIndex &tile) = 0;

	/**
	 * Send the command of a step. Its result is reported with #RailPasteQueue::OnCommandExecuted, possibly before
	 * this function returns.
	 * @param step The step.
	 * @return False when the command failed its test and was not sent.
	 */
	virtual bool Send(const RailPasteStep &step) = 0;
};

/** The commands of a paste, sent a few at a time. */
class RailPasteQueue {
public:
	/** A command which was sent, of which the result is not known yet. */
	struct InFlight {
		RailPastePhase phase;
		Commands cmd;
		TileIndex tile;
		uint age;    ///< Number of ticks of the queue since it was sent.
		uint serial; ///< Number of the command within the paste.
	};

	static constexpr uint LOST_AFTER_TICKS = 600; ///< A sent command without result counts as failed after this many ticks of the queue.

	void Start(std::vector<RailPasteStep> &&steps, uint failed_at_start);
	void Cancel();
	void Clear();
	void Tick(const RailPastePacing &pacing, RailPasteSender &sender);
	bool OnCommandExecuted(Commands cmd, TileIndex tile, bool success);

	bool IsActive() const { return this->active; }
	bool IsFinished() const { return this->active && this->next >= this->steps.size() && this->in_flight.empty(); }
	uint Total() const { return this->total; }
	uint Built() const { return this->built; }
	uint Failed() const { return this->failed; }
	uint Cancelled() const { return this->cancelled; }
	uint InFlightCount() const { return static_cast<uint>(this->in_flight.size()); }
	uint MaxInFlightSeen() const { return this->max_in_flight_seen; }

private:
	std::vector<RailPasteStep> steps;
	size_t next = 0;
	std::deque<InFlight> in_flight;
	bool active = false;
	uint total = 0;
	uint built = 0;
	uint failed = 0;
	uint cancelled = 0;
	uint max_in_flight_seen = 0;
	uint next_serial = 0;
};

/** State of the paste which is being built, for the GUI. */
struct RailPasteStatus {
	bool active = false;
	uint total = 0;
	uint built = 0;
	uint failed = 0;
};

extern RailClipboard _rail_clipboard;

uint32_t GetRailClipboardGameId();
RailClipboard CopyRailArea(TileIndex start, TileIndex end, CompanyID company);
void SetRailClipboard(RailClipboard &&clipboard);

bool StartRailPaste(TileIndex origin);
void CancelRailPaste();
RailPasteStatus GetRailPasteStatus();
void RailPasteGameLoop();
void RailPasteCommandExecuted(Commands cmd, TileIndex tile, bool success);

RailPresetStore &GetRailPresetStore();
std::string GetRailPresetFileName();
void SaveRailPresetStore();

void ShowRailClipboardWindow();

#endif /* RAIL_CLIPBOARD_H */
