/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file vehicle_list_cargo_filter.cpp Test the cargo filter of vehicle lists, which can select several cargoes. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../core/serialisation.hpp"
#include "../vehiclelist.h"

#include "../safeguards.h"

static constexpr CargoType COAL{1};
static constexpr CargoType MAIL{2};
static constexpr CargoType LAST_CARGO{63};

TEST_CASE("VehicleListCargoFilter - default lets every vehicle through")
{
	VehicleListCargoFilter filter;
	CHECK(filter.IsAny());
	CHECK_FALSE(filter.IsMultiple());
	CHECK(filter.GetSingle() == CargoFilterCriteria::CF_ANY);
	CHECK(filter == VehicleListCargoFilter(CargoFilterCriteria::CF_ANY));
}

TEST_CASE("VehicleListCargoFilter - single criteria")
{
	VehicleListCargoFilter coal(COAL);
	CHECK_FALSE(coal.IsAny());
	CHECK_FALSE(coal.IsMultiple());
	CHECK(coal.GetSingle() == COAL);
	CHECK(coal.cargoes == CargoTypes{COAL});

	VehicleListCargoFilter last(LAST_CARGO);
	CHECK(last.GetSingle() == LAST_CARGO);

	for (CargoType special : {CargoFilterCriteria::CF_FREIGHT, CargoFilterCriteria::CF_NONE, CargoFilterCriteria::CF_ENGINES}) {
		VehicleListCargoFilter filter(special);
		CHECK_FALSE(filter.IsAny());
		CHECK(filter.cargoes.None());
		CHECK(filter.GetSingle() == special);
	}
}

TEST_CASE("VehicleListCargoFilter - toggling cargoes adds and removes them")
{
	VehicleListCargoFilter filter;
	filter.Toggle(COAL);
	CHECK(filter == VehicleListCargoFilter(COAL));

	filter.Toggle(MAIL);
	CHECK(filter.IsMultiple());
	CHECK(filter.GetSingle() == INVALID_CARGO);
	CHECK(filter.cargoes == CargoTypes{COAL, MAIL});
	CHECK_FALSE(filter.IsAny());

	filter.Toggle(LAST_CARGO);
	CHECK(filter.cargoes == CargoTypes{COAL, MAIL, LAST_CARGO});

	filter.Toggle(COAL);
	filter.Toggle(LAST_CARGO);
	CHECK(filter == VehicleListCargoFilter(MAIL));

	/* Removing the last cargo removes the filter. */
	filter.Toggle(MAIL);
	CHECK(filter.IsAny());
	CHECK(filter == VehicleListCargoFilter());
}

TEST_CASE("VehicleListCargoFilter - special criteria are not combined")
{
	VehicleListCargoFilter filter(COAL);
	filter.Toggle(MAIL);
	filter.Toggle(CargoFilterCriteria::CF_FREIGHT);
	CHECK(filter == VehicleListCargoFilter(CargoFilterCriteria::CF_FREIGHT));

	/* A cargo replaces a special criteria, it does not fall back to it when deselected. */
	filter.Toggle(COAL);
	CHECK(filter == VehicleListCargoFilter(COAL));
	filter.Toggle(COAL);
	CHECK(filter.IsAny());

	/* The criterion of the purchase lists for locomotives only behaves the same. */
	filter.Toggle(MAIL);
	filter.Toggle(CargoFilterCriteria::CF_ENGINES);
	CHECK(filter == VehicleListCargoFilter(CargoFilterCriteria::CF_ENGINES));
	CHECK(filter.GetSingle() == CargoFilterCriteria::CF_ENGINES);
	CHECK_FALSE(filter.IsAny());
	filter.Toggle(MAIL);
	CHECK(filter == VehicleListCargoFilter(MAIL));

	filter.Toggle(CargoFilterCriteria::CF_NONE);
	CHECK(filter == VehicleListCargoFilter(CargoFilterCriteria::CF_NONE));
	filter.Toggle(CargoFilterCriteria::CF_ANY);
	CHECK(filter.IsAny());
}

/** Choose the packet of cargo filters for the duration of a test. */
struct PacketChoice {
	bool before = _vehicle_list_cargo_filter_old_packet;
	PacketChoice(bool old_packet) { _vehicle_list_cargo_filter_old_packet = old_packet; }
	~PacketChoice() { _vehicle_list_cargo_filter_old_packet = this->before; }
};

static VehicleListCargoFilter RoundTrip(const VehicleListCargoFilter &filter)
{
	PacketChoice packet(false);
	std::vector<uint8_t> data;
	BufferSerialisationRef buffer(data);
	filter.Serialise(buffer);
	CHECK(data.size() == 9);

	DeserialisationBuffer in(data.data(), data.size());
	VehicleListCargoFilter out(COAL);
	out.Deserialise(in, StringValidationSettings{});
	CHECK_FALSE(in.error);
	CHECK(in.pos == data.size());
	return out;
}

TEST_CASE("VehicleListCargoFilter - sent in commands unchanged")
{
	VehicleListCargoFilter multiple(COAL);
	multiple.Toggle(MAIL);
	multiple.Toggle(LAST_CARGO);

	for (const VehicleListCargoFilter &filter : {VehicleListCargoFilter(), VehicleListCargoFilter(COAL), VehicleListCargoFilter(LAST_CARGO),
			VehicleListCargoFilter(CargoFilterCriteria::CF_FREIGHT), VehicleListCargoFilter(CargoFilterCriteria::CF_NONE), multiple}) {
		CHECK(RoundTrip(filter) == filter);
	}
}

TEST_CASE("VehicleListCargoFilter - received cargoes take precedence over a special criteria")
{
	PacketChoice packet(false);
	std::vector<uint8_t> data;
	BufferSerialisationRef buffer(data);
	buffer.Send_uint8(to_underlying(CargoFilterCriteria::CF_NONE));
	buffer.Send_uint64(CargoTypes{COAL, MAIL}.base());

	DeserialisationBuffer in(data.data(), data.size());
	VehicleListCargoFilter filter;
	filter.Deserialise(in, StringValidationSettings{});
	VehicleListCargoFilter expected(COAL);
	expected.Toggle(MAIL);
	CHECK(filter == expected);
}

TEST_CASE("VehicleListCargoFilter - only the version name shared with older builds uses the old packet")
{
	CHECK(IsOldCargoFilterPacketRevision("sjgrpp-0.73.5"));
	CHECK_FALSE(IsOldCargoFilterPacketRevision("sjgrpp-0.73.6"));
	CHECK_FALSE(IsOldCargoFilterPacketRevision("sjgrpp-0.73.4"));
	CHECK_FALSE(IsOldCargoFilterPacketRevision("sjgrpp-0.73.5-1-gc51ef1131"));
	CHECK_FALSE(IsOldCargoFilterPacketRevision("build-20261218-c51ef1131"));
	CHECK_FALSE(IsOldCargoFilterPacketRevision(""));
}

TEST_CASE("VehicleListCargoFilter - old packet is the single cargo byte of older builds")
{
	PacketChoice packet(true);

	/* What a build from before several cargoes could be selected sends and expects: the cargo type or special criteria. */
	for (CargoType criteria : {COAL, LAST_CARGO, CargoFilterCriteria::CF_ANY, CargoFilterCriteria::CF_FREIGHT, CargoFilterCriteria::CF_NONE, INVALID_CARGO}) {
		VehicleListCargoFilter filter(criteria);
		CHECK(filter.CanBeSent());

		std::vector<uint8_t> data;
		BufferSerialisationRef buffer(data);
		filter.Serialise(buffer);
		CHECK(data == std::vector<uint8_t>{to_underlying(criteria)});

		DeserialisationBuffer in(data.data(), data.size());
		VehicleListCargoFilter out(MAIL);
		out.Deserialise(in, StringValidationSettings{});
		CHECK_FALSE(in.error);
		CHECK(in.pos == data.size());
		CHECK(out == filter);
	}
}

TEST_CASE("VehicleListCargoFilter - several cargoes can only be sent in the new packet")
{
	VehicleListCargoFilter multiple(COAL);
	multiple.Toggle(MAIL);

	{
		PacketChoice packet(true);
		CHECK_FALSE(multiple.CanBeSent());
	}
	{
		PacketChoice packet(false);
		CHECK(multiple.CanBeSent());
	}
}
