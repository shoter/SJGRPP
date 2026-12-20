/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_copy_paste_map.cpp Copy and paste of railways: reading the map, sending the build commands and the presets file. */

#include "stdafx.h"
#include "rail_copy_paste_map.h"
#include "bridge_map.h"
#include "command_func.h"
#include "company_func.h"
#include "fileio_func.h"
#include "fileio_type.h"
#include "map_func.h"
#include "newgrf.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_map.h"
#include "settings_type.h"
#include "tilearea_type.h"
#include "tunnel_map.h"
#include "tunnelbridge.h"
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"

#include "safeguards.h"

RailClipboard _rail_clipboard; ///< The clipboard of the local player.

/** Label of a rail type, as kept in the clipboard. */
static uint32_t RailTypeToLabel(RailType rt)
{
	return FlattenNewGRFLabel(GetRailTypeInfo(rt)->label);
}

/** Rail type of a label of the clipboard, INVALID_RAILTYPE when the game has no such rail type. */
static RailType LabelToRailType(uint32_t label)
{
	return GetRailTypeByLabel(UnflattenNewGRFLabel<RailTypeLabel>(label));
}

/**
 * Copy the railway of a company in a rectangle of the map.
 * @param start One corner of the rectangle.
 * @param end The opposite corner.
 * @param owner The company whose railway is copied.
 * @return The clipboard; positions are relative to the north corner.
 */
RailClipboard CopyRailArea(TileIndex start, TileIndex end, Owner owner)
{
	const OrthogonalTileArea area(start, end);
	RailClipboard clip;
	clip.width = area.w;
	clip.height = area.h;

	auto offset = [&](TileIndex t, RailClipItem &item) {
		item.x = static_cast<uint16_t>(TileX(t) - TileX(area.tile));
		item.y = static_cast<uint16_t>(TileY(t) - TileY(area.tile));
	};

	for (TileIndex t : area) {
		if (IsTileType(t, TileType::Railway)) {
			if (GetTileOwner(t) != owner) continue;
			if (IsRailDepot(t)) {
				RailClipItem item;
				item.kind = RailClipKind::Depot;
				offset(t, item);
				item.railtype = RailTypeToLabel(GetRailType(t));
				item.track = to_underlying(GetRailDepotDirection(t));
				clip.items.push_back(item);
				continue;
			}
			if (!IsPlainRail(t)) continue;
			const TrackBits bits = GetTrackBits(t);
			for (Track track : SetTrackBitIterator(bits)) {
				RailClipItem item;
				item.kind = RailClipKind::Track;
				offset(t, item);
				item.railtype = RailTypeToLabel(GetRailTypeByTrack(t, track));
				item.track = track;
				clip.items.push_back(item);
			}
			if (!HasSignals(t)) continue;
			for (Track track : SetTrackBitIterator(bits)) {
				if (!HasSignalOnTrack(t, track)) continue;
				RailClipItem item;
				item.kind = RailClipKind::Signal;
				offset(t, item);
				item.track = track;
				item.signal_type = to_underlying(GetSignalType(t, track));
				item.signal_variant = to_underlying(GetSignalVariant(t, track));
				item.signal_style = GetSignalStyle(t, track);
				item.signal_bits = static_cast<uint8_t>(GetPresentSignals(t) & SignalOnTrack(track));
				clip.items.push_back(item);
			}
			continue;
		}

		if (!IsTileType(t, TileType::TunnelBridge) || GetTunnelBridgeTransportType(t) != TransportType::Rail) continue;
		if (GetTileOwner(t) != owner) continue;
		const TileIndex other = GetOtherTunnelBridgeEnd(t);
		if (!area.Contains(other)) continue;

		if (t < other) {
			RailClipItem item;
			item.kind = IsTunnel(t) ? RailClipKind::Tunnel : RailClipKind::Bridge;
			offset(t, item);
			item.end_x = static_cast<uint16_t>(TileX(other) - TileX(area.tile));
			item.end_y = static_cast<uint16_t>(TileY(other) - TileY(area.tile));
			item.railtype = RailTypeToLabel(GetRailType(t));
			if (IsBridge(t)) item.bridge_type = static_cast<uint8_t>(GetBridgeType(t));
			clip.items.push_back(item);

			if (IsTunnelBridgeWithSignalSimulation(t)) {
				const bool bidi = IsTunnelBridgeSignalSimulationBidirectional(t);
				const TileIndex entrance = (bidi || IsTunnelBridgeSignalSimulationEntrance(t)) ? t : other;
				RailClipItem sig;
				sig.kind = RailClipKind::BridgeSignal;
				offset(entrance, sig);
				sig.track = DiagDirToDiagTrack(GetTunnelBridgeDirection(entrance));
				sig.signal_type = IsTunnelBridgePBS(entrance) ? 1 : 0;
				sig.signal_variant = IsTunnelBridgeSemaphore(entrance) ? to_underlying(SignalVariant::Semaphore) : to_underlying(SignalVariant::Electric);
				sig.signal_style = GetTunnelBridgeSignalStyle(entrance);
				sig.signal_bits = static_cast<uint8_t>(GetTunnelBridgeSignalSimulationSpacing(entrance));
				sig.bidirectional = bidi;
				clip.items.push_back(sig);
			}
		}

		if (IsBridge(t)) {
			/* Extra tracks of a custom bridge head. */
			const TrackBits extra = GetTunnelBridgeTrackBits(t) & ~GetAcrossTunnelBridgeTrackBits(t);
			for (Track track : SetTrackBitIterator(extra)) {
				RailClipItem item;
				item.kind = RailClipKind::Track;
				offset(t, item);
				item.railtype = RailTypeToLabel(GetRailTypeByTrack(t, track));
				item.track = track;
				clip.items.push_back(item);
			}
		}
	}
	return clip;
}

/**
 * Tile of a piece of the clipboard.
 * @param origin North corner of the paste.
 * @param x X offset.
 * @param y Y offset.
 * @return The tile, or INVALID_TILE when it is off the map.
 */
TileIndex RailPasteTile(TileIndex origin, uint x, uint y)
{
	const uint tx = TileX(origin) + x;
	const uint ty = TileY(origin) + y;
	if (tx >= Map::MaxX() || ty >= Map::MaxY()) return INVALID_TILE;
	return TileXY(tx, ty);
}

bool RailPasteMapExecutor::IsBuilt(const RailClipItem &item)
{
	const TileIndex t = RailPasteTile(this->origin, item.x, item.y);
	if (t == INVALID_TILE) return false;
	const RailType rt = LabelToRailType(item.railtype);

	switch (item.kind) {
		case RailClipKind::Track: {
			const Track track = static_cast<Track>(item.track);
			if (IsPlainRailTile(t)) {
				return GetTileOwner(t) == this->company && HasTrack(t, track) && GetRailTypeByTrack(t, track) == rt;
			}
			if (IsTileType(t, TileType::TunnelBridge) && GetTunnelBridgeTransportType(t) == TransportType::Rail) {
				return GetTileOwner(t) == this->company && HasTrack(GetTunnelBridgeTrackBits(t), track) && GetRailTypeByTrack(t, track) == rt;
			}
			return false;
		}

		case RailClipKind::Depot:
			return IsRailDepotTile(t) && GetTileOwner(t) == this->company && GetRailDepotDirection(t) == static_cast<DiagDirection>(item.track) && GetRailType(t) == rt;

		case RailClipKind::Bridge:
		case RailClipKind::Tunnel: {
			const TileIndex end = RailPasteTile(this->origin, item.end_x, item.end_y);
			if (!IsTileType(t, TileType::TunnelBridge) || GetTunnelBridgeTransportType(t) != TransportType::Rail) return false;
			if (IsTunnel(t) != (item.kind == RailClipKind::Tunnel)) return false;
			return GetTileOwner(t) == this->company && GetOtherTunnelBridgeEnd(t) == end && GetRailType(t) == rt;
		}

		case RailClipKind::Signal: {
			const Track track = static_cast<Track>(item.track);
			if (!IsPlainRailTile(t) || GetTileOwner(t) != this->company || !HasTrack(t, track) || !HasSignalOnTrack(t, track)) return false;
			return GetSignalType(t, track) == static_cast<SignalType>(item.signal_type) &&
					GetSignalVariant(t, track) == static_cast<SignalVariant>(item.signal_variant) &&
					(GetPresentSignals(t) & SignalOnTrack(track)) == item.signal_bits;
		}

		case RailClipKind::BridgeSignal: {
			if (!IsTileType(t, TileType::TunnelBridge) || GetTunnelBridgeTransportType(t) != TransportType::Rail) return false;
			if (GetTileOwner(t) != this->company || !IsTunnelBridgeWithSignalSimulation(t)) return false;
			if (IsTunnelBridgeSignalSimulationBidirectional(t) != item.bidirectional) return false;
			if (!item.bidirectional && !IsTunnelBridgeSignalSimulationEntrance(t)) return false;
			return IsTunnelBridgePBS(t) == (item.signal_type != 0) &&
					IsTunnelBridgeSemaphore(t) == (item.signal_variant == to_underlying(SignalVariant::Semaphore));
		}

		default:
			return false;
	}
}

bool RailPasteMapExecutor::Post(const RailClipItem &item)
{
	const TileIndex t = RailPasteTile(this->origin, item.x, item.y);
	if (t == INVALID_TILE) return false;
	if (_local_company != this->company) return false;
	const RailType rt = LabelToRailType(item.railtype);
	constexpr StringID no_error_window = STR_NULL;

	switch (item.kind) {
		case RailClipKind::Track:
			if (rt == INVALID_RAILTYPE) return false;
			return DoCommandP<Commands::BuildRail>(t, CmdPayload<Commands::BuildRail>::Make(rt, static_cast<Track>(item.track), BuildRailTrackFlags::None),
					no_error_window, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

		case RailClipKind::Depot:
			if (rt == INVALID_RAILTYPE) return false;
			return DoCommandP<Commands::BuildRailDepot>(t, CmdPayload<Commands::BuildRailDepot>::Make(rt, static_cast<DiagDirection>(item.track)),
					no_error_window, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

		case RailClipKind::Bridge: {
			const TileIndex end = RailPasteTile(this->origin, item.end_x, item.end_y);
			if (rt == INVALID_RAILTYPE || end == INVALID_TILE) return false;
			return DoCommandP<Commands::BuildBridge>(end, CmdPayload<Commands::BuildBridge>::Make(t, TransportType::Rail, static_cast<BridgeType>(item.bridge_type), rt, BuildBridgeFlags::None),
					no_error_window, CommandCallback::None, 0, DCIF_NO_ESTIMATE);
		}

		case RailClipKind::Tunnel: {
			const TileIndex end = RailPasteTile(this->origin, item.end_x, item.end_y);
			if (rt == INVALID_RAILTYPE || end == INVALID_TILE) return false;
			/* The terrain decides where a tunnel ends: do not dig one that would come out somewhere else. */
			_build_tunnel_endtile = INVALID_TILE;
			Command<Commands::BuildTunnel>::Do(DoCommandFlag::Auto, t, TransportType::Rail, rt);
			if (_build_tunnel_endtile != end) return false;
			return DoCommandP<Commands::BuildTunnel>(t, CmdPayload<Commands::BuildTunnel>::Make(TransportType::Rail, rt),
					no_error_window, CommandCallback::None, 0, DCIF_NO_ESTIMATE);
		}

		case RailClipKind::Signal:
			return DoCommandP<Commands::BuildSignal>(t, CmdPayload<Commands::BuildSignal>::Make(static_cast<Track>(item.track),
					static_cast<SignalType>(item.signal_type), static_cast<SignalVariant>(item.signal_variant), item.signal_style,
					static_cast<uint8_t>(1), BuildSignalFlags::None, SCG_CURRENT_GROUP, static_cast<uint8_t>(0), item.signal_bits),
					no_error_window, CommandCallback::None, 0, DCIF_NO_ESTIMATE);

		case RailClipKind::BridgeSignal: {
			const bool pbs = item.signal_type != 0;
			const SignalType type = pbs ? (item.bidirectional ? SignalType::Path : SignalType::PathOneWay) : SignalType::Block;
			const BuildSignalFlags flags = item.bidirectional ? BuildSignalFlags::PermitBidiTunnelBridge : BuildSignalFlags::None;
			return DoCommandP<Commands::BuildSignal>(t, CmdPayload<Commands::BuildSignal>::Make(static_cast<Track>(item.track),
					type, static_cast<SignalVariant>(item.signal_variant), item.signal_style,
					std::max<uint8_t>(item.signal_bits, 1), flags, SCG_CURRENT_GROUP, static_cast<uint8_t>(0), static_cast<uint8_t>(0)),
					no_error_window, CommandCallback::None, 0, DCIF_NO_ESTIMATE);
		}

		default:
			return false;
	}
}

/** Unique id of the game, shared by every client of a server and kept by the savegame; tags the presets of this game. */
uint32_t GetRailPresetGameId()
{
	return _settings_game.game_creation.generation_unique_id;
}

/** Full path of the presets file in the personal directory. */
std::string GetRailPresetsPath()
{
	return _personal_dir + "rail_copy_paste_presets.txt";
}

/**
 * Read the presets file.
 * @return The presets; a missing file is an empty, writable list.
 */
RailPresetsParseResult LoadRailPresetsFile()
{
	auto f = FileHandle::Open(GetRailPresetsPath(), "rb");
	if (!f.has_value()) {
		RailPresetsParseResult empty;
		empty.ok = true;
		empty.version = RAIL_PRESETS_FILE_VERSION;
		return empty;
	}
	std::string text;
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), *f)) > 0) text.append(buf, n);
	return ParseRailPresets(text);
}

/**
 * Write the presets file: to a temporary file first, which then replaces the old one.
 * @param presets All presets.
 * @return True when the file was written.
 */
bool SaveRailPresetsFile(const std::vector<RailPreset> &presets)
{
	const std::string path = GetRailPresetsPath();
	const std::string tmp = path + ".tmp";
	const std::string text = SerialiseRailPresets(presets);
	{
		auto f = FileHandle::Open(tmp, "wb");
		if (!f.has_value()) return false;
		if (fwrite(text.data(), 1, text.size(), *f) != text.size()) return false;
	}
	return FioRenameFile(tmp, path);
}
