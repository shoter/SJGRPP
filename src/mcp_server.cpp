/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_server.cpp Connections of the MCP (Model Context Protocol) server. */

#include "stdafx.h"
#include "mcp_server.h"
#include "mcp_protocol.h"
#include "mcp_tools.h"
#include "debug.h"
#include "error.h"
#include "map_func.h"
#include "openttd.h"
#include "progress.h"
#include "rev.h"
#include "strings_func.h"
#include "network/network.h"
#include "network/core/os_abstraction.h"

#include "table/strings.h"

#include <algorithm>
#include <chrono>
#include <vector>

#include "safeguards.h"

namespace McpServer {

bool _running = false;

using Clock = std::chrono::steady_clock;

static constexpr size_t MAX_CONNECTIONS = 32;                    ///< Maximum number of simultaneous connections.
static constexpr std::chrono::minutes IDLE_TIMEOUT{5};           ///< Time after which a connection without traffic is closed.
static constexpr std::chrono::milliseconds TIME_PER_FRAME{3};    ///< Time per frame for tools which read the whole map.

/** A connection of a client. */
struct Connection {
	SOCKET sock = INVALID_SOCKET;
	std::string in;                        ///< Received data which is not handled yet.
	std::string out;                       ///< Data to send.
	size_t out_sent = 0;                   ///< Number of bytes of #out which are sent.
	bool closing = false;                  ///< Close the connection once #out is sent.
	bool broken = false;                   ///< Close the connection now.
	bool keep_alive = true;                ///< Whether the connection stays open after the current request.
	Clock::time_point last_active{};       ///< Time of the last traffic.
	McpToolCall call;                      ///< The tool of #job.
	std::unique_ptr<McpToolJob> job;       ///< Tool which is still running.
	uint job_map_size = 0;                 ///< Size of the map #job was started for.

	Connection(SOCKET sock) : sock(sock), last_active(Clock::now()) {}
	Connection(const Connection &) = delete;
	~Connection() { closesocket(this->sock); }

	void Send(const McpHttpResponse &response)
	{
		this->out += response.Format(this->keep_alive);
		if (!this->keep_alive) this->closing = true;
	}
};

static SOCKET _listen_sock = INVALID_SOCKET;
static uint16_t _port = 0; ///< Port the server listens on or failed to listen on.
static std::vector<std::unique_ptr<Connection>> _connections;

/**
 * Start listening.
 * @param port The port.
 * @return Whether it worked.
 */
static bool Listen(uint16_t port)
{
#ifdef __EMSCRIPTEN__
	return false;
#else
	SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock == INVALID_SOCKET) return false;

	/* On Windows SO_REUSEADDR allows two programs to use the same port, elsewhere it allows to use it again directly after closing it. */
	int on = 1;
#ifdef _WIN32
	setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&on), sizeof(on));
#else
	setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&on), sizeof(on));
#endif

	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	if (bind(sock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(sock, 8) != 0) {
		Debug(net, 0, "[mcp] could not listen on 127.0.0.1:{}: {}", port, NetworkError::GetLast().AsString());
		closesocket(sock);
		return false;
	}
	SetNonBlocking(sock);

	_listen_sock = sock;
	Debug(net, 1, "[mcp] listening on 127.0.0.1:{}", port);
	return true;
#endif
}

/** Close all connections and stop listening. */
static void Stop()
{
	_connections.clear();
	if (_listen_sock != INVALID_SOCKET) {
		closesocket(_listen_sock);
		Debug(net, 1, "[mcp] stopped listening on 127.0.0.1:{}", _port);
	}
	_listen_sock = INVALID_SOCKET;
	_port = 0;
	_running = false;
}

static void AcceptConnections()
{
	for (;;) {
		SOCKET sock = accept(_listen_sock, nullptr, nullptr);
		if (sock == INVALID_SOCKET) return;
		if (_connections.size() >= MAX_CONNECTIONS) {
			closesocket(sock);
			continue;
		}
		SetNonBlocking(sock);
		SetNoDelay(sock);
		_connections.push_back(std::make_unique<Connection>(sock));
	}
}

static void Receive(Connection &conn)
{
	/* Do not read ahead without limit while a request is being handled. */
	char buf[8192];
	while (conn.in.size() <= MCP_MAX_HEADER_SIZE + MCP_MAX_BODY_SIZE) {
		ssize_t n = recv(conn.sock, buf, sizeof(buf), 0);
		if (n > 0) {
			conn.in.append(buf, n);
			conn.last_active = Clock::now();
			continue;
		}
		if (n == 0 || !NetworkError::GetLast().WouldBlock()) conn.broken = true;
		return;
	}
}

static void Transmit(Connection &conn)
{
	while (conn.out_sent < conn.out.size()) {
		ssize_t n = send(conn.sock, conn.out.data() + conn.out_sent, static_cast<int>(std::min<size_t>(conn.out.size() - conn.out_sent, 1 << 20)), 0);
		if (n > 0) {
			conn.out_sent += n;
			conn.last_active = Clock::now();
			continue;
		}
		if (n == 0 || !NetworkError::GetLast().WouldBlock()) conn.broken = true;
		return;
	}
	conn.out.clear();
	conn.out_sent = 0;
}

/** Send the result of a tool. */
static void SendResult(Connection &conn, const McpToolCall &call, const McpJson &result)
{
	conn.Send(McpToolResponse(call, McpDumpJson(result), false, _openttd_revision));
}

/** Send the error of a tool. */
static void SendError(Connection &conn, const McpToolCall &call, std::string_view message)
{
	conn.Send(McpToolResponse(call, message, true, _openttd_revision));
}

/** Continue the tool of a connection which needs more than one frame. */
static void ContinueJob(Connection &conn)
{
	try {
		if (conn.job->needs_game && (!McpIsGameReadable() || conn.job_map_size != Map::Size())) throw McpToolError{"The game was closed or changed while its map was being read, try again"};
		if (!conn.job->Step(Clock::now() + TIME_PER_FRAME)) return;
		SendResult(conn, conn.call, conn.job->result);
	} catch (const McpToolError &e) {
		SendError(conn, conn.call, e.message);
	}
	conn.job.reset();
}

/**
 * Handle the next request of a connection, if there is one.
 * @return Whether a tool was run.
 */
static bool HandleNextRequest(Connection &conn)
{
	McpHttpRequest request;
	McpHttpResponse error;
	switch (McpParseHttpRequest(conn.in, request, error)) {
		case McpParseResult::Incomplete:
			return false;

		case McpParseResult::Invalid:
			conn.keep_alive = false;
			conn.in.clear();
			conn.Send(error);
			return false;

		case McpParseResult::Complete:
			break;
	}

	conn.keep_alive = request.keep_alive;
	if (auto refused = McpCheckHttpRequest(request); refused.has_value()) {
		conn.Send(*refused);
		return false;
	}

	McpAction action = McpHandleRequest(request, McpGetToolList(), _openttd_revision);
	if (!action.call.has_value()) {
		conn.Send(action.response);
		return false;
	}

	Debug(net, 3, "[mcp] {} {}", action.call->name, action.call->arguments.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
	if (!McpHasTool(action.call->name)) {
		conn.Send(McpUnknownToolResponse(*action.call));
		return false;
	}

	try {
		McpToolResult result = McpRunTool(action.call->name, action.call->arguments);
		if (auto *job = std::get_if<std::unique_ptr<McpToolJob>>(&result); job != nullptr) {
			conn.call = std::move(*action.call);
			conn.job = std::move(*job);
			conn.job_map_size = Map::Size();
		} else if (const McpToolImage *image = std::get_if<McpToolImage>(&result); image != nullptr) {
			conn.Send(McpToolResponse(*action.call, McpDumpJson(image->info), false, _openttd_revision, image->png));
		} else {
			SendResult(conn, *action.call, std::get<McpJson>(result));
		}
	} catch (const McpToolError &e) {
		SendError(conn, *action.call, e.message);
	}
	return true;
}

/**
 * Start or stop the server when the settings changed, and handle the requests of clients.
 * To keep frames short, at most one tool is run per call.
 */
void Update()
{
	/* Dedicated servers do not run the MCP server. */
	if (!_settings_client.gui.mcp_server || _network_dedicated) {
		Stop();
		return;
	}

	const uint16_t port = _settings_client.gui.mcp_server_port;
	if (!_running || _port != port) {
		Stop();
		_running = true;
		_port = port;
		if (!Listen(port)) {
			ShowErrorMessage(GetEncodedString(STR_MCP_SERVER_ERROR_LISTEN, port), GetEncodedString(STR_MCP_SERVER_ERROR_LISTEN_EXPLANATION), WarningLevel::Error);
		}
	}
	if (_listen_sock == INVALID_SOCKET) return;

	McpRunPendingOrders();
	AcceptConnections();

	bool tool_run = false;
	for (size_t i = 0; i < _connections.size(); i++) {
		Connection &conn = *_connections[i];
		Receive(conn);
		if (!conn.broken && !conn.closing && conn.out.empty() && !tool_run) {
			if (conn.job != nullptr) {
				ContinueJob(conn);
				tool_run = true;
			} else {
				tool_run = HandleNextRequest(conn);
			}
		}
		Transmit(conn);
	}
	/* Another connection goes first the next time. */
	if (tool_run && _connections.size() > 1) std::rotate(_connections.begin(), _connections.begin() + 1, _connections.end());

	const Clock::time_point idle_since = Clock::now() - IDLE_TIMEOUT;
	std::erase_if(_connections, [idle_since](const std::unique_ptr<Connection> &conn) {
		return conn->broken || (conn->closing && conn->out.empty()) || (conn->job == nullptr && conn->last_active < idle_since);
	});
}

} // namespace McpServer
