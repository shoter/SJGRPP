"""A small client of the MCP server of the game (docs/mcp_server.md), for scenarios. Only needs the standard library."""

from __future__ import annotations

import base64
import http.client
import json
import socket
from typing import Any

VERSION = "2025-11-25"             # newest version with a handshake
STATELESS_VERSION = "2026-07-28"   # version without a handshake


class McpToolFailed(Exception):
    """The tool answered with an error."""


def port_open(port: int) -> bool:
    try:
        socket.create_connection(("127.0.0.1", port), timeout=3).close()
        return True
    except OSError:
        return False


class McpClient:
    def __init__(self, port: int, timeout: float = 60.0):
        self.port = port
        self.http = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
        self.next_id = 0

    def close(self) -> None:
        self.http.close()

    def request(self, body: Any, headers: dict[str, str] | None = None, method: str = "POST", path: str = "/mcp") -> tuple[int, Any]:
        """Send any HTTP request; returns the status and the decoded body (None if it is empty)."""
        data = body if isinstance(body, (bytes, type(None))) else json.dumps(body).encode()
        head = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream", **(headers or {})}
        self.http.request(method, path, data, head)
        response = self.http.getresponse()
        text = response.read()
        return response.status, json.loads(text) if text else None

    def rpc(self, method: str, params: dict | None = None, headers: dict[str, str] | None = None) -> Any:
        """Send a JSON-RPC request and return its result."""
        self.next_id += 1
        status, reply = self.request({"jsonrpc": "2.0", "id": self.next_id, "method": method, "params": params or {}}, headers)
        assert status == 200 and reply["id"] == self.next_id and "error" not in reply, f"{method}: {status} {reply}"
        return reply["result"]

    def initialize(self) -> dict:
        result = self.rpc("initialize", {"protocolVersion": VERSION, "capabilities": {}, "clientInfo": {"name": "harness", "version": "1"}})
        status, reply = self.request({"jsonrpc": "2.0", "method": "notifications/initialized"})
        assert status == 202 and reply is None, f"notification: {status} {reply}"
        return result

    def stateless(self, method: str, params: dict | None = None) -> Any:
        """Send a request of the version without a handshake."""
        params = {**(params or {}), "_meta": {"io.modelcontextprotocol/protocolVersion": STATELESS_VERSION,
                                              "io.modelcontextprotocol/clientCapabilities": {}}}
        headers = {"MCP-Protocol-Version": STATELESS_VERSION, "Mcp-Method": method}
        if "name" in params:
            headers["Mcp-Name"] = params["name"]
        return self.rpc(method, params, headers)

    def tool(self, name: str, /, **arguments: Any) -> Any:
        """Call a tool and return its decoded result."""
        result = self.rpc("tools/call", {"name": name, "arguments": arguments}, {"MCP-Protocol-Version": VERSION})
        text = result["content"][0]["text"]
        if result.get("isError"):
            raise McpToolFailed(text)
        return json.loads(text)

    def tool_error(self, name: str, /, **arguments: Any) -> str | None:
        """Call a tool which should fail and return its message, None if it worked."""
        try:
            self.tool(name, **arguments)
        except McpToolFailed as e:
            return str(e)
        return None

    def image(self, name: str, /, **arguments: Any) -> tuple[dict, bytes]:
        """Call a tool which makes a picture; returns what it shows and the PNG file."""
        result = self.rpc("tools/call", {"name": name, "arguments": arguments}, {"MCP-Protocol-Version": VERSION})
        if result.get("isError"):
            raise McpToolFailed(result["content"][0]["text"])
        text, image = result["content"]
        assert (text["type"], image["type"], image["mimeType"]) == ("text", "image", "image/png"), f"{name}: {text} {image['type']}"
        return json.loads(text["text"]), base64.b64decode(image["data"], validate=True)

    def all_pages(self, name: str, key: str, /, **arguments: Any) -> list[dict]:
        """Read all pages of a list."""
        items: list[dict] = []
        while True:
            page = self.tool(name, offset=len(items), **arguments)
            items += page[key]
            if "next_offset" not in page:
                assert len(items) == page["total"], f"{name}: {len(items)} of {page['total']}"
                return items
