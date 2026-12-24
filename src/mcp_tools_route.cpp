/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_route.cpp Tool of the MCP server which looks for new routes. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "mcp_tools_road.h"
#include "mcp_route_estimate.h"
#include "cargo_payment_calc.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "date_func.h"
#include "depot_base.h"
#include "depot_map.h"
#include "economy_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "house.h"
#include "industry.h"
#include "map_func.h"
#include "newgrf_airport.h"
#include "rail.h"
#include "road.h"
#include "road_func.h"
#include "road_map.h"
#include "sector_func.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_func.h"
#include "strings_func.h"
#include "tile_cmd.h"
#include "tilearea_type.h"
#include "town.h"
#include "town_map.h"
#include "water_map.h"

#include "table/strings.h"

#include <cmath>
#include <map>
#include <set>

#include "safeguards.h"

static constexpr uint ROUTE_SPEED_PERCENT = MCP_AVERAGE_SPEED_PERCENT; ///< Average speed of vehicles, of their maximum speed.
static constexpr uint ROUTE_DETOUR_PERCENT = 120;   ///< Length of the way, of the distance; not for aircraft.
static constexpr uint ROUTE_RATING_PERCENT = 60;    ///< Share of the cargo which a station gets.
static constexpr uint ROUTE_TOWN_PERCENT = 25;      ///< Share of a town within the catchment of a station.
static constexpr uint ROUTE_WATER_DISTANCE = 6;     ///< Ships are only considered with water at most this many tiles away.
static constexpr uint ROUTE_MIN_POPULATION = 1000;  ///< Towns must have this many inhabitants to be a destination of goods, food and water.

static constexpr size_t MAX_REFINED = 40;           ///< Largest number of routes for which roads are looked for, if fewer are asked for.
static constexpr size_t MAX_ROAD_NODES = 60'000;    ///< Size of the search for the roads of one of them.
static constexpr double INFRASTRUCTURE_YEARS = 10;  ///< Years over which the cost of infrastructure is spread when routes are compared.

/** A vehicle which can be bought for a cargo. */
struct RouteVehicle {
	VehicleType type = VehicleType::Invalid;
	EngineID engine = EngineID::Invalid();
	EngineID wagon = EngineID::Invalid(); ///< Wagons of a train.
	uint wagons = 0;       ///< Number of wagons.
	uint capacity = 0;     ///< Capacity of all.
	uint speed = 0;        ///< Maximum speed in km-ish/h.
	uint loading_ticks = 0; ///< Time to load or unload it.
	uint range = 0;        ///< Range of aircraft, 0 for any.
	Money price = 0;
	Money running_cost = 0; ///< For a year.
	RoadType road_type = INVALID_ROADTYPE; ///< Of road vehicles.
	RailType rail_type = INVALID_RAILTYPE; ///< Of trains: rails on which they can run.

	bool IsTram() const { return this->type == VehicleType::Road && RoadTypeIsTram(this->road_type); }
};

/** A town or an industry. */
struct RoutePlace {
	bool town;
	uint id;
	TileIndex tile;
	std::vector<std::pair<CargoType, uint>> supply{}; ///< Cargo a new station gets in a month.
	CargoTypes accepts{};
	bool near_water = false;
	bool is_near = true;                            ///< Close enough to the place in the arguments.

	uint Supply(CargoType cargo) const
	{
		for (const auto &[c, amount] : this->supply) {
			if (c == cargo) return amount;
		}
		return 0;
	}
};

/** A route which was found. */
struct Route {
	double value = 0;    ///< Value to sort by.
	uint from = 0;       ///< Index of the place.
	uint to = 0;         ///< Index of the place.
	CargoType cargo = INVALID_CARGO;
	uint distance = 0;
	uint vehicle = 0;    ///< Index in the vehicles for the cargo.
	McpRouteEstimate estimate{};
	Money infrastructure = 0;       ///< Cost of what has to be built, if it is asked for.
	std::optional<uint> length{};   ///< Length of the way over existing roads, if there is one.
};

/** Get the time of loading a vehicle whose parts load at the same time. */
static uint LoadingTicks(const Engine *e, uint capacity)
{
	/* The time between two steps of loading, as in LoadUnloadVehicle. */
	static constexpr uint STEP_TICKS[] = {40, 20, 10, 20};
	return CeilDiv(capacity, std::max<uint>(1, e->info.load_amount)) * STEP_TICKS[to_underlying(e->type)];
}

/** Get the length of a year in ticks, for vehicles. */
static uint64_t RouteYearTicks()
{
	return static_cast<uint64_t>(DAYS_IN_YEAR) * DAY_TICKS * DayLengthFactor();
}

/** Get the income of a full load. */
static int64_t IncomePerLoad(uint capacity, CargoType cargo, uint distance, uint ticks)
{
	return static_cast<int64_t>(GetCargoCalcIncome(capacity, distance, [&](uint part) {
		return GetTransportedGoodsIncome(part, distance, GetCargoCalcTransitPeriods(ticks), cargo);
	}));
}

/**
 * Estimate a route with a vehicle.
 * @param length Length of the way if it is known.
 */
static McpRouteEstimate EstimateRoute(const RouteVehicle &rv, CargoType cargo, uint distance, std::array<uint64_t, 2> cargo_per_year, uint max_vehicles, std::optional<uint> length = std::nullopt)
{
	const uint travelled = length.has_value() ? *length : rv.type == VehicleType::Aircraft ? distance : distance * ROUTE_DETOUR_PERCENT / 100;
	const uint ticks = GetCargoCalcTransitTicks(rv.type, travelled, std::max<uint>(1, rv.speed * ROUTE_SPEED_PERCENT / 100), _settings_game.vehicle.plane_speed);

	McpRouteInput in;
	in.cargo_per_year = cargo_per_year;
	in.capacity = rv.capacity;
	in.max_vehicles = max_vehicles;
	/* It is loaded and unloaded once for each direction with cargo. */
	in.round_trip_ticks = 2ULL * ticks + 2ULL * rv.loading_ticks * (cargo_per_year[1] != 0 ? 2 : 1);
	in.year_ticks = RouteYearTicks();
	in.income_per_load = IncomePerLoad(rv.capacity, cargo, distance, ticks);
	in.running_cost_per_year = static_cast<int64_t>(rv.running_cost);
	return McpEstimateRoute(in);
}

/** Get the cost of a stop for road vehicles. */
static Money RoadStopPrice(CargoType cargo)
{
	return _price[IsCargoInClass(cargo, CargoClass::Passengers) ? Price::BuildStationBus : Price::BuildStationTruck];
}

/** Get the cost of stations at both ends and a depot. */
static Money StationsPrice(const RouteVehicle &rv, CargoType cargo, uint train_length)
{
	switch (rv.type) {
		case VehicleType::Train: return (_price[Price::BuildStationRail] + _price[Price::BuildStationRailLength] * train_length) * 2 + _price[Price::BuildDepotTrain];
		case VehicleType::Road: return RoadStopPrice(cargo) * 2 + _price[Price::BuildDepotRoad];
		case VehicleType::Ship: return _price[Price::BuildStationDock] * 2 + _price[Price::BuildDepotShip];
		case VehicleType::Aircraft: {
			uint smallest = 0;
			for (uint8_t i = 0; i < NUM_AIRPORTS; i++) {
				const AirportSpec *as = AirportSpec::Get(i);
				if (!as->IsAvailable()) continue;
				const uint size = as->size_x * as->size_y;
				if (smallest == 0 || size < smallest) smallest = size;
			}
			return _price[Price::BuildStationAirport] * smallest * 2;
		}
		default: return 0;
	}
}

/** Get the cost of a straight way on free and flat land. */
static Money WayPrice(const RouteVehicle &rv, uint distance)
{
	const int64_t tiles = distance * ROUTE_DETOUR_PERCENT / 100;
	if (rv.type == VehicleType::Train && rv.rail_type != INVALID_RAILTYPE) return RailBuildCost(rv.rail_type) * tiles;
	if (rv.type == VehicleType::Road) {
		const McpRoadUser user(rv.road_type);
		return RoadBuildCost(user.build_type == INVALID_ROADTYPE ? rv.road_type : user.build_type) * 2 * tiles;
	}
	return 0;
}

/** Search for the routes which earn the most. */
struct FindRoutesJob final : McpToolJob {
	std::vector<RoutePlace> places;
	std::vector<std::vector<uint>> takers;           ///< For each cargo: the places which accept it.
	std::vector<std::vector<RouteVehicle>> vehicles; ///< For each cargo: the best vehicle of each type.
	std::vector<std::vector<Money>> vehicles_stations; ///< For each of these vehicles: the cost of stations and a depot.
	std::vector<Route> best;                         ///< The best routes, as a heap with the worst first.
	std::optional<Route> of_source;                  ///< The best route of the current place and cargo.
	std::string sort;
	uint min_distance;
	uint max_distance;
	uint max_vehicles;
	size_t limit;
	bool all_destinations;
	bool infrastructure;      ///< Whether the cost of infrastructure counts.
	uint train_length;
	size_t shown;             ///< Number of routes in the result.
	uint64_t compared = 0;
	size_t refined = 0;       ///< Number of the best routes for which roads were looked for.
	std::unique_ptr<McpRoadPathFinder> roads; ///< The search for roads of the current one of them.

	size_t water_checked = 0; ///< Number of places of which the water was looked for.
	size_t source = 0;        ///< Current place.
	size_t cargo_index = 0;   ///< Current cargo of the place.
	size_t taker_index = 0;   ///< Current destination of the cargo.

	FindRoutesJob(const McpArgs &args) :
			takers(NUM_CARGO), vehicles(NUM_CARGO), vehicles_stations(NUM_CARGO), sort(args.Str("sort_by", "profit")),
			min_distance(static_cast<uint>(args.Int("min_length", 20))), max_distance(static_cast<uint>(args.Int("max_length", 300))),
			max_vehicles(static_cast<uint>(args.Int("max_vehicles", 20))), limit(static_cast<size_t>(args.Int("limit", 20))), all_destinations(args.Bool("all_destinations", false)),
			infrastructure(args.Bool("include_infrastructure_cost", false)), train_length(static_cast<uint>(args.Int("train_length", 5))), shown(limit)
	{
		/* The roads are only looked for between the places of the best routes, which then change their order. */
		if (this->infrastructure) this->limit = std::max(this->shown, std::min<size_t>(this->shown * 2, MAX_REFINED));
		if (this->min_distance > this->max_distance) throw McpToolError{"The argument 'min_length' is larger than 'max_length'"};
		const std::optional<CompanyID> asked_company = McpCompanyArg(args);
		const CompanyID buyer = asked_company.has_value() ? *asked_company : _local_company;
		if (!Company::IsValidID(buyer)) throw McpToolError{"The player has no company, so give the argument 'company'"};

		const std::optional<CargoType> cargo = McpCargoArg(args);
		const std::optional<VehicleType> type = McpVehicleTypeArg(args);
		bool any = false;
		for (const CargoSpec *cs : _sorted_standard_cargo_specs) {
			if (cargo.has_value() && cs->Index() != *cargo) continue;
			this->FindVehicles(cs->Index(), type, buyer);
			any |= !this->vehicles[cs->Index()].empty();
		}
		if (!any) throw McpToolError{"The company can buy no vehicle for this"};
		this->FindPlaces(args);
	}

	/** Find the vehicle of each type which earns the most with a cargo, at the middle of the distances which are asked for. */
	void FindVehicles(CargoType cargo, std::optional<VehicleType> type, CompanyID buyer)
	{
		/* Trams are a type of their own when their tracks have to be paid. */
		std::array<std::optional<std::pair<int64_t, RouteVehicle>>, to_underlying(VehicleType::CompanyEnd) + 1> found;
		const uint distance = (this->min_distance + this->max_distance) / 2;
		auto consider = [&](const RouteVehicle &rv) {
			if (rv.capacity == 0 || rv.speed == 0) return;
			const uint at = rv.range != 0 ? std::min(distance, rv.range) : distance;
			const int64_t profit = EstimateRoute(rv, cargo, std::max(1U, at), {UINT32_MAX, 0}, 1).Profit();
			auto &current = found[this->infrastructure && rv.IsTram() ? to_underlying(VehicleType::CompanyEnd) : to_underlying(rv.type)];
			if (!current.has_value() || profit > current->first) current = std::pair(profit, rv);
		};

		std::vector<const Engine *> wagons;
		std::vector<const Engine *> locomotives;
		for (const Engine *e : Engine::Iterate()) {
			if (e->type >= VehicleType::CompanyEnd || !e->IsEnabled()) continue;
			if (type.has_value() && e->type != *type) continue;
			if (!IsEngineBuildable(e->index, e->type, buyer)) continue;
			if (e->type == VehicleType::Train) {
				const bool wagon = e->VehInfo<RailVehicleInfo>().railveh_type == RailVehicleType::Wagon;
				if (!wagon) {
					locomotives.push_back(e);
				} else if (McpEngineCapacity(e, cargo) != 0) {
					wagons.push_back(e);
				}
				continue;
			}
			const uint capacity = McpEngineCapacity(e, cargo);
			consider({e->type, e->index, EngineID::Invalid(), 0, capacity, e->GetDisplayMaxSpeed(), LoadingTicks(e, capacity), e->type == VehicleType::Aircraft ? e->GetRange() : 0U, e->GetCost(), e->GetRunningCost(),
					e->type == VehicleType::Road ? e->VehInfo<RoadVehicleInfo>().roadtype : INVALID_ROADTYPE});
		}

		for (const Engine *e : locomotives) {
			const RailVehicleInfo &info = e->VehInfo<RailVehicleInfo>();
			const uint capacity = McpEngineCapacity(e, cargo);
			const uint length = (VEHICLE_LENGTH - std::min<uint>(info.shorten_factor, VEHICLE_LENGTH - 1)) * (info.railveh_type == RailVehicleType::Multihead ? 2 : 1);
			RouteVehicle rv{VehicleType::Train, e->index, EngineID::Invalid(), 0, capacity, e->GetDisplayMaxSpeed(), LoadingTicks(e, capacity), 0, e->GetCost(), e->GetRunningCost()};
			for (RailType rt : EnumRange(RAILTYPE_END)) {
				if (info.railtypes.Test(rt) && (rv.rail_type == INVALID_RAILTYPE || RailBuildCost(rt) < RailBuildCost(rv.rail_type))) rv.rail_type = rt;
			}
			consider(rv);
			if (length >= train_length * TILE_SIZE) continue;

			RailTypes compatible{};
			for (RailType rt : EnumRange(RAILTYPE_END)) {
				if (info.railtypes.Test(rt)) compatible.Set(GetRailTypeInfo(rt)->compatible_railtypes);
			}
			for (const Engine *w : wagons) {
				const RailVehicleInfo &wagon = w->VehInfo<RailVehicleInfo>();
				if (!wagon.railtypes.Any(compatible)) continue;
				const uint wagon_capacity = McpEngineCapacity(w, cargo);
				RouteVehicle train = rv;
				train.wagon = w->index;
				train.wagons = (train_length * TILE_SIZE - length) / (VEHICLE_LENGTH - std::min<uint>(wagon.shorten_factor, VEHICLE_LENGTH - 1));
				if (train.wagons == 0) continue;
				train.capacity += train.wagons * wagon_capacity;
				train.loading_ticks = std::max(train.loading_ticks, LoadingTicks(w, wagon_capacity));
				if (const uint speed = w->GetDisplayMaxSpeed(); _settings_game.vehicle.wagon_speed_limits && speed != 0) train.speed = std::min(train.speed, speed);
				train.price += w->GetCost() * train.wagons;
				train.running_cost += w->GetRunningCost() * train.wagons;
				consider(train);
			}
		}

		for (auto &item : found) {
			if (!item.has_value()) continue;
			/* The running costs are paid for each day a vehicle runs. */
			item->second.running_cost *= DayLengthFactor();
			this->vehicles[cargo].push_back(item->second);
			if (this->infrastructure) this->vehicles_stations[cargo].push_back(StationsPrice(item->second, cargo, this->train_length));
		}
	}

	void AddPlace(RoutePlace &&place)
	{
		for (CargoType cargo : place.accepts) this->takers[cargo].push_back(static_cast<uint>(this->places.size()));
		this->places.push_back(std::move(place));
	}

	void FindPlaces(const McpArgs &args)
	{
		const McpNear near(args);
		const CompanyID own_sectors = McpOwnSectorsArg(args);
		const bool not_served = args.Bool("not_served", false);
		auto add_supply = [&](RoutePlace &place, CargoType cargo, uint produced, uint transported, uint percent) {
			if (not_served && transported != 0) return;
			const uint left = static_cast<uint>(static_cast<uint64_t>(produced - std::min(produced, transported)) * percent / 100);
			if (left != 0) place.supply.emplace_back(cargo, left);
		};

		CargoTypes usable{};
		for (const CargoSpec *cs : _sorted_standard_cargo_specs) {
			if (!this->vehicles[cs->Index()].empty()) usable.Set(cs->Index());
		}

		for (const Industry *i : Industry::Iterate()) {
			if (i->neutral_station != nullptr && !_settings_game.station.serve_neutral_industries) continue;
			if (own_sectors != CompanyID::Invalid() && !CompanyHasSectorRightsInArea(i->location, own_sectors)) continue;
			RoutePlace place{false, i->index.base(), i->location.GetCenterTile()};
			place.is_near = near.Contains(place.tile);
			for (const auto &p : i->Produced()) {
				if (IsValidCargoType(p.cargo) && usable.Test(p.cargo)) add_supply(place, p.cargo, p.history[LAST_MONTH].production, p.history[LAST_MONTH].transported, ROUTE_RATING_PERCENT);
			}
			for (const auto &a : i->Accepted()) {
				if (IsValidCargoType(a.cargo) && usable.Test(a.cargo)) place.accepts.Set(a.cargo);
			}
			this->AddPlace(std::move(place));
		}

		for (const Town *t : Town::Iterate()) {
			if (own_sectors != CompanyID::Invalid() && !CompanyHasSectorRightsInArea(TileArea(t->xy, 1, 1), own_sectors)) continue;
			RoutePlace place{true, t->index.base(), t->xy};
			place.is_near = near.Contains(place.tile);
			for (const auto &s : t->supplied) {
				if (IsValidCargoType(s.cargo) && usable.Test(s.cargo)) add_supply(place, s.cargo, s.history[LAST_MONTH].production, s.history[LAST_MONTH].transported, ROUTE_TOWN_PERCENT * ROUTE_RATING_PERCENT / 100);
			}
			for (CargoType cargo : usable) {
				switch (CargoSpec::Get(cargo)->town_acceptance_effect) {
					case TownAcceptanceEffect::Passengers:
					case TownAcceptanceEffect::Mail:
						place.accepts.Set(cargo);
						break;
					case TownAcceptanceEffect::Goods:
					case TownAcceptanceEffect::Water:
					case TownAcceptanceEffect::Food:
						if (t->cache.population >= ROUTE_MIN_POPULATION) place.accepts.Set(cargo);
						break;
					default:
						break;
				}
			}
			this->AddPlace(std::move(place));
		}
	}

	/** Get the value of a route by which the routes are compared. */
	double Value(const McpRouteEstimate &estimate, const RouteVehicle &rv, Money infrastructure) const
	{
		const double cost = static_cast<double>(static_cast<int64_t>(infrastructure));
		if (this->sort == "return_on_investment") return static_cast<double>(estimate.Profit()) / std::max<double>(1, static_cast<double>(static_cast<int64_t>(rv.price)) * estimate.vehicles + cost);
		const double profit = static_cast<double>(estimate.Profit()) - cost / INFRASTRUCTURE_YEARS;
		return this->sort == "profit_per_vehicle" ? profit / estimate.vehicles : profit;
	}

	/** Get the cargo for a route in a year, there and back. */
	std::array<uint64_t, 2> CargoPerYear(const Route &route) const
	{
		const RoutePlace &a = this->places[route.from];
		const uint back = a.accepts.Test(route.cargo) ? this->places[route.to].Supply(route.cargo) : 0;
		return {a.Supply(route.cargo) * 12ULL, back * 12ULL};
	}

	/** Find roads next to a place. */
	static McpRoadEnd RoadsNear(const RoutePlace &place, const McpRoadUser &user)
	{
		static constexpr uint MAX_RADIUS = 6;
		static constexpr size_t MAX_ROADS = 8;
		TileArea area(place.tile, 1, 1);
		if (!place.town) {
			if (const Industry *i = Industry::GetIfValid(IndustryID(static_cast<uint16_t>(place.id))); i != nullptr) area = i->location;
		}
		const RoadTramType rtt = GetRoadTramType(user.type);
		McpRoadEnd end;
		for (uint radius = 0; radius <= MAX_RADIUS && end.tiles.empty(); radius++) {
			for (TileIndex tile : TileArea(area).Expand(static_cast<int>(radius))) {
				if (!IsNormalRoadTile(tile) || !HasTileRoadType(tile, rtt) || !user.usable.Test(GetRoadType(tile, rtt))) continue;
				end.tiles.push_back(tile);
				if (end.tiles.size() == MAX_ROADS) break;
			}
		}
		return end;
	}

	/**
	 * Look for existing roads between the places of the best routes, and count what has to be built.
	 * @return Whether it is finished.
	 */
	bool Refine(std::chrono::steady_clock::time_point deadline)
	{
		for (; this->refined < this->best.size(); this->refined++) {
			Route &route = this->best[this->refined];
			const RouteVehicle &rv = this->vehicles[route.cargo][route.vehicle];
			if (rv.type != VehicleType::Road) continue;
			if (this->roads == nullptr) {
				const McpRoadUser user(rv.road_type);
				McpRoadEnd from = RoadsNear(this->places[route.from], user);
				McpRoadEnd to = RoadsNear(this->places[route.to], user);
				if (!from.tiles.empty() && !to.tiles.empty()) this->roads = std::make_unique<McpRoadPathFinder>(user, std::move(from), std::move(to), false, MAX_ROAD_NODES);
			}
			if (this->roads != nullptr) {
				if (!this->roads->Step(deadline)) return false;
				if (this->roads->connected) route.length = std::max(route.distance, this->roads->path->length);
				this->roads.reset();
			}
			route.infrastructure = StationsPrice(rv, route.cargo, this->train_length);
			if (route.length.has_value()) {
				route.estimate = EstimateRoute(rv, route.cargo, route.distance, this->CargoPerYear(route), this->max_vehicles, route.length);
			} else {
				route.infrastructure += WayPrice(rv, route.distance);
			}
			route.value = this->Value(route.estimate, rv, route.infrastructure);
		}
		return true;
	}

	/** Estimate the route from the current place to another. */
	std::optional<Route> Compare(uint to, CargoType cargo, uint supply)
	{
		if (to == this->source) return std::nullopt;
		const RoutePlace &a = this->places[this->source];
		const RoutePlace &b = this->places[to];
		if (!a.is_near && !b.is_near) return std::nullopt;
		const uint distance = DistanceManhattan(a.tile, b.tile);
		if (distance < this->min_distance || distance > this->max_distance) return std::nullopt;

		/* Of two places which send the cargo to each other there is only one route. */
		const uint back = a.accepts.Test(cargo) ? b.Supply(cargo) : 0;
		if (back != 0 && to < this->source) return std::nullopt;

		this->compared++;
		std::optional<Route> result;
		for (uint i = 0; i < this->vehicles[cargo].size(); i++) {
			const RouteVehicle &rv = this->vehicles[cargo][i];
			if (rv.type == VehicleType::Ship && (!a.near_water || !b.near_water)) continue;
			if (rv.range != 0 && DistanceSquare(a.tile, b.tile) > rv.range * rv.range) continue;
			const McpRouteEstimate estimate = EstimateRoute(rv, cargo, distance, {supply * 12ULL, back * 12ULL}, this->max_vehicles);
			if (estimate.Profit() <= 0) continue;
			Money cost = 0;
			if (this->infrastructure) {
				/* For roads it is not known yet whether they are already there, so this is the best case. */
				cost = this->vehicles_stations[cargo][i];
				if (rv.type != VehicleType::Road || rv.IsTram()) cost += WayPrice(rv, distance);
			}
			const double value = this->Value(estimate, rv, cost);
			if (!result.has_value() || value > result->value) result = Route{value, static_cast<uint>(this->source), to, cargo, distance, i, estimate, cost};
		}
		return result;
	}

	void Keep(const Route &route)
	{
		auto worse_last = [](const Route &a, const Route &b) { return a.value > b.value; };
		if (this->best.size() == this->limit) {
			if (route.value <= this->best.front().value) return;
			std::ranges::pop_heap(this->best, worse_last);
			this->best.pop_back();
		}
		this->best.push_back(route);
		std::ranges::push_heap(this->best, worse_last);
	}

	bool Step(std::chrono::steady_clock::time_point deadline) override
	{
		auto out_of_time = [deadline]() { return std::chrono::steady_clock::now() >= deadline; };

		for (; this->water_checked < this->places.size(); this->water_checked++) {
			if (this->water_checked % 16 == 15 && out_of_time()) {
				this->water_checked++;
				return false;
			}
			RoutePlace &place = this->places[this->water_checked];
			for (TileIndex tile : TileArea(place.tile, 1, 1).Expand(ROUTE_WATER_DISTANCE)) {
				if (!IsWaterTile(tile)) continue;
				place.near_water = true;
				break;
			}
		}

		uint count = 0;
		for (; this->source < this->places.size(); this->source++, this->cargo_index = 0) {
			const RoutePlace &place = this->places[this->source];
			for (; this->cargo_index < place.supply.size(); this->cargo_index++, this->taker_index = 0) {
				const auto [cargo, supply] = place.supply[this->cargo_index];
				const std::vector<uint> &destinations = this->takers[cargo];
				while (this->taker_index < destinations.size()) {
					if (++count % 64 == 0 && out_of_time()) return false;
					const std::optional<Route> route = this->Compare(destinations[this->taker_index++], cargo, supply);
					if (!route.has_value()) continue;
					if (this->all_destinations) {
						this->Keep(*route);
					} else if (!this->of_source.has_value() || route->value > this->of_source->value) {
						this->of_source = route;
					}
				}
				if (this->of_source.has_value()) this->Keep(*this->of_source);
				this->of_source.reset();
			}
		}
		if (this->infrastructure && !this->Refine(deadline)) return false;
		this->Finish();
		return true;
	}

	static McpJson PlaceToJson(const RoutePlace &place)
	{
		McpJson json;
		if (place.town) {
			const Town *t = Town::GetIfValid(TownID(static_cast<uint16_t>(place.id)));
			if (t == nullptr) return nullptr;
			json = {{"town_id", place.id}, {"name", McpCleanText(GetString(STR_TOWN_NAME, t->index))}, {"population", t->cache.population}};
		} else {
			const Industry *i = Industry::GetIfValid(IndustryID(static_cast<uint16_t>(place.id)));
			if (i == nullptr) return nullptr;
			json = {{"industry_id", place.id}, {"name", McpCleanText(i->GetCachedName())}};
		}
		McpSetTile(json, place.tile);
		return json;
	}

	static McpJson VehicleToJson(const RouteVehicle &rv)
	{
		McpJson json = {{"type", McpVehicleTypeName(rv.type)}, {"engine_id", rv.engine.base()}, {"model", McpEngineName(rv.engine)}};
		if (rv.wagons != 0) json["wagons"] = {{"number", rv.wagons}, {"engine_id", rv.wagon.base()}, {"model", McpEngineName(rv.wagon)}};
		json["capacity"] = rv.capacity;
		json["max_speed"] = McpSpeed(rv.speed, rv.type);
		json["price"] = McpMoney(rv.price);
		json["running_cost_per_year"] = McpMoney(rv.running_cost);
		return json;
	}

	void Finish()
	{
		std::ranges::stable_sort(this->best, [](const Route &a, const Route &b) { return a.value > b.value; });
		McpJson routes = McpJson::array();
		for (const Route &route : this->best) {
			if (routes.size() == this->shown) break;
			/* They can have disappeared since the search began. */
			McpJson from = PlaceToJson(this->places[route.from]);
			McpJson to = PlaceToJson(this->places[route.to]);
			if (from.is_null() || to.is_null()) continue;

			const RouteVehicle &rv = this->vehicles[route.cargo][route.vehicle];
			if (!Engine::IsValidID(rv.engine) || (rv.wagons != 0 && !Engine::IsValidID(rv.wagon))) continue;
			const Money price = rv.price * route.estimate.vehicles;
			McpJson json = {
				{"cargo", McpCargoName(route.cargo)}, {"from", std::move(from)}, {"to", std::move(to)}, {"distance", route.distance},
				{"cargo_per_month", this->places[route.from].Supply(route.cargo)},
			};
			if (this->places[route.from].accepts.Test(route.cargo)) {
				if (const uint back = this->places[route.to].Supply(route.cargo); back != 0) json["cargo_back_per_month"] = back;
			}
			json["vehicle"] = VehicleToJson(rv);
			json["vehicles"] = route.estimate.vehicles;
			json["round_trips_per_year"] = std::round(route.estimate.round_trips_per_year * 10) / 10;
			json["income_per_year"] = McpMoney(route.estimate.income_per_year);
			json["running_costs_per_year"] = McpMoney(route.estimate.running_costs_per_year);
			json["profit_per_year"] = McpMoney(route.estimate.Profit());
			json["price_of_vehicles"] = McpMoney(price);
			if (this->infrastructure) {
				McpJson cost = {{"cost", McpMoney(route.infrastructure)}};
				if (rv.type == VehicleType::Road) {
					cost["existing_road"] = route.length.has_value();
					if (route.length.has_value()) cost["length"] = *route.length;
				}
				json["infrastructure"] = std::move(cost);
			}
			const Money invested = price + route.infrastructure;
			if (invested > 0) {
				json["return_on_investment_percent"] = static_cast<int64_t>(route.estimate.Profit() * 100.0 / static_cast<int64_t>(invested));
				if (this->infrastructure && route.estimate.Profit() > 0) json["payback_years"] = std::round(static_cast<int64_t>(invested) * 10.0 / route.estimate.Profit()) / 10;
			}
			routes.push_back(std::move(json));
		}
		this->result = {
			{"estimate", true},
			{"compared", this->compared},
			{"routes", std::move(routes)},
			{"assumptions", {
				{"average_speed_percent_of_maximum", ROUTE_SPEED_PERCENT},
				{"way_percent_of_distance", ROUTE_DETOUR_PERCENT},
				{"station_gets_percent_of_untransported_cargo", ROUTE_RATING_PERCENT},
				{"percent_of_a_town_served_by_a_station", ROUTE_TOWN_PERCENT},
			}},
			{"note", std::string{this->infrastructure ? "infrastructure is two stations, a depot and the way: existing_road means that road vehicles can already drive between both places, otherwise the way is a straight line on free land; ranked by the profit less a tenth of that cost. " : ""} + "not included: " + (this->infrastructure ? "upkeep" : "costs of building and of infrastructure") + ", breakdowns, waiting for cargo, slopes and the power of the engine; not checked: whether the way can be built, and whether a town really accepts goods, food or water (see check_station_site)"},
		};
	}
};

/* ---- Evaluate one route ---- */

/** Cargo which a stop would get. */
struct StopSupply {
	uint per_month = 0;
	uint waiting = 0; ///< At the existing station.
};

/** Estimates everything about a route for road vehicles between two stops. */
struct EvaluateRouteJob final : McpToolJob {
	RouteVehicle rv;
	McpRoadUser user;
	CargoType cargo;
	std::optional<CargoType> return_cargo;
	uint return_capacity = 0;
	std::optional<int64_t> cargo_per_month;
	std::optional<int64_t> return_cargo_per_month;
	uint max_vehicles;
	McpRoadEnd from;
	McpRoadEnd to;
	std::unique_ptr<McpRoadPathFinder> there;
	std::unique_ptr<McpRoadPathFinder> back;

	EvaluateRouteJob(const McpArgs &args) :
			cargo_per_month(args.OptInt("cargo_per_month")), return_cargo_per_month(args.OptInt("return_cargo_per_month")), max_vehicles(static_cast<uint>(args.Int("max_vehicles", 20)))
	{
		const int64_t id = args.Int("engine_id", 0);
		const Engine *e = Engine::GetIfValid(EngineID(static_cast<uint16_t>(id)));
		if (e == nullptr || !e->IsEnabled() || e->type != VehicleType::Road) throw McpToolError{fmt::format("There is no model of road vehicles with id {}, use list_engines; find_routes also estimates trains, ships and aircraft", id)};
		const std::optional<CargoType> asked = McpCargoArg(args);
		this->cargo = asked.has_value() ? *asked : e->GetDefaultCargoType();
		auto capacity = [e](CargoType cargo) {
			const uint capacity = McpEngineCapacity(e, cargo);
			if (capacity != 0) return capacity;
			std::string names;
			for (const CargoSpec *cs : _sorted_standard_cargo_specs) {
				if (McpEngineCapacity(e, cs->Index()) != 0) names += fmt::format("{}{}", names.empty() ? "" : ", ", McpCargoName(cs->Index()));
			}
			throw McpToolError{fmt::format("'{}' cannot carry {}; it can carry: {}", McpEngineName(e->index), McpCargoName(cargo), names.empty() ? "nothing" : names)};
		};
		const uint amount = capacity(this->cargo);
		if (args.Has("return_cargo")) {
			this->return_cargo = McpFindCargo(args.Str("return_cargo"));
			this->return_capacity = capacity(*this->return_cargo);
		} else if (this->return_cargo_per_month.has_value()) {
			throw McpToolError{"'return_cargo_per_month' needs 'return_cargo'"};
		}
		this->rv = {VehicleType::Road, e->index, EngineID::Invalid(), 0, amount, e->GetDisplayMaxSpeed(), LoadingTicks(e, amount), 0, e->GetCost(), e->GetRunningCost() * DayLengthFactor(), e->VehInfo<RoadVehicleInfo>().roadtype};

		this->user = McpRoadUser(this->rv.road_type);
		this->user.bus = IsCargoInClass(this->cargo, CargoClass::Passengers);
		this->from = McpRoadEndArg(args, "from", this->user);
		this->to = McpRoadEndArg(args, "to", this->user);
		this->there = std::make_unique<McpRoadPathFinder>(this->user, this->from, this->to, true);
	}

	bool Step(std::chrono::steady_clock::time_point deadline) override
	{
		if (this->back == nullptr) {
			if (!this->there->Step(deadline)) return false;
			if (!this->there->path.has_value()) throw McpToolError{"No road leads there and none can be built; find_road_path tells more"};
			this->back = std::make_unique<McpRoadPathFinder>(this->user, this->to, this->from, false);
			if (!this->there->connected) {
				this->Finish();
				return true;
			}
		}
		if (!this->back->Step(deadline)) return false;
		this->Finish();
		return true;
	}

	/** Get the catchment of a stop. */
	TileArea Catchment(const McpRoadEnd &end, TileIndex tile) const
	{
		uint radius = _settings_game.station.modified_catchment ? (*this->user.bus ? CA_BUS : CA_TRUCK) : CA_UNMODIFIED;
		if (const Station *st = Station::GetIfValid(end.station); st != nullptr) radius = st->GetCatchmentRadius();
		return TileArea(tile, 1, 1).Expand(static_cast<int>(radius));
	}

	/** Get the industries of which a tile is in an area. */
	static std::set<IndustryID> IndustriesIn(const TileArea &area)
	{
		std::set<IndustryID> industries;
		for (TileIndex tile : area) {
			if (IsTileType(tile, TileType::Industry)) industries.insert(GetIndustryIndex(tile));
		}
		return industries;
	}

	/** Estimate the cargo which vehicles find at a stop: what is not transported yet, and what waits there. */
	StopSupply GetSupply(const McpRoadEnd &end, TileIndex stop, CargoType cargo) const
	{
		const TileArea area = this->Catchment(end, stop);
		double amount = 0;
		auto left = [](const auto &history) { return static_cast<double>(history.production - std::min(history.production, history.transported)); };
		for (IndustryID id : IndustriesIn(area)) {
			for (const auto &p : Industry::Get(id)->Produced()) {
				if (p.cargo == cargo) amount += left(p.history[LAST_MONTH]);
			}
		}
		std::map<TownID, uint> inhabitants;
		for (TileIndex tile : area) {
			if (IsTileType(tile, TileType::House)) inhabitants[GetTownIndex(tile)] += HouseSpec::Get(GetHouseType(tile))->population;
		}
		for (const auto &[id, count] : inhabitants) {
			const Town *t = Town::Get(id);
			for (const auto &s : t->supplied) {
				if (s.cargo == cargo) amount += left(s.history[LAST_MONTH]) * std::min(1.0, static_cast<double>(count) / std::max<uint>(1, t->cache.population));
			}
		}
		StopSupply supply{static_cast<uint>(amount * ROUTE_RATING_PERCENT / 100)};
		if (const Station *st = Station::GetIfValid(end.station); st != nullptr) supply.waiting = st->goods[cargo].CargoTotalCount();
		return supply;
	}

	bool IsAccepted(const McpRoadEnd &end, TileIndex stop, CargoType cargo) const
	{
		if (const Station *st = Station::GetIfValid(end.station); st != nullptr) return st->goods[cargo].status.Test(GoodsEntry::State::Acceptance) || st->always_accepted.Test(cargo);
		const TileArea area = this->Catchment(end, stop);
		CargoArray acceptance{};
		CargoTypes always{};
		for (TileIndex tile : area) AddAcceptedCargo(tile, acceptance, always);
		return acceptance[cargo] >= 8;
	}

	/** Describe the industries which get a cargo, and when they are full. */
	McpJson Receivers(const McpRoadEnd &end, TileIndex stop, CargoType cargo, double per_month) const
	{
		McpJson list = McpJson::array();
		for (IndustryID id : IndustriesIn(this->Catchment(end, stop))) {
			const Industry *i = Industry::Get(id);
			if (!i->IsCargoAccepted(cargo)) continue;
			const McpStockpile pile = McpGetStockpile(i, cargo);
			McpJson json = {{"id", id.base()}, {"name", McpCleanText(i->GetCachedName())}, {"waiting", pile.waiting}, {"full_at", pile.full_at.has_value() ? McpJson(*pile.full_at) : McpJson(nullptr)}};
			const std::optional<double> months = McpMonthsUntilFull(pile.waiting, pile.full_at, pile.change.value_or(0) + per_month);
			json["months_until_full"] = months.has_value() ? McpJson(*months) : McpJson(nullptr);
			list.push_back(std::move(json));
		}
		return list;
	}

	/** Find a depot of the company close to the way. */
	const Depot *FindDepot(const McpRoadPath &path) const
	{
		static constexpr uint MAX_DEPOT_DISTANCE = 12;
		const RoadTramType rtt = GetRoadTramType(this->rv.road_type);
		const Depot *best = nullptr;
		uint best_distance = MAX_DEPOT_DISTANCE + 1;
		for (const Depot *d : Depot::Iterate()) {
			if (!IsRoadDepotTile(d->xy) || GetTileOwner(d->xy) != _local_company || !HasTileRoadType(d->xy, rtt) || !this->user.usable.Test(GetRoadType(d->xy, rtt))) continue;
			for (TileIndex tile : path.tiles) {
				if (const uint distance = DistanceManhattan(d->xy, tile); distance < best_distance) {
					best = d;
					best_distance = distance;
				}
			}
		}
		return best;
	}

	void Finish()
	{
		const McpRoadPath &path = *this->there->path;
		const TileIndex start = path.tiles.front(), end = path.tiles.back();
		const uint distance = DistanceManhattan(start, end);
		this->rv.speed = path.AverageSpeed(this->user, this->rv.speed);
		const uint speed = std::max<uint>(1, this->rv.speed * ROUTE_SPEED_PERCENT / 100);
		const uint length_back = this->back->path.has_value() ? this->back->path->length : path.length;
		const uint ticks = GetCargoCalcTransitTicks(VehicleType::Road, path.length, speed, _settings_game.vehicle.plane_speed);
		const uint ticks_back = GetCargoCalcTransitTicks(VehicleType::Road, length_back, speed, _settings_game.vehicle.plane_speed);

		const StopSupply supply = this->GetSupply(this->from, start, this->cargo);
		const StopSupply return_supply = this->return_cargo.has_value() ? this->GetSupply(this->to, end, *this->return_cargo) : StopSupply{};
		const double month = this->cargo_per_month.has_value() ? static_cast<double>(*this->cargo_per_month) : supply.per_month + supply.waiting / 12.0;
		const double month_back = !this->return_cargo.has_value() ? 0 : this->return_cargo_per_month.has_value() ? static_cast<double>(*this->return_cargo_per_month) : return_supply.per_month + return_supply.waiting / 12.0;

		/* The payment and the capacity can differ in both directions, so each is estimated with the number of vehicles for the direction with more loads. */
		const bool accepted = this->IsAccepted(this->to, end, this->cargo);
		const bool return_accepted = this->return_cargo.has_value() && this->IsAccepted(this->from, start, *this->return_cargo);
		const int64_t income = accepted ? IncomePerLoad(this->rv.capacity, this->cargo, distance, ticks) : 0;
		const int64_t income_back = return_accepted ? IncomePerLoad(this->return_capacity, *this->return_cargo, distance, ticks_back) : 0;
		const uint64_t round_trip = static_cast<uint64_t>(ticks) + ticks_back + 2ULL * this->rv.loading_ticks * (this->return_cargo.has_value() ? 2 : 1);
		const double trips = static_cast<double>(RouteYearTicks()) / std::max<uint64_t>(1, round_trip);
		const double loads = month * 12 / this->rv.capacity;
		const double loads_back = this->return_cargo.has_value() ? month_back * 12 / this->return_capacity : 0;
		const uint vehicles = static_cast<uint>(Clamp<double>(std::max(loads, loads_back) / std::max(trips, 1e-9), 1, this->max_vehicles));
		const double done = std::min(loads, trips * vehicles);
		const double done_back = std::min(loads_back, trips * vehicles);
		const int64_t income_per_year = static_cast<int64_t>(done * income + done_back * income_back);
		const int64_t running_costs = static_cast<int64_t>(this->rv.running_cost) * vehicles;
		const int64_t profit = income_per_year - running_costs;

		const Money stop_price = RoadStopPrice(this->cargo);
		const bool from_exists = this->from.station != StationID::Invalid();
		const bool to_exists = this->to.station != StationID::Invalid();
		const Money stops = stop_price * ((from_exists ? 0 : 1) + (to_exists ? 0 : 1));
		const Depot *depot = this->FindDepot(path);
		const Money depot_price = depot == nullptr ? _price[Price::BuildDepotRoad] : Money{0};
		const Money price = this->rv.price * vehicles;
		const Money invested = path.cost + stops + depot_price + price;

		auto round = [](double value) { return std::round(value * 10) / 10; };
		this->result = {
			{"estimate", true}, {"from", McpRoadEndToJson(this->from, start)}, {"to", McpRoadEndToJson(this->to, end)},
			{"connected", this->there->connected}, {"length", path.length}, {"paid_distance", distance},
			{"cargo", {{"cargo", McpCargoName(this->cargo)}, {"available_per_month", round(month)}, {"waiting", supply.waiting}, {"accepted_at_destination", accepted}, {"capacity", this->rv.capacity}, {"income_per_trip", McpMoney(income)}}},
		};
		if (this->there->connected) this->result["way_back_connected"] = this->back->connected;
		this->result["cargo"]["receiving_industries"] = this->Receivers(this->to, end, this->cargo, done * this->rv.capacity / 12);
		if (this->return_cargo.has_value()) {
			this->result["return_cargo"] = {{"cargo", McpCargoName(*this->return_cargo)}, {"available_per_month", round(month_back)}, {"waiting", return_supply.waiting}, {"accepted_at_destination", return_accepted}, {"capacity", this->return_capacity}, {"income_per_trip", McpMoney(income_back)},
					{"receiving_industries", this->Receivers(this->from, start, *this->return_cargo, done_back * this->return_capacity / 12)}};
		}
		this->result["vehicle"] = {{"model", McpEngineName(this->rv.engine)}, {"price", McpMoney(this->rv.price)}, {"running_cost_per_year", McpMoney(this->rv.running_cost)}, {"round_trips_per_year", round(trips)}, {"travel_time_ticks", ticks}};
		this->result["vehicles"] = vehicles;
		this->result["income_per_year"] = McpMoney(income_per_year);
		this->result["running_costs_per_year"] = McpMoney(running_costs);
		this->result["profit_per_year"] = McpMoney(profit);
		McpJson costs = {{"road", McpMoney(path.cost)}, {"stops", McpMoney(stops)}, {"depot", McpMoney(depot_price)}, {"vehicles", McpMoney(price)}, {"total", McpMoney(invested)}};
		if (depot != nullptr) costs["existing_depot"] = {{"id", depot->index.base()}, {"x", TileX(depot->xy)}, {"y", TileY(depot->xy)}};
		this->result["costs"] = std::move(costs);
		if (!path.missing.empty()) this->result["missing_road"] = McpMissingRoadToJson(path)["pieces"];
		if (invested > 0) this->result["return_on_investment_percent"] = static_cast<int64_t>(profit * 100.0 / static_cast<int64_t>(invested));
		this->result["payback_years"] = profit > 0 ? McpJson(round(static_cast<double>(static_cast<int64_t>(invested)) / profit)) : McpJson(nullptr);
		this->result["note"] = fmt::format("assumes {}% of the speed which the vehicle and the roads allow, and that a stop gets {}% of the cargo which is not transported yet; waiting cargo is spread over a year. Not included: breakdowns, queues, waiting for a full load and upkeep", ROUTE_SPEED_PERCENT, ROUTE_RATING_PERCENT);
	}
};

static McpToolResult EvaluateRoute(const McpArgs &args)
{
	return std::make_unique<EvaluateRouteJob>(args);
}

static McpToolResult FindRoutes(const McpArgs &args)
{
	return std::make_unique<FindRoutesJob>(args);
}

void McpAddRouteTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> SORTS{"profit", "profit_per_vehicle", "return_on_investment"};
	std::vector<McpParam> params{
		McpCargoParam("Only routes for this cargo"),
		{"type", McpParamType::String, "Only this type of vehicle", false, MCP_VEHICLE_TYPES},
		McpCompanyParam("Company which buys the vehicles, the one of the player by default"),
		{"min_length", McpParamType::Integer, "Shortest route in tiles, 20 by default", false, {}, 1, 100000},
		{"max_length", McpParamType::Integer, "Longest route in tiles, 300 by default", false, {}, 1, 100000},
		{"max_vehicles", McpParamType::Integer, "Largest number of vehicles on a route, 20 by default", false, {}, 1, 1000},
		{"train_length", McpParamType::Integer, "Length of trains in tiles, 5 by default", false, {}, 1, 64},
		{"not_served", McpParamType::Boolean, "Only cargo of which nothing was transported last month"},
		{"include_infrastructure_cost", McpParamType::Boolean, "Count the cost of stations, depot, roads, tracks and rails, and look for existing roads between the places, which then are preferred. Takes some seconds"},
		{"all_destinations", McpParamType::Boolean, "Tell all destinations of a cargo of a place, not only the best"},
		{"sort_by", McpParamType::String, "What is best, profit by default", false, SORTS},
		McpOwnSectorsParam(),
		{"near_x", McpParamType::Integer, "With near_y and max_distance: only routes which begin or end close to this tile", false, {}, 0, 1 << 20},
		{"near_y", McpParamType::Integer, "See near_x", false, {}, 0, 1 << 20},
		{"max_distance", McpParamType::Integer, "Distance to near_x, near_y in tiles; for the length of the route use max_length"},
		{"limit", McpParamType::Integer, "Number of routes, 20 by default", false, {}, 1, 100},
	};
	tools.push_back({"find_routes", "New routes",
			"Search the whole map for new routes and rank them by an estimate of their profit in a year, with the vehicle to buy and the number of them. Only counts cargo which is not transported yet. "
			"The numbers are rough: use them to compare routes, and check the best with check_station_site and calculate_cargo_payment.",
			std::move(params), FindRoutes});

	std::vector<McpParam> route_params;
	McpAddRoadEndParams(route_params);
	McpParam return_cargo = McpCargoParam("Cargo for the way back, none by default");
	return_cargo.name = "return_cargo";
	route_params.insert(route_params.end(), {
		{"engine_id", McpParamType::Integer, "Model of the road vehicle, from list_engines", true, {}, 0, UINT16_MAX},
		McpCargoParam("The cargo, by default the one for which the model is built"),
		std::move(return_cargo),
		{"cargo_per_month", McpParamType::Integer, "Cargo for this route in a month; by default an estimate from the industries and houses around the stop"},
		{"return_cargo_per_month", McpParamType::Integer, "The same for the way back"},
		{"max_vehicles", McpParamType::Integer, "Largest number of vehicles, 20 by default", false, {}, 1, 1000},
	});
	tools.push_back({"evaluate_route", "Evaluate a road route",
			"Estimate everything about a route for road vehicles between two stops, existing or not: the real way as in find_road_path, cargo, trips, number of vehicles, income of a trip, running costs, the full cost of roads, stops, depot and vehicles, profit, return on investment, and when the receiving industry is full.",
			std::move(route_params), EvaluateRoute});
}
