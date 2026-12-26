/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools.h Tools of the MCP server: what AI assistants can ask about the game. */

#ifndef MCP_TOOLS_H
#define MCP_TOOLS_H

#include "mcp_protocol.h"

#include <chrono>
#include <memory>
#include <string>
#include <string_view>
#include <variant>

/** Error of a tool, sent to the client. */
struct McpToolError {
	std::string message;    ///< What is wrong, in words which help the assistant to correct the call.
	bool permanent = false; ///< Whether the call itself is wrong, so that no earlier step of a batch can make it possible.
};

/** Work of a tool which is spread over several frames, because it reads the whole map. */
struct McpToolJob {
	McpJson result; ///< The result, once #Step returned true.
	bool needs_game = true; ///< The work ends with an error when the game is closed or another one is loaded.

	virtual ~McpToolJob() = default;

	/**
	 * Continue the work.
	 * @param deadline Time at which to stop until the next call.
	 * @return Whether the work is finished.
	 */
	virtual bool Step(std::chrono::steady_clock::time_point deadline) = 0;
};

/** Result of a tool which makes a picture. */
struct McpToolImage {
	McpJson info;    ///< What it shows.
	std::string png; ///< The picture.
};

/** The result of a tool, or the work which is left to do for it. */
using McpToolResult = std::variant<McpJson, std::unique_ptr<McpToolJob>, McpToolImage>;

bool McpIsGameReadable();
void McpRunPendingOrders();
const McpJson &McpGetToolList();
bool McpHasTool(std::string_view name);
McpToolResult McpRunTool(std::string_view name, const nlohmann::json &arguments);

#endif /* MCP_TOOLS_H */
