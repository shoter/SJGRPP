/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools.cpp Tools of the MCP server: the list of tools and the tools about the game, companies, cargoes and engines. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "currency_func.h"
#include "date_func.h"
#include "economy_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "articulated_vehicles.h"
#include "group.h"
#include "industry.h"
#include "infrastructure_func.h"
#include "landscape.h"
#include "map_func.h"
#include "openttd.h"
#include "progress.h"
#include "rail.h"
#include "rev.h"
#include "road.h"
#include "road_func.h"
#include "sector_base.h"
#include "sector_func.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_func.h"
#include "string_func.h"
#include "strings_func.h"
#include "subsidy_base.h"
#include "tilearea_type.h"
#include "town.h"
#include "unit_conversion.h"
#include "used_vehicle.h"
#include "vehicle_base.h"
#include "water.h"
#include "network/network.h"
#include "network/network_internal.h"

#include "table/strings.h"

#include <algorithm>
#include <cmath>

#include "safeguards.h"

const std::vector<std::string_view> MCP_VEHICLE_TYPES{"train", "road", "ship", "aircraft"};

/** Write names after each other, separated by commas. */
template <typename T>
static std::string JoinNames(const std::vector<T> &names)
{
	std::string result;
	for (const T &name : names) {
		if (!result.empty()) result += ", ";
		result += name;
	}
	return result;
}

/* ---- List of tools ---- */

static void AddEstimateTool(std::vector<McpToolDef> &tools);

static const std::vector<McpToolDef> &GetTools()
{
	static const std::vector<McpToolDef> tools = []() {
		std::vector<McpToolDef> list;
		McpAddGameTools(list);
		McpAddGraphTools(list);
		McpAddVehicleTools(list);
		McpAddPlaceTools(list);
		McpAddTileTools(list);
		McpAddEconomyTools(list);
		McpAddGroupTools(list);
		McpAddInfoTools(list);
		McpAddRouteTools(list);
		McpAddTrainTools(list);
		McpAddWorldTools(list);
		McpAddBuildTools(list);
		McpAddConstructionTools(list);
		McpAddOperateTools(list);
		McpAddOrderTools(list);
		McpAddPlanTools(list);
		McpAddEngineTools(list);
		McpAddRefitTools(list);
		McpAddDesignTools(list);
		McpAddManageTools(list);
		McpAddTimetableTools(list);
		McpAddTownTools(list);
		McpAddRoadTools(list);
		McpAddWaitTools(list);
		McpAddNetworkTools(list);
		McpAddBatchTools(list);
		AddEstimateTool(list);
		return list;
	}();
	return tools;
}

const McpToolDef *McpFindTool(std::string_view name)
{
	auto it = std::ranges::find(GetTools(), name, &McpToolDef::name);
	return it == GetTools().end() ? nullptr : &*it;
}

static McpJson MakeInputSchema(const std::vector<McpParam> &params);

/** Describe a parameter as JSON schema. */
static McpJson MakeParamSchema(const McpParam &param)
{
	static constexpr std::string_view TYPE_NAMES[] = {"integer", "boolean", "string", "object", "array"};

	McpJson property = {{"type", TYPE_NAMES[to_underlying(param.type)]}};
	if (param.type == McpParamType::Object && !param.items.empty()) property = MakeInputSchema(param.items);
	if (!param.description.empty()) property["description"] = param.description;
	if (param.type == McpParamType::Integer) {
		property["minimum"] = param.min;
		property["maximum"] = param.max;
	}
	if (param.type == McpParamType::List) {
		property["minItems"] = param.min;
		property["maxItems"] = param.max;
		property["items"] = param.items.front().name.empty() ? MakeParamSchema(param.items.front()) : MakeInputSchema(param.items);
	}
	if (!param.values.empty()) property["enum"] = param.values;
	return property;
}

/** Describe the parameters of a tool, or the fields of an item of a list, as JSON schema. */
static McpJson MakeInputSchema(const std::vector<McpParam> &params)
{
	McpJson properties = McpJson::object();
	McpJson required = McpJson::array();
	for (const McpParam &param : params) {
		properties[std::string{param.name}] = MakeParamSchema(param);
		if (param.required) required.push_back(param.name);
	}

	McpJson schema = {{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
	if (!required.empty()) schema["required"] = std::move(required);
	return schema;
}

/**
 * Get the list of tools in the form in which it is sent to clients.
 * @return JSON array.
 */
const McpJson &McpGetToolList()
{
	static const McpJson list = []() {
		McpJson result = McpJson::array();
		for (const McpToolDef &tool : GetTools()) {
			result.push_back({
				{"name", tool.name},
				{"title", tool.title},
				{"description", tool.description},
				{"inputSchema", MakeInputSchema(tool.params)},
				{"annotations", {{"readOnlyHint", tool.IsReadOnly()}, {"destructiveHint", tool.destructive}, {"idempotentHint", tool.IsReadOnly()}, {"openWorldHint", false}}},
			});
		}
		return result;
	}();
	return list;
}

bool McpHasTool(std::string_view name)
{
	return McpFindTool(name) != nullptr;
}

/** Whether there is a game whose state can be read now. */
bool McpIsGameReadable()
{
	return !HasModalProgress() && (_game_mode == GameMode::Normal || _game_mode == GameMode::Editor);
}

static void CheckArguments(const std::vector<McpParam> &params, const nlohmann::json &arguments, const std::string &where = {});

/**
 * Check a value against a parameter.
 * @param key What the value is called in errors.
 */
static void CheckArgument(const McpParam &param, const nlohmann::json &value, const std::string &key)
{
	switch (param.type) {
		case McpParamType::Integer:
			if (!value.is_number_integer()) throw McpToolError{fmt::format("Argument '{}' must be an integer", key)};
			if ((value.is_number_unsigned() && value.get<uint64_t>() > static_cast<uint64_t>(param.max)) || value.get<int64_t>() < param.min || value.get<int64_t>() > param.max) {
				throw McpToolError{fmt::format("Argument '{}' must be from {} to {}", key, param.min, param.max)};
			}
			break;

		case McpParamType::Boolean:
			if (!value.is_boolean()) throw McpToolError{fmt::format("Argument '{}' must be true or false", key)};
			break;

		case McpParamType::String:
			if (!value.is_string()) throw McpToolError{fmt::format("Argument '{}' must be a string", key)};
			if (!param.values.empty() && std::ranges::find(param.values, value.get_ref<const std::string &>()) == param.values.end()) {
				throw McpToolError{fmt::format("Argument '{}' must be one of: {}", key, JoinNames(param.values))};
			}
			break;

		case McpParamType::Object:
			if (!value.is_object()) throw McpToolError{fmt::format("Argument '{}' must be an object", key)};
			if (!param.items.empty()) CheckArguments(param.items, value, key + ".");
			break;

		case McpParamType::List:
			if (!value.is_array()) throw McpToolError{fmt::format("Argument '{}' must be a list", key)};
			if (static_cast<int64_t>(value.size()) < param.min || static_cast<int64_t>(value.size()) > param.max) {
				throw McpToolError{fmt::format("Argument '{}' must have from {} to {} items", key, param.min, param.max)};
			}
			for (size_t i = 0; i < value.size(); i++) {
				const std::string item = fmt::format("{}[{}]", key, i);
				if (param.items.front().name.empty()) {
					CheckArgument(param.items.front(), value[i], item);
				} else {
					if (!value[i].is_object()) throw McpToolError{fmt::format("Argument '{}' must be an object", item)};
					CheckArguments(param.items, value[i], item + ".");
				}
			}
			break;
	}
}

/**
 * Check the arguments of a call against the parameters of the tool.
 * @param where Text before the names in errors, for the fields of an item of a list.
 */
static void CheckArguments(const std::vector<McpParam> &params, const nlohmann::json &arguments, const std::string &where)
{
	for (const auto &[key, value] : arguments.items()) {
		auto it = std::ranges::find(params, key, &McpParam::name);
		if (it == params.end()) {
			std::string names;
			for (const McpParam &param : params) names += fmt::format("{}{}", names.empty() ? "" : ", ", param.name);
			throw McpToolError{fmt::format("Unknown argument '{}{}', {} has: {}", where, key, where.empty() ? "this tool" : "it", names.empty() ? "no arguments" : names)};
		}
		CheckArgument(*it, value, where + key);
	}

	for (const McpParam &param : params) {
		if (param.required && !arguments.contains(param.name)) throw McpToolError{fmt::format("Argument '{}{}' is missing", where, param.name)};
	}
}

/** Check the arguments of a call which another tool makes. */
void McpCheckArguments(const McpToolDef &tool, const nlohmann::json &arguments)
{
	CheckArguments(tool.params, arguments);
}

/** Check that the player has a company for which something can be done. */
static void CheckCanAct()
{
	if (_game_mode != GameMode::Normal) throw McpToolError{"This is not possible in the scenario editor"};
	if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company"};
}

/** Find out what a call of a tool which changes the game would cost. */
static McpToolResult EstimateCost(const McpArgs &args)
{
	const std::string name = args.Str("tool");
	const McpToolDef *tool = McpFindTool(name);
	assert(tool != nullptr && tool->Acts());
	CheckArguments(tool->params, args.Object("arguments"));
	CheckCanAct();
	if (tool->estimate) return tool->estimate(McpArgs{args.Object("arguments")});
	return McpEstimateAction(tool->act(McpArgs{args.Object("arguments")}));
}

/** Add the tool which tells the costs of the tools which change the game; has to come after all of them. */
static void AddEstimateTool(std::vector<McpToolDef> &tools)
{
	std::vector<std::string_view> names;
	for (const McpToolDef &tool : tools) {
		if (tool.Acts()) names.push_back(tool.name);
	}
	tools.push_back({"estimate_cost", "Cost of an action",
			"Find out what building or buying something would cost and whether it is possible, without doing it, like holding shift in the game. Takes the name and the arguments of the tool which would do it. Always allowed, also when the player does not allow assistants to build.",
			{
				{"tool", McpParamType::String, "The tool which would be called", true, std::move(names)},
				{"arguments", McpParamType::Object, "The arguments it would be called with", true},
			}, EstimateCost});
}

/**
 * Run a tool.
 * @param name Name of an existing tool.
 * @param arguments The arguments, a JSON object.
 * @return The result, or the work to do in the next frames.
 * @throws McpToolError when the tool cannot give a result.
 */
McpToolResult McpRunTool(std::string_view name, const nlohmann::json &arguments)
{
	const McpToolDef *tool = McpFindTool(name);
	assert(tool != nullptr);

	CheckArguments(tool->params, arguments);
	if (tool->needs_game && !McpIsGameReadable()) {
		throw McpToolError{HasModalProgress() ? "The game is busy generating or loading a map, try again later" : "No game is running, only the main menu is open"};
	}

	try {
		if (tool->Acts()) {
			if (!_settings_client.gui.mcp_server_build) {
				throw McpToolError{"The player does not allow assistants to build and to spend money. They can turn it on in the game: Game options > Advanced > Network > Let AI assistants build and spend money. estimate_cost works without it"};
			}
			CheckCanAct();
			if (tool->act) return McpStartAction(tool->act(McpArgs{arguments}));
		}
		return tool->run(McpArgs{arguments});
	} catch (const nlohmann::json::exception &e) {
		throw McpToolError{e.what()};
	}
}

/* ---- Conversion of values ---- */

/** Get a text of the game without control codes. */
std::string McpText(StringID str)
{
	return McpCleanText(GetString(str));
}

/** Format a date as year-month-day. */
std::string McpDate(CalTime::Date date)
{
	const CalTime::YearMonthDay ymd = CalTime::ConvertDateToYMD(date);
	return fmt::format("{:04}-{:02}-{:02}", ymd.year.base(), ymd.month + 1, ymd.day);
}

/** Convert an amount of money to the currency the player sees. */
int64_t McpMoney(Money money)
{
	return (money * static_cast<int64_t>(GetCurrency().rate)).base();
}

/** Convert an amount of money with 8 bits for the part behind the point, rounded to hundredths. */
double McpMoneyFract(Money money)
{
	return std::round(static_cast<double>((money * static_cast<int64_t>(GetCurrency().rate)).base()) * 100 / 256) / 100;
}

/** Describe an owner: the id of a company, or a word for other owners. */
McpJson McpOwner(Owner owner)
{
	if (owner < MAX_COMPANIES) return owner.base();
	if (owner == OWNER_TOWN) return "town";
	if (owner == OWNER_WATER) return "water";
	if (owner == OWNER_DEITY) return "game script";
	return nullptr;
}

McpJson McpCompanyName(CompanyID company)
{
	if (!Company::IsValidID(company)) return nullptr;
	return McpCleanText(GetString(STR_COMPANY_NAME, company));
}

/** Get the ids of the existing companies of a set. */
McpJson McpCompanies(CompanyMask companies)
{
	McpJson list = McpJson::array();
	for (const Company *c : Company::Iterate()) {
		if (companies.Test(c->index)) list.push_back(c->index.base());
	}
	return list;
}

std::string McpCargoName(CargoType cargo)
{
	if (!IsValidCargoType(cargo) || !CargoSpec::Get(cargo)->IsValid()) return "none";
	return McpText(CargoSpec::Get(cargo)->name);
}

McpJson McpCargoNames(CargoTypes cargoes)
{
	McpJson list = McpJson::array();
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		if (cargoes.Test(cs->Index())) list.push_back(McpText(cs->name));
	}
	return list;
}

/** Find a cargo by its name, label or id. */
CargoType McpFindCargo(const std::string &name)
{
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		if (StrEqualsIgnoreCase(McpText(cs->name), name) || StrEqualsIgnoreCase(cs->label.AsString(), name) || fmt::format("{}", to_underlying(cs->Index())) == name) return cs->Index();
	}
	throw McpToolError{fmt::format("There is no cargo '{}', the cargoes are: {}", name, JoinNames(McpCargoNames(CargoTypes{UINT64_MAX}).get<std::vector<std::string>>()))};
}

std::optional<CargoType> McpCargoArg(const McpArgs &args)
{
	if (!args.Has("cargo")) return std::nullopt;
	return McpFindCargo(args.Str("cargo"));
}

/** Get the company argument, checking that the company exists. */
std::optional<CompanyID> McpCompanyArg(const McpArgs &args)
{
	const std::optional<int64_t> id = args.OptInt("company");
	if (!id.has_value()) return std::nullopt;
	const CompanyID company{static_cast<uint8_t>(*id)};
	if (!Company::IsValidID(company)) throw McpToolError{fmt::format("There is no company with id {}, use list_companies", *id)};
	return company;
}

std::string_view McpVehicleTypeName(VehicleType type)
{
	return type < VehicleType::CompanyEnd ? MCP_VEHICLE_TYPES[to_underlying(type)] : "other";
}

std::optional<VehicleType> McpVehicleTypeArg(const McpArgs &args)
{
	if (!args.Has("type")) return std::nullopt;
	return static_cast<VehicleType>(std::ranges::find(MCP_VEHICLE_TYPES, args.Str("type")) - MCP_VEHICLE_TYPES.begin());
}

/** Convert a speed in km-ish/h to the unit the player sees. */
uint McpSpeed(uint speed, VehicleType type)
{
	/* The same as ConvertKmhishSpeedToDisplaySpeed, but in whole units also when the unit is shown with decimals. */
	return ConvertSpeedToUnitDisplaySpeed(speed * 10, type) / 16;
}

/** Add the coordinates of a tile to a description. */
void McpSetTile(McpJson &json, TileIndex tile)
{
	if (tile == INVALID_TILE || tile >= Map::Size()) return;
	json["x"] = TileX(tile);
	json["y"] = TileY(tile);
}

/** Whether a name contains the text the client searches for. */
bool McpNameMatches(const McpArgs &args, std::string_view name)
{
	return !args.Has("name") || StrContainsIgnoreCase(name, args.Str("name"));
}

/* ---- Common parameters ---- */

McpParam McpCompanyParam(std::string description)
{
	return {"company", McpParamType::Integer, std::move(description), false, {}, 0, MAX_COMPANIES - 1};
}

McpParam McpCargoParam(std::string description)
{
	return {"cargo", McpParamType::String, std::move(description) + " (name or label of the cargo, see list_cargoes)"};
}

McpParam McpNameParam()
{
	return {"name", McpParamType::String, "Only those whose name contains this text"};
}

McpParam McpIdParam(std::string description)
{
	return {"id", McpParamType::Integer, std::move(description), true};
}

void McpAddPageParams(std::vector<McpParam> &params, int def, int max)
{
	params.push_back({"offset", McpParamType::Integer, "Number of results to skip, for reading long lists in parts"});
	params.push_back({"limit", McpParamType::Integer, fmt::format("Maximum number of results, {} by default", def), false, {}, 1, max});
}

/**
 * Add the parameters with which clients choose what they want to know, to keep results small.
 * @param fields All fields at the top level of a result, apart from the id.
 * @param brief The most important ones.
 */
void McpAddFieldParams(std::vector<McpParam> &params, const std::vector<std::string_view> &fields, const std::vector<std::string_view> &brief)
{
	params.push_back({"fields", McpParamType::List, "Only these fields of the result, and the id; keeps it small", false, {}, 1, static_cast<int64_t>(fields.size()), {{"", McpParamType::String, "Name of a field", false, fields}}});
	params.push_back({"brief", McpParamType::Boolean, fmt::format("Only the most important fields: {}", JoinNames(brief))});
}

/** Remove the fields which the client did not ask for. */
void McpKeepFields(McpJson &json, const McpArgs &args, const std::vector<std::string_view> &brief)
{
	const bool only_brief = args.Bool("brief", false);
	if (!args.Has("fields") && !only_brief) return;
	McpJson kept = McpJson::object();
	for (auto &[key, value] : json.items()) {
		const bool wanted = key == "id" || (only_brief && std::ranges::find(brief, key) != brief.end()) ||
				(args.Has("fields") && std::ranges::find(args.List("fields"), nlohmann::json(key)) != args.List("fields").end());
		if (wanted) kept[key] = std::move(value);
	}
	json = std::move(kept);
}

McpParam McpOwnSectorsParam()
{
	return {"own_sectors_only", McpParamType::Boolean, "Only those in sectors in which the company of the player may build; without effect when the game has no sectors"};
}

/** Get the company whose sectors results are limited to, or an invalid one if they are not limited. */
CompanyID McpOwnSectorsArg(const McpArgs &args)
{
	if (!args.Bool("own_sectors_only", false) || !AreSectorsEnabled()) return CompanyID::Invalid();
	if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company, so 'own_sectors_only' cannot be used"};
	return _local_company;
}

void McpAddNearParams(std::vector<McpParam> &params)
{
	params.push_back({"near_x", McpParamType::Integer, "With near_y: a tile; results get their distance to it and the closest come first, unless sort_by is given", false, {}, 0, 1 << 20});
	params.push_back({"near_y", McpParamType::Integer, "See near_x", false, {}, 0, 1 << 20});
	params.push_back({"max_distance", McpParamType::Integer, "Only those at most this many tiles from near_x, near_y (along the axes, as cargo is paid for)"});
}

McpNear::McpNear(const McpArgs &args)
{
	if (!args.Has("near_x") && !args.Has("near_y")) {
		if (args.Has("max_distance")) throw McpToolError{"The argument 'max_distance' needs 'near_x' and 'near_y'"};
		return;
	}
	if (!args.Has("near_x") || !args.Has("near_y")) throw McpToolError{"Give both 'near_x' and 'near_y'"};
	const int64_t x = args.Int("near_x", 0);
	const int64_t y = args.Int("near_y", 0);
	if (x >= Map::SizeX() || y >= Map::SizeY()) throw McpToolError{fmt::format("Tile ({}, {}) is outside of the map, which has {} x {} tiles", x, y, Map::SizeX(), Map::SizeY())};
	this->centre = TileXY(static_cast<uint>(x), static_cast<uint>(y));
	this->max_distance = static_cast<uint>(args.Int("max_distance", UINT_MAX));
}

uint McpNear::Distance(TileIndex tile) const
{
	return tile == INVALID_TILE ? UINT_MAX : DistanceManhattan(this->centre, tile);
}

/* ---- Game ---- */

/** The names of the vehicle types where all types are described together. */
static constexpr std::string_view VEHICLE_GROUPS[] = {"trains", "road_vehicles", "ships", "aircraft"};
static_assert(lengthof(VEHICLE_GROUPS) == to_underlying(VehicleType::CompanyEnd));

/** Get the unit of the sharing fees of a vehicle type. */
static std::string_view SharingFeeUnit(VehicleType type)
{
	return type == VehicleType::Train ? "per tile of train length per day" : "per day in a station";
}

/** Describe the fees for the use of the infrastructure of other companies. */
static McpJson SharingSettings()
{
	McpJson json = {{"note", "a day is 74 ticks; companies can set their own fees, see get_company"}};
	for (VehicleType type : {VehicleType::Train, VehicleType::Road, VehicleType::Ship, VehicleType::Aircraft}) {
		const size_t i = to_underlying(type);
		json[std::string{VEHICLE_GROUPS[i]}] = {
			{"allowed", _settings_game.economy.infrastructure_sharing[i]},
			{"standard_fee", McpMoneyFract(GetSharingFeeFract(type))},
			{"highest_fee", McpMoneyFract(GetSharingFeeMaxFract(type))},
			{"unit", SharingFeeUnit(type)},
		};
	}
	json["days_of_notice_before_a_fee_rises"] = _settings_game.economy.sharing_fee_notice_days;
	json["fees_rise_with_inflation"] = _settings_game.economy.sharing_fee_inflation;
	return json;
}

static McpToolResult GetGameInfo(const McpArgs &)
{
	McpJson json;
	json["version"] = std::string{_openttd_revision};
	if (!McpIsGameReadable()) {
		json["state"] = HasModalProgress() ? "generating or loading a map" : "main menu";
		return json;
	}

	static constexpr std::string_view LANDSCAPES[] = {"temperate", "sub-arctic", "sub-tropical", "toyland"};

	json["state"] = _game_mode == GameMode::Editor ? "scenario editor" : (_pause_mode.Any() ? "paused" : "running");
	json["multiplayer"] = _networking ? (_network_server ? "server" : "client") : "no";
	if (_networking) json["server_name"] = McpCleanText(_network_server ? _settings_client.network.server_name : _network_server_name);
	/* Only as a client: when hosting or playing alone the setting still names a server of an earlier game. */
	if (_networking && !_network_server) json["server_address"] = McpCleanText(_settings_client.network.last_joined);

	json["date"] = McpDate(CalTime::CurDate());
	const EconTime::YearMonthDay &economy_date = EconTime::CurYMD();
	json["economy_date"] = fmt::format("{:04}-{:02}-{:02}", economy_date.year.base(), economy_date.month + 1, economy_date.day);
	json["time"] = {
		{"economy_uses_real_time", EconTime::UsingWallclockUnits()},
		{"ticks_per_economy_day", DAY_TICKS * DayLengthFactor()},
		{"timetable_unit", _settings_time.time_in_minutes ? "minute" : (EconTime::UsingWallclockUnits() ? "second" : "day")},
		{"ticks_per_timetable_unit", TimetableDisplayUnitSize()},
		{"current_tick", _state_ticks.base()},
	};
	if (_settings_time.time_in_minutes) json["time"]["clock"] = fmt::format("{:02}:{:02}", _settings_time.NowInTickMinutes().ClockHour(), _settings_time.NowInTickMinutes().ClockMinute());
	json["map"] = {{"size_x", Map::SizeX()}, {"size_y", Map::SizeY()}, {"landscape", LANDSCAPES[to_underlying(_settings_game.game_creation.landscape)]}};
	if (_settings_game.game_creation.landscape == LandscapeType::Arctic) json["map"]["snow_line_height"] = GetSnowLine();

	const Company *own = Company::GetIfValid(_local_company);
	json["own_company"] = own == nullptr ? McpJson(nullptr) : McpJson{{"id", own->index.base()}, {"name", McpCompanyName(own->index)}};

	const CurrencySpec &currency = GetCurrency();
	json["units"] = {
		{"currency", {{"code", currency.code}, {"prefix", McpCleanText(currency.prefix)}, {"suffix", McpCleanText(currency.suffix)}, {"note", "all amounts of money in the results are in this currency"}}},
		{"speed_of_trains_and_road_vehicles", McpText(GetVelocityUnitName(VehicleType::Train))},
		{"speed_of_ships_and_aircraft", McpText(GetVelocityUnitName(VehicleType::Aircraft))},
		{"power", "hp"},
		{"weight", "t"},
	};

	uint vehicles[to_underlying(VehicleType::CompanyEnd)] = {};
	for (const Company *c : Company::Iterate()) {
		for (VehicleType vt = VehicleType::Begin; vt != VehicleType::CompanyEnd; vt++) vehicles[to_underlying(vt)] += c->group_all[vt].num_vehicle;
	}
	json["counts"] = {
		{"companies", Company::GetNumItems()},
		{"towns", Town::GetNumItems()},
		{"industries", Industry::GetNumItems()},
		{"stations_and_waypoints", BaseStation::GetNumItems()},
		{"trains", vehicles[to_underlying(VehicleType::Train)]},
		{"road_vehicles", vehicles[to_underlying(VehicleType::Road)]},
		{"ships", vehicles[to_underlying(VehicleType::Ship)]},
		{"aircraft", vehicles[to_underlying(VehicleType::Aircraft)]},
	};

	std::string_view breakdowns = "normal";
	switch (_settings_game.difficulty.vehicle_breakdowns) {
		case VehicleBreakdowns::None: breakdowns = "none"; break;
		case VehicleBreakdowns::Reduced: breakdowns = "reduced"; break;
		case VehicleBreakdowns::VeryReduced: breakdowns = "very reduced"; break;
		default: break;
	}
	json["economy"] = {
		{"recession", EconomyIsInRecession()},
		{"inflation", _settings_game.economy.inflation},
		{"interest_rate_percent", _economy.interest_rate},
		{"infrastructure_maintenance", _settings_game.economy.infrastructure_maintenance},
		{"sectors", AreSectorsEnabled()},
		{"breakdowns", breakdowns},
		{"vehicle_limits_per_company", {
			{"trains", _settings_game.vehicle.max_trains},
			{"road_vehicles", _settings_game.vehicle.max_roadveh},
			{"ships", _settings_game.vehicle.max_ships},
			{"aircraft", _settings_game.vehicle.max_aircraft},
		}},
		{"infrastructure_sharing", SharingSettings()},
		{"used_vehicle_market", IsUsedVehicleMarketEnabled()},
	};
	return json;
}

/* ---- Companies ---- */

static McpJson CompanyBrief(const Company *c)
{
	McpJson json = {
		{"id", c->index.base()},
		{"number_shown_in_game", c->index.base() + 1},
		{"name", McpCompanyName(c->index)},
		{"president", McpCleanText(GetString(STR_PRESIDENT_NAME, c->index))},
		{"own", c->index == _local_company},
		{"computer_player", c->is_ai},
		{"founded", c->InauguratedDisplayYear()},
		{"money", McpMoney(c->money)},
		{"loan", McpMoney(c->current_loan)},
		{"company_value", McpMoney(CalculateCompanyValue(c))},
	};
	if (c->num_valid_stat_ent > 0) {
		const CompanyEconomyEntry &last = c->old_economy[0];
		json["last_quarter"] = {
			{"income", McpMoney(last.income)},
			{"expenses", McpMoney(last.expenses)},
			{"operating_profit", McpMoney(last.income + last.expenses)},
			{"delivered_cargo", last.delivered_cargo.GetSum<OverflowSafeInt64>().base()},
			{"performance_rating", last.performance_history},
		};
	}
	json["vehicles"] = {
		{"trains", c->group_all[VehicleType::Train].num_vehicle},
		{"road_vehicles", c->group_all[VehicleType::Road].num_vehicle},
		{"ships", c->group_all[VehicleType::Ship].num_vehicle},
		{"aircraft", c->group_all[VehicleType::Aircraft].num_vehicle},
	};
	return json;
}

static McpToolResult ListCompanies(const McpArgs &)
{
	McpJson list = McpJson::array();
	for (const Company *c : Company::Iterate()) list.push_back(CompanyBrief(c));
	return McpJson{{"companies", std::move(list)}};
}

/** Describe what the infrastructure of a company costs, as it is paid each month. */
static McpJson InfrastructureCost(const Company *c)
{
	const CompanyInfrastructure &infra = c->infrastructure;
	Money rail = 0;
	for (RailType rt : EnumRange(RAILTYPE_END)) {
		if (infra.rail[rt] != 0) rail += RailMaintenanceCost(rt, infra.rail[rt], infra.GetRailTotal());
	}
	Money road = 0;
	for (RoadType rt : EnumRange(ROADTYPE_END)) {
		if (infra.road[rt] != 0) road += RoadMaintenanceCost(rt, infra.road[rt], RoadTypeIsRoad(rt) ? infra.GetRoadTotal() : infra.GetTramTotal());
	}
	const Money signals = SignalMaintenanceCost(infra.signal);
	const Money canals = CanalMaintenanceCost(infra.water);
	const Money stations = StationMaintenanceCost(infra.station);
	const Money airports = AirportMaintenanceCost(c->index);
	return {
		{"charged", _settings_game.economy.infrastructure_maintenance},
		{"rail", McpMoney(rail)}, {"signals", McpMoney(signals)}, {"road_and_tram", McpMoney(road)}, {"canals", McpMoney(canals)}, {"stations", McpMoney(stations)}, {"airports", McpMoney(airports)},
		{"total", McpMoney(rail + signals + road + canals + stations + airports)},
	};
}

/** Describe what other companies pay for the use of the infrastructure of a company. */
static McpJson SharingFees(const Company *c)
{
	McpJson json;
	for (VehicleType type : {VehicleType::Train, VehicleType::Road, VehicleType::Ship, VehicleType::Aircraft}) {
		const size_t i = to_underlying(type);
		const CompanySharingFee &fee = c->sharing_fees[i];
		McpJson entry = {
			{"allowed", _settings_game.economy.infrastructure_sharing[i]},
			{"fee", McpMoneyFract(GetCompanySharingFeeFract(type, c->index))},
			{"unit", SharingFeeUnit(type)},
			{"own_fee_instead_of_standard_fee", fee.custom},
		};
		if (fee.pending) {
			CompanySharingFee later = fee;
			later.custom = fee.pending_custom;
			later.fee = fee.pending_fee;
			entry["announced_fee"] = McpMoneyFract(GetEffectiveSharingFeeFract(later, GetSharingFeeFract(type), GetSharingFeeMaxFract(type)));
			entry["days_until_announced_fee"] = (fee.pending_date - EconTime::CurDate()).base();
		}
		json[std::string{VEHICLE_GROUPS[i]}] = std::move(entry);
	}
	return json;
}

/** The fields of a single company. */
static const std::vector<std::string_view> COMPANY_FIELDS{"number_shown_in_game", "name", "president", "own", "computer_player", "founded", "money", "loan", "company_value", "last_quarter", "vehicles", "max_loan", "months_unable_to_pay",
		"headquarters", "current_quarter", "finances", "performance_details", "infrastructure", "infrastructure_cost_per_month", "sharing_fees_charged_to_others", "sectors_with_building_rights"};
static const std::vector<std::string_view> COMPANY_BRIEF_FIELDS{"name", "money", "loan", "current_quarter", "vehicles"};

static McpToolResult GetCompany(const McpArgs &args)
{
	std::optional<CompanyID> id = McpCompanyArg(args);
	if (!id.has_value()) {
		if (!Company::IsValidID(_local_company)) throw McpToolError{"The player has no company, give the argument 'company'"};
		id = _local_company;
	}
	Company *c = Company::Get(*id);

	McpJson json = CompanyBrief(c);
	json["max_loan"] = McpMoney(c->GetMaxLoan());
	json["months_unable_to_pay"] = c->months_of_bankruptcy;
	if (c->location_of_HQ != INVALID_TILE) {
		McpJson hq;
		McpSetTile(hq, c->location_of_HQ);
		json["headquarters"] = std::move(hq);
	}

	json["current_quarter"] = {
		{"income", McpMoney(c->cur_economy.income)},
		{"expenses", McpMoney(c->cur_economy.expenses)},
		{"operating_profit", McpMoney(c->cur_economy.income + c->cur_economy.expenses)},
	};
	McpJson delivered = McpJson::object();
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		if (c->cur_economy.delivered_cargo[cs->Index()] != 0) delivered[McpText(cs->name)] = c->cur_economy.delivered_cargo[cs->Index()];
	}
	json["current_quarter"]["delivered_cargo"] = std::move(delivered);

	/* Costs are positive in the game, incomes negative; show them the way the finances window does. */
	static constexpr std::string_view EXPENSES[] = {
		"construction", "new_vehicles", "train_running_costs", "road_vehicle_running_costs", "aircraft_running_costs", "ship_running_costs", "property_maintenance",
		"train_income", "road_vehicle_income", "aircraft_income", "ship_income", "loan_interest", "other", "infrastructure_sharing_costs", "infrastructure_sharing_income",
	};
	static_assert(lengthof(EXPENSES) == to_underlying(ExpensesType::End));
	static constexpr std::string_view YEARS[] = {"this_year", "last_year", "year_before_last"};
	McpJson finances;
	for (size_t year = 0; year < c->yearly_expenses.size(); year++) {
		McpJson entries = McpJson::object();
		Money total = 0;
		for (size_t i = 0; i < lengthof(EXPENSES); i++) {
			const Money amount = -c->yearly_expenses[year][static_cast<ExpensesType>(i)];
			total += amount;
			if (amount != 0) entries[std::string{EXPENSES[i]}] = McpMoney(amount);
		}
		entries["total"] = McpMoney(total);
		finances[std::string{YEARS[year]}] = std::move(entries);
	}
	json["finances"] = std::move(finances);

	/* The same as the performance details window: this updates only the numbers that window shows. */
	static constexpr std::string_view SCORES[] = {
		"profitable_vehicles", "stations_with_recent_service", "lowest_vehicle_profit", "lowest_quarterly_income", "highest_quarterly_income", "cargo_delivered_last_year", "cargo_types_delivered", "money", "loan",
	};
	static_assert(lengthof(SCORES) == to_underlying(ScoreID::Total));
	UpdateCompanyRatingAndValue(c, false);
	McpJson rating;
	for (size_t i = 0; i < lengthof(SCORES); i++) {
		const ScoreID score = static_cast<ScoreID>(i);
		const ScoreInfo &info = _score_info[score];
		const int64_t value = _score_part[c->index][score];
		const bool money = score == ScoreID::MinProfit || score == ScoreID::MinIncome || score == ScoreID::MaxIncome || score == ScoreID::Money || score == ScoreID::Loan;
		auto show = [money](int64_t v) { return money ? McpMoney(v) : v; };
		McpJson part = {{"value", show(score == ScoreID::Loan ? info.needed - value : value)}};
		if (score == ScoreID::Loan) {
			part["best_at"] = 0;
		} else {
			part["needed_for_all_points"] = show(info.needed);
		}
		part["points"] = Clamp<int64_t>(value, 0, info.needed) * info.score / info.needed;
		part["max_points"] = info.score;
		rating[std::string{SCORES[i]}] = std::move(part);
	}
	json["performance_details"] = std::move(rating);

	McpJson rail = McpJson::object();
	for (RailType rt : EnumRange(RAILTYPE_END)) {
		if (c->infrastructure.rail[rt] != 0) rail[McpText(GetRailTypeInfo(rt)->strings.name)] = c->infrastructure.rail[rt];
	}
	McpJson road = McpJson::object();
	for (RoadType rt : EnumRange(ROADTYPE_END)) {
		if (c->infrastructure.road[rt] != 0) road[McpText(GetRoadTypeInfo(rt)->strings.name)] = c->infrastructure.road[rt];
	}
	json["infrastructure"] = {
		{"rail_pieces", std::move(rail)}, {"road_and_tram_pieces", std::move(road)}, {"signals", c->infrastructure.signal}, {"canal_tiles", c->infrastructure.water},
		{"station_tiles", c->infrastructure.station}, {"airports", c->infrastructure.airport},
	};
	json["infrastructure_cost_per_month"] = InfrastructureCost(c);
	json["sharing_fees_charged_to_others"] = SharingFees(c);

	if (AreSectorsEnabled()) {
		McpJson sectors = McpJson::array();
		for (const Sector *s : Sector::Iterate()) {
			if (s->HasRights(c->index)) sectors.push_back({{"id", s->index.base()}, {"name", McpCleanText(GetSectorName(s->index))}});
		}
		json["sectors_with_building_rights"] = std::move(sectors);
	}
	McpKeepFields(json, args, COMPANY_BRIEF_FIELDS);
	return json;
}

/* ---- Cargoes, subsidies, sectors ---- */

static McpToolResult ListCargoes(const McpArgs &)
{
	const bool seconds = EconTime::UsingWallclockUnits();
	McpJson list = McpJson::array();
	for (const CargoSpec *cs : _sorted_cargo_specs) {
		list.push_back({
			{"id", to_underlying(cs->Index())},
			{"label", cs->label.AsString()},
			{"name", McpText(cs->name)},
			{"freight", cs->is_freight},
			{"weight_of_16_units_t", cs->weight},
			{"payment_for_100_units_over_100_tiles", {
				{"immediately", McpMoney(GetTransportedGoodsIncome(100, 100, 0, cs->Index()))},
				{seconds ? "after_40_seconds" : "after_20_days", McpMoney(GetTransportedGoodsIncome(100, 100, 8, cs->Index()))},
				{seconds ? "after_100_seconds" : "after_50_days", McpMoney(GetTransportedGoodsIncome(100, 100, 20, cs->Index()))},
				{seconds ? "after_200_seconds" : "after_100_days", McpMoney(GetTransportedGoodsIncome(100, 100, 40, cs->Index()))},
			}},
		});
	}
	return McpJson{{"cargoes", std::move(list)}, {"note", "the days are those a vehicle travels, of 74 ticks each; calculate_cargo_payment gives the income of a delivery, get_graph with graph=cargo_payment_rates the whole payment curve"}};
}

/** Describe an end of a subsidy. */
static McpJson SubsidyEnd(const Source &source, TileIndex &tile, TileArea &area)
{
	McpJson json;
	if (source.type == SourceType::Industry) {
		const Industry *i = Industry::GetIfValid(IndustryID(source.id));
		if (i == nullptr) return nullptr;
		tile = i->location.tile;
		area = i->location;
		json = {{"type", "industry"}, {"id", source.id}, {"name", McpCleanText(i->GetCachedName())}};
	} else {
		const Town *t = Town::GetIfValid(TownID(source.id));
		if (t == nullptr) return nullptr;
		tile = t->xy;
		area = TileArea(t->xy, 1, 1);
		json = {{"type", "town"}, {"id", source.id}, {"name", McpCleanText(GetString(STR_TOWN_NAME, t->index))}};
	}
	McpSetTile(json, tile);
	if (const SectorID sector = GetTileSector(tile); sector != SectorID::Invalid()) json["sector_id"] = sector.base();
	return json;
}

static McpToolResult ListSubsidies(const McpArgs &args)
{
	const CompanyID own_sectors = McpOwnSectorsArg(args);
	McpJson list = McpJson::array();
	for (const Subsidy *s : Subsidy::Iterate()) {
		TileIndex from = INVALID_TILE;
		TileIndex to = INVALID_TILE;
		TileArea from_area;
		TileArea to_area;
		McpJson from_json = SubsidyEnd(s->src, from, from_area);
		McpJson to_json = SubsidyEnd(s->dst, to, to_area);
		if (own_sectors != CompanyID::Invalid() && (from == INVALID_TILE || to == INVALID_TILE || !CompanyHasSectorRightsInAreas(from_area, to_area, own_sectors))) continue;
		McpJson json = {
			{"id", s->index.base()},
			{"cargo", McpCargoName(s->cargo_type)},
			{"from", std::move(from_json)},
			{"to", std::move(to_json)},
			{"status", s->IsAwarded() ? "awarded" : "offered"},
			{"months_left", s->remaining},
		};
		if (from != INVALID_TILE && to != INVALID_TILE) json["distance"] = DistanceManhattan(from, to);
		if (s->IsAwarded()) json["company"] = McpOwner(s->awarded);
		list.push_back(std::move(json));
	}
	static constexpr int MULTIPLIERS[] = {150, 200, 300, 400};
	return McpJson{{"payment_percent_of_awarded_subsidies", MULTIPLIERS[std::min<uint>(_settings_game.difficulty.subsidy_multiplier, lengthof(MULTIPLIERS) - 1)]}, {"subsidies", std::move(list)}};
}

static McpToolResult ListSectors(const McpArgs &)
{
	McpJson list = McpJson::array();
	for (const Sector *s : Sector::Iterate()) {
		McpJson json = {{"id", s->index.base()}, {"name", McpCleanText(GetSectorName(s->index))}, {"tiles", s->tile_count}};
		if (s->centre != INVALID_TILE) {
			json["centre"] = McpJson::object();
			McpSetTile(json["centre"], s->centre);
		}
		json["companies_with_building_rights"] = McpCompanies(s->rights);
		json["price"] = McpMoney(s->GetPrice());
		if (Company::IsValidID(_local_company) && !s->HasRights(_local_company)) json["price_for_own_company"] = McpMoney(s->GetPriceFor(_local_company));
		if (s->no_first_pick) json["not_available_as_free_first_sector"] = true;
		list.push_back(std::move(json));
	}
	return McpJson{{"sectors_enabled", AreSectorsEnabled()}, {"sectors", std::move(list)}};
}

/* ---- Engines ---- */

std::string McpEngineName(EngineID engine)
{
	return McpCleanText(GetString(STR_ENGINE_NAME, PackEngineNameDParam(engine, EngineNameContext::Generic)));
}

/** Get how much of a cargo a model can carry, after a refit if it needs one. */
uint McpEngineCapacity(const Engine *e, CargoType cargo)
{
	return GetCapacityOfArticulatedParts(e->index, cargo)[cargo];
}

/** Get the text which a NewGRF adds to the purchase window for a model, with its lines; empty if there is none. */
std::string McpPurchaseText(EngineID engine)
{
	extern std::optional<std::string> GetNewGRFAdditionalText(EngineID engine);

	const std::optional<std::string> text = GetNewGRFAdditionalText(engine);
	if (!text.has_value()) return {};
	std::string result;
	for (size_t start = 0; start < text->size();) {
		const size_t end = std::min(text->find('\n', start), text->size());
		if (const std::string line = McpCleanText(std::string_view(*text).substr(start, end - start)); !line.empty()) result += (result.empty() ? "" : "\n") + line;
		start = end + 1;
	}
	return result;
}

/** The fields of a model in lists, and the most important ones of them. */
static const std::vector<std::string_view> ENGINE_FIELDS{"name", "type", "wagon", "rail_types", "road_type", "aircraft_type", "range_tiles", "introduced", "price", "running_cost_per_year", "max_speed",
		"power_hp", "weight_t", "tractive_effort_kn", "reliability_percent", "lifetime_years", "cargo", "capacity", "mail_capacity", "capacity_after_refit", "refittable_to", "has_refit_variants", "purchase_text", "available_to_companies"};
static const std::vector<std::string_view> ENGINE_BRIEF_FIELDS{"name", "introduced", "price", "running_cost_per_year", "max_speed", "capacity", "has_refit_variants"};

McpJson McpEngineToJson(const Engine *e, std::optional<CargoType> asked)
{
	const CargoType cargo = e->GetDefaultCargoType();
	uint16_t mail = 0;

	McpJson json = {
		{"id", e->index.base()},
		{"name", McpCleanText(GetString(STR_ENGINE_NAME, PackEngineNameDParam(e->index, EngineNameContext::Generic)))},
		{"type", McpVehicleTypeName(e->type)},
	};

	switch (e->type) {
		case VehicleType::Train: {
			const RailVehicleInfo &info = e->VehInfo<RailVehicleInfo>();
			json["wagon"] = info.railveh_type == RailVehicleType::Wagon;
			McpJson types = McpJson::array();
			for (RailType rt : EnumRange(RAILTYPE_END)) {
				if (info.railtypes.Test(rt)) types.push_back(McpText(GetRailTypeInfo(rt)->strings.name));
			}
			json["rail_types"] = std::move(types);
			break;
		}

		case VehicleType::Road:
			json["road_type"] = McpText(GetRoadTypeInfo(e->VehInfo<RoadVehicleInfo>().roadtype)->strings.name);
			break;

		case VehicleType::Aircraft:
			json["aircraft_type"] = McpText(e->GetAircraftTypeText());
			if (e->GetRange() > 0) json["range_tiles"] = e->GetRange();
			break;

		default:
			break;
	}

	json["introduced"] = McpDate(e->intro_date);
	json["price"] = McpMoney(e->GetCost());
	json["running_cost_per_year"] = McpMoney(e->GetDisplayRunningCost());
	if (const uint speed = McpSpeed(e->GetDisplayMaxSpeed(), e->type); speed != 0) {
		json["max_speed"] = speed;
	} else {
		json["max_speed"] = "no limit";
	}
	if (e->IsGroundVehicle()) {
		json["power_hp"] = e->GetPower();
		json["weight_t"] = e->GetDisplayWeight();
		json["tractive_effort_kn"] = e->GetDisplayMaxTractiveEffort() / 1000;
	}
	json["reliability_percent"] = ToPercent16(e->reliability);
	json["lifetime_years"] = DateDeltaToYearDelta(e->GetLifeLengthInDays()).base();
	json["cargo"] = McpCargoName(cargo);
	json["capacity"] = e->IsArticulatedCallbackVehicleType() ? GetTotalCapacityOfArticulatedParts(e->index) : e->GetDisplayDefaultCapacity(&mail);
	if (mail != 0) json["mail_capacity"] = mail;
	if (asked.has_value() && *asked != cargo) json["capacity_after_refit"] = {{"cargo", McpCargoName(*asked)}, {"capacity", McpEngineCapacity(e, *asked)}};
	json["refittable_to"] = McpCargoNames(e->info.refit_mask);
	json["has_refit_variants"] = HasRefitSubtypeTexts(e->index);
	if (std::string text = McpPurchaseText(e->index); !text.empty()) json["purchase_text"] = std::move(text);
	json["available_to_companies"] = McpCompanies(e->company_avail);
	return json;
}

static McpToolResult ListEngines(const McpArgs &args)
{
	const std::optional<VehicleType> type = McpVehicleTypeArg(args);
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const std::optional<CompanyID> company = McpCompanyArg(args);
	const bool all = args.Bool("include_unavailable", false);
	const CalTime::Date after = args.Has("introduced_after") ? McpParseDate(args.Str("introduced_after")) : CalTime::Date{INT32_MIN};
	const CalTime::Date before = args.Has("introduced_before") ? McpParseDate(args.Str("introduced_before")) : CalTime::Date{INT32_MAX};
	const CompanyID buyer = company.has_value() ? *company : (Company::IsValidID(_local_company) ? _local_company : OWNER_DEITY);

	std::vector<const Engine *> engines;
	for (const Engine *e : Engine::Iterate()) {
		if (e->type >= VehicleType::CompanyEnd || !e->IsEnabled()) continue;
		if (type.has_value() && e->type != *type) continue;
		if (e->intro_date < after || e->intro_date > before) continue;
		if (cargo.has_value() && e->GetDefaultCargoType() != *cargo && !e->info.refit_mask.Test(*cargo)) continue;
		if (!all && !IsEngineBuildable(e->index, e->type, buyer)) continue;
		if (!McpNameMatches(args, McpCleanText(GetString(STR_ENGINE_NAME, PackEngineNameDParam(e->index, EngineNameContext::Generic))))) continue;
		engines.push_back(e);
	}

	if (const std::string sort = args.Str("sort_by"); !sort.empty()) {
		McpSort(engines, args.Bool("descending", false), [&](const Engine *e) -> int64_t {
			if (sort == "price") return e->GetCost().base();
			if (sort == "running_cost") return e->GetDisplayRunningCost().base();
			if (sort == "max_speed") return e->GetDisplayMaxSpeed();
			if (sort == "power") return e->IsGroundVehicle() ? e->GetPower() : 0;
			if (sort == "reliability") return e->reliability;
			if (sort == "introduced") return e->intro_date.base();
			return McpEngineCapacity(e, cargo.value_or(e->GetDefaultCargoType()));
		});
	}
	return McpPage(args, "engines", engines, 50, [&](const Engine *e) {
		McpJson json = McpEngineToJson(e, cargo);
		/* Short results have only one capacity, that which the client asked for. */
		if (args.Bool("brief", false) && json.contains("capacity_after_refit")) json["capacity"] = json["capacity_after_refit"]["capacity"];
		McpKeepFields(json, args, ENGINE_BRIEF_FIELDS);
		return json;
	});
}

void McpAddGameTools(std::vector<McpToolDef> &tools)
{
	static const std::vector<std::string_view> ENGINE_SORTS{"price", "running_cost", "max_speed", "power", "reliability", "capacity", "introduced"};

	tools.push_back({"get_game_info", "Game overview",
			"Get the state of the game: name and address of the server when connected to one, date, map size, currency and units used in all other results, own company, numbers of things in the game and the main economy settings. Call this first.",
			{}, GetGameInfo, false});

	tools.push_back({"list_companies", "Companies",
			"List all companies with their money, loan, value, last quarter and numbers of vehicles. Expenses are negative.",
			{}, ListCompanies});

	std::vector<McpParam> company_params{McpCompanyParam("Id of the company, the company of the player by default")};
	McpAddFieldParams(company_params, COMPANY_FIELDS, COMPANY_BRIEF_FIELDS);
	tools.push_back({"get_company", "Company details",
			"Get everything about one company: finances of the last three years by category, current quarter, performance rating with the points of each part, infrastructure with its cost, fees for sharing it, and sectors. Costs are negative in the finances. The history by quarter is in get_graph.",
			std::move(company_params), GetCompany});

	tools.push_back({"list_cargoes", "Cargoes", "List all cargoes of the game with their labels and payment rates.", {}, ListCargoes});
	tools.push_back({"list_subsidies", "Subsidies", "List all offered and awarded subsidies.", {McpOwnSectorsParam()}, ListSubsidies});
	tools.push_back({"list_sectors", "Sectors",
			"List the sectors of the map. When sectors are enabled, a company can only build in sectors in which it bought building rights.", {}, ListSectors});

	std::vector<McpParam> params{
		{"type", McpParamType::String, "Only this type of vehicle", false, MCP_VEHICLE_TYPES},
		McpCompanyParam("List what this company can buy, the company of the player by default"),
		McpCargoParam("Only engines which can carry this cargo, also after a refit"),
		McpNameParam(),
		{"include_unavailable", McpParamType::Boolean, "Also list models which cannot be bought (yet or any more)"},
		{"introduced_after", McpParamType::String, "Only models introduced on this day or later, like '1950-12-31'; for what comes next give today and include_unavailable. All companies can buy a model about a year after that day, see get_engine"},
		{"introduced_before", McpParamType::String, "Only models introduced on this day or earlier"},
		{"sort_by", McpParamType::String, "Order of the results; capacity is that of the cargo in 'cargo'", false, ENGINE_SORTS},
		{"descending", McpParamType::Boolean, "Largest value first"},
	};
	McpAddFieldParams(params, ENGINE_FIELDS, ENGINE_BRIEF_FIELDS);
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_engines", "Vehicle models",
			"List the vehicle models (locomotives, wagons, road vehicles, ships, aircraft) which can be bought, with price, speed, power, capacity, running costs and reliability. With 'cargo', also the capacity after a refit to that cargo; where has_refit_variants is true, the model can have several refits for the same cargo with other capacities: get_engine lists them. 'brief' or 'fields' keep long lists small; with 'brief' and 'cargo', the capacity is that for this cargo. Used vehicles are in list_used_vehicles.",
			std::move(params), ListEngines});
}
