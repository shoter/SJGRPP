/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file subsidy_gui.cpp GUI for subsidies. */

#include "stdafx.h"
#include "company_base.h"
#include "company_func.h"
#include "debug_bridge.h"
#include "industry.h"
#include "town.h"
#include "window_gui.h"
#include "strings_func.h"
#include "date_func.h"
#include "viewport_func.h"
#include "gui.h"
#include "subsidy_func.h"
#include "subsidy_base.h"
#include "sector_func.h"
#include "sound_func.h"
#include "tilearea_type.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "window_func.h"
#include "core/format.hpp"
#include "core/geometry_func.hpp"

#include "widgets/subsidy_widget.h"

#include "table/strings.h"

#include "safeguards.h"

/**
 * Can the list of subsidies be limited to the sectors of the local company?
 * @return True when the game has sectors and the local client plays in a company; spectators own no sectors.
 */
static bool CanFilterSubsidiesBySector()
{
	return AreSectorsEnabled() && Company::IsValidID(_local_company);
}

/**
 * Get the area of the source or destination of a subsidy.
 * @param source The town or industry.
 * @return The centre tile of the town, or the location of the industry.
 */
static TileArea GetSubsidyEndArea(const Source &source)
{
	switch (source.type) {
		case SourceType::Industry: return Industry::Get(source.ToIndustryID())->location;
		case SourceType::Town:     return TileArea(Town::Get(source.ToTownID())->xy, 1, 1);
		default: NOT_REACHED();
	}
}

struct SubsidyListWindow : Window {
	static inline bool only_own_sectors = false; ///< Leave out the subsidies outside the sectors of the local company.

	Scrollbar *vscroll = nullptr;
	Dimension cargo_icon_size{};

	/** The sectors, their owners and the company of the client change without notice. */
	const IntervalTimer<TimerWindow> refresh_interval = {TimeType::Milliseconds(3000), [this](auto) {
		this->OnInvalidateData();
	}};

	/**
	 * Is the sector filter on and usable?
	 * @return True when only the subsidies in the sectors of the local company are listed.
	 */
	bool IsFiltering() const
	{
		return SubsidyListWindow::only_own_sectors && CanFilterSubsidiesBySector();
	}

	/**
	 * Is a subsidy listed?
	 * @param s The subsidy.
	 * @return False when the sector filter is on and the source or the destination is outside the sectors of the local company.
	 */
	bool IsListed(const Subsidy *s) const
	{
		if (!this->IsFiltering()) return true;
		return CompanyHasSectorRightsInAreas(GetSubsidyEndArea(s->src), GetSubsidyEndArea(s->dst), _local_company);
	}

	/** Show the row of the sector filter only in games with sectors. */
	void UpdateSectorFilterRow()
	{
		this->GetWidget<NWidgetStacked>(WID_SUL_SEL_OWN_SECTORS)->SetDisplayedPlane(AreSectorsEnabled() ? 0 : SZSP_NONE);
	}

	SubsidyListWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_SUL_SCROLLBAR);
		this->UpdateSectorFilterRow();
		this->FinishInitNested(window_number);
		this->OnInvalidateData(0);
	}

	void OnInit() override
	{
		this->cargo_icon_size = GetLargestCargoIconSize();
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget == WID_SUL_OWN_SECTORS) {
			SubsidyListWindow::only_own_sectors = !SubsidyListWindow::only_own_sectors;
			SndClickBeep();
			this->InvalidateData();
			return;
		}
		if (widget != WID_SUL_PANEL) return;

		int y = this->vscroll->GetScrolledRowFromWidget(pt.y, this, WID_SUL_PANEL, WidgetDimensions::scaled.framerect.top);
		int num = 0;
		for (const Subsidy *s : Subsidy::Iterate()) {
			if (!this->IsListed(s)) continue;
			if (!s->IsAwarded()) {
				y--;
				if (y == 0) {
					this->HandleClick(s);
					return;
				}
				num++;
			}
		}

		if (num == 0) {
			y--; // "None"
			if (y < 0) return;
		}

		y -= 2; // "Services already subsidised:"
		if (y < 0) return;

		for (const Subsidy *s : Subsidy::Iterate()) {
			if (s->IsAwarded() && this->IsListed(s)) {
				y--;
				if (y == 0) {
					this->HandleClick(s);
					return;
				}
			}
		}
	}

	void HandleClick(const Subsidy *s)
	{
		/* determine src coordinate for subsidy and try to scroll to it */
		TileIndex xy;
		switch (s->src.type) {
			case SourceType::Industry: xy = Industry::Get(s->src.ToIndustryID())->location.tile; break;
			case SourceType::Town:     xy =     Town::Get(s->src.ToTownID())->xy; break;
			default: NOT_REACHED();
		}

		if (_ctrl_pressed || !ScrollMainWindowToTile(xy)) {
			if (_ctrl_pressed) ShowExtraViewportWindow(xy);

			/* otherwise determine dst coordinate for subsidy and scroll to it */
			switch (s->dst.type) {
				case SourceType::Industry: xy = Industry::Get(s->dst.ToIndustryID())->location.tile; break;
				case SourceType::Town:     xy =     Town::Get(s->dst.ToTownID())->xy; break;
				default: NOT_REACHED();
			}

			if (_ctrl_pressed) {
				ShowExtraViewportWindow(xy);
			} else {
				ScrollMainWindowToTile(xy);
			}
		}
	}

	/**
	 * Count the number of lines in this window.
	 * @return the number of lines
	 */
	uint CountLines() const
	{
		/* Count number of (non) awarded subsidies */
		uint num_awarded = 0;
		uint num_not_awarded = 0;
		for (const Subsidy *s : Subsidy::Iterate()) {
			if (!this->IsListed(s)) continue;
			if (!s->IsAwarded()) {
				num_not_awarded++;
			} else {
				num_awarded++;
			}
		}

		/* Count the 'none' lines */
		if (num_awarded     == 0) num_awarded = 1;
		if (num_not_awarded == 0) num_not_awarded = 1;

		/* Offered, accepted and an empty line before the accepted ones. */
		return 3 + num_awarded + num_not_awarded;
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget != WID_SUL_PANEL) return;
		Dimension d = maxdim(GetStringBoundingBox(STR_SUBSIDIES_OFFERED_TITLE), GetStringBoundingBox(STR_SUBSIDIES_SUBSIDISED_TITLE));

		fill.height = resize.height = GetCharacterHeight(FontSize::Normal);

		d.height *= 5;
		d.width += WidgetDimensions::scaled.framerect.Horizontal();
		d.height += WidgetDimensions::scaled.framerect.Vertical();
		size = maxdim(size, d);
	}

	void DrawCargoIcon(const Rect &r, int y_offset, CargoType cargo_type) const
	{
		bool rtl = _current_text_dir == TD_RTL;
		SpriteID icon = CargoSpec::Get(cargo_type)->GetCargoIcon();
		Dimension d = GetSpriteSize(icon);
		Rect ir = r.WithWidth(this->cargo_icon_size.width, rtl).WithHeight(GetCharacterHeight(FontSize::Normal));
		DrawSprite(icon, PAL_NONE, CentreBounds(ir.left, ir.right, d.width), CentreBounds(ir.top, ir.bottom, this->cargo_icon_size.height) + y_offset);
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_SUL_PANEL) return;

		Rect tr = r.Shrink(WidgetDimensions::scaled.framerect);
		Rect sr = tr.Indent(this->cargo_icon_size.width + WidgetDimensions::scaled.hsep_normal, _current_text_dir == TD_RTL);

		int pos = -this->vscroll->GetPosition();
		const int cap = this->vscroll->GetCapacity();

		/* Section for drawing the offered subsidies */
		if (IsInsideMM(pos, 0, cap)) DrawString(tr.left, tr.right, tr.top + pos * GetCharacterHeight(FontSize::Normal), STR_SUBSIDIES_OFFERED_TITLE);
		pos++;

		uint num = 0;
		for (const Subsidy *s : Subsidy::Iterate()) {
			if (!this->IsListed(s)) continue;
			if (!s->IsAwarded()) {
				if (IsInsideMM(pos, 0, cap)) {
					/* Displays the two offered towns */
					const CargoSpec *cs = CargoSpec::Get(s->cargo_type);
					std::string text;

					/* If using wallclock units, show minutes remaining. Otherwise show the date when the subsidy ends. */
					if (EconTime::UsingWallclockUnits()) {
						text = GetString(STR_SUBSIDIES_OFFERED_FROM_TO,
							cs->name, s->src.GetFormat(), s->src.id, s->dst.GetFormat(), s->dst.id,
							STR_SUBSIDIES_OFFERED_EXPIRY_TIME,
							s->remaining + 1); // We get the rest of the current economy month for free, since the expiration is checked on each new month.
					} else {
						text = GetString(STR_SUBSIDIES_OFFERED_FROM_TO,
							cs->name, s->src.GetFormat(), s->src.id, s->dst.GetFormat(), s->dst.id,
							STR_SUBSIDIES_OFFERED_EXPIRY_DATE,
							EconTime::CurDate() - EconTime::CurDay() + s->remaining * 32);
					}

					DrawCargoIcon(tr, pos * GetCharacterHeight(FontSize::Normal), s->cargo_type);
					DrawString(sr.left, sr.right, sr.top + pos * GetCharacterHeight(FontSize::Normal), text);
				}
				pos++;
				num++;
			}
		}

		if (num == 0) {
			if (IsInsideMM(pos, 0, cap)) DrawString(tr.left, tr.right, tr.top + pos * GetCharacterHeight(FontSize::Normal), STR_SUBSIDIES_NONE);
			pos++;
		}

		/* Section for drawing the already granted subsidies */
		pos++;
		if (IsInsideMM(pos, 0, cap)) DrawString(tr.left, tr.right, tr.top + pos * GetCharacterHeight(FontSize::Normal), STR_SUBSIDIES_SUBSIDISED_TITLE);
		pos++;
		num = 0;

		for (const Subsidy *s : Subsidy::Iterate()) {
			if (s->IsAwarded() && this->IsListed(s)) {
				if (IsInsideMM(pos, 0, cap)) {
					const CargoSpec *cs = CargoSpec::Get(s->cargo_type);
					std::string text;

					/* If using wallclock units, show minutes remaining. Otherwise show the date when the subsidy ends. */
					if (EconTime::UsingWallclockUnits()) {
						text = GetString(STR_SUBSIDIES_SUBSIDISED_FROM_TO,
							cs->name, s->src.GetFormat(), s->src.id, s->dst.GetFormat(), s->dst.id,
							s->awarded,
							STR_SUBSIDIES_SUBSIDISED_EXPIRY_TIME,
							s->remaining + 1); // We get the rest of the current economy month for free, since the expiration is checked on each new month.
					} else {
						text = GetString(STR_SUBSIDIES_SUBSIDISED_FROM_TO,
							cs->name, s->src.GetFormat(), s->src.id, s->dst.GetFormat(), s->dst.id,
							s->awarded,
							STR_SUBSIDIES_SUBSIDISED_EXPIRY_DATE,
							EconTime::CurDate() - EconTime::CurDay() + s->remaining * 32);
					}

					/* Displays the two connected stations */
					DrawCargoIcon(tr, pos * GetCharacterHeight(FontSize::Normal), s->cargo_type);
					DrawString(sr.left, sr.right, sr.top + pos * GetCharacterHeight(FontSize::Normal), text);
				}
				pos++;
				num++;
			}
		}

		if (num == 0) {
			if (IsInsideMM(pos, 0, cap)) DrawString(tr.left, tr.right, tr.top + pos * GetCharacterHeight(FontSize::Normal), STR_SUBSIDIES_NONE);
			pos++;
		}
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_SUL_PANEL, WidgetDimensions::scaled.framerect.Vertical());
	}

	/**
	 * Some data on this window has become invalid.
	 * @param data Information about the changed data.
	 * @param gui_scope Whether the call is done from GUI scope. You may not do everything when not in GUI scope. See #InvalidateWindowData() for details.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;

		const bool shown = this->GetWidget<NWidgetStacked>(WID_SUL_SEL_OWN_SECTORS)->shown_plane == 0;
		if (shown != AreSectorsEnabled()) {
			this->UpdateSectorFilterRow();
			this->ReInit();
		}
		this->SetWidgetDisabledState(WID_SUL_OWN_SECTORS, !CanFilterSubsidiesBySector());
		this->SetWidgetLoweredState(WID_SUL_OWN_SECTORS, SubsidyListWindow::only_own_sectors);
		this->vscroll->SetCount(this->CountLines());
		this->SetDirty();
	}

	/** State of the window for the debug bridge: 'filter on|filter usable|button shown|offered subsidies|awarded subsidies'. */
	void Dump(format_target &buf) const
	{
		buf.format("{}|{}|{}|", SubsidyListWindow::only_own_sectors ? 1 : 0, this->IsWidgetDisabled(WID_SUL_OWN_SECTORS) ? 0 : 1,
				this->GetWidget<NWidgetStacked>(WID_SUL_SEL_OWN_SECTORS)->shown_plane == 0 ? 1 : 0);
		for (bool awarded : {false, true}) {
			bool first = true;
			for (const Subsidy *s : Subsidy::Iterate()) {
				if (s->IsAwarded() != awarded || !this->IsListed(s)) continue;
				buf.format("{}{}", first ? "" : ",", s->index.base());
				first = false;
			}
			if (!awarded) buf.push_back('|');
		}
	}
};

DEBUG_BRIDGE_WATCH("subsidy_list.window", []() {
	format_buffer buf;
	const SubsidyListWindow *w = dynamic_cast<const SubsidyListWindow *>(FindWindowById(WindowClass::SubsidyList, 0));
	if (w != nullptr) w->Dump(buf);
	return buf.to_string();
}());

static constexpr std::initializer_list<NWidgetPart> _nested_subsidies_list_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Brown),
		NWidget(WWT_CAPTION, Colours::Brown), SetStringTip(STR_SUBSIDIES_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::Brown),
		NWidget(WWT_DEFSIZEBOX, Colours::Brown),
		NWidget(WWT_STICKYBOX, Colours::Brown),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_SUL_SEL_OWN_SECTORS),
		NWidget(NWID_HORIZONTAL),
			NWidget(WWT_TEXTBTN, Colours::Brown, WID_SUL_OWN_SECTORS), SetStringTip(STR_SUBSIDIES_ONLY_OWN_SECTORS, STR_SUBSIDIES_TOOLTIP_ONLY_OWN_SECTORS),
			NWidget(WWT_PANEL, Colours::Brown), SetFill(1, 1), SetResize(1, 0), EndContainer(),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Brown, WID_SUL_PANEL), SetToolTip(STR_SUBSIDIES_TOOLTIP_CLICK_ON_SERVICE_TO_CENTER), SetResize(1, 1), SetScrollbar(WID_SUL_SCROLLBAR), EndContainer(),
		NWidget(NWID_VERTICAL),
			NWidget(NWID_VSCROLLBAR, Colours::Brown, WID_SUL_SCROLLBAR),
			NWidget(WWT_RESIZEBOX, Colours::Brown),
		EndContainer(),
	EndContainer(),
};

static WindowDesc _subsidies_list_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "list_subsidies", 500, 127,
	WindowClass::SubsidyList, WindowClass::None,
	{},
	_nested_subsidies_list_widgets
);


void ShowSubsidiesList()
{
	AllocateWindowDescFront<SubsidyListWindow>(_subsidies_list_desc, 0);
}
