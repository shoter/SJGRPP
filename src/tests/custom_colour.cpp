/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file custom_colour.cpp Test custom company colours: the palette colours which can be picked, their shades, and the clean-up of colours which come from a savegame. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../custom_colour.h"
#include "../livery.h"
#include "../palette_func.h"

#include <set>

#include "../safeguards.h"

/** Whether a livery holds only values which the livery commands could have set. */
static bool IsCommandLivery(const Livery &livery)
{
	if (!IsValidCustomColour(livery.custom1) || !IsValidCustomColour(livery.custom2)) return false;
	if (IsCustomColour(livery.custom1) && livery.colour1 != GetNearestPresetColour(livery.custom1)) return false;
	if (IsCustomColour(livery.custom2) && livery.colour2 != GetNearestPresetColour(livery.custom2)) return false;
	return true;
}

TEST_CASE("CustomColour - a livery set by commands is left alone")
{
	Livery preset;
	preset.colour1 = Colours::Red;
	preset.colour2 = Colours::Yellow;
	CHECK_FALSE(SanitiseLiveryCustomColours(preset));
	CHECK(preset.colour1 == Colours::Red);
	CHECK(preset.colour2 == Colours::Yellow);
	CHECK(preset.custom1 == CUSTOM_COLOUR_NONE);
	CHECK(preset.custom2 == CUSTOM_COLOUR_NONE);

	const CustomColour black = MakeCustomColour(0, 0, 0);
	const CustomColour lime = MakeCustomColour(0, 230, 0);
	Livery custom;
	custom.custom1 = black;
	custom.colour1 = GetNearestPresetColour(black);
	custom.custom2 = lime;
	custom.colour2 = GetNearestPresetColour(lime);
	const Colours colour1 = custom.colour1;
	const Colours colour2 = custom.colour2;
	CHECK_FALSE(SanitiseLiveryCustomColours(custom));
	CHECK(custom.custom1 == black);
	CHECK(custom.custom2 == lime);
	CHECK(custom.colour1 == colour1);
	CHECK(custom.colour2 == colour2);
}

TEST_CASE("CustomColour - a value without the in-use bit is dropped and the preset colour kept")
{
	for (CustomColour bad : {CustomColour{0x00ABCDEF}, CustomColour{0x80000000}, CustomColour{0xFE000001}}) {
		Livery livery;
		livery.colour1 = Colours::Green;
		livery.colour2 = Colours::Pink;
		livery.custom1 = bad;
		livery.custom2 = bad;
		CHECK(SanitiseLiveryCustomColours(livery));
		CHECK(livery.custom1 == CUSTOM_COLOUR_NONE);
		CHECK(livery.custom2 == CUSTOM_COLOUR_NONE);
		CHECK(livery.colour1 == Colours::Green);
		CHECK(livery.colour2 == Colours::Pink);
	}
}

TEST_CASE("CustomColour - bits above the in-use bit are removed and the RGB value kept")
{
	for (CustomColour bad : {CustomColour{0xFFABCDEF}, CustomColour{0x81ABCDEF}, CustomColour{0xFFFFFFFF}}) {
		Livery livery;
		livery.custom1 = bad;
		livery.custom2 = bad;
		CHECK(SanitiseLiveryCustomColours(livery));
		CHECK(livery.custom1 == (bad & CUSTOM_COLOUR_MASK));
		CHECK(livery.custom2 == (bad & CUSTOM_COLOUR_MASK));
		CHECK(IsCommandLivery(livery));
	}
}

TEST_CASE("CustomColour - the preset colour next to a custom colour becomes its nearest preset")
{
	const CustomColour red = MakeCustomColour(255, 0, 0);
	Livery livery;
	livery.custom1 = red;
	livery.colour1 = Colours::White;
	livery.custom2 = red;
	livery.colour2 = Colours::DarkBlue;
	CHECK(SanitiseLiveryCustomColours(livery));
	CHECK(livery.custom1 == red);
	CHECK(livery.custom2 == red);
	CHECK(livery.colour1 == Colours::Red);
	CHECK(livery.colour2 == Colours::Red);
}

TEST_CASE("CustomColour - each colour of a livery is cleaned up on its own")
{
	const CustomColour lime = MakeCustomColour(0, 230, 0);
	Livery livery;
	livery.custom1 = lime;
	livery.colour1 = GetNearestPresetColour(lime);
	livery.custom2 = 0xFFFFFFFF;
	CHECK(SanitiseLiveryCustomColours(livery));
	CHECK(livery.custom1 == lime);
	CHECK(livery.custom2 == MakeCustomColour(255, 255, 255));
	CHECK(livery.colour2 == Colours::White);
	CHECK(IsCommandLivery(livery));

	/* Cleaning up twice changes nothing more. */
	CHECK_FALSE(SanitiseLiveryCustomColours(livery));
}

TEST_CASE("CustomColour - the colours which can be picked are the usable colours of the palette")
{
	const auto indices = GetCustomColourPaletteIndices();
	CHECK(indices.size() == 202);

	std::set<CustomColour> colours;
	for (uint8_t index : indices) {
		/* Not transparent, not the company colour remap area, not animated. */
		CHECK(index >= 1);
		CHECK((index < 198 || index >= 206));
		CHECK(index < 215);

		const CustomColour colour = GetPaletteCustomColour(index);
		CHECK(IsValidCustomColour(colour));
		CHECK(IsUsableCustomColour(colour));
		CHECK(GetCustomColourPaletteIndex(colour) == index);
		CHECK(GetNearestPaletteCustomColour(colour) == colour);
		/* Each colour can be picked once. */
		CHECK(colours.insert(colour).second);
	}

	CHECK(IsUsableCustomColour(CUSTOM_COLOUR_NONE));
	/* Not a palette colour. */
	CHECK_FALSE(IsUsableCustomColour(MakeCustomColour(1, 2, 3)));
	CHECK(GetCustomColourPaletteIndex(MakeCustomColour(1, 2, 3)) == -1);
	/* Not a custom colour at all. */
	CHECK_FALSE(IsUsableCustomColour(0x00FCFCFC));
	CHECK_FALSE(IsUsableCustomColour(0xFFFCFCFC));
}

TEST_CASE("CustomColour - any colour has a nearest palette colour")
{
	for (CustomColour colour : {MakeCustomColour(0, 0, 0), MakeCustomColour(255, 255, 255), MakeCustomColour(255, 0, 255), MakeCustomColour(1, 2, 3), CustomColour{0x00123456}, CustomColour{0xFF123456}}) {
		const CustomColour nearest = GetNearestPaletteCustomColour(colour);
		CHECK(IsCustomColour(nearest));
		CHECK(IsUsableCustomColour(nearest));
	}
	CHECK(GetNearestPaletteCustomColour(MakeCustomColour(255, 255, 255)) == MakeCustomColour(252, 252, 252));
	const CustomColour black = GetNearestPaletteCustomColour(MakeCustomColour(0, 0, 0));
	CHECK(std::max({GetCustomColourRed(black), GetCustomColourGreen(black), GetCustomColourBlue(black)}) <= 40);
}

TEST_CASE("CustomColour - the palette is made of runs from dark to light")
{
	const auto runs = GetCustomColourRuns();
	uint long_runs = 0;
	for (const CustomColourRun &run : runs) {
		CHECK(run.length >= 1);
		if (run.length >= CUSTOM_COLOUR_SHADING_RUN_LENGTH) long_runs++;
		for (uint i = run.start; i < static_cast<uint>(run.start) + run.length; i++) {
			const CustomColourRun of = GetCustomColourRun(static_cast<uint8_t>(i));
			CHECK(of.start == run.start);
			CHECK(of.length == run.length);
			if (i > run.start) CHECK(GetColourBrightness(GetDefaultPaletteColour(static_cast<uint8_t>(i))) >= GetColourBrightness(GetDefaultPaletteColour(static_cast<uint8_t>(i - 1))));
		}
	}
	/* Most of the palette can be shaded with its own runs. */
	CHECK(long_runs >= 16);

	/* The greys are one run. */
	const CustomColourRun greys = GetCustomColourRun(1);
	CHECK(greys.start == 1);
	CHECK(greys.length == 15);

	/* The company colour remap area and the animated colours are in no run. */
	CHECK(GetCustomColourRun(200).length == 0);
	CHECK(GetCustomColourRun(240).length == 0);
}

TEST_CASE("CustomColour - a colour of a long run is shaded with its neighbours in the run")
{
	for (const CustomColourRun &run : GetCustomColourRuns()) {
		if (run.length < CUSTOM_COLOUR_SHADING_RUN_LENGTH) continue;
		const int first = run.start;
		const int last = run.start + run.length - 1;
		for (int index = first; index <= last; index++) {
			const CustomColour colour = GetPaletteCustomColour(static_cast<uint8_t>(index));
			if (GetCustomColourPaletteIndex(colour) != index) continue; // The second of two equal colours.

			/* The colour itself is shown exactly. */
			CHECK(GetCustomColourGradient(colour, Shade::Light).p == index);
			for (int shade = 0; shade < to_underlying(Shade::End); shade++) {
				const int expected = std::clamp(index - to_underlying(Shade::Light) + shade, first, last);
				CHECK(GetCustomColourGradient(colour, static_cast<Shade>(shade)).p == expected);
			}
		}
	}

	/* The fifth colour of a run of eight uses exactly that run. */
	const CustomColourRun run = GetCustomColourRun(16);
	REQUIRE(run.length == 8);
	const CustomColour colour = GetPaletteCustomColour(static_cast<uint8_t>(run.start + 4));
	for (int shade = 0; shade < 8; shade++) CHECK(GetCustomColourGradient(colour, static_cast<Shade>(shade)).p == run.start + shade);
}

TEST_CASE("CustomColour - a colour of a short run is still shown exactly")
{
	uint checked = 0;
	for (uint8_t index : GetCustomColourPaletteIndices()) {
		if (GetCustomColourRun(index).length >= CUSTOM_COLOUR_SHADING_RUN_LENGTH) continue;
		CHECK(GetCustomColourGradient(GetPaletteCustomColour(index), Shade::Light).p == index);
		checked++;
	}
	CHECK(checked > 0);
}

TEST_CASE("CustomColour - an unused colour is picked")
{
	std::vector<CustomColour> used;
	const std::vector<Colours> no_presets;

	/* The same seed gives the same colour: the choice is the same on every client. */
	CHECK(PickUnusedCustomColour(1234, used, no_presets) == PickUnusedCustomColour(1234, used, no_presets));

	/* Picking again and again never returns a colour which is in use, until all are. */
	std::set<CustomColour> picked;
	for (uint i = 0; i < GetCustomColourPaletteIndices().size(); i++) {
		const CustomColour colour = PickUnusedCustomColour(i * 7919, used, no_presets);
		CHECK(IsCustomColour(colour));
		CHECK(IsUsableCustomColour(colour));
		CHECK(picked.insert(colour).second);
		used.push_back(colour);
	}
	/* Everything is in use: any colour is better than none. */
	CHECK(IsUsableCustomColour(PickUnusedCustomColour(5, used, no_presets)));
}

TEST_CASE("CustomColour - a picked colour looks good as long as such colours are left")
{
	const std::vector<CustomColour> used;
	const std::vector<Colours> presets{Colours::Red, Colours::DarkBlue};
	for (uint32_t seed = 0; seed < 500; seed++) {
		const CustomColour colour = PickUnusedCustomColour(seed, used, presets);
		const int index = GetCustomColourPaletteIndex(colour);
		REQUIRE(index >= 0);
		/* Shaded with its own run, not nearly black, and not looking like a preset colour which is in use. */
		CHECK(GetCustomColourRun(static_cast<uint8_t>(index)).length >= CUSTOM_COLOUR_SHADING_RUN_LENGTH);
		CHECK(std::max({GetCustomColourRed(colour), GetCustomColourGreen(colour), GetCustomColourBlue(colour)}) >= 96);
		CHECK(GetNearestPresetColour(colour) != Colours::Red);
		CHECK(GetNearestPresetColour(colour) != Colours::DarkBlue);
	}
}
