/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_path_search.h Search for the cheapest path and geometry of roads, for the MCP server. Without any state of the game. */

#ifndef MCP_PATH_SEARCH_H
#define MCP_PATH_SEARCH_H

#include "core/format.hpp"
#include "3rdparty/robin_hood/robin_hood.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <queue>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

/** A place on the map: its x and y. */
using McpPoint = std::pair<uint32_t, uint32_t>;

/** Search for the cheapest path in a graph, in parts: A*. */
class McpPathSearch {
public:
	using Node = uint64_t;
	static constexpr Node NO_NODE = UINT64_MAX;

	/** A way from a node to the next one. */
	struct Link {
		Node to;
		int64_t cost;      ///< At least 0.
		uint32_t data = 0; ///< Anything the caller wants to know about the links of the path.
	};

	/** A node of the path which was found. */
	struct PathNode {
		Node node;
		uint32_t data; ///< Of the link which leads to this node.
	};

	enum class Status : uint8_t {
		Running,  ///< Not finished yet.
		Found,    ///< There is a path, see #GetPath.
		NotFound, ///< There is no path.
		TooLarge, ///< Gave up after the largest number of nodes.
	};

	std::function<void(Node, std::vector<Link> &)> get_links; ///< Gets the links of a node.
	std::function<int64_t(Node)> get_estimate;                ///< Gets the least a path from a node to the goal costs; more makes the search faster, but the path is not always the cheapest.
	std::function<bool(Node)> is_goal;                        ///< Whether a path can end at a node.
	size_t max_nodes = SIZE_MAX;                              ///< Largest number of nodes.

	void AddStart(Node node) { this->Reach(node, NO_NODE, 0, 0); }

	/**
	 * Continue the search.
	 * @param out_of_time Function which tells whether to stop until the next call.
	 */
	template <typename F>
	Status Run(F out_of_time)
	{
		std::vector<Link> links;
		uint count = 0;
		while (!this->open.empty()) {
			if (++count % 32 == 0 && out_of_time()) return Status::Running;
			const Node node = this->open.top().node;
			this->open.pop();
			Info &info = this->nodes[node];
			if (std::exchange(info.done, true)) continue;
			if (this->is_goal(node)) {
				this->goal = node;
				return Status::Found;
			}
			if (this->nodes.size() > this->max_nodes) return Status::TooLarge;

			const int64_t cost = info.cost;
			links.clear();
			this->get_links(node, links);
			for (const Link &link : links) this->Reach(link.to, node, cost + link.cost, link.data);
		}
		return Status::NotFound;
	}

	/** Get the path from a start to the goal, both included. */
	std::vector<PathNode> GetPath() const
	{
		std::vector<PathNode> path;
		for (Node node = this->goal; node != NO_NODE;) {
			const Info &info = this->nodes.at(node);
			path.push_back({node, info.data});
			node = info.parent;
		}
		std::ranges::reverse(path);
		return path;
	}

private:
	/** What is known about a node. */
	struct Info {
		int64_t cost = INT64_MAX;
		Node parent = NO_NODE;
		uint32_t data = 0;
		bool done = false;
	};

	/** A node which was reached but not left yet. */
	struct Open {
		int64_t total;
		Node node;

		/** The cheapest one is the largest; the node makes the result the same each time. */
		bool operator<(const Open &other) const { return std::tie(this->total, this->node) > std::tie(other.total, other.node); }
	};

	robin_hood::unordered_flat_map<Node, Info> nodes;
	std::priority_queue<Open> open;
	Node goal = NO_NODE;

	void Reach(Node node, Node parent, int64_t cost, uint32_t data)
	{
		Info &info = this->nodes[node];
		if (info.done || info.cost <= cost) return;
		info = {cost, parent, data, false};
		this->open.push({cost + this->get_estimate(node), node});
	}
};

/** Whether the way from a to b goes on in the same direction to c. All of them are on lines along the axes. */
inline bool McpIsStraight(const McpPoint &a, const McpPoint &b, const McpPoint &c)
{
	return (a.first == b.first && b.first == c.first && (a.second < b.second) == (b.second < c.second)) ||
			(a.second == b.second && b.second == c.second && (a.first < b.first) == (b.first < c.first));
}

/** Get the points at which a way changes its direction, with its ends. */
inline std::vector<McpPoint> McpCorners(const std::vector<McpPoint> &way)
{
	std::vector<McpPoint> corners;
	for (const McpPoint &point : way) {
		if (corners.size() >= 2 && McpIsStraight(corners[corners.size() - 2], corners.back(), point)) {
			corners.back() = point;
		} else {
			corners.push_back(point);
		}
	}
	return corners;
}

/** Write points in the form in which tools take them: "10,20 10,35 22,35". */
inline std::string McpPointsToString(const std::vector<McpPoint> &points)
{
	std::string text;
	for (const auto &[x, y] : points) text += fmt::format("{}{},{}", text.empty() ? "" : " ", x, y);
	return text;
}

/**
 * Write tiles as rows, each in the direction in which it is longer.
 * @param tiles The tiles, each once.
 * @return Texts like "y=1776, x 921..1008", "x=5, y 3..9" and "x=5, y=7", from the north.
 */
inline std::vector<std::string> McpTileRows(const std::vector<McpPoint> &tiles)
{
	/* The number of tiles in the row along x and along y in which each tile is. */
	struct Lengths {
		uint32_t x = 0, y = 0;
	};
	auto key = [](const McpPoint &p) { return static_cast<uint64_t>(p.second) << 32 | p.first; };
	robin_hood::unordered_flat_map<uint64_t, Lengths> lengths;
	for (const McpPoint &tile : tiles) lengths[key(tile)] = {};

	auto measure = [&](uint32_t dx, uint32_t dy, uint32_t Lengths::*member) {
		for (const McpPoint &tile : tiles) {
			if (lengths.contains(key({tile.first - dx, tile.second - dy}))) continue;
			uint32_t count = 0;
			while (lengths.contains(key({tile.first + count * dx, tile.second + count * dy}))) count++;
			for (uint32_t i = 0; i < count; i++) lengths[key({tile.first + i * dx, tile.second + i * dy})].*member = count;
		}
	};
	measure(1, 0, &Lengths::x);
	measure(0, 1, &Lengths::y);

	auto along_x = [&](const McpPoint &tile) {
		auto it = lengths.find(key(tile));
		return it == lengths.end() ? -1 : (it->second.x >= it->second.y ? 1 : 0);
	};
	std::vector<McpPoint> sorted = tiles;
	std::ranges::sort(sorted, {}, key);
	std::vector<std::string> rows;
	for (const auto &[x, y] : sorted) {
		const bool row_x = along_x({x, y}) == 1;
		const uint32_t dx = row_x ? 1 : 0, dy = row_x ? 0 : 1;
		if (along_x({x - dx, y - dy}) == (row_x ? 1 : 0)) continue; // Not the first one.
		uint32_t count = 1;
		while (along_x({x + count * dx, y + count * dy}) == (row_x ? 1 : 0)) count++;
		if (count == 1) {
			rows.push_back(fmt::format("x={}, y={}", x, y));
		} else if (row_x) {
			rows.push_back(fmt::format("y={}, x {}..{}", y, x, x + count - 1));
		} else {
			rows.push_back(fmt::format("x={}, y {}..{}", x, y, y + count - 1));
		}
	}
	return rows;
}

#endif /* MCP_PATH_SEARCH_H */
