/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste.cpp Copy and paste of railways: the clipboard, its transformations and the file format of the presets. */

#include "stdafx.h"
#include "rail_copy_paste.h"
#include "core/bitmath_func.hpp"

#include "3rdparty/nlohmann/json.hpp"

#include <algorithm>
#include <array>

#include "safeguards.h"

/** The two sides of the tile that each piece of track connects. */
static constexpr std::array<std::pair<DiagDirection, DiagDirection>, TRACK_END> _rail_clip_track_sides{{
	{DiagDirection::NE, DiagDirection::SW}, // TRACK_X
	{DiagDirection::SE, DiagDirection::NW}, // TRACK_Y
	{DiagDirection::NE, DiagDirection::NW}, // TRACK_UPPER
	{DiagDirection::SE, DiagDirection::SW}, // TRACK_LOWER
	{DiagDirection::SW, DiagDirection::NW}, // TRACK_LEFT
	{DiagDirection::NE, DiagDirection::SE}, // TRACK_RIGHT
}};

/**
 * The two sides of the tile that a piece of track connects.
 * @param track The piece of track.
 * @return The sides.
 */
std::pair<DiagDirection, DiagDirection> RailClipTrackSides(Track track)
{
	assert(track < TRACK_END);
	return _rail_clip_track_sides[track];
}

/**
 * Transform a side of a tile.
 * @param dir The side.
 * @param transform The transformation.
 * @return The side after the transformation.
 */
DiagDirection RailClipTransformDir(DiagDirection dir, RailClipTransform transform)
{
	const uint d = to_underlying(dir);
	switch (transform) {
		/* On the screen north-east, south-east, south-west and north-west follow each other clockwise. */
		case RailClipTransform::RotateRight: return static_cast<DiagDirection>((d + 1) % 4);
		case RailClipTransform::RotateLeft: return static_cast<DiagDirection>((d + 3) % 4);
		case RailClipTransform::MirrorX: return (dir == DiagDirection::NE || dir == DiagDirection::SW) ? static_cast<DiagDirection>((d + 2) % 4) : dir;
		case RailClipTransform::MirrorY: return (dir == DiagDirection::SE || dir == DiagDirection::NW) ? static_cast<DiagDirection>((d + 2) % 4) : dir;
		default: NOT_REACHED();
	}
}

/**
 * Transform a piece of track.
 * @param track The piece of track.
 * @param transform The transformation.
 * @return The piece of track that connects the transformed sides.
 */
Track RailClipTransformTrack(Track track, RailClipTransform transform)
{
	auto [a, b] = RailClipTrackSides(track);
	a = RailClipTransformDir(a, transform);
	b = RailClipTransformDir(b, transform);
	for (Track t = TRACK_BEGIN; t < TRACK_END; t++) {
		const auto &sides = _rail_clip_track_sides[t];
		if ((sides.first == a && sides.second == b) || (sides.first == b && sides.second == a)) return t;
	}
	NOT_REACHED();
}

/**
 * Transform a set of sides of a tile.
 * @param dirs Bit per DiagDirection.
 * @param transform The transformation.
 * @return The transformed set.
 */
uint8_t RailClipTransformDirBits(uint8_t dirs, RailClipTransform transform)
{
	uint8_t result = 0;
	for (DiagDirection d = DiagDirection::Begin; d < DiagDirection::End; d++) {
		if (HasBit(dirs, to_underlying(d))) SetBit(result, to_underlying(RailClipTransformDir(d, transform)));
	}
	return result;
}

/**
 * Transform a position in an area.
 * @param x X position, changed to the new one.
 * @param y Y position, changed to the new one.
 * @param w Size of the area along X, before the transformation.
 * @param h Size of the area along Y, before the transformation.
 * @param transform The transformation.
 */
static void TransformPosition(uint16_t &x, uint16_t &y, uint16_t w, uint16_t h, RailClipTransform transform)
{
	const uint16_t ox = x;
	const uint16_t oy = y;
	switch (transform) {
		case RailClipTransform::RotateRight: // (dx, dy) becomes (dy, -dx)
			x = oy;
			y = w - 1 - ox;
			break;

		case RailClipTransform::RotateLeft: // (dx, dy) becomes (-dy, dx)
			x = h - 1 - oy;
			y = ox;
			break;

		case RailClipTransform::MirrorX:
			x = w - 1 - ox;
			break;

		case RailClipTransform::MirrorY:
			y = h - 1 - oy;
			break;

		default: NOT_REACHED();
	}
}

/**
 * Transform one piece of the clipboard.
 * @param piece The piece.
 * @param w Size of the area along X, before the transformation.
 * @param h Size of the area along Y, before the transformation.
 * @param transform The transformation.
 */
void RailClipTransformPiece(RailClipPiece &piece, uint16_t w, uint16_t h, RailClipTransform transform)
{
	TransformPosition(piece.x, piece.y, w, h, transform);
	switch (piece.kind) {
		case RailClipKind::Bridge:
		case RailClipKind::Tunnel:
			TransformPosition(piece.x2, piece.y2, w, h, transform);
			break;

		case RailClipKind::Track:
			piece.track = RailClipTransformTrack(piece.track, transform);
			break;

		case RailClipKind::Signal:
			piece.track = RailClipTransformTrack(piece.track, transform);
			piece.sigdirs = RailClipTransformDirBits(piece.sigdirs, transform);
			break;

		case RailClipKind::Depot:
			piece.dir = RailClipTransformDir(piece.dir, transform);
			break;

		default: NOT_REACHED();
	}
}

/**
 * Put the pieces in the order of building: bridges and tunnels, then track, depots and at last signals,
 * which need their track. Within a kind from north to south.
 * @param clip The clipboard.
 */
void RailClipSort(RailClipboard &clip)
{
	std::ranges::stable_sort(clip.pieces, [](const RailClipPiece &a, const RailClipPiece &b) {
		if (a.kind != b.kind) return a.kind < b.kind;
		if (a.y != b.y) return a.y < b.y;
		if (a.x != b.x) return a.x < b.x;
		return a.track < b.track;
	});
}

/**
 * Rotate or mirror the clipboard.
 * @param clip The clipboard.
 * @param transform The transformation.
 */
void RailClipApplyTransform(RailClipboard &clip, RailClipTransform transform)
{
	for (RailClipPiece &piece : clip.pieces) RailClipTransformPiece(piece, clip.w, clip.h, transform);
	if (transform == RailClipTransform::RotateLeft || transform == RailClipTransform::RotateRight) std::swap(clip.w, clip.h);
	RailClipSort(clip);
}

/**
 * Check a clipboard that came from a file.
 * @param clip The clipboard.
 * @return True if the sizes and every piece make sense.
 */
bool RailClipIsValid(const RailClipboard &clip)
{
	if (clip.w == 0 || clip.h == 0 || clip.w > RAIL_CLIP_MAX_SIDE || clip.h > RAIL_CLIP_MAX_SIDE) return false;
	for (const RailClipPiece &piece : clip.pieces) {
		if (piece.x >= clip.w || piece.y >= clip.h) return false;
		switch (piece.kind) {
			case RailClipKind::Bridge:
			case RailClipKind::Tunnel:
				if (piece.x2 >= clip.w || piece.y2 >= clip.h) return false;
				/* Both ends on one line, and not on the same tile. */
				if ((piece.x == piece.x2) == (piece.y == piece.y2)) return false;
				break;

			case RailClipKind::Track:
				if (piece.track >= TRACK_END) return false;
				break;

			case RailClipKind::Signal: {
				if (piece.track >= TRACK_END) return false;
				if (piece.sigtype >= SignalType::End || piece.sigvar >= SignalVariant::End) return false;
				auto [a, b] = RailClipTrackSides(piece.track);
				const uint8_t sides = static_cast<uint8_t>((1U << to_underlying(a)) | (1U << to_underlying(b)));
				if (piece.sigdirs == 0 || (piece.sigdirs & ~sides) != 0) return false;
				break;
			}

			case RailClipKind::Depot:
				if (piece.dir >= DiagDirection::End) return false;
				break;

			default:
				return false;
		}
	}
	return true;
}

/**
 * Count the pieces of a kind.
 * @param clip The clipboard.
 * @param kind The kind.
 * @return The number of pieces.
 */
uint RailClipCount(const RailClipboard &clip, RailClipKind kind)
{
	return static_cast<uint>(std::ranges::count_if(clip.pieces, [kind](const RailClipPiece &p) { return p.kind == kind; }));
}

/**
 * The label of a rail type as text for the file with the presets.
 * @param label The label, the first character in the highest byte.
 * @return The four characters, or '#' and eight hexadecimal digits when they are not all plain letters or digits.
 */
std::string RailTypeLabelToText(uint32_t label)
{
	std::string text;
	for (int shift = 24; shift >= 0; shift -= 8) text.push_back(static_cast<char>((label >> shift) & 0xFF));
	if (std::ranges::all_of(text, [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; })) return text;

	static constexpr char digits[] = "0123456789ABCDEF";
	text = "#";
	for (int shift = 28; shift >= 0; shift -= 4) text.push_back(digits[(label >> shift) & 0xF]);
	return text;
}

/**
 * Read the label of a rail type from the file with the presets.
 * @param text What #RailTypeLabelToText wrote.
 * @return The label, or nothing if the text is not a label.
 */
std::optional<uint32_t> RailTypeLabelFromText(std::string_view text)
{
	uint32_t label = 0;
	if (text.size() == 4) {
		for (char c : text) label = (label << 8) | static_cast<uint8_t>(c);
		return label;
	}
	if (text.size() == 9 && text[0] == '#') {
		for (char c : text.substr(1)) {
			uint digit;
			if (c >= '0' && c <= '9') {
				digit = c - '0';
			} else if (c >= 'A' && c <= 'F') {
				digit = c - 'A' + 10;
			} else if (c >= 'a' && c <= 'f') {
				digit = c - 'a' + 10;
			} else {
				return std::nullopt;
			}
			label = (label << 4) | digit;
		}
		return label;
	}
	return std::nullopt;
}

/**
 * The presets a game shows: the global ones, and the ones saved for this game.
 * @param game_id Unique id of the game.
 * @return Indices into #presets, in the order of the file.
 */
std::vector<size_t> RailPresetStore::Visible(uint32_t game_id) const
{
	std::vector<size_t> result;
	for (size_t i = 0; i < this->presets.size(); i++) {
		const RailPreset &preset = this->presets[i];
		if (preset.scope == RailPresetScope::Global || (game_id != 0 && preset.game_id == game_id)) result.push_back(i);
	}
	return result;
}

/**
 * Find a preset by name.
 * @param name Name of the preset.
 * @param scope Scope of the preset.
 * @param game_id Unique id of the game, for a preset of a game.
 * @return The preset, or nullptr.
 */
const RailPreset *RailPresetStore::Find(std::string_view name, RailPresetScope scope, uint32_t game_id) const
{
	for (const RailPreset &preset : this->presets) {
		if (preset.scope != scope || preset.name != name) continue;
		if (scope == RailPresetScope::Game && preset.game_id != game_id) continue;
		return &preset;
	}
	return nullptr;
}

/**
 * Save the clipboard as a preset. A preset with the same name and scope is replaced.
 * @param name Name of the preset.
 * @param scope Scope of the preset.
 * @param game_id Unique id of the game, for a preset of a game.
 * @param clip The clipboard.
 * @return False if nothing was saved: no name, an empty clipboard, a game without id, or a file that may not be written.
 */
bool RailPresetStore::Save(std::string_view name, RailPresetScope scope, uint32_t game_id, const RailClipboard &clip)
{
	if (this->read_only || name.empty() || name.size() > RAIL_PRESET_MAX_NAME_LENGTH || clip.IsEmpty()) return false;
	if (scope == RailPresetScope::Game && game_id == 0) return false;
	if (scope == RailPresetScope::Global) game_id = 0;

	if (const RailPreset *existing = this->Find(name, scope, game_id); existing != nullptr) {
		const_cast<RailPreset *>(existing)->clip = clip;
		return true;
	}
	this->presets.push_back({std::string{name}, scope, game_id, clip});
	return true;
}

/**
 * Delete a preset.
 * @param index Index into #presets.
 * @return False if nothing was deleted.
 */
bool RailPresetStore::Delete(size_t index)
{
	if (this->read_only || index >= this->presets.size()) return false;
	this->presets.erase(this->presets.begin() + index);
	return true;
}

static constexpr std::array<std::string_view, to_underlying(RailClipKind::End)> _rail_clip_kind_names{"bridge", "tunnel", "track", "depot", "signal"};

/**
 * Write the presets as the text of their file.
 * @param store The presets.
 * @return JSON text.
 */
std::string RailPresetStoreToJson(const RailPresetStore &store)
{
	nlohmann::ordered_json root;
	root["version"] = RAIL_PRESET_FILE_VERSION;
	nlohmann::ordered_json presets = nlohmann::ordered_json::array();
	for (const RailPreset &preset : store.presets) {
		nlohmann::ordered_json p;
		p["name"] = preset.name;
		p["scope"] = preset.scope == RailPresetScope::Global ? "global" : "game";
		if (preset.scope == RailPresetScope::Game) p["game_id"] = preset.game_id;
		p["width"] = preset.clip.w;
		p["height"] = preset.clip.h;
		nlohmann::ordered_json pieces = nlohmann::ordered_json::array();
		for (const RailClipPiece &piece : preset.clip.pieces) {
			nlohmann::ordered_json j;
			j["kind"] = _rail_clip_kind_names[to_underlying(piece.kind)];
			j["x"] = piece.x;
			j["y"] = piece.y;
			j["railtype"] = RailTypeLabelToText(piece.railtype_label);
			switch (piece.kind) {
				case RailClipKind::Bridge:
					j["x2"] = piece.x2;
					j["y2"] = piece.y2;
					j["bridge_type"] = piece.bridge_type;
					break;

				case RailClipKind::Tunnel:
					j["x2"] = piece.x2;
					j["y2"] = piece.y2;
					break;

				case RailClipKind::Track:
					j["track"] = to_underlying(piece.track);
					break;

				case RailClipKind::Depot:
					j["dir"] = to_underlying(piece.dir);
					break;

				case RailClipKind::Signal:
					j["track"] = to_underlying(piece.track);
					j["type"] = to_underlying(piece.sigtype);
					j["variant"] = to_underlying(piece.sigvar);
					j["style"] = piece.sigstyle;
					j["dirs"] = piece.sigdirs;
					break;

				default: NOT_REACHED();
			}
			pieces.push_back(std::move(j));
		}
		p["pieces"] = std::move(pieces);
		presets.push_back(std::move(p));
	}
	root["presets"] = std::move(presets);
	return root.dump(1, '\t');
}

/**
 * Read an unsigned number of a JSON object.
 * @param j The object.
 * @param key Name of the value.
 * @param max Highest value allowed.
 * @return The number, or nothing when it is missing, not a number or too high.
 */
static std::optional<uint32_t> JsonUint(const nlohmann::json &j, const char *key, uint32_t max)
{
	auto it = j.find(key);
	if (it == j.end() || !it->is_number_unsigned()) return std::nullopt;
	const uint64_t value = it->get<uint64_t>();
	if (value > max) return std::nullopt;
	return static_cast<uint32_t>(value);
}

/**
 * Read one piece of a preset.
 * @param j The JSON object of the piece.
 * @return The piece, or nothing when it is of an unknown kind or misses values.
 */
static std::optional<RailClipPiece> PieceFromJson(const nlohmann::json &j)
{
	if (!j.is_object()) return std::nullopt;
	auto kind_it = j.find("kind");
	if (kind_it == j.end() || !kind_it->is_string()) return std::nullopt;
	const std::string kind_name = kind_it->get<std::string>();
	auto kind_pos = std::ranges::find(_rail_clip_kind_names, kind_name);
	if (kind_pos == _rail_clip_kind_names.end()) return std::nullopt;

	RailClipPiece piece;
	piece.kind = static_cast<RailClipKind>(kind_pos - _rail_clip_kind_names.begin());

	auto x = JsonUint(j, "x", UINT16_MAX);
	auto y = JsonUint(j, "y", UINT16_MAX);
	auto rt = j.find("railtype");
	if (!x.has_value() || !y.has_value() || rt == j.end() || !rt->is_string()) return std::nullopt;
	auto label = RailTypeLabelFromText(rt->get<std::string>());
	if (!label.has_value()) return std::nullopt;
	piece.x = static_cast<uint16_t>(*x);
	piece.y = static_cast<uint16_t>(*y);
	piece.railtype_label = *label;

	auto read = [&j](const char *key, uint32_t max, auto &target) {
		auto value = JsonUint(j, key, max);
		if (!value.has_value()) return false;
		target = static_cast<std::remove_reference_t<decltype(target)>>(*value);
		return true;
	};

	switch (piece.kind) {
		case RailClipKind::Bridge:
			if (!read("x2", UINT16_MAX, piece.x2) || !read("y2", UINT16_MAX, piece.y2) || !read("bridge_type", UINT8_MAX, piece.bridge_type)) return std::nullopt;
			break;

		case RailClipKind::Tunnel:
			if (!read("x2", UINT16_MAX, piece.x2) || !read("y2", UINT16_MAX, piece.y2)) return std::nullopt;
			break;

		case RailClipKind::Track:
			if (!read("track", TRACK_END - 1, piece.track)) return std::nullopt;
			break;

		case RailClipKind::Depot:
			if (!read("dir", to_underlying(DiagDirection::End) - 1, piece.dir)) return std::nullopt;
			break;

		case RailClipKind::Signal:
			if (!read("track", TRACK_END - 1, piece.track) || !read("type", to_underlying(SignalType::End) - 1, piece.sigtype) ||
					!read("variant", to_underlying(SignalVariant::End) - 1, piece.sigvar) || !read("style", UINT8_MAX, piece.sigstyle) ||
					!read("dirs", 0xF, piece.sigdirs)) {
				return std::nullopt;
			}
			break;

		default: NOT_REACHED();
	}
	return piece;
}

/**
 * Read the presets from the text of their file.
 * Presets that make no sense are left out; so are pieces of a kind this build does not know.
 * @param text JSON text.
 * @param store The presets read. When the file is of a newer version it is empty and marked read only.
 * @return False if the text is not a file with presets, or of a newer version.
 */
bool RailPresetStoreFromJson(std::string_view text, RailPresetStore &store)
{
	store = {};
	nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
	if (!root.is_object()) return false;

	auto version = JsonUint(root, "version", INT32_MAX);
	if (!version.has_value() || *version == 0) return false;
	if (*version > static_cast<uint32_t>(RAIL_PRESET_FILE_VERSION)) {
		store.read_only = true;
		return false;
	}

	auto presets = root.find("presets");
	if (presets == root.end() || !presets->is_array()) return false;

	for (const auto &p : *presets) {
		if (!p.is_object()) continue;
		RailPreset preset;

		auto name = p.find("name");
		auto scope = p.find("scope");
		if (name == p.end() || !name->is_string() || scope == p.end() || !scope->is_string()) continue;
		preset.name = name->get<std::string>();
		if (preset.name.empty() || preset.name.size() > RAIL_PRESET_MAX_NAME_LENGTH) continue;

		const std::string scope_name = scope->get<std::string>();
		if (scope_name == "global") {
			preset.scope = RailPresetScope::Global;
		} else if (scope_name == "game") {
			preset.scope = RailPresetScope::Game;
			auto game_id = JsonUint(p, "game_id", UINT32_MAX);
			if (!game_id.has_value() || *game_id == 0) continue;
			preset.game_id = *game_id;
		} else {
			continue;
		}

		auto w = JsonUint(p, "width", RAIL_CLIP_MAX_SIDE);
		auto h = JsonUint(p, "height", RAIL_CLIP_MAX_SIDE);
		auto pieces = p.find("pieces");
		if (!w.has_value() || !h.has_value() || pieces == p.end() || !pieces->is_array()) continue;
		preset.clip.w = static_cast<uint16_t>(*w);
		preset.clip.h = static_cast<uint16_t>(*h);
		for (const auto &j : *pieces) {
			auto piece = PieceFromJson(j);
			if (piece.has_value()) preset.clip.pieces.push_back(*piece);
		}
		if (preset.clip.IsEmpty() || !RailClipIsValid(preset.clip)) continue;
		RailClipSort(preset.clip);

		store.presets.push_back(std::move(preset));
	}
	return true;
}
