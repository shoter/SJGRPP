/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file network_join_last.cpp Test which company password "Join Last" remembers. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../network/network_join_last.h"

#include "../safeguards.h"

TEST_CASE("SentCompanyPassword - the password that got the client into the company is remembered")
{
	SentCompanyPassword sent;
	sent.Set(CompanyID{3}, "secret");
	CHECK(sent.TakeFor(CompanyID{3}) == "secret");
}

TEST_CASE("SentCompanyPassword - no password is remembered when none was sent")
{
	SentCompanyPassword sent;
	CHECK(sent.TakeFor(CompanyID{0}) == "");

	sent.Set(CompanyID{0}, "");
	CHECK(sent.TakeFor(CompanyID{0}) == "");
}

TEST_CASE("SentCompanyPassword - a password sent for another company is not remembered")
{
	SentCompanyPassword sent;
	/* A wrong password for company 3 leaves the client where it is; then it founds company 5. */
	sent.Set(CompanyID{3}, "wrong");
	CHECK(sent.TakeFor(CompanyID{5}) == "");
	/* And it is not kept for a later move to company 3 either. */
	CHECK(sent.TakeFor(CompanyID{3}) == "");
}

TEST_CASE("SentCompanyPassword - only the last password sent counts")
{
	SentCompanyPassword sent;
	sent.Set(CompanyID{3}, "first");
	sent.Set(CompanyID{3}, "second");
	CHECK(sent.TakeFor(CompanyID{3}) == "second");
	/* Taken once, it is gone. */
	CHECK(sent.TakeFor(CompanyID{3}) == "");
}

TEST_CASE("SentCompanyPassword - becoming a spectator forgets the password")
{
	SentCompanyPassword sent;
	sent.Set(CompanyID{3}, "secret");
	CHECK(sent.TakeFor(COMPANY_SPECTATOR) == "");
	CHECK(sent.TakeFor(CompanyID{3}) == "");
}
