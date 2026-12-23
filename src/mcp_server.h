/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file mcp_server.h MCP (Model Context Protocol) server, with which AI assistants can read the state of the running game, and play it if the player allows that.
 *
 * The server is off unless the player enables it in the settings (gui.mcp_server), and only listens on 127.0.0.1.
 * Tools only change the game when the player allows it (gui.mcp_server_build), and then only with commands, as a player does.
 * See docs/mcp_server.md.
 */

#ifndef MCP_SERVER_H
#define MCP_SERVER_H

#include "settings_type.h"

namespace McpServer {
	extern bool _running; ///< Whether there is something to do or to stop; do not modify directly.

	void Update();

	/** Handle the requests of clients. Has to be called regularly from the main loop, while the game state is not being changed. */
	inline void Poll()
	{
		if (!_settings_client.gui.mcp_server && !_running) [[likely]] return;
		Update();
	}
}

#endif /* MCP_SERVER_H */
