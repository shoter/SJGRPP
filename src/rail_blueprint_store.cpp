/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_blueprint_store.cpp The presets of copy and paste of railways and their file. */

#include "stdafx.h"
#include "rail_blueprint_store.h"
#include "core/string_consumer.hpp"
#include "debug.h"
#include "fileio_func.h"
#include "string_func.h"

#include <algorithm>
#include <ctime>

#include "safeguards.h"

/* The file: the header line, then per preset a line "[preset]" and lines "key=value":
 *   name, folder, game (16 hex digits; 0 for a global preset), created (seconds since 1970) and
 *   data (the text form of the blueprint, see rail_blueprint.cpp).
 * Unknown keys are skipped, so a later build can add some. */

/** The text of the file with the given presets. */
std::string SerialiseRailBlueprintPresets(std::span<const RailBlueprintPreset> presets)
{
	std::string out = fmt::format("{}{}\n", RAIL_BLUEPRINT_PRESET_HEADER, RAIL_BLUEPRINT_PRESET_VERSION);
	for (const RailBlueprintPreset &preset : presets) {
		RailBlueprint bp = preset.blueprint;
		bp.name = preset.name;
		out += "[preset]\n";
		out += fmt::format("name={}\n", SanitiseRailBlueprintName(preset.name));
		out += fmt::format("folder={}\n", SanitiseRailBlueprintName(preset.folder));
		out += fmt::format("game={:016x}\n", preset.game_key);
		out += fmt::format("created={}\n", preset.created);
		out += fmt::format("data={}\n", EncodeRailBlueprint(bp));
	}
	return out;
}

/**
 * Read the text of the file with the presets. A preset that cannot be read is left out, the others are kept.
 * @return The presets without ids, or nothing when the text is not a file of presets of a version this build knows.
 */
std::optional<std::vector<RailBlueprintPreset>> ParseRailBlueprintPresets(std::string_view text)
{
	std::vector<RailBlueprintPreset> presets;
	bool header_seen = false;
	bool in_preset = false;
	bool has_data = false;
	RailBlueprintPreset current;

	auto finish = [&]() {
		if (in_preset && has_data && presets.size() < RAIL_BLUEPRINT_MAX_PRESETS) {
			if (current.name.empty()) current.name = current.blueprint.name;
			if (current.name.empty()) current.name = "?";
			current.blueprint.name.clear();
			presets.push_back(std::move(current));
		}
		current = {};
		in_preset = false;
		has_data = false;
	};

	while (!text.empty()) {
		const size_t eol = text.find('\n');
		std::string_view line = text.substr(0, eol);
		text.remove_prefix(eol == std::string_view::npos ? text.size() : eol + 1);
		if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
		if (line.empty()) continue;

		if (!header_seen) {
			if (!line.starts_with(RAIL_BLUEPRINT_PRESET_HEADER)) return std::nullopt;
			auto version = ParseInteger<uint>(line.substr(RAIL_BLUEPRINT_PRESET_HEADER.size()));
			if (!version.has_value() || *version != RAIL_BLUEPRINT_PRESET_VERSION) return std::nullopt;
			header_seen = true;
			continue;
		}

		if (line == "[preset]") {
			finish();
			in_preset = true;
			continue;
		}
		if (!in_preset) continue;

		const size_t eq = line.find('=');
		if (eq == std::string_view::npos) continue;
		const std::string_view key = line.substr(0, eq);
		const std::string_view value = line.substr(eq + 1);
		if (key == "name") {
			current.name = SanitiseRailBlueprintName(value);
		} else if (key == "folder") {
			current.folder = SanitiseRailBlueprintName(value);
		} else if (key == "game") {
			current.game_key = ParseInteger<uint64_t>(value, 16).value_or(0);
		} else if (key == "created") {
			current.created = ParseInteger<int64_t>(value).value_or(0);
		} else if (key == "data") {
			auto bp = DecodeRailBlueprint(value);
			has_data = bp.has_value();
			if (has_data) current.blueprint = std::move(*bp);
		}
	}
	finish();

	if (!header_seen) return std::vector<RailBlueprintPreset>{};
	return presets;
}

/** Whether a preset is shown in a game at all: it is global or of this game. */
static bool IsPresetOfGame(const RailBlueprintPreset &preset, uint64_t game_key)
{
	return preset.IsGlobal() || preset.game_key == game_key;
}

/** The presets the library lists, in the order it lists them. */
std::vector<const RailBlueprintPreset *> ListRailBlueprintPresets(std::span<const RailBlueprintPreset> presets, const RailBlueprintListFilter &filter)
{
	std::vector<const RailBlueprintPreset *> list;
	for (const RailBlueprintPreset &preset : presets) {
		if (!IsPresetOfGame(preset, filter.game_key)) continue;
		if (filter.scope == RailBlueprintScope::Global && !preset.IsGlobal()) continue;
		if (filter.scope == RailBlueprintScope::Game && preset.IsGlobal()) continue;
		if (filter.folder.has_value() && preset.folder != *filter.folder) continue;
		if (!filter.name.empty() && !StrContainsIgnoreCase(preset.name, filter.name)) continue;
		list.push_back(&preset);
	}

	std::ranges::sort(list, [&filter](const RailBlueprintPreset *a, const RailBlueprintPreset *b) {
		int r = 0;
		switch (filter.sort) {
			case RailBlueprintSort::Date:
				r = (a->created > b->created) - (a->created < b->created);
				break;

			case RailBlueprintSort::Size: {
				const uint sa = a->blueprint.width * a->blueprint.height;
				const uint sb = b->blueprint.width * b->blueprint.height;
				r = (sa > sb) - (sa < sb);
				break;
			}

			default:
				break;
		}
		if (r == 0) r = StrNaturalCompare(a->name, b->name);
		if (r == 0) r = (a->id > b->id) - (a->id < b->id);
		return filter.descending ? r > 0 : r < 0;
	});
	return list;
}

/** The names of the folders with presets that are shown in a game, sorted. */
std::vector<std::string> ListRailBlueprintFolders(std::span<const RailBlueprintPreset> presets, uint64_t game_key)
{
	std::vector<std::string> folders;
	for (const RailBlueprintPreset &preset : presets) {
		if (preset.folder.empty() || !IsPresetOfGame(preset, game_key)) continue;
		if (std::ranges::find(folders, preset.folder) == folders.end()) folders.push_back(preset.folder);
	}
	std::ranges::sort(folders, [](const std::string &a, const std::string &b) { return StrNaturalCompare(a, b) < 0; });
	return folders;
}

/* static */ RailBlueprintStore &RailBlueprintStore::Instance()
{
	static RailBlueprintStore store;
	return store;
}

/** Use another file than the one in the personal directory, and read it. */
void RailBlueprintStore::SetPath(std::string path)
{
	this->path = std::move(path);
	this->Reload();
}

/** Read the file again, dropping what is in memory. */
void RailBlueprintStore::Reload()
{
	this->presets.clear();
	this->loaded = true;
	this->read_only = false;

	const std::string filename = this->path.empty() ? _personal_dir + std::string{RAIL_BLUEPRINT_PRESET_FILE} : this->path;
	auto file = FileHandle::Open(filename, "rb");
	if (!file.has_value()) return;

	std::string text;
	char buffer[4096];
	size_t read;
	while ((read = fread(buffer, 1, sizeof(buffer), *file)) > 0) {
		text.append(buffer, read);
		if (text.size() > RAIL_BLUEPRINT_MAX_PRESETS * (RAIL_BLUEPRINT_MAX_TEXT_LENGTH / 16)) break;
	}

	auto parsed = ParseRailBlueprintPresets(text);
	if (!parsed.has_value()) {
		/* Written by a newer build, or not ours: do not write over it. */
		Debug(misc, 0, "Rail blueprints: '{}' is not a file of presets this build can read, it is left alone", filename);
		this->read_only = true;
		return;
	}
	this->presets = std::move(*parsed);
	for (RailBlueprintPreset &preset : this->presets) preset.id = this->next_id++;
}

void RailBlueprintStore::EnsureLoaded()
{
	if (!this->loaded) this->Reload();
}

/** Write the presets to the file. */
bool RailBlueprintStore::Save()
{
	this->EnsureLoaded();
	if (this->read_only) return false;

	const std::string filename = this->path.empty() ? _personal_dir + std::string{RAIL_BLUEPRINT_PRESET_FILE} : this->path;
	const std::string text = SerialiseRailBlueprintPresets(this->presets);

	/* Write next to the file and swap, so a full disk does not cost the presets. */
	const std::string temp = filename + ".tmp";
	{
		auto file = FileHandle::Open(temp, "wb");
		if (!file.has_value()) return false;
		if (fwrite(text.data(), 1, text.size(), *file) != text.size()) return false;
		if (file->Close() != 0) return false;
	}
	if (FileExists(filename)) FioRemove(filename);
	return FioRenameFile(temp, filename);
}

std::span<const RailBlueprintPreset> RailBlueprintStore::Presets()
{
	this->EnsureLoaded();
	return this->presets;
}

RailBlueprintPreset *RailBlueprintStore::FindMutable(uint32_t id)
{
	this->EnsureLoaded();
	auto it = std::ranges::find(this->presets, id, &RailBlueprintPreset::id);
	return it == this->presets.end() ? nullptr : &*it;
}

const RailBlueprintPreset *RailBlueprintStore::Find(uint32_t id)
{
	return this->FindMutable(id);
}

/**
 * Keep a blueprint as a preset and write the file.
 * @return The id of the preset, or 0 when it could not be kept.
 */
uint32_t RailBlueprintStore::Add(std::string_view name, std::string_view folder, uint64_t game_key, const RailBlueprint &blueprint)
{
	this->EnsureLoaded();
	if (this->read_only || !blueprint.IsValid() || this->presets.size() >= RAIL_BLUEPRINT_MAX_PRESETS) return 0;

	RailBlueprintPreset preset;
	preset.id = this->next_id++;
	preset.name = SanitiseRailBlueprintName(name);
	if (preset.name.empty()) return 0;
	preset.folder = SanitiseRailBlueprintName(folder);
	preset.game_key = game_key;
	preset.created = static_cast<int64_t>(time(nullptr));
	preset.blueprint = blueprint;
	preset.blueprint.name.clear();
	this->presets.push_back(std::move(preset));

	if (!this->Save()) {
		this->presets.pop_back();
		return 0;
	}
	return this->presets.back().id;
}

bool RailBlueprintStore::Remove(uint32_t id)
{
	this->EnsureLoaded();
	auto it = std::ranges::find(this->presets, id, &RailBlueprintPreset::id);
	if (it == this->presets.end() || this->read_only) return false;
	this->presets.erase(it);
	return this->Save();
}

bool RailBlueprintStore::Rename(uint32_t id, std::string_view name)
{
	RailBlueprintPreset *preset = this->FindMutable(id);
	const std::string clean = SanitiseRailBlueprintName(name);
	if (preset == nullptr || clean.empty() || this->read_only) return false;
	preset->name = clean;
	return this->Save();
}

bool RailBlueprintStore::SetFolder(uint32_t id, std::string_view folder)
{
	RailBlueprintPreset *preset = this->FindMutable(id);
	if (preset == nullptr || this->read_only) return false;
	preset->folder = SanitiseRailBlueprintName(folder);
	return this->Save();
}

/** Move a preset to a game, or to every game with 0. */
bool RailBlueprintStore::SetGameKey(uint32_t id, uint64_t game_key)
{
	RailBlueprintPreset *preset = this->FindMutable(id);
	if (preset == nullptr || this->read_only) return false;
	preset->game_key = game_key;
	return this->Save();
}

/**
 * Copy a preset to a game, or to every game with 0.
 * @return The id of the copy, or 0.
 */
uint32_t RailBlueprintStore::CopyToGameKey(uint32_t id, uint64_t game_key)
{
	const RailBlueprintPreset *preset = this->Find(id);
	if (preset == nullptr) return 0;
	/* Adding moves the presets in memory, so take what is needed first. */
	const std::string name = preset->name;
	const std::string folder = preset->folder;
	const RailBlueprint blueprint = preset->blueprint;
	return this->Add(name, folder, game_key, blueprint);
}
