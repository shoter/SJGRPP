/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file subsidy_widget.h Types related to the subsidy widgets. */

#ifndef WIDGETS_SUBSIDY_WIDGET_H
#define WIDGETS_SUBSIDY_WIDGET_H

/** Widgets of the #SubsidyListWindow class. */
enum SubsidyListWidgets : WidgetID {
	/* Name starts with SU instead of S, because of collision with SaveLoadWidgets. */
	WID_SUL_PANEL,     ///< Main panel of window.
	WID_SUL_SCROLLBAR, ///< Scrollbar of panel.
	WID_SUL_SEL_OWN_SECTORS, ///< Selection that hides the row of the sector filter in games without sectors.
	WID_SUL_OWN_SECTORS, ///< Show only the subsidies in the sectors of the company.
};

#endif /* WIDGETS_SUBSIDY_WIDGET_H */
