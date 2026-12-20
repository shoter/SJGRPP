/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_blueprint_store.h The presets of copy and paste of railways: blueprints the player gave a name and kept.
 *
 * All presets are in one file in the personal directory of the player. A preset of 'this game' carries the id of its
 * game and is only shown in that game; a global preset is shown in every game. Nothing is stored in savegames.
 */

#ifndef RAIL_BLUEPRINT_STORE_H
#define RAIL_BLUEPRINT_STORE_H

#include "rail_blueprint.h"

#include <span>

/** Name of the file with the presets, in the personal directory. */
static constexpr std::string_view RAIL_BLUEPRINT_PRESET_FILE = "rail_blueprints.txt";
/** First line of the file with the presets; the number is the version of the format. */
static constexpr std::string_view RAIL_BLUEPRINT_PRESET_HEADER = "SJGRPP rail blueprints, version ";
static constexpr uint RAIL_BLUEPRINT_PRESET_VERSION = 1; ///< Version of the format of the file with the presets.
static constexpr uint RAIL_BLUEPRINT_MAX_PRESETS = 2000; ///< Most presets in the file.

/** A blueprint the player kept. */
struct RailBlueprintPreset {
	uint32_t id = 0;         ///< Id in this session of the program; not stored.
	std::string name;        ///< Name the player gave.
	std::string folder;      ///< Folder the preset is in; empty for none.
	uint64_t game_key = 0;   ///< Id of the game the preset belongs to (#GetRailBlueprintGameKey), 0 for a global one.
	int64_t created = 0;     ///< When the preset was saved, in seconds since 1970.
	RailBlueprint blueprint; ///< What is built.

	bool IsGlobal() const { return this->game_key == 0; }
};

/** Which presets the library shows. */
enum class RailBlueprintScope : uint8_t {
	All,    ///< The global ones and the ones of this game.
	Global, ///< The ones of every game.
	Game,   ///< The ones of this game.
};

/** What the library sorts by. */
enum class RailBlueprintSort : uint8_t {
	Name,
	Date,
	Size,
};

/** What of the presets the library lists. */
struct RailBlueprintListFilter {
	uint64_t game_key = 0;                           ///< The running game.
	RailBlueprintScope scope = RailBlueprintScope::All;
	std::optional<std::string> folder;               ///< Only this folder (empty: the presets in no folder); nothing for all.
	std::string name;                                ///< Only names that contain this, whatever the case.
	RailBlueprintSort sort = RailBlueprintSort::Name;
	bool descending = false;
};

std::string SerialiseRailBlueprintPresets(std::span<const RailBlueprintPreset> presets);
std::optional<std::vector<RailBlueprintPreset>> ParseRailBlueprintPresets(std::string_view text);
std::vector<const RailBlueprintPreset *> ListRailBlueprintPresets(std::span<const RailBlueprintPreset> presets, const RailBlueprintListFilter &filter);
std::vector<std::string> ListRailBlueprintFolders(std::span<const RailBlueprintPreset> presets, uint64_t game_key);

/** The presets of the player and the file they are kept in. */
class RailBlueprintStore {
	std::vector<RailBlueprintPreset> presets;
	std::string path;        ///< The file; empty for the one in the personal directory.
	uint32_t next_id = 1;
	bool loaded = false;
	bool read_only = false;  ///< The file is of a newer version: it is left alone.

	void EnsureLoaded();
	RailBlueprintPreset *FindMutable(uint32_t id);

public:
	static RailBlueprintStore &Instance();

	void SetPath(std::string path);
	void Reload();
	bool Save();

	std::span<const RailBlueprintPreset> Presets();
	const RailBlueprintPreset *Find(uint32_t id);

	uint32_t Add(std::string_view name, std::string_view folder, uint64_t game_key, const RailBlueprint &blueprint);
	bool Remove(uint32_t id);
	bool Rename(uint32_t id, std::string_view name);
	bool SetFolder(uint32_t id, std::string_view folder);
	bool SetGameKey(uint32_t id, uint64_t game_key);
	uint32_t CopyToGameKey(uint32_t id, uint64_t game_key);
};

#endif /* RAIL_BLUEPRINT_STORE_H */
