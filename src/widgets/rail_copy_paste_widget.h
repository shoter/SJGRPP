/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste_widget.h Types related to the rail copy and paste windows. */

#ifndef WIDGETS_RAIL_COPY_PASTE_WIDGET_H
#define WIDGETS_RAIL_COPY_PASTE_WIDGET_H

/** Widgets of the rail duplicator window. */
enum RailCopyPasteWidgets : WidgetID {
	WID_RCP_CAPTION,   ///< Caption, which changes its mind every few seconds.
	WID_RCP_LAW,       ///< The law about the order of the controls.
	WID_RCP_COPY,      ///< YOINK: copy an area.
	WID_RCP_PASTE,     ///< PLOP!: paste the clipboard.
	WID_RCP_COSMOS,    ///< Open the presets window.
	WID_RCP_STOP,      ///< Stop the paste in progress.
	WID_RCP_FORGET,    ///< Clear the clipboard.
	WID_RCP_POLAROID,  ///< Picture of the clipboard.
	WID_RCP_FORTUNE,   ///< Fortune cookie.
	WID_RCP_INVENTORY, ///< Counts of the clipboard.
	WID_RCP_REPORT,    ///< What happened last.
};

/** Widgets of the paste progress window. */
enum RailPasteDerbyWidgets : WidgetID {
	WID_RPD_CAPTION,    ///< Caption.
	WID_RPD_RACETRACK,  ///< The lanes with the horses.
	WID_RPD_COMMENTARY, ///< Commentary and counters.
	WID_RPD_STOP,       ///< Stop the race, or close the window when it is over.
};

/** Widgets of the presets window. */
enum RailPresetCosmosWidgets : WidgetID {
	WID_RPC_CAPTION,      ///< Caption.
	WID_RPC_LAUNCH_INNER, ///< Save the clipboard as a preset of this game.
	WID_RPC_LAUNCH_OUTER, ///< Save the clipboard as a preset of every game.
	WID_RPC_SPACE,        ///< The solar system of presets.
	WID_RPC_SWALLOW,      ///< Load the selected preset.
	WID_RPC_SUPERNOVA,    ///< Delete the selected preset.
	WID_RPC_STATUS,       ///< The selected preset.
};

#endif /* WIDGETS_RAIL_COPY_PASTE_WIDGET_H */
