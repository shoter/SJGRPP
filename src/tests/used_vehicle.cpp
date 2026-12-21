/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file used_vehicle.cpp Test the age limit of used vehicles generated at the start of the game. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../core/serialisation.hpp"
#include "../used_vehicle.h"
#include "../vehicle_cmd.h"
#include "../network/network.h"
#include "../command_serialisation.h"

#include "../safeguards.h"

static CalTime::DateDelta Days(int32_t days) { return CalTime::DateDelta{days}; }

TEST_CASE("GetUsedVehicleMaxAgeYears - limited by the time since introduction")
{
	/* 15 year lifespan, as Engine::GetLifeLengthInDays counts it. */
	const CalTime::DateDelta life = Days(15 * DAYS_IN_LEAP_YEAR);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(0)) == 0);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(DAYS_IN_YEAR - 1)) == 0);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(DAYS_IN_YEAR)) == 1);
	CHECK(GetUsedVehicleMaxAgeYears(life, Days(3 * DAYS_IN_YEAR + 200)) == 3);
}

TEST_CASE("GetUsedVehicleMaxAgeYears - limited by the lifespan")
{
	CHECK(GetUsedVehicleMaxAgeYears(Days(15 * DAYS_IN_LEAP_YEAR), Days(40 * DAYS_IN_YEAR)) == 15);
	CHECK(GetUsedVehicleMaxAgeYears(Days(1 * DAYS_IN_LEAP_YEAR), Days(40 * DAYS_IN_YEAR)) == 1);
	CHECK(GetUsedVehicleMaxAgeYears(Days(0), Days(40 * DAYS_IN_YEAR)) == 0);
}

TEST_CASE("GetUsedVehicleMaxAgeYears - engine introduced in the future")
{
	/* Engines available before their introduction date (e.g. via cheats or NewGRF) must not give a negative age. */
	CHECK(GetUsedVehicleMaxAgeYears(Days(15 * DAYS_IN_LEAP_YEAR), Days(-500)) == 0);
}

TEST_CASE("GetUsedVehicleDiscountPercent - percent of the price of a new vehicle")
{
	CHECK(GetUsedVehicleDiscountPercent(100000, 100000) == 0);
	CHECK(GetUsedVehicleDiscountPercent(95000, 100000) == 5);
	CHECK(GetUsedVehicleDiscountPercent(65000, 100000) == 35);
	CHECK(GetUsedVehicleDiscountPercent(25000, 100000) == 75);
	CHECK(GetUsedVehicleDiscountPercent(274944, 366592) == 25);
}

TEST_CASE("GetUsedVehicleDiscountPercent - rounds to the nearest percent")
{
	CHECK(GetUsedVehicleDiscountPercent(9951, 10000) == 0);
	CHECK(GetUsedVehicleDiscountPercent(9950, 10000) == 1);
	CHECK(GetUsedVehicleDiscountPercent(6551, 10000) == 34);
	CHECK(GetUsedVehicleDiscountPercent(6550, 10000) == 35);
	CHECK(GetUsedVehicleDiscountPercent(1, 3) == 67);
}

TEST_CASE("GetUsedVehicleDiscountPercent - stays between 0 and 100")
{
	/* A used vehicle is never shown as more expensive than a new one. */
	CHECK(GetUsedVehicleDiscountPercent(120000, 100000) == 0);
	/* Models that cost nothing, or have a negative price from a NewGRF, have no discount. */
	CHECK(GetUsedVehicleDiscountPercent(0, 0) == 0);
	CHECK(GetUsedVehicleDiscountPercent(-50, -100) == 0);
	CHECK(GetUsedVehicleDiscountPercent(0, 100000) == 100);
	CHECK(GetUsedVehicleDiscountPercent(-5, 100000) == 100);
	/* Large prices do not overflow. */
	CHECK(GetUsedVehicleDiscountPercent(Money{INT64_C(30000000000000000)}, Money{INT64_C(40000000000000000)}) == 25);
}

TEST_CASE("GetUsedVehicleRefitCargo - the cargo the list is filtered by")
{
	CHECK(GetUsedVehicleRefitCargo(CargoType{0}) == CargoType{0});
	CHECK(GetUsedVehicleRefitCargo(CargoType{5}) == CargoType{5});
	CHECK(GetUsedVehicleRefitCargo(CargoType{NUM_CARGO - 1}) == CargoType{NUM_CARGO - 1});
}

TEST_CASE("GetUsedVehicleRefitCargo - no refit without a cargo")
{
	/* 'All cargo types' and 'None' leave the vehicle as it is. */
	CHECK(GetUsedVehicleRefitCargo(CargoFilterCriteria::CF_ANY) == INVALID_CARGO);
	CHECK(GetUsedVehicleRefitCargo(CargoFilterCriteria::CF_NONE) == INVALID_CARGO);
	CHECK(GetUsedVehicleRefitCargo(INVALID_CARGO) == INVALID_CARGO);
}

/** Choose the packet of used vehicle purchases for the duration of a test. */
struct PurchasePacketChoice {
	bool before = _used_vehicle_purchase_old_packet;
	PurchasePacketChoice(bool old_packet) { _used_vehicle_purchase_old_packet = old_packet; }
	~PurchasePacketChoice() { _used_vehicle_purchase_old_packet = this->before; }
};

using BuyUsedVehiclePayload = CmdPayload<Commands::BuyUsedVehicle>;

static std::vector<uint8_t> SerialisePurchase(const BuyUsedVehiclePayload &payload)
{
	std::vector<uint8_t> data;
	BufferSerialisationRef buffer(data);
	payload.Serialise(buffer);
	return data;
}

static BuyUsedVehiclePayload DeserialisePurchase(const std::vector<uint8_t> &data)
{
	DeserialisationBuffer in(data.data(), data.size());
	/* Start from other values, to see that all of them are replaced. */
	BuyUsedVehiclePayload payload = BuyUsedVehiclePayload::Make(99, UsedVehiclePurchaseOptions{CargoType{7}, VehicleID{7}, true}, static_cast<ClientID>(7));
	CHECK(payload.Deserialise(in, StringValidationSettings{}));
	CHECK_FALSE(in.error);
	CHECK(in.pos == data.size());
	return payload;
}

TEST_CASE("UsedVehiclePurchaseOptions - only the version name shared with older builds uses the old packet")
{
	CHECK(IsOldUsedVehiclePurchasePacketRevision("sjgrpp-0.73.5"));
	CHECK_FALSE(IsOldUsedVehiclePurchasePacketRevision("sjgrpp-0.73.6"));
	CHECK_FALSE(IsOldUsedVehiclePurchasePacketRevision("sjgrpp-0.73.4"));
	CHECK_FALSE(IsOldUsedVehiclePurchasePacketRevision("sjgrpp-0.73.5-1-g5c022dd2e"));
	CHECK_FALSE(IsOldUsedVehiclePurchasePacketRevision("build-20261221-5c022dd2e"));
	CHECK_FALSE(IsOldUsedVehiclePurchasePacketRevision(""));
}

TEST_CASE("UsedVehiclePurchaseOptions - old packet is the listing and the client of older builds")
{
	PurchasePacketChoice packet(true);

	/* What a build from before the refit and the schedule sends and expects: CmdDataT<uint32_t, ClientID>. */
	const std::vector<uint8_t> old_data = SerialisePurchase(BuyUsedVehiclePayload::Make(300, UsedVehiclePurchaseOptions{}, static_cast<ClientID>(5)));
	std::vector<uint8_t> expected;
	BufferSerialisationRef buffer(expected);
	buffer.Send_generic(uint32_t{300});
	buffer.Send_generic(static_cast<ClientID>(5));
	CHECK(old_data == expected);

	const BuyUsedVehiclePayload received = DeserialisePurchase(old_data);
	CHECK(received.GetValue<0>() == 300);
	CHECK(received.GetValue<1>() == UsedVehiclePurchaseOptions{});
	CHECK(received.GetValue<2>() == static_cast<ClientID>(5));

	/* Options are not sent, so everyone buys the vehicle as it is. */
	const UsedVehiclePurchaseOptions options{CargoType{3}, VehicleID{1234}, true};
	CHECK(SerialisePurchase(BuyUsedVehiclePayload::Make(300, options, static_cast<ClientID>(5))) == expected);
}

TEST_CASE("UsedVehiclePurchaseOptions - new packet carries the refit and the schedule")
{
	PurchasePacketChoice packet(false);

	const UsedVehiclePurchaseOptions options{CargoType{3}, VehicleID{1234}, true};
	const std::vector<uint8_t> data = SerialisePurchase(BuyUsedVehiclePayload::Make(300, options, static_cast<ClientID>(5)));

	/* The packet of the first builds with the options: CmdDataT<uint32_t, CargoType, VehicleID, bool, ClientID>. */
	std::vector<uint8_t> expected;
	BufferSerialisationRef buffer(expected);
	buffer.Send_generic(uint32_t{300});
	buffer.Send_generic(CargoType{3});
	buffer.Send_generic(VehicleID{1234});
	buffer.Send_generic(true);
	buffer.Send_generic(static_cast<ClientID>(5));
	CHECK(data == expected);

	const BuyUsedVehiclePayload received = DeserialisePurchase(data);
	CHECK(received.GetValue<0>() == 300);
	CHECK(received.GetValue<1>() == options);
	CHECK(received.GetValue<2>() == static_cast<ClientID>(5));
}

TEST_CASE("UsedVehiclePurchaseOptions - a refit and a schedule are part of the purchase only with the new packet in a network game")
{
	const bool networking = _networking;
	const UsedVehiclePurchaseOptions plain{};
	const UsedVehiclePurchaseOptions refit{CargoType{3}, VehicleID::Invalid(), false};
	const UsedVehiclePurchaseOptions schedule{INVALID_CARGO, VehicleID{1234}, false};
	CHECK(plain.IsPlain());
	CHECK_FALSE(refit.IsPlain());
	CHECK_FALSE(schedule.IsPlain());

	for (bool old_packet : {false, true}) {
		PurchasePacketChoice packet(old_packet);
		for (bool network_game : {false, true}) {
			_networking = network_game;
			const bool options_sent = !old_packet || !network_game;
			CHECK(CanSendUsedVehiclePurchaseOptions() == options_sent);
			CHECK(plain.CanBeSent());
			CHECK(refit.CanBeSent() == options_sent);
			CHECK(schedule.CanBeSent() == options_sent);
		}
	}
	_networking = networking;
}

TEST_CASE("UsedVehiclePurchaseOptions - options the old packet cannot carry go through the callback parameter")
{
	/* Nothing to do after a plain purchase. */
	CHECK(EncodeUsedVehicleFollowUp(UsedVehiclePurchaseOptions{}) == 0);
	CHECK(EncodeUsedVehicleFollowUp(UsedVehiclePurchaseOptions{INVALID_CARGO, VehicleID::Invalid(), true}) == 0);
	CHECK(DecodeUsedVehicleFollowUp(0) == UsedVehiclePurchaseOptions{});

	for (CargoType cargo : {CargoType{0}, CargoType{3}, CargoType{NUM_CARGO - 1}, INVALID_CARGO}) {
		for (VehicleID source : {VehicleID{0}, VehicleID{1234}, VehicleID{VehicleID::Invalid().base() - 1}, VehicleID::Invalid()}) {
			for (bool share : {false, true}) {
				const UsedVehiclePurchaseOptions options{cargo, source, share};
				if (options.IsPlain()) continue;
				const uint32_t follow_up = EncodeUsedVehicleFollowUp(options);
				CHECK(follow_up != 0);
				CHECK(DecodeUsedVehicleFollowUp(follow_up) == options);
			}
		}
	}
}
