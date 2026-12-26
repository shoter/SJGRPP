/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_protocol.h HTTP and JSON-RPC parts of the MCP (Model Context Protocol) server. Does not use the game state. */

#ifndef MCP_PROTOCOL_H
#define MCP_PROTOCOL_H

#include "3rdparty/nlohmann/json.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>

/** JSON in the order in which it is written, so that the most important fields come first. */
using McpJson = nlohmann::ordered_json;

static constexpr size_t MCP_MAX_HEADER_SIZE = 32 * 1024; ///< Largest accepted size of the headers of a request.
static constexpr size_t MCP_MAX_BODY_SIZE = 256 * 1024;  ///< Largest accepted size of the body of a request.

/** A HTTP request. */
struct McpHttpRequest {
	std::string method;                         ///< Method, in capitals.
	std::string path;                           ///< Path without the query.
	std::map<std::string, std::string> headers; ///< Headers, names in lower case.
	std::string body;                           ///< Body.
	bool keep_alive = true;                     ///< Whether the connection stays open after the response.

	const std::string *Header(const std::string &name) const
	{
		auto it = this->headers.find(name);
		return it == this->headers.end() ? nullptr : &it->second;
	}
};

/** A HTTP response. */
struct McpHttpResponse {
	int status = 200;  ///< HTTP status code.
	std::string body;  ///< JSON body, may be empty.

	std::string Format(bool keep_alive) const;
};

/** Result of #McpParseHttpRequest. */
enum class McpParseResult : uint8_t {
	Incomplete, ///< More data is needed.
	Complete,   ///< A request was taken from the buffer.
	Invalid,    ///< The data is not an acceptable request, the connection has to be closed.
};

McpParseResult McpParseHttpRequest(std::string &buffer, McpHttpRequest &request, McpHttpResponse &error);
std::optional<McpHttpResponse> McpCheckHttpRequest(const McpHttpRequest &request);

/** A call of a tool requested by a client. */
struct McpToolCall {
	McpJson id;                 ///< Id of the JSON-RPC request.
	std::string name;           ///< Name of the tool.
	nlohmann::json arguments;   ///< Arguments, an object.
	bool stateless = false;     ///< The request uses a protocol version without the initialize handshake.
};

/** What to do for a request: send a response, or run a tool and send its result. */
struct McpAction {
	std::optional<McpToolCall> call;  ///< Tool to run, if any.
	McpHttpResponse response;         ///< Response, if there is no tool to run.
};

McpAction McpHandleRequest(const McpHttpRequest &request, const McpJson &tools, std::string_view server_version);
McpHttpResponse McpToolResponse(const McpToolCall &call, std::string_view text, bool is_error, std::string_view server_version, std::string_view png = {});
McpHttpResponse McpUnknownToolResponse(const McpToolCall &call);

std::string McpBase64(std::string_view data);
std::string McpDumpJson(const McpJson &json);
std::string McpCleanText(std::string_view text);

#endif /* MCP_PROTOCOL_H */
