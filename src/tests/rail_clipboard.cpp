/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard.cpp Test the presets of the railway clipboard, the plan of a paste and the pacing of its queue. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../3rdparty/fmt/format.h"
#include "../rail_clipboard.h"
#include "../signal_func.h"
#include "../track_type.h"

#include <deque>
#include <filesystem>
#include <set>

#include "../safeguards.h"

static constexpr uint32_t RAIL = 0x5241494C; ///< The label "RAIL".
static constexpr uint32_t ODD_LABEL = 0x01020304; ///< A label which is not text.

static RailClipboardPiece Track(uint x, uint y, uint8_t track, uint32_t railtype = RAIL)
{
	RailClipboardPiece p;
	p.type = RailClipboardPieceType::Track;
	p.x = x;
	p.y = y;
	p.track = track;
	p.railtype = railtype;
	return p;
}

static RailClipboardPiece Signal(uint x, uint y, uint8_t track, uint8_t type, uint8_t variant, uint8_t signals)
{
	RailClipboardPiece p;
	p.type = RailClipboardPieceType::Signal;
	p.x = x;
	p.y = y;
	p.track = track;
	p.signal_type = type;
	p.signal_variant = variant;
	p.signals = signals;
	return p;
}

static RailClipboardPiece Depot(uint x, uint y, uint8_t dir)
{
	RailClipboardPiece p;
	p.type = RailClipboardPieceType::Depot;
	p.x = x;
	p.y = y;
	p.dir = dir;
	p.railtype = RAIL;
	return p;
}

static RailClipboardPiece Span(RailClipboardPieceType type, uint x, uint y, uint x2, uint y2, uint8_t bridge_type = 0)
{
	RailClipboardPiece p;
	p.type = type;
	p.x = x;
	p.y = y;
	p.x2 = x2;
	p.y2 = y2;
	p.bridge_type = bridge_type;
	p.railtype = RAIL;
	return p;
}

static RailClipboardPiece BridgeSignal(uint x, uint y, uint8_t dir, uint8_t signals, uint8_t spacing)
{
	RailClipboardPiece p;
	p.type = RailClipboardPieceType::BridgeSignal;
	p.x = x;
	p.y = y;
	p.dir = dir;
	p.signals = signals;
	p.signal_type = 1;
	p.signal_variant = 1;
	p.signal_style = 0;
	p.spacing = spacing;
	return p;
}

/** A clipboard with every kind of piece. */
static RailClipboard FullClipboard()
{
	RailClipboard c;
	c.width = 12;
	c.height = 5;
	c.pieces.push_back(Track(0, 0, TRACK_X));
	c.pieces.push_back(Track(1, 0, TRACK_UPPER, ODD_LABEL));
	c.pieces.push_back(Track(1, 0, TRACK_LOWER));
	c.pieces.push_back(Signal(0, 0, TRACK_X, 5, 0, SignalOnTrack(TRACK_X) & 0x8));
	c.pieces.push_back(Signal(1, 0, TRACK_LOWER, 0, 1, SignalOnTrack(TRACK_LOWER)));
	c.pieces.push_back(Depot(2, 1, 3));
	c.pieces.push_back(Span(RailClipboardPieceType::Bridge, 3, 2, 8, 2, 4));
	c.pieces.push_back(Track(3, 2, TRACK_LEFT));
	c.pieces.push_back(BridgeSignal(3, 2, 2, RCBS_EXIT, 4));
	c.pieces.push_back(Span(RailClipboardPieceType::Tunnel, 9, 0, 9, 4));
	return c;
}

TEST_CASE("Rail clipboard - presets survive the file format")
{
	RailPresetStore store;
	store.Add("Junction", 0, FullClipboard());
	store.Add("Depot \"east\" \\ 1", 0xDEADBEEF, FullClipboard());

	const std::string text = store.ToText();
	CHECK(text.find("\"version\": 1") != std::string::npos);
	/* A rail type is written by its label, so a preset does not depend on the rail type numbers of a game. */
	CHECK(text.find("\"RAIL\"") != std::string::npos);
	CHECK(text.find("\"01020304\"") != std::string::npos);

	RailPresetStore read;
	REQUIRE(read.FromText(text));
	CHECK(read.presets == store.presets);

	SECTION("through a file") {
		const std::string path = (std::filesystem::temp_directory_path() / "openttd_test_rail_presets.json").string();
		REQUIRE(store.SaveFile(path));
		RailPresetStore from_file;
		REQUIRE(from_file.LoadFile(path));
		CHECK(from_file.presets == store.presets);
		std::filesystem::remove(path);
		CHECK_FALSE(from_file.LoadFile(path));
		/* A file which is not there leaves the presets alone. */
		CHECK(from_file.presets == store.presets);
	}
}

TEST_CASE("Rail clipboard - a presets file of another version or shape is refused")
{
	RailPresetStore store;
	store.Add("Keep", 0, FullClipboard());
	const std::vector<RailPreset> before = store.presets;

	CHECK_FALSE(store.FromText(""));
	CHECK_FALSE(store.FromText("not json"));
	CHECK_FALSE(store.FromText("[]"));
	CHECK_FALSE(store.FromText("{\"presets\": []}"));
	CHECK_FALSE(store.FromText("{\"version\": 0, \"presets\": []}"));
	CHECK_FALSE(store.FromText("{\"version\": 2, \"presets\": []}"));
	CHECK_FALSE(store.FromText("{\"version\": \"1\", \"presets\": []}"));
	CHECK_FALSE(store.FromText("{\"version\": 1, \"presets\": {}}"));
	CHECK(store.presets == before);

	CHECK(store.FromText("{\"version\": 1, \"presets\": []}"));
	CHECK(store.presets.empty());
}

TEST_CASE("Rail clipboard - a preset which is not valid is left out")
{
	auto read = [](std::string_view pieces) {
		RailPresetStore store;
		const std::string text = fmt::format("{{\"version\": 1, \"presets\": ["
				"{{\"name\": \"bad\", \"game_id\": 0, \"width\": 4, \"height\": 4, \"pieces\": [{}]}},"
				"{{\"name\": \"good\", \"game_id\": 0, \"width\": 4, \"height\": 4, \"pieces\": [{{\"type\": \"track\", \"x\": 3, \"y\": 3, \"track\": 5, \"railtype\": \"RAIL\"}}]}}]}}", pieces);
		REQUIRE(store.FromText(text));
		std::vector<std::string> names;
		for (const RailPreset &preset : store.presets) names.push_back(preset.name);
		return names;
	};
	const std::vector<std::string> only_good = { "good" };

	CHECK(read("{\"type\": \"track\", \"x\": 0, \"y\": 0, \"track\": 0, \"railtype\": \"RAIL\"}") == std::vector<std::string>{ "bad", "good" });
	/* No pieces at all. */
	CHECK(read("") == only_good);
	/* Unknown kind of piece. */
	CHECK(read("{\"type\": \"station\", \"x\": 0, \"y\": 0}") == only_good);
	/* Outside of the area of the preset. */
	CHECK(read("{\"type\": \"track\", \"x\": 4, \"y\": 0, \"track\": 0, \"railtype\": \"RAIL\"}") == only_good);
	/* Not a track. */
	CHECK(read("{\"type\": \"track\", \"x\": 0, \"y\": 0, \"track\": 6, \"railtype\": \"RAIL\"}") == only_good);
	CHECK(read("{\"type\": \"track\", \"x\": 0, \"y\": 0, \"track\": -1, \"railtype\": \"RAIL\"}") == only_good);
	/* No rail type. */
	CHECK(read("{\"type\": \"track\", \"x\": 0, \"y\": 0, \"track\": 0}") == only_good);
	CHECK(read("{\"type\": \"track\", \"x\": 0, \"y\": 0, \"track\": 0, \"railtype\": \"RAILS\"}") == only_good);
	/* Not a direction. */
	CHECK(read("{\"type\": \"depot\", \"x\": 0, \"y\": 0, \"dir\": 4, \"railtype\": \"RAIL\"}") == only_good);
	/* A bridge with its ends not on one line, or on one tile. */
	CHECK(read("{\"type\": \"bridge\", \"x\": 0, \"y\": 0, \"x2\": 2, \"y2\": 2, \"bridge_type\": 0, \"railtype\": \"RAIL\"}") == only_good);
	CHECK(read("{\"type\": \"tunnel\", \"x\": 1, \"y\": 1, \"x2\": 1, \"y2\": 1, \"railtype\": \"RAIL\"}") == only_good);
	/* Signals of another track, no signals, an unknown signal type. */
	CHECK(read(fmt::format("{{\"type\": \"signal\", \"x\": 0, \"y\": 0, \"track\": 2, \"signal_type\": 0, \"signal_variant\": 0, \"signal_style\": 0, \"signals\": {}}}", SignalOnTrack(TRACK_LOWER))) == only_good);
	CHECK(read("{\"type\": \"signal\", \"x\": 0, \"y\": 0, \"track\": 0, \"signal_type\": 0, \"signal_variant\": 0, \"signal_style\": 0, \"signals\": 0}") == only_good);
	CHECK(read(fmt::format("{{\"type\": \"signal\", \"x\": 0, \"y\": 0, \"track\": 0, \"signal_type\": 8, \"signal_variant\": 0, \"signal_style\": 0, \"signals\": {}}}", SignalOnTrack(TRACK_X))) == only_good);
	/* Bridge signals which face no way. */
	CHECK(read("{\"type\": \"bridge_signal\", \"x\": 0, \"y\": 0, \"dir\": 0, \"signal_type\": 0, \"signal_variant\": 0, \"signal_style\": 0, \"signals\": 0, \"spacing\": 4}") == only_good);
}

TEST_CASE("Rail clipboard - presets of all games and of one game are separate lists")
{
	static constexpr uint32_t GAME_A = 1111;
	static constexpr uint32_t GAME_B = 2222;

	auto names = [](const RailPresetStore &store, uint32_t game_id) {
		std::vector<std::string> names;
		for (const RailPreset *preset : store.List(game_id)) names.push_back(preset->name);
		return names;
	};

	RailClipboard small;
	small.width = 1;
	small.height = 1;
	small.pieces.push_back(Track(0, 0, TRACK_Y));

	RailPresetStore store;
	store.Add("Zebra", 0, FullClipboard());
	store.Add("Alpha", 0, FullClipboard());
	store.Add("Yard", GAME_A, FullClipboard());
	store.Add("Alpha", GAME_A, small);
	store.Add("Loop", GAME_B, FullClipboard());

	/* Sorted by name, and only those of the asked scope. */
	CHECK(names(store, 0) == std::vector<std::string>{ "Alpha", "Zebra" });
	CHECK(names(store, GAME_A) == std::vector<std::string>{ "Alpha", "Yard" });
	CHECK(names(store, GAME_B) == std::vector<std::string>{ "Loop" });
	CHECK(names(store, 3333).empty());

	/* The same name in two scopes is two presets. */
	REQUIRE(store.Find("Alpha", 0) != nullptr);
	REQUIRE(store.Find("Alpha", GAME_A) != nullptr);
	CHECK(store.Find("Alpha", 0)->clipboard == FullClipboard());
	CHECK(store.Find("Alpha", GAME_A)->clipboard == small);
	CHECK(store.Find("Alpha", GAME_B) == nullptr);
	CHECK(store.Find("Alpha", 0)->IsGlobal());
	CHECK_FALSE(store.Find("Alpha", GAME_A)->IsGlobal());

	/* Saving under a name which exists replaces that preset, in its scope only. */
	store.Add("Alpha", 0, small);
	CHECK(store.presets.size() == 5);
	CHECK(store.Find("Alpha", 0)->clipboard == small);
	CHECK(store.Find("Yard", GAME_A)->clipboard == FullClipboard());

	/* The scopes survive the file. */
	RailPresetStore read;
	REQUIRE(read.FromText(store.ToText()));
	CHECK(names(read, 0) == std::vector<std::string>{ "Alpha", "Zebra" });
	CHECK(names(read, GAME_A) == std::vector<std::string>{ "Alpha", "Yard" });
	CHECK(names(read, GAME_B) == std::vector<std::string>{ "Loop" });

	/* Deleting takes one preset of one scope. */
	CHECK_FALSE(store.Remove("Loop", GAME_A));
	CHECK(store.Remove("Alpha", GAME_A));
	CHECK_FALSE(store.Remove("Alpha", GAME_A));
	CHECK(names(store, GAME_A) == std::vector<std::string>{ "Yard" });
	CHECK(names(store, 0) == std::vector<std::string>{ "Alpha", "Zebra" });
}

TEST_CASE("Rail clipboard - the plan of a paste")
{
	const RailClipboard clipboard = FullClipboard();

	SECTION("pieces move with the place of the paste") {
		const RailPastePlan plan = PlanRailPaste(clipboard, 100, 200, 256, 256);
		CHECK(plan.outside_map == 0);
		REQUIRE(plan.steps.size() == clipboard.pieces.size());
		for (const RailPasteStep &step : plan.steps) {
			const RailClipboardPiece &p = clipboard.pieces[step.piece];
			CHECK(step.x == 100u + p.x);
			CHECK(step.y == 200u + p.y);
			if (p.type == RailClipboardPieceType::Bridge || p.type == RailClipboardPieceType::Tunnel) {
				CHECK(step.x2 == 100u + p.x2);
				CHECK(step.y2 == 200u + p.y2);
			}
		}
	}

	SECTION("track, depots, bridges and tunnels first, then track on bridge heads, then signals") {
		const RailPastePlan plan = PlanRailPaste(clipboard, 10, 10, 256, 256);
		std::vector<uint> order;
		for (const RailPasteStep &step : plan.steps) order.push_back(step.piece);
		/* Within a phase the order of the clipboard is kept. Piece 7 is the track on the head of bridge 6. */
		CHECK(order == std::vector<uint>{ 0, 1, 2, 5, 6, 9, 7, 3, 4, 8 });

		for (const RailPasteStep &step : plan.steps) {
			switch (clipboard.pieces[step.piece].type) {
				case RailClipboardPieceType::Signal:
				case RailClipboardPieceType::BridgeSignal:
					CHECK(step.phase == RailPastePhase::Signals);
					break;

				default:
					CHECK(step.phase == (step.piece == 7 ? RailPastePhase::HeadTrack : RailPastePhase::Base));
					break;
			}
		}
	}

	SECTION("what would be outside of the map is left out and counted") {
		/* The area is 12 x 5: at 250,253 columns 6..11 and rows 3..4 are outside of a 256 x 256 map. */
		const RailPastePlan plan = PlanRailPaste(clipboard, 250, 253, 256, 256);
		std::set<uint> kept;
		for (const RailPasteStep &step : plan.steps) {
			kept.insert(step.piece);
			CHECK(step.x < 256u);
			CHECK(step.y < 256u);
		}
		/* The bridge to column 8 and the tunnel from column 9 go; the track and signal on the bridge head at 3,2 stay. */
		CHECK(kept == std::set<uint>{ 0, 1, 2, 3, 4, 5, 7, 8 });
		CHECK(plan.outside_map == 2);
	}
}

namespace {

/** Stands in for the game: records what is sent, and lets a test decide when the results come back. */
struct TestSender : RailPasteSender {
	RailPasteQueue *queue = nullptr;
	bool immediate = false;            ///< Execute a command while it is sent, as in single player.
	std::set<uint> no_command;         ///< Pieces which can not be built at all.
	std::set<uint> present;            ///< Pieces which are on the map already.
	std::set<uint> fail_test;          ///< Pieces of which the command fails its test, so it is not sent.
	std::set<uint> fail_exec;          ///< Pieces of which the command fails when it is executed.
	std::vector<uint> sent;            ///< The pieces of the sent commands, in order.
	std::deque<RailPasteStep> waiting; ///< Sent, not executed yet.

	static TileIndex TileOf(const RailPasteStep &step) { return TileIndex{step.y * 1000 + step.x}; }

	RailPasteResolve Resolve(const RailPasteStep &step, Commands &cmd, TileIndex &tile) override
	{
		if (this->no_command.contains(step.piece)) return RailPasteResolve::Impossible;
		if (this->present.contains(step.piece)) return RailPasteResolve::Present;
		cmd = Commands::BuildRail;
		tile = TileOf(step);
		return RailPasteResolve::Command;
	}

	bool Send(const RailPasteStep &step) override
	{
		if (this->fail_test.contains(step.piece)) return false;
		this->sent.push_back(step.piece);
		if (this->immediate) {
			this->queue->OnCommandExecuted(Commands::BuildRail, TileOf(step), !this->fail_exec.contains(step.piece));
		} else {
			this->waiting.push_back(step);
		}
		return true;
	}

	/** The oldest sent commands come back from the server. */
	void Execute(uint count)
	{
		while (count-- > 0 && !this->waiting.empty()) {
			const RailPasteStep step = this->waiting.front();
			this->waiting.pop_front();
			this->queue->OnCommandExecuted(Commands::BuildRail, TileOf(step), !this->fail_exec.contains(step.piece));
		}
	}
};

std::vector<RailPasteStep> Steps(uint count, uint signals = 0)
{
	std::vector<RailPasteStep> steps;
	for (uint i = 0; i < count + signals; i++) {
		RailPasteStep step;
		step.piece = i;
		step.x = i;
		step.y = 1;
		step.phase = i < count ? RailPastePhase::Base : RailPastePhase::Signals;
		steps.push_back(step);
	}
	return steps;
}

} // namespace

TEST_CASE("Rail paste queue - a network client stays below the limits of the server")
{
	const RailPastePacing pacing = RailPastePacing::NetworkClient();
	/* The limits of a server with default settings: 16 commands waiting, 2 taken per frame. */
	CHECK(pacing.max_in_flight < 16);
	CHECK(pacing.max_per_tick < 2);

	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	queue.Start(Steps(40), 0);
	CHECK(queue.IsActive());
	CHECK(queue.Total() == 40);

	/* A server which answers nothing: the queue stops at its window instead of piling up commands. */
	for (uint tick = 0; tick < 50; tick++) {
		const size_t before = sender.sent.size();
		queue.Tick(pacing, sender);
		CHECK(sender.sent.size() - before <= pacing.max_per_tick);
		CHECK(queue.InFlightCount() <= pacing.max_in_flight);
	}
	CHECK(sender.sent.size() == pacing.max_in_flight);
	CHECK(queue.InFlightCount() == pacing.max_in_flight);
	CHECK_FALSE(queue.IsFinished());

	/* A slow server, one result in three ticks: the queue follows its speed. */
	uint ticks = 0;
	while (!queue.IsFinished() && ticks < 1000) {
		if (ticks % 3 == 0) sender.Execute(1);
		const size_t before = sender.sent.size();
		queue.Tick(pacing, sender);
		CHECK(sender.sent.size() - before <= pacing.max_per_tick);
		CHECK(queue.InFlightCount() <= pacing.max_in_flight);
		ticks++;
	}
	CHECK(queue.IsFinished());
	CHECK(queue.Built() == 40);
	CHECK(queue.Failed() == 0);
	CHECK(queue.MaxInFlightSeen() == pacing.max_in_flight);
	/* In the order of the plan. */
	for (uint i = 0; i < 40; i++) CHECK(sender.sent[i] == i);
}

TEST_CASE("Rail paste queue - no command is sent in a tick without budget")
{
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	queue.Start(Steps(3), 0);

	/* The player sent a command in this frame of the server already. */
	RailPastePacing pacing = RailPastePacing::NetworkClient();
	pacing.max_per_tick = 0;
	for (uint tick = 0; tick < 10; tick++) queue.Tick(pacing, sender);
	CHECK(sender.sent.empty());
	CHECK(queue.InFlightCount() == 0);

	queue.Tick(RailPastePacing::NetworkClient(), sender);
	CHECK(sender.sent.size() == 1);
}

TEST_CASE("Rail paste queue - single player builds at once, a number of pieces per tick")
{
	const RailPastePacing pacing = RailPastePacing::SinglePlayer();
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	sender.immediate = true;
	queue.Start(Steps(40), 0);

	queue.Tick(pacing, sender);
	CHECK(sender.sent.size() == pacing.max_per_tick);
	CHECK(queue.Built() == pacing.max_per_tick);
	CHECK(queue.InFlightCount() == 0);
	queue.Tick(pacing, sender);
	queue.Tick(pacing, sender);
	CHECK(queue.IsFinished());
	CHECK(queue.Built() == 40);
	CHECK(queue.MaxInFlightSeen() == 1);
}

TEST_CASE("Rail paste queue - failures are counted and the paste goes on")
{
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	sender.no_command = { 1 };       // e.g. a rail type the game does not have
	sender.fail_test = { 2, 3, 6 };  // e.g. a blocked tile, or no money
	sender.fail_exec = { 4 };        // e.g. blocked by the time the server executes it
	/* Two pieces were outside of the map. */
	queue.Start(Steps(8), 2);
	CHECK(queue.Total() == 10);
	CHECK(queue.Failed() == 2);

	const RailPastePacing pacing = RailPastePacing::NetworkClient();
	uint ticks = 0;
	while (!queue.IsFinished() && ticks < 100) {
		sender.Execute(1);
		queue.Tick(pacing, sender);
		CHECK(queue.InFlightCount() <= pacing.max_in_flight);
		ticks++;
	}
	CHECK(queue.IsFinished());
	/* Only what passed its test went to the server. */
	CHECK(sender.sent == std::vector<uint>{ 0, 4, 5, 7 });
	CHECK(queue.Built() == 3);
	CHECK(queue.Failed() == 7);
	CHECK(queue.Built() + queue.Failed() == queue.Total());
}

TEST_CASE("Rail paste queue - what is on the map already counts as built and sends nothing")
{
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	sender.present = { 0, 1, 2, 4, 5, 6, 7, 8, 9 };
	queue.Start(Steps(10), 0);

	/* However many there are, they cost no commands: a tick of a network client does all up to its one command. */
	queue.Tick(RailPastePacing::NetworkClient(), sender);
	CHECK(sender.sent == std::vector<uint>{ 3 });
	CHECK(queue.Built() == 3);
	queue.Tick(RailPastePacing::NetworkClient(), sender);
	CHECK(sender.sent == std::vector<uint>{ 3 });
	CHECK(queue.Built() == 9);
	sender.Execute(1);
	queue.Tick(RailPastePacing::NetworkClient(), sender);
	CHECK(queue.IsFinished());
	CHECK(queue.Built() == 10);
	CHECK(queue.Failed() == 0);
}

TEST_CASE("Rail paste queue - signals wait until all track was executed")
{
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	queue.Start(Steps(2, 3), 0);

	const RailPastePacing pacing = { 4, 4 };
	queue.Tick(pacing, sender);
	/* There is room for four commands, but the test of a signal needs its track on the map. */
	CHECK(sender.sent == std::vector<uint>{ 0, 1 });
	queue.Tick(pacing, sender);
	sender.Execute(1);
	queue.Tick(pacing, sender);
	CHECK(sender.sent == std::vector<uint>{ 0, 1 });

	sender.Execute(1);
	queue.Tick(pacing, sender);
	CHECK(sender.sent == std::vector<uint>{ 0, 1, 2, 3, 4 });
	sender.Execute(3);
	queue.Tick(pacing, sender);
	CHECK(queue.IsFinished());
	CHECK(queue.Built() == 5);
}

TEST_CASE("Rail paste queue - cancel stops sending and waits for what was sent")
{
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	queue.Start(Steps(10), 0);

	const RailPastePacing pacing = RailPastePacing::NetworkClient();
	queue.Tick(pacing, sender);
	queue.Tick(pacing, sender);
	queue.Tick(pacing, sender);
	CHECK(sender.sent.size() == 3);

	queue.Cancel();
	CHECK(queue.Cancelled() == 7);
	CHECK(queue.IsActive());
	CHECK_FALSE(queue.IsFinished());
	for (uint tick = 0; tick < 10; tick++) queue.Tick(pacing, sender);
	CHECK(sender.sent.size() == 3);

	sender.Execute(3);
	queue.Tick(pacing, sender);
	CHECK(queue.IsFinished());
	CHECK(queue.Built() == 3);
	CHECK(queue.Failed() == 0);
	CHECK(queue.Built() + queue.Failed() + queue.Cancelled() == queue.Total());

	queue.Clear();
	CHECK_FALSE(queue.IsActive());
	CHECK(queue.Total() == 0);
}

TEST_CASE("Rail paste queue - a command without result counts as failed after a while")
{
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;
	queue.Start(Steps(6), 0);

	const RailPastePacing pacing = RailPastePacing::NetworkClient();
	for (uint tick = 0; tick < 10; tick++) queue.Tick(pacing, sender);
	CHECK(sender.sent.size() == pacing.max_in_flight);

	/* The server dropped everything. The queue neither hangs nor sends faster. */
	uint ticks = 0;
	while (!queue.IsFinished() && ticks < 10 * RailPasteQueue::LOST_AFTER_TICKS) {
		queue.Tick(pacing, sender);
		CHECK(queue.InFlightCount() <= pacing.max_in_flight);
		ticks++;
	}
	CHECK(queue.IsFinished());
	CHECK(ticks > RailPasteQueue::LOST_AFTER_TICKS);
	CHECK(queue.Built() == 0);
	CHECK(queue.Failed() == 6);
}

TEST_CASE("Rail paste queue - commands of the player are not taken for those of the paste")
{
	RailPasteQueue queue;
	TestSender sender;
	sender.queue = &queue;

	/* Without a paste, nothing is a command of the paste. */
	CHECK_FALSE(queue.OnCommandExecuted(Commands::BuildRail, TileIndex{1000}, true));

	queue.Start(Steps(2), 0);
	queue.Tick({ 2, 2 }, sender);
	REQUIRE(queue.InFlightCount() == 2);

	/* Another command, or the same command on another tile. */
	CHECK_FALSE(queue.OnCommandExecuted(Commands::BuildSignal, TileIndex{1000}, true));
	CHECK_FALSE(queue.OnCommandExecuted(Commands::BuildRail, TileIndex{5}, true));
	CHECK(queue.InFlightCount() == 2);
	CHECK(queue.Built() == 0);

	CHECK(queue.OnCommandExecuted(Commands::BuildRail, TileIndex{1000}, true));
	CHECK(queue.OnCommandExecuted(Commands::BuildRail, TileIndex{1001}, false));
	/* And each result only once. */
	CHECK_FALSE(queue.OnCommandExecuted(Commands::BuildRail, TileIndex{1001}, false));
	CHECK(queue.Built() == 1);
	CHECK(queue.Failed() == 1);
	CHECK(queue.IsFinished());
}
