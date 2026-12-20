/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file industry_chain_links.cpp Test the list of the nearby chain window of an industry, and its ticked industries. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../industry_chain_links.h"

#include "../safeguards.h"

static constexpr CargoType COAL{1};
static constexpr CargoType ORE{2};
static constexpr CargoType STEEL{3};
static constexpr CargoType GOODS{4};

static constexpr IndustryType MINE = 0;
static constexpr IndustryType STEEL_MILL = 8;
static constexpr IndustryType FACTORY = 6;
static constexpr IndustryType POWER = 1;

static IndustryChainSource Source(uint id, IndustryType type, uint x, uint y, CargoTypes produced, CargoTypes accepted, uint w = 1, uint h = 1)
{
	IndustryChainSource s;
	s.index = IndustryID(id);
	s.type = type;
	s.x = x;
	s.y = y;
	s.w = w;
	s.h = h;
	s.produced = produced;
	s.accepted = accepted;
	return s;
}

static std::vector<uint> Ids(const IndustryChainTypeGroup &group)
{
	std::vector<uint> ids;
	for (const IndustryChainEntry &e : group.entries) ids.push_back(e.industry.base());
	return ids;
}

TEST_CASE("Industry nearby chain - distance between the centres")
{
	/* Manhattan distance between single tiles. */
	CHECK(IndustryChainDistance(Source(0, MINE, 10, 10, {}, {}), Source(1, MINE, 13, 14, {}, {})) == 7);
	CHECK(IndustryChainDistance(Source(0, MINE, 13, 14, {}, {}), Source(1, MINE, 10, 10, {}, {})) == 7);
	CHECK(IndustryChainDistance(Source(0, MINE, 10, 10, {}, {}), Source(1, MINE, 10, 10, {}, {})) == 0);
	/* Of areas, the centres count: a 4x4 area at 10,10 has its centre at 12,12, a 2x2 area at 20,12 at 21,13. */
	CHECK(IndustryChainDistance(Source(0, MINE, 10, 10, {}, {}, 4, 4), Source(1, MINE, 20, 12, {}, {}, 2, 2)) == 10);
	/* Half tiles are dropped per axis: 3x3 at 0,0 (centre 1.5) to 1x1 at 10,0 (centre 10.5) is 9 and 1. */
	CHECK(IndustryChainDistance(Source(0, MINE, 0, 0, {}, {}, 3, 3), Source(1, MINE, 10, 0, {}, {})) == 10);
}

TEST_CASE("Industry nearby chain - suppliers and clients by type, nearest first")
{
	const IndustryChainSource mill = Source(10, STEEL_MILL, 100, 100, {STEEL}, {COAL, ORE});
	const std::vector<IndustryChainSource> map = {
		mill,
		Source(1, MINE, 100, 150, {COAL}, {}),          // coal, 50 away
		Source(2, MINE, 100, 110, {COAL}, {}),          // coal, 10 away
		Source(3, MINE, 130, 100, {ORE}, {}),           // ore, 30 away
		Source(4, FACTORY, 100, 400, {GOODS}, {STEEL}), // accepts steel, 300 away
		Source(5, FACTORY, 120, 100, {GOODS}, {STEEL}), // accepts steel, 20 away
		Source(6, POWER, 105, 100, {}, {COAL}),         // accepts coal only: no link
		Source(7, STEEL_MILL, 100, 95, {STEEL, COAL}, {ORE}), // another mill that also gives coal, 5 away
		Source(8, MINE, 100, 120, {COAL}, {}),          // coal, 20 away
	};
	const CargoType accepted[] = {COAL, ORE, INVALID_CARGO};
	const CargoType produced[] = {STEEL, INVALID_CARGO};

	SECTION("everything within a large distance") {
		const IndustryChainLinks links = BuildIndustryChainLinks(mill, accepted, produced, map, 2000);
		REQUIRE(links.inputs.size() == 2);
		REQUIRE(links.outputs.size() == 1);

		/* Coal: the other mill is nearest, so its type comes first; the mines nearest first. */
		const IndustryChainCargoLink &coal = links.inputs[0];
		CHECK(coal.cargo == COAL);
		REQUIRE(coal.groups.size() == 2);
		CHECK(coal.groups[0].type == STEEL_MILL);
		CHECK(Ids(coal.groups[0]) == std::vector<uint>{7});
		CHECK(coal.groups[1].type == MINE);
		CHECK(Ids(coal.groups[1]) == std::vector<uint>{2, 8, 1});
		CHECK(coal.groups[1].entries[0].distance == 10);
		CHECK(coal.groups[1].entries[2].distance == 50);
		CHECK(coal.CountIndustries() == 4);
		CHECK(coal.Contains(IndustryID(8)));
		CHECK_FALSE(coal.Contains(IndustryID(3)));
		/* The industry itself is never listed, also when it produces what it accepts. */
		CHECK_FALSE(coal.Contains(IndustryID(10)));

		const IndustryChainCargoLink &ore = links.inputs[1];
		CHECK(ore.cargo == ORE);
		REQUIRE(ore.groups.size() == 1);
		CHECK(Ids(ore.groups[0]) == std::vector<uint>{3});

		const IndustryChainCargoLink &steel = links.outputs[0];
		CHECK(steel.cargo == STEEL);
		REQUIRE(steel.groups.size() == 1);
		CHECK(steel.groups[0].type == FACTORY);
		CHECK(Ids(steel.groups[0]) == std::vector<uint>{5, 4});

		CHECK(links.Find(true, COAL) == &coal);
		CHECK(links.Find(false, STEEL) == &steel);
		CHECK(links.Find(false, COAL) == nullptr);
		CHECK(links.Find(true, STEEL) == nullptr);
	}

	SECTION("the maximum distance leaves out the far ones, and is inclusive") {
		const IndustryChainLinks links = BuildIndustryChainLinks(mill, accepted, produced, map, 20);
		REQUIRE(links.inputs.size() == 2);
		const IndustryChainCargoLink &coal = links.inputs[0];
		REQUIRE(coal.groups.size() == 2);
		CHECK(Ids(coal.groups[1]) == std::vector<uint>{2, 8}); // 10 and 20 away; 50 is out
		/* A cargo nobody within the distance has is still listed, without industries. */
		CHECK(links.inputs[1].cargo == ORE);
		CHECK(links.inputs[1].groups.empty());
		CHECK(Ids(links.outputs[0].groups[0]) == std::vector<uint>{5});
	}

	SECTION("ties go by the id of the industry, and by the type") {
		const std::vector<IndustryChainSource> ties = {
			Source(9, MINE, 100, 110, {COAL}, {}),
			Source(4, MINE, 110, 100, {COAL}, {}),
			Source(6, POWER, 90, 100, {COAL}, {}),
		};
		const IndustryChainLinks links = BuildIndustryChainLinks(mill, accepted, produced, ties, 500);
		const IndustryChainCargoLink &coal = links.inputs[0];
		REQUIRE(coal.groups.size() == 2);
		CHECK(coal.groups[0].type == MINE);
		CHECK(Ids(coal.groups[0]) == std::vector<uint>{4, 9});
		CHECK(coal.groups[1].type == POWER);
	}

	SECTION("a cargo in two slots is listed once") {
		const CargoType twice[] = {COAL, COAL};
		const IndustryChainLinks links = BuildIndustryChainLinks(mill, twice, {}, map, 2000);
		CHECK(links.inputs.size() == 1);
		CHECK(links.outputs.empty());
	}
}

TEST_CASE("Industry nearby chain - ticked industries")
{
	IndustryChainCargoLink coal{COAL, {{MINE, {{IndustryID(2), 10}, {IndustryID(8), 20}}}, {POWER, {{IndustryID(5), 30}}}}};
	IndustryChainCargoLink steel{STEEL, {{FACTORY, {{IndustryID(4), 15}}}}};
	IndustryChainCargoLink ore{ORE, {}};
	IndustryChainLinks links;
	links.inputs = {coal, ore};
	links.outputs = {steel};

	IndustryChainSelection sel;
	CHECK(sel.IsEmpty());
	CHECK_FALSE(sel.IsCargo(true, COAL));

	SECTION("ticking industries one by one") {
		sel.ToggleIndustry(true, COAL, IndustryID(8));
		CHECK(sel.Contains(true, COAL, IndustryID(8)));
		CHECK_FALSE(sel.Contains(true, COAL, IndustryID(2)));
		CHECK_FALSE(sel.Contains(false, COAL, IndustryID(8)));
		CHECK_FALSE(sel.ContainsAll(true, coal));

		sel.ToggleIndustry(true, COAL, IndustryID(2));
		sel.ToggleIndustry(true, COAL, IndustryID(5));
		CHECK(sel.industries == std::vector<IndustryID>{IndustryID(2), IndustryID(5), IndustryID(8)});
		CHECK(sel.ContainsAll(true, coal));

		/* Unticking. */
		sel.ToggleIndustry(true, COAL, IndustryID(5));
		CHECK_FALSE(sel.Contains(true, COAL, IndustryID(5)));
		CHECK(sel.industries.size() == 2);

		/* An industry of another cargo, or of the other side, starts over. */
		sel.ToggleIndustry(false, STEEL, IndustryID(4));
		CHECK(sel.industries == std::vector<IndustryID>{IndustryID(4)});
		CHECK(sel.IsCargo(false, STEEL));
		CHECK_FALSE(sel.IsCargo(true, COAL));

		/* Unticking the last one leaves nothing. */
		sel.ToggleIndustry(false, STEEL, IndustryID(4));
		CHECK(sel.IsEmpty());
		CHECK(sel.cargo == INVALID_CARGO);
	}

	SECTION("the tick box of a cargo") {
		sel.ToggleCargo(true, coal);
		CHECK(sel.ContainsAll(true, coal));
		CHECK(sel.industries.size() == 3);
		/* All ticked: it unticks them. */
		sel.ToggleCargo(true, coal);
		CHECK(sel.IsEmpty());

		/* Some ticked: it ticks the rest. */
		sel.ToggleIndustry(true, COAL, IndustryID(8));
		sel.ToggleCargo(true, coal);
		CHECK(sel.ContainsAll(true, coal));

		/* Another cargo replaces the ticks. */
		sel.ToggleCargo(false, steel);
		CHECK(sel.IsCargo(false, STEEL));
		CHECK(sel.industries == std::vector<IndustryID>{IndustryID(4)});

		/* A cargo without industries changes nothing. */
		sel.ToggleCargo(true, ore);
		CHECK(sel.IsCargo(false, STEEL));
		CHECK_FALSE(sel.ContainsAll(true, ore));
	}

	SECTION("a new list drops the industries no longer in it") {
		sel.ToggleCargo(true, coal);

		IndustryChainLinks nearer;
		nearer.inputs = {IndustryChainCargoLink{COAL, {{MINE, {{IndustryID(2), 10}}}}}};
		sel.Restrict(nearer);
		CHECK(sel.industries == std::vector<IndustryID>{IndustryID(2)});
		CHECK(sel.IsCargo(true, COAL));

		/* The same list again changes nothing. */
		sel.Restrict(nearer);
		CHECK(sel.industries.size() == 1);

		/* Nobody left for the cargo, or the cargo is gone. */
		IndustryChainLinks none;
		none.inputs = {IndustryChainCargoLink{COAL, {}}};
		IndustryChainSelection copy = sel;
		copy.Restrict(none);
		CHECK(copy.IsEmpty());
		sel.Restrict(IndustryChainLinks{});
		CHECK(sel.IsEmpty());
	}
}
