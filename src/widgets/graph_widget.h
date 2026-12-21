/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file graph_widget.h Types related to the graph widgets. */

#ifndef WIDGETS_GRAPH_WIDGET_H
#define WIDGETS_GRAPH_WIDGET_H

#include "../economy_type.h"
#include "../company_type.h"

/** Widgets of the #GraphLegendWindow class. */
enum GraphLegendWidgets : WidgetID {
	WID_GL_BACKGROUND,    ///< Background of the window.

	WID_GL_FIRST_COMPANY, ///< First company in the legend.
	WID_GL_LAST_COMPANY = WID_GL_FIRST_COMPANY + MAX_COMPANIES - 1, ///< Last company in the legend.
};

/** Widgets of the #BaseGraphWindow class and derived classes. */
enum GraphWidgets : WidgetID {
	WID_GRAPH_KEY_BUTTON, ///< Key button.
	WID_GRAPH_BACKGROUND, ///< Background of the window.
	WID_GRAPH_CAPTION,    ///< Caption.
	WID_GRAPH_GRAPH,      ///< Graph itself.
	WID_GRAPH_RESIZE,     ///< Resize button.
	WID_GRAPH_HEADER,     ///< Header.
	WID_GRAPH_FOOTER,     ///< Footer.
	WID_GRAPH_FOOTER_CUSTOM, ///< Footer (custom).

	WID_GRAPH_ENABLE_CARGOES,  ///< Enable cargoes button.
	WID_GRAPH_DISABLE_CARGOES, ///< Disable cargoes button.
	WID_GRAPH_MATRIX,          ///< Cargo list.
	WID_GRAPH_MATRIX_SCROLLBAR,///< Cargo list scrollbar.

	WID_GRAPH_RANGE_MATRIX, ///< Range list.
	WID_GRAPH_SCALE_MATRIX, ///< Horizontal axis scale list.

	WID_CPR_DAYS,            ///< Days in transit mode.
	WID_CPR_SPEED,           ///< Speed mode.

	WID_DCG_BY_COMPANY,      ///< By company button.
	WID_DCG_BY_CARGO,        ///< By cargo button.

	WID_PHG_DETAILED_PERFORMANCE, ///< Detailed performance.

	WID_GRAPH_REAL_TERMS,    ///< Toggle showing past amounts in today's money.

	WID_GG_OPERATING_PROFIT, ///< Growth of the operating profit button.
	WID_GG_INCOME,           ///< Growth of the income button.

	WID_CPR_CALCULATOR,      ///< Open the cargo payment calculator.
};

/** Widget of the #CargoPaymentCalculatorWindow class. */
enum CargoPaymentCalculatorWidgets : WidgetID {
	WID_CPC_CARGO,              ///< Dropdown of the cargo.
	WID_CPC_VEHICLE_TYPE,       ///< Dropdown of the vehicle type.
	WID_CPC_AMOUNT,             ///< Edit box of the amount of cargo.
	WID_CPC_DISTANCE,           ///< Edit box of the distance between the stations.
	WID_CPC_TRAVELLED,          ///< Edit box of the distance travelled by the vehicle.
	WID_CPC_SPEED,              ///< Edit box of the speed of the vehicle.
	WID_CPC_INCOME,             ///< The income of the delivery.

	WID_CPC_CARGO_LABEL,        ///< Label of the cargo.
	WID_CPC_VEHICLE_TYPE_LABEL, ///< Label of the vehicle type.
	WID_CPC_AMOUNT_LABEL,       ///< Label of the amount of cargo.
	WID_CPC_DISTANCE_LABEL,     ///< Label of the distance between the stations.
	WID_CPC_TRAVELLED_LABEL,    ///< Label of the distance travelled by the vehicle.
	WID_CPC_SPEED_LABEL,        ///< Label of the speed, with its unit.

	WID_CPC_SAME_DISTANCE,      ///< Checkbox: the distance travelled is the distance between the stations.
	WID_CPC_INCOME_PER_TILE,    ///< The income of the delivery per tile travelled.
	WID_CPC_RATE_SHARE,         ///< The share of the full payment rate the delivery is paid with.
};

/** Widget of the #PerformanceRatingDetailWindow class. */
enum PerformanceRatingDetailsWidgets : WidgetID {
	WID_PRD_SCORE_FIRST, ///< First entry in the score list.
	WID_PRD_SCORE_LAST = WID_PRD_SCORE_FIRST + to_underlying(ScoreID::End) - 1, ///< Last entry in the score list.

	WID_PRD_COMPANY_FIRST, ///< First company.
	WID_PRD_COMPANY_LAST  = WID_PRD_COMPANY_FIRST + MAX_COMPANIES - 1, ///< Last company.
};

/** Widget of the #ExcludingCargoBaseGraphWindow class. */
enum ExcludingCargoBaseGraphWindowWidgets : WidgetID {
	WID_ECBG_FOOTER = 0x80,   ///< Footer.
	WID_ECBG_ENABLE_CARGOES,  ///< Enable cargoes button.
	WID_ECBG_DISABLE_CARGOES, ///< Disable cargoes button.
	WID_ECBG_MATRIX,          ///< Cargo list.
	WID_ECBG_MATRIX_SCROLLBAR,///< Cargo list scrollbar.
	WID_ECBG_CARGO_FIRST,     ///< First cargo in the list.
};

#endif /* WIDGETS_GRAPH_WIDGET_H */
