/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_blueprint_func.h Copy and paste of railways: the clipboard, the paste queue and the windows. */

#ifndef RAIL_BLUEPRINT_FUNC_H
#define RAIL_BLUEPRINT_FUNC_H

#include "command_type.h"
#include "rail_blueprint.h"
#include "error.h"
#include "rail_type.h"

/**
 * How pasting is paced. Pasting sends the ordinary build commands, one per piece, from a queue.
 *
 * In a network game a server takes network.commands_per_frame commands of a client per frame (2 by default) and drops a
 * client that has network.max_commands_in_queue commands waiting (16 by default). The settings of the server are not
 * known to a client, so the queue does not count on more than the lowest sensible ones: it sends at most one command
 * per interval and never has more than #RAIL_PASTE_MAX_IN_FLIGHT commands the server has not sent back yet, so however
 * slow the server or the connection is, it has at most that many commands of the paste waiting.
 */
static constexpr uint RAIL_PASTE_INTERVAL_MS = 30;            ///< Time between two steps of the queue, about a game tick.
static constexpr uint RAIL_PASTE_NETWORK_PER_STEP = 1;        ///< Commands sent per step in a network game.
static constexpr uint RAIL_PASTE_MAX_IN_FLIGHT = 4;           ///< Most commands sent and not yet executed in a network game.
static constexpr uint RAIL_PASTE_LOCAL_PER_STEP = 16;         ///< Commands per step in a single player game.
static constexpr uint RAIL_PASTE_ACK_TIMEOUT_MS = 20000;      ///< A command that did not come back in this time counts as failed.
static constexpr uint RAIL_PASTE_MAX_JOBS = 16;               ///< Most pastes that can wait for the one before them.

/** What the paste queue is doing. */
enum class RailPasteState : uint8_t {
	Idle,      ///< Nothing was pasted yet.
	Running,   ///< Building.
	Finished,  ///< Everything was tried.
	NoMoney,   ///< Stopped, as the company ran out of money.
	Cancelled, ///< Stopped by the player.
	Aborted,   ///< Stopped, as the game ended or the player changed company.
};

/** Progress of the pastes since the queue was last empty. */
struct RailPasteStatus {
	RailPasteState state = RailPasteState::Idle;
	uint total = 0;         ///< Pieces to build.
	uint done = 0;          ///< Pieces that were tried and whose result is known.
	uint built = 0;         ///< Pieces built.
	uint skipped = 0;       ///< Pieces that were there already.
	uint failed = 0;        ///< Pieces that could not be built.
	uint in_flight = 0;     ///< Commands sent to the server and not executed yet.
	uint max_in_flight = 0; ///< Most commands that were in flight at a time.
	uint sent = 0;          ///< Commands sent to the server.
	uint steps = 0;         ///< Steps of the queue that sent a command.
	bool paused = false;    ///< Waiting, as the game is paused and building is not allowed then.
};

const RailBlueprint &GetRailClipboard();
uint GetRailClipboardRotation();
uint32_t GetRailClipboardPreset();
uint32_t GetLastUsedRailBlueprintPreset();
void SetRailClipboard(RailBlueprint bp, uint32_t preset_id = 0);
void RotateRailClipboard(int quarter_turns);

void ShowRailBlueprintMessage(EncodedString &&summary, EncodedString &&detail, WarningLevel level);

bool StartRailPaste(TileIndex origin);
void CancelRailPaste();
void AbortRailPaste();
const RailPasteStatus &GetRailPasteStatus();
bool RailPasteOnOwnNetworkCommand(Commands cmd, TileIndex tile, const class CommandCost &result);
bool IsRailPasteExecuting();

extern bool _rail_paste_preview_active;
void SetRailPastePreview(bool active);
uint8_t GetRailPastePreviewBits(int dx, int dy);

static constexpr uint8_t RAIL_PASTE_PREVIEW_TRACKS = 0x3F; ///< Preview of a tile: the track pieces that will be built.
static constexpr uint8_t RAIL_PASTE_PREVIEW_SOLID  = 0x40; ///< Preview of a tile: a depot or an end of a bridge or tunnel.
static constexpr uint8_t RAIL_PASTE_PREVIEW_SPAN   = 0x80; ///< Preview of a tile: a bridge goes over it or a tunnel under it.

bool SetSystemClipboardText(std::string_view text);
std::optional<std::string> GetSystemClipboardText();
void SetTestClipboardText(std::string_view text);

/* rail_gui.cpp */
RailType GetRailToolbarRailType();
bool StartRailCopyTool();
bool StartRailPasteTool();

/* rail_blueprint_gui.cpp */
void ShowRailBlueprintLibrary();
void ShowRailPasteWindow(struct Window *parent);
void DrawRailBlueprintSketch(const RailBlueprint &bp, const struct Rect &r);
void DrawRailBlueprintIcon(int icon, const struct Rect &r, bool disabled);

#endif /* RAIL_BLUEPRINT_FUNC_H */
