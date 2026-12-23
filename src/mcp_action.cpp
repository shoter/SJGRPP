/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_action.cpp Actions of the MCP server: testing and giving commands, and waiting for their results. */

#include "stdafx.h"
#include "mcp_action.h"
#include "mcp_tools_internal.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "openttd.h"
#include "settings_type.h"
#include "strings_func.h"
#include "network/network.h"
#include "network/network_func.h"
#include "network/network_internal.h"

#include "table/strings.h"

#include <optional>

#include "safeguards.h"

/** Time to wait for the server of a network game to execute a command. */
static constexpr std::chrono::seconds ACTION_TIMEOUT{30};

/** A command which was given and whose result is not known yet. */
struct WaitingCommand {
	Commands cmd;
	TileIndex tile;
	std::optional<CommandCost> result; ///< The result, once it is known.
};

/** The command an action waits for. There is only one: the next action has to wait until it is done. */
static std::optional<WaitingCommand> _waiting_command;

/**
 * A command of this player was executed.
 * Called for every one of them, so this only compares a value when no action is running.
 */
void McpOnOwnCommand(Commands cmd, TileIndex tile, const CommandCost &result)
{
	if (!_waiting_command.has_value() || _waiting_command->result.has_value()) return;
	if (_waiting_command->cmd == cmd && _waiting_command->tile == tile) _waiting_command->result = result;
}

/** Get why a command failed, in the words of the error window. */
static std::string FailureReason(CommandCost &result)
{
	std::string text = McpCleanText(result.GetEncodedMessage().empty() ? GetEncodedStringIfValid(result.GetErrorMessage()).GetDecodedString() : result.GetEncodedMessage().GetDecodedString());
	if (const std::string extra = McpCleanText(GetEncodedStringIfValid(result.GetExtraErrorMessage()).GetDecodedString()); !extra.empty()) text += (text.empty() ? "" : " ") + extra;
	if (text.empty()) return "The game refuses this without giving a reason; check the place and the other arguments";
	if (Company::IsValidID(result.GetErrorOwner())) text += fmt::format(" (company {})", result.GetErrorOwner().base());
	return text;
}

/** Test a command without executing it, like holding shift. */
static CommandCost TestStep(const McpActionStep &step)
{
	return DoCommandPInternal(step.cmd, step.tile, *step.payload, static_cast<StringID>(0), CommandCallback::None, 0, DCIF_TYPE_CHECKED | DCIF_NO_ESTIMATE, true);
}

/**
 * Find out what an action would cost, without doing it.
 * @param action The action.
 * @return Whether it is possible, and the cost or the reason why it is not.
 */
McpJson McpEstimateAction(const McpGameAction &action)
{
	AutoRestoreBackup cur_company(_current_company, _local_company);

	Money cost = 0;
	bool differs = false;
	for (const McpActionStep &step : action.steps) {
		CommandCost result = TestStep(step);
		if (result.Failed()) {
			if (step.optional) continue;
			return {{"possible", false}, {"reason", FailureReason(result)}};
		}
		cost += result.GetCost() * action.repeat;
		if (GetCommandFlags(step.cmd).Test(CommandFlag::NoTest)) differs = true;
	}

	const Money available = GetAvailableMoneyForCommand();
	McpJson json = {{"possible", true}, {"cost", McpMoney(cost)}, {"money", McpMoney(Company::Get(_local_company)->money)}, {"affordable", cost <= 0 || cost <= available}};
	if (differs) json["note"] = "The real cost can differ, because tiles of the area influence each other; tiles where it is not possible are left out";
	return json;
}

/** Gives the commands of an action, each after the one before it was executed. */
struct ActionJob final : McpToolJob {
	McpGameAction action;
	const CompanyID company = _local_company;           ///< Company the action is for.
	const bool networking = _networking;                ///< Whether the action was started in a network game.
	const ClientID client = _network_own_client_id;     ///< The client in that network game.
	size_t next = 0;                                    ///< Number of commands which are done.
	bool waiting = false;                               ///< #_waiting_command is a command of this action.
	std::chrono::steady_clock::time_point give_up{};    ///< Time at which to stop waiting for it.
	Money cost = 0;                                     ///< Cost of the commands which are done.
	std::vector<CommandCost> done;                      ///< Results of the commands which succeeded.
	uint rounds = 0;                                    ///< Number of repetitions which are complete.

	ActionJob(McpGameAction &&action) : action(std::move(action)) {}
	~ActionJob() override { if (this->waiting) _waiting_command.reset(); }

	/**
	 * End the action.
	 * @param error What went wrong, empty if nothing did.
	 * @throws McpToolError when nothing was done at all.
	 */
	void Finish(const std::string &error)
	{
		if (this->done.empty()) throw McpToolError{error};

		this->result = {{"done", error.empty()}};
		if (!error.empty()) this->result["error"] = error;
		if (this->action.repeat > 1) this->result["times_done"] = this->rounds;
		this->result["cost"] = McpMoney(this->cost);
		if (const Company *c = Company::GetIfValid(this->company); c != nullptr) this->result["money"] = McpMoney(c->money);
		if (this->action.describe) this->action.describe(this->result, this->done);
	}

	/** Take the result of a command. Returns the reason to stop, if there is one. */
	std::optional<std::string> TakeResult(CommandCost &result)
	{
		const McpActionStep &step = this->action.steps[this->next % this->action.steps.size()];
		if (result.Succeeded()) {
			this->cost += result.GetCost();
			this->done.push_back(result);
		} else if (!step.optional) {
			return FailureReason(result);
		}
		this->next++;
		this->rounds = static_cast<uint>(this->next / this->action.steps.size());
		return std::nullopt;
	}

	/** Give the next command. Returns the reason to stop, if there is one. */
	std::optional<std::string> GiveCommand()
	{
		const McpActionStep &step = this->action.steps[this->next % this->action.steps.size()];
		if (_pause_mode.Any() && !IsCommandAllowedWhilePaused(step.cmd)) return "The game is paused, and its settings do not allow this while it is";

		AutoRestoreBackup cur_company(_current_company, _local_company);
		CommandCost test = TestStep(step);
		if (test.Succeeded() && !GetCommandFlags(step.cmd).Test(CommandFlag::NoTest)) CheckCompanyHasMoney(test);
		if (test.Failed()) return this->TakeResult(test);

		_waiting_command = WaitingCommand{step.cmd, step.tile, std::nullopt};
		this->waiting = true;
		this->give_up = std::chrono::steady_clock::now() + ACTION_TIMEOUT;
		if (!DoCommandPImplementation(step.cmd, step.tile, *step.payload, static_cast<StringID>(0), CommandCallback::None, 0, DCIF_TYPE_CHECKED | DCIF_NO_ESTIMATE) &&
				!_waiting_command->result.has_value()) {
			_waiting_command->result = CMD_ERROR;
		}
		return std::nullopt;
	}

	bool Step(std::chrono::steady_clock::time_point) override
	{
		/* The result of a command is there at once in single player, else when the server has sent it back. */
		const size_t total = this->action.steps.size() * this->action.repeat;
		while (this->next < total) {
			std::optional<std::string> error;
			if (_local_company != this->company || !Company::IsValidID(_local_company) || _networking != this->networking || _network_own_client_id != this->client) {
				error = "The player changed the company or left the game";
			} else if (!this->waiting && !_settings_client.gui.mcp_server_build) {
				error = "The player does not allow this any more";
			} else if (!this->waiting) {
				if (_waiting_command.has_value()) return false; // Of another connection.
				error = this->GiveCommand();
			} else if (_waiting_command->result.has_value()) {
				CommandCost result = std::move(*_waiting_command->result);
				_waiting_command.reset();
				this->waiting = false;
				error = this->TakeResult(result);
			} else if (std::chrono::steady_clock::now() >= this->give_up) {
				error = "The server did not answer in time. It can still do this later, so check the state of the game before trying again";
			} else {
				return false;
			}

			if (error.has_value()) {
				this->Finish(*error);
				return true;
			}
		}
		this->Finish(this->done.empty() ? "Nothing was done" : "");
		return true;
	}
};

/**
 * Do an action.
 * @param action The action.
 * @return The work, which ends when the results of all commands are known.
 */
std::unique_ptr<McpToolJob> McpStartAction(McpGameAction &&action)
{
	return std::make_unique<ActionJob>(std::move(action));
}
