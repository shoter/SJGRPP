/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_route_estimate.h Estimate of the yearly profit of a new route, for the MCP server. */

#ifndef MCP_ROUTE_ESTIMATE_H
#define MCP_ROUTE_ESTIMATE_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

/** What the estimate needs to know of a route and of the vehicle for it. */
struct McpRouteInput {
	std::array<uint64_t, 2> cargo_per_year{}; ///< Cargo there is to transport in a year, there and back.
	uint32_t capacity = 0;                    ///< Cargo a vehicle takes in one direction.
	uint32_t max_vehicles = 1;                ///< Largest number of vehicles.
	uint64_t round_trip_ticks = 0;            ///< Time of a trip there and back, with loading and unloading.
	uint64_t year_ticks = 0;                  ///< Length of a year.
	int64_t income_per_load = 0;              ///< Payment for one full vehicle in one direction.
	int64_t running_cost_per_year = 0;        ///< Running costs of a vehicle.
};

/** The estimate of a route. */
struct McpRouteEstimate {
	uint32_t vehicles = 0;                ///< Number of vehicles.
	double round_trips_per_year = 0;      ///< Trips there and back of each vehicle.
	uint64_t transported_per_year = 0;    ///< Cargo transported by all vehicles, in both directions.
	int64_t income_per_year = 0;          ///< Payment for all vehicles.
	int64_t running_costs_per_year = 0;   ///< Running costs of all vehicles.

	int64_t Profit() const { return this->income_per_year - this->running_costs_per_year; }
};

/**
 * Estimate what a route earns in a year.
 * There are as many vehicles as can be filled in the direction with the most cargo, but at least one.
 * @param in The route.
 * @return The estimate, without vehicles if the route is not possible.
 */
inline McpRouteEstimate McpEstimateRoute(const McpRouteInput &in)
{
	McpRouteEstimate out;
	if (in.capacity == 0 || in.round_trip_ticks == 0 || in.max_vehicles == 0) return out;

	out.round_trips_per_year = static_cast<double>(in.year_ticks) / in.round_trip_ticks;
	const double per_vehicle = out.round_trips_per_year * in.capacity;
	const double full = std::max(in.cargo_per_year[0], in.cargo_per_year[1]) / std::max(per_vehicle, 1e-9);
	out.vehicles = static_cast<uint32_t>(std::clamp<double>(full, 1, in.max_vehicles));

	double transported = 0;
	for (uint64_t cargo : in.cargo_per_year) transported += std::min<double>(static_cast<double>(cargo), per_vehicle * out.vehicles);
	out.transported_per_year = static_cast<uint64_t>(transported);
	out.income_per_year = static_cast<int64_t>(transported / in.capacity * in.income_per_load);
	out.running_costs_per_year = in.running_cost_per_year * out.vehicles;
	return out;
}

/**
 * Estimate when a stockpile is full.
 * @param waiting Amount there is now.
 * @param full_at Amount from which on it is full, if there is one.
 * @param change Change in a month.
 * @return The number of months with one decimal, nothing if it will not be full.
 */
inline std::optional<double> McpMonthsUntilFull(uint32_t waiting, std::optional<uint32_t> full_at, double change)
{
	if (!full_at.has_value()) return std::nullopt;
	if (waiting >= *full_at) return 0;
	if (change <= 0) return std::nullopt;
	return std::round((*full_at - waiting) / change * 10) / 10;
}

#endif /* MCP_ROUTE_ESTIMATE_H */
