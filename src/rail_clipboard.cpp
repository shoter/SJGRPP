/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard.cpp Copy and paste of railways: the clipboard, its transformations, its history and the presets. */

#include "stdafx.h"
#include "rail_clipboard.h"
#include "rail_clipboard_paste.h"

#include "bridge_map.h"
#include "map_func.h"
#include "rail.h"
#include "rail_map.h"
#include "settings_type.h"
#include "signal_func.h"
#include "tile_map.h"
#include "tilearea_type.h"
#include "track_func.h"
#include "tunnelbridge_map.h"
#include "core/string_consumer.hpp"

#include <algorithm>
#include <charconv>

#include "safeguards.h"

size_t RailClipboard::PieceCount() const
{
	size_t n = this->tracks.size() + this->signals.size() + this->depots.size() + this->tunnelbridges.size();
	for (const RailClipTunnelBridge &tb : this->tunnelbridges) {
		if (tb.signals) n++;
	}
	return n;
}

/** Sort the pieces, so equal clipboards compare equal. A bridge or tunnel starts at its northern end. */
void RailClipboard::Sort()
{
	for (RailClipTunnelBridge &tb : this->tunnelbridges) {
		if (std::tuple(tb.sy, tb.sx) > std::tuple(tb.ey, tb.ex)) {
			std::swap(tb.sx, tb.ex);
			std::swap(tb.sy, tb.ey);
			if (!tb.bidi) tb.entrance_at_start = !tb.entrance_at_start;
		}
	}
	std::ranges::sort(this->tracks, {}, [](const RailClipTrack &t) { return std::tuple(t.y, t.x, t.track); });
	std::ranges::sort(this->signals, {}, [](const RailClipSignal &s) { return std::tuple(s.y, s.x, s.track); });
	std::ranges::sort(this->depots, {}, [](const RailClipDepot &d) { return std::tuple(d.y, d.x); });
	std::ranges::sort(this->tunnelbridges, {}, [](const RailClipTunnelBridge &tb) { return std::tuple(tb.sy, tb.sx, tb.ey, tb.ex); });
}

/** Move the pieces to the north corner and shrink the size to them. */
void RailClipboard::Normalise()
{
	uint min_x = UINT16_MAX, min_y = UINT16_MAX, max_x = 0, max_y = 0;
	auto add = [&](uint x, uint y) {
		min_x = std::min(min_x, x);
		min_y = std::min(min_y, y);
		max_x = std::max(max_x, x);
		max_y = std::max(max_y, y);
	};
	for (const RailClipTrack &t : this->tracks) add(t.x, t.y);
	for (const RailClipSignal &s : this->signals) add(s.x, s.y);
	for (const RailClipDepot &d : this->depots) add(d.x, d.y);
	for (const RailClipTunnelBridge &tb : this->tunnelbridges) {
		add(tb.sx, tb.sy);
		add(tb.ex, tb.ey);
	}
	if (min_x > max_x) {
		*this = {};
		return;
	}
	for (RailClipTrack &t : this->tracks) { t.x -= min_x; t.y -= min_y; }
	for (RailClipSignal &s : this->signals) { s.x -= min_x; s.y -= min_y; }
	for (RailClipDepot &d : this->depots) { d.x -= min_x; d.y -= min_y; }
	for (RailClipTunnelBridge &tb : this->tunnelbridges) {
		tb.sx -= min_x; tb.sy -= min_y;
		tb.ex -= min_x; tb.ey -= min_y;
	}
	this->w = static_cast<uint16_t>(max_x - min_x + 1);
	this->h = static_cast<uint16_t>(max_y - min_y + 1);
	this->Sort();
}

/**
 * Transform a direction.
 * @param d The direction.
 * @param rotation Steps of 90 degrees clockwise on the screen (NE -> SE -> SW -> NW).
 * @param mirror Mirror along the x axis first (NE <-> SW).
 * @return The new direction.
 */
DiagDirection RailClipRotateDiagDir(DiagDirection d, uint rotation, bool mirror)
{
	uint v = to_underlying(d);
	if (mirror && (v == to_underlying(DiagDirection::NE) || v == to_underlying(DiagDirection::SW))) v ^= 2;
	return static_cast<DiagDirection>((v + rotation) % 4);
}

/** The two sides of the tile a track touches, as a bit mask of diagonal directions. */
static uint TrackSides(Track t)
{
	Trackdir td = TrackToTrackdir(t);
	return (1U << to_underlying(TrackdirToExitdir(td))) | (1U << to_underlying(TrackdirToExitdir(ReverseTrackdir(td))));
}

Track RailClipTransformTrack(Track t, uint rotation, bool mirror)
{
	Trackdir td = TrackToTrackdir(t);
	uint sides = (1U << to_underlying(RailClipRotateDiagDir(TrackdirToExitdir(td), rotation, mirror))) |
			(1U << to_underlying(RailClipRotateDiagDir(TrackdirToExitdir(ReverseTrackdir(td)), rotation, mirror)));
	for (Track c = TRACK_BEGIN; c < TRACK_END; c++) {
		if (TrackSides(c) == sides) return c;
	}
	NOT_REACHED();
}

Trackdir RailClipTransformTrackdir(Trackdir td, uint rotation, bool mirror)
{
	Track t = RailClipTransformTrack(TrackdirToTrack(td), rotation, mirror);
	DiagDirection exit = RailClipRotateDiagDir(TrackdirToExitdir(td), rotation, mirror);
	Trackdir c = TrackToTrackdir(t);
	return TrackdirToExitdir(c) == exit ? c : ReverseTrackdir(c);
}

RailClipboard TransformRailClipboard(const RailClipboard &clip, uint rotation, bool mirror)
{
	rotation %= 4;
	RailClipboard out = clip;
	uint16_t w = clip.w, h = clip.h;

	/* Position of a tile; the size changes after each rotation step, so the steps are done one by one. */
	auto pos = [&](uint16_t &x, uint16_t &y) {
		uint16_t cw = w, ch = h;
		if (mirror) x = cw - 1 - x;
		for (uint i = 0; i < rotation; i++) {
			uint16_t nx = y;
			uint16_t ny = cw - 1 - x;
			x = nx;
			y = ny;
			std::swap(cw, ch);
		}
	};

	for (RailClipTrack &t : out.tracks) {
		pos(t.x, t.y);
		t.track = RailClipTransformTrack(t.track, rotation, mirror);
	}
	for (RailClipSignal &s : out.signals) {
		pos(s.x, s.y);
		Trackdir along = RailClipTransformTrackdir(TrackToTrackdir(s.track), rotation, mirror);
		s.track = TrackdirToTrack(along);
		if (along != TrackToTrackdir(s.track)) std::swap(s.along, s.against);
	}
	for (RailClipDepot &d : out.depots) {
		pos(d.x, d.y);
		d.dir = RailClipRotateDiagDir(d.dir, rotation, mirror);
	}
	for (RailClipTunnelBridge &tb : out.tunnelbridges) {
		pos(tb.sx, tb.sy);
		pos(tb.ex, tb.ey);
	}
	if (rotation % 2 == 1) std::swap(out.w, out.h);
	out.Sort();
	return out;
}

/* Text form */

static std::string LabelToHex(RailTypeLabel label)
{
	return fmt::format("{:02x}{:02x}{:02x}{:02x}", label[0], label[1], label[2], label[3]);
}

static std::optional<RailTypeLabel> HexToLabel(std::string_view s)
{
	if (s.size() != 8) return std::nullopt;
	uint8_t bytes[4];
	for (int i = 0; i < 4; i++) {
		auto [ptr, ec] = std::from_chars(s.data() + i * 2, s.data() + i * 2 + 2, bytes[i], 16);
		if (ec != std::errc{} || ptr != s.data() + i * 2 + 2) return std::nullopt;
	}
	return RailTypeLabel(bytes);
}

std::string SerialiseRailClipboard(const RailClipboard &clip)
{
	std::string out = fmt::format("size {} {}\n", clip.w, clip.h);
	for (const RailClipTrack &t : clip.tracks) {
		out += fmt::format("track {} {} {} {}\n", t.x, t.y, to_underlying(t.track), LabelToHex(t.label));
	}
	for (const RailClipSignal &s : clip.signals) {
		out += fmt::format("signal {} {} {} {} {} {} {} {}\n", s.x, s.y, to_underlying(s.track), s.along ? 1 : 0, s.against ? 1 : 0,
				to_underlying(s.type), to_underlying(s.variant), s.style);
	}
	for (const RailClipDepot &d : clip.depots) {
		out += fmt::format("depot {} {} {} {}\n", d.x, d.y, to_underlying(d.dir), LabelToHex(d.label));
	}
	for (const RailClipTunnelBridge &tb : clip.tunnelbridges) {
		out += fmt::format("tb {} {} {} {} {} {} {} {} {} {} {} {} {} {}\n", tb.sx, tb.sy, tb.ex, tb.ey, tb.bridge ? 1 : 0, tb.bridge_type,
				LabelToHex(tb.label), tb.signals ? 1 : 0, tb.entrance_at_start ? 1 : 0, tb.pbs ? 1 : 0, tb.semaphore ? 1 : 0, tb.bidi ? 1 : 0,
				tb.style, tb.spacing);
	}
	return out;
}

/** Split a line into words. */
static std::vector<std::string_view> SplitWords(std::string_view line)
{
	std::vector<std::string_view> words;
	size_t i = 0;
	while (i < line.size()) {
		while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) i++;
		size_t start = i;
		while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') i++;
		if (i > start) words.push_back(line.substr(start, i - start));
	}
	return words;
}

template <typename T>
static bool ParseNumber(std::string_view s, T &out, uint max)
{
	auto v = ParseInteger<uint>(s);
	if (!v.has_value() || *v > max) return false;
	out = static_cast<T>(*v);
	return true;
}

/**
 * Read one line of the text form of a clipboard.
 * @param clip The clipboard to add to.
 * @param line The line.
 * @return false if the line is not a valid piece (unknown lines are skipped by the caller).
 */
bool ParseRailClipboardLine(RailClipboard &clip, std::string_view line)
{
	std::vector<std::string_view> words = SplitWords(line);
	if (words.empty()) return false;
	auto n = [&](size_t i, auto &out, uint max) { return i < words.size() && ParseNumber(words[i], out, max); };
	auto b = [&](size_t i, bool &out) { uint v; if (!n(i, v, 1)) return false; out = v != 0; return true; };
	auto label = [&](size_t i, RailTypeLabel &out) {
		if (i >= words.size()) return false;
		auto l = HexToLabel(words[i]);
		if (!l.has_value()) return false;
		out = *l;
		return true;
	};
	auto in_size = [&](uint x, uint y) { return x < clip.w && y < clip.h; };

	if (words[0] == "size") {
		return n(1, clip.w, UINT16_MAX) && n(2, clip.h, UINT16_MAX);
	}
	if (words[0] == "track") {
		RailClipTrack t;
		uint track;
		if (!n(1, t.x, UINT16_MAX) || !n(2, t.y, UINT16_MAX) || !n(3, track, TRACK_END - 1) || !label(4, t.label) || !in_size(t.x, t.y)) return false;
		t.track = static_cast<Track>(track);
		clip.tracks.push_back(t);
		return true;
	}
	if (words[0] == "signal") {
		RailClipSignal s;
		uint track, type, variant;
		if (!n(1, s.x, UINT16_MAX) || !n(2, s.y, UINT16_MAX) || !n(3, track, TRACK_END - 1) || !b(4, s.along) || !b(5, s.against) ||
				!n(6, type, to_underlying(SignalType::End) - 1) || !n(7, variant, to_underlying(SignalVariant::End) - 1) || !n(8, s.style, UINT8_MAX) ||
				!in_size(s.x, s.y) || (!s.along && !s.against)) {
			return false;
		}
		s.track = static_cast<Track>(track);
		s.type = static_cast<SignalType>(type);
		s.variant = static_cast<SignalVariant>(variant);
		clip.signals.push_back(s);
		return true;
	}
	if (words[0] == "depot") {
		RailClipDepot d;
		uint dir;
		if (!n(1, d.x, UINT16_MAX) || !n(2, d.y, UINT16_MAX) || !n(3, dir, 3) || !label(4, d.label) || !in_size(d.x, d.y)) return false;
		d.dir = static_cast<DiagDirection>(dir);
		clip.depots.push_back(d);
		return true;
	}
	if (words[0] == "tb") {
		RailClipTunnelBridge tb;
		if (!n(1, tb.sx, UINT16_MAX) || !n(2, tb.sy, UINT16_MAX) || !n(3, tb.ex, UINT16_MAX) || !n(4, tb.ey, UINT16_MAX) || !b(5, tb.bridge) ||
				!n(6, tb.bridge_type, UINT16_MAX) || !label(7, tb.label) || !b(8, tb.signals) || !b(9, tb.entrance_at_start) || !b(10, tb.pbs) ||
				!b(11, tb.semaphore) || !b(12, tb.bidi) || !n(13, tb.style, UINT8_MAX) || !n(14, tb.spacing, UINT8_MAX) ||
				!in_size(tb.sx, tb.sy) || !in_size(tb.ex, tb.ey) || (tb.sx != tb.ex && tb.sy != tb.ey) || (tb.sx == tb.ex && tb.sy == tb.ey)) {
			return false;
		}
		clip.tunnelbridges.push_back(tb);
		return true;
	}
	return false;
}

/* History */

void RailClipboardHistory::Push(RailClipboard clip)
{
	this->entries.push_front(std::move(clip));
	while (this->entries.size() > MAX_ENTRIES) this->entries.pop_back();
	this->current = 0;
}

/**
 * Choose another entry of the history.
 * @param step +1 for the next older copy, -1 for the next newer one; wraps around.
 */
void RailClipboardHistory::Cycle(int step)
{
	if (this->entries.empty()) return;
	int size = static_cast<int>(this->entries.size());
	this->current = static_cast<size_t>(((static_cast<int>(this->current) + step) % size + size) % size);
}

/* Presets */

std::string RailClipGameKey(uint32_t unique_id, uint32_t seed)
{
	if (unique_id != 0) return fmt::format("uid:{:08x}", unique_id);
	return fmt::format("seed:{:08x}", seed);
}

std::string CurrentRailClipGameKey()
{
	return RailClipGameKey(_settings_game.game_creation.generation_unique_id, _settings_game.game_creation.generation_seed);
}

/**
 * The preset shown in a slot: the one of this game, else the global one.
 * @param slot Slot number, 1..9.
 * @param game_key Key of the current game.
 * @return The preset, or nullptr if the slot is empty.
 */
const RailPreset *RailPresetStore::Visible(uint8_t slot, std::string_view game_key) const
{
	const RailPreset *global = nullptr;
	for (const RailPreset &p : this->presets) {
		if (p.slot != slot) continue;
		if (!p.scope.empty() && p.scope == game_key) return &p;
		if (p.scope.empty() && global == nullptr) global = &p;
	}
	return global;
}

RailPreset *RailPresetStore::Visible(uint8_t slot, std::string_view game_key)
{
	return const_cast<RailPreset *>(static_cast<const RailPresetStore *>(this)->Visible(slot, game_key));
}

/**
 * Store a clipboard in a slot. The preset shown in the slot gets the clipboard and keeps its name and scope;
 * an empty slot gets a new preset.
 */
void RailPresetStore::Store(uint8_t slot, std::string_view game_key, const RailClipboard &clip, std::string_view default_name, bool global)
{
	RailPreset *p = this->Visible(slot, game_key);
	if (p != nullptr) {
		p->clip = clip;
		return;
	}
	RailPreset &np = this->presets.emplace_back();
	np.slot = slot;
	np.scope = global ? std::string{} : std::string{game_key};
	np.name = default_name;
	np.clip = clip;
}

/** Delete the preset shown in a slot (a global one under a preset of this game shows up then). */
bool RailPresetStore::Clear(uint8_t slot, std::string_view game_key)
{
	const RailPreset *p = this->Visible(slot, game_key);
	if (p == nullptr) return false;
	this->presets.erase(this->presets.begin() + (p - this->presets.data()));
	return true;
}

/** Switch the preset shown in a slot between global and this game; a global preset in the same slot is replaced. */
bool RailPresetStore::ToggleScope(uint8_t slot, std::string_view game_key)
{
	RailPreset *p = this->Visible(slot, game_key);
	if (p == nullptr) return false;
	if (p->scope.empty()) {
		p->scope = game_key;
		return true;
	}
	RailPreset moved = std::move(*p);
	moved.scope.clear();
	std::erase_if(this->presets, [&](const RailPreset &o) { return o.slot == slot && (o.scope.empty() || o.scope == game_key); });
	this->presets.push_back(std::move(moved));
	return true;
}

bool RailPresetStore::Rename(uint8_t slot, std::string_view game_key, std::string_view name)
{
	RailPreset *p = this->Visible(slot, game_key);
	if (p == nullptr) return false;
	p->name = name;
	return true;
}

static constexpr std::string_view PRESET_FILE_MAGIC = "sjgrpp_rail_presets";

std::string RailPresetStore::Serialise() const
{
	std::string out = fmt::format("{} {}\n", PRESET_FILE_MAGIC, FILE_VERSION);
	for (const RailPreset &p : this->presets) {
		std::string name = p.name;
		std::ranges::replace(name, '\n', ' ');
		std::ranges::replace(name, '\r', ' ');
		out += fmt::format("preset {} {} {}\n", p.slot, p.scope.empty() ? "global" : p.scope, name);
		out += SerialiseRailClipboard(p.clip);
		out += "end\n";
	}
	return out;
}

RailPresetStore RailPresetStore::Parse(std::string_view text)
{
	RailPresetStore store;
	store.file_version = 0;
	std::optional<RailPreset> cur;
	bool first = true;
	while (!text.empty()) {
		size_t eol = text.find('\n');
		std::string_view line = text.substr(0, eol);
		text = (eol == std::string_view::npos) ? std::string_view{} : text.substr(eol + 1);
		if (!line.empty() && line.back() == '\r') line.remove_suffix(1);

		std::vector<std::string_view> words = SplitWords(line);
		if (words.empty()) continue;
		if (first) {
			first = false;
			if (words[0] != PRESET_FILE_MAGIC || words.size() < 2 || !ParseNumber(words[1], store.file_version, UINT32_MAX)) {
				store.file_version = 0;
				return store;
			}
			continue;
		}
		if (words[0] == "preset") {
			cur.emplace();
			if (words.size() < 3 || !ParseNumber(words[1], cur->slot, SLOTS) || cur->slot == 0) {
				cur.reset();
				continue;
			}
			cur->scope = words[2] == "global" ? std::string{} : std::string{words[2]};
			/* The name is the rest of the line after the scope. */
			size_t name_start = static_cast<size_t>(words[2].data() + words[2].size() - line.data());
			std::string_view name = line.substr(name_start);
			while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
			cur->name = name;
			continue;
		}
		if (words[0] == "end") {
			if (cur.has_value()) {
				cur->clip.Sort();
				/* Only one preset per slot and scope. */
				std::erase_if(store.presets, [&](const RailPreset &o) { return o.slot == cur->slot && o.scope == cur->scope; });
				store.presets.push_back(std::move(*cur));
			}
			cur.reset();
			continue;
		}
		if (cur.has_value()) ParseRailClipboardLine(cur->clip, line); // Unknown or broken lines are skipped.
	}
	return store;
}

/* Map access */

static RailTypeLabel LabelOf(RailType rt)
{
	return GetRailTypeInfo(rt)->label;
}

/**
 * Copy the railways of a company in a rectangle.
 * Plain track, signals, depots, and bridges and tunnels with both ends in the rectangle.
 * @param start One corner.
 * @param end The opposite corner.
 * @param company The company whose railways are copied.
 * @return The clipboard, normalised.
 */
RailClipboard CaptureRailClipboard(TileIndex start, TileIndex end, CompanyID company)
{
	RailClipboard clip;
	OrthogonalTileArea area(start, end);
	const uint ox = TileX(area.tile), oy = TileY(area.tile);
	clip.w = area.w;
	clip.h = area.h;

	auto rel_x = [&](TileIndex t) { return static_cast<uint16_t>(TileX(t) - ox); };
	auto rel_y = [&](TileIndex t) { return static_cast<uint16_t>(TileY(t) - oy); };

	for (TileIndex tile : area) {
		if (IsTileType(tile, TileType::Railway)) {
			if (GetTileOwner(tile) != company) continue;
			if (IsRailDepot(tile)) {
				clip.depots.push_back({rel_x(tile), rel_y(tile), GetRailDepotDirection(tile), LabelOf(GetRailType(tile))});
				continue;
			}
			if (!IsPlainRail(tile)) continue;
			TrackBits bits = GetTrackBits(tile);
			for (Track t : SetTrackBitIterator(bits)) {
				clip.tracks.push_back({rel_x(tile), rel_y(tile), t, LabelOf(GetTileRailTypeByTrack(tile, t))});
				if (HasSignals(tile) && HasSignalOnTrack(tile, t)) {
					RailClipSignal s;
					s.x = rel_x(tile);
					s.y = rel_y(tile);
					s.track = t;
					Trackdir td = TrackToTrackdir(t);
					s.along = (GetPresentSignals(tile) & SignalAlongTrackdir(td)) != 0;
					s.against = (GetPresentSignals(tile) & SignalAgainstTrackdir(td)) != 0;
					s.type = GetSignalType(tile, t);
					s.variant = GetSignalVariant(tile, t);
					s.style = GetSignalStyle(tile, t);
					clip.signals.push_back(s);
				}
			}
			continue;
		}

		if (IsTileType(tile, TileType::TunnelBridge)) {
			if (GetTunnelBridgeTransportType(tile) != TransportType::Rail || GetTileOwner(tile) != company) continue;
			TileIndex other = GetOtherTunnelBridgeEnd(tile);
			if (!area.Contains(other) || other < tile) continue;

			RailClipTunnelBridge tb;
			tb.sx = rel_x(tile);
			tb.sy = rel_y(tile);
			tb.ex = rel_x(other);
			tb.ey = rel_y(other);
			tb.bridge = IsBridge(tile);
			tb.bridge_type = tb.bridge ? GetBridgeType(tile) : 0;
			tb.label = LabelOf(GetRailType(tile));
			if (IsTunnelBridgeWithSignalSimulation(tile)) {
				tb.signals = true;
				tb.bidi = IsTunnelBridgeSignalSimulationBidirectional(tile);
				tb.entrance_at_start = tb.bidi || IsTunnelBridgeSignalSimulationEntrance(tile);
				TileIndex entrance = tb.entrance_at_start ? tile : other;
				tb.pbs = IsTunnelBridgePBS(entrance);
				tb.semaphore = IsTunnelBridgeSemaphore(entrance);
				tb.style = GetTunnelBridgeSignalStyle(entrance);
				tb.spacing = static_cast<uint8_t>(GetTunnelBridgeSignalSimulationSpacing(entrance));
			}
			clip.tunnelbridges.push_back(tb);

			/* Extra track of custom bridge heads. */
			if (tb.bridge) {
				for (TileIndex head : {tile, other}) {
					TrackBits extra = GetCustomBridgeHeadTrackBits(head) & ~DiagDirToDiagTrackBits(GetTunnelBridgeDirection(head));
					for (Track t : SetTrackBitIterator(extra)) {
						clip.tracks.push_back({rel_x(head), rel_y(head), t, LabelOf(GetTileRailTypeByTrack(head, t))});
					}
				}
			}
		}
	}

	clip.Normalise();
	return clip;
}

/** Whether a tile position is on the map, away from the void border. */
static bool RailClipTileOnMap(int x, int y)
{
	return x >= 0 && y >= 0 && x < static_cast<int>(Map::MaxX()) && y < static_cast<int>(Map::MaxY()) && (_settings_game.construction.freeform_edges ? (x > 0 && y > 0) : true);
}

std::optional<TileIndex> RailClipTile(int x, int y)
{
	if (!RailClipTileOnMap(x, y)) return std::nullopt;
	return TileXY(x, y);
}

/**
 * Count the pieces of a clipboard that are on the map at a position.
 * @param clip The clipboard (already transformed).
 * @param ox Map x of its north corner.
 * @param oy Map y of its north corner.
 * @param company Owner of the pieces.
 * @return The number of pieces found.
 */
size_t CountPresentRailClipPieces(const RailClipboard &clip, int ox, int oy, CompanyID company)
{
	size_t n = 0;
	for (const RailClipTrack &t : clip.tracks) {
		auto tile = RailClipTile(ox + t.x, oy + t.y);
		if (!tile.has_value() || GetTileOwner(*tile) != company) continue;
		if (IsPlainRailTile(*tile) && HasTrack(*tile, t.track)) n++;
		else if (IsRailBridgeHeadTile(*tile) && HasBit(GetCustomBridgeHeadTrackBits(*tile), t.track)) n++;
	}
	for (const RailClipSignal &s : clip.signals) {
		auto tile = RailClipTile(ox + s.x, oy + s.y);
		if (!tile.has_value() || !IsPlainRailTile(*tile) || GetTileOwner(*tile) != company || !HasTrack(*tile, s.track)) continue;
		if (!HasSignals(*tile) || !HasSignalOnTrack(*tile, s.track)) continue;
		Trackdir td = TrackToTrackdir(s.track);
		uint want = (s.along ? SignalAlongTrackdir(td) : 0) | (s.against ? SignalAgainstTrackdir(td) : 0);
		if ((GetPresentSignals(*tile) & SignalOnTrack(s.track)) == want && GetSignalType(*tile, s.track) == s.type && GetSignalVariant(*tile, s.track) == s.variant) n++;
	}
	for (const RailClipDepot &d : clip.depots) {
		auto tile = RailClipTile(ox + d.x, oy + d.y);
		if (tile.has_value() && IsRailDepotTile(*tile) && GetTileOwner(*tile) == company && GetRailDepotDirection(*tile) == d.dir) n++;
	}
	for (const RailClipTunnelBridge &tb : clip.tunnelbridges) {
		auto s = RailClipTile(ox + tb.sx, oy + tb.sy);
		auto e = RailClipTile(ox + tb.ex, oy + tb.ey);
		if (!s.has_value() || !e.has_value() || !IsTileType(*s, TileType::TunnelBridge) || GetTunnelBridgeTransportType(*s) != TransportType::Rail) continue;
		if (GetTileOwner(*s) != company || IsBridge(*s) != tb.bridge || GetOtherTunnelBridgeEnd(*s) != *e) continue;
		n++;
		if (tb.signals && IsTunnelBridgeWithSignalSimulation(*s)) {
			TileIndex entrance = tb.entrance_at_start ? *s : *e;
			if (tb.bidi ? IsTunnelBridgeSignalSimulationBidirectional(entrance) : IsTunnelBridgeSignalSimulationEntrance(entrance)) n++;
		}
	}
	return n;
}

/* Paste plan */

/**
 * The steps that build a clipboard, in the order they must be done: bridges and tunnels, track (straight runs along
 * the x and y axes in one step), depots, signals, and the signals in bridges and tunnels.
 * @param clip The clipboard (already transformed).
 * @param ox Map x of its north corner.
 * @param oy Map y of its north corner.
 * @return The steps.
 */
std::vector<RailPasteStep> PlanRailPaste(const RailClipboard &clip, int ox, int oy)
{
	std::vector<RailPasteStep> steps;

	for (const RailClipTunnelBridge &tb : clip.tunnelbridges) {
		RailPasteStep &s = steps.emplace_back();
		s.kind = RailPasteStep::Kind::TunnelBridge;
		s.x = ox + tb.sx;
		s.y = oy + tb.sy;
		s.ex = ox + tb.ex;
		s.ey = oy + tb.ey;
		s.label = tb.label;
		s.tb = tb;
	}

	/* Track: straight runs of X track along x and of Y track along y. */
	std::vector<RailClipTrack> tracks = clip.tracks;
	std::ranges::sort(tracks, {}, [](const RailClipTrack &t) { return std::tuple(t.track, t.track == TRACK_X ? t.y : t.x, t.track == TRACK_X ? t.x : t.y); });
	for (size_t i = 0; i < tracks.size();) {
		const RailClipTrack &first = tracks[i];
		size_t j = i + 1;
		if (first.track == TRACK_X || first.track == TRACK_Y) {
			while (j < tracks.size() && tracks[j].track == first.track && tracks[j].label == first.label &&
					(first.track == TRACK_X ? (tracks[j].y == first.y && tracks[j].x == first.x + (j - i)) : (tracks[j].x == first.x && tracks[j].y == first.y + (j - i)))) {
				j++;
			}
		}
		RailPasteStep &s = steps.emplace_back();
		s.kind = RailPasteStep::Kind::Track;
		s.x = ox + first.x;
		s.y = oy + first.y;
		s.ex = ox + tracks[j - 1].x;
		s.ey = oy + tracks[j - 1].y;
		s.track = first.track;
		s.label = first.label;
		i = j;
	}

	for (const RailClipDepot &d : clip.depots) {
		RailPasteStep &s = steps.emplace_back();
		s.kind = RailPasteStep::Kind::Depot;
		s.x = s.ex = ox + d.x;
		s.y = s.ey = oy + d.y;
		s.label = d.label;
		s.depot = d;
	}

	for (const RailClipSignal &sig : clip.signals) {
		RailPasteStep &s = steps.emplace_back();
		s.kind = RailPasteStep::Kind::Signal;
		s.x = s.ex = ox + sig.x;
		s.y = s.ey = oy + sig.y;
		s.track = sig.track;
		s.signal = sig;
	}

	for (const RailClipTunnelBridge &tb : clip.tunnelbridges) {
		if (!tb.signals) continue;
		RailPasteStep &s = steps.emplace_back();
		s.kind = RailPasteStep::Kind::TunnelBridgeSignal;
		s.x = ox + (tb.entrance_at_start ? tb.sx : tb.ex);
		s.y = oy + (tb.entrance_at_start ? tb.sy : tb.ey);
		s.ex = ox + (tb.entrance_at_start ? tb.ex : tb.sx);
		s.ey = oy + (tb.entrance_at_start ? tb.ey : tb.sy);
		s.tb = tb;
	}

	return steps;
}
