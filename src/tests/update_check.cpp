/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file update_check.cpp Test which build of the releases page is offered as an update, and with which changes. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../core/format.hpp"
#include "../3rdparty/nlohmann/json.hpp"

#include "../update_check.h"

#include "../safeguards.h"

namespace {

const UpdateIdentity OWN{"sjgrpp-0.73.5", "build-20261210-aaaaaaaaa", "2026-12-10T12:00:00Z", "win64"};

/** A release as the GitHub API lists it. */
nlohmann::json Release(std::string_view tag, std::string_view published, std::string_view version, std::vector<std::string> changes, bool windows = true)
{
	std::string notes = "Version: `x`\n\n";
	if (!changes.empty()) {
		notes += "## What's new\n\n";
		for (const std::string &change : changes) notes += "- " + change + "\n";
		notes += "\n";
	}
	notes += "## Changes since build-x\n\n- Feature: a commit subject (#1) (abcdef0123)\n";

	nlohmann::json assets = nlohmann::json::array();
	assets.push_back({{"name", fmt::format("openttd-{}-linux-generic-amd64.tar.xz", version)}});
	if (windows) {
		assets.push_back({{"name", fmt::format("openttd-{}-windows-win32.zip", version)}});
		assets.push_back({{"name", fmt::format("openttd-{}-windows-win64.zip", version)}});
	}
	assets.push_back({{"name", "SHA256SUMS"}});

	return {{"tag_name", tag}, {"published_at", published}, {"draft", false}, {"prerelease", false}, {"body", notes}, {"assets", assets}};
}

std::string List(std::initializer_list<nlohmann::json> releases)
{
	return nlohmann::json(releases).dump();
}

const nlohmann::json OWN_RELEASE = Release("build-20261210-aaaaaaaaa", "2026-12-10T12:30:00Z", "sjgrpp-0.73.5", {"The own build."});

} /* namespace */

TEST_CASE("ParseReleaseChanges - the list under the What's new heading")
{
	CHECK(ParseReleaseChanges("Version: `x`\n\n## What's new\n\n- First change.\n- Second change.\n\n## Changes since build-x\n\n- A commit (#1)\n")
			== std::vector<std::string>{"First change.", "Second change."});
}

TEST_CASE("ParseReleaseChanges - notes with Windows line ends and other list marks")
{
	CHECK(ParseReleaseChanges("## What's new\r\n\r\n* First change.  \r\n-   Second change.\r\n")
			== std::vector<std::string>{"First change.", "Second change."});
}

TEST_CASE("ParseReleaseChanges - releases from before the heading existed have no changes")
{
	CHECK(ParseReleaseChanges("Version: `x`\n\n## Changes since build-x\n\n- Feature: something (#40) (ef0793b6e1)\n").empty());
	CHECK(ParseReleaseChanges("").empty());
}

TEST_CASE("ParseReleaseChanges - only list items count, and only those of that heading")
{
	CHECK(ParseReleaseChanges("- Before.\n## What's new\nSome text.\n- The change.\n-\n### Details\n- Not this.\n## What's new\n- Again.\n")
			== std::vector<std::string>{"The change.", "Again."});
}

TEST_CASE("FindUpdate - the newest build of the same version is offered")
{
	auto offer = FindUpdate(List({
		Release("build-20261212-ccccccccc", "2026-12-12T10:00:00Z", "sjgrpp-0.73.5", {"Third."}),
		Release("build-20261211-bbbbbbbbb", "2026-12-11T10:00:00Z", "sjgrpp-0.73.5", {"Second."}),
		OWN_RELEASE,
	}), OWN);
	REQUIRE(offer.has_value());
	CHECK(offer->tag == "build-20261212-ccccccccc");
	CHECK(offer->package == "openttd-sjgrpp-0.73.5-windows-win64.zip");
	CHECK(offer->version == "sjgrpp-0.73.5");
}

TEST_CASE("FindUpdate - the changes of every build in between are listed, newest first")
{
	auto offer = FindUpdate(List({
		Release("build-20261211-bbbbbbbbb", "2026-12-11T10:00:00Z", "sjgrpp-0.73.5", {"Second."}),
		Release("build-20261213-ddddddddd", "2026-12-13T10:00:00Z", "sjgrpp-0.73.5", {"Fourth.", "Also fourth."}),
		OWN_RELEASE,
		Release("build-20261212-ccccccccc", "2026-12-12T10:00:00Z", "sjgrpp-0.73.5", {}),
		Release("build-20261209-999999999", "2026-12-09T10:00:00Z", "sjgrpp-0.73.5", {"Older than the own build."}),
	}), OWN);
	REQUIRE(offer.has_value());
	CHECK(offer->tag == "build-20261213-ddddddddd");
	CHECK(offer->changes == std::vector<std::string>{"Fourth.", "Also fourth.", "Second."});
}

TEST_CASE("FindUpdate - nothing is offered when the own build is the newest")
{
	CHECK_FALSE(FindUpdate(List({
		OWN_RELEASE,
		Release("build-20261209-999999999", "2026-12-09T10:00:00Z", "sjgrpp-0.73.5", {"Older."}),
	}), OWN).has_value());
	CHECK_FALSE(FindUpdate("[]", OWN).has_value());
}

TEST_CASE("FindUpdate - a newer version is never offered")
{
	CHECK_FALSE(FindUpdate(List({
		Release("build-20261220-eeeeeeeee", "2026-12-20T10:00:00Z", "sjgrpp-0.74.0", {"A new version."}),
		OWN_RELEASE,
	}), OWN).has_value());
}

TEST_CASE("FindUpdate - builds of a newer version are passed over for the newest build of the own version")
{
	auto offer = FindUpdate(List({
		Release("build-20261220-eeeeeeeee", "2026-12-20T10:00:00Z", "sjgrpp-0.74.0", {"A new version."}),
		Release("build-20261212-ccccccccc", "2026-12-12T10:00:00Z", "sjgrpp-0.73.5", {"Third."}),
		Release("build-20261211-bbbbbbbbb", "2026-12-11T10:00:00Z", "sjgrpp-0.73.5", {"Second."}),
		OWN_RELEASE,
	}), OWN);
	REQUIRE(offer.has_value());
	CHECK(offer->tag == "build-20261212-ccccccccc");
	CHECK(offer->changes == std::vector<std::string>{"Third.", "Second."});
}

TEST_CASE("FindUpdate - a version whose name only starts like the own one is another version")
{
	CHECK_FALSE(FindUpdate(List({
		Release("build-20261220-eeeeeeeee", "2026-12-20T10:00:00Z", "sjgrpp-0.73.50", {"x"}),
		Release("build-20261221-fffffffff", "2026-12-21T10:00:00Z", "sjgrpp-0.73.5-Habcdef01", {"x"}),
	}), OWN).has_value());
}

TEST_CASE("FindUpdate - the own release is not an update, however late it was published")
{
	CHECK_FALSE(FindUpdate(List({
		Release("build-20261210-aaaaaaaaa", "2026-12-10T12:30:00Z", "sjgrpp-0.73.5", {"The own build."}),
	}), OWN).has_value());
}

TEST_CASE("FindUpdate - a build is found when the own release is not in the list")
{
	auto offer = FindUpdate(List({
		Release("build-20261212-ccccccccc", "2026-12-12T10:00:00Z", "sjgrpp-0.73.5", {"Third."}),
		Release("build-20261209-999999999", "2026-12-09T10:00:00Z", "sjgrpp-0.73.5", {"Older than the own build."}),
	}), OWN);
	REQUIRE(offer.has_value());
	CHECK(offer->tag == "build-20261212-ccccccccc");
	CHECK(offer->changes == std::vector<std::string>{"Third."});
}

TEST_CASE("FindUpdate - releases without a package for the platform, drafts and prereleases are passed over")
{
	nlohmann::json draft = Release("build-20261215-111111111", "2026-12-15T10:00:00Z", "sjgrpp-0.73.5", {"Draft."});
	draft["draft"] = true;
	nlohmann::json prerelease = Release("build-20261214-222222222", "2026-12-14T10:00:00Z", "sjgrpp-0.73.5", {"Prerelease."});
	prerelease["prerelease"] = true;

	auto offer = FindUpdate(List({
		draft,
		prerelease,
		Release("build-20261213-ddddddddd", "2026-12-13T10:00:00Z", "sjgrpp-0.73.5", {"Linux only."}, false),
		Release("build-20261211-bbbbbbbbb", "2026-12-11T10:00:00Z", "sjgrpp-0.73.5", {"Second."}),
	}), OWN);
	REQUIRE(offer.has_value());
	CHECK(offer->tag == "build-20261211-bbbbbbbbb");
	CHECK(offer->changes == std::vector<std::string>{"Second."});
}

TEST_CASE("FindUpdate - the package is the one of the own platform")
{
	UpdateIdentity win32 = OWN;
	win32.platform = "win32";
	auto offer = FindUpdate(List({Release("build-20261211-bbbbbbbbb", "2026-12-11T10:00:00Z", "sjgrpp-0.73.5", {"Second."})}), win32);
	REQUIRE(offer.has_value());
	CHECK(offer->package == "openttd-sjgrpp-0.73.5-windows-win32.zip");
}

TEST_CASE("FindUpdate - builds that are not from the releases page, and other platforms, get no updates")
{
	const std::string releases = List({Release("build-20261211-bbbbbbbbb", "2026-12-11T10:00:00Z", "sjgrpp-0.73.5", {"Second."})});

	UpdateIdentity local = OWN;
	local.build.clear();
	local.build_time.clear();
	CHECK_FALSE(local.CanUpdate());
	CHECK_FALSE(FindUpdate(releases, local).has_value());

	UpdateIdentity other_platform = OWN;
	other_platform.platform.clear();
	CHECK_FALSE(other_platform.CanUpdate());
	CHECK_FALSE(FindUpdate(releases, other_platform).has_value());

	CHECK(OWN.CanUpdate());
}

TEST_CASE("FindUpdate - what is not a list of releases offers nothing")
{
	CHECK_FALSE(FindUpdate("", OWN).has_value());
	CHECK_FALSE(FindUpdate("<html>rate limited</html>", OWN).has_value());
	CHECK_FALSE(FindUpdate(R"({"message": "API rate limit exceeded"})", OWN).has_value());
	CHECK_FALSE(FindUpdate(R"([1, "x", {"tag_name": 5}, {"tag_name": "t", "published_at": "2027-01-01T00:00:00Z", "assets": "none"}])", OWN).has_value());
}

TEST_CASE("QuoteProgramArgument - arguments come back unchanged from a Windows command line")
{
	CHECK(QuoteProgramArgument("plain") == "plain");
	CHECK(QuoteProgramArgument("C:\\Games\\sjgrpp") == "C:\\Games\\sjgrpp");
	CHECK(QuoteProgramArgument("") == "\"\"");
	CHECK(QuoteProgramArgument("C:\\My Games\\sjgrpp") == "\"C:\\My Games\\sjgrpp\"");
	/* A backslash in front of the closing quote would escape it. */
	CHECK(QuoteProgramArgument("C:\\My Games\\") == "\"C:\\My Games\\\\\"");
	CHECK(QuoteProgramArgument("say \"hi\"") == "\"say \\\"hi\\\"\"");
	CHECK(QuoteProgramArgument("a\\\"b c") == "\"a\\\\\\\"b c\"");
}

TEST_CASE("BuildUpdaterCommandLine - tells the updater what to install where, and how the game was started")
{
	UpdateOffer offer{"build-20261212-ccccccccc", "openttd-sjgrpp-0.73.5-windows-win64.zip", {}, "sjgrpp-0.73.5"};
	CHECK(BuildUpdaterCommandLine("C:\\Temp\\sjgrpp-updater\\sjgrpp-updater.exe", "C:\\My Games\\sjgrpp", "C:\\My Games\\sjgrpp\\openttd.exe",
				"\"C:\\My Games\\sjgrpp\\openttd.exe\" -c \"D:\\my cfg\\openttd.cfg\"", 4242, "pl_PL", offer)
			== "C:\\Temp\\sjgrpp-updater\\sjgrpp-updater.exe --install-dir \"C:\\My Games\\sjgrpp\" --version sjgrpp-0.73.5 --tag build-20261212-ccccccccc"
			   " --package openttd-sjgrpp-0.73.5-windows-win64.zip --wait-pid 4242 --language pl_PL --restart \"C:\\My Games\\sjgrpp\\openttd.exe\""
			   " --restart-command-line \"\\\"C:\\My Games\\sjgrpp\\openttd.exe\\\" -c \\\"D:\\my cfg\\openttd.cfg\\\"\"");
}

TEST_CASE("BuildUpdaterCommandLine - arguments for tests go at the end")
{
	UpdateOffer offer{"build-1", "openttd-v-windows-win64.zip", {}, "v"};
	SetUpdaterTestArguments("--quiet --base-url http://127.0.0.1:8000/");
	std::string with = BuildUpdaterCommandLine("u.exe", "C:\\g", "C:\\g\\openttd.exe", "openttd.exe", 1, "en_GB", offer);
	SetUpdaterTestArguments("");
	std::string without = BuildUpdaterCommandLine("u.exe", "C:\\g", "C:\\g\\openttd.exe", "openttd.exe", 1, "en_GB", offer);

	CHECK(without == "u.exe --install-dir C:\\g --version v --tag build-1 --package openttd-v-windows-win64.zip --wait-pid 1 --language en_GB --restart C:\\g\\openttd.exe --restart-command-line openttd.exe");
	CHECK(with == without + " --quiet --base-url http://127.0.0.1:8000/");
}
