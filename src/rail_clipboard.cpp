/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_clipboard.cpp Copy and paste of railways: the clipboard, its presets and the queue which builds a paste. */

#include "stdafx.h"
#include "rail_clipboard.h"
#include "bridge_map.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "debug_bridge.h"
#include "error.h"
#include "fileio_func.h"
#include "network/network.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_map.h"
#include "road_map.h"
#include "settings_type.h"
#include "signal_func.h"
#include "strings_func.h"
#include "tilearea_type.h"
#include "track_func.h"
#include "tunnel_map.h"
#include "tunnelbridge.h"
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"
#include "window_func.h"
#include "openttd.h"

#include "table/strings.h"

#include "3rdparty/nlohmann/json.hpp"

#include "safeguards.h"

using json = nlohmann::json;

RailClipboard _rail_clipboard; ///< What the player copied last, or loaded from a preset.

/* ---- Presets ---- */

static const char * const _piece_type_names[] = { "track", "depot", "bridge", "tunnel", "signal", "bridge_signal" };
static_assert(lengthof(_piece_type_names) == to_underlying(RailClipboardPieceType::End));

/** Write the label of a rail type as its four characters when those are plain letters and digits, else as eight hex digits. */
static std::string RailTypeLabelToText(uint32_t label)
{
	std::string text;
	for (int shift = 24; shift >= 0; shift -= 8) {
		const char c = static_cast<char>(GB(label, shift, 8));
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return fmt::format("{:08X}", label);
		text += c;
	}
	return text;
}

static bool RailTypeLabelFromText(std::string_view text, uint32_t &label)
{
	label = 0;
	if (text.size() == 4) {
		for (char c : text) label = (label << 8) | static_cast<uint8_t>(c);
		return true;
	}
	if (text.size() != 8) return false;
	for (char c : text) {
		uint digit;
		if (c >= '0' && c <= '9') {
			digit = c - '0';
		} else if (c >= 'A' && c <= 'F') {
			digit = c - 'A' + 10;
		} else if (c >= 'a' && c <= 'f') {
			digit = c - 'a' + 10;
		} else {
			return false;
		}
		label = (label << 4) | digit;
	}
	return true;
}

/** Read a number below a limit from a JSON object; a missing key is 0. */
static bool ReadNumber(const json &j, const char *key, uint limit, uint &value)
{
	value = 0;
	auto it = j.find(key);
	if (it == j.end()) return true;
	if (!it->is_number_unsigned()) return false;
	const uint64_t v = it->get<uint64_t>();
	if (v >= limit) return false;
	value = static_cast<uint>(v);
	return true;
}

static json PieceToJson(const RailClipboardPiece &p)
{
	json j;
	j["type"] = _piece_type_names[to_underlying(p.type)];
	j["x"] = p.x;
	j["y"] = p.y;
	switch (p.type) {
		case RailClipboardPieceType::Track:
			j["track"] = p.track;
			j["railtype"] = RailTypeLabelToText(p.railtype);
			break;

		case RailClipboardPieceType::Depot:
			j["dir"] = p.dir;
			j["railtype"] = RailTypeLabelToText(p.railtype);
			break;

		case RailClipboardPieceType::Bridge:
			j["x2"] = p.x2;
			j["y2"] = p.y2;
			j["bridge_type"] = p.bridge_type;
			j["railtype"] = RailTypeLabelToText(p.railtype);
			break;

		case RailClipboardPieceType::Tunnel:
			j["x2"] = p.x2;
			j["y2"] = p.y2;
			j["railtype"] = RailTypeLabelToText(p.railtype);
			break;

		case RailClipboardPieceType::Signal:
			j["track"] = p.track;
			j["signal_type"] = p.signal_type;
			j["signal_variant"] = p.signal_variant;
			j["signal_style"] = p.signal_style;
			j["signals"] = p.signals;
			break;

		case RailClipboardPieceType::BridgeSignal:
			j["dir"] = p.dir;
			j["signal_type"] = p.signal_type;
			j["signal_variant"] = p.signal_variant;
			j["signal_style"] = p.signal_style;
			j["signals"] = p.signals;
			j["spacing"] = p.spacing;
			break;

		default: NOT_REACHED();
	}
	return j;
}

/** Read a piece, and check everything the rest of the code relies on. */
static bool PieceFromJson(const json &j, uint width, uint height, RailClipboardPiece &p)
{
	if (!j.is_object()) return false;
	auto type = j.find("type");
	if (type == j.end() || !type->is_string()) return false;
	const std::string type_name = type->get<std::string>();
	uint type_index = 0;
	while (type_index < lengthof(_piece_type_names) && type_name != _piece_type_names[type_index]) type_index++;
	if (type_index == lengthof(_piece_type_names)) return false;
	p = {};
	p.type = static_cast<RailClipboardPieceType>(type_index);

	uint x, y, x2, y2, track, dir, bridge_type, signal_type, signal_variant, signal_style, signals, spacing;
	if (!ReadNumber(j, "x", width, x) || !ReadNumber(j, "y", height, y)) return false;
	if (!ReadNumber(j, "x2", width, x2) || !ReadNumber(j, "y2", height, y2)) return false;
	if (!ReadNumber(j, "track", TRACK_END, track) || !ReadNumber(j, "dir", to_underlying(DiagDirection::End), dir)) return false;
	if (!ReadNumber(j, "bridge_type", 256, bridge_type)) return false;
	if (!ReadNumber(j, "signal_type", to_underlying(SignalType::End), signal_type)) return false;
	if (!ReadNumber(j, "signal_variant", to_underlying(SignalVariant::End), signal_variant)) return false;
	if (!ReadNumber(j, "signal_style", 256, signal_style) || !ReadNumber(j, "signals", 256, signals) || !ReadNumber(j, "spacing", 256, spacing)) return false;
	p.x = x;
	p.y = y;
	p.x2 = x2;
	p.y2 = y2;
	p.track = track;
	p.dir = dir;
	p.bridge_type = bridge_type;
	p.signal_type = signal_type;
	p.signal_variant = signal_variant;
	p.signal_style = signal_style;
	p.signals = signals;
	p.spacing = spacing;

	switch (p.type) {
		case RailClipboardPieceType::Track:
		case RailClipboardPieceType::Depot:
		case RailClipboardPieceType::Bridge:
		case RailClipboardPieceType::Tunnel: {
			auto railtype = j.find("railtype");
			if (railtype == j.end() || !railtype->is_string() || !RailTypeLabelFromText(railtype->get<std::string>(), p.railtype)) return false;
			/* The ends of a bridge or tunnel are on one line. */
			if ((p.type == RailClipboardPieceType::Bridge || p.type == RailClipboardPieceType::Tunnel) && ((p.x == p.x2) == (p.y == p.y2))) return false;
			break;
		}

		case RailClipboardPieceType::Signal:
			if ((p.signals & SignalOnTrack(static_cast<Track>(p.track))) == 0 || (p.signals & ~SignalOnTrack(static_cast<Track>(p.track))) != 0) return false;
			break;

		case RailClipboardPieceType::BridgeSignal:
			if (p.signals < RCBS_ENTRANCE || p.signals > RCBS_BIDI || p.signal_type > 1) return false;
			break;

		default: NOT_REACHED();
	}
	return true;
}

/**
 * The presets of one scope, sorted by name.
 * @param game_id Unique id of the game, 0 for the global presets.
 */
std::vector<const RailPreset *> RailPresetStore::List(uint32_t game_id) const
{
	std::vector<const RailPreset *> list;
	for (const RailPreset &preset : this->presets) {
		if (preset.game_id == game_id) list.push_back(&preset);
	}
	std::sort(list.begin(), list.end(), [](const RailPreset *a, const RailPreset *b) { return a->name < b->name; });
	return list;
}

/**
 * Find a preset.
 * @param name Its name.
 * @param game_id Unique id of its game, 0 for a global preset.
 */
const RailPreset *RailPresetStore::Find(std::string_view name, uint32_t game_id) const
{
	for (const RailPreset &preset : this->presets) {
		if (preset.game_id == game_id && preset.name == name) return &preset;
	}
	return nullptr;
}

/** Add a preset; it replaces the preset of the same name and game. */
void RailPresetStore::Add(std::string_view name, uint32_t game_id, const RailClipboard &clipboard)
{
	for (RailPreset &preset : this->presets) {
		if (preset.game_id == game_id && preset.name == name) {
			preset.clipboard = clipboard;
			return;
		}
	}
	RailPreset &preset = this->presets.emplace_back();
	preset.name = name;
	preset.game_id = game_id;
	preset.clipboard = clipboard;
}

/** Remove a preset. @return Whether it was there. */
bool RailPresetStore::Remove(std::string_view name, uint32_t game_id)
{
	for (auto it = this->presets.begin(); it != this->presets.end(); ++it) {
		if (it->game_id == game_id && it->name == name) {
			this->presets.erase(it);
			return true;
		}
	}
	return false;
}

/** The presets as the text of the presets file. */
std::string RailPresetStore::ToText() const
{
	json presets = json::array();
	for (const RailPreset &preset : this->presets) {
		json pieces = json::array();
		for (const RailClipboardPiece &piece : preset.clipboard.pieces) pieces.push_back(PieceToJson(piece));
		json j;
		j["name"] = preset.name;
		j["game_id"] = preset.game_id;
		j["width"] = preset.clipboard.width;
		j["height"] = preset.clipboard.height;
		j["pieces"] = std::move(pieces);
		presets.push_back(std::move(j));
	}
	json root;
	root["version"] = FILE_VERSION;
	root["presets"] = std::move(presets);
	return root.dump(1, '\t', false, json::error_handler_t::replace);
}

/**
 * Read the presets from the text of a presets file. A preset which is not valid is left out.
 * @return False when the text is not a presets file of a version this build reads; the presets are not changed then.
 */
bool RailPresetStore::FromText(std::string_view text)
{
	const json root = json::parse(text, nullptr, false);
	if (!root.is_object()) return false;
	auto version = root.find("version");
	if (version == root.end() || !version->is_number_unsigned() || version->get<uint64_t>() == 0 || version->get<uint64_t>() > FILE_VERSION) return false;
	auto list = root.find("presets");
	if (list == root.end() || !list->is_array()) return false;

	std::vector<RailPreset> read;
	for (const json &j : *list) {
		if (!j.is_object()) continue;
		auto name = j.find("name");
		auto pieces = j.find("pieces");
		if (name == j.end() || !name->is_string() || pieces == j.end() || !pieces->is_array()) continue;
		uint width, height;
		if (!ReadNumber(j, "width", 1 << 16, width) || !ReadNumber(j, "height", 1 << 16, height) || width == 0 || height == 0) continue;
		auto game_id = j.find("game_id");
		if (game_id == j.end() || !game_id->is_number_unsigned() || game_id->get<uint64_t>() > UINT32_MAX) continue;

		RailPreset preset;
		preset.name = name->get<std::string>();
		preset.game_id = static_cast<uint32_t>(game_id->get<uint64_t>());
		preset.clipboard.width = width;
		preset.clipboard.height = height;
		bool valid = !preset.name.empty();
		for (const json &piece : *pieces) {
			RailClipboardPiece p;
			if (!PieceFromJson(piece, width, height, p)) {
				valid = false;
				break;
			}
			preset.clipboard.pieces.push_back(p);
		}
		if (valid && !preset.clipboard.Empty()) read.push_back(std::move(preset));
	}
	this->presets = std::move(read);
	return true;
}

bool RailPresetStore::LoadFile(const std::string &path)
{
	auto file = FileHandle::Open(path, "rb");
	if (!file.has_value()) return false;
	std::string text;
	char buffer[4096];
	size_t read;
	while ((read = fread(buffer, 1, sizeof(buffer), *file)) > 0) text.append(buffer, read);
	return this->FromText(text);
}

bool RailPresetStore::SaveFile(const std::string &path) const
{
	auto file = FileHandle::Open(path, "wb");
	if (!file.has_value()) return false;
	const std::string text = this->ToText();
	return fwrite(text.data(), 1, text.size(), *file) == text.size();
}

/* ---- Planning a paste ---- */

/**
 * Put the pieces of a clipboard on the map, in the order they have to be built.
 * @param clipboard The clipboard.
 * @param origin_x X of the tile the northern corner of the clipboard goes to.
 * @param origin_y Y of that tile.
 * @param map_size_x Size of the map along the X axis.
 * @param map_size_y Size of the map along the Y axis.
 */
RailPastePlan PlanRailPaste(const RailClipboard &clipboard, uint origin_x, uint origin_y, uint map_size_x, uint map_size_y)
{
	RailPastePlan plan;

	auto is_bridge_end = [&](const RailClipboardPiece &track) {
		for (const RailClipboardPiece &p : clipboard.pieces) {
			if (p.type != RailClipboardPieceType::Bridge) continue;
			if ((p.x == track.x && p.y == track.y) || (p.x2 == track.x && p.y2 == track.y)) return true;
		}
		return false;
	};

	for (uint i = 0; i < clipboard.pieces.size(); i++) {
		const RailClipboardPiece &p = clipboard.pieces[i];
		RailPasteStep step;
		step.piece = i;
		step.x = origin_x + p.x;
		step.y = origin_y + p.y;
		bool inside = step.x < map_size_x && step.y < map_size_y;

		switch (p.type) {
			case RailClipboardPieceType::Track:
				step.phase = is_bridge_end(p) ? RailPastePhase::HeadTrack : RailPastePhase::Base;
				break;

			case RailClipboardPieceType::Bridge:
			case RailClipboardPieceType::Tunnel:
				step.x2 = origin_x + p.x2;
				step.y2 = origin_y + p.y2;
				inside = inside && step.x2 < map_size_x && step.y2 < map_size_y;
				break;

			case RailClipboardPieceType::Depot:
				break;

			case RailClipboardPieceType::Signal:
			case RailClipboardPieceType::BridgeSignal:
				step.phase = RailPastePhase::Signals;
				break;

			default: NOT_REACHED();
		}

		if (inside) {
			plan.steps.push_back(step);
		} else {
			plan.outside_map++;
		}
	}

	std::stable_sort(plan.steps.begin(), plan.steps.end(), [](const RailPasteStep &a, const RailPasteStep &b) { return a.phase < b.phase; });
	return plan;
}

/* ---- The queue of a paste ---- */

/**
 * Start a paste.
 * @param steps Its steps, in the order to build them.
 * @param failed_at_start Number of pieces which already failed, as they are outside of the map.
 */
void RailPasteQueue::Start(std::vector<RailPasteStep> &&steps, uint failed_at_start)
{
	this->Clear();
	this->steps = std::move(steps);
	this->active = true;
	this->failed = failed_at_start;
	this->total = static_cast<uint>(this->steps.size()) + failed_at_start;
}

/** Stop sending; the commands which were sent already are still awaited. */
void RailPasteQueue::Cancel()
{
	if (!this->active) return;
	this->cancelled += static_cast<uint>(this->steps.size() - this->next);
	this->next = this->steps.size();
}

/** Forget the paste. */
void RailPasteQueue::Clear()
{
	*this = RailPasteQueue{};
}

/**
 * Send the next commands, as far as the pacing allows.
 * @param pacing The limits to stay within.
 * @param sender Sends the commands.
 */
void RailPasteQueue::Tick(const RailPastePacing &pacing, RailPasteSender &sender)
{
	if (!this->active) return;

	for (InFlight &f : this->in_flight) f.age++;
	while (!this->in_flight.empty() && this->in_flight.front().age > LOST_AFTER_TICKS) {
		/* The result never came, e.g. the server dropped the command. Do not wait for it forever. */
		this->in_flight.pop_front();
		this->failed++;
	}

	uint sent = 0;
	while (this->next < this->steps.size() && sent < pacing.max_per_tick && this->in_flight.size() < pacing.max_in_flight) {
		const RailPasteStep step = this->steps[this->next];
		/* The test of a command needs the result of the earlier phases. */
		if (!this->in_flight.empty() && this->in_flight.front().phase != step.phase) break;
		this->next++;

		Commands cmd;
		TileIndex tile;
		switch (sender.Resolve(step, cmd, tile)) {
			case RailPasteResolve::Command:
				break;

			case RailPasteResolve::Impossible:
				this->failed++;
				continue;

			case RailPasteResolve::Present:
				this->built++;
				continue;
		}

		const uint serial = this->next_serial++;
		this->in_flight.push_back({ step.phase, cmd, tile, 0, serial });
		this->max_in_flight_seen = std::max<uint>(this->max_in_flight_seen, static_cast<uint>(this->in_flight.size()));
		if (sender.Send(step)) {
			sent++;
		} else if (!this->in_flight.empty() && this->in_flight.back().serial == serial) {
			/* Failed its test, so it was not sent and no result will come. */
			this->in_flight.pop_back();
			this->failed++;
		}
	}
}

/**
 * A command of the local player was executed.
 * @param cmd The command.
 * @param tile Its tile.
 * @param success Whether it succeeded.
 * @return Whether it was a command of the paste.
 */
bool RailPasteQueue::OnCommandExecuted(Commands cmd, TileIndex tile, bool success)
{
	/* The commands of one player are executed in the order they were sent. */
	for (auto it = this->in_flight.begin(); it != this->in_flight.end(); ++it) {
		if (it->cmd != cmd || it->tile != tile) continue;
		this->in_flight.erase(it);
		if (success) {
			this->built++;
		} else {
			this->failed++;
		}
		return true;
	}
	return false;
}

/* ---- Copy ---- */

static uint32_t RailTypeToLabel(RailType railtype)
{
	const RailTypeLabel &label = GetRailTypeInfo(railtype)->label;
	return (label[0] << 24) | (label[1] << 16) | (label[2] << 8) | label[3];
}

static RailType RailTypeFromLabel(uint32_t value)
{
	const uint8_t bytes[4] = { static_cast<uint8_t>(GB(value, 24, 8)), static_cast<uint8_t>(GB(value, 16, 8)), static_cast<uint8_t>(GB(value, 8, 8)), static_cast<uint8_t>(GB(value, 0, 8)) };
	return GetRailTypeByLabel(RailTypeLabel{bytes});
}

/**
 * The unique id of the running game. It is saved in the savegame and so is the same after a load, and for the
 * server and all clients of a network game.
 */
uint32_t GetRailClipboardGameId()
{
	return _settings_game.game_creation.generation_unique_id;
}

/**
 * Copy the railways of a company in a rectangle of land: track with its rail type, signals, depots, and the
 * bridges and tunnels of which both ends are in the rectangle. Stations and waypoints are left out.
 * @param start One corner of the rectangle.
 * @param end The opposite corner.
 * @param company The company of which the railways are copied.
 */
RailClipboard CopyRailArea(TileIndex start, TileIndex end, CompanyID company)
{
	const TileArea area(start, end);
	RailClipboard clipboard;
	clipboard.width = area.w;
	clipboard.height = area.h;

	auto make_piece = [&](RailClipboardPieceType type, TileIndex tile) {
		RailClipboardPiece p;
		p.type = type;
		p.x = TileX(tile) - TileX(area.tile);
		p.y = TileY(tile) - TileY(area.tile);
		return p;
	};
	auto add_track = [&](TileIndex tile, Track track, RailType railtype) {
		RailClipboardPiece p = make_piece(RailClipboardPieceType::Track, tile);
		p.track = track;
		p.railtype = RailTypeToLabel(railtype);
		clipboard.pieces.push_back(p);
	};

	for (TileIndex tile : area) {
		switch (GetTileType(tile)) {
			case TileType::Railway:
				if (!IsTileOwner(tile, company)) break;
				if (IsPlainRail(tile)) {
					const TrackBits bits = GetTrackBits(tile);
					for (Track track = TRACK_BEGIN; track < TRACK_END; track++) {
						if (HasBit(bits, track)) add_track(tile, track, GetRailTypeByTrack(tile, track));
					}
					if (!HasSignals(tile)) break;
					for (Track track = TRACK_BEGIN; track < TRACK_END; track++) {
						if (!HasBit(bits, track) || !HasSignalOnTrack(tile, track)) continue;
						RailClipboardPiece p = make_piece(RailClipboardPieceType::Signal, tile);
						p.track = track;
						p.signal_type = to_underlying(GetSignalType(tile, track));
						p.signal_variant = to_underlying(GetSignalVariant(tile, track));
						p.signal_style = GetSignalStyle(tile, track);
						p.signals = GetPresentSignals(tile) & SignalOnTrack(track);
						clipboard.pieces.push_back(p);
					}
				} else if (IsRailDepot(tile)) {
					RailClipboardPiece p = make_piece(RailClipboardPieceType::Depot, tile);
					p.dir = to_underlying(GetRailDepotDirection(tile));
					p.railtype = RailTypeToLabel(GetRailType(tile));
					clipboard.pieces.push_back(p);
				}
				break;

			case TileType::Road:
				/* The track of a level crossing; the road is not copied. */
				if (IsLevelCrossing(tile) && IsTileOwner(tile, company)) add_track(tile, GetCrossingRailTrack(tile), GetRailType(tile));
				break;

			case TileType::TunnelBridge: {
				if (GetTunnelBridgeTransportType(tile) != TransportType::Rail || !IsTileOwner(tile, company)) break;
				const TileIndex other = GetOtherTunnelBridgeEnd(tile);
				/* Once, at the first of its ends, and only with both ends inside. */
				if (other < tile || !area.Contains(other)) break;

				RailClipboardPiece p = make_piece(IsBridge(tile) ? RailClipboardPieceType::Bridge : RailClipboardPieceType::Tunnel, tile);
				p.x2 = TileX(other) - TileX(area.tile);
				p.y2 = TileY(other) - TileY(area.tile);
				p.railtype = RailTypeToLabel(GetRailType(tile));
				if (IsBridge(tile)) p.bridge_type = GetBridgeType(tile);
				clipboard.pieces.push_back(p);

				if (IsBridge(tile)) {
					/* Custom bridge heads: the track pieces next to the one onto the bridge. */
					for (TileIndex head : { tile, other }) {
						const TrackBits bits = GetCustomBridgeHeadTrackBits(head) & ~DiagDirToDiagTrackBits(GetTunnelBridgeDirection(head));
						for (Track track = TRACK_BEGIN; track < TRACK_END; track++) {
							if (HasBit(bits, track)) add_track(head, track, GetRailTypeByTrack(head, track));
						}
					}
				}

				if (IsTunnelBridgeWithSignalSimulation(tile)) {
					RailClipboardPiece s = make_piece(RailClipboardPieceType::BridgeSignal, tile);
					s.dir = to_underlying(GetTunnelBridgeDirection(tile));
					s.signals = IsTunnelBridgeSignalSimulationBidirectional(tile) ? RCBS_BIDI : (IsTunnelBridgeSignalSimulationEntrance(tile) ? RCBS_ENTRANCE : RCBS_EXIT);
					s.signal_type = IsTunnelBridgePBS(tile) ? 1 : 0;
					s.signal_variant = to_underlying(IsTunnelBridgeSemaphore(tile) ? SignalVariant::Semaphore : SignalVariant::Electric);
					s.signal_style = GetTunnelBridgeSignalStyle(tile);
					s.spacing = GetTunnelBridgeSignalSimulationSpacing(tile);
					clipboard.pieces.push_back(s);
				}
				break;
			}

			default:
				break;
		}
	}

	return clipboard;
}

/** Put something in the clipboard, and tell the windows. */
void SetRailClipboard(RailClipboard &&clipboard)
{
	_rail_clipboard = std::move(clipboard);
	InvalidateWindowClassesData(WindowClass::RailClipboard);
	InvalidateWindowData(WindowClass::BuildToolbar, TransportType::Rail);
}

/* ---- Paste ---- */

static RailPasteQueue _paste_queue;        ///< The paste which is being built.
static RailClipboard _paste_clipboard;     ///< What it builds; the clipboard may change while the paste runs.
static CompanyID _paste_company;           ///< The company which builds it.
static uint32_t _paste_game_id;            ///< The game it is built in.
static RailPasteStatus _paste_last_result; ///< Result of the last paste which finished.
static uint _paste_last_max_in_flight;     ///< Most commands without result at one time, of the last paste.
static uint _paste_last_cancelled;         ///< Number of pieces which were cancelled, of the last paste.

/** Sends the steps of the paste as the ordinary build commands. */
struct GameRailPasteSender : RailPasteSender {
	static constexpr StringID NO_ERROR_MESSAGE{0}; ///< No error window per command; the paste reports once, at its end.

	/** Whether the company has this track piece on a tile already. */
	static bool HasOwnTrack(TileIndex tile, Track track, RailType railtype)
	{
		if (!IsTileOwner(tile, _local_company)) return false;
		switch (GetTileType(tile)) {
			case TileType::Railway:
				return IsPlainRail(tile) && HasTrack(tile, track) && GetRailTypeByTrack(tile, track) == railtype;

			case TileType::Road:
				return IsLevelCrossing(tile) && GetCrossingRailTrack(tile) == track && GetRailType(tile) == railtype;

			case TileType::TunnelBridge:
				return IsRailBridgeHeadTile(tile) && HasBit(GetCustomBridgeHeadTrackBits(tile), track) && GetRailTypeByTrack(tile, track) == railtype;

			default:
				return false;
		}
	}

	RailPasteResolve Resolve(const RailPasteStep &step, Commands &cmd, TileIndex &tile) override
	{
		const RailClipboardPiece &p = _paste_clipboard.pieces[step.piece];
		tile = TileXY(step.x, step.y);
		if (!IsValidTile(tile)) return RailPasteResolve::Impossible;

		switch (p.type) {
			case RailClipboardPieceType::Track: {
				cmd = Commands::BuildRail;
				const RailType railtype = RailTypeFromLabel(p.railtype);
				if (railtype == INVALID_RAILTYPE) return RailPasteResolve::Impossible;
				return HasOwnTrack(tile, static_cast<Track>(p.track), railtype) ? RailPasteResolve::Present : RailPasteResolve::Command;
			}

			case RailClipboardPieceType::Depot: {
				cmd = Commands::BuildRailDepot;
				const RailType railtype = RailTypeFromLabel(p.railtype);
				if (railtype == INVALID_RAILTYPE) return RailPasteResolve::Impossible;
				if (IsRailDepotTile(tile) && IsTileOwner(tile, _local_company) && GetRailDepotDirection(tile) == static_cast<DiagDirection>(p.dir) && GetRailType(tile) == railtype) {
					return RailPasteResolve::Present;
				}
				return RailPasteResolve::Command;
			}

			case RailClipboardPieceType::Bridge:
			case RailClipboardPieceType::Tunnel: {
				const bool bridge = p.type == RailClipboardPieceType::Bridge;
				const TileIndex other = TileXY(step.x2, step.y2);
				const RailType railtype = RailTypeFromLabel(p.railtype);
				if (railtype == INVALID_RAILTYPE || !IsValidTile(other)) return RailPasteResolve::Impossible;
				if (IsTileType(tile, TileType::TunnelBridge) && IsBridge(tile) == bridge && GetTunnelBridgeTransportType(tile) == TransportType::Rail &&
						IsTileOwner(tile, _local_company) && GetOtherTunnelBridgeEnd(tile) == other) {
					return RailPasteResolve::Present;
				}
				if (bridge) {
					cmd = Commands::BuildBridge;
					tile = other;
					return RailPasteResolve::Command;
				}

				cmd = Commands::BuildTunnel;
				/* A tunnel comes out where the land lets it. Only build one which ends where the copied one did. */
				_build_tunnel_endtile = INVALID_TILE;
				if (Command<Commands::BuildTunnel>::Do(DoCommandFlag::Auto, tile, TransportType::Rail, railtype).Failed()) return RailPasteResolve::Impossible;
				return _build_tunnel_endtile == other ? RailPasteResolve::Command : RailPasteResolve::Impossible;
			}

			case RailClipboardPieceType::Signal:
			case RailClipboardPieceType::BridgeSignal:
				cmd = Commands::BuildSignal;
				return RailPasteResolve::Command;

			default: NOT_REACHED();
		}
	}

	bool Send(const RailPasteStep &step) override
	{
		const RailClipboardPiece &p = _paste_clipboard.pieces[step.piece];
		const TileIndex tile = TileXY(step.x, step.y);
		const RailType railtype = RailTypeFromLabel(p.railtype);
		switch (p.type) {
			case RailClipboardPieceType::Track:
				return DoCommandP<Commands::BuildRail>(tile, CmdPayload<Commands::BuildRail>::Make(railtype, static_cast<Track>(p.track), BuildRailTrackFlags::None),
						NO_ERROR_MESSAGE, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

			case RailClipboardPieceType::Depot:
				return DoCommandP<Commands::BuildRailDepot>(tile, CmdPayload<Commands::BuildRailDepot>::Make(railtype, static_cast<DiagDirection>(p.dir)),
						NO_ERROR_MESSAGE, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

			case RailClipboardPieceType::Bridge:
				return DoCommandP<Commands::BuildBridge>(TileXY(step.x2, step.y2), CmdPayload<Commands::BuildBridge>::Make(tile, TransportType::Rail, p.bridge_type, railtype, BuildBridgeFlags::None),
						NO_ERROR_MESSAGE, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

			case RailClipboardPieceType::Tunnel:
				return DoCommandP<Commands::BuildTunnel>(tile, CmdPayload<Commands::BuildTunnel>::Make(TransportType::Rail, railtype),
						NO_ERROR_MESSAGE, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

			case RailClipboardPieceType::Signal:
				/* With the present signals given, the command builds exactly these: type, variant, style and directions. */
				return DoCommandP<Commands::BuildSignal>(tile, CmdPayload<Commands::BuildSignal>::Make(static_cast<Track>(p.track), static_cast<SignalType>(p.signal_type),
						static_cast<SignalVariant>(p.signal_variant), p.signal_style, 0, BuildSignalFlags::None, SCG_CURRENT_GROUP, 0, p.signals),
						NO_ERROR_MESSAGE, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

			case RailClipboardPieceType::BridgeSignal: {
				const DiagDirection dir = static_cast<DiagDirection>(p.dir);
				const Track track = DiagDirToDiagTrack(dir);
				const Trackdir entrance = TrackExitdirToTrackdir(track, dir);
				const bool bidi = p.signals == RCBS_BIDI;
				const SignalType type = bidi ? SignalType::Path : (p.signal_type != 0 ? SignalType::PathOneWay : SignalType::Block);
				const uint8_t signals = bidi ? 0 : (p.signals == RCBS_ENTRANCE ? SignalAlongTrackdir(entrance) : SignalAgainstTrackdir(entrance));
				return DoCommandP<Commands::BuildSignal>(tile, CmdPayload<Commands::BuildSignal>::Make(track, type, static_cast<SignalVariant>(p.signal_variant), p.signal_style,
						std::max<uint8_t>(p.spacing, 1), bidi ? BuildSignalFlags::PermitBidiTunnelBridge : BuildSignalFlags::None, SCG_CURRENT_GROUP, 0, signals),
						NO_ERROR_MESSAGE, CommandCallback::None, 0, DCIF_NO_ESTIMATE);
			}

			default: NOT_REACHED();
		}
	}
};

static void RailPasteChanged()
{
	SetWindowClassesDirty(WindowClass::RailClipboard);
}

/**
 * Start building the clipboard on the map. Nothing is terraformed or removed: a piece which does not fit fails.
 * @param origin The tile the northern corner of the clipboard goes to.
 * @return Whether the paste started.
 */
bool StartRailPaste(TileIndex origin)
{
	if (_rail_clipboard.Empty() || !Company::IsValidID(_local_company) || _game_mode != GameMode::Normal) return false;
	if (_paste_queue.IsActive()) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_RAIL_PASTE_CAN_T_PASTE), GetEncodedString(STR_ERROR_RAIL_PASTE_IN_PROGRESS), WarningLevel::Info);
		return false;
	}

	_paste_clipboard = _rail_clipboard;
	_paste_company = _local_company;
	_paste_game_id = GetRailClipboardGameId();
	RailPastePlan plan = PlanRailPaste(_paste_clipboard, TileX(origin), TileY(origin), Map::SizeX(), Map::SizeY());
	_paste_queue.Start(std::move(plan.steps), plan.outside_map);
	RailPasteChanged();
	return true;
}

/** Stop the paste; what was sent already is still built. */
void CancelRailPaste()
{
	_paste_queue.Cancel();
	RailPasteChanged();
}

/** The paste which is being built, or else the result of the last one. */
RailPasteStatus GetRailPasteStatus()
{
	if (!_paste_queue.IsActive()) return _paste_last_result;
	return { true, _paste_queue.Total(), _paste_queue.Built(), _paste_queue.Failed() };
}

/** Send the next commands of the paste. Called once per game loop, outside of the game state. */
void RailPasteGameLoop()
{
	if (!_paste_queue.IsActive()) return;

	if (_game_mode != GameMode::Normal || _local_company != _paste_company || !Company::IsValidID(_local_company) || GetRailClipboardGameId() != _paste_game_id) {
		/* Another game, or the player left the company: the rest is not for this company to build. */
		_paste_queue.Clear();
		RailPasteChanged();
		return;
	}
	if (_pause_mode.Any() && !IsCommandAllowedWhilePaused(Commands::BuildRail)) return;

	RailPastePacing pacing = RailPastePacing::SinglePlayer();
	if (_networking) {
		if (_network_server) {
			pacing = RailPastePacing::NetworkServer();
		} else {
			pacing = RailPastePacing::NetworkClient();
			/* The count restarts with each frame of the server. A command sent since then, by the paste or by
			 * the player, leaves nothing for this frame. */
			if (_network_client_commands_sent != 0) pacing.max_per_tick = 0;
		}
	}

	const uint done = _paste_queue.Built() + _paste_queue.Failed();
	GameRailPasteSender sender;
	Backup<CompanyID> cur_company(_current_company, FILE_LINE);
	cur_company.Change(_local_company);
	_paste_queue.Tick(pacing, sender);
	cur_company.Restore();
	if (done != _paste_queue.Built() + _paste_queue.Failed()) RailPasteChanged();

	if (!_paste_queue.IsFinished()) return;

	_paste_last_result = { false, _paste_queue.Total(), _paste_queue.Built(), _paste_queue.Failed() };
	_paste_last_max_in_flight = _paste_queue.MaxInFlightSeen();
	_paste_last_cancelled = _paste_queue.Cancelled();
	const uint not_built = _paste_queue.Failed() + _paste_queue.Cancelled();
	if (not_built != 0) {
		/* One message for the whole paste instead of one for each piece. */
		ShowErrorMessage(GetEncodedString(STR_RAIL_PASTE_RESULT, _paste_queue.Built(), _paste_queue.Total()),
				GetEncodedString(_paste_queue.Cancelled() != 0 ? STR_RAIL_PASTE_RESULT_CANCELLED : STR_RAIL_PASTE_RESULT_FAILED, _paste_queue.Failed(), _paste_queue.Cancelled()),
				WarningLevel::Info);
	}
	_paste_queue.Clear();
	RailPasteChanged();
}

/**
 * A command of the local player was executed: in single player at once, in a network game when it came back
 * from the server.
 */
void RailPasteCommandExecuted(Commands cmd, TileIndex tile, bool success)
{
	if (!_paste_queue.IsActive()) return;
	if (_paste_queue.OnCommandExecuted(cmd, tile, success)) RailPasteChanged();
}

/* ---- The presets of the player ---- */

static RailPresetStore _preset_store;
static bool _preset_store_loaded = false;

/** The file with the presets: one file in the personal directory, for the global presets and those of all games. */
std::string GetRailPresetFileName()
{
	return _personal_dir + "rail_presets.json";
}

/** The presets of the player, read from the file at first use. */
RailPresetStore &GetRailPresetStore()
{
	if (!_preset_store_loaded) {
		_preset_store_loaded = true;
		_preset_store.LoadFile(GetRailPresetFileName());
	}
	return _preset_store;
}

/** Write the presets of the player to the file. */
void SaveRailPresetStore()
{
	if (!GetRailPresetStore().SaveFile(GetRailPresetFileName())) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_RAIL_PRESET_CAN_T_SAVE), {}, WarningLevel::Error);
	}
}

/* ---- For tests ---- */

static std::string DumpRailClipboardState()
{
	uint counts[to_underlying(RailClipboardPieceType::End)] = {};
	for (const RailClipboardPiece &p : _rail_clipboard.pieces) counts[to_underlying(p.type)]++;
	const RailPasteStatus status = GetRailPasteStatus();
	const std::vector<const RailPreset *> global = GetRailPresetStore().List(0);
	const std::vector<const RailPreset *> game = GetRailPresetStore().List(GetRailClipboardGameId());
	auto names = [](const std::vector<const RailPreset *> &list) {
		std::string text;
		for (const RailPreset *preset : list) {
			if (!text.empty()) text += '|';
			text += preset->name;
		}
		return text;
	};
	return fmt::format("clipboard: {}x{} pieces={} track={} depot={} bridge={} tunnel={} signal={} bridge_signal={}; "
			"paste: active={} total={} built={} failed={} in_flight={} max_in_flight={} cancelled={}; game_id={}; global=[{}]; game=[{}]",
			_rail_clipboard.width, _rail_clipboard.height, _rail_clipboard.pieces.size(),
			counts[0], counts[1], counts[2], counts[3], counts[4], counts[5],
			status.active ? 1 : 0, status.total, status.built, status.failed, _paste_queue.InFlightCount(),
			_paste_queue.IsActive() ? _paste_queue.MaxInFlightSeen() : _paste_last_max_in_flight,
			_paste_queue.IsActive() ? _paste_queue.Cancelled() : _paste_last_cancelled,
			GetRailClipboardGameId(), names(global), _settings_game.game_creation.generation_unique_id == 0 ? std::string{} : names(game));
}

/** The clipboard as it would be written to the presets file. */
static std::string DumpRailClipboardPieces()
{
	json pieces = json::array();
	for (const RailClipboardPiece &p : _rail_clipboard.pieces) pieces.push_back(PieceToJson(p));
	return pieces.dump();
}

DEBUG_BRIDGE_WATCH("rail_clipboard.state", DumpRailClipboardState());
DEBUG_BRIDGE_WATCH("rail_clipboard.pieces", DumpRailClipboardPieces());
