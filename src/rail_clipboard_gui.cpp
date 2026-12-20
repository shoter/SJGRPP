/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_clipboard_gui.cpp Copy and paste of railways: the paste queue, the status line and the quick slots window.
 *
 * Everything here is client side. A paste is a queue of the ordinary build commands (rail, depot, bridge, tunnel,
 * signal) that the rail toolbar also uses, sent a few at a time: no new command, no new callback, no packet change.
 */

#include "stdafx.h"
#include "rail_clipboard_paste.h"

#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "date_func.h"
#include "debug_bridge.h"
#include "fileio_func.h"
#include "gfx_func.h"
#include "network/network.h"
#include "newgrf_newsignals.h"
#include "openttd.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_map.h"
#include "signal_func.h"
#include "strings_func.h"
#include "textbuf_gui.h"
#include "tile_cmd.h"
#include "tilehighlight_func.h"
#include "track_func.h"
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"
#include "core/geometry_func.hpp"
#include "widgets/rail_clipboard_widget.h"

#include "table/strings.h"

#include <deque>

#include "safeguards.h"

extern TileIndex _build_tunnel_endtile;
extern uint32_t _network_client_commands_sent;

/* Clipboard and paste tool state */

static RailClipboardHistory _rail_clip_history;  ///< The copies of this session.
static uint _paste_rotation = 0;                 ///< Rotation of the paste tool, steps of 90 degrees clockwise.
static bool _paste_mirror = false;               ///< Mirror of the paste tool.
static bool _paste_tool_active = false;          ///< The paste tool is the current tile selection.
static RailClipboard _paste_transformed;         ///< The current clipboard, transformed.
static std::vector<TrackBits> _preview_tracks;   ///< Track of the preview, per tile of _paste_transformed.
static std::vector<bool> _preview_structures;    ///< Depots, bridge and tunnel ends of the preview.

static void ShowRailClipStatusMessage(std::string text);

const RailClipboard *GetRailClipboard() { return _rail_clip_history.Current(); }
const RailClipboardHistory &GetRailClipboardHistory() { return _rail_clip_history; }

/** Recompute the transformed clipboard and its preview, and resize the tile selection. */
static void UpdatePasteTransform()
{
	const RailClipboard *clip = _rail_clip_history.Current();
	_paste_transformed = clip != nullptr ? TransformRailClipboard(*clip, _paste_rotation, _paste_mirror) : RailClipboard{};
	const RailClipboard &c = _paste_transformed;
	_preview_tracks.assign(static_cast<size_t>(c.w) * c.h, TRACK_BIT_NONE);
	_preview_structures.assign(static_cast<size_t>(c.w) * c.h, false);
	for (const RailClipTrack &t : c.tracks) _preview_tracks[t.y * c.w + t.x] |= TrackToTrackBits(t.track);
	for (const RailClipDepot &d : c.depots) _preview_structures[d.y * c.w + d.x] = true;
	for (const RailClipTunnelBridge &tb : c.tunnelbridges) {
		_preview_structures[tb.sy * c.w + tb.sx] = true;
		_preview_structures[tb.ey * c.w + tb.ex] = true;
		/* The bridge or tunnel itself, as track over its length. */
		int dx = (tb.ex > tb.sx) - (tb.ex < tb.sx), dy = (tb.ey > tb.sy) - (tb.ey < tb.sy);
		for (int x = tb.sx, y = tb.sy; x != tb.ex || y != tb.ey; x += dx, y += dy) {
			_preview_tracks[y * c.w + x] |= dx != 0 ? TRACK_BIT_X : TRACK_BIT_Y;
		}
		_preview_tracks[tb.ey * c.w + tb.ex] |= dx != 0 ? TRACK_BIT_X : TRACK_BIT_Y;
	}
	if (_paste_tool_active) {
		SetTileSelectSize(std::max<int>(1, c.w), std::max<int>(1, c.h));
		MarkWholeScreenDirty();
	}
}

/**
 * What the preview shows on a tile of the paste tool.
 * @param ti The tile being drawn.
 * @param[out] tracks The track to draw.
 * @param[out] structure Whether the tile gets a depot, or a bridge or tunnel end.
 * @return Whether the tile is part of the preview.
 */
bool GetRailPastePreviewTile(const TileInfo *ti, TrackBits &tracks, bool &structure)
{
	if (!_paste_tool_active || _paste_transformed.w == 0) return false;
	int rx = (static_cast<int>(ti->x) - _thd.pos.x) / static_cast<int>(TILE_SIZE);
	int ry = (static_cast<int>(ti->y) - _thd.pos.y) / static_cast<int>(TILE_SIZE);
	if (rx < 0 || ry < 0 || rx >= _paste_transformed.w || ry >= _paste_transformed.h) return false;
	tracks = _preview_tracks[ry * _paste_transformed.w + rx];
	structure = _preview_structures[ry * _paste_transformed.w + rx];
	return true;
}

bool RailPasteToolActive() { return _paste_tool_active; }

/**
 * The paste tool was chosen: show the clipboard under the cursor.
 * @return false if there is nothing to paste.
 */
bool RailPasteToolBegin()
{
	if (_rail_clip_history.Current() == nullptr) {
		ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_EMPTY));
		return false;
	}
	_paste_tool_active = true;
	UpdatePasteTransform();
	return true;
}

void RailPasteToolEnd()
{
	if (!_paste_tool_active) return;
	_paste_tool_active = false;
	MarkWholeScreenDirty();
}

static std::string DescribeCurrentClipboard()
{
	const RailClipboard *clip = _rail_clip_history.Current();
	if (clip == nullptr) return {};
	std::string text = GetString(STR_RAIL_CLIP_HISTORY, _rail_clip_history.CurrentIndex() + 1, _rail_clip_history.Size(),
			_paste_transformed.w, _paste_transformed.h, clip->PieceCount());
	if (_paste_rotation != 0 || _paste_mirror) {
		text += GetString(STR_RAIL_CLIP_TRANSFORM, _paste_rotation * 90, _paste_mirror ? STR_RAIL_CLIP_MIRRORED : STR_EMPTY);
	}
	return text;
}

bool RailPasteRotate(int steps)
{
	if (!_paste_tool_active) return false;
	_paste_rotation = static_cast<uint>((static_cast<int>(_paste_rotation) + steps % 4 + 4) % 4);
	UpdatePasteTransform();
	ShowRailClipStatusMessage(DescribeCurrentClipboard());
	return true;
}

bool RailPasteMirror()
{
	if (!_paste_tool_active) return false;
	_paste_mirror = !_paste_mirror;
	UpdatePasteTransform();
	ShowRailClipStatusMessage(DescribeCurrentClipboard());
	return true;
}

bool RailPasteCycleHistory(int step)
{
	if (!_paste_tool_active || _rail_clip_history.Size() == 0) return false;
	_rail_clip_history.Cycle(step);
	UpdatePasteTransform();
	ShowRailClipStatusMessage(DescribeCurrentClipboard());
	return true;
}

/** Put a clipboard on top of the history; the paste tool starts without rotation and mirror. */
static void PushClipboard(RailClipboard clip)
{
	_rail_clip_history.Push(std::move(clip));
	_paste_rotation = 0;
	_paste_mirror = false;
	UpdatePasteTransform();
}

/**
 * Copy the railways of the local company in a rectangle.
 * @return Whether anything was copied.
 */
bool RailClipCopyArea(TileIndex start, TileIndex end)
{
	if (!Company::IsValidID(_local_company)) return false;
	RailClipboard clip = CaptureRailClipboard(start, end, _local_company);
	if (clip.Empty()) {
		ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_NOTHING_COPIED));
		return false;
	}
	size_t pieces = clip.PieceCount();
	uint w = clip.w, h = clip.h;
	PushClipboard(std::move(clip));
	ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_COPIED, pieces, w, h));
	return true;
}

/* Presets */

static RailPresetStore _rail_presets;
static bool _rail_presets_loaded = false;

static std::string RailPresetFile()
{
	return _personal_dir + "rail_presets.txt";
}

static RailPresetStore &GetRailPresets()
{
	if (_rail_presets_loaded) return _rail_presets;
	_rail_presets_loaded = true;
	std::string text;
	if (auto f = FileHandle::Open(RailPresetFile(), "rb"); f.has_value()) {
		char buf[4096];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), *f)) > 0) text.append(buf, n);
	}
	_rail_presets = RailPresetStore::Parse(text);
	return _rail_presets;
}

/** Write the presets; never over a file of a newer version. */
static bool SaveRailPresets()
{
	RailPresetStore &store = GetRailPresets();
	if (store.file_version > RailPresetStore::FILE_VERSION) {
		ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_PRESET_FILE_NEWER));
		return false;
	}
	std::string text = store.Serialise();
	auto f = FileHandle::Open(RailPresetFile(), "wb");
	if (!f.has_value()) return false;
	bool ok = fwrite(text.data(), 1, text.size(), *f) == text.size();
	store.file_version = RailPresetStore::FILE_VERSION;
	InvalidateWindowData(WindowClass::RailClipboardSlots, 0);
	return ok;
}

bool RailClipSlotRecall(uint8_t slot)
{
	const RailPreset *p = GetRailPresets().Visible(slot, CurrentRailClipGameKey());
	if (p == nullptr || p->clip.Empty()) {
		ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_SLOT_EMPTY, slot));
		return false;
	}
	std::string name = p->name;
	PushClipboard(p->clip);
	ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_SLOT_LOADED, slot, name));
	return true;
}

void RailClipSlotStore(uint8_t slot)
{
	const RailClipboard *clip = _rail_clip_history.Current();
	if (clip == nullptr) {
		ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_EMPTY));
		return;
	}
	RailPresetStore &store = GetRailPresets();
	std::string key = CurrentRailClipGameKey();
	store.Store(slot, key, *clip, GetString(STR_RAIL_CLIP_DEFAULT_NAME, clip->w, clip->h), true);
	if (SaveRailPresets()) ShowRailClipStatusMessage(GetString(STR_RAIL_CLIP_SLOT_STORED, slot, store.Visible(slot, key)->name));
}

/* The paste queue */

/** One paste: the steps that build a clipboard at a place. */
struct RailPasteJob {
	RailClipboard clip;            ///< Transformed clipboard.
	int ox = 0, oy = 0;            ///< North corner on the map.
	RailType fallback = INVALID_RAILTYPE; ///< Rail type for pieces whose rail type is not available.
	std::vector<RailPasteStep> steps;
	size_t next = 0;               ///< Next step to send.
};

/** A command sent to the server, not executed yet. */
struct RailPasteInFlight {
	Commands cmd;
	TileIndex tile;
	uint64_t sent_tick;
};

static std::deque<RailPasteJob> _paste_jobs;
static std::deque<RailPasteInFlight> _paste_in_flight;
static CompanyID _paste_company = CompanyID::Invalid();
static RailPasteState _paste_state;
static uint64_t _paste_budget_tick = UINT64_MAX;
static uint _paste_budget = 0;

/** Ticks after which a command that was not seen executed is not waited for any more. */
static constexpr uint64_t IN_FLIGHT_TIMEOUT_TICKS = 300;

const RailPasteState &GetRailPasteState()
{
	_paste_state.jobs = _paste_jobs.size();
	_paste_state.in_flight = _paste_in_flight.size();
	size_t left = 0;
	for (const RailPasteJob &job : _paste_jobs) left += job.steps.size() - job.next;
	_paste_state.steps_left = left;
	return _paste_state;
}

/**
 * How fast a paste sends commands.
 * A server takes commands_per_frame (default 2) commands of a client per tick and drops a client with more than
 * max_commands_in_queue (default 16) commands waiting; a client cannot know the server's values. In multiplayer a
 * paste sends one command every second tick and has at most four commands on their way, so the server's queue of
 * this client never holds more than four of them, also with a server that takes only one command per tick.
 * @param networking Multiplayer.
 * @return The pacing.
 */
RailPastePacing GetRailPastePacing(bool networking)
{
	if (networking) return {1, 2, 4};
	return {8, 1, UINT32_MAX};
}

void RailPasteOnOwnNetworkCommand(Commands cmd, TileIndex tile, const CommandCost &)
{
	for (auto it = _paste_in_flight.begin(); it != _paste_in_flight.end(); ++it) {
		if (it->cmd == cmd && it->tile == tile) {
			_paste_in_flight.erase(it);
			return;
		}
	}
}

/**
 * Send one build command of a paste.
 * @return Whether the command was sent or executed (else it failed already in the local test).
 */
template <Commands Tcmd, typename... Targs>
static bool PostPasteCommand(TileIndex tile, Targs... args)
{
	bool ok = DoCommandP<Tcmd>(tile, CmdPayload<Tcmd>::Make(std::forward<Targs>(args)...), STR_NULL, CommandCallback::None, 0, DCIF_NO_ESTIMATE);
	if (ok && _networking) {
		_paste_in_flight.push_back({Tcmd, tile, _tick_counter});
		_paste_state.max_in_flight_seen = std::max(_paste_state.max_in_flight_seen, _paste_in_flight.size());
	}
	_paste_state.sent++;
	return ok;
}

static RailType ResolveRailType(RailTypeLabel label, RailType fallback)
{
	RailType rt = GetRailTypeByLabel(label);
	if (rt == INVALID_RAILTYPE || !HasRailTypeAvail(_local_company, rt)) return fallback;
	return rt;
}

/** Send the command of a step; steps whose tiles are off the map or which cannot work any more are skipped. */
static void ExecutePasteStep(const RailPasteStep &s, RailType fallback)
{
	auto tile = RailClipTile(s.x, s.y);
	auto end = RailClipTile(s.ex, s.ey);
	if (!tile.has_value() || !end.has_value()) return;

	switch (s.kind) {
		case RailPasteStep::Kind::Track: {
			RailType rt = ResolveRailType(s.label, fallback);
			if (*tile == *end) {
				PostPasteCommand<Commands::BuildRail>(*tile, rt, s.track, BuildRailTrackFlags::None);
			} else {
				PostPasteCommand<Commands::BuildRailLong>(*end, *tile, rt, s.track, BuildRailTrackFlags::None, false);
			}
			break;
		}

		case RailPasteStep::Kind::Depot:
			PostPasteCommand<Commands::BuildRailDepot>(*tile, ResolveRailType(s.label, fallback), s.depot.dir);
			break;

		case RailPasteStep::Kind::TunnelBridge: {
			RailType rt = ResolveRailType(s.label, fallback);
			if (s.tb.bridge) {
				PostPasteCommand<Commands::BuildBridge>(*end, *tile, TransportType::Rail, s.tb.bridge_type, static_cast<uint8_t>(rt), BuildBridgeFlags::None);
			} else {
				/* A tunnel goes as far as the land: only build it when it comes out where the copy did. */
				CommandCost test = Command<Commands::BuildTunnel>::Do(DoCommandFlag::Auto, *tile, TransportType::Rail, static_cast<uint8_t>(rt));
				if (test.Failed() || _build_tunnel_endtile != *end) return;
				PostPasteCommand<Commands::BuildTunnel>(*tile, TransportType::Rail, static_cast<uint8_t>(rt));
			}
			break;
		}

		case RailPasteStep::Kind::Signal: {
			Trackdir td = TrackToTrackdir(s.signal.track);
			uint8_t bits = (s.signal.along ? SignalAlongTrackdir(td) : 0) | (s.signal.against ? SignalAgainstTrackdir(td) : 0);
			uint8_t style = s.signal.style;
			if (style > _num_new_signal_styles || !HasBit(_enabled_new_signal_styles_mask, style)) style = 0;
			PostPasteCommand<Commands::BuildSignal>(*tile, s.signal.track, s.signal.type, s.signal.variant, style, static_cast<uint8_t>(0),
					BuildSignalFlags::None, SCG_CURRENT_GROUP, static_cast<uint8_t>(0), bits);
			break;
		}

		case RailPasteStep::Kind::TunnelBridgeSignal: {
			/* Building signals in a bridge or tunnel that has them would turn them round: leave those alone. */
			if (!IsTileType(*tile, TileType::TunnelBridge) || GetTunnelBridgeTransportType(*tile) != TransportType::Rail) return;
			if (GetTileOwner(*tile) != _local_company || GetOtherTunnelBridgeEnd(*tile) != *end || IsTunnelBridgeWithSignalSimulation(*tile)) return;
			SignalType type = s.tb.bidi ? SignalType::Path : (s.tb.pbs ? SignalType::PathOneWay : SignalType::Block);
			uint8_t style = s.tb.style;
			if (style > _num_new_signal_styles || !HasBit(_enabled_new_signal_styles_mask, style)) style = 0;
			PostPasteCommand<Commands::BuildSignal>(*tile, DiagDirToDiagTrack(GetTunnelBridgeDirection(*tile)), type,
					s.tb.semaphore ? SignalVariant::Semaphore : SignalVariant::Electric, style, std::max<uint8_t>(1, s.tb.spacing),
					s.tb.bidi ? BuildSignalFlags::PermitBidiTunnelBridge : BuildSignalFlags::None, SCG_CURRENT_GROUP, static_cast<uint8_t>(0), static_cast<uint8_t>(0));
			break;
		}
	}
}

/** Stop all pastes. */
void CancelRailPaste()
{
	_paste_jobs.clear();
	_paste_in_flight.clear();
	_paste_budget_tick = UINT64_MAX;
}

/**
 * Queue a paste of the current clipboard, transformed, with its north corner at a tile.
 * @param tile North corner.
 * @param fallback Rail type for pieces whose rail type is not available.
 */
void RailPasteAt(TileIndex tile, RailType fallback)
{
	if (_rail_clip_history.Current() == nullptr || !Company::IsValidID(_local_company)) return;
	if (_paste_jobs.empty() && _paste_in_flight.empty()) {
		_paste_company = _local_company;
		_paste_state.sent = 0;
		_paste_state.max_in_flight_seen = 0;
	} else if (_paste_company != _local_company) {
		CancelRailPaste();
		_paste_company = _local_company;
	}
	RailPasteJob &job = _paste_jobs.emplace_back();
	job.clip = _paste_transformed;
	job.ox = TileX(tile);
	job.oy = TileY(tile);
	job.fallback = fallback;
	job.steps = PlanRailPaste(job.clip, job.ox, job.oy);
	ShowRailClipStatusMessage({});
}

/** Text of a finished paste. */
static std::string PasteResultText(size_t pieces, size_t failed)
{
	if (failed == 0) return GetString(STR_RAIL_CLIP_PASTE_DONE, pieces);
	return GetString(STR_RAIL_CLIP_PASTE_DONE_FAILED, pieces - failed, pieces, failed);
}

/**
 * Send what the pacing allows and finish pastes whose commands were all executed.
 * @return Text for the status line when something changed, else nothing.
 */
static std::optional<std::string> ProcessRailPasteQueue()
{
	if (_paste_jobs.empty() && _paste_in_flight.empty()) return std::nullopt;

	if (_game_mode != GameMode::Normal || _local_company != _paste_company || !Company::IsValidID(_paste_company)) {
		CancelRailPaste();
		return GetString(STR_RAIL_CLIP_PASTE_STOPPED_COMPANY);
	}

	/* Commands the server did not give back in time are not waited for any more. */
	while (!_paste_in_flight.empty() && _tick_counter > _paste_in_flight.front().sent_tick + IN_FLIGHT_TIMEOUT_TICKS) {
		_paste_in_flight.pop_front();
	}

	if (_pause_mode.Any()) return std::nullopt;

	const RailPastePacing pacing = GetRailPastePacing(_networking);
	if (_paste_budget_tick == UINT64_MAX || _tick_counter >= _paste_budget_tick + pacing.ticks_per_command) {
		_paste_budget = pacing.commands_per_tick;
		_paste_budget_tick = _tick_counter;
	}

	bool changed = false;
	while (_paste_budget > 0 && !_paste_jobs.empty()) {
		RailPasteJob &job = _paste_jobs.front();
		if (job.next >= job.steps.size()) break;
		if (_paste_in_flight.size() >= pacing.max_in_flight) break;
		if (_networking && _network_client_commands_sent >= 2) break;
		ExecutePasteStep(job.steps[job.next++], job.fallback);
		_paste_budget--;
		changed = true;
	}

	/* A paste is finished when its commands are all sent and executed; then count what is on the map. */
	std::optional<std::string> result;
	while (!_paste_jobs.empty() && _paste_jobs.front().next >= _paste_jobs.front().steps.size() && _paste_in_flight.empty()) {
		const RailPasteJob &job = _paste_jobs.front();
		size_t pieces = job.clip.PieceCount();
		size_t present = CountPresentRailClipPieces(job.clip, job.ox, job.oy, _paste_company);
		_paste_state.pieces = pieces;
		_paste_state.failed = pieces - std::min(pieces, present);
		_paste_state.finished++;
		result = PasteResultText(_paste_state.pieces, _paste_state.failed);
		_paste_jobs.pop_front();
		/* Allow the next paste to start sending in the same tick. */
		if (!_paste_jobs.empty()) continue;
	}
	if (result.has_value()) return result;
	if (changed) return std::string{};
	return std::nullopt;
}

/* The status line */

static std::string _status_text; ///< Last message.

std::string GetRailClipStatusText()
{
	const RailPasteState &st = GetRailPasteState();
	if (st.jobs > 0) {
		size_t total = 0, sent = 0;
		for (const RailPasteJob &job : _paste_jobs) {
			total += job.steps.size();
			sent += job.next;
		}
		if (st.jobs > 1) return GetString(STR_RAIL_CLIP_PASTE_PROGRESS_MORE, sent, total, st.jobs - 1);
		return GetString(STR_RAIL_CLIP_PASTE_PROGRESS, sent, total);
	}
	return _status_text;
}

/** A line above the status bar with the result of a copy and the progress and result of a paste; it runs the paste queue. */
struct RailClipStatusWindow : Window {
	uint idle_ms = 0; ///< Time since the last message while no paste runs.

	RailClipStatusWindow(WindowDesc &desc) : Window(desc)
	{
		this->InitNested(0);
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		/* Closing the line stops a paste. */
		if (!_paste_jobs.empty()) {
			CancelRailPaste();
		}
		this->Window::Close();
	}

	Point OnInitialPosition(int16_t sm_width, int16_t sm_height, [[maybe_unused]] int window_number) override
	{
		const Window *status = FindWindowById(WindowClass::Statusbar, 0);
		int bottom = status != nullptr ? status->top : _screen.height;
		return { (_screen.width - sm_width) / 2, bottom - sm_height };
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget != WID_RCST_TEXT) return;
		size.width = std::max<uint>(size.width, ScaleGUITrad(420));
		size.height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.framerect.Vertical();
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_RCST_TEXT) return;
		Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		DrawString(ir.left, ir.right, ir.top, GetRailClipStatusText(), TextColour::Black, AlignmentH::Centre);
	}

	void ShowMessage(std::string text)
	{
		if (!text.empty()) _status_text = std::move(text);
		this->idle_ms = 0;
		this->SetDirty();
	}

	void OnRealtimeTick(uint delta_ms) override
	{
		std::optional<std::string> update = ProcessRailPasteQueue();
		if (update.has_value()) {
			this->ShowMessage(std::move(*update));
			return;
		}
		if (_paste_jobs.empty() && _paste_in_flight.empty()) {
			this->idle_ms += delta_ms;
			if (this->idle_ms > 6000) this->Close();
		}
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_clip_status_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_PANEL, Colours::DarkGreen, WID_RCST_TEXT), SetFill(1, 1), SetToolTip(STR_RAIL_CLIP_STATUS_TOOLTIP), EndContainer(),
	EndContainer(),
};

static WindowDesc _rail_clip_status_desc(__FILE__, __LINE__,
	WindowPosition::Manual, nullptr, 0, 0,
	WindowClass::RailClipboardStatus, WindowClass::None,
	{},
	_nested_rail_clip_status_widgets
);

static void ShowRailClipStatusMessage(std::string text)
{
	RailClipStatusWindow *w = dynamic_cast<RailClipStatusWindow *>(FindWindowById(WindowClass::RailClipboardStatus, 0));
	if (w == nullptr) w = new RailClipStatusWindow(_rail_clip_status_desc);
	w->ShowMessage(std::move(text));
}

void ShowRailClipStatus(std::string text)
{
	ShowRailClipStatusMessage(std::move(text));
}

/* The quick slots window */

/** Columns of a row of the slots window. */
enum class SlotColumn : uint8_t { Number, Name, Size, Scope, Rename, Clear, None };

struct RailClipSlotsWindow : Window {
	int row_height = 0;
	int number_width = 0, name_width = 0, size_width = 0, scope_width = 0, rename_width = 0, clear_width = 0;
	uint8_t renaming = 0; ///< Slot whose name is being edited.

	RailClipSlotsWindow(WindowDesc &desc) : Window(desc)
	{
		GetRailPresets();
		this->InitNested(0);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget != WID_RCSL_LIST) return;
		const int pad = WidgetDimensions::scaled.framerect.Horizontal();
		this->row_height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.framerect.Vertical() + WidgetDimensions::scaled.vsep_normal;
		this->number_width = GetStringBoundingBox("9").width + pad;
		this->name_width = ScaleGUITrad(150);
		this->size_width = GetStringBoundingBox(GetString(STR_RAIL_CLIP_SLOTS_SIZE, 999, 999, 9999)).width + pad;
		this->scope_width = std::max(GetStringBoundingBox(STR_RAIL_CLIP_SLOTS_GLOBAL).width, GetStringBoundingBox(STR_RAIL_CLIP_SLOTS_GAME).width) + pad * 2;
		this->rename_width = GetStringBoundingBox(STR_RAIL_CLIP_SLOTS_RENAME).width + pad * 2;
		this->clear_width = GetStringBoundingBox(STR_RAIL_CLIP_SLOTS_CLEAR).width + pad * 2;
		const int gap = WidgetDimensions::scaled.hsep_normal;
		size.width = this->number_width + this->name_width + this->size_width + this->scope_width + this->rename_width + this->clear_width + gap * 5 + pad;
		size.height = this->row_height * RailPresetStore::SLOTS + WidgetDimensions::scaled.framerect.Vertical();
	}

	/** Left and right of a column in a row rectangle. */
	std::pair<int, int> ColumnBounds(const Rect &ir, SlotColumn col) const
	{
		const int gap = WidgetDimensions::scaled.hsep_normal;
		const int widths[] = { this->number_width, this->name_width, this->size_width, this->scope_width, this->rename_width, this->clear_width };
		int x = ir.left;
		for (int i = 0; i < to_underlying(col); i++) x += widths[i] + gap;
		return { x, x + widths[to_underlying(col)] - 1 };
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_RCSL_LIST) return;
		Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		const RailPresetStore &store = GetRailPresets();
		const std::string key = CurrentRailClipGameKey();
		const int text_offset = (this->row_height - WidgetDimensions::scaled.vsep_normal - GetCharacterHeight(FontSize::Normal)) / 2;
		for (uint8_t slot = 1; slot <= RailPresetStore::SLOTS; slot++) {
			const int top = ir.top + (slot - 1) * this->row_height;
			const int bottom = top + this->row_height - WidgetDimensions::scaled.vsep_normal - 1;
			const RailPreset *p = store.Visible(slot, key);
			auto text = [&](SlotColumn col, std::string_view str, TextColour colour, AlignmentH align = AlignmentH::Start) {
				auto [left, right] = this->ColumnBounds(ir, col);
				DrawString(left, right, top + text_offset, str, colour, align);
			};
			auto button = [&](SlotColumn col, StringID str, bool lowered) {
				auto [left, right] = this->ColumnBounds(ir, col);
				DrawFrameRect(left, top, right, bottom, Colours::DarkGreen, lowered ? FrameFlag::Lowered : FrameFlags{});
				DrawString(left, right, top + text_offset, str, TextColour::White, AlignmentH::Centre);
			};
			text(SlotColumn::Number, GetString(STR_JUST_INT, slot), TextColour::Black, AlignmentH::End);
			if (p == nullptr) {
				text(SlotColumn::Name, GetString(STR_RAIL_CLIP_SLOTS_EMPTY), TextColour::Grey);
				continue;
			}
			text(SlotColumn::Name, p->name, TextColour::Orange);
			text(SlotColumn::Size, GetString(STR_RAIL_CLIP_SLOTS_SIZE, p->clip.w, p->clip.h, p->clip.PieceCount()), TextColour::Black);
			button(SlotColumn::Scope, p->scope.empty() ? STR_RAIL_CLIP_SLOTS_GLOBAL : STR_RAIL_CLIP_SLOTS_GAME, !p->scope.empty());
			button(SlotColumn::Rename, STR_RAIL_CLIP_SLOTS_RENAME, false);
			button(SlotColumn::Clear, STR_RAIL_CLIP_SLOTS_CLEAR, false);
		}
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget != WID_RCSL_LIST) return;
		Rect ir = this->GetWidget<NWidgetBase>(WID_RCSL_LIST)->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);
		if (pt.y < ir.top) return;
		int row = (pt.y - ir.top) / this->row_height;
		if (row < 0 || row >= RailPresetStore::SLOTS) return;
		uint8_t slot = static_cast<uint8_t>(row + 1);
		SlotColumn col = SlotColumn::None;
		for (uint8_t c = 0; c < to_underlying(SlotColumn::None); c++) {
			auto [left, right] = this->ColumnBounds(ir, static_cast<SlotColumn>(c));
			if (pt.x >= left && pt.x <= right) col = static_cast<SlotColumn>(c);
		}
		RailPresetStore &store = GetRailPresets();
		const std::string key = CurrentRailClipGameKey();
		const RailPreset *p = store.Visible(slot, key);
		switch (col) {
			case SlotColumn::Number:
			case SlotColumn::Name:
			case SlotColumn::Size:
				if (p == nullptr) {
					/* An empty slot takes the clipboard. */
					RailClipSlotStore(slot);
				} else if (RailClipSlotRecall(slot)) {
					StartRailPasteTool();
				}
				break;
			case SlotColumn::Scope:
				if (store.ToggleScope(slot, key)) SaveRailPresets();
				break;
			case SlotColumn::Rename:
				if (p == nullptr) break;
				this->renaming = slot;
				ShowQueryString(p->name, STR_RAIL_CLIP_SLOTS_RENAME_QUERY, 64, this, CS_ALPHANUMERAL, {QueryStringFlag::LengthIsInChars});
				break;
			case SlotColumn::Clear:
				if (store.Clear(slot, key)) SaveRailPresets();
				break;
			default:
				break;
		}
		this->SetDirty();
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		if (!str.has_value() || this->renaming == 0) return;
		if (GetRailPresets().Rename(this->renaming, CurrentRailClipGameKey(), *str)) SaveRailPresets();
		this->renaming = 0;
		this->SetDirty();
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		this->SetDirty();
	}

	/** Screen position of the middle of a column of the row of a slot, for the debug harness. */
	std::string CellCentre(uint8_t slot, SlotColumn col) const
	{
		Rect ir = this->GetWidget<NWidgetBase>(WID_RCSL_LIST)->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);
		auto [left, right] = this->ColumnBounds(ir, col);
		return fmt::format("{},{}", this->left + (left + right) / 2, this->top + ir.top + (slot - 1) * this->row_height + this->row_height / 2);
	}
};

/** Screen position of a cell of the slots window, "x,y", or empty if it is not open. */
static std::string RailClipSlotsCell(uint8_t slot, SlotColumn col)
{
	const RailClipSlotsWindow *w = dynamic_cast<const RailClipSlotsWindow *>(FindWindowById(WindowClass::RailClipboardSlots, 0));
	return w != nullptr ? w->CellCentre(slot, col) : std::string{};
}

static constexpr std::initializer_list<NWidgetPart> _nested_rail_clip_slots_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RAIL_CLIP_SLOTS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::DarkGreen),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen, WID_RCSL_LIST), SetToolTip(STR_RAIL_CLIP_SLOTS_TOOLTIP), EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen),
		NWidget(WWT_TEXT, Colours::Invalid, WID_RCSL_HINT), SetPadding(WidgetDimensions::unscaled.framerect), SetFill(1, 0), SetStringTip(STR_RAIL_CLIP_SLOTS_HINT),
	EndContainer(),
};

static WindowDesc _rail_clip_slots_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_clipboard_slots", 0, 0,
	WindowClass::RailClipboardSlots, WindowClass::None,
	{},
	_nested_rail_clip_slots_widgets
);

void ShowRailClipSlotsWindow()
{
	if (BringWindowToFrontById(WindowClass::RailClipboardSlots, 0) != nullptr) return;
	new RailClipSlotsWindow(_rail_clip_slots_desc);
}

/* Debug harness */

DEBUG_BRIDGE_WATCH("rail_clip.history", _rail_clip_history.Size());
DEBUG_BRIDGE_WATCH("rail_clip.history_index", _rail_clip_history.CurrentIndex());
DEBUG_BRIDGE_WATCH("rail_clip.pieces", _rail_clip_history.Current() != nullptr ? _rail_clip_history.Current()->PieceCount() : 0);
DEBUG_BRIDGE_WATCH("rail_clip.size", fmt::format("{}x{}", _paste_transformed.w, _paste_transformed.h));
DEBUG_BRIDGE_WATCH("rail_clip.clipboard", _rail_clip_history.Current() != nullptr ? SerialiseRailClipboard(*_rail_clip_history.Current()) : std::string{});
DEBUG_BRIDGE_WATCH("rail_clip.transformed", SerialiseRailClipboard(_paste_transformed));
DEBUG_BRIDGE_WATCH("rail_clip.rotation", _paste_rotation);
DEBUG_BRIDGE_WATCH("rail_clip.mirror", _paste_mirror ? 1 : 0);
DEBUG_BRIDGE_WATCH("rail_clip.tool", _paste_tool_active ? 1 : 0);
DEBUG_BRIDGE_WATCH("rail_clip.jobs", GetRailPasteState().jobs);
DEBUG_BRIDGE_WATCH("rail_clip.steps_left", GetRailPasteState().steps_left);
DEBUG_BRIDGE_WATCH("rail_clip.in_flight", GetRailPasteState().in_flight);
DEBUG_BRIDGE_WATCH("rail_clip.max_in_flight", GetRailPasteState().max_in_flight_seen);
DEBUG_BRIDGE_WATCH("rail_clip.sent", GetRailPasteState().sent);
DEBUG_BRIDGE_WATCH("rail_clip.finished", GetRailPasteState().finished);
DEBUG_BRIDGE_WATCH("rail_clip.last_pieces", GetRailPasteState().pieces);
DEBUG_BRIDGE_WATCH("rail_clip.last_failed", GetRailPasteState().failed);
DEBUG_BRIDGE_WATCH("rail_clip.status", GetRailClipStatusText());
DEBUG_BRIDGE_WATCH("rail_clip.game_key", CurrentRailClipGameKey());
DEBUG_BRIDGE_WATCH("rail_clip.presets", GetRailPresets().Serialise());
DEBUG_BRIDGE_WATCH("rail_clip.slot1_name", RailClipSlotsCell(1, SlotColumn::Name));
DEBUG_BRIDGE_WATCH("rail_clip.slot1_scope", RailClipSlotsCell(1, SlotColumn::Scope));
DEBUG_BRIDGE_WATCH("rail_clip.slot3_name", RailClipSlotsCell(3, SlotColumn::Name));
