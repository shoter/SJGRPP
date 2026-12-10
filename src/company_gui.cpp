/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file company_gui.cpp %Company related GUIs. */

#include "stdafx.h"
#include "custom_colour.h"
#include "custom_colour_gui.h"
#include "currency_func.h"
#include "error.h"
#include "gui.h"
#include "settings_gui.h"
#include "window_gui.h"
#include "textbuf_gui.h"
#include "viewport_func.h"
#include "company_func.h"
#include "command_func.h"
#include "network/network.h"
#include "network/network_gui.h"
#include "network/network_func.h"
#include "newgrf.h"
#include "company_manager_face.h"
#include "face_images.h"
#include "querystring_gui.h"
#include "stringfilter_type.h"
#include "dropdown_func.h"
#include "fileio_func.h"
#include "core/random_func.hpp"
#include "strings_func.h"
#include "date_func.h"
#include "dropdown_type.h"
#include "tilehighlight_func.h"
#include "company_base.h"
#include "company_cmd.h"
#include "company_gui.h"
#include "core/geometry_func.hpp"
#include "object_cmd.h"
#include "object_type.h"
#include "rail.h"
#include "road.h"
#include "engine_base.h"
#include "window_func.h"
#include "road_func.h"
#include "water.h"
#include "station_func.h"
#include "zoom_func.h"
#include "sortlist_type.h"
#include "group_cmd.h"
#include "group_gui.h"
#include "misc_cmd.h"
#include "core/backup_type.hpp"
#include "core/string_consumer.hpp"
#include "3rdparty/robin_hood/robin_hood.h"

#include "widgets/company_widget.h"

#include "table/strings.h"

#include "dropdown_common_type.h"

#include "safeguards.h"


static void DoSelectCompanyManagerFace(Window *parent);
static void ShowCompanyInfrastructure(CompanyID company);

/** List of revenues. */
static const std::initializer_list<ExpensesType> _expenses_list_revenue = {
	ExpensesType::TrainRevenue,
	ExpensesType::RoadVehRevenue,
	ExpensesType::AircraftRevenue,
	ExpensesType::ShipRevenue,
	ExpensesType::SharingRevenue,
};

/** List of operating expenses. */
static const std::initializer_list<ExpensesType> _expenses_list_operating_costs = {
	ExpensesType::TrainRun,
	ExpensesType::RoadVehRun,
	ExpensesType::AircraftRun,
	ExpensesType::ShipRun,
	ExpensesType::Property,
	ExpensesType::LoanInterest,
	ExpensesType::SharingCost,
};

/** List of capital expenses. */
static const std::initializer_list<ExpensesType> _expenses_list_capital_costs = {
	ExpensesType::Construction,
	ExpensesType::NewVehicles,
	ExpensesType::Other,
};

/** Expense list container. */
struct ExpensesList {
	const StringID title; ///< StringID of list title.
	const std::initializer_list<ExpensesType> &items; ///< List of expenses types.

	ExpensesList(StringID title, const std::initializer_list<ExpensesType> &list) : title(title), items(list)
	{
	}

	uint GetHeight() const
	{
		/* Add up the height of all the lines.  */
		return static_cast<uint>(this->items.size()) * GetCharacterHeight(FontSize::Normal);
	}

	/**
	 * Compute width of the expenses categories.
	 * @return The width in pixels.
	 */
	uint GetListWidth() const
	{
		uint width = 0;
		for (const ExpensesType &et : this->items) {
			width = std::max(width, GetStringBoundingBox(STR_FINANCES_SECTION_CONSTRUCTION + to_underlying(et)).width);
		}
		return width;
	}
};

/** Types of expense lists */
static const std::initializer_list<ExpensesList> _expenses_list_types = {
	{ STR_FINANCES_REVENUE_TITLE,            _expenses_list_revenue },
	{ STR_FINANCES_OPERATING_EXPENSES_TITLE, _expenses_list_operating_costs },
	{ STR_FINANCES_CAPITAL_EXPENSES_TITLE,   _expenses_list_capital_costs },
};

/**
 * Get the total height of the "categories" column.
 * @return The total height in pixels.
 */
static uint GetTotalCategoriesHeight()
{
	/* There's an empty line and blockspace on the year row */
	uint total_height = GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_wide;

	for (const ExpensesList &list : _expenses_list_types) {
		/* Title + expense list + total line + total + blockspace after category */
		total_height += GetCharacterHeight(FontSize::Normal) + list.GetHeight() + WidgetDimensions::scaled.vsep_normal + GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_wide;
	}

	/* Total income */
	total_height += WidgetDimensions::scaled.vsep_normal + GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_wide;

	return total_height;
}

/**
 * Get the required width of the "categories" column, equal to the widest element.
 * @return The required width in pixels.
 */
static uint GetMaxCategoriesWidth()
{
	uint max_width = GetStringBoundingBox(EconTime::UsingWallclockUnits() ? STR_FINANCES_PERIOD_CAPTION : STR_FINANCES_YEAR_CAPTION).width;

	/* Loop through categories to check max widths. */
	for (const ExpensesList &list : _expenses_list_types) {
		/* Title of category */
		max_width = std::max(max_width, GetStringBoundingBox(list.title).width);
		/* Entries in category */
		max_width = std::max(max_width, list.GetListWidth() + WidgetDimensions::scaled.hsep_indent);
	}

	return max_width;
}

/**
 * Draw a category of expenses (revenue, operating expenses, capital expenses).
 * @param r The bounding box to draw in.
 * @param start_y The top to start drawing from.
 * @param list The list of expenses to draw.
 */
static void DrawCategory(const Rect &r, int start_y, const ExpensesList &list)
{
	Rect tr = r.Indent(WidgetDimensions::scaled.hsep_indent, _current_text_dir == TD_RTL);

	tr.top = start_y;

	for (const ExpensesType &et : list.items) {
		DrawString(tr, STR_FINANCES_SECTION_CONSTRUCTION + to_underlying(et));
		tr.top += GetCharacterHeight(FontSize::Normal);
	}
}

/**
 * Draw the expenses categories.
 * @param r Available space for drawing.
 * @note The environment must provide padding at the left and right of \a r.
 */
static void DrawCategories(const Rect &r)
{
	int y = r.top;
	/* Draw description of 12-minute economic period. */
	DrawString(r.left, r.right, y, (EconTime::UsingWallclockUnits() ? STR_FINANCES_PERIOD_CAPTION : STR_FINANCES_YEAR_CAPTION), TextColour::FromString, AlignmentH::Start, true);
	y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_wide;

	for (const ExpensesList &list : _expenses_list_types) {
		/* Draw category title and advance y */
		DrawString(r.left, r.right, y, list.title, TextColour::FromString, AlignmentH::Start);
		y += GetCharacterHeight(FontSize::Normal);

		/* Draw category items and advance y */
		DrawCategory(r, y, list);
		y += list.GetHeight();

		/* Advance y by the height of the horizontal line between amounts and subtotal */
		y += WidgetDimensions::scaled.vsep_normal;

		/* Draw category total and advance y */
		DrawString(r.left, r.right, y, STR_FINANCES_TOTAL_CAPTION, TextColour::FromString, AlignmentH::End);
		y += GetCharacterHeight(FontSize::Normal);

		/* Advance y by a blockspace after this category block */
		y += WidgetDimensions::scaled.vsep_wide;
	}

	/* Draw total profit/loss */
	y += WidgetDimensions::scaled.vsep_normal;
	DrawString(r.left, r.right, y, STR_FINANCES_PROFIT, TextColour::FromString, AlignmentH::Start);
}

/**
 * Draw an amount of money.
 * @param amount Amount of money to draw,
 * @param left   Left coordinate of the space to draw in.
 * @param right  Right coordinate of the space to draw in.
 * @param top    Top coordinate of the space to draw in.
 * @param colour The TextColour of the string.
 */
static void DrawPrice(Money amount, int left, int right, int top, TextColour colour)
{
	StringID str = STR_FINANCES_NEGATIVE_INCOME;
	if (amount == 0) {
		str = STR_FINANCES_ZERO_INCOME;
	} else if (amount < 0) {
		amount = -amount;
		str = STR_FINANCES_POSITIVE_INCOME;
	}
	DrawString(left, right, top, GetString(str, amount), colour, AlignmentH::ForceRight);
}

/**
 * Draw a category of expenses/revenues in the year column.
 * @param r The bounding box to draw in.
 * @param start_y The top to start drawing from.
 * @param list The list of expenses to draw.
 * @param tbl The actual expenses.
 * @return The income sum of the category.
 */
static Money DrawYearCategory(const Rect &r, int start_y, const ExpensesList &list, const Expenses &tbl)
{
	int y = start_y;
	Money sum = 0;

	for (const ExpensesType &et : list.items) {
		Money cost = tbl[et];
		sum += cost;
		if (cost != 0) DrawPrice(cost, r.left, r.right, y, TextColour::Black);
		y += GetCharacterHeight(FontSize::Normal);
	}

	/* Draw the total at the bottom of the category. */
	GfxFillRect(r.left, y, r.right, y + WidgetDimensions::scaled.bevel.top - 1, PC_BLACK);
	y += WidgetDimensions::scaled.vsep_normal;
	if (sum != 0) DrawPrice(sum, r.left, r.right, y, TextColour::White);

	/* Return the sum for the yearly total. */
	return sum;
}


/**
 * Draw a column with prices.
 * @param r    Available space for drawing.
 * @param year Year being drawn.
 * @param tbl  Reference to table of amounts for \a year.
 * @note The environment must provide padding at the left and right of \a r.
 */
static void DrawYearColumn(const Rect &r, int year, const Expenses &tbl)
{
	int y = r.top;
	Money sum;

	/* Year header */
	DrawString(r.left, r.right, y, GetString(STR_FINANCES_YEAR, year), TextColour::FromString, AlignmentH::ForceRight, true);
	y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_wide;

	/* Categories */
	for (const ExpensesList &list : _expenses_list_types) {
		y += GetCharacterHeight(FontSize::Normal);
		sum += DrawYearCategory(r, y, list, tbl);
		/* Expense list + expense category title + expense category total + blockspace after category */
		y += list.GetHeight() + WidgetDimensions::scaled.vsep_normal + GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_wide;
	}

	/* Total income. */
	GfxFillRect(r.left, y, r.right, y + WidgetDimensions::scaled.bevel.top - 1, PC_BLACK);
	y += WidgetDimensions::scaled.vsep_normal;
	DrawPrice(sum, r.left, r.right, y, TextColour::White);
}

static constexpr std::initializer_list<NWidgetPart> _nested_company_finances_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_CF_CAPTION),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_CF_TOGGLE_SIZE), SetSpriteTip(SPR_LARGE_SMALL_WINDOW, STR_TOOLTIP_TOGGLE_LARGE_SMALL_WINDOW), SetAspect(WidgetDimensions::ASPECT_TOGGLE_SIZE),
		NWidget(WWT_SHADEBOX, Colours::Grey),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_CF_SEL_PANEL),
		NWidget(WWT_PANEL, Colours::Grey),
			NWidget(NWID_HORIZONTAL), SetPadding(WidgetDimensions::unscaled.framerect), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_CF_EXPS_CATEGORY), SetMinimalSize(120, 0), SetFill(0, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_CF_EXPS_PRICE1), SetMinimalSize(86, 0), SetFill(0, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_CF_EXPS_PRICE2), SetMinimalSize(86, 0), SetFill(0, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_CF_EXPS_PRICE3), SetMinimalSize(86, 0), SetFill(0, 0),
			EndContainer(),
		EndContainer(),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey),
		NWidget(NWID_HORIZONTAL), SetPadding(WidgetDimensions::unscaled.framerect), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0), SetPIPRatio(0, 1, 2),
			NWidget(NWID_VERTICAL), // Vertical column with 'bank balance', 'loan'
				NWidget(WWT_TEXT, Colours::Invalid), SetStringTip(STR_FINANCES_OWN_FUNDS_TITLE),
				NWidget(WWT_TEXT, Colours::Invalid), SetStringTip(STR_FINANCES_LOAN_TITLE),
				NWidget(WWT_TEXT, Colours::Invalid), SetStringTip(STR_FINANCES_BANK_BALANCE_TITLE), SetPadding(WidgetDimensions::unscaled.vsep_normal, 0, 0, 0),
			EndContainer(),
			NWidget(NWID_VERTICAL), // Vertical column with bank balance amount, loan amount, and total.
				NWidget(WWT_TEXT, Colours::Invalid, WID_CF_OWN_VALUE), SetAlignment({AlignmentH::ForceRight, AlignmentV::Middle}),
				NWidget(WWT_TEXT, Colours::Invalid, WID_CF_LOAN_VALUE), SetAlignment({AlignmentH::ForceRight, AlignmentV::Middle}),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_CF_BALANCE_LINE), SetMinimalSize(0, WidgetDimensions::unscaled.vsep_normal),
				NWidget(WWT_TEXT, Colours::Invalid, WID_CF_BALANCE_VALUE), SetAlignment({AlignmentH::ForceRight, AlignmentV::Middle}),
			EndContainer(),
			NWidget(NWID_SELECTION, Colours::Invalid, WID_CF_SEL_MAXLOAN),
				NWidget(NWID_VERTICAL), SetPIPRatio(0, 0, 1), // Max loan information
					NWidget(WWT_TEXT, Colours::Invalid, WID_CF_INTEREST_RATE),
					NWidget(WWT_TEXT, Colours::Invalid, WID_CF_MAXLOAN_VALUE),
				EndContainer(),
			EndContainer(),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_CF_SEL_BUTTONS),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_CF_INCREASE_LOAN), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_CF_REPAY_LOAN), SetFill(1, 0),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_CF_INFRASTRUCTURE), SetFill(1, 0), SetStringTip(STR_FINANCES_INFRASTRUCTURE_BUTTON, STR_COMPANY_VIEW_INFRASTRUCTURE_TOOLTIP),
		EndContainer(),
	EndContainer(),
};

/** Window class displaying the company finances. */
struct CompanyFinancesWindow : Window {
	static constexpr int NUM_PERIODS = WID_CF_EXPS_PRICE3 - WID_CF_EXPS_PRICE1 + 1;

	Money max_money{};                       ///< The approximate maximum amount of money a company has had over the lifetime of this window
	bool small = false;                      ///< Window is toggled to 'small'.
	uint8_t first_visible = NUM_PERIODS - 1; ///< First visible expenses column. The last column (current) is always visible.
	int query_widget{};                      ///< The widget associated with the current text query input.

	CompanyFinancesWindow(WindowDesc &desc, CompanyID company) : Window(desc)
	{
		const Company *c = Company::Get(company);
		this->max_money = std::max<Money>(abs(c->money) * 2, INT32_MAX);
		this->CreateNestedTree();
		this->SetupWidgets();
		this->FinishInitNested(company);

		this->owner = (Owner)this->window_number;
		this->InvalidateData();
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_CF_CAPTION:
				return GetString(STR_FINANCES_CAPTION, this->window_number, this->window_number);

			case WID_CF_BALANCE_VALUE: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				return GetString(STR_FINANCES_BANK_BALANCE, c->money);
			}

			case WID_CF_LOAN_VALUE: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				return GetString(STR_FINANCES_TOTAL_CURRENCY, c->current_loan);
			}

			case WID_CF_OWN_VALUE: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				return GetString(STR_FINANCES_TOTAL_CURRENCY, c->money - c->current_loan);
			}

			case WID_CF_INTEREST_RATE:
				return GetString(STR_FINANCES_INTEREST_RATE, _settings_game.difficulty.initial_interest);

			case WID_CF_MAXLOAN_VALUE: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				return GetString(STR_FINANCES_MAX_LOAN, c->GetMaxLoan());
			}

			case WID_CF_INCREASE_LOAN:
				return GetString(STR_FINANCES_BORROW_BUTTON, LOAN_INTERVAL);

			case WID_CF_REPAY_LOAN:
				return GetString(STR_FINANCES_REPAY_BUTTON, LOAN_INTERVAL);

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_CF_EXPS_CATEGORY:
				size.width  = GetMaxCategoriesWidth();
				size.height = GetTotalCategoriesHeight();
				break;

			case WID_CF_EXPS_PRICE1:
			case WID_CF_EXPS_PRICE2:
			case WID_CF_EXPS_PRICE3:
				size.height = GetTotalCategoriesHeight();
				[[fallthrough]];

			case WID_CF_BALANCE_VALUE:
			case WID_CF_LOAN_VALUE:
			case WID_CF_OWN_VALUE: {
				uint64_t max_value = GetParamMaxValue(this->max_money);
				size.width = std::max(GetStringBoundingBox(GetString(STR_FINANCES_NEGATIVE_INCOME, max_value)).width, GetStringBoundingBox(GetString(STR_FINANCES_POSITIVE_INCOME, max_value)).width);
				size.width += padding.width;
				break;
			}

			case WID_CF_INTEREST_RATE:
				size.height = GetCharacterHeight(FontSize::Normal);
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_CF_EXPS_CATEGORY:
				DrawCategories(r);
				break;

			case WID_CF_EXPS_PRICE1:
			case WID_CF_EXPS_PRICE2:
			case WID_CF_EXPS_PRICE3: {
				int period = widget - WID_CF_EXPS_PRICE1;
				if (period < this->first_visible) break;

				const Company *c = Company::Get((CompanyID)this->window_number);
				const auto &expenses = c->yearly_expenses[NUM_PERIODS - period - 1];
				DrawYearColumn(r, EconTime::YearToDisplay(EconTime::CurYear() - EconTime::YearDelta{NUM_PERIODS - period - 1}), expenses);
				break;
			}

			case WID_CF_BALANCE_LINE:
				GfxFillRect(r.left, r.top, r.right, r.top + WidgetDimensions::scaled.bevel.top - 1, PC_BLACK);
				break;
		}
	}

	/**
	 * Setup the widgets in the nested tree, such that the finances window is displayed properly.
	 * @note After setup, the window must be (re-)initialized.
	 */
	void SetupWidgets()
	{
		int plane = this->small ? SZSP_NONE : 0;
		this->GetWidget<NWidgetStacked>(WID_CF_SEL_PANEL)->SetDisplayedPlane(plane);
		this->GetWidget<NWidgetStacked>(WID_CF_SEL_MAXLOAN)->SetDisplayedPlane(plane);

		CompanyID company = (CompanyID)this->window_number;
		plane = (company != _local_company) ? SZSP_NONE : 0;
		this->GetWidget<NWidgetStacked>(WID_CF_SEL_BUTTONS)->SetDisplayedPlane(plane);
	}

	void OnPaint() override
	{
		if (!this->IsShaded()) {
			if (!this->small) {
				/* Check that the expenses panel height matches the height needed for the layout. */
				if (GetTotalCategoriesHeight() != this->GetWidget<NWidgetBase>(WID_CF_EXPS_CATEGORY)->current_y) {
					this->SetupWidgets();
					this->ReInit();
					return;
				}
			}

			/* Check that the loan buttons are shown only when the user owns the company. */
			CompanyID company = (CompanyID)this->window_number;
			int req_plane = (company != _local_company) ? SZSP_NONE : 0;
			if (req_plane != this->GetWidget<NWidgetStacked>(WID_CF_SEL_BUTTONS)->shown_plane) {
				this->SetupWidgets();
				this->ReInit();
				return;
			}

			const Company *c = Company::Get(company);
			this->SetWidgetDisabledState(WID_CF_INCREASE_LOAN, c->current_loan >= c->GetMaxLoan()); // Borrow button only shows when there is any more money to loan.
			this->SetWidgetDisabledState(WID_CF_REPAY_LOAN, company != _local_company || c->current_loan == 0); // Repay button only shows when there is any more money to repay.
		}

		this->DrawWidgets();
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_CF_TOGGLE_SIZE: // toggle size
				this->small = !this->small;
				this->SetupWidgets();
				if (this->IsShaded()) {
					/* Finances window is not resizable, so size hints given during unshading have no effect
					 * on the changed appearance of the window. */
					this->SetShaded(false);
				} else {
					this->ReInit();
				}
				break;

			case WID_CF_INCREASE_LOAN: // increase loan
				if (_shift_pressed) {
					this->query_widget = WID_CF_INCREASE_LOAN;
					ShowQueryString(GetString(STR_JUST_INT, 0), STR_FINANCES_BORROW_QUERY_CAPT, 20, this, CS_NUMERAL, QueryStringFlag::AcceptUnchanged);
				} else {
					Command<Commands::IncreaseLoan>::Post(STR_ERROR_CAN_T_BORROW_ANY_MORE_MONEY, _ctrl_pressed ? LoanCommand::Max : LoanCommand::Interval, 0);
				}
				break;

			case WID_CF_REPAY_LOAN: // repay loan
				if (_shift_pressed) {
					this->query_widget = WID_CF_REPAY_LOAN;
					ShowQueryString(GetString(STR_JUST_INT, 0), STR_FINANCES_REPAY_QUERY_CAPT, 20, this, CS_NUMERAL, QueryStringFlag::AcceptUnchanged);
				} else {
					Command<Commands::DecreaseLoan>::Post(STR_ERROR_CAN_T_REPAY_LOAN, _ctrl_pressed ? LoanCommand::Max : LoanCommand::Interval, 0);
				}
				break;

			case WID_CF_INFRASTRUCTURE: // show infrastructure details
				ShowCompanyInfrastructure((CompanyID)this->window_number);
				break;
		}
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		/* Was 'cancel' pressed or nothing entered? */
		if (!str.has_value() || str->empty()) return;

		auto llvalue = ParseInteger<uint64_t>(*str);
		if (!llvalue.has_value()) return;

		if (this->query_widget == WID_CF_INCREASE_LOAN) {
			const Company *c = Company::Get((CompanyID)this->window_number);
			Money amount = std::min<Money>(*llvalue / GetCurrency().rate, _economy.max_loan - c->current_loan);
			amount = LOAN_INTERVAL * CeilDivT<Money>(amount, LOAN_INTERVAL);
			Command<Commands::IncreaseLoan>::Post(STR_ERROR_CAN_T_BORROW_ANY_MORE_MONEY, LoanCommand::Amount, amount);
		} else if (this->query_widget == WID_CF_REPAY_LOAN) {
			const Company *c = Company::Get((CompanyID)this->window_number);
			Money amount = std::min<Money>(*llvalue / GetCurrency().rate, c->current_loan);
			amount = LOAN_INTERVAL * CeilDivT<Money>(amount, LOAN_INTERVAL);
			Command<Commands::DecreaseLoan>::Post(STR_ERROR_CAN_T_REPAY_LOAN, LoanCommand::Amount, amount);
		}
	}

	void RefreshVisibleColumns()
	{
		for (uint period = 0; period < this->first_visible; ++period) {
			const Company *c = Company::Get((CompanyID)this->window_number);
			const Expenses &expenses = c->yearly_expenses[NUM_PERIODS - period - 1];
			/* Show expenses column if it has any non-zero value in it. */
			if (std::ranges::any_of(expenses, [](const Money &value) { return value != 0; })) {
				this->first_visible = period;
				break;
			}
		}
	}

	void OnInvalidateData(int, bool) override
	{
		this->RefreshVisibleColumns();
	}

	void OnHundredthTick() override
	{
		const Company *c = Company::Get((CompanyID)this->window_number);
		if (abs(c->money) > this->max_money) {
			this->max_money = std::max<Money>(abs(c->money) * 2, this->max_money * 4);
			this->SetupWidgets();
			this->ReInit();
		}
	}

	bool OnTooltip(Point pt, WidgetID widget, TooltipCloseCondition close_cond) override
	{
		switch (widget) {
			case WID_CF_INCREASE_LOAN: {
				GuiShowTooltips(this, GetEncodedString(STR_FINANCES_BORROW_TOOLTIP_EXTRA, STR_FINANCES_BORROW_TOOLTIP), close_cond);
				return true;
			}

			case WID_CF_REPAY_LOAN: {
				GuiShowTooltips(this, GetEncodedString(STR_FINANCES_BORROW_TOOLTIP_EXTRA, STR_FINANCES_REPAY_TOOLTIP), close_cond);
				return true;
			}

			default:
				return false;
		}
	}
};

static WindowDesc _company_finances_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "company_finances", 0, 0,
	WindowClass::Finances, WindowClass::None,
	{},
	_nested_company_finances_widgets
);

/**
 * Open the finances window of a company.
 * @param company Company to show finances of.
 * @pre is company a valid company.
 */
void ShowCompanyFinances(CompanyID company)
{
	if (!Company::IsValidID(company)) return;
	if (BringWindowToFrontById(WindowClass::Finances, company)) return;

	new CompanyFinancesWindow(_company_finances_desc, company);
}

/** Association of liveries to livery classes. */
static const EnumIndexArray<LiveryClass, LiveryScheme, LiveryScheme::End> _livery_class = {
	LiveryClass::Other,
	LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail, LiveryClass::Rail,
	LiveryClass::Road, LiveryClass::Road,
	LiveryClass::Ship, LiveryClass::Ship,
	LiveryClass::Aircraft, LiveryClass::Aircraft, LiveryClass::Aircraft,
	LiveryClass::Road, LiveryClass::Road,
};

/**
 * Colour selection list item, with icon and string components.
 * @tparam TSprite Recolourable sprite to draw as icon.
 */
template <SpriteID TSprite = SPR_SQUARE>
class DropDownListColourItem : public DropDownIcon<DropDownString<DropDownListItem>> {
public:
	DropDownListColourItem(int colour, bool masked) :
			DropDownIcon<DropDownString<DropDownListItem>>(TSprite, GetColourPalette(static_cast<Colours>(colour % to_underlying(Colours::End))), GetString(colour < to_underlying(Colours::End) ? (STR_COLOUR_DARK_BLUE + colour) : STR_COLOUR_DEFAULT), colour, masked)

	{
	}
};

/** Dropdown value of the "custom colour" entry of the colour dropdowns. */
static constexpr int COLOUR_DROPDOWN_CUSTOM = 0x100;

/**
 * Get the custom colour of a livery.
 * @param l The livery.
 * @param primary Whether to get the primary colour.
 * @return The custom colour, or #CUSTOM_COLOUR_NONE.
 */
static CustomColour GetLiveryCustomColour(const Livery &l, bool primary)
{
	return primary ? l.custom1 : l.custom2;
}

/**
 * Get the palette to draw a colour square of a livery colour with.
 * @param l The livery.
 * @param primary Whether to use the primary colour.
 * @return The palette.
 */
static PaletteID GetLiveryColourSquarePalette(const Livery &l, bool primary)
{
	return GetCustomColourPalette(GetColourPalette(primary ? l.colour1 : l.colour2), GetLiveryCustomColour(l, primary), CUSTOM_COLOUR_NONE);
}

/**
 * Get the name of a livery colour.
 * @param l The livery.
 * @param primary Whether to use the primary colour.
 * @return The name.
 */
static std::string GetLiveryColourName(const Livery &l, bool primary)
{
	CustomColour custom = GetLiveryCustomColour(l, primary);
	if (IsCustomColour(custom)) {
		return GetString(STR_COLOUR_CUSTOM_VALUE, fmt::format("{:02X}{:02X}{:02X}", GetCustomColourRed(custom), GetCustomColourGreen(custom), GetCustomColourBlue(custom)));
	}
	return GetString(STR_COLOUR_DARK_BLUE + to_underlying(primary ? l.colour1 : l.colour2));
}

/**
 * Get either the primary or secondary colour of the given Livery for offsets.
 * @param l The livery to get the offset for.
 * @param primary Whether to get the primary colour.
 * @return The requested colour (offset).
 */
constexpr uint8_t GetColourOffset(const Livery &l, bool primary)
{
	return to_underlying(primary ? l.colour1 : l.colour2);
}

/** Company livery colour scheme window. */
struct SelectCompanyLiveryWindow : public Window {
private:
	struct {
		LiverySchemes schemes{}; ///< Selected schemes.
		GroupID group = GroupID::Invalid(); ///< Selected group.
	} sel{}; ///< Current selection.
	LiveryClass livery_class{};
	/** What the custom colour picker was opened for. A colour which is picked goes there, whatever is selected by then. */
	struct {
		LiveryClass livery_class{}; ///< Livery class which was shown.
		LiverySchemes schemes{}; ///< Schemes to set the colour of.
		GroupID group = GroupID::Invalid(); ///< Group to set the colour of.
	} picker_target{};
	Dimension square{};
	uint rows = 0;
	uint line_height = 0;
	GUIGroupList groups{};
	Scrollbar *vscroll = nullptr;
	LiverySchemes visible_schemes{}; ///< Currently visible livery schemes.

	void ShowColourDropDownMenu(uint32_t widget)
	{
		const Livery *livery, *default_livery = nullptr;
		bool primary = widget == WID_SCL_PRI_COL_DROPDOWN;
		uint8_t default_col{};

		const Company *c = Company::Get((CompanyID)this->window_number);

		if (this->livery_class < LiveryClass::GroupRail) {
			/* Get the first selected livery to use as the default dropdown item */
			LiveryScheme scheme = this->sel.schemes.GetNthSetBit(0).value_or(LiveryScheme::Default);
			livery = &c->livery[scheme];
			if (scheme != LiveryScheme::Default) default_livery = &c->livery[LiveryScheme::Default];
		} else {
			const Group *g = Group::Get(this->sel.group);
			livery = &g->livery;
			if (g->parent == GroupID::Invalid()) {
				default_livery = &c->livery[LiveryScheme::Default];
			} else {
				const Group *pg = Group::Get(g->parent);
				default_livery = &pg->livery;
			}
		}

		DropDownList list;
		if (default_livery != nullptr) {
			/* Add Colours::End to put the colour out of range, but also allow us to show what the default is */
			default_col = GetColourOffset(*default_livery, primary) + to_underlying(Colours::End);
			list.push_back(std::make_unique<DropDownListColourItem<>>(default_col, false));
		}
		for (Colours colour : EnumRange(Colours::End)) {
			list.push_back(std::make_unique<DropDownListColourItem<>>(to_underlying(colour), false));
		}
		list.push_back(MakeDropDownListIconItem(SPR_SQUARE, GetLiveryColourSquarePalette(*livery, primary), STR_COLOUR_CUSTOM, COLOUR_DROPDOWN_CUSTOM));

		int sel;
		if (default_livery == nullptr || livery->in_use.Test(primary ? Livery::Flag::Primary : Livery::Flag::Secondary)) {
			sel = IsCustomColour(GetLiveryCustomColour(*livery, primary)) ? COLOUR_DROPDOWN_CUSTOM : GetColourOffset(*livery, primary);
		} else {
			sel = default_col;
		}
		ShowDropDownList(this, std::move(list), sel, widget);
	}

	/** Build 'list' of visible livery schemes. */
	void BuildLiveryList()
	{
		visible_schemes.Reset();
		for (LiveryScheme scheme : _loaded_newgrf_features.used_liveries) {
			if (_livery_class[scheme] != this->livery_class) continue;
			visible_schemes.Set(scheme);
		}
	}

	void BuildGroupList(CompanyID owner)
	{
		if (!this->groups.NeedRebuild()) return;

		this->groups.clear();

		if (this->livery_class >= LiveryClass::GroupRail) {
			VehicleType vtype = static_cast<VehicleType>(this->livery_class - LiveryClass::GroupRail);

			BuildGuiGroupList(this->groups, GroupFoldBits::None, owner, vtype);
		}

		this->groups.RebuildDone();
	}

	void SetRows()
	{
		if (this->livery_class < LiveryClass::GroupRail) {
			this->rows = CountBits(this->visible_schemes);
		} else {
			this->rows = (uint)this->groups.size();
		}

		this->vscroll->SetCount(this->rows);
	}

public:
	SelectCompanyLiveryWindow(WindowDesc &desc, CompanyID company, GroupID group) : Window(desc)
	{
		this->CreateNestedTree();
		this->GetWidget<NWidgetStacked>(WID_SCL_SEC_COL_DROP_SEL)->SetDisplayedPlane(_loaded_newgrf_features.has_2CC ? 0 : SZSP_NONE);
		this->vscroll = this->GetScrollbar(WID_SCL_MATRIX_SCROLLBAR);

		if (group == GroupID::Invalid()) {
			this->livery_class = LiveryClass::Other;
			this->sel.schemes = LiveryScheme::Default;
			this->LowerWidget(WID_SCL_CLASS_GENERAL);
			this->BuildLiveryList();
			this->BuildGroupList(company);
			this->SetRows();
		} else {
			this->SetSelectedGroup(company, group);
		}

		this->FinishInitNested(company);
		this->owner = company;
		this->InvalidateData(1);
	}

	void SetSelectedGroup(CompanyID company, GroupID group)
	{
		this->RaiseWidget(WID_SCL_CLASS_GENERAL + this->livery_class);
		const Group *g = Group::Get(group);
		switch (g->vehicle_type) {
			case VehicleType::Train: this->livery_class = LiveryClass::GroupRail; break;
			case VehicleType::Road: this->livery_class = LiveryClass::GroupRoad; break;
			case VehicleType::Ship: this->livery_class = LiveryClass::GroupShip; break;
			case VehicleType::Aircraft: this->livery_class = LiveryClass::GroupAircraft; break;
			default: NOT_REACHED();
		}
		this->sel.group = group;
		this->LowerWidget(WID_SCL_CLASS_GENERAL + this->livery_class);

		this->groups.ForceRebuild();
		this->BuildGroupList(company);
		this->SetRows();

		/* Position scrollbar to selected group */
		for (uint i = 0; i < this->rows; i++) {
			if (this->groups[i].group->index == this->sel.group) {
				this->vscroll->SetPosition(i - this->vscroll->GetCapacity() / 2);
				break;
			}
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_SCL_SPACER_DROPDOWN: {
				/* The matrix widget below needs enough room to print all the schemes. */
				Dimension d = {0, 0};
				for (LiveryScheme scheme : _loaded_newgrf_features.used_liveries) {
					d = maxdim(d, GetStringBoundingBox(STR_LIVERY_DEFAULT + to_underlying(scheme)));
				}

				size.width = std::max(size.width, 5 + d.width + padding.width);
				break;
			}

			case WID_SCL_MATRIX: {
				/* 11 items in the default rail class */
				this->square = GetSpriteSize(SPR_SQUARE);
				this->line_height = std::max(this->square.height, (uint)GetCharacterHeight(FontSize::Normal)) + padding.height;

				size.height = 5 * this->line_height;
				resize.width = 1;
				fill.height = resize.height = this->line_height;
				break;
			}

			case WID_SCL_SEC_COL_DROPDOWN:
				if (!_loaded_newgrf_features.has_2CC) break;
				[[fallthrough]];

			case WID_SCL_PRI_COL_DROPDOWN: {
				this->square = GetSpriteSize(SPR_SQUARE);
				int string_padding = this->square.width + WidgetDimensions::scaled.hsep_normal + padding.width;
				for (Colours colour : EnumRange(Colours::End)) {
					size.width = std::max(size.width, GetStringBoundingBox(STR_COLOUR_DARK_BLUE + to_underlying(colour)).width + string_padding);
				}
				size.width = std::max(size.width, GetStringBoundingBox(STR_COLOUR_DEFAULT).width + string_padding);
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_COLOUR_CUSTOM_VALUE, "DDDDDD")).width + string_padding);
				break;
			}
		}
	}

	void OnPaint() override
	{
		bool local = (CompanyID)this->window_number == _local_company;

		/* Disable dropdown controls if no scheme is selected */
		bool disabled = this->livery_class < LiveryClass::GroupRail ? this->sel.schemes.None() : (this->sel.group == GroupID::Invalid());
		this->SetWidgetDisabledState(WID_SCL_PRI_COL_DROPDOWN, !local || disabled);
		this->SetWidgetDisabledState(WID_SCL_SEC_COL_DROPDOWN, !local || disabled);

		this->BuildGroupList((CompanyID)this->window_number);

		this->DrawWidgets();
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_SCL_CAPTION:
				return GetString(STR_LIVERY_CAPTION, this->window_number);

			case WID_SCL_PRI_COL_DROPDOWN:
			case WID_SCL_SEC_COL_DROPDOWN: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				bool primary = widget == WID_SCL_PRI_COL_DROPDOWN;

				if (this->livery_class < LiveryClass::GroupRail) {
					LiveryScheme scheme = this->sel.schemes.GetNthSetBit(0).value_or(LiveryScheme::End);
					if (scheme != LiveryScheme::End) {
						const Livery &livery = c->livery[scheme];
						if (scheme == LiveryScheme::Default || livery.in_use.Test(primary ? Livery::Flag::Primary : Livery::Flag::Secondary)) {
							return GetLiveryColourName(livery, primary);
						}
					}
				} else {
					if (this->sel.group != GroupID::Invalid()) {
						const Group *g = Group::Get(this->sel.group);
						const Livery &livery = g->livery;
						if (livery.in_use.Test(primary ? Livery::Flag::Primary : Livery::Flag::Secondary)) {
							return GetLiveryColourName(livery, primary);
						}
					}
				}
				return GetString(STR_COLOUR_DEFAULT);
			}

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_SCL_MATRIX) return;

		bool rtl = _current_text_dir == TD_RTL;

		/* Coordinates of scheme name column. */
		const NWidgetBase *nwi = this->GetWidget<NWidgetBase>(WID_SCL_SPACER_DROPDOWN);
		Rect sch = nwi->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);
		/* Coordinates of first dropdown. */
		nwi = this->GetWidget<NWidgetBase>(WID_SCL_PRI_COL_DROPDOWN);
		Rect pri = nwi->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);
		/* Coordinates of second dropdown. */
		nwi = this->GetWidget<NWidgetBase>(WID_SCL_SEC_COL_DROPDOWN);
		Rect sec = nwi->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);

		Rect pri_squ = pri.WithWidth(this->square.width, rtl);
		Rect sec_squ = sec.WithWidth(this->square.width, rtl);

		pri = pri.Indent(this->square.width + WidgetDimensions::scaled.hsep_normal, rtl);
		sec = sec.Indent(this->square.width + WidgetDimensions::scaled.hsep_normal, rtl);

		Rect ir = r.WithHeight(this->resize.step_height).Shrink(WidgetDimensions::scaled.matrix);
		int square_offs = (ir.Height() - this->square.height) / 2;
		int text_offs   = (ir.Height() - GetCharacterHeight(FontSize::Normal)) / 2;

		int y = ir.top;

		/* Helper function to draw livery info. */
		auto draw_livery = [&](std::string_view str, const Livery &livery, bool is_selected, bool is_default_scheme, int indent) {
			/* Livery Label. */
			DrawString(sch.left + (rtl ? 0 : indent), sch.right - (rtl ? indent : 0), y + text_offs, str, is_selected ? TextColour::White : TextColour::Black);

			/* Text below the first dropdown. */
			DrawSprite(SPR_SQUARE, GetLiveryColourSquarePalette(livery, true), pri_squ.left, y + square_offs);
			DrawString(pri.left, pri.right, y + text_offs, (is_default_scheme || livery.in_use.Test(Livery::Flag::Primary)) ? GetLiveryColourName(livery, true) : GetString(STR_COLOUR_DEFAULT), is_selected ? TextColour::White : TextColour::Gold);

			/* Text below the second dropdown. */
			if (sec.right > sec.left) { // Second dropdown has non-zero size.
				DrawSprite(SPR_SQUARE, GetLiveryColourSquarePalette(livery, false), sec_squ.left, y + square_offs);
				DrawString(sec.left, sec.right, y + text_offs, (is_default_scheme || livery.in_use.Test(Livery::Flag::Secondary)) ? GetLiveryColourName(livery, false) : GetString(STR_COLOUR_DEFAULT), is_selected ? TextColour::White : TextColour::Gold);
			}

			y += this->line_height;
		};

		const Company *c = Company::Get((CompanyID)this->window_number);

		if (livery_class < LiveryClass::GroupRail) {
			int pos = this->vscroll->GetPosition();
			for (LiveryScheme scheme : this->visible_schemes) {
				if (pos-- > 0) continue;
				draw_livery(GetString(STR_LIVERY_DEFAULT + to_underlying(scheme)), c->livery[scheme], this->sel.schemes.Test(scheme), scheme == LiveryScheme::Default, 0);
			}
		} else {
			auto [first, last] = this->vscroll->GetVisibleRangeIterators(this->groups);
			for (auto it = first; it != last; ++it) {
				const Group *g = it->group;
				draw_livery(GetString(STR_GROUP_NAME, g->index), g->livery, this->sel.group == g->index, false, it->indent * WidgetDimensions::scaled.hsep_indent);
			}

			if (this->vscroll->GetCount() == 0) {
				constexpr VehicleTypeIndexArray<const StringID> empty_labels = { STR_LIVERY_TRAIN_GROUP_EMPTY, STR_LIVERY_ROAD_VEHICLE_GROUP_EMPTY, STR_LIVERY_SHIP_GROUP_EMPTY, STR_LIVERY_AIRCRAFT_GROUP_EMPTY };
				VehicleType vtype = static_cast<VehicleType>(this->livery_class - LiveryClass::GroupRail);
				DrawString(ir.left, ir.right, y + text_offs, empty_labels[vtype], TextColour::Black);
			}
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			/* Livery Class buttons */
			case WID_SCL_CLASS_GENERAL:
			case WID_SCL_CLASS_RAIL:
			case WID_SCL_CLASS_ROAD:
			case WID_SCL_CLASS_SHIP:
			case WID_SCL_CLASS_AIRCRAFT:
			case WID_SCL_GROUPS_RAIL:
			case WID_SCL_GROUPS_ROAD:
			case WID_SCL_GROUPS_SHIP:
			case WID_SCL_GROUPS_AIRCRAFT:
				this->RaiseWidget(WID_SCL_CLASS_GENERAL + this->livery_class);
				this->livery_class = static_cast<LiveryClass>(widget - WID_SCL_CLASS_GENERAL);
				this->LowerWidget(WID_SCL_CLASS_GENERAL + this->livery_class);

				/* Select the first item in the list */
				if (this->livery_class < LiveryClass::GroupRail) {
					this->BuildLiveryList();
					this->sel.schemes = this->visible_schemes.GetNthSetBit(0).value_or(LiveryScheme::Default);
				} else {
					this->sel.group = GroupID::Invalid();
					this->groups.ForceRebuild();
					this->BuildGroupList((CompanyID)this->window_number);

					if (!this->groups.empty()) {
						this->sel.group = this->groups[0].group->index;
					}
				}

				this->SetRows();
				this->SetDirty();
				break;

			case WID_SCL_PRI_COL_DROPDOWN: // First colour dropdown
				ShowColourDropDownMenu(WID_SCL_PRI_COL_DROPDOWN);
				break;

			case WID_SCL_SEC_COL_DROPDOWN: // Second colour dropdown
				ShowColourDropDownMenu(WID_SCL_SEC_COL_DROPDOWN);
				break;

			case WID_SCL_MATRIX: {
				if (this->livery_class < LiveryClass::GroupRail) {
					uint row = this->vscroll->GetScrolledRowFromWidget(pt.y, this, widget);
					if (row >= this->rows) return;

					LiveryScheme scheme = this->visible_schemes.GetNthSetBit(row).value();

					if (_ctrl_pressed) {
						this->sel.schemes.Flip(scheme);
					} else {
						this->sel.schemes = scheme;
					}
				} else {
					auto it = this->vscroll->GetScrolledItemFromWidget(this->groups, pt.y, this, widget);
					if (it == std::end(this->groups)) return;

					this->sel.group = it->group->index;
				}
				this->SetDirty();
				break;
			}
		}
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_SCL_MATRIX);
	}

	/**
	 * Apply a colour to the selected livery schemes or group.
	 * @param widget The colour dropdown the colour was chosen with.
	 * @param colour The preset colour, or #Colours::Invalid to reset to the default.
	 * @param custom The custom colour, or #CUSTOM_COLOUR_NONE.
	 * @param all_schemes Whether to apply to all visible schemes instead of only the selected ones.
	 */
	void ApplyColour(WidgetID widget, Colours colour, CustomColour custom, bool all_schemes)
	{
		if (this->livery_class < LiveryClass::GroupRail) {
			/* Set company colour livery */
			for (LiveryScheme scheme : this->visible_schemes) {
				/* Changed colour for the selected scheme, or all visible schemes if CTRL is pressed. */
				if (this->sel.schemes.Test(scheme) || all_schemes) {
					Command<Commands::SetCompanyColour>::Post(scheme, widget == WID_SCL_PRI_COL_DROPDOWN, colour, custom);
				}
			}
		} else if (this->sel.group != GroupID::Invalid()) {
			/* Setting group livery */
			Command<Commands::SetGroupLivery>::Post(this->sel.group, widget == WID_SCL_PRI_COL_DROPDOWN, colour, custom);
		}
	}

	/**
	 * Get the livery whose colours are shown in the colour dropdowns.
	 * @return The livery.
	 */
	const Livery &GetSelectedLivery() const
	{
		if (this->livery_class >= LiveryClass::GroupRail) return Group::Get(this->sel.group)->livery;
		const Company *c = Company::Get((CompanyID)this->window_number);
		return c->livery[this->sel.schemes.GetNthSetBit(0).value_or(LiveryScheme::Default)];
	}

	void OnDropdownSelect(WidgetID widget, int index, int) override
	{
		bool local = (CompanyID)this->window_number == _local_company;
		if (!local) return;

		if (index == COLOUR_DROPDOWN_CUSTOM) {
			if (this->livery_class >= LiveryClass::GroupRail && this->sel.group == GroupID::Invalid()) return;
			const Livery &livery = this->GetSelectedLivery();
			const bool primary = widget == WID_SCL_PRI_COL_DROPDOWN;
			CustomColour initial = GetLiveryCustomColour(livery, primary);
			if (!IsCustomColour(initial)) initial = GetPresetColourRGB(primary ? livery.colour1 : livery.colour2);
			this->picker_target.livery_class = this->livery_class;
			this->picker_target.schemes = _ctrl_pressed ? this->visible_schemes : this->sel.schemes;
			this->picker_target.group = this->sel.group;

			/* Offer to remember the colour as starting colour when changing the default livery. */
			std::optional<bool> starting_colour;
			if (this->livery_class < LiveryClass::GroupRail && this->sel.schemes.Test(LiveryScheme::Default)) {
				const CustomColour current = primary ? _settings_client.gui.starting_colour_custom : _settings_client.gui.starting_colour_secondary_custom;
				starting_colour = IsCustomColour(current) && current == initial;
			}

			ShowCustomColourPicker(this, widget, initial, [](Window *w, WidgetID widget, CustomColour colour, bool starting_colour) {
				SelectCompanyLiveryWindow *lw = static_cast<SelectCompanyLiveryWindow *>(w);
				/* The colour was picked for the company of this window, not for whichever company is played now. */
				if (static_cast<CompanyID>(lw->window_number) != _local_company) return;

				const bool primary = widget == WID_SCL_PRI_COL_DROPDOWN;
				const auto &target = lw->picker_target;
				if (target.livery_class < LiveryClass::GroupRail) {
					for (LiveryScheme scheme : target.schemes) {
						Command<Commands::SetCompanyColour>::Post(STR_ERROR_CAN_T_CHANGE_COMPANY_COLOUR, scheme, primary, GetNearestPresetColour(colour), colour);
					}
				} else if (Group::IsValidID(target.group)) {
					Command<Commands::SetGroupLivery>::Post(target.group, primary, GetNearestPresetColour(colour), colour);
				}

				if (target.livery_class < LiveryClass::GroupRail && target.schemes.Test(LiveryScheme::Default)) {
					CustomColour &setting = (widget == WID_SCL_PRI_COL_DROPDOWN) ? _settings_client.gui.starting_colour_custom : _settings_client.gui.starting_colour_secondary_custom;
					if (starting_colour) {
						setting = colour;
					} else if (setting == colour) {
						setting = CUSTOM_COLOUR_NONE;
					}
				}
			}, starting_colour);
			return;
		}

		Colours colour = static_cast<Colours>(index);
		if (colour >= Colours::End) colour = Colours::Invalid;

		this->ApplyColour(widget, colour, CUSTOM_COLOUR_NONE, _ctrl_pressed);
	}

	/**
	 * Some data on this window has become invalid.
	 * @param data Information about the changed data.
	 * @param gui_scope Whether the call is done from GUI scope. You may not do everything when not in GUI scope. See #InvalidateWindowData() for details.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;

		if (data != -1) {
			/* data contains a VehicleType, rebuild list if it is displayed */
			if (this->livery_class == static_cast<LiveryClass>(to_underlying(LiveryClass::GroupRail) + data)) {
				this->groups.ForceRebuild();
				this->BuildGroupList((CompanyID)this->window_number);
				this->SetRows();

				if (!Group::IsValidID(this->sel.group)) {
					this->sel.group = GroupID::Invalid();
					if (!this->groups.empty()) this->sel.group = this->groups[0].group->index;
				}

				this->SetDirty();
			}
			return;
		}

		this->SetWidgetsDisabledState(true, WID_SCL_CLASS_RAIL, WID_SCL_CLASS_ROAD, WID_SCL_CLASS_SHIP, WID_SCL_CLASS_AIRCRAFT);

		bool current_class_valid = this->livery_class == LiveryClass::Other || this->livery_class >= LiveryClass::GroupRail;
		if (_settings_client.gui.liveries == LIT_ALL || (_settings_client.gui.liveries == LIT_COMPANY && this->window_number == _local_company)) {
			/* Clear selection of unused schemes. */
			this->sel.schemes &= _loaded_newgrf_features.used_liveries;
			for (LiveryScheme scheme : _loaded_newgrf_features.used_liveries) {
				if (_livery_class[scheme] == this->livery_class) current_class_valid = true;
				this->EnableWidget(WID_SCL_CLASS_GENERAL + _livery_class[scheme]);
			}
		}

		if (!current_class_valid) {
			Point pt = {0, 0};
			this->OnClick(pt, WID_SCL_CLASS_GENERAL, 1);
		}
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_select_company_livery_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_SCL_CAPTION),
		NWidget(WWT_SHADEBOX, Colours::Grey),
		NWidget(WWT_DEFSIZEBOX, Colours::Grey),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_CLASS_GENERAL), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_IMG_COMPANY_GENERAL, STR_LIVERY_GENERAL_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_CLASS_RAIL), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_IMG_TRAINLIST, STR_LIVERY_TRAIN_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_CLASS_ROAD), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_IMG_TRUCKLIST, STR_LIVERY_ROAD_VEHICLE_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_CLASS_SHIP), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_IMG_SHIPLIST, STR_LIVERY_SHIP_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_CLASS_AIRCRAFT), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_IMG_AIRPLANESLIST, STR_LIVERY_AIRCRAFT_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_GROUPS_RAIL), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_GROUP_LIVERY_TRAIN, STR_LIVERY_TRAIN_GROUP_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_GROUPS_ROAD), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_GROUP_LIVERY_ROADVEH, STR_LIVERY_ROAD_VEHICLE_GROUP_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_GROUPS_SHIP), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_GROUP_LIVERY_SHIP, STR_LIVERY_SHIP_GROUP_TOOLTIP),
		NWidget(WWT_IMGBTN, Colours::Grey, WID_SCL_GROUPS_AIRCRAFT), SetToolbarMinimalSize(1), SetFill(0, 1), SetSpriteTip(SPR_GROUP_LIVERY_AIRCRAFT, STR_LIVERY_AIRCRAFT_GROUP_TOOLTIP),
		NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1), SetResize(1, 0), EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_MATRIX, Colours::Grey, WID_SCL_MATRIX), SetMinimalSize(275, 0), SetResize(1, 0), SetFill(1, 1), SetMatrixDataTip(1, 0, STR_LIVERY_PANEL_TOOLTIP), SetScrollbar(WID_SCL_MATRIX_SCROLLBAR),
		NWidget(NWID_VSCROLLBAR, Colours::Grey, WID_SCL_MATRIX_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Grey, WID_SCL_SPACER_DROPDOWN), SetFill(1, 1), SetResize(1, 0), EndContainer(),
		NWidget(WWT_DROPDOWN, Colours::Grey, WID_SCL_PRI_COL_DROPDOWN), SetFill(0, 1), SetToolTip(STR_LIVERY_PRIMARY_TOOLTIP),
		NWidget(NWID_SELECTION, Colours::Invalid, WID_SCL_SEC_COL_DROP_SEL),
			NWidget(WWT_DROPDOWN, Colours::Grey, WID_SCL_SEC_COL_DROPDOWN), SetFill(0, 1), SetToolTip(STR_LIVERY_SECONDARY_TOOLTIP),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, Colours::Grey),
	EndContainer(),
};

static WindowDesc _select_company_livery_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "company_colour_scheme", 0, 0,
	WindowClass::CompanyLivery, WindowClass::None,
	{},
	_nested_select_company_livery_widgets
);

void ShowCompanyLiveryWindow(CompanyID company, GroupID group)
{
	SelectCompanyLiveryWindow *w = (SelectCompanyLiveryWindow *)BringWindowToFrontById(WindowClass::CompanyLivery, company);
	if (w == nullptr) {
		new SelectCompanyLiveryWindow(_select_company_livery_desc, company, group);
	} else if (group != GroupID::Invalid()) {
		w->SetSelectedGroup(company, group);
	}
}

/**
 * Draw a placeholder for a face image that is not available.
 * @param colour The (background) colour of the gradient.
 * @param custom The custom colour to use instead of \a colour, or #CUSTOM_COLOUR_NONE.
 * @param r Rectangle to fill.
 */
static void DrawMissingFace(Colours colour, CustomColour custom, const Rect &r)
{
	Dimension d = GetSpriteSize(SPR_GRADIENT);
	DrawSprite(SPR_GRADIENT, GetCustomColourPalette(GetColourPalette(colour), custom, CUSTOM_COLOUR_NONE), CentreBounds(r.left, r.right, d.width), CentreBounds(r.top, r.bottom, d.height));
	DrawStringMultiLine(r, "?", TextColour::White, {AlignmentH::Centre, AlignmentV::Middle}, false, FontSize::Large);
}

/**
 * Draws the face of a company manager's face.
 * @param cmf   the company manager's face
 * @param colour the (background) colour of the gradient
 * @param r      position to draw the face
 * @param custom the custom colour to use instead of \a colour, or #CUSTOM_COLOUR_NONE
 */
void DrawCompanyManagerFace(const CompanyManagerFace &cmf, Colours colour, const Rect &r, CustomColour custom)
{
	/* The face box has the size of the gradient sprite, centred in the drawing rect. */
	Dimension d = GetScaledSpriteSize(SPR_GRADIENT);
	int x = CentreBounds(r.left, r.right, d.width);
	int y = CentreBounds(r.top, r.bottom, d.height);
	Rect box{x, y, x + static_cast<int>(d.width) - 1, y + static_cast<int>(d.height) - 1};

	const FaceImageInfo *info = GetCompanyFaceImage(cmf);
	if (info != nullptr && DrawFaceImage(info->id, box)) return;

	DrawMissingFace(colour, custom, box);
}

/** Nested widget description for the company manager face gallery */
static constexpr std::initializer_list<NWidgetPart> _nested_select_company_manager_face_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_SCMF_CAPTION), SetStringTip(STR_FACE_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_DEFSIZEBOX, Colours::Grey),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey),
		NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0), SetPadding(2),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_SCMF_TYPE_ALL), SetFill(1, 1), SetStringTip(STR_FACE_GALLERY_TYPE_ALL, STR_FACE_GALLERY_TYPE_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_SCMF_TYPE_REAL), SetFill(1, 1), SetStringTip(STR_FACE_GALLERY_TYPE_REAL, STR_FACE_GALLERY_TYPE_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_SCMF_TYPE_ANIME), SetFill(1, 1), SetStringTip(STR_FACE_GALLERY_TYPE_ANIME, STR_FACE_GALLERY_TYPE_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_SCMF_TYPE_CARTOON), SetFill(1, 1), SetStringTip(STR_FACE_GALLERY_TYPE_CARTOON, STR_FACE_GALLERY_TYPE_TOOLTIP),
			EndContainer(),
			NWidget(WWT_DROPDOWN, Colours::Grey, WID_SCMF_CATEGORY), SetMinimalSize(120, 0), SetFill(1, 1), SetResize(1, 0), SetToolTip(STR_FACE_GALLERY_CATEGORY_TOOLTIP),
			NWidget(WWT_EDITBOX, Colours::Grey, WID_SCMF_FILTER), SetMinimalSize(120, 0), SetFill(1, 1), SetResize(1, 0), SetStringTip(STR_LIST_FILTER_OSKTITLE, STR_LIST_FILTER_TOOLTIP),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PANEL, Colours::Grey),
			NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(4),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_SCMF_FACE), SetMinimalSize(92, 119), SetFill(1, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_SCMF_FACE_NAME), SetMinimalSize(120, 0), SetMinimalTextLines(3, 0), SetFill(1, 0),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SCMF_RANDOM_NEW_FACE), SetFill(1, 0), SetStringTip(STR_FACE_GALLERY_RANDOM, STR_FACE_GALLERY_RANDOM_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SCMF_FAVOURITE), SetFill(1, 0), SetStringTip(STR_FACE_GALLERY_FAVOURITE, STR_FACE_GALLERY_FAVOURITE_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SCMF_RESCAN), SetFill(1, 0), SetStringTip(STR_FACE_GALLERY_RESCAN, STR_FACE_GALLERY_RESCAN_TOOLTIP),
				NWidget(NWID_SPACER), SetFill(1, 1),
				NWidget(WWT_TEXT, Colours::Invalid, WID_SCMF_COUNT), SetFill(1, 0), SetAlignment({AlignmentH::Centre, AlignmentV::Middle}),
			EndContainer(),
		EndContainer(),
		NWidget(WWT_PANEL, Colours::Grey, WID_SCMF_GALLERY), SetResize(1, 1), SetFill(1, 1), SetScrollbar(WID_SCMF_GALLERY_SCROLLBAR), EndContainer(),
		NWidget(NWID_VSCROLLBAR, Colours::Grey, WID_SCMF_GALLERY_SCROLLBAR),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SCMF_CANCEL), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_BUTTON_CANCEL, STR_FACE_CANCEL_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SCMF_ACCEPT), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_BUTTON_OK, STR_FACE_OK_TOOLTIP),
		EndContainer(),
		NWidget(WWT_RESIZEBOX, Colours::Grey),
	EndContainer(),
};

/** Gallery for choosing the face image of the company manager. */
class SelectCompanyManagerFaceWindow : public Window
{
	static inline std::string last_type{}; ///< Type filter, kept between openings of the window.
	static inline std::string last_category{}; ///< Category filter, kept between openings of the window.

	std::string type{}; ///< Shown type, empty for all.
	std::string category{}; ///< Shown category, empty for all.
	std::vector<std::string> categories{}; ///< Categories of the shown type, sorted.
	std::vector<const FaceImageInfo *> faces{}; ///< Faces shown in the gallery.

	std::string selected{}; ///< Id of the selected face image.
	bool automatic = false; ///< The selected face is the automatic choice of the company (no image chosen).

	StringFilter string_filter{}; ///< Filter for face names.
	QueryString filter_editbox; ///< Filter editbox.

	Dimension cell{}; ///< Size of a gallery cell.
	uint columns = 1; ///< Number of columns in the gallery.

	static constexpr uint THUMB_PADDING = 2; ///< Unscaled padding around a thumbnail.
	static constexpr int MAX_FILTER_LENGTH = 32; ///< The max length of the filter, in chars.

	/** Size of a thumbnail: three quarters of the face box. */
	static Dimension GetThumbnailSize()
	{
		Dimension d = GetScaledSpriteSize(SPR_GRADIENT);
		return {d.width * 3 / 4, d.height * 3 / 4};
	}

	/** Rebuild the list of categories and shown faces from the filters. */
	void BuildFaceList()
	{
		const auto &images = GetFaceImages();

		this->categories.clear();
		for (const FaceImageInfo &f : images) {
			if (!this->type.empty() && f.type != this->type) continue;
			if (f.category.empty()) continue;
			if (std::ranges::find(this->categories, f.category) == this->categories.end()) this->categories.push_back(f.category);
		}
		std::ranges::sort(this->categories);
		if (std::ranges::find(this->categories, this->category) == this->categories.end()) this->category.clear();

		this->faces.clear();
		for (const FaceImageInfo &f : images) {
			if (!this->type.empty() && f.type != this->type) continue;
			if (!this->category.empty() && f.category != this->category) continue;
			if (!this->string_filter.IsEmpty()) {
				this->string_filter.ResetState();
				this->string_filter.AddLine(f.name);
				this->string_filter.AddLine(f.category);
				if (!this->string_filter.GetState()) continue;
			}
			this->faces.push_back(&f);
		}
		/* Real first, then the drawn types; within a type by category, then name. */
		std::ranges::sort(this->faces, [](const FaceImageInfo *a, const FaceImageInfo *b) {
			if (a->type != b->type) return a->type > b->type;
			if (a->category != b->category) return a->category < b->category;
			return a->name < b->name;
		});

		last_type = this->type;
		last_category = this->category;

		this->SetWidgetLoweredState(WID_SCMF_TYPE_ALL, this->type.empty());
		this->SetWidgetLoweredState(WID_SCMF_TYPE_REAL, this->type == "real");
		this->SetWidgetLoweredState(WID_SCMF_TYPE_ANIME, this->type == "anime");
		this->SetWidgetLoweredState(WID_SCMF_TYPE_CARTOON, this->type == "cartoon");

		this->UpdateScrollbar();
		this->SetDirty();
	}

	/** Update the scrollbar for the number of faces and columns. */
	void UpdateScrollbar()
	{
		this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR)->SetCount(CeilDiv(static_cast<uint>(this->faces.size()), this->columns));
	}

	/** Scroll the gallery so the selected face is visible. */
	void ScrollToSelected()
	{
		auto it = std::ranges::find(this->faces, this->selected, &FaceImageInfo::id);
		if (it == this->faces.end()) return;
		this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR)->ScrollTowards(static_cast<int>(std::distance(this->faces.begin(), it) / this->columns));
	}

	/**
	 * Get the face at a position in the gallery.
	 * @param pt Position in the window.
	 * @return Index into #faces, or std::nullopt if there is no face there.
	 */
	std::optional<size_t> GetFaceAt(Point pt) const
	{
		const NWidgetBase *nwid = this->GetWidget<NWidgetBase>(WID_SCMF_GALLERY);
		Rect r = nwid->GetCurrentRect().Shrink(WidgetDimensions::scaled.framerect);
		if (!r.Contains(pt)) return std::nullopt;

		int x = _current_text_dir == TD_RTL ? r.right - pt.x : pt.x - r.left;
		uint col = x / this->cell.width;
		uint row = (pt.y - r.top) / this->cell.height + this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR)->GetPosition();
		if (col >= this->columns) return std::nullopt;
		size_t index = static_cast<size_t>(row) * this->columns + col;
		if (index >= this->faces.size()) return std::nullopt;
		return index;
	}

	/**
	 * Select a face.
	 * @param id Face image id.
	 */
	void Select(const std::string &id)
	{
		this->selected = id;
		this->automatic = false;
		this->SetDirty();
	}

public:
	SelectCompanyManagerFaceWindow(WindowDesc &desc, Window *parent) : Window(desc), filter_editbox(MAX_FILTER_LENGTH * MAX_CHAR_LENGTH, MAX_FILTER_LENGTH)
	{
		this->CreateNestedTree();
		this->querystrings[WID_SCMF_FILTER] = &this->filter_editbox;
		this->filter_editbox.cancel_button = QueryString::ACTION_CLEAR;

		this->FinishInitNested(parent->window_number);
		this->parent = parent;
		this->owner = (Owner)this->window_number;

		const CompanyManagerFace &face = Company::Get((CompanyID)this->window_number)->face;
		this->automatic = face.image.empty();
		if (this->automatic) {
			const FaceImageInfo *info = GetAutoFaceImage(face.bits);
			if (info != nullptr) this->selected = info->id;
		} else {
			this->selected = face.image;
		}

		this->type = last_type;
		this->category = last_category;
		this->BuildFaceList();
		this->ScrollToSelected();
	}

	void OnInit() override
	{
		Dimension thumb = GetThumbnailSize();
		uint pad = ScaleGUITrad(THUMB_PADDING);
		this->cell = {thumb.width + pad * 2, thumb.height + pad * 2};
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_SCMF_FACE:
				size = maxdim(size, GetScaledSpriteSize(SPR_GRADIENT));
				break;

			case WID_SCMF_COUNT:
				size = maxdim(size, GetStringBoundingBox(GetString(STR_FACE_GALLERY_COUNT, 9999)));
				break;

			case WID_SCMF_GALLERY:
				resize.width = fill.width = this->cell.width;
				resize.height = fill.height = this->cell.height;
				size.width = this->cell.width * 6 + padding.width;
				size.height = this->cell.height * 4 + padding.height;
				break;
		}
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_SCMF_CATEGORY:
				return GetString(STR_FACE_GALLERY_CATEGORY, this->category.empty() ? GetString(STR_FACE_GALLERY_CATEGORY_ALL) : FormatFaceImageWord(this->category));

			case WID_SCMF_COUNT:
				return GetString(STR_FACE_GALLERY_COUNT, this->faces.size());

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_SCMF_FACE: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				CompanyManagerFace face = c->face;
				face.image = this->selected;
				DrawCompanyManagerFace(face, c->colour, r, c->livery[LiveryScheme::Default].custom1);
				break;
			}

			case WID_SCMF_FACE_NAME: {
				if (this->selected.empty()) break;
				const FaceImageInfo *info = FindFaceImage(this->selected);
				StringID str = info == nullptr ? STR_FACE_GALLERY_MISSING : (this->automatic ? STR_FACE_GALLERY_AUTOMATIC : STR_FACE_GALLERY_NAME);
				DrawStringMultiLine(r, GetString(str, info == nullptr ? this->selected : info->name), TextColour::FromString, {AlignmentH::Centre, AlignmentV::Top});
				break;
			}

			case WID_SCMF_GALLERY: {
				Rect ir = r.Shrink(WidgetDimensions::scaled.framerect);
				if (this->faces.empty()) {
					if (GetFaceImages().empty()) {
						DrawStringMultiLine(ir, GetString(STR_FACE_GALLERY_EMPTY, _personal_dir + "faces" PATHSEP), TextColour::FromString, {AlignmentH::Centre, AlignmentV::Middle});
					}
					break;
				}

				uint pad = ScaleGUITrad(THUMB_PADDING);
				const Scrollbar *sb = this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR);
				bool rtl = _current_text_dir == TD_RTL;
				for (int row = 0; row <= sb->GetCapacity(); row++) {
					int y = ir.top + row * static_cast<int>(this->cell.height);
					if (y > ir.bottom) break;
					for (uint col = 0; col < this->columns; col++) {
						size_t index = static_cast<size_t>(sb->GetPosition() + row) * this->columns + col;
						if (index >= this->faces.size()) break;

						int x = rtl ? ir.right - static_cast<int>((col + 1) * this->cell.width) + 1 : ir.left + static_cast<int>(col * this->cell.width);
						Rect cr{x, y, x + static_cast<int>(this->cell.width) - 1, y + static_cast<int>(this->cell.height) - 1};

						const FaceImageInfo *f = this->faces[index];
						if (f->id == this->selected) GfxFillRect(cr, PC_WHITE);

						Rect thumb = cr.Shrink(pad);
						if (!DrawFaceImage(f->id, thumb)) {
							GfxFillRect(thumb, PC_BLACK);
							DrawStringMultiLine(thumb, "?", TextColour::White, {AlignmentH::Centre, AlignmentV::Middle});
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
			case WID_SCMF_TYPE_ALL:
			case WID_SCMF_TYPE_REAL:
			case WID_SCMF_TYPE_ANIME:
			case WID_SCMF_TYPE_CARTOON: {
				static const std::array<std::string_view, 4> types = {"", "real", "anime", "cartoon"};
				this->type = types[widget - WID_SCMF_TYPE_ALL];
				this->BuildFaceList();
				this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR)->SetPosition(0);
				this->ScrollToSelected();
				break;
			}

			case WID_SCMF_CATEGORY: {
				DropDownList list;
				list.push_back(MakeDropDownListStringItem(STR_FACE_GALLERY_CATEGORY_ALL, -1));
				for (size_t i = 0; i < this->categories.size(); i++) {
					list.push_back(MakeDropDownListStringItem(FormatFaceImageWord(this->categories[i]), static_cast<int>(i)));
				}
				auto it = std::ranges::find(this->categories, this->category);
				int selected = it == this->categories.end() ? -1 : static_cast<int>(std::distance(this->categories.begin(), it));
				ShowDropDownList(this, std::move(list), selected, widget);
				break;
			}

			case WID_SCMF_GALLERY: {
				auto index = this->GetFaceAt(pt);
				if (!index.has_value()) break;
				this->Select(this->faces[*index]->id);
				if (click_count > 1) this->OnClick(pt, WID_SCMF_ACCEPT, 1);
				break;
			}

			case WID_SCMF_RANDOM_NEW_FACE:
				if (this->faces.empty()) break;
				this->Select(this->faces[InteractiveRandomRange(static_cast<uint32_t>(this->faces.size()))]->id);
				this->ScrollToSelected();
				break;

			case WID_SCMF_FAVOURITE:
				if (this->selected.empty()) break;
				_company_manager_face = this->selected;
				ShowErrorMessage(GetEncodedString(STR_FACE_GALLERY_FAVOURITE_DONE), {}, WarningLevel::Info);
				break;

			case WID_SCMF_RESCAN:
				ScanFaceImages();
				this->BuildFaceList();
				MarkWholeScreenDirty();
				break;

			/* OK button */
			case WID_SCMF_ACCEPT:
				if (!this->automatic && !this->selected.empty()) {
					Command<Commands::SetCompanyManagerFaceImage>::Post(this->selected);
				}
				[[fallthrough]];

			/* Cancel button */
			case WID_SCMF_CANCEL:
				this->Close();
				break;
		}
	}

	void OnDropdownSelect(WidgetID widget, int index, int) override
	{
		if (widget != WID_SCMF_CATEGORY) return;
		this->category = (index < 0 || static_cast<size_t>(index) >= this->categories.size()) ? std::string{} : this->categories[index];
		this->BuildFaceList();
		this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR)->SetPosition(0);
		this->ScrollToSelected();
	}

	void OnEditboxChanged(WidgetID widget) override
	{
		if (widget != WID_SCMF_FILTER) return;
		this->string_filter.SetFilterTerm(this->filter_editbox.text.GetText());
		this->BuildFaceList();
		this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR)->SetPosition(0);
	}

	bool OnTooltip(Point pt, WidgetID widget, TooltipCloseCondition close_cond) override
	{
		if (widget != WID_SCMF_GALLERY) return false;
		auto index = this->GetFaceAt(pt);
		if (!index.has_value()) return false;
		const FaceImageInfo *f = this->faces[*index];
		GuiShowTooltips(this, GetEncodedString(STR_FACE_GALLERY_TOOLTIP, f->name, FormatFaceImageWord(f->type), FormatFaceImageWord(f->category)), close_cond);
		return true;
	}

	void OnResize() override
	{
		const NWidgetBase *nwid = this->GetWidget<NWidgetBase>(WID_SCMF_GALLERY);
		uint width = nwid->current_x - WidgetDimensions::scaled.framerect.Horizontal();
		this->columns = std::max(1u, width / std::max(1u, this->cell.width));
		this->UpdateScrollbar();
		this->GetScrollbar(WID_SCMF_GALLERY_SCROLLBAR)->SetCapacityFromWidget(this, WID_SCMF_GALLERY, WidgetDimensions::scaled.framerect.Vertical());
	}
};

/** Company manager face selection window description */
static WindowDesc _select_company_manager_face_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "company_face_gallery", 0, 0,
	WindowClass::CompanyManagerFace, WindowClass::None,
	{},
	_nested_select_company_manager_face_widgets
);

/**
 * Open the company manager face gallery
 *
 * @param parent the parent company window
 */
static void DoSelectCompanyManagerFace(Window *parent)
{
	if (!Company::IsValidID((CompanyID)parent->window_number)) return;

	if (BringWindowToFrontById(WindowClass::CompanyManagerFace, parent->window_number)) return;
	new SelectCompanyManagerFaceWindow(_select_company_manager_face_desc, parent);
}

static constexpr std::initializer_list<NWidgetPart> _nested_company_infrastructure_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_CI_CAPTION),
		NWidget(WWT_SHADEBOX, Colours::Grey),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey),
		NWidget(NWID_HORIZONTAL),
			NWidget(NWID_VERTICAL), SetPIP(WidgetDimensions::unscaled.framerect.top, 0, WidgetDimensions::unscaled.framerect.bottom),
				NWidget(NWID_HORIZONTAL), SetPIP(2, 4, 2),
					NWidget(WWT_EMPTY, Colours::Invalid, WID_CI_DESC), SetMinimalTextLines(2, 0), SetFill(1, 0), SetResize(0, 1), SetScrollbar(WID_CI_SCROLLBAR),
					NWidget(WWT_EMPTY, Colours::Invalid, WID_CI_COUNT), SetMinimalTextLines(2, 0), SetFill(0, 1), SetResize(0, 1), SetScrollbar(WID_CI_SCROLLBAR),
				EndContainer(),
			EndContainer(),
			NWidget(NWID_VERTICAL),
				NWidget(NWID_VSCROLLBAR, Colours::Grey, WID_CI_SCROLLBAR),
				NWidget(WWT_RESIZEBOX, Colours::Grey),
			EndContainer(),
		EndContainer(),
	EndContainer(),
};

/**
 * Window with detailed information about the company's infrastructure.
 */
struct CompanyInfrastructureWindow : Window
{
	RailTypes railtypes{}; ///< Valid railtypes.
	RoadTypes roadtypes{}; ///< Valid roadtypes.

	uint total_width = 0;  ///< String width of the total cost line.
	uint height_extra = 0; ///< Default extra height above minimum.

	Scrollbar *vscroll = nullptr; ///< Scrollbar

	CompanyInfrastructureWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->UpdateRailRoadTypes();

		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_CI_SCROLLBAR);
		this->vscroll->SetStepSize(GetCharacterHeight(FontSize::Normal));
		this->FinishInitNested(window_number);

		this->owner = (Owner)this->window_number;
	}

	void UpdateRailRoadTypes()
	{
		this->railtypes = {};
		this->roadtypes = {};

		/* Find the used railtypes. */
		for (const Engine *e : Engine::IterateType(VehicleType::Train)) {
			if (!e->info.climates.Test(_settings_game.game_creation.landscape)) continue;

			this->railtypes.Set(GetAllIntroducesRailTypes(e->VehInfo<RailVehicleInfo>().railtypes));
		}

		/* Get the date introduced railtypes as well. */
		this->railtypes = AddDateIntroducedRailTypes(this->railtypes, CalTime::MAX_DATE);
		this->railtypes.Reset(_railtypes_hidden_mask);

		/* Find the used roadtypes. */
		for (const Engine *e : Engine::IterateType(VehicleType::Road)) {
			if (!e->info.climates.Test(_settings_game.game_creation.landscape)) continue;

			this->roadtypes.Set(GetRoadTypeInfo(e->VehInfo<RoadVehicleInfo>().roadtype)->introduces_roadtypes);
		}

		/* Get the date introduced roadtypes as well. */
		this->roadtypes = AddDateIntroducedRoadTypes(this->roadtypes, CalTime::MAX_DATE);
		this->roadtypes.Reset(_roadtypes_hidden_mask);
	}

	/** Get total infrastructure maintenance cost. */
	Money GetTotalMaintenanceCost() const
	{
		const Company *c = Company::Get((CompanyID)this->window_number);
		Money total;

		uint32_t rail_total = c->infrastructure.GetRailTotal();
		for (RailType rt : EnumRange(RAILTYPE_END)) {
			if (this->railtypes.Test(rt)) total += RailMaintenanceCost(rt, c->infrastructure.rail[rt], rail_total);
		}
		total += SignalMaintenanceCost(c->infrastructure.signal);

		uint32_t road_total = c->infrastructure.GetRoadTotal();
		uint32_t tram_total = c->infrastructure.GetTramTotal();
		for (RoadType rt : EnumRange(ROADTYPE_END)) {
			if (this->roadtypes.Test(rt)) total += RoadMaintenanceCost(rt, c->infrastructure.road[rt], RoadTypeIsRoad(rt) ? road_total : tram_total);
		}

		total += CanalMaintenanceCost(c->infrastructure.water);
		total += StationMaintenanceCost(c->infrastructure.station);
		total += AirportMaintenanceCost(c->index);

		return total;
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_CI_CAPTION:
				return GetString(STR_COMPANY_INFRASTRUCTURE_VIEW_CAPTION, this->window_number);

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		const Company *c = Company::Get((CompanyID)this->window_number);

		switch (widget) {
			case WID_CI_DESC: {
				uint rail_lines = 1; // Starts at 1 because a line is also required for the section title

				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_RAIL_SECT).width);

				for (const auto &rt : _sorted_railtypes) {
					if (this->railtypes.Test(rt)) {
						rail_lines++;
						size.width = std::max(size.width, GetStringBoundingBox(GetRailTypeInfo(rt)->strings.name).width + WidgetDimensions::scaled.hsep_indent);
					}
				}
				if (this->railtypes.Any()) {
					rail_lines++;
					size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_SIGNALS).width + WidgetDimensions::scaled.hsep_indent);
				}

				uint road_lines = 1; // Starts at 1 because a line is also required for the section title
				uint tram_lines = 1;

				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_ROAD_SECT).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_TRAM_SECT).width);

				for (const auto &rt : _sorted_roadtypes) {
					if (this->roadtypes.Test(rt)) {
						if (RoadTypeIsRoad(rt)) {
							road_lines++;
						} else {
							tram_lines++;
						}
						size.width = std::max(size.width, GetStringBoundingBox(GetRoadTypeInfo(rt)->strings.name).width + WidgetDimensions::scaled.hsep_indent);
					}
				}

				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_WATER_SECT).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_CANALS).width + WidgetDimensions::scaled.hsep_indent);

				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_STATION_SECT).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_STATIONS).width + WidgetDimensions::scaled.hsep_indent);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_INFRASTRUCTURE_VIEW_AIRPORTS).width + WidgetDimensions::scaled.hsep_indent);

				size.width += padding.width;

				uint total_height = ((rail_lines + road_lines + tram_lines + 2 + 3) * GetCharacterHeight(FontSize::Normal)) + (4 * WidgetDimensions::scaled.vsep_sparse);

				/* Set height of the total line. */
				if (_settings_game.economy.infrastructure_maintenance) total_height += WidgetDimensions::scaled.vsep_sparse + WidgetDimensions::scaled.vsep_normal + GetCharacterHeight(FontSize::Normal);

				this->vscroll->SetCount(total_height);

				size.height = std::max(size.height, std::min<uint>(8 * GetCharacterHeight(FontSize::Normal), total_height));
				uint target_height = std::min<uint>(40 * GetCharacterHeight(FontSize::Normal), total_height);
				this->height_extra = (target_height > size.height) ? (target_height - size.height) : 0;
				break;
			}

			case WID_CI_COUNT: {
				/* Find the maximum count that is displayed. */
				uint32_t max_val = 1000;  // Some random number to reserve enough space.
				Money max_cost = 10000; // Some random number to reserve enough space.
				uint32_t rail_total = c->infrastructure.GetRailTotal();
				for (RailType rt : EnumRange(RAILTYPE_END)) {
					max_val = std::max(max_val, c->infrastructure.rail[rt]);
					max_cost = std::max(max_cost, RailMaintenanceCost(rt, c->infrastructure.rail[rt], rail_total));
				}
				max_val = std::max(max_val, c->infrastructure.signal);
				max_cost = std::max(max_cost, SignalMaintenanceCost(c->infrastructure.signal));
				uint32_t road_total = c->infrastructure.GetRoadTotal();
				uint32_t tram_total = c->infrastructure.GetTramTotal();
				for (RoadType rt : EnumRange(ROADTYPE_END)) {
					max_val = std::max(max_val, c->infrastructure.road[rt]);
					max_cost = std::max(max_cost, RoadMaintenanceCost(rt, c->infrastructure.road[rt], RoadTypeIsRoad(rt) ? road_total : tram_total));

				}
				max_val = std::max(max_val, c->infrastructure.water);
				max_cost = std::max(max_cost, CanalMaintenanceCost(c->infrastructure.water));
				max_val = std::max(max_val, c->infrastructure.station);
				max_cost = std::max(max_cost, StationMaintenanceCost(c->infrastructure.station));
				max_val = std::max(max_val, c->infrastructure.airport);
				max_cost = std::max(max_cost, AirportMaintenanceCost(c->index));

				uint count_width = GetStringBoundingBox(GetString(STR_JUST_COMMA, GetParamMaxValue(max_val))).width + WidgetDimensions::scaled.hsep_indent; // Reserve some wiggle room

				if (_settings_game.economy.infrastructure_maintenance) {
					StringID str_total = EconTime::UsingWallclockUnits() ? STR_COMPANY_INFRASTRUCTURE_VIEW_TOTAL_PERIOD : STR_COMPANY_INFRASTRUCTURE_VIEW_TOTAL_YEAR;
					/* Convert to per year */
					this->total_width = GetStringBoundingBox(GetString(str_total, GetParamMaxValue(this->GetTotalMaintenanceCost() * 12))).width + WidgetDimensions::scaled.hsep_indent * 2;
					size.width = std::max(size.width, this->total_width);

					/* Convert to per year */
					count_width += std::max(this->total_width, GetStringBoundingBox(GetString(str_total, GetParamMaxValue(max_cost * 12))).width);
				}

				size.width = std::max(size.width, count_width);
				break;
			}
		}
	}

	/**
	 * Helper for drawing the counts line.
	 * @param width        The width of the bounds to draw in.
	 * @param y            The y position to draw at.
	 * @param count        The count to show on this line.
	 * @param monthly_cost The monthly costs.
	 */
	void DrawCountLine(int width, int &y, int count, Money monthly_cost) const
	{
		DrawString(0, width, y += GetCharacterHeight(FontSize::Normal), GetString(STR_JUST_COMMA, count), TextColour::White, AlignmentH::ForceRight);

		if (_settings_game.economy.infrastructure_maintenance) {
			int left = _current_text_dir == TD_RTL ? width - this->total_width : 0;
			DrawString(left, left + this->total_width, y, GetString(EconTime::UsingWallclockUnits() ? STR_COMPANY_INFRASTRUCTURE_VIEW_TOTAL_PERIOD : STR_COMPANY_INFRASTRUCTURE_VIEW_TOTAL_YEAR, monthly_cost * 12), TextColour::FromString, AlignmentH::ForceRight);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget != WID_CI_DESC && widget != WID_CI_COUNT) return;

		const Company *c = Company::Get((CompanyID)this->window_number);

		int offs_left = _current_text_dir == TD_LTR ? WidgetDimensions::scaled.framerect.left : 0;
		int offs_right = _current_text_dir == TD_LTR ? 0 : WidgetDimensions::scaled.framerect.right;

		int width = r.right - r.left;

		/* Set up a clipping region for the panel. */
		DrawPixelInfo tmp_dpi;
		if (!FillDrawPixelInfo(&tmp_dpi, r.left, r.top, width + 1, r.bottom - r.top + 1)) return;

		AutoRestoreBackup dpi_backup(_cur_dpi, &tmp_dpi);

		int y = -this->vscroll->GetPosition();

		switch (widget) {
			case WID_CI_DESC: {
				DrawString(0, width, y, STR_COMPANY_INFRASTRUCTURE_VIEW_RAIL_SECT);

				if (this->railtypes.Any()) {
					/* Draw name of each valid railtype. */
					for (const auto &rt : _sorted_railtypes) {
						if (this->railtypes.Test(rt)) {
							DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), GetRailTypeInfo(rt)->strings.name, TextColour::White);
						}
					}
					DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), STR_COMPANY_INFRASTRUCTURE_VIEW_SIGNALS);
				} else {
					/* No valid railtype. */
					DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), STR_COMPANY_VIEW_INFRASTRUCTURE_NONE);
				}

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				DrawString(0, width, y, STR_COMPANY_INFRASTRUCTURE_VIEW_ROAD_SECT);

				/* Draw name of each valid roadtype. */
				for (const auto &rt : _sorted_roadtypes) {
					if (this->roadtypes.Test(rt) && RoadTypeIsRoad(rt)) {
						DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), GetRoadTypeInfo(rt)->strings.name, TextColour::White);
					}
				}

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				DrawString(0, width, y, STR_COMPANY_INFRASTRUCTURE_VIEW_TRAM_SECT);

				/* Draw name of each valid roadtype. */
				for (const auto &rt : _sorted_roadtypes) {
					if (this->roadtypes.Test(rt) && RoadTypeIsTram(rt)) {
						DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), GetRoadTypeInfo(rt)->strings.name, TextColour::White);
					}
				}

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				DrawString(0, width, y, STR_COMPANY_INFRASTRUCTURE_VIEW_WATER_SECT);
				DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), STR_COMPANY_INFRASTRUCTURE_VIEW_CANALS);

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				DrawString(0, width, y, STR_COMPANY_INFRASTRUCTURE_VIEW_STATION_SECT);
				DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), STR_COMPANY_INFRASTRUCTURE_VIEW_STATIONS);
				DrawString(offs_left, width - offs_right, y += GetCharacterHeight(FontSize::Normal), STR_COMPANY_INFRASTRUCTURE_VIEW_AIRPORTS);

				break;
			}

			case WID_CI_COUNT: {
				/* Draw infrastructure count for each valid railtype. */
				uint32_t rail_total = c->infrastructure.GetRailTotal();
				for (const auto &rt : _sorted_railtypes) {
					if (this->railtypes.Test(rt)) {
						this->DrawCountLine(width, y, c->infrastructure.rail[rt], RailMaintenanceCost(rt, c->infrastructure.rail[rt], rail_total));
					}
				}
				if (this->railtypes.Any()) {
					this->DrawCountLine(width, y, c->infrastructure.signal, SignalMaintenanceCost(c->infrastructure.signal));
				}

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				uint32_t road_total = c->infrastructure.GetRoadTotal();
				for (const auto &rt : _sorted_roadtypes) {
					if (this->roadtypes.Test(rt) && RoadTypeIsRoad(rt)) {
						this->DrawCountLine(width, y, c->infrastructure.road[rt], RoadMaintenanceCost(rt, c->infrastructure.road[rt], road_total));
					}
				}

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				uint32_t tram_total = c->infrastructure.GetTramTotal();
				for (const auto &rt : _sorted_roadtypes) {
					if (this->roadtypes.Test(rt) && RoadTypeIsTram(rt)) {
						this->DrawCountLine(width, y, c->infrastructure.road[rt], RoadMaintenanceCost(rt, c->infrastructure.road[rt], tram_total));
					}
				}

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				this->DrawCountLine(width, y, c->infrastructure.water, CanalMaintenanceCost(c->infrastructure.water));

				y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;

				this->DrawCountLine(width, y, c->infrastructure.station, StationMaintenanceCost(c->infrastructure.station));
				this->DrawCountLine(width, y, c->infrastructure.airport, AirportMaintenanceCost(c->index));

				if (_settings_game.economy.infrastructure_maintenance) {
					y += GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.vsep_sparse;
					int left = _current_text_dir == TD_RTL ? width - this->total_width : 0;
					GfxFillRect(left, y, left + this->total_width, y + WidgetDimensions::scaled.bevel.top - 1, PC_WHITE);
					y += WidgetDimensions::scaled.vsep_normal;
					DrawString(left, left + this->total_width, y,
							GetString(EconTime::UsingWallclockUnits() ? STR_COMPANY_INFRASTRUCTURE_VIEW_TOTAL_PERIOD : STR_COMPANY_INFRASTRUCTURE_VIEW_TOTAL_YEAR, this->GetTotalMaintenanceCost() * 12),
							TextColour::FromString, AlignmentH::ForceRight);
				}
				break;
			}
		}
	}

	virtual void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_CI_DESC);
	}

	void FindWindowPlacementAndResize(int def_width, int def_height, bool allow_resize) override
	{
		if (this->window_desc.GetPreferences().pref_height == 0) {
			def_height = this->nested_root->smallest_y + this->height_extra;
		}
		Window::FindWindowPlacementAndResize(def_width, def_height, allow_resize);
	}

	/**
	 * Some data on this window has become invalid.
	 * @param data Information about the changed data.
	 * @param gui_scope Whether the call is done from GUI scope. You may not do everything when not in GUI scope. See #InvalidateWindowData() for details.
	 */
	void OnInvalidateData([[maybe_unused]] int data = 0, [[maybe_unused]] bool gui_scope = true) override
	{
		if (!gui_scope) return;

		this->UpdateRailRoadTypes();
		this->ReInit();
	}
};

static WindowDesc _company_infrastructure_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "company_infrastructure", 0, 0,
	WindowClass::CompanyInfrastructure, WindowClass::None,
	{},
	_nested_company_infrastructure_widgets
);

/**
 * Open the infrastructure window of a company.
 * @param company Company to show infrastructure of.
 */
static void ShowCompanyInfrastructure(CompanyID company)
{
	if (!Company::IsValidID(company)) return;
	AllocateWindowDescFront<CompanyInfrastructureWindow>(_company_infrastructure_desc, company);
}

static constexpr std::initializer_list<NWidgetPart> _nested_company_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_C_CAPTION),
		NWidget(WWT_SHADEBOX, Colours::Grey),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey),
		NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0), SetPadding(4),
			NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_C_FACE), SetMinimalSize(92, 119), SetFill(1, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_C_FACE_TITLE), SetFill(1, 1), SetMinimalTextLines(2, 0),
			EndContainer(),
			NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
				NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
					NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
						NWidget(WWT_TEXT, Colours::Invalid, WID_C_DESC_INAUGURATION), SetFill(1, 0),
						NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
							NWidget(WWT_LABEL, Colours::Invalid, WID_C_DESC_COLOUR_SCHEME), SetStringTip(STR_COMPANY_VIEW_COLOUR_SCHEME_TITLE),
							NWidget(WWT_EMPTY, Colours::Invalid, WID_C_DESC_COLOUR_SCHEME_EXAMPLE), SetMinimalSize(30, 0), SetFill(1, 1),
						EndContainer(),
						NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
							NWidget(WWT_TEXT, Colours::Invalid, WID_C_DESC_VEHICLE), SetStringTip(STR_COMPANY_VIEW_VEHICLES_TITLE), SetAlignment({AlignmentH::Start, AlignmentV::Top}),
							NWidget(WWT_EMPTY, Colours::Invalid, WID_C_DESC_VEHICLE_COUNTS), SetMinimalTextLines(4, 0), SetFill(1, 1),
						EndContainer(),
					EndContainer(),
					NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
						NWidget(NWID_SELECTION, Colours::Invalid, WID_C_SELECT_VIEW_BUILD_HQ),
							NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_VIEW_HQ), SetStringTip(STR_COMPANY_VIEW_VIEW_HQ_BUTTON, STR_COMPANY_VIEW_VIEW_HQ_TOOLTIP),
							NWidget(WWT_TEXTBTN, Colours::Grey, WID_C_BUILD_HQ), SetStringTip(STR_COMPANY_VIEW_BUILD_HQ_BUTTON, STR_COMPANY_VIEW_BUILD_HQ_TOOLTIP),
						EndContainer(),
						NWidget(NWID_SELECTION, Colours::Invalid, WID_C_SELECT_RELOCATE),
							NWidget(WWT_TEXTBTN, Colours::Grey, WID_C_RELOCATE_HQ), SetStringTip(STR_COMPANY_VIEW_RELOCATE_HQ, STR_COMPANY_VIEW_RELOCATE_HQ_TOOLTIP),
							NWidget(NWID_SPACER),
						EndContainer(),
					EndContainer(),
				EndContainer(),

				NWidget(WWT_TEXT, Colours::Invalid, WID_C_DESC_COMPANY_VALUE), SetFill(1, 0),

				NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
					NWidget(WWT_TEXT, Colours::Invalid, WID_C_DESC_INFRASTRUCTURE), SetStringTip(STR_COMPANY_VIEW_INFRASTRUCTURE),  SetAlignment({AlignmentH::Start, AlignmentV::Top}),
					NWidget(WWT_EMPTY, Colours::Invalid, WID_C_DESC_INFRASTRUCTURE_COUNTS), SetMinimalTextLines(5, 0), SetFill(1, 0),
					NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPIPRatio(0, 0, 1),
						NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_VIEW_INFRASTRUCTURE), SetStringTip(STR_COMPANY_VIEW_INFRASTRUCTURE_BUTTON, STR_COMPANY_VIEW_INFRASTRUCTURE_TOOLTIP),
						NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_COMPANY_SETTINGS), SetStringTip(STR_COMPANY_VIEW_SETTINGS_BUTTON, STR_COMPANY_VIEW_SETTINGS_TOOLTIP),
					EndContainer(),
				EndContainer(),
				NWidget(NWID_HORIZONTAL),
					NWidget(NWID_SELECTION, Colours::Invalid, WID_C_SELECT_DESC_OWNERS),
						NWidget(NWID_VERTICAL), SetPIP(5, 5, 4),
							NWidget(WWT_EMPTY, Colours::Invalid, WID_C_DESC_OWNERS), SetMinimalTextLines(MAX_COMPANY_SHARE_OWNERS, 0),
							NWidget(NWID_SPACER), SetFill(0, 1),
						EndContainer(),
					EndContainer(),
				EndContainer(),
				/* Multi player buttons. */
				NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0), SetPIPRatio(1, 0, 0),
					NWidget(NWID_VERTICAL), SetPIPRatio(1, 0, 0),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_C_HAS_PASSWORD), SetFill(0, 0),
					EndContainer(),
					NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0),
						NWidget(NWID_SELECTION, Colours::Invalid, WID_C_SELECT_HOSTILE_TAKEOVER),
							NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_HOSTILE_TAKEOVER), SetStringTip(STR_COMPANY_VIEW_HOSTILE_TAKEOVER_BUTTON, STR_COMPANY_VIEW_HOSTILE_TAKEOVER_TOOLTIP),
						EndContainer(),
						NWidget(NWID_SELECTION, Colours::Invalid, WID_C_SELECT_GIVE_MONEY),
							NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_GIVE_MONEY), SetStringTip(STR_COMPANY_VIEW_GIVE_MONEY_BUTTON, STR_COMPANY_VIEW_GIVE_MONEY_TOOLTIP),
						EndContainer(),
						NWidget(NWID_SELECTION, Colours::Invalid, WID_C_SELECT_MULTIPLAYER),
							NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_COMPANY_PASSWORD), SetStringTip(STR_COMPANY_VIEW_PASSWORD, STR_COMPANY_VIEW_PASSWORD_TOOLTIP),
							NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_COMPANY_JOIN), SetStringTip(STR_COMPANY_VIEW_JOIN, STR_COMPANY_VIEW_JOIN_TOOLTIP),
						EndContainer(),
					EndContainer(),
				EndContainer(),
			EndContainer(),
		EndContainer(),
	EndContainer(),
	/* Button bars at the bottom. */
	NWidget(NWID_SELECTION, Colours::Invalid, WID_C_SELECT_BUTTONS),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_NEW_FACE), SetFill(1, 0), SetStringTip(STR_COMPANY_VIEW_NEW_FACE_BUTTON, STR_COMPANY_VIEW_NEW_FACE_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_COLOUR_SCHEME), SetFill(1, 0), SetStringTip(STR_COMPANY_VIEW_COLOUR_SCHEME_BUTTON, STR_COMPANY_VIEW_COLOUR_SCHEME_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_PRESIDENT_NAME), SetFill(1, 0), SetStringTip(STR_COMPANY_VIEW_PRESIDENT_NAME_BUTTON, STR_COMPANY_VIEW_PRESIDENT_NAME_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_COMPANY_NAME), SetFill(1, 0), SetStringTip(STR_COMPANY_VIEW_COMPANY_NAME_BUTTON, STR_COMPANY_VIEW_COMPANY_NAME_TOOLTIP),
		EndContainer(),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_BUY_SHARE), SetFill(1, 0), SetStringTip(STR_COMPANY_VIEW_BUY_SHARE_BUTTON, STR_COMPANY_VIEW_BUY_SHARE_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_C_SELL_SHARE), SetFill(1, 0), SetStringTip(STR_COMPANY_VIEW_SELL_SHARE_BUTTON, STR_COMPANY_VIEW_SELL_SHARE_TOOLTIP),
		EndContainer(),
	EndContainer(),
};

int GetAmountOwnedBy(const Company *c, Owner owner)
{
	return (c->share_owners[0] == owner) +
				 (c->share_owners[1] == owner) +
				 (c->share_owners[2] == owner) +
				 (c->share_owners[3] == owner);
}

/** Strings for the company vehicle counts */
static constexpr VehicleTypeIndexArray<const StringID> _company_view_vehicle_count_strings = {
	STR_COMPANY_VIEW_TRAINS, STR_COMPANY_VIEW_ROAD_VEHICLES, STR_COMPANY_VIEW_SHIPS, STR_COMPANY_VIEW_AIRCRAFT
};

/**
 * Window with general information about a company
 */
struct CompanyWindow : Window
{
	/** WID_C_CAPTION does not have a query string, so it can be safely used as invalid value. */
	static constexpr CompanyWidgets INVALID_QUERY_WIDGET = WID_C_CAPTION;

	CompanyWidgets query_widget{};

	/** Display planes in the company window. */
	enum CompanyWindowPlanes : uint8_t {
		/* Display planes of the #WID_C_SELECT_MULTIPLAYER selection widget. */
		CWP_MP_C_PWD = 0, ///< Display the company password button.
		CWP_MP_C_JOIN,    ///< Display the join company button.

		/* Display planes of the #WID_C_SELECT_VIEW_BUILD_HQ selection widget. */
		CWP_VB_VIEW = 0,  ///< Display the view button
		CWP_VB_BUILD,     ///< Display the build button

		/* Display planes of the #WID_C_SELECT_RELOCATE selection widget. */
		CWP_RELOCATE_SHOW = 0, ///< Show the relocate HQ button.
		CWP_RELOCATE_HIDE,     ///< Hide the relocate HQ button.

		/* Display planes of the #WID_C_SELECT_BUTTONS selection widget. */
		CWP_BUTTONS_LOCAL = 0, ///< Buttons of the local company.
		CWP_BUTTONS_OTHER,     ///< Buttons of the other companies.
	};

	CompanyWindow(WindowDesc &desc, WindowNumber window_number) : Window(desc)
	{
		this->InitNested(window_number);
		this->owner = (Owner)this->window_number;
		this->OnInvalidateData();
	}

	void OnPaint() override
	{
		const Company *c = Company::Get((CompanyID)this->window_number);
		bool local = this->window_number == _local_company;

		if (!this->IsShaded()) {
			bool reinit = false;

			/* Button bar selection. */
			reinit |= this->GetWidget<NWidgetStacked>(WID_C_SELECT_BUTTONS)->SetDisplayedPlane(local ? CWP_BUTTONS_LOCAL : CWP_BUTTONS_OTHER);

			/* Build HQ button handling. */
			reinit |= this->GetWidget<NWidgetStacked>(WID_C_SELECT_VIEW_BUILD_HQ)->SetDisplayedPlane((local && c->location_of_HQ == INVALID_TILE) ? CWP_VB_BUILD : CWP_VB_VIEW);

			this->SetWidgetDisabledState(WID_C_VIEW_HQ, c->location_of_HQ == INVALID_TILE);

			/* Enable/disable 'Relocate HQ' button. */
			reinit |= this->GetWidget<NWidgetStacked>(WID_C_SELECT_RELOCATE)->SetDisplayedPlane((!local || c->location_of_HQ == INVALID_TILE) ? CWP_RELOCATE_HIDE : CWP_RELOCATE_SHOW);

			/* Owners of company */
			{
				int plane = SZSP_HORIZONTAL;
				for (size_t i = 0; i < std::size(c->share_owners); i++) {
					if (c->share_owners[i] != CompanyID::Invalid()) {
						plane = 0;
						break;
					}
				}
				reinit |= this->GetWidget<NWidgetStacked>(WID_C_SELECT_DESC_OWNERS)->SetDisplayedPlane(plane);
			}

			/* Enable/disable 'Give money' button. */
			reinit |= this->GetWidget<NWidgetStacked>(WID_C_SELECT_GIVE_MONEY)->SetDisplayedPlane((local || _local_company == COMPANY_SPECTATOR || !_settings_game.economy.give_money) ? SZSP_NONE : 0);

			/* Enable/disable 'Hostile Takeover' button. */
			reinit |= this->GetWidget<NWidgetStacked>(WID_C_SELECT_HOSTILE_TAKEOVER)->SetDisplayedPlane((local || _local_company == COMPANY_SPECTATOR || !c->is_ai || _networking || _settings_game.economy.allow_shares) ? SZSP_NONE : 0);

			/* Multiplayer buttons. */
			reinit |= this->GetWidget<NWidgetStacked>(WID_C_SELECT_MULTIPLAYER)->SetDisplayedPlane((!_networking) ? (int)SZSP_NONE : (int)(local ? CWP_MP_C_PWD : CWP_MP_C_JOIN));

			this->SetWidgetDisabledState(WID_C_COMPANY_JOIN, c->is_ai);

			if (reinit) {
				this->ReInit();
				return;
			}
		}

		this->DrawWidgets();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_C_FACE:
				size = maxdim(size, GetScaledSpriteSize(SPR_GRADIENT));
				break;

			case WID_C_DESC_COLOUR_SCHEME_EXAMPLE: {
				Point offset;
				Dimension d = GetSpriteSize(SPR_VEH_BUS_SW_VIEW, &offset);
				d.width -= offset.x;
				d.height -= offset.y;
				size = maxdim(size, d);
				break;
			}

			case WID_C_DESC_COMPANY_VALUE:
				/* INT64_MAX is arguably the maximum company value */
				size.width = GetStringBoundingBox(GetString(STR_COMPANY_VIEW_COMPANY_VALUE, INT64_MAX)).width;
				break;

			case WID_C_DESC_VEHICLE_COUNTS: {
				uint64_t max_value = GetParamMaxValue(10000); // Maximum number of vehicles
				for (const auto &count_string : _company_view_vehicle_count_strings) {
					size.width = std::max(size.width, GetStringBoundingBox(GetString(count_string, max_value)).width + padding.width);
				}
				break;
			}

			case WID_C_DESC_INFRASTRUCTURE_COUNTS: {
				uint64_t max_value = GetParamMaxValue(UINT_MAX);
				size.width = GetStringBoundingBox(GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_RAIL, max_value)).width;
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_ROAD, max_value)).width);
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_WATER, max_value)).width);
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_STATION, max_value)).width);
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_AIRPORT, max_value)).width);
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_NONE, max_value)).width);
				size.width += padding.width;
				break;
			}

			case WID_C_DESC_OWNERS: {
				int64_t max_value = GetParamMaxValue(75);
				for (const Company *c2 : Company::Iterate()) {
					size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_COMPANY_VIEW_SHARES_OWNED_BY, max_value, c2->index)).width);
				}
				break;
			}

			case WID_C_VIEW_HQ:
			case WID_C_BUILD_HQ:
			case WID_C_RELOCATE_HQ:
			case WID_C_VIEW_INFRASTRUCTURE:
			case WID_C_COMPANY_SETTINGS:
			case WID_C_GIVE_MONEY:
			case WID_C_HOSTILE_TAKEOVER:
			case WID_C_COMPANY_PASSWORD:
			case WID_C_COMPANY_JOIN:
				size.width = GetStringBoundingBox(STR_COMPANY_VIEW_VIEW_HQ_BUTTON).width;
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_SETTINGS_BUTTON).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_BUILD_HQ_BUTTON).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_RELOCATE_HQ).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_INFRASTRUCTURE_BUTTON).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_GIVE_MONEY_BUTTON).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_HOSTILE_TAKEOVER_BUTTON).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_PASSWORD).width);
				size.width = std::max(size.width, GetStringBoundingBox(STR_COMPANY_VIEW_JOIN).width);
				size.width += padding.width;
				break;


			case WID_C_HAS_PASSWORD:
				if (_networking) size = maxdim(size, GetSpriteSize(SPR_LOCK));
				break;
		}
	}

	void DrawVehicleCountsWidget(const Rect &r, const Company *c) const
	{
		int y = r.top;
		for (VehicleType type : EnumRange(VehicleType::CompanyEnd)) {
			uint amount = c->group_all[type].num_vehicle;
			if (amount != 0) {
				DrawString(r.left, r.right, y, GetString(_company_view_vehicle_count_strings[type], amount));
				y += GetCharacterHeight(FontSize::Normal);
			}
		}

		if (y == r.top) {
			/* No String was emitted before, so there must be no vehicles at all. */
			DrawString(r.left, r.right, y, STR_COMPANY_VIEW_VEHICLES_NONE);
		}
	}

	void DrawInfrastructureCountsWidget(const Rect &r, const Company *c) const
	{
		int y = r.top;

		uint rail_pieces = c->infrastructure.signal + c->infrastructure.GetRailTotal();
		if (rail_pieces != 0) {
			DrawString(r.left, r.right, y, GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_RAIL, rail_pieces));
			y += GetCharacterHeight(FontSize::Normal);
		}

		/* GetRoadTotal() skips tram pieces, but we actually want road and tram here. */
		uint road_pieces = std::accumulate(std::begin(c->infrastructure.road), std::end(c->infrastructure.road), 0U);
		if (road_pieces != 0) {
			DrawString(r.left, r.right, y, GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_ROAD, road_pieces));
			y += GetCharacterHeight(FontSize::Normal);
		}

		if (c->infrastructure.water != 0) {
			DrawString(r.left, r.right, y, GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_WATER, c->infrastructure.water));
			y += GetCharacterHeight(FontSize::Normal);
		}

		if (c->infrastructure.station != 0) {
			DrawString(r.left, r.right, y, GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_STATION, c->infrastructure.station));
			y += GetCharacterHeight(FontSize::Normal);
		}

		if (c->infrastructure.airport != 0) {
			DrawString(r.left, r.right, y, GetString(STR_COMPANY_VIEW_INFRASTRUCTURE_AIRPORT, c->infrastructure.airport));
			y += GetCharacterHeight(FontSize::Normal);
		}

		if (y == r.top) {
			/* No String was emitted before, so there must be no infrastructure at all. */
			DrawString(r.left, r.right, y, STR_COMPANY_VIEW_INFRASTRUCTURE_NONE);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		const Company *c = Company::Get((CompanyID)this->window_number);
		switch (widget) {
			case WID_C_FACE:
				DrawCompanyManagerFace(c->face, c->colour, r, c->livery[LiveryScheme::Default].custom1);
				break;

			case WID_C_FACE_TITLE:
				DrawStringMultiLine(r, GetString(STR_COMPANY_VIEW_PRESIDENT_MANAGER_TITLE, c->index), TextColour::FromString, AlignmentH::Centre);
				break;

			case WID_C_DESC_COLOUR_SCHEME_EXAMPLE: {
				Point offset;
				Dimension d = GetSpriteSize(SPR_VEH_BUS_SW_VIEW, &offset);
				d.height -= offset.y;
				DrawSprite(SPR_VEH_BUS_SW_VIEW, GetCompanyPalette(c->index), r.left - offset.x, CentreBounds(r.top, r.bottom, d.height) - offset.y);
				break;
			}

			case WID_C_DESC_VEHICLE_COUNTS:
				DrawVehicleCountsWidget(r, c);
				break;

			case WID_C_DESC_INFRASTRUCTURE_COUNTS:
				DrawInfrastructureCountsWidget(r, c);
				break;

			case WID_C_DESC_OWNERS: {
				uint y = r.top;

				for (const Company *c2 : Company::Iterate()) {
					uint amt = GetAmountOwnedBy(c, c2->index);
					if (amt != 0) {
						DrawString(r.left, r.right, y, GetString(STR_COMPANY_VIEW_SHARES_OWNED_BY, amt * 25, c2->index));
						y += GetCharacterHeight(FontSize::Normal);
					}
				}
				break;
			}

			case WID_C_HAS_PASSWORD:
				if (_networking && NetworkCompanyIsPassworded(c->index)) {
					DrawSprite(SPR_LOCK, PAL_NONE, r.left, r.top);
				}
				break;
		}
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_C_CAPTION:
				return GetString(STR_COMPANY_VIEW_CAPTION, this->window_number, this->window_number);

			case WID_C_DESC_INAUGURATION: {
				const Company &c = *Company::Get(this->window_number);
				if (EconTime::UsingWallclockUnits()) {
					return GetString(STR_COMPANY_VIEW_INAUGURATED_TITLE_WALLCLOCK, c.inaugurated_year, c.display_inaugurated_period);
				}
				return GetString(STR_COMPANY_VIEW_INAUGURATED_TITLE, c.inaugurated_year);
			}

			case WID_C_DESC_COMPANY_VALUE:
				return GetString(STR_COMPANY_VIEW_COMPANY_VALUE, CalculateCompanyValue(Company::Get(this->window_number)));

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void OnResize() override
	{
		NWidgetResizeBase *wid = this->GetWidget<NWidgetResizeBase>(WID_C_FACE_TITLE);
		int y = GetStringHeight(GetString(STR_COMPANY_VIEW_PRESIDENT_MANAGER_TITLE, this->owner), wid->current_x);
		if (wid->UpdateVerticalSize(y)) this->ReInit(0, 0);
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_C_NEW_FACE: DoSelectCompanyManagerFace(this); break;

			case WID_C_COLOUR_SCHEME:
				ShowCompanyLiveryWindow((CompanyID)this->window_number, GroupID::Invalid());
				break;

			case WID_C_PRESIDENT_NAME:
				ShowQueryString(GetString(STR_PRESIDENT_NAME, this->window_number), STR_COMPANY_VIEW_PRESIDENT_S_NAME_QUERY_CAPTION, MAX_LENGTH_PRESIDENT_NAME_CHARS, this, CS_ALPHANUMERAL, {QueryStringFlag::EnableDefault, QueryStringFlag::LengthIsInChars});
				this->query_widget = WID_C_PRESIDENT_NAME;
				break;

			case WID_C_COMPANY_NAME:
				ShowQueryString(GetString(STR_COMPANY_NAME, this->window_number), STR_COMPANY_VIEW_COMPANY_NAME_QUERY_CAPTION, MAX_LENGTH_COMPANY_NAME_CHARS, this, CS_ALPHANUMERAL, {QueryStringFlag::EnableDefault, QueryStringFlag::LengthIsInChars});
				this->query_widget = WID_C_COMPANY_NAME;
				break;

			case WID_C_VIEW_HQ: {
				TileIndex tile = Company::Get((CompanyID)this->window_number)->location_of_HQ;
				if (_ctrl_pressed) {
					ShowExtraViewportWindow(tile);
				} else {
					ScrollMainWindowToTile(tile);
				}
				break;
			}

			case WID_C_BUILD_HQ:
				if ((uint8_t)this->window_number != _local_company) return;
				if (this->IsWidgetLowered(WID_C_BUILD_HQ)) {
					ResetObjectToPlace();
					this->RaiseButtons();
					break;
				}
				SetObjectToPlaceWnd(SPR_CURSOR_HQ, PAL_NONE, HT_RECT, this);
				SetTileSelectSize(2, 2);
				this->LowerWidget(WID_C_BUILD_HQ);
				this->SetWidgetDirty(WID_C_BUILD_HQ);
				break;

			case WID_C_RELOCATE_HQ:
				if (this->IsWidgetLowered(WID_C_RELOCATE_HQ)) {
					ResetObjectToPlace();
					this->RaiseButtons();
					break;
				}
				SetObjectToPlaceWnd(SPR_CURSOR_HQ, PAL_NONE, HT_RECT, this);
				SetTileSelectSize(2, 2);
				this->LowerWidget(WID_C_RELOCATE_HQ);
				this->SetWidgetDirty(WID_C_RELOCATE_HQ);
				break;

			case WID_C_VIEW_INFRASTRUCTURE:
				ShowCompanyInfrastructure((CompanyID)this->window_number);
				break;

			case WID_C_COMPANY_SETTINGS:
				ShowCompanySettings((CompanyID)this->window_number);
				break;

			case WID_C_GIVE_MONEY:
				ShowQueryString({}, STR_COMPANY_VIEW_GIVE_MONEY_QUERY_CAPTION, 30, this, CS_NUMERAL, {});
				this->query_widget = WID_C_GIVE_MONEY;
				break;

			case WID_C_BUY_SHARE:
				Command<Commands::BuyShareInCompany>::Post(STR_ERROR_CAN_T_BUY_25_SHARE_IN_THIS, (CompanyID)this->window_number);
				break;

			case WID_C_SELL_SHARE:
				Command<Commands::SellShareInCompany>::Post(STR_ERROR_CAN_T_SELL_25_SHARE_IN, (CompanyID)this->window_number);
				break;

			case WID_C_HOSTILE_TAKEOVER:
				ShowBuyCompanyDialog((CompanyID)this->window_number, true);
				break;

			case WID_C_COMPANY_PASSWORD:
				if (this->window_number == _local_company) ShowNetworkCompanyPasswordWindow(this);
				break;

			case WID_C_COMPANY_JOIN: {
				CompanyID company = (CompanyID)this->window_number;
				if (_network_server) {
					NetworkServerDoMove(ClientID::Server, company);
					MarkWholeScreenDirty();
				} else if (NetworkCompanyIsPassworded(company)) {
					/* ask for the password */
					ShowQueryString({}, STR_NETWORK_NEED_COMPANY_PASSWORD_CAPTION, NETWORK_PASSWORD_LENGTH, this, CS_ALPHANUMERAL, QueryStringFlag::Password);
					this->query_widget = WID_C_COMPANY_JOIN;
				} else {
					/* just send the join command */
					NetworkClientRequestMove(company);
				}
				break;
			}
		}
	}

	void OnHundredthTick() override
	{
		/* redraw the window every now and then */
		this->SetDirty();
	}

	void OnPlaceObject([[maybe_unused]] Point pt, TileIndex tile) override
	{
		if (Command<Commands::BuildObject>::Post(STR_ERROR_CAN_T_BUILD_COMPANY_HEADQUARTERS, tile, OBJECT_HQ, 0) && !_shift_pressed) {
			ResetObjectToPlace();
			this->RaiseButtons();
		}
	}

	void OnPlaceObjectAbort() override
	{
		this->RaiseButtons();
	}

	void OnQueryTextFinished(std::optional<std::string> str) override
	{
		CompanyWidgets widget = this->query_widget;
		this->query_widget = CompanyWindow::INVALID_QUERY_WIDGET;

		if (!str.has_value()) return;

		switch (widget) {
			default: NOT_REACHED();

			case WID_C_GIVE_MONEY: {
				auto value = ParseInteger<uint64_t>(*str, 10, true);
				if (!value.has_value()) return;
				Money money = *value / GetCurrency().rate;
				Command<Commands::GiveMoney>::Post(STR_ERROR_CAN_T_GIVE_MONEY, CommandCallback::GiveMoney, money, (CompanyID)this->window_number);
				break;
			}

			case WID_C_PRESIDENT_NAME:
				Command<Commands::RenamePresident>::Post(STR_ERROR_CAN_T_CHANGE_PRESIDENT, *str);
				break;

			case WID_C_COMPANY_NAME:
				Command<Commands::RenameCompany>::Post(STR_ERROR_CAN_T_CHANGE_COMPANY_NAME, *str);
				break;

			case WID_C_COMPANY_JOIN:
				NetworkClientRequestMove((CompanyID)this->window_number, *str);
				break;
		}
	}

	/**
	 * Some data on this window has become invalid.
	 * @param data Information about the changed data.
	 * @param gui_scope Whether the call is done from GUI scope. You may not do everything when not in GUI scope. See #InvalidateWindowData() for details.
	 */
	void OnInvalidateData(int data = 0, bool gui_scope = true) override
	{
		if (this->window_number != _local_company) {
			if (_settings_game.economy.allow_shares) { // Shares are allowed
				const Company *c = Company::Get(this->window_number);

				/* If all shares are owned by someone (none by nobody), disable buy button */
				this->SetWidgetDisabledState(WID_C_BUY_SHARE, GetAmountOwnedBy(c, INVALID_OWNER) == 0 ||
						/* Only 25% left to buy. If the company is human, disable buying it up.. TODO issues! */
						(GetAmountOwnedBy(c, INVALID_OWNER) == 1 && !c->is_ai) ||
						/* Spectators cannot do anything of course */
						_local_company == COMPANY_SPECTATOR);

				/* If the company doesn't own any shares, disable sell button */
				this->SetWidgetDisabledState(WID_C_SELL_SHARE, (GetAmountOwnedBy(c, _local_company) == 0) ||
						/* Spectators cannot do anything of course */
						_local_company == COMPANY_SPECTATOR);
			} else { // Shares are not allowed, disable buy/sell buttons
				this->DisableWidget(WID_C_BUY_SHARE);
				this->DisableWidget(WID_C_SELL_SHARE);
			}
		}

		if (!gui_scope) return;

		/* Manually call OnResize to adjust minimum height of president name widget. */
		if (data == WID_C_PRESIDENT_NAME) this->OnResize();

		/* If a query string is visible, update its default value. */
		if (this->query_widget != CompanyWindow::INVALID_QUERY_WIDGET && data == this->query_widget) {
			UpdateQueryStringDefault(GetString(data == WID_C_COMPANY_NAME ? STR_COMPANY_NAME : STR_PRESIDENT_NAME, this->window_number));
		}
	}
};

static WindowDesc _company_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, "company", 0, 0,
	WindowClass::Company, WindowClass::None,
	{},
	_nested_company_widgets
);

/**
 * Show the window with the overview of the company.
 * @param company The company to show the window for.
 */
void ShowCompany(CompanyID company)
{
	if (!Company::IsValidID(company)) return;

	AllocateWindowDescFront<CompanyWindow>(_company_desc, company);
}

/**
 * Redraw all windows with company infrastructure counts.
 * @param company The company to redraw the windows of.
 */
void DirtyCompanyInfrastructureWindows(CompanyID company)
{
	SetWindowDirty(WindowClass::Company, company);
	SetWindowDirty(WindowClass::CompanyInfrastructure, company);
}

/**
 * Redraw all windows with all company infrastructure counts.
 */
void DirtyAllCompanyInfrastructureWindows()
{
	SetWindowClassesDirty(WindowClass::Company);
	SetWindowClassesDirty(WindowClass::CompanyInfrastructure);
}

struct BuyCompanyWindow : Window {
	BuyCompanyWindow(WindowDesc &desc, WindowNumber window_number, bool hostile_takeover) : Window(desc), hostile_takeover(hostile_takeover)
	{
		this->InitNested(window_number);
		this->owner = _local_company;
		const Company *c = Company::Get((CompanyID)this->window_number);
		this->company_value = hostile_takeover ? CalculateHostileTakeoverValue(c) : c->bankrupt_value;
	}

	void Close(int data = 0) override
	{
		const Company *c = Company::GetIfValid((CompanyID)this->window_number);
		if (!this->hostile_takeover && c != nullptr && c->bankrupt_asked.Test(this->owner) && _current_company == this->owner) {
			EnqueueDoCommandP<Commands::DeclineBuyCompany>({}, CmdPayload<Commands::DeclineBuyCompany>::Make((CompanyID)this->window_number), (StringID)0);
		}
		this->Window::Close();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_BC_FACE:
				size = GetScaledSpriteSize(SPR_GRADIENT);
				break;

			case WID_BC_QUESTION:
				const Company *c = Company::Get((CompanyID)this->window_number);
				size.height = GetStringHeight(GetString(this->hostile_takeover ? STR_BUY_COMPANY_HOSTILE_TAKEOVER : STR_BUY_COMPANY_MESSAGE, c->index, this->company_value), size.width);
				break;
		}
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_BC_CAPTION:
				return GetString(STR_ERROR_MESSAGE_CAPTION_OTHER_COMPANY, Company::Get((CompanyID)this->window_number)->index);

			default:
				return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_BC_FACE: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				DrawCompanyManagerFace(c->face, c->colour, r, c->livery[LiveryScheme::Default].custom1);
				break;
			}

			case WID_BC_QUESTION: {
				const Company *c = Company::Get((CompanyID)this->window_number);
				DrawStringMultiLine(r, GetString(this->hostile_takeover ? STR_BUY_COMPANY_HOSTILE_TAKEOVER : STR_BUY_COMPANY_MESSAGE, c->index, this->company_value), TextColour::FromString, {AlignmentH::Centre, AlignmentV::Middle});
				break;
			}
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_BC_NO:
				this->Close();
				break;

			case WID_BC_YES:
				Command<Commands::BuyCompany>::Post(STR_ERROR_CAN_T_BUY_COMPANY, (CompanyID)this->window_number, this->hostile_takeover);
				break;
		}
	}

	/**
	 * Check on a regular interval if the company value has changed.
	 */
	void OnHundredthTick() override
	{
		/* Value can't change when in bankruptcy. */
		if (!this->hostile_takeover) return;

		const Company *c = Company::Get((CompanyID)this->window_number);
		auto new_value = CalculateHostileTakeoverValue(c);
		if (new_value != this->company_value) {
			this->company_value = new_value;
			this->ReInit();
		}
	}

private:
	bool hostile_takeover = false; ///< Whether the window is showing a hostile takeover.
	Money company_value{}; ///< The value of the company for which the user can buy it.
};

static constexpr std::initializer_list<NWidgetPart> _nested_buy_company_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::LightBlue),
		NWidget(WWT_CAPTION, Colours::LightBlue, WID_BC_CAPTION),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::LightBlue),
		NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_wide, 0), SetPadding(WidgetDimensions::unscaled.modalpopup),
			NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_BC_FACE), SetFill(0, 1),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_BC_QUESTION), SetMinimalSize(240, 0), SetFill(1, 1),
			EndContainer(),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize), SetPIP(100, WidgetDimensions::unscaled.hsep_wide, 100),
				NWidget(WWT_TEXTBTN, Colours::LightBlue, WID_BC_NO), SetMinimalSize(60, 12), SetStringTip(STR_QUIT_NO), SetFill(1, 0),
				NWidget(WWT_TEXTBTN, Colours::LightBlue, WID_BC_YES), SetMinimalSize(60, 12), SetStringTip(STR_QUIT_YES), SetFill(1, 0),
			EndContainer(),
		EndContainer(),
	EndContainer(),
};

/** Window definition for the window to buy a company. */
static WindowDesc _buy_company_desc(__FILE__, __LINE__,
	WindowPosition::Automatic, nullptr, 0, 0,
	WindowClass::BuyCompany, WindowClass::None,
	WindowDefaultFlag::Construction,
	_nested_buy_company_widgets
);

/**
 * Show the query to buy another company.
 * @param company The company to buy.
 * @param hostile_takeover Whether this is a hostile takeover.
 */
void ShowBuyCompanyDialog(CompanyID company, bool hostile_takeover)
{
	auto window = BringWindowToFrontById(WindowClass::BuyCompany, company);
	if (window == nullptr) {
		new BuyCompanyWindow(_buy_company_desc, company, hostile_takeover);
	}
}
