/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file industry_chain_links.cpp The industries on the map that supply an industry, and the ones it delivers to ('Nearby chain' window). */

#include "stdafx.h"
#include "industry_chain_links.h"

#include <algorithm>
#include <cstdlib>

#include "safeguards.h"

/**
 * Is an industry listed for this cargo?
 * @param industry The industry.
 * @return True if it is in one of the groups.
 */
bool IndustryChainCargoLink::Contains(IndustryID industry) const
{
	for (const IndustryChainTypeGroup &group : this->groups) {
		for (const IndustryChainEntry &entry : group.entries) {
			if (entry.industry == industry) return true;
		}
	}
	return false;
}

/**
 * Count the industries listed for this cargo.
 * @return The number of industries in all the groups.
 */
size_t IndustryChainCargoLink::CountIndustries() const
{
	size_t count = 0;
	for (const IndustryChainTypeGroup &group : this->groups) count += group.entries.size();
	return count;
}

/**
 * Find the link of a cargo.
 * @param suppliers Look among the accepted cargoes (else among the produced ones).
 * @param cargo The cargo.
 * @return The link, or nullptr when the industry has no such cargo on that side.
 */
const IndustryChainCargoLink *IndustryChainLinks::Find(bool suppliers, CargoType cargo) const
{
	for (const IndustryChainCargoLink &link : suppliers ? this->inputs : this->outputs) {
		if (link.cargo == cargo) return &link;
	}
	return nullptr;
}

/**
 * Are industries of this cargo, on this side, ticked?
 * @param suppliers The side: suppliers of an accepted cargo (else clients of a produced one).
 * @param cargo The cargo.
 * @return True if at least one of them is ticked.
 */
bool IndustryChainSelection::IsCargo(bool suppliers, CargoType cargo) const
{
	return !this->IsEmpty() && this->suppliers == suppliers && this->cargo == cargo;
}

/**
 * Is an industry ticked for a cargo?
 * @param suppliers The side: suppliers of an accepted cargo (else clients of a produced one).
 * @param cargo The cargo.
 * @param industry The industry.
 * @return True if it is ticked.
 */
bool IndustryChainSelection::Contains(bool suppliers, CargoType cargo, IndustryID industry) const
{
	return this->IsCargo(suppliers, cargo) && std::binary_search(this->industries.begin(), this->industries.end(), industry);
}

/**
 * Are all the industries listed for a cargo ticked?
 * @param suppliers The side of the link.
 * @param link The cargo with its industries.
 * @return True if the link lists industries and each of them is ticked.
 */
bool IndustryChainSelection::ContainsAll(bool suppliers, const IndustryChainCargoLink &link) const
{
	if (!this->IsCargo(suppliers, link.cargo) || link.groups.empty()) return false;
	for (const IndustryChainTypeGroup &group : link.groups) {
		for (const IndustryChainEntry &entry : group.entries) {
			if (!std::binary_search(this->industries.begin(), this->industries.end(), entry.industry)) return false;
		}
	}
	return true;
}

/** Untick everything. */
void IndustryChainSelection::Clear()
{
	this->suppliers = false;
	this->cargo = INVALID_CARGO;
	this->industries.clear();
}

/**
 * The tick box of a cargo was clicked: tick all the industries listed for it, or untick them when all are ticked already.
 * The ticks of another cargo, or of the other side, are dropped.
 * @param suppliers The side of the link.
 * @param link The cargo with its industries.
 */
void IndustryChainSelection::ToggleCargo(bool suppliers, const IndustryChainCargoLink &link)
{
	if (link.groups.empty() || this->ContainsAll(suppliers, link)) {
		if (this->IsCargo(suppliers, link.cargo)) this->Clear();
		return;
	}

	this->suppliers = suppliers;
	this->cargo = link.cargo;
	this->industries.clear();
	for (const IndustryChainTypeGroup &group : link.groups) {
		for (const IndustryChainEntry &entry : group.entries) this->industries.push_back(entry.industry);
	}
	std::sort(this->industries.begin(), this->industries.end());
}

/**
 * The tick box of an industry was clicked: tick or untick it.
 * Ticking an industry of another cargo, or of the other side, starts over with just that one.
 * @param suppliers The side the industry is listed on.
 * @param cargo The cargo it is listed for.
 * @param industry The industry.
 */
void IndustryChainSelection::ToggleIndustry(bool suppliers, CargoType cargo, IndustryID industry)
{
	if (!this->IsCargo(suppliers, cargo)) {
		this->suppliers = suppliers;
		this->cargo = cargo;
		this->industries.assign(1, industry);
		return;
	}

	auto it = std::lower_bound(this->industries.begin(), this->industries.end(), industry);
	if (it != this->industries.end() && *it == industry) {
		this->industries.erase(it);
		if (this->industries.empty()) this->Clear();
	} else {
		this->industries.insert(it, industry);
	}
}

/**
 * The list of industries changed: untick the industries that are no longer listed for the cargo.
 * @param links The new list.
 */
void IndustryChainSelection::Restrict(const IndustryChainLinks &links)
{
	if (this->IsEmpty()) return;

	const IndustryChainCargoLink *link = links.Find(this->suppliers, this->cargo);
	if (link == nullptr) {
		this->Clear();
		return;
	}
	std::erase_if(this->industries, [&](IndustryID industry) { return !link->Contains(industry); });
	if (this->industries.empty()) this->Clear();
}

/**
 * Distance between two industries: the Manhattan distance between the centres of their areas, in tiles.
 * @param a The one industry.
 * @param b The other industry.
 * @return The distance in tiles.
 */
uint IndustryChainDistance(const IndustryChainSource &a, const IndustryChainSource &b)
{
	const int dx = (static_cast<int>(a.x * 2 + a.w) - static_cast<int>(b.x * 2 + b.w)) / 2;
	const int dy = (static_cast<int>(a.y * 2 + a.h) - static_cast<int>(b.y * 2 + b.h)) / 2;
	return static_cast<uint>(std::abs(dx) + std::abs(dy));
}

/**
 * Build one side of the nearby chain: per cargo, the industries that have it on their other side.
 * @param self The industry the chain is of.
 * @param cargoes Its cargo slots on this side; invalid and repeated cargoes are skipped.
 * @param others The industries of the map.
 * @param max_distance The industries farther than this are left out.
 * @param suppliers The cargoes are accepted by the industry, so the others have to produce them (else to accept them).
 * @return The links, in the order of the cargo slots.
 */
static std::vector<IndustryChainCargoLink> BuildSide(const IndustryChainSource &self, std::span<const CargoType> cargoes, std::span<const IndustryChainSource> others, uint max_distance, bool suppliers)
{
	std::vector<IndustryChainCargoLink> links;
	CargoTypes seen{};
	for (CargoType cargo : cargoes) {
		if (!IsValidCargoType(cargo) || seen.Test(cargo)) continue;
		seen.Set(cargo);

		IndustryChainCargoLink &link = links.emplace_back();
		link.cargo = cargo;
		for (const IndustryChainSource &other : others) {
			if (other.index == self.index || !(suppliers ? other.produced : other.accepted).Test(cargo)) continue;
			const uint distance = IndustryChainDistance(self, other);
			if (distance > max_distance) continue;

			auto group = std::find_if(link.groups.begin(), link.groups.end(), [&](const IndustryChainTypeGroup &g) { return g.type == other.type; });
			if (group == link.groups.end()) {
				link.groups.emplace_back().type = other.type;
				group = link.groups.end() - 1;
			}
			group->entries.push_back({other.index, distance});
		}

		for (IndustryChainTypeGroup &group : link.groups) {
			std::sort(group.entries.begin(), group.entries.end(), [](const IndustryChainEntry &a, const IndustryChainEntry &b) {
				return a.distance != b.distance ? a.distance < b.distance : a.industry < b.industry;
			});
		}
		std::sort(link.groups.begin(), link.groups.end(), [](const IndustryChainTypeGroup &a, const IndustryChainTypeGroup &b) {
			return a.entries[0].distance != b.entries[0].distance ? a.entries[0].distance < b.entries[0].distance : a.type < b.type;
		});
	}
	return links;
}

/**
 * Build the nearby chain of an industry: for each cargo it accepts the industries that produce it, and for each cargo it
 * produces the industries that accept it, grouped by type, nearest first.
 * @param self The industry.
 * @param accepted Its acceptance slots.
 * @param produced Its production slots.
 * @param others The industries of the map; \a self may be among them and is skipped.
 * @param max_distance The industries farther than this are left out.
 * @return The chain.
 */
IndustryChainLinks BuildIndustryChainLinks(const IndustryChainSource &self, std::span<const CargoType> accepted, std::span<const CargoType> produced, std::span<const IndustryChainSource> others, uint max_distance)
{
	IndustryChainLinks links;
	links.inputs = BuildSide(self, accepted, others, max_distance, true);
	links.outputs = BuildSide(self, produced, others, max_distance, false);
	return links;
}
