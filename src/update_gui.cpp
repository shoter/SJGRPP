/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file update_gui.cpp The window that offers an update to a newer build of the same version. */

#include "stdafx.h"
#include "update_check.h"
#include "gfx_func.h"
#include "string_func.h"
#include "strings_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/update_widget.h"

#include "table/strings.h"

#include "safeguards.h"

/** Asks whether to update, and lists what changed. */
struct UpdateWindow : public Window {
	static constexpr uint MAX_VISIBLE_CHANGES = 6; ///< More changes than this get a scrollbar.
	static constexpr int LIST_WIDTH = 440;         ///< Unscaled width of the text of a change.

	UpdateOffer offer;            ///< The update.
	Scrollbar *vscroll = nullptr; ///< Scrollbar of the list of changes.
	int row_height = 0;           ///< Height of a change in the list.

	UpdateWindow(WindowDesc &desc, UpdateOffer offer) : Window(desc), offer(std::move(offer))
	{
		/* The texts are from the releases page: nothing in them may be taken for a control code. */
		for (std::string &change : this->offer.changes) StrMakeValidInPlace(change);
		StrMakeValidInPlace(this->offer.version);

		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_UPD_SCROLLBAR);
		this->vscroll->SetCount(this->offer.changes.size());
		this->vscroll->SetCapacity(MAX_VISIBLE_CHANGES);
		this->GetWidget<NWidgetStacked>(WID_UPD_SCROLLBAR_SEL)->SetDisplayedPlane(this->offer.changes.size() > MAX_VISIBLE_CHANGES ? 0 : SZSP_NONE);
		this->FinishInitNested(0);
	}

	/** Text of a row of the list. */
	std::string GetChangeString(size_t index) const
	{
		return GetString(STR_UPDATE_CHANGE, this->offer.changes[index]);
	}

	/** Number of rows the list shows at once. */
	uint GetVisibleRows() const
	{
		return std::clamp<uint>(static_cast<uint>(this->offer.changes.size()), 1, MAX_VISIBLE_CHANGES);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		const int text_width = ScaleGUITrad(LIST_WIDTH);
		switch (widget) {
			case WID_UPD_TEXT:
				size.width = text_width;
				size.height = GetStringHeight(GetString(STR_UPDATE_TEXT, this->offer.version), text_width);
				break;

			case WID_UPD_CHANGES: {
				/* Every row is as high as the longest change needs, so none of them is cut off. */
				int height = GetCharacterHeight(FontSize::Normal);
				for (size_t i = 0; i < this->offer.changes.size(); i++) {
					height = std::max(height, GetStringHeight(this->GetChangeString(i), text_width));
				}
				this->row_height = height + WidgetDimensions::scaled.matrix.Vertical();
				resize.height = this->row_height;
				size.width = text_width + WidgetDimensions::scaled.matrix.Horizontal() + WidgetDimensions::scaled.framerect.Horizontal();
				size.height = this->row_height * this->GetVisibleRows() + WidgetDimensions::scaled.framerect.Vertical();
				break;
			}
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_UPD_TEXT:
				DrawStringMultiLine(r, GetString(STR_UPDATE_TEXT, this->offer.version), TextColour::Black);
				break;

			case WID_UPD_CHANGES: {
				Rect row = r.Shrink(WidgetDimensions::scaled.framerect).WithHeight(this->row_height);
				if (this->offer.changes.empty()) {
					DrawStringMultiLine(row.Shrink(WidgetDimensions::scaled.matrix), STR_UPDATE_NO_CHANGES, TextColour::Black);
					break;
				}
				const size_t first = this->vscroll->GetPosition();
				const size_t last = std::min<size_t>(first + this->vscroll->GetCapacity(), this->offer.changes.size());
				for (size_t i = first; i < last; i++) {
					DrawStringMultiLine(row.Shrink(WidgetDimensions::scaled.matrix), this->GetChangeString(i), TextColour::Black);
					row = row.Translate(0, this->row_height);
				}
				break;
			}
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_UPD_SKIP:
				SkipUpdate(this->offer);
				this->Close();
				break;

			case WID_UPD_NO:
				this->Close();
				break;

			case WID_UPD_YES: {
				/* Closing the window frees the offer. */
				UpdateOffer accepted = std::move(this->offer);
				this->Close();
				StartUpdate(accepted);
				break;
			}
		}
	}
};

/** Widgets and the structure of the UpdateWindow. */
static constexpr std::initializer_list<NWidgetPart> _nested_update_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_UPD_CAPTION), SetStringTip(STR_UPDATE_CAPTION),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey),
		NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0), SetPadding(WidgetDimensions::unscaled.modalpopup),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_UPD_TEXT), SetFill(1, 0),
			NWidget(WWT_TEXT, Colours::Invalid), SetStringTip(STR_UPDATE_CHANGES_TITLE), SetFill(1, 0),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_PANEL, Colours::Grey, WID_UPD_CHANGES), SetFill(1, 0), SetToolTip(STR_UPDATE_CHANGES_TOOLTIP), SetScrollbar(WID_UPD_SCROLLBAR),
				EndContainer(),
				NWidget(NWID_SELECTION, Colours::Invalid, WID_UPD_SCROLLBAR_SEL),
					NWidget(NWID_VSCROLLBAR, Colours::Grey, WID_UPD_SCROLLBAR),
				EndContainer(),
			EndContainer(),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_UPD_SKIP), SetMinimalSize(71, 12), SetFill(1, 1), SetStringTip(STR_UPDATE_SKIP, STR_UPDATE_SKIP_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_UPD_NO), SetMinimalSize(71, 12), SetFill(1, 1), SetStringTip(STR_UPDATE_NO, STR_UPDATE_NO_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_UPD_YES), SetMinimalSize(71, 12), SetFill(1, 1), SetStringTip(STR_UPDATE_YES, STR_UPDATE_YES_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
};

/** Description of the UpdateWindow. */
static WindowDesc _update_desc(__FILE__, __LINE__,
	WindowPosition::Center, nullptr, 0, 0,
	WindowClass::UpdateAvailable, WindowClass::None,
	WindowDefaultFlag::Modal,
	_nested_update_widgets
);

/**
 * Ask the player whether to update the game.
 * @param offer The update.
 */
void ShowUpdateWindow(UpdateOffer offer)
{
	CloseWindowByClass(WindowClass::UpdateAvailable);
	new UpdateWindow(_update_desc, std::move(offer));
}
