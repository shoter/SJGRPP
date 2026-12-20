/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard_paste.h Pasting railways: the steps, their pacing, and the tools of the rail toolbar. */

#ifndef RAIL_CLIPBOARD_PASTE_H
#define RAIL_CLIPBOARD_PASTE_H

#include "rail_clipboard.h"
#include "command_type.h"
#include "window_type.h"

#include <optional>

/** One build command of a paste. */
struct RailPasteStep {
	enum class Kind : uint8_t {
		TunnelBridge,       ///< Build a bridge or tunnel from (x, y) to (ex, ey).
		Track,              ///< Build track from (x, y) to (ex, ey) (the same tile for one piece).
		Depot,              ///< Build a depot.
		Signal,             ///< Build the signals of one track.
		TunnelBridgeSignal, ///< Build the signals in a bridge or tunnel, entrance at (x, y).
	};
	Kind kind = Kind::Track;
	int x = 0, y = 0;
	int ex = 0, ey = 0;
	Track track = TRACK_X;
	RailTypeLabel label{};
	RailClipSignal signal{};
	RailClipDepot depot{};
	RailClipTunnelBridge tb{};
};

std::vector<RailPasteStep> PlanRailPaste(const RailClipboard &clip, int ox, int oy);
std::optional<TileIndex> RailClipTile(int x, int y);

/** How fast a paste sends its commands. */
struct RailPastePacing {
	uint commands_per_tick;  ///< Commands sent per game tick at most.
	uint ticks_per_command;  ///< Game ticks between two commands at least (when commands_per_tick is 0).
	uint max_in_flight;      ///< Commands sent but not executed yet, at most.
};
RailPastePacing GetRailPastePacing(bool networking);

/* The tools, used by the rail toolbar. */
const RailClipboard *GetRailClipboard();
const RailClipboardHistory &GetRailClipboardHistory();
bool RailClipCopyArea(TileIndex start, TileIndex end);
bool RailPasteToolBegin();
void RailPasteToolEnd();
bool RailPasteToolActive();
void RailPasteAt(TileIndex tile, RailType fallback);
bool RailPasteRotate(int steps);
bool RailPasteMirror();
bool RailPasteCycleHistory(int step);
bool RailClipSlotRecall(uint8_t slot);
void RailClipSlotStore(uint8_t slot);
void ShowRailClipSlotsWindow();
void ShowRailClipStatus(std::string text);

void StartRailPasteTool();

struct TileInfo;
bool GetRailPastePreviewTile(const TileInfo *ti, TrackBits &tracks, bool &structure);
void RailPasteOnOwnNetworkCommand(Commands cmd, TileIndex tile, const CommandCost &result);

/* For tests and the debug harness. */
struct RailPasteState {
	size_t jobs = 0;          ///< Pastes queued or running.
	size_t steps_left = 0;    ///< Commands not sent yet.
	size_t in_flight = 0;     ///< Commands sent, not executed yet.
	size_t sent = 0;          ///< Commands sent since the queue was last empty.
	size_t max_in_flight_seen = 0;
	size_t pieces = 0;        ///< Pieces of the last finished paste.
	size_t failed = 0;        ///< Pieces of the last finished paste that are missing.
	uint finished = 0;        ///< Number of finished pastes.
};
const RailPasteState &GetRailPasteState();
void CancelRailPaste();
std::string GetRailClipStatusText();

#endif /* RAIL_CLIPBOARD_PASTE_H */
