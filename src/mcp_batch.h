/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_batch.h References to the results of earlier steps in a list of actions, for the MCP server. */

#ifndef MCP_BATCH_H
#define MCP_BATCH_H

#include "core/format.hpp"
#include "3rdparty/nlohmann/json.hpp"

#include <charconv>
#include <optional>
#include <string>
#include <vector>

/** A reference to a value in the result of an earlier step, such as "$2.vehicle_ids[0]". */
struct McpBatchReference {
	size_t step = 0;    ///< Number of the step, from 1.
	std::string field;  ///< Name of the field.
	std::optional<size_t> index{}; ///< Which item of a list.

	/** Read a reference; nothing if the text is not one. */
	static std::optional<McpBatchReference> Parse(const std::string &text)
	{
		if (text.size() < 4 || text[0] != '$') return std::nullopt;
		McpBatchReference ref;
		const char *const end = text.data() + text.size();
		auto [pos, error] = std::from_chars(text.data() + 1, end, ref.step);
		if (error != std::errc{} || pos == end || *pos != '.' || ref.step == 0) return std::nullopt;
		pos++;
		while (pos != end && *pos != '[') ref.field.push_back(*pos++);
		if (ref.field.empty()) return std::nullopt;
		if (pos == end) return ref;
		size_t index;
		auto [after, index_error] = std::from_chars(pos + 1, end, index);
		if (index_error != std::errc{} || after == end || *after != ']' || after + 1 != end) return std::nullopt;
		ref.index = index;
		return ref;
	}
};

/** Whether there is a reference anywhere in the arguments of a step. */
inline bool McpBatchHasReference(const nlohmann::json &json)
{
	if (json.is_string()) return McpBatchReference::Parse(json.get_ref<const std::string &>()).has_value();
	for (const auto &item : json) {
		if (item.is_structured() || item.is_string()) {
			if (McpBatchHasReference(item)) return true;
		}
	}
	return false;
}

/**
 * Check that all references are to earlier steps.
 * @param step Number of the step with these arguments, from 1.
 * @return What is wrong, empty if nothing is.
 */
inline std::string McpBatchCheckReferences(const nlohmann::json &json, size_t step)
{
	if (json.is_string()) {
		const auto ref = McpBatchReference::Parse(json.get_ref<const std::string &>());
		if (ref.has_value() && ref->step >= step) return fmt::format("'{}' is not an earlier step", json.get_ref<const std::string &>());
		return {};
	}
	if (!json.is_structured()) return {};
	for (const auto &item : json) {
		if (std::string error = McpBatchCheckReferences(item, step); !error.empty()) return error;
	}
	return {};
}

/**
 * Replace all references by the values they stand for.
 * @param json The arguments of a step.
 * @param results The results of the steps before.
 * @return What is wrong, empty if nothing is.
 */
inline std::string McpBatchResolve(nlohmann::json &json, const std::vector<nlohmann::json> &results)
{
	if (json.is_string()) {
		const std::string text = json.get<std::string>();
		const auto ref = McpBatchReference::Parse(text);
		if (!ref.has_value()) return {};
		if (ref->step > results.size()) return fmt::format("'{}' is not an earlier step", text);
		const nlohmann::json &result = results[ref->step - 1];
		auto it = result.find(ref->field);
		if (it == result.end()) return fmt::format("The result of step {} has no '{}'", ref->step, ref->field);
		if (!ref->index.has_value()) {
			json = *it;
			return {};
		}
		if (!it->is_array() || *ref->index >= it->size()) return fmt::format("'{}' of step {} has no item {}", ref->field, ref->step, *ref->index);
		json = (*it)[*ref->index];
		return {};
	}
	if (!json.is_structured()) return {};
	for (auto &item : json) {
		if (std::string error = McpBatchResolve(item, results); !error.empty()) return error;
	}
	return {};
}

#endif /* MCP_BATCH_H */
