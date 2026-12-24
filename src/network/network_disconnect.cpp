/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file network_disconnect.cpp Remembering why the connection to a server was lost or could not be made. */

#include "../stdafx.h"
#include "network_disconnect.h"

#include "../safeguards.h"

static std::optional<NetworkDisconnectInfo> _last_disconnect;  ///< The last time the client was thrown out of a game.
static std::optional<NetworkDisconnectInfo> _last_failed_join; ///< The last time a server could not be joined.
static uint32_t _disconnect_count = 0;                         ///< Number of events since the game was started.

/**
 * Remember that the connection to a server was lost or could not be made.
 * Failed joins are kept apart, so that trying to join again does not hide why the connection was lost.
 * @param info What happened; the number and the time are filled in here.
 */
void NetworkRecordDisconnect(NetworkDisconnectInfo &&info)
{
	info.number = ++_disconnect_count;
	info.time = std::chrono::system_clock::now();
	std::optional<NetworkDisconnectInfo> &slot = info.in_game ? _last_disconnect : _last_failed_join;
	slot = std::move(info);
}

/** Get why the client was thrown out of a game the last time since the game was started, if it was. */
const std::optional<NetworkDisconnectInfo> &NetworkGetLastDisconnect()
{
	return _last_disconnect;
}

/** Get why a server could not be joined the last time since the game was started, if that happened. */
const std::optional<NetworkDisconnectInfo> &NetworkGetLastFailedJoin()
{
	return _last_failed_join;
}

/** Get the newer one of the last disconnect and the last failed join, nullptr if there is none. */
const NetworkDisconnectInfo *NetworkGetNewestDisconnect()
{
	const NetworkDisconnectInfo *newest = nullptr;
	for (const auto *slot : {&_last_disconnect, &_last_failed_join}) {
		if (slot->has_value() && (newest == nullptr || (*slot)->number > newest->number)) newest = &**slot;
	}
	return newest;
}

/**
 * Get a short English name of an error which a server sent.
 * This is more exact than the message for the player, which is the same for several errors.
 * @param error The error, any value.
 * @return The name.
 */
std::string_view GetNetworkErrorName(NetworkErrorCode error)
{
	switch (error) {
		case NetworkErrorCode::Desync: return "desync";
		case NetworkErrorCode::SavegameFailed: return "map could not be loaded";
		case NetworkErrorCode::ConnectionLost: return "connection lost";
		case NetworkErrorCode::IllegalPacket: return "invalid packet";
		case NetworkErrorCode::NewGRFMismatch: return "NewGRF mismatch";
		case NetworkErrorCode::NotAuthorized: return "not authorized";
		case NetworkErrorCode::NotExpected: return "unexpected packet";
		case NetworkErrorCode::WrongRevision: return "different game version";
		case NetworkErrorCode::NameInUse: return "name in use";
		case NetworkErrorCode::WrongPassword: return "wrong password";
		case NetworkErrorCode::CompanyMismatch: return "wrong company in a command";
		case NetworkErrorCode::Kicked: return "kicked";
		case NetworkErrorCode::Cheater: return "cheating suspected";
		case NetworkErrorCode::ServerFull: return "server full";
		case NetworkErrorCode::TooManyCommands: return "too many commands";
		case NetworkErrorCode::TimeoutPassword: return "password not given in time";
		case NetworkErrorCode::TimeoutComputer: return "computer too slow";
		case NetworkErrorCode::TimeoutMap: return "map download too slow";
		case NetworkErrorCode::TimeoutJoin: return "joining too slow";
		case NetworkErrorCode::InvalidClientName: return "invalid player name";
		case NetworkErrorCode::NotOnAllowList: return "not on the allow list";
		case NetworkErrorCode::NoAuthenticationMethodAvailable: return "no common way to authenticate";
		case NetworkErrorCode::General:
		default: return "unknown error of the server";
	}
}

/** Get a short English name of a step of joining a server. */
std::string_view GetNetworkJoinStatusName(NetworkJoinStatus status)
{
	switch (status) {
		case NetworkJoinStatus::Connecting: return "connecting";
		case NetworkJoinStatus::Authorizing: return "authorizing";
		case NetworkJoinStatus::Waiting: return "waiting for other players who join";
		case NetworkJoinStatus::Downloading: return "downloading the map";
		case NetworkJoinStatus::Processing: return "loading the map";
		case NetworkJoinStatus::Registering: return "creating a company";
		default: return "unknown";
	}
}
