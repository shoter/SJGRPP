/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste.cpp The clipboard of copied railways, its presets file and the paced paste job. */

#include "stdafx.h"
#include "rail_copy_paste.h"
#include "core/format.hpp"

#include <algorithm>
#include <charconv>

#include "safeguards.h"

RailPastePhase GetRailPastePhase(RailClipKind kind)
{
	switch (kind) {
		case RailClipKind::Bridge:
		case RailClipKind::Tunnel:
			return RailPastePhase::TunnelsBridges;

		case RailClipKind::Track:
		case RailClipKind::Depot:
			return RailPastePhase::TracksDepots;

		default:
			return RailPastePhase::Signals;
	}
}

std::array<uint, RAIL_CLIP_KIND_COUNT> RailClipboard::CountKinds() const
{
	std::array<uint, RAIL_CLIP_KIND_COUNT> counts{};
	for (const RailClipItem &item : this->items) counts[static_cast<size_t>(item.kind)]++;
	return counts;
}

/**
 * Make a name fit for one line of the presets file.
 * @param name Name typed by the player.
 * @return The name without control characters and surrounding spaces.
 */
std::string SanitiseRailPresetName(std::string_view name)
{
	std::string result;
	for (char c : name) {
		if (static_cast<unsigned char>(c) < 0x20) continue;
		result.push_back(c);
	}
	size_t first = result.find_first_not_of(' ');
	if (first == std::string::npos) return {};
	size_t last = result.find_last_not_of(' ');
	return result.substr(first, last - first + 1);
}

/**
 * Write presets in the format of the presets file.
 * @param presets The presets.
 * @return Content of the file.
 */
std::string SerialiseRailPresets(const std::vector<RailPreset> &presets)
{
	format_buffer buf;
	buf.append("# Rail copy and paste presets. A 'preset' line holds the unique id of its game, 00000000 for every game.\n");
	buf.format("version {}\n", RAIL_PRESETS_FILE_VERSION);
	for (const RailPreset &preset : presets) {
		buf.format("preset {:08X}\n", preset.game_id);
		buf.format("name {}\n", SanitiseRailPresetName(preset.name));
		buf.format("size {} {}\n", preset.clipboard.width, preset.clipboard.height);
		for (const RailClipItem &i : preset.clipboard.items) {
			buf.format("i {} {} {} {} {} {:08X} {} {} {} {} {} {} {}\n", static_cast<uint>(i.kind), i.x, i.y, i.end_x, i.end_y, i.railtype,
					i.track, i.bridge_type, i.signal_type, i.signal_variant, i.signal_style, i.signal_bits, i.bidirectional ? 1 : 0);
		}
		buf.append("end\n");
	}
	return buf.to_string();
}

/** Split a line into words separated by spaces. */
static std::vector<std::string_view> SplitWords(std::string_view line)
{
	std::vector<std::string_view> words;
	size_t pos = 0;
	while (pos < line.size()) {
		while (pos < line.size() && line[pos] == ' ') pos++;
		if (pos >= line.size()) break;
		size_t end = line.find(' ', pos);
		if (end == std::string_view::npos) end = line.size();
		words.push_back(line.substr(pos, end - pos));
		pos = end;
	}
	return words;
}

template <typename T>
static bool ParseNumber(std::string_view word, T &out, int base = 10)
{
	uint64_t value = 0;
	auto [ptr, ec] = std::from_chars(word.data(), word.data() + word.size(), value, base);
	if (ec != std::errc() || ptr != word.data() + word.size()) return false;
	if (value > std::numeric_limits<T>::max()) return false;
	out = static_cast<T>(value);
	return true;
}

/** Read an item line ('i' and 13 numbers). */
static bool ParseItem(const std::vector<std::string_view> &w, const RailClipboard &clip, RailClipItem &item)
{
	if (w.size() != 14) return false;
	uint8_t kind, bidi;
	if (!ParseNumber(w[1], kind) || kind >= RAIL_CLIP_KIND_COUNT) return false;
	item.kind = static_cast<RailClipKind>(kind);
	if (!ParseNumber(w[2], item.x) || !ParseNumber(w[3], item.y) || !ParseNumber(w[4], item.end_x) || !ParseNumber(w[5], item.end_y)) return false;
	if (!ParseNumber(w[6], item.railtype, 16)) return false;
	if (!ParseNumber(w[7], item.track) || !ParseNumber(w[8], item.bridge_type) || !ParseNumber(w[9], item.signal_type)) return false;
	if (!ParseNumber(w[10], item.signal_variant) || !ParseNumber(w[11], item.signal_style) || !ParseNumber(w[12], item.signal_bits)) return false;
	if (!ParseNumber(w[13], bidi) || bidi > 1) return false;
	item.bidirectional = bidi != 0;
	if (item.x >= clip.width || item.y >= clip.height || item.end_x >= clip.width || item.end_y >= clip.height) return false;
	return true;
}

/**
 * Read the presets file.
 * @param text Content of the file.
 * @return The presets; not ok when the file is damaged or of a newer version, so it is not overwritten.
 */
RailPresetsParseResult ParseRailPresets(std::string_view text)
{
	RailPresetsParseResult result;
	std::optional<RailPreset> current;
	bool have_version = false;
	bool blank = true;

	size_t pos = 0;
	while (pos < text.size()) {
		size_t end = text.find('\n', pos);
		if (end == std::string_view::npos) end = text.size();
		std::string_view line = text.substr(pos, end - pos);
		pos = end + 1;
		if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
		if (line.empty() || line[0] == '#') continue;
		blank = false;

		if (current.has_value() && line.starts_with("name ")) {
			current->name = SanitiseRailPresetName(line.substr(5));
			continue;
		}

		std::vector<std::string_view> w = SplitWords(line);
		if (w.empty()) continue;

		if (!have_version) {
			if (w.size() != 2 || w[0] != "version" || !ParseNumber(w[1], result.version)) return result;
			if (result.version == 0 || result.version > RAIL_PRESETS_FILE_VERSION) return result;
			have_version = true;
			continue;
		}

		if (w[0] == "preset") {
			if (current.has_value() || w.size() != 2) return result;
			current.emplace();
			if (!ParseNumber(w[1], current->game_id, 16)) return result;
		} else if (!current.has_value()) {
			return result;
		} else if (w[0] == "name") {
			current->name.clear();
		} else if (w[0] == "size") {
			if (w.size() != 3 || !ParseNumber(w[1], current->clipboard.width) || !ParseNumber(w[2], current->clipboard.height)) return result;
		} else if (w[0] == "i") {
			RailClipItem item;
			if (!ParseItem(w, current->clipboard, item)) return result;
			current->clipboard.items.push_back(item);
		} else if (w[0] == "end") {
			result.presets.push_back(std::move(*current));
			current.reset();
		} else {
			return result;
		}
	}

	if (current.has_value()) return result;
	if (!have_version && !blank) return result;
	result.ok = true;
	return result;
}

/**
 * Presets the player can see in a game: the presets of every game and the ones of this game.
 * @param presets All presets.
 * @param game_id Unique id of the game.
 * @return Indices into \a presets.
 */
std::vector<size_t> VisibleRailPresets(const std::vector<RailPreset> &presets, uint32_t game_id)
{
	std::vector<size_t> visible;
	for (size_t i = 0; i < presets.size(); i++) {
		if (presets[i].IsGlobal() || presets[i].game_id == game_id) visible.push_back(i);
	}
	return visible;
}

/**
 * Order the pieces of a clipboard for building: bridges and tunnels, then tracks and depots, then signals.
 * @param clipboard The clipboard.
 * @return The steps of the paste.
 */
std::vector<RailPasteStep> PlanRailPaste(const RailClipboard &clipboard)
{
	std::vector<RailPasteStep> steps;
	steps.reserve(clipboard.items.size());
	for (const RailClipItem &item : clipboard.items) steps.push_back({item, GetRailPastePhase(item.kind)});
	std::stable_sort(steps.begin(), steps.end(), [](const RailPasteStep &a, const RailPasteStep &b) { return a.phase < b.phase; });
	return steps;
}

/**
 * Pacing of a paste.
 * In multiplayer a command is sent at most every third tick, and at most four are on their way at once (sent, but not
 * yet seen executed on the map of the client). A server takes network.commands_per_frame commands of a client per
 * tick (default 2) and drops a client that sends a command while network.max_commands_in_queue of its commands still
 * wait (default 16). Even if all four arrive at the server at once, three wait when the fourth comes: below the limit
 * of a server that sets it as low as 4.
 * @param networking Is this a network game?
 */
RailPastePacing RailPastePacing::ForNetwork(bool networking)
{
	if (networking) return { 3, 1, 4, 150 };
	return { 1, 4, 64, 2 };
}

RailPasteJob::RailPasteJob(std::vector<RailPasteStep> steps, RailPastePacing pacing) : steps(std::move(steps)), pacing(pacing)
{
	for (const RailPasteStep &step : this->steps) this->progress[static_cast<size_t>(step.item.kind)].total++;
	if (!this->steps.empty()) this->phase = this->steps.front().phase;
	this->ticks_since_command = this->pacing.ticks_per_command;
	if (this->steps.empty()) this->finished = true;
}

uint RailPasteJob::GetBuilt() const
{
	uint built = 0;
	for (const Progress &p : this->progress) built += p.built;
	return built;
}

uint RailPasteJob::GetFailed() const
{
	uint failed = 0;
	for (const Progress &p : this->progress) failed += p.failed;
	return failed;
}

/** Stop sending commands; the ones already sent are still executed by the server. */
void RailPasteJob::Cancel()
{
	if (this->finished) return;
	this->cancelled = true;
	this->finished = true;
	this->unconfirmed.clear();
}

/** Check the sent commands against the map: built, failed after the timeout, or still waiting. */
void RailPasteJob::Confirm(RailPasteExecutor &executor, uint ticks)
{
	for (auto it = this->unconfirmed.begin(); it != this->unconfirmed.end(); /* nothing */) {
		it->age += ticks;
		if (executor.IsBuilt(this->steps[it->step].item)) {
			this->ProgressOf(it->step).built++;
			it = this->unconfirmed.erase(it);
		} else if (it->age > this->pacing.confirm_timeout) {
			this->ProgressOf(it->step).failed++;
			it = this->unconfirmed.erase(it);
		} else {
			++it;
		}
	}
}

void RailPasteJob::AdvancePhase()
{
	if (this->next >= this->steps.size()) {
		this->phase = RailPastePhase::End;
		this->finished = true;
	} else {
		this->phase = this->steps[this->next].phase;
	}
}

/**
 * Let time pass: confirm sent commands and send the next ones the pacing allows.
 * @param executor Access to the game.
 * @param ticks Game ticks since the last call.
 */
void RailPasteJob::Tick(RailPasteExecutor &executor, uint ticks)
{
	if (this->finished) return;

	this->Confirm(executor, ticks);

	this->ticks_since_command += ticks;
	uint allowance = (this->ticks_since_command >= this->pacing.ticks_per_command) ? this->pacing.commands_per_tick : 0;

	/* Pieces that are already there cost no command, but do not look at more than this many in one go. */
	uint checks = 256;
	uint sent_now = 0;
	while (!this->finished) {
		if (this->next < this->steps.size() && this->steps[this->next].phase == this->phase) {
			if (this->unconfirmed.size() >= this->pacing.max_unconfirmed) break;
			const RailClipItem &item = this->steps[this->next].item;
			if (checks == 0) break;
			checks--;
			if (executor.IsBuilt(item)) {
				this->ProgressOf(this->next).built++;
				this->next++;
				continue;
			}
			if (sent_now >= allowance) break;
			sent_now++;
			this->sent++;
			if (executor.Post(item)) {
				this->unconfirmed.push_back({this->next, 0});
			} else {
				this->ProgressOf(this->next).failed++;
			}
			this->next++;
		} else {
			if (!this->unconfirmed.empty()) break;
			this->AdvancePhase();
		}
	}

	if (sent_now > 0) this->ticks_since_command = 0;
	this->max_unconfirmed_seen = std::max<uint>(this->max_unconfirmed_seen, static_cast<uint>(this->unconfirmed.size()));
	this->max_commands_in_one_tick = std::max(this->max_commands_in_one_tick, sent_now);
}
