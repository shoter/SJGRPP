/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file update_package.cpp Checking and unpacking a downloaded release package. */

#include "update_package.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

#include <zlib.h>

namespace {

/** Text of a path for a message, as UTF-8. */
std::string PathText(const std::filesystem::path &path)
{
	auto text = path.generic_u8string();
	return std::string(text.begin(), text.end());
}

std::string_view Trim(std::string_view text)
{
	const std::string_view spaces = " \t\r\n";
	size_t first = text.find_first_not_of(spaces);
	if (first == std::string_view::npos) return {};
	size_t last = text.find_last_not_of(spaces);
	return text.substr(first, last - first + 1);
}

/** Take the next line of text, without its line end. */
std::string_view NextLine(std::string_view &text)
{
	size_t end = text.find('\n');
	std::string_view line = text.substr(0, end);
	text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
	return line;
}

uint16_t ReadU16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t ReadU32(const uint8_t *p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }

constexpr uint32_t ZIP_END_SIGNATURE = 0x06054b50;     ///< End of central directory record.
constexpr uint32_t ZIP_CENTRAL_SIGNATURE = 0x02014b50; ///< File header in the central directory.
constexpr uint32_t ZIP_LOCAL_SIGNATURE = 0x04034b50;   ///< Header in front of the data of a file.
constexpr size_t ZIP_END_SIZE = 22;
constexpr size_t ZIP_CENTRAL_SIZE = 46;
constexpr size_t ZIP_LOCAL_SIZE = 30;
constexpr uint16_t ZIP_FLAG_ENCRYPTED = 1;
constexpr uint16_t ZIP_METHOD_STORED = 0;
constexpr uint16_t ZIP_METHOD_DEFLATED = 8;
constexpr size_t ZIP_BUFFER_SIZE = 64 * 1024;

/** A file or folder in a zip file. */
struct ZipEntry {
	std::filesystem::path path; ///< Where it goes, relative to the destination folder.
	bool is_directory;
	uint16_t method;
	uint32_t crc;
	uint32_t compressed_size;
	uint32_t size;
	uint32_t local_header;      ///< Position of the header in front of its data.
};

bool ReadAt(std::ifstream &file, uint64_t position, uint8_t *buffer, size_t length)
{
	file.clear();
	file.seekg(static_cast<std::streamoff>(position));
	file.read(reinterpret_cast<char *>(buffer), static_cast<std::streamsize>(length));
	return file.gcount() == static_cast<std::streamsize>(length);
}

bool ReadZipDirectory(std::ifstream &file, uint64_t file_size, std::vector<ZipEntry> &entries, std::string &error)
{
	/* The end record is the last thing in the file, followed only by a comment of at most 64K. */
	size_t tail_size = static_cast<size_t>(std::min<uint64_t>(file_size, ZIP_END_SIZE + 0xFFFF));
	std::vector<uint8_t> tail(tail_size);
	if (tail_size < ZIP_END_SIZE || !ReadAt(file, file_size - tail_size, tail.data(), tail_size)) {
		error = "not a zip file";
		return false;
	}
	size_t end = tail_size - ZIP_END_SIZE;
	while (ReadU32(&tail[end]) != ZIP_END_SIGNATURE) {
		if (end == 0) {
			error = "not a zip file";
			return false;
		}
		end--;
	}

	uint16_t count = ReadU16(&tail[end + 10]);
	uint32_t directory_size = ReadU32(&tail[end + 12]);
	uint32_t directory_start = ReadU32(&tail[end + 16]);
	if (count == 0xFFFF || directory_size == 0xFFFFFFFF || directory_start == 0xFFFFFFFF) {
		error = "zip64 files are not supported";
		return false;
	}
	if (static_cast<uint64_t>(directory_start) + directory_size > file_size) {
		error = "damaged zip file";
		return false;
	}

	std::vector<uint8_t> directory(directory_size);
	if (!ReadAt(file, directory_start, directory.data(), directory_size)) {
		error = "damaged zip file";
		return false;
	}

	size_t pos = 0;
	for (uint16_t i = 0; i < count; i++) {
		if (pos + ZIP_CENTRAL_SIZE > directory.size() || ReadU32(&directory[pos]) != ZIP_CENTRAL_SIGNATURE) {
			error = "damaged zip file";
			return false;
		}
		const uint8_t *header = &directory[pos];
		uint16_t flags = ReadU16(header + 8);
		size_t name_length = ReadU16(header + 28);
		size_t skip = static_cast<size_t>(ReadU16(header + 30)) + ReadU16(header + 32);
		if (pos + ZIP_CENTRAL_SIZE + name_length + skip > directory.size()) {
			error = "damaged zip file";
			return false;
		}
		std::string_view name(reinterpret_cast<const char *>(header) + ZIP_CENTRAL_SIZE, name_length);
		pos += ZIP_CENTRAL_SIZE + name_length + skip;

		ZipEntry entry{};
		entry.method = ReadU16(header + 10);
		entry.crc = ReadU32(header + 16);
		entry.compressed_size = ReadU32(header + 20);
		entry.size = ReadU32(header + 24);
		entry.local_header = ReadU32(header + 42);
		entry.is_directory = name.ends_with('/') || name.ends_with('\\');

		if ((flags & ZIP_FLAG_ENCRYPTED) != 0) {
			error = "encrypted zip files are not supported";
			return false;
		}
		if (entry.compressed_size == 0xFFFFFFFF || entry.size == 0xFFFFFFFF || entry.local_header == 0xFFFFFFFF) {
			error = "zip64 files are not supported";
			return false;
		}
		if (!entry.is_directory && entry.method != ZIP_METHOD_STORED && entry.method != ZIP_METHOD_DEFLATED) {
			error = "zip file uses an unsupported compression: " + std::string(name);
			return false;
		}
		auto path = SafeZipEntryPath(name);
		if (!path.has_value()) {
			error = "zip file has an unsafe file name: " + std::string(name);
			return false;
		}
		entry.path = std::move(*path);
		entries.push_back(std::move(entry));
	}
	return true;
}

/** Unpack one file of a zip file. */
bool ExtractZipEntry(std::ifstream &file, const ZipEntry &entry, const std::filesystem::path &target, std::string &error, const std::function<bool(size_t)> &written)
{
	const std::string name = PathText(entry.path);

	uint8_t header[ZIP_LOCAL_SIZE];
	if (!ReadAt(file, entry.local_header, header, sizeof(header)) || ReadU32(header) != ZIP_LOCAL_SIGNATURE) {
		error = "damaged zip file: " + name;
		return false;
	}
	/* The name and extra field in front of the data need not have the lengths the central directory gives. */
	uint64_t data_start = static_cast<uint64_t>(entry.local_header) + ZIP_LOCAL_SIZE + ReadU16(header + 26) + ReadU16(header + 28);
	file.clear();
	file.seekg(static_cast<std::streamoff>(data_start));

	std::ofstream out(target, std::ios::binary | std::ios::trunc);
	if (!out) {
		error = "cannot write " + PathText(target);
		return false;
	}

	std::vector<uint8_t> in_buffer(ZIP_BUFFER_SIZE);
	std::vector<uint8_t> out_buffer(ZIP_BUFFER_SIZE);
	uint64_t remaining = entry.compressed_size;
	uint64_t total_out = 0;
	uLong crc = crc32(0, nullptr, 0);

	auto write = [&](const uint8_t *data, size_t length) {
		if (length == 0) return true;
		total_out += length;
		if (total_out > entry.size) {
			error = "damaged zip file: " + name;
			return false;
		}
		crc = crc32(crc, data, static_cast<uInt>(length));
		out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(length));
		if (!out) {
			error = "cannot write " + PathText(target);
			return false;
		}
		if (!written(length)) {
			error = "cancelled";
			return false;
		}
		return true;
	};

	auto read = [&]() -> size_t {
		size_t length = static_cast<size_t>(std::min<uint64_t>(remaining, in_buffer.size()));
		file.read(reinterpret_cast<char *>(in_buffer.data()), static_cast<std::streamsize>(length));
		if (file.gcount() != static_cast<std::streamsize>(length)) return 0;
		remaining -= length;
		return length;
	};

	if (entry.method == ZIP_METHOD_STORED) {
		while (remaining > 0) {
			size_t length = read();
			if (length == 0) {
				error = "damaged zip file: " + name;
				return false;
			}
			if (!write(in_buffer.data(), length)) return false;
		}
	} else {
		z_stream stream{};
		if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
			error = "cannot unpack " + name;
			return false;
		}
		int result = Z_OK;
		bool ok = true;
		while (ok && result != Z_STREAM_END) {
			if (stream.avail_in == 0) {
				size_t length = read();
				if (length == 0) {
					ok = false;
					break;
				}
				stream.next_in = in_buffer.data();
				stream.avail_in = static_cast<uInt>(length);
			}
			stream.next_out = out_buffer.data();
			stream.avail_out = static_cast<uInt>(out_buffer.size());
			result = inflate(&stream, Z_NO_FLUSH);
			if (result != Z_OK && result != Z_STREAM_END) {
				ok = false;
				break;
			}
			if (!write(out_buffer.data(), out_buffer.size() - stream.avail_out)) {
				inflateEnd(&stream);
				return false;
			}
		}
		inflateEnd(&stream);
		if (!ok) {
			error = "damaged zip file: " + name;
			return false;
		}
	}

	out.close();
	if (!out) {
		error = "cannot write " + PathText(target);
		return false;
	}
	if (total_out != entry.size || static_cast<uint32_t>(crc) != entry.crc) {
		error = "damaged zip file: " + name;
		return false;
	}
	return true;
}

} /* namespace */

/**
 * Read the build info file of a game folder or release package: lines of "name=value".
 * @param text Contents of the file.
 * @return The build, or nothing when the text names no version.
 */
std::optional<UpdateBuildInfo> ParseUpdateBuildInfo(std::string_view text)
{
	UpdateBuildInfo info;
	while (!text.empty()) {
		std::string_view line = NextLine(text);
		size_t separator = line.find('=');
		if (separator == std::string_view::npos) continue;
		std::string_view name = Trim(line.substr(0, separator));
		std::string_view value = Trim(line.substr(separator + 1));
		if (name == "version") info.version = value;
		if (name == "build") info.build = value;
	}
	if (info.version.empty()) return std::nullopt;
	return info;
}

/**
 * Write the contents of a build info file.
 * @param info The build.
 * @return Text which #ParseUpdateBuildInfo reads back.
 */
std::string FormatUpdateBuildInfo(const UpdateBuildInfo &info)
{
	return "version=" + info.version + "\nbuild=" + info.build + "\n";
}

/**
 * Find the checksum of a file in the checksum list of a release, as "sha256sum" writes it:
 * a line "<64 hex digits>  <file name>" per file.
 * @param sums Contents of the list.
 * @param filename Name of the file.
 * @return The checksum in lower case, or nothing when the file is not in the list.
 */
std::optional<std::string> FindSha256Sum(std::string_view sums, std::string_view filename)
{
	constexpr size_t HASH_LENGTH = 64;
	while (!sums.empty()) {
		std::string_view line = Trim(NextLine(sums));
		if (line.size() <= HASH_LENGTH + 1) continue;

		std::string_view hash = line.substr(0, HASH_LENGTH);
		if (hash.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos) continue;
		if (line[HASH_LENGTH] != ' ' && line[HASH_LENGTH] != '\t') continue;

		std::string_view name = Trim(line.substr(HASH_LENGTH));
		if (name.starts_with('*')) name.remove_prefix(1); // Marks a file read in binary mode.
		if (name != filename) continue;

		std::string result(hash);
		for (char &c : result) {
			if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
		}
		return result;
	}
	return std::nullopt;
}

/**
 * Turn the name of a file in a zip file into a path under the folder it is unpacked to.
 * @param name Name in the zip file.
 * @return The relative path, or nothing for a name that would end up outside of the folder.
 */
std::optional<std::filesystem::path> SafeZipEntryPath(std::string_view name)
{
	std::filesystem::path result;
	size_t parts = 0;
	while (!name.empty()) {
		size_t end = name.find_first_of("/\\");
		std::string_view part = name.substr(0, end);
		bool last = end == std::string_view::npos;
		name.remove_prefix(last ? name.size() : end + 1);

		if (part.empty()) {
			/* A leading separator is an absolute path; a trailing one marks a folder. */
			if (parts == 0 || !name.empty()) return std::nullopt;
			continue;
		}
		if (part == "." || part == "..") return std::nullopt;
		/* Drive letters and alternate data streams. */
		if (part.find(':') != std::string_view::npos) return std::nullopt;
		if (part.find('\0') != std::string_view::npos) return std::nullopt;

		result /= std::filesystem::path(std::u8string(part.begin(), part.end()));
		parts++;
	}
	if (parts == 0) return std::nullopt;
	return result;
}

/**
 * Unpack a zip file. Files which are already there are replaced.
 * @param zip The zip file.
 * @param destination Folder to unpack into; it is created when needed.
 * @param[out] error What went wrong, when it did.
 * @param progress Called as the files are written.
 * @return Whether every file was unpacked and matches its checksum.
 */
bool ExtractZipFile(const std::filesystem::path &zip, const std::filesystem::path &destination, std::string &error, const UpdateProgressCallback &progress)
{
	std::error_code ec;
	uint64_t file_size = std::filesystem::file_size(zip, ec);
	std::ifstream file(zip, std::ios::binary);
	if (ec || !file) {
		error = "cannot read " + PathText(zip);
		return false;
	}

	std::vector<ZipEntry> entries;
	if (!ReadZipDirectory(file, file_size, entries, error)) return false;

	uint64_t total = 0;
	for (const ZipEntry &entry : entries) total += entry.size;
	uint64_t done = 0;
	auto written = [&](size_t length) {
		done += length;
		return !progress || progress(done, total);
	};

	for (const ZipEntry &entry : entries) {
		std::filesystem::path target = destination / entry.path;
		std::filesystem::create_directories(entry.is_directory ? target : target.parent_path(), ec);
		if (ec) {
			error = "cannot create folder for " + PathText(target);
			return false;
		}
		if (entry.is_directory) continue;
		if (!ExtractZipEntry(file, entry, target, error, written)) return false;
	}
	return true;
}

/**
 * Find the game folder in an unpacked release package. Release packages hold one folder with the game in it.
 * @param unpacked Folder the package was unpacked to.
 * @return The folder with the build info file, or nothing when there is none.
 */
std::optional<std::filesystem::path> FindUpdatePackageRoot(const std::filesystem::path &unpacked)
{
	const std::filesystem::path info_name(std::u8string(UPDATE_BUILD_INFO_FILE.begin(), UPDATE_BUILD_INFO_FILE.end()));
	std::error_code ec;
	if (std::filesystem::is_regular_file(unpacked / info_name, ec)) return unpacked;

	std::optional<std::filesystem::path> root;
	for (const auto &item : std::filesystem::directory_iterator(unpacked, ec)) {
		if (!item.is_directory(ec)) continue;
		if (!std::filesystem::is_regular_file(item.path() / info_name, ec)) continue;
		if (root.has_value()) return std::nullopt; // Which of the two would it be?
		root = item.path();
	}
	return root;
}

/**
 * Check that an unpacked release package holds the build that was asked for.
 * @param root The game folder of the package, see #FindUpdatePackageRoot.
 * @param expected Version and build that were asked for.
 * @param[out] error What is wrong with the package, when something is.
 * @return Whether the package is that build.
 */
bool CheckUpdatePackage(const std::filesystem::path &root, const UpdateBuildInfo &expected, std::string &error)
{
	const std::filesystem::path info_name(std::u8string(UPDATE_BUILD_INFO_FILE.begin(), UPDATE_BUILD_INFO_FILE.end()));
	std::ifstream file(root / info_name, std::ios::binary);
	std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	auto info = ParseUpdateBuildInfo(text);
	if (!file || !info.has_value()) {
		error = "the downloaded package does not say which version it is";
		return false;
	}
	if (info->version != expected.version) {
		error = "the downloaded package is version " + info->version + ", not " + expected.version;
		return false;
	}
	if (info->build != expected.build) {
		error = "the downloaded package is build " + info->build + ", not " + expected.build;
		return false;
	}
	return true;
}
