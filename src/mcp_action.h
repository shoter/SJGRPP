/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_action.h Actions of the MCP server: commands which AI assistants give for the company of the player. */

#ifndef MCP_ACTION_H
#define MCP_ACTION_H

#include "command_type.h"
#include "mcp_tools.h"

#include <functional>
#include <vector>

/** A command of an action. */
struct McpActionStep {
	Commands cmd;                        ///< The command.
	TileIndex tile;                      ///< Tile of the command.
	CommandPayloadBaseUniquePtr payload; ///< Payload of the command.
	bool optional;                       ///< The action goes on when this command fails.
};

/** What a tool does in the game: one or more commands, which are given one after the other. */
struct McpGameAction {
	std::vector<McpActionStep> steps; ///< The commands.
	uint repeat = 1;                  ///< How often all of them are given.

	/** Adds to the result what was made. Gets the results of all commands which succeeded; only called when there is one. */
	std::function<void(McpJson &, const std::vector<CommandCost> &)> describe;

	/**
	 * Add a command.
	 * @param tile Tile of the command.
	 * @param optional Whether the action goes on when this command fails.
	 * @param args Fields of the payload.
	 */
	template <Commands Tcmd, typename... Targs>
	void Add(TileIndex tile, bool optional, Targs... args)
	{
		using Payload = CmdPayload<Tcmd>;
		this->steps.push_back({Tcmd, tile, Payload::Make(std::move(args)...).Clone(), optional});
	}
};

McpJson McpEstimateAction(const McpGameAction &action);
std::unique_ptr<McpToolJob> McpStartAction(McpGameAction &&action);

void McpOnOwnCommand(Commands cmd, TileIndex tile, const CommandCost &result);

#endif /* MCP_ACTION_H */
