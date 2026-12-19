/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file vehiclelist.h Functions and type for generating vehicle lists. */

#ifndef VEHICLELIST_H
#define VEHICLELIST_H

#include "cargo_type.h"
#include "company_type.h"
#include "depot_type.h"
#include "group_type.h"
#include "order_type.h"
#include "station_type.h"
#include "tile_type.h"
#include "tracerestrict_id_type.h"
#include "vehicle_type.h"
#include "window_type.h"
#include <vector>

/** Vehicle List type flags */
enum class VehicleListType : uint8_t {
	Company, ///< Index is the company.
	VehicleSharedOrders, ///< Index is the first vehicle of the shared orders.
	Station, ///< Index is the station.
	Depot, ///< Index is the destination (station for hangar of aircraft, depot for others)
	Group, ///< Index is the group.
	Slot,
	SingleVehicle,
	End, ///< End marker
};

template <typename T>
concept VehicleListIdentifierValidType = (std::is_same_v<T, CompanyID> || std::is_same_v<T, DestinationID> || std::is_same_v<T, GroupID> ||
		std::is_same_v<T, StationID> || std::is_same_v<T, VehicleID> || std::is_same_v<T, DepotID> || std::is_same_v<T, TraceRestrictSlotID>) && !std::is_integral_v<T>;

/** The information about a vehicle list. */
struct VehicleListIdentifier {
	VehicleListType type; ///< The type of vehicle list.
	VehicleType vtype;    ///< The vehicle type associated with this list.
	CompanyID company;    ///< The company associated with this list.
	uint32_t index;       ///< A vehicle list type specific index.

	uint32_t Pack() const;
	bool UnpackIfValid(uint32_t data);
	static VehicleListIdentifier UnPack(uint32_t data);

	static VehicleType UnPackVehicleType(uint32_t data)
	{
		return (VehicleType)GB(data, 26, 2);
	}

	using WindowNumber = int32_t;
	WindowNumber ToWindowNumber() const { return (WindowNumber)this->Pack(); }

	template <typename T>
	void Serialise(T &&buffer) const { buffer.Send_uint32(this->Pack()); }

	template <typename T, typename V>
	bool Deserialise(T &buffer, V &&default_string_validation) { return this->UnpackIfValid(buffer.Recv_uint32()); }

	void fmt_format_value(struct format_target &output) const;

	constexpr CompanyID ToCompanyID() const { assert(this->type == VehicleListType::Company); return CompanyID(this->index); }
	constexpr DestinationID ToDestinationID() const { assert(this->type == VehicleListType::Depot); return DestinationID(this->index); }
	constexpr GroupID ToGroupID() const { assert(this->type == VehicleListType::Group); return GroupID(this->index); }
	constexpr StationID ToStationID() const { assert(this->type == VehicleListType::Station); return StationID(this->index); }
	constexpr VehicleID ToVehicleID() const { assert(this->type == VehicleListType::VehicleSharedOrders); return VehicleID(this->index); }
	constexpr TraceRestrictSlotID ToSlotID() const { assert(this->type == VehicleListType::Slot); return TraceRestrictSlotID(static_cast<TraceRestrictSlotID::BaseType>(this->index)); }

	constexpr void SetIndex(uint32_t index) { this->index = index; }
	constexpr void SetIndex(VehicleListIdentifierValidType auto index) { this->index = index.base(); }

	/**
	 * Create a simple vehicle list.
	 * @param type    List type.
	 * @param vtype   Vehicle type associated with this list.
	 * @param company Company associated with this list.
	 * @param index   Optional type specific index.
	 */
	VehicleListIdentifier(VehicleListType type, VehicleType vtype, CompanyID company, uint index = 0) :
		type(type), vtype(vtype), company(company), index(index) {}

	VehicleListIdentifier(VehicleListType type, VehicleType vtype, CompanyID company, VehicleListIdentifierValidType auto index) :
		type(type), vtype(vtype), company(company), index(index.base()) {}

	VehicleListIdentifier() = default;
};

/** A list of vehicles. */
typedef std::vector<const Vehicle *> VehicleList;

bool VehicleCargoFilter(const Vehicle *v, const CargoType cid);

bool IsOldCargoFilterPacketRevision(std::string_view revision);

/**
 * Whether cargo filters are sent in commands as the single byte used before several cargoes could be selected.
 * Set for the one version name which builds with either packet share, so that all of them understand each other.
 */
extern bool _vehicle_list_cargo_filter_old_packet;

/**
 * Cargo filter of a vehicle list.
 * This is either one of the special criteria of CargoFilterCriteria (any, freight, none),
 * or a set of cargoes, of which a vehicle has to carry every one.
 */
struct VehicleListCargoFilter {
	CargoType special = CargoFilterCriteria::CF_ANY; ///< Special criteria, only used when \c cargoes is empty.
	CargoTypes cargoes{};                            ///< Cargoes which a vehicle has to carry all of.

	VehicleListCargoFilter() = default;

	/**
	 * Create a filter for a single cargo, or for one of the special criteria.
	 * @param criteria Cargo type or special criteria.
	 */
	VehicleListCargoFilter(CargoType criteria)
	{
		if (criteria < NUM_CARGO) {
			this->cargoes.Set(criteria);
		} else {
			this->special = criteria;
		}
	}

	/** Whether this filter lets every vehicle through. */
	bool IsAny() const { return this->cargoes.None() && this->special == CargoFilterCriteria::CF_ANY; }

	/** Whether more than one cargo is selected. */
	bool IsMultiple() const { return this->cargoes.Count() > 1; }

	/**
	 * Whether a command can carry this filter.
	 * The old packet holds one cargo or special criteria; the actions on a list with more selected are not offered.
	 */
	bool CanBeSent() const { return !_vehicle_list_cargo_filter_old_packet || !this->IsMultiple(); }

	CargoType GetSingle() const;
	void Toggle(CargoType criteria);
	bool Matches(const Vehicle *v) const;

	bool operator==(const VehicleListCargoFilter &) const = default;

	template <typename T>
	void Serialise(T &&buffer) const
	{
		if (_vehicle_list_cargo_filter_old_packet) {
			buffer.Send_uint8(to_underlying(this->GetSingle()));
			return;
		}
		buffer.Send_uint8(to_underlying(this->special));
		buffer.Send_uint64(this->cargoes.base());
	}

	template <typename T, typename V>
	bool Deserialise(T &buffer, V &&default_string_validation)
	{
		if (_vehicle_list_cargo_filter_old_packet) {
			*this = VehicleListCargoFilter(static_cast<CargoType>(buffer.Recv_uint8()));
			return true;
		}
		this->special = static_cast<CargoType>(buffer.Recv_uint8());
		this->cargoes = CargoTypes{buffer.Recv_uint64()};
		if (this->cargoes.Any()) this->special = CargoFilterCriteria::CF_ANY;
		return true;
	}

	void fmt_format_value(struct format_target &output) const;
};

bool GenerateVehicleSortList(VehicleList *list, const VehicleListIdentifier &identifier, const VehicleListCargoFilter &cargo_filter = {});
void BuildDepotVehicleList(VehicleType type, TileIndex tile, VehicleList *engine_list, VehicleList *wagon_list, bool individual_wagons = false);
uint GetUnitNumberDigits(VehicleList &vehicles);

#endif /* VEHICLELIST_H */
