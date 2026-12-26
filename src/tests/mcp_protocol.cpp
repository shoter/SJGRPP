/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_protocol.cpp Test the HTTP and JSON-RPC parts of the MCP server. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../mcp_protocol.h"
#include "../mcp_tools.h"
#include "../mcp_tools_build.h"
#include "../mcp_route_estimate.h"
#include "../mcp_batch.h"
#include "../mcp_path_search.h"
#include "../mcp_tools_internal.h"
#include "../news_type.h"
#include "../openttd.h"
#include "../settings_type.h"

#include <map>
#include <set>
#include <tuple>

#include "../safeguards.h"

namespace {

const McpJson TOOLS = McpJson::array({{{"name", "get_tile"}}});

/** Make a request as it passes the HTTP checks. */
McpHttpRequest Request(const McpJson &body, std::map<std::string, std::string> headers = {})
{
	McpHttpRequest request{"POST", "/mcp", std::move(headers), body.dump(), true};
	request.headers.try_emplace("host", "127.0.0.1:3990");
	request.headers.try_emplace("content-type", "application/json");
	return request;
}

McpJson Message(std::string_view method, McpJson params = McpJson::object())
{
	return {{"jsonrpc", "2.0"}, {"id", 7}, {"method", method}, {"params", std::move(params)}};
}

/** Make the params of a request of the version without handshake. */
McpJson StatelessParams(std::string_view version = "2026-07-28")
{
	return {{"_meta", {{"io.modelcontextprotocol/protocolVersion", version}, {"io.modelcontextprotocol/clientCapabilities", McpJson::object()}}}};
}

McpHttpResponse HandleMessage(const McpHttpRequest &request)
{
	McpAction action = McpHandleRequest(request, TOOLS, "test");
	REQUIRE_FALSE(action.call.has_value());
	return action.response;
}

int CheckStatus(std::map<std::string, std::string> headers, std::string method = "POST", std::string path = "/mcp")
{
	McpHttpRequest request{std::move(method), std::move(path), std::move(headers), "{}", true};
	auto refused = McpCheckHttpRequest(request);
	return refused.has_value() ? refused->status : 0;
}

} /* namespace */

TEST_CASE("McpParseHttpRequest - requests arriving in parts and after each other")
{
	const std::string text = "POST /mcp?x=1 HTTP/1.1\r\nHost: localhost:1\r\nCONTENT-length:  5 \r\n\r\nhello";
	std::string buffer;
	McpHttpRequest request;
	McpHttpResponse error;
	for (char c : text) {
		CHECK(McpParseHttpRequest(buffer, request, error) == McpParseResult::Incomplete);
		buffer.push_back(c);
	}
	buffer += "GET / HTTP/1.0\r\n\r\n";

	REQUIRE(McpParseHttpRequest(buffer, request, error) == McpParseResult::Complete);
	CHECK(request.method == "POST");
	CHECK(request.path == "/mcp");
	CHECK(*request.Header("content-length") == "5");
	CHECK(request.body == "hello");
	CHECK(request.keep_alive);

	REQUIRE(McpParseHttpRequest(buffer, request, error) == McpParseResult::Complete);
	CHECK(request.method == "GET");
	CHECK(request.body.empty());
	CHECK_FALSE(request.keep_alive);
	CHECK(buffer.empty());
}

TEST_CASE("McpParseHttpRequest - invalid requests")
{
	auto status = [](std::string buffer) {
		McpHttpRequest request;
		McpHttpResponse error;
		REQUIRE(McpParseHttpRequest(buffer, request, error) == McpParseResult::Invalid);
		return error.status;
	};
	CHECK(status("hello\r\n\r\n") == 400);
	CHECK(status("POST /mcp SMTP\r\n\r\n") == 400);
	CHECK(status("POST /mcp HTTP/1.1\r\nno colon\r\n\r\n") == 400);
	CHECK(status("POST /mcp HTTP/1.1\r\nContent-Length: -1\r\n\r\n") == 400);
	CHECK(status("POST /mcp HTTP/1.1\r\nContent-Length: 5x\r\n\r\n") == 400);
	CHECK(status("POST /mcp HTTP/1.1\r\nHost: localhost\r\nHost: evil.example\r\n\r\n") == 400);
	CHECK(status("POST /mcp HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n") == 413);
	CHECK(status("POST /mcp HTTP/1.1\r\nContent-Length: 99999999999999999999999\r\n\r\n") == 413);
	CHECK(status("POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n") == 411);
	CHECK(status(std::string(MCP_MAX_HEADER_SIZE + 1, 'x')) == 431);
}

TEST_CASE("McpCheckHttpRequest - only programs on this computer, no web pages")
{
	const std::string json = "application/json";
	CHECK(CheckStatus({{"host", "127.0.0.1:3990"}, {"content-type", json}}) == 0);
	CHECK(CheckStatus({{"host", "LOCALHOST"}, {"content-type", "Application/JSON; charset=utf-8"}}) == 0);
	CHECK(CheckStatus({{"host", "[::1]:3990"}, {"content-type", json}}) == 0);
	CHECK(CheckStatus({{"host", "localhost:3990"}, {"content-type", json}, {"origin", "http://localhost:6274"}}) == 0);

	CHECK(CheckStatus({{"content-type", json}}) == 403);
	CHECK(CheckStatus({{"host", "evil.example:3990"}, {"content-type", json}}) == 403);
	CHECK(CheckStatus({{"host", "localhost.evil.example"}, {"content-type", json}}) == 403);
	CHECK(CheckStatus({{"host", "localhost:80@evil.example"}, {"content-type", json}}) == 403);
	CHECK(CheckStatus({{"host", "localhost:3990"}, {"content-type", json}, {"origin", "https://evil.example"}}) == 403);
	CHECK(CheckStatus({{"host", "localhost:3990"}, {"content-type", json}, {"origin", "http://localhost.evil.example"}}) == 403);
	CHECK(CheckStatus({{"host", "localhost:3990"}, {"content-type", json}, {"origin", "null"}}) == 403);

	CHECK(CheckStatus({{"host", "localhost"}, {"content-type", "text/plain"}}) == 415);
	CHECK(CheckStatus({{"host", "localhost"}}) == 415);
	CHECK(CheckStatus({{"host", "localhost"}}, "GET") == 405);
	CHECK(CheckStatus({{"host", "localhost"}}, "DELETE") == 405);
	CHECK(CheckStatus({{"host", "localhost"}}, "OPTIONS") == 405);
	CHECK(CheckStatus({{"host", "localhost"}, {"content-type", json}}, "POST", "/") == 404);
}

TEST_CASE("McpHandleRequest - versions with a handshake")
{
	auto initialize = [](std::string_view version) {
		McpHttpResponse response = HandleMessage(Request(Message("initialize", {{"protocolVersion", version}})));
		CHECK(response.status == 200);
		McpJson json = McpJson::parse(response.body);
		CHECK(json["id"] == 7);
		CHECK(json["result"]["serverInfo"]["name"] == "openttd");
		CHECK(json["result"]["capabilities"].contains("tools"));
		CHECK_FALSE(json["result"].contains("resultType"));
		return json["result"]["protocolVersion"].get<std::string>();
	};
	CHECK(initialize("2025-06-18") == "2025-06-18");
	CHECK(initialize("2025-11-25") == "2025-11-25");
	CHECK(initialize("1999-01-01") == "2025-11-25");

	McpHttpResponse response = HandleMessage(Request({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}));
	CHECK(response.status == 202);
	CHECK(response.body.empty());

	response = HandleMessage(Request(Message("tools/list"), {{"mcp-protocol-version", "2025-11-25"}}));
	CHECK(McpJson::parse(response.body)["result"] == McpJson{{"tools", TOOLS}});
	CHECK(HandleMessage(Request(Message("tools/list"), {{"mcp-protocol-version", "1999-01-01"}})).status == 400);

	CHECK(McpJson::parse(HandleMessage(Request(Message("ping"))).body)["result"] == McpJson::object());
	CHECK(McpJson::parse(HandleMessage(Request(Message("resources/list"))).body)["error"]["code"] == -32601);
}

TEST_CASE("McpHandleRequest - version without a handshake")
{
	const std::string version = "2026-07-28";
	auto handle = [&](std::string_view method, McpJson params, std::map<std::string, std::string> headers) {
		headers.try_emplace("mcp-protocol-version", version);
		headers.try_emplace("mcp-method", method);
		McpHttpResponse response = HandleMessage(Request(Message(method, std::move(params)), std::move(headers)));
		return std::pair{response.status, McpJson::parse(response.body)};
	};

	auto [status, json] = handle("server/discover", StatelessParams(), {});
	CHECK(status == 200);
	CHECK(json["result"]["resultType"] == "complete");
	CHECK(json["result"]["supportedVersions"][0] == version);
	CHECK(json["result"]["_meta"]["io.modelcontextprotocol/serverInfo"]["name"] == "openttd");

	std::tie(status, json) = handle("tools/list", StatelessParams(), {});
	CHECK(status == 200);
	CHECK(json["result"]["tools"] == TOOLS);
	CHECK(json["result"].contains("ttlMs"));
	CHECK(json["result"].contains("cacheScope"));

	std::tie(status, json) = handle("resources/list", StatelessParams(), {});
	CHECK(status == 404);
	CHECK(json["error"]["code"] == -32601);

	std::tie(status, json) = handle("tools/list", StatelessParams("2030-01-01"), {{"mcp-protocol-version", "2030-01-01"}});
	CHECK(status == 400);
	CHECK(json["error"]["code"] == -32022);
	CHECK(json["error"]["data"]["supported"][0] == version);

	std::tie(status, json) = handle("tools/list", StatelessParams(), {{"mcp-protocol-version", "2025-11-25"}});
	CHECK(status == 400);
	CHECK(json["error"]["code"] == -32020);

	std::tie(status, json) = handle("tools/list", StatelessParams(), {{"mcp-method", "tools/call"}});
	CHECK(status == 400);
	CHECK(json["error"]["code"] == -32020);

	std::tie(status, json) = handle("tools/list", McpJson::object(), {});
	CHECK(status == 400);
	CHECK(json["error"]["code"] == -32602);
}

TEST_CASE("McpHandleRequest - calls of tools")
{
	McpAction action = McpHandleRequest(Request(Message("tools/call", {{"name", "get_tile"}, {"arguments", {{"x", 3}}}})), TOOLS, "test");
	REQUIRE(action.call.has_value());
	CHECK(action.call->name == "get_tile");
	CHECK(action.call->arguments == nlohmann::json{{"x", 3}});
	CHECK_FALSE(action.call->stateless);

	McpJson json = McpJson::parse(McpToolResponse(*action.call, "text \xFF", true, "test").body);
	CHECK(json["id"] == 7);
	CHECK(json["result"]["isError"] == true);
	CHECK(json["result"]["content"][0]["type"] == "text");
	CHECK(json["result"]["content"][0]["text"] == "text \xEF\xBF\xBD");

	McpJson params = StatelessParams();
	params["name"] = "get_tile";
	action = McpHandleRequest(Request(Message("tools/call", params), {{"mcp-protocol-version", "2026-07-28"}, {"mcp-method", "tools/call"}, {"mcp-name", "get_tile"}}), TOOLS, "test");
	REQUIRE(action.call.has_value());
	CHECK(action.call->stateless);
	CHECK(action.call->arguments == nlohmann::json::object());
	CHECK(McpJson::parse(McpToolResponse(*action.call, "", false, "test").body)["result"]["resultType"] == "complete");

	CHECK(HandleMessage(Request(Message("tools/call", params), {{"mcp-protocol-version", "2026-07-28"}, {"mcp-method", "tools/call"}, {"mcp-name", "other"}})).status == 400);
	CHECK(McpJson::parse(HandleMessage(Request(Message("tools/call"))).body)["error"]["code"] == -32602);
}

TEST_CASE("McpHandleRequest - invalid messages")
{
	auto code = [](std::string body) {
		McpHttpRequest request = Request({});
		request.body = std::move(body);
		McpHttpResponse response = HandleMessage(request);
		CHECK(response.status == 400);
		return McpJson::parse(response.body)["error"]["code"].get<int>();
	};
	CHECK(code("") == -32700);
	CHECK(code("{\"jsonrpc\":") == -32700);
	CHECK(code("[]") == -32600);
	CHECK(code("5") == -32600);
	CHECK(code("{\"id\":1,\"method\":\"ping\"}") == -32600);
	CHECK(code("{\"jsonrpc\":\"2.0\",\"id\":{},\"method\":\"ping\"}") == -32600);
	CHECK(code("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\",\"params\":[]}") == -32602);
}

TEST_CASE("McpCleanText - control codes and icons are removed")
{
	CHECK(McpCleanText("Plain text") == "Plain text");
	CHECK(McpCleanText("\xEE\x82\x88" "Red\xEE\x88\x80 train\n") == "Red train");
	CHECK(McpCleanText("Za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 \xE2\x82\xAC \xEF\xBC\xA1") == "Za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 \xE2\x82\xAC \xEF\xBC\xA1");
	CHECK(McpCleanText("\xEE\x82\x88").empty());
}

TEST_CASE("McpGetToolList - the tools are well formed")
{
	std::set<std::string> names;
	std::set<std::string> acting;
	for (const McpJson &tool : McpGetToolList()) {
		const std::string name = tool["name"];
		CAPTURE(name);
		CHECK(names.insert(name).second);
		CHECK(McpHasTool(name));
		CHECK_FALSE(tool["description"].get<std::string>().empty());
		CHECK(tool["inputSchema"]["type"] == "object");
		if (tool["annotations"]["readOnlyHint"] == false) {
			acting.insert(name);
			CHECK(tool["annotations"]["idempotentHint"] == false);
		}
	}
	CHECK(names.contains("get_game_info"));
	CHECK(names.contains("get_last_disconnect"));
	CHECK(names.contains("list_refit_options"));
	CHECK(names.contains("get_engine"));

	/* This one does something to the program of the player, but nothing in the game: it has no cost to estimate. */
	CHECK(acting.erase("join_last_game") == 1);

	/* Assistants may ask the player before they use these, so a tool which changes the game must not be missing here. */
	CHECK(acting == std::set<std::string>{"add_orders", "arrange_train", "build_airport", "build_bridge", "build_canal", "build_depot", "build_dock", "build_lock",
			"build_rail", "build_rail_station", "build_road", "build_road_path", "build_road_stop", "build_signals", "build_tunnel", "build_waypoint", "buy_land", "buy_trains_from_template",
			"buy_used_vehicle", "buy_vehicles", "change_loan", "clear_tiles", "clone_vehicle", "control_timetable", "convert_rail", "convert_road",
			"create_dispatch_schedule", "create_group", "create_train_template", "delete_dispatch_schedule", "delete_group", "delete_orders", "delete_train_template",
			"draw_plan", "edit_dispatch_schedule", "edit_group", "edit_order", "edit_order_list", "edit_timetable", "edit_train_template", "execute_batch", "move_to_group", "pay_town", "refit_vehicles",
			"remove_plan", "remove_rail", "remove_road", "remove_signals", "remove_station_part", "rename", "replace_destination", "sell_vehicles", "send_to_depot", "set_autoreplace",
			"shape_land", "share_or_copy_orders", "skip_to_order", "start_stop_vehicles", "use_train_template"});
	for (const McpJson &tool : McpGetToolList()) {
		if (tool["name"] == "estimate_cost") CHECK(tool["inputSchema"]["properties"]["tool"]["enum"].size() == acting.size());
	}
	CHECK_FALSE(McpHasTool("no_such_tool"));

	/* Lists say what their items are. */
	for (const McpJson &tool : McpGetToolList()) {
		const std::string name = tool["name"];
		CAPTURE(name);
		for (const auto &[key, property] : tool["inputSchema"]["properties"].items()) {
			CAPTURE(key);
			CHECK((property["type"] == "array") == property.contains("items"));
			if (property["type"] == "array") CHECK(property["items"].contains("type"));
		}
	}
}

TEST_CASE("McpPathSearch")
{
	/* A field of 10 x 10 with a wall at x = 5, which has a hole at y = 9. */
	auto node = [](uint64_t x, uint64_t y) { return y * 10 + x; };
	auto make = [&](bool hole) {
		McpPathSearch search;
		search.get_links = [=](McpPathSearch::Node n, std::vector<McpPathSearch::Link> &links) {
			const uint64_t x = n % 10, y = n / 10;
			auto add = [&](uint64_t nx, uint64_t ny, uint32_t data) {
				if (nx > 9 || ny > 9 || (nx == 5 && (ny != 9 || !hole))) return;
				links.push_back({node(nx, ny), 1, data});
			};
			add(x + 1, y, 1);
			add(x - 1, y, 2);
			add(x, y + 1, 3);
			add(x, y - 1, 4);
		};
		search.get_estimate = [](McpPathSearch::Node n) { return static_cast<int64_t>(9 - n % 10); };
		search.is_goal = [&, node](McpPathSearch::Node n) { return n == node(9, 0); };
		search.AddStart(node(0, 0));
		return search;
	};
	auto never = []() { return false; };

	McpPathSearch search = make(true);
	CHECK(search.Run(never) == McpPathSearch::Status::Found);
	const auto path = search.GetPath();
	REQUIRE(path.size() == 9 + 2 * 9 + 1);
	CHECK(path.front().node == node(0, 0));
	CHECK(path.back().node == node(9, 0));
	CHECK(path.back().data != 0);

	CHECK(make(false).Run(never) == McpPathSearch::Status::NotFound);

	McpPathSearch small = make(true);
	small.max_nodes = 20;
	CHECK(small.Run(never) == McpPathSearch::Status::TooLarge);

	/* In parts it finds the same. */
	McpPathSearch parts = make(true);
	uint runs = 1;
	while (parts.Run([]() { return true; }) == McpPathSearch::Status::Running) runs++;
	CHECK(runs > 1);
	CHECK(parts.GetPath().size() == path.size());
}

TEST_CASE("McpCorners and McpPointsToString")
{
	CHECK(McpPointsToString(McpCorners({{1, 1}, {2, 1}, {3, 1}, {3, 2}, {3, 5}, {2, 5}})) == "1,1 3,1 3,5 2,5");
	/* Turning around is a corner. */
	CHECK(McpPointsToString(McpCorners({{1, 1}, {4, 1}, {2, 1}})) == "1,1 4,1 2,1");
	CHECK(McpPointsToString(McpCorners({{7, 8}})) == "7,8");
	CHECK(McpCorners({}).empty());
}

TEST_CASE("McpTileRows")
{
	using Rows = std::vector<std::string>;
	CHECK(McpTileRows({}).empty());
	CHECK(McpTileRows({{5, 7}}) == Rows{"x=5, y=7"});

	/* A road along x with one along y which crosses it: the crossing is a part of the longer one. */
	std::vector<McpPoint> tiles;
	for (uint32_t x = 0; x < 9; x++) tiles.emplace_back(x, 4);
	for (uint32_t y = 0; y < 7; y++) {
		if (y != 4) tiles.emplace_back(3, y);
	}
	CHECK(McpTileRows(tiles) == Rows{"x=3, y 0..3", "y=4, x 0..8", "x=3, y 5..6"});

	/* Each tile is in exactly one row, also at the edge of the map. */
	tiles.clear();
	for (uint32_t x = 0; x < 3; x++) {
		for (uint32_t y = 0; y < 2; y++) tiles.emplace_back(x, y);
	}
	CHECK(McpTileRows(tiles) == Rows{"y=0, x 0..2", "y=1, x 0..2"});
}

TEST_CASE("McpMonthsUntilFull")
{
	CHECK(McpMonthsUntilFull(100, 700, 60) == 10.0);
	CHECK(McpMonthsUntilFull(100, 700, 0) == std::nullopt);
	CHECK(McpMonthsUntilFull(100, 700, -5) == std::nullopt);
	CHECK(McpMonthsUntilFull(700, 700, -5) == 0.0);
	CHECK(McpMonthsUntilFull(100, std::nullopt, 60) == std::nullopt);
}

TEST_CASE("McpBatchReference")
{
	CHECK_FALSE(McpBatchReference::Parse("Station").has_value());
	CHECK_FALSE(McpBatchReference::Parse("$1").has_value());
	CHECK_FALSE(McpBatchReference::Parse("$0.id").has_value());
	CHECK_FALSE(McpBatchReference::Parse("$1.").has_value());
	CHECK_FALSE(McpBatchReference::Parse("$1.ids[").has_value());
	CHECK_FALSE(McpBatchReference::Parse("$1.ids[0").has_value());
	CHECK_FALSE(McpBatchReference::Parse("$1.ids[0]x").has_value());

	const std::vector<nlohmann::json> results{{{"station_id", 7}}, {{"vehicle_ids", {3, 4}}}};
	nlohmann::json arguments = {{"vehicle_ids", "$2.vehicle_ids"}, {"vehicle_id", "$2.vehicle_ids[1]"}, {"orders", {{{"station_id", "$1.station_id"}}}}, {"name", "$ales"}};
	CHECK(McpBatchHasReference(arguments));
	CHECK(McpBatchCheckReferences(arguments, 3).empty());
	CHECK_FALSE(McpBatchCheckReferences(arguments, 2).empty());
	CHECK(McpBatchResolve(arguments, results).empty());
	CHECK(arguments == nlohmann::json{{"vehicle_ids", {3, 4}}, {"vehicle_id", 4}, {"orders", {{{"station_id", 7}}}}, {"name", "$ales"}});
	CHECK_FALSE(McpBatchHasReference(arguments));

	for (const char *text : {"$1.name", "$2.vehicle_ids[2]", "$1.station_id[0]", "$3.id"}) {
		nlohmann::json bad = {{"id", text}};
		CAPTURE(text);
		CHECK_FALSE(McpBatchResolve(bad, results).empty());
	}
}

TEST_CASE("McpKeepFields")
{
	const std::vector<std::string_view> brief{"name", "x"};
	auto keep = [&](const nlohmann::json &args) {
		McpJson json = {{"id", 1}, {"name", "A"}, {"x", 5}, {"cargo", "Mail"}, {"age", 3}};
		McpKeepFields(json, McpArgs{args}, brief);
		return json.dump();
	};
	CHECK(keep(nlohmann::json::object()) == R"({"id":1,"name":"A","x":5,"cargo":"Mail","age":3})");
	CHECK(keep({{"brief", true}}) == R"({"id":1,"name":"A","x":5})");
	CHECK(keep({{"fields", nlohmann::json::array({"cargo"})}}) == R"({"id":1,"cargo":"Mail"})");
	CHECK(keep({{"brief", true}, {"fields", nlohmann::json::array({"age"})}}) == R"({"id":1,"name":"A","x":5,"age":3})");
}

TEST_CASE("McpSort - stable, both directions, each value read once")
{
	std::vector<std::string> names{"ccc", "a", "bb", "dd", "e"};
	int calls = 0;
	auto length = [&calls](const std::string &name) {
		calls++;
		return name.size();
	};
	McpSort(names, false, length);
	CHECK(names == std::vector<std::string>{"a", "e", "bb", "dd", "ccc"});
	CHECK(calls == 5);
	McpSort(names, true, length);
	CHECK(names == std::vector<std::string>{"ccc", "bb", "dd", "a", "e"});

	std::vector<std::string> nothing;
	McpSort(nothing, false, length);
	CHECK(nothing.empty());
}

TEST_CASE("McpPage - parts of a list")
{
	const std::vector<int> items{10, 11, 12, 13, 14};
	auto page = [&items](const nlohmann::json &args) { return McpPage(McpArgs(args), "items", items, 2, [](int i) { return McpJson(i); }); };

	McpJson first = page(nlohmann::json::object());
	CHECK(first["total"] == 5);
	CHECK(first["items"] == McpJson::array({10, 11}));
	CHECK(first["next_offset"] == 2);

	McpJson last = page({{"offset", 3}, {"limit", 10}});
	CHECK(last["items"] == McpJson::array({13, 14}));
	CHECK_FALSE(last.contains("next_offset"));

	McpJson beyond = page({{"offset", 9}});
	CHECK(beyond["count"] == 0);
	CHECK_FALSE(beyond.contains("next_offset"));
}

TEST_CASE("McpGetToolList - every type of news has a name")
{
	for (const McpJson &tool : McpGetToolList()) {
		if (tool["name"] != "list_news") continue;
		std::set<std::string> names;
		for (const McpJson &name : tool["inputSchema"]["properties"]["type"]["enum"]) names.insert(name.get<std::string>());
		CHECK(names.size() == to_underlying(NewsType::End));
		return;
	}
	FAIL("There is no tool list_news");
}

TEST_CASE("McpEstimateRoute")
{
	McpRouteInput in;
	in.cargo_per_year = {1000, 0};
	in.capacity = 20;
	in.max_vehicles = 10;
	in.round_trip_ticks = 100;
	in.year_ticks = 1000;
	in.income_per_load = 500;
	in.running_cost_per_year = 300;

	SECTION("as many vehicles as can be filled") {
		/* Each transports 10 * 20 in a year. */
		const McpRouteEstimate out = McpEstimateRoute(in);
		CHECK(out.vehicles == 5);
		CHECK(out.round_trips_per_year == 10);
		CHECK(out.transported_per_year == 1000);
		CHECK(out.income_per_year == 25000);
		CHECK(out.running_costs_per_year == 1500);
		CHECK(out.Profit() == 23500);
	}

	SECTION("not more vehicles than allowed") {
		in.max_vehicles = 2;
		const McpRouteEstimate out = McpEstimateRoute(in);
		CHECK(out.vehicles == 2);
		CHECK(out.transported_per_year == 400);
		CHECK(out.Profit() == 10000 - 600);
	}

	SECTION("one vehicle which is not full can lose money") {
		in.cargo_per_year = {10, 0};
		const McpRouteEstimate out = McpEstimateRoute(in);
		CHECK(out.vehicles == 1);
		CHECK(out.transported_per_year == 10);
		CHECK(out.Profit() == 250 - 300);
	}

	SECTION("cargo in both directions") {
		in.cargo_per_year = {1000, 600};
		const McpRouteEstimate out = McpEstimateRoute(in);
		CHECK(out.vehicles == 5);
		CHECK(out.transported_per_year == 1600);
		CHECK(out.income_per_year == 40000);
	}

	SECTION("large numbers") {
		in.cargo_per_year = {UINT32_MAX * 12ULL, 0};
		in.income_per_load = INT32_MAX;
		CHECK(McpEstimateRoute(in).income_per_year == 100LL * INT32_MAX);
	}

	SECTION("impossible routes") {
		in.capacity = 0;
		CHECK(McpEstimateRoute(in).vehicles == 0);
		CHECK(McpEstimateRoute(in).Profit() == 0);
	}
}

TEST_CASE("McpRunTool - building has to be allowed")
{
	const GameMode old_mode = _game_mode;
	const bool old_build = _settings_client.gui.mcp_server_build;
	_game_mode = GameMode::Normal;
	_settings_client.gui.mcp_server_build = false;
	auto error = [](std::string_view name, const nlohmann::json &args) -> std::string {
		try {
			McpRunTool(name, args);
		} catch (const McpToolError &e) {
			return e.message;
		}
		return {};
	};

	const nlohmann::json loan = {{"action", "increase"}, {"maximum", true}};
	CHECK(error("change_loan", loan).find("does not allow") != std::string::npos);
	/* The estimate is always allowed, but here is no company. */
	CHECK(error("estimate_cost", {{"tool", "change_loan"}, {"arguments", loan}}) == "The player has no company");
	CHECK(error("estimate_cost", {{"tool", "get_company"}, {"arguments", loan}}).find("must be one of") != std::string::npos);
	CHECK(error("estimate_cost", {{"tool", "change_loan"}, {"arguments", {{"action", "steal"}}}}).find("must be one of") != std::string::npos);
	CHECK(error("estimate_cost", {{"tool", "change_loan"}, {"arguments", "all"}}).find("must be an object") != std::string::npos);

	/* Lists: their size, their items, and the fields of their items. */
	auto estimate = [&error](std::string_view tool, const nlohmann::json &args) { return error("estimate_cost", {{"tool", tool}, {"arguments", args}}); };
	const nlohmann::json start = {{"action", "start"}, {"vehicle_ids", {1, 2}}};
	CHECK(estimate("start_stop_vehicles", start) == "The player has no company");
	CHECK(estimate("start_stop_vehicles", {{"action", "start"}, {"vehicle_ids", 1}}).find("must be a list") != std::string::npos);
	CHECK(estimate("start_stop_vehicles", {{"action", "start"}, {"vehicle_ids", nlohmann::json::array()}}).find("must have from 1 to 100 items") != std::string::npos);
	CHECK(estimate("start_stop_vehicles", {{"action", "start"}, {"vehicle_ids", {1, "two"}}}) == "Argument 'vehicle_ids[1]' must be an integer");
	auto orders = [&estimate](const nlohmann::json &order) { return estimate("add_orders", {{"vehicle_id", 1}, {"orders", nlohmann::json::array({order})}}); };
	CHECK(orders({{"station_id", 1}, {"load", "none"}}) == "The player has no company");
	CHECK(orders(5) == "Argument 'orders[0]' must be an object");
	CHECK(orders({{"station_id", 1}, {"load", "a lot"}}).find("Argument 'orders[0].load' must be one of") != std::string::npos);
	CHECK(orders({{"place", 1}}).find("Unknown argument 'orders[0].place'") != std::string::npos);

	/* The fields of an object. */
	auto condition = [&orders](const nlohmann::json &condition) { return orders({{"jump_to", 0}, {"condition", condition}}); };
	CHECK(condition({{"variable", "always"}}) == "The player has no company");
	CHECK(condition("always") == "Argument 'orders[0].condition' must be an object");
	CHECK(condition({{"value", 1}}) == "Argument 'orders[0].condition.variable' is missing");
	CHECK(condition({{"variable", "weather"}}).find("Argument 'orders[0].condition.variable' must be one of") != std::string::npos);
	CHECK(condition({{"variable", "always"}, {"when", 1}}).find("Unknown argument 'orders[0].condition.when'") != std::string::npos);

	auto units = [&estimate](const nlohmann::json &unit) { return estimate("create_train_template", {{"units", nlohmann::json::array({unit})}}); };
	CHECK(units({{"engine_id", 1}, {"count", 5}}) == "The player has no company");
	CHECK(units({{"count", 5}}) == "Argument 'units[0].engine_id' is missing");
	CHECK(units({{"engine_id", 1}, {"count", 0}}) == "Argument 'units[0].count' must be from 1 to 100");
	auto times = [&estimate](const nlohmann::json &order) { return estimate("edit_timetable", {{"vehicle_id", 1}, {"orders", nlohmann::json::array({order})}}); };
	CHECK(times({{"order_index", 0}, {"wait_ticks", -1}}) == "The player has no company");
	CHECK(times({{"order_index", 0}, {"wait_ticks", -2}}).find("Argument 'orders[0].wait_ticks' must be from -1 to") != std::string::npos);
	CHECK(estimate("pay_town", {{"town_id", 0}, {"action", "bribe"}}) == "The player has no company");
	CHECK(estimate("pay_town", {{"town_id", 0}, {"action", "threat"}}).find("must be one of: small_advertising_campaign") != std::string::npos);
	CHECK(estimate("build_road_path", nlohmann::json::object()) == "Argument 'points' is missing");
	CHECK(estimate("execute_batch", {{"steps", nlohmann::json::array()}}).find("must have from 1 to 50 items") != std::string::npos);
	CHECK(estimate("rename", {{"what", "industry"}, {"name", "x"}}).find("must be one of: vehicle") != std::string::npos);

	_settings_client.gui.mcp_server_build = old_build;
	_game_mode = old_mode;
}

TEST_CASE("MCP - Choice of a refit")
{
	auto choose = [](const nlohmann::json &arguments, const std::vector<McpRefitVariant> &variants) -> int {
		const McpArgs args{arguments};
		CHECK(McpHasRefitChoice(args));
		return McpChooseRefit(args, variants, "Tram").subtype;
	};
	auto error = [&](const nlohmann::json &arguments, const std::vector<McpRefitVariant> &variants) -> std::string {
		try {
			choose(arguments, variants);
		} catch (const McpToolError &e) {
			return e.message;
		}
		return {};
	};

	const std::vector<McpRefitVariant> sizes{{0, "short", 20, 0, true}, {1, "medium", 45}, {4, "long", 75}};
	CHECK(choose({{"refit_capacity", 75}}, sizes) == 4);
	CHECK(choose({{"refit_capacity", 20}}, sizes) == 0);
	CHECK(choose({{"refit_subtype", 1}}, sizes) == 1);
	CHECK(error({{"refit_capacity", 60}}, sizes) == "Tram has no refit with the capacity 60; possible: 20, 45, 75");
	CHECK(error({{"refit_subtype", 2}}, sizes) == "Tram has no refit with the subtype 2; possible: 0, 1, 4");
	CHECK_FALSE(McpHasRefitChoice(McpArgs{nlohmann::json{{"cargo", "Wood"}}}));
	CHECK_THROWS_AS(McpHasRefitChoice(McpArgs{nlohmann::json{{"refit_capacity", 20}, {"refit_subtype", 0}}}), McpToolError);

	/* Variants which only differ in their looks: that which the vehicle would get anyway is preferred. */
	const std::vector<McpRefitVariant> colours{{0, "red", 30}, {1, "green", 30, 0, true}, {2, "blue", 30}, {3, "big", 50}};
	CHECK(choose({{"refit_capacity", 30}}, colours) == 1);
	CHECK(choose({{"refit_subtype", 2}}, colours) == 2);
	CHECK(error({{"refit_capacity", 40}}, colours) == "Tram has no refit with the capacity 40; possible: 30, 50");

	/* The tools which refit take the choice. */
	for (const McpJson &tool : McpGetToolList()) {
		const bool takes_choice = tool["name"] == "buy_vehicles" || tool["name"] == "refit_vehicles";
		CHECK(tool["inputSchema"]["properties"].contains("refit_capacity") == takes_choice);
		CHECK(tool["inputSchema"]["properties"].contains("refit_subtype") == takes_choice);
	}
}

TEST_CASE("MCP - Parameters of the tools for vehicle models")
{
	std::map<std::string, McpJson> schemas;
	for (const McpJson &tool : McpGetToolList()) schemas[tool["name"].get<std::string>()] = tool["inputSchema"];

	const McpJson &engine = schemas.at("get_engine");
	CHECK(engine["required"] == McpJson{"engine_id"});
	for (const char *name : {"engine_id", "cargo", "depot_x", "depot_y"}) CHECK(engine["properties"].contains(name));

	/* Refits of models are in get_engine. */
	const McpJson &refits = schemas.at("list_refit_options");
	CHECK(refits["required"] == McpJson{"vehicle_id"});
	CHECK_FALSE(refits["properties"].contains("engine_id"));

	const McpJson &list = schemas.at("list_engines")["properties"];
	for (const char *name : {"brief", "fields", "introduced_after", "introduced_before"}) CHECK(list.contains(name));
	for (const char *name : {"purchase_text", "has_refit_variants"}) CHECK(std::ranges::count(list["fields"]["items"]["enum"], McpJson(name)) == 1);
}

TEST_CASE("MCP - Parameters of the tools for the looks of stations")
{
	std::map<std::string, McpJson> tools;
	for (const McpJson &tool : McpGetToolList()) tools[tool["name"].get<std::string>()] = tool;

	/* The tools which build something with a design take it, and still work without one. */
	for (const auto &[name, tool] : tools) {
		const McpJson &schema = tool["inputSchema"];
		const bool takes_design = name == "build_road_stop" || name == "build_rail_station" || name == "build_waypoint";
		CHECK(schema["properties"].contains("design") == takes_design);
		CHECK(schema["properties"].contains("copy_design_from") == takes_design);
		if (!takes_design) continue;
		CHECK(schema["properties"]["design"]["required"] == McpJson{"class_id", "index"});
		CHECK(schema["properties"]["copy_design_from"]["required"] == McpJson{"x", "y"});
		for (const char *parameter : {"design", "copy_design_from"}) CHECK(std::ranges::count(schema["required"], McpJson(parameter)) == 0);
	}

	/* These are possible when the player does not allow assistants to build. */
	for (const char *name : {"list_station_designs", "get_screenshot"}) CHECK(tools.at(name)["annotations"]["readOnlyHint"] == true);
	CHECK(tools.at("get_screenshot")["inputSchema"]["required"] == McpJson{"x", "y"});
}

TEST_CASE("MCP - Pictures in results")
{
	CHECK(McpBase64("") == "");
	CHECK(McpBase64("f") == "Zg==");
	CHECK(McpBase64("fo") == "Zm8=");
	CHECK(McpBase64("foo") == "Zm9v");
	CHECK(McpBase64("foobar") == "Zm9vYmFy");
	CHECK(McpBase64(std::string_view("\xFB\xFF\x00\x89", 4)) == "+/8AiQ==");

	const McpToolCall call{7, "get_screenshot", nlohmann::json::object(), false};
	const McpJson content = McpJson::parse(McpToolResponse(call, "{}", false, "test", "foo").body)["result"]["content"];
	REQUIRE(content.size() == 2);
	CHECK(content[0] == McpJson{{"type", "text"}, {"text", "{}"}});
	CHECK(content[1] == McpJson{{"type", "image"}, {"data", "Zm9v"}, {"mimeType", "image/png"}});
	CHECK(McpJson::parse(McpToolResponse(call, "{}", false, "test").body)["result"]["content"].size() == 1);
}

TEST_CASE("MCP - Dates")
{
	CHECK(McpDate(McpParseDate("1893-04-01")) == "1893-04-01");
	CHECK(McpDate(McpParseDate("1896-02-29")) == "1896-02-29");
	for (const char *text : {"", "1893", "1893-04", "1893-13-01", "1893-02-29", "1893-04-31", "1893-04-01x", "tomorrow"}) CHECK_THROWS_AS(McpParseDate(text), McpToolError);
}
