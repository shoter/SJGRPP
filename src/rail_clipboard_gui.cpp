/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard_gui.cpp The railway clipboard window: what was copied, the presets and the progress of a paste. */

#include "stdafx.h"
#include "rail_clipboard.h"
#include "gfx_func.h"
#include "string_func.h"
#include "strings_func.h"
#include "textbuf_gui.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/rail_widget.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr uint MAX_LENGTH_RAIL_PRESET_NAME_CHARS = 32; ///< Maximum length of the name of a preset.

/** The railway clipboard window. */
struct RailClipboardWindow : Window {
	Scrollbar *vscroll = nullptr;
	bool game_scope = false;            ///< Whether the presets of this game are shown, instead of those of all games.
	std::vector<RailPreset> list;       ///< The shown presets.
	std::string selected;               ///< Name of the selected preset.
	int line_height = 0;

	RailClipboardWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_RCB_SCROLLBAR);
		this->FinishInitNested(window_number);
		this->OnInvalidateData();
	}

	/** The scope of the shown presets: the id of this game, or 0 for all games. */
	uint32_t ScopeGameId() const
	{
		return this->game_scope ? GetRailClipboardGameId() : 0;
	}

	bool HasSelection() const
	{
		return std::ranges::any_of(this->list, [&](const RailPreset &preset) { return preset.name == this->selected; });
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;

		/* A game without unique id, like the game of the title screen, has no presets of its own. */
		if (GetRailClipboardGameId() == 0) this->game_scope = false;

		this->list.clear();
		for (const RailPreset *preset : GetRailPresetStore().List(this->ScopeGameId())) this->list.push_back(*preset);
		this->vscroll->SetCount(this->list.size());

		const bool selection = this->HasSelection();
		this->SetWidgetLoweredState(WID_RCB_SCOPE_GLOBAL, !this->game_scope);
		this->SetWidgetLoweredState(WID_RCB_SCOPE_GAME, this->game_scope);
		this->SetWidgetDisabledState(WID_RCB_SCOPE_GAME, GetRailClipboardGameId() == 0);
		this->SetWidgetDisabledState(WID_RCB_SAVE, _rail_clipboard.Empty());
		this->SetWidgetDisabledState(WID_RCB_LOAD, !selection);
		this->SetWidgetDisabledState(WID_RCB_DELETE, !selection);
		this->SetDirty();
	}

	void OnPaint() override
	{
		this->SetWidgetDisabledState(WID_RCB_PASTE_CANCEL, !GetRailPasteStatus().active);
		this->DrawWidgets();
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_RCB_CLIPBOARD:
				if (_rail_clipboard.Empty()) return GetString(STR_RAIL_CLIPBOARD_EMPTY);
				return GetString(STR_RAIL_CLIPBOARD_CONTENT, _rail_clipboard.width, _rail_clipboard.height, _rail_clipboard.pieces.size());

			case WID_RCB_PASTE_STATUS: {
				const RailPasteStatus status = GetRailPasteStatus();
				if (status.active) return GetString(STR_RAIL_CLIPBOARD_PASTE_ACTIVE, status.built, status.total, status.failed);
				if (status.total != 0) return GetString(STR_RAIL_CLIPBOARD_PASTE_LAST, status.built, status.total, status.failed);
				return GetString(STR_RAIL_CLIPBOARD_PASTE_IDLE);
			}

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, const Dimension &padding, [[maybe_unused]] Dimension &fill, Dimension &resize) override
	{
		switch (widget) {
			case WID_RCB_LIST:
				this->line_height = GetCharacterHeight(FontSize::Normal) + padding.height;
				resize.height = this->line_height;
				size.height = 6 * this->line_height;
				break;

			case WID_RCB_CLIPBOARD:
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_RAIL_CLIPBOARD_CONTENT, 9999, 9999, 99999)).width + padding.width);
				break;

			case WID_RCB_PASTE_STATUS:
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_RAIL_CLIPBOARD_PASTE_ACTIVE, 99999, 99999, 99999)).width + padding.width);
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_RCB_LIST) return;

		Rect text = r.WithHeight(this->line_height).Shrink(WidgetDimensions::scaled.matrix);
		auto [first, last] = this->vscroll->GetVisibleRangeIterators(this->list);
		for (auto it = first; it != last; ++it) {
			const RailPreset &preset = *it;
			DrawString(text, GetString(STR_RAIL_CLIPBOARD_PRESET, preset.name, preset.clipboard.width, preset.clipboard.height, preset.clipboard.pieces.size()),
					preset.name == this->selected ? TextColour::White : TextColour::Black);
			text = text.Translate(0, this->line_height);
		}
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_RCB_LIST);
	}

	void LoadSelected()
	{
		const RailPreset *preset = GetRailPresetStore().Find(this->selected, this->ScopeGameId());
		if (preset == nullptr) return;
		SetRailClipboard(RailClipboard(preset->clipboard));
	}

	void OnClick(Point pt, WidgetID widget, int click_count) override
	{
		switch (widget) {
			case WID_RCB_SCOPE_GLOBAL:
			case WID_RCB_SCOPE_GAME:
				this->game_scope = (widget == WID_RCB_SCOPE_GAME);
				this->selected.clear();
				this->OnInvalidateData();
				break;

			case WID_RCB_LIST: {
				const int32_t row = this->vscroll->GetScrolledRowFromWidget(pt.y, this, widget, 0, this->line_height);
				if (row == INT32_MAX || static_cast<size_t>(row) >= this->list.size()) break;
				this->selected = this->list[row].name;
				this->OnInvalidateData();
				if (click_count > 1) this->LoadSelected();
				break;
			}

			case WID_RCB_SAVE:
				if (_rail_clipboard.Empty()) break;
				ShowQueryString(this->selected, STR_RAIL_CLIPBOARD_SAVE_QUERY_CAPTION, MAX_LENGTH_RAIL_PRESET_NAME_CHARS, this, CS_ALPHANUMERAL,
						{QueryStringFlag::LengthIsInChars, QueryStringFlag::AcceptUnchanged});
				break;

			case WID_RCB_LOAD:
				this->LoadSelected();
				break;

			case WID_RCB_DELETE:
				if (GetRailPresetStore().Remove(this->selected, this->ScopeGameId())) {
					SaveRailPresetStore();
					this->selected.clear();
					InvalidateWindowClassesData(WindowClass::RailClipboard);
				}
				break;

			case WID_RCB_PASTE_CANCEL:
				CancelRailPaste();
				break;
		}
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		if (!str.has_value() || _rail_clipboard.Empty()) return;
		const std::string_view name = StrTrimView(*str, " \t");
		if (name.empty()) return;

		GetRailPresetStore().Add(name, this->ScopeGameId(), _rail_clipboard);
		SaveRailPresetStore();
		this->selected = name;
		InvalidateWindowClassesData(WindowClass::RailClipboard);
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_clipboard_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen, WID_RCB_CAPTION), SetStringTip(STR_RAIL_CLIPBOARD_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::DarkGreen),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen),
		NWidget(WWT_TEXT, Colours::Invalid, WID_RCB_CLIPBOARD), SetFill(1, 0), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RCB_SCOPE_GLOBAL), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_CLIPBOARD_SCOPE_GLOBAL, STR_RAIL_CLIPBOARD_SCOPE_GLOBAL_TOOLTIP),
		NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RCB_SCOPE_GAME), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_CLIPBOARD_SCOPE_GAME, STR_RAIL_CLIPBOARD_SCOPE_GAME_TOOLTIP),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_MATRIX, Colours::Grey, WID_RCB_LIST), SetMinimalSize(260, 0), SetFill(1, 1), SetResize(1, 1), SetMatrixDataTip(1, 0, STR_RAIL_CLIPBOARD_LIST_TOOLTIP), SetScrollbar(WID_RCB_SCROLLBAR),
		NWidget(NWID_VSCROLLBAR, Colours::DarkGreen, WID_RCB_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RCB_SAVE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_CLIPBOARD_SAVE, STR_RAIL_CLIPBOARD_SAVE_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RCB_LOAD), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_CLIPBOARD_LOAD, STR_RAIL_CLIPBOARD_LOAD_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RCB_DELETE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_CLIPBOARD_DELETE, STR_RAIL_CLIPBOARD_DELETE_TOOLTIP),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::DarkGreen), SetFill(1, 1), SetResize(1, 0),
			NWidget(WWT_TEXT, Colours::Invalid, WID_RCB_PASTE_STATUS), SetFill(1, 1), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
		EndContainer(),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RCB_PASTE_CANCEL), SetFill(0, 1), SetStringTip(STR_RAIL_CLIPBOARD_PASTE_CANCEL, STR_RAIL_CLIPBOARD_PASTE_CANCEL_TOOLTIP),
		NWidget(WWT_RESIZEBOX, Colours::DarkGreen),
	EndContainer(),
};

/** Window definition of the railway clipboard window. */
static WindowDesc _rail_clipboard_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_clipboard", 0, 0,
	WindowClass::RailClipboard, WindowClass::None,
	{},
	_nested_rail_clipboard_widgets
);

/** Open the railway clipboard window. */
void ShowRailClipboardWindow()
{
	AllocateWindowDescFront<RailClipboardWindow>(_rail_clipboard_desc, 0);
}
