/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_network.cpp Tools of the MCP server about the connection to a multiplayer server: why it was lost, and joining again. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "company_base.h"
#include "company_func.h"
#include "core/format.hpp"
#include "openttd.h"
#include "progress.h"
#include "settings_type.h"
#include "string_func.h"
#include "window_func.h"
#include "network/network.h"
#include "network/network_client.h"
#include "network/network_disconnect.h"
#include "network/network_func.h"

#include "safeguards.h"

static constexpr int64_t DEFAULT_JOIN_SECONDS = 50; ///< Many clients give up after a minute.
static constexpr int64_t MAX_JOIN_SECONDS = 300;
static constexpr std::chrono::seconds COMPANY_TIMEOUT{5}; ///< How long the server may take to move the player to their company; it does not answer when it refuses.

/** Whether the player is on a server of somebody else, and not only joining it. */
static bool IsInServerGame()
{
	return _networking && !_network_server && McpIsGameReadable();
}

/** Whether the game is joining a server. */
static bool IsJoining()
{
	return _game_mode == GameMode::Menu && ((_networking && !_network_server) || FindWindowById(WindowClass::NetworkStatus, NetworkStatusWindowNumber::Join) != nullptr);
}

/* ---- Why the connection was lost ---- */

/** Describe why a connection was lost or could not be made. */
static McpJson DisconnectToJson(const std::optional<NetworkDisconnectInfo> &info)
{
	if (!info.has_value()) return nullptr;

	const auto ago = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now() - info->time);
	McpJson json = {
		{"reason", info->reason},
		{"message", McpCleanText(info->message)},
		{"seconds_ago", std::max<int64_t>(ago.count(), 0)},
		{"unix_time", std::chrono::duration_cast<std::chrono::seconds>(info->time.time_since_epoch()).count()},
		{"server_address", McpCleanText(info->server_address)},
	};
	if (!info->detail.empty()) json["detail"] = McpCleanText(info->detail);
	if (!info->server_name.empty()) json["server_name"] = McpCleanText(info->server_name);
	if (info->in_game) {
		json["date"] = McpDate(info->date);
		json["company_id"] = info->company < MAX_COMPANIES ? McpJson(info->company.base()) : McpJson(nullptr);
	} else {
		json["while"] = GetNetworkJoinStatusName(info->join_status);
	}
	if (info->silence.has_value()) json["seconds_since_last_packet"] = info->silence->count() / 100 / 10.0;
	if (!info->last_packet.empty()) json["last_packet"] = info->last_packet;
	if (!info->log_file.empty()) json["log_file"] = info->log_file;
	return json;
}

static McpToolResult GetLastDisconnect(const McpArgs &)
{
	std::string_view state = "not connected";
	if (IsJoining()) {
		state = "joining";
	} else if (_networking) {
		state = _network_server ? "hosting" : "connected";
	}
	return McpJson{
		{"connection", state},
		{"last_disconnect", DisconnectToJson(NetworkGetLastDisconnect())},
		{"last_failed_join", DisconnectToJson(NetworkGetLastFailedJoin())},
	};
}

/* ---- Joining again ---- */

/** Joins the last server and waits until the player is in their company. */
struct JoinLastJob final : McpToolJob {
	using Clock = std::chrono::steady_clock;

	const Clock::time_point started = Clock::now();
	const std::chrono::seconds timeout;
	const uint32_t last_problem;                ///< Number of the newest problem before joining.
	CompanyID company = COMPANY_SPECTATOR;      ///< The company of the player at their last visit.
	std::optional<Clock::time_point> arrived{}; ///< When the player was in the game and the company was asked for.
	bool already_connected = false;             ///< The player was on the server before.

	static uint32_t NewestProblem()
	{
		const NetworkDisconnectInfo *info = NetworkGetNewestDisconnect();
		return info == nullptr ? 0 : info->number;
	}

	JoinLastJob(const McpArgs &args) : timeout(args.Int("timeout_seconds", DEFAULT_JOIN_SECONDS)), last_problem(NewestProblem())
	{
		this->needs_game = false;

		if (!_settings_client.gui.mcp_server_build) {
			throw McpToolError{"The player does not allow assistants to act. They can turn it on in the game: Game options > Advanced > Network > Let AI assistants build and spend money. Or they can click Join Last in the main menu"};
		}
		if (IsInServerGame()) {
			this->already_connected = true;
			return;
		}

		if (!IsJoining()) {
			if (HasModalProgress() || _switch_mode != SwitchMode::None) throw McpToolError{"The game is busy starting, closing or loading a game, try again"};
			if (_game_mode != GameMode::Menu) throw McpToolError{"Another game is open, and joining a server would close it without saving. The player has to go to the main menu first"};
			if (!_network_available) throw McpToolError{"The network is not available"};
			if (_settings_client.network.last_joined.empty()) throw McpToolError{"The player has not joined a server yet, so there is none to go back to"};
			if (!NetworkClientJoinLastGame()) throw McpToolError{"Joining could not be started. The player has to set a valid player name in the multiplayer window"};
		}
		this->company = CompanyID{_settings_client.network.last_joined_company};
	}

	/** Describe how it ended. */
	void Finish(std::string_view state, std::string_view note = {})
	{
		this->result = {{"state", state}, {"server_address", McpCleanText(_settings_client.network.last_joined)}};
		if (IsInServerGame()) {
			this->result["server_name"] = McpCleanText(_network_server_name);
			const Company *c = Company::GetIfValid(_local_company);
			this->result["own_company"] = c == nullptr ? McpJson(nullptr) : McpJson{{"id", c->index.base()}, {"name", McpCompanyName(c->index)}};
		} else {
			this->result["while"] = GetNetworkJoinStatusName(_network_join_status);
		}
		if (!note.empty()) this->result["note"] = note;
	}

	bool Step(Clock::time_point) override
	{
		if (this->already_connected) {
			this->Finish("already connected");
			return true;
		}

		if (const NetworkDisconnectInfo *info = NetworkGetNewestDisconnect(); info != nullptr && info->number != this->last_problem) {
			throw McpToolError{fmt::format("Joining {} failed: {} ({}{}{}). get_last_disconnect tells more", McpCleanText(info->server_address), McpCleanText(info->message),
					info->reason, info->detail.empty() ? "" : ": ", McpCleanText(info->detail))};
		}

		if (IsInServerGame()) {
			/* The game first joins as spectator, and asks for the company once it has caught up with the server. */
			if (!_network_join.rejoin_last_company) {
				if (!this->arrived.has_value()) this->arrived = Clock::now();
				if (this->company >= MAX_COMPANIES || _local_company == this->company) {
					this->Finish("joined");
					return true;
				}
				if (!Company::IsValidHumanID(this->company)) {
					this->Finish("joined", "The company of the player does not exist any more, so they are a spectator");
					return true;
				}
				if (Clock::now() - *this->arrived >= COMPANY_TIMEOUT) {
					this->Finish("joined", "The server did not let the player into their company, probably because its password was changed. They are a spectator");
					return true;
				}
			}
		} else if (!IsJoining() && !HasModalProgress() && _switch_mode == SwitchMode::None) {
			throw McpToolError{"Joining was cancelled in the game"};
		} else if (_networking && FindWindowByClass(WindowClass::QueryString) != nullptr) {
			this->Finish("password needed", "The server asks for a password which the game does not know. The player has to type it in the game");
			return true;
		}

		if (Clock::now() - this->started >= this->timeout) {
			this->Finish("joining", "Joining goes on. Call join_last_game again to wait for the end of it");
			return true;
		}
		return false;
	}
};

static McpToolResult JoinLastGame(const McpArgs &args)
{
	return std::make_unique<JoinLastJob>(args);
}

/* ---- List of tools ---- */

void McpAddNetworkTools(std::vector<McpToolDef> &tools)
{
	tools.push_back({"get_last_disconnect", "Why the connection was lost",
			"Find out why the player lost the connection to a multiplayer server: the reason, the message of the game, details such as the error of the network or the text of a kick, when it was and how long the server had been silent. last_disconnect is the last time the player was thrown out of a game, last_failed_join the last time a server could not be joined. Both are null if it did not happen since the game was started; when the player left on their own, that is not listed. Also works in the main menu.",
			{}, GetLastDisconnect, false});

	McpToolDef join{"join_last_game", "Join the last server again",
			"Go back to the multiplayer server where the player was last, and to their company there, after the connection was lost. Uses the passwords the game remembers. Only from the main menu, so that no other game is closed. Waits until the player is in the game; when it fails, the error tells why. Look at get_last_disconnect first: after a kick or a ban, or when the player left on their own, ask the player before joining again.",
			{
				{"timeout_seconds", McpParamType::Integer, fmt::format("Longest time to wait in real seconds, {} by default. Joining goes on after that", DEFAULT_JOIN_SECONDS), false, {}, 1, MAX_JOIN_SECONDS},
			}, JoinLastGame, false};
	join.read_only = false;
	tools.push_back(std::move(join));
}
