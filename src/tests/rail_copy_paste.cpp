/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste.cpp Test the clipboard of copied railways, its presets file and the pacing of a paste. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../rail_copy_paste.h"

#include <map>
#include <set>
#include <vector>

#include "../safeguards.h"

static RailClipItem Item(RailClipKind kind, uint16_t x, uint16_t y, uint8_t track = 0)
{
	RailClipItem item;
	item.kind = kind;
	item.x = x;
	item.y = y;
	item.track = track;
	item.railtype = 0x4C494152; // 'RAIL'
	return item;
}

static RailClipboard SampleClipboard()
{
	RailClipboard clip;
	clip.width = 6;
	clip.height = 4;
	clip.items.push_back(Item(RailClipKind::Signal, 1, 0, 0));
	clip.items.back().signal_type = 5;
	clip.items.back().signal_variant = 1;
	clip.items.back().signal_bits = 0x8;
	clip.items.push_back(Item(RailClipKind::Track, 0, 0, 0));
	clip.items.push_back(Item(RailClipKind::Track, 1, 0, 0));
	clip.items.push_back(Item(RailClipKind::Depot, 0, 3, 2));
	RailClipItem bridge = Item(RailClipKind::Bridge, 4, 0);
	bridge.end_x = 4;
	bridge.end_y = 3;
	bridge.bridge_type = 7;
	clip.items.push_back(bridge);
	RailClipItem sig = Item(RailClipKind::BridgeSignal, 4, 0, 1);
	sig.signal_type = 1;
	sig.signal_bits = 4;
	sig.bidirectional = true;
	clip.items.push_back(sig);
	RailClipItem tunnel = Item(RailClipKind::Tunnel, 0, 2);
	tunnel.end_x = 5;
	tunnel.end_y = 2;
	clip.items.push_back(tunnel);
	return clip;
}

TEST_CASE("RailCopyPaste - presets survive the file")
{
	std::vector<RailPreset> presets;
	presets.push_back({ "Junction of doom", 0, SampleClipboard() });
	presets.push_back({ "  zażółć   gęślą  ", 0xDEADBEEF, SampleClipboard() });
	presets.push_back({ "empty", 42, {} });

	const std::string text = SerialiseRailPresets(presets);
	CHECK(text.find("version 1\n") != std::string::npos);

	RailPresetsParseResult result = ParseRailPresets(text);
	REQUIRE(result.ok);
	CHECK(result.version == RAIL_PRESETS_FILE_VERSION);
	REQUIRE(result.presets.size() == 3);
	CHECK(result.presets[0] == presets[0]);
	CHECK(result.presets[1].name == "zażółć   gęślą");
	CHECK(result.presets[1].game_id == 0xDEADBEEF);
	CHECK(result.presets[1].clipboard == presets[1].clipboard);
	CHECK(result.presets[2] == presets[2]);

	/* Windows line ends and comments are fine. */
	std::string crlf;
	for (char c : text) {
		if (c == '\n') crlf += '\r';
		crlf += c;
	}
	RailPresetsParseResult again = ParseRailPresets("# hello\n" + crlf);
	REQUIRE(again.ok);
	CHECK(again.presets == result.presets);
}

TEST_CASE("RailCopyPaste - a damaged or newer presets file is not overwritten")
{
	CHECK(ParseRailPresets("").ok);
	CHECK(ParseRailPresets("# nothing yet\n").ok);
	CHECK(ParseRailPresets("version 1\n").ok);

	/* A newer version: unknown format, keep the file. */
	const RailPresetsParseResult future = ParseRailPresets("version 2\npreset 00000000\nname x\nsize 1 1\nend\n");
	CHECK_FALSE(future.ok);
	CHECK(future.version == 2);

	CHECK_FALSE(ParseRailPresets("preset 00000000\nend\n").ok);                                    // no version
	CHECK_FALSE(ParseRailPresets("version 1\npreset 00000000\nname x\nsize 1 1\n").ok);              // no end
	CHECK_FALSE(ParseRailPresets("version 1\npreset 00000000\nsize 1 1\ni 0 5 0 0 0 0 0 0 0 0 0 0 0\nend\n").ok); // outside the area
	CHECK_FALSE(ParseRailPresets("version 1\npreset 00000000\nsize 1 1\ni 9 0 0 0 0 0 0 0 0 0 0 0 0\nend\n").ok); // unknown kind
	CHECK_FALSE(ParseRailPresets("version 1\npreset 00000000\nsize 1 1\ni 0 0 0\nend\n").ok);       // short line
	CHECK_FALSE(ParseRailPresets("version 1\nbanana\n").ok);
}

TEST_CASE("RailCopyPaste - preset names fit on one line")
{
	CHECK(SanitiseRailPresetName("  a\nb\tc  ") == "abc");
	CHECK(SanitiseRailPresetName("   ").empty());
	CHECK(SanitiseRailPresetName("Planet X") == "Planet X");
}

TEST_CASE("RailCopyPaste - a game sees the global presets and its own")
{
	std::vector<RailPreset> presets;
	presets.push_back({ "global", 0, {} });
	presets.push_back({ "game A", 0xA, {} });
	presets.push_back({ "game B", 0xB, {} });
	presets.push_back({ "game A again", 0xA, {} });

	CHECK(VisibleRailPresets(presets, 0xA) == std::vector<size_t>{ 0, 1, 3 });
	CHECK(VisibleRailPresets(presets, 0xB) == std::vector<size_t>{ 0, 2 });
	CHECK(VisibleRailPresets(presets, 0xC) == std::vector<size_t>{ 0 });
}

TEST_CASE("RailCopyPaste - bridges and tunnels first, then tracks and depots, signals last")
{
	const std::vector<RailPasteStep> steps = PlanRailPaste(SampleClipboard());
	REQUIRE(steps.size() == 7);
	std::vector<RailClipKind> kinds;
	for (const RailPasteStep &step : steps) kinds.push_back(step.item.kind);
	CHECK(kinds == std::vector<RailClipKind>{ RailClipKind::Bridge, RailClipKind::Tunnel, RailClipKind::Track, RailClipKind::Track,
			RailClipKind::Depot, RailClipKind::Signal, RailClipKind::BridgeSignal });
	for (size_t i = 1; i < steps.size(); i++) CHECK(steps[i - 1].phase <= steps[i].phase);
}

/**
 * A pretend game. Sent commands reach the map after a latency; it remembers when each command was sent and checks
 * that a signal is never sent before the tracks are on the map.
 */
struct FakeGame : RailPasteExecutor {
	uint tick = 0;
	uint latency = 0;                            ///< Ticks between sending and the piece being on the map.
	std::set<RailClipKind> refuse;               ///< Kinds whose command fails straight away.
	std::set<RailClipKind> lost;                 ///< Kinds whose command is sent but never executed.
	std::set<std::pair<uint16_t, uint16_t>> already; ///< Positions where the piece is already there.
	std::map<std::pair<uint16_t, uint16_t>, uint> arrives; ///< When the piece of a position gets onto the map.
	std::vector<uint> sent_ticks;
	std::vector<RailClipKind> sent_kinds;
	uint max_in_flight = 0;
	bool signal_before_track = false;

	static std::pair<uint16_t, uint16_t> Key(const RailClipItem &item) { return { item.x * 16 + static_cast<uint16_t>(item.kind), item.y * 16 + item.track }; }

	bool IsBuilt(const RailClipItem &item) override
	{
		if (this->already.contains(Key(item))) return true;
		auto it = this->arrives.find(Key(item));
		return it != this->arrives.end() && it->second <= this->tick;
	}

	bool Post(const RailClipItem &item) override
	{
		this->sent_ticks.push_back(this->tick);
		this->sent_kinds.push_back(item.kind);
		if (GetRailPastePhase(item.kind) == RailPastePhase::Signals) {
			for (const auto &[key, when] : this->arrives) {
				const RailClipKind kind = static_cast<RailClipKind>(key.first % 16);
				if (GetRailPastePhase(kind) != RailPastePhase::Signals && when > this->tick) this->signal_before_track = true;
			}
		}
		if (this->refuse.contains(item.kind)) return false;
		if (!this->lost.contains(item.kind)) this->arrives[Key(item)] = this->tick + this->latency;
		uint in_flight = 0;
		for (const auto &[key, when] : this->arrives) {
			if (when > this->tick) in_flight++;
		}
		this->max_in_flight = std::max(this->max_in_flight, in_flight);
		return true;
	}
};

static RailClipboard LongClipboard(uint tracks, uint signals)
{
	RailClipboard clip;
	clip.width = 200;
	clip.height = 2;
	for (uint i = 0; i < tracks; i++) clip.items.push_back(Item(RailClipKind::Track, static_cast<uint16_t>(i), 0));
	for (uint i = 0; i < signals; i++) clip.items.push_back(Item(RailClipKind::Signal, static_cast<uint16_t>(i * 3), 0));
	return clip;
}

static void RunJob(RailPasteJob &job, FakeGame &game, uint max_ticks = 100000)
{
	job.Tick(game, 0);
	while (!job.IsFinished() && game.tick < max_ticks) {
		game.tick++;
		job.Tick(game, 1);
	}
}

TEST_CASE("RailCopyPaste - single player paste: four commands a tick")
{
	FakeGame game;
	RailPasteJob job(PlanRailPaste(LongClipboard(100, 20)), RailPastePacing::ForNetwork(false));
	RunJob(job, game);
	CHECK(job.IsFinished());
	CHECK_FALSE(job.IsCancelled());
	CHECK(job.GetBuilt() == 120);
	CHECK(job.GetFailed() == 0);
	CHECK(job.GetMaxCommandsInOneTick() <= 4);
	CHECK_FALSE(game.signal_before_track);
	std::map<uint, uint> per_tick;
	for (uint t : game.sent_ticks) per_tick[t]++;
	for (const auto &[t, n] : per_tick) CHECK(n <= 4);
}

TEST_CASE("RailCopyPaste - multiplayer paste stays well below the limits of the server")
{
	FakeGame game;
	game.latency = 7;
	const RailPastePacing pacing = RailPastePacing::ForNetwork(true);
	RailPasteJob job(PlanRailPaste(LongClipboard(150, 30)), pacing);
	RunJob(job, game);
	CHECK(job.IsFinished());
	CHECK(job.GetBuilt() == 180);
	CHECK(job.GetFailed() == 0);

	/* Never two commands closer than three ticks: the server takes 2 commands of a client per tick. */
	for (size_t i = 1; i < game.sent_ticks.size(); i++) CHECK(game.sent_ticks[i] - game.sent_ticks[i - 1] >= pacing.ticks_per_command);
	/* Never more than four on their way: the server drops a client with 16 (default) commands waiting. */
	CHECK(job.GetMaxUnconfirmedSeen() <= 4);
	CHECK(game.max_in_flight <= 4);
	CHECK(pacing.max_unconfirmed <= 4);
	CHECK_FALSE(game.signal_before_track);
}

TEST_CASE("RailCopyPaste - pieces that are already there cost no command")
{
	FakeGame game;
	RailClipboard clip = LongClipboard(10, 0);
	for (uint i = 0; i < 4; i++) game.already.insert(FakeGame::Key(clip.items[i]));
	RailPasteJob job(PlanRailPaste(clip), RailPastePacing::ForNetwork(false));
	RunJob(job, game);
	CHECK(job.GetBuilt() == 10);
	CHECK(game.sent_kinds.size() == 6);
}

TEST_CASE("RailCopyPaste - failed pieces are counted and the paste goes on")
{
	FakeGame game;
	game.latency = 2;
	game.refuse = { RailClipKind::Depot };
	game.lost = { RailClipKind::Signal };
	RailClipboard clip = LongClipboard(20, 3);
	clip.items.push_back(Item(RailClipKind::Depot, 50, 1, 1));
	RailPasteJob job(PlanRailPaste(clip), RailPastePacing::ForNetwork(true));
	RunJob(job, game);
	CHECK(job.IsFinished());
	CHECK(job.GetProgress(RailClipKind::Track).built == 20);
	CHECK(job.GetProgress(RailClipKind::Depot).failed == 1);
	CHECK(job.GetProgress(RailClipKind::Signal).failed == 3);
	CHECK(job.GetBuilt() == 20);
	CHECK(job.GetFailed() == 4);
}

TEST_CASE("RailCopyPaste - a cancelled paste sends nothing more")
{
	FakeGame game;
	RailPasteJob job(PlanRailPaste(LongClipboard(100, 0)), RailPastePacing::ForNetwork(true));
	for (uint i = 0; i < 30; i++) {
		game.tick++;
		job.Tick(game, 1);
	}
	const size_t sent = game.sent_kinds.size();
	CHECK(sent > 0);
	CHECK(sent < 100);
	job.Cancel();
	CHECK(job.IsCancelled());
	for (uint i = 0; i < 100; i++) {
		game.tick++;
		job.Tick(game, 1);
	}
	CHECK(game.sent_kinds.size() == sent);
}

TEST_CASE("RailCopyPaste - an empty clipboard is finished at once")
{
	RailPasteJob job(PlanRailPaste(RailClipboard{}), RailPastePacing::ForNetwork(true));
	CHECK(job.IsFinished());
	CHECK(job.GetTotal() == 0);
}
