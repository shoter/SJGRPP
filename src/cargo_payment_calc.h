/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file cargo_payment_calc.h Calculations of the cargo payment calculator: the time cargo is in transit for a distance and a speed. */

#ifndef CARGO_PAYMENT_CALC_H
#define CARGO_PAYMENT_CALC_H

#include "core/math_func.hpp"
#include "cargo_type.h"
#include "date_type.h"
#include "economy_type.h"
#include "vehicle_type.h"

#include <algorithm>

/** Largest factor #GetTransportedGoodsIncome multiplies the distance and the amount with, before it overflows 32 bits. */
static constexpr uint CARGO_CALC_MAX_TIME_FACTOR = 512;

/**
 * Get the time a vehicle needs for a distance at a constant speed.
 * A tile along an axis is 16 steps of 192 progress. Road vehicles and ships move speed * 3/4 progress per tick
 * (#Vehicle::GetAdvanceSpeed) with a speed unit of half a km-ish/h; trains move twice per tick with a unit of a
 * km-ish/h. So all three need 2048 / speed ticks for a tile.
 * Aircraft move twice per tick, each time speed / plane_speed progress, and need 256 for a step.
 * @param type Type of the vehicle.
 * @param tiles Distance the vehicle travels, in tiles along an axis.
 * @param speed Speed of the vehicle in km-ish/h.
 * @param plane_speed Plane speed factor setting, aircraft move at 1/plane_speed of their speed.
 * @return The time in ticks; UINT32_MAX when the vehicle does not move.
 */
inline uint GetCargoCalcTransitTicks(VehicleType type, uint tiles, uint speed, uint plane_speed)
{
	if (tiles == 0) return 0;
	if (speed == 0) return UINT32_MAX;

	uint64_t needed; // Progress for the distance, times the divisor of the progress per tick.
	uint64_t per_tick;
	if (type == VehicleType::Aircraft) {
		needed = static_cast<uint64_t>(tiles) * 16 * 256 * std::max<uint>(1, plane_speed);
		per_tick = static_cast<uint64_t>(speed) * 2;
	} else {
		needed = static_cast<uint64_t>(tiles) * 16 * 192 * 4;
		per_tick = static_cast<uint64_t>(speed) * 2 * 3;
	}
	/* CeilDiv is for 32 bits only. */
	return static_cast<uint>(std::min<uint64_t>((needed + per_tick - 1) / per_tick, UINT32_MAX));
}

/**
 * Get the number of cargo aging periods of a time in transit, for a vehicle with the default cargo aging period.
 * @param ticks Time in transit, in ticks.
 * @return The number of whole periods, as counted for the payment.
 */
inline uint16_t GetCargoCalcTransitPeriods(uint ticks)
{
	return ClampTo<uint16_t>(ticks / CARGO_AGING_TICKS);
}

/**
 * Get the income of a delivery of any size, from an income function which can only take a limited amount at once.
 * The amount is paid for in equal parts, each small enough for 32 bits, as deliveries of several cargo packets are.
 * @param amount Amount of cargo.
 * @param dist Distance the cargo is paid for.
 * @param income Income of a part: income(amount of the part).
 * @return The income of the whole amount.
 */
template <typename F>
Money GetCargoCalcIncome(uint amount, uint dist, F income)
{
	if (amount == 0) return 0;
	const uint64_t limit = UINT32_MAX / CARGO_CALC_MAX_TIME_FACTOR;
	const uint part = static_cast<uint>(std::clamp<uint64_t>(limit / std::max<uint>(1, dist), 1, amount));

	Money total = static_cast<Money>(income(part)) * (amount / part);
	if (amount % part != 0) total += income(amount % part);
	return total;
}

/**
 * Get the income of a delivery for each tile the vehicle travelled.
 * @param income Income of the delivery.
 * @param travelled Distance travelled by the vehicle, in tiles.
 * @return The income per tile; the whole income when the vehicle did not travel.
 */
inline int64_t GetCargoCalcIncomePerTile(int64_t income, uint travelled)
{
	return income / std::max<uint>(1, travelled);
}

/**
 * Get the share of the full payment rate a delivery is paid with.
 * @param income Income of the delivery.
 * @param full_income Income of the same delivery without any time in transit.
 * @return The share in percent, rounded, 0 to 100.
 */
inline uint GetCargoCalcRateShare(int64_t income, int64_t full_income)
{
	if (income <= 0 || full_income <= 0) return 0;
	if (income >= full_income) return 100;
	return static_cast<uint>((static_cast<uint64_t>(income) * 100 + static_cast<uint64_t>(full_income) / 2) / static_cast<uint64_t>(full_income));
}

/** What the cargo payment calculator is asked, and its answer. */
struct CargoPaymentCalculation {
	CargoType cargo = INVALID_CARGO;               ///< Cargo which is delivered.
	VehicleType vehicle_type = VehicleType::Train; ///< Type of the vehicle.
	uint amount = 100;                             ///< Amount of cargo.
	uint distance = 100;                           ///< Distance between the stations, which is paid for.
	uint travelled = 100;                          ///< Distance travelled by the vehicle, when it is not the distance between the stations.
	bool same_distance = true;                     ///< The distance travelled is the distance between the stations.
	uint speed = 100;                              ///< Speed of the vehicle, in the velocity unit of the game.

	uint speed_kmhish = 0;                         ///< Result: the speed in km-ish/h.
	uint ticks = 0;                                ///< Result: the time in transit.
	uint16_t periods = 0;                          ///< Result: the cargo aging periods in transit.
	Money income = 0;                              ///< Result: the income of the delivery.
	Money income_per_tile = 0;                     ///< Result: the income per tile travelled.
	uint rate_share = 0;                           ///< Result: the share of the full payment rate, in percent.

	/** Get the distance travelled by the vehicle. */
	uint Travelled() const
	{
		return this->same_distance ? this->distance : this->travelled;
	}

	void ValidateCargo();
	void Calculate();
};

#endif /* CARGO_PAYMENT_CALC_H */
