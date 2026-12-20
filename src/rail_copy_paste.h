/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_copy_paste.h Copy and paste of railways: the clipboard, its transformations, the presets and the queue of a paste.
 *
 * Everything here is local to the client: a paste is built with the ordinary build commands, sent one after the other.
 * This file has no knowledge of the map; see rail_copy_paste_gui.cpp for what reads the map and sends the commands.
 */

#ifndef RAIL_COPY_PASTE_H
#define RAIL_COPY_PASTE_H

#include "direction_type.h"
#include "signal_type.h"
#include "track_type.h"

#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** Longest side, in tiles, of an area that can be copied. */
static constexpr uint RAIL_CLIP_MAX_SIDE = 128;

/** Version of the file with the presets. */
static constexpr int RAIL_PRESET_FILE_VERSION = 1;

/** Longest name of a preset, in bytes. */
static constexpr uint RAIL_PRESET_MAX_NAME_LENGTH = 64;

/** What a piece of the clipboard is. The order is the order of building. */
enum class RailClipKind : uint8_t {
	Bridge, ///< Rail bridge, from (x, y) to (x2, y2).
	Tunnel, ///< Rail tunnel, from (x, y) to (x2, y2).
	Track,  ///< One piece of track on a tile.
	Depot,  ///< Rail depot.
	Signal, ///< The signals on one piece of track.
	End,
};

/** A way to transform the clipboard. */
enum class RailClipTransform : uint8_t {
	RotateLeft,  ///< A quarter turn anticlockwise, as seen on the screen.
	RotateRight, ///< A quarter turn clockwise, as seen on the screen.
	MirrorX,     ///< Mirror along the X axis of the map: north-east and south-west swap.
	MirrorY,     ///< Mirror along the Y axis of the map: north-west and south-east swap.
	End,
};

/** One piece of railway in the clipboard. Positions are relative to the northern corner of the copied area. */
struct RailClipPiece {
	RailClipKind kind = RailClipKind::Track;
	uint16_t x = 0;                  ///< X position in the area.
	uint16_t y = 0;                  ///< Y position in the area.
	uint16_t x2 = 0;                 ///< X position of the other end (bridge, tunnel).
	uint16_t y2 = 0;                 ///< Y position of the other end (bridge, tunnel).
	uint32_t railtype_label = 0;     ///< Label of the rail type, the first character in the highest byte.
	Track track = TRACK_X;           ///< The piece of track (track, signal).
	DiagDirection dir = DiagDirection::NE; ///< Side of the exit (depot).
	SignalType sigtype = SignalType::Block;        ///< Type of the signal (signal).
	SignalVariant sigvar = SignalVariant::Electric; ///< Electric signal or semaphore (signal).
	uint8_t sigstyle = 0;            ///< Style of the signal (signal).
	uint8_t sigdirs = 0;             ///< Bit per DiagDirection: a signal faces the trains that leave the tile to that side (signal).
	uint8_t bridge_type = 0;         ///< Type of the bridge (bridge).

	bool operator==(const RailClipPiece &) const = default;
};

/** Copied railways. */
struct RailClipboard {
	uint16_t w = 0;                    ///< Size of the area along the X axis.
	uint16_t h = 0;                    ///< Size of the area along the Y axis.
	std::vector<RailClipPiece> pieces; ///< The pieces, see #RailClipSort for the order.

	bool IsEmpty() const { return this->pieces.empty(); }
	bool operator==(const RailClipboard &) const = default;
};

DiagDirection RailClipTransformDir(DiagDirection dir, RailClipTransform transform);
Track RailClipTransformTrack(Track track, RailClipTransform transform);
uint8_t RailClipTransformDirBits(uint8_t dirs, RailClipTransform transform);
std::pair<DiagDirection, DiagDirection> RailClipTrackSides(Track track);
void RailClipTransformPiece(RailClipPiece &piece, uint16_t w, uint16_t h, RailClipTransform transform);
void RailClipApplyTransform(RailClipboard &clip, RailClipTransform transform);
void RailClipSort(RailClipboard &clip);
bool RailClipIsValid(const RailClipboard &clip);
uint RailClipCount(const RailClipboard &clip, RailClipKind kind);

std::string RailTypeLabelToText(uint32_t label);
std::optional<uint32_t> RailTypeLabelFromText(std::string_view text);

/** Who sees a preset. */
enum class RailPresetScope : uint8_t {
	Global, ///< Every game.
	Game,   ///< The game with the same unique id only: this savegame, or this server.
};

/** A named copy of the clipboard. */
struct RailPreset {
	std::string name;
	RailPresetScope scope = RailPresetScope::Global;
	uint32_t game_id = 0; ///< Unique id of the game, for #RailPresetScope::Game.
	RailClipboard clip;

	bool operator==(const RailPreset &) const = default;
};

/** All the presets of the player. */
struct RailPresetStore {
	std::vector<RailPreset> presets;
	bool read_only = false; ///< The file is of a newer version: it must not be written.

	std::vector<size_t> Visible(uint32_t game_id) const;
	bool Save(std::string_view name, RailPresetScope scope, uint32_t game_id, const RailClipboard &clip);
	bool Delete(size_t index);
	const RailPreset *Find(std::string_view name, RailPresetScope scope, uint32_t game_id) const;

	bool operator==(const RailPresetStore &) const = default;
};

std::string RailPresetStoreToJson(const RailPresetStore &store);
bool RailPresetStoreFromJson(std::string_view text, RailPresetStore &store);

/** What became of a piece of a paste. */
enum class RailPasteOutcome : uint8_t {
	Built,   ///< It was built.
	Present, ///< It was there already.
	Failed,  ///< It could not be built.
	Sent,    ///< The command is on its way to the server: the result comes later.
};

/** Counters of a paste. */
struct RailPasteCounters {
	uint total = 0;     ///< Number of pieces of the paste.
	uint built = 0;     ///< Pieces that were built.
	uint present = 0;   ///< Pieces that were there already.
	uint failed = 0;    ///< Pieces that could not be built.
	uint cancelled = 0; ///< Pieces dropped by a cancel.

	uint Done() const { return this->built + this->present + this->failed + this->cancelled; }
	bool operator==(const RailPasteCounters &) const = default;
};

/** How fast a paste may send its commands. */
struct RailPastePacing {
	uint max_per_pump;   ///< Most commands to start in one pump.
	uint max_in_flight;  ///< Most commands that may wait for their result.
	uint timeout_ms;     ///< A command without a result for this long is counted as failed.
};

/** In a network game: one command at a time, the next one when the server has executed the one before. */
static constexpr RailPastePacing RAIL_PASTE_PACING_NETWORK{1, 1, 10000};
/** In single player commands execute at once: this many per frame. */
static constexpr RailPastePacing RAIL_PASTE_PACING_LOCAL{16, 1, 10000};

/**
 * The pacing of a paste.
 * @param networking Whether this is a network game (as the server or as a client).
 * @return How fast the commands may go.
 */
constexpr const RailPastePacing &RailPastePacingFor(bool networking)
{
	return networking ? RAIL_PASTE_PACING_NETWORK : RAIL_PASTE_PACING_LOCAL;
}

/**
 * The queue of a paste: pieces to build, sent one by one.
 * @tparam TOp What describes one build command.
 */
template <typename TOp>
class RailPasteQueue {
public:
	/** Add the pieces of a paste. The counters start anew when nothing was running. */
	void Start(std::vector<TOp> &&ops)
	{
		if (!this->IsRunning()) this->counters = {};
		this->counters.total += static_cast<uint>(ops.size());
		for (TOp &op : ops) this->pending.push_back(std::move(op));
		this->finished = false;
	}

	/** Drop the pieces that were not sent yet. A command on its way is still counted when its result arrives. */
	void Cancel()
	{
		this->counters.cancelled += static_cast<uint>(this->pending.size());
		this->pending.clear();
		this->CheckFinished();
	}

	/** Forget everything, including a command on its way: the game it was for is gone. */
	void Reset()
	{
		this->pending.clear();
		this->in_flight.clear();
		this->counters = {};
		this->finished = false;
	}

	/**
	 * Start as many commands as the pacing allows.
	 * @param pacing How fast commands may go.
	 * @param now_ms Clock, for the timeout of commands without a result.
	 * @param blocked No command may be started now (game paused, the client already sent commands this frame).
	 * @param issue Sends one command; returns its outcome, or #RailPasteOutcome::Sent when the result comes later.
	 * @return Number of commands started.
	 */
	template <typename TIssue>
	uint Pump(const RailPastePacing &pacing, uint64_t now_ms, bool blocked, TIssue issue)
	{
		/* The server never answered: do not wait for ever. Time does not count while nothing may be sent. */
		if (blocked) {
			for (InFlight &f : this->in_flight) f.since_ms = now_ms;
		} else {
			while (!this->in_flight.empty() && now_ms - this->in_flight.front().since_ms >= pacing.timeout_ms) {
				this->in_flight.pop_front();
				this->counters.failed++;
			}
		}

		uint started = 0;
		while (!blocked && started < pacing.max_per_pump && !this->pending.empty() && this->in_flight.size() < pacing.max_in_flight) {
			TOp op = std::move(this->pending.front());
			this->pending.pop_front();
			started++;
			RailPasteOutcome outcome = issue(op);
			if (outcome == RailPasteOutcome::Sent) {
				this->in_flight.push_back({std::move(op), now_ms});
				/* Its result decides what comes next. */
				break;
			}
			this->Count(outcome);
		}
		this->CheckFinished();
		return started;
	}

	/**
	 * The result of a command arrived.
	 * @param match Tells whether a command on its way is the one of the result.
	 * @param outcome What became of it.
	 * @return True if a command of the queue was waiting for this result.
	 */
	template <typename TMatch>
	bool OnResult(TMatch match, RailPasteOutcome outcome)
	{
		for (auto it = this->in_flight.begin(); it != this->in_flight.end(); ++it) {
			if (!match(it->op)) continue;
			this->in_flight.erase(it);
			this->Count(outcome);
			this->CheckFinished();
			return true;
		}
		return false;
	}

	/** Whether pieces are waiting to be sent or for their result. */
	bool IsRunning() const { return !this->pending.empty() || !this->in_flight.empty(); }

	/**
	 * Whether a paste finished since the last call.
	 * @return True once per finished paste.
	 */
	bool TakeFinished()
	{
		bool f = this->finished;
		this->finished = false;
		return f;
	}

	const RailPasteCounters &GetCounters() const { return this->counters; }
	size_t NumPending() const { return this->pending.size(); }
	size_t NumInFlight() const { return this->in_flight.size(); }

private:
	struct InFlight {
		TOp op;
		uint64_t since_ms;
	};

	void Count(RailPasteOutcome outcome)
	{
		switch (outcome) {
			case RailPasteOutcome::Built: this->counters.built++; break;
			case RailPasteOutcome::Present: this->counters.present++; break;
			default: this->counters.failed++; break;
		}
	}

	void CheckFinished()
	{
		if (!this->IsRunning() && this->counters.total != 0 && this->counters.Done() >= this->counters.total) this->finished = true;
	}

	std::deque<TOp> pending;        ///< Pieces not sent yet, in the order of building.
	std::deque<InFlight> in_flight; ///< Commands sent, waiting for their result.
	RailPasteCounters counters;     ///< Counters of the running, or the last, paste.
	bool finished = false;          ///< A paste finished and nobody was told yet.
};

#endif /* RAIL_COPY_PASTE_H */
