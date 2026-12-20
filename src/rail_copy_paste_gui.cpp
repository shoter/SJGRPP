/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_copy_paste_gui.cpp Copy and paste of railways: reading the map, the preview and the queue of a paste, and the windows.
 *
 * Nothing here adds to the savegame, the commands or the network packets. A paste is a list of the ordinary build
 * commands (rail, signals, depot, bridge, tunnel) that this client sends one after the other, see #RailPastePump.
 */

#include "stdafx.h"
#include "rail_copy_paste.h"
#include "rail_copy_paste_func.h"
#include "bridge.h"
#include "bridge_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "debug.h"
#include "debug_bridge.h"
#include "dropdown_func.h"
#include "dropdown_type.h"
#include "economy_func.h"
#include "error.h"
#include "fileio_func.h"
#include "gfx_func.h"
#include "hotkeys.h"
#include "map_func.h"
#include "newgrf_newsignals.h"
#include "progress.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_map.h"
#include "road_map.h"
#include "settings_type.h"
#include "signal_func.h"
#include "sound_func.h"
#include "string_func.h"
#include "strings_func.h"
#include "textbuf_gui.h"
#include "tilearea_type.h"
#include "tilehighlight_func.h"
#include "track_func.h"
#include "tunnel_map.h"
#include "tunnelbridge.h"
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"
#include "core/format.hpp"
#include "core/geometry_func.hpp"
#include "core/string_consumer.hpp"
#include "network/network.h"
#include "widgets/rail_widget.h"

#include "table/strings.h"

#include <chrono>
#include <unordered_map>

#include "safeguards.h"

/** Name of the file with the presets, in the personal directory. */
static const char * const RAIL_PRESET_FILE = "rail_presets.json";

/** The preview is recomputed this often when nothing else asks for it: the map changes under it. */
static constexpr uint RAIL_PASTE_PREVIEW_REFRESH_MS = 500;

/** Which rail type a paste builds. */
enum class RailPasteRailType : uint8_t {
	AsCopied, ///< The rail type each piece was copied with.
	Toolbar,  ///< The rail type of the rail toolbar.
};

/** One build command of a paste. */
struct RailPasteOp {
	RailClipPiece piece;                    ///< What to build.
	TileIndex tile = INVALID_TILE;          ///< Where; #INVALID_TILE when it is outside the map.
	TileIndex tile2 = INVALID_TILE;         ///< The other end of a bridge or tunnel.
	RailType railtype = INVALID_RAILTYPE;   ///< The rail type to build with.
	Commands cmd = Commands::BuildRail;     ///< The command that builds it.
};

/** The preview of a paste under the pointer. */
struct RailPastePreview {
	TileIndex cursor = INVALID_TILE; ///< Tile under the pointer, #INVALID_TILE when there is no preview.
	uint fits = 0;                   ///< Pieces that can be built.
	uint present = 0;                ///< Pieces that are there already.
	uint blocked = 0;                ///< Pieces that can not be built.
	Money cost = 0;                  ///< Cost of the pieces that can be built.
	std::unordered_map<uint32_t, RailPastePreviewTile> tiles; ///< What to draw, by tile.
};

static RailClipboard _rail_clipboard;                                    ///< What was copied.
static RailPasteRailType _rail_paste_railtype = RailPasteRailType::AsCopied; ///< Which rail type a paste builds.
static RailPastePreview _rail_paste_preview;                             ///< The preview under the pointer.
static bool _rail_paste_preview_dirty = false;                           ///< The clipboard or the rail type changed.

static RailPasteQueue<RailPasteOp> _rail_paste_queue; ///< The paste that is being built.
static CompanyID _rail_paste_company = CompanyID::Invalid(); ///< The company the paste is for.
static uint32_t _rail_paste_game_id = 0;              ///< The game the paste is for.
static bool _rail_paste_networking = false;           ///< Whether the paste started in a network game.
static uint _rail_paste_stat_sent = 0;                ///< Commands sent to the server by pastes, for tests.
static uint _rail_paste_stat_max_in_flight = 0;       ///< Most commands that waited for a result at once, for tests.

static RailPresetStore _rail_presets; ///< The presets, as last read from the file.

/** The unique id of the running game: saved in the savegame, so clients of a server have the id of the server. */
static uint32_t RailPresetGameId()
{
	return _game_mode == GameMode::Normal ? _settings_game.game_creation.generation_unique_id : 0;
}

static uint32_t PackRailTypeLabel(const RailTypeLabel &label)
{
	return (static_cast<uint32_t>(label[0]) << 24) | (static_cast<uint32_t>(label[1]) << 16) | (static_cast<uint32_t>(label[2]) << 8) | label[3];
}

static RailTypeLabel UnpackRailTypeLabel(uint32_t value)
{
	const uint8_t bytes[4] = {static_cast<uint8_t>(value >> 24), static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
	return RailTypeLabel{bytes};
}

static uint32_t RailTypeToClipLabel(RailType rt)
{
	return rt < RAILTYPE_END ? PackRailTypeLabel(GetRailTypeInfo(rt)->label) : 0;
}

/* ------------------------------------------------------------------------------------------------------------ */
/* Copy                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------ */

/**
 * Read the railway of a company in an area of the map.
 * @param ta The area.
 * @param company The company.
 * @return The track, signals and depots in the area, and the bridges and tunnels with both ends in it.
 */
static RailClipboard ReadRailArea(const TileArea &ta, CompanyID company)
{
	RailClipboard clip;
	clip.w = ta.w;
	clip.h = ta.h;

	const uint base_x = TileX(ta.tile);
	const uint base_y = TileY(ta.tile);

	for (uint16_t y = 0; y < ta.h; y++) {
		for (uint16_t x = 0; x < ta.w; x++) {
			const TileIndex t = TileXY(base_x + x, base_y + y);
			if (!IsValidTile(t)) continue;

			RailClipPiece piece;
			piece.x = x;
			piece.y = y;

			switch (GetTileType(t)) {
				case TileType::Railway:
					if (!IsTileOwner(t, company)) break;
					if (IsRailDepot(t)) {
						piece.kind = RailClipKind::Depot;
						piece.dir = GetRailDepotDirection(t);
						piece.railtype_label = RailTypeToClipLabel(GetRailType(t));
						clip.pieces.push_back(piece);
						break;
					}
					if (!IsPlainRailTile(t)) break;

					for (Track track : SetTrackBitIterator(GetTrackBits(t))) {
						piece.kind = RailClipKind::Track;
						piece.track = track;
						piece.railtype_label = RailTypeToClipLabel(GetRailTypeByTrack(t, track));
						clip.pieces.push_back(piece);

						if (!HasSignalOnTrack(t, track)) continue;
						RailClipPiece signal = piece;
						signal.kind = RailClipKind::Signal;
						signal.sigtype = GetSignalType(t, track);
						signal.sigvar = GetSignalVariant(t, track);
						signal.sigstyle = GetSignalStyle(t, track);
						auto [a, b] = RailClipTrackSides(track);
						for (DiagDirection side : {a, b}) {
							if (HasSignalOnTrackdir(t, TrackExitdirToTrackdir(track, side))) SetBit(signal.sigdirs, to_underlying(side));
						}
						if (signal.sigdirs != 0) clip.pieces.push_back(signal);
					}
					break;

				case TileType::Road:
					/* The rail of a level crossing is copied as plain track; the road is not. */
					if (!IsLevelCrossing(t) || !IsTileOwner(t, company)) break;
					piece.kind = RailClipKind::Track;
					piece.track = GetCrossingRailTrack(t);
					piece.railtype_label = RailTypeToClipLabel(GetTileRailType(t));
					clip.pieces.push_back(piece);
					break;

				case TileType::TunnelBridge: {
					if (GetTunnelBridgeTransportType(t) != TransportType::Rail || !IsTileOwner(t, company)) break;
					const TileIndex other = GetOtherTunnelBridgeEnd(t);
					/* Once per bridge or tunnel, and only when both ends were selected. */
					if (other < t || !ta.Contains(other)) break;
					piece.kind = IsBridge(t) ? RailClipKind::Bridge : RailClipKind::Tunnel;
					piece.x2 = static_cast<uint16_t>(TileX(other) - base_x);
					piece.y2 = static_cast<uint16_t>(TileY(other) - base_y);
					piece.railtype_label = RailTypeToClipLabel(GetTileRailType(t));
					if (IsBridge(t)) piece.bridge_type = static_cast<uint8_t>(GetBridgeType(t));
					clip.pieces.push_back(piece);
					break;
				}

				default:
					break;
			}
		}
	}

	RailClipSort(clip);
	return clip;
}

/**
 * Copy the railway of the local company in an area to the clipboard.
 * @param start One corner of the area.
 * @param end The opposite corner.
 * @return True if something was copied.
 */
bool RailCopyArea(TileIndex start, TileIndex end)
{
	if (!Company::IsValidID(_local_company)) return false;

	const TileArea ta(start, end);
	if (ta.w > RAIL_CLIP_MAX_SIDE || ta.h > RAIL_CLIP_MAX_SIDE) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_RAIL_COPY_CAN_T_COPY), GetEncodedString(STR_ERROR_RAIL_COPY_TOO_LARGE, RAIL_CLIP_MAX_SIDE), WarningLevel::Info);
		return false;
	}

	RailClipboard clip = ReadRailArea(ta, _local_company);
	if (clip.IsEmpty()) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_RAIL_COPY_CAN_T_COPY), GetEncodedString(STR_ERROR_RAIL_COPY_NOTHING), WarningLevel::Info);
		return false;
	}

	_rail_clipboard = std::move(clip);
	_rail_paste_preview_dirty = true;
	SetWindowDirty(WindowClass::RailPaste, 0);
	InvalidateWindowData(WindowClass::RailPresets, 0);
	return true;
}

/* ------------------------------------------------------------------------------------------------------------ */
/* Paste: the build commands                                                                                    */
/* ------------------------------------------------------------------------------------------------------------ */

/**
 * Work out where and how the pieces of the clipboard are built.
 * @param clip The clipboard.
 * @param cursor The tile under the pointer: the middle of the area.
 * @param mode Which rail type to build.
 * @return The build commands, in the order of building.
 */
static std::vector<RailPasteOp> ResolvePaste(const RailClipboard &clip, TileIndex cursor, RailPasteRailType mode)
{
	std::vector<RailPasteOp> ops;
	if (cursor == INVALID_TILE) return ops;
	ops.reserve(clip.pieces.size());

	const int origin_x = static_cast<int>(TileX(cursor)) - clip.w / 2;
	const int origin_y = static_cast<int>(TileY(cursor)) - clip.h / 2;
	auto tile_at = [&](uint16_t x, uint16_t y) -> TileIndex {
		const int tx = origin_x + x;
		const int ty = origin_y + y;
		if (tx < 0 || ty < 0 || tx >= static_cast<int>(Map::SizeX()) || ty >= static_cast<int>(Map::SizeY())) return INVALID_TILE;
		const TileIndex t = TileXY(tx, ty);
		return IsValidTile(t) ? t : INVALID_TILE;
	};

	const RailType toolbar_type = GetRailToolbarRailType();

	for (const RailClipPiece &piece : clip.pieces) {
		RailPasteOp &op = ops.emplace_back();
		op.piece = piece;
		op.tile = tile_at(piece.x, piece.y);

		op.railtype = toolbar_type;
		if (mode == RailPasteRailType::AsCopied) {
			/* A preset of another game can have a rail type this game does not know. */
			const RailType copied = GetRailTypeByLabel(UnpackRailTypeLabel(piece.railtype_label));
			if (copied != INVALID_RAILTYPE) op.railtype = copied;
		}

		switch (piece.kind) {
			case RailClipKind::Bridge:
				op.cmd = Commands::BuildBridge;
				op.tile2 = tile_at(piece.x2, piece.y2);
				break;

			case RailClipKind::Tunnel:
				op.cmd = Commands::BuildTunnel;
				op.tile2 = tile_at(piece.x2, piece.y2);
				break;

			case RailClipKind::Track: op.cmd = Commands::BuildRail; break;
			case RailClipKind::Depot: op.cmd = Commands::BuildRailDepot; break;
			case RailClipKind::Signal: op.cmd = Commands::BuildSignal; break;
			default: NOT_REACHED();
		}
		if ((piece.kind == RailClipKind::Bridge || piece.kind == RailClipKind::Tunnel) && op.tile2 == INVALID_TILE) op.tile = INVALID_TILE;
	}
	return ops;
}

/**
 * Test a build command, or send it.
 * @tparam Tcmd The command.
 * @param post Send the command; otherwise only test it.
 * @param tile Tile of the command.
 * @param args Values of the command.
 * @return The result of the test; of a sent command only whether it was sent (or, in single player, succeeded).
 */
template <Commands Tcmd, typename... Targs>
static CommandCost TestOrPost(bool post, TileIndex tile, Targs... args)
{
	if (!post) return Command<Tcmd>::Do(CommandFlagsToDCFlags(GetCommandFlags<Tcmd>()), tile, args...);

	/* No error message: a paste reports its failures as one number. No estimate: Shift must not turn a paste into one. */
	const bool ok = DoCommandP<Tcmd>(tile, CmdPayload<Tcmd>::Make(args...), static_cast<StringID>(0), CommandCallback::None, 0, DCIF_NO_ESTIMATE);
	return ok ? CommandCost() : CMD_ERROR;
}

/** Whether a test failed for no other reason than the money of the company: the cost is still in the result then. */
static bool OnlyLacksMoney(const CommandCost &result)
{
	return result.Failed() && result.GetErrorMessage() == STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY;
}

/**
 * Test one build command of a paste, or send it. These are the commands of the rail toolbar, with the same values.
 * @param op The build command. The type of a bridge is changed when the copied type can not be built here but another can.
 * @param post Send the command; otherwise only test it.
 * @return The result, see #TestOrPost.
 */
static CommandCost RunPasteOp(RailPasteOp &op, bool post)
{
	if (op.tile == INVALID_TILE || op.railtype == INVALID_RAILTYPE) return CMD_ERROR;
	const RailClipPiece &piece = op.piece;

	switch (piece.kind) {
		case RailClipKind::Track:
			return TestOrPost<Commands::BuildRail>(post, op.tile, op.railtype, piece.track, BuildRailTrackFlags::None);

		case RailClipKind::Depot:
			return TestOrPost<Commands::BuildRailDepot>(post, op.tile, op.railtype, piece.dir);

		case RailClipKind::Bridge: {
			auto run = [&](BridgeType type, bool do_post) {
				return TestOrPost<Commands::BuildBridge>(do_post, op.tile2, op.tile, TransportType::Rail, type, static_cast<uint8_t>(op.railtype), BuildBridgeFlags::None);
			};
			if (post) return run(piece.bridge_type, true);

			CommandCost result = run(piece.bridge_type, false);
			if (result.Succeeded() || result.GetErrorMessage() == STR_ERROR_ALREADY_BUILT || OnlyLacksMoney(result)) return result;

			/* The copied type is too short, too long or not invented here: take the fastest type that can be built. */
			std::optional<BridgeType> best;
			CommandCost best_result = result;
			for (BridgeType type = 0; type < MAX_BRIDGES; type++) {
				if (type == piece.bridge_type) continue;
				CommandCost other = run(type, false);
				if (other.Failed() && !OnlyLacksMoney(other)) continue;
				if (best.has_value() && GetBridgeSpec(type)->speed <= GetBridgeSpec(*best)->speed) continue;
				best = type;
				best_result = other;
			}
			if (best.has_value()) op.piece.bridge_type = static_cast<uint8_t>(*best);
			return best_result;
		}

		case RailClipKind::Tunnel: {
			if (post) return TestOrPost<Commands::BuildTunnel>(true, op.tile, TransportType::Rail, static_cast<uint8_t>(op.railtype));

			_build_tunnel_endtile = INVALID_TILE;
			CommandCost result = TestOrPost<Commands::BuildTunnel>(false, op.tile, TransportType::Rail, static_cast<uint8_t>(op.railtype));
			/* The hill decides where a tunnel comes out: it must be where the copied one did. */
			if ((result.Succeeded() || OnlyLacksMoney(result)) && _build_tunnel_endtile != op.tile2) return CommandCost(STR_ERROR_CAN_T_BUILD_TUNNEL_HERE);
			return result;
		}

		case RailClipKind::Signal: {
			uint8_t signals = 0;
			for (DiagDirection side = DiagDirection::Begin; side < DiagDirection::End; side++) {
				if (!HasBit(piece.sigdirs, to_underlying(side))) continue;
				const Trackdir td = TrackExitdirToTrackdir(piece.track, side);
				if (td != INVALID_TRACKDIR) signals |= SignalAlongTrackdir(td);
			}
			if (signals == 0) return CMD_ERROR;

			/* A preset of another game can have a signal style this game does not have. */
			uint8_t style = piece.sigstyle;
			if (style > _num_new_signal_styles || !HasBit(_enabled_new_signal_styles_mask, style)) style = 0;

			/* With the present signals given, the command sets type, variant and directions in one go. */
			return TestOrPost<Commands::BuildSignal>(post, op.tile, piece.track, piece.sigtype, piece.sigvar, style,
					static_cast<uint8_t>(1), BuildSignalFlags::None, SCG_CURRENT_GROUP, static_cast<uint8_t>(0), signals);
		}

		default: NOT_REACHED();
	}
}

/** What the result of a build command means for the piece. */
static RailPasteOutcome OutcomeOf(const CommandCost &result, Commands cmd)
{
	if (result.Succeeded()) {
		/* Building what is there already succeeds for some commands (a depot), and is free then. A signal is free to turn. */
		return result.GetCost() == 0 && cmd != Commands::BuildSignal ? RailPasteOutcome::Present : RailPasteOutcome::Built;
	}
	return result.GetErrorMessage() == STR_ERROR_ALREADY_BUILT ? RailPasteOutcome::Present : RailPasteOutcome::Failed;
}

/**
 * Build one piece of the paste.
 * @param op The build command.
 * @return What became of it; #RailPasteOutcome::Sent when the server has to execute it first.
 */
static RailPasteOutcome IssuePasteOp(RailPasteOp &op)
{
	/* Test first: what can not be built is never sent to the server. */
	const CommandCost test = RunPasteOp(op, false);
	if (const RailPasteOutcome outcome = OutcomeOf(test, op.cmd); outcome != RailPasteOutcome::Built) return outcome;

	/* This fails when the company can not pay for it. */
	if (RunPasteOp(op, true).Failed()) return RailPasteOutcome::Failed;

	if (!_networking) return RailPasteOutcome::Built;
	_rail_paste_stat_sent++;
	return RailPasteOutcome::Sent;
}

/* ------------------------------------------------------------------------------------------------------------ */
/* Paste: the queue                                                                                             */
/* ------------------------------------------------------------------------------------------------------------ */

static uint64_t RailPasteClockMs()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** Tell the player what became of a paste when the paste window is not there to show it. */
static void ShowRailPasteSummary()
{
	if (FindWindowById(WindowClass::RailPaste, 0) != nullptr) return;
	const RailPasteCounters &c = _rail_paste_queue.GetCounters();
	ShowErrorMessage(GetEncodedString(STR_RAIL_PASTE_FINISHED), GetEncodedString(STR_RAIL_PASTE_FINISHED_DETAIL, c.built, c.present, c.failed + c.cancelled), WarningLevel::Info);
}

/**
 * Paste the clipboard with the given tile in the middle: its pieces join the queue.
 * @param tile The tile under the pointer.
 */
void RailPasteAt(TileIndex tile)
{
	if (_rail_clipboard.IsEmpty() || !Company::IsValidID(_local_company) || _game_mode != GameMode::Normal) return;

	std::vector<RailPasteOp> ops = ResolvePaste(_rail_clipboard, tile, _rail_paste_railtype);
	if (ops.empty()) return;

	_rail_paste_company = _local_company;
	_rail_paste_game_id = RailPresetGameId();
	_rail_paste_networking = _networking;
	_rail_paste_queue.Start(std::move(ops));
	SetWindowDirty(WindowClass::RailPaste, 0);
}

/** Stop the paste: the pieces that were not sent yet are dropped. */
static void RailPasteCancel()
{
	if (!_rail_paste_queue.IsRunning()) return;
	_rail_paste_queue.Cancel();
	_rail_paste_queue.TakeFinished();
	SetWindowDirty(WindowClass::RailPaste, 0);
}

/** The game the paste was for is gone: forget the paste. */
void RailPasteReset()
{
	_rail_paste_queue.Reset();
	_rail_paste_company = CompanyID::Invalid();
}

/**
 * Called every frame: sends the next commands of the paste.
 *
 * In a network game one command is on its way at a time: the next one goes when the server has executed the one
 * before and sent it back. A server takes #NetworkSettings::commands_per_frame commands of a client per frame
 * (2 by default) and drops a client with #NetworkSettings::max_commands_in_queue commands waiting (16 by default);
 * with one command at a time a paste never has more than one command waiting there, whatever the server's settings are.
 * Nothing is sent in a frame in which the player already sent a command, so building by hand keeps priority.
 */
void RailPastePump()
{
	if (!_rail_paste_queue.IsRunning()) return;

	/* The paste belongs to one company in one game. */
	if (_game_mode != GameMode::Normal || !Company::IsValidID(_local_company) || _local_company != _rail_paste_company ||
			RailPresetGameId() != _rail_paste_game_id || _networking != _rail_paste_networking) {
		RailPasteReset();
		SetWindowDirty(WindowClass::RailPaste, 0);
		return;
	}
	if (HasModalProgress()) return;

	const bool blocked = (_pause_mode.Any() && !IsCommandAllowedWhilePaused(Commands::BuildRail)) ||
			(_networking && !_network_server && _network_client_commands_sent != 0);

	const RailPasteCounters before = _rail_paste_queue.GetCounters();
	_rail_paste_queue.Pump(RailPastePacingFor(_networking), RailPasteClockMs(), blocked, IssuePasteOp);
	_rail_paste_stat_max_in_flight = std::max<uint>(_rail_paste_stat_max_in_flight, static_cast<uint>(_rail_paste_queue.NumInFlight()));

	if (before != _rail_paste_queue.GetCounters()) SetWindowDirty(WindowClass::RailPaste, 0);
	if (_rail_paste_queue.TakeFinished()) {
		_rail_paste_preview_dirty = true;
		ShowRailPasteSummary();
	}
}

/**
 * A command of the local player was executed. In a network game this is how a paste learns that the server
 * executed its command; nothing is added to the command for it.
 * @param cmd The command.
 * @param tile The tile of the command.
 * @param result Its result.
 */
void RailPasteOnCommandResult(Commands cmd, TileIndex tile, const CommandCost &result)
{
	if (_rail_paste_queue.NumInFlight() == 0) return;

	auto match = [&](const RailPasteOp &op) {
		/* The tile of the bridge command is the far end. */
		return op.cmd == cmd && (cmd == Commands::BuildBridge ? op.tile2 : op.tile) == tile;
	};
	if (!_rail_paste_queue.OnResult(match, OutcomeOf(result, cmd))) return;

	SetWindowDirty(WindowClass::RailPaste, 0);
	if (_rail_paste_queue.TakeFinished()) {
		_rail_paste_preview_dirty = true;
		ShowRailPasteSummary();
	}
}

/* ------------------------------------------------------------------------------------------------------------ */
/* Paste: the preview                                                                                           */
/* ------------------------------------------------------------------------------------------------------------ */

bool IsRailPastePreviewActive()
{
	return _rail_paste_preview.cursor != INVALID_TILE;
}

const RailPastePreviewTile *GetRailPastePreviewTile(TileIndex tile)
{
	if (_rail_paste_preview.tiles.empty()) return nullptr;
	auto it = _rail_paste_preview.tiles.find(tile.base());
	return it == _rail_paste_preview.tiles.end() ? nullptr : &it->second;
}

static void MarkRailPastePreviewDirty()
{
	for (const auto &[tile, mark] : _rail_paste_preview.tiles) MarkTileDirtyByTile(TileIndex{tile});
	if (_rail_paste_preview.cursor != INVALID_TILE) MarkTileDirtyByTile(_rail_paste_preview.cursor);
}

static void ClearRailPastePreview()
{
	if (_rail_paste_preview.cursor == INVALID_TILE) return;
	MarkRailPastePreviewDirty();
	_rail_paste_preview = {};
}

/**
 * Work out the preview of a paste: every piece is tested with the command that would build it.
 * @param cursor The tile under the pointer, #INVALID_TILE for no preview.
 */
static void UpdateRailPastePreview(TileIndex cursor)
{
	MarkRailPastePreviewDirty();
	_rail_paste_preview = {};
	_rail_paste_preview_dirty = false;
	if (cursor == INVALID_TILE || _rail_clipboard.IsEmpty() || !Company::IsValidID(_local_company)) return;

	RailPastePreview &preview = _rail_paste_preview;
	preview.cursor = cursor;

	using Square = RailPastePreviewTile::Square;
	auto mark_square = [&](TileIndex tile, bool fits) {
		RailPastePreviewTile &mark = preview.tiles[tile.base()];
		if (!fits) {
			mark.square = Square::Blocked;
		} else if (mark.square == Square::None) {
			mark.square = Square::Fits;
		}
	};

	/* What became of the track a signal stands on: 0 can be built, 1 is there, 2 can not be built. */
	std::unordered_map<uint64_t, uint8_t> track_state;
	auto track_key = [](TileIndex tile, Track track) { return (static_cast<uint64_t>(tile.base()) << 8) | track; };

	std::vector<RailPasteOp> ops = ResolvePaste(_rail_clipboard, cursor, _rail_paste_railtype);
	for (RailPasteOp &op : ops) {
		const RailClipPiece &piece = op.piece;
		CommandCost result = CMD_ERROR;
		bool assumed = false;

		if (piece.kind == RailClipKind::Signal && op.tile != INVALID_TILE) {
			auto state = track_state.find(track_key(op.tile, piece.track));
			if (state != track_state.end() && state->second == 0) {
				/* The track is not there yet, so the signal can not be tested: it is taken to fit when its track does. */
				assumed = true;
				result = CommandCost(ExpensesType::Construction, _price[Price::BuildSignals]);
			} else if (state == track_state.end() || state->second == 1) {
				result = RunPasteOp(op, false);
				if (OnlyLacksMoney(result)) result = CommandCost(ExpensesType::Construction, result.GetCost());
			}
		} else {
			result = RunPasteOp(op, false);
			/* The preview tells what fits on the land: a piece the company can not pay for fits, and adds to the cost. */
			if (OnlyLacksMoney(result)) result = CommandCost(ExpensesType::Construction, result.GetCost());
			if (piece.kind == RailClipKind::Track && result.Succeeded() && result.GetCost() != 0 && op.tile != INVALID_TILE) {
				/* A second piece of track on a tile: the first one pays for clearing the land, this one for its rail only. */
				auto mark = preview.tiles.find(op.tile.base());
				if (mark != preview.tiles.end() && mark->second.fits != TRACK_BIT_NONE && !IsTileType(op.tile, TileType::Railway)) {
					result = CommandCost(ExpensesType::Construction, RailBuildCost(op.railtype));
				}
			}
		}

		const RailPasteOutcome outcome = OutcomeOf(result, op.cmd);
		switch (outcome) {
			case RailPasteOutcome::Built:
				preview.fits++;
				preview.cost += result.GetCost();
				break;

			case RailPasteOutcome::Present: preview.present++; break;
			default: preview.blocked++; break;
		}
		const bool fits = outcome != RailPasteOutcome::Failed;
		if (op.tile == INVALID_TILE) continue;

		switch (piece.kind) {
			case RailClipKind::Track: {
				RailPastePreviewTile &mark = preview.tiles[op.tile.base()];
				(fits ? mark.fits : mark.blocked) |= TrackToTrackBits(piece.track);
				track_state[track_key(op.tile, piece.track)] = outcome == RailPasteOutcome::Built ? 0 : (outcome == RailPasteOutcome::Present ? 1 : 2);
				break;
			}

			case RailClipKind::Signal:
				/* A signal that fits needs no mark of its own: its track shows. */
				if (!fits && !assumed) mark_square(op.tile, false);
				break;

			case RailClipKind::Depot:
				mark_square(op.tile, fits);
				break;

			case RailClipKind::Tunnel:
				mark_square(op.tile, fits);
				mark_square(op.tile2, fits);
				break;

			case RailClipKind::Bridge: {
				/* Both ramps and all the tiles under the bridge. */
				const TileIndexDiff step = TileOffsByDiagDir(DiagdirBetweenTiles(op.tile, op.tile2));
				for (TileIndex t = op.tile; ; t += step) {
					mark_square(t, fits);
					if (t == op.tile2) break;
				}
				break;
			}

			default: NOT_REACHED();
		}
	}

	MarkRailPastePreviewDirty();
}

/* ------------------------------------------------------------------------------------------------------------ */
/* Presets: the file                                                                                            */
/* ------------------------------------------------------------------------------------------------------------ */

static std::string RailPresetFilePath()
{
	return _personal_dir + RAIL_PRESET_FILE;
}

/** Read the presets from their file in the personal directory. Without a file there are no presets. */
static void LoadRailPresets()
{
	_rail_presets = {};
	auto file = FileHandle::Open(RailPresetFilePath(), "rb");
	if (!file.has_value()) return;

	std::string text;
	char buffer[4096];
	size_t read;
	while ((read = fread(buffer, 1, sizeof(buffer), *file)) > 0) text.append(buffer, read);

	if (!RailPresetStoreFromJson(text, _rail_presets)) {
		Debug(misc, 0, "Railway presets: {} is {}", RailPresetFilePath(), _rail_presets.read_only ? "of a newer version of the game" : "not a file with presets");
		/* Never write over a file that could not be read: it is not ours to lose. */
		_rail_presets.read_only = true;
	}
}

/**
 * Write the presets to their file in the personal directory.
 * @return False when the file could not be written.
 */
static bool SaveRailPresets()
{
	if (_rail_presets.read_only) return false;
	auto file = FileHandle::Open(RailPresetFilePath(), "wb");
	if (!file.has_value()) return false;

	const std::string text = RailPresetStoreToJson(_rail_presets);
	return fwrite(text.data(), 1, text.size(), *file) == text.size();
}

/* ------------------------------------------------------------------------------------------------------------ */
/* The paste window                                                                                             */
/* ------------------------------------------------------------------------------------------------------------ */

/** The window of the paste tool: rotate and mirror, the rail type, the cost here and the progress of the paste. */
struct RailPasteWindow : public PickerWindowBase {
	uint refresh_ms = 0; ///< Time since the preview was last worked out.

	RailPasteWindow(WindowDesc &desc, Window *parent) : PickerWindowBase(desc, parent)
	{
		this->InitNested(0);
		this->UpdateButtons();
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		ClearRailPastePreview();
		this->PickerWindowBase::Close();
	}

	/** The tile under the pointer, when the paste tool is what the pointer is used for. */
	TileIndex GetCursorTile() const
	{
		if (_thd.GetCallbackWnd() != this->parent) return INVALID_TILE;
		if ((_thd.drawstyle & HT_DRAG_MASK) != HT_RECT) return INVALID_TILE;
		return TileVirtXY(_thd.pos.x, _thd.pos.y);
	}

	void UpdateButtons()
	{
		const bool empty = _rail_clipboard.IsEmpty();
		bool changed = false;
		for (WidgetID widget : {WID_RPT_ROTATE_LEFT, WID_RPT_ROTATE_RIGHT, WID_RPT_MIRROR_X, WID_RPT_MIRROR_Y}) {
			if (this->IsWidgetDisabled(widget) != empty) {
				this->SetWidgetDisabledState(widget, empty);
				changed = true;
			}
		}
		const bool idle = !_rail_paste_queue.IsRunning();
		if (this->IsWidgetDisabled(WID_RPT_CANCEL) != idle) {
			this->SetWidgetDisabledState(WID_RPT_CANCEL, idle);
			changed = true;
		}
		if (changed) this->SetDirty();
	}

	void OnRealtimeTick(uint delta_ms) override
	{
		this->UpdateButtons();

		/* The preview is worked out anew only when the pointer is on another tile or the clipboard changed,
		 * and now and then because the map changes: track gets built, also by this very paste. */
		const TileIndex cursor = this->GetCursorTile();
		this->refresh_ms += delta_ms;
		if (cursor == _rail_paste_preview.cursor && !_rail_paste_preview_dirty && (cursor == INVALID_TILE || this->refresh_ms < RAIL_PASTE_PREVIEW_REFRESH_MS)) return;

		this->refresh_ms = 0;
		UpdateRailPastePreview(cursor);
		this->SetWidgetDirty(WID_RPT_INFO);
	}

	void Transform(RailClipTransform transform)
	{
		if (_rail_clipboard.IsEmpty()) return;
		RailClipApplyTransform(_rail_clipboard, transform);
		_rail_paste_preview_dirty = true;
		SndClickBeep();
		this->SetDirty();
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_RPT_ROTATE_LEFT: this->Transform(RailClipTransform::RotateLeft); break;
			case WID_RPT_ROTATE_RIGHT: this->Transform(RailClipTransform::RotateRight); break;
			case WID_RPT_MIRROR_X: this->Transform(RailClipTransform::MirrorX); break;
			case WID_RPT_MIRROR_Y: this->Transform(RailClipTransform::MirrorY); break;

			case WID_RPT_RAILTYPE: {
				DropDownList list;
				list.push_back(MakeDropDownListStringItem(STR_RAIL_PASTE_RAILTYPE_AS_COPIED, to_underlying(RailPasteRailType::AsCopied)));
				list.push_back(MakeDropDownListStringItem(GetString(STR_RAIL_PASTE_RAILTYPE_TOOLBAR, GetRailTypeInfo(GetRailToolbarRailType())->strings.name), to_underlying(RailPasteRailType::Toolbar)));
				ShowDropDownList(this, std::move(list), to_underlying(_rail_paste_railtype), widget);
				break;
			}

			case WID_RPT_CANCEL:
				RailPasteCancel();
				SndClickBeep();
				this->UpdateButtons();
				break;

			case WID_RPT_PRESETS:
				ShowRailPresetsWindow();
				break;
		}
	}

	void OnDropdownSelect(WidgetID widget, int index, int) override
	{
		if (widget != WID_RPT_RAILTYPE) return;
		_rail_paste_railtype = static_cast<RailPasteRailType>(index);
		_rail_paste_preview_dirty = true;
		this->SetDirty();
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_RPT_RAILTYPE) {
			if (_rail_paste_railtype == RailPasteRailType::AsCopied) return GetString(STR_RAIL_PASTE_RAILTYPE_AS_COPIED);
			return GetString(STR_RAIL_PASTE_RAILTYPE_TOOLBAR, GetRailTypeInfo(GetRailToolbarRailType())->strings.name);
		}
		return this->Window::GetWidgetString(widget, stringid);
	}

	/** The three lines of the information panel. */
	std::array<std::string, 3> GetInfoLines() const
	{
		std::array<std::string, 3> lines;
		if (_rail_clipboard.IsEmpty()) {
			lines[0] = GetString(STR_RAIL_PASTE_CLIPBOARD_EMPTY);
			return lines;
		}
		lines[0] = GetString(STR_RAIL_PASTE_CLIPBOARD, _rail_clipboard.w, _rail_clipboard.h, _rail_clipboard.pieces.size());

		const RailPastePreview &preview = _rail_paste_preview;
		if (preview.cursor == INVALID_TILE) {
			lines[1] = GetString(STR_RAIL_PASTE_COST_NONE);
			lines[2] = GetString(STR_RAIL_PASTE_POINT_AT_MAP);
			return lines;
		}

		const bool too_expensive = preview.cost > GetAvailableMoney(_local_company);
		lines[1] = GetString(too_expensive ? STR_RAIL_PASTE_COST_TOO_HIGH : STR_RAIL_PASTE_COST, preview.cost);
		if (preview.blocked == 0) {
			lines[2] = GetString(STR_RAIL_PASTE_FITS_ALL, _rail_clipboard.pieces.size());
		} else {
			lines[2] = GetString(STR_RAIL_PASTE_BLOCKED, preview.blocked, _rail_clipboard.pieces.size());
		}
		return lines;
	}

	/** The text in the progress bar. */
	std::string GetProgressText() const
	{
		const RailPasteCounters &c = _rail_paste_queue.GetCounters();
		if (_rail_paste_queue.IsRunning()) return GetString(STR_RAIL_PASTE_PROGRESS, c.Done(), c.total, c.failed);
		if (c.total == 0) return {};
		if (c.cancelled != 0) return GetString(STR_RAIL_PASTE_SUMMARY_CANCELLED, c.built, c.present, c.failed, c.cancelled);
		return GetString(STR_RAIL_PASTE_SUMMARY, c.built, c.present, c.failed);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RPT_INFO: {
				/* Room for the longest lines with large numbers. */
				uint width = GetStringBoundingBox(GetString(STR_RAIL_PASTE_CLIPBOARD, RAIL_CLIP_MAX_SIDE, RAIL_CLIP_MAX_SIDE, 99999)).width;
				width = std::max(width, GetStringBoundingBox(GetString(STR_RAIL_PASTE_BLOCKED, 99999, 99999)).width);
				width = std::max(width, GetStringBoundingBox(GetString(STR_RAIL_PASTE_COST_TOO_HIGH, static_cast<Money>(99999999))).width);
				width = std::max(width, GetStringBoundingBox(STR_RAIL_PASTE_POINT_AT_MAP).width);
				size.width = std::max(size.width, width + padding.width);
				size.height = 3 * GetCharacterHeight(FontSize::Normal) + 2 * WidgetDimensions::scaled.vsep_normal + padding.height;
				break;
			}

			case WID_RPT_PROGRESS: {
				uint width = GetStringBoundingBox(GetString(STR_RAIL_PASTE_SUMMARY_CANCELLED, 9999, 9999, 9999, 9999)).width;
				size.width = std::max(size.width, width + padding.width);
				size.height = GetCharacterHeight(FontSize::Normal) + padding.height;
				break;
			}

			case WID_RPT_RAILTYPE: {
				Dimension d = GetStringBoundingBox(STR_RAIL_PASTE_RAILTYPE_AS_COPIED);
				d.width += padding.width;
				d.height += padding.height;
				size = maxdim(size, d);
				break;
			}
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_RPT_INFO: {
				Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
				const int line_height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_normal;
				for (const std::string &line : this->GetInfoLines()) {
					if (!line.empty()) DrawString(ir.left, ir.right, ir.top, line, TextColour::Black);
					ir.top += line_height;
				}
				break;
			}

			case WID_RPT_PROGRESS: {
				const RailPasteCounters &c = _rail_paste_queue.GetCounters();
				DrawFrameRect(r, Colours::Grey, {FrameFlag::Lowered, FrameFlag::Darkened});
				Rect ir = r.Shrink(WidgetDimensions::scaled.bevel);
				if (_rail_paste_queue.IsRunning() && c.total != 0) {
					Rect bar = ir.WithWidth(static_cast<int>(static_cast<uint64_t>(ir.Width()) * c.Done() / c.total), _current_text_dir == TD_RTL);
					if (bar.Width() > 0) GfxFillRect(bar, PC_GREEN);
				}
				const std::string text = this->GetProgressText();
				if (!text.empty()) DrawString(ir.left, ir.right, CentreBounds(ir.top, ir.bottom, GetCharacterHeight(FontSize::Normal)), text, TextColour::White, AlignmentH::Centre);
				break;
			}
		}
	}

	/** State of the window for the debug bridge: the lines of the panel and the text of the progress bar, separated by '|'. */
	std::string Dump() const
	{
		format_buffer buf;
		for (const std::string &line : this->GetInfoLines()) buf.format("{}|", line);
		buf.format("{}", this->GetProgressText());
		return buf.to_string();
	}

	static inline HotkeyList hotkeys{"railpaste", {
		Hotkey(WKC_COMMA, "rotate_left", WID_RPT_ROTATE_LEFT),
		Hotkey(WKC_PERIOD, "rotate_right", WID_RPT_ROTATE_RIGHT),
		Hotkey('M', "mirror_x", WID_RPT_MIRROR_X),
		Hotkey('N', "mirror_y", WID_RPT_MIRROR_Y),
		Hotkey(0, "cancel", WID_RPT_CANCEL),
		Hotkey(0, "presets", WID_RPT_PRESETS),
	}};
};

/** Widget definition of the paste window. */
static constexpr std::initializer_list<NWidgetPart> _nested_rail_paste_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RAIL_PASTE_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen),
		NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(WidgetDimensions::unscaled.picker),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RPT_ROTATE_LEFT), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_ROTATE_LEFT, STR_RAIL_PASTE_ROTATE_LEFT_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RPT_ROTATE_RIGHT), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_ROTATE_RIGHT, STR_RAIL_PASTE_ROTATE_RIGHT_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RPT_MIRROR_X), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_MIRROR_X, STR_RAIL_PASTE_MIRROR_X_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RPT_MIRROR_Y), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_MIRROR_Y, STR_RAIL_PASTE_MIRROR_Y_TOOLTIP),
			EndContainer(),
			NWidget(WWT_DROPDOWN, Colours::Grey, WID_RPT_RAILTYPE), SetFill(1, 0), SetToolTip(STR_RAIL_PASTE_RAILTYPE_TOOLTIP),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_RPT_INFO), SetFill(1, 0), SetToolTip(STR_RAIL_PASTE_INFO_TOOLTIP),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_RPT_PROGRESS), SetFill(1, 0), SetPadding(WidgetDimensions::unscaled.framerect), SetToolTip(STR_RAIL_PASTE_PROGRESS_TOOLTIP),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RPT_CANCEL), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_CANCEL, STR_RAIL_PASTE_CANCEL_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RPT_PRESETS), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_PRESETS, STR_RAIL_PASTE_PRESETS_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
};

/** Window definition of the paste window. */
static WindowDesc _rail_paste_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, nullptr, 0, 0,
	WindowClass::RailPaste, WindowClass::BuildToolbar,
	WindowDefaultFlag::Construction,
	_nested_rail_paste_widgets,
	&RailPasteWindow::hotkeys
);

/**
 * Open the window of the paste tool.
 * @param parent The rail toolbar.
 */
void ShowRailPasteWindow(Window *parent)
{
	CloseWindowById(WindowClass::RailPaste, 0);
	new RailPasteWindow(_rail_paste_desc, parent);
}

/* ------------------------------------------------------------------------------------------------------------ */
/* The presets window                                                                                           */
/* ------------------------------------------------------------------------------------------------------------ */

/** The window with the presets: named copies of the clipboard, kept in a file of the player. */
struct RailPresetsWindow : public Window {
	std::vector<size_t> visible;      ///< The presets this game shows, as indices of the store.
	int selected = -1;                ///< Selected line, -1 for none.
	RailPresetScope save_scope = RailPresetScope::Global; ///< Scope of the preset the name is asked for.
	Scrollbar *vscroll = nullptr;
	int line_height = 0;

	RailPresetsWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_RPP_SCROLLBAR);
		this->FinishInitNested(window_number);
		/* Another game running from the same directory may have written the file. */
		LoadRailPresets();
		this->Rebuild();
	}

	void OnInit() override
	{
		this->line_height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.matrix.Vertical();
	}

	const RailPreset *GetSelected() const
	{
		if (this->selected < 0 || static_cast<size_t>(this->selected) >= this->visible.size()) return nullptr;
		return &_rail_presets.presets[this->visible[this->selected]];
	}

	void Rebuild()
	{
		this->visible = _rail_presets.Visible(RailPresetGameId());
		if (static_cast<size_t>(std::max(this->selected, 0)) >= this->visible.size()) this->selected = -1;
		this->vscroll->SetCount(this->visible.size());

		const bool no_selection = this->GetSelected() == nullptr;
		const bool no_clipboard = _rail_clipboard.IsEmpty();
		this->SetWidgetDisabledState(WID_RPP_LOAD, no_selection);
		this->SetWidgetDisabledState(WID_RPP_DELETE, no_selection || _rail_presets.read_only);
		this->SetWidgetDisabledState(WID_RPP_SAVE_GLOBAL, no_clipboard || _rail_presets.read_only);
		this->SetWidgetDisabledState(WID_RPP_SAVE_GAME, no_clipboard || _rail_presets.read_only || RailPresetGameId() == 0);
		this->SetDirty();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget != WID_RPP_LIST) return;
		resize.height = this->line_height;
		size.height = 8 * this->line_height + WidgetDimensions::scaled.framerect.Vertical();
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_RPP_LIST, WidgetDimensions::scaled.framerect.Vertical());
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_RPP_LIST) return;

		Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		if (this->visible.empty()) {
			DrawString(ir.left, ir.right, ir.top + WidgetDimensions::scaled.matrix.top, _rail_presets.read_only ? STR_RAIL_PRESETS_UNREADABLE : STR_RAIL_PRESETS_NONE, TextColour::Black);
			return;
		}

		const bool rtl = _current_text_dir == TD_RTL;
		const int scope_width = std::max(GetStringBoundingBox(STR_RAIL_PRESETS_SCOPE_GLOBAL).width, GetStringBoundingBox(STR_RAIL_PRESETS_SCOPE_GAME).width);
		const int size_width = GetStringBoundingBox(GetString(STR_RAIL_PRESETS_SIZE, RAIL_CLIP_MAX_SIDE, RAIL_CLIP_MAX_SIDE, 9999)).width;

		auto [first, last] = this->vscroll->GetVisibleRangeIterators(this->visible);
		int line = static_cast<int>(this->vscroll->GetPosition());
		for (auto it = first; it != last; ++it, line++) {
			const RailPreset &preset = _rail_presets.presets[*it];
			Rect lr = ir.WithHeight(this->line_height);
			ir.top += this->line_height;

			if (line == this->selected) GfxFillRect(lr, PC_DARK_BLUE);
			const TextColour colour = line == this->selected ? TextColour::White : TextColour::Black;
			Rect tr = lr.Shrink(WidgetDimensions::scaled.matrix);

			DrawString(tr.WithWidth(scope_width, !rtl), preset.scope == RailPresetScope::Global ? STR_RAIL_PRESETS_SCOPE_GLOBAL : STR_RAIL_PRESETS_SCOPE_GAME, colour, AlignmentH::End);
			tr = tr.Indent(scope_width + WidgetDimensions::scaled.hsep_wide, !rtl);
			DrawString(tr.WithWidth(size_width, !rtl), GetString(STR_RAIL_PRESETS_SIZE, preset.clip.w, preset.clip.h, preset.clip.pieces.size()), colour, AlignmentH::End);
			tr = tr.Indent(size_width + WidgetDimensions::scaled.hsep_wide, !rtl);
			DrawString(tr, preset.name, colour);
		}
	}

	void LoadSelected()
	{
		const RailPreset *preset = this->GetSelected();
		if (preset == nullptr) return;
		_rail_clipboard = preset->clip;
		_rail_paste_preview_dirty = true;
		SetWindowDirty(WindowClass::RailPaste, 0);
		ActivateRailPasteTool();
		this->Rebuild();
	}

	void OnClick(Point pt, WidgetID widget, int click_count) override
	{
		switch (widget) {
			case WID_RPP_LIST: {
				const int row = this->vscroll->GetScrolledRowFromWidget(pt.y, this, WID_RPP_LIST, WidgetDimensions::scaled.framerect.top);
				this->selected = row >= 0 && static_cast<size_t>(row) < this->visible.size() ? row : -1;
				this->Rebuild();
				if (click_count > 1) this->LoadSelected();
				break;
			}

			case WID_RPP_LOAD:
				this->LoadSelected();
				break;

			case WID_RPP_DELETE:
				if (this->GetSelected() == nullptr) break;
				/* Keep what another game wrote since this window opened. */
				{
					const RailPreset selected = *this->GetSelected();
					LoadRailPresets();
					auto it = std::ranges::find(_rail_presets.presets, selected);
					if (it != _rail_presets.presets.end() && _rail_presets.Delete(it - _rail_presets.presets.begin()) && !SaveRailPresets()) this->ShowSaveError();
				}
				this->selected = -1;
				this->Rebuild();
				break;

			case WID_RPP_SAVE_GLOBAL:
			case WID_RPP_SAVE_GAME:
				this->save_scope = widget == WID_RPP_SAVE_GLOBAL ? RailPresetScope::Global : RailPresetScope::Game;
				ShowQueryString({}, STR_RAIL_PRESETS_NAME_QUERY_CAPTION, RAIL_PRESET_MAX_NAME_LENGTH, this, CS_ALPHANUMERAL, {});
				break;
		}
	}

	void ShowSaveError() const
	{
		ShowErrorMessage(GetEncodedString(STR_ERROR_RAIL_PRESETS_CAN_T_SAVE),
				GetEncodedString(_rail_presets.read_only ? STR_ERROR_RAIL_PRESETS_FILE_UNREADABLE : STR_ERROR_RAIL_PRESETS_FILE_WRITE), WarningLevel::Error);
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		if (!str.has_value()) return;
		std::string name{StrTrimView(*str, StringConsumer::WHITESPACE_NO_NEWLINE)};
		if (name.empty() || _rail_clipboard.IsEmpty()) return;

		/* Keep what another game wrote since this window opened. */
		LoadRailPresets();
		if (!_rail_presets.Save(name, this->save_scope, RailPresetGameId(), _rail_clipboard) || !SaveRailPresets()) this->ShowSaveError();
		this->Rebuild();
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->Rebuild();
	}

	/** State of the window for the debug bridge: 'selected,height of a line|name,scope,w,h,pieces;...'. */
	std::string Dump() const
	{
		format_buffer buf;
		buf.format("{},{}|", this->selected, this->line_height);
		for (size_t index : this->visible) {
			const RailPreset &preset = _rail_presets.presets[index];
			buf.format("{},{},{},{},{};", preset.name, preset.scope == RailPresetScope::Global ? "global" : "game", preset.clip.w, preset.clip.h, preset.clip.pieces.size());
		}
		return buf.to_string();
	}
};

/** Widget definition of the presets window. */
static constexpr std::initializer_list<NWidgetPart> _nested_rail_presets_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RAIL_PRESETS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::DarkGreen),
		NWidget(WWT_DEFSIZEBOX, Colours::DarkGreen),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::DarkGreen, WID_RPP_LIST), SetMinimalSize(300, 0), SetResize(1, 1), SetFill(1, 1), SetToolTip(STR_RAIL_PRESETS_LIST_TOOLTIP), SetScrollbar(WID_RPP_SCROLLBAR),
		EndContainer(),
		NWidget(NWID_VSCROLLBAR, Colours::DarkGreen, WID_RPP_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_VERTICAL),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPP_LOAD), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_LOAD, STR_RAIL_PRESETS_LOAD_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPP_DELETE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_DELETE, STR_RAIL_PRESETS_DELETE_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPP_SAVE_GLOBAL), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_SAVE_GLOBAL, STR_RAIL_PRESETS_SAVE_GLOBAL_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPP_SAVE_GAME), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_SAVE_GAME, STR_RAIL_PRESETS_SAVE_GAME_TOOLTIP),
			EndContainer(),
		EndContainer(),
		NWidget(NWID_VERTICAL),
			NWidget(WWT_PANEL, Colours::DarkGreen), SetFill(0, 1), EndContainer(),
			NWidget(WWT_RESIZEBOX, Colours::DarkGreen),
		EndContainer(),
	EndContainer(),
};

/** Window definition of the presets window. */
static WindowDesc _rail_presets_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_presets", 380, 220,
	WindowClass::RailPresets, WindowClass::None,
	{},
	_nested_rail_presets_widgets
);

/** Open the window with the presets. */
void ShowRailPresetsWindow()
{
	AllocateWindowDescFront<RailPresetsWindow>(_rail_presets_desc, 0);
}

/* ------------------------------------------------------------------------------------------------------------ */
/* For the debug bridge                                                                                         */
/* ------------------------------------------------------------------------------------------------------------ */

/** 'w|h|pieces|rail type mode|cursor|fits|present|blocked|cost|running|total|built|present|failed|cancelled|pending|in flight|sent|max in flight'. */
static std::string DumpRailPasteState()
{
	const RailPasteCounters &c = _rail_paste_queue.GetCounters();
	const RailPastePreview &p = _rail_paste_preview;
	return fmt::format("{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}",
			_rail_clipboard.w, _rail_clipboard.h, _rail_clipboard.pieces.size(), to_underlying(_rail_paste_railtype),
			p.cursor == INVALID_TILE ? -1 : static_cast<int64_t>(p.cursor.base()), p.fits, p.present, p.blocked, static_cast<int64_t>(p.cost),
			_rail_paste_queue.IsRunning() ? 1 : 0, c.total, c.built, c.present, c.failed, c.cancelled,
			_rail_paste_queue.NumPending(), _rail_paste_queue.NumInFlight(), _rail_paste_stat_sent, _rail_paste_stat_max_in_flight);
}

/** The clipboard in the notation of the file with the presets. */
static std::string DumpRailClipboard()
{
	RailPresetStore store;
	if (!_rail_clipboard.IsEmpty()) store.presets.push_back({"clipboard", RailPresetScope::Global, 0, _rail_clipboard});
	return RailPresetStoreToJson(store);
}

/** The marks of the preview: 'tile:track bits that fit:track bits that are blocked:outline' for each tile. */
static std::string DumpRailPastePreview()
{
	format_buffer buf;
	for (const auto &[tile, mark] : _rail_paste_preview.tiles) {
		buf.format("{}:{}:{}:{} ", tile, static_cast<uint>(mark.fits), static_cast<uint>(mark.blocked), to_underlying(mark.square));
	}
	return buf.to_string();
}

template <typename Twindow>
static std::string DumpRailCopyPasteWindow(WindowClass cls)
{
	const Twindow *w = dynamic_cast<const Twindow *>(FindWindowById(cls, 0));
	return w == nullptr ? std::string{} : w->Dump();
}

DEBUG_BRIDGE_WATCH("rail_paste.state", DumpRailPasteState());
DEBUG_BRIDGE_WATCH("rail_paste.clipboard", DumpRailClipboard());
DEBUG_BRIDGE_WATCH("rail_paste.preview", DumpRailPastePreview());
DEBUG_BRIDGE_WATCH("rail_paste.window", DumpRailCopyPasteWindow<RailPasteWindow>(WindowClass::RailPaste));
DEBUG_BRIDGE_WATCH("rail_paste.presets_window", DumpRailCopyPasteWindow<RailPresetsWindow>(WindowClass::RailPresets));
DEBUG_BRIDGE_WATCH("rail_paste.game_id", RailPresetGameId());
