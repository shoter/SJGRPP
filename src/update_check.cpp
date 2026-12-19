/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file update_check.cpp Looking for a newer build of the same version on the releases page, and updating to it. */

#include "stdafx.h"
#include "update_check.h"
#include "core/alloc_type.hpp"
#include "debug.h"
#include "error.h"
#include "network/core/http.h"
#include "network/network.h"
#include "openttd.h"
#include "rev.h"
#include "settings_func.h"
#include "settings_type.h"
#include "strings_func.h"

#include "3rdparty/nlohmann/json.hpp"

#include "table/strings.h"

#include "safeguards.h"

/** The releases of the game, newest first. */
static constexpr std::string_view UPDATE_RELEASES_URL = "https://api.github.com/repos/shoter/SJGRPP/releases?per_page=100";

/** Heading in the release notes over the list of what changed for players. */
static constexpr std::string_view UPDATE_CHANGES_HEADING = "## What's new";

/** A release list is some hundred kilobytes; anything far beyond that is not one. */
static constexpr size_t UPDATE_MAX_RELEASES_SIZE = 16 * 1024 * 1024;

static std::string_view TrimSpaces(std::string_view text)
{
	const std::string_view spaces = " \t\r\n";
	size_t first = text.find_first_not_of(spaces);
	if (first == std::string_view::npos) return {};
	return text.substr(first, text.find_last_not_of(spaces) - first + 1);
}

/**
 * Whether this build can be updated: only builds from the releases page, for a platform updates are made for.
 */
bool UpdateIdentity::CanUpdate() const
{
	return !this->version.empty() && !this->build.empty() && !this->build_time.empty() && !this->platform.empty();
}

/**
 * File name of the package of this version and platform in a release.
 */
std::string UpdateIdentity::PackageName() const
{
	return fmt::format("openttd-{}-windows-{}.zip", this->version, this->platform);
}

/**
 * Get what changed for players from the notes of a release: the list items under the "What's new" heading.
 * @param notes The release notes (Markdown).
 * @return The changes, in the order of the notes; empty for a release without that heading.
 */
std::vector<std::string> ParseReleaseChanges(std::string_view notes)
{
	std::vector<std::string> changes;
	bool in_section = false;
	while (!notes.empty()) {
		size_t end = notes.find('\n');
		std::string_view line = TrimSpaces(notes.substr(0, end));
		notes.remove_prefix(end == std::string_view::npos ? notes.size() : end + 1);

		if (line.starts_with('#')) {
			in_section = line == UPDATE_CHANGES_HEADING;
			continue;
		}
		if (!in_section) continue;
		if (!line.starts_with("- ") && !line.starts_with("* ")) continue;

		line = TrimSpaces(line.substr(2));
		if (!line.empty()) changes.emplace_back(line);
	}
	return changes;
}

/**
 * Find the newest build of the own version in the list of releases.
 * @param releases_json The list of releases as the GitHub API returns it.
 * @param identity The build that looks for an update.
 * @return The newest release that is newer than the own build and has a package of the own version and platform,
 *         with what changed in it and in the releases of that version between it and the own build.
 */
std::optional<UpdateOffer> FindUpdate(std::string_view releases_json, const UpdateIdentity &identity)
{
	if (!identity.CanUpdate()) return std::nullopt;

	nlohmann::json releases = nlohmann::json::parse(releases_json, nullptr, false);
	if (!releases.is_array()) return std::nullopt;

	struct Candidate {
		std::string tag;
		std::string published;
		std::string notes;
	};
	std::vector<Candidate> candidates;
	const std::string package = identity.PackageName();

	for (const auto &release : releases) {
		if (!release.is_object()) continue;
		if (release.value("draft", false) || release.value("prerelease", false)) continue;

		auto string_of = [&release](const char *key) -> std::string {
			auto it = release.find(key);
			return it != release.end() && it->is_string() ? it->get<std::string>() : std::string{};
		};
		Candidate candidate{string_of("tag_name"), string_of("published_at"), string_of("body")};
		if (candidate.tag.empty() || candidate.tag == identity.build) continue;
		/* Times are all UTC in the same notation, so they sort as text. */
		if (candidate.published <= identity.build_time) continue;

		auto assets = release.find("assets");
		if (assets == release.end() || !assets->is_array()) continue;
		bool has_package = std::ranges::any_of(*assets, [&package](const auto &asset) {
			if (!asset.is_object()) return false;
			auto name = asset.find("name");
			return name != asset.end() && name->is_string() && name->template get<std::string>() == package;
		});
		if (!has_package) continue;

		candidates.push_back(std::move(candidate));
	}
	if (candidates.empty()) return std::nullopt;

	std::ranges::stable_sort(candidates, [](const Candidate &a, const Candidate &b) { return a.published > b.published; });

	UpdateOffer offer;
	offer.tag = candidates.front().tag;
	offer.package = package;
	offer.version = identity.version;
	for (const Candidate &candidate : candidates) {
		for (std::string &change : ParseReleaseChanges(candidate.notes)) offer.changes.push_back(std::move(change));
	}
	return offer;
}

/**
 * Quote an argument for the command line of a Windows program, so that the program gets it back unchanged.
 * @param argument The argument.
 * @return The argument as it goes in the command line.
 */
std::string QuoteProgramArgument(std::string_view argument)
{
	if (!argument.empty() && argument.find_first_of(" \t\"") == std::string_view::npos) return std::string(argument);

	std::string result = "\"";
	size_t backslashes = 0;
	for (char c : argument) {
		if (c == '\\') {
			backslashes++;
			continue;
		}
		/* Backslashes only escape in front of a quote, and there each of them needs one itself. */
		if (c == '"') {
			result.append(backslashes * 2 + 1, '\\');
		} else {
			result.append(backslashes, '\\');
		}
		backslashes = 0;
		result += c;
	}
	result.append(backslashes * 2, '\\');
	result += '"';
	return result;
}

/** Arguments added to the command line of the updater program, for tests. */
static std::string _updater_test_arguments;

/**
 * Add arguments to the command line of the updater program, for tests: with them it can be pointed to another
 * server than the releases page and be kept from showing windows.
 * @param arguments The arguments as they go in the command line, empty for none.
 */
void SetUpdaterTestArguments(std::string_view arguments)
{
	_updater_test_arguments = arguments;
}

/**
 * Build the command line that makes the updater program install an update.
 * @param updater Path of the updater program to run.
 * @param install_dir Folder of the game, which gets the files of the update.
 * @param game Path of the game, started again after the update.
 * @param game_command_line Command line the game was started with; it is started again with the same one.
 * @param game_process Process of the running game; the updater waits for it to end.
 * @param language ISO code of the language of the game; the updater uses it when it knows the language.
 * @param offer The update to install.
 * @return The command line.
 */
std::string BuildUpdaterCommandLine(std::string_view updater, std::string_view install_dir, std::string_view game, std::string_view game_command_line, uint32_t game_process, std::string_view language, const UpdateOffer &offer)
{
	std::string command_line = fmt::format("{} --install-dir {} --version {} --tag {} --package {} --wait-pid {} --language {} --restart {} --restart-command-line {}",
			QuoteProgramArgument(updater), QuoteProgramArgument(install_dir), QuoteProgramArgument(offer.version),
			QuoteProgramArgument(offer.tag), QuoteProgramArgument(offer.package), game_process, QuoteProgramArgument(language), QuoteProgramArgument(game),
			QuoteProgramArgument(game_command_line));
	if (!_updater_test_arguments.empty()) {
		command_line += ' ';
		command_line += _updater_test_arguments;
	}
	return command_line;
}

/**
 * Get which build this is.
 */
const UpdateIdentity &GetUpdateIdentity()
{
	static const UpdateIdentity identity{
		_openttd_revision,
		_sjgrpp_build_tag,
		_sjgrpp_build_time,
#if defined(_WIN64)
		"win64",
#elif defined(_WIN32)
		"win32",
#else
		"",
#endif
	};
	return identity;
}

/** An update that was found while the player was not in the main menu, kept for when they are back there. */
static std::optional<UpdateOffer> _pending_update_offer;

/**
 * Offer the newest build of the own version in a list of releases to the player, unless they chose to skip it.
 * @param releases_json The list of releases as the GitHub API returns it.
 * @param identity The build that looks for an update.
 * @return The update that is offered, if there is one.
 */
std::optional<UpdateOffer> OfferUpdate(std::string_view releases_json, const UpdateIdentity &identity)
{
	auto offer = FindUpdate(releases_json, identity);
	if (!offer.has_value()) {
		Debug(net, 1, "Update: no newer build of {}", identity.version);
		return std::nullopt;
	}
	if (offer->tag == _settings_client.network.update_skip_build) {
		Debug(net, 1, "Update: newest build {} is skipped", offer->tag);
		return std::nullopt;
	}

	Debug(net, 1, "Update: build {} is available", offer->tag);
	if (_game_mode == GameMode::Menu) {
		ShowUpdateWindow(*offer);
	} else {
		_pending_update_offer = offer;
	}
	return offer;
}

/** Receives the list of releases. */
class UpdateCheckHandler : public HTTPCallback {
	std::string received; ///< The list as far as it was received.
	bool failed = false;  ///< Whether what was received is no use.

public:
	void OnFailure() override
	{
		Debug(net, 1, "Update: could not get the list of releases");
		this->received.clear();
	}

	void OnReceiveData(UniqueBuffer<char> data) override
	{
		if (data != nullptr) {
			if (this->received.size() + data.size() > UPDATE_MAX_RELEASES_SIZE) this->failed = true;
			if (!this->failed) this->received.append(data.get(), data.size());
			return;
		}

		if (!this->failed) OfferUpdate(this->received, GetUpdateIdentity());
		this->received.clear();
	}

	bool IsCancelled() const override
	{
		return false;
	}
};

/**
 * The main menu was opened: look for an update, once for every time the game is started.
 */
void CheckForUpdateInMainMenu()
{
	static UpdateCheckHandler handler;
	static bool checked = false;

	if (_network_dedicated) return;

	if (_pending_update_offer.has_value()) {
		ShowUpdateWindow(std::move(*_pending_update_offer));
		_pending_update_offer.reset();
		return;
	}

	if (checked || !GetUpdateIdentity().CanUpdate()) return;
	checked = true;

	Debug(net, 1, "Update: looking for a newer build of {} than {}", GetUpdateIdentity().version, GetUpdateIdentity().build);
	NetworkHTTPSocketHandler::Connect(UPDATE_RELEASES_URL, &handler);
}

/**
 * The player does not want this update: do not offer it again. A newer one will be offered.
 * @param offer The update.
 */
void SkipUpdate(const UpdateOffer &offer)
{
	_settings_client.network.update_skip_build = offer.tag;
	if (_save_config) SaveToConfig(STCF_PRIVATE);
}

/**
 * Close the game and let the updater program install an update and start the game again.
 * @param offer The update.
 */
void StartUpdate(const UpdateOffer &offer)
{
	std::string error;
	if (!StartUpdaterProgram(offer, error)) {
		Debug(net, 0, "Update: {}", error);
		ShowErrorMessage(GetEncodedString(STR_UPDATE_ERROR_START), GetEncodedString(STR_JUST_RAW_STRING, error), WarningLevel::Error);
		return;
	}
	_exit_game = true;
}

#if !defined(_WIN32)
bool StartUpdaterProgram(const UpdateOffer &, std::string &error)
{
	error = "Updates are only installed on Windows.";
	return false;
}
#endif /* !_WIN32 */
