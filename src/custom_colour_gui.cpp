/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file custom_colour_gui.cpp GUI for picking a custom company colour from the game's palette. */

#include "stdafx.h"
#include "custom_colour_gui.h"
#include "custom_colour.h"
#include "window_gui.h"
#include "window_func.h"
#include "company_func.h"
#include "debug_bridge.h"
#include "palette_func.h"
#include "strings_func.h"
#include "gfx_func.h"
#include "core/format.hpp"
#include "zoom_func.h"

#include "widgets/custom_colour_widget.h"

#include "table/strings.h"

#include "safeguards.h"

/** Number of colours in a row of the colour grid: the longest run of the palette. */
static constexpr uint CUSTOM_COLOUR_GRID_COLUMNS = 15;

/**
 * Get the layout of the colour grid: each run of the palette which is long enough to shade vehicles with is a row,
 * from dark to light; the colours of the short runs follow in rows of their own.
 * @return The palette indices of each row.
 */
static const std::vector<std::vector<uint8_t>> &GetCustomColourGridRows()
{
	static const std::vector<std::vector<uint8_t>> rows = []() {
		std::vector<std::vector<uint8_t>> rows;
		std::vector<uint8_t> rest;
		for (const CustomColourRun &run : GetCustomColourRuns()) {
			std::vector<uint8_t> row;
			for (uint i = run.start; i < static_cast<uint>(run.start) + run.length; i++) {
				if (GetCustomColourPaletteIndex(GetPaletteCustomColour(static_cast<uint8_t>(i))) == static_cast<int>(i)) row.push_back(static_cast<uint8_t>(i));
			}
			assert(row.size() <= CUSTOM_COLOUR_GRID_COLUMNS);
			if (run.length >= CUSTOM_COLOUR_SHADING_RUN_LENGTH) {
				rows.push_back(std::move(row));
			} else {
				rest.insert(rest.end(), row.begin(), row.end());
			}
		}
		for (size_t i = 0; i < rest.size(); i += CUSTOM_COLOUR_GRID_COLUMNS) {
			rows.emplace_back(rest.begin() + i, rest.begin() + std::min(rest.size(), i + CUSTOM_COLOUR_GRID_COLUMNS));
		}
		return rows;
	}();
	return rows;
}

/**
 * Describe the colour grid for the debug bridge.
 * @return "columns;" followed by the palette indices of each row as "index,index,...;".
 */
static std::string DumpCustomColourGrid()
{
	format_buffer buf;
	buf.format("{};", CUSTOM_COLOUR_GRID_COLUMNS);
	for (const auto &row : GetCustomColourGridRows()) {
		for (size_t i = 0; i < row.size(); i++) buf.format("{}{}", i == 0 ? "" : ",", row[i]);
		buf.push_back(';');
	}
	return buf.to_string();
}

DEBUG_BRIDGE_WATCH("custom_colour.picker_grid", DumpCustomColourGrid());

/** Window to pick a custom colour from the colours of the game's palette. */
struct CustomColourPickerWindow : Window {
	uint8_t index = 0; ///< Palette index of the chosen colour.
	CustomColourPickerCallback *callback; ///< Called with the chosen colour.
	WidgetID parent_widget; ///< Widget of the parent window the colour is for, passed to the callback.
	std::optional<bool> starting_colour; ///< State of the starting colour toggle, if it is offered.

	CustomColourPickerWindow(WindowDesc &desc, Window *parent, WidgetID parent_widget, CustomColour initial, CustomColourPickerCallback *callback, std::optional<bool> starting_colour) :
			Window(desc), callback(callback), parent_widget(parent_widget), starting_colour(starting_colour)
	{
		this->parent = parent;
		if (!IsCustomColour(initial)) initial = MakeCustomColour(128, 128, 128);
		this->index = static_cast<uint8_t>(GetCustomColourPaletteIndex(GetNearestPaletteCustomColour(initial)));

		this->CreateNestedTree();
		this->GetWidget<NWidgetStacked>(WID_CCP_STARTING_SEL)->SetDisplayedPlane(this->starting_colour.has_value() ? 0 : SZSP_NONE);
		this->FinishInitNested(0);
		this->SetWidgetLoweredState(WID_CCP_STARTING, this->starting_colour.value_or(false));
	}

	/**
	 * Get the currently chosen colour.
	 * @return The colour.
	 */
	CustomColour GetColour() const
	{
		return GetPaletteCustomColour(this->index);
	}

	/**
	 * Get the size of one colour of the grid.
	 * @return The size in pixels.
	 */
	static Dimension GetCellSize()
	{
		return { static_cast<uint>(ScaleGUITrad(16)), static_cast<uint>(ScaleGUITrad(12)) };
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_CCP_PREVIEW:
				size.height = std::max<uint>(size.height, ScaleGUITrad(32));
				break;

			case WID_CCP_GRID: {
				const Dimension cell = GetCellSize();
				size.width = std::max<uint>(size.width, cell.width * CUSTOM_COLOUR_GRID_COLUMNS);
				size.height = std::max<uint>(size.height, cell.height * static_cast<uint>(GetCustomColourGridRows().size()));
				break;
			}
		}
	}

	/**
	 * Get the rectangle of a colour of the grid.
	 * @param r The grid widget.
	 * @param row Row of the colour.
	 * @param column Column of the colour.
	 * @return The rectangle.
	 */
	static Rect GetCellRect(const Rect &r, uint row, uint column)
	{
		const int rows = static_cast<int>(GetCustomColourGridRows().size());
		const int columns = CUSTOM_COLOUR_GRID_COLUMNS;
		return { r.left + r.Width() * static_cast<int>(column) / columns, r.top + r.Height() * static_cast<int>(row) / rows,
				r.left + r.Width() * static_cast<int>(column + 1) / columns - 1, r.top + r.Height() * static_cast<int>(row + 1) / rows - 1 };
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_CCP_PREVIEW: {
				/* The colour itself on the left, all eight shades on the right. */
				const CustomColour colour = this->GetColour();
				const Rect ir = r.Shrink(WidgetDimensions::scaled.bevel);
				GfxFillRect(r, PC_BLACK);
				const int split = ir.left + ir.Width() * 2 / 5;
				GfxFillRect(ir.left, ir.top, split - 1, ir.bottom, GetCustomColourGradient(colour, Shade::Light));
				const int shades = to_underlying(Shade::End);
				const int shades_left = split + WidgetDimensions::scaled.bevel.left;
				const int shades_width = ir.right + 1 - shades_left;
				for (int i = 0; i < shades; i++) {
					const int left = shades_left + shades_width * i / shades;
					const int right = shades_left + shades_width * (i + 1) / shades - 1;
					GfxFillRect(left, ir.top, right, ir.bottom, GetCustomColourGradient(colour, static_cast<Shade>(i)));
				}
				break;
			}

			case WID_CCP_GRID: {
				GfxFillRect(r, PC_BLACK);
				const auto &rows = GetCustomColourGridRows();
				for (uint row = 0; row < rows.size(); row++) {
					for (uint column = 0; column < rows[row].size(); column++) {
						const uint8_t index = rows[row][column];
						const Rect cell = GetCellRect(r, row, column);
						const Rect inner = cell.Shrink(ScaleGUITrad(1));
						if (index == this->index) GfxFillRect(cell, PC_WHITE);
						GfxFillRect(inner, PixelColour{index});

						/* The main colour of another company cannot be the main colour of this one. */
						if (IsCompanyCustomColourInUse(GetPaletteCustomColour(index), _local_company)) {
							const PixelColour cross = GetColourBrightness(GetDefaultPaletteColour(index)) >= 128 ? PC_BLACK : PC_WHITE;
							GfxDrawLine(inner.left, inner.top, inner.right, inner.bottom, cross, ScaleGUITrad(1));
							GfxDrawLine(inner.left, inner.bottom, inner.right, inner.top, cross, ScaleGUITrad(1));
						}
					}
				}
				break;
			}
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_CCP_GRID: {
				const Rect r = this->GetWidget<NWidgetBase>(widget)->GetCurrentRect();
				const auto &rows = GetCustomColourGridRows();
				if (r.Width() <= 0 || r.Height() <= 0 || pt.x < r.left || pt.y < r.top) break;
				const uint row = static_cast<uint>((pt.y - r.top) * static_cast<int>(rows.size()) / r.Height());
				const uint column = static_cast<uint>((pt.x - r.left) * static_cast<int>(CUSTOM_COLOUR_GRID_COLUMNS) / r.Width());
				if (row >= rows.size() || column >= rows[row].size()) break;

				this->index = rows[row][column];
				this->SetWidgetDirty(WID_CCP_PREVIEW);
				this->SetWidgetDirty(WID_CCP_GRID);
				if (click_count > 1) {
					this->callback(this->parent, this->parent_widget, this->GetColour(), this->starting_colour.value_or(false));
					this->Close();
				}
				break;
			}

			case WID_CCP_STARTING:
				this->starting_colour = !this->starting_colour.value_or(false);
				this->SetWidgetLoweredState(WID_CCP_STARTING, *this->starting_colour);
				this->SetWidgetDirty(WID_CCP_STARTING);
				break;

			case WID_CCP_OK:
				this->callback(this->parent, this->parent_widget, this->GetColour(), this->starting_colour.value_or(false));
				this->Close();
				break;

			case WID_CCP_CANCEL:
				this->Close();
				break;
		}
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_custom_colour_picker_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_CCP_CAPTION), SetStringTip(STR_CUSTOM_COLOUR_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey),
		NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.frametext), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_CCP_PREVIEW), SetMinimalSize(224, 0), SetFill(1, 0), SetToolTip(STR_CUSTOM_COLOUR_PREVIEW_TOOLTIP),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_CCP_GRID), SetMinimalSize(224, 0), SetFill(1, 0), SetToolTip(STR_CUSTOM_COLOUR_GRID_TOOLTIP),
			NWidget(NWID_SELECTION, Colours::Invalid, WID_CCP_STARTING_SEL),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_CCP_STARTING), SetFill(1, 0), SetStringTip(STR_CUSTOM_COLOUR_STARTING, STR_CUSTOM_COLOUR_STARTING_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_CCP_OK), SetFill(1, 0), SetStringTip(STR_BUTTON_OK),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_CCP_CANCEL), SetFill(1, 0), SetStringTip(STR_BUTTON_CANCEL),
	EndContainer(),
};

static WindowDesc _custom_colour_picker_desc(__FILE__, __LINE__,
	WindowPosition::Center, nullptr, 0, 0,
	WindowClass::CustomColourPicker, WindowClass::None,
	WindowDefaultFlag::Construction,
	_nested_custom_colour_picker_widgets
);

/**
 * Show the custom colour picker.
 * @param parent Window the colour is picked for; the picker is closed when this window closes.
 * @param parent_widget Widget of the parent window the colour is for, passed back to the callback.
 * @param initial Initial colour; the palette colour closest to it is selected. If it isn't a custom colour a neutral grey is used.
 * @param callback Function to call with the chosen colour when the user confirms it.
 * @param starting_colour If set, offer a toggle to also use the colour as starting colour of new companies, with this initial state.
 */
void ShowCustomColourPicker(Window *parent, WidgetID parent_widget, CustomColour initial, CustomColourPickerCallback *callback, std::optional<bool> starting_colour)
{
	CloseWindowByClass(WindowClass::CustomColourPicker);
	new CustomColourPickerWindow(_custom_colour_picker_desc, parent, parent_widget, initial, callback, starting_colour);
}
