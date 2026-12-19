/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file update_widget.h Types related to the update widgets. */

#ifndef WIDGETS_UPDATE_WIDGET_H
#define WIDGETS_UPDATE_WIDGET_H

/** Widgets of the #UpdateWindow class. */
enum UpdateWidgets : WidgetID {
	WID_UPD_CAPTION,       ///< Caption of the window.
	WID_UPD_TEXT,          ///< The question.
	WID_UPD_CHANGES,       ///< List of what changed.
	WID_UPD_SCROLLBAR_SEL, ///< Selection to hide the scrollbar of a list that fits.
	WID_UPD_SCROLLBAR,     ///< Scrollbar of the list.
	WID_UPD_SKIP,          ///< Do not offer this build again.
	WID_UPD_NO,            ///< Not now.
	WID_UPD_YES,           ///< Update.
};

#endif /* WIDGETS_UPDATE_WIDGET_H */
