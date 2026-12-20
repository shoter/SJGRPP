/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste.cpp Test the copied rail layouts: rotation and the presets file. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../rail_copy_paste.h"
#include "../track_func.h"
#include "../direction_func.h"

#include "../safeguards.h"

static const RailTypeLabel ELRL{"ELRL"};

static RailLayoutPiece Track_(uint16_t x, uint16_t y, Track track)
{
	RailLayoutPiece p;
	p.kind = RailPieceKind::Track;
	p.x = x;
	p.y = y;
	p.railtype = ELRL;
	p.track = track;
	return p;
}

static RailLayoutPiece Signal_(uint16_t x, uint16_t y, Track track, uint8_t bits)
{
	RailLayoutPiece p;
	p.kind = RailPieceKind::Signal;
	p.x = x;
	p.y = y;
	p.track = track;
	p.sigtype = SignalType::PathOneWay;
	p.sigvar = SignalVariant::Semaphore;
	p.style = 0;
	p.signal_bits = bits;
	return p;
}

/** A layout with every kind of piece. */
static RailLayout SampleLayout()
{
	RailLayout l;
	l.w = 6;
	l.h = 3;
	l.pieces.push_back(Track_(0, 0, TRACK_X));
	l.pieces.push_back(Track_(1, 0, TRACK_X));
	l.pieces.push_back(Track_(1, 0, TRACK_LOWER));
	l.pieces.push_back(Track_(2, 1, TRACK_UPPER));
	l.pieces.push_back(Track_(3, 2, TRACK_Y));
	l.pieces.push_back(Signal_(1, 0, TRACK_X, 1));
	l.pieces.push_back(Signal_(2, 1, TRACK_UPPER, 2));
	l.pieces.push_back(Signal_(3, 2, TRACK_Y, 3));
	RailLayoutPiece depot;
	depot.kind = RailPieceKind::Depot;
	depot.x = 0;
	depot.y = 2;
	depot.railtype = ELRL;
	depot.dir = DiagDirection::NE;
	l.pieces.push_back(depot);
	RailLayoutPiece bridge;
	bridge.kind = RailPieceKind::Bridge;
	bridge.x = 1;
	bridge.y = 1;
	bridge.railtype = ELRL;
	bridge.dir = DiagDirection::SW;
	bridge.length = 4;
	bridge.bridge_type = 5;
	l.pieces.push_back(bridge);
	RailLayoutPiece tunnel;
	tunnel.kind = RailPieceKind::Tunnel;
	tunnel.x = 5;
	tunnel.y = 0;
	tunnel.railtype = RailTypeLabel{"RAIL"};
	tunnel.dir = DiagDirection::SE;
	tunnel.length = 2;
	l.pieces.push_back(tunnel);
	l.Sort();
	return l;
}

TEST_CASE("Rail copy and paste - rotation of directions and tracks")
{
	/* A quarter turn anticlockwise on the screen. */
	CHECK(RotateDiagDir(DiagDirection::NE, 1) == DiagDirection::NW);
	CHECK(RotateDiagDir(DiagDirection::NW, 1) == DiagDirection::SW);
	CHECK(RotateDiagDir(DiagDirection::SW, 1) == DiagDirection::SE);
	CHECK(RotateDiagDir(DiagDirection::SE, 1) == DiagDirection::NE);
	CHECK(RotateDiagDir(DiagDirection::NE, -1) == DiagDirection::SE);

	CHECK(RotateTrack(TRACK_X, 1) == TRACK_Y);
	CHECK(RotateTrack(TRACK_Y, 1) == TRACK_X);
	CHECK(RotateTrack(TRACK_UPPER, 1) == TRACK_LEFT);
	CHECK(RotateTrack(TRACK_LEFT, 1) == TRACK_LOWER);
	CHECK(RotateTrack(TRACK_LOWER, 1) == TRACK_RIGHT);
	CHECK(RotateTrack(TRACK_RIGHT, 1) == TRACK_UPPER);

	for (Track t = TRACK_BEGIN; t < TRACK_END; t++) {
		CHECK(RotateTrack(t, 4) == t);
		/* The edges a track connects turn with the track. */
		for (DiagDirection d : { DiagDirection::NE, DiagDirection::SE, DiagDirection::SW, DiagDirection::NW }) {
			const bool connects = (DiagdirReachesTracks(d) & TrackToTrackBits(t)) != 0;
			const bool rotated_connects = (DiagdirReachesTracks(RotateDiagDir(d, 1)) & TrackToTrackBits(RotateTrack(t, 1))) != 0;
			CHECK(connects == rotated_connects);
		}
	}

	for (Track t = TRACK_BEGIN; t < TRACK_END; t++) {
		for (Trackdir td : { TrackToTrackdir(t), ReverseTrackdir(TrackToTrackdir(t)) }) {
			const Trackdir r = RotateTrackdir(td, 1);
			CHECK(TrackdirToTrack(r) == RotateTrack(t, 1));
			CHECK(TrackdirToExitdir(r) == RotateDiagDir(TrackdirToExitdir(td), 1));
			CHECK(RotateTrackdir(td, 4) == td);
		}
	}
}

TEST_CASE("Rail copy and paste - rotation of a layout")
{
	const RailLayout l = SampleLayout();

	const RailLayout r = RotateRailLayout(l, 1);
	CHECK(r.w == l.h);
	CHECK(r.h == l.w);
	CHECK(r.pieces.size() == l.pieces.size());

	/* The track at (0, 0) along X of a 6 x 3 layout is at (2, 0) along Y. */
	RailLayoutPiece expected = Track_(2, 0, TRACK_Y);
	CHECK(std::find(r.pieces.begin(), r.pieces.end(), expected) != r.pieces.end());

	/* Every piece and the other end of bridges and tunnels stay inside. */
	for (int turns = 0; turns < 4; turns++) {
		const RailLayout t = RotateRailLayout(l, turns);
		for (const RailLayoutPiece &p : t.pieces) {
			CHECK(p.x < t.w);
			CHECK(p.y < t.h);
			if (p.kind == RailPieceKind::Bridge || p.kind == RailPieceKind::Tunnel) {
				auto [ox, oy] = p.OtherEnd();
				CHECK(ox >= 0);
				CHECK(oy >= 0);
				CHECK(ox < t.w);
				CHECK(oy < t.h);
			}
		}
	}

	CHECK(RotateRailLayout(l, 4) == l);
	CHECK(RotateRailLayout(RotateRailLayout(l, 1), 3) == l);
	CHECK(RotateRailLayout(RotateRailLayout(l, 2), 2) == l);
	CHECK(RotateRailLayout(l, -1) == RotateRailLayout(l, 3));
}

TEST_CASE("Rail copy and paste - rotation keeps the direction of signals")
{
	for (Track t = TRACK_BEGIN; t < TRACK_END; t++) {
		for (uint8_t bits = 1; bits <= 3; bits++) {
			RailLayout l;
			l.w = 1;
			l.h = 1;
			l.pieces.push_back(Signal_(0, 0, t, bits));
			const RailLayout r = RotateRailLayout(l, 1);
			REQUIRE(r.pieces.size() == 1);
			const RailLayoutPiece &p = r.pieces[0];
			CHECK(p.track == RotateTrack(t, 1));
			CHECK(p.signal_bits != 0);
			/* The signal for a trackdir faces the rotated trackdir. */
			const Trackdir td0 = TrackToTrackdir(t);
			for (uint bit = 0; bit < 2; bit++) {
				const Trackdir td = bit == 0 ? td0 : ReverseTrackdir(td0);
				const Trackdir rotated = RotateTrackdir(td, 1);
				const uint rbit = rotated == TrackToTrackdir(p.track) ? 0 : 1;
				CHECK(HasBit(bits, bit) == HasBit(p.signal_bits, rbit));
			}
		}
	}
}

TEST_CASE("Rail copy and paste - presets file round trip")
{
	std::vector<RailPreset> presets;
	presets.push_back({"Junction", 0, SampleLayout()});
	presets.push_back({"Station throat \xC3\xB3 with spaces", 0xDEADBEEF, RotateRailLayout(SampleLayout(), 1)});

	const std::string text = SerialiseRailPresets(presets);
	CHECK(text.find("version 1\n") != std::string::npos);

	auto parsed = ParseRailPresets(text);
	REQUIRE(parsed.has_value());
	CHECK(*parsed == presets);

	/* Windows line ends are fine too. */
	std::string crlf;
	for (char c : text) {
		if (c == '\n') crlf += '\r';
		crlf += c;
	}
	auto parsed_crlf = ParseRailPresets(crlf);
	REQUIRE(parsed_crlf.has_value());
	CHECK(*parsed_crlf == presets);
}

TEST_CASE("Rail copy and paste - presets file versions and bad lines")
{
	/* An empty or missing file has no presets. */
	auto empty = ParseRailPresets("");
	REQUIRE(empty.has_value());
	CHECK(empty->empty());

	/* A newer version is not read, so that it is not overwritten with less. */
	CHECK_FALSE(ParseRailPresets("version 2\npreset 00000000 1 1 x\ntrack 0 0 5241494C 0\nend\n").has_value());
	CHECK_FALSE(ParseRailPresets("garbage\n").has_value());

	/* Malformed pieces are left out, the rest is read. */
	auto parsed = ParseRailPresets(
			"version 1\n"
			"preset 00000000 2 1 A\n"
			"track 0 0 5241494C 0\n"
			"track 5 0 5241494C 0\n"   // outside the layout
			"track 1 0 52414C 0\n"     // bad label
			"track 1 0 5241494C 9\n"   // bad track
			"signal 0 0 0 9 0 0 1\n"   // bad signal type
			"signal 0 0 0 4 0 0 0\n"   // no signal
			"bridge 0 0 5241494C 2 5 0\n" // other end outside
			"teleporter 0 0\n"         // unknown kind
			"end\n"
			"preset 00000000 0 1 empty size\n"
			"track 0 0 5241494C 0\n"
			"end\n"
			"preset 00000001 1 1 only bad pieces\n"
			"track 3 3 5241494C 0\n"
			"end\n");
	REQUIRE(parsed.has_value());
	REQUIRE(parsed->size() == 1);
	CHECK((*parsed)[0].name == "A");
	REQUIRE((*parsed)[0].layout.pieces.size() == 1);
	const RailLayoutPiece &p = (*parsed)[0].layout.pieces[0];
	CHECK(p.kind == RailPieceKind::Track);
	CHECK(p.x == 0);
	CHECK(p.track == TRACK_X);
	CHECK(p.railtype == RailTypeLabel{"RAIL"});
}

TEST_CASE("Rail copy and paste - presets of this game")
{
	std::vector<RailPreset> presets;
	presets.push_back({"global 1", 0, SampleLayout()});
	presets.push_back({"game A", 0xA, SampleLayout()});
	presets.push_back({"game B", 0xB, SampleLayout()});
	presets.push_back({"global 2", 0, SampleLayout()});

	CHECK(VisibleRailPresets(presets, 0xA) == std::vector<size_t>{0, 1, 3});
	CHECK(VisibleRailPresets(presets, 0xB) == std::vector<size_t>{0, 2, 3});
	CHECK(VisibleRailPresets(presets, 0xC) == std::vector<size_t>{0, 3});
	/* A game without an id sees only the global presets. */
	CHECK(VisibleRailPresets(presets, 0) == std::vector<size_t>{0, 3});
}
