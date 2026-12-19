/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file update_package.cpp Test what the updater program does with a downloaded release package. */

#include "../stdafx.h"

#ifdef WITH_ZLIB

#include "../3rdparty/catch2/catch.hpp"

#include "../core/format.hpp"

#include "../updater/update_package.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <zlib.h>

#include "../safeguards.h"

namespace {

/** A file to put in a test zip file. */
struct TestZipFile {
	std::string name;
	std::string content;
	bool deflate = true;
};

void Put16(std::string &out, uint16_t value)
{
	out += static_cast<char>(value & 0xFF);
	out += static_cast<char>(value >> 8);
}

void Put32(std::string &out, uint32_t value)
{
	Put16(out, static_cast<uint16_t>(value & 0xFFFF));
	Put16(out, static_cast<uint16_t>(value >> 16));
}

std::string Deflate(const std::string &content)
{
	z_stream stream{};
	REQUIRE(deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK);
	std::string out(deflateBound(&stream, static_cast<uLong>(content.size())), '\0');
	stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(content.data()));
	stream.avail_in = static_cast<uInt>(content.size());
	stream.next_out = reinterpret_cast<Bytef *>(out.data());
	stream.avail_out = static_cast<uInt>(out.size());
	REQUIRE(deflate(&stream, Z_FINISH) == Z_STREAM_END);
	out.resize(stream.total_out);
	deflateEnd(&stream);
	return out;
}

/** Make a zip file as the zip program does: a header and the data of every file, then the central directory. */
std::string MakeZip(const std::vector<TestZipFile> &files, std::string_view comment = {})
{
	std::string out;
	std::string directory;
	for (const TestZipFile &file : files) {
		const bool is_directory = file.name.ends_with('/');
		const bool deflate = file.deflate && !is_directory;
		const std::string data = deflate ? Deflate(file.content) : file.content;
		const uint32_t crc = static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef *>(file.content.data()), static_cast<uInt>(file.content.size())));
		const uint32_t offset = static_cast<uint32_t>(out.size());
		/* An extra field of another length than in the directory, as zip writes them. */
		const std::string local_extra = "UT\x05\x00\x03" "abcd" "ux\x0b\x00\x01\x04" "abcd" "\x04" "abcd";

		auto common = [&](std::string &to) {
			Put16(to, 20);                  // Version needed.
			Put16(to, 0);                   // Flags.
			Put16(to, deflate ? 8 : 0);     // Method.
			Put16(to, 0);                   // Time.
			Put16(to, 0x21);                // Date.
			Put32(to, crc);
			Put32(to, static_cast<uint32_t>(data.size()));
			Put32(to, static_cast<uint32_t>(file.content.size()));
			Put16(to, static_cast<uint16_t>(file.name.size()));
		};

		Put32(out, 0x04034b50);
		common(out);
		Put16(out, static_cast<uint16_t>(local_extra.size()));
		out += file.name;
		out += local_extra;
		out += data;

		Put32(directory, 0x02014b50);
		Put16(directory, 0x031E);           // Made by zip on Unix.
		common(directory);
		Put16(directory, 0);                // Extra field length.
		Put16(directory, 0);                // Comment length.
		Put16(directory, 0);                // Disk.
		Put16(directory, 0);                // Internal attributes.
		Put32(directory, is_directory ? 0x41ED0010 : 0x81A40000);
		Put32(directory, offset);
		directory += file.name;
	}

	const uint32_t directory_offset = static_cast<uint32_t>(out.size());
	out += directory;
	Put32(out, 0x06054b50);
	Put16(out, 0);
	Put16(out, 0);
	Put16(out, static_cast<uint16_t>(files.size()));
	Put16(out, static_cast<uint16_t>(files.size()));
	Put32(out, static_cast<uint32_t>(directory.size()));
	Put32(out, directory_offset);
	Put16(out, static_cast<uint16_t>(comment.size()));
	out += comment;
	return out;
}

/** A folder for the files of a test, removed afterwards. */
struct TestFolder {
	std::filesystem::path path;

	TestFolder()
	{
		static int counter = 0;
		this->path = std::filesystem::temp_directory_path() / fmt::format("sjgrpp-update-test-{}-{}", std::chrono::steady_clock::now().time_since_epoch().count(), counter++);
		std::filesystem::remove_all(this->path);
		std::filesystem::create_directories(this->path);
	}

	~TestFolder()
	{
		std::error_code ec;
		std::filesystem::remove_all(this->path, ec);
	}

	std::filesystem::path Write(std::string_view name, std::string_view content) const
	{
		std::filesystem::path file = this->path / std::string(name);
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << content;
		return file;
	}
};

std::string ReadFile(const std::filesystem::path &file)
{
	std::ifstream in(file, std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string LongContent()
{
	std::string content;
	for (int i = 0; i < 40000; i++) content += fmt::format("line {} of a file that is larger than the buffers\n", i * 7919 % 10007);
	return content;
}

const std::string HASH_A = "154c1a0b7d0e2c63c4cf5c5f3b1c8a4a2f9d6f3e8f0f6c0d1e2f3a4b5c6d7e8f";
const std::string HASH_B = "0000000000000000000000000000000000000000000000000000000000000001";

} /* namespace */

TEST_CASE("UpdateBuildInfo - written and read back")
{
	UpdateBuildInfo info{"sjgrpp-0.73.5", "build-20261219-3f15676cb"};
	CHECK(FormatUpdateBuildInfo(info) == "version=sjgrpp-0.73.5\nbuild=build-20261219-3f15676cb\n");
	CHECK(ParseUpdateBuildInfo(FormatUpdateBuildInfo(info)) == info);
}

TEST_CASE("UpdateBuildInfo - Windows line ends, spaces and unknown lines")
{
	auto info = ParseUpdateBuildInfo("# comment\r\nbuild = build-1 \r\nother=x\r\n version=sjgrpp-0.73.5\r\n");
	REQUIRE(info.has_value());
	CHECK(info->version == "sjgrpp-0.73.5");
	CHECK(info->build == "build-1");
}

TEST_CASE("UpdateBuildInfo - a build that is not from the releases page has no build tag")
{
	auto info = ParseUpdateBuildInfo("version=sjgrpp-0.73.5\nbuild=\n");
	REQUIRE(info.has_value());
	CHECK(info->build.empty());
}

TEST_CASE("UpdateBuildInfo - text without a version is no build info")
{
	CHECK_FALSE(ParseUpdateBuildInfo("").has_value());
	CHECK_FALSE(ParseUpdateBuildInfo("build=build-1\n").has_value());
	CHECK_FALSE(ParseUpdateBuildInfo("version=\n").has_value());
}

TEST_CASE("FindSha256Sum - the checksum of a file in the list of a release")
{
	const std::string sums = HASH_A + "  openttd-sjgrpp-0.73.5-windows-win32.zip\n" + HASH_B + "  openttd-sjgrpp-0.73.5-windows-win64.zip\n";
	CHECK(FindSha256Sum(sums, "openttd-sjgrpp-0.73.5-windows-win32.zip") == HASH_A);
	CHECK(FindSha256Sum(sums, "openttd-sjgrpp-0.73.5-windows-win64.zip") == HASH_B);
}

TEST_CASE("FindSha256Sum - a file that is not in the list has no checksum")
{
	const std::string sums = HASH_A + "  openttd-sjgrpp-0.73.5-windows-win64.zip\n";
	CHECK_FALSE(FindSha256Sum(sums, "openttd-sjgrpp-0.73.5-windows-win32.zip").has_value());
	/* Not the file whose name ends or starts the same. */
	CHECK_FALSE(FindSha256Sum(sums, "windows-win64.zip").has_value());
	CHECK_FALSE(FindSha256Sum(sums, "openttd-sjgrpp-0.73.5-windows-win64.zip.sig").has_value());
	CHECK_FALSE(FindSha256Sum("", "a.zip").has_value());
}

TEST_CASE("FindSha256Sum - binary mode marks, Windows line ends and upper case digits")
{
	CHECK(FindSha256Sum("ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef0123456789 *a.zip\r\n", "a.zip")
			== "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");
}

TEST_CASE("FindSha256Sum - lines that are not a checksum are passed over")
{
	CHECK_FALSE(FindSha256Sum("<html>not found</html>\n", "a.zip").has_value());
	CHECK_FALSE(FindSha256Sum("abcdef  a.zip\n", "a.zip").has_value());
	CHECK_FALSE(FindSha256Sum(std::string(64, 'g') + "  a.zip\n", "a.zip").has_value());
	CHECK_FALSE(FindSha256Sum(HASH_A + "a.zip\n", "a.zip").has_value());
}

TEST_CASE("SafeZipEntryPath - names of files and folders in a package")
{
	CHECK(SafeZipEntryPath("openttd/openttd.exe") == std::filesystem::path("openttd") / "openttd.exe");
	CHECK(SafeZipEntryPath("openttd/lang/") == std::filesystem::path("openttd") / "lang");
	CHECK(SafeZipEntryPath("openttd\\lang\\english.lng") == std::filesystem::path("openttd") / "lang" / "english.lng");
	CHECK(SafeZipEntryPath("readme..txt") == std::filesystem::path("readme..txt"));
}

TEST_CASE("SafeZipEntryPath - names that would end up outside of the folder are refused")
{
	CHECK_FALSE(SafeZipEntryPath("../evil.exe").has_value());
	CHECK_FALSE(SafeZipEntryPath("openttd/../../evil.exe").has_value());
	CHECK_FALSE(SafeZipEntryPath("openttd\\..\\..\\evil.exe").has_value());
	CHECK_FALSE(SafeZipEntryPath("/etc/passwd").has_value());
	CHECK_FALSE(SafeZipEntryPath("\\Windows\\evil.exe").has_value());
	CHECK_FALSE(SafeZipEntryPath("C:/Windows/evil.exe").has_value());
	CHECK_FALSE(SafeZipEntryPath("openttd/file.txt:stream").has_value());
	CHECK_FALSE(SafeZipEntryPath("openttd//file.txt").has_value());
	CHECK_FALSE(SafeZipEntryPath("./file.txt").has_value());
	CHECK_FALSE(SafeZipEntryPath("").has_value());
	CHECK_FALSE(SafeZipEntryPath("/").has_value());
}

TEST_CASE("ExtractZipFile - compressed and stored files, folders and empty files")
{
	TestFolder folder;
	const std::string long_content = LongContent();
	const std::filesystem::path zip = folder.Write("package.zip", MakeZip({
		{"game/", ""},
		{"game/openttd.exe", long_content},
		{"game/lang/english.lng", "stored as it is", false},
		{"game/empty.txt", ""},
		{"game/stored_empty.txt", "", false},
		{"game/baseset/", ""},
	}));

	std::string error;
	uint64_t last_done = 0;
	uint64_t last_total = 0;
	REQUIRE(ExtractZipFile(zip, folder.path / "out", error, [&](uint64_t done, uint64_t total) {
		CHECK(done >= last_done);
		last_done = done;
		last_total = total;
		return true;
	}));
	CHECK(error.empty());

	CHECK(ReadFile(folder.path / "out" / "game" / "openttd.exe") == long_content);
	CHECK(ReadFile(folder.path / "out" / "game" / "lang" / "english.lng") == "stored as it is");
	CHECK(std::filesystem::is_regular_file(folder.path / "out" / "game" / "empty.txt"));
	CHECK(std::filesystem::file_size(folder.path / "out" / "game" / "empty.txt") == 0);
	CHECK(std::filesystem::is_regular_file(folder.path / "out" / "game" / "stored_empty.txt"));
	CHECK(std::filesystem::is_directory(folder.path / "out" / "game" / "baseset"));

	/* The progress ends at the size of all files. */
	CHECK(last_total == long_content.size() + 15);
	CHECK(last_done == last_total);
}

TEST_CASE("ExtractZipFile - files that are already there are replaced")
{
	TestFolder folder;
	folder.Write("out/game/openttd.exe", "the old game, which is longer than the new one");
	folder.Write("out/game/openttd.cfg", "settings of the player");
	const std::filesystem::path zip = folder.Write("package.zip", MakeZip({{"game/openttd.exe", "the new game"}}));

	std::string error;
	REQUIRE(ExtractZipFile(zip, folder.path / "out", error));
	CHECK(ReadFile(folder.path / "out" / "game" / "openttd.exe") == "the new game");
	CHECK(ReadFile(folder.path / "out" / "game" / "openttd.cfg") == "settings of the player");
}

TEST_CASE("ExtractZipFile - a zip file with a comment at its end")
{
	TestFolder folder;
	const std::filesystem::path zip = folder.Write("package.zip", MakeZip({{"a.txt", "content"}}, "a comment after the directory"));

	std::string error;
	REQUIRE(ExtractZipFile(zip, folder.path / "out", error));
	CHECK(ReadFile(folder.path / "out" / "a.txt") == "content");
}

TEST_CASE("ExtractZipFile - a file whose data was changed is refused")
{
	TestFolder folder;
	std::string data = MakeZip({{"a.txt", "content that is stored as it is", false}});
	data[data.find("content")] = 'C';
	const std::filesystem::path zip = folder.Write("package.zip", data);

	std::string error;
	CHECK_FALSE(ExtractZipFile(zip, folder.path / "out", error));
	CHECK(error == "damaged zip file: a.txt");
}

TEST_CASE("ExtractZipFile - a compressed file that was cut short or changed is refused")
{
	TestFolder folder;
	const std::string content = LongContent();
	const std::string good = MakeZip({{"a.txt", content}});

	std::string changed = good;
	for (size_t i = 200; i < 260; i++) changed[i] = static_cast<char>(changed[i] ^ 0x5A);
	std::string error;
	CHECK_FALSE(ExtractZipFile(folder.Write("changed.zip", changed), folder.path / "out1", error));
	CHECK(error == "damaged zip file: a.txt");

	/* Half of a download: the directory at the end is missing. */
	error.clear();
	CHECK_FALSE(ExtractZipFile(folder.Write("half.zip", good.substr(0, good.size() / 2)), folder.path / "out2", error));
	CHECK(error == "not a zip file");
}

TEST_CASE("ExtractZipFile - what is not a zip file is refused")
{
	TestFolder folder;
	std::string error;
	CHECK_FALSE(ExtractZipFile(folder.Write("page.zip", "<html>Not Found</html>"), folder.path / "out", error));
	CHECK(error == "not a zip file");

	error.clear();
	CHECK_FALSE(ExtractZipFile(folder.Write("empty.zip", ""), folder.path / "out", error));
	CHECK(error == "not a zip file");

	error.clear();
	CHECK_FALSE(ExtractZipFile(folder.path / "missing.zip", folder.path / "out", error));
	CHECK(error.starts_with("cannot read "));
}

TEST_CASE("ExtractZipFile - a file name that leaves the folder is refused, and nothing is unpacked")
{
	TestFolder folder;
	const std::filesystem::path zip = folder.Write("package.zip", MakeZip({{"game/a.txt", "fine"}, {"../evil.txt", "not fine"}}));

	std::string error;
	CHECK_FALSE(ExtractZipFile(zip, folder.path / "out" / "deep", error));
	CHECK(error == "zip file has an unsafe file name: ../evil.txt");
	CHECK_FALSE(std::filesystem::exists(folder.path / "out" / "evil.txt"));
	CHECK_FALSE(std::filesystem::exists(folder.path / "out" / "deep" / "game" / "a.txt"));
}

TEST_CASE("ExtractZipFile - unpacking stops when the progress callback says so")
{
	TestFolder folder;
	const std::filesystem::path zip = folder.Write("package.zip", MakeZip({{"a.txt", LongContent()}, {"b.txt", "second"}}));

	std::string error;
	CHECK_FALSE(ExtractZipFile(zip, folder.path / "out", error, [](uint64_t, uint64_t) { return false; }));
	CHECK(error == "cancelled");
	CHECK_FALSE(std::filesystem::exists(folder.path / "out" / "b.txt"));
}

TEST_CASE("FindUpdatePackageRoot - the folder of the package with the build info")
{
	TestFolder folder;
	CHECK_FALSE(FindUpdatePackageRoot(folder.path).has_value());

	folder.Write("openttd-sjgrpp-0.73.5-windows-win64/sjgrpp-build.txt", "version=sjgrpp-0.73.5\n");
	folder.Write("other/readme.txt", "no build info here");
	CHECK(FindUpdatePackageRoot(folder.path) == folder.path / "openttd-sjgrpp-0.73.5-windows-win64");

	/* Two games in one package: which one would be installed? */
	folder.Write("second/sjgrpp-build.txt", "version=sjgrpp-0.73.5\n");
	CHECK_FALSE(FindUpdatePackageRoot(folder.path).has_value());

	/* A package without a folder around the game. */
	folder.Write("sjgrpp-build.txt", "version=sjgrpp-0.73.5\n");
	CHECK(FindUpdatePackageRoot(folder.path) == folder.path);
}

TEST_CASE("CheckUpdatePackage - only the version and build that were asked for pass")
{
	TestFolder folder;
	const UpdateBuildInfo expected{"sjgrpp-0.73.5", "build-20261219-3f15676cb"};
	std::string error;

	CHECK_FALSE(CheckUpdatePackage(folder.path, expected, error));
	CHECK(error == "the downloaded package does not say which version it is");

	folder.Write("sjgrpp-build.txt", FormatUpdateBuildInfo(expected));
	error.clear();
	CHECK(CheckUpdatePackage(folder.path, expected, error));
	CHECK(error.empty());

	folder.Write("sjgrpp-build.txt", FormatUpdateBuildInfo({"sjgrpp-0.74.0", "build-20261219-3f15676cb"}));
	CHECK_FALSE(CheckUpdatePackage(folder.path, expected, error));
	CHECK(error == "the downloaded package is version sjgrpp-0.74.0, not sjgrpp-0.73.5");

	folder.Write("sjgrpp-build.txt", FormatUpdateBuildInfo({"sjgrpp-0.73.5", "build-20261218-c51ef1131"}));
	CHECK_FALSE(CheckUpdatePackage(folder.path, expected, error));
	CHECK(error == "the downloaded package is build build-20261218-c51ef1131, not build-20261219-3f15676cb");

	folder.Write("sjgrpp-build.txt", "nothing useful");
	CHECK_FALSE(CheckUpdatePackage(folder.path, expected, error));
	CHECK(error == "the downloaded package does not say which version it is");
}

#endif /* WITH_ZLIB */
