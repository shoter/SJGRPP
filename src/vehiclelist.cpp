/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file vehiclelist.cpp Lists of vehicles. */

#include "stdafx.h"
#include "train.h"
#include "vehicle_func.h"
#include "vehiclelist.h"
#include "vehiclelist_func.h"
#include "group.h"
#include "tracerestrict.h"
#include "core/serialisation.hpp"
#include "rev.h"

#include "safeguards.h"

/**
 * Pack a VehicleListIdentifier in 32 bits so it can be used as unique WindowNumber.
 * @return The window number.
 */
uint32_t VehicleListIdentifier::Pack() const
{
	/* The company uses bits 28..31 and bit 22 as the 5th bit. */
	uint32_t c = this->company == OWNER_NONE ? 0x1F : this->company.base();
	static_assert(MAX_COMPANIES < 0x1F);
	assert(c < (1 << 5));
	assert(to_underlying(this->vtype) < (1 << 2));
	assert(this->index < (1 << 20));
	assert(this->type < VehicleListType::End);
	static_assert(to_underlying(VehicleListType::End) <= (1 << 3));

	return GB(c, 0, 4) << 28 | GB(c, 4, 1) << 22 | to_underlying(this->type) << 23 | to_underlying(this->vtype) << 26 | this->index;
}

/**
 * Unpack a VehicleListIdentifier from a single uint32.
 * @param data The data to unpack.
 * @return true iff the data was valid (enough).
 */
bool VehicleListIdentifier::UnpackIfValid(uint32_t data)
{
	uint8_t c     = GB(data, 28, 4) | GB(data, 22, 1) << 4;
	this->company = c == 0x1F ? OWNER_NONE : (CompanyID)c;
	this->type    = (VehicleListType)GB(data, 23, 3);
	this->vtype   = (VehicleType)GB(data, 26, 2);
	this->index   = GB(data, 0, 20);

	return this->type < VehicleListType::End;
}

/**
 * Decode a packed vehicle list identifier into a new one.
 * @param data The data to unpack.
 */
/* static */ VehicleListIdentifier VehicleListIdentifier::UnPack(uint32_t data)
{
	VehicleListIdentifier result;
	[[maybe_unused]] bool ret = result.UnpackIfValid(data);
	assert(ret);
	return result;
}

void VehicleListIdentifier::fmt_format_value(format_target &output) const
{
	output.format("vli({}, {}, {}, {})", this->type, this->vtype, this->company, this->index);
}

/**
 * Generate a list of vehicles inside a depot.
 * @param type    Type of vehicle
 * @param tile    The tile the depot is located on
 * @param engines Pointer to list to add vehicles to
 * @param wagons  Pointer to list to add wagons to (can be nullptr)
 * @param individual_wagons If true add every wagon to \a wagons which is not attached to an engine. If false only add the first wagon of every row.
 */
void BuildDepotVehicleList(VehicleType type, TileIndex tile, VehicleList *engines, VehicleList *wagons, bool individual_wagons)
{
	engines->clear();
	if (wagons != nullptr && wagons != engines) wagons->clear();

	for (Vehicle *v : VehiclesOnTile(tile, type)) {
		if (!v->IsInDepot()) continue;

		if (type == VehicleType::Train) {
			const Train *t = Train::From(v);
			if (wagons != nullptr && t->First()->IsFreeWagon()) {
				if (!t->IsArticulatedPart() && (individual_wagons || t->IsFreeWagon())) wagons->push_back(t);
				continue;
			}
		}

		if (v->IsMovingFront()) engines->push_back(v->First());
	}
}

/** Cargo filter functions */
bool VehicleCargoFilter(const Vehicle *v, const CargoType cid)
{
	if (cid == CargoFilterCriteria::CF_ANY) {
		return true;
	} else if (cid == CargoFilterCriteria::CF_NONE) {
		for (const Vehicle *w = v; w != nullptr; w = w->Next()) {
			if (w->cargo_cap > 0) {
				return false;
			}
		}
		return true;
	} else if (cid == CargoFilterCriteria::CF_FREIGHT) {
		bool have_capacity = false;
		for (const Vehicle *w = v; w != nullptr; w = w->Next()) {
			if (w->cargo_cap) {
				if (IsCargoInClass(w->cargo_type, CargoClass::Passengers)) {
					return false;
				} else {
					have_capacity = true;
				}
			}
		}
		return have_capacity;
	} else {
		for (const Vehicle *w = v; w != nullptr; w = w->Next()) {
			if (w->cargo_cap > 0 && w->cargo_type == cid) {
				return true;
			}
		}
		return false;
	}
}

/**
 * Test whether builds with this version name send cargo filters as the old single byte.
 * Release builds from before and after the filter could hold several cargoes share the name "sjgrpp-0.73.5",
 * so servers and clients of that name cannot refuse each other and all have to use the packet of the oldest.
 * Any other version name is only shared by builds which know the new packet.
 * @param revision Version name of a build.
 * @return true iff builds of that name use the old packet.
 */
bool IsOldCargoFilterPacketRevision(std::string_view revision)
{
	return revision == "sjgrpp-0.73.5";
}

bool _vehicle_list_cargo_filter_old_packet = IsOldCargoFilterPacketRevision(_openttd_revision);

/**
 * Get the selected criteria when it can be given as a single value.
 * @return The special criteria or the only selected cargo, or INVALID_CARGO when more than one cargo is selected.
 */
CargoType VehicleListCargoFilter::GetSingle() const
{
	if (this->cargoes.None()) return this->special;
	if (this->IsMultiple()) return INVALID_CARGO;
	return *this->cargoes.begin();
}

/**
 * Add a cargo to the selected cargoes, or remove it when it is selected already.
 * The special criteria cannot be combined: toggling one selects only that one.
 * Removing the last cargo leaves a filter which lets every vehicle through.
 * @param criteria Cargo type or special criteria.
 */
void VehicleListCargoFilter::Toggle(CargoType criteria)
{
	if (criteria >= NUM_CARGO) {
		*this = VehicleListCargoFilter(criteria);
		return;
	}
	this->cargoes.Flip(criteria);
	this->special = CargoFilterCriteria::CF_ANY;
}

/**
 * Test whether a vehicle passes this filter.
 * @param v Front of the vehicle.
 * @return true iff the vehicle fits the special criteria, or carries every selected cargo.
 */
bool VehicleListCargoFilter::Matches(const Vehicle *v) const
{
	if (this->cargoes.None()) return VehicleCargoFilter(v, this->special);

	CargoTypes carried{};
	for (const Vehicle *w = v; w != nullptr; w = w->Next()) {
		if (w->cargo_cap > 0 && w->cargo_type < NUM_CARGO) carried.Set(w->cargo_type);
	}
	return carried.All(this->cargoes);
}

void VehicleListCargoFilter::fmt_format_value(format_target &output) const
{
	output.format("cargo_filter({}, {:X})", to_underlying(this->special), this->cargoes.base());
}

/**
 * Generate a list of vehicles based on window type.
 * @param list Pointer to list to add vehicles to
 * @param vli  The identifier of this vehicle list.
 * @param cargo_filter Cargo filter
 * @return false if invalid list is requested
 */
bool GenerateVehicleSortList(VehicleList *list, const VehicleListIdentifier &vli, const VehicleListCargoFilter &cargo_filter)
{
	list->clear();

	auto add_veh = [&](const Vehicle *v) {
		if (cargo_filter.Matches(v)) list->push_back(v);
	};

	auto fill_all_vehicles = [&]() {
		for (const Vehicle *v : Vehicle::IterateTypeFrontOnly(vli.vtype)) {
			if (!HasBit(v->subtype, GVSF_VIRTUAL) && v->owner == vli.company && v->IsPrimaryVehicle()) {
				add_veh(v);
			}
		}
	};

	switch (vli.type) {
		case VehicleListType::Station:
			FindVehiclesWithOrder(
				[&vli](const Vehicle *v) { return v->type == vli.vtype; },
				[&vli](const Order *order) { return (order->IsType(OT_GOTO_STATION) || order->IsType(OT_GOTO_WAYPOINT) || order->IsType(OT_IMPLICIT)) && order->GetDestination() == vli.ToStationID(); },
				[&add_veh](const Vehicle *v) { add_veh(v); }
			);
			break;

		case VehicleListType::VehicleSharedOrders: {
			/* Add all vehicles from this vehicle's shared order list */
			const Vehicle *v = Vehicle::GetIfValid(vli.ToVehicleID());
			if (v == nullptr || v->type != vli.vtype || !v->IsPrimaryVehicle()) return false;

			for (; v != nullptr; v = v->NextShared()) {
				add_veh(v);
			}
			break;
		}

		case VehicleListType::Group:
			if (vli.index != ALL_GROUP) {
				for (const Vehicle *v : Vehicle::IterateTypeFrontOnly(vli.vtype)) {
					if (!HasBit(v->subtype, GVSF_VIRTUAL) && v->IsPrimaryVehicle() &&
							v->owner == vli.company && GroupIsInGroup(v->group_id, vli.ToGroupID())) {
						add_veh(v);
					}
				}
				break;
			}
			fill_all_vehicles();
			break;

		case VehicleListType::Company:
			fill_all_vehicles();
			break;

		case VehicleListType::Depot:
			FindVehiclesWithOrder(
				[&vli](const Vehicle *v) { return v->type == vli.vtype; },
				[&vli](const Order *order) { return order->IsType(OT_GOTO_DEPOT) && !(order->GetDepotActionType() & ODATFB_NEAREST_DEPOT) && order->GetDestination() == vli.ToDestinationID(); },
				[&add_veh](const Vehicle *v) { add_veh(v); }
			);
			break;

		case VehicleListType::Slot: {
			if (vli.index == ALL_TRAINS_TRACE_RESTRICT_SLOT_ID) {
				fill_all_vehicles();
			} else {
				const TraceRestrictSlot *slot = TraceRestrictSlot::GetIfValid(vli.index);
				if (slot == nullptr) return false;
				for (VehicleID id : slot->occupants) {
					add_veh(Vehicle::Get(id));
				}
			}
			break;
		}

		case VehicleListType::SingleVehicle: {
			const Vehicle *v = Vehicle::GetIfValid(vli.index);
			if (v != nullptr) add_veh(v);
			break;
		}

		default: return false;
	}

	return true;
}
