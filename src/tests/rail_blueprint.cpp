/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_blueprint.cpp Tests of copy and paste of railways: rotation, the text form, the order of building and the presets. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../rail_blueprint.h"
#include "../rail_blueprint_func.h"
#include "../rail_blueprint_store.h"
#include "../core/format.hpp"
#include "../direction_func.h"
#include "../signal_type.h"
#include "../track_func.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>

static constexpr uint32_t RAIL = 0x5241494C; // 'RAIL'
static constexpr uint32_t ELRL = 0x454C524C; // 'ELRL'

static RailBlueprintItem TrackItem(uint16_t x, uint16_t y, Track track, uint8_t railtype = 0)
{
	RailBlueprintItem item;
	item.type = RailBlueprintItemType::Track;
	item.x = x;
	item.y = y;
	item.dir = track;
	item.railtype = railtype;
	return item;
}

static RailBlueprintItem SignalItem(uint16_t x, uint16_t y, Track track, uint8_t dirs, SignalType type = SignalType::Path, SignalVariant variant = SignalVariant::Electric)
{
	RailBlueprintItem item;
	item.type = RailBlueprintItemType::Signal;
	item.x = x;
	item.y = y;
	item.dir = track;
	item.sig_type = to_underlying(type);
	item.sig_variant = to_underlying(variant);
	item.sig_dirs = dirs;
	return item;
}

static RailBlueprintItem DepotItem(uint16_t x, uint16_t y, DiagDirection dir)
{
	RailBlueprintItem item;
	item.type = RailBlueprintItemType::Depot;
	item.x = x;
	item.y = y;
	item.dir = to_underlying(dir);
	return item;
}

static RailBlueprintItem SpanItem(RailBlueprintItemType type, uint16_t x, uint16_t y, DiagDirection dir, uint16_t length, uint8_t bridge_type = 0)
{
	RailBlueprintItem item;
	item.type = type;
	item.x = x;
	item.y = y;
	item.dir = to_underlying(dir);
	item.length = length;
	item.bridge_type = bridge_type;
	return item;
}

/** A blueprint with one of everything, 6 tiles along X and 4 along Y. */
static RailBlueprint Sample()
{
	RailBlueprint bp;
	bp.name = "Sample";
	bp.width = 6;
	bp.height = 4;
	bp.railtypes = {RAIL, ELRL};
	bp.items = {
		TrackItem(0, 0, TRACK_X),
		TrackItem(1, 0, TRACK_X, 1),
		TrackItem(1, 0, TRACK_LOWER, 1),
		TrackItem(1, 1, TRACK_UPPER),
		TrackItem(2, 2, TRACK_Y),
		TrackItem(3, 3, TRACK_LEFT),
		TrackItem(3, 3, TRACK_RIGHT),
		SignalItem(0, 0, TRACK_X, 1),
		SignalItem(2, 2, TRACK_Y, 3, SignalType::Block, SignalVariant::Semaphore),
		SignalItem(3, 3, TRACK_LEFT, 2, SignalType::PathOneWay),
		SignalItem(3, 3, TRACK_RIGHT, 1, SignalType::Entry),
		SignalItem(1, 1, TRACK_UPPER, 2),
		SignalItem(1, 0, TRACK_LOWER, 1),
		DepotItem(5, 0, DiagDirection::SW),
		DepotItem(0, 3, DiagDirection::NE),
		SpanItem(RailBlueprintItemType::Bridge, 2, 1, DiagDirection::SW, 3, 4),
		SpanItem(RailBlueprintItemType::Tunnel, 4, 3, DiagDirection::NW, 2),
	};
	bp.Normalise();
	REQUIRE(bp.IsValid());
	return bp;
}

static const RailBlueprintItem *FindItem(const RailBlueprint &bp, RailBlueprintItemType type, uint16_t x, uint16_t y, int dir = -1)
{
	for (const RailBlueprintItem &item : bp.items) {
		if (item.type == type && item.x == x && item.y == y && (dir < 0 || item.dir == dir)) return &item;
	}
	return nullptr;
}

/** The lines of the drawing of a blueprint turned a quarter turn clockwise. */
static std::vector<RailBlueprintSketchLine> TurnSketch(std::vector<RailBlueprintSketchLine> lines, uint16_t width)
{
	for (RailBlueprintSketchLine &line : lines) {
		/* A point (x, y) of a blueprint of this width goes to (y, 4 * width - x), in quarter tiles. */
		const int16_t x1 = line.y1, y1 = static_cast<int16_t>(4 * width - line.x1);
		const int16_t x2 = line.y2, y2 = static_cast<int16_t>(4 * width - line.x2);
		line.x1 = x1;
		line.y1 = y1;
		line.x2 = x2;
		line.y2 = y2;
	}
	return lines;
}

/** Lines in a fixed order, to compare two drawings. */
static std::vector<RailBlueprintSketchLine> Canonical(std::vector<RailBlueprintSketchLine> lines)
{
	for (RailBlueprintSketchLine &line : lines) {
		/* Track, bridges and tunnels have no direction; depots and signals do. */
		const bool directed = line.kind == RailBlueprintSketchKind::Depot || line.kind == RailBlueprintSketchKind::Signal;
		if (!directed && std::pair(line.x1, line.y1) > std::pair(line.x2, line.y2)) {
			std::swap(line.x1, line.x2);
			std::swap(line.y1, line.y2);
		}
	}
	std::ranges::sort(lines);
	return lines;
}

TEST_CASE("Rail blueprint - a quarter turn of a track is the turn of where it leads")
{
	/* What the game itself says about tracks decides: the edge a train leaves a tile by turns from NE to SE to SW to NW. */
	for (Trackdir td : {TRACKDIR_X_NE, TRACKDIR_Y_SE, TRACKDIR_UPPER_E, TRACKDIR_LOWER_E, TRACKDIR_LEFT_S, TRACKDIR_RIGHT_S,
			TRACKDIR_X_SW, TRACKDIR_Y_NW, TRACKDIR_UPPER_W, TRACKDIR_LOWER_W, TRACKDIR_LEFT_N, TRACKDIR_RIGHT_N}) {
		const Trackdir turned = RotateRailBlueprintTrackdir(td);
		REQUIRE(IsValidTrackdir(turned));
		CHECK(TrackdirToExitdir(turned) == ChangeDiagDir(TrackdirToExitdir(td), DiagDirDiff::Right90));
		/* The way back turns the same way, so a track keeps both its ends. */
		CHECK(RotateRailBlueprintTrackdir(ReverseTrackdir(td)) == ReverseTrackdir(turned));
		CHECK(TrackdirToTrack(turned) == RotateRailBlueprintTrack(TrackdirToTrack(td)));

		Trackdir full = td;
		for (int i = 0; i < 4; i++) full = RotateRailBlueprintTrackdir(full);
		CHECK(full == td);
	}

	CHECK(RotateRailBlueprintTrack(TRACK_X) == TRACK_Y);
	CHECK(RotateRailBlueprintTrack(TRACK_Y) == TRACK_X);
	CHECK(RotateRailBlueprintTrack(TRACK_UPPER) == TRACK_RIGHT);
	CHECK(RotateRailBlueprintTrack(TRACK_RIGHT) == TRACK_LOWER);
	CHECK(RotateRailBlueprintTrack(TRACK_LOWER) == TRACK_LEFT);
	CHECK(RotateRailBlueprintTrack(TRACK_LEFT) == TRACK_UPPER);
	CHECK(RotateRailBlueprintTrack(INVALID_TRACK) == INVALID_TRACK);
	CHECK(RotateRailBlueprintTrackdir(INVALID_TRACKDIR) == INVALID_TRACKDIR);
}

TEST_CASE("Rail blueprint - one quarter turn clockwise")
{
	const RailBlueprint bp = Sample();
	const RailBlueprint turned = bp.Rotated(1);

	REQUIRE(turned.IsValid());
	CHECK(turned.width == 4);
	CHECK(turned.height == 6);
	CHECK(turned.CountPieces() == bp.CountPieces());
	CHECK(turned.railtypes == bp.railtypes);

	/* A tile (x, y) of a blueprint 6 wide goes to (y, 5 - x). */
	CHECK(FindItem(turned, RailBlueprintItemType::Track, 0, 5, TRACK_Y) != nullptr);
	const RailBlueprintItem *track = FindItem(turned, RailBlueprintItemType::Track, 0, 4, TRACK_LEFT);
	REQUIRE(track != nullptr);
	CHECK(track->railtype == 1);
	CHECK(FindItem(turned, RailBlueprintItemType::Track, 1, 4, TRACK_RIGHT) != nullptr);
	CHECK(FindItem(turned, RailBlueprintItemType::Track, 2, 3, TRACK_X) != nullptr);
	CHECK(FindItem(turned, RailBlueprintItemType::Track, 3, 2, TRACK_UPPER) != nullptr);
	CHECK(FindItem(turned, RailBlueprintItemType::Track, 3, 2, TRACK_LOWER) != nullptr);

	/* Signals: a signal for trains to the north east is one for trains to the south east now, the first direction of
	 * its new track. One for both directions stays one for both. */
	const RailBlueprintItem *signal = FindItem(turned, RailBlueprintItemType::Signal, 0, 5);
	REQUIRE(signal != nullptr);
	CHECK(signal->GetTrack() == TRACK_Y);
	CHECK(signal->sig_dirs == 1);
	CHECK(signal->sig_type == to_underlying(SignalType::Path));

	signal = FindItem(turned, RailBlueprintItemType::Signal, 2, 3);
	REQUIRE(signal != nullptr);
	CHECK(signal->GetTrack() == TRACK_X);
	CHECK(signal->sig_dirs == 3);
	CHECK(signal->sig_type == to_underlying(SignalType::Block));
	CHECK(signal->sig_variant == to_underlying(SignalVariant::Semaphore));

	/* Left track, signal for trains to the north: upper track, trains to the east, its first direction. */
	signal = FindItem(turned, RailBlueprintItemType::Signal, 3, 2, TRACK_UPPER);
	REQUIRE(signal != nullptr);
	CHECK(signal->sig_dirs == 1);
	CHECK(signal->sig_type == to_underlying(SignalType::PathOneWay));

	/* Right track, signal for trains to the south: lower track, trains to the west, its second direction. */
	signal = FindItem(turned, RailBlueprintItemType::Signal, 3, 2, TRACK_LOWER);
	REQUIRE(signal != nullptr);
	CHECK(signal->sig_dirs == 2);
	CHECK(signal->sig_type == to_underlying(SignalType::Entry));

	/* Depots: the exit turns from south west to north west, and from north east to south east. */
	const RailBlueprintItem *depot = FindItem(turned, RailBlueprintItemType::Depot, 0, 0);
	REQUIRE(depot != nullptr);
	CHECK(depot->GetDiagDir() == DiagDirection::NW);
	depot = FindItem(turned, RailBlueprintItemType::Depot, 3, 5);
	REQUIRE(depot != nullptr);
	CHECK(depot->GetDiagDir() == DiagDirection::SE);

	/* The bridge from (2,1) to (5,1) along X runs from (1,3) to (1,0) along Y now. */
	const RailBlueprintItem *bridge = FindItem(turned, RailBlueprintItemType::Bridge, 1, 3);
	REQUIRE(bridge != nullptr);
	CHECK(bridge->GetDiagDir() == DiagDirection::NW);
	CHECK(bridge->length == 3);
	CHECK(bridge->bridge_type == 4);
	CHECK(bridge->EndX() == 1);
	CHECK(bridge->EndY() == 0);

	/* The tunnel from (4,3) to (4,1) along Y runs from (3,1) to (1,1) along X now. */
	const RailBlueprintItem *tunnel = FindItem(turned, RailBlueprintItemType::Tunnel, 3, 1);
	REQUIRE(tunnel != nullptr);
	CHECK(tunnel->GetDiagDir() == DiagDirection::NE);
	CHECK(tunnel->EndX() == 1);
	CHECK(tunnel->EndY() == 1);
}

TEST_CASE("Rail blueprint - all four turns")
{
	const RailBlueprint bp = Sample();

	CHECK(bp.Rotated(0) == bp);
	CHECK(bp.Rotated(4) == bp);
	CHECK(bp.Rotated(1).Rotated(1) == bp.Rotated(2));
	CHECK(bp.Rotated(2).Rotated(1) == bp.Rotated(3));
	CHECK(bp.Rotated(3).Rotated(1) == bp);
	CHECK(bp.Rotated(5) == bp.Rotated(1));
	CHECK_FALSE(bp.Rotated(1) == bp);
	CHECK_FALSE(bp.Rotated(2) == bp);

	/* Each turn has to be the drawing of the blueprint turned as a picture: every track, signal side, depot exit and
	 * bridge and tunnel is a line there, so nothing can point the wrong way without this failing. */
	RailBlueprint current = bp;
	for (uint turn = 1; turn <= 4; turn++) {
		const std::vector<RailBlueprintSketchLine> expected = Canonical(TurnSketch(SketchRailBlueprint(current), current.width));
		current = current.Rotated(1);
		INFO("turn " << turn);
		REQUIRE(current.IsValid());
		CHECK(current == bp.Rotated(turn));
		CHECK(current.width == ((turn % 2) == 1 ? bp.height : bp.width));
		CHECK(current.height == ((turn % 2) == 1 ? bp.width : bp.height));
		CHECK(Canonical(SketchRailBlueprint(current)) == expected);
	}

	/* Half a turn: a tile (x, y) goes to (5 - x, 3 - y), tracks along an axis stay, the others swap sides. */
	const RailBlueprint half = bp.Rotated(2);
	CHECK(FindItem(half, RailBlueprintItemType::Track, 5, 3, TRACK_X) != nullptr);
	CHECK(FindItem(half, RailBlueprintItemType::Track, 4, 2, TRACK_LOWER) != nullptr);
	CHECK(FindItem(half, RailBlueprintItemType::Track, 2, 0, TRACK_RIGHT) != nullptr);
	const RailBlueprintItem *signal = FindItem(half, RailBlueprintItemType::Signal, 5, 3);
	REQUIRE(signal != nullptr);
	CHECK(signal->sig_dirs == 2); // for trains to the south west now
	const RailBlueprintItem *depot = FindItem(half, RailBlueprintItemType::Depot, 0, 3);
	REQUIRE(depot != nullptr);
	CHECK(depot->GetDiagDir() == DiagDirection::NE);
	const RailBlueprintItem *bridge = FindItem(half, RailBlueprintItemType::Bridge, 3, 2);
	REQUIRE(bridge != nullptr);
	CHECK(bridge->GetDiagDir() == DiagDirection::NE);
	CHECK(bridge->EndX() == 0);
}

TEST_CASE("Rail blueprint - drawing")
{
	RailBlueprint bp;
	bp.width = 2;
	bp.height = 1;
	bp.railtypes = {RAIL};
	bp.items = {TrackItem(1, 0, TRACK_X), SignalItem(1, 0, TRACK_X, 3), DepotItem(0, 0, DiagDirection::SW)};
	bp.Normalise();

	const std::vector<RailBlueprintSketchLine> lines = Canonical(SketchRailBlueprint(bp));
	const std::vector<RailBlueprintSketchLine> expected = Canonical({
		{RailBlueprintSketchKind::Track, 4, 2, 8, 2},
		{RailBlueprintSketchKind::Signal, 6, 2, 6, 3},
		{RailBlueprintSketchKind::Signal, 6, 2, 6, 1},
		{RailBlueprintSketchKind::Depot, 2, 2, 4, 2},
	});
	CHECK(lines == expected);
}

TEST_CASE("Rail blueprint - order of building")
{
	CHECK(GetRailBlueprintPasteStage(RailBlueprintItemType::Bridge) < GetRailBlueprintPasteStage(RailBlueprintItemType::Track));
	CHECK(GetRailBlueprintPasteStage(RailBlueprintItemType::Tunnel) < GetRailBlueprintPasteStage(RailBlueprintItemType::Track));
	CHECK(GetRailBlueprintPasteStage(RailBlueprintItemType::Track) == GetRailBlueprintPasteStage(RailBlueprintItemType::Depot));
	CHECK(GetRailBlueprintPasteStage(RailBlueprintItemType::Track) < GetRailBlueprintPasteStage(RailBlueprintItemType::Signal));

	const RailBlueprint bp = Sample();
	const std::vector<uint32_t> order = GetRailBlueprintPasteOrder(bp);
	REQUIRE(order.size() == bp.items.size());

	std::vector<uint32_t> sorted = order;
	std::ranges::sort(sorted);
	for (uint32_t i = 0; i < sorted.size(); i++) CHECK(sorted[i] == i);

	uint stage = 0;
	for (uint32_t index : order) {
		const uint s = GetRailBlueprintPasteStage(bp.items[index].type);
		CHECK(s >= stage);
		stage = s;
	}
	CHECK(bp.items[order.front()].IsSpan());
	CHECK(bp.items[order.back()].type == RailBlueprintItemType::Signal);
}

TEST_CASE("Rail blueprint - pacing stays below what a server allows")
{
	/* The defaults of network.commands_per_frame and network.max_commands_in_queue of a server. */
	static constexpr uint SERVER_COMMANDS_PER_FRAME = 2;
	static constexpr uint SERVER_MAX_COMMANDS_IN_QUEUE = 16;
	CHECK(RAIL_PASTE_NETWORK_PER_STEP < SERVER_COMMANDS_PER_FRAME);
	CHECK(RAIL_PASTE_MAX_IN_FLIGHT * 2 <= SERVER_MAX_COMMANDS_IN_QUEUE / 2);
	CHECK(RAIL_PASTE_INTERVAL_MS >= 27); // a game tick
}

TEST_CASE("Rail blueprint - text form round trip")
{
	const RailBlueprint bp = Sample();
	const std::string text = EncodeRailBlueprint(bp);

	CHECK(text.starts_with(RAIL_BLUEPRINT_TEXT_PREFIX));
	CHECK(text.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == std::string::npos);
	/* Compact: a few characters per piece. */
	CHECK(text.size() < bp.items.size() * 12 + 40);

	std::string error;
	auto decoded = DecodeRailBlueprint(text, &error);
	INFO(error);
	REQUIRE(decoded.has_value());
	CHECK(*decoded == bp);
	CHECK(decoded->name == "Sample");

	/* Every turn survives it too. */
	for (uint turn = 1; turn < 4; turn++) {
		const RailBlueprint turned = bp.Rotated(turn);
		auto again = DecodeRailBlueprint(EncodeRailBlueprint(turned));
		REQUIRE(again.has_value());
		CHECK(*again == turned);
	}

	/* Chat programs wrap long lines and add spaces. */
	std::string wrapped = "  \n";
	for (size_t i = 0; i < text.size(); i++) {
		wrapped.push_back(text[i]);
		if (i % 20 == 19) wrapped += "\r\n ";
	}
	wrapped += "\t\n";
	decoded = DecodeRailBlueprint(wrapped);
	REQUIRE(decoded.has_value());
	CHECK(*decoded == bp);

	/* The largest coordinates and a name with other characters than ASCII. */
	RailBlueprint big;
	big.name = "Zaj\xC4\x99zdnia p\xC3\xB3\xC5\x82noc";
	big.width = RAIL_BLUEPRINT_MAX_SIZE;
	big.height = RAIL_BLUEPRINT_MAX_SIZE;
	big.railtypes = {RAIL};
	big.items = {TrackItem(RAIL_BLUEPRINT_MAX_SIZE - 1, RAIL_BLUEPRINT_MAX_SIZE - 1, TRACK_RIGHT), SpanItem(RailBlueprintItemType::Bridge, 0, 200, DiagDirection::SW, RAIL_BLUEPRINT_MAX_SIZE - 1, 12)};
	big.Normalise();
	REQUIRE(big.IsValid());
	decoded = DecodeRailBlueprint(EncodeRailBlueprint(big));
	REQUIRE(decoded.has_value());
	CHECK(*decoded == big);
}

TEST_CASE("Rail blueprint - text that is not a blueprint is refused")
{
	const RailBlueprint bp = Sample();
	const std::string text = EncodeRailBlueprint(bp);
	std::string error;

	CHECK_FALSE(DecodeRailBlueprint("").has_value());
	CHECK_FALSE(DecodeRailBlueprint("   \n").has_value());
	CHECK_FALSE(DecodeRailBlueprint("hello", &error).has_value());
	CHECK(error == "not a blueprint");
	CHECK_FALSE(DecodeRailBlueprint("SJRB1-", &error).has_value());
	CHECK(error == "too short");
	CHECK_FALSE(DecodeRailBlueprint("SJRB1-AAAA", &error).has_value());
	CHECK_FALSE(DecodeRailBlueprint("https://example.com/SJRB1-AAAAAAAAAAAAAAAA").has_value());

	/* A blueprint of a later format is told apart, so the player can be told to update. */
	CHECK_FALSE(DecodeRailBlueprint("SJRB2-" + text.substr(RAIL_BLUEPRINT_TEXT_PREFIX.size()), &error).has_value());
	CHECK(error == "unknown version");

	/* Characters that are not part of the alphabet. */
	CHECK_FALSE(DecodeRailBlueprint(text + "!", &error).has_value());
	CHECK(error == "bad characters");
	CHECK_FALSE(DecodeRailBlueprint(text + "=").has_value());
	std::string other = text;
	other[10] = '*';
	CHECK_FALSE(DecodeRailBlueprint(other).has_value());
	other = text;
	other[12] = '\0';
	CHECK_FALSE(DecodeRailBlueprint(other).has_value());

	/* Cut off anywhere. */
	for (size_t length = 0; length < text.size(); length++) {
		INFO("length " << length);
		CHECK_FALSE(DecodeRailBlueprint(std::string_view{text}.substr(0, length)).has_value());
	}

	/* Text added at the end. */
	CHECK_FALSE(DecodeRailBlueprint(text + "AAAA").has_value());
	CHECK_FALSE(DecodeRailBlueprint(text + text).has_value());

	/* Any single character changed: the checksum notices, and whatever is taken is a blueprint that can be built. */
	uint accepted = 0;
	for (size_t i = RAIL_BLUEPRINT_TEXT_PREFIX.size(); i < text.size(); i++) {
		for (char c : {'A', 'z', '_', '7'}) {
			if (text[i] == c) continue;
			other = text;
			other[i] = c;
			auto decoded = DecodeRailBlueprint(other);
			if (decoded.has_value()) {
				accepted++;
				CHECK(decoded->IsValid());
			}
		}
	}
	CHECK(accepted == 0);

	/* Too long to even look at. */
	std::string huge{RAIL_BLUEPRINT_TEXT_PREFIX};
	huge.append(RAIL_BLUEPRINT_MAX_TEXT_LENGTH, 'A');
	CHECK_FALSE(DecodeRailBlueprint(huge, &error).has_value());
	CHECK(error == "too long");
}

TEST_CASE("Rail blueprint - text with a good checksum and bad content is refused")
{
	/* EncodeRailBlueprint() writes what it is given, so this is what somebody who knows the format could send. */
	auto refused = [](const RailBlueprint &bad) {
		REQUIRE_FALSE(bad.IsValid());
		return !DecodeRailBlueprint(EncodeRailBlueprint(bad)).has_value();
	};
	const RailBlueprint good = Sample();
	REQUIRE(DecodeRailBlueprint(EncodeRailBlueprint(good)).has_value());

	RailBlueprint bad = good;
	bad.width = 0;
	CHECK(refused(bad));

	bad = good;
	bad.width = RAIL_BLUEPRINT_MAX_SIZE + 1;
	CHECK(refused(bad));

	bad = good;
	bad.height = 3; // pieces at y 3 are outside now
	CHECK(refused(bad));

	bad = good;
	bad.items.clear();
	CHECK(refused(bad));

	bad = good;
	bad.items[0].x = 6;
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(TrackItem(0, 0, static_cast<Track>(6)));
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(TrackItem(0, 0, TRACK_X, 2)); // rail type that is not in the list
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(DepotItem(1, 1, static_cast<DiagDirection>(4)));
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(SignalItem(0, 0, TRACK_X, 0)); // a signal for no direction
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(SignalItem(0, 0, TRACK_X, 4));
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(SignalItem(0, 0, TRACK_X, 1, SignalType::End));
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(SignalItem(0, 0, TRACK_X, 1, SignalType::Path, SignalVariant::End));
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(SpanItem(RailBlueprintItemType::Bridge, 4, 0, DiagDirection::SW, 2)); // ends at x 6
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(SpanItem(RailBlueprintItemType::Tunnel, 1, 0, DiagDirection::NE, 2)); // ends before x 0
	CHECK(refused(bad));

	bad = good;
	bad.items.push_back(SpanItem(RailBlueprintItemType::Tunnel, 1, 1, DiagDirection::NW, 0)); // both ends on one tile
	CHECK(refused(bad));

	bad = good;
	RailBlueprintItem unknown = TrackItem(0, 0, TRACK_X);
	unknown.type = RailBlueprintItemType::End;
	bad.items.push_back(unknown);
	CHECK(refused(bad));

	bad = good;
	bad.railtypes.assign(RAIL_BLUEPRINT_MAX_RAILTYPES + 1, RAIL);
	CHECK(refused(bad));

	/* More pieces than a blueprint may have. */
	bad = good;
	bad.width = RAIL_BLUEPRINT_MAX_SIZE;
	bad.height = RAIL_BLUEPRINT_MAX_SIZE;
	bad.items.clear();
	for (uint i = 0; i <= RAIL_BLUEPRINT_MAX_ITEMS; i++) {
		bad.items.push_back(TrackItem(i % RAIL_BLUEPRINT_MAX_SIZE, i / RAIL_BLUEPRINT_MAX_SIZE, TRACK_X));
	}
	CHECK(refused(bad));
	bad.items.pop_back();
	CHECK(bad.IsValid());
	CHECK(DecodeRailBlueprint(EncodeRailBlueprint(bad)).has_value());
}

TEST_CASE("Rail blueprint - names")
{
	CHECK(SanitiseRailBlueprintName("  Station throat  ") == "Station throat");
	CHECK(SanitiseRailBlueprintName("two\nlines\tand a tab") == "two lines and a tab");
	CHECK(SanitiseRailBlueprintName("") == "");
	CHECK(SanitiseRailBlueprintName("   ") == "");
	CHECK(SanitiseRailBlueprintName(std::string(RAIL_BLUEPRINT_MAX_NAME_CHARS + 20, 'x')).size() == RAIL_BLUEPRINT_MAX_NAME_CHARS);

	/* Cut at whole characters. */
	std::string wide;
	for (uint i = 0; i < RAIL_BLUEPRINT_MAX_NAME_CHARS + 5; i++) wide += "\xC5\x82";
	const std::string cut = SanitiseRailBlueprintName(wide);
	CHECK(cut.size() == RAIL_BLUEPRINT_MAX_NAME_CHARS * 2);
	CHECK(cut == wide.substr(0, RAIL_BLUEPRINT_MAX_NAME_CHARS * 2));

	/* A name in a text form is cleaned like any other. */
	RailBlueprint bp = Sample();
	bp.name = "  evil\nname  ";
	auto decoded = DecodeRailBlueprint(EncodeRailBlueprint(bp));
	REQUIRE(decoded.has_value());
	CHECK(decoded->name == "evil name");
}

TEST_CASE("Rail blueprint - id of a game")
{
	CHECK(MakeRailBlueprintGameKey(1, 2) == 0x0000000100000002ULL);
	CHECK(MakeRailBlueprintGameKey(0xDEADBEEF, 0x12345678) == 0xDEADBEEF12345678ULL);
	CHECK(MakeRailBlueprintGameKey(1, 2) != MakeRailBlueprintGameKey(2, 1));
	CHECK(MakeRailBlueprintGameKey(7, 1) != MakeRailBlueprintGameKey(7, 2));
	/* 0 stands for the global presets, so no game has it. */
	CHECK(MakeRailBlueprintGameKey(0, 0) != 0);
}

static RailBlueprintPreset Preset(uint32_t id, std::string name, uint64_t game_key, std::string folder = {}, int64_t created = 0, uint turn = 0)
{
	RailBlueprintPreset preset;
	preset.id = id;
	preset.name = std::move(name);
	preset.folder = std::move(folder);
	preset.game_key = game_key;
	preset.created = created;
	preset.blueprint = Sample().Rotated(turn);
	preset.blueprint.name.clear();
	return preset;
}

static std::vector<uint32_t> Ids(const std::vector<const RailBlueprintPreset *> &list)
{
	std::vector<uint32_t> ids;
	for (const RailBlueprintPreset *preset : list) ids.push_back(preset->id);
	return ids;
}

TEST_CASE("Rail blueprint presets - file round trip")
{
	const std::vector<RailBlueprintPreset> presets = {
		Preset(1, "Terminus", 0, "Stations", 1700000000),
		Preset(2, "Junction = 4 way [fast]", 0x1122334455667788ULL, "", 1700000100, 1),
		Preset(3, "Depot row", 0xFFFFFFFFFFFFFFFFULL, "Yards", 1700000200, 2),
	};
	const std::string text = SerialiseRailBlueprintPresets(presets);
	CHECK(text.starts_with("SJGRPP rail blueprints, version 1\n"));

	auto parsed = ParseRailBlueprintPresets(text);
	REQUIRE(parsed.has_value());
	REQUIRE(parsed->size() == presets.size());
	for (size_t i = 0; i < presets.size(); i++) {
		INFO("preset " << i);
		CHECK((*parsed)[i].name == presets[i].name);
		CHECK((*parsed)[i].folder == presets[i].folder);
		CHECK((*parsed)[i].game_key == presets[i].game_key);
		CHECK((*parsed)[i].created == presets[i].created);
		CHECK((*parsed)[i].blueprint == presets[i].blueprint);
	}

	/* Windows line ends, and keys of a later build. */
	std::string crlf;
	for (char c : text) {
		if (c == '\n') {
			crlf += "\r\ncolour=7\r\n";
		} else {
			crlf.push_back(c);
		}
	}
	parsed = ParseRailBlueprintPresets(crlf);
	REQUIRE(parsed.has_value());
	REQUIRE(parsed->size() == 3);
	CHECK((*parsed)[1].name == "Junction = 4 way [fast]");
	CHECK((*parsed)[2].blueprint == presets[2].blueprint);

	/* No file yet. */
	parsed = ParseRailBlueprintPresets("");
	REQUIRE(parsed.has_value());
	CHECK(parsed->empty());

	/* A file of a later version, or something else altogether, is not read (and so not written over). */
	CHECK_FALSE(ParseRailBlueprintPresets("SJGRPP rail blueprints, version 2\n[preset]\nname=x\n").has_value());
	CHECK_FALSE(ParseRailBlueprintPresets("[preset]\nname=x\n").has_value());
	CHECK_FALSE(ParseRailBlueprintPresets("garbage").has_value());

	/* One damaged preset does not cost the others. */
	std::string damaged = text;
	const size_t data = damaged.find("data=", damaged.find("Junction"));
	REQUIRE(data != std::string::npos);
	damaged[data + 20] = damaged[data + 20] == 'A' ? 'B' : 'A';
	parsed = ParseRailBlueprintPresets(damaged);
	REQUIRE(parsed.has_value());
	REQUIRE(parsed->size() == 2);
	CHECK((*parsed)[0].name == "Terminus");
	CHECK((*parsed)[1].name == "Depot row");
}

TEST_CASE("Rail blueprint presets - what a game lists")
{
	static constexpr uint64_t GAME_A = 0xAAAA000000000001ULL;
	static constexpr uint64_t GAME_B = 0xBBBB000000000002ULL;
	const std::vector<RailBlueprintPreset> presets = {
		Preset(1, "terminus east", 0, "Stations", 300),
		Preset(2, "Junction", GAME_A, "", 100),
		Preset(3, "depot row", GAME_B, "Yards", 200),
		Preset(4, "Terminus west", GAME_A, "Stations", 400, 1),
		Preset(5, "Bridge", 0, "", 50),
	};

	RailBlueprintListFilter filter;
	filter.game_key = GAME_A;
	/* All: the global ones and the ones of this game, never the ones of another game. By name, whatever the case. */
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{5, 2, 1, 4});

	filter.scope = RailBlueprintScope::Global;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{5, 1});
	filter.scope = RailBlueprintScope::Game;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{2, 4});

	filter.game_key = GAME_B;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{3});
	filter.scope = RailBlueprintScope::All;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{5, 3, 1});

	/* A game without presets of its own. */
	filter.game_key = 0x1234;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{5, 1});
	filter.scope = RailBlueprintScope::Game;
	CHECK(ListRailBlueprintPresets(presets, filter).empty());

	/* Text in the name, whatever the case. */
	filter = {};
	filter.game_key = GAME_A;
	filter.name = "TERMINUS";
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{1, 4});
	filter.name = "WeSt";
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{4});
	filter.name = "nothing like it";
	CHECK(ListRailBlueprintPresets(presets, filter).empty());

	/* Folders. */
	filter.name.clear();
	filter.folder = "Stations";
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{1, 4});
	filter.folder = "";
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{5, 2});
	filter.folder = "Yards"; // only in another game
	CHECK(ListRailBlueprintPresets(presets, filter).empty());
	CHECK(ListRailBlueprintFolders(presets, GAME_A) == std::vector<std::string>{"Stations"});
	CHECK(ListRailBlueprintFolders(presets, GAME_B) == std::vector<std::string>{"Stations", "Yards"});

	/* Sorting. */
	filter.folder.reset();
	filter.descending = true;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{4, 1, 2, 5});
	filter.sort = RailBlueprintSort::Date;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{4, 1, 2, 5});
	filter.descending = false;
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{5, 2, 1, 4});
	filter.sort = RailBlueprintSort::Size; // one of them is turned, the area is the same: by name
	CHECK(Ids(ListRailBlueprintPresets(presets, filter)) == std::vector<uint32_t>{5, 2, 1, 4});
}

/** A file for the presets of a test, removed afterwards. */
struct TempPresetFile {
	std::filesystem::path path;

	TempPresetFile()
	{
		/* The tests may run at the same time, each in its own process: a counter or the time is not enough. */
		static int counter = 0;
		std::random_device random;
		this->path = std::filesystem::temp_directory_path() / fmt::format("sjgrpp_rail_blueprints_test_{:08x}{:08x}_{}.txt", random(), random(), counter++);
		std::error_code ec;
		std::filesystem::remove(this->path, ec);
	}

	~TempPresetFile()
	{
		std::error_code ec;
		std::filesystem::remove(this->path, ec);
		std::filesystem::remove(this->path.string() + ".tmp", ec);
	}

	std::string Name() const { return this->path.string(); }
};

TEST_CASE("Rail blueprint presets - save, rename, move, copy, folder and delete are kept in the file")
{
	static constexpr uint64_t GAME = 0x00C0FFEE00000042ULL;
	TempPresetFile file;
	const RailBlueprint bp = Sample();

	{
		RailBlueprintStore store;
		store.SetPath(file.Name());
		CHECK(store.Presets().empty());

		const uint32_t global_id = store.Add("Terminus", "", 0, bp);
		const uint32_t game_id = store.Add("  Junction  ", "Lines", GAME, bp.Rotated(1));
		REQUIRE(global_id != 0);
		REQUIRE(game_id != 0);
		CHECK(global_id != game_id);
		CHECK(store.Find(game_id)->name == "Junction");
		CHECK(store.Find(game_id)->created > 0);

		/* What cannot be a preset. */
		CHECK(store.Add("", "", 0, bp) == 0);
		CHECK(store.Add("   ", "", 0, bp) == 0);
		CHECK(store.Add("Empty", "", 0, RailBlueprint{}) == 0);
		CHECK(store.Presets().size() == 2);
	}

	{
		/* Another session of the program. */
		RailBlueprintStore store;
		store.SetPath(file.Name());
		REQUIRE(store.Presets().size() == 2);
		const RailBlueprintPreset *terminus = &store.Presets()[0];
		const RailBlueprintPreset *junction = &store.Presets()[1];
		CHECK(terminus->name == "Terminus");
		CHECK(terminus->IsGlobal());
		CHECK(terminus->blueprint.items == bp.items);
		CHECK(junction->name == "Junction");
		CHECK(junction->folder == "Lines");
		CHECK(junction->game_key == GAME);
		CHECK(junction->blueprint.items == bp.Rotated(1).items);
		const uint32_t tid = terminus->id;
		const uint32_t jid = junction->id;

		CHECK(store.Rename(tid, "Terminus, 4 tracks"));
		CHECK_FALSE(store.Rename(tid, "  "));
		CHECK_FALSE(store.Rename(9999, "x"));
		CHECK(store.SetFolder(tid, "Stations"));
		CHECK(store.SetGameKey(jid, 0));    // this game -> global
		CHECK(store.SetGameKey(tid, GAME)); // global -> this game
		const uint32_t copy = store.CopyToGameKey(tid, 0);
		REQUIRE(copy != 0);
		CHECK(copy != tid);
		CHECK(store.CopyToGameKey(9999, 0) == 0);
		CHECK_FALSE(store.Remove(9999));
	}

	{
		RailBlueprintStore store;
		store.SetPath(file.Name());
		REQUIRE(store.Presets().size() == 3);
		CHECK(store.Presets()[0].name == "Terminus, 4 tracks");
		CHECK(store.Presets()[0].folder == "Stations");
		CHECK(store.Presets()[0].game_key == GAME);
		CHECK(store.Presets()[1].name == "Junction");
		CHECK(store.Presets()[1].IsGlobal());
		CHECK(store.Presets()[2].name == "Terminus, 4 tracks");
		CHECK(store.Presets()[2].folder == "Stations");
		CHECK(store.Presets()[2].IsGlobal());
		CHECK(store.Presets()[2].blueprint.items == bp.items);

		CHECK(store.SetFolder(store.Presets()[2].id, ""));
		CHECK(store.Remove(store.Presets()[0].id));
	}

	{
		RailBlueprintStore store;
		store.SetPath(file.Name());
		REQUIRE(store.Presets().size() == 2);
		CHECK(store.Presets()[0].name == "Junction");
		CHECK(store.Presets()[1].folder.empty());

		/* What another game sees of it. */
		RailBlueprintListFilter filter;
		filter.game_key = GAME + 1;
		CHECK(ListRailBlueprintPresets(store.Presets(), filter).size() == 2);
		filter.scope = RailBlueprintScope::Game;
		CHECK(ListRailBlueprintPresets(store.Presets(), filter).empty());
	}
}

TEST_CASE("Rail blueprint presets - a file of a newer version is left alone")
{
	TempPresetFile file;
	const std::string newer = "SJGRPP rail blueprints, version 9\n[preset]\nname=from the future\ndata=whatever\n";
	{
		std::ofstream out(file.path, std::ios::binary);
		out << newer;
	}

	RailBlueprintStore store;
	store.SetPath(file.Name());
	CHECK(store.Presets().empty());
	CHECK(store.Add("Mine", "", 0, Sample()) == 0);
	CHECK_FALSE(store.Save());

	std::ifstream in(file.path, std::ios::binary);
	const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	CHECK(content == newer);
}
