/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file mcp_protocol.cpp HTTP and JSON-RPC parts of the MCP (Model Context Protocol) server.
 *
 * This implements the "Streamable HTTP" transport for a server with only tools and without sessions: each request of
 * a client is a POST with one JSON-RPC message, which is answered with one JSON document.
 * Two generations of the protocol are served: the versions in which a client starts with "initialize" (up to
 * 2025-11-25), and the stateless version 2026-07-28 in which each request carries the version in its "_meta" field.
 */

#include "stdafx.h"
#include "mcp_protocol.h"
#include "core/format.hpp"

#include <algorithm>
#include <array>
#include <charconv>

#include "safeguards.h"

static constexpr std::string_view STATELESS_VERSION = "2026-07-28"; ///< The version without the initialize handshake.
static constexpr std::array<std::string_view, 4> HANDSHAKE_VERSIONS{"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"}; ///< Versions with the initialize handshake, newest first.

static constexpr int ERROR_PARSE = -32700;
static constexpr int ERROR_INVALID_REQUEST = -32600;
static constexpr int ERROR_METHOD_NOT_FOUND = -32601;
static constexpr int ERROR_INVALID_PARAMS = -32602;
static constexpr int ERROR_HEADER_MISMATCH = -32020;
static constexpr int ERROR_UNSUPPORTED_VERSION = -32022;

static constexpr int TOOL_LIST_TTL_MS = 300000; ///< How long clients may keep the list of tools.

static constexpr const char *SERVER_INSTRUCTIONS =
		"Access to the OpenTTD (transport tycoon) game which is running on this computer. "
		"Start with get_game_info: it tells the date, the currency and units used in all results, the size of the map and the company of the player. "
		"Then use the list_* tools to find ids and the get_* tools for details. "
		"The tools which build, remove, buy, sell, operate vehicles or change the loan act for the company of the player and cannot be undone; they only work if the player allows them in the settings. estimate_cost tells what they would cost, without doing anything, and draw_plan shows the player on the map what you propose. "
		"When the player lost the connection to a server, get_last_disconnect tells why and join_last_game goes back to it. "
		"Coordinates are tiles; x grows to the south-west and y to the south-east, tile (0, 0) is the northern corner of the map. "
		"The game goes on between calls, so numbers of different calls can differ slightly.";

/** Copy a string in lower case (ASCII only). */
static std::string ToLower(std::string_view str)
{
	std::string result{str};
	for (char &c : result) {
		if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
	}
	return result;
}

/** Remove spaces and tabs around a string. */
static std::string_view Trim(std::string_view str)
{
	while (!str.empty() && (str.front() == ' ' || str.front() == '\t')) str.remove_prefix(1);
	while (!str.empty() && (str.back() == ' ' || str.back() == '\t')) str.remove_suffix(1);
	return str;
}

/** Get the reason phrase of a HTTP status code. */
static std::string_view StatusText(int status)
{
	switch (status) {
		case 200: return "OK";
		case 202: return "Accepted";
		case 400: return "Bad Request";
		case 403: return "Forbidden";
		case 404: return "Not Found";
		case 405: return "Method Not Allowed";
		case 411: return "Length Required";
		case 413: return "Content Too Large";
		case 415: return "Unsupported Media Type";
		case 431: return "Request Header Fields Too Large";
		default: return "Error";
	}
}

/**
 * Write the response as it is sent to the client.
 * @param keep_alive Whether the connection stays open.
 * @return The headers and the body.
 */
std::string McpHttpResponse::Format(bool keep_alive) const
{
	std::string result = fmt::format("HTTP/1.1 {} {}\r\nContent-Length: {}\r\n", this->status, StatusText(this->status), this->body.size());
	if (!this->body.empty()) result += "Content-Type: application/json\r\n";
	if (this->status == 405) result += "Allow: POST\r\n";
	result += "Cache-Control: no-store\r\n";
	result += keep_alive ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
	result += this->body;
	return result;
}

/** Make a JSON-RPC error response. */
static McpHttpResponse ErrorResponse(int status, const McpJson &id, int code, std::string_view message, McpJson data = nullptr)
{
	McpJson error = {{"code", code}, {"message", message}};
	if (!data.is_null()) error["data"] = std::move(data);
	return {status, McpDumpJson({{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(error)}})};
}

/**
 * Take a HTTP request from the start of a buffer.
 * @param buffer Data received from the client; a complete request is removed from it.
 * @param[out] request The request.
 * @param[out] error The response to send when the request is invalid.
 * @return Whether there was a request.
 */
McpParseResult McpParseHttpRequest(std::string &buffer, McpHttpRequest &request, McpHttpResponse &error)
{
	auto fail = [&](int status, std::string_view message) {
		error = ErrorResponse(status, nullptr, ERROR_INVALID_REQUEST, message);
		return McpParseResult::Invalid;
	};

	const size_t header_size = buffer.find("\r\n\r\n");
	if (header_size == std::string::npos) {
		return buffer.size() > MCP_MAX_HEADER_SIZE ? fail(431, "Headers too large") : McpParseResult::Incomplete;
	}
	if (header_size > MCP_MAX_HEADER_SIZE) return fail(431, "Headers too large");

	std::string_view head = std::string_view{buffer}.substr(0, header_size);
	auto next_line = [&]() {
		const size_t end = head.find("\r\n");
		std::string_view line = head.substr(0, end);
		head.remove_prefix(end == std::string_view::npos ? head.size() : end + 2);
		return line;
	};

	request = {};
	std::string_view line = next_line();
	const size_t first = line.find(' ');
	const size_t second = first == std::string_view::npos ? first : line.find(' ', first + 1);
	if (second == std::string_view::npos || !line.substr(second + 1).starts_with("HTTP/1.")) return fail(400, "Invalid request line");
	request.method = line.substr(0, first);
	std::string_view target = line.substr(first + 1, second - first - 1);
	request.path = target.substr(0, target.find('?'));
	request.keep_alive = line.substr(second + 1) != "HTTP/1.0";

	while (!head.empty()) {
		line = next_line();
		const size_t colon = line.find(':');
		if (colon == std::string_view::npos || colon == 0) return fail(400, "Invalid header");
		auto [it, inserted] = request.headers.try_emplace(ToLower(line.substr(0, colon)), Trim(line.substr(colon + 1)));
		/* Two different values for the headers that decide about the access or the size must not be possible. */
		if (!inserted && (it->first == "host" || it->first == "origin" || it->first == "content-length")) return fail(400, "Repeated header");
	}

	if (const std::string *connection = request.Header("connection"); connection != nullptr && ToLower(*connection) == "close") request.keep_alive = false;
	if (request.Header("transfer-encoding") != nullptr) return fail(411, "A Content-Length is required");

	size_t body_size = 0;
	if (const std::string *length = request.Header("content-length"); length != nullptr) {
		auto [ptr, ec] = std::from_chars(length->data(), length->data() + length->size(), body_size);
		if (ec == std::errc::result_out_of_range) return fail(413, "Request too large");
		if (ec != std::errc{} || ptr != length->data() + length->size()) return fail(400, "Invalid Content-Length");
	}
	if (body_size > MCP_MAX_BODY_SIZE) return fail(413, "Request too large");

	const size_t body_start = header_size + 4;
	if (buffer.size() - body_start < body_size) return McpParseResult::Incomplete;
	request.body = buffer.substr(body_start, body_size);
	buffer.erase(0, body_start + body_size);
	return McpParseResult::Complete;
}

/**
 * Whether a host, with or without a port, is this computer.
 * @param host The host.
 * @return True for localhost and the loopback addresses.
 */
static bool IsLocalHost(std::string_view host)
{
	size_t port;
	if (host.starts_with('[')) {
		port = host.find(']');
		if (port == std::string_view::npos) return false;
		port++;
	} else {
		port = std::min(host.find(':'), host.size());
	}

	std::string_view suffix = host.substr(port);
	if (!suffix.empty()) {
		if (suffix.front() != ':' || suffix.size() == 1) return false;
		if (!std::ranges::all_of(suffix.substr(1), [](char c) { return c >= '0' && c <= '9'; })) return false;
	}

	const std::string name = ToLower(host.substr(0, port));
	return name == "localhost" || name == "127.0.0.1" || name == "[::1]";
}

/**
 * Check whether a HTTP request may be handled.
 * The server listens only on the loopback address, but pages in a web browser on this computer can still send
 * requests to it. Such requests have an Origin header, or the name of a foreign host when DNS rebinding is used.
 * @param request The request.
 * @return The response to send when the request is refused.
 */
std::optional<McpHttpResponse> McpCheckHttpRequest(const McpHttpRequest &request)
{
	const std::string *host = request.Header("host");
	if (host == nullptr || !IsLocalHost(*host)) return ErrorResponse(403, nullptr, ERROR_INVALID_REQUEST, "Invalid Host header");

	if (const std::string *origin = request.Header("origin"); origin != nullptr) {
		std::string_view origin_host{*origin};
		if (origin_host.starts_with("http://")) {
			origin_host.remove_prefix(7);
		} else if (origin_host.starts_with("https://")) {
			origin_host.remove_prefix(8);
		} else {
			origin_host = {};
		}
		if (!IsLocalHost(origin_host)) return ErrorResponse(403, nullptr, ERROR_INVALID_REQUEST, "Invalid Origin header");
	}

	if (request.path != "/mcp") return McpHttpResponse{404, {}};
	if (request.method != "POST") return McpHttpResponse{405, {}};

	const std::string *type = request.Header("content-type");
	if (type == nullptr || ToLower(Trim(std::string_view{*type}.substr(0, type->find(';')))) != "application/json") {
		return ErrorResponse(415, nullptr, ERROR_INVALID_REQUEST, "The Content-Type must be application/json");
	}
	return std::nullopt;
}

/** Get a string member of a JSON object, or nothing if it is not there. */
static std::optional<std::string> GetStringMember(const nlohmann::json &object, const char *key)
{
	if (!object.is_object()) return std::nullopt;
	auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

static McpJson ServerInfo(std::string_view server_version)
{
	return {{"name", "openttd"}, {"title", "OpenTTD"}, {"version", server_version}};
}

/** Make the response with the result of a request. */
static McpHttpResponse ResultResponse(const McpJson &id, McpJson result, bool stateless, std::string_view server_version)
{
	if (stateless) {
		result["resultType"] = "complete";
		result["_meta"] = {{"io.modelcontextprotocol/serverInfo", ServerInfo(server_version)}};
	}
	return {200, McpDumpJson({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}})};
}

/**
 * Check the version fields and headers of a request of the stateless version of the protocol.
 * @return The response to send when they are not right.
 */
static std::optional<McpHttpResponse> CheckStatelessRequest(const McpHttpRequest &request, const McpJson &id, const std::string &method, const nlohmann::json &params, const nlohmann::json &meta)
{
	const std::optional<std::string> version = GetStringMember(meta, "io.modelcontextprotocol/protocolVersion");
	if (!version.has_value()) return ErrorResponse(400, id, ERROR_INVALID_PARAMS, "Missing io.modelcontextprotocol/protocolVersion in _meta");

	auto check_header = [&](const char *name, const std::string &value) -> std::optional<McpHttpResponse> {
		const std::string *header = request.Header(name);
		if (header != nullptr && *header == value) return std::nullopt;
		return ErrorResponse(400, id, ERROR_HEADER_MISMATCH, fmt::format("The header {} is missing or differs from the body", name));
	};

	if (auto error = check_header("mcp-protocol-version", *version); error.has_value()) return error;
	if (*version != STATELESS_VERSION) {
		McpJson supported = McpJson::array({STATELESS_VERSION});
		for (std::string_view v : HANDSHAKE_VERSIONS) supported.push_back(v);
		return ErrorResponse(400, id, ERROR_UNSUPPORTED_VERSION, "Unsupported protocol version", {{"supported", std::move(supported)}, {"requested", *version}});
	}
	if (auto error = check_header("mcp-method", method); error.has_value()) return error;
	if (method == "tools/call") {
		if (auto error = check_header("mcp-name", GetStringMember(params, "name").value_or("")); error.has_value()) return error;
	}

	auto capabilities = meta.find("io.modelcontextprotocol/clientCapabilities");
	if (capabilities == meta.end() || !capabilities->is_object()) {
		return ErrorResponse(400, id, ERROR_INVALID_PARAMS, "Missing io.modelcontextprotocol/clientCapabilities in _meta");
	}
	return std::nullopt;
}

/**
 * Handle a request which passed #McpCheckHttpRequest.
 * @param request The request.
 * @param tools The list of tools, as sent to the client.
 * @param server_version Version of the game.
 * @return The response to send or the tool to run.
 */
McpAction McpHandleRequest(const McpHttpRequest &request, const McpJson &tools, std::string_view server_version)
{
	const nlohmann::json message = nlohmann::json::parse(request.body, nullptr, false);
	if (message.is_discarded()) return {{}, ErrorResponse(400, nullptr, ERROR_PARSE, "Invalid JSON")};

	const std::optional<std::string> method = GetStringMember(message, "method");
	if (!message.is_object() || GetStringMember(message, "jsonrpc") != "2.0" || (!method.has_value() && !message.contains("result") && !message.contains("error"))) {
		return {{}, ErrorResponse(400, nullptr, ERROR_INVALID_REQUEST, "Not a JSON-RPC 2.0 request")};
	}

	/* Notifications, and responses to requests which this server never sends. */
	if (!method.has_value() || !message.contains("id")) return {{}, {202, {}}};

	const nlohmann::json &message_id = message["id"];
	if (!message_id.is_string() && !message_id.is_number()) return {{}, ErrorResponse(400, nullptr, ERROR_INVALID_REQUEST, "Invalid id")};
	const McpJson id = message_id;

	nlohmann::json params = message.value("params", nlohmann::json::object());
	if (!params.is_object()) return {{}, ErrorResponse(400, id, ERROR_INVALID_PARAMS, "The params must be an object")};
	nlohmann::json meta = params.value("_meta", nlohmann::json::object());

	const std::string *header_version = request.Header("mcp-protocol-version");
	const bool stateless = *method == "server/discover" || (header_version != nullptr && *header_version == STATELESS_VERSION) ||
			(meta.is_object() && meta.contains("io.modelcontextprotocol/protocolVersion"));

	if (stateless) {
		if (auto error = CheckStatelessRequest(request, id, *method, params, meta); error.has_value()) return {{}, std::move(*error)};
	} else if (header_version != nullptr && *method != "initialize" && std::ranges::find(HANDSHAKE_VERSIONS, *header_version) == std::end(HANDSHAKE_VERSIONS)) {
		return {{}, ErrorResponse(400, id, ERROR_INVALID_REQUEST, "Unsupported protocol version")};
	}

	auto result = [&](McpJson json) -> McpAction { return {{}, ResultResponse(id, std::move(json), stateless, server_version)}; };

	if (*method == "tools/list") {
		McpJson json = {{"tools", tools}};
		if (stateless) {
			json["ttlMs"] = TOOL_LIST_TTL_MS;
			json["cacheScope"] = "private";
		}
		return result(std::move(json));
	}

	if (*method == "tools/call") {
		const std::optional<std::string> name = GetStringMember(params, "name");
		if (!name.has_value()) return {{}, ErrorResponse(stateless ? 400 : 200, id, ERROR_INVALID_PARAMS, "Missing name of the tool")};
		nlohmann::json arguments = params.value("arguments", nlohmann::json::object());
		if (arguments.is_null()) arguments = nlohmann::json::object();
		if (!arguments.is_object()) return {{}, ErrorResponse(stateless ? 400 : 200, id, ERROR_INVALID_PARAMS, "The arguments must be an object")};
		return {McpToolCall{id, *name, std::move(arguments), stateless}, {}};
	}

	if (stateless && *method == "server/discover") {
		McpJson supported = McpJson::array({STATELESS_VERSION});
		for (std::string_view v : HANDSHAKE_VERSIONS) supported.push_back(v);
		return result({
			{"supportedVersions", std::move(supported)},
			{"capabilities", {{"tools", McpJson::object()}}},
			{"instructions", SERVER_INSTRUCTIONS},
			{"ttlMs", TOOL_LIST_TTL_MS},
			{"cacheScope", "private"},
		});
	}

	if (!stateless && *method == "initialize") {
		const std::string requested = GetStringMember(params, "protocolVersion").value_or("");
		auto it = std::ranges::find(HANDSHAKE_VERSIONS, requested);
		return result({
			{"protocolVersion", it != std::end(HANDSHAKE_VERSIONS) ? *it : HANDSHAKE_VERSIONS.front()},
			{"capabilities", {{"tools", McpJson::object()}}},
			{"serverInfo", ServerInfo(server_version)},
			{"instructions", SERVER_INSTRUCTIONS},
		});
	}

	if (!stateless && *method == "ping") return result(McpJson::object());

	return {{}, ErrorResponse(stateless ? 404 : 200, id, ERROR_METHOD_NOT_FOUND, "Method not found")};
}

/**
 * Make the response with the result of a tool.
 * @param call The call of the tool.
 * @param text The result or the error message.
 * @param is_error Whether the tool failed.
 * @param server_version Version of the game.
 * @param png Picture which is a part of the result, may be empty.
 * @return The response.
 */
McpHttpResponse McpToolResponse(const McpToolCall &call, std::string_view text, bool is_error, std::string_view server_version, std::string_view png)
{
	McpJson content = McpJson::array();
	content.push_back({{"type", "text"}, {"text", text}});
	if (!png.empty()) content.push_back({{"type", "image"}, {"data", McpBase64(png)}, {"mimeType", "image/png"}});
	return ResultResponse(call.id, {{"content", std::move(content)}, {"isError", is_error}}, call.stateless, server_version);
}

/**
 * Make the response for a tool which does not exist.
 * @param call The call of the tool.
 * @return The response.
 */
McpHttpResponse McpUnknownToolResponse(const McpToolCall &call)
{
	return ErrorResponse(call.stateless ? 400 : 200, call.id, ERROR_INVALID_PARAMS, fmt::format("Unknown tool: {}", call.name));
}

/** Encode data as base64 with the standard alphabet and padding. */
std::string McpBase64(std::string_view data)
{
	static constexpr std::string_view CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string result;
	result.reserve((data.size() + 2) / 3 * 4);
	for (size_t i = 0; i < data.size(); i += 3) {
		const size_t count = std::min<size_t>(data.size() - i, 3);
		uint32_t bits = 0;
		for (size_t j = 0; j < 3; j++) bits = bits << 8 | (j < count ? static_cast<uint8_t>(data[i + j]) : 0);
		for (size_t j = 0; j < 4; j++) result.push_back(j <= count ? CHARS[bits >> (18 - 6 * j) & 0x3F] : '=');
	}
	return result;
}

/**
 * Write JSON as compact text. Text which is not valid UTF-8 is repaired.
 * @param json The JSON.
 * @return The text.
 */
std::string McpDumpJson(const McpJson &json)
{
	return json.dump(-1, ' ', false, McpJson::error_handler_t::replace);
}

/**
 * Remove the control codes and icons from a text of the game, which only have a meaning when the game draws the text.
 * @param text The text.
 * @return The plain text.
 */
std::string McpCleanText(std::string_view text)
{
	std::string result;
	result.reserve(text.size());
	for (size_t i = 0; i < text.size(); i++) {
		const uint8_t c = static_cast<uint8_t>(text[i]);
		if (c < 0x20) {
			result.push_back(' ');
			continue;
		}
		/* The control codes and icons are in the private use area, U+E000 to U+F8FF: EE 80 80 to EF A3 BF. */
		if (i + 2 < text.size() && (c == 0xEE || (c == 0xEF && static_cast<uint8_t>(text[i + 1]) <= 0xA3))) {
			i += 2;
			continue;
		}
		result.push_back(text[i]);
	}
	const size_t start = result.find_first_not_of(' ');
	if (start == std::string::npos) return {};
	return result.substr(start, result.find_last_not_of(' ') - start + 1);
}
