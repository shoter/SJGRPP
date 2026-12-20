/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste.cpp Test the clipboard of railway copy and paste: its transformations, the presets and their file, and the queue of a paste. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../rail_copy_paste.h"
#include "../core/bitmath_func.hpp"
#include "../core/format.hpp"
#include "../signal_func.h"
#include "../track_func.h"

#include "../safeguards.h"

static constexpr uint32_t RAIL = 0x5241494C; // "RAIL"
static constexpr uint32_t ELRL = 0x454C524C; // "ELRL"

static constexpr std::initializer_list<RailClipTransform> ALL_TRANSFORMS = {
	RailClipTransform::RotateLeft, RailClipTransform::RotateRight, RailClipTransform::MirrorX, RailClipTransform::MirrorY,
};

static constexpr std::initializer_list<DiagDirection> ALL_DIRS = {DiagDirection::NE, DiagDirection::SE, DiagDirection::SW, DiagDirection::NW};
static constexpr std::initializer_list<Track> ALL_TRACKS = {TRACK_X, TRACK_Y, TRACK_UPPER, TRACK_LOWER, TRACK_LEFT, TRACK_RIGHT};

static uint8_t DirBit(DiagDirection dir)
{
	return static_cast<uint8_t>(1U << to_underlying(dir));
}

static RailClipPiece TrackPiece(uint16_t x, uint16_t y, Track track, uint32_t label = RAIL)
{
	RailClipPiece p;
	p.kind = RailClipKind::Track;
	p.x = x;
	p.y = y;
	p.track = track;
	p.railtype_label = label;
	return p;
}

static RailClipPiece SignalPiece(uint16_t x, uint16_t y, Track track, uint8_t dirs, SignalType type = SignalType::PathOneWay, SignalVariant variant = SignalVariant::Electric, uint8_t style = 0)
{
	RailClipPiece p;
	p.kind = RailClipKind::Signal;
	p.x = x;
	p.y = y;
	p.track = track;
	p.sigdirs = dirs;
	p.sigtype = type;
	p.sigvar = variant;
	p.sigstyle = style;
	p.railtype_label = RAIL;
	return p;
}

static RailClipPiece DepotPiece(uint16_t x, uint16_t y, DiagDirection dir)
{
	RailClipPiece p;
	p.kind = RailClipKind::Depot;
	p.x = x;
	p.y = y;
	p.dir = dir;
	p.railtype_label = RAIL;
	return p;
}

static RailClipPiece SpanPiece(RailClipKind kind, uint16_t x, uint16_t y, uint16_t x2, uint16_t y2, uint8_t bridge_type = 0)
{
	RailClipPiece p;
	p.kind = kind;
	p.x = x;
	p.y = y;
	p.x2 = x2;
	p.y2 = y2;
	p.bridge_type = bridge_type;
	p.railtype_label = ELRL;
	return p;
}

/** A clipboard of 4 x 3 tiles with a piece of every kind, none of them symmetric. */
static RailClipboard SampleClipboard()
{
	RailClipboard clip;
	clip.w = 4;
	clip.h = 3;
	clip.pieces = {
		TrackPiece(0, 0, TRACK_X),
		TrackPiece(1, 0, TRACK_UPPER),
		TrackPiece(1, 0, TRACK_LOWER, ELRL),
		TrackPiece(2, 1, TRACK_LEFT),
		SignalPiece(0, 0, TRACK_X, DirBit(DiagDirection::SW)),
		SignalPiece(1, 0, TRACK_UPPER, DirBit(DiagDirection::NE) | DirBit(DiagDirection::NW), SignalType::Block, SignalVariant::Semaphore, 2),
		DepotPiece(3, 2, DiagDirection::NW),
		SpanPiece(RailClipKind::Bridge, 0, 2, 2, 2, 5),
		SpanPiece(RailClipKind::Tunnel, 3, 0, 3, 1),
	};
	RailClipSort(clip);
	return clip;
}

static RailClipboard Transformed(RailClipboard clip, std::initializer_list<RailClipTransform> transforms)
{
	for (RailClipTransform t : transforms) RailClipApplyTransform(clip, t);
	return clip;
}

static const RailClipPiece *FindPiece(const RailClipboard &clip, RailClipKind kind, uint16_t x, uint16_t y)
{
	for (const RailClipPiece &p : clip.pieces) {
		if (p.kind == kind && p.x == x && p.y == y) return &p;
	}
	return nullptr;
}

TEST_CASE("Rail copy paste - sides of a tile transform")
{
	/* North-east, south-east, south-west and north-west follow each other clockwise on the screen. */
	CHECK(RailClipTransformDir(DiagDirection::NE, RailClipTransform::RotateRight) == DiagDirection::SE);
	CHECK(RailClipTransformDir(DiagDirection::SE, RailClipTransform::RotateRight) == DiagDirection::SW);
	CHECK(RailClipTransformDir(DiagDirection::SW, RailClipTransform::RotateRight) == DiagDirection::NW);
	CHECK(RailClipTransformDir(DiagDirection::NW, RailClipTransform::RotateRight) == DiagDirection::NE);

	CHECK(RailClipTransformDir(DiagDirection::NE, RailClipTransform::RotateLeft) == DiagDirection::NW);
	CHECK(RailClipTransformDir(DiagDirection::NW, RailClipTransform::RotateLeft) == DiagDirection::SW);
	CHECK(RailClipTransformDir(DiagDirection::SW, RailClipTransform::RotateLeft) == DiagDirection::SE);
	CHECK(RailClipTransformDir(DiagDirection::SE, RailClipTransform::RotateLeft) == DiagDirection::NE);

	/* The X axis runs from north-east to south-west. */
	CHECK(RailClipTransformDir(DiagDirection::NE, RailClipTransform::MirrorX) == DiagDirection::SW);
	CHECK(RailClipTransformDir(DiagDirection::SW, RailClipTransform::MirrorX) == DiagDirection::NE);
	CHECK(RailClipTransformDir(DiagDirection::SE, RailClipTransform::MirrorX) == DiagDirection::SE);
	CHECK(RailClipTransformDir(DiagDirection::NW, RailClipTransform::MirrorX) == DiagDirection::NW);

	CHECK(RailClipTransformDir(DiagDirection::SE, RailClipTransform::MirrorY) == DiagDirection::NW);
	CHECK(RailClipTransformDir(DiagDirection::NW, RailClipTransform::MirrorY) == DiagDirection::SE);
	CHECK(RailClipTransformDir(DiagDirection::NE, RailClipTransform::MirrorY) == DiagDirection::NE);
	CHECK(RailClipTransformDir(DiagDirection::SW, RailClipTransform::MirrorY) == DiagDirection::SW);

	/* Sets of sides transform side by side. */
	CHECK(RailClipTransformDirBits(DirBit(DiagDirection::NE) | DirBit(DiagDirection::SE), RailClipTransform::RotateRight) == (DirBit(DiagDirection::SE) | DirBit(DiagDirection::SW)));
	CHECK(RailClipTransformDirBits(0, RailClipTransform::MirrorX) == 0);
	CHECK(RailClipTransformDirBits(0xF, RailClipTransform::MirrorY) == 0xF);
}

TEST_CASE("Rail copy paste - the sides of a piece of track are the ones the game uses")
{
	for (Track track : ALL_TRACKS) {
		auto [a, b] = RailClipTrackSides(track);
		CHECK(a != b);
		/* Each side is where a train leaves the tile in one of the two directions of the track. */
		const Trackdir td = TrackToTrackdir(track);
		const DiagDirection exit_a = TrackdirToExitdir(td);
		const DiagDirection exit_b = TrackdirToExitdir(ReverseTrackdir(td));
		CHECK(((a == exit_a && b == exit_b) || (a == exit_b && b == exit_a)));
		/* So a trackdir exists for each side: this is how the direction of a signal is stored. */
		CHECK(TrackExitdirToTrackdir(track, a) != INVALID_TRACKDIR);
		CHECK(TrackExitdirToTrackdir(track, b) != INVALID_TRACKDIR);
	}
}

TEST_CASE("Rail copy paste - pieces of track transform")
{
	SECTION("rotate right") {
		CHECK(RailClipTransformTrack(TRACK_X, RailClipTransform::RotateRight) == TRACK_Y);
		CHECK(RailClipTransformTrack(TRACK_Y, RailClipTransform::RotateRight) == TRACK_X);
		/* The corners go round: north (upper) to east (right) to south (lower) to west (left). */
		CHECK(RailClipTransformTrack(TRACK_UPPER, RailClipTransform::RotateRight) == TRACK_RIGHT);
		CHECK(RailClipTransformTrack(TRACK_RIGHT, RailClipTransform::RotateRight) == TRACK_LOWER);
		CHECK(RailClipTransformTrack(TRACK_LOWER, RailClipTransform::RotateRight) == TRACK_LEFT);
		CHECK(RailClipTransformTrack(TRACK_LEFT, RailClipTransform::RotateRight) == TRACK_UPPER);
	}

	SECTION("rotate left") {
		CHECK(RailClipTransformTrack(TRACK_X, RailClipTransform::RotateLeft) == TRACK_Y);
		CHECK(RailClipTransformTrack(TRACK_Y, RailClipTransform::RotateLeft) == TRACK_X);
		CHECK(RailClipTransformTrack(TRACK_UPPER, RailClipTransform::RotateLeft) == TRACK_LEFT);
		CHECK(RailClipTransformTrack(TRACK_LEFT, RailClipTransform::RotateLeft) == TRACK_LOWER);
		CHECK(RailClipTransformTrack(TRACK_LOWER, RailClipTransform::RotateLeft) == TRACK_RIGHT);
		CHECK(RailClipTransformTrack(TRACK_RIGHT, RailClipTransform::RotateLeft) == TRACK_UPPER);
	}

	SECTION("mirror along X: north-east and south-west swap") {
		CHECK(RailClipTransformTrack(TRACK_X, RailClipTransform::MirrorX) == TRACK_X);
		CHECK(RailClipTransformTrack(TRACK_Y, RailClipTransform::MirrorX) == TRACK_Y);
		CHECK(RailClipTransformTrack(TRACK_UPPER, RailClipTransform::MirrorX) == TRACK_LEFT);
		CHECK(RailClipTransformTrack(TRACK_LEFT, RailClipTransform::MirrorX) == TRACK_UPPER);
		CHECK(RailClipTransformTrack(TRACK_LOWER, RailClipTransform::MirrorX) == TRACK_RIGHT);
		CHECK(RailClipTransformTrack(TRACK_RIGHT, RailClipTransform::MirrorX) == TRACK_LOWER);
	}

	SECTION("mirror along Y: north-west and south-east swap") {
		CHECK(RailClipTransformTrack(TRACK_X, RailClipTransform::MirrorY) == TRACK_X);
		CHECK(RailClipTransformTrack(TRACK_Y, RailClipTransform::MirrorY) == TRACK_Y);
		CHECK(RailClipTransformTrack(TRACK_UPPER, RailClipTransform::MirrorY) == TRACK_RIGHT);
		CHECK(RailClipTransformTrack(TRACK_RIGHT, RailClipTransform::MirrorY) == TRACK_UPPER);
		CHECK(RailClipTransformTrack(TRACK_LOWER, RailClipTransform::MirrorY) == TRACK_LEFT);
		CHECK(RailClipTransformTrack(TRACK_LEFT, RailClipTransform::MirrorY) == TRACK_LOWER);
	}

	SECTION("a piece of track connects the transformed sides") {
		for (RailClipTransform transform : ALL_TRANSFORMS) {
			for (Track track : ALL_TRACKS) {
				auto [a, b] = RailClipTrackSides(track);
				auto [ta, tb] = RailClipTrackSides(RailClipTransformTrack(track, transform));
				const uint8_t expected = DirBit(RailClipTransformDir(a, transform)) | DirBit(RailClipTransformDir(b, transform));
				CHECK((DirBit(ta) | DirBit(tb)) == expected);
			}
		}
	}
}

TEST_CASE("Rail copy paste - positions transform with the area")
{
	/* An area of 4 x 3: X from 0 to 3, Y from 0 to 2. */
	auto moved = [](uint16_t x, uint16_t y, RailClipTransform transform) {
		RailClipPiece p = TrackPiece(x, y, TRACK_X);
		RailClipTransformPiece(p, 4, 3, transform);
		return std::pair<uint, uint>(p.x, p.y);
	};

	SECTION("rotate right: the north corner goes to the east corner") {
		/* A step to the north-east (-X) becomes a step to the south-east (+Y). */
		CHECK(moved(0, 0, RailClipTransform::RotateRight) == std::pair<uint, uint>(0, 3));
		CHECK(moved(3, 0, RailClipTransform::RotateRight) == std::pair<uint, uint>(0, 0));
		CHECK(moved(3, 2, RailClipTransform::RotateRight) == std::pair<uint, uint>(2, 0));
		CHECK(moved(0, 2, RailClipTransform::RotateRight) == std::pair<uint, uint>(2, 3));
		CHECK(moved(1, 2, RailClipTransform::RotateRight) == std::pair<uint, uint>(2, 2));
	}

	SECTION("rotate left") {
		CHECK(moved(0, 0, RailClipTransform::RotateLeft) == std::pair<uint, uint>(2, 0));
		CHECK(moved(3, 0, RailClipTransform::RotateLeft) == std::pair<uint, uint>(2, 3));
		CHECK(moved(3, 2, RailClipTransform::RotateLeft) == std::pair<uint, uint>(0, 3));
		CHECK(moved(0, 2, RailClipTransform::RotateLeft) == std::pair<uint, uint>(0, 0));
	}

	SECTION("mirrors") {
		CHECK(moved(0, 0, RailClipTransform::MirrorX) == std::pair<uint, uint>(3, 0));
		CHECK(moved(1, 2, RailClipTransform::MirrorX) == std::pair<uint, uint>(2, 2));
		CHECK(moved(0, 0, RailClipTransform::MirrorY) == std::pair<uint, uint>(0, 2));
		CHECK(moved(1, 2, RailClipTransform::MirrorY) == std::pair<uint, uint>(1, 0));
	}

	SECTION("a rotation swaps the sides of the area, a mirror does not") {
		const RailClipboard clip = SampleClipboard();
		CHECK(Transformed(clip, {RailClipTransform::RotateRight}).w == 3);
		CHECK(Transformed(clip, {RailClipTransform::RotateRight}).h == 4);
		CHECK(Transformed(clip, {RailClipTransform::RotateLeft}).w == 3);
		CHECK(Transformed(clip, {RailClipTransform::RotateLeft}).h == 4);
		CHECK(Transformed(clip, {RailClipTransform::MirrorX}).w == 4);
		CHECK(Transformed(clip, {RailClipTransform::MirrorX}).h == 3);
		CHECK(Transformed(clip, {RailClipTransform::MirrorY}).w == 4);
		CHECK(Transformed(clip, {RailClipTransform::MirrorY}).h == 3);
	}

	SECTION("neighbours stay neighbours: a step to a side becomes a step to the transformed side") {
		static constexpr int DX[] = {-1, 0, 1, 0}; // NE, SE, SW, NW
		static constexpr int DY[] = {0, 1, 0, -1};
		for (RailClipTransform transform : ALL_TRANSFORMS) {
			for (DiagDirection dir : ALL_DIRS) {
				auto from = moved(1, 1, transform);
				auto to = moved(static_cast<uint16_t>(1 + DX[to_underlying(dir)]), static_cast<uint16_t>(1 + DY[to_underlying(dir)]), transform);
				const DiagDirection tdir = RailClipTransformDir(dir, transform);
				CHECK(static_cast<int>(to.first) - static_cast<int>(from.first) == DX[to_underlying(tdir)]);
				CHECK(static_cast<int>(to.second) - static_cast<int>(from.second) == DY[to_underlying(tdir)]);
			}
		}
	}
}

TEST_CASE("Rail copy paste - every kind of piece transforms")
{
	const RailClipboard clip = SampleClipboard();
	REQUIRE(RailClipIsValid(clip));

	SECTION("rotate right") {
		const RailClipboard r = Transformed(clip, {RailClipTransform::RotateRight});
		REQUIRE(RailClipIsValid(r));
		REQUIRE(r.pieces.size() == clip.pieces.size());

		/* Track at (0,0) along X is now at (0,3) along Y; its signal faced trains leaving to the south-west, now to the north-west. */
		const RailClipPiece *track = FindPiece(r, RailClipKind::Track, 0, 3);
		REQUIRE(track != nullptr);
		CHECK(track->track == TRACK_Y);
		const RailClipPiece *signal = FindPiece(r, RailClipKind::Signal, 0, 3);
		REQUIRE(signal != nullptr);
		CHECK(signal->track == TRACK_Y);
		CHECK(signal->sigdirs == DirBit(DiagDirection::NW));
		CHECK(signal->sigtype == SignalType::PathOneWay);

		/* The two-way semaphore on the upper track at (1,0) is on the right track at (0,2), still two-way. */
		signal = FindPiece(r, RailClipKind::Signal, 0, 2);
		REQUIRE(signal != nullptr);
		CHECK(signal->track == TRACK_RIGHT);
		CHECK(signal->sigdirs == (DirBit(DiagDirection::NE) | DirBit(DiagDirection::SE)));
		CHECK(signal->sigtype == SignalType::Block);
		CHECK(signal->sigvar == SignalVariant::Semaphore);
		CHECK(signal->sigstyle == 2);

		/* The depot at (3,2) with its exit to the north-west is at (2,0) with its exit to the north-east. */
		const RailClipPiece *depot = FindPiece(r, RailClipKind::Depot, 2, 0);
		REQUIRE(depot != nullptr);
		CHECK(depot->dir == DiagDirection::NE);

		/* The bridge from (0,2) to (2,2) along X goes from (2,3) to (2,1) along Y. */
		const RailClipPiece *bridge = FindPiece(r, RailClipKind::Bridge, 2, 3);
		REQUIRE(bridge != nullptr);
		CHECK(bridge->x2 == 2);
		CHECK(bridge->y2 == 1);
		CHECK(bridge->bridge_type == 5);
		CHECK(bridge->railtype_label == ELRL);

		/* The tunnel from (3,0) to (3,1) along Y goes from (0,0) to (1,0) along X. */
		const RailClipPiece *tunnel = FindPiece(r, RailClipKind::Tunnel, 0, 0);
		REQUIRE(tunnel != nullptr);
		CHECK(tunnel->x2 == 1);
		CHECK(tunnel->y2 == 0);
	}

	SECTION("rotate left") {
		const RailClipboard r = Transformed(clip, {RailClipTransform::RotateLeft});
		REQUIRE(RailClipIsValid(r));

		const RailClipPiece *signal = FindPiece(r, RailClipKind::Signal, 2, 0);
		REQUIRE(signal != nullptr);
		CHECK(signal->track == TRACK_Y);
		CHECK(signal->sigdirs == DirBit(DiagDirection::SE));

		const RailClipPiece *depot = FindPiece(r, RailClipKind::Depot, 0, 3);
		REQUIRE(depot != nullptr);
		CHECK(depot->dir == DiagDirection::SW);

		const RailClipPiece *bridge = FindPiece(r, RailClipKind::Bridge, 0, 0);
		REQUIRE(bridge != nullptr);
		CHECK(bridge->x2 == 0);
		CHECK(bridge->y2 == 2);

		const RailClipPiece *tunnel = FindPiece(r, RailClipKind::Tunnel, 2, 3);
		REQUIRE(tunnel != nullptr);
		CHECK(tunnel->x2 == 1);
		CHECK(tunnel->y2 == 3);
	}

	SECTION("mirror along X") {
		const RailClipboard r = Transformed(clip, {RailClipTransform::MirrorX});
		REQUIRE(RailClipIsValid(r));

		/* The one-way signal on the X track now faces trains leaving to the north-east. */
		const RailClipPiece *signal = FindPiece(r, RailClipKind::Signal, 3, 0);
		REQUIRE(signal != nullptr);
		CHECK(signal->track == TRACK_X);
		CHECK(signal->sigdirs == DirBit(DiagDirection::NE));

		/* Upper becomes left; the lower track of the same tile becomes right and keeps its rail type. */
		const RailClipPiece *semaphore = FindPiece(r, RailClipKind::Signal, 2, 0);
		REQUIRE(semaphore != nullptr);
		CHECK(semaphore->track == TRACK_LEFT);
		CHECK(semaphore->sigdirs == (DirBit(DiagDirection::SW) | DirBit(DiagDirection::NW)));
		uint right_tracks = 0;
		for (const RailClipPiece &p : r.pieces) {
			if (p.kind != RailClipKind::Track || p.x != 2 || p.y != 0 || p.track != TRACK_RIGHT) continue;
			right_tracks++;
			CHECK(p.railtype_label == ELRL);
		}
		CHECK(right_tracks == 1);

		/* A depot with its exit to the north-west keeps it. */
		const RailClipPiece *depot = FindPiece(r, RailClipKind::Depot, 0, 2);
		REQUIRE(depot != nullptr);
		CHECK(depot->dir == DiagDirection::NW);

		const RailClipPiece *bridge = FindPiece(r, RailClipKind::Bridge, 3, 2);
		REQUIRE(bridge != nullptr);
		CHECK(bridge->x2 == 1);
		CHECK(bridge->y2 == 2);

		const RailClipPiece *tunnel = FindPiece(r, RailClipKind::Tunnel, 0, 0);
		REQUIRE(tunnel != nullptr);
		CHECK(tunnel->x2 == 0);
		CHECK(tunnel->y2 == 1);
	}

	SECTION("mirror along Y") {
		const RailClipboard r = Transformed(clip, {RailClipTransform::MirrorY});
		REQUIRE(RailClipIsValid(r));

		/* The signal on the X track keeps its direction. */
		const RailClipPiece *signal = FindPiece(r, RailClipKind::Signal, 0, 2);
		REQUIRE(signal != nullptr);
		CHECK(signal->track == TRACK_X);
		CHECK(signal->sigdirs == DirBit(DiagDirection::SW));

		const RailClipPiece *semaphore = FindPiece(r, RailClipKind::Signal, 1, 2);
		REQUIRE(semaphore != nullptr);
		CHECK(semaphore->track == TRACK_RIGHT);
		CHECK(semaphore->sigdirs == (DirBit(DiagDirection::NE) | DirBit(DiagDirection::SE)));

		/* The exit of the depot turns from north-west to south-east. */
		const RailClipPiece *depot = FindPiece(r, RailClipKind::Depot, 3, 0);
		REQUIRE(depot != nullptr);
		CHECK(depot->dir == DiagDirection::SE);

		const RailClipPiece *bridge = FindPiece(r, RailClipKind::Bridge, 0, 0);
		REQUIRE(bridge != nullptr);
		CHECK(bridge->x2 == 2);
		CHECK(bridge->y2 == 0);

		const RailClipPiece *tunnel = FindPiece(r, RailClipKind::Tunnel, 3, 2);
		REQUIRE(tunnel != nullptr);
		CHECK(tunnel->x2 == 3);
		CHECK(tunnel->y2 == 1);
	}
}

/** The ends of bridges and tunnels have no order: put the northern one first, to compare clipboards. */
static RailClipboard Canonical(RailClipboard clip)
{
	for (RailClipPiece &p : clip.pieces) {
		if (p.kind != RailClipKind::Bridge && p.kind != RailClipKind::Tunnel) continue;
		if (std::pair(p.y2, p.x2) < std::pair(p.y, p.x)) {
			std::swap(p.x, p.x2);
			std::swap(p.y, p.y2);
		}
	}
	RailClipSort(clip);
	return clip;
}

TEST_CASE("Rail copy paste - transformations combine as rotations and mirrors do")
{
	const RailClipboard clip = Canonical(SampleClipboard());
	using T = RailClipTransform;

	/* Four quarter turns, or two mirrors, give the copy back. */
	CHECK(Canonical(Transformed(clip, {T::RotateRight, T::RotateRight, T::RotateRight, T::RotateRight})) == clip);
	CHECK(Canonical(Transformed(clip, {T::RotateLeft, T::RotateLeft, T::RotateLeft, T::RotateLeft})) == clip);
	CHECK(Canonical(Transformed(clip, {T::MirrorX, T::MirrorX})) == clip);
	CHECK(Canonical(Transformed(clip, {T::MirrorY, T::MirrorY})) == clip);
	/* Left undoes right. */
	CHECK(Canonical(Transformed(clip, {T::RotateRight, T::RotateLeft})) == clip);
	CHECK(Canonical(Transformed(clip, {T::RotateLeft, T::RotateRight})) == clip);
	/* Three turns one way are one turn the other way. */
	CHECK(Canonical(Transformed(clip, {T::RotateRight, T::RotateRight, T::RotateRight})) == Canonical(Transformed(clip, {T::RotateLeft})));
	/* Both mirrors are a half turn. */
	CHECK(Canonical(Transformed(clip, {T::MirrorX, T::MirrorY})) == Canonical(Transformed(clip, {T::RotateRight, T::RotateRight})));
	/* A mirror and a quarter turn do not commute: turning back the other way is needed. */
	CHECK(Canonical(Transformed(clip, {T::MirrorX, T::RotateRight})) == Canonical(Transformed(clip, {T::RotateLeft, T::MirrorX})));
	CHECK(Canonical(Transformed(clip, {T::MirrorX, T::RotateRight})) != Canonical(Transformed(clip, {T::RotateRight, T::MirrorX})));
	/* The sample has no symmetry: each transformation changes it. */
	for (RailClipTransform transform : ALL_TRANSFORMS) {
		CHECK(Canonical(Transformed(clip, {transform})) != clip);
		CHECK(RailClipIsValid(Transformed(clip, {transform})));
	}
}

TEST_CASE("Rail copy paste - the direction of a signal maps to the signals of the game")
{
	/* A signal that faces the trains that leave the tile to a side is the signal along the trackdir that exits there. */
	for (Track track : ALL_TRACKS) {
		auto [a, b] = RailClipTrackSides(track);
		const uint8_t along_a = SignalAlongTrackdir(TrackExitdirToTrackdir(track, a));
		const uint8_t along_b = SignalAlongTrackdir(TrackExitdirToTrackdir(track, b));
		CHECK(along_a != 0);
		CHECK(along_b != 0);
		CHECK(along_a != along_b);
		/* Both together are the two signals of the track: this is what the build command checks. */
		CHECK((along_a | along_b) == SignalOnTrack(track));
	}
}

TEST_CASE("Rail copy paste - the order of building")
{
	RailClipboard clip;
	clip.w = 3;
	clip.h = 3;
	clip.pieces = {
		SignalPiece(0, 0, TRACK_X, DirBit(DiagDirection::NE)),
		DepotPiece(2, 2, DiagDirection::NE),
		TrackPiece(1, 1, TRACK_Y),
		TrackPiece(0, 0, TRACK_X),
		SpanPiece(RailClipKind::Tunnel, 0, 2, 1, 2),
		SpanPiece(RailClipKind::Bridge, 2, 0, 2, 1),
		TrackPiece(2, 0, TRACK_LOWER),
		TrackPiece(2, 0, TRACK_UPPER),
	};
	RailClipSort(clip);

	std::vector<RailClipKind> kinds;
	for (const RailClipPiece &p : clip.pieces) kinds.push_back(p.kind);
	/* Bridges and tunnels, then all the track, then depots, and signals last: a signal needs its track. */
	CHECK(kinds == std::vector<RailClipKind>{RailClipKind::Bridge, RailClipKind::Tunnel, RailClipKind::Track, RailClipKind::Track,
			RailClipKind::Track, RailClipKind::Track, RailClipKind::Depot, RailClipKind::Signal});

	/* Track from north to south, the pieces of a tile together. */
	CHECK(clip.pieces[2].x == 0);
	CHECK(clip.pieces[2].y == 0);
	CHECK(clip.pieces[3].track == TRACK_UPPER);
	CHECK(clip.pieces[4].track == TRACK_LOWER);
	CHECK(clip.pieces[5].y == 1);

	CHECK(RailClipCount(clip, RailClipKind::Track) == 4);
	CHECK(RailClipCount(clip, RailClipKind::Signal) == 1);
	CHECK(RailClipCount(clip, RailClipKind::Bridge) == 1);

	/* After a transformation the order is that of building again. */
	RailClipApplyTransform(clip, RailClipTransform::RotateRight);
	CHECK(std::ranges::is_sorted(clip.pieces, {}, &RailClipPiece::kind));
}

TEST_CASE("Rail copy paste - a clipboard that makes no sense is refused")
{
	RailClipboard clip = SampleClipboard();
	REQUIRE(RailClipIsValid(clip));

	SECTION("no area") {
		clip.w = 0;
		CHECK_FALSE(RailClipIsValid(clip));
	}
	SECTION("too large") {
		clip.h = RAIL_CLIP_MAX_SIDE + 1;
		CHECK_FALSE(RailClipIsValid(clip));
	}
	SECTION("the largest area") {
		clip.w = RAIL_CLIP_MAX_SIDE;
		clip.h = RAIL_CLIP_MAX_SIDE;
		CHECK(RailClipIsValid(clip));
	}
	SECTION("a piece outside the area") {
		clip.pieces.push_back(TrackPiece(4, 0, TRACK_X));
		CHECK_FALSE(RailClipIsValid(clip));
	}
	SECTION("a bridge that ends outside the area") {
		clip.pieces.push_back(SpanPiece(RailClipKind::Bridge, 0, 0, 0, 3));
		CHECK_FALSE(RailClipIsValid(clip));
	}
	SECTION("a diagonal tunnel") {
		clip.pieces.push_back(SpanPiece(RailClipKind::Tunnel, 0, 0, 1, 1));
		CHECK_FALSE(RailClipIsValid(clip));
	}
	SECTION("a bridge without length") {
		clip.pieces.push_back(SpanPiece(RailClipKind::Bridge, 1, 1, 1, 1));
		CHECK_FALSE(RailClipIsValid(clip));
	}
	SECTION("a signal without direction") {
		clip.pieces.push_back(SignalPiece(0, 0, TRACK_X, 0));
		CHECK_FALSE(RailClipIsValid(clip));
	}
	SECTION("a signal that faces a side its track does not reach") {
		clip.pieces.push_back(SignalPiece(0, 0, TRACK_X, DirBit(DiagDirection::SE)));
		CHECK_FALSE(RailClipIsValid(clip));
	}
}

TEST_CASE("Rail copy paste - labels of rail types as text")
{
	CHECK(RailTypeLabelToText(RAIL) == "RAIL");
	CHECK(RailTypeLabelToText(ELRL) == "ELRL");
	CHECK(RailTypeLabelToText(0x33524149) == "3RAI");
	/* Anything else is written as a number. */
	CHECK(RailTypeLabelToText(0) == "#00000000");
	CHECK(RailTypeLabelToText(0x52412200) == "#52412200");

	CHECK(RailTypeLabelFromText("RAIL") == RAIL);
	CHECK(RailTypeLabelFromText("#00000000") == 0u);
	CHECK(RailTypeLabelFromText("#52412200") == 0x52412200u);
	CHECK(RailTypeLabelFromText("#5241220a") == 0x5241220Au);
	CHECK_FALSE(RailTypeLabelFromText("").has_value());
	CHECK_FALSE(RailTypeLabelFromText("RAILS").has_value());
	CHECK_FALSE(RailTypeLabelFromText("#5241220G").has_value());

	for (uint32_t label : {RAIL, ELRL, 0u, 0xFFFFFFFFu, 0x41420043u}) {
		CHECK(RailTypeLabelFromText(RailTypeLabelToText(label)) == label);
	}
}

static constexpr uint32_t GAME_A = 0x1234ABCD;
static constexpr uint32_t GAME_B = 0x0BADF00D;

static std::vector<std::string> VisibleNames(const RailPresetStore &store, uint32_t game_id)
{
	std::vector<std::string> names;
	for (size_t index : store.Visible(game_id)) names.push_back(store.presets[index].name);
	return names;
}

TEST_CASE("Rail copy paste - presets of every game and of one game")
{
	const RailClipboard clip = SampleClipboard();
	RailPresetStore store;

	REQUIRE(store.Save("junction", RailPresetScope::Global, GAME_A, clip));
	REQUIRE(store.Save("depot row", RailPresetScope::Game, GAME_A, clip));
	REQUIRE(store.Save("terminus", RailPresetScope::Game, GAME_B, clip));

	/* A game shows the global presets and its own. */
	CHECK(VisibleNames(store, GAME_A) == std::vector<std::string>{"junction", "depot row"});
	CHECK(VisibleNames(store, GAME_B) == std::vector<std::string>{"junction", "terminus"});
	/* Another game, and a game without id, show the global ones only. */
	CHECK(VisibleNames(store, 0x77777777) == std::vector<std::string>{"junction"});
	CHECK(VisibleNames(store, 0) == std::vector<std::string>{"junction"});

	/* A global preset belongs to no game. */
	CHECK(store.presets[0].game_id == 0);
	CHECK(store.presets[1].game_id == GAME_A);

	SECTION("the same name in the same scope replaces the preset") {
		RailClipboard other = clip;
		RailClipApplyTransform(other, RailClipTransform::RotateRight);
		REQUIRE(store.Save("junction", RailPresetScope::Global, GAME_B, other));
		CHECK(store.presets.size() == 3);
		CHECK(store.Find("junction", RailPresetScope::Global, 0)->clip == other);
	}

	SECTION("the same name in another scope or another game is another preset") {
		REQUIRE(store.Save("junction", RailPresetScope::Game, GAME_A, clip));
		REQUIRE(store.Save("depot row", RailPresetScope::Game, GAME_B, clip));
		CHECK(store.presets.size() == 5);
		CHECK(VisibleNames(store, GAME_A) == std::vector<std::string>{"junction", "depot row", "junction"});
		CHECK(store.Find("depot row", RailPresetScope::Game, GAME_B) != store.Find("depot row", RailPresetScope::Game, GAME_A));
		CHECK(store.Find("terminus", RailPresetScope::Game, GAME_A) == nullptr);
	}

	SECTION("what can not be saved") {
		CHECK_FALSE(store.Save("", RailPresetScope::Global, GAME_A, clip));
		CHECK_FALSE(store.Save(std::string(RAIL_PRESET_MAX_NAME_LENGTH + 1, 'a'), RailPresetScope::Global, GAME_A, clip));
		CHECK_FALSE(store.Save("empty", RailPresetScope::Global, GAME_A, RailClipboard{}));
		/* A game without id has no presets of its own. */
		CHECK_FALSE(store.Save("no game", RailPresetScope::Game, 0, clip));
		CHECK(store.presets.size() == 3);
	}

	SECTION("delete") {
		REQUIRE(store.Delete(1));
		CHECK(VisibleNames(store, GAME_A) == std::vector<std::string>{"junction"});
		CHECK(VisibleNames(store, GAME_B) == std::vector<std::string>{"junction", "terminus"});
		CHECK_FALSE(store.Delete(2));
	}

	SECTION("a file of a newer version is not touched") {
		store.read_only = true;
		CHECK_FALSE(store.Save("more", RailPresetScope::Global, GAME_A, clip));
		CHECK_FALSE(store.Delete(0));
		CHECK(store.presets.size() == 3);
	}
}

TEST_CASE("Rail copy paste - the file with the presets")
{
	RailPresetStore store;
	REQUIRE(store.Save("junction", RailPresetScope::Global, GAME_A, SampleClipboard()));
	REQUIRE(store.Save("depot \"row\" \xC5\x82", RailPresetScope::Game, GAME_A, Transformed(SampleClipboard(), {RailClipTransform::RotateLeft})));

	const std::string text = RailPresetStoreToJson(store);

	SECTION("what is written is read back the same") {
		RailPresetStore read;
		REQUIRE(RailPresetStoreFromJson(text, read));
		CHECK_FALSE(read.read_only);
		CHECK(read == store);
		/* And writes the same text again. */
		CHECK(RailPresetStoreToJson(read) == text);
	}

	SECTION("the file has a version") {
		CHECK(text.find("\"version\": 1") != std::string::npos);
		CHECK(RAIL_PRESET_FILE_VERSION == 1);
	}

	SECTION("a file of a newer version is not read and must not be written") {
		std::string newer = text;
		newer.replace(newer.find("\"version\": 1"), 12, "\"version\": 2");
		RailPresetStore read;
		CHECK_FALSE(RailPresetStoreFromJson(newer, read));
		CHECK(read.read_only);
		CHECK(read.presets.empty());
	}

	SECTION("not a file with presets") {
		RailPresetStore read;
		CHECK_FALSE(RailPresetStoreFromJson("", read));
		CHECK_FALSE(RailPresetStoreFromJson("not json", read));
		CHECK_FALSE(RailPresetStoreFromJson("[]", read));
		CHECK_FALSE(RailPresetStoreFromJson("{}", read));
		CHECK_FALSE(RailPresetStoreFromJson("{\"version\": 1}", read));
		CHECK_FALSE(RailPresetStoreFromJson("{\"version\": \"1\", \"presets\": []}", read));
		CHECK_FALSE(read.read_only);
		CHECK(read.presets.empty());

		CHECK(RailPresetStoreFromJson("{\"version\": 1, \"presets\": []}", read));
		CHECK(read.presets.empty());
	}

	SECTION("presets that make no sense are left out, the others are kept") {
		const std::string piece = R"({"kind": "track", "x": 0, "y": 0, "railtype": "RAIL", "track": 0})";
		auto preset = [&](std::string_view head, std::string_view pieces) {
			return fmt::format("{{{}, \"pieces\": [{}]}}", head, pieces);
		};
		const std::string file = fmt::format("{{\"version\": 1, \"presets\": [{}, {}, {}, {}, {}, {}, {}, {}]}}",
				preset(R"("name": "good", "scope": "global", "width": 1, "height": 1)", piece),
				preset(R"("name": "", "scope": "global", "width": 1, "height": 1)", piece),
				preset(R"("name": "bad scope", "scope": "company", "width": 1, "height": 1)", piece),
				preset(R"("name": "game without id", "scope": "game", "width": 1, "height": 1)", piece),
				preset(R"("name": "too large", "scope": "global", "width": 1000, "height": 1)", piece),
				preset(R"("name": "piece outside", "scope": "global", "width": 1, "height": 1)", R"({"kind": "track", "x": 5, "y": 0, "railtype": "RAIL", "track": 0})"),
				preset(R"("name": "no pieces", "scope": "global", "width": 1, "height": 1)", ""),
				preset(R"("name": "of a game", "scope": "game", "game_id": 77, "width": 1, "height": 1)", piece));

		RailPresetStore read;
		REQUIRE(RailPresetStoreFromJson(file, read));
		REQUIRE(read.presets.size() == 2);
		CHECK(read.presets[0].name == "good");
		CHECK(read.presets[1].name == "of a game");
		CHECK(read.presets[1].scope == RailPresetScope::Game);
		CHECK(read.presets[1].game_id == 77);
	}

	SECTION("pieces this version does not know are left out") {
		const std::string file = R"({"version": 1, "presets": [{"name": "p", "scope": "global", "width": 2, "height": 1, "pieces": [
				{"kind": "track", "x": 0, "y": 0, "railtype": "RAIL", "track": 1},
				{"kind": "station", "x": 1, "y": 0, "railtype": "RAIL"},
				{"kind": "track", "x": 1, "y": 0, "railtype": "RAIL", "track": 9},
				{"kind": "signal", "x": 0, "y": 0, "railtype": "RAIL", "track": 1, "type": 5, "variant": 0, "style": 0, "dirs": 2}]}]})";
		RailPresetStore read;
		REQUIRE(RailPresetStoreFromJson(file, read));
		REQUIRE(read.presets.size() == 1);
		REQUIRE(read.presets[0].clip.pieces.size() == 2);
		CHECK(read.presets[0].clip.pieces[0].kind == RailClipKind::Track);
		CHECK(read.presets[0].clip.pieces[0].track == TRACK_Y);
		CHECK(read.presets[0].clip.pieces[1].kind == RailClipKind::Signal);
		CHECK(read.presets[0].clip.pieces[1].sigtype == SignalType::PathOneWay);
		CHECK(read.presets[0].clip.pieces[1].sigdirs == DirBit(DiagDirection::SE));
	}
}

/** A stand-in for the server: remembers what was sent. */
struct FakeSender {
	std::vector<int> sent;        ///< Every piece that was issued, in order.
	std::vector<int> unbuildable; ///< Pieces that fail their test: they are never sent.
	std::vector<int> present;     ///< Pieces that are there already.
	bool networking = true;       ///< Results come later, as in a network game.

	RailPasteOutcome operator()(int &op)
	{
		this->sent.push_back(op);
		if (std::ranges::find(this->unbuildable, op) != this->unbuildable.end()) return RailPasteOutcome::Failed;
		if (std::ranges::find(this->present, op) != this->present.end()) return RailPasteOutcome::Present;
		return this->networking ? RailPasteOutcome::Sent : RailPasteOutcome::Built;
	}
};

static std::vector<int> Ops(int count)
{
	std::vector<int> ops;
	for (int i = 0; i < count; i++) ops.push_back(i);
	return ops;
}

TEST_CASE("Rail copy paste - pacing")
{
	/* In a network game one command waits for the server at a time, and one is started per frame at most. */
	CHECK(RailPastePacingFor(true).max_in_flight == 1);
	CHECK(RailPastePacingFor(true).max_per_pump == 1);
	/* That is below what a server takes of a client per frame, and far below the queue that gets a client dropped. */
	static constexpr uint DEFAULT_COMMANDS_PER_FRAME = 2; // network.commands_per_frame
	static constexpr uint DEFAULT_MAX_COMMANDS_IN_QUEUE = 16; // network.max_commands_in_queue
	CHECK(RailPastePacingFor(true).max_per_pump < DEFAULT_COMMANDS_PER_FRAME);
	CHECK(RailPastePacingFor(true).max_in_flight < DEFAULT_MAX_COMMANDS_IN_QUEUE);
	/* Single player goes faster. */
	CHECK(RailPastePacingFor(false).max_per_pump > RailPastePacingFor(true).max_per_pump);
}

TEST_CASE("Rail copy paste - the queue of a paste in a network game")
{
	const RailPastePacing &pacing = RailPastePacingFor(true);
	RailPasteQueue<int> queue;
	FakeSender sender;
	auto pump = [&](uint64_t now = 0, bool blocked = false) { return queue.Pump(pacing, now, blocked, std::ref(sender)); };
	auto result = [&](int op, RailPasteOutcome outcome) { return queue.OnResult([op](const int &o) { return o == op; }, outcome); };

	CHECK_FALSE(queue.IsRunning());
	queue.Start(Ops(4));
	CHECK(queue.IsRunning());
	CHECK(queue.GetCounters().total == 4);

	SECTION("one command at a time, in order, each after the result of the one before") {
		CHECK(pump() == 1);
		CHECK(sender.sent == std::vector<int>{0});
		/* However often the game asks: nothing more goes while the server has not answered. */
		for (int i = 0; i < 100; i++) CHECK(pump() == 0);
		CHECK(queue.NumInFlight() == 1);
		CHECK(sender.sent.size() == 1);

		CHECK(result(0, RailPasteOutcome::Built));
		CHECK(queue.NumInFlight() == 0);
		CHECK(pump() == 1);
		CHECK(sender.sent == std::vector<int>{0, 1});

		CHECK(result(1, RailPasteOutcome::Built));
		CHECK(pump() == 1);
		CHECK(result(2, RailPasteOutcome::Built));
		CHECK(pump() == 1);
		CHECK_FALSE(queue.TakeFinished());
		CHECK(result(3, RailPasteOutcome::Built));

		CHECK(sender.sent == std::vector<int>{0, 1, 2, 3});
		CHECK_FALSE(queue.IsRunning());
		CHECK(queue.GetCounters() == RailPasteCounters{4, 4, 0, 0, 0});
		/* The end of a paste is told once. */
		CHECK(queue.TakeFinished());
		CHECK_FALSE(queue.TakeFinished());
		CHECK(pump() == 0);
	}

	SECTION("the queue goes on after a failure") {
		/* Piece 1 can not be built: its test fails, so nothing is sent for it. Piece 2 is there already. */
		sender.unbuildable = {1};
		sender.present = {2};

		CHECK(pump() == 1);
		/* The server refuses piece 0 (say, another company built there in the meantime). */
		CHECK(result(0, RailPasteOutcome::Failed));
		/* Pieces 1 and 2 have their result at once, so piece 3 follows in a later frame. */
		CHECK(pump() == 1);
		CHECK(queue.NumInFlight() == 0);
		CHECK(pump() == 1);
		CHECK(pump() == 1);
		CHECK(queue.NumInFlight() == 1);
		CHECK(result(3, RailPasteOutcome::Built));

		CHECK(sender.sent == std::vector<int>{0, 1, 2, 3});
		CHECK(queue.GetCounters() == RailPasteCounters{4, 1, 1, 2, 0});
		CHECK(queue.TakeFinished());
	}

	SECTION("cancel drops what was not sent, and still counts the command on its way") {
		CHECK(pump() == 1);
		queue.Cancel();
		CHECK(queue.NumPending() == 0);
		CHECK(queue.IsRunning());
		CHECK(pump() == 0);
		CHECK(sender.sent == std::vector<int>{0});

		CHECK(result(0, RailPasteOutcome::Built));
		CHECK_FALSE(queue.IsRunning());
		CHECK(queue.GetCounters() == RailPasteCounters{4, 1, 0, 0, 3});
		CHECK(queue.TakeFinished());
	}

	SECTION("cancel with nothing on its way ends the paste at once") {
		queue.Cancel();
		CHECK_FALSE(queue.IsRunning());
		CHECK(queue.GetCounters() == RailPasteCounters{4, 0, 0, 0, 4});
		CHECK(queue.TakeFinished());
		CHECK(sender.sent.empty());
	}

	SECTION("nothing is sent while the game is paused or the player sent a command himself") {
		CHECK(pump(0, true) == 0);
		CHECK(pump(100, true) == 0);
		CHECK(sender.sent.empty());
		CHECK(pump(200) == 1);
		CHECK(result(0, RailPasteOutcome::Built));
		CHECK(pump(300, true) == 0);
		CHECK(pump(400) == 1);
		CHECK(sender.sent == std::vector<int>{0, 1});
	}

	SECTION("a command the server never answers is counted as failed after a while") {
		CHECK(pump(1000) == 1);
		CHECK(pump(1000 + pacing.timeout_ms - 1) == 0);
		CHECK(queue.GetCounters().failed == 0);
		/* A pause does not count as waiting. */
		CHECK(pump(1000 + 5 * pacing.timeout_ms, true) == 0);
		CHECK(queue.GetCounters().failed == 0);
		CHECK(pump(1000 + 6 * pacing.timeout_ms - 1) == 0);
		CHECK(queue.GetCounters().failed == 0);
		/* Now it is given up, and the next piece goes. */
		CHECK(pump(1000 + 6 * pacing.timeout_ms) == 1);
		CHECK(queue.GetCounters().failed == 1);
		CHECK(sender.sent == std::vector<int>{0, 1});
		/* A late answer for the piece that was given up is not counted twice. */
		CHECK_FALSE(result(0, RailPasteOutcome::Built));
		CHECK(queue.GetCounters().built == 0);
	}

	SECTION("results of other commands are ignored") {
		CHECK(pump() == 1);
		CHECK_FALSE(result(7, RailPasteOutcome::Built));
		CHECK_FALSE(result(1, RailPasteOutcome::Built));
		CHECK(queue.NumInFlight() == 1);
		CHECK(queue.GetCounters().built == 0);
	}

	SECTION("a second paste joins the running one, a later one starts counting anew") {
		CHECK(pump() == 1);
		queue.Start({10, 11});
		CHECK(queue.GetCounters().total == 6);
		CHECK(result(0, RailPasteOutcome::Built));
		for (int op : {1, 2, 3, 10, 11}) {
			CHECK(pump() == 1);
			CHECK(result(op, RailPasteOutcome::Built));
		}
		CHECK(sender.sent == std::vector<int>{0, 1, 2, 3, 10, 11});
		CHECK(queue.GetCounters() == RailPasteCounters{6, 6, 0, 0, 0});
		CHECK(queue.TakeFinished());

		queue.Start({20});
		CHECK(queue.GetCounters() == RailPasteCounters{1, 0, 0, 0, 0});
	}

	SECTION("reset forgets the paste: the game it was for is gone") {
		CHECK(pump() == 1);
		queue.Reset();
		CHECK_FALSE(queue.IsRunning());
		CHECK(queue.GetCounters() == RailPasteCounters{});
		CHECK_FALSE(queue.TakeFinished());
		CHECK_FALSE(result(0, RailPasteOutcome::Built));
	}
}

TEST_CASE("Rail copy paste - the queue of a paste in single player")
{
	const RailPastePacing &pacing = RailPastePacingFor(false);
	RailPasteQueue<int> queue;
	FakeSender sender;
	sender.networking = false;
	sender.unbuildable = {3};
	sender.present = {5};

	queue.Start(Ops(static_cast<int>(pacing.max_per_pump) + 4));

	/* Commands execute at once, so a frame builds several, in order. */
	CHECK(queue.Pump(pacing, 0, false, std::ref(sender)) == pacing.max_per_pump);
	CHECK(queue.NumInFlight() == 0);
	CHECK(queue.NumPending() == 4);
	CHECK(queue.IsRunning());
	CHECK(queue.Pump(pacing, 0, true, std::ref(sender)) == 0);
	CHECK(queue.Pump(pacing, 0, false, std::ref(sender)) == 4);
	CHECK_FALSE(queue.IsRunning());

	CHECK(sender.sent == Ops(static_cast<int>(pacing.max_per_pump) + 4));
	CHECK(queue.GetCounters() == RailPasteCounters{pacing.max_per_pump + 4, pacing.max_per_pump + 2, 1, 1, 0});
	CHECK(queue.TakeFinished());
}
