/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_blueprint_paste.cpp Copy and paste of railways: the clipboard, the preview on the map and the queue that builds a blueprint. */

#include "stdafx.h"
#include "rail_blueprint_func.h"
#include "bridge.h"
#include "bridge_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "debug_bridge.h"
#include "error.h"
#include "landscape.h"
#include "map_func.h"
#include "newgrf_newsignals.h"
#include "network/network.h"
#include "openttd.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_map.h"
#include "settings_type.h"
#include "signal_func.h"
#include "sound_func.h"
#include "strings_func.h"
#include "texteff.hpp"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "track_func.h"
#include "transparency.h"
#include "tunnel_map.h"
#include "tunnelbridge.h"
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"
#include "viewport_func.h"
#include "window_func.h"

#include "table/strings.h"

#include <chrono>
#include <deque>

#include "safeguards.h"

/* The clipboard. */

static RailBlueprint _clipboard_base;      ///< The clipboard as it was copied or loaded.
static RailBlueprint _clipboard;           ///< The clipboard as it will be built: turned.
static uint _clipboard_rotation = 0;       ///< Quarter turns clockwise of the clipboard.
static uint32_t _clipboard_preset = 0;     ///< Preset the clipboard was loaded from, 0 for none.
static uint32_t _last_used_preset = 0;     ///< Preset that was last loaded in this session, 0 for none.

static std::vector<uint8_t> _preview_grid; ///< Preview per tile of the clipboard, see #GetRailPastePreviewBits.
bool _rail_paste_preview_active = false;   ///< Whether the paste tool shows where the clipboard will be built.

static void RebuildPreview()
{
	const RailBlueprint &bp = _clipboard;
	_preview_grid.assign(static_cast<size_t>(bp.width) * bp.height, 0);
	const size_t width = bp.width;
	auto at = [width](uint x, uint y) -> uint8_t & { return _preview_grid[y * width + x]; };
	for (const RailBlueprintItem &item : bp.items) {
		switch (item.type) {
			case RailBlueprintItemType::Track:
				at(item.x, item.y) |= TrackToTrackBits(item.GetTrack());
				break;

			case RailBlueprintItemType::Depot:
				at(item.x, item.y) |= RAIL_PASTE_PREVIEW_SOLID;
				break;

			case RailBlueprintItemType::Bridge:
			case RailBlueprintItemType::Tunnel: {
				const int dx = (item.EndX() > item.x) - (item.EndX() < item.x);
				const int dy = (item.EndY() > item.y) - (item.EndY() < item.y);
				for (uint i = 1; i < item.length; i++) at(item.x + dx * i, item.y + dy * i) |= RAIL_PASTE_PREVIEW_SPAN;
				at(item.x, item.y) |= RAIL_PASTE_PREVIEW_SOLID;
				at(item.EndX(), item.EndY()) |= RAIL_PASTE_PREVIEW_SOLID;
				break;
			}

			default:
				break;
		}
	}
}

static void ClipboardChanged()
{
	_clipboard = _clipboard_base.Rotated(_clipboard_rotation);
	RebuildPreview();
	InvalidateWindowClassesData(WindowClass::RailBlueprints);
	InvalidateWindowClassesData(WindowClass::RailPaste);
	/* The paste tool follows the size of the clipboard. */
	InvalidateWindowData(WindowClass::BuildToolbar, TransportType::Rail);
	if (_rail_paste_preview_active) MarkWholeScreenDirty();
}

/** What the paste tool builds: the copied or loaded blueprint, turned as the player asked. */
const RailBlueprint &GetRailClipboard()
{
	return _clipboard;
}

uint GetRailClipboardRotation()
{
	return _clipboard_rotation;
}

/** The preset the clipboard was loaded from, 0 when it was copied from the map or imported. */
uint32_t GetRailClipboardPreset()
{
	return _clipboard_preset;
}

/** The preset that was last loaded in this session of the program, 0 for none. */
uint32_t GetLastUsedRailBlueprintPreset()
{
	return _last_used_preset;
}

/**
 * Put a blueprint in the clipboard, not turned.
 * @param bp The blueprint.
 * @param preset_id The preset it comes from, 0 for none.
 */
void SetRailClipboard(RailBlueprint bp, uint32_t preset_id)
{
	_clipboard_base = std::move(bp);
	_clipboard_base.Normalise();
	_clipboard_rotation = 0;
	_clipboard_preset = preset_id;
	if (preset_id != 0) _last_used_preset = preset_id;
	ClipboardChanged();
}

/** Turn the clipboard; positive is clockwise as seen on the screen. */
void RotateRailClipboard(int quarter_turns)
{
	_clipboard_rotation = static_cast<uint>((static_cast<int>(_clipboard_rotation) + (quarter_turns % 4) + 4) % 4);
	ClipboardChanged();
}

/** Show or hide the pieces of the clipboard in the tile selection of the paste tool. */
void SetRailPastePreview(bool active)
{
	if (_rail_paste_preview_active == active) return;
	_rail_paste_preview_active = active;
	MarkWholeScreenDirty();
}

/**
 * What the clipboard has on a tile.
 * @param dx Tiles from the northern corner of the selection along X.
 * @param dy Tiles from the northern corner of the selection along Y.
 * @return #RAIL_PASTE_PREVIEW_TRACKS, #RAIL_PASTE_PREVIEW_SOLID and #RAIL_PASTE_PREVIEW_SPAN bits; 0 for nothing.
 */
uint8_t GetRailPastePreviewBits(int dx, int dy)
{
	if (dx < 0 || dy < 0 || dx >= _clipboard.width || dy >= _clipboard.height) return 0;
	return _preview_grid[static_cast<size_t>(dy) * _clipboard.width + dx];
}

/* The system clipboard, for the text form of blueprints. Under test automation it is a text of the game itself, so tests
 * leave alone what the person at the machine copied. */

static std::string _test_clipboard;

std::optional<std::string> GetClipboardContents();
bool SetClipboardContents(std::string_view text);

void SetTestClipboardText(std::string_view text)
{
	_test_clipboard = text;
}

bool SetSystemClipboardText(std::string_view text)
{
	if (DebugBridge::IsAutomation()) {
		_test_clipboard = text;
		return true;
	}
	return SetClipboardContents(text);
}

std::optional<std::string> GetSystemClipboardText()
{
	if (DebugBridge::IsAutomation()) {
		if (_test_clipboard.empty()) return std::nullopt;
		return _test_clipboard;
	}
	return GetClipboardContents();
}

static uint _message_count = 0;    ///< Messages shown, for tests.
static std::string _last_message; ///< Text of the last message, for tests.

/**
 * Tell the player something about copying, pasting or the blueprints, in a message window.
 * @param summary First line.
 * @param detail Second line, may be empty.
 * @param level Kind of message.
 */
void ShowRailBlueprintMessage(EncodedString &&summary, EncodedString &&detail, WarningLevel level)
{
	_message_count++;
	_last_message = summary.GetDecodedString();
	if (!detail.empty()) {
		_last_message += " / ";
		_last_message += detail.GetDecodedString();
	}
	ShowErrorMessage(std::move(summary), std::move(detail), level);
}

DEBUG_BRIDGE_WATCH("rail_blueprint.message", fmt::format("{}|{}", _message_count, _last_message));

/* The queue. */

/** What became of a piece. */
enum class StepResult : uint8_t {
	Built,   ///< Built (single player).
	Sent,    ///< Sent to the server; the result follows.
	Skipped, ///< It is there already.
	Failed,  ///< It cannot be built.
	NoMoney, ///< The company cannot pay for it.
};

/** A blueprint that is being built or waits for it. */
struct PasteJob {
	RailBlueprint bp;
	std::vector<uint32_t> order; ///< Indices of the pieces in the order they are built in.
	size_t next = 0;             ///< Next entry of #order to build.
	TileIndex origin;            ///< Tile of the northern corner.
};

/** A command that was sent to the server and did not come back yet. */
struct InFlightCommand {
	Commands cmd;
	TileIndex tile;
	uint stage;
	std::chrono::steady_clock::time_point sent;
};

static std::deque<PasteJob> _paste_jobs;
static std::deque<InFlightCommand> _paste_in_flight;
static RailPasteStatus _paste_status;
static CompanyID _paste_company = CompanyID::Invalid(); ///< Company the queue builds for.
static uint64_t _paste_game_key = 0;                    ///< Game the queue builds in.
static bool _paste_networking = false;                  ///< Whether that game is a network game.
static bool _paste_executing = false;                   ///< A command of the queue is being executed right now (single player).
static Money _paste_cost = 0;                           ///< What the pieces built so far cost.
static TileIndex _paste_cost_tile = INVALID_TILE;       ///< Where to show that cost.

const RailPasteStatus &GetRailPasteStatus()
{
	_paste_status.in_flight = static_cast<uint>(_paste_in_flight.size());
	return _paste_status;
}

static void PasteStatusChanged()
{
	SetWindowClassesDirty(WindowClass::RailPaste);
}

/** The queue stopped: tell the player what was built. */
static void EndPaste(RailPasteState state)
{
	_paste_jobs.clear();
	_paste_in_flight.clear();
	_paste_status.state = state;
	_paste_status.paused = false;
	PasteStatusChanged();

	if (state == RailPasteState::Aborted) return;

	/* One cost for the whole paste, not one per piece. */
	if (_paste_cost != 0 && _paste_cost_tile != INVALID_TILE && _paste_cost_tile < Map::Size() && HasBit(_extra_display_opt, XDO_SHOW_MONEY_TEXT_EFFECTS)) {
		const int x = TileX(_paste_cost_tile) * TILE_SIZE + TILE_SIZE / 2;
		const int y = TileY(_paste_cost_tile) * TILE_SIZE + TILE_SIZE / 2;
		ShowCostOrIncomeAnimation(x, y, GetSlopePixelZ(x, y), _paste_cost);
	}
	_paste_cost = 0;

	const RailPasteStatus &s = _paste_status;
	const uint left = s.total - std::min(s.total, s.done);
	if (state == RailPasteState::NoMoney) {
		ShowRailBlueprintMessage(GetEncodedString(STR_RAIL_PASTE_ERROR_NO_MONEY),
				GetEncodedString(STR_RAIL_PASTE_ERROR_NO_MONEY_DETAIL, s.built, s.total, left), WarningLevel::Info);
	} else if (state == RailPasteState::Finished && s.failed > 0) {
		/* One message for the whole paste, not one per piece. */
		ShowRailBlueprintMessage(GetEncodedString(STR_RAIL_PASTE_ERROR_PIECES_FAILED, s.failed, s.total),
				GetEncodedString(STR_RAIL_PASTE_ERROR_PIECES_FAILED_DETAIL, s.built, s.skipped), WarningLevel::Info);
	}
}

/** The rail type to build a piece with: the one of the blueprint if this game has it and the company may use it, else the one of the toolbar. */
static RailType ResolveRailType(const RailBlueprint &bp, uint8_t index)
{
	if (index < bp.railtypes.size()) {
		const uint32_t value = bp.railtypes[index];
		const uint8_t bytes[4] = {static_cast<uint8_t>(value >> 24), static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
		const RailType rt = GetRailTypeByLabel(RailTypeLabel{bytes});
		if (rt != INVALID_RAILTYPE && HasRailTypeAvail(_local_company, rt)) return rt;
	}
	return GetRailToolbarRailType();
}

/**
 * Test a build command and, if it can be done and paid, do it: at once in single player, by sending it in a network game.
 * No error window is shown; the queue counts what failed.
 */
template <Commands Tcmd, typename... Targs>
static StepResult RunBuildCommand(TileIndex tile, Targs... args)
{
	const CommandCost test = Command<Tcmd>::Do(CommandFlagsToDCFlags(GetCommandFlags<Tcmd>()), tile, args...);
	if (test.Failed()) {
		if (test.GetErrorMessage() == STR_ERROR_ALREADY_BUILT) return StepResult::Skipped;
		if (test.GetErrorMessage() == STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY) return StepResult::NoMoney;
		return StepResult::Failed;
	}
	if (test.GetCost() > 0 && test.GetCost() > GetAvailableMoneyForCommand()) return StepResult::NoMoney;

	_paste_executing = true;
	const bool ok = DoCommandP<Tcmd>(tile, CmdPayload<Tcmd>::Make(args...), static_cast<StringID>(0), CommandCallback::None, 0, DCIF_NO_ESTIMATE);
	_paste_executing = false;
	if (!ok) return StepResult::Failed;
	if (!_networking) {
		_paste_cost += test.GetCost();
		return StepResult::Built;
	}

	_paste_in_flight.push_back({Tcmd, tile, 0, std::chrono::steady_clock::now()});
	return StepResult::Sent;
}

/** Build one piece of a blueprint. */
static StepResult BuildItem(const RailBlueprint &bp, const RailBlueprintItem &item, TileIndex origin)
{
	const uint x = TileX(origin) + item.x;
	const uint y = TileY(origin) + item.y;
	const uint end_x = TileX(origin) + item.EndX();
	const uint end_y = TileY(origin) + item.EndY();
	if (x >= Map::SizeX() || y >= Map::SizeY() || end_x >= Map::SizeX() || end_y >= Map::SizeY()) return StepResult::Failed;
	const TileIndex tile = TileXY(x, y);
	if (!IsValidTile(tile)) return StepResult::Failed;

	/* The tests of the commands are done for the company of the player, whatever was done last. */
	AutoRestoreBackup cur_company(_current_company, _local_company);

	switch (item.type) {
		case RailBlueprintItemType::Track: {
			const Track track = item.GetTrack();
			if (IsPlainRailTile(tile) && IsTileOwner(tile, _local_company) && HasTrack(tile, track)) return StepResult::Skipped;
			const BuildRailTrackFlags flags = _settings_client.gui.auto_remove_signals ? BuildRailTrackFlags::AutoRemoveSignals : BuildRailTrackFlags::None;
			return RunBuildCommand<Commands::BuildRail>(tile, ResolveRailType(bp, item.railtype), track, flags);
		}

		case RailBlueprintItemType::Depot: {
			const DiagDirection dir = item.GetDiagDir();
			if (IsRailDepotTile(tile) && IsTileOwner(tile, _local_company) && GetRailDepotDirection(tile) == dir) return StepResult::Skipped;
			return RunBuildCommand<Commands::BuildRailDepot>(tile, ResolveRailType(bp, item.railtype), dir);
		}

		case RailBlueprintItemType::Bridge: {
			const TileIndex end = TileXY(end_x, end_y);
			if (IsBridgeTile(tile) && GetTunnelBridgeTransportType(tile) == TransportType::Rail && IsTileOwner(tile, _local_company) && GetOtherBridgeEnd(tile) == end) return StepResult::Skipped;

			/* The bridge type of the blueprint if this game has it for this length, else the first one that fits. */
			const uint length = GetTunnelBridgeLength(tile, end);
			BridgeType type = item.bridge_type;
			if (CheckBridgeAvailability(type, length).Failed()) {
				type = MAX_BRIDGES;
				for (BridgeType candidate = 0; candidate < MAX_BRIDGES; candidate++) {
					if (CheckBridgeAvailability(candidate, length).Succeeded()) {
						type = candidate;
						break;
					}
				}
				if (type == MAX_BRIDGES) return StepResult::Failed;
			}
			const StepResult result = RunBuildCommand<Commands::BuildBridge>(end, tile, TransportType::Rail, type, static_cast<uint8_t>(ResolveRailType(bp, item.railtype)), BuildBridgeFlags::None);
			return result;
		}

		case RailBlueprintItemType::Tunnel: {
			const TileIndex end = TileXY(end_x, end_y);
			if (IsTunnelTile(tile) && GetTunnelBridgeTransportType(tile) == TransportType::Rail && IsTileOwner(tile, _local_company) && GetOtherTunnelEnd(tile) == end) return StepResult::Skipped;

			/* A tunnel comes out where the land lets it. Only build one that ends where the blueprint has its end,
			 * not one that crosses half the map because the hill is larger here. */
			const uint8_t rt = static_cast<uint8_t>(ResolveRailType(bp, item.railtype));
			_build_tunnel_endtile = INVALID_TILE;
			const CommandCost test = Command<Commands::BuildTunnel>::Do(CommandFlagsToDCFlags(GetCommandFlags<Commands::BuildTunnel>()), tile, TransportType::Rail, rt);
			if (test.Failed() && test.GetErrorMessage() == STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY) return StepResult::NoMoney;
			if (test.Failed() || _build_tunnel_endtile != end) return StepResult::Failed;
			return RunBuildCommand<Commands::BuildTunnel>(tile, TransportType::Rail, rt);
		}

		case RailBlueprintItemType::Signal: {
			const Track track = item.GetTrack();
			const SignalType type = static_cast<SignalType>(item.sig_type);
			const SignalVariant variant = static_cast<SignalVariant>(item.sig_variant);
			uint8_t style = item.sig_style;
			if (style > _num_new_signal_styles || !HasBit(_enabled_new_signal_styles_mask, style)) style = 0;

			const Trackdir along = TrackToTrackdir(track);
			const uint8_t copy = ((item.sig_dirs & 1) != 0 ? SignalAlongTrackdir(along) : 0) | ((item.sig_dirs & 2) != 0 ? SignalAgainstTrackdir(along) : 0);

			if (IsPlainRailTile(tile) && IsTileOwner(tile, _local_company) && HasTrack(tile, track) && HasSignalOnTrack(tile, track) &&
					GetSignalType(tile, track) == type && GetSignalVariant(tile, track) == variant && GetSignalStyle(tile, track) == style &&
					(GetPresentSignals(tile) & SignalOnTrack(track)) == copy) {
				return StepResult::Skipped;
			}
			/* The last value sets which of the two signals of the track there are, as dragging signals does. */
			return RunBuildCommand<Commands::BuildSignal>(tile, track, type, variant, style, static_cast<uint8_t>(0), BuildSignalFlags::None, SignalCycleGroups{}, static_cast<uint8_t>(0), copy);
		}

		default:
			return StepResult::Failed;
	}
}

/**
 * The server sent back a command of this client and it was executed: if it is one of the queue, its result is known now.
 * Called for every own command of a network game, so it only compares two values when nothing is being pasted.
 */
bool RailPasteOnOwnNetworkCommand(Commands cmd, TileIndex tile, const CommandCost &result)
{
	if (_paste_in_flight.empty()) return false;
	for (auto it = _paste_in_flight.begin(); it != _paste_in_flight.end(); ++it) {
		if (it->cmd != cmd || it->tile != tile) continue;
		_paste_in_flight.erase(it);
		_paste_status.done++;
		if (result.Succeeded()) {
			_paste_status.built++;
			_paste_cost += result.GetCost();
		} else {
			_paste_status.failed++;
		}
		PasteStatusChanged();
		return true;
	}
	return false;
}

/**
 * Whether the command that is being executed is one of the queue (single player), so its cost is shown with the
 * cost of the whole paste.
 */
bool IsRailPasteExecuting()
{
	return _paste_executing;
}

/** Whether the game the queue builds in is still there and the player still has the company. */
static bool IsPasteGameStillThere()
{
	return _game_mode == GameMode::Normal && _local_company == _paste_company && Company::IsValidID(_local_company) &&
			_networking == _paste_networking && GetRailBlueprintGameKey() == _paste_game_key;
}

/** One step of the queue. */
static void PasteStep()
{
	if (_paste_status.state != RailPasteState::Running) return;

	if (!IsPasteGameStillThere()) {
		EndPaste(RailPasteState::Aborted);
		return;
	}

	/* A command that never came back, for example as the server dropped it: do not wait for it for ever. */
	const auto now = std::chrono::steady_clock::now();
	while (!_paste_in_flight.empty() && now - _paste_in_flight.front().sent > std::chrono::milliseconds(RAIL_PASTE_ACK_TIMEOUT_MS)) {
		_paste_in_flight.pop_front();
		_paste_status.done++;
		_paste_status.failed++;
	}

	const bool paused = _pause_mode.Any() && !IsCommandAllowedWhilePaused(Commands::BuildRail);
	if (paused != _paste_status.paused) {
		_paste_status.paused = paused;
		PasteStatusChanged();
	}
	if (paused) return;

	uint budget = _networking ? RAIL_PASTE_NETWORK_PER_STEP : RAIL_PASTE_LOCAL_PER_STEP;
	bool sent_any = false;
	while (budget > 0 && !_paste_jobs.empty()) {
		PasteJob &job = _paste_jobs.front();
		if (job.next >= job.order.size()) {
			/* The next blueprint may build on this one, so it waits for the last result. */
			if (!_paste_in_flight.empty()) break;
			_paste_jobs.pop_front();
			continue;
		}

		const RailBlueprintItem &item = job.bp.items[job.order[job.next]];
		const uint stage = GetRailBlueprintPasteStage(item.type);
		if (!_paste_in_flight.empty()) {
			/* A stage needs what the stages before it built, and the test of a command is done here, on this map:
			 * wait until all of them came back. */
			if (_paste_in_flight.back().stage != stage) break;
			if (_paste_in_flight.size() >= RAIL_PASTE_MAX_IN_FLIGHT) break;
		}

		const StepResult result = BuildItem(job.bp, item, job.origin);
		if (result == StepResult::NoMoney) {
			EndPaste(RailPasteState::NoMoney);
			return;
		}
		job.next++;
		switch (result) {
			case StepResult::Built:
				_paste_status.built++;
				_paste_status.done++;
				budget--;
				break;

			case StepResult::Sent:
				_paste_in_flight.back().stage = stage;
				_paste_status.sent++;
				_paste_status.max_in_flight = std::max<uint>(_paste_status.max_in_flight, static_cast<uint>(_paste_in_flight.size()));
				sent_any = true;
				budget--;
				break;

			case StepResult::Skipped:
				_paste_status.skipped++;
				_paste_status.done++;
				break;

			default:
				_paste_status.failed++;
				_paste_status.done++;
				break;
		}
	}
	if (sent_any) _paste_status.steps++;
	PasteStatusChanged();

	if (_paste_jobs.empty() && _paste_in_flight.empty()) EndPaste(RailPasteState::Finished);
}

static IntervalTimer<TimerWindow> _rail_paste_timer(TimeType::Milliseconds(RAIL_PASTE_INTERVAL_MS), [](auto) {
	PasteStep();
});

/**
 * Build the clipboard with its northern corner on a tile. The pieces are built one after the other by the queue; a
 * paste that is asked for while another one is being built waits for it.
 * @return Whether the paste was taken.
 */
bool StartRailPaste(TileIndex origin)
{
	if (_clipboard.IsEmpty() || !Company::IsValidID(_local_company) || _game_mode != GameMode::Normal) return false;

	const bool running = _paste_status.state == RailPasteState::Running;
	if (running && (!IsPasteGameStillThere() || _paste_jobs.size() >= RAIL_PASTE_MAX_JOBS)) return false;

	if (!running) {
		_paste_status = {};
		_paste_status.state = RailPasteState::Running;
		_paste_in_flight.clear();
		_paste_jobs.clear();
		_paste_company = _local_company;
		_paste_game_key = GetRailBlueprintGameKey();
		_paste_networking = _networking;
		_paste_cost = 0;
		if (_settings_client.sound.confirm) SndPlayFx(SND_20_CONSTRUCTION_RAIL);
	}

	PasteJob &job = _paste_jobs.emplace_back();
	job.bp = _clipboard;
	job.order = GetRailBlueprintPasteOrder(job.bp);
	job.origin = origin;
	_paste_cost_tile = origin;
	_paste_status.total += job.bp.CountPieces();
	PasteStatusChanged();
	return true;
}

/** Stop building; what was sent to the server already is still built. */
void CancelRailPaste()
{
	if (_paste_status.state != RailPasteState::Running) return;
	EndPaste(RailPasteState::Cancelled);
}

/** Stop building without a word, as the player is about to leave the company. */
void AbortRailPaste()
{
	if (_paste_status.state != RailPasteState::Running) return;
	EndPaste(RailPasteState::Aborted);
}

DEBUG_BRIDGE_WATCH("rail_blueprint.paste", fmt::format("{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}",
		to_underlying(GetRailPasteStatus().state), _paste_status.total, _paste_status.done, _paste_status.built, _paste_status.skipped,
		_paste_status.failed, _paste_status.in_flight, _paste_status.max_in_flight, _paste_status.sent, _paste_status.steps, _paste_status.paused ? 1 : 0));

DEBUG_BRIDGE_WATCH("rail_blueprint.clipboard", fmt::format("{}|{}|{}|{}|{}|{}",
		_clipboard.width, _clipboard.height, _clipboard.CountPieces(), _clipboard_rotation, _clipboard_preset,
		_clipboard.IsEmpty() ? std::string{} : EncodeRailBlueprint(_clipboard)));

DEBUG_BRIDGE_WATCH("rail_blueprint.game_key", fmt::format("{:016x}", GetRailBlueprintGameKey()));
