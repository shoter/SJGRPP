/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard_widget.h Types related to the windows of copy and paste of railways. */

#ifndef WIDGETS_RAIL_CLIPBOARD_WIDGET_H
#define WIDGETS_RAIL_CLIPBOARD_WIDGET_H

/** Widgets of the status line of copy and paste of railways. */
enum RailClipStatusWidgets : WidgetID {
	WID_RCST_TEXT, ///< The message or the progress of a paste.
};

/** Widgets of the quick slots window. */
enum RailClipSlotsWidgets : WidgetID {
	WID_RCSL_LIST, ///< The nine slots.
	WID_RCSL_HINT, ///< The keys.
};

#endif /* WIDGETS_RAIL_CLIPBOARD_WIDGET_H */
