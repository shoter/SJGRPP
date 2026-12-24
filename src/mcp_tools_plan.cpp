/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_plan.cpp Tools of the MCP server which draw plans on the map. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "mcp_path_search.h"
#include "company_func.h"
#include "core/format.hpp"
#include "map_func.h"
#include "plans_base.h"
#include "plans_cmd.h"
#include "string_func.h"

#include <charconv>

#include "safeguards.h"

/** Names of colours, in the order of #Colours. */
const std::vector<std::string_view> MCP_COLOURS{"dark blue", "pale green", "pink", "yellow", "red", "light blue", "green", "dark green",
		"blue", "cream", "mauve", "purple", "orange", "brown", "grey", "white"};

static constexpr int64_t MAX_PLAN_LINES = 200;  ///< Largest number of lines for one call.
static constexpr size_t MAX_LINE_POINTS = 1000; ///< Largest number of points of a line.

/** Read the points of a line, in the form "10,20 10,35 22,35". */
std::vector<TileIndex> McpParsePoints(const std::string &text)
{
	std::vector<TileIndex> tiles;
	const char *pos = text.data();
	const char *const end = pos + text.size();
	auto fail = [&text]() { return McpToolError{fmt::format("'{}' is not a line: give at least two points as x,y with a space between them, like '10,20 10,35 22,35'", text)}; };
	auto number = [&]() {
		uint value;
		auto [next, error] = std::from_chars(pos, end, value);
		if (error != std::errc{}) throw fail();
		pos = next;
		return value;
	};

	while (pos != end) {
		if (*pos == ' ') {
			pos++;
			continue;
		}
		const uint x = number();
		if (pos == end || *pos != ',') throw fail();
		pos++;
		const uint y = number();
		if (pos != end && *pos != ' ') throw fail();
		if (x >= Map::SizeX() || y >= Map::SizeY()) throw McpToolError{fmt::format("Tile ({}, {}) is outside of the map, which has {} x {} tiles", x, y, Map::SizeX(), Map::SizeY())};
		tiles.push_back(TileXY(x, y));
	}
	if (tiles.size() < 2) throw fail();
	if (tiles.size() > MAX_LINE_POINTS) throw McpToolError{fmt::format("A line can have at most {} points", MAX_LINE_POINTS)};
	return tiles;
}

/** Get a plan of the company. */
static Plan *PlanArg(const McpArgs &args)
{
	const int64_t id = args.Int("plan_id", 0);
	Plan *p = Plan::GetIfValid(PlanID(static_cast<uint16_t>(id)));
	if (p == nullptr || p->owner != _local_company) throw McpToolError{fmt::format("The company has no plan with id {}", id)};
	return p;
}

/** Add the lines which mark a tile: a square around a stop, a cross over a depot. */
static void AddMarker(std::vector<std::vector<TileIndex>> &lines, TileIndex tile, bool stop)
{
	auto corner = [tile](int dx, int dy) {
		return TileXY(Clamp<int>(static_cast<int>(TileX(tile)) + dx, 0, Map::MaxX()), Clamp<int>(static_cast<int>(TileY(tile)) + dy, 0, Map::MaxY()));
	};
	if (stop) {
		lines.push_back({corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1), corner(-1, -1)});
	} else {
		lines.push_back({corner(-1, -1), corner(1, 1)});
		lines.push_back({corner(-1, 1), corner(1, -1)});
	}
}

static McpGameAction DrawPlan(const McpArgs &args)
{
	if (!args.Has("lines") && !args.Has("markers")) throw McpToolError{"Give at least one of 'lines' and 'markers'"};
	std::vector<std::vector<TileIndex>> lines;
	if (args.Has("lines")) {
		for (const auto &line : args.List("lines")) lines.push_back(McpParsePoints(line.get<std::string>()));
	}
	if (args.Has("markers")) {
		for (const auto &item : args.List("markers")) {
			const McpArgs marker{item};
			AddMarker(lines, McpTileArg(marker), marker.Str("type") == "stop");
		}
	}

	const std::string name = McpNewNameArg(args, MAX_LENGTH_PLAN_NAME_CHARS);
	std::optional<Colours> colour;
	if (args.Has("colour")) colour = static_cast<Colours>(McpIndexOf(MCP_COLOURS, args.Str("colour")));
	std::optional<bool> show_to_others;
	if (args.Has("show_to_others")) show_to_others = args.Bool("show_to_others", false);

	/* Whether the player sees a plan is not a part of the game state: showing it needs no command. */
	auto add_lines = [lines = std::move(lines), name, colour, show_to_others](McpGameAction &action, PlanID plan) {
		if (Plan *p = Plan::GetIfValid(plan); p != nullptr) p->SetVisibility(true);
		if (!name.empty()) action.Add<Commands::RenamePlan>(TileIndex{0}, false, plan, name);
		if (colour.has_value()) action.Add<Commands::ChangePlanColour>(TileIndex{0}, false, plan, *colour);
		if (show_to_others.has_value()) action.Add<Commands::ChangePlanVisibility>(TileIndex{0}, false, plan, *show_to_others);
		for (const std::vector<TileIndex> &line : lines) {
			PlanLineCmdData data;
			data.plan = plan;
			data.tiles = line;
			action.AddPayload<Commands::AddPlanLine>(TileIndex{0}, false, data);
		}
	};
	auto describe = [](McpJson &json, PlanID plan) {
		json["plan_id"] = plan.base();
		if (const Plan *p = Plan::GetIfValid(plan); p != nullptr) json["lines"] = p->lines.size();
	};

	McpGameAction action;
	if (args.Has("plan_id")) {
		const PlanID plan = PlanArg(args)->index;
		action.then = [add_lines, plan](McpGameAction &a, const std::vector<CommandCost> &) { add_lines(a, plan); };
		action.describe = [describe, plan](McpJson &json, const std::vector<CommandCost> &) { describe(json, plan); };
	} else {
		action.Add<Commands::AddPlan>(TileIndex{0}, false);
		action.then = [add_lines](McpGameAction &a, const std::vector<CommandCost> &results) {
			if (const auto plan = results.front().GetResultData<PlanID>(); plan.has_value()) add_lines(a, *plan);
		};
		action.describe = [describe](McpJson &json, const std::vector<CommandCost> &results) {
			if (const auto plan = results.front().GetResultData<PlanID>(); plan.has_value()) describe(json, *plan);
		};
	}
	return action;
}

static McpGameAction RemovePlan(const McpArgs &args)
{
	const bool all = args.Bool("all", false);
	if (all == args.Has("plan_id")) throw McpToolError{"Give either 'plan_id' or 'all'"};

	McpGameAction action;
	if (!all) {
		action.Add<Commands::RemovePlan>(TileIndex{0}, false, PlanArg(args)->index);
		return action;
	}
	for (const Plan *p : Plan::Iterate()) {
		if (p->owner == _local_company) action.Add<Commands::RemovePlan>(TileIndex{0}, false, p->index);
	}
	if (action.steps.empty()) throw McpToolError{"The company has no plans"};
	action.describe = [](McpJson &json, const std::vector<CommandCost> &results) { json["plans_removed"] = results.size(); };
	return action;
}

static McpToolResult ListPlans(const McpArgs &args)
{
	static constexpr size_t MAX_SHOWN_LINES = 50;
	static constexpr size_t MAX_SHOWN_POINTS = 50;

	std::vector<const Plan *> plans;
	for (const Plan *p : Plan::Iterate()) {
		if (p->IsListable()) plans.push_back(p);
	}
	return McpPage(args, "plans", plans, 20, [](const Plan *p) {
		McpJson lines = McpJson::array();
		for (const PlanLine &line : p->lines) {
			if (lines.size() == MAX_SHOWN_LINES) break;
			std::vector<McpPoint> points;
			for (TileIndex tile : line.tiles) points.emplace_back(TileX(tile), TileY(tile));
			points = McpCorners(points);
			const bool cut = points.size() > MAX_SHOWN_POINTS;
			if (cut) points.resize(MAX_SHOWN_POINTS);
			lines.push_back(McpPointsToString(points) + (cut ? " ..." : ""));
		}
		McpJson json = {{"id", p->index.base()}, {"name", McpCleanText(p->name)}, {"colour", MCP_COLOURS[to_underlying(p->colour)]}, {"company", McpOwner(p->owner)},
				{"own", p->owner == _local_company}, {"shown", p->visible}, {"shown_to_others", p->visible_by_all}, {"number_of_lines", p->lines.size()}};
		json["lines"] = std::move(lines);
		return json;
	});
}

/* ---- List of tools ---- */

void McpAddPlanTools(std::vector<McpToolDef> &tools)
{
	const McpParam plan_id{"plan_id", McpParamType::Integer, "Id of a plan of the company, from draw_plan or list_plans", false, {}, 0, UINT16_MAX};

	McpAddActTool(tools, "draw_plan", "Draw a plan on the map",
			"Draw lines on the map and mark stops and depots, to show the player where something would be built before any money is spent. This costs nothing and builds nothing. The player sees the plan at once and finds it in the window of plans.",
			{
				{"lines", McpParamType::List, "The lines", false, {}, 1, MAX_PLAN_LINES, {{"", McpParamType::String, "Points as x,y with a space between them, joined by straight lines: '10,20 10,35 22,35'"}}},
				{"markers", McpParamType::List, "Tiles to mark: a square around a stop, a cross over a depot", false, {}, 1, MAX_PLAN_LINES, {
					{"type", McpParamType::String, "What would be there", true, {"stop", "depot"}},
					McpCoordinateParam("x", "Tile", true),
					McpCoordinateParam("y", "Tile", true),
				}},
				{"name", McpParamType::String, "Name of the plan"},
				{"colour", McpParamType::String, "Colour of all lines of the plan, white by default", false, MCP_COLOURS},
				{"show_to_others", McpParamType::Boolean, "Whether other companies can see the plan; by default only the own one can"},
				{plan_id.name, plan_id.type, "Add the lines to this plan of the company instead of making a new one", false, {}, plan_id.min, plan_id.max},
			}, DrawPlan);

	McpAddActTool(tools, "remove_plan", "Remove a plan", "Remove a plan of the company, or all of them, from the map. What was built stays.",
			{
				plan_id,
				{"all", McpParamType::Boolean, "Remove all plans of the company, also those which the player has drawn"},
			}, RemovePlan, true);

	std::vector<McpParam> list_params;
	McpAddPageParams(list_params, 20, 100);
	tools.push_back({"list_plans", "Plans", "List the plans on the map which the player can see in the window of plans: id, name, colour and lines, in the form which draw_plan takes.", std::move(list_params), ListPlans});
}
