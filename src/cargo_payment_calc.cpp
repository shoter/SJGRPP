/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file cargo_payment_calc.cpp The calculation of the cargo payment calculator. */

#include "stdafx.h"
#include "cargo_payment_calc.h"
#include "cargotype.h"
#include "economy_func.h"
#include "settings_type.h"
#include "strings_func.h"
#include "unit_conversion.h"

#include "safeguards.h"

/** Choose the first cargo when the chosen one does not exist (any more). */
void CargoPaymentCalculation::ValidateCargo()
{
	if (IsValidCargoType(this->cargo) && CargoSpec::Get(this->cargo)->IsValid()) return;
	this->cargo = _sorted_standard_cargo_specs.empty() ? INVALID_CARGO : _sorted_standard_cargo_specs.front()->Index();
}

/** Calculate the results. */
void CargoPaymentCalculation::Calculate()
{
	this->ValidateCargo();

	/* The speed is typed in whole units, also when the unit is shown with decimals. */
	const uint whole = ConvertSpeedToUnitDisplaySpeed(1 << 16, this->vehicle_type);
	const uint scale = whole == 0 ? 1 : std::max<uint>(1, (ConvertSpeedToDisplaySpeed(1 << 16, this->vehicle_type) + whole / 2) / whole);
	const uint display = ClampTo<uint>(static_cast<uint64_t>(this->speed) * scale);
	this->speed_kmhish = ConvertDisplaySpeedToKmhishSpeed(display, this->vehicle_type);
	/* The conversion rounds: take the slowest vehicle which is shown with the typed speed. */
	for (uint i = 0; i < 16 && ConvertKmhishSpeedToDisplaySpeed(this->speed_kmhish, this->vehicle_type) < display; i++) this->speed_kmhish++;

	this->ticks = GetCargoCalcTransitTicks(this->vehicle_type, this->Travelled(), this->speed_kmhish, _settings_game.vehicle.plane_speed);
	this->periods = GetCargoCalcTransitPeriods(this->ticks);
	auto income = [this](uint16_t periods) {
		if (!IsValidCargoType(this->cargo)) return Money(0);
		return GetCargoCalcIncome(this->amount, this->distance, [this, periods](uint part) {
			return GetTransportedGoodsIncome(part, this->distance, periods, this->cargo);
		});
	};
	this->income = income(this->periods);
	this->income_per_tile = GetCargoCalcIncomePerTile(static_cast<int64_t>(this->income), this->Travelled());
	this->rate_share = GetCargoCalcRateShare(static_cast<int64_t>(this->income), static_cast<int64_t>(income(0)));
}
