/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file used_vehicle.h Used vehicle market: listings of second-hand vehicles and vehicle owner history. */

#ifndef USED_VEHICLE_H
#define USED_VEHICLE_H

#include "cargo_type.h"
#include "company_type.h"
#include "date_type.h"
#include "economy_type.h"
#include "engine_type.h"
#include "strings_type.h"
#include "tile_type.h"
#include "vehicle_type.h"

#include <string>
#include <string_view>
#include <vector>

/** One (former) owner of a vehicle. */
struct VehicleOwnerRecord {
	CompanyID company = CompanyID::Invalid(); ///< Company at the time, it may not exist any more or be reused.
	std::string custom_name;                  ///< Custom company name, empty when the generated name was used.
	StringID name_1 = STR_NULL;               ///< Generated company name string.
	uint32_t name_2 = 0;                      ///< Parameter of #name_1.
	CalTime::Date start{};                    ///< Date the company acquired the vehicle.
	CalTime::Date end{};                      ///< Date the company sold the vehicle.

	std::string GetCompanyName() const;
};

using VehicleOwnerHistory = std::vector<VehicleOwnerRecord>;

/** Owner history of a vehicle that has had other owners. */
struct VehicleOwnerInfo {
	CalTime::Date acquired{};    ///< Date the current owner acquired the vehicle.
	VehicleOwnerHistory history; ///< Previous owners, oldest first.
};

/** A used vehicle offered on the market. */
struct UsedVehicleListing {
	uint32_t id = 0;                         ///< Unique identifier of this listing.
	EngineID engine = EngineID::Invalid();   ///< Engine type of the vehicle.
	CalTime::DateDelta age{};                ///< Age of the vehicle in days.
	CompanyID seller = CompanyID::Invalid(); ///< Company that sold the vehicle, invalid for generated listings.
	std::string name;                        ///< Custom name of the vehicle, if any.
	VehicleOwnerHistory history;             ///< Previous owners, oldest first.

	Money GetPrice() const;
	uint GetDiscountPercent() const;
	uint16_t GetReliability() const;
};

struct UsedVehicleMarket {
	bool seeded = false;                      ///< Whether the initial listings were generated.
	uint32_t next_id = 1;                     ///< Identifier of the next listing.
	std::vector<UsedVehicleListing> listings; ///< All listings.
};

extern UsedVehicleMarket _used_vehicle_market;

bool IsUsedVehicleMarketEnabled();
bool IsUsedVehicleMarketEngine(EngineID engine);
bool IsUsedEngineBuildable(EngineID engine, VehicleType type, CompanyID company);
UsedVehicleListing *GetUsedVehicleListing(uint32_t id);
void RemoveUsedVehicleListing(uint32_t id);

uint GetUsedVehicleDiscountPercent(Money used_price, Money new_price);
int GetUsedVehicleMaxAgeYears(CalTime::DateDelta life_length, CalTime::DateDelta since_intro);
CargoType GetUsedVehicleRefitCargo(CargoType cargo_filter);

bool IsOldUsedVehiclePurchasePacketRevision(std::string_view revision);

/**
 * Whether the command to buy a used vehicle is sent as before a refit and a schedule could be bought with it: without them.
 * Set for the one version name which builds with either packet share, so that all of them understand each other.
 */
extern bool _used_vehicle_purchase_old_packet;

bool CanSendUsedVehiclePurchaseOptions();

/** What a used vehicle is bought with, besides the vehicle itself. */
struct UsedVehiclePurchaseOptions {
	CargoType cargo = INVALID_CARGO;                  ///< Cargo to refit the vehicle to, or #INVALID_CARGO to leave it as it is.
	VehicleID schedule_source = VehicleID::Invalid(); ///< Vehicle to take the orders and the timetable of, or #VehicleID::Invalid() for none.
	bool share_schedule = false;                      ///< Share the orders with #schedule_source instead of copying them.

	/** Whether the vehicle is bought as it is: without a refit and without a schedule. */
	bool IsPlain() const { return this->cargo == INVALID_CARGO && this->schedule_source == VehicleID::Invalid(); }

	/**
	 * Whether the command can carry these options.
	 * The old packet holds none; in a network game they are sent as commands of their own once the vehicle is bought.
	 */
	bool CanBeSent() const { return this->IsPlain() || CanSendUsedVehiclePurchaseOptions(); }

	bool operator==(const UsedVehiclePurchaseOptions &) const = default;

	template <typename T>
	void Serialise(T &&buffer) const
	{
		if (_used_vehicle_purchase_old_packet) return;
		buffer.Send_generic(this->cargo);
		buffer.Send_generic(this->schedule_source);
		buffer.Send_generic(this->share_schedule);
	}

	template <typename T, typename V>
	bool Deserialise(T &buffer, V &&default_string_validation)
	{
		if (_used_vehicle_purchase_old_packet) {
			*this = UsedVehiclePurchaseOptions{};
			return true;
		}
		buffer.Recv_generic(this->cargo, default_string_validation);
		buffer.Recv_generic(this->schedule_source, default_string_validation);
		buffer.Recv_generic(this->share_schedule, default_string_validation);
		return true;
	}

	void fmt_format_value(struct format_target &output) const;
};

uint32_t EncodeUsedVehicleFollowUp(const UsedVehiclePurchaseOptions &options);
UsedVehiclePurchaseOptions DecodeUsedVehicleFollowUp(uint32_t follow_up);
void PostUsedVehicleFollowUp(VehicleID veh, uint32_t follow_up);

void InitializeUsedVehicleMarket();
void UsedVehicleMarketDailyLoop();
void UsedVehicleMarketYearlyLoop();

const VehicleOwnerInfo *GetVehicleOwnerInfo(VehicleID veh);
VehicleOwnerInfo &GetOrCreateVehicleOwnerInfo(VehicleID veh);
void RemoveVehicleOwnerInfo(VehicleID veh);
CalTime::Date GetVehicleAcquiredDate(const struct Vehicle *v);
VehicleOwnerRecord MakeVehicleOwnerRecord(CompanyID company, CalTime::Date start, CalTime::Date end);
void RecordVehicleOwnerChange(struct Vehicle *v, CompanyID new_owner);

/** Data of a vehicle collected before selling it to the market. */
struct UsedVehicleSaleCandidate {
	EngineID engine;
	CalTime::DateDelta age;
	CompanyID seller;
	std::string name;
	VehicleOwnerHistory history;
};

void CollectUsedVehicleSaleCandidates(const struct Vehicle *v, bool sell_chain, std::vector<UsedVehicleSaleCandidate> &out);
void AddUsedVehicleListings(std::vector<UsedVehicleSaleCandidate> &&candidates);

void InvalidateUsedVehicleWindows();
void ShowBuyUsedVehicleWindow(TileIndex tile, VehicleType type);

#endif /* USED_VEHICLE_H */
