/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_blueprint.cpp Copy and paste of railways: the blueprint, its rotation, its text form and taking it from the map. */

#include "stdafx.h"
#include "rail_blueprint.h"
#include "bridge_map.h"
#include "rail.h"
#include "rail_map.h"
#include "road_map.h"
#include "settings_type.h"
#include "signal_func.h"
#include "signal_type.h"
#include "string_func.h"
#include "track_func.h"
#include "tunnel_map.h"
#include "tunnelbridge_map.h"

#include <algorithm>

#include "safeguards.h"

/** Tile offset of one step in a direction: NE, SE, SW, NW. */
static constexpr int8_t _blueprint_dir_dx[] = {-1, 0, 1, 0};
static constexpr int8_t _blueprint_dir_dy[] = {0, 1, 0, -1};

uint16_t RailBlueprintItem::EndX() const
{
	if (!this->IsSpan()) return this->x;
	return static_cast<uint16_t>(this->x + _blueprint_dir_dx[this->dir & 3] * this->length);
}

uint16_t RailBlueprintItem::EndY() const
{
	if (!this->IsSpan()) return this->y;
	return static_cast<uint16_t>(this->y + _blueprint_dir_dy[this->dir & 3] * this->length);
}

uint RailBlueprint::CountItems(RailBlueprintItemType type) const
{
	return static_cast<uint>(std::ranges::count_if(this->items, [type](const RailBlueprintItem &item) { return item.type == type; }));
}

/** Put the pieces in their fixed order and drop pieces that are there twice, so equal blueprints compare equal. */
void RailBlueprint::Normalise()
{
	std::ranges::sort(this->items);
	auto dup = std::ranges::unique(this->items);
	this->items.erase(dup.begin(), dup.end());
}

/**
 * Whether the blueprint is one that can be built: it has pieces, a size within the limits and every piece inside it.
 * The text form of a blueprint comes from other players, so nothing in it is trusted before this said yes.
 */
bool RailBlueprint::IsValid() const
{
	if (this->width == 0 || this->height == 0 || this->width > RAIL_BLUEPRINT_MAX_SIZE || this->height > RAIL_BLUEPRINT_MAX_SIZE) return false;
	if (this->items.empty() || this->items.size() > RAIL_BLUEPRINT_MAX_ITEMS) return false;
	if (this->railtypes.size() > RAIL_BLUEPRINT_MAX_RAILTYPES) return false;
	if (this->name.size() > RAIL_BLUEPRINT_MAX_NAME_BYTES) return false;

	for (const RailBlueprintItem &item : this->items) {
		if (item.type >= RailBlueprintItemType::End) return false;
		if (item.x >= this->width || item.y >= this->height) return false;

		const bool is_signal = item.type == RailBlueprintItemType::Signal;
		if (!is_signal && item.railtype >= this->railtypes.size()) return false;
		if (is_signal && item.railtype != 0) return false;

		switch (item.type) {
			case RailBlueprintItemType::Track:
			case RailBlueprintItemType::Signal:
				if (item.dir >= TRACK_END) return false;
				break;

			default:
				if (item.dir >= to_underlying(DiagDirection::End)) return false;
				break;
		}

		if (is_signal) {
			if (item.sig_type >= to_underlying(SignalType::End) || item.sig_variant >= to_underlying(SignalVariant::End)) return false;
			if (item.sig_dirs == 0 || item.sig_dirs > 3) return false;
		} else if (item.sig_type != 0 || item.sig_variant != 0 || item.sig_style != 0 || item.sig_dirs != 0) {
			return false;
		}

		if (item.IsSpan()) {
			if (item.length == 0 || item.length >= RAIL_BLUEPRINT_MAX_SIZE) return false;
			/* The end is start + length steps; unsigned wrap around makes an end before the first tile too large. */
			if (item.EndX() >= this->width || item.EndY() >= this->height) return false;
		} else if (item.length != 0) {
			return false;
		}
		if (item.type != RailBlueprintItemType::Bridge && item.bridge_type != 0) return false;
	}
	return true;
}

/**
 * Turn a track a quarter turn clockwise, as seen on the screen: the northern corner of its tile becomes the eastern one.
 */
Track RotateRailBlueprintTrack(Track track)
{
	switch (track) {
		case TRACK_X:     return TRACK_Y;
		case TRACK_Y:     return TRACK_X;
		case TRACK_UPPER: return TRACK_RIGHT;
		case TRACK_RIGHT: return TRACK_LOWER;
		case TRACK_LOWER: return TRACK_LEFT;
		case TRACK_LEFT:  return TRACK_UPPER;
		default: return INVALID_TRACK;
	}
}

/** Turn a track with a direction a quarter turn clockwise, as seen on the screen. */
Trackdir RotateRailBlueprintTrackdir(Trackdir trackdir)
{
	switch (trackdir) {
		case TRACKDIR_X_NE:    return TRACKDIR_Y_SE;
		case TRACKDIR_Y_SE:    return TRACKDIR_X_SW;
		case TRACKDIR_X_SW:    return TRACKDIR_Y_NW;
		case TRACKDIR_Y_NW:    return TRACKDIR_X_NE;
		case TRACKDIR_UPPER_E: return TRACKDIR_RIGHT_S;
		case TRACKDIR_RIGHT_S: return TRACKDIR_LOWER_W;
		case TRACKDIR_LOWER_W: return TRACKDIR_LEFT_N;
		case TRACKDIR_LEFT_N:  return TRACKDIR_UPPER_E;
		case TRACKDIR_UPPER_W: return TRACKDIR_RIGHT_N;
		case TRACKDIR_RIGHT_N: return TRACKDIR_LOWER_E;
		case TRACKDIR_LOWER_E: return TRACKDIR_LEFT_S;
		case TRACKDIR_LEFT_S:  return TRACKDIR_UPPER_W;
		default: return INVALID_TRACKDIR;
	}
}

/**
 * The blueprint turned clockwise, as seen on the screen.
 * @param quarter_turns Number of quarter turns; 4 is the blueprint itself.
 */
RailBlueprint RailBlueprint::Rotated(uint quarter_turns) const
{
	RailBlueprint bp = *this;
	for (uint turn = quarter_turns % 4; turn > 0; turn--) {
		const uint16_t old_width = bp.width;
		for (RailBlueprintItem &item : bp.items) {
			/* A step (dx, dy) becomes (dy, -dx): north east turns to south east. */
			const uint16_t new_x = item.y;
			const uint16_t new_y = static_cast<uint16_t>(old_width - 1 - item.x);
			item.x = new_x;
			item.y = new_y;

			switch (item.type) {
				case RailBlueprintItemType::Track:
					item.dir = RotateRailBlueprintTrack(item.GetTrack());
					break;

				case RailBlueprintItemType::Signal: {
					const Trackdir along = TrackToTrackdir(item.GetTrack());
					const Trackdir new_along = RotateRailBlueprintTrackdir(along);
					const Track new_track = TrackdirToTrack(new_along);
					/* The signal bits are relative to the first direction of the track, which need not turn into the first one. */
					if (TrackToTrackdir(new_track) != new_along) item.sig_dirs = ((item.sig_dirs & 1) << 1) | ((item.sig_dirs & 2) >> 1);
					item.dir = new_track;
					break;
				}

				default:
					item.dir = (item.dir + 1) & 3;
					break;
			}
		}
		std::swap(bp.width, bp.height);
	}
	bp.Normalise();
	return bp;
}

/**
 * The stage of pasting a piece is built in. A stage starts when everything of the stages before it is done: bridges and
 * tunnels come first, as the tracks on their ramps need them; signals come last, as they need their track.
 */
uint GetRailBlueprintPasteStage(RailBlueprintItemType type)
{
	switch (type) {
		case RailBlueprintItemType::Bridge:
		case RailBlueprintItemType::Tunnel:
			return 0;

		case RailBlueprintItemType::Signal:
			return 2;

		default:
			return 1;
	}
}

/** The order the pieces of a blueprint are built in: indices into RailBlueprint::items, by stage. */
std::vector<uint32_t> GetRailBlueprintPasteOrder(const RailBlueprint &bp)
{
	std::vector<uint32_t> order(bp.items.size());
	for (uint32_t i = 0; i < order.size(); i++) order[i] = i;
	std::ranges::stable_sort(order, [&bp](uint32_t a, uint32_t b) {
		return GetRailBlueprintPasteStage(bp.items[a].type) < GetRailBlueprintPasteStage(bp.items[b].type);
	});
	return order;
}

/** Make a text usable as the name of a blueprint, preset or folder: valid, in one line, trimmed and not too long. */
std::string SanitiseRailBlueprintName(std::string_view name)
{
	std::string in{name};
	for (char &c : in) {
		if (c == '\n' || c == '\r' || c == '\t') c = ' ';
	}
	std::string out = StrMakeValid(in);
	while (!out.empty() && out.front() == ' ') out.erase(out.begin());

	/* Keep whole characters only. */
	size_t chars = 0;
	size_t pos = 0;
	while (pos < out.size()) {
		size_t next = pos + 1;
		while (next < out.size() && (static_cast<uint8_t>(out[next]) & 0xC0) == 0x80) next++;
		if (chars == RAIL_BLUEPRINT_MAX_NAME_CHARS) break;
		chars++;
		pos = next;
	}
	out.resize(pos);
	while (!out.empty() && out.back() == ' ') out.pop_back();
	return out;
}

/* The text form: the prefix, then the bytes below in base64 (the URL alphabet, no padding).
 *   name:      length, bytes
 *   size:      width, height
 *   railtypes: count, 4 bytes of label each
 *   pieces:    count, then per piece: type, x, y and
 *                Track:  rail type, track
 *                Signal: track, signal type, variant, style, directions
 *                Depot:  rail type, direction of the exit
 *                Bridge: rail type, direction, length, bridge type
 *                Tunnel: rail type, direction, length
 *   checksum:  4 bytes, FNV-1a of everything before it
 * Numbers without a size are 7 bits per byte, lowest first, the top bit set on all but the last byte. */

static constexpr std::string_view _base64_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static std::string Base64Encode(const std::vector<uint8_t> &data)
{
	std::string out;
	out.reserve((data.size() * 4 + 2) / 3);
	uint32_t acc = 0;
	int bits = 0;
	for (uint8_t b : data) {
		acc = (acc << 8) | b;
		bits += 8;
		while (bits >= 6) {
			bits -= 6;
			out.push_back(_base64_chars[(acc >> bits) & 0x3F]);
		}
	}
	if (bits > 0) out.push_back(_base64_chars[(acc << (6 - bits)) & 0x3F]);
	return out;
}

static bool Base64Decode(std::string_view text, std::vector<uint8_t> &out)
{
	out.reserve(text.size() * 3 / 4);
	uint32_t acc = 0;
	int bits = 0;
	for (char c : text) {
		const size_t value = _base64_chars.find(c);
		if (value == std::string_view::npos) return false;
		acc = (acc << 6) | static_cast<uint32_t>(value);
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			out.push_back(static_cast<uint8_t>(acc >> bits));
		}
	}
	/* What is left are the bits that filled up the last character: they have to be zero. */
	return bits < 6 && (acc & ((1U << bits) - 1)) == 0;
}

static uint32_t Fnv1a(const uint8_t *data, size_t length)
{
	uint32_t hash = 2166136261U;
	for (size_t i = 0; i < length; i++) {
		hash ^= data[i];
		hash *= 16777619U;
	}
	return hash;
}

static void PutNumber(std::vector<uint8_t> &out, uint32_t value)
{
	while (value >= 0x80) {
		out.push_back(static_cast<uint8_t>(value) | 0x80);
		value >>= 7;
	}
	out.push_back(static_cast<uint8_t>(value));
}

/** Reader of the bytes of a text form; every read checks the end, and fails from then on. */
struct BlueprintReader {
	const uint8_t *data;
	size_t size;
	size_t pos = 0;
	bool ok = true;

	uint8_t Byte()
	{
		if (this->pos >= this->size) {
			this->ok = false;
			return 0;
		}
		return this->data[this->pos++];
	}

	uint32_t Number()
	{
		uint32_t value = 0;
		for (int shift = 0; shift < 21; shift += 7) {
			const uint8_t b = this->Byte();
			value |= static_cast<uint32_t>(b & 0x7F) << shift;
			if ((b & 0x80) == 0) return value;
		}
		/* No number of a blueprint needs more than three bytes. */
		this->ok = false;
		return 0;
	}
};

/** The text form of a blueprint, to give to another player. */
std::string EncodeRailBlueprint(const RailBlueprint &bp)
{
	std::vector<uint8_t> out;
	const std::string name = SanitiseRailBlueprintName(bp.name);
	PutNumber(out, static_cast<uint32_t>(name.size()));
	out.insert(out.end(), name.begin(), name.end());
	PutNumber(out, bp.width);
	PutNumber(out, bp.height);
	PutNumber(out, static_cast<uint32_t>(bp.railtypes.size()));
	for (uint32_t label : bp.railtypes) {
		for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(label >> shift));
	}
	PutNumber(out, static_cast<uint32_t>(bp.items.size()));
	for (const RailBlueprintItem &item : bp.items) {
		out.push_back(to_underlying(item.type));
		PutNumber(out, item.x);
		PutNumber(out, item.y);
		switch (item.type) {
			case RailBlueprintItemType::Signal:
				out.insert(out.end(), {item.dir, item.sig_type, item.sig_variant, item.sig_style, item.sig_dirs});
				break;

			case RailBlueprintItemType::Bridge:
			case RailBlueprintItemType::Tunnel:
				out.insert(out.end(), {item.railtype, item.dir});
				PutNumber(out, item.length);
				if (item.type == RailBlueprintItemType::Bridge) out.push_back(item.bridge_type);
				break;

			default:
				out.insert(out.end(), {item.railtype, item.dir});
				break;
		}
	}
	const uint32_t checksum = Fnv1a(out.data(), out.size());
	for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(checksum >> shift));

	return std::string{RAIL_BLUEPRINT_TEXT_PREFIX} + Base64Encode(out);
}

/**
 * Read the text form of a blueprint. The text comes from somewhere else, so everything is checked: a text that is not
 * exactly a blueprint this build could have written is refused.
 * @param text The text; white space around it and inside it is ignored, as chat programs like to add it.
 * @param error If not nullptr, set to why the text was refused.
 * @return The blueprint, or nothing.
 */
std::optional<RailBlueprint> DecodeRailBlueprint(std::string_view text, std::string *error)
{
	auto fail = [error](std::string_view why) -> std::optional<RailBlueprint> {
		if (error != nullptr) *error = why;
		return std::nullopt;
	};

	if (text.size() > RAIL_BLUEPRINT_MAX_TEXT_LENGTH) return fail("too long");

	std::string compact;
	compact.reserve(text.size());
	for (char c : text) {
		if (c != ' ' && c != '\n' && c != '\r' && c != '\t') compact.push_back(c);
	}
	if (!compact.starts_with(RAIL_BLUEPRINT_TEXT_PREFIX)) {
		/* Tell a blueprint of a newer format from something that is no blueprint at all. */
		if (compact.starts_with("SJRB")) return fail("unknown version");
		return fail("not a blueprint");
	}

	std::vector<uint8_t> data;
	if (!Base64Decode(std::string_view{compact}.substr(RAIL_BLUEPRINT_TEXT_PREFIX.size()), data)) return fail("bad characters");
	if (data.size() < 4) return fail("too short");

	const size_t body = data.size() - 4;
	uint32_t checksum = 0;
	for (size_t i = body; i < data.size(); i++) checksum = (checksum << 8) | data[i];
	if (checksum != Fnv1a(data.data(), body)) return fail("damaged");

	BlueprintReader r{data.data(), body};
	RailBlueprint bp;

	const uint32_t name_length = r.Number();
	if (!r.ok || name_length > RAIL_BLUEPRINT_MAX_NAME_BYTES || name_length > r.size - r.pos) return fail("bad name");
	bp.name = SanitiseRailBlueprintName(std::string_view{reinterpret_cast<const char *>(r.data + r.pos), name_length});
	r.pos += name_length;

	const uint32_t width = r.Number();
	const uint32_t height = r.Number();
	if (!r.ok || width == 0 || height == 0 || width > RAIL_BLUEPRINT_MAX_SIZE || height > RAIL_BLUEPRINT_MAX_SIZE) return fail("bad size");
	bp.width = static_cast<uint16_t>(width);
	bp.height = static_cast<uint16_t>(height);

	const uint32_t railtypes = r.Number();
	if (!r.ok || railtypes > RAIL_BLUEPRINT_MAX_RAILTYPES) return fail("bad rail types");
	for (uint32_t i = 0; i < railtypes; i++) {
		uint32_t label = 0;
		for (int b = 0; b < 4; b++) label = (label << 8) | r.Byte();
		bp.railtypes.push_back(label);
	}

	const uint32_t count = r.Number();
	/* A piece takes at least five bytes, so a count the text has no room for is refused before memory is reserved. */
	if (!r.ok || count == 0 || count > RAIL_BLUEPRINT_MAX_ITEMS || count > (r.size - r.pos) / 5) return fail("bad piece count");
	bp.items.reserve(count);
	for (uint32_t i = 0; i < count && r.ok; i++) {
		RailBlueprintItem item;
		item.type = static_cast<RailBlueprintItemType>(r.Byte());
		const uint32_t x = r.Number();
		const uint32_t y = r.Number();
		if (!r.ok || x >= width || y >= height) return fail("piece outside the blueprint");
		item.x = static_cast<uint16_t>(x);
		item.y = static_cast<uint16_t>(y);
		switch (item.type) {
			case RailBlueprintItemType::Signal:
				item.dir = r.Byte();
				item.sig_type = r.Byte();
				item.sig_variant = r.Byte();
				item.sig_style = r.Byte();
				item.sig_dirs = r.Byte();
				break;

			case RailBlueprintItemType::Bridge:
			case RailBlueprintItemType::Tunnel: {
				item.railtype = r.Byte();
				item.dir = r.Byte();
				const uint32_t length = r.Number();
				if (length >= RAIL_BLUEPRINT_MAX_SIZE) return fail("bad bridge or tunnel");
				item.length = static_cast<uint16_t>(length);
				if (item.type == RailBlueprintItemType::Bridge) item.bridge_type = r.Byte();
				break;
			}

			case RailBlueprintItemType::Track:
			case RailBlueprintItemType::Depot:
				item.railtype = r.Byte();
				item.dir = r.Byte();
				break;

			default:
				return fail("unknown piece");
		}
		bp.items.push_back(item);
	}
	if (!r.ok) return fail("cut off");
	if (r.pos != r.size) return fail("too much data");
	if (!bp.IsValid()) return fail("bad piece");

	bp.Normalise();
	return bp;
}

/** The lines of a schematic drawing of a blueprint, seen from above. */
std::vector<RailBlueprintSketchLine> SketchRailBlueprint(const RailBlueprint &bp)
{
	/* Ends of the track pieces and the middle of them, in quarter tiles from the northern corner of their tile. */
	static constexpr int8_t track_ends[TRACK_END][4] = {
		{0, 2, 4, 2}, // X: the middle of the NE edge to the middle of the SW edge
		{2, 0, 2, 4}, // Y: NW edge to SE edge
		{2, 0, 0, 2}, // upper: NW edge to NE edge
		{4, 2, 2, 4}, // lower: SW edge to SE edge
		{2, 0, 4, 2}, // left: NW edge to SW edge
		{0, 2, 2, 4}, // right: NE edge to SE edge
	};
	static constexpr int8_t track_mid[TRACK_END][2] = {{2, 2}, {2, 2}, {1, 1}, {3, 3}, {3, 1}, {1, 3}};
	/* Where a signal stands, from the middle of its track: to the right of a train going along the first direction
	 * of the track (NE, SE, E, E, S, S). The signal for the other direction stands opposite. */
	static constexpr int8_t signal_side[TRACK_END][2] = {{0, 1}, {1, 0}, {1, 1}, {1, 1}, {1, -1}, {1, -1}};
	static constexpr int8_t exit_mid[4][2] = {{0, 2}, {2, 4}, {4, 2}, {2, 0}}; // NE, SE, SW, NW edge

	std::vector<RailBlueprintSketchLine> lines;
	lines.reserve(bp.items.size());
	for (const RailBlueprintItem &item : bp.items) {
		const int16_t bx = item.x * 4;
		const int16_t by = item.y * 4;
		auto add = [&](RailBlueprintSketchKind kind, int x1, int y1, int x2, int y2) {
			lines.push_back({kind, static_cast<int16_t>(x1), static_cast<int16_t>(y1), static_cast<int16_t>(x2), static_cast<int16_t>(y2)});
		};
		switch (item.type) {
			case RailBlueprintItemType::Track: {
				const int8_t *e = track_ends[item.dir];
				add(RailBlueprintSketchKind::Track, bx + e[0], by + e[1], bx + e[2], by + e[3]);
				break;
			}

			case RailBlueprintItemType::Signal: {
				const int mx = bx + track_mid[item.dir][0];
				const int my = by + track_mid[item.dir][1];
				const int8_t *s = signal_side[item.dir];
				if (item.sig_dirs & 1) add(RailBlueprintSketchKind::Signal, mx, my, mx + s[0], my + s[1]);
				if (item.sig_dirs & 2) add(RailBlueprintSketchKind::Signal, mx, my, mx - s[0], my - s[1]);
				break;
			}

			case RailBlueprintItemType::Depot:
				add(RailBlueprintSketchKind::Depot, bx + 2, by + 2, bx + exit_mid[item.dir][0], by + exit_mid[item.dir][1]);
				break;

			case RailBlueprintItemType::Bridge:
			case RailBlueprintItemType::Tunnel:
				add(item.type == RailBlueprintItemType::Bridge ? RailBlueprintSketchKind::Bridge : RailBlueprintSketchKind::Tunnel,
						bx + 2, by + 2, item.EndX() * 4 + 2, item.EndY() * 4 + 2);
				break;

			default:
				break;
		}
	}
	return lines;
}

/**
 * The id of a game for the presets of 'this game': the same after saving and loading and for every client of a server,
 * as both numbers are part of the settings in the savegame, which is also what a joining client gets.
 */
uint64_t MakeRailBlueprintGameKey(uint32_t generation_seed, uint32_t unique_id)
{
	const uint64_t key = (static_cast<uint64_t>(generation_seed) << 32) | unique_id;
	/* 0 stands for 'every game'. */
	return key == 0 ? 1 : key;
}

/** The id of the running game, see #MakeRailBlueprintGameKey. */
uint64_t GetRailBlueprintGameKey()
{
	return MakeRailBlueprintGameKey(_settings_game.game_creation.generation_seed, _settings_game.game_creation.generation_unique_id);
}

static uint32_t RailTypeLabelToNumber(RailType rt)
{
	const RailTypeLabel label = GetRailTypeInfo(rt)->label;
	uint32_t value = 0;
	for (uint8_t c : label) value = (value << 8) | c;
	return value;
}

/**
 * Take the railway of a company in an area of the map: track, signals, depots and the bridges and tunnels that have both
 * ends in the area. Stations, waypoints and the signals on bridges and in tunnels are left out.
 * @param area The area.
 * @param company The company whose railway is taken.
 * @return The blueprint, as small as its pieces allow; empty when there is no railway of the company in the area.
 */
RailBlueprint CaptureRailBlueprint(const TileArea &area, CompanyID company)
{
	RailBlueprint bp;
	if (area.w == 0 || area.h == 0) return bp;

	auto railtype_index = [&bp](RailType rt) -> uint8_t {
		const uint32_t label = RailTypeLabelToNumber(rt);
		auto it = std::ranges::find(bp.railtypes, label);
		if (it == bp.railtypes.end()) {
			if (bp.railtypes.size() >= RAIL_BLUEPRINT_MAX_RAILTYPES) return 0;
			bp.railtypes.push_back(label);
			return static_cast<uint8_t>(bp.railtypes.size() - 1);
		}
		return static_cast<uint8_t>(it - bp.railtypes.begin());
	};

	const uint ax = TileX(area.tile);
	const uint ay = TileY(area.tile);
	auto add = [&](RailBlueprintItemType type, TileIndex tile, RailType rt, uint8_t dir) -> RailBlueprintItem & {
		RailBlueprintItem item;
		item.type = type;
		item.x = static_cast<uint16_t>(TileX(tile) - ax);
		item.y = static_cast<uint16_t>(TileY(tile) - ay);
		item.railtype = (type == RailBlueprintItemType::Signal) ? 0 : railtype_index(rt);
		item.dir = dir;
		return bp.items.emplace_back(item);
	};

	for (TileIndex tile : area) {
		if (bp.items.size() >= RAIL_BLUEPRINT_MAX_ITEMS) break;

		switch (GetTileType(tile)) {
			case TileType::Railway:
				if (GetTileOwner(tile) != company) break;
				if (IsPlainRailTile(tile)) {
					for (Track track : SetTrackBitIterator(GetTrackBits(tile))) {
						add(RailBlueprintItemType::Track, tile, GetRailTypeByTrack(tile, track), track);
					}
					if (!HasSignals(tile)) break;
					for (Track track : SetTrackBitIterator(GetTrackBits(tile))) {
						if (!HasSignalOnTrack(tile, track)) continue;
						const uint present = GetPresentSignals(tile);
						const Trackdir along = TrackToTrackdir(track);
						RailBlueprintItem &item = add(RailBlueprintItemType::Signal, tile, INVALID_RAILTYPE, track);
						item.sig_type = to_underlying(GetSignalType(tile, track));
						item.sig_variant = to_underlying(GetSignalVariant(tile, track));
						item.sig_style = GetSignalStyle(tile, track);
						item.sig_dirs = ((present & SignalAlongTrackdir(along)) != 0 ? 1 : 0) | ((present & SignalAgainstTrackdir(along)) != 0 ? 2 : 0);
					}
				} else if (IsRailDepot(tile)) {
					add(RailBlueprintItemType::Depot, tile, GetRailType(tile), to_underlying(GetRailDepotDirection(tile)));
				}
				break;

			case TileType::Road:
				/* The track of a level crossing; the road is not taken. */
				if (IsLevelCrossing(tile) && GetTileOwner(tile) == company) {
					add(RailBlueprintItemType::Track, tile, GetRailType(tile), GetCrossingRailTrack(tile));
				}
				break;

			case TileType::TunnelBridge: {
				if (GetTunnelBridgeTransportType(tile) != TransportType::Rail || GetTileOwner(tile) != company) break;
				const TileIndex other = GetOtherTunnelBridgeEnd(tile);
				/* Once per bridge or tunnel: from the end that comes first, with both ends in the area. */
				if (other < tile || !area.Contains(other)) break;
				const bool bridge = IsBridge(tile);
				const DiagDirection dir = GetTunnelBridgeDirection(tile);
				RailBlueprintItem &item = add(bridge ? RailBlueprintItemType::Bridge : RailBlueprintItemType::Tunnel, tile, GetRailType(tile), to_underlying(dir));
				item.length = static_cast<uint16_t>(DistanceManhattan(tile, other));
				if (!bridge) break;
				item.bridge_type = static_cast<uint8_t>(GetBridgeType(tile));

				/* Bridge ramps can have more track than the one onto the bridge. */
				for (TileIndex head : {tile, other}) {
					if (!IsRailCustomBridgeHead(head)) continue;
					const TrackBits extra = GetCustomBridgeHeadTrackBits(head) & ~DiagDirToDiagTrackBits(dir);
					for (Track track : SetTrackBitIterator(extra)) {
						add(RailBlueprintItemType::Track, head, GetRailTypeByTrack(head, track), track);
					}
				}
				break;
			}

			default:
				break;
		}
	}

	if (bp.items.empty()) return bp;

	/* Make the blueprint as small as its pieces allow, so it does not matter how generously the area was dragged. */
	uint16_t min_x = UINT16_MAX, min_y = UINT16_MAX, max_x = 0, max_y = 0;
	for (const RailBlueprintItem &item : bp.items) {
		min_x = std::min({min_x, item.x, item.EndX()});
		min_y = std::min({min_y, item.y, item.EndY()});
		max_x = std::max({max_x, item.x, item.EndX()});
		max_y = std::max({max_y, item.y, item.EndY()});
	}
	for (RailBlueprintItem &item : bp.items) {
		item.x -= min_x;
		item.y -= min_y;
	}
	bp.width = max_x - min_x + 1;
	bp.height = max_y - min_y + 1;
	bp.Normalise();

	/* An area of the map can be larger than a blueprint may be. */
	if (!bp.IsValid()) return RailBlueprint{};
	return bp;
}
