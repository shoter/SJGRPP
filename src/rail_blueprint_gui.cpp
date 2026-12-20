/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_blueprint_gui.cpp Copy and paste of railways: the window of the paste tool and the blueprint library. */

#include "stdafx.h"
#include "rail_blueprint_func.h"
#include "rail_blueprint_store.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "core/geometry_func.hpp"
#include "debug_bridge.h"
#include "dropdown_func.h"
#include "dropdown_type.h"
#include "error.h"
#include "gfx_func.h"
#include "hotkeys.h"
#include "palette_func.h"
#include "querystring_gui.h"
#include "sound_func.h"
#include "string_func.h"
#include "strings_func.h"
#include "textbuf_gui.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/rail_widget.h"

#include "table/sprites.h"
#include "table/strings.h"

#include <ctime>

#include "safeguards.h"

/**
 * Draw the picture of a button of the rail toolbar for which the base graphics have no sprite.
 * @param icon 0: copy, 1: paste, 2: library.
 * @param r The button.
 * @param disabled Whether the button is disabled.
 */
void DrawRailBlueprintIcon(int icon, const Rect &r, bool disabled)
{
	const int u = std::max(1, ScaleGUITrad(1));
	/* The picture is drawn in a box of 14 x 14 units in the middle of the button. */
	const int ox = r.left + (r.Width() - 14 * u) / 2;
	const int oy = r.top + (r.Height() - 14 * u) / 2;
	const PixelColour ink = disabled ? PC_GREY : PC_BLACK;
	const PixelColour paper = disabled ? PixelColour{GREY_SCALE(12)} : PC_WHITE;

	auto box = [&](int x1, int y1, int x2, int y2, PixelColour fill) {
		const Rect b{ox + x1 * u, oy + y1 * u, ox + x2 * u - 1, oy + y2 * u - 1};
		GfxFillRect(b, ink);
		GfxFillRect(b.Shrink(u), fill);
	};
	auto bar = [&](int x1, int y1, int x2, int y2, PixelColour fill) {
		GfxFillRect(ox + x1 * u, oy + y1 * u, ox + x2 * u - 1, oy + y2 * u - 1, fill);
	};

	switch (icon) {
		case 0: // Two sheets, one over the other.
			box(1, 1, 9, 10, paper);
			box(5, 4, 13, 13, paper);
			bar(7, 7, 11, 8, ink);
			bar(7, 9, 11, 10, ink);
			break;

		case 1: // A clipboard with a sheet.
			box(2, 2, 12, 14, PixelColour{0x56});
			box(5, 0, 9, 4, PC_GREY);
			box(4, 5, 10, 12, paper);
			bar(6, 7, 8, 8, ink);
			bar(6, 9, 8, 10, ink);
			break;

		default: // A list: three lines with a small picture each.
			for (int row = 0; row < 3; row++) {
				box(1, 1 + row * 4, 5, 5 + row * 4, paper);
				bar(6, 2 + row * 4, 13, 4 + row * 4, ink);
			}
			break;
	}
}

/**
 * Draw a blueprint as on the map, seen from above: the northern corner at the top.
 * @param bp The blueprint.
 * @param r Where to draw; the drawing is as large as fits.
 */
void DrawRailBlueprintSketch(const RailBlueprint &bp, const Rect &r)
{
	GfxFillRect(r, PC_BLACK);
	if (bp.IsEmpty() || r.Width() < 8 || r.Height() < 8) return;

	DrawPixelInfo tmp_dpi;
	if (!FillDrawPixelInfo(&tmp_dpi, r)) return;
	AutoRestoreBackup dpi_backup(_cur_dpi, &tmp_dpi);

	/* Positions are in quarter tiles. A tile is a diamond of 8 by 4 steps on the screen, as on the map. */
	const int margin = ScaleGUITrad(3);
	const double span = static_cast<double>(bp.width) + bp.height;
	const double step = std::min({(r.Width() - 2 * margin) / (4.0 * span), (r.Height() - 2 * margin) / (2.0 * span), static_cast<double>(ScaleGUITrad(4))});
	const double x0 = (r.Width() - 4.0 * span * step) / 2 + 4.0 * bp.width * step;
	const double y0 = (r.Height() - 2.0 * span * step) / 2;
	auto px = [&](int qx, int qy) -> Point {
		return {static_cast<int>(x0 + (qy - qx) * step + 0.5), static_cast<int>(y0 + (qx + qy) * step / 2 + 0.5)};
	};

	/* The land: the area of the blueprint, with the tiles marked if they are large enough to tell apart. */
	const int qw = bp.width * 4;
	const int qh = bp.height * 4;
	const Point corners[] = {px(0, 0), px(0, qh), px(qw, qh), px(qw, 0)};
	GfxFillPolygon(corners, PC_ROUGH_LAND);
	if (step * 8 >= ScaleGUITrad(8)) {
		for (int x = 0; x <= bp.width; x++) {
			const Point a = px(x * 4, 0), b = px(x * 4, qh);
			GfxDrawLine(a.x, a.y, b.x, b.y, PC_GRASS_LAND);
		}
		for (int y = 0; y <= bp.height; y++) {
			const Point a = px(0, y * 4), b = px(qw, y * 4);
			GfxDrawLine(a.x, a.y, b.x, b.y, PC_GRASS_LAND);
		}
	}

	const int thin = std::clamp(static_cast<int>(step * 0.6), 1, ScaleGUITrad(2));
	const int thick = thin + std::max(1, thin / 2) + 1;
	const int blob = std::max(1, static_cast<int>(step * 0.9));

	const std::vector<RailBlueprintSketchLine> lines = SketchRailBlueprint(bp);
	/* What is on top is drawn last: tunnels are under everything, signals stand on the track. */
	static constexpr RailBlueprintSketchKind order[] = {
		RailBlueprintSketchKind::Tunnel, RailBlueprintSketchKind::Track, RailBlueprintSketchKind::Bridge,
		RailBlueprintSketchKind::Depot, RailBlueprintSketchKind::Signal,
	};
	for (RailBlueprintSketchKind kind : order) {
		for (const RailBlueprintSketchLine &line : lines) {
			if (line.kind != kind) continue;
			const Point a = px(line.x1, line.y1);
			const Point b = px(line.x2, line.y2);
			switch (kind) {
				case RailBlueprintSketchKind::Tunnel:
					GfxDrawLine(a.x, a.y, b.x, b.y, PC_ORANGE, thick, std::max(2, thick * 2));
					GfxFillRect(a.x - blob, a.y - blob, a.x + blob, a.y + blob, PC_ORANGE);
					GfxFillRect(b.x - blob, b.y - blob, b.x + blob, b.y + blob, PC_ORANGE);
					break;

				case RailBlueprintSketchKind::Track:
					GfxDrawLine(a.x, a.y, b.x, b.y, PC_WHITE, thin);
					break;

				case RailBlueprintSketchKind::Bridge:
					GfxDrawLine(a.x, a.y, b.x, b.y, PC_LIGHT_BLUE, thick);
					GfxFillRect(a.x - blob, a.y - blob, a.x + blob, a.y + blob, PC_LIGHT_BLUE);
					GfxFillRect(b.x - blob, b.y - blob, b.x + blob, b.y + blob, PC_LIGHT_BLUE);
					break;

				case RailBlueprintSketchKind::Depot:
					GfxDrawLine(a.x, a.y, b.x, b.y, PC_YELLOW, thin);
					GfxFillRect(a.x - blob, a.y - blob, a.x + blob, a.y + blob, PC_YELLOW);
					break;

				case RailBlueprintSketchKind::Signal: {
					const int dot = std::max(1, blob / 2);
					GfxDrawLine(a.x, a.y, b.x, b.y, PC_RED, 1);
					GfxFillRect(b.x - dot, b.y - dot, b.x + dot, b.y + dot, PC_RED);
					break;
				}
			}
		}
	}
}

/** The text with the size and number of pieces of a blueprint. */
static std::string GetBlueprintInfoString(const RailBlueprint &bp)
{
	if (bp.IsEmpty()) return GetString(STR_RAIL_PASTE_INFO_EMPTY);
	return GetString(STR_RAIL_PASTE_INFO, bp.width, bp.height, bp.CountPieces());
}

static void ShowRailBlueprintLibraryForSaving();

/** Window that shows what the paste tool builds, turns it and shows how far building is. */
struct RailPasteWindow : public PickerWindowBase {
	RailPasteWindow(WindowDesc &desc, Window *parent) : PickerWindowBase(desc, parent)
	{
		this->InitNested(0);
		this->OnInvalidateData();
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		const bool empty = GetRailClipboard().IsEmpty();
		this->SetWidgetsDisabledState(empty, WID_RP_ROTATE_LEFT, WID_RP_ROTATE_RIGHT, WID_RP_SAVE);
		this->SetDirty();
	}

	void OnPaint() override
	{
		this->SetWidgetDisabledState(WID_RP_CANCEL, GetRailPasteStatus().state != RailPasteState::Running);
		this->DrawWidgets();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RP_PREVIEW:
				size.width = std::max<uint>(size.width, ScaleGUITrad(180));
				size.height = std::max<uint>(size.height, ScaleGUITrad(96));
				break;

			case WID_RP_STATUS: {
				/* The widest text it shows, so the window does not change its size while building. */
				Dimension d = GetStringBoundingBox(GetString(STR_RAIL_PASTE_STATUS_FINISHED, RAIL_BLUEPRINT_MAX_ITEMS, RAIL_BLUEPRINT_MAX_ITEMS, RAIL_BLUEPRINT_MAX_ITEMS));
				d = maxdim(d, GetStringBoundingBox(STR_RAIL_PASTE_STATUS_IDLE));
				size.width = std::max(size.width, d.width + padding.width);
				break;
			}

			default:
				break;
		}
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_RP_INFO:
				return GetBlueprintInfoString(GetRailClipboard());

			case WID_RP_STATUS: {
				const RailPasteStatus &s = GetRailPasteStatus();
				switch (s.state) {
					case RailPasteState::Running:
						return GetString(s.paused ? STR_RAIL_PASTE_STATUS_PAUSED : STR_RAIL_PASTE_STATUS_RUNNING, s.done, s.total);
					case RailPasteState::Finished:
						return GetString(STR_RAIL_PASTE_STATUS_FINISHED, s.built, s.skipped, s.failed);
					case RailPasteState::NoMoney:
						return GetString(STR_RAIL_PASTE_STATUS_NO_MONEY, s.built, s.total);
					case RailPasteState::Cancelled:
						return GetString(STR_RAIL_PASTE_STATUS_CANCELLED, s.built, s.total);
					default:
						return GetString(STR_RAIL_PASTE_STATUS_IDLE);
				}
			}

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_RP_PREVIEW) return;
		DrawRailBlueprintSketch(GetRailClipboard(), r.Shrink(WidgetDimensions::scaled.bevel));
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_RP_ROTATE_LEFT:
			case WID_RP_ROTATE_RIGHT:
				RotateRailClipboard(widget == WID_RP_ROTATE_RIGHT ? 1 : -1);
				break;

			case WID_RP_CANCEL:
				CancelRailPaste();
				break;

			case WID_RP_SAVE:
				ShowRailBlueprintLibraryForSaving();
				break;

			case WID_RP_LIBRARY:
				ShowRailBlueprintLibrary();
				break;

			default:
				break;
		}
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_paste_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RAIL_PASTE_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen),
		NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(WidgetDimensions::unscaled.picker),
			NWidget(WWT_INSET, Colours::DarkGreen, WID_RP_PREVIEW), SetFill(1, 1), SetToolTip(STR_RAIL_PASTE_PREVIEW_TOOLTIP), EndContainer(),
			NWidget(WWT_TEXT, Colours::Invalid, WID_RP_INFO), SetFill(1, 0), SetAlignment(AlignmentH::Centre), SetToolTip(STR_RAIL_PASTE_PREVIEW_TOOLTIP),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_ROTATE_LEFT), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_ROTATE_LEFT, STR_RAIL_PASTE_ROTATE_LEFT_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_ROTATE_RIGHT), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_ROTATE_RIGHT, STR_RAIL_PASTE_ROTATE_RIGHT_TOOLTIP),
			EndContainer(),
			NWidget(WWT_TEXT, Colours::Invalid, WID_RP_STATUS), SetFill(1, 0), SetAlignment(AlignmentH::Centre), SetToolTip(STR_RAIL_PASTE_STATUS_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_CANCEL), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_CANCEL, STR_RAIL_PASTE_CANCEL_TOOLTIP),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_SAVE), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_SAVE, STR_RAIL_PASTE_SAVE_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_LIBRARY), SetFill(1, 0), SetStringTip(STR_RAIL_PASTE_LIBRARY, STR_RAIL_PASTE_LIBRARY_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
};

static WindowDesc _rail_paste_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, nullptr, 0, 0,
	WindowClass::RailPaste, WindowClass::BuildToolbar,
	WindowDefaultFlag::Construction,
	_nested_rail_paste_widgets
);

/** Open the window of the paste tool. */
void ShowRailPasteWindow(Window *parent)
{
	if (BringWindowToFrontById(WindowClass::RailPaste, 0) != nullptr) return;
	const Window *paste = new RailPasteWindow(_rail_paste_desc, parent);

	/* The paste window opens under the toolbar, where the blueprints may be already: move those out from under it,
	 * to its right if there is room and else below it. */
	Window *lib = FindWindowById(WindowClass::RailBlueprints, 0);
	if (lib == nullptr) return;
	const bool overlap = lib->left < paste->left + paste->width && paste->left < lib->left + lib->width &&
			lib->top < paste->top + paste->height && paste->top < lib->top + lib->height;
	if (!overlap) return;

	int left = lib->left;
	int top = lib->top;
	if (paste->left + paste->width + lib->width <= _screen.width) {
		left = paste->left + paste->width;
	} else if (paste->top + paste->height + lib->height <= _screen.height) {
		top = paste->top + paste->height;
	} else {
		return;
	}
	lib->SetDirty();
	lib->left = left;
	lib->top = top;
	lib->SetDirty();
}

/** The blueprint library: the presets of the player, with a drawing of the selected one. */
struct RailBlueprintLibraryWindow : public Window {
	/** What the text the player is asked for is used for. */
	enum class Query : uint8_t {
		None,
		SaveName,   ///< Name of a new preset.
		Rename,     ///< New name of the selected preset.
		NewFolder,  ///< Name of a new folder for the selected preset.
	};

	/* What the list shows is kept while the program runs. */
	static inline RailBlueprintScope scope = RailBlueprintScope::All;
	static inline RailBlueprintSort sort = RailBlueprintSort::Name;
	static inline bool descending = false;
	static inline std::optional<std::string> folder_filter;

	static constexpr std::initializer_list<StringID> sorter_names = {
		STR_RAIL_BLUEPRINTS_SORT_NAME,
		STR_RAIL_BLUEPRINTS_SORT_DATE,
		STR_RAIL_BLUEPRINTS_SORT_SIZE,
	};

	static constexpr int FOLDER_ALL = -2;  ///< Drop down list of folders: every folder.
	static constexpr int FOLDER_NONE = -4; ///< Drop down list of folders: no folder (not -1: that is what a divider has).
	static constexpr int FOLDER_NEW = -3;  ///< Drop down list of folders: a folder with a new name.

	std::vector<const RailBlueprintPreset *> list; ///< The presets that are shown; rebuilt after every change of the store.
	uint visible_total = 0;                        ///< Number of presets this game shows without any filter.
	std::vector<std::string> dropdown_folders;     ///< The folders of the drop down list that is open.
	uint32_t selected = 0;                         ///< Id of the selected preset, 0 for none.
	Query query = Query::None;                     ///< What the open query window asks for.
	bool save_global = false;                      ///< Whether the preset that is being named is a global one.
	bool exported = false;                         ///< Whether the selected preset was just exported.
	Scrollbar *vscroll = nullptr;
	QueryString filter_editbox;
	int line_height = 0;
	uint size_width = 0;   ///< Width of the column with the sizes.
	uint pieces_width = 0; ///< Width of the column with the numbers of pieces.
	uint scope_width = 0;  ///< Width of the column that tells global blueprints from the ones of the game.

	RailBlueprintLibraryWindow(WindowDesc &desc) : Window(desc), filter_editbox(RAIL_BLUEPRINT_MAX_NAME_BYTES, RAIL_BLUEPRINT_MAX_NAME_CHARS)
	{
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_RBL_SCROLLBAR);
		this->FinishInitNested(0);

		this->querystrings[WID_RBL_FILTER] = &this->filter_editbox;
		this->filter_editbox.cancel_button = QueryString::ACTION_CLEAR;

		/* Start with what was built last, so building it again is two clicks. */
		this->selected = GetLastUsedRailBlueprintPreset();
		this->Rebuild();
		this->ScrollToSelected();
	}

	const RailBlueprintPreset *GetSelected() const
	{
		if (this->selected == 0) return nullptr;
		for (const RailBlueprintPreset *preset : this->list) {
			if (preset->id == this->selected) return preset;
		}
		return nullptr;
	}

	/** Collect the presets to show again; pointers into the store do not survive a change of it. */
	void Rebuild()
	{
		RailBlueprintStore &store = RailBlueprintStore::Instance();
		RailBlueprintListFilter filter;
		filter.game_key = GetRailBlueprintGameKey();
		this->visible_total = static_cast<uint>(ListRailBlueprintPresets(store.Presets(), filter).size());

		/* A folder that is gone shows nothing: go back to all of them. */
		if (folder_filter.has_value() && !folder_filter->empty()) {
			const std::vector<std::string> folders = ListRailBlueprintFolders(store.Presets(), filter.game_key);
			if (std::ranges::find(folders, *folder_filter) == folders.end()) folder_filter.reset();
		}

		filter.scope = scope;
		filter.folder = folder_filter;
		filter.name = this->filter_editbox.text.GetText();
		filter.sort = sort;
		filter.descending = descending;
		this->list = ListRailBlueprintPresets(store.Presets(), filter);

		if (this->GetSelected() == nullptr) this->selected = 0;
		this->vscroll->SetCount(this->list.size());
		this->UpdateButtons();
		this->SetDirty();
	}

	void ScrollToSelected()
	{
		for (size_t i = 0; i < this->list.size(); i++) {
			if (this->list[i]->id == this->selected) {
				this->vscroll->ScrollTowards(static_cast<int>(i));
				return;
			}
		}
	}

	void UpdateButtons()
	{
		const RailBlueprintPreset *preset = this->GetSelected();
		this->SetWidgetsDisabledState(preset == nullptr, WID_RBL_LOAD, WID_RBL_RENAME, WID_RBL_DELETE, WID_RBL_MOVE_SCOPE, WID_RBL_COPY_SCOPE, WID_RBL_FOLDER, WID_RBL_EXPORT);
		this->SetWidgetDisabledState(WID_RBL_SAVE, GetRailClipboard().IsEmpty());
		this->SetWidgetLoweredState(WID_RBL_SCOPE_ALL, scope == RailBlueprintScope::All);
		this->SetWidgetLoweredState(WID_RBL_SCOPE_GLOBAL, scope == RailBlueprintScope::Global);
		this->SetWidgetLoweredState(WID_RBL_SCOPE_GAME, scope == RailBlueprintScope::Game);
	}

	void Select(uint32_t id)
	{
		this->selected = id;
		this->exported = false;
		this->UpdateButtons();
		this->SetDirty();
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->Rebuild();
	}

	void OnInit() override
	{
		this->line_height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.matrix.Vertical();
		this->size_width = GetStringBoundingBox(GetString(STR_RAIL_BLUEPRINTS_LIST_SIZE, RAIL_BLUEPRINT_MAX_SIZE, RAIL_BLUEPRINT_MAX_SIZE)).width;
		this->pieces_width = GetStringBoundingBox(GetString(STR_JUST_INT, RAIL_BLUEPRINT_MAX_ITEMS)).width;
		this->scope_width = std::max(GetStringBoundingBox(STR_RAIL_BLUEPRINTS_LIST_GLOBAL).width, GetStringBoundingBox(STR_RAIL_BLUEPRINTS_LIST_GAME).width);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RBL_SORT_ORDER: {
				Dimension d = GetStringBoundingBox(this->GetWidget<NWidgetCore>(widget)->GetString());
				d.width += padding.width + Window::SortButtonWidth() * 2;
				d.height += padding.height;
				size = maxdim(size, d);
				break;
			}

			case WID_RBL_SORT_CRITERIA: {
				Dimension d = GetStringListBoundingBox(sorter_names);
				d.width += padding.width;
				d.height += padding.height;
				size = maxdim(size, d);
				break;
			}

			case WID_RBL_LIST:
				resize.height = this->line_height;
				size.height = this->line_height * 8 + padding.height;
				size.width = std::max<uint>(size.width, ScaleGUITrad(150) + this->size_width + this->pieces_width + this->scope_width + 3 * WidgetDimensions::scaled.hsep_wide + padding.width);
				break;

			case WID_RBL_PREVIEW:
				size.width = std::max<uint>(size.width, ScaleGUITrad(220));
				size.height = std::max<uint>(size.height, ScaleGUITrad(110));
				break;

			case WID_RBL_DETAILS:
				size.height = std::max<uint>(size.height, GetCharacterHeight(FontSize::Normal) * 6 + padding.height);
				break;

			case WID_RBL_MOVE_SCOPE:
				size.width = std::max({size.width, GetStringBoundingBox(STR_RAIL_BLUEPRINTS_MOVE_TO_GLOBAL).width + padding.width, GetStringBoundingBox(STR_RAIL_BLUEPRINTS_MOVE_TO_GAME).width + padding.width});
				break;

			case WID_RBL_COPY_SCOPE:
				size.width = std::max({size.width, GetStringBoundingBox(STR_RAIL_BLUEPRINTS_COPY_TO_GLOBAL).width + padding.width, GetStringBoundingBox(STR_RAIL_BLUEPRINTS_COPY_TO_GAME).width + padding.width});
				break;

			default:
				break;
		}
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_RBL_CAPTION:
				return GetString(STR_RAIL_BLUEPRINTS_CAPTION, this->list.size(), this->visible_total);

			case WID_RBL_SORT_CRITERIA:
				return GetString(sorter_names.begin()[to_underlying(sort)]);

			case WID_RBL_FOLDER_FILTER:
				if (!folder_filter.has_value()) return GetString(STR_RAIL_BLUEPRINTS_FOLDER_FILTER, GetString(STR_RAIL_BLUEPRINTS_FOLDER_ALL));
				if (folder_filter->empty()) return GetString(STR_RAIL_BLUEPRINTS_FOLDER_FILTER, GetString(STR_RAIL_BLUEPRINTS_FOLDER_NONE));
				return GetString(STR_RAIL_BLUEPRINTS_FOLDER_FILTER, *folder_filter);

			case WID_RBL_MOVE_SCOPE: {
				const RailBlueprintPreset *preset = this->GetSelected();
				return GetString(preset != nullptr && preset->IsGlobal() ? STR_RAIL_BLUEPRINTS_MOVE_TO_GAME : STR_RAIL_BLUEPRINTS_MOVE_TO_GLOBAL);
			}

			case WID_RBL_COPY_SCOPE: {
				const RailBlueprintPreset *preset = this->GetSelected();
				return GetString(preset != nullptr && preset->IsGlobal() ? STR_RAIL_BLUEPRINTS_COPY_TO_GAME : STR_RAIL_BLUEPRINTS_COPY_TO_GLOBAL);
			}

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void DrawList(const Rect &r) const
	{
		const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		if (this->list.empty()) {
			DrawStringMultiLine(ir, this->visible_total == 0 ? STR_RAIL_BLUEPRINTS_LIST_EMPTY : STR_RAIL_BLUEPRINTS_LIST_NO_MATCH, TextColour::FromString, {AlignmentH::Centre, AlignmentV::Middle});
			return;
		}

		const bool rtl = _current_text_dir == TD_RTL;
		const int gap = WidgetDimensions::scaled.hsep_wide;
		const int text_offset = WidgetDimensions::scaled.matrix.top;
		auto [first, last] = this->vscroll->GetVisibleRangeIterators(this->list);
		int y = ir.top;
		for (auto it = first; it != last; ++it, y += this->line_height) {
			const RailBlueprintPreset *preset = *it;
			const bool sel = preset->id == this->selected;
			if (sel) GfxFillRect(ir.left, y, ir.right, y + this->line_height - 1, PC_DARK_BLUE);
			const TextColour colour = sel ? TextColour::White : TextColour::Black;

			/* From the end of the line: where it is kept, the number of pieces, the size. The name gets the rest. */
			Rect line = Rect{ir.left, y + text_offset, ir.right, y + this->line_height - 1}.Shrink(WidgetDimensions::scaled.hsep_normal, 0);
			DrawString(line.WithWidth(this->scope_width, !rtl), preset->IsGlobal() ? STR_RAIL_BLUEPRINTS_LIST_GLOBAL : STR_RAIL_BLUEPRINTS_LIST_GAME, preset->IsGlobal() ? colour : (sel ? TextColour::White : TextColour::DarkGreen), AlignmentH::Start);
			line = line.Indent(this->scope_width + gap, !rtl);
			DrawString(line.WithWidth(this->pieces_width, !rtl), GetString(STR_JUST_INT, preset->blueprint.CountPieces()), colour, AlignmentH::End);
			line = line.Indent(this->pieces_width + gap, !rtl);
			DrawString(line.WithWidth(this->size_width, !rtl), GetString(STR_RAIL_BLUEPRINTS_LIST_SIZE, preset->blueprint.width, preset->blueprint.height), colour, AlignmentH::End);
			line = line.Indent(this->size_width + gap, !rtl);

			if (!preset->folder.empty() && !folder_filter.has_value()) {
				DrawString(line, GetString(STR_RAIL_BLUEPRINTS_LIST_NAME_IN_FOLDER, preset->folder, preset->name), colour);
			} else {
				DrawString(line, preset->name, colour);
			}
		}
	}

	void DrawDetails(const Rect &r) const
	{
		const RailBlueprintPreset *preset = this->GetSelected();
		if (preset == nullptr) return;

		Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		const RailBlueprint &bp = preset->blueprint;
		const int height = GetCharacterHeight(FontSize::Normal);
		auto line = [&](const std::string &text) {
			DrawString(ir, text);
			ir.top += height;
		};

		line(GetString(STR_RAIL_BLUEPRINTS_DETAILS_NAME, preset->name));
		line(GetString(STR_RAIL_BLUEPRINTS_DETAILS_SIZE, bp.width, bp.height));
		line(GetString(STR_RAIL_BLUEPRINTS_DETAILS_PIECES, bp.CountItems(RailBlueprintItemType::Track), bp.CountItems(RailBlueprintItemType::Signal), bp.CountItems(RailBlueprintItemType::Depot)));
		line(GetString(STR_RAIL_BLUEPRINTS_DETAILS_SPANS, bp.CountItems(RailBlueprintItemType::Bridge), bp.CountItems(RailBlueprintItemType::Tunnel)));
		line(GetString(STR_RAIL_BLUEPRINTS_DETAILS_KEPT, preset->IsGlobal() ? STR_RAIL_BLUEPRINTS_LIST_GLOBAL : STR_RAIL_BLUEPRINTS_LIST_GAME,
				preset->folder.empty() ? GetString(STR_RAIL_BLUEPRINTS_FOLDER_NONE) : preset->folder));
		if (this->exported) {
			line(GetString(STR_RAIL_BLUEPRINTS_DETAILS_EXPORTED));
		} else {
			char date[32] = "";
			const time_t created = static_cast<time_t>(preset->created);
			if (const std::tm *tm = std::localtime(&created); tm != nullptr) std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", tm);
			line(GetString(STR_RAIL_BLUEPRINTS_DETAILS_SAVED, std::string{date}));
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_RBL_SORT_ORDER:
				this->DrawSortButton(widget, descending);
				break;

			case WID_RBL_LIST:
				this->DrawList(r);
				break;

			case WID_RBL_PREVIEW: {
				const Rect ir = r.Shrink(WidgetDimensions::scaled.bevel);
				const RailBlueprintPreset *preset = this->GetSelected();
				if (preset == nullptr) {
					GfxFillRect(ir, PC_BLACK);
					DrawStringMultiLine(ir, STR_RAIL_BLUEPRINTS_PREVIEW_NONE, TextColour::Grey, {AlignmentH::Centre, AlignmentV::Middle});
				} else {
					DrawRailBlueprintSketch(preset->blueprint, ir);
				}
				break;
			}

			case WID_RBL_DETAILS:
				this->DrawDetails(r);
				break;

			default:
				break;
		}
	}

	/** Put the selected preset in the clipboard and start the paste tool. */
	void LoadSelected()
	{
		const RailBlueprintPreset *preset = this->GetSelected();
		if (preset == nullptr) return;
		SetRailClipboard(preset->blueprint, preset->id);
		if (Company::IsValidID(_local_company)) StartRailPasteTool();
	}

	void AskName(Query query, std::string_view text, StringID caption)
	{
		this->query = query;
		ShowQueryString(text, caption, RAIL_BLUEPRINT_MAX_NAME_CHARS + 1, this, CS_ALPHANUMERAL, {QueryStringFlag::LengthIsInChars, QueryStringFlag::AcceptUnchanged});
	}

	DropDownList BuildFolderList(bool for_filter)
	{
		DropDownList list;
		if (for_filter) list.push_back(MakeDropDownListStringItem(STR_RAIL_BLUEPRINTS_FOLDER_ALL, FOLDER_ALL));
		list.push_back(MakeDropDownListStringItem(STR_RAIL_BLUEPRINTS_FOLDER_NONE, FOLDER_NONE));
		this->dropdown_folders = ListRailBlueprintFolders(RailBlueprintStore::Instance().Presets(), GetRailBlueprintGameKey());
		for (size_t i = 0; i < this->dropdown_folders.size(); i++) {
			list.push_back(MakeDropDownListStringItem(std::string{this->dropdown_folders[i]}, static_cast<int>(i)));
		}
		if (!for_filter) {
			list.push_back(MakeDropDownListDividerItem());
			list.push_back(MakeDropDownListStringItem(STR_RAIL_BLUEPRINTS_FOLDER_NEW, FOLDER_NEW));
		}
		return list;
	}

	int GetFolderIndex(const std::string &folder) const
	{
		if (folder.empty()) return FOLDER_NONE;
		auto it = std::ranges::find(this->dropdown_folders, folder);
		return it == this->dropdown_folders.end() ? FOLDER_NONE : static_cast<int>(it - this->dropdown_folders.begin());
	}

	static void ShowFileError(StringID summary)
	{
		ShowRailBlueprintMessage(GetEncodedString(summary), GetEncodedString(STR_RAIL_BLUEPRINTS_ERROR_FILE), WarningLevel::Error);
	}

	/** Start keeping the clipboard as a preset: ask where, then for the name. */
	void StartSaving()
	{
		if (GetRailClipboard().IsEmpty()) {
			ShowRailBlueprintMessage(GetEncodedString(STR_RAIL_BLUEPRINTS_ERROR_SAVE), GetEncodedString(STR_RAIL_BLUEPRINTS_ERROR_NOTHING_COPIED), WarningLevel::Info);
			return;
		}
		DropDownList list;
		list.push_back(MakeDropDownListStringItem(STR_RAIL_BLUEPRINTS_SAVE_GLOBAL, 0));
		list.push_back(MakeDropDownListStringItem(STR_RAIL_BLUEPRINTS_SAVE_GAME, 1));
		ShowDropDownList(this, std::move(list), -1, WID_RBL_SAVE);
	}

	void ImportFromClipboard()
	{
		auto text = GetSystemClipboardText();
		if (!text.has_value() || text->empty()) {
			ShowRailBlueprintMessage(GetEncodedString(STR_RAIL_BLUEPRINTS_ERROR_IMPORT), GetEncodedString(STR_RAIL_BLUEPRINTS_ERROR_IMPORT_NO_TEXT), WarningLevel::Info);
			return;
		}
		std::string error;
		auto bp = DecodeRailBlueprint(*text, &error);
		if (!bp.has_value()) {
			ShowRailBlueprintMessage(GetEncodedString(STR_RAIL_BLUEPRINTS_ERROR_IMPORT),
					GetEncodedString(error == "unknown version" ? STR_RAIL_BLUEPRINTS_ERROR_IMPORT_VERSION : STR_RAIL_BLUEPRINTS_ERROR_IMPORT_BAD_TEXT), WarningLevel::Info);
			return;
		}

		/* What a player was given is most likely wanted in every game, unless the list shows the ones of this game. */
		const uint64_t game_key = scope == RailBlueprintScope::Game ? GetRailBlueprintGameKey() : 0;
		const std::string name = bp->name.empty() ? GetString(STR_RAIL_BLUEPRINTS_IMPORTED_NAME) : bp->name;
		const std::string folder = folder_filter.value_or(std::string{});
		const uint32_t id = RailBlueprintStore::Instance().Add(name, folder, game_key, *bp);
		if (id == 0) {
			ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_IMPORT);
			return;
		}
		this->filter_editbox.text.DeleteAll();
		this->SetWidgetDirty(WID_RBL_FILTER);
		this->selected = id;
		InvalidateWindowClassesData(WindowClass::RailBlueprints);
		this->ScrollToSelected();
	}

	void OnClick(Point pt, WidgetID widget, int click_count) override
	{
		RailBlueprintStore &store = RailBlueprintStore::Instance();
		switch (widget) {
			case WID_RBL_SCOPE_ALL:
			case WID_RBL_SCOPE_GLOBAL:
			case WID_RBL_SCOPE_GAME:
				scope = static_cast<RailBlueprintScope>(widget - WID_RBL_SCOPE_ALL);
				this->Rebuild();
				break;

			case WID_RBL_SORT_ORDER:
				descending = !descending;
				this->Rebuild();
				break;

			case WID_RBL_SORT_CRITERIA:
				ShowDropDownMenu(this, sorter_names, to_underlying(sort), widget, 0, 0);
				break;

			case WID_RBL_FOLDER_FILTER: {
				DropDownList list = this->BuildFolderList(true);
				ShowDropDownList(this, std::move(list), folder_filter.has_value() ? this->GetFolderIndex(*folder_filter) : FOLDER_ALL, widget);
				break;
			}

			case WID_RBL_LIST: {
				auto it = this->vscroll->GetScrolledItemFromWidget(this->list, pt.y, this, WID_RBL_LIST, WidgetDimensions::scaled.framerect.top);
				if (it == this->list.end()) {
					this->Select(0);
					break;
				}
				this->Select((*it)->id);
				if (click_count > 1) this->LoadSelected();
				break;
			}

			case WID_RBL_SAVE:
				this->StartSaving();
				break;

			case WID_RBL_LOAD:
				this->LoadSelected();
				break;

			case WID_RBL_RENAME:
				if (const RailBlueprintPreset *preset = this->GetSelected(); preset != nullptr) this->AskName(Query::Rename, preset->name, STR_RAIL_BLUEPRINTS_QUERY_NAME);
				break;

			case WID_RBL_DELETE:
				if (const RailBlueprintPreset *preset = this->GetSelected(); preset != nullptr) {
					ShowQuery(GetEncodedString(STR_RAIL_BLUEPRINTS_QUERY_DELETE_CAPTION), GetEncodedString(STR_RAIL_BLUEPRINTS_QUERY_DELETE, preset->name), this, DeleteCallback);
				}
				break;

			case WID_RBL_MOVE_SCOPE:
				if (const RailBlueprintPreset *preset = this->GetSelected(); preset != nullptr) {
					if (!store.SetGameKey(preset->id, preset->IsGlobal() ? GetRailBlueprintGameKey() : 0)) ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_SAVE);
					InvalidateWindowClassesData(WindowClass::RailBlueprints);
				}
				break;

			case WID_RBL_COPY_SCOPE:
				if (const RailBlueprintPreset *preset = this->GetSelected(); preset != nullptr) {
					const uint32_t id = store.CopyToGameKey(preset->id, preset->IsGlobal() ? GetRailBlueprintGameKey() : 0);
					if (id == 0) ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_SAVE);
					InvalidateWindowClassesData(WindowClass::RailBlueprints);
				}
				break;

			case WID_RBL_FOLDER:
				if (const RailBlueprintPreset *preset = this->GetSelected(); preset != nullptr) {
					DropDownList list = this->BuildFolderList(false);
					ShowDropDownList(this, std::move(list), this->GetFolderIndex(preset->folder), widget);
				}
				break;

			case WID_RBL_EXPORT:
				if (const RailBlueprintPreset *preset = this->GetSelected(); preset != nullptr) {
					RailBlueprint bp = preset->blueprint;
					bp.name = preset->name;
					this->exported = SetSystemClipboardText(EncodeRailBlueprint(bp));
					if (!this->exported) ShowRailBlueprintMessage(GetEncodedString(STR_RAIL_BLUEPRINTS_ERROR_EXPORT), {}, WarningLevel::Error);
					this->SetWidgetDirty(WID_RBL_DETAILS);
				}
				break;

			case WID_RBL_IMPORT:
				this->ImportFromClipboard();
				break;

			default:
				break;
		}
	}

	static void DeleteCallback(Window *w, bool confirmed)
	{
		if (!confirmed) return;
		RailBlueprintLibraryWindow *lib = static_cast<RailBlueprintLibraryWindow *>(w);
		if (lib->selected == 0) return;
		if (!RailBlueprintStore::Instance().Remove(lib->selected)) ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_SAVE);
		lib->selected = 0;
		InvalidateWindowClassesData(WindowClass::RailBlueprints);
	}

	void OnDropdownSelect(WidgetID widget, int index, int) override
	{
		RailBlueprintStore &store = RailBlueprintStore::Instance();
		switch (widget) {
			case WID_RBL_SORT_CRITERIA:
				sort = static_cast<RailBlueprintSort>(index);
				this->Rebuild();
				break;

			case WID_RBL_FOLDER_FILTER:
				if (index == FOLDER_ALL) {
					folder_filter.reset();
				} else if (index == FOLDER_NONE) {
					folder_filter = std::string{};
				} else if (static_cast<size_t>(index) < this->dropdown_folders.size()) {
					folder_filter = this->dropdown_folders[index];
				}
				this->Rebuild();
				break;

			case WID_RBL_SAVE: {
				this->save_global = index == 0;
				const RailBlueprint &bp = GetRailClipboard();
				/* A clipboard that came from a preset is most likely kept under the name of that preset again. */
				const RailBlueprintPreset *source = store.Find(GetRailClipboardPreset());
				this->AskName(Query::SaveName, source != nullptr ? source->name : GetString(STR_RAIL_BLUEPRINTS_DEFAULT_NAME, bp.width, bp.height), STR_RAIL_BLUEPRINTS_QUERY_NAME);
				break;
			}

			case WID_RBL_FOLDER:
				if (this->GetSelected() == nullptr) break;
				if (index == FOLDER_NEW) {
					this->AskName(Query::NewFolder, {}, STR_RAIL_BLUEPRINTS_QUERY_FOLDER);
					break;
				}
				if (index != FOLDER_NONE && static_cast<size_t>(index) >= this->dropdown_folders.size()) break;
				if (!store.SetFolder(this->selected, index == FOLDER_NONE ? std::string{} : this->dropdown_folders[index])) ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_SAVE);
				InvalidateWindowClassesData(WindowClass::RailBlueprints);
				break;

			default:
				break;
		}
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		const Query query = this->query;
		this->query = Query::None;
		if (!str.has_value()) return;
		const std::string text = SanitiseRailBlueprintName(*str);
		if (text.empty()) return;

		RailBlueprintStore &store = RailBlueprintStore::Instance();
		switch (query) {
			case Query::SaveName: {
				const std::string folder = folder_filter.value_or(std::string{});
				const uint32_t id = store.Add(text, folder, this->save_global ? 0 : GetRailBlueprintGameKey(), GetRailClipboard());
				if (id == 0) {
					ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_SAVE);
					break;
				}
				/* Show what was saved, whatever the list was showing. */
				if ((scope == RailBlueprintScope::Global && !this->save_global) || (scope == RailBlueprintScope::Game && this->save_global)) scope = RailBlueprintScope::All;
				this->filter_editbox.text.DeleteAll();
				this->selected = id;
				this->exported = false;
				break;
			}

			case Query::Rename:
				if (!store.Rename(this->selected, text)) ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_SAVE);
				break;

			case Query::NewFolder:
				if (!store.SetFolder(this->selected, text)) ShowFileError(STR_RAIL_BLUEPRINTS_ERROR_SAVE);
				break;

			default:
				return;
		}
		InvalidateWindowClassesData(WindowClass::RailBlueprints);
		this->ScrollToSelected();
	}

	void OnEditboxChanged(WidgetID widget) override
	{
		if (widget == WID_RBL_FILTER) this->Rebuild();
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_RBL_LIST, WidgetDimensions::scaled.framerect.Vertical());
	}

	/** State of the window for tests: what it shows and which presets it lists. */
	std::string DebugState() const
	{
		std::string out = fmt::format("{}|{}|{}|{}|{}|{}|", to_underlying(scope), to_underlying(sort), descending ? 1 : 0,
				folder_filter.has_value() ? (folder_filter->empty() ? std::string{"(none)"} : *folder_filter) : std::string{"*"},
				this->selected, this->exported ? 1 : 0);
		bool first = true;
		for (const RailBlueprintPreset *preset : this->list) {
			if (!first) out += ',';
			first = false;
			out += fmt::format("{}", preset->id);
		}
		return out;
	}

	static inline HotkeyList hotkeys{"railblueprints", {
		Hotkey('F', "focus_filter_box", WID_RBL_FILTER),
	}};
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_blueprint_library_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen, WID_RBL_CAPTION),
		NWidget(WWT_SHADEBOX, Colours::DarkGreen),
		NWidget(WWT_DEFSIZEBOX, Colours::DarkGreen),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_VERTICAL),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RBL_SCOPE_ALL), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_SCOPE_ALL, STR_RAIL_BLUEPRINTS_SCOPE_ALL_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RBL_SCOPE_GLOBAL), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_SCOPE_GLOBAL, STR_RAIL_BLUEPRINTS_SCOPE_GLOBAL_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RBL_SCOPE_GAME), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_SCOPE_GAME, STR_RAIL_BLUEPRINTS_SCOPE_GAME_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RBL_SORT_ORDER), SetStringTip(STR_BUTTON_SORT_BY, STR_TOOLTIP_SORT_ORDER),
				NWidget(WWT_DROPDOWN, Colours::DarkGreen, WID_RBL_SORT_CRITERIA), SetToolTip(STR_TOOLTIP_SORT_CRITERIA),
				NWidget(WWT_DROPDOWN, Colours::DarkGreen, WID_RBL_FOLDER_FILTER), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_RAIL_BLUEPRINTS_FOLDER_FILTER_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_PANEL, Colours::DarkGreen),
					NWidget(WWT_TEXT, Colours::Invalid), SetPadding(WidgetDimensions::unscaled.framerect), SetStringTip(STR_LIST_FILTER_TITLE), SetFill(0, 1),
				EndContainer(),
				NWidget(WWT_EDITBOX, Colours::DarkGreen, WID_RBL_FILTER), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_LIST_FILTER_OSKTITLE, STR_RAIL_BLUEPRINTS_FILTER_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_PANEL, Colours::DarkGreen, WID_RBL_LIST), SetFill(1, 1), SetResize(1, 1), SetScrollbar(WID_RBL_SCROLLBAR), SetToolTip(STR_RAIL_BLUEPRINTS_LIST_TOOLTIP),
				EndContainer(),
				NWidget(NWID_VSCROLLBAR, Colours::DarkGreen, WID_RBL_SCROLLBAR),
			EndContainer(),
		EndContainer(),
		NWidget(WWT_PANEL, Colours::DarkGreen),
			NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(WidgetDimensions::unscaled.framerect),
				NWidget(WWT_INSET, Colours::DarkGreen, WID_RBL_PREVIEW), SetFill(1, 1), SetResize(0, 1), SetToolTip(STR_RAIL_BLUEPRINTS_PREVIEW_TOOLTIP), EndContainer(),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_RBL_DETAILS), SetFill(1, 0), SetToolTip(STR_RAIL_BLUEPRINTS_DETAILS_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_DROPDOWN, Colours::DarkGreen, WID_RBL_SAVE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_SAVE, STR_RAIL_BLUEPRINTS_SAVE_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RBL_LOAD), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_LOAD, STR_RAIL_BLUEPRINTS_LOAD_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RBL_RENAME), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_RENAME, STR_RAIL_BLUEPRINTS_RENAME_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RBL_DELETE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_DELETE, STR_RAIL_BLUEPRINTS_DELETE_TOOLTIP),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RBL_MOVE_SCOPE), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_RAIL_BLUEPRINTS_MOVE_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RBL_COPY_SCOPE), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_RAIL_BLUEPRINTS_COPY_TOOLTIP),
		NWidget(WWT_DROPDOWN, Colours::DarkGreen, WID_RBL_FOLDER), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_FOLDER, STR_RAIL_BLUEPRINTS_FOLDER_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RBL_EXPORT), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_EXPORT, STR_RAIL_BLUEPRINTS_EXPORT_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RBL_IMPORT), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_BLUEPRINTS_IMPORT, STR_RAIL_BLUEPRINTS_IMPORT_TOOLTIP),
		NWidget(WWT_RESIZEBOX, Colours::DarkGreen),
	EndContainer(),
};

static WindowDesc _rail_blueprint_library_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_blueprints", 560, 300,
	WindowClass::RailBlueprints, WindowClass::None,
	{},
	_nested_rail_blueprint_library_widgets,
	&RailBlueprintLibraryWindow::hotkeys
);

/** Open the blueprint library. */
void ShowRailBlueprintLibrary()
{
	if (BringWindowToFrontById(WindowClass::RailBlueprints, 0) != nullptr) return;
	new RailBlueprintLibraryWindow(_rail_blueprint_library_desc);
}

/** Open the blueprint library and start keeping the clipboard as a preset. */
static void ShowRailBlueprintLibraryForSaving()
{
	ShowRailBlueprintLibrary();
	RailBlueprintLibraryWindow *w = dynamic_cast<RailBlueprintLibraryWindow *>(FindWindowById(WindowClass::RailBlueprints, 0));
	if (w != nullptr) w->StartSaving();
}

static std::string DebugLibraryState()
{
	const RailBlueprintLibraryWindow *w = dynamic_cast<const RailBlueprintLibraryWindow *>(FindWindowById(WindowClass::RailBlueprints, 0));
	return w == nullptr ? std::string{} : w->DebugState();
}

static std::string DebugPresets()
{
	std::string out;
	for (const RailBlueprintPreset &preset : RailBlueprintStore::Instance().Presets()) {
		if (!out.empty()) out += ';';
		out += fmt::format("{}|{}|{}|{:016x}|{}|{}|{}", preset.id, preset.name, preset.folder, preset.game_key,
				preset.blueprint.width, preset.blueprint.height, preset.blueprint.CountPieces());
	}
	return out;
}

DEBUG_BRIDGE_WATCH("rail_blueprint.library", DebugLibraryState());
DEBUG_BRIDGE_WATCH("rail_blueprint.presets", DebugPresets());
