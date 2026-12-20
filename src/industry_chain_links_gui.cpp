/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file industry_chain_links_gui.cpp The 'Nearby chain' window of an industry: the industries on the map that supply it and the ones it delivers to. */

#include "stdafx.h"
#include "industry_chain_links.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "debug_bridge.h"
#include "dropdown_func.h"
#include "dropdown_type.h"
#include "gfx_func.h"
#include "industry.h"
#include "sector_func.h"
#include "settings_type.h"
#include "sound_func.h"
#include "string_func.h"
#include "strings_func.h"
#include "textbuf_gui.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "town.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"
#include "core/format.hpp"
#include "core/geometry_func.hpp"
#include "core/string_consumer.hpp"
#include "widgets/industry_widget.h"

#include "table/strings.h"

#include "safeguards.h"

void ShowIndustryViewWindow(IndustryID industry);

/** Value of the 'Custom...' item of the maximum distance drop down list. */
static constexpr int ICL_DISTANCE_CUSTOM = -1;

/**
 * Can the industries outside the sectors of the local company be hidden?
 * @return True when the game has sectors and the local client plays in a company; spectators own no sectors.
 */
static bool CanHideUnsectoredChainIndustries()
{
	return AreSectorsEnabled() && Company::IsValidID(_local_company);
}

/** What the nearby chain needs to know of an industry. */
static IndustryChainSource MakeIndustryChainSource(const Industry *i)
{
	IndustryChainSource source;
	source.index = i->index;
	source.type = i->type;
	source.x = TileX(i->location.tile);
	source.y = TileY(i->location.tile);
	source.w = i->location.w;
	source.h = i->location.h;
	for (const auto &p : i->Produced()) {
		if (IsValidCargoType(p.cargo)) source.produced.Set(p.cargo);
	}
	for (const auto &a : i->Accepted()) {
		if (IsValidCargoType(a.cargo)) source.accepted.Set(a.cargo);
	}
	return source;
}

class IndustryChainLinksWindow : public Window {
	/** What a line of the list shows. */
	enum class LineKind : uint8_t {
		Header, ///< 'Supplied by' or 'Delivers to'.
		Cargo,  ///< A cargo, with a tick box for all its industries.
		Group,  ///< Industries of a type; the first line of a type names it.
		Empty,  ///< No industry has the cargo.
		None,   ///< The industry has no cargo at all.
		Gap,    ///< Space between the two sides.
	};

	/** A clickable part of a line. */
	enum class CellKind : uint8_t {
		CargoTick,    ///< Tick box of a cargo.
		IndustryTick, ///< Tick box of an industry.
		IndustryName, ///< Button with the town of an industry; its distance follows it.
	};

	struct Cell {
		CellKind kind;
		IndustryID industry = IndustryID::Invalid(); ///< The industry, not for #CellKind::CargoTick.
		uint distance = 0;                          ///< Distance to the industry.
		int left = 0;                               ///< Offset from the start of the line.
		int width = 0;                              ///< Width of the box or button.
		std::string text;                           ///< Text of a button.
	};

	struct Line {
		LineKind kind;
		bool suppliers = false;  ///< The side of the line.
		bool label = false;      ///< Group line that names the type.
		uint link = 0;           ///< Index of the cargo in its side.
		uint group = 0;          ///< Index of the type in the cargo.
		uint first_cell = 0;     ///< First of its cells.
		uint num_cells = 0;      ///< Number of its cells.
	};

	static inline bool hide_unsectored = false; ///< Leave out the industries outside the sectors of the local company.

	IndustryChainLinks links;         ///< The listed industries.
	IndustryChainSelection selection; ///< The ticked industries.
	uint max_distance;                ///< Industries farther than this are not listed.
	std::vector<Line> lines;          ///< The lines of the list.
	std::vector<Cell> cells;          ///< The clickable parts of the lines.
	Scrollbar *vscroll = nullptr;
	int line_height = 0;              ///< Height of a line.
	int tick_size = 0;                ///< Width and height of a tick box.
	int button_height = 0;            ///< Height of a button with the town of an industry.
	int type_width = 0;               ///< Width of the column with the industry types.
	Dimension cargo_icon_size{};      ///< Largest cargo icon.

	/** The list is kept up to date with what happens on the map: cargo slots, sectors and the company of the client change without notice. */
	const IntervalTimer<TimerWindow> refresh_interval = {TimeType::Milliseconds(3000), [this](auto) {
		this->Rebuild();
	}};

	const IndustryChainCargoLink &GetLink(const Line &line) const
	{
		return (line.suppliers ? this->links.inputs : this->links.outputs)[line.link];
	}

	/** Collect the industries, lay the list out again and update the lines on the map. */
	void Rebuild()
	{
		const Industry *self = Industry::GetIfValid(this->window_number);
		if (self == nullptr) return;

		const bool can_hide = CanHideUnsectoredChainIndustries();
		this->SetWidgetDisabledState(WID_ICL_HIDE_UNSECTORED, !can_hide);
		this->SetWidgetLoweredState(WID_ICL_HIDE_UNSECTORED, IndustryChainLinksWindow::hide_unsectored);
		const bool hide = can_hide && IndustryChainLinksWindow::hide_unsectored;

		std::vector<IndustryChainSource> others;
		others.reserve(Industry::GetNumItems());
		for (const Industry *i : Industry::Iterate()) {
			if (i == self) continue;
			if (hide && !CompanyHasSectorRightsInArea(i->location, _local_company)) continue;
			others.push_back(MakeIndustryChainSource(i));
		}

		std::vector<CargoType> accepted;
		for (const auto &a : self->Accepted()) accepted.push_back(a.cargo);
		std::vector<CargoType> produced;
		for (const auto &p : self->Produced()) produced.push_back(p.cargo);

		this->links = BuildIndustryChainLinks(MakeIndustryChainSource(self), accepted, produced, others, this->max_distance);
		this->selection.Restrict(this->links);
		this->BuildLayout();
		this->UpdateMapLines();
		this->SetDirty();
	}

	/** Name of an industry type with the number of its listed industries. */
	static std::string GetGroupLabel(const IndustryChainTypeGroup &group)
	{
		return GetString(STR_INDUSTRY_NEARBY_CHAIN_TYPE, GetIndustrySpec(group.type)->name, group.entries.size());
	}

	/** Lay out the lines of one side. */
	void BuildSideLayout(bool suppliers, int width)
	{
		const std::vector<IndustryChainCargoLink> &side = suppliers ? this->links.inputs : this->links.outputs;
		if (side.empty()) return;

		if (!this->lines.empty()) this->lines.push_back({.kind = LineKind::Gap});
		this->lines.push_back({.kind = LineKind::Header, .suppliers = suppliers});

		const int indent = WidgetDimensions::scaled.hsep_indent;
		const int start = indent + this->type_width + WidgetDimensions::scaled.hsep_wide;
		const int name_padding = WidgetDimensions::scaled.framerect.Horizontal() + WidgetDimensions::scaled.hsep_normal;

		for (uint l = 0; l < side.size(); l++) {
			const IndustryChainCargoLink &link = side[l];
			this->lines.push_back({.kind = LineKind::Cargo, .suppliers = suppliers, .link = l, .first_cell = static_cast<uint>(this->cells.size()), .num_cells = 1});
			this->cells.push_back({.kind = CellKind::CargoTick, .left = 0, .width = this->tick_size, .text = {}});

			if (link.groups.empty()) {
				this->lines.push_back({.kind = LineKind::Empty, .suppliers = suppliers, .link = l});
				continue;
			}

			for (uint g = 0; g < link.groups.size(); g++) {
				this->lines.push_back({.kind = LineKind::Group, .suppliers = suppliers, .label = true, .link = l, .group = g, .first_cell = static_cast<uint>(this->cells.size())});
				int x = start;
				for (const IndustryChainEntry &entry : link.groups[g].entries) {
					const Industry *i = Industry::GetIfValid(entry.industry);
					if (i == nullptr) continue; // Removed, and the list is not rebuilt yet.
					std::string name = GetString(STR_TOWN_NAME, i->town->index);
					const int name_width = GetStringBoundingBox(name).width + name_padding;
					const int distance_width = GetStringBoundingBox(GetString(STR_JUST_INT, entry.distance)).width;
					const int entry_width = this->tick_size + WidgetDimensions::scaled.hsep_normal + name_width + WidgetDimensions::scaled.hsep_normal + distance_width;

					if (x != start && x + entry_width > width) {
						/* The entries of a type go on over the next lines. */
						this->lines.push_back({.kind = LineKind::Group, .suppliers = suppliers, .link = l, .group = g, .first_cell = static_cast<uint>(this->cells.size())});
						x = start;
					}
					this->cells.push_back({.kind = CellKind::IndustryTick, .industry = entry.industry, .distance = entry.distance, .left = x, .width = this->tick_size, .text = {}});
					x += this->tick_size + WidgetDimensions::scaled.hsep_normal;
					this->cells.push_back({.kind = CellKind::IndustryName, .industry = entry.industry, .distance = entry.distance, .left = x, .width = name_width, .text = std::move(name)});
					this->lines.back().num_cells += 2;
					x += name_width + WidgetDimensions::scaled.hsep_normal + distance_width + WidgetDimensions::scaled.hsep_wide * 2;
				}
			}
		}
	}

	/** Lay out the list for the width of the panel. */
	void BuildLayout()
	{
		this->lines.clear();
		this->cells.clear();

		const NWidgetBase *panel = this->GetWidget<NWidgetBase>(WID_ICL_PANEL);
		const int width = static_cast<int>(panel->current_x) - WidgetDimensions::scaled.framerect.Horizontal();

		this->type_width = 0;
		for (const auto *side : {&this->links.inputs, &this->links.outputs}) {
			for (const IndustryChainCargoLink &link : *side) {
				for (const IndustryChainTypeGroup &group : link.groups) {
					this->type_width = std::max<int>(this->type_width, GetStringBoundingBox(GetGroupLabel(group)).width);
				}
			}
		}
		this->type_width = std::min(this->type_width, width / 3);

		this->BuildSideLayout(true, width);
		this->BuildSideLayout(false, width);
		if (this->lines.empty()) this->lines.push_back({.kind = LineKind::None});

		this->vscroll->SetCount(this->lines.size());
	}

	/** Draw the lines to the ticked industries on the map. */
	void UpdateMapLines()
	{
		std::vector<IndustryChainMapLine> map_lines;
		const Industry *self = Industry::GetIfValid(this->window_number);
		if (self != nullptr) {
			const TileIndex centre = self->location.GetCenterTile();
			for (IndustryID id : this->selection.industries) {
				const Industry *other = Industry::GetIfValid(id);
				if (other == nullptr) continue;
				const TileIndex other_centre = other->location.GetCenterTile();
				if (this->selection.suppliers) {
					map_lines.push_back({other_centre, centre, true});
				} else {
					map_lines.push_back({centre, other_centre, false});
				}
			}
		}
		SetViewportIndustryChainLines(this->window_number, std::move(map_lines));
	}

	/** Part of a line, \a left pixels from its start. */
	static Rect Place(const Rect &line, int left, int width)
	{
		const bool rtl = _current_text_dir == TD_RTL;
		return line.Indent(left, rtl).WithWidth(width, rtl);
	}

	/** The box of a cell in its line. */
	Rect GetCellRect(const Rect &line, const Cell &cell) const
	{
		return Place(line, cell.left, cell.width).CentreToHeight(cell.kind == CellKind::IndustryName ? this->button_height : this->tick_size);
	}

	/** The area of the list within the panel. */
	Rect GetListRect() const
	{
		return this->GetWidget<NWidgetBase>(WID_ICL_PANEL)->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);
	}

	/**
	 * Call a function for each visible line.
	 * @param func Called with the line and its rectangle.
	 */
	template <typename F>
	void ForEachVisibleLine(F func) const
	{
		const Rect r = this->GetListRect();
		const size_t first = this->vscroll->GetPosition();
		const size_t last = std::min<size_t>(this->lines.size(), first + this->vscroll->GetCapacity());
		for (size_t n = first; n < last; n++) {
			const int top = r.top + static_cast<int>(n - first) * this->line_height;
			func(this->lines[n], Rect{r.left, top, r.right, top + this->line_height - 1});
		}
	}

	void DrawTick(const Rect &r, bool ticked) const
	{
		DrawFrameRect(r, Colours::Cream, ticked ? FrameFlag::Lowered : FrameFlags{});
		if (ticked) DrawString(r.left, r.right, CentreBounds(r.top, r.bottom, GetCharacterHeight(FontSize::Normal)), STR_JUST_CHECKMARK, TextColour::Black, AlignmentH::Centre);
	}

	void DrawLine(const Line &line, const Rect &r) const
	{
		const bool rtl = _current_text_dir == TD_RTL;
		const int text_top = CentreBounds(r.top, r.bottom, GetCharacterHeight(FontSize::Normal));
		auto draw_text = [&](const Rect &tr, std::string_view str, TextColour colour) {
			DrawString(tr.left, tr.right, text_top, str, colour);
		};

		switch (line.kind) {
			case LineKind::Gap:
				break;

			case LineKind::None:
				draw_text(r, GetString(STR_INDUSTRY_NEARBY_CHAIN_NONE), TextColour::Black);
				break;

			case LineKind::Header:
				draw_text(r, GetString(line.suppliers ? STR_INDUSTRY_NEARBY_CHAIN_SUPPLIED_BY : STR_INDUSTRY_NEARBY_CHAIN_DELIVERS_TO), TextColour::White);
				break;

			case LineKind::Empty:
				draw_text(r.Indent(WidgetDimensions::scaled.hsep_indent, rtl), GetString(line.suppliers ? STR_INDUSTRY_NEARBY_CHAIN_NO_SUPPLIER : STR_INDUSTRY_NEARBY_CHAIN_NO_CLIENT), TextColour::Black);
				break;

			case LineKind::Cargo: {
				const IndustryChainCargoLink &link = this->GetLink(line);
				this->DrawTick(this->GetCellRect(r, this->cells[line.first_cell]), this->selection.ContainsAll(line.suppliers, link));

				const CargoSpec *cs = CargoSpec::Get(link.cargo);
				Rect ir = r.Indent(this->tick_size + WidgetDimensions::scaled.hsep_normal, rtl);
				const SpriteID icon = cs->GetCargoIcon();
				const Dimension d = GetSpriteSize(icon);
				const Rect icon_rect = ir.WithWidth(this->cargo_icon_size.width, rtl);
				DrawSprite(icon, PAL_NONE, CentreBounds(icon_rect.left, icon_rect.right, d.width), CentreBounds(r.top, r.bottom, d.height));
				draw_text(ir.Indent(this->cargo_icon_size.width + WidgetDimensions::scaled.hsep_normal, rtl), GetString(cs->name), TextColour::Black);
				break;
			}

			case LineKind::Group: {
				const IndustryChainCargoLink &link = this->GetLink(line);
				if (line.label) draw_text(Place(r, WidgetDimensions::scaled.hsep_indent, this->type_width), GetGroupLabel(link.groups[line.group]), TextColour::Black);

				for (uint c = line.first_cell; c < line.first_cell + line.num_cells; c++) {
					const Cell &cell = this->cells[c];
					const Rect cr = this->GetCellRect(r, cell);
					if (cell.kind == CellKind::IndustryTick) {
						this->DrawTick(cr, this->selection.Contains(line.suppliers, link.cargo, cell.industry));
					} else {
						DrawFrameRect(cr, Colours::Cream, {});
						DrawString(cr.left, cr.right, text_top, cell.text, TextColour::Black, AlignmentH::Centre);
						const std::string distance = GetString(STR_JUST_INT, cell.distance);
						const int after = cell.left + cell.width + WidgetDimensions::scaled.hsep_normal;
						draw_text(Place(r, after, GetStringBoundingBox(distance).width), distance, TextColour::Black);
					}
				}
				break;
			}
		}
	}

	void SetMaxDistance(uint distance)
	{
		distance = Clamp(distance, INDUSTRY_CHAIN_DISTANCE_MIN, INDUSTRY_CHAIN_DISTANCE_MAX);
		_settings_client.gui.industry_chain_max_distance = static_cast<uint16_t>(distance);
		if (distance == this->max_distance) return;
		this->max_distance = distance;
		this->Rebuild();
	}

public:
	IndustryChainLinksWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->max_distance = Clamp<uint>(_settings_client.gui.industry_chain_max_distance, INDUSTRY_CHAIN_DISTANCE_MIN, INDUSTRY_CHAIN_DISTANCE_MAX);
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_ICL_SCROLLBAR);
		this->FinishInitNested(window_number);
		this->Rebuild();
	}

	void Close(int data = 0) override
	{
		SetViewportIndustryChainLines(this->window_number, {});
		this->Window::Close(data);
	}

	void OnInit() override
	{
		this->cargo_icon_size = GetLargestCargoIconSize();
		this->tick_size = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.framerect.Vertical();
		this->button_height = this->tick_size;
		this->line_height = std::max<int>(this->button_height, this->cargo_icon_size.height) + WidgetDimensions::scaled.vsep_normal;
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_ICL_CAPTION: return GetString(STR_INDUSTRY_NEARBY_CHAIN_CAPTION, this->window_number);
			case WID_ICL_DISTANCE: return GetString(STR_INDUSTRY_NEARBY_CHAIN_DISTANCE_TILES, this->max_distance);
			default: return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_ICL_PANEL:
				resize.height = this->line_height;
				size.height = 8 * this->line_height + WidgetDimensions::scaled.framerect.Vertical();
				break;

			case WID_ICL_DISTANCE: {
				Dimension d = GetStringBoundingBox(GetString(STR_INDUSTRY_NEARBY_CHAIN_DISTANCE_TILES, INDUSTRY_CHAIN_DISTANCE_MAX));
				d = maxdim(d, GetStringBoundingBox(STR_INDUSTRY_NEARBY_CHAIN_DISTANCE_CUSTOM));
				d.width += padding.width;
				d.height += padding.height;
				size = maxdim(size, d);
				break;
			}
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_ICL_PANEL) return;
		this->ForEachVisibleLine([this](const Line &line, const Rect &lr) { this->DrawLine(line, lr); });
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_ICL_PANEL, WidgetDimensions::scaled.framerect.Vertical());
		this->BuildLayout();
	}

	void OnClick(Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_ICL_PANEL:
				this->ForEachVisibleLine([&](const Line &line, const Rect &lr) {
					if (!lr.Contains(pt)) return;
					this->OnLineClick(line, lr, pt);
				});
				break;

			case WID_ICL_DISTANCE: {
				DropDownList list;
				bool preset = false;
				for (uint distance : INDUSTRY_CHAIN_DISTANCE_PRESETS) {
					list.push_back(MakeDropDownListStringItem(GetString(STR_INDUSTRY_NEARBY_CHAIN_DISTANCE_TILES, distance), static_cast<int>(distance)));
					preset |= distance == this->max_distance;
				}
				if (!preset) list.push_back(MakeDropDownListStringItem(GetString(STR_INDUSTRY_NEARBY_CHAIN_DISTANCE_TILES, this->max_distance), static_cast<int>(this->max_distance)));
				list.push_back(MakeDropDownListStringItem(STR_INDUSTRY_NEARBY_CHAIN_DISTANCE_CUSTOM, ICL_DISTANCE_CUSTOM));
				ShowDropDownList(this, std::move(list), static_cast<int>(this->max_distance), widget);
				break;
			}

			case WID_ICL_HIDE_UNSECTORED:
				IndustryChainLinksWindow::hide_unsectored = !IndustryChainLinksWindow::hide_unsectored;
				SndClickBeep();
				/* The choice is of all the nearby chain windows. */
				InvalidateWindowClassesData(WindowClass::IndustryChainLinks);
				break;
		}
	}

	void OnLineClick(const Line &line, const Rect &lr, Point pt)
	{
		if (line.kind == LineKind::Cargo) {
			this->selection.ToggleCargo(line.suppliers, this->GetLink(line));
		} else if (line.kind == LineKind::Group) {
			const Cell *clicked = nullptr;
			for (uint c = line.first_cell; c < line.first_cell + line.num_cells; c++) {
				if (this->GetCellRect(lr, this->cells[c]).Contains(pt)) clicked = &this->cells[c];
			}
			if (clicked == nullptr) return;

			if (clicked->kind == CellKind::IndustryName) {
				if (Industry::IsValidID(clicked->industry)) ShowIndustryViewWindow(clicked->industry);
				return;
			}
			this->selection.ToggleIndustry(line.suppliers, this->GetLink(line).cargo, clicked->industry);
		} else {
			return;
		}

		SndClickBeep();
		this->UpdateMapLines();
		this->SetDirty();
	}

	void OnDropdownSelect(WidgetID widget, int index, int) override
	{
		if (widget != WID_ICL_DISTANCE) return;
		if (index == ICL_DISTANCE_CUSTOM) {
			ShowQueryString(GetString(STR_JUST_INT, this->max_distance), STR_INDUSTRY_NEARBY_CHAIN_DISTANCE_QUERY_CAPTION, 6, this, CS_NUMERAL, {});
		} else {
			this->SetMaxDistance(static_cast<uint>(index));
		}
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		if (!str.has_value() || str->empty()) return;
		auto value = ParseInteger<uint>(*str, 10, true);
		if (value.has_value()) this->SetMaxDistance(*value);
	}

	/**
	 * Some data on this window has become invalid: industries were built or removed, or the sectors changed.
	 * @param data Unused.
	 * @param gui_scope Whether the call is done from GUI scope. You may not do everything when not in GUI scope. See #InvalidateWindowData() for details.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->Rebuild();
	}

	/** State of the window for the debug bridge: 'number|max distance|hide unsectored|can hide|ticked|links'. */
	void Dump(format_target &buf) const
	{
		buf.format("{}|{}|{}|{}|", this->window_number, this->max_distance, IndustryChainLinksWindow::hide_unsectored ? 1 : 0, this->IsWidgetDisabled(WID_ICL_HIDE_UNSECTORED) ? 0 : 1);
		if (!this->selection.IsEmpty()) {
			buf.format("{}{}:", this->selection.suppliers ? 'S' : 'C', this->selection.cargo);
			for (size_t n = 0; n < this->selection.industries.size(); n++) buf.format("{}{}", n == 0 ? "" : ",", this->selection.industries[n].base());
		}
		buf.push_back('|');
		for (const auto *side : {&this->links.inputs, &this->links.outputs}) {
			for (const IndustryChainCargoLink &link : *side) {
				buf.format("{}{}=", side == &this->links.inputs ? 'S' : 'C', link.cargo);
				for (const IndustryChainTypeGroup &group : link.groups) {
					buf.format("[{}:", group.type);
					for (size_t n = 0; n < group.entries.size(); n++) buf.format("{}{}@{}", n == 0 ? "" : ",", group.entries[n].industry.base(), group.entries[n].distance);
					buf.push_back(']');
				}
				buf.push_back(' ');
			}
		}
	}

	/** Screen positions of the visible tick boxes and buttons for the debug bridge: 'number|kind side cargo:industry@x,y ...'. */
	void DumpCells(format_target &buf) const
	{
		buf.format("{}|", this->window_number);
		this->ForEachVisibleLine([&](const Line &line, const Rect &lr) {
			if (line.kind != LineKind::Cargo && line.kind != LineKind::Group) return;
			const CargoType cargo = this->GetLink(line).cargo;
			for (uint c = line.first_cell; c < line.first_cell + line.num_cells; c++) {
				const Cell &cell = this->cells[c];
				const Rect cr = this->GetCellRect(lr, cell);
				const char kind = cell.kind == CellKind::CargoTick ? 'G' : (cell.kind == CellKind::IndustryTick ? 'T' : 'N');
				buf.format("{}{}{}:{}@{},{} ", kind, line.suppliers ? 'S' : 'C', cargo, cell.kind == CellKind::CargoTick ? -1 : static_cast<int>(cell.industry.base()),
						this->left + (cr.left + cr.right) / 2, this->top + (cr.top + cr.bottom) / 2);
			}
		});
	}
};

template <typename F>
static std::string DumpIndustryChainWindows(F func)
{
	format_buffer buf;
	for (const Window *w : Window::Iterate()) {
		const IndustryChainLinksWindow *cw = dynamic_cast<const IndustryChainLinksWindow *>(w);
		if (cw == nullptr) continue;
		func(cw, buf);
		buf.push_back(';');
	}
	return buf.to_string();
}

DEBUG_BRIDGE_WATCH("industry_chain.windows", DumpIndustryChainWindows([](const IndustryChainLinksWindow *w, format_target &buf) { w->Dump(buf); }));
DEBUG_BRIDGE_WATCH("industry_chain.cells", DumpIndustryChainWindows([](const IndustryChainLinksWindow *w, format_target &buf) { w->DumpCells(buf); }));

/** Widget definition of the nearby chain window. */
static constexpr std::initializer_list<NWidgetPart> _nested_industry_chain_links_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Cream),
		NWidget(WWT_CAPTION, Colours::Cream, WID_ICL_CAPTION),
		NWidget(WWT_SHADEBOX, Colours::Cream),
		NWidget(WWT_DEFSIZEBOX, Colours::Cream),
		NWidget(WWT_STICKYBOX, Colours::Cream),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Cream, WID_ICL_PANEL), SetMinimalSize(300, 0), SetResize(1, 1), SetFill(1, 1), SetToolTip(STR_INDUSTRY_NEARBY_CHAIN_LIST_TOOLTIP), SetScrollbar(WID_ICL_SCROLLBAR),
		EndContainer(),
		NWidget(NWID_VSCROLLBAR, Colours::Cream, WID_ICL_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Cream),
			NWidget(WWT_TEXT, Colours::Invalid), SetFill(0, 1), SetPadding(0, WidgetDimensions::unscaled.hsep_normal, 0, WidgetDimensions::unscaled.hsep_normal), SetStringTip(STR_INDUSTRY_NEARBY_CHAIN_MAX_DISTANCE),
		EndContainer(),
		NWidget(WWT_DROPDOWN, Colours::Cream, WID_ICL_DISTANCE), SetFill(0, 1), SetToolTip(STR_INDUSTRY_NEARBY_CHAIN_MAX_DISTANCE_TOOLTIP),
		NWidget(WWT_TEXTBTN, Colours::Cream, WID_ICL_HIDE_UNSECTORED), SetFill(0, 1), SetStringTip(STR_SMALLMAP_HIDE_UNSECTORED, STR_SMALLMAP_TOOLTIP_HIDE_UNSECTORED),
		NWidget(WWT_PANEL, Colours::Cream), SetFill(1, 1), SetResize(1, 0), EndContainer(),
		NWidget(WWT_RESIZEBOX, Colours::Cream),
	EndContainer(),
};

/** Window definition of the nearby chain window. */
static WindowDesc _industry_chain_links_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "industry_nearby_chain", 420, 320,
	WindowClass::IndustryChainLinks, WindowClass::None,
	{},
	_nested_industry_chain_links_widgets
);

/**
 * Open the nearby chain window of an industry: the industries on the map that supply it and the ones it delivers to.
 * @param industry The industry.
 */
void ShowIndustryChainLinksWindow(IndustryID industry)
{
	if (!Industry::IsValidID(industry)) return;
	AllocateWindowDescFront<IndustryChainLinksWindow>(_industry_chain_links_desc, industry);
}
