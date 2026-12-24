/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file network_disconnect.h Remembering why the connection to a server was lost or could not be made. */

#ifndef NETWORK_DISCONNECT_H
#define NETWORK_DISCONNECT_H

#include "network_internal.h"
#include "../company_type.h"
#include "../date_type.h"
#include "../strings_type.h"

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

/** Why and when a client lost the connection to a server, or could not join it. */
struct NetworkDisconnectInfo {
	uint32_t number = 0;                             ///< Number of the event since the game was started, from 1.
	std::chrono::system_clock::time_point time{};    ///< When it happened.
	std::string_view reason;                         ///< Short English name of the reason.
	std::string message;                             ///< What the game told the player.
	std::string detail;                              ///< More about it, such as the error of the operating system; can be empty.
	std::string server_address;                      ///< Address of the server.
	std::string server_name;                         ///< Name of the server, empty when it was not known yet.
	bool in_game = false;                            ///< Whether the client was in the game, and not still joining.
	NetworkJoinStatus join_status{};                 ///< How far joining had come, when not #in_game.
	CompanyID company = COMPANY_SPECTATOR;           ///< Company of the client, when #in_game.
	CalTime::Date date{};                            ///< Date in the game, when #in_game.
	std::optional<std::chrono::milliseconds> silence{}; ///< Time since the last packet of the server, when there was a connection.
	std::string_view last_packet{};                  ///< Type of the last packet of the server, when there was a connection.
	std::string log_file{};                          ///< Name of the log which was written about it, if any.
};

void NetworkRecordDisconnect(NetworkDisconnectInfo &&info);
const std::optional<NetworkDisconnectInfo> &NetworkGetLastDisconnect();
const std::optional<NetworkDisconnectInfo> &NetworkGetLastFailedJoin();
const NetworkDisconnectInfo *NetworkGetNewestDisconnect();

std::string_view GetNetworkErrorName(NetworkErrorCode error);
std::string_view GetNetworkJoinStatusName(NetworkJoinStatus status);

#endif /* NETWORK_DISCONNECT_H */
