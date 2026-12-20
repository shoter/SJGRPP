/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_plan_gui.cpp Windows of the construction plans and of the presets of the railway copy and paste tool. */

#include "stdafx.h"
#include "rail_plan.h"
#include "station_type.h"
#include "rail_gui.h"
#include "window_gui.h"
#include "window_func.h"
#include "strings_func.h"
#include "gfx_func.h"
#include "zoom_func.h"
#include "core/geometry_func.hpp"
#include "viewport_func.h"
#include "tilehighlight_func.h"
#include "querystring_gui.h"
#include "company_func.h"
#include "company_base.h"
#include "currency_func.h"
#include "error.h"
#include "settings_type.h"
#include "core/string_consumer.hpp"
#include "string_func.h"
#include "network/network.h"
#include "widgets/rail_widget.h"
#include "debug_bridge.h"
#include "core/format.hpp"

#include "table/strings.h"
#include "table/sprites.h"

#include "safeguards.h"

static StringID RailPlanStateString(RailPlanState state)
{
	switch (state) {
		case RailPlanState::Placed: return STR_RAIL_PLANS_STATE_PLACED;
		case RailPlanState::Building: return STR_RAIL_PLANS_STATE_BUILDING;
		case RailPlanState::Paused: return STR_RAIL_PLANS_STATE_PAUSED;
		case RailPlanState::WaitingForMoney: return STR_RAIL_PLANS_STATE_WAITING_MONEY;
		case RailPlanState::Done: return STR_RAIL_PLANS_STATE_DONE;
		case RailPlanState::DoneWithFailures: return STR_RAIL_PLANS_STATE_DONE_FAILURES;
	}
	return STR_EMPTY;
}

static bool HasWantedPending(const RailPlan &plan)
{
	for (const RailPlanPiece &pp : plan.pieces) {
		if (pp.state == RailPlanPieceState::Pending && pp.wanted) return true;
	}
	return false;
}

/** Window with the construction plans of pasted railways. */
struct RailPlansWindow : Window {
	Scrollbar *vscroll = nullptr;
	uint32_t selected = 0; ///< Id of the selected plan.

	RailPlansWindow(WindowDesc &desc) : Window(desc)
	{
		this->invalidation_policy = WindowInvalidationPolicy::QueueSingle;
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_RPL_SCROLLBAR);
		this->FinishInitNested(0);
		this->OnInvalidateData();
	}

	const RailPlan *Selected() const
	{
		return GetRailPlan(this->selected);
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		const auto &plans = GetRailPlans();
		this->vscroll->SetCount(plans.size());
		if (this->Selected() == nullptr) this->selected = plans.empty() ? 0 : plans.back()->id;

		const RailPlan *plan = this->Selected();
		const bool company = Company::IsValidID(_local_company);
		const bool has = plan != nullptr;
		const bool building = has && (plan->state == RailPlanState::Building || plan->state == RailPlanState::WaitingForMoney);
		const bool pending = has && plan->CountState(RailPlanPieceState::Pending) > 0;
		const bool resumable = has && plan->state == RailPlanState::Paused && HasWantedPending(*plan);

		this->SetWidgetDisabledState(WID_RPL_START, !company || !pending || building);
		this->SetWidgetDisabledState(WID_RPL_PAUSE, !company || !(building || resumable));
		this->GetWidget<NWidgetCore>(WID_RPL_PAUSE)->SetString(building || !resumable ? STR_RAIL_PLANS_PAUSE : STR_RAIL_PLANS_RESUME);
		this->SetWidgetDisabledState(WID_RPL_RETRY, !company || !has || plan->CountState(RailPlanPieceState::Failed) == 0);
		this->SetWidgetDisabledState(WID_RPL_REMOVE, !has);
		this->SetWidgetDisabledState(WID_RPL_GOTO, !has);
		this->SetWidgetDisabledState(WID_RPL_AREA, !company || plans.empty());
		this->SetDirty();
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_RPL_RESERVE:
				return GetString(STR_RAIL_PLANS_RESERVE, static_cast<Money>(_settings_client.gui.rail_plan_money_reserve));

			case WID_RPL_STATUS:
				if (_networking) return GetString(STR_RAIL_PLANS_STATUS_NETWORK, RailPlanCommandsInFlight(), RAIL_PLAN_MAX_IN_FLIGHT_NETWORK);
				return GetString(STR_RAIL_PLANS_STATUS_LOCAL, RAIL_PLAN_MAX_PER_TICK_LOCAL);

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, Dimension &resize) override
	{
		switch (widget) {
			case WID_RPL_LIST:
				resize.height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.matrix.Vertical();
				size.height = resize.height * 6 + WidgetDimensions::scaled.framerect.Vertical();
				size.width = std::max<uint>(size.width, ScaleGUITrad(460));
				break;

			case WID_RPL_RESERVE:
				size = maxdim(size, adddim(GetStringBoundingBox(GetString(STR_RAIL_PLANS_RESERVE, GetParamMaxValue(100000000))), padding));
				break;
		}
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_RPL_LIST, WidgetDimensions::scaled.framerect.Vertical());
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_RPL_LIST) return;
		const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		const auto &plans = GetRailPlans();
		if (plans.empty()) {
			DrawStringMultiLine(ir, STR_RAIL_PLANS_NONE, TextColour::FromString, {AlignmentH::Start, AlignmentV::Top});
			return;
		}
		const int row = this->resize.step_height;
		int y = ir.top;
		auto [first, last] = this->vscroll->GetVisibleRangeIterators(plans);
		for (auto it = first; it != last; ++it) {
			const RailPlan &plan = **it;
			if (plan.id == this->selected) GfxFillRect(r.left + 1, y, r.right - 1, y + row - 1, PC_DARK_GREY);
			const uint failed = plan.CountState(RailPlanPieceState::Failed);
			const uint done = plan.CountState(RailPlanPieceState::Done);
			const std::string text = failed > 0
					? GetString(STR_RAIL_PLANS_ROW_FAILED, plan.id, plan.name, RailPlanStateString(plan.state), done, plan.pieces.size(), failed, plan.RemainingCost())
					: GetString(STR_RAIL_PLANS_ROW, plan.id, plan.name, RailPlanStateString(plan.state), done, plan.pieces.size(), plan.RemainingCost());
			DrawString(ir.left, ir.right, y + (row - GetCharacterHeight(FontSize::Normal)) / 2, text);
			y += row;
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, int click_count) override
	{
		const RailPlan *plan = this->Selected();
		switch (widget) {
			case WID_RPL_LIST: {
				const auto &plans = GetRailPlans();
				auto it = this->vscroll->GetScrolledItemFromWidget(plans, pt.y, this, WID_RPL_LIST, WidgetDimensions::scaled.framerect.top);
				if (it == plans.end()) return;
				this->selected = (*it)->id;
				if (click_count > 1 || _ctrl_pressed) ScrollMainWindowToTile(TileXY(TileX((*it)->origin) + (*it)->w / 2, TileY((*it)->origin) + (*it)->h / 2));
				this->OnInvalidateData();
				break;
			}

			case WID_RPL_START:
				if (plan != nullptr) StartRailPlan(plan->id);
				break;

			case WID_RPL_PAUSE:
				if (plan == nullptr) break;
				if (plan->state == RailPlanState::Building || plan->state == RailPlanState::WaitingForMoney) {
					PauseRailPlan(plan->id);
				} else {
					ResumeRailPlan(plan->id);
				}
				break;

			case WID_RPL_RETRY:
				if (plan != nullptr) RetryRailPlan(plan->id);
				break;

			case WID_RPL_REMOVE:
				if (plan != nullptr) RemoveRailPlan(plan->id);
				break;

			case WID_RPL_GOTO:
				if (plan != nullptr) ScrollMainWindowToTile(TileXY(TileX(plan->origin) + plan->w / 2, TileY(plan->origin) + plan->h / 2));
				break;

			case WID_RPL_AREA:
				HandlePlacePushButton(this, WID_RPL_AREA, SPR_CURSOR_MOUSE, HT_RECT);
				break;

			case WID_RPL_PRESETS:
				ShowRailPresetsWindow();
				break;

			case WID_RPL_RESERVE: {
				const Money shown = static_cast<Money>(_settings_client.gui.rail_plan_money_reserve) * GetCurrency().rate;
				ShowQueryString(GetString(STR_JUST_INT, shown), STR_RAIL_PLANS_RESERVE_QUERY, 15, this, CS_NUMERAL, {});
				break;
			}
		}
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		if (!str.has_value() || str->empty()) return;
		auto value = ParseInteger<uint64_t>(*str, 10, true);
		if (!value.has_value()) return;
		const uint64_t reserve = *value / std::max<uint>(1, GetCurrency().rate);
		_settings_client.gui.rail_plan_money_reserve = static_cast<uint32_t>(std::min<uint64_t>(reserve, UINT32_MAX));
		this->SetDirty();
	}

	void OnPlaceObject([[maybe_unused]] Point pt, TileIndex tile) override
	{
		VpStartPlaceSizing(tile, VPM_X_AND_Y, DDSP_RAIL_PLAN_AREA);
	}

	void OnPlaceDrag(ViewportPlaceMethod select_method, [[maybe_unused]] ViewportDragDropSelectionProcess select_proc, Point pt) override
	{
		VpSelectTilesWithMethod(pt.x, pt.y, select_method);
	}

	void OnPlaceMouseUp([[maybe_unused]] ViewportPlaceMethod select_method, ViewportDragDropSelectionProcess select_proc, Point pt, TileIndex start_tile, TileIndex end_tile) override
	{
		if (pt.x == -1 || select_proc != DDSP_RAIL_PLAN_AREA) return;
		BuildRailPlanArea(start_tile, end_tile);
		ResetObjectToPlace();
	}

	void OnPlaceObjectAbort() override
	{
		this->RaiseWidget(WID_RPL_AREA);
		this->SetWidgetDirty(WID_RPL_AREA);
	}

	void OnRealtimeTick([[maybe_unused]] uint delta_ms) override
	{
		/* The status line and the estimates follow the queue. */
		this->SetWidgetDirty(WID_RPL_STATUS);
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_plans_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RAIL_PLANS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::DarkGreen),
		NWidget(WWT_DEFSIZEBOX, Colours::DarkGreen),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::DarkGreen, WID_RPL_LIST), SetFill(1, 1), SetResize(1, 1), SetScrollbar(WID_RPL_SCROLLBAR), SetToolTip(STR_RAIL_PLANS_LIST_TOOLTIP), EndContainer(),
		NWidget(NWID_VSCROLLBAR, Colours::DarkGreen, WID_RPL_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPL_START), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PLANS_START, STR_RAIL_PLANS_START_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPL_PAUSE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PLANS_PAUSE, STR_RAIL_PLANS_PAUSE_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPL_RETRY), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PLANS_RETRY, STR_RAIL_PLANS_RETRY_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPL_REMOVE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PLANS_REMOVE, STR_RAIL_PLANS_REMOVE_TOOLTIP),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPL_GOTO), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PLANS_GOTO, STR_RAIL_PLANS_GOTO_TOOLTIP),
		NWidget(WWT_TEXTBTN, Colours::DarkGreen, WID_RPL_AREA), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PLANS_AREA, STR_RAIL_PLANS_AREA_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPL_PRESETS), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PLANS_PRESETS, STR_RAIL_PLANS_PRESETS_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPL_RESERVE), SetFill(1, 0), SetResize(1, 0), SetToolTip(STR_RAIL_PLANS_RESERVE_TOOLTIP),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::DarkGreen),
			NWidget(WWT_TEXT, Colours::Invalid, WID_RPL_STATUS), SetFill(1, 0), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect), SetToolTip(STR_RAIL_PLANS_STATUS_TOOLTIP),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, Colours::DarkGreen),
	EndContainer(),
};

static WindowDesc _rail_plans_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_plans", 0, 0,
	WindowClass::RailPlans, WindowClass::None,
	WindowDefaultFlag::Construction,
	_nested_rail_plans_widgets
);

/**
 * Open the plans window.
 * @param select Id of the plan to select, or 0.
 */
void ShowRailPlansWindow(uint32_t select)
{
	RailPlansWindow *w = static_cast<RailPlansWindow *>(BringWindowToFrontById(WindowClass::RailPlans, 0));
	if (w == nullptr) w = new RailPlansWindow(_rail_plans_desc);
	if (select != 0 && GetRailPlan(select) != nullptr) {
		w->selected = select;
		w->OnInvalidateData();
	}
}

void InvalidateRailPlansWindow()
{
	InvalidateWindowData(WindowClass::RailPlans, 0);
}

/** Window with the presets of the railway copy and paste tool. */
struct RailPresetsWindow : Window {
	Scrollbar *vscroll = nullptr;
	std::vector<size_t> visible;  ///< Indices of the presets shown: global ones and the ones of this game.
	int selected = -1;            ///< Row of the selected preset.
	bool save_for_game = false;   ///< Whether the name being asked for is of a preset of this game.

	RailPresetsWindow(WindowDesc &desc) : Window(desc)
	{
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_RPR_SCROLLBAR);
		this->FinishInitNested(0);
		this->OnInvalidateData();
	}

	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;
		this->visible = VisibleRailPresets(GetRailPresets(), CurrentRailPresetGameId());
		this->vscroll->SetCount(this->visible.size());
		if (this->selected >= static_cast<int>(this->visible.size())) this->selected = -1;
		this->SetWidgetsDisabledState(_rail_clipboard.Empty(), WID_RPR_SAVE_GLOBAL, WID_RPR_SAVE_GAME);
		if (CurrentRailPresetGameId() == 0) this->DisableWidget(WID_RPR_SAVE_GAME);
		this->SetWidgetsDisabledState(this->selected < 0, WID_RPR_LOAD, WID_RPR_DELETE);
		this->SetDirty();
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_RPR_CLIPBOARD) {
			if (_rail_clipboard.Empty()) return GetString(STR_RAIL_PRESETS_CLIPBOARD_EMPTY);
			return GetString(STR_RAIL_PRESETS_CLIPBOARD, _rail_clipboard.w, _rail_clipboard.h, _rail_clipboard.pieces.size());
		}
		return this->Window::GetWidgetString(widget, stringid);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, Dimension &resize) override
	{
		if (widget == WID_RPR_LIST) {
			resize.height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.matrix.Vertical();
			size.height = resize.height * 8 + WidgetDimensions::scaled.framerect.Vertical();
			size.width = std::max<uint>(size.width, ScaleGUITrad(360));
		}
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_RPR_LIST, WidgetDimensions::scaled.framerect.Vertical());
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_RPR_LIST) return;
		const Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
		if (this->visible.empty()) {
			DrawStringMultiLine(ir, STR_RAIL_PRESETS_NONE, TextColour::FromString, {AlignmentH::Start, AlignmentV::Top});
			return;
		}
		const auto &presets = GetRailPresets();
		const int row = this->resize.step_height;
		int y = ir.top;
		auto [first, last] = this->vscroll->GetVisibleRangeIterators(this->visible);
		for (auto it = first; it != last; ++it) {
			const RailPreset &preset = presets[*it];
			if (static_cast<int>(it - this->visible.begin()) == this->selected) GfxFillRect(r.left + 1, y, r.right - 1, y + row - 1, PC_DARK_GREY);
			DrawString(ir.left, ir.right, y + (row - GetCharacterHeight(FontSize::Normal)) / 2,
					GetString(STR_RAIL_PRESETS_ROW, preset.name, preset.game_id == 0 ? STR_RAIL_PRESETS_SCOPE_GLOBAL : STR_RAIL_PRESETS_SCOPE_GAME,
							preset.layout.w, preset.layout.h, preset.layout.pieces.size()));
			y += row;
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, int click_count) override
	{
		switch (widget) {
			case WID_RPR_LIST: {
				auto it = this->vscroll->GetScrolledItemFromWidget(this->visible, pt.y, this, WID_RPR_LIST, WidgetDimensions::scaled.framerect.top);
				this->selected = it == this->visible.end() ? -1 : static_cast<int>(it - this->visible.begin());
				this->OnInvalidateData();
				if (click_count > 1 && this->selected >= 0) this->OnClick(pt, WID_RPR_LOAD, 1);
				break;
			}

			case WID_RPR_SAVE_GLOBAL:
			case WID_RPR_SAVE_GAME:
				if (_rail_clipboard.Empty()) break;
				this->save_for_game = widget == WID_RPR_SAVE_GAME;
				ShowQueryString(_rail_clipboard_name.empty() ? GetString(STR_RAIL_PRESETS_DEFAULT_NAME, _rail_clipboard.w, _rail_clipboard.h) : _rail_clipboard_name,
						STR_RAIL_PRESETS_NAME_QUERY, 64, this, CS_ALPHANUMERAL, QueryStringFlag::LengthIsInChars);
				break;

			case WID_RPR_LOAD: {
				if (this->selected < 0) break;
				const RailPreset &preset = GetRailPresets()[this->visible[this->selected]];
				_rail_clipboard = preset.layout;
				_rail_clipboard_name = preset.name;
				this->OnInvalidateData();
				StartRailPasteTool();
				break;
			}

			case WID_RPR_DELETE: {
				if (this->selected < 0) break;
				auto &presets = GetRailPresets();
				presets.erase(presets.begin() + this->visible[this->selected]);
				if (!SaveRailPresets()) ShowErrorMessage(GetEncodedString(STR_RAIL_PRESETS_ERROR_SAVE), {}, WarningLevel::Error);
				this->selected = -1;
				InvalidateWindowData(WindowClass::RailPresets, 0);
				break;
			}
		}
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		if (!str.has_value() || str->empty() || _rail_clipboard.Empty()) return;
		RailPreset preset;
		preset.name = *str;
		preset.game_id = this->save_for_game ? CurrentRailPresetGameId() : 0;
		preset.layout = _rail_clipboard;
		GetRailPresets().push_back(std::move(preset));
		_rail_clipboard_name = *str;
		if (!SaveRailPresets()) ShowErrorMessage(GetEncodedString(STR_RAIL_PRESETS_ERROR_SAVE), {}, WarningLevel::Error);
		InvalidateWindowData(WindowClass::RailPresets, 0);
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_rail_presets_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RAIL_PRESETS_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_SHADEBOX, Colours::DarkGreen),
		NWidget(WWT_DEFSIZEBOX, Colours::DarkGreen),
		NWidget(WWT_STICKYBOX, Colours::DarkGreen),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen),
		NWidget(WWT_TEXT, Colours::Invalid, WID_RPR_CLIPBOARD), SetFill(1, 0), SetResize(1, 0), SetPadding(WidgetDimensions::unscaled.framerect),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::DarkGreen, WID_RPR_LIST), SetFill(1, 1), SetResize(1, 1), SetScrollbar(WID_RPR_SCROLLBAR), SetToolTip(STR_RAIL_PRESETS_LIST_TOOLTIP), EndContainer(),
		NWidget(NWID_VSCROLLBAR, Colours::DarkGreen, WID_RPR_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPR_SAVE_GLOBAL), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_SAVE_GLOBAL, STR_RAIL_PRESETS_SAVE_GLOBAL_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPR_SAVE_GAME), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_SAVE_GAME, STR_RAIL_PRESETS_SAVE_GAME_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPR_LOAD), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_LOAD, STR_RAIL_PRESETS_LOAD_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::DarkGreen, WID_RPR_DELETE), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_RAIL_PRESETS_DELETE, STR_RAIL_PRESETS_DELETE_TOOLTIP),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, Colours::DarkGreen),
	EndContainer(),
};

static WindowDesc _rail_presets_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "rail_presets", 0, 0,
	WindowClass::RailPresets, WindowClass::None,
	WindowDefaultFlag::Construction,
	_nested_rail_presets_widgets
);

void ShowRailPresetsWindow()
{
	if (BringWindowToFrontById(WindowClass::RailPresets, 0) != nullptr) return;
	new RailPresetsWindow(_rail_presets_desc);
}

static std::string DumpRailPresetsWindow()
{
	const Window *w = FindWindowById(WindowClass::RailPresets, 0);
	if (w == nullptr) return {};
	const RailPresetsWindow *pw = static_cast<const RailPresetsWindow *>(w);
	format_buffer buf;
	const auto &presets = GetRailPresets();
	for (size_t i : pw->visible) buf.format("{}|{:08X};", presets[i].name, presets[i].game_id);
	return buf.to_string();
}

DEBUG_BRIDGE_WATCH("rail_presets.visible", DumpRailPresetsWindow());
DEBUG_BRIDGE_WATCH("rail_presets.game_id", fmt::format("{:08X}", CurrentRailPresetGameId()));
DEBUG_BRIDGE_WATCH("rail_clipboard", SerialiseRailPresets({RailPreset{_rail_clipboard_name, 0, _rail_clipboard}}));
