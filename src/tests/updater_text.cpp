/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file updater_text.cpp Test the texts of the updater program in the languages it knows. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../updater/updater_text.h"

#include "../safeguards.h"

TEST_CASE("UpdaterLanguageFromCode - the language of the game")
{
	CHECK(UpdaterLanguageFromCode("pl_PL") == UpdaterLanguage::Polish);
	CHECK(UpdaterLanguageFromCode("pl") == UpdaterLanguage::Polish);
	CHECK(UpdaterLanguageFromCode("pl-PL") == UpdaterLanguage::Polish);
	CHECK(UpdaterLanguageFromCode("en_GB") == UpdaterLanguage::English);
	CHECK(UpdaterLanguageFromCode("en_US") == UpdaterLanguage::English);
}

TEST_CASE("UpdaterLanguageFromCode - languages the updater does not know are shown in English")
{
	CHECK(UpdaterLanguageFromCode("de_DE") == UpdaterLanguage::English);
	CHECK(UpdaterLanguageFromCode("") == UpdaterLanguage::English);
	/* Not Polish because the code starts like it. */
	CHECK(UpdaterLanguageFromCode("pls") == UpdaterLanguage::English);
	CHECK(UpdaterLanguageFromCode("p") == UpdaterLanguage::English);
}

TEST_CASE("GetUpdaterText - every text has an English and a Polish version")
{
	for (int i = 0; i < static_cast<int>(UpdaterText::End); i++) {
		const UpdaterText text = static_cast<UpdaterText>(i);
		CAPTURE(i);
		CHECK_FALSE(GetUpdaterText(text, UpdaterLanguage::English).empty());
		CHECK_FALSE(GetUpdaterText(text, UpdaterLanguage::Polish).empty());
		CHECK(GetUpdaterText(text, UpdaterLanguage::English) != GetUpdaterText(text, UpdaterLanguage::Polish));
	}
	CHECK(GetUpdaterText(UpdaterText::End, UpdaterLanguage::English).empty());
}

TEST_CASE("GetUpdaterText - the texts of the window")
{
	CHECK(GetUpdaterText(UpdaterText::WindowTitle, UpdaterLanguage::English) == "SJGRPP update");
	CHECK(GetUpdaterText(UpdaterText::WindowTitle, UpdaterLanguage::Polish) == "Aktualizacja SJGRPP");
	CHECK(GetUpdaterText(UpdaterText::StatusDownloading, UpdaterLanguage::English) == "Downloading the update...");
	CHECK(GetUpdaterText(UpdaterText::StatusDownloading, UpdaterLanguage::Polish) == "Pobieranie aktualizacji...");
	CHECK(GetUpdaterText(UpdaterText::StatusInstalling, UpdaterLanguage::Polish) == "Instalowanie aktualizacji...");
	CHECK(GetUpdaterText(UpdaterText::FailedUnchanged, UpdaterLanguage::Polish) == "Gra nie została zmieniona.");
}

TEST_CASE("TranslateUpdaterError - English reasons stay as they are")
{
	CHECK(TranslateUpdaterError("the downloaded package is version sjgrpp-0.74.0, not sjgrpp-0.73.5", UpdaterLanguage::English)
			== "the downloaded package is version sjgrpp-0.74.0, not sjgrpp-0.73.5");
	CHECK(TranslateUpdaterError("", UpdaterLanguage::Polish) == "");
}

TEST_CASE("TranslateUpdaterError - Polish reasons keep the names and numbers")
{
	auto polish = [](std::string_view error) { return TranslateUpdaterError(error, UpdaterLanguage::Polish); };

	CHECK(polish("the downloaded package is version sjgrpp-0.74.0, not sjgrpp-0.73.5") == "pobrany pakiet ma wersję sjgrpp-0.74.0, a nie sjgrpp-0.73.5");
	CHECK(polish("the downloaded package is build build-20261218-c51ef1131, not build-20261219-3f15676cb")
			== "pobrany pakiet to kompilacja build-20261218-c51ef1131, a nie build-20261219-3f15676cb");
	CHECK(polish("the downloaded package does not say which version it is") == "pobrany pakiet nie podaje, którą jest wersją");
	CHECK(polish("the downloaded package is damaged (its checksum is not the one of the release)")
			== "pobrany pakiet jest uszkodzony (jego suma kontrolna różni się od sumy wydania)");
	CHECK(polish("the release build-20261219-3f15676cb has no checksum for openttd-sjgrpp-0.73.5-windows-win64.zip")
			== "wydanie build-20261219-3f15676cb nie ma sumy kontrolnej dla openttd-sjgrpp-0.73.5-windows-win64.zip");
	CHECK(polish("cannot download https://example.org/a.zip (the server answered 404)") == "nie można pobrać https://example.org/a.zip (odpowiedź serwera: 404)");
	CHECK(polish("cannot download https://example.org/a.zip (error 12007)") == "nie można pobrać https://example.org/a.zip (błąd 12007)");
	CHECK(polish("the download of https://example.org/a.zip broke off (error 12030)") == "pobieranie https://example.org/a.zip zostało przerwane (błąd 12030)");
	CHECK(polish("the download of https://example.org/a.zip is incomplete") == "pobieranie https://example.org/a.zip jest niepełne");
	CHECK(polish("cannot write to the folder of the game, C:\\Games\\sjgrpp") == "nie można zapisywać w folderze gry, C:\\Games\\sjgrpp");
	CHECK(polish("cannot write C:/Temp/package.zip (is the disk full?)") == "nie można zapisać C:/Temp/package.zip (czy dysk jest pełny?)");
	CHECK(polish("cannot replace C:\\Games\\sjgrpp\\openttd.exe (error 32)") == "nie można zastąpić C:\\Games\\sjgrpp\\openttd.exe (błąd 32)");
	CHECK(polish("the game did not close") == "gra nie została zamknięta");
	CHECK(polish("not a zip file") == "to nie jest plik zip");
	CHECK(polish("damaged zip file: game/openttd.exe") == "uszkodzony plik zip: game/openttd.exe");
	CHECK(polish("zip file has an unsafe file name: ../evil.txt") == "plik zip zawiera niebezpieczną nazwę pliku: ../evil.txt");
}

TEST_CASE("TranslateUpdaterError - a reason the updater has no Polish for is shown as it is")
{
	CHECK(TranslateUpdaterError("bad allocation", UpdaterLanguage::Polish) == "bad allocation");
}
