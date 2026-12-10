/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file custom_colour.h Functions related to custom (RGB) company colours. */

#ifndef CUSTOM_COLOUR_H
#define CUSTOM_COLOUR_H

#include "custom_colour_type.h"
#include "company_type.h"
#include "gfx_type.h"
#include "palette_func.h"

struct Livery;
struct CompanyProperties;

CustomColour GetPresetColourRGB(Colours colour);
Colours GetNearestPresetColour(CustomColour colour);
uint32_t GetCustomColourDistance(CustomColour a, CustomColour b);
bool SanitiseLiveryCustomColours(Livery &livery);

/** A run of palette colours which goes from a dark to a light shade of one colour. */
struct CustomColourRun {
	uint8_t start;  ///< Palette index of the darkest colour of the run.
	uint8_t length; ///< Number of colours in the run.
};

/** Number of shades a run needs to shade a company colour with it. */
static constexpr uint8_t CUSTOM_COLOUR_SHADING_RUN_LENGTH = 8;

std::span<const uint8_t> GetCustomColourPaletteIndices();
std::span<const CustomColourRun> GetCustomColourRuns();
CustomColourRun GetCustomColourRun(uint8_t index);
CustomColour GetPaletteCustomColour(uint8_t index);
int GetCustomColourPaletteIndex(CustomColour colour);
bool IsUsableCustomColour(CustomColour colour);
CustomColour GetNearestPaletteCustomColour(CustomColour colour);
CustomColour PickUnusedCustomColour(uint32_t seed, std::span<const CustomColour> used, std::span<const Colours> used_presets);
void ConvertCustomColoursToPalette();
bool IsCompanyCustomColourInUse(CustomColour colour, CompanyID except);
void SanitiseCompanyCustomColours(CompanyProperties &c);

PaletteID GetCustomColourPalette(PaletteID base, CustomColour primary, CustomColour secondary);
PixelColour GetCustomColourGradient(CustomColour colour, Shade shade);
void ResetCustomColourPalettes();

PaletteID GetLiveryPalette(const Livery &livery, bool twocc, PaletteID base = 0);
PixelColour GetLiveryColourGradient(const Livery &livery, bool primary, Shade shade);
PixelColour GetCompanyColourGradient(CompanyID company, Shade shade);
ExtendedTextColour GetCompanyChatTextColour(CompanyID company);

#endif /* CUSTOM_COLOUR_H */
