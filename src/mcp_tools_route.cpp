/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_route.cpp Tool of the MCP server which looks for new routes. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "mcp_route_estimate.h"
#include "cargo_payment_calc.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "date_func.h"
#include "economy_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "industry.h"
#include "map_func.h"
#include "rail.h"
#include "sector_func.h"
#include "settings_type.h"
#include "strings_func.h"
#include "tilearea_type.h"
#include "town.h"
#include "water_map.h"

#include "table/strings.h"

#include <cmath>

#include "safeguards.h"

static constexpr uint ROUTE_SPEED_PERCENT = 75;     ///< Average speed of vehicles, of their maximum speed.
static constexpr uint ROUTE_DETOUR_PERCENT = 120;   ///< Length of the way, of the distance; not for aircraft.
static constexpr uint ROUTE_RATING_PERCENT = 60;    ///< Share of the cargo which a station gets.
static constexpr uint ROUTE_TOWN_PERCENT = 25;      ///< Share of a town within the catchment of a station.
static constexpr uint ROUTE_WATER_DISTANCE = 6;     ///< Ships are only considered with water at most this many tiles away.
static constexpr uint ROUTE_MIN_POPULATION = 1000;  ///< Towns must have this many inhabitants to be a destination of goods, food and water.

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

/** Estimate a route with a vehicle. */
static McpRouteEstimate EstimateRoute(const RouteVehicle &rv, CargoType cargo, uint distance, std::array<uint64_t, 2> cargo_per_year, uint max_vehicles)
{
	const uint travelled = rv.type == VehicleType::Aircraft ? distance : distance * ROUTE_DETOUR_PERCENT / 100;
	const uint ticks = GetCargoCalcTransitTicks(rv.type, travelled, std::max<uint>(1, rv.speed * ROUTE_SPEED_PERCENT / 100), _settings_game.vehicle.plane_speed);

	McpRouteInput in;
	in.cargo_per_year = cargo_per_year;
	in.capacity = rv.capacity;
	in.max_vehicles = max_vehicles;
	/* It is loaded and unloaded once for each direction with cargo. */
	in.round_trip_ticks = 2ULL * ticks + 2ULL * rv.loading_ticks * (cargo_per_year[1] != 0 ? 2 : 1);
	in.year_ticks = RouteYearTicks();
	in.income_per_load = static_cast<int64_t>(GetCargoCalcIncome(rv.capacity, distance, [&](uint part) {
		return GetTransportedGoodsIncome(part, distance, GetCargoCalcTransitPeriods(ticks), cargo);
	}));
	in.running_cost_per_year = static_cast<int64_t>(rv.running_cost);
	return McpEstimateRoute(in);
}

/** Search for the routes which earn the most. */
struct FindRoutesJob final : McpToolJob {
	std::vector<RoutePlace> places;
	std::vector<std::vector<uint>> takers;           ///< For each cargo: the places which accept it.
	std::vector<std::vector<RouteVehicle>> vehicles; ///< For each cargo: the best vehicle of each type.
	std::vector<Route> best;                         ///< The best routes, as a heap with the worst first.
	std::optional<Route> of_source;                  ///< The best route of the current place and cargo.
	std::string sort;
	uint min_distance;
	uint max_distance;
	uint max_vehicles;
	size_t limit;
	bool all_destinations;
	uint64_t compared = 0;

	size_t water_checked = 0; ///< Number of places of which the water was looked for.
	size_t source = 0;        ///< Current place.
	size_t cargo_index = 0;   ///< Current cargo of the place.
	size_t taker_index = 0;   ///< Current destination of the cargo.

	FindRoutesJob(const McpArgs &args) :
			takers(NUM_CARGO), vehicles(NUM_CARGO), sort(args.Str("sort_by", "profit")),
			min_distance(static_cast<uint>(args.Int("min_length", 20))), max_distance(static_cast<uint>(args.Int("max_length", 300))),
			max_vehicles(static_cast<uint>(args.Int("max_vehicles", 20))), limit(static_cast<size_t>(args.Int("limit", 20))), all_destinations(args.Bool("all_destinations", false))
	{
		if (this->min_distance > this->max_distance) throw McpToolError{"The argument 'min_length' is larger than 'max_length'"};
		const std::optional<CompanyID> asked_company = McpCompanyArg(args);
		const CompanyID buyer = asked_company.has_value() ? *asked_company : _local_company;
		if (!Company::IsValidID(buyer)) throw McpToolError{"The player has no company, so give the argument 'company'"};

		const std::optional<CargoType> cargo = McpCargoArg(args);
		const std::optional<VehicleType> type = McpVehicleTypeArg(args);
		const uint train_length = static_cast<uint>(args.Int("train_length", 5));
		bool any = false;
		for (const CargoSpec *cs : _sorted_standard_cargo_specs) {
			if (cargo.has_value() && cs->Index() != *cargo) continue;
			this->FindVehicles(cs->Index(), type, buyer, train_length);
			any |= !this->vehicles[cs->Index()].empty();
		}
		if (!any) throw McpToolError{"The company can buy no vehicle for this"};
		this->FindPlaces(args);
	}

	/** Find the vehicle of each type which earns the most with a cargo, at the middle of the distances which are asked for. */
	void FindVehicles(CargoType cargo, std::optional<VehicleType> type, CompanyID buyer, uint train_length)
	{
		std::array<std::optional<std::pair<int64_t, RouteVehicle>>, to_underlying(VehicleType::CompanyEnd)> found;
		const uint distance = (this->min_distance + this->max_distance) / 2;
		auto consider = [&](const RouteVehicle &rv) {
			if (rv.capacity == 0 || rv.speed == 0) return;
			const uint at = rv.range != 0 ? std::min(distance, rv.range) : distance;
			const int64_t profit = EstimateRoute(rv, cargo, std::max(1U, at), {UINT32_MAX, 0}, 1).Profit();
			auto &current = found[to_underlying(rv.type)];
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
			consider({e->type, e->index, EngineID::Invalid(), 0, capacity, e->GetDisplayMaxSpeed(), LoadingTicks(e, capacity), e->type == VehicleType::Aircraft ? e->GetRange() : 0U, e->GetCost(), e->GetRunningCost()});
		}

		for (const Engine *e : locomotives) {
			const RailVehicleInfo &info = e->VehInfo<RailVehicleInfo>();
			const uint capacity = McpEngineCapacity(e, cargo);
			const uint length = (VEHICLE_LENGTH - std::min<uint>(info.shorten_factor, VEHICLE_LENGTH - 1)) * (info.railveh_type == RailVehicleType::Multihead ? 2 : 1);
			RouteVehicle rv{VehicleType::Train, e->index, EngineID::Invalid(), 0, capacity, e->GetDisplayMaxSpeed(), LoadingTicks(e, capacity), 0, e->GetCost(), e->GetRunningCost()};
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
	double Value(const McpRouteEstimate &estimate, const RouteVehicle &rv) const
	{
		if (this->sort == "profit_per_vehicle") return static_cast<double>(estimate.Profit()) / estimate.vehicles;
		if (this->sort == "return_on_investment") return static_cast<double>(estimate.Profit()) / std::max<double>(1, static_cast<double>(static_cast<int64_t>(rv.price)) * estimate.vehicles);
		return static_cast<double>(estimate.Profit());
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
			const double value = this->Value(estimate, rv);
			if (!result.has_value() || value > result->value) result = Route{value, static_cast<uint>(this->source), to, cargo, distance, i, estimate};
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
			if (price > 0) json["return_on_investment_percent"] = static_cast<int64_t>(route.estimate.Profit() * 100.0 / static_cast<int64_t>(price));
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
			{"note", "not included: costs of building and of infrastructure, breakdowns, waiting for cargo, slopes and the power of the engine; not checked: whether the way can be built, and whether a town really accepts goods, food or water (see check_station_site)"},
		};
	}
};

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
}
