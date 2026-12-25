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
#include "money_type.h"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

/** A command of an action. */
struct McpActionStep {
	Commands cmd;                        ///< The command.
	TileIndex tile;                      ///< Tile of the command.
	CommandPayloadBaseUniquePtr payload; ///< Payload of the command.
	bool optional;                       ///< The action goes on when this command fails.
	std::function<bool()> needed{};      ///< Whether the command still has to be given, checked just before; empty for always.
	std::string what{};                  ///< What the command is about, put before the reason when it fails.
	std::function<std::string()> explain{};      ///< Finds out exactly why the command is not possible; empty text if it cannot tell.
	std::function<void()> on_give{};             ///< Called just before the command is given.
	std::function<void(bool)> on_result{};       ///< Called with whether the command succeeded. Not called when the result never came.
};

/** What a tool does in the game: one or more commands, which are given one after the other. */
struct McpGameAction {
	std::vector<McpActionStep> steps; ///< The commands.
	uint repeat = 1;                  ///< How often all of them are given.
	bool all_or_nothing = false;      ///< All commands are tested before the first one is given. Undo what was done with #undo when one fails later.
	std::chrono::seconds retry_vehicle_in_way{0}; ///< How long to try a command again while a vehicle is in the way.

	/** Called when the action starts, for what is done without commands. Not used for estimates. */
	std::function<void()> begin;

	/**
	 * Called once after all commands were given, to add commands which need the results of the first ones, such as the id of
	 * what was made. Not used for estimates. Only for actions without repetitions.
	 */
	std::function<void(McpGameAction &, const std::vector<CommandCost> &)> then;

	/** Called when the action ends before all commands were given, with the results of those which succeeded, to clean up what is only needed on the way. */
	std::function<void(const std::vector<CommandCost> &)> clean_up;

	/**
	 * Gets the commands which undo what is there of the action, when a command failed after others were done. It is called
	 * again after they were given, until nothing is left or it is clear that the rest cannot be undone.
	 */
	std::function<std::vector<McpActionStep>()> undo;

	/** Cost of the commands which #then will add, for estimates. */
	Money estimate_extra = 0;

	/** Gets for estimates, also of batches, what the vehicles would be like. Only called when the action is possible; empty for nothing. */
	std::function<McpJson()> expect;

	/** Adds to an estimate what the test of the commands has found out. Only called when the action is possible. */
	std::function<void(McpJson &)> describe_estimate;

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

	/** Add a command whose payload is not a simple list of fields. */
	template <Commands Tcmd>
	void AddPayload(TileIndex tile, bool optional, const CmdPayload<Tcmd> &payload)
	{
		this->steps.push_back({Tcmd, tile, payload.Clone(), optional});
	}
};

std::string McpFailureText(CommandCost &result);
bool McpIsVehicleInTheWay(const CommandCost &result);
McpJson McpEstimateAction(const McpGameAction &action);
std::unique_ptr<McpToolJob> McpStartAction(McpGameAction &&action);

void McpOnOwnCommand(Commands cmd, TileIndex tile, const CommandPayloadBase &payload, const CommandCost &result);

#endif /* MCP_ACTION_H */
