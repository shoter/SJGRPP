/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file updater_text.cpp The texts of the updater program, in the languages it knows. */

#include "updater_text.h"

#include <array>
#include <utility>

namespace {

constexpr size_t TEXT_COUNT = static_cast<size_t>(UpdaterText::End);

constexpr std::array<std::string_view, TEXT_COUNT> ENGLISH_TEXTS = {
	"SJGRPP update",
	"Waiting for the game to close...",
	"Downloading the update...",
	"Checking the update...",
	"Unpacking the update...",
	"Installing the update...",
	"Stopping...",
	"This program updates the game. It is started by the game when you accept an update there.",
	"The update failed:",
	"The game was not changed.",
	"The update failed while the files of the game were being replaced:",
	"The game may not start any more. Download it again from",
};

constexpr std::array<std::string_view, TEXT_COUNT> POLISH_TEXTS = {
	"Aktualizacja SJGRPP",
	"Oczekiwanie na zamknięcie gry...",
	"Pobieranie aktualizacji...",
	"Sprawdzanie aktualizacji...",
	"Rozpakowywanie aktualizacji...",
	"Instalowanie aktualizacji...",
	"Zatrzymywanie...",
	"Ten program aktualizuje grę. Jest uruchamiany przez grę po zaakceptowaniu w niej aktualizacji.",
	"Aktualizacja nie powiodła się:",
	"Gra nie została zmieniona.",
	"Aktualizacja nie powiodła się podczas zastępowania plików gry:",
	"Gra może się już nie uruchomić. Pobierz ją ponownie z",
};

/**
 * The parts of the reasons of a failure, which are written in English where they arise (and so in the output of
 * the program for tests), and their Polish. Names of files and numbers stand between them and stay as they are.
 * A part that is the start of another one comes after it.
 */
constexpr std::pair<std::string_view, std::string_view> POLISH_ERROR_PARTS[] = {
	{"the downloaded package does not say which version it is", "pobrany pakiet nie podaje, którą jest wersją"},
	{"the downloaded package is damaged (its checksum is not the one of the release)", "pobrany pakiet jest uszkodzony (jego suma kontrolna różni się od sumy wydania)"},
	{"the downloaded package is version ", "pobrany pakiet ma wersję "},
	{"the downloaded package is build ", "pobrany pakiet to kompilacja "},
	{", not ", ", a nie "},
	{"the game did not close", "gra nie została zamknięta"},
	{"cannot write to the folder of the game, ", "nie można zapisywać w folderze gry, "},
	{"cannot create the folder ", "nie można utworzyć folderu "},
	{"cannot create folder for ", "nie można utworzyć folderu dla "},
	{"the release ", "wydanie "},
	{" has no checksum for ", " nie ma sumy kontrolnej dla "},
	{"cannot use the internet connection", "nie można użyć połączenia internetowego"},
	{"cannot connect to the server", "nie można połączyć się z serwerem"},
	{"cannot download ", "nie można pobrać "},
	{" (the server answered ", " (odpowiedź serwera: "},
	{"the download of ", "pobieranie "},
	{" broke off", " zostało przerwane"},
	{" is incomplete", " jest niepełne"},
	{"bad address ", "błędny adres "},
	{"cannot write ", "nie można zapisać "},
	{" (is the disk full?)", " (czy dysk jest pełny?)"},
	{"cannot read the unpacked files", "nie można odczytać rozpakowanych plików"},
	{"cannot read ", "nie można odczytać "},
	{"cannot replace ", "nie można zastąpić "},
	{"cannot unpack ", "nie można rozpakować "},
	{" (error ", " (błąd "},
	{"not a zip file", "to nie jest plik zip"},
	{"zip64 files are not supported", "pliki zip64 nie są obsługiwane"},
	{"encrypted zip files are not supported", "zaszyfrowane pliki zip nie są obsługiwane"},
	{"damaged zip file", "uszkodzony plik zip"},
	{"zip file uses an unsupported compression", "plik zip używa nieobsługiwanej kompresji"},
	{"zip file has an unsafe file name", "plik zip zawiera niebezpieczną nazwę pliku"},
	{"cancelled", "anulowano"},
};

} /* namespace */

/**
 * Get the language of the updater program for a language of the game.
 * @param isocode ISO code of the language ("pl_PL"), as the language files of the game have it.
 * @return That language when the updater program knows it, English otherwise.
 */
UpdaterLanguage UpdaterLanguageFromCode(std::string_view isocode)
{
	auto is_language = [isocode](std::string_view language) {
		if (!isocode.starts_with(language)) return false;
		return isocode.size() == language.size() || isocode[language.size()] == '_' || isocode[language.size()] == '-';
	};
	if (is_language("pl")) return UpdaterLanguage::Polish;
	return UpdaterLanguage::English;
}

/**
 * Get a text of the updater program.
 * @param text The text.
 * @param language The language to get it in.
 * @return The text, as UTF-8.
 */
std::string_view GetUpdaterText(UpdaterText text, UpdaterLanguage language)
{
	const size_t index = static_cast<size_t>(text);
	if (index >= TEXT_COUNT) return {};
	return language == UpdaterLanguage::Polish ? POLISH_TEXTS[index] : ENGLISH_TEXTS[index];
}

/**
 * Translate the reason of a failure for showing it to the player.
 * @param error The reason, as the program writes it (English).
 * @param language The language to show it in.
 * @return The reason in that language, as UTF-8.
 */
std::string TranslateUpdaterError(std::string_view error, UpdaterLanguage language)
{
	std::string result(error);
	if (language != UpdaterLanguage::Polish) return result;

	for (const auto &[english, polish] : POLISH_ERROR_PARTS) {
		for (size_t pos = result.find(english); pos != std::string::npos; pos = result.find(english, pos + polish.size())) {
			result.replace(pos, english.size(), polish);
		}
	}
	return result;
}
