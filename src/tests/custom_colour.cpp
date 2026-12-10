/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file custom_colour.cpp Test the clean-up of custom company colours which come from a savegame. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../custom_colour.h"
#include "../livery.h"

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
