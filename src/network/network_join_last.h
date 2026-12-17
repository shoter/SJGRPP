/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file network_join_last.h Remembering the company password for the "Join Last" button of the main menu. */

#ifndef NETWORK_JOIN_LAST_H
#define NETWORK_JOIN_LAST_H

#include "../company_type.h"

#include <string>
#include <string_view>

/**
 * The last company password this client sent to the server.
 * The server does not say whether a password was right, it only lets the client into the company or not.
 * So the password is kept here until the client ends up in a company, and only then it is known to be good.
 */
struct SentCompanyPassword {
	CompanyID company = CompanyID::Invalid(); ///< The company the password was sent for.
	std::string password;                     ///< The password, as the player typed it.

	/**
	 * Note that a password was sent to the server.
	 * @param company The company the client asked to join.
	 * @param password The password sent along, empty when there was none.
	 */
	void Set(CompanyID company, std::string_view password)
	{
		this->company = company;
		this->password = password;
	}

	/**
	 * The client is now in a company: get the password that got it there, and forget it.
	 * @param company The company the client is in now.
	 * @return The password sent for this company, empty when none was sent for it.
	 */
	std::string TakeFor(CompanyID company)
	{
		std::string result;
		if (company == this->company) result = std::move(this->password);
		this->company = CompanyID::Invalid();
		this->password.clear();
		return result;
	}
};

#endif /* NETWORK_JOIN_LAST_H */
