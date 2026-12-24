/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file network_disconnect.cpp Test remembering why the connection to a server was lost. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../network/network_disconnect.h"

#include <set>

#include "../safeguards.h"

static void Record(std::string_view reason, bool in_game)
{
	NetworkDisconnectInfo info;
	info.reason = reason;
	info.in_game = in_game;
	NetworkRecordDisconnect(std::move(info));
}

TEST_CASE("NetworkRecordDisconnect - a failed join does not hide why the connection was lost")
{
	CHECK(NetworkGetNewestDisconnect() == nullptr);
	CHECK_FALSE(NetworkGetLastDisconnect().has_value());
	CHECK_FALSE(NetworkGetLastFailedJoin().has_value());

	Record("desync", true);
	REQUIRE(NetworkGetLastDisconnect().has_value());
	CHECK_FALSE(NetworkGetLastFailedJoin().has_value());
	const uint32_t first = NetworkGetNewestDisconnect()->number;
	CHECK(first != 0);

	Record("could not connect", false);
	CHECK(NetworkGetLastDisconnect()->reason == "desync");
	CHECK(NetworkGetLastFailedJoin()->reason == "could not connect");
	CHECK(NetworkGetNewestDisconnect()->reason == "could not connect");
	CHECK(NetworkGetNewestDisconnect()->number == first + 1);

	Record("kicked", true);
	CHECK(NetworkGetLastDisconnect()->reason == "kicked");
	CHECK(NetworkGetLastFailedJoin()->reason == "could not connect");
	CHECK(NetworkGetNewestDisconnect()->reason == "kicked");
	CHECK(NetworkGetLastDisconnect()->time >= NetworkGetLastFailedJoin()->time);
}

TEST_CASE("GetNetworkErrorName - every error has its own name")
{
	std::set<std::string_view> names;
	const uint last = to_underlying(NetworkErrorCode::NoAuthenticationMethodAvailable);
	for (uint i = 0; i <= last; i++) {
		CAPTURE(i);
		CHECK(names.insert(GetNetworkErrorName(static_cast<NetworkErrorCode>(i))).second);
	}
	/* A newer server can send errors which this version does not know. */
	CHECK(GetNetworkErrorName(static_cast<NetworkErrorCode>(last + 1)) == GetNetworkErrorName(NetworkErrorCode::General));
}

TEST_CASE("GetNetworkJoinStatusName - every step has its own name")
{
	std::set<std::string_view> names{"unknown"};
	for (uint i = 0; i < to_underlying(NetworkJoinStatus::End); i++) {
		CAPTURE(i);
		CHECK(names.insert(GetNetworkJoinStatusName(static_cast<NetworkJoinStatus>(i))).second);
	}
}
