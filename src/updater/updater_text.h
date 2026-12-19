/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file updater_text.h The texts of the updater program, in the languages it knows.
 *
 * The updater program is built without the rest of the game and so without its translations; it has its few texts
 * here. The game tells it the language the player uses.
 */

#ifndef UPDATER_UPDATER_TEXT_H
#define UPDATER_UPDATER_TEXT_H

#include <string>
#include <string_view>

/** Languages of the updater program. */
enum class UpdaterLanguage {
	English,
	Polish,
};

/** Texts of the updater program. */
enum class UpdaterText {
	WindowTitle,       ///< Title of the window and of the messages.
	StatusWaiting,     ///< Waiting for the game to close.
	StatusDownloading, ///< Downloading the package.
	StatusChecking,    ///< Checking the checksum of the package.
	StatusUnpacking,   ///< Unpacking the package.
	StatusInstalling,  ///< Replacing the files of the game.
	StatusStopping,    ///< The player closed the window.
	NotStartedByGame,  ///< Message when the program is started by hand.
	FailedIntro,       ///< In front of the reason of a failure that left the game as it was.
	FailedUnchanged,   ///< After that reason.
	PartialIntro,      ///< In front of the reason of a failure while the files were replaced.
	PartialDownload,   ///< After that reason, in front of the address of the releases page.
	End,
};

UpdaterLanguage UpdaterLanguageFromCode(std::string_view isocode);
std::string_view GetUpdaterText(UpdaterText text, UpdaterLanguage language);
std::string TranslateUpdaterError(std::string_view error, UpdaterLanguage language);

#endif /* UPDATER_UPDATER_TEXT_H */
