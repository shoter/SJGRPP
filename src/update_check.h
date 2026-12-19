/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file update_check.h Looking for a newer build of the same version on the releases page, and updating to it.
 *
 * Every push to main is released as a build with its own tag; builds which can play together share a version name.
 * The game looks, when the main menu opens, for the newest build with its own version name, offers it to the player
 * with what changed since the build they have, and hands the update itself to the updater program. Builds with another
 * version name are never offered.
 */

#ifndef UPDATE_CHECK_H
#define UPDATE_CHECK_H

#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** Name of the updater program, which is next to the game. */
inline constexpr std::string_view UPDATER_PROGRAM_NAME = "sjgrpp-updater.exe";

/** The build that looks for an update. */
struct UpdateIdentity {
	std::string version;    ///< Version name ("sjgrpp-0.73.5").
	std::string build;      ///< Tag of the release of the build, empty for a build that is not from the releases page.
	std::string build_time; ///< When the build was started (UTC, ISO 8601); releases published later are newer.
	std::string platform;   ///< Name of the platform in the file names of the release ("win64"), empty when it gets no updates.

	bool CanUpdate() const;
	std::string PackageName() const;
};

/** A newer build of the same version. */
struct UpdateOffer {
	std::string tag;                  ///< Tag of the release.
	std::string package;              ///< File name of the package to download from it.
	std::vector<std::string> changes; ///< What changed in the builds after the own one up to this one, newest first.
	std::string version;              ///< Version name of the build, which is the one of the build it is offered to.
};

std::vector<std::string> ParseReleaseChanges(std::string_view notes);
std::optional<UpdateOffer> FindUpdate(std::string_view releases_json, const UpdateIdentity &identity);

std::string QuoteProgramArgument(std::string_view argument);
std::string BuildUpdaterCommandLine(std::string_view updater, std::string_view install_dir, std::string_view game, std::string_view game_command_line, uint32_t game_process, std::string_view language, const UpdateOffer &offer);

const UpdateIdentity &GetUpdateIdentity();
void CheckForUpdateInMainMenu();
std::optional<UpdateOffer> OfferUpdate(std::string_view releases_json, const UpdateIdentity &identity);
void SkipUpdate(const UpdateOffer &offer);
void StartUpdate(const UpdateOffer &offer);
void SetUpdaterTestArguments(std::string_view arguments);

/* update_gui.cpp */
void ShowUpdateWindow(UpdateOffer offer);

/* os/windows/update_win.cpp */
bool StartUpdaterProgram(const UpdateOffer &offer, std::string &error);

#endif /* UPDATE_CHECK_H */
