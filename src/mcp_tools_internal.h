/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_internal.h Shared parts of the implementation of the tools of the MCP server. */

#ifndef MCP_TOOLS_INTERNAL_H
#define MCP_TOOLS_INTERNAL_H

#include "mcp_action.h"
#include "mcp_route_estimate.h"
#include "mcp_tools.h"
#include "cargo_type.h"
#include "company_type.h"
#include "date_type.h"
#include "engine_type.h"
#include "group_type.h"
#include "map_type.h"
#include "money_type.h"
#include "strings_type.h"
#include "tbtr_template_vehicle_type.h"
#include "tile_type.h"
#include "town_type.h"
#include "vehicle_type.h"

#include <functional>
#include <algorithm>
#include <climits>
#include <optional>
#include <utility>
#include <vector>

struct Industry;
struct Order;

/** Type of a parameter of a tool. */
enum class McpParamType : uint8_t {
	Integer,
	Boolean,
	String,
	Object, ///< JSON object with the fields in McpParam::items; without these any object, and the tool checks what is in it.
	List,   ///< List of what McpParam::items describes.
};

/** A parameter of a tool. */
struct McpParam {
	std::string_view name;                ///< Name.
	McpParamType type;                    ///< Type.
	std::string description;              ///< Description for the assistant.
	bool required = false;                ///< Whether it has to be given.
	std::vector<std::string_view> values{}; ///< Allowed values of a string, empty for any.
	int64_t min = 0;                      ///< Smallest integer.
	int64_t max = INT32_MAX;              ///< Largest integer, or largest number of items of a list.
	std::vector<McpParam> items{};        ///< What the items of a list are: a single one without a name for plain values, otherwise the fields of an object. Also the fields of an object.
};

/** The arguments of a call of a tool, already checked against the parameters of the tool. */
class McpArgs {
	const nlohmann::json &json;

public:
	McpArgs(const nlohmann::json &json) : json(json) {}

	bool Has(const char *name) const { return this->json.contains(name); }
	int64_t Int(const char *name, int64_t def) const { return this->json.value(name, def); }
	bool Bool(const char *name, bool def) const { return this->json.value(name, def); }
	std::string Str(const char *name, const std::string &def = {}) const { return this->json.value(name, def); }
	const nlohmann::json &List(const char *name) const { return this->json.at(name); }
	const nlohmann::json &Object(const char *name) const { return this->json.at(name); }
	std::optional<int64_t> OptInt(const char *name) const { return this->Has(name) ? std::optional<int64_t>{this->Int(name, 0)} : std::nullopt; }
};

static constexpr uint MCP_AVERAGE_SPEED_PERCENT = 75; ///< Average speed of vehicles in estimates, of their maximum speed.

/** A tool. */
struct McpToolDef {
	std::string_view name;                              ///< Name.
	std::string_view title;                             ///< Name for people.
	std::string description;                            ///< Description for the assistant.
	std::vector<McpParam> params;                       ///< Parameters.
	std::function<McpToolResult(const McpArgs &)> run;  ///< Implementation.
	bool needs_game = true;                             ///< The tool can only be used while a game is running.
	std::function<McpGameAction(const McpArgs &)> act{};    ///< Instead of #run: makes the commands with which the tool changes the game.
	bool destructive = false;                           ///< The tool can destroy things.
	std::function<McpToolResult(const McpArgs &)> estimate{}; ///< For tools which change the game in #run: finds out what that would cost.
	bool read_only = true;                              ///< Whether a tool which does not change the game leaves everything else alone too.

	/** Whether the tool changes the game. */
	bool Acts() const { return this->act || this->estimate; }

	/** Whether calling the tool changes nothing at all. */
	bool IsReadOnly() const { return this->read_only && !this->Acts(); }
};

/* The tools, by file. */
void McpAddGameTools(std::vector<McpToolDef> &tools);
void McpAddVehicleTools(std::vector<McpToolDef> &tools);
void McpAddPlaceTools(std::vector<McpToolDef> &tools);
void McpAddGraphTools(std::vector<McpToolDef> &tools);
void McpAddTileTools(std::vector<McpToolDef> &tools);
void McpAddEconomyTools(std::vector<McpToolDef> &tools);
void McpAddGroupTools(std::vector<McpToolDef> &tools);
void McpAddInfoTools(std::vector<McpToolDef> &tools);
void McpAddRouteTools(std::vector<McpToolDef> &tools);
void McpAddTrainTools(std::vector<McpToolDef> &tools);
void McpAddWorldTools(std::vector<McpToolDef> &tools);
void McpAddBuildTools(std::vector<McpToolDef> &tools);
void McpAddConstructionTools(std::vector<McpToolDef> &tools);
void McpAddOperateTools(std::vector<McpToolDef> &tools);
void McpAddOrderTools(std::vector<McpToolDef> &tools);
void McpAddPlanTools(std::vector<McpToolDef> &tools);
void McpAddManageTools(std::vector<McpToolDef> &tools);
void McpAddNetworkTools(std::vector<McpToolDef> &tools);
void McpAddTimetableTools(std::vector<McpToolDef> &tools);
void McpAddTownTools(std::vector<McpToolDef> &tools);
void McpAddEngineTools(std::vector<McpToolDef> &tools);
void McpAddDesignTools(std::vector<McpToolDef> &tools);
void McpAddRefitTools(std::vector<McpToolDef> &tools);
void McpAddRoadTools(std::vector<McpToolDef> &tools);
void McpAddWaitTools(std::vector<McpToolDef> &tools);
void McpAddBatchTools(std::vector<McpToolDef> &tools);

/* Tools which call other tools. */
const McpToolDef *McpFindTool(std::string_view name);
void McpCheckArguments(const McpToolDef &tool, const nlohmann::json &arguments);

/* Conversion of values of the game. */
extern const std::vector<std::string_view> MCP_VEHICLE_TYPES;
extern const std::vector<std::string_view> MCP_TOWN_ACTIONS;
extern const std::vector<std::string_view> MCP_COLOURS;

std::string McpText(StringID str);
std::string McpDate(CalTime::Date date);
CalTime::Date McpParseDate(const std::string &text);
int64_t McpMoney(Money money);
double McpMoneyFract(Money money);
McpJson McpOwner(Owner owner);
McpJson McpCompanyName(CompanyID company);
McpJson McpCompanies(CompanyMask companies);
std::string McpTownRating(const Town *t, CompanyID company);
McpJson McpReplaceRules(const Company *c, GroupID group);
McpJson McpTrainTemplate(const TemplateVehicle *tv);
McpJson McpGroup(const Group *g);
std::string McpCargoName(CargoType cargo);
McpJson McpCargoNames(CargoTypes cargoes);
CargoType McpFindCargo(const std::string &name);
std::optional<CargoType> McpCargoArg(const McpArgs &args);
std::optional<CompanyID> McpCompanyArg(const McpArgs &args);
std::string McpEngineName(EngineID engine);
std::string McpPurchaseText(EngineID engine);
McpJson McpEngineToJson(const Engine *e, std::optional<CargoType> asked);
uint McpEngineCapacity(const Engine *e, CargoType cargo);
std::string_view McpVehicleTypeName(VehicleType type);
std::string_view McpVehicleStatus(const Vehicle *v);
McpJson McpSignals(TileIndex tile);
void McpAddStationDesign(McpJson &json, TileIndex tile);
McpJson McpOrdersToJson(const Vehicle *v);
McpJson McpVehicleBrief(const Vehicle *v);
McpJson McpPendingOrderChange(const Vehicle *v);
uint McpVehicleCarried(const Vehicle *v);
Money McpRunningCostMoving(const Vehicle *v);
void McpAddOrderDetails(McpJson &json, const Order &order, const Vehicle *v);
std::optional<VehicleType> McpVehicleTypeArg(const McpArgs &args);
uint McpSpeed(uint speed, VehicleType type);
void McpSetTile(McpJson &json, TileIndex tile);
bool McpNameMatches(const McpArgs &args, std::string_view name);

/** The stockpile of a cargo which an industry accepts. */
struct McpStockpile {
	uint waiting = 0;              ///< Amount there is now.
	std::optional<uint> full_at{}; ///< Amount from which on the industry refuses more, if there is one.
	std::optional<int> change{};   ///< Change in a month, if it is known.
	bool refused = false;          ///< Whether the industry refuses the cargo now.
};

McpStockpile McpGetStockpile(const Industry *i, CargoType cargo);

/* Parameters which are used by several tools. */
McpParam McpCompanyParam(std::string description);
McpParam McpCargoParam(std::string description);
McpParam McpNameParam();
McpParam McpIdParam(std::string description);
void McpAddPageParams(std::vector<McpParam> &params, int def, int max);
McpParam McpOwnSectorsParam();
void McpAddFieldParams(std::vector<McpParam> &params, const std::vector<std::string_view> &fields, const std::vector<std::string_view> &brief);
void McpKeepFields(McpJson &json, const McpArgs &args, const std::vector<std::string_view> &brief);
void McpAddNearParams(std::vector<McpParam> &params);

/** The place given in the arguments near_x, near_y and max_distance. */
class McpNear {
	TileIndex centre = INVALID_TILE; ///< The place, INVALID_TILE when there is none.
	uint max_distance = UINT_MAX;    ///< Largest distance.

public:
	McpNear(const McpArgs &args);

	/** Whether a place was given. */
	bool IsGiven() const { return this->centre != INVALID_TILE; }

	uint Distance(TileIndex tile) const;

	/** Whether a tile is close enough to the place; always when no place was given. */
	bool Contains(TileIndex tile) const { return !this->IsGiven() || this->Distance(tile) <= this->max_distance; }

	/** Add the distance to the description of a thing at a tile. */
	void AddDistance(McpJson &json, TileIndex tile) const { if (this->IsGiven() && tile != INVALID_TILE) json["distance"] = this->Distance(tile); }
};

CompanyID McpOwnSectorsArg(const McpArgs &args);

/**
 * Sort the results of a tool.
 * @param items The results.
 * @param descending Whether the largest value comes first.
 * @param value Function which gets the value of a result.
 */
template <typename T, typename F>
void McpSort(std::vector<T> &items, bool descending, F value)
{
	using Value = decltype(value(items.front()));
	/* Getting a value can be slow, so do it only once for each. */
	std::vector<std::pair<Value, T>> sorted;
	sorted.reserve(items.size());
	for (const T &item : items) sorted.emplace_back(value(item), item);
	std::ranges::stable_sort(sorted, [descending](const auto &a, const auto &b) { return descending ? a.first > b.first : a.first < b.first; });
	for (size_t i = 0; i < items.size(); i++) items[i] = sorted[i].second;
}

/**
 * Make the result of a tool which lists things.
 * @param args The arguments, with the offset and the limit.
 * @param key Name of the list in the result.
 * @param items Everything that was found.
 * @param def_limit Number of things in the result if the client does not ask for a number.
 * @param to_json Function which describes one thing.
 * @return The result.
 */
template <typename T, typename F>
McpJson McpPage(const McpArgs &args, const char *key, const std::vector<T> &items, size_t def_limit, F to_json)
{
	const size_t offset = std::min<size_t>(args.Int("offset", 0), items.size());
	const size_t count = std::min<size_t>(args.Int("limit", def_limit), items.size() - offset);

	McpJson list = McpJson::array();
	for (size_t i = offset; i < offset + count; i++) list.push_back(to_json(items[i]));

	McpJson result = {{"total", items.size()}, {"offset", offset}, {"count", count}};
	if (offset + count < items.size()) result["next_offset"] = offset + count;
	result[key] = std::move(list);
	return result;
}

#endif /* MCP_TOOLS_INTERNAL_H */
