/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file update_win.cpp Starting the updater program on Windows. */

#include "../../stdafx.h"
#include "../../update_check.h"
#include "../../core/format.hpp"
#include "../../language.h"

#include <filesystem>
#include <windows.h>

#include "../../safeguards.h"

/**
 * Start the updater program, which installs an update once the game has closed.
 *
 * The updater replaces every file of the game, itself included, so it is run from a copy in the temporary folder.
 *
 * @param offer The update to install.
 * @param[out] error What went wrong, when the program was not started.
 * @return Whether the updater program is running. The game has to close now.
 */
bool StartUpdaterProgram(const UpdateOffer &offer, std::string &error)
{
	std::wstring game_path(MAX_PATH, L'\0');
	for (;;) {
		DWORD length = GetModuleFileNameW(nullptr, game_path.data(), static_cast<DWORD>(game_path.size()));
		if (length == 0) {
			error = "Could not find the folder of the game.";
			return false;
		}
		if (length < game_path.size()) {
			game_path.resize(length);
			break;
		}
		game_path.resize(game_path.size() * 2);
	}

	std::error_code ec;
	const std::filesystem::path game(game_path);
	const std::filesystem::path install_dir = game.parent_path();
	const std::filesystem::path updater = install_dir / OTTD2FS(UPDATER_PROGRAM_NAME);
	if (!std::filesystem::is_regular_file(updater, ec)) {
		error = fmt::format("{} is missing from the folder of the game.", UPDATER_PROGRAM_NAME);
		return false;
	}

	const std::filesystem::path run_dir = std::filesystem::temp_directory_path(ec) / L"sjgrpp-updater";
	if (ec) {
		error = "Could not find the folder for temporary files.";
		return false;
	}
	std::filesystem::create_directories(run_dir, ec);
	const std::filesystem::path updater_copy = run_dir / OTTD2FS(UPDATER_PROGRAM_NAME);
	if (!std::filesystem::copy_file(updater, updater_copy, std::filesystem::copy_options::overwrite_existing, ec) || ec) {
		error = fmt::format("Could not copy the updater program to {}.", FS2OTTD(run_dir.native()));
		return false;
	}

	std::wstring command_line = OTTD2FS(BuildUpdaterCommandLine(FS2OTTD(updater_copy.native()), FS2OTTD(install_dir.native()),
			FS2OTTD(game.native()), FS2OTTD(GetCommandLineW()), GetCurrentProcessId(), _current_language->isocode, offer));

	STARTUPINFOW startup_info{};
	startup_info.cb = sizeof(startup_info);
	PROCESS_INFORMATION process_info{};
	if (!CreateProcessW(updater_copy.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, run_dir.c_str(), &startup_info, &process_info)) {
		error = fmt::format("Could not start the updater program (error {}).", GetLastError());
		return false;
	}
	CloseHandle(process_info.hThread);
	CloseHandle(process_info.hProcess);
	return true;
}
