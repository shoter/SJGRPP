/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste.cpp Copy and paste of railways: the copied layout, its rotation and the presets file. */

#include "stdafx.h"
#include "rail_copy_paste.h"
#include "rail.h"
#include "rail_map.h"
#include "road_map.h"
#include "bridge_map.h"
#include "tunnel_map.h"
#include "tunnelbridge_map.h"
#include "tunnelbridge.h"
#include "signal_func.h"
#include "track_func.h"
#include "direction_func.h"
#include "tilearea_type.h"
#include "fileio_func.h"
#include "settings_type.h"
#include "core/format.hpp"

#include <algorithm>
#include <charconv>

#include "safeguards.h"

RailLayout _rail_clipboard;
std::string _rail_clipboard_name;

std::pair<int, int> RailLayoutPiece::OtherEnd() const
{
	const TileIndexDiffC d = TileIndexDiffCByDiagDir(this->dir);
	return { this->x + d.x * this->length, this->y + d.y * this->length };
}

/** Sort the pieces in the order a plan builds them: by kind, then from north to south. */
void RailLayout::Sort()
{
	std::stable_sort(this->pieces.begin(), this->pieces.end(), [](const RailLayoutPiece &a, const RailLayoutPiece &b) {
		if (a.kind != b.kind) return a.kind < b.kind;
		if (a.y != b.y) return a.y < b.y;
		if (a.x != b.x) return a.x < b.x;
		return a.track < b.track;
	});
}

static int NormaliseTurns(int quarter_turns)
{
	return ((quarter_turns % 4) + 4) % 4;
}

/**
 * Rotate a diagonal direction by quarter turns anticlockwise on the screen (north-east becomes north-west).
 * This matches the tile offsets (x, y) -> (h - 1 - y, x) of RotateRailLayout.
 */
DiagDirection RotateDiagDir(DiagDirection dir, int quarter_turns)
{
	return static_cast<DiagDirection>((to_underlying(dir) + 3 * NormaliseTurns(quarter_turns)) % 4);
}

/** Rotate a track by quarter turns, like RotateDiagDir. */
Track RotateTrack(Track track, int quarter_turns)
{
	for (int i = NormaliseTurns(quarter_turns); i > 0; i--) {
		switch (track) {
			case TRACK_X: track = TRACK_Y; break;
			case TRACK_Y: track = TRACK_X; break;
			case TRACK_UPPER: track = TRACK_LEFT; break;
			case TRACK_LEFT: track = TRACK_LOWER; break;
			case TRACK_LOWER: track = TRACK_RIGHT; break;
			case TRACK_RIGHT: track = TRACK_UPPER; break;
			default: NOT_REACHED();
		}
	}
	return track;
}

/** Rotate a trackdir by quarter turns, like RotateDiagDir. */
Trackdir RotateTrackdir(Trackdir td, int quarter_turns)
{
	return TrackExitdirToTrackdir(RotateTrack(TrackdirToTrack(td), quarter_turns), RotateDiagDir(TrackdirToExitdir(td), quarter_turns));
}

/**
 * Rotate a layout by quarter turns anticlockwise on the screen.
 * One quarter turn moves the piece at (x, y) of a w x h layout to (h - 1 - y, x) of a h x w layout.
 */
RailLayout RotateRailLayout(const RailLayout &layout, int quarter_turns)
{
	RailLayout out = layout;
	for (int i = NormaliseTurns(quarter_turns); i > 0; i--) {
		RailLayout next;
		next.w = out.h;
		next.h = out.w;
		next.pieces.reserve(out.pieces.size());
		for (const RailLayoutPiece &p : out.pieces) {
			RailLayoutPiece r = p;
			r.x = out.h - 1 - p.y;
			r.y = p.x;
			if (p.kind == RailPieceKind::Track || p.kind == RailPieceKind::Signal) {
				r.track = RotateTrack(p.track, 1);
			} else {
				r.dir = RotateDiagDir(p.dir, 1);
			}
			if (p.kind == RailPieceKind::Signal) {
				const Trackdir td0 = TrackToTrackdir(p.track);
				const Trackdir new_td0 = TrackToTrackdir(r.track);
				r.signal_bits = 0;
				for (uint bit = 0; bit < 2; bit++) {
					if (!HasBit(p.signal_bits, bit)) continue;
					const Trackdir rotated = RotateTrackdir(bit == 0 ? td0 : ReverseTrackdir(td0), 1);
					SetBit(r.signal_bits, rotated == new_td0 ? 0 : 1);
				}
			}
			next.pieces.push_back(r);
		}
		out = std::move(next);
	}
	out.Sort();
	return out;
}

/* Presets file. */

static std::string LabelToHex(RailTypeLabel label)
{
	return fmt::format("{:02X}{:02X}{:02X}{:02X}", label[0], label[1], label[2], label[3]);
}

static std::optional<RailTypeLabel> LabelFromHex(std::string_view hex)
{
	if (hex.size() != 8) return std::nullopt;
	RailTypeLabel label;
	for (uint i = 0; i < 4; i++) {
		uint8_t v = 0;
		auto [ptr, ec] = std::from_chars(hex.data() + i * 2, hex.data() + i * 2 + 2, v, 16);
		if (ec != std::errc{} || ptr != hex.data() + i * 2 + 2) return std::nullopt;
		label[i] = v;
	}
	return label;
}

/**
 * Write presets in the text format of the presets file.
 * @param presets The presets.
 * @return The contents of the file.
 */
std::string SerialiseRailPresets(const std::vector<RailPreset> &presets)
{
	format_buffer buf;
	buf.append("# Railway presets of the copy and paste tool. Global presets have game 00000000.\n");
	buf.format("version {}\n", RAIL_PRESETS_FILE_VERSION);
	for (const RailPreset &preset : presets) {
		std::string name = preset.name;
		std::replace(name.begin(), name.end(), '\n', ' ');
		std::replace(name.begin(), name.end(), '\r', ' ');
		buf.format("preset {:08X} {} {} {}\n", preset.game_id, preset.layout.w, preset.layout.h, name);
		for (const RailLayoutPiece &p : preset.layout.pieces) {
			switch (p.kind) {
				case RailPieceKind::Track:
					buf.format("track {} {} {} {}\n", p.x, p.y, LabelToHex(p.railtype), to_underlying(p.track));
					break;
				case RailPieceKind::Depot:
					buf.format("depot {} {} {} {}\n", p.x, p.y, LabelToHex(p.railtype), to_underlying(p.dir));
					break;
				case RailPieceKind::Bridge:
					buf.format("bridge {} {} {} {} {} {}\n", p.x, p.y, LabelToHex(p.railtype), to_underlying(p.dir), p.length, p.bridge_type);
					break;
				case RailPieceKind::Tunnel:
					buf.format("tunnel {} {} {} {} {}\n", p.x, p.y, LabelToHex(p.railtype), to_underlying(p.dir), p.length);
					break;
				case RailPieceKind::Signal:
					buf.format("signal {} {} {} {} {} {} {}\n", p.x, p.y, to_underlying(p.track), to_underlying(p.sigtype), to_underlying(p.sigvar), p.style, p.signal_bits);
					break;
			}
		}
		buf.append("end\n");
	}
	return buf.to_string();
}

/** Split a line into words separated by spaces; at most max_words, the last one takes the rest of the line. */
static std::vector<std::string_view> SplitWords(std::string_view line, size_t max_words)
{
	std::vector<std::string_view> words;
	while (!line.empty()) {
		size_t start = line.find_first_not_of(' ');
		if (start == std::string_view::npos) break;
		line.remove_prefix(start);
		if (words.size() + 1 == max_words) {
			words.push_back(line);
			break;
		}
		size_t end = line.find(' ');
		words.push_back(line.substr(0, end));
		if (end == std::string_view::npos) break;
		line.remove_prefix(end);
	}
	return words;
}

template <typename T>
static bool ParseNumber(std::string_view s, T &out, int base = 10)
{
	auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out, base);
	return ec == std::errc{} && ptr == s.data() + s.size();
}

/** Parse one piece line; returns nothing when it is malformed. */
static std::optional<RailLayoutPiece> ParsePiece(const std::vector<std::string_view> &w, const RailLayout &layout)
{
	if (w.size() < 3) return std::nullopt;
	RailLayoutPiece p;
	if (!ParseNumber(w[1], p.x) || !ParseNumber(w[2], p.y)) return std::nullopt;
	if (p.x >= layout.w || p.y >= layout.h) return std::nullopt;

	auto label = [&](size_t i) -> bool {
		auto l = LabelFromHex(w[i]);
		if (!l.has_value()) return false;
		p.railtype = *l;
		return true;
	};
	auto dir = [&](size_t i) -> bool {
		uint8_t v;
		if (!ParseNumber(w[i], v) || v >= 4) return false;
		p.dir = static_cast<DiagDirection>(v);
		return true;
	};
	auto track = [&](size_t i) -> bool {
		uint8_t v;
		if (!ParseNumber(w[i], v) || v >= TRACK_END) return false;
		p.track = static_cast<Track>(v);
		return true;
	};
	auto other_end_inside = [&]() -> bool {
		if (p.length == 0) return false;
		auto [ox, oy] = p.OtherEnd();
		return ox >= 0 && oy >= 0 && ox < layout.w && oy < layout.h;
	};

	if (w[0] == "track") {
		p.kind = RailPieceKind::Track;
		if (w.size() != 5 || !label(3) || !track(4)) return std::nullopt;
	} else if (w[0] == "depot") {
		p.kind = RailPieceKind::Depot;
		if (w.size() != 5 || !label(3) || !dir(4)) return std::nullopt;
	} else if (w[0] == "bridge") {
		p.kind = RailPieceKind::Bridge;
		if (w.size() != 7 || !label(3) || !dir(4) || !ParseNumber(w[5], p.length) || !ParseNumber(w[6], p.bridge_type)) return std::nullopt;
		if (!other_end_inside()) return std::nullopt;
	} else if (w[0] == "tunnel") {
		p.kind = RailPieceKind::Tunnel;
		if (w.size() != 6 || !label(3) || !dir(4) || !ParseNumber(w[5], p.length)) return std::nullopt;
		if (!other_end_inside()) return std::nullopt;
	} else if (w[0] == "signal") {
		p.kind = RailPieceKind::Signal;
		uint8_t type, variant;
		if (w.size() != 8 || !track(3) || !ParseNumber(w[4], type) || !ParseNumber(w[5], variant) ||
				!ParseNumber(w[6], p.style) || !ParseNumber(w[7], p.signal_bits)) {
			return std::nullopt;
		}
		if (type >= to_underlying(SignalType::End) || variant >= to_underlying(SignalVariant::End)) return std::nullopt;
		if (p.signal_bits == 0 || p.signal_bits > 3) return std::nullopt;
		p.sigtype = static_cast<SignalType>(type);
		p.sigvar = static_cast<SignalVariant>(variant);
	} else {
		return std::nullopt;
	}
	return p;
}

/**
 * Read presets from the text format of the presets file.
 * Malformed pieces and presets are left out; a file of a newer version is refused as a whole.
 * @param text The contents of the file.
 * @return The presets, or nothing when the version of the file is not known.
 */
std::optional<std::vector<RailPreset>> ParseRailPresets(std::string_view text)
{
	std::vector<RailPreset> presets;
	std::optional<RailPreset> current;
	bool current_ok = true;
	bool have_version = false;

	while (!text.empty()) {
		size_t eol = text.find('\n');
		std::string_view line = text.substr(0, eol);
		text.remove_prefix(eol == std::string_view::npos ? text.size() : eol + 1);
		if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
		if (line.empty() || line[0] == '#') continue;

		if (!have_version) {
			auto w = SplitWords(line, 2);
			uint version;
			if (w.size() != 2 || w[0] != "version" || !ParseNumber(w[1], version)) return std::nullopt;
			if (version == 0 || version > RAIL_PRESETS_FILE_VERSION) return std::nullopt;
			have_version = true;
			continue;
		}

		if (line.starts_with("preset ")) {
			auto w = SplitWords(line, 5);
			current.emplace();
			current_ok = w.size() >= 4 && ParseNumber(w[1], current->game_id, 16) && ParseNumber(w[2], current->layout.w) &&
					ParseNumber(w[3], current->layout.h) && current->layout.w > 0 && current->layout.h > 0;
			if (w.size() == 5) current->name = std::string(w[4]);
			continue;
		}
		if (line == "end") {
			if (current.has_value() && current_ok && !current->layout.Empty()) {
				current->layout.Sort();
				presets.push_back(std::move(*current));
			}
			current.reset();
			continue;
		}
		if (!current.has_value() || !current_ok) continue;
		auto piece = ParsePiece(SplitWords(line, 8), current->layout);
		if (piece.has_value()) current->layout.pieces.push_back(*piece);
	}
	if (!have_version) return std::vector<RailPreset>{};
	return presets;
}

/**
 * Get the presets to show in a game: the global ones and the ones of the game.
 * @param presets All presets.
 * @param game_id Unique id of the game; 0 when it has none.
 * @return Indices into \a presets.
 */
std::vector<size_t> VisibleRailPresets(const std::vector<RailPreset> &presets, uint32_t game_id)
{
	std::vector<size_t> out;
	for (size_t i = 0; i < presets.size(); i++) {
		if (presets[i].game_id == 0 || (game_id != 0 && presets[i].game_id == game_id)) out.push_back(i);
	}
	return out;
}

/* Map dependent parts. */

/**
 * Copy the rail infrastructure of a company in a rectangle of the map.
 * @param corner1 One corner of the rectangle.
 * @param corner2 The opposite corner.
 * @param owner The company whose infrastructure is copied.
 * @return The layout, with offsets from the north corner of the rectangle.
 */
RailLayout CopyRailLayout(TileIndex corner1, TileIndex corner2, CompanyID owner)
{
	const TileArea area(corner1, corner2);
	RailLayout layout;
	layout.w = area.w;
	layout.h = area.h;
	const uint x0 = TileX(area.tile);
	const uint y0 = TileY(area.tile);

	auto add_track = [&](TileIndex tile, Track track, RailType rt) {
		if (rt == INVALID_RAILTYPE) return;
		RailLayoutPiece p;
		p.kind = RailPieceKind::Track;
		p.x = TileX(tile) - x0;
		p.y = TileY(tile) - y0;
		p.railtype = GetRailTypeInfo(rt)->label;
		p.track = track;
		layout.pieces.push_back(p);
	};

	for (TileIndex tile : area) {
		const uint16_t px = TileX(tile) - x0;
		const uint16_t py = TileY(tile) - y0;
		switch (GetTileType(tile)) {
			case TileType::Railway: {
				if (GetTileOwner(tile) != owner) break;
				if (IsRailDepot(tile)) {
					RailLayoutPiece p;
					p.kind = RailPieceKind::Depot;
					p.x = px;
					p.y = py;
					p.railtype = GetRailTypeInfo(GetRailType(tile))->label;
					p.dir = GetRailDepotDirection(tile);
					layout.pieces.push_back(p);
					break;
				}
				for (Track track : SetTrackBitIterator(GetTrackBits(tile))) {
					add_track(tile, track, GetTileRailTypeByTrack(tile, track));
				}
				if (!HasSignals(tile)) break;
				for (Track track : SetTrackBitIterator(GetTrackBits(tile))) {
					if (!HasSignalOnTrack(tile, track)) continue;
					const Trackdir td0 = TrackToTrackdir(track);
					RailLayoutPiece p;
					p.kind = RailPieceKind::Signal;
					p.x = px;
					p.y = py;
					p.track = track;
					p.sigtype = GetSignalType(tile, track);
					p.sigvar = GetSignalVariant(tile, track);
					p.style = GetSignalStyle(tile, track);
					if ((GetPresentSignals(tile) & SignalAlongTrackdir(td0)) != 0) SetBit(p.signal_bits, 0);
					if ((GetPresentSignals(tile) & SignalAlongTrackdir(ReverseTrackdir(td0))) != 0) SetBit(p.signal_bits, 1);
					if (p.signal_bits != 0) layout.pieces.push_back(p);
				}
				break;
			}

			case TileType::Road:
				if (IsLevelCrossing(tile) && GetTileOwner(tile) == owner) {
					add_track(tile, GetCrossingRailTrack(tile), GetRailType(tile));
				}
				break;

			case TileType::TunnelBridge: {
				if (GetTunnelBridgeTransportType(tile) != TransportType::Rail || GetTileOwner(tile) != owner) break;
				const DiagDirection dir = GetTunnelBridgeDirection(tile);
				/* Copy a tunnel or bridge once, from the end with the lower coordinates. */
				if (dir != DiagDirection::SW && dir != DiagDirection::SE) break;
				const TileIndex other = GetOtherTunnelBridgeEnd(tile);
				if (!area.Contains(other)) break;

				RailLayoutPiece p;
				p.kind = IsTunnel(tile) ? RailPieceKind::Tunnel : RailPieceKind::Bridge;
				p.x = px;
				p.y = py;
				p.railtype = GetRailTypeInfo(GetRailType(tile))->label;
				p.dir = dir;
				p.length = DistanceManhattan(tile, other);
				if (IsBridge(tile)) p.bridge_type = GetBridgeType(tile);
				layout.pieces.push_back(p);

				if (IsBridge(tile)) {
					/* The extra track of custom bridge heads. */
					for (TileIndex end : { tile, other }) {
						const TrackBits extra = GetCustomBridgeHeadTrackBits(end) & ~GetAcrossTunnelBridgeTrackBits(end);
						for (Track track : SetTrackBitIterator(extra)) {
							add_track(end, track, GetTileRailTypeByTrack(end, track));
						}
					}
				}
				break;
			}

			default:
				break;
		}
	}
	layout.Sort();
	return layout;
}

/** Get the unique id of the game for presets of "this game": the id kept in the savegame and sent to clients. */
uint32_t CurrentRailPresetGameId()
{
	return _settings_game.game_creation.generation_unique_id;
}

static std::vector<RailPreset> _rail_presets;
static bool _rail_presets_loaded = false;

static std::string RailPresetsFilename()
{
	return _personal_dir + "rail_presets.cfg";
}

/** Read the presets file again. */
void ReloadRailPresets()
{
	_rail_presets.clear();
	_rail_presets_loaded = true;

	auto f = FileHandle::Open(RailPresetsFilename(), "rb");
	if (!f.has_value()) return;
	std::string text;
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), *f)) > 0) text.append(buf, n);
	auto presets = ParseRailPresets(text);
	if (presets.has_value()) _rail_presets = std::move(*presets);
}

/** Get all presets of the presets file (of every game). */
std::vector<RailPreset> &GetRailPresets()
{
	if (!_rail_presets_loaded) ReloadRailPresets();
	return _rail_presets;
}

/**
 * Write the presets to the presets file.
 * @return Whether the file was written.
 */
bool SaveRailPresets()
{
	const std::string text = SerialiseRailPresets(GetRailPresets());
	auto f = FileHandle::Open(RailPresetsFilename(), "wb");
	if (!f.has_value()) return false;
	return fwrite(text.data(), 1, text.size(), *f) == text.size();
}
