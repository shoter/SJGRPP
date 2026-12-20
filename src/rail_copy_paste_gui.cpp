/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_copy_paste_gui.cpp Windows of the copy and paste of railways.
 *
 * - The Rail Duplicator 3000: copy (YOINK), paste (PLOP!), open the presets, stop a paste, clear the clipboard.
 *   Its buttons are ordered by the length of their names and the window shows a polaroid of the clipboard.
 * - The Grand Paste Derby: progress of a paste. One horse per kind of piece runs as its pieces are built; it also
 *   owns the paste job, so closing it stops the paste.
 * - The Cosmos of Saved Ideas: the presets as planets around the sun (the clipboard). The inner orbit holds the
 *   presets of this game, the outer orbit the presets of every game.
 */

#include "stdafx.h"
#include "rail_copy_paste_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "debug_bridge.h"
#include "error.h"
#include "gfx_func.h"
#include "map_func.h"
#include "network/network.h"
#include "openttd.h"
#include "palette_func.h"
#include "rail_cmd.h"
#include "sound_func.h"
#include "string_func.h"
#include "strings_func.h"
#include "textbuf_gui.h"
#include "tilehighlight_func.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"
#include "core/format.hpp"
#include "core/math_func.hpp"
#include "core/random_func.hpp"
#include "table/sprites.h"
#include "widgets/rail_copy_paste_widget.h"

#include "table/strings.h"

#include <cmath>
#include <limits>
#include <numbers>

#include "safeguards.h"

/** Colours of the buttons of the duplicator, one per button, none of them agreeing with each other. */
static constexpr Colours CHAOS_BUTTON_COLOURS[] = { Colours::Pink, Colours::Orange, Colours::LightBlue, Colours::Yellow, Colours::Green };

/** Colours the panels of the duplicator cycle through. */
static constexpr Colours CHAOS_CYCLE_COLOURS[] = { Colours::Mauve, Colours::Purple, Colours::Pink, Colours::Orange, Colours::Yellow, Colours::PaleGreen, Colours::LightBlue };

/** Colours of the words of a ransom note. */
static constexpr TextColour RANSOM_COLOURS[] = { TextColour::Red, TextColour::Yellow, TextColour::Green, TextColour::LightBlue, TextColour::Orange,
		TextColour::Purple, TextColour::White, TextColour::Gold, TextColour::Cream };

/** Planet colours. */
static constexpr Colours PLANET_COLOURS[] = { Colours::Red, Colours::Orange, Colours::LightBlue, Colours::Green, Colours::Pink, Colours::Purple,
		Colours::Cream, Colours::PaleGreen, Colours::Mauve, Colours::Blue };

static constexpr StringID CAPTIONS[] = { STR_RCP_CAPTION_0, STR_RCP_CAPTION_1, STR_RCP_CAPTION_2, STR_RCP_CAPTION_3, STR_RCP_CAPTION_4 };
static constexpr StringID FORTUNES[] = { STR_RCP_FORTUNE_0, STR_RCP_FORTUNE_1, STR_RCP_FORTUNE_2, STR_RCP_FORTUNE_3, STR_RCP_FORTUNE_4,
		STR_RCP_FORTUNE_5, STR_RCP_FORTUNE_6, STR_RCP_FORTUNE_7, STR_RCP_FORTUNE_8, STR_RCP_FORTUNE_9 };

/** Simple hash of a string, to give a name its colour. */
static uint NameHash(std::string_view s)
{
	uint h = 2166136261u;
	for (char c : s) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
	return h;
}

/** Fill a disc of radius \a r around (cx, cy). */
static void FillDisc(int cx, int cy, int r, PixelColour colour)
{
	for (int dy = -r; dy <= r; dy++) {
		int dx = static_cast<int>(std::sqrt(static_cast<double>(r * r - dy * dy)));
		GfxFillRect(cx - dx, cy + dy, cx + dx, cy + dy, colour);
	}
}

/** Draw a dotted ring of radius \a r around (cx, cy). */
static void DrawRing(int cx, int cy, int rx, int ry, PixelColour colour, int dots)
{
	for (int i = 0; i < dots; i++) {
		double a = 2 * std::numbers::pi * i / dots;
		int x = cx + static_cast<int>(rx * std::cos(a));
		int y = cy + static_cast<int>(ry * std::sin(a));
		GfxFillRect(x, y, x, y, colour);
	}
}

/**
 * Draw text as a ransom note: every word in its own colour and at its own height.
 * @param r Area to draw in.
 * @param text The text, without string codes.
 * @param seed Changes the colours.
 */
static void DrawRansomNote(const Rect &r, std::string_view text, uint seed)
{
	const int space = GetStringBoundingBox(" ").width;
	const int line_height = GetCharacterHeight(FontSize::Normal) + ScaleGUITrad(4);
	int x = r.left;
	int y = r.top + ScaleGUITrad(2);
	uint n = 0;
	size_t pos = 0;
	while (pos < text.size()) {
		size_t end = text.find(' ', pos);
		if (end == std::string_view::npos) end = text.size();
		std::string_view word = text.substr(pos, end - pos);
		pos = end + 1;
		if (word.empty()) continue;
		const int width = GetStringBoundingBox(word).width;
		if (x + width > r.right && x != r.left) {
			x = r.left;
			y += line_height;
		}
		if (y + line_height > r.bottom + ScaleGUITrad(4)) break;
		const int jitter = static_cast<int>((NameHash(word) + n) % 5) - 2;
		DrawString(x, x + width, y + ScaleGUITrad(jitter), word, RANSOM_COLOURS[(NameHash(word) + seed + n) % std::size(RANSOM_COLOURS)]);
		x += width + space;
		n++;
	}
}

/**
 * Draw a small picture of a clipboard, one cell per tile, x to the right and y down.
 * @param r Area to draw in.
 * @param clip The clipboard.
 */
static void DrawClipboardPicture(const Rect &r, const RailClipboard &clip)
{
	if (clip.width == 0 || clip.height == 0) return;
	const int cell = Clamp(std::min(r.Width() / clip.width, r.Height() / clip.height), 2, ScaleGUITrad(14));
	const int left = r.left + (r.Width() - cell * clip.width) / 2;
	const int top = r.top + (r.Height() - cell * clip.height) / 2;
	const PixelColour rail_colour = PC_LIGHT_YELLOW;

	for (const RailClipItem &item : clip.items) {
		const int x0 = left + item.x * cell;
		const int y0 = top + item.y * cell;
		const int x1 = x0 + cell - 1;
		const int y1 = y0 + cell - 1;
		const int mx = (x0 + x1) / 2;
		const int my = (y0 + y1) / 2;
		switch (item.kind) {
			case RailClipKind::Track:
				switch (static_cast<Track>(item.track)) {
					case TRACK_X: GfxDrawLine(x0, my, x1, my, rail_colour); break;
					case TRACK_Y: GfxDrawLine(mx, y0, mx, y1, rail_colour); break;
					case TRACK_UPPER: GfxDrawLine(x0, my, mx, y0, rail_colour); break;
					case TRACK_LOWER: GfxDrawLine(mx, y1, x1, my, rail_colour); break;
					case TRACK_LEFT: GfxDrawLine(mx, y0, x1, my, rail_colour); break;
					case TRACK_RIGHT: GfxDrawLine(x0, my, mx, y1, rail_colour); break;
					default: break;
				}
				break;

			case RailClipKind::Depot:
				GfxFillRect(x0 + 1, y0 + 1, x1 - 1, y1 - 1, PC_ORANGE);
				break;

			case RailClipKind::Bridge:
			case RailClipKind::Tunnel: {
				const int ex = left + item.end_x * cell + cell / 2;
				const int ey = top + item.end_y * cell + cell / 2;
				GfxDrawLine(mx, my, ex, ey, item.kind == RailClipKind::Bridge ? PC_LIGHT_BLUE : PC_DARK_GREY, 2, item.kind == RailClipKind::Tunnel ? 2 : 0);
				break;
			}

			case RailClipKind::Signal:
			case RailClipKind::BridgeSignal:
				GfxFillRect(mx - 1, my - 1, mx + 1, my + 1, PC_RED);
				break;

			default:
				break;
		}
	}
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The Grand Paste Derby                                                                                            */
/* ---------------------------------------------------------------------------------------------------------------- */

/** Names of the horses, one per kind of piece. */
static constexpr StringID HORSE_NAMES[RAIL_CLIP_KIND_COUNT] = {
	STR_RCP_DERBY_HORSE_TRACK, STR_RCP_DERBY_HORSE_DEPOT, STR_RCP_DERBY_HORSE_BRIDGE,
	STR_RCP_DERBY_HORSE_TUNNEL, STR_RCP_DERBY_HORSE_SIGNAL, STR_RCP_DERBY_HORSE_BRIDGE_SIGNAL,
};

/** Coat colours of the horses. */
static constexpr Colours HORSE_COLOURS[RAIL_CLIP_KIND_COUNT] = {
	Colours::Brown, Colours::Orange, Colours::Grey, Colours::DarkBlue, Colours::Red, Colours::Purple,
};

/** Why a race ended early. */
enum class DerbyStop : uint8_t {
	None,           ///< It did not.
	Player,         ///< The player stopped it.
	CompanyChanged, ///< The local company changed.
};

struct RailPasteDerbyWindow : Window {
	RailPasteJob job;
	RailPasteMapExecutor executor;
	uint pending_ticks = 0;        ///< Game ticks not yet given to the job.
	uint paused_ms = 0;            ///< Real time while paused not yet turned into ticks.
	uint anim_ms = 0;              ///< Time for the animation of the horses.
	DerbyStop stop = DerbyStop::None;
	bool networking;

	RailPasteDerbyWindow(WindowDesc &desc, TileIndex origin, const RailClipboard &clip) :
			Window(desc), job(PlanRailPaste(clip), RailPastePacing::ForNetwork(_networking)), executor(origin, _local_company), networking(_networking)
	{
		this->InitNested(0);
		this->UpdateStopButton();
	}

	void Close(int data = 0) override
	{
		this->job.Cancel();
		InvalidateWindowData(WindowClass::RailCopyPaste, 0);
		this->Window::Close(data);
	}

	bool IsRunning() const { return !this->job.IsFinished(); }

	void UpdateStopButton()
	{
		this->GetWidget<NWidgetCore>(WID_RPD_STOP)->SetString(this->IsRunning() ? STR_RCP_DERBY_STOP : STR_RCP_DERBY_LEAVE);
	}

	void StopRace(DerbyStop why)
	{
		if (!this->IsRunning()) return;
		this->stop = why;
		this->job.Cancel();
		this->UpdateStopButton();
		this->SetDirty();
		InvalidateWindowData(WindowClass::RailCopyPaste, 0);
	}

	void OnGameTick() override
	{
		this->pending_ticks++;
	}

	void OnRealtimeTick(uint delta_ms) override
	{
		this->anim_ms += delta_ms;
		if (!this->IsRunning()) {
			if ((this->anim_ms / 500) != ((this->anim_ms - delta_ms) / 500)) this->SetWidgetDirty(WID_RPD_RACETRACK);
			return;
		}

		if (_local_company != this->executor.company) {
			this->StopRace(DerbyStop::CompanyChanged);
			return;
		}

		/* Building while paused, when the game allows it, goes at the pace of real ticks. */
		if (_pause_mode.Any() && IsCommandAllowedWhilePaused(Commands::BuildRail)) {
			this->paused_ms += delta_ms;
			this->pending_ticks += this->paused_ms / MILLISECONDS_PER_TICK;
			this->paused_ms %= MILLISECONDS_PER_TICK;
		}

		this->job.Tick(this->executor, this->pending_ticks);
		this->pending_ticks = 0;

		if (!this->IsRunning()) {
			this->UpdateStopButton();
			InvalidateWindowData(WindowClass::RailCopyPaste, 0);
			if (this->job.GetFailed() == 0) {
				SndPlayFx(SND_1F_CONSTRUCTION_OTHER);
			}
		}
		this->SetDirty();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RPD_RACETRACK:
				size.width = std::max<uint>(size.width, ScaleGUITrad(420));
				size.height = static_cast<uint>(RAIL_CLIP_KIND_COUNT) * this->LaneHeight() + ScaleGUITrad(8) + this->CrowdHeight();
				break;

			case WID_RPD_COMMENTARY:
				size.height = 4 * GetCharacterHeight(FontSize::Normal) + ScaleGUITrad(12);
				break;
		}
	}

	int CrowdHeight() const
	{
		return ScaleGUITrad(12);
	}

	int LaneHeight() const
	{
		return GetCharacterHeight(FontSize::Normal) + ScaleGUITrad(18);
	}

	/** Draw a horse facing right, its nose at (x, base). */
	void DrawHorse(int x, int base, Colours coat, bool galloping, bool finished) const
	{
		const PixelColour body = GetColourGradient(coat, Shade::Normal);
		const PixelColour dark = GetColourGradient(coat, Shade::Darkest);
		const int s = ScaleGUITrad(1);
		const int frame = galloping ? (this->anim_ms / 120) % 2 : 0;
		/* Body, neck, head, tail and four legs. */
		GfxFillRect(x - 22 * s, base - 12 * s, x - 6 * s, base - 6 * s, body);
		GfxFillRect(x - 8 * s, base - 16 * s, x - 4 * s, base - 10 * s, body);
		GfxFillRect(x - 6 * s, base - 18 * s, x, base - 14 * s, body);
		GfxFillRect(x - 1 * s, base - 17 * s, x, base - 16 * s, dark);
		GfxFillRect(x - 26 * s, base - 12 * s, x - 22 * s, base - 10 * s, dark);
		GfxFillRect(x - 27 * s, base - 10 * s, x - 25 * s, base - 4 * s, dark);
		for (int leg = 0; leg < 4; leg++) {
			const int lx = x - (20 - leg * 4) * s;
			const int swing = ((leg + frame) % 2 == 0) ? -2 * s : 2 * s;
			GfxFillRect(lx + (galloping ? swing : 0), base - 6 * s, lx + (galloping ? swing : 0) + s, base, dark);
		}
		if (finished) {
			/* A rosette. */
			FillDisc(x - 14 * s, base - 15 * s, 3 * s, PC_RED);
			FillDisc(x - 14 * s, base - 15 * s, 1 * s, PC_YELLOW);
		}
	}

	/** The crowd along the top of the race track; it jumps when the horses run. */
	void DrawCrowd(const Rect &r) const
	{
		static constexpr Colours shirts[] = { Colours::Red, Colours::Yellow, Colours::LightBlue, Colours::Pink, Colours::White, Colours::Orange, Colours::Purple };
		const int s = ScaleGUITrad(1);
		const bool cheering = this->IsRunning();
		for (int i = 0, x = r.left + 3 * s; x < r.right - 3 * s; i++, x += 7 * s) {
			const int jump = cheering && ((this->anim_ms / 150 + i * 7) % 5 == 0) ? 2 * s : 0;
			const int base = r.top + 9 * s - jump;
			GfxFillRect(x, base - 4 * s, x + 4 * s, base, GetColourGradient(shirts[i % std::size(shirts)], Shade::Normal));
			GfxFillRect(x + s, base - 7 * s, x + 3 * s, base - 5 * s, GetColourGradient(Colours::Brown, Shade::Lighter));
		}
	}

	void DrawRaceTrack(const Rect &full) const
	{
		const int crowd_h = this->CrowdHeight();
		GfxFillRect(full.left, full.top, full.right, full.top + crowd_h - 1, PC_DARK_GREY);
		this->DrawCrowd(full);
		const Rect r{full.left, full.top + crowd_h, full.right, full.bottom};
		GfxFillRect(r, PC_GRASS_LAND);
		const int lane_h = this->LaneHeight();
		const int finish_x = r.right - ScaleGUITrad(12);
		const int start_x = r.left + ScaleGUITrad(40);
		const RailPastePhase phase = this->job.GetPhase();

		for (size_t k = 0; k < RAIL_CLIP_KIND_COUNT; k++) {
			const RailClipKind kind = static_cast<RailClipKind>(k);
			const RailPasteJob::Progress &p = this->job.GetProgress(kind);
			const int top = r.top + ScaleGUITrad(4) + static_cast<int>(k) * lane_h;
			const int base = top + lane_h - ScaleGUITrad(3);

			/* The rail of the lane, white with a tiny gap pattern. */
			GfxDrawLine(r.left, top + lane_h - 1, r.right, top + lane_h - 1, PC_WHITE, 1, 3);

			if (p.total == 0) {
				DrawString(r.left + ScaleGUITrad(4), r.right, top + ScaleGUITrad(1), GetString(STR_RCP_DERBY_SCRATCHED, HORSE_NAMES[k]), TextColour::FromString);
				continue;
			}

			const uint done = p.built + p.failed;
			const int x = start_x + static_cast<int>((static_cast<uint64_t>(finish_x - start_x) * done) / p.total);
			const bool lane_finished = done >= p.total;
			const bool galloping = this->IsRunning() && !lane_finished && GetRailPastePhase(kind) == phase;
			this->DrawHorse(x, base, HORSE_COLOURS[k], galloping, lane_finished);

			const std::string label = p.failed == 0
					? GetString(STR_RCP_DERBY_LANE, HORSE_NAMES[k], done, p.total)
					: GetString(STR_RCP_DERBY_LANE_DITCH, HORSE_NAMES[k], done, p.total, p.failed);
			DrawString(r.left + ScaleGUITrad(4), r.right, top + ScaleGUITrad(1), label, TextColour::FromString);
			/* The bookmakers give long odds to the horses with the most work. */
			DrawString(r.left, finish_x - ScaleGUITrad(10), top + ScaleGUITrad(1), GetString(STR_RCP_DERBY_ODDS, p.total, 1 + p.total / 7), TextColour::FromString, AlignmentH::End);
		}

		/* Chequered finish line. */
		for (int y = r.top; y <= r.bottom; y += ScaleGUITrad(4)) {
			const bool odd = ((y - r.top) / ScaleGUITrad(4)) % 2 != 0;
			GfxFillRect(finish_x + ScaleGUITrad(2), y, finish_x + ScaleGUITrad(4), y + ScaleGUITrad(3), odd ? PC_BLACK : PC_WHITE);
			GfxFillRect(finish_x + ScaleGUITrad(5), y, finish_x + ScaleGUITrad(7), y + ScaleGUITrad(3), odd ? PC_WHITE : PC_BLACK);
		}
	}

	std::string GetCommentary() const
	{
		if (this->stop != DerbyStop::None) {
			return GetString(this->stop == DerbyStop::CompanyChanged ? STR_RCP_DERBY_COMMENT_COMPANY : STR_RCP_DERBY_COMMENT_CANCELLED,
					this->job.GetBuilt(), this->job.GetTotal() - this->job.GetBuilt());
		}
		if (!this->IsRunning()) return GetString(STR_RCP_DERBY_COMMENT_FINISHED, this->job.GetBuilt(), this->job.GetFailed());
		switch (this->job.GetPhase()) {
			case RailPastePhase::TunnelsBridges: return GetString(STR_RCP_DERBY_COMMENT_BRIDGES);
			case RailPastePhase::TracksDepots: return GetString(STR_RCP_DERBY_COMMENT_TRACKS);
			default: return GetString(STR_RCP_DERBY_COMMENT_SIGNALS);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_RPD_RACETRACK:
				this->DrawRaceTrack(r);
				break;

			case WID_RPD_COMMENTARY: {
				const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
				int y = DrawStringMultiLine(ir.left, ir.right, ir.top, ir.bottom, this->GetCommentary(), TextColour::FromString, AlignmentH::Centre);
				y += ScaleGUITrad(2);
				DrawString(ir.left, ir.right, y, GetString(STR_RCP_DERBY_STATS, this->job.GetSent(), this->job.GetUnconfirmed(), this->job.GetFailed()), TextColour::FromString, AlignmentH::Centre);
				y += GetCharacterHeight(FontSize::Normal);
				const RailPastePacing pacing = RailPastePacing::ForNetwork(this->networking);
				DrawString(ir.left, ir.right, y + ScaleGUITrad(1), this->networking
						? GetString(STR_RCP_DERBY_PACE_NETWORK, pacing.ticks_per_command, pacing.max_unconfirmed)
						: GetString(STR_RCP_DERBY_PACE_LOCAL, pacing.commands_per_tick), TextColour::FromString, AlignmentH::Centre);
				break;
			}
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget != WID_RPD_STOP) return;
		if (this->IsRunning()) {
			this->StopRace(DerbyStop::Player);
		} else {
			this->Close();
		}
	}

	void Dump(format_target &buf) const
	{
		const char *state = this->IsRunning() ? "running" : (this->job.IsCancelled() ? "cancelled" : "finished");
		buf.format("{}|total={}|built={}|failed={}|sent={}|unconfirmed={}|max_unconfirmed={}|max_per_tick={}|phase={}",
				state, this->job.GetTotal(), this->job.GetBuilt(), this->job.GetFailed(), this->job.GetSent(), this->job.GetUnconfirmed(),
				this->job.GetMaxUnconfirmedSeen(), this->job.GetMaxCommandsInOneTick(), static_cast<uint>(this->job.GetPhase()));
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_paste_derby_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen, WID_RPD_CAPTION), SetStringTip(STR_RCP_DERBY_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen),
		NWidget(WWT_EMPTY, Colours::Invalid, WID_RPD_RACETRACK), SetPadding(4), SetFill(1, 0),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Cream, WID_RPD_COMMENTARY), SetFill(1, 0), EndContainer(),
	NWidget(WWT_PUSHTXTBTN, Colours::Red, WID_RPD_STOP), SetFill(1, 0), SetStringTip(STR_RCP_DERBY_STOP, STR_RCP_DERBY_STOP_TOOLTIP),
};

static WindowDesc _rail_paste_derby_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_paste_derby", 0, 0,
	WindowClass::RailPasteDerby, WindowClass::None,
	{},
	_nested_rail_paste_derby_widgets
);

static RailPasteDerbyWindow *GetDerbyWindow()
{
	return dynamic_cast<RailPasteDerbyWindow *>(FindWindowById(WindowClass::RailPasteDerby, 0));
}

static bool IsPasteRunning()
{
	const RailPasteDerbyWindow *w = GetDerbyWindow();
	return w != nullptr && w->IsRunning();
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The Rail Duplicator 3000                                                                                         */
/* ---------------------------------------------------------------------------------------------------------------- */

struct RailCopyPasteWindow : Window {
	enum class Mode : uint8_t { None, Copy, Paste };

	Mode mode = Mode::None;
	uint caption_index = 0;
	uint fortune_index = 0;
	uint colour_index = 0;
	uint button_colour_shift = 0;
	std::string report;

	const IntervalTimer<TimerWindow> caption_interval = {TimeType::Milliseconds(2500), [this](auto) {
		this->caption_index = (this->caption_index + 1) % std::size(CAPTIONS);
		this->SetWidgetDirty(WID_RCP_CAPTION);
	}};

	const IntervalTimer<TimerWindow> fortune_interval = {TimeType::Milliseconds(7000), [this](auto) {
		this->fortune_index = (this->fortune_index + 1 + InteractiveRandomRange(static_cast<uint>(std::size(FORTUNES)) - 1)) % std::size(FORTUNES);
		this->SetWidgetDirty(WID_RCP_FORTUNE);
	}};

	/** The background of the polaroid and fortune panels cycles through colours nobody agreed on. */
	const IntervalTimer<TimerWindow> colour_interval = {TimeType::Milliseconds(900), [this](auto) {
		this->colour_index = (this->colour_index + 1) % std::size(CHAOS_CYCLE_COLOURS);
		this->GetWidget<NWidgetCore>(WID_RCP_FORTUNE)->colour = CHAOS_CYCLE_COLOURS[this->colour_index];
		this->SetWidgetDirty(WID_RCP_FORTUNE);
	}};

	/** The buttons pass their colours down the staircase, so nobody gets too attached to one. */
	const IntervalTimer<TimerWindow> button_colour_interval = {TimeType::Milliseconds(1300), [this](auto) {
		this->button_colour_shift = (this->button_colour_shift + 1) % std::size(CHAOS_BUTTON_COLOURS);
		for (WidgetID w = WID_RCP_COPY; w <= WID_RCP_FORGET; w++) {
			this->GetWidget<NWidgetCore>(w)->colour = CHAOS_BUTTON_COLOURS[(w - WID_RCP_COPY + this->button_colour_shift) % std::size(CHAOS_BUTTON_COLOURS)];
			this->SetWidgetDirty(w);
		}
	}};

	RailCopyPasteWindow(WindowDesc &desc, WindowNumber number) : Window(desc)
	{
		this->fortune_index = InteractiveRandomRange(static_cast<uint>(std::size(FORTUNES)));
		this->report = GetString(STR_RCP_REPORT_IDLE);
		this->InitNested(number);
		this->UpdateButtons();
	}

	void Close(int data = 0) override
	{
		if (this->mode != Mode::None) ResetObjectToPlace();
		this->Window::Close(data);
	}

	void UpdateButtons()
	{
		this->SetWidgetDisabledState(WID_RCP_STOP, !IsPasteRunning());
		this->SetWidgetDirty(WID_RCP_STOP);
	}

	void SetReport(std::string text)
	{
		this->report = std::move(text);
		this->SetWidgetDirty(WID_RCP_REPORT);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_RCP_CAPTION) return GetString(CAPTIONS[this->caption_index]);
		return this->Window::GetWidgetString(widget, stringid);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RCP_CAPTION: {
				for (StringID s : CAPTIONS) size.width = std::max(size.width, GetStringBoundingBox(s).width + padding.width);
				break;
			}

			case WID_RCP_POLAROID:
				size.width = ScaleGUITrad(200);
				size.height = ScaleGUITrad(170);
				break;

			case WID_RCP_FORTUNE:
				size.width = ScaleGUITrad(220);
				size.height = ScaleGUITrad(170);
				break;

			case WID_RCP_INVENTORY:
			case WID_RCP_REPORT:
				size.height = 2 * GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.framerect.Vertical();
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_RCP_POLAROID: {
				/* A white frame with a thick bottom, as instant photographs have. */
				const int pad = ScaleGUITrad(6);
				const int caption_h = GetCharacterHeight(FontSize::Normal) + ScaleGUITrad(8);
				const Rect frame = r.Shrink(ScaleGUITrad(4));
				GfxFillRect(frame, PC_WHITE);
				/* Two strips of sticky tape hold it to the window. */
				GfxFillRect(frame.left - ScaleGUITrad(2), frame.top - ScaleGUITrad(3), frame.left + ScaleGUITrad(22), frame.top + ScaleGUITrad(4), PALETTE_TO_TRANSPARENT, FillRectMode::Recolour);
				GfxFillRect(frame.right - ScaleGUITrad(22), frame.top - ScaleGUITrad(3), frame.right + ScaleGUITrad(2), frame.top + ScaleGUITrad(4), PALETTE_TO_TRANSPARENT, FillRectMode::Recolour);
				const Rect photo{frame.left + pad, frame.top + pad, frame.right - pad, frame.bottom - caption_h};
				GfxFillRect(photo, PC_GRASS_LAND);
				DrawClipboardPicture(photo.Shrink(ScaleGUITrad(2)), _rail_clipboard);
				const std::string caption = _rail_clipboard.width == 0
						? GetString(STR_RCP_POLAROID_EMPTY)
						: GetString(STR_RCP_POLAROID_CAPTION, _rail_clipboard.width, _rail_clipboard.height);
				DrawString(frame.left, frame.right, photo.bottom + ScaleGUITrad(4), caption, TextColour::FromString, AlignmentH::Centre);
				break;
			}

			case WID_RCP_FORTUNE: {
				const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect).Shrink(ScaleGUITrad(4));
				DrawString(ir.left, ir.right, ir.top, STR_RCP_FORTUNE_HEADER, TextColour::FromString, AlignmentH::Centre);
				const int y = ir.top + GetCharacterHeight(FontSize::Normal);
				DrawRansomNote({ir.left, y + ScaleGUITrad(6), ir.right, ir.bottom}, GetString(FORTUNES[this->fortune_index]), this->fortune_index);
				break;
			}

			case WID_RCP_INVENTORY: {
				const auto counts = _rail_clipboard.CountKinds();
				const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
				DrawStringMultiLine(ir, GetString(STR_RCP_INVENTORY, counts[to_underlying(RailClipKind::Track)],
						counts[to_underlying(RailClipKind::Signal)] + counts[to_underlying(RailClipKind::BridgeSignal)],
						counts[to_underlying(RailClipKind::Depot)], counts[to_underlying(RailClipKind::Bridge)], counts[to_underlying(RailClipKind::Tunnel)]),
						TextColour::FromString, AlignmentH::Centre);
				break;
			}

			case WID_RCP_REPORT: {
				const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
				DrawStringMultiLine(ir, this->report, TextColour::FromString, AlignmentH::Centre);
				break;
			}
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_RCP_COPY:
				if (!Company::IsValidID(_local_company)) return;
				if (HandlePlacePushButton(this, WID_RCP_COPY, SPR_CURSOR_QUERY, HT_RECT)) {
					this->mode = Mode::Copy;
				}
				break;

			case WID_RCP_PASTE:
				if (!Company::IsValidID(_local_company)) return;
				if (_rail_clipboard.IsEmpty()) {
					ShowErrorMessage(GetEncodedString(STR_RCP_ERROR_EMPTY), GetEncodedString(STR_RCP_ERROR_EMPTY_DETAIL), WarningLevel::Info);
					return;
				}
				if (HandlePlacePushButton(this, WID_RCP_PASTE, SPR_CURSOR_MOUSE, HT_RECT)) {
					this->mode = Mode::Paste;
					SetTileSelectSize(_rail_clipboard.width, _rail_clipboard.height);
				}
				break;

			case WID_RCP_COSMOS:
				ShowRailPresetCosmos();
				break;

			case WID_RCP_STOP:
				if (RailPasteDerbyWindow *w = GetDerbyWindow(); w != nullptr) w->StopRace(DerbyStop::Player);
				break;

			case WID_RCP_FORGET:
				_rail_clipboard = {};
				this->SetReport(GetString(STR_RCP_REPORT_FORGOTTEN));
				this->SetDirty();
				break;
		}
	}

	void OnPlaceObject([[maybe_unused]] Point pt, TileIndex tile) override
	{
		switch (this->mode) {
			case Mode::Copy:
				VpStartPlaceSizing(tile, VPM_X_AND_Y, DDSP_COPY_RAIL_AREA);
				break;

			case Mode::Paste:
				if (IsPasteRunning()) {
					ShowErrorMessage(GetEncodedString(STR_RCP_ERROR_RACE_RUNNING), GetEncodedString(STR_RCP_ERROR_RACE_RUNNING_DETAIL), WarningLevel::Info);
					return;
				}
				StartRailPaste(tile);
				ResetObjectToPlace();
				break;

			default:
				break;
		}
	}

	void OnPlaceDrag(ViewportPlaceMethod select_method, [[maybe_unused]] ViewportDragDropSelectionProcess select_proc, Point pt) override
	{
		VpSelectTilesWithMethod(pt.x, pt.y, select_method);
	}

	void OnPlaceMouseUp([[maybe_unused]] ViewportPlaceMethod select_method, ViewportDragDropSelectionProcess select_proc, Point pt, TileIndex start_tile, TileIndex end_tile) override
	{
		if (pt.x == -1 || select_proc != DDSP_COPY_RAIL_AREA) return;
		this->CopyArea(start_tile, end_tile);
		ResetObjectToPlace();
	}

	void CopyArea(TileIndex start_tile, TileIndex end_tile)
	{
		_rail_clipboard = CopyRailArea(start_tile, end_tile, _local_company);
		if (_rail_clipboard.IsEmpty()) {
			this->SetReport(GetString(STR_RCP_REPORT_COPIED_NOTHING, _rail_clipboard.width, _rail_clipboard.height));
		} else {
			this->SetReport(GetString(STR_RCP_REPORT_COPIED, static_cast<uint>(_rail_clipboard.items.size()), _rail_clipboard.width, _rail_clipboard.height));
			SndPlayFx(SND_15_BEEP);
		}
		this->SetDirty();
		SetWindowDirty(WindowClass::RailPresetCosmos, 0);
	}

	void StartRailPaste(TileIndex tile);

	void OnPlaceObjectAbort() override
	{
		this->mode = Mode::None;
		this->RaiseWidget(WID_RCP_COPY);
		this->RaiseWidget(WID_RCP_PASTE);
		this->SetWidgetDirty(WID_RCP_COPY);
		this->SetWidgetDirty(WID_RCP_PASTE);
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->UpdateButtons();
		this->SetDirty();
	}

	static void ShowRailPresetCosmos();
};

void RailCopyPasteWindow::StartRailPaste(TileIndex tile)
{
	CloseWindowById(WindowClass::RailPasteDerby, 0);
	new RailPasteDerbyWindow(_rail_paste_derby_desc, tile, _rail_clipboard);
	this->SetReport(GetString(STR_RCP_REPORT_PASTE_STARTED));
	this->UpdateButtons();
}

/** One step of the staircase of buttons: a spacer of \a step indents, then the button. */
#define RCP_STAIR(step, colour, widget, label, tooltip) \
	NWidget(NWID_HORIZONTAL), SetPIP(0, 0, 0), \
		NWidget(NWID_SPACER), SetMinimalSize(28 * (step), 0), \
		NWidget(WWT_TEXTBTN, colour, widget), SetMinimalSize(150, 16), SetStringTip(label, tooltip), \
		NWidget(NWID_SPACER), SetFill(1, 0), \
	EndContainer()

static constexpr std::initializer_list<NWidgetPart> _nested_rail_copy_paste_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Pink),
		NWidget(WWT_CAPTION, Colours::Pink, WID_RCP_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::Pink),
		NWidget(WWT_STICKYBOX, Colours::Pink),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Mauve),
		NWidget(NWID_VERTICAL), SetPIP(2, 2, 4), SetPadding(4),
			NWidget(WWT_TEXT, Colours::Invalid, WID_RCP_LAW), SetFill(1, 0), SetStringTip(STR_RCP_LAW),
			/* By ancient law: ordered by the number of letters of their names, each a step further than the last. */
			RCP_STAIR(0, CHAOS_BUTTON_COLOURS[0], WID_RCP_COPY, STR_RCP_COPY, STR_RCP_COPY_TOOLTIP),
			RCP_STAIR(1, CHAOS_BUTTON_COLOURS[1], WID_RCP_PASTE, STR_RCP_PASTE, STR_RCP_PASTE_TOOLTIP),
			RCP_STAIR(2, CHAOS_BUTTON_COLOURS[2], WID_RCP_COSMOS, STR_RCP_COSMOS, STR_RCP_COSMOS_TOOLTIP),
			RCP_STAIR(3, CHAOS_BUTTON_COLOURS[3], WID_RCP_STOP, STR_RCP_STOP, STR_RCP_STOP_TOOLTIP),
			RCP_STAIR(4, CHAOS_BUTTON_COLOURS[4], WID_RCP_FORGET, STR_RCP_FORGET, STR_RCP_FORGET_TOOLTIP),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Brown, WID_RCP_POLAROID), SetToolTip(STR_RCP_POLAROID_TOOLTIP), EndContainer(),
		NWidget(WWT_PANEL, Colours::Mauve, WID_RCP_FORTUNE), SetFill(1, 1), SetToolTip(STR_RCP_FORTUNE_TOOLTIP), EndContainer(),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Yellow, WID_RCP_INVENTORY), SetFill(1, 0), EndContainer(),
	NWidget(WWT_PANEL, Colours::LightBlue, WID_RCP_REPORT), SetFill(1, 0), EndContainer(),
};

#undef RCP_STAIR

static WindowDesc _rail_copy_paste_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_copy_paste", 0, 0,
	WindowClass::RailCopyPaste, WindowClass::None,
	{},
	_nested_rail_copy_paste_widgets
);

/** Open the Rail Duplicator 3000. */
void ShowRailCopyPasteWindow()
{
	AllocateWindowDescFront<RailCopyPasteWindow>(_rail_copy_paste_desc, 0);
}

static RailCopyPasteWindow *GetDuplicatorWindow()
{
	return dynamic_cast<RailCopyPasteWindow *>(FindWindowById(WindowClass::RailCopyPaste, 0));
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* The Cosmos of Saved Ideas                                                                                        */
/* ---------------------------------------------------------------------------------------------------------------- */

struct RailPresetCosmosWindow : Window {
	std::vector<RailPreset> presets;  ///< All presets of the file.
	bool file_ok = true;              ///< The file can be written.
	uint file_version = RAIL_PRESETS_FILE_VERSION;
	int selected = -1;                ///< Selected preset, index into #presets.
	double angle_inner = 0.0;         ///< Rotation of the inner orbit, radians.
	double angle_outer = 0.0;         ///< Rotation of the outer orbit, radians.
	bool frozen = false;              ///< The mouse is in space: the cosmos holds its breath.
	uint cosmic_ms = 0;               ///< Time of the cosmos, for the comet.
	bool launch_global = false;       ///< Orbit of the preset being named.
	std::string pending_delete;       ///< Name of the planet awaiting its supernova.

	RailPresetCosmosWindow(WindowDesc &desc, WindowNumber number) : Window(desc)
	{
		this->Reload();
		this->InitNested(number);
		this->UpdateButtons();
	}

	void Reload()
	{
		RailPresetsParseResult result = LoadRailPresetsFile();
		this->file_ok = result.ok;
		this->file_version = result.version;
		this->presets = std::move(result.presets);
		if (this->selected >= static_cast<int>(this->presets.size())) this->selected = -1;
	}

	std::vector<size_t> Orbit(bool global) const
	{
		std::vector<size_t> list;
		for (size_t i : VisibleRailPresets(this->presets, GetRailPresetGameId())) {
			if (this->presets[i].IsGlobal() == global) list.push_back(i);
		}
		return list;
	}

	void UpdateButtons()
	{
		const bool have_selection = this->selected >= 0;
		this->SetWidgetDisabledState(WID_RPC_LAUNCH_INNER, !this->file_ok);
		this->SetWidgetDisabledState(WID_RPC_LAUNCH_OUTER, !this->file_ok);
		this->SetWidgetDisabledState(WID_RPC_SWALLOW, !have_selection);
		this->SetWidgetDisabledState(WID_RPC_SUPERNOVA, !have_selection || !this->file_ok);
		this->SetDirty();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RPC_SPACE:
				size.width = std::max<uint>(size.width, ScaleGUITrad(460));
				size.height = std::max<uint>(size.height, ScaleGUITrad(300));
				break;

			case WID_RPC_STATUS:
				size.height = 2 * GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.framerect.Vertical();
				break;
		}
	}

	/** Centre and orbit radii of the space widget. */
	struct Geometry {
		int cx, cy;
		int inner_rx, inner_ry;
		int outer_rx, outer_ry;
	};

	Geometry GetGeometry(const Rect &r) const
	{
		Geometry g;
		g.cx = (r.left + r.right) / 2;
		g.cy = (r.top + r.bottom) / 2;
		g.outer_rx = r.Width() / 2 - ScaleGUITrad(40);
		g.outer_ry = r.Height() / 2 - ScaleGUITrad(26);
		g.inner_rx = g.outer_rx * 5 / 11;
		g.inner_ry = g.outer_ry * 5 / 11;
		return g;
	}

	/** Planets with their positions in the space widget. */
	struct Planet {
		size_t preset;
		int x, y, radius;
	};

	std::vector<Planet> GetPlanets(const Rect &r) const
	{
		const Geometry g = this->GetGeometry(r);
		std::vector<Planet> planets;
		for (bool global : { false, true }) {
			const std::vector<size_t> orbit = this->Orbit(global);
			for (size_t n = 0; n < orbit.size(); n++) {
				const double a = (global ? this->angle_outer : this->angle_inner) + 2 * std::numbers::pi * n / orbit.size();
				Planet p;
				p.preset = orbit[n];
				p.x = g.cx + static_cast<int>((global ? g.outer_rx : g.inner_rx) * std::cos(a));
				p.y = g.cy + static_cast<int>((global ? g.outer_ry : g.inner_ry) * std::sin(a));
				const size_t items = this->presets[orbit[n]].clipboard.items.size();
				p.radius = ScaleGUITrad(5 + std::min<int>(6, FindLastBit(items | 1) / 2));
				planets.push_back(p);
			}
		}
		return planets;
	}

	void DrawSpace(const Rect &r) const
	{
		GfxFillRect(r, PC_BLACK);
		/* Stars that are always where they were. */
		for (uint i = 0; i < 90; i++) {
			const uint h = NameHash(fmt::format("star{}", i));
			const int x = r.left + static_cast<int>(h % std::max(1, r.Width()));
			const int y = r.top + static_cast<int>((h / 7919) % std::max(1, r.Height()));
			GfxFillRect(x, y, x, y, (h & 3) == 0 ? PC_YELLOW : PC_WHITE);
		}

		/* Now and then a comet passes. Nobody knows where it goes. */
		const uint comet_phase = this->cosmic_ms % 9000;
		if (comet_phase < 1600) {
			const int cx = r.left + static_cast<int>(static_cast<int64_t>(r.Width() + ScaleGUITrad(60)) * comet_phase / 1600) - ScaleGUITrad(30);
			const int cy = r.top + ScaleGUITrad(20) + static_cast<int>(comet_phase / 40);
			GfxDrawLine(cx - ScaleGUITrad(26), cy - ScaleGUITrad(8), cx, cy, PC_LIGHT_BLUE, ScaleGUITrad(1));
			FillDisc(cx, cy, ScaleGUITrad(2), PC_WHITE);
		}

		const Geometry g = this->GetGeometry(r);
		DrawRing(g.cx, g.cy, g.inner_rx, g.inner_ry, PC_DARK_GREY, 90);
		DrawRing(g.cx, g.cy, g.outer_rx, g.outer_ry, PC_DARK_GREY, 160);

		/* The sun: the clipboard. It grows with what it holds. */
		const int sun_r = ScaleGUITrad(14 + std::min<int>(10, FindLastBit(_rail_clipboard.items.size() | 1)));
		FillDisc(g.cx, g.cy, sun_r + ScaleGUITrad(3), PC_ORANGE);
		FillDisc(g.cx, g.cy, sun_r, PC_YELLOW);
		DrawString(g.cx - sun_r, g.cx + sun_r, g.cy - GetCharacterHeight(FontSize::Normal) / 2, STR_RCP_COSMOS_SUN, TextColour::FromString, AlignmentH::Centre);

		const std::vector<Planet> planets = this->GetPlanets(r);
		if (planets.empty()) {
			DrawString(r.left, r.right, r.bottom - GetCharacterHeight(FontSize::Normal) - ScaleGUITrad(4), STR_RCP_COSMOS_EMPTY, TextColour::FromString, AlignmentH::Centre);
		}
		for (const Planet &p : planets) {
			const RailPreset &preset = this->presets[p.preset];
			const Colours colour = PLANET_COLOURS[NameHash(preset.name) % std::size(PLANET_COLOURS)];
			const bool sel = static_cast<int>(p.preset) == this->selected;
			if (sel) FillDisc(p.x, p.y, p.radius + ScaleGUITrad(3), PC_WHITE);
			FillDisc(p.x, p.y, p.radius, GetColourGradient(colour, Shade::Normal));
			FillDisc(p.x - p.radius / 3, p.y - p.radius / 3, std::max(1, p.radius / 3), GetColourGradient(colour, Shade::Lightest));
			const int w = GetStringBoundingBox(preset.name, FontSize::Small).width;
			DrawString(p.x - w / 2 - ScaleGUITrad(30), p.x + w / 2 + ScaleGUITrad(30), p.y + p.radius + ScaleGUITrad(1), preset.name,
					sel ? TextColour::White : TextColour::Grey, AlignmentH::Centre, false, FontSize::Small);
		}

		if (this->frozen) {
			DrawString(r.left + ScaleGUITrad(4), r.right, r.top + ScaleGUITrad(2), STR_RCP_COSMOS_HOLDING_BREATH, TextColour::FromString);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_RPC_SPACE:
				this->DrawSpace(r);
				break;

			case WID_RPC_STATUS: {
				const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
				std::string text;
				if (!this->file_ok) {
					text = GetString(STR_RCP_COSMOS_STATUS_BROKEN, this->file_version);
				} else if (this->selected < 0) {
					text = GetString(STR_RCP_COSMOS_STATUS_NONE, static_cast<uint>(this->Orbit(false).size()), static_cast<uint>(this->Orbit(true).size()));
				} else {
					const RailPreset &p = this->presets[this->selected];
					text = GetString(STR_RCP_COSMOS_STATUS_SELECTED, p.name, p.IsGlobal() ? STR_RCP_COSMOS_ORBIT_OUTER : STR_RCP_COSMOS_ORBIT_INNER,
							static_cast<uint>(p.clipboard.items.size()), p.clipboard.width, p.clipboard.height);
				}
				DrawStringMultiLine(ir, text, TextColour::FromString, AlignmentH::Centre);
				break;
			}
		}
	}

	void OnRealtimeTick(uint delta_ms) override
	{
		if (this->frozen) return;
		this->cosmic_ms += delta_ms;
		this->angle_inner += delta_ms * 0.00060;
		this->angle_outer -= delta_ms * 0.00025;
		this->SetWidgetDirty(WID_RPC_SPACE);
	}

	void OnMouseOver(Point pt, WidgetID widget) override
	{
		const bool frozen = pt.x >= 0 && widget == WID_RPC_SPACE;
		if (frozen != this->frozen) {
			this->frozen = frozen;
			this->SetWidgetDirty(WID_RPC_SPACE);
		}
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_RPC_SPACE: {
				const NWidgetBase *nw = this->GetWidget<NWidgetBase>(WID_RPC_SPACE);
				const Rect r = nw->GetCurrentRect();
				int best = -1;
				int best_dist = std::numeric_limits<int>::max();
				for (const Planet &p : this->GetPlanets(r)) {
					const int dx = pt.x - p.x;
					const int dy = pt.y - p.y;
					const int dist = dx * dx + dy * dy;
					const int reach = p.radius + ScaleGUITrad(6);
					if (dist <= reach * reach && dist < best_dist) {
						best = static_cast<int>(p.preset);
						best_dist = dist;
					}
				}
				this->selected = best;
				if (best >= 0) SndPlayFx(SND_15_BEEP);
				this->UpdateButtons();
				break;
			}

			case WID_RPC_LAUNCH_INNER:
			case WID_RPC_LAUNCH_OUTER:
				if (_rail_clipboard.IsEmpty()) {
					ShowErrorMessage(GetEncodedString(STR_RCP_ERROR_EMPTY), GetEncodedString(STR_RCP_ERROR_EMPTY_DETAIL), WarningLevel::Info);
					return;
				}
				this->launch_global = widget == WID_RPC_LAUNCH_OUTER;
				ShowQueryString(std::string_view{}, STR_RCP_COSMOS_NAME_QUERY, 64, this, CS_ALPHANUMERAL, {QueryStringFlag::LengthIsInChars});
				break;

			case WID_RPC_SWALLOW: {
				if (this->selected < 0) return;
				const RailPreset &p = this->presets[this->selected];
				_rail_clipboard = p.clipboard;
				if (RailCopyPasteWindow *w = GetDuplicatorWindow(); w != nullptr) {
					w->SetReport(GetString(STR_RCP_REPORT_LOADED, p.name));
					w->SetDirty();
				}
				SndPlayFx(SND_1F_CONSTRUCTION_OTHER);
				this->SetDirty();
				break;
			}

			case WID_RPC_SUPERNOVA:
				if (this->selected < 0) return;
				this->pending_delete = this->presets[this->selected].name;
				ShowQuery(GetEncodedString(STR_RCP_COSMOS_SUPERNOVA_QUERY_CAPTION), GetEncodedString(STR_RCP_COSMOS_SUPERNOVA_QUERY, this->pending_delete),
						this, SupernovaCallback);
				break;
		}
	}

	bool Save()
	{
		if (SaveRailPresetsFile(this->presets)) return true;
		ShowErrorMessage(GetEncodedString(STR_RCP_COSMOS_ERROR_SAVE), GetEncodedString(STR_RCP_COSMOS_ERROR_SAVE_DETAIL), WarningLevel::Error);
		return false;
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		if (!str.has_value()) return;
		const std::string name = SanitiseRailPresetName(*str);
		if (name.empty() || _rail_clipboard.IsEmpty()) return;

		/* Another game may have written the file meanwhile. */
		this->Reload();
		if (!this->file_ok) {
			this->UpdateButtons();
			return;
		}
		RailPreset preset;
		preset.name = name;
		preset.game_id = this->launch_global ? 0 : GetRailPresetGameId();
		preset.clipboard = _rail_clipboard;
		this->presets.push_back(std::move(preset));
		this->selected = static_cast<int>(this->presets.size()) - 1;
		this->Save();
		SndPlayFx(SND_1F_CONSTRUCTION_OTHER);
		this->UpdateButtons();
	}

	static void SupernovaCallback(Window *w, bool confirmed)
	{
		if (!confirmed) return;
		RailPresetCosmosWindow *cw = static_cast<RailPresetCosmosWindow *>(w);
		const RailPreset target = cw->selected >= 0 ? cw->presets[cw->selected] : RailPreset{};
		cw->Reload();
		if (!cw->file_ok) {
			cw->UpdateButtons();
			return;
		}
		auto it = std::find(cw->presets.begin(), cw->presets.end(), target);
		if (it != cw->presets.end()) {
			cw->presets.erase(it);
			cw->Save();
			SndPlayFx(SND_12_EXPLOSION);
		}
		cw->selected = -1;
		cw->UpdateButtons();
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->Reload();
		this->UpdateButtons();
	}

	/** Planets for the debug bridge: 'index:global:name@x,y;' in screen coordinates. */
	void DumpPlanets(format_target &buf) const
	{
		const Rect r = this->GetWidget<NWidgetBase>(WID_RPC_SPACE)->GetCurrentRect();
		for (const Planet &p : this->GetPlanets(r)) {
			buf.format("{}:{}:{}@{},{};", p.preset, this->presets[p.preset].IsGlobal() ? 1 : 0, this->presets[p.preset].name, this->left + p.x, this->top + p.y);
		}
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_preset_cosmos_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkBlue),
		NWidget(WWT_CAPTION, Colours::DarkBlue, WID_RPC_CAPTION), SetStringTip(STR_RCP_COSMOS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::DarkBlue),
	EndContainer(),
	/* The controls sit in the four corners of the universe. */
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PUSHTXTBTN, Colours::Green, WID_RPC_LAUNCH_INNER), SetStringTip(STR_RCP_COSMOS_LAUNCH_INNER, STR_RCP_COSMOS_LAUNCH_INNER_TOOLTIP),
		NWidget(WWT_PANEL, Colours::DarkBlue), SetFill(1, 1), EndContainer(),
		NWidget(WWT_PUSHTXTBTN, Colours::LightBlue, WID_RPC_LAUNCH_OUTER), SetStringTip(STR_RCP_COSMOS_LAUNCH_OUTER, STR_RCP_COSMOS_LAUNCH_OUTER_TOOLTIP),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkBlue),
		NWidget(WWT_EMPTY, Colours::Invalid, WID_RPC_SPACE), SetFill(1, 1), SetToolTip(STR_RCP_COSMOS_SPACE_TOOLTIP),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PUSHTXTBTN, Colours::Yellow, WID_RPC_SWALLOW), SetStringTip(STR_RCP_COSMOS_SWALLOW, STR_RCP_COSMOS_SWALLOW_TOOLTIP),
		NWidget(WWT_PANEL, Colours::DarkBlue), SetFill(1, 1), EndContainer(),
		NWidget(WWT_PUSHTXTBTN, Colours::Red, WID_RPC_SUPERNOVA), SetStringTip(STR_RCP_COSMOS_SUPERNOVA, STR_RCP_COSMOS_SUPERNOVA_TOOLTIP),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkBlue, WID_RPC_STATUS), SetFill(1, 0), EndContainer(),
};

static WindowDesc _rail_preset_cosmos_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_preset_cosmos", 0, 0,
	WindowClass::RailPresetCosmos, WindowClass::None,
	{},
	_nested_rail_preset_cosmos_widgets
);

void RailCopyPasteWindow::ShowRailPresetCosmos()
{
	AllocateWindowDescFront<RailPresetCosmosWindow>(_rail_preset_cosmos_desc, 0);
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* Debug bridge                                                                                                     */
/* ---------------------------------------------------------------------------------------------------------------- */

static std::string DumpRailCopyPasteState()
{
	format_buffer buf;
	const auto counts = _rail_clipboard.CountKinds();
	buf.format("clip={}x{}:{}", _rail_clipboard.width, _rail_clipboard.height, _rail_clipboard.items.size());
	for (uint c : counts) buf.format(",{}", c);
	buf.format("|game_id={:08X}|", GetRailPresetGameId());
	if (const RailPasteDerbyWindow *w = GetDerbyWindow(); w != nullptr) {
		w->Dump(buf);
	} else {
		buf.append("no_paste");
	}
	return buf.to_string();
}

static std::string DumpRailPresetPlanets()
{
	format_buffer buf;
	if (const RailPresetCosmosWindow *w = dynamic_cast<const RailPresetCosmosWindow *>(FindWindowById(WindowClass::RailPresetCosmos, 0)); w != nullptr) {
		w->DumpPlanets(buf);
	}
	return buf.to_string();
}

DEBUG_BRIDGE_WATCH("railclip.state", DumpRailCopyPasteState());
DEBUG_BRIDGE_WATCH("railclip.planets", DumpRailPresetPlanets());
