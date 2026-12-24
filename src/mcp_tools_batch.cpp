/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_batch.cpp Tools of the MCP server which call other tools several times: reading many things, and estimating and doing several actions. */

#include "stdafx.h"
#include "mcp_batch.h"
#include "mcp_tools_build.h"
#include "bridge.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "command_func.h"
#include "engine_base.h"
#include "map_func.h"
#include "rail.h"
#include "road.h"
#include "road_cmd.h"
#include "road_map.h"
#include "tilearea_type.h"
#include "vehicle_base.h"

#include <set>

#include "safeguards.h"

static constexpr int64_t MAX_GET_MANY = 100;  ///< Largest number of things of a kind for one call.
static constexpr int64_t MAX_BATCH_STEPS = 50; ///< Largest number of steps for one call.

/* ---- Many things ---- */

/** Reads several things, one after the other. */
struct GetManyJob final : McpToolJob {
	/** A kind of things. */
	struct Kind {
		const char *argument;
		std::string_view tool;
		const char *result;
	};
	static constexpr Kind KINDS[] = {{"vehicle_ids", "get_vehicle", "vehicles"}, {"station_ids", "get_station", "stations"}, {"industry_ids", "get_industry", "industries"}};

	std::vector<std::pair<const Kind *, int64_t>> items;
	size_t next = 0;
	bool full;

	GetManyJob(const McpArgs &args) : full(args.Bool("full", false))
	{
		for (const Kind &kind : KINDS) {
			if (!args.Has(kind.argument)) continue;
			this->result[kind.result] = McpJson::array();
			for (const auto &id : args.List(kind.argument)) this->items.emplace_back(&kind, id.get<int64_t>());
		}
		if (this->items.empty()) throw McpToolError{"Give at least one of 'vehicle_ids', 'station_ids' and 'industry_ids'"};
	}

	bool Step(std::chrono::steady_clock::time_point deadline) override
	{
		while (this->next < this->items.size()) {
			const auto &[kind, id] = this->items[this->next++];
			McpJson json;
			try {
				json = std::get<McpJson>(McpRunTool(kind->tool, {{"id", id}, {"brief", !this->full}}));
			} catch (const McpToolError &e) {
				json = {{"id", id}, {"error", e.message}};
			}
			this->result[kind->result].push_back(std::move(json));
			if (this->next < this->items.size() && std::chrono::steady_clock::now() >= deadline) return false;
		}
		return true;
	}
};

static McpToolResult GetMany(const McpArgs &args)
{
	return std::make_unique<GetManyJob>(args);
}

/* ---- Several actions ---- */

/** What the steps before have done in an estimate, as nothing of it is there yet. */
struct PlannedWork {
	std::vector<TileArea> areas;              ///< Where the steps before work.
	std::set<std::pair<TileIndex, RoadType>> roads; ///< Tiles on which roads will be, with the type of the road.

	/** Whether a step works at the same place as one before it, or next to it. */
	bool IsNear(const TileArea &area) const
	{
		return std::ranges::any_of(this->areas, [&area](const TileArea &other) { return TileArea(other).Expand(1).Intersects(area); });
	}
};

/** Get the area in which a step works, from its arguments; empty if it has no place. */
static TileArea StepArea(const McpArgs &args)
{
	TileArea area;
	auto add = [&](const char *name_x, const char *name_y) {
		if (args.Has(name_x) && args.Has(name_y)) area.Add(McpTileArg(args, name_x, name_y));
	};
	add("x", "y");
	add("to_x", "to_y");
	add("depot_x", "depot_y");
	if (args.Has("points")) {
		for (TileIndex tile : McpParsePoints(args.Str("points"))) area.Add(tile);
	}
	return area;
}

/** Get the tiles on which a step builds roads. */
static std::vector<TileIndex> RoadTiles(const std::string &tool, const McpArgs &args)
{
	std::vector<TileIndex> corners;
	if (tool == "build_road_path") {
		corners = McpParsePoints(args.Str("points"));
	} else if (tool == "build_road") {
		corners = {McpTileArg(args), McpTileArg(args, "to_x", "to_y")};
	}
	std::vector<TileIndex> tiles;
	for (size_t i = 0; i + 1 < corners.size(); i++) {
		const DiagDirection dir = DiagdirBetweenTiles(corners[i], corners[i + 1]);
		if (dir == DiagDirection::Invalid) return {};
		for (TileIndex tile = corners[i]; tile != corners[i + 1]; tile += TileOffsByDiagDir(dir)) tiles.push_back(tile);
		tiles.push_back(corners[i + 1]);
	}
	return tiles;
}

/**
 * Guess the cost of a step which is not possible yet, because it needs what a step before it makes.
 * @return The cost, nothing if there is no good guess.
 */
static std::optional<Money> GuessCost(const std::string &tool, const nlohmann::json &json)
{
	/* Tools which only change vehicles and orders cost nothing. */
	static constexpr std::string_view FREE[] = {"add_orders", "edit_order", "edit_order_list", "delete_orders", "share_or_copy_orders", "skip_to_order", "start_stop_vehicles", "send_to_depot", "create_group", "edit_group", "move_to_group",
			"rename", "set_autoreplace", "edit_timetable", "control_timetable", "create_dispatch_schedule", "edit_dispatch_schedule", "delete_dispatch_schedule", "replace_destination", "draw_plan", "remove_plan"};
	if (std::ranges::find(FREE, tool) != std::end(FREE)) return Money{0};

	const McpArgs args{json};
	const auto length = [&args]() -> int64_t { return args.Has("to_x") ? DistanceManhattan(McpTileArg(args), McpTileArg(args, "to_x", "to_y")) + 1 : 1; };
	if (tool == "build_road_stop") return _price[args.Str("type") == "bus" ? Price::BuildStationBus : Price::BuildStationTruck];
	if (tool == "build_depot") return _price[args.Str("type") == "train" ? Price::BuildDepotTrain : args.Str("type") == "ship" ? Price::BuildDepotShip : Price::BuildDepotRoad];
	if (tool == "build_road" || tool == "build_road_path") return RoadBuildCost(McpRoadTypeArg(args)) * 2 * static_cast<int64_t>(RoadTiles(tool, args).size());
	if (tool == "build_rail") return RailBuildCost(McpRailTypeArg(args)) * length();
	if (tool == "build_signals") return _price[Price::BuildSignals];
	if (tool == "buy_vehicles") {
		const Engine *e = Engine::GetIfValid(EngineID(static_cast<uint16_t>(args.Int("engine_id", 0))));
		if (e != nullptr) return e->GetCost() * args.Int("count", 1);
	}
	if (tool == "clone_vehicle" && json.contains("vehicle_id") && json["vehicle_id"].is_number_integer()) {
		const Vehicle *v = Vehicle::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("vehicle_id", 0))));
		Money cost = 0;
		for (const Vehicle *u = v == nullptr ? nullptr : v->First(); u != nullptr; u = u->Next()) {
			if (!u->IsArticulatedPart() && (u->type != VehicleType::Aircraft || u == v)) cost += u->GetEngine()->GetCost();
		}
		if (cost != 0) return cost * args.Int("count", 1);
	}
	return std::nullopt;
}

/** Get what is counted twice when a stop is built on a road of an earlier step: the free land and the road. */
static Money CountedTwice(const std::string &tool, const McpArgs &args, const PlannedWork &planned)
{
	if (tool != "build_road_stop") return 0;
	const RoadType rt = McpRoadTypeArg(args);
	const TileIndex tile = McpTileArg(args);
	if (!planned.roads.contains({tile, rt}) || (MayHaveRoad(tile) && HasTileRoadType(tile, GetRoadTramType(rt)))) return 0;
	const std::string direction = args.Str("direction");
	const Axis axis = direction == "north-east" || direction == "south-west" ? Axis::X : Axis::Y;
	AutoRestoreBackup cur_company(_current_company, _local_company);
	const CommandCost road = Command<Commands::BuildRoad>::Do({DoCommandFlag::Auto, DoCommandFlag::NoWater}, tile, AxisToRoadBits(axis), rt, DisallowedRoadDirections{}, TownID::Invalid(), BuildRoadFlags{});
	return road.Succeeded() ? road.GetCost() : Money{0};
}

/** Estimate one step after those before it. */
static McpJson EstimateStep(const std::string &tool, const nlohmann::json &arguments, PlannedWork &planned, Money &total, bool &complete)
{
	const McpToolDef *def = McpFindTool(tool);
	/* What a reference stands for is only known when the steps are really done, so leave out those arguments. */
	nlohmann::json known = arguments;
	for (auto it = known.begin(); it != known.end();) it = McpBatchHasReference(*it) ? known.erase(it) : std::next(it);
	const bool refers = known.size() != arguments.size();
	try {
		McpCheckArguments(*def, known);
	} catch (const McpToolError &e) {
		if (!refers || !e.message.ends_with("is missing")) throw;
	}

	const McpArgs args{known};
	const TileArea area = StepArea(args);
	McpJson json;
	std::string error;
	if (!refers) {
		try {
			McpGameAction action = def->act(args);
			action.describe_estimate = nullptr;
			json = McpEstimateAction(action);
			if (!json["possible"].get<bool>()) error = json["reason"];
		} catch (const McpToolError &e) {
			error = e.message;
		}
	}

	McpJson result = {{"tool", tool}};
	if (!refers && error.empty()) {
		/* The money of all steps is compared at the end. */
		const int64_t twice = McpMoney(CountedTwice(tool, args, planned));
		const int64_t cost = json["cost"].get<int64_t>() - twice;
		result["possible"] = true;
		result["cost"] = cost;
		total += Money(cost);
	} else if (refers || (area.tile != INVALID_TILE && planned.IsNear(area))) {
		const std::optional<Money> cost = GuessCost(tool, known);
		result["possible"] = true;
		result["assumed"] = true;
		result["because"] = refers ? "It uses the result of an earlier step" : fmt::format("Not possible now, but an earlier step works at this place: {}", error);
		result["cost"] = cost.has_value() ? McpJson(McpMoney(*cost)) : McpJson(nullptr);
		if (cost.has_value()) {
			total += Money(McpMoney(*cost));
		} else {
			complete = false;
		}
	} else {
		result["possible"] = false;
		result["reason"] = error;
	}

	if (area.tile != INVALID_TILE) planned.areas.push_back(area);
	if (tool == "build_road" || tool == "build_road_path") {
		for (TileIndex tile : RoadTiles(tool, args)) planned.roads.emplace(tile, McpRoadTypeArg(args));
	}
	return result;
}

/** Read the steps, checking what does not depend on the state of the game. */
static std::vector<std::pair<std::string, nlohmann::json>> StepsArg(const McpArgs &args)
{
	std::vector<std::pair<std::string, nlohmann::json>> steps;
	for (const auto &item : args.List("steps")) {
		steps.emplace_back(item.at("tool").get<std::string>(), item.at("arguments"));
		if (const std::string error = McpBatchCheckReferences(steps.back().second, steps.size()); !error.empty()) throw McpToolError{fmt::format("steps[{}]: {}", steps.size() - 1, error)};
	}
	return steps;
}

static McpToolResult EstimateBatch(const McpArgs &args)
{
	if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company"};
	const auto steps = StepsArg(args);
	PlannedWork planned;
	Money total = 0; // In the currency of the player.
	bool possible = true;
	bool complete = true;
	McpJson list = McpJson::array();
	for (const auto &[tool, arguments] : steps) {
		McpJson json;
		try {
			json = EstimateStep(tool, arguments, planned, total, complete);
		} catch (const McpToolError &e) {
			throw McpToolError{fmt::format("Step {} ({}): {}", list.size() + 1, tool, e.message)};
		}
		possible &= json["possible"].get<bool>();
		McpJson step = {{"step", list.size() + 1}};
		step.update(json);
		list.push_back(std::move(step));
	}

	AutoRestoreBackup cur_company(_current_company, _local_company);
	McpJson json = {{"possible", possible}, {"cost", total.base()}, {"money", McpMoney(Company::Get(_local_company)->money)}, {"affordable", total <= 0 || total.base() <= McpMoney(GetAvailableMoneyForCommand())}};
	if (args.Has("max_cost")) json["within_max_cost"] = total.base() <= args.Int("max_cost", 0);
	if (!complete) json["cost_incomplete"] = true;
	json["steps"] = std::move(list);
	json["note"] = "Steps with 'assumed' need what an earlier step makes: they could not be tested, and their cost is a guess from the base prices, without foundations and clearing";
	return json;
}

/** Does several actions, one after the other. */
struct ExecuteBatchJob final : McpToolJob {
	const std::vector<std::pair<std::string, nlohmann::json>> steps;
	const std::optional<int64_t> max_cost;
	const CompanyID company = _local_company;
	std::vector<nlohmann::json> results; ///< Results of the steps which are done.
	std::unique_ptr<McpToolJob> job;     ///< The current step.
	McpJson list = McpJson::array();
	int64_t cost = 0;                    ///< Cost of all of them, in the currency of the player.

	ExecuteBatchJob(const McpArgs &args) : steps(StepsArg(args)), max_cost(args.OptInt("max_cost")) {}

	/** Add the result of a step. Returns whether it was done completely. */
	bool AddResult(McpJson &&json)
	{
		const bool done = json.value("done", false);
		this->cost += json.value("cost", int64_t{0});
		this->results.push_back(json);
		json.erase("money");
		McpJson entry = {{"step", this->results.size()}, {"tool", this->steps[this->results.size() - 1].first}};
		entry.update(json);
		this->list.push_back(std::move(entry));
		return done;
	}

	void Finish(const std::string &error)
	{
		this->result = {{"done", error.empty()}, {"steps_done", std::ranges::count_if(this->list, [](const McpJson &step) { return step.value("done", false); })}, {"cost", this->cost}};
		if (const Company *c = Company::GetIfValid(this->company); c != nullptr) this->result["money"] = McpMoney(c->money);
		if (!error.empty()) {
			this->result["failed_step"] = std::min(this->list.size() + (this->list.empty() || this->list.back().value("done", false) ? 1 : 0), this->steps.size());
			this->result["error"] = error;
		}
		this->result["steps"] = std::move(this->list);
	}

	/** Start the next step. */
	void Start()
	{
		const auto &[tool, arguments] = this->steps[this->results.size()];
		const McpToolDef *def = McpFindTool(tool);
		nlohmann::json resolved = arguments;
		if (const std::string error = McpBatchResolve(resolved, this->results); !error.empty()) throw McpToolError{error};
		McpCheckArguments(*def, resolved);
		McpGameAction action = def->act(McpArgs{resolved});
		if (this->max_cost.has_value()) {
			const McpJson estimate = McpEstimateAction(action);
			if (const int64_t next = estimate.value("cost", int64_t{0}); next > 0 && this->cost + next > *this->max_cost) {
				throw McpToolError{fmt::format("This would cost {} and exceed 'max_cost', as {} are already spent", next, this->cost)};
			}
		}
		this->job = McpStartAction(std::move(action));
	}

	bool Step(std::chrono::steady_clock::time_point deadline) override
	{
		while (this->results.size() < this->steps.size()) {
			std::string error;
			try {
				if (_local_company != this->company || !Company::IsValidID(this->company)) throw McpToolError{"The player changed the company or left the game"};
				if (this->job == nullptr) this->Start();
				if (!this->job->Step(deadline)) return false;
				McpJson json = std::move(this->job->result);
				this->job.reset();
				const std::string reason = json.value("error", "");
				if (!this->AddResult(std::move(json))) error = reason;
			} catch (const McpToolError &e) {
				error = e.message;
			} catch (const nlohmann::json::exception &e) {
				error = e.what();
			}
			if (!error.empty()) {
				this->job.reset();
				this->Finish(error);
				return true;
			}
			if (std::chrono::steady_clock::now() >= deadline && this->results.size() < this->steps.size()) return false;
		}
		this->Finish({});
		return true;
	}
};

static McpToolResult ExecuteBatch(const McpArgs &args)
{
	return std::make_unique<ExecuteBatchJob>(args);
}

/* ---- List of tools ---- */

/** Add the tools which call other tools; has to come after those. */
void McpAddBatchTools(std::vector<McpToolDef> &tools)
{
	auto ids = [](std::string_view name, std::string description) -> McpParam {
		return {name, McpParamType::List, std::move(description), false, {}, 1, MAX_GET_MANY, {{"", McpParamType::Integer, "Id", false, {}, 0, INT32_MAX}}};
	};
	tools.push_back({"get_many", "Several things at once",
			"Get several vehicles, stations and industries by their ids in one call. Only their most important fields, unless 'full' is given; an id which does not exist has an error in its place.",
			{
				ids("vehicle_ids", "Ids of vehicles"),
				ids("station_ids", "Ids of stations"),
				ids("industry_ids", "Ids of industries"),
				{"full", McpParamType::Boolean, "Everything, as get_vehicle, get_station and get_industry tell it"},
			}, GetMany});

	std::vector<std::string_view> names;
	for (const McpToolDef &tool : tools) {
		if (tool.act) names.push_back(tool.name);
	}
	const McpParam steps{"steps", McpParamType::List, "The actions in their order. An argument can be the result of an earlier step: '$1.station_id' is the station_id of the first step, '$2.vehicle_ids' a list and '$2.vehicle_ids[0]' its first item", true, {}, 1, MAX_BATCH_STEPS, {
		{"tool", McpParamType::String, "Tool which does it", true, std::move(names)},
		{"arguments", McpParamType::Object, "Its arguments", true},
	}};
	const McpParam max_cost{"max_cost", McpParamType::Integer, "Stop before a step with which all together would cost more than this", false, {}, 0, INT64_MAX};

	tools.push_back({"estimate_batch", "Cost of several actions",
			"Find out what several actions would cost one after the other, without doing them. Later steps can need what earlier ones build, such as a stop on a road which is not there yet: these are assumed to be possible and marked. Always allowed, also when the player does not allow assistants to build.",
			{steps}, EstimateBatch});
	tools.push_back({"execute_batch", "Do several actions",
			"Do several actions one after the other, such as building a road, stops and a depot, buying a vehicle and giving it orders. Stops at the first error and tells what was done; that is not undone. Use estimate_batch first.",
			{steps, max_cost}, ExecuteBatch, true, {}, true, EstimateBatch});
}
