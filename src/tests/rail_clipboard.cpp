/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard.cpp Test copy and paste of railways: transformations, text form, history, presets and the paste plan. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../rail_clipboard.h"
#include "../rail_clipboard_paste.h"
#include "../track_func.h"

#include "../safeguards.h"

static const RailTypeLabel RAIL{"RAIL"};
static const RailTypeLabel ELRL{"ELRL"};

/** An L shaped piece: a run along x, a curve, a run along y, a signal, a depot and a bridge. */
static RailClipboard Sample()
{
	RailClipboard c;
	c.w = 5;
	c.h = 4;
	for (uint16_t x = 0; x < 3; x++) c.tracks.push_back({x, 0, TRACK_X, RAIL});
	c.tracks.push_back({3, 0, TRACK_LEFT, RAIL});
	c.tracks.push_back({3, 1, TRACK_Y, ELRL});
	c.tracks.push_back({3, 2, TRACK_Y, ELRL});
	c.signals.push_back({1, 0, TRACK_X, true, false, SignalType::Path, SignalVariant::Electric, 0});
	c.signals.push_back({3, 1, TRACK_Y, false, true, SignalType::Block, SignalVariant::Semaphore, 0});
	c.depots.push_back({0, 1, DiagDirection::NW, RAIL});
	RailClipTunnelBridge tb;
	tb.sx = 4; tb.sy = 0; tb.ex = 4; tb.ey = 3;
	tb.bridge = true; tb.bridge_type = 2; tb.label = RAIL;
	tb.signals = true; tb.pbs = true; tb.spacing = 2;
	c.tunnelbridges.push_back(tb);
	c.Sort();
	return c;
}

TEST_CASE("RailClipboard - directions and tracks turn clockwise and mirror along the x axis")
{
	CHECK(RailClipRotateDiagDir(DiagDirection::NE, 1, false) == DiagDirection::SE);
	CHECK(RailClipRotateDiagDir(DiagDirection::NW, 1, false) == DiagDirection::NE);
	CHECK(RailClipRotateDiagDir(DiagDirection::NE, 0, true) == DiagDirection::SW);
	CHECK(RailClipRotateDiagDir(DiagDirection::SE, 0, true) == DiagDirection::SE);

	CHECK(RailClipTransformTrack(TRACK_X, 1, false) == TRACK_Y);
	CHECK(RailClipTransformTrack(TRACK_UPPER, 1, false) == TRACK_RIGHT);
	CHECK(RailClipTransformTrack(TRACK_RIGHT, 1, false) == TRACK_LOWER);
	CHECK(RailClipTransformTrack(TRACK_LOWER, 1, false) == TRACK_LEFT);
	CHECK(RailClipTransformTrack(TRACK_LEFT, 1, false) == TRACK_UPPER);
	CHECK(RailClipTransformTrack(TRACK_X, 0, true) == TRACK_X);
	CHECK(RailClipTransformTrack(TRACK_UPPER, 0, true) == TRACK_LEFT);
	CHECK(RailClipTransformTrack(TRACK_RIGHT, 0, true) == TRACK_LOWER);

	for (Trackdir td : {TRACKDIR_X_NE, TRACKDIR_Y_SE, TRACKDIR_UPPER_E, TRACKDIR_LOWER_W, TRACKDIR_LEFT_S, TRACKDIR_RIGHT_N}) {
		for (uint r = 0; r < 4; r++) {
			for (bool m : {false, true}) {
				/* A trackdir leaves the tile through the turned side. */
				Trackdir t2 = RailClipTransformTrackdir(td, r, m);
				CHECK(TrackdirToExitdir(t2) == RailClipRotateDiagDir(TrackdirToExitdir(td), r, m));
				CHECK(TrackdirToTrack(t2) == RailClipTransformTrack(TrackdirToTrack(td), r, m));
			}
		}
	}
}

TEST_CASE("RailClipboard - four turns or two mirrors give the same clipboard")
{
	const RailClipboard c = Sample();
	RailClipboard t = c;
	for (int i = 0; i < 4; i++) t = TransformRailClipboard(t, 1, false);
	CHECK(t == c);
	CHECK(TransformRailClipboard(TransformRailClipboard(c, 0, true), 0, true) == c);
	CHECK(TransformRailClipboard(c, 2, false) == TransformRailClipboard(TransformRailClipboard(c, 1, false), 1, false));
	CHECK(TransformRailClipboard(c, 3, true) == TransformRailClipboard(TransformRailClipboard(c, 0, true), 3, false));
}

TEST_CASE("RailClipboard - a quarter turn moves the pieces, swaps the size and turns the signals")
{
	const RailClipboard c = Sample();
	RailClipboard t = TransformRailClipboard(c, 1, false);
	CHECK(t.w == c.h);
	CHECK(t.h == c.w);
	CHECK(t.PieceCount() == c.PieceCount());

	/* (x, y) -> (y, w - 1 - x): the x run at y = 0 becomes a y run at x = 0. */
	CHECK(std::ranges::count_if(t.tracks, [](const RailClipTrack &k) { return k.track == TRACK_Y && k.x == 0 && k.y >= 2; }) == 3);
	/* The depot at (0, 1) facing NW is at (1, 4) facing NE. */
	REQUIRE(t.depots.size() == 1);
	CHECK(t.depots[0].x == 1);
	CHECK(t.depots[0].y == 4);
	CHECK(t.depots[0].dir == DiagDirection::NE);
	/* The bridge from (4, 0) to (4, 3) goes from (0, 0) to (3, 0): it starts at its northern end, like a copy of it on
	 * the map, so a copy of a turned paste compares equal to the turned clipboard. */
	REQUIRE(t.tunnelbridges.size() == 1);
	CHECK(t.tunnelbridges[0].sx == 0);
	CHECK(t.tunnelbridges[0].ex == 3);
	CHECK(t.tunnelbridges[0].sy == 0);
	CHECK(t.tunnelbridges[0].ey == 0);

	/* The path signal for trains going NE (along TRACKDIR_X_NE) is for trains going SE (TRACKDIR_Y_SE) now. */
	auto it = std::ranges::find_if(t.signals, [](const RailClipSignal &s) { return s.type == SignalType::Path; });
	REQUIRE(it != t.signals.end());
	CHECK(it->track == TRACK_Y);
	CHECK(it->along);
	CHECK_FALSE(it->against);

	/* Mirrored, the signal for trains going NE is for trains going SW. */
	RailClipboard m = TransformRailClipboard(c, 0, true);
	auto mit = std::ranges::find_if(m.signals, [](const RailClipSignal &s) { return s.type == SignalType::Path; });
	REQUIRE(mit != m.signals.end());
	CHECK(mit->track == TRACK_X);
	CHECK_FALSE(mit->along);
	CHECK(mit->against);
	CHECK(mit->x == 3);
}

TEST_CASE("RailClipboard - normalising moves the pieces to the corner and sizes the clipboard to them")
{
	RailClipboard c;
	c.w = 10;
	c.h = 10;
	c.tracks.push_back({4, 6, TRACK_X, RAIL});
	c.tracks.push_back({7, 5, TRACK_Y, RAIL});
	c.Normalise();
	CHECK(c.w == 4);
	CHECK(c.h == 2);
	CHECK(c.tracks[0].x == 3);
	CHECK(c.tracks[0].y == 0);

	RailClipboard empty;
	empty.w = 5;
	empty.Normalise();
	CHECK(empty.w == 0);
	CHECK(empty.Empty());
}

TEST_CASE("RailClipboard - the text form reads back the same clipboard")
{
	const RailClipboard c = Sample();
	std::string text = SerialiseRailClipboard(c);
	RailClipboard r;
	size_t start = 0;
	while (start < text.size()) {
		size_t eol = text.find('\n', start);
		ParseRailClipboardLine(r, std::string_view(text).substr(start, eol - start));
		start = eol + 1;
	}
	r.Sort();
	CHECK(r == c);

	/* Broken lines are refused. */
	RailClipboard b;
	b.w = 2;
	b.h = 2;
	CHECK_FALSE(ParseRailClipboardLine(b, "track 5 0 0 5241494c"));  // outside the size
	CHECK_FALSE(ParseRailClipboardLine(b, "track 0 0 9 5241494c"));  // no such track
	CHECK_FALSE(ParseRailClipboardLine(b, "track 0 0 0 RAIL"));      // label not in hex
	CHECK_FALSE(ParseRailClipboardLine(b, "signal 0 0 0 0 0 0 0 0")); // no signal in either direction
	CHECK_FALSE(ParseRailClipboardLine(b, "station 0 0"));
	CHECK(b.Empty());
}

TEST_CASE("RailClipboardHistory - keeps the last eight copies, newest first, and cycles through them")
{
	RailClipboardHistory h;
	CHECK(h.Current() == nullptr);
	for (uint16_t i = 1; i <= 10; i++) {
		RailClipboard c;
		c.w = i;
		c.h = 1;
		h.Push(c);
	}
	CHECK(h.Size() == RailClipboardHistory::MAX_ENTRIES);
	CHECK(h.Current()->w == 10);
	h.Cycle(1);
	CHECK(h.Current()->w == 9);
	h.Cycle(-2);
	CHECK(h.Current()->w == 3); // wraps to the oldest kept copy
	h.Cycle(1);
	CHECK(h.Current()->w == 10);
	RailClipboard n;
	n.w = 42;
	h.Push(n);
	CHECK(h.CurrentIndex() == 0);
	CHECK(h.Current()->w == 42);
	CHECK(h.Size() == RailClipboardHistory::MAX_ENTRIES);
}

TEST_CASE("RailPresetStore - slots of this game hide global ones, and other games do not see them")
{
	const std::string game_a = RailClipGameKey(0x1234, 7);
	const std::string game_b = RailClipGameKey(0x9999, 7);
	CHECK(game_a == "uid:00001234");
	CHECK(RailClipGameKey(0, 0xab) == "seed:000000ab");

	RailPresetStore s;
	RailClipboard c = Sample();
	s.Store(1, game_a, c, "global one", true);
	s.Store(2, game_a, c, "game one", false);
	CHECK(s.Visible(1, game_a)->name == "global one");
	CHECK(s.Visible(1, game_b)->name == "global one");
	CHECK(s.Visible(2, game_a)->name == "game one");
	CHECK(s.Visible(2, game_b) == nullptr);

	/* Switching a global slot to this game: other games do not see it any more. */
	CHECK(s.ToggleScope(1, game_a));
	CHECK(s.Visible(1, game_a) != nullptr);
	CHECK(s.Visible(1, game_b) == nullptr);

	/* A global preset under a preset of this game shows when that is cleared. */
	s.Store(3, game_b, c, "global three", true);
	s.Store(3, game_a, c, "ignored name", false); // slot 3 shows the global one in game a: it gets the clipboard
	CHECK(s.Visible(3, game_a)->name == "global three");
	CHECK(s.ToggleScope(3, game_a));
	CHECK(s.Visible(3, game_b) == nullptr);
	CHECK(s.Rename(3, game_a, "mine"));
	CHECK(s.Visible(3, game_a)->name == "mine");
	CHECK(s.Clear(3, game_a));
	CHECK(s.Visible(3, game_a) == nullptr);
	CHECK_FALSE(s.Clear(3, game_a));

	/* Back to global replaces a global preset of the same slot. */
	s.Store(4, game_a, c, "old global", true);
	s.ToggleScope(4, game_a);
	s.Store(4, game_b, c, "other global", true);
	CHECK(s.ToggleScope(4, game_a));
	CHECK(s.Visible(4, game_b)->name == "old global");
	CHECK(std::ranges::count_if(s.presets, [](const RailPreset &p) { return p.slot == 4; }) == 1);
}

TEST_CASE("RailPresetStore - the preset file reads back the same presets and keeps its version")
{
	RailPresetStore s;
	s.Store(1, "uid:00000001", Sample(), "Junction with a bridge", true);
	s.Store(9, "uid:00000001", TransformRailClipboard(Sample(), 1, false), "turned", false);
	std::string text = s.Serialise();
	CHECK(text.starts_with("sjgrpp_rail_presets 1\n"));

	RailPresetStore r = RailPresetStore::Parse(text);
	CHECK(r.file_version == RailPresetStore::FILE_VERSION);
	CHECK(r.presets == s.presets);

	/* Windows line ends, unknown lines of a newer version and a broken preset. */
	std::string newer = "sjgrpp_rail_presets 2\r\npreset 5 global  two  spaces\r\nsize 1 1\r\nfuture_piece 0 0\r\ntrack 0 0 0 5241494c\r\nend\r\npreset 0 global bad slot\r\nend\r\n";
	RailPresetStore n = RailPresetStore::Parse(newer);
	CHECK(n.file_version == 2);
	REQUIRE(n.presets.size() == 1);
	CHECK(n.presets[0].slot == 5);
	CHECK(n.presets[0].name == "two  spaces");
	CHECK(n.presets[0].clip.tracks.size() == 1);

	CHECK(RailPresetStore::Parse("not a preset file\n").presets.empty());
	CHECK(RailPresetStore::Parse("").file_version == 0);
}

TEST_CASE("PlanRailPaste - bridges first, then track in straight runs, depots, signals and signals of bridges")
{
	const RailClipboard c = Sample();
	std::vector<RailPasteStep> steps = PlanRailPaste(c, 100, 200);
	std::vector<RailPasteStep::Kind> kinds;
	for (const RailPasteStep &s : steps) kinds.push_back(s.kind);
	using K = RailPasteStep::Kind;
	CHECK(kinds == std::vector<K>{K::TunnelBridge, K::Track, K::Track, K::Track, K::Depot, K::Signal, K::Signal, K::TunnelBridgeSignal});

	/* Three X track in a row are one step from (100, 200) to (102, 200); the two Y track of another rail type another. */
	auto run = std::ranges::find_if(steps, [](const RailPasteStep &s) { return s.kind == K::Track && s.track == TRACK_X; });
	REQUIRE(run != steps.end());
	CHECK((run->x == 100 && run->y == 200 && run->ex == 102 && run->ey == 200));
	auto yrun = std::ranges::find_if(steps, [](const RailPasteStep &s) { return s.kind == K::Track && s.track == TRACK_Y; });
	REQUIRE(yrun != steps.end());
	CHECK((yrun->x == 103 && yrun->y == 201 && yrun->ex == 103 && yrun->ey == 202));
	CHECK(yrun->label == ELRL);

	/* The signals of the bridge are built from its entrance. */
	CHECK((steps.back().x == 104 && steps.back().y == 200 && steps.back().ex == 104 && steps.back().ey == 203));
}

TEST_CASE("RailPastePacing - multiplayer stays well below the server limits")
{
	RailPastePacing mp = GetRailPastePacing(true);
	/* The server takes 2 commands of a client per tick (commands_per_frame) and drops it at 16 waiting (max_commands_in_queue). */
	CHECK(mp.commands_per_tick <= 1);
	CHECK(mp.ticks_per_command >= 2);
	CHECK(mp.max_in_flight <= 4);
	RailPastePacing sp = GetRailPastePacing(false);
	CHECK(sp.commands_per_tick > mp.commands_per_tick);
}
