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
#include "core/serialisation.hpp"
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

/** Time after which a command is forgotten whose result nobody waits for any more. */
static constexpr std::chrono::minutes ABANDONED_TIMEOUT{5};

/** What tells a command from the other ones of this player. */
struct CommandKey {
	Commands cmd;
	TileIndex tile;
	std::vector<uint8_t> payload; ///< The payload, as it is when the command is executed.

	CommandKey(Commands cmd, TileIndex tile, const CommandPayloadBase &payload) : cmd(cmd), tile(tile)
	{
		CommandPayloadBaseUniquePtr copy = payload.Clone();
		/* An empty id is filled in like this before the command is executed or sent, also by the client of a network game. */
		if (GetCommandFlags(cmd).Test(CommandFlag::ClientID)) SetPreCheckedCommandPayloadClientID(cmd, *copy, ClientID::Server);
		copy->SanitiseStrings({});
		copy->Serialise(BufferSerialisationRef(this->payload));
	}

	bool operator==(const CommandKey &) const = default;
};

/** A command which was given and whose result is not known yet. */
struct WaitingCommand {
	CommandKey key;
	std::optional<CommandCost> result; ///< The result, once it is known.
};

/** A command whose action ended before the server has sent it back. */
struct AbandonedCommand {
	CommandKey key;
	ClientID client;                                ///< The client which gave it.
	std::chrono::steady_clock::time_point given_up; ///< When the action ended.
};

/** The command an action waits for. There is only one: the next action has to wait until it is done. */
static std::optional<WaitingCommand> _waiting_command;

/** Commands which can still come back from the server, oldest first. Their results must not be taken for those of a new try. */
static std::vector<AbandonedCommand> _abandoned_commands;

/**
 * A command of this player was executed.
 * Called for every one of them, so this only compares two values when no action is running.
 */
void McpOnOwnCommand(Commands cmd, TileIndex tile, const CommandPayloadBase &payload, const CommandCost &result)
{
	const bool waiting = _waiting_command.has_value() && !_waiting_command->result.has_value();
	if (!waiting && _abandoned_commands.empty()) return;

	const CommandKey key(cmd, tile, payload);
	/* The server keeps the order of the commands, so an abandoned one comes back before the same command of a new try. */
	std::erase_if(_abandoned_commands, [oldest = std::chrono::steady_clock::now() - ABANDONED_TIMEOUT](const AbandonedCommand &c) {
		return !_networking || c.client != _network_own_client_id || c.given_up < oldest;
	});
	if (auto it = std::ranges::find(_abandoned_commands, key, &AbandonedCommand::key); it != _abandoned_commands.end()) {
		_abandoned_commands.erase(it);
		return;
	}
	if (waiting && _waiting_command->key == key) _waiting_command->result = result;
}

/** Get why a command failed, in the words of the error window. */
std::string McpFailureText(CommandCost &result)
{
	std::string text = McpCleanText(result.GetEncodedMessage().empty() ? GetEncodedStringIfValid(result.GetErrorMessage()).GetDecodedString() : result.GetEncodedMessage().GetDecodedString());
	if (const std::string extra = McpCleanText(GetEncodedStringIfValid(result.GetExtraErrorMessage()).GetDecodedString()); !extra.empty()) text += (text.empty() ? "" : " ") + extra;
	if (text.empty()) return "The game refuses this without giving a reason; check the place and the other arguments";
	if (Company::IsValidID(result.GetErrorOwner())) text += fmt::format(" (company {})", result.GetErrorOwner().base());
	return text;
}

/** Get why a command of an action failed, and where. */
static std::string FailureReason(const McpActionStep &step, CommandCost &result)
{
	if (step.explain) {
		if (std::string text = step.explain(); !text.empty()) return text;
	}
	return (step.what.empty() ? "" : step.what + ": ") + McpFailureText(result);
}

/** Test a command without executing it, like holding shift. */
static CommandCost TestStep(const McpActionStep &step)
{
	return DoCommandPInternal(step.cmd, step.tile, *step.payload, static_cast<StringID>(0), CommandCallback::None, 0, DCIF_TYPE_CHECKED | DCIF_NO_ESTIMATE, true);
}

/** Give a command. Returns whether it was executed or sent to the server. */
static bool SendStep(const McpActionStep &step)
{
	return DoCommandPImplementation(step.cmd, step.tile, *step.payload, static_cast<StringID>(0), CommandCallback::None, 0, DCIF_TYPE_CHECKED | DCIF_NO_ESTIMATE);
}

/** Whether a command failed because of a train or a road vehicle which will drive on. */
bool McpIsVehicleInTheWay(const CommandCost &result)
{
	const StringID error = result.GetErrorMessage();
	return result.Failed() && (error == STR_ERROR_ROAD_VEHICLE_IN_THE_WAY || error == STR_ERROR_TRAIN_IN_THE_WAY);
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
		if (step.needed && !step.needed()) continue;
		CommandCost result = TestStep(step);
		if (result.Failed()) {
			if (step.optional) continue;
			McpJson json = {{"possible", false}, {"reason", FailureReason(step, result)}};
			if (action.retry_vehicle_in_way.count() != 0 && McpIsVehicleInTheWay(result)) json["note"] = "Only a vehicle is in the way now; the tool waits until it has driven on";
			return json;
		}
		cost += result.GetCost() * action.repeat;
		if (GetCommandFlags(step.cmd).Test(CommandFlag::NoTest)) differs = true;
	}

	cost += action.estimate_extra;

	const Money available = GetAvailableMoneyForCommand();
	McpJson json = {{"possible", true}, {"cost", McpMoney(cost)}, {"money", McpMoney(Company::Get(_local_company)->money)}, {"affordable", cost <= 0 || cost <= available}};
	if (differs) json["note"] = "The real cost can differ, because the parts of the action influence each other; in an area, tiles where it is not possible are left out";
	if (action.expect) {
		if (McpJson expected = action.expect(); !expected.is_null()) json["expected"] = std::move(expected);
	}
	if (action.describe_estimate) action.describe_estimate(json);
	return json;
}

/** How long to try to undo an action when something is in the way. */
static constexpr std::chrono::seconds UNDO_TIME{15};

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
	uint not_needed = 0;                                ///< Number of commands which did not have to be given.
	uint rounds = 0;                                    ///< Number of repetitions which are complete.
	bool started = false;                               ///< Whether #McpGameAction::begin was called.
	bool tested = false;                                ///< Whether all commands were tested, if that is needed.
	std::optional<std::chrono::steady_clock::time_point> retry_until{}; ///< Until when to try again because a vehicle is in the way.
	std::optional<std::string> undo_because{};          ///< Why what was done is being undone now, if it is.
	std::chrono::steady_clock::time_point undo_until{}; ///< Until when to try that.
	Money undo_cost = 0;                                ///< Cost of undoing.
	bool undo_progress = false;                         ///< Whether one of the current commands which undo something succeeded.
	bool undo_blocked = false;                          ///< Whether a vehicle was in the way of one of them.

	ActionJob(McpGameAction &&action) : action(std::move(action)) {}

	~ActionJob() override
	{
		this->CleanUp();
		this->Abandon();
		/* Nobody waits for the result any more, so this cannot be checked or tried again. */
		if (!this->action.undo || !McpIsGameReadable() || !this->IsSamePlayer()) return;
		AutoRestoreBackup cur_company(_current_company, _local_company);
		for (const McpActionStep &step : this->action.undo()) SendStep(step);
	}

	/** Stop waiting for the result of a command. */
	void Abandon()
	{
		if (!std::exchange(this->waiting, false)) return;
		if (_networking && !_waiting_command->result.has_value()) {
			_abandoned_commands.push_back({std::move(_waiting_command->key), this->client, std::chrono::steady_clock::now()});
		}
		_waiting_command.reset();
	}

	/** Take the commands which undo what is still there of the action. Returns whether there are any. */
	bool TakeUndoSteps()
	{
		this->action.steps = this->action.undo();
		this->next = 0;
		this->undo_progress = this->undo_blocked = false;
		return !this->action.steps.empty();
	}

	/** Begin to undo what was done, because of an error. Returns whether there is something to undo. */
	bool StartUndo(const std::string &error)
	{
		if (this->undo_because.has_value() || !this->action.undo || !this->IsSamePlayer()) return false;
		this->Abandon();
		if (!this->TakeUndoSteps()) return false;
		this->undo_because = error;
		this->retry_until.reset();
		this->undo_until = std::chrono::steady_clock::now() + UNDO_TIME;
		return true;
	}

	/** Clean up, if that is still needed. */
	void CleanUp()
	{
		auto clean_up = std::exchange(this->action.clean_up, nullptr);
		if (!clean_up || !McpIsGameReadable() || !this->IsSamePlayer()) return;
		AutoRestoreBackup cur_company(_current_company, _local_company);
		clean_up(this->done);
	}

	/** Whether the player still has the company for which the action was started. */
	bool IsSamePlayer() const
	{
		return _local_company == this->company && Company::IsValidID(_local_company) && _networking == this->networking && _network_own_client_id == this->client;
	}

	/**
	 * End the action.
	 * @param error What went wrong, empty if nothing did.
	 * @throws McpToolError when nothing was done at all.
	 */
	void Finish(const std::string &error)
	{
		if (error.empty()) {
			this->action.clean_up = nullptr;
		} else {
			this->CleanUp();
		}
		const auto undo = std::exchange(this->action.undo, nullptr);
		if (this->done.empty() && this->undo_cost == 0 && (!error.empty() || (this->not_needed == 0 && !this->action.begin))) throw McpToolError{error.empty() ? "Nothing was done" : error};

		this->result = {{"done", error.empty()}};
		if (!error.empty()) this->result["error"] = error;
		if (this->action.repeat > 1) this->result["times_done"] = this->rounds;
		this->result["cost"] = McpMoney(this->cost + this->undo_cost);
		if (undo && !error.empty()) {
			this->result["charged_for_building"] = McpMoney(this->cost);
			this->result["charged_for_removal"] = McpMoney(this->undo_cost);
			this->result["net_total"] = this->result["cost"];
		}
		if (const Company *c = Company::GetIfValid(this->company); c != nullptr) this->result["money"] = McpMoney(c->money);
		if (this->action.describe) this->action.describe(this->result, this->done);
	}

	/** Whether to try again in the next frame, because a vehicle is in the way. */
	bool TryAgain(const CommandCost &result)
	{
		if (this->action.retry_vehicle_in_way.count() == 0 || !McpIsVehicleInTheWay(result)) return false;
		const auto now = std::chrono::steady_clock::now();
		if (!this->retry_until.has_value()) this->retry_until = now + this->action.retry_vehicle_in_way;
		return now < *this->retry_until;
	}

	/** Test all commands before the first one is given. Returns the reason to stop, if there is one. */
	std::optional<std::string> TestAll()
	{
		AutoRestoreBackup cur_company(_current_company, _local_company);
		CommandCost total(ExpensesType::Construction);
		for (const McpActionStep &step : this->action.steps) {
			if (step.needed && !step.needed()) continue;
			CommandCost result = TestStep(step);
			if (result.Failed()) {
				if (step.optional || this->TryAgain(result)) {
					if (step.optional) continue;
					return std::nullopt;
				}
				return FailureReason(step, result);
			}
			total.AddCost(result.GetCost());
		}
		this->tested = true;
		this->retry_until.reset();
		if (!CheckCompanyHasMoney(total)) return FailureReason({}, total);
		return std::nullopt;
	}

	/** Take the result of a command. Returns the reason to stop, if there is one. */
	std::optional<std::string> TakeResult(CommandCost &result)
	{
		const McpActionStep &step = this->action.steps[this->next % this->action.steps.size()];
		if (this->undo_because.has_value()) {
			if (result.Succeeded()) {
				this->undo_cost += result.GetCost();
				this->undo_progress = true;
			} else if (McpIsVehicleInTheWay(result)) {
				this->undo_blocked = true;
			}
			this->next++;
			return std::nullopt;
		}
		if (result.Succeeded()) {
			this->cost += result.GetCost();
			this->done.push_back(result);
			this->retry_until.reset();
		} else if (this->TryAgain(result)) {
			return std::nullopt;
		} else if (!step.optional) {
			return FailureReason(step, result);
		}
		this->next++;
		this->rounds = static_cast<uint>(this->next / this->action.steps.size());
		return std::nullopt;
	}

	/** Give the next command. Returns the reason to stop, if there is one. */
	std::optional<std::string> GiveCommand()
	{
		const McpActionStep &step = this->action.steps[this->next % this->action.steps.size()];
		if (step.needed && !step.needed()) {
			this->not_needed++;
			this->next++;
			return std::nullopt;
		}
		if (_pause_mode.Any() && !IsCommandAllowedWhilePaused(step.cmd)) return "The game is paused, and its settings do not allow this while it is";

		AutoRestoreBackup cur_company(_current_company, _local_company);
		CommandCost test = TestStep(step);
		if (test.Succeeded() && !GetCommandFlags(step.cmd).Test(CommandFlag::NoTest)) CheckCompanyHasMoney(test);
		if (test.Failed()) return this->TakeResult(test);

		_waiting_command = WaitingCommand{CommandKey(step.cmd, step.tile, *step.payload), std::nullopt};
		this->waiting = true;
		if (step.on_give) step.on_give();
		this->give_up = std::chrono::steady_clock::now() + ACTION_TIMEOUT;
		if (!SendStep(step) && !_waiting_command->result.has_value()) _waiting_command->result = CMD_ERROR;
		return std::nullopt;
	}

	bool Step(std::chrono::steady_clock::time_point) override
	{
		if (!std::exchange(this->started, true) && this->action.begin) this->action.begin();

		/* The result of a command is there at once in single player, else when the server has sent it back. */
		for (;;) {
			if (this->undo_because.has_value() && this->next >= this->action.steps.size()) {
				const bool progress = this->undo_progress, blocked = this->undo_blocked;
				if (!this->TakeUndoSteps() || (!progress && !blocked) || std::chrono::steady_clock::now() >= this->undo_until) {
					this->Finish(*this->undo_because);
					return true;
				}
				return false;
			}
			if (this->next >= this->action.steps.size() * this->action.repeat) {
				if (!this->action.then) break;
				std::exchange(this->action.then, nullptr)(this->action, this->done);
				continue;
			}
			std::optional<std::string> error;
			if (!this->IsSamePlayer()) {
				error = "The player changed the company or left the game";
			} else if (!this->waiting && !this->undo_because.has_value() && !_settings_client.gui.mcp_server_build) {
				error = "The player does not allow this any more";
			} else if (!this->waiting) {
				if (_waiting_command.has_value()) return false; // Of another connection.
				if (this->action.all_or_nothing && !this->tested && !this->undo_because.has_value()) {
					error = this->TestAll();
				} else {
					error = this->GiveCommand();
				}
				if (!error.has_value() && this->retry_until.has_value()) return false;
			} else if (_waiting_command->result.has_value()) {
				CommandCost result = std::move(*_waiting_command->result);
				_waiting_command.reset();
				this->waiting = false;
				if (const McpActionStep &step = this->action.steps[this->next % this->action.steps.size()]; step.on_result) step.on_result(result.Succeeded());
				error = this->TakeResult(result);
			} else if (std::chrono::steady_clock::now() >= this->give_up) {
				error = "The server did not answer in time. It can still do this later, so check the state of the game before trying again";
			} else {
				return false;
			}

			if (error.has_value()) {
				if (this->StartUndo(*error)) continue;
				this->Finish(this->undo_because.value_or(*error));
				return true;
			}
		}
		this->Finish({});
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
