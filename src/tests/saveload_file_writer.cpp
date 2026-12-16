/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file saveload_file_writer.cpp Test that the savegame file writer reports writes and closes the operating system refuses, and survives them. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../core/format.hpp"
#include "../sl/saveload_common_error.h"
#include "../sl/saveload_filter.h"
#include "../string_func.h"

#include "table/strings.h"

#include <cerrno>
#include <filesystem>
#include <random>

#if defined(_WIN32)
#	include <windows.h>
#else
#	include <signal.h>
#	include <sys/resource.h>
#endif

#include "../safeguards.h"

/**
 * Makes the operating system refuse every write to a file for as long as this object lives, like a full disk or a
 * drive that went away does. What is still in the buffer of the FILE can then not be written either, so closing the
 * file fails as well.
 */
class WritesRefused {
public:
#if defined(_WIN32)
	/** The errno value of a refused write: a lock violation. */
	static constexpr int EXPECTED_ERROR = EACCES;

	explicit WritesRefused(const std::string &filename)
	{
		/* A lock on the whole file, held through another handle, makes every write of the file's writer fail. */
		this->lock = CreateFileW(OTTD2FS(filename).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		REQUIRE(this->lock != INVALID_HANDLE_VALUE);
		OVERLAPPED whole_file{};
		REQUIRE(LockFileEx(this->lock, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &whole_file) != 0);
	}

	~WritesRefused()
	{
		CloseHandle(this->lock);
	}

private:
	HANDLE lock; ///< The handle holding the lock; closing it releases the lock.
#else
	/** The errno value of a refused write: the file would get larger than allowed. */
	static constexpr int EXPECTED_ERROR = EFBIG;

	explicit WritesRefused(const std::string &)
	{
		/* With a file size limit of zero every write to a file fails, once the signal sent for it is ignored. */
		this->old_handler = signal(SIGXFSZ, SIG_IGN);
		REQUIRE(getrlimit(RLIMIT_FSIZE, &this->old_limit) == 0);
		struct rlimit limit = this->old_limit;
		limit.rlim_cur = 0;
		REQUIRE(setrlimit(RLIMIT_FSIZE, &limit) == 0);
	}

	~WritesRefused()
	{
		setrlimit(RLIMIT_FSIZE, &this->old_limit);
		signal(SIGXFSZ, this->old_handler);
	}

private:
	struct rlimit old_limit;   ///< The file size limit to restore.
	void (*old_handler)(int);  ///< The handler of the file size signal to restore.
#endif
};

/** A savegame file writer on a new temporary file, as SaveOrLoad() makes one. */
struct TestSave {
	std::string temp_name;              ///< The name the file is written under.
	std::string target_name;            ///< The name the file gets once it is written completely.
	std::shared_ptr<SaveFilter> writer; ///< The writer under test.

	TestSave()
	{
		std::filesystem::path path = std::filesystem::temp_directory_path() / fmt::format("openttd_test_{:08x}.sav", std::random_device()());
		auto name = path.u8string();
		this->target_name.assign(name.begin(), name.end());
		this->temp_name = this->target_name + ".tmp-12345678";

		auto file = FileHandle::Open(this->temp_name, "wb");
		REQUIRE(file.has_value());
		this->writer = CreateFileWriter(std::move(*file), this->temp_name, this->target_name);
	}

	~TestSave()
	{
		this->writer.reset();
		std::error_code ec;
		std::filesystem::remove(Path(this->temp_name), ec);
		std::filesystem::remove(Path(this->target_name), ec);
	}

	static std::filesystem::path Path(const std::string &name) { return std::filesystem::path(std::u8string(name.begin(), name.end())); }

	bool TempFileExists() const { return std::filesystem::exists(Path(this->temp_name)); }
	bool TargetFileExists() const { return std::filesystem::exists(Path(this->target_name)); }
};

/**
 * Run something that has to make the file writer report an error.
 * Unit tests run on neither the main nor the game thread, so SlError() throws the error it is given.
 * @return The reported error, std::nullopt when none was reported.
 */
template <typename F>
static std::optional<ThreadSlErrorException> ReportedError(F &&func)
{
	try {
		func();
	} catch (const ThreadSlErrorException &e) {
		return e;
	}
	return std::nullopt;
}

/** A few bytes: they stay in the buffer of the FILE until it is flushed or closed. */
static const std::vector<uint8_t> SMALL_DATA(16, 0x55);
/** More than a FILE buffers: written to the operating system right away. */
static const std::vector<uint8_t> LARGE_DATA(1 << 20, 0xAA);

TEST_CASE("Savegame file writer - a written savegame gets its target name")
{
	TestSave save;
	save.writer->Write(SMALL_DATA.data(), SMALL_DATA.size());
	save.writer->Write(LARGE_DATA.data(), LARGE_DATA.size());
	CHECK(save.TempFileExists());
	CHECK_FALSE(save.TargetFileExists());

	save.writer->Finish();
	CHECK_FALSE(save.TempFileExists());
	REQUIRE(save.TargetFileExists());
	CHECK(std::filesystem::file_size(TestSave::Path(save.target_name)) == SMALL_DATA.size() + LARGE_DATA.size());

	save.writer.reset();
	CHECK(save.TargetFileExists());
}

TEST_CASE("Savegame file writer - a refused write is reported with the reason")
{
	TestSave save;
	save.writer->Write(SMALL_DATA.data(), SMALL_DATA.size());

	std::optional<ThreadSlErrorException> error;
	{
		WritesRefused refused(save.temp_name);
		error = ReportedError([&]() { save.writer->Write(LARGE_DATA.data(), LARGE_DATA.size()); });

		/* The game then drops the writer, as the catch block of SaveFileToDisk() does, while writes are still refused. */
		save.writer.reset();
	}

	REQUIRE(error.has_value());
	CHECK(error->string == STR_GAME_SAVELOAD_ERROR_FILE_NOT_WRITEABLE_REASON);
	CHECK(error->extra_msg == StrErrorDumper().Get(WritesRefused::EXPECTED_ERROR));
	CHECK_FALSE(save.TempFileExists());
	CHECK_FALSE(save.TargetFileExists());
}

TEST_CASE("Savegame file writer - a refused close is reported by Finish with the reason")
{
	TestSave save;
	save.writer->Write(SMALL_DATA.data(), SMALL_DATA.size());

	std::optional<ThreadSlErrorException> error;
	{
		WritesRefused refused(save.temp_name);
		error = ReportedError([&]() { save.writer->Finish(); });
	}

	REQUIRE(error.has_value());
	CHECK(error->string == STR_GAME_SAVELOAD_ERROR_FILE_NOT_WRITEABLE_REASON);
	CHECK(error->extra_msg == StrErrorDumper().Get(WritesRefused::EXPECTED_ERROR));
	CHECK_FALSE(save.TargetFileExists());

	save.writer.reset();
	CHECK_FALSE(save.TempFileExists());
}

TEST_CASE("Savegame file writer - a refused close while cleaning up after a failed save is survived")
{
	TestSave save;
	save.writer->Write(SMALL_DATA.data(), SMALL_DATA.size());

	{
		/* The file is still open, with data that cannot be written any more: closing it fails in the destructor.
		 * Reporting that from there ended the game (std::terminate), which would end this test run as well. */
		WritesRefused refused(save.temp_name);
		save.writer.reset();
	}

	CHECK_FALSE(save.TempFileExists());
	CHECK_FALSE(save.TargetFileExists());
}
