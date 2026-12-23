/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file industry_chain_links.h The industries on the map that supply an industry, and the ones it delivers to ('Nearby chain' window). */

#ifndef INDUSTRY_CHAIN_LINKS_H
#define INDUSTRY_CHAIN_LINKS_H

#include "cargo_type.h"
#include "industry_type.h"
#include "tile_type.h"

#include <span>
#include <vector>

/** The preset maximum distances the nearby chain window offers, in tiles. */
static constexpr uint INDUSTRY_CHAIN_DISTANCE_PRESETS[] = {200, 500, 1000, 2000};
static constexpr uint INDUSTRY_CHAIN_DISTANCE_DEFAULT = 500; ///< Maximum distance of a new nearby chain window, in tiles.
static constexpr uint INDUSTRY_CHAIN_DISTANCE_MIN = 1;       ///< Smallest custom maximum distance, in tiles.
static constexpr uint INDUSTRY_CHAIN_DISTANCE_MAX = 65535;   ///< Largest custom maximum distance, in tiles.

/** What the nearby chain needs to know of an industry. */
struct IndustryChainSource {
	IndustryID index = IndustryID::Invalid(); ///< The industry.
	IndustryType type = IT_INVALID;           ///< Its type.
	uint x = 0;                               ///< X of the north tile of its area.
	uint y = 0;                               ///< Y of the north tile of its area.
	uint w = 0;                               ///< Width of its area.
	uint h = 0;                               ///< Height of its area.
	CargoTypes produced{};                    ///< The cargoes in its production slots.
	CargoTypes accepted{};                    ///< The cargoes in its acceptance slots.
};

/** An industry in the nearby chain of another. */
struct IndustryChainEntry {
	IndustryID industry; ///< The industry.
	uint distance;       ///< Distance to it, see #IndustryChainDistance.

	bool operator==(const IndustryChainEntry &) const = default;
};

/** The industries of one type that have a cargo, nearest first. */
struct IndustryChainTypeGroup {
	IndustryType type;                       ///< The type of the industries.
	std::vector<IndustryChainEntry> entries; ///< The industries within the maximum distance; never empty.
};

/** A cargo of the industry, and the industries on the other end of it. */
struct IndustryChainCargoLink {
	CargoType cargo;                            ///< The cargo.
	std::vector<IndustryChainTypeGroup> groups; ///< The industries by type, the type with the nearest industry first.

	bool Contains(IndustryID industry) const;
	size_t CountIndustries() const;
};

/** The nearby chain of an industry. */
struct IndustryChainLinks {
	std::vector<IndustryChainCargoLink> inputs;  ///< Per accepted cargo: the industries that produce it.
	std::vector<IndustryChainCargoLink> outputs; ///< Per produced cargo: the industries that accept it.

	const IndustryChainCargoLink *Find(bool suppliers, CargoType cargo) const;
};

/**
 * The industries ticked in a nearby chain window, to which lines are drawn on the map.
 * They are of one cargo and of one side at a time: suppliers of an accepted cargo, or clients of a produced one.
 */
struct IndustryChainSelection {
	bool suppliers = false;              ///< The ticked industries supply the cargo (else they accept it).
	CargoType cargo = INVALID_CARGO;     ///< The cargo, #INVALID_CARGO when nothing is ticked.
	std::vector<IndustryID> industries;  ///< The ticked industries, sorted.

	bool IsEmpty() const { return this->industries.empty(); }
	bool IsCargo(bool suppliers, CargoType cargo) const;
	bool Contains(bool suppliers, CargoType cargo, IndustryID industry) const;
	bool ContainsAll(bool suppliers, const IndustryChainCargoLink &link) const;
	void Clear();
	void ToggleCargo(bool suppliers, const IndustryChainCargoLink &link);
	void ToggleIndustry(bool suppliers, CargoType cargo, IndustryID industry);
	void Restrict(const IndustryChainLinks &links);
};

IndustryChainSource MakeIndustryChainSource(const struct Industry *i);
uint IndustryChainDistance(const IndustryChainSource &a, const IndustryChainSource &b);
IndustryChainLinks BuildIndustryChainLinks(const IndustryChainSource &self, std::span<const CargoType> accepted, std::span<const CargoType> produced, std::span<const IndustryChainSource> others, uint max_distance);

/** A line on the map between an industry and one ticked in its nearby chain window; the cargo goes from \a from to \a to. */
struct IndustryChainMapLine {
	TileIndex from; ///< Centre tile of the industry the cargo comes from.
	TileIndex to;   ///< Centre tile of the industry the cargo goes to.
	bool suppliers; ///< The line goes to the industry of the window, from a supplier (else from it, to a client).

	bool operator==(const IndustryChainMapLine &) const = default;
};

void SetViewportIndustryChainLines(IndustryID industry, std::vector<IndustryChainMapLine> &&lines);
void ShowIndustryChainLinksWindow(IndustryID industry);

#endif /* INDUSTRY_CHAIN_LINKS_H */
