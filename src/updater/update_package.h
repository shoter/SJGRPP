/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file update_package.h What the updater program does with a downloaded release package: its checksum in the list of
 * the release, unpacking it, and reading which build it holds.
 *
 * Used by the updater program, which is built without the rest of the game, so this only needs the standard library
 * and zlib.
 */

#ifndef UPDATER_UPDATE_PACKAGE_H
#define UPDATER_UPDATE_PACKAGE_H

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

/** Name of the file in the game folder, and in every release package, that tells which build it is. */
inline constexpr std::string_view UPDATE_BUILD_INFO_FILE = "sjgrpp-build.txt";

/** Which build a game folder or a release package holds. */
struct UpdateBuildInfo {
	std::string version; ///< Version name, the same for builds which can play together ("sjgrpp-0.73.5").
	std::string build;   ///< Tag of the release the build is from ("build-20261219-3f15676cb"), empty for other builds.

	bool operator==(const UpdateBuildInfo &) const = default;
};

std::optional<UpdateBuildInfo> ParseUpdateBuildInfo(std::string_view text);
std::string FormatUpdateBuildInfo(const UpdateBuildInfo &info);

std::optional<std::string> FindSha256Sum(std::string_view sums, std::string_view filename);

std::optional<std::filesystem::path> SafeZipEntryPath(std::string_view name);

/**
 * Called while unpacking, with the uncompressed bytes written so far and their total.
 * @return false to stop unpacking.
 */
using UpdateProgressCallback = std::function<bool(uint64_t done, uint64_t total)>;

bool ExtractZipFile(const std::filesystem::path &zip, const std::filesystem::path &destination, std::string &error, const UpdateProgressCallback &progress = {});

std::optional<std::filesystem::path> FindUpdatePackageRoot(const std::filesystem::path &unpacked);

bool CheckUpdatePackage(const std::filesystem::path &root, const UpdateBuildInfo &expected, std::string &error);

#endif /* UPDATER_UPDATE_PACKAGE_H */
