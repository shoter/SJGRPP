/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_plan.cpp Construction plans of pasted railways.
 *
 * A plan is client-side only: it is drawn in the viewports of this client and built with the ordinary build commands
 * of rail, depots, bridges, tunnels and signals, exactly as if the player had clicked them. One queue sends the pieces
 * of all building plans: in multiplayer at most one command per tick and at most RAIL_PLAN_MAX_IN_FLIGHT_NETWORK
 * commands waiting for their result, which stays far below the per-client limits of the server
 * (network.commands_per_frame, network.max_commands_in_queue).
 */

#include "stdafx.h"
#include "rail_plan.h"
#include "rail.h"
#include "rail_map.h"
#include "road_map.h"
#include "bridge.h"
#include "bridge_map.h"
#include "tunnel_map.h"
#include "tunnelbridge_map.h"
#include "tunnelbridge.h"
#include "signal_func.h"
#include "track_func.h"
#include "direction_func.h"
#include "tilearea_type.h"
#include "command_func.h"
#include "rail_cmd.h"
#include "tunnelbridge_cmd.h"
#include "company_func.h"
#include "company_base.h"
#include "economy_func.h"
#include "date_func.h"
#include "openttd.h"
#include "viewport_func.h"
#include "window_func.h"
#include "settings_type.h"
#include "network/network.h"
#include "core/backup_type.hpp"
#include "core/serialisation.hpp"
#include "core/format.hpp"
#include "debug_bridge.h"
#include "error.h"
#include "strings_func.h"

#include "table/strings.h"

#include <unordered_map>

#include "safeguards.h"

/** A command of a plan that was sent and waits for its result. */
struct RailPlanInFlight {
	uint32_t serial;
	uint32_t plan;
	uint32_t piece;
	Commands cmd;
	TileIndex tile;
	std::vector<uint8_t> payload;
	StateTicks sent;
	Money cost;
};

/** Where an overlay mark of a plan comes from. */
struct RailPlanOverlayEntry {
	const RailPlan *plan;
	uint32_t piece;
	Track track;
	bool whole_tile;
};

static std::vector<std::unique_ptr<RailPlan>> _rail_plans;
static uint32_t _next_rail_plan_id = 1;
static std::unordered_map<uint32_t, std::vector<RailPlanOverlayEntry>> _rail_plan_overlay;
static std::vector<RailPlanInFlight> _rail_plan_in_flight;
static uint32_t _rail_plan_next_serial = 1;
static size_t _rail_plan_round_robin = 0;

/* Statistics for the tests. */
static uint64_t _rail_plan_commands_sent = 0;
static uint _rail_plan_max_in_flight = 0;
static uint _rail_plan_max_sent_per_tick = 0;

/** Preview of the paste tool: the marks of each tile of the layout, by y * w + x. */
static struct {
	bool active = false;
	uint16_t w = 0;
	uint16_t h = 0;
	std::vector<std::vector<RailPlanTileMark>> cells;
} _rail_paste_preview;

/* Pieces of a plan on the map. */

static RailType ResolveRailType(const RailLayoutPiece &p)
{
	if (p.kind == RailPieceKind::Signal) return INVALID_RAILTYPE;
	RailType rt = GetRailTypeByLabel(p.railtype);
	if (rt == INVALID_RAILTYPE) return INVALID_RAILTYPE;
	if (Company::IsValidID(_local_company) && !HasRailTypeAvail(_local_company, rt)) return INVALID_RAILTYPE;
	return rt;
}

static TileIndex OtherEndTile(const RailPlanPiece &pp)
{
	const TileIndexDiffC d = TileIndexDiffCByDiagDir(pp.piece.dir);
	return TileXY(TileX(pp.tile) + d.x * pp.piece.length, TileY(pp.tile) + d.y * pp.piece.length);
}

/** Mask of the signals of a signal piece, as the present signals of its tile. */
static uint8_t SignalMask(const RailLayoutPiece &p)
{
	const Trackdir td0 = TrackToTrackdir(p.track);
	uint8_t mask = 0;
	if (HasBit(p.signal_bits, 0)) mask |= SignalAlongTrackdir(td0);
	if (HasBit(p.signal_bits, 1)) mask |= SignalAlongTrackdir(ReverseTrackdir(td0));
	return mask;
}

/** Whether the piece is on the map already, owned by the local company. */
static bool PieceExists(const RailPlanPiece &pp, RailType rt)
{
	const TileIndex t = pp.tile;
	const RailLayoutPiece &p = pp.piece;
	switch (p.kind) {
		case RailPieceKind::Track:
			if (IsPlainRailTile(t)) {
				return GetTileOwner(t) == _local_company && HasTrack(t, p.track) && GetTileRailTypeByTrack(t, p.track) == rt;
			}
			if (IsLevelCrossingTile(t)) {
				return GetTileOwner(t) == _local_company && GetCrossingRailTrack(t) == p.track && GetRailType(t) == rt;
			}
			if (IsBridgeTile(t) && GetTunnelBridgeTransportType(t) == TransportType::Rail) {
				return GetTileOwner(t) == _local_company && HasBit(GetCustomBridgeHeadTrackBits(t), p.track) && GetTileRailTypeByTrack(t, p.track) == rt;
			}
			return false;

		case RailPieceKind::Depot:
			return IsRailDepotTile(t) && GetTileOwner(t) == _local_company && GetRailDepotDirection(t) == p.dir && GetRailType(t) == rt;

		case RailPieceKind::Bridge:
			return IsBridgeTile(t) && GetTunnelBridgeTransportType(t) == TransportType::Rail && GetTileOwner(t) == _local_company &&
					GetTunnelBridgeDirection(t) == p.dir && GetOtherBridgeEnd(t) == OtherEndTile(pp) && GetRailType(t) == rt;

		case RailPieceKind::Tunnel:
			return IsTunnelTile(t) && GetTunnelBridgeTransportType(t) == TransportType::Rail && GetTileOwner(t) == _local_company &&
					GetTunnelBridgeDirection(t) == p.dir && GetOtherTunnelEnd(t) == OtherEndTile(pp) && GetRailType(t) == rt;

		case RailPieceKind::Signal:
			return IsPlainRailTile(t) && GetTileOwner(t) == _local_company && HasTrack(t, p.track) && HasSignalOnTrack(t, p.track) &&
					GetSignalType(t, p.track) == p.sigtype && GetSignalVariant(t, p.track) == p.sigvar && GetSignalStyle(t, p.track) == p.style &&
					(GetPresentSignals(t) & SignalOnTrack(p.track)) == SignalMask(p);
	}
	return false;
}

/**
 * Call a functor with the command that builds a piece: f(std::integral_constant<Commands, cmd>, tile, payload).
 * @param pp The piece.
 * @param rt Its rail type.
 * @param f The functor.
 */
template <typename F>
static auto VisitPieceCommand(const RailPlanPiece &pp, RailType rt, F &&f)
{
	const RailLayoutPiece &p = pp.piece;
	switch (p.kind) {
		case RailPieceKind::Track:
			return f(std::integral_constant<Commands, Commands::BuildRail>{}, pp.tile,
					CmdPayload<Commands::BuildRail>::Make(rt, p.track, BuildRailTrackFlags::None));
		case RailPieceKind::Depot:
			return f(std::integral_constant<Commands, Commands::BuildRailDepot>{}, pp.tile,
					CmdPayload<Commands::BuildRailDepot>::Make(rt, p.dir));
		case RailPieceKind::Bridge:
			return f(std::integral_constant<Commands, Commands::BuildBridge>{}, OtherEndTile(pp),
					CmdPayload<Commands::BuildBridge>::Make(pp.tile, TransportType::Rail, static_cast<BridgeType>(p.bridge_type), static_cast<uint8_t>(rt), BuildBridgeFlags::None));
		case RailPieceKind::Tunnel:
			return f(std::integral_constant<Commands, Commands::BuildTunnel>{}, pp.tile,
					CmdPayload<Commands::BuildTunnel>::Make(TransportType::Rail, static_cast<uint8_t>(rt)));
		case RailPieceKind::Signal:
		default:
			return f(std::integral_constant<Commands, Commands::BuildSignal>{}, pp.tile,
					CmdPayload<Commands::BuildSignal>::Make(p.track, p.sigtype, p.sigvar, p.style, static_cast<uint8_t>(0), BuildSignalFlags::None,
							SCG_CURRENT_GROUP, static_cast<uint8_t>(0), SignalMask(p)));
	}
}

/** Test the command of a piece as the local company, without executing it. */
static CommandCost TestPiece(const RailPlanPiece &pp, RailType rt)
{
	Backup<CompanyID> cur_company(_current_company, _local_company, FILE_LINE);
	CommandCost res = VisitPieceCommand(pp, rt, [](auto cmd_c, TileIndex tile, const auto &payload) -> CommandCost {
		constexpr Commands Tcmd = decltype(cmd_c)::value;
		return DoCommand<Tcmd>(tile, payload, CommandFlagsToDCFlags(GetCommandFlags<Tcmd>()));
	});
	if (res.Succeeded() && pp.piece.kind == RailPieceKind::Tunnel && _build_tunnel_endtile != OtherEndTile(pp)) {
		/* The terrain makes the tunnel come out somewhere else. */
		res = CommandCost(STR_RAIL_PLAN_ERROR_TUNNEL_OTHER_END);
	}
	cur_company.Restore();
	return res;
}

/** Rough cost of a piece, for pieces whose command cannot be tested yet. */
static Money FallbackEstimate(const RailPlanPiece &pp, RailType rt)
{
	switch (pp.piece.kind) {
		case RailPieceKind::Track: return rt == INVALID_RAILTYPE ? Money(0) : RailBuildCost(rt);
		case RailPieceKind::Depot: return _price[Price::BuildDepotTrain];
		case RailPieceKind::Bridge: return _price[Price::BuildBridge] * pp.piece.length;
		case RailPieceKind::Tunnel: return _price[Price::BuildTunnel] * pp.piece.length;
		case RailPieceKind::Signal: return _price[Price::BuildSignals];
	}
	return 0;
}

/** Mark the tiles of a piece for redrawing. */
static void MarkPieceDirty(const RailPlanPiece &pp)
{
	MarkTileDirtyByTile(pp.tile);
	if (pp.piece.kind == RailPieceKind::Bridge || pp.piece.kind == RailPieceKind::Tunnel) {
		const TileIndexDiffC d = TileIndexDiffCByDiagDir(pp.piece.dir);
		for (uint i = 1; i <= pp.piece.length; i++) {
			MarkTileDirtyByTile(TileXY(TileX(pp.tile) + d.x * i, TileY(pp.tile) + d.y * i));
		}
	}
}

/** Mark a piece as failed, keeping the message of the command. */
static void FailPiece(RailPlanPiece &pp, CommandCost cost)
{
	pp.state = RailPlanPieceState::Failed;
	pp.error = cost.GetErrorMessage();
	EncodedString &encoded = cost.GetEncodedMessage();
	pp.error_text = encoded.empty() ? GetEncodedString(pp.error) : std::move(encoded);
	MarkPieceDirty(pp);
}

/* Plans. */

uint RailPlan::CountState(RailPlanPieceState state) const
{
	uint n = 0;
	for (const RailPlanPiece &pp : this->pieces) {
		if (pp.state == state) n++;
	}
	return n;
}

/** Estimated cost of the pieces that are not built yet. */
Money RailPlan::RemainingCost() const
{
	Money cost = 0;
	for (const RailPlanPiece &pp : this->pieces) {
		if (pp.state != RailPlanPieceState::Done) cost += pp.estimate;
	}
	return cost;
}

bool RailPlan::Contains(TileIndex tile) const
{
	const uint x = TileX(tile) - TileX(this->origin);
	const uint y = TileY(tile) - TileY(this->origin);
	return x < this->w && y < this->h;
}

/** Update the state of a building plan once nothing more is to be sent. */
void RailPlan::UpdateState()
{
	if (this->state != RailPlanState::Building && this->state != RailPlanState::WaitingForMoney) return;
	bool waiting = false;
	bool pending = false;
	bool failed = false;
	for (const RailPlanPiece &pp : this->pieces) {
		if (pp.state == RailPlanPieceState::InFlight || (pp.state == RailPlanPieceState::Pending && pp.wanted)) waiting = true;
		if (pp.state == RailPlanPieceState::Pending) pending = true;
		if (pp.state == RailPlanPieceState::Failed) failed = true;
	}
	if (waiting) return;
	if (pending) {
		this->state = RailPlanState::Paused;
	} else {
		this->state = failed ? RailPlanState::DoneWithFailures : RailPlanState::Done;
	}

	/* One message per plan with its failures, not one per piece. */
	if (failed && !pending && Company::IsValidID(_local_company)) {
		EncodedString first;
		for (const RailPlanPiece &pp : this->pieces) {
			if (pp.state == RailPlanPieceState::Failed) {
				first = pp.error_text;
				break;
			}
		}
		ShowErrorMessage(GetEncodedString(STR_RAIL_PLAN_FAILED_SUMMARY, this->id, this->CountState(RailPlanPieceState::Failed)),
				std::move(first), WarningLevel::Info);
	}
}

/** Fields of a plan that are not in the header: where to look for the next piece. */
static std::unordered_map<uint32_t, size_t> _rail_plan_cursor;

static void ResetCursor(const RailPlan &plan)
{
	_rail_plan_cursor[plan.id] = 0;
}

static void RebuildRailPlanOverlay()
{
	_rail_plan_overlay.clear();
	for (const auto &plan : _rail_plans) {
		for (uint32_t i = 0; i < plan->pieces.size(); i++) {
			const RailPlanPiece &pp = plan->pieces[i];
			const RailLayoutPiece &p = pp.piece;
			switch (p.kind) {
				case RailPieceKind::Track:
					_rail_plan_overlay[pp.tile.base()].push_back({plan.get(), i, p.track, false});
					break;
				case RailPieceKind::Depot:
				case RailPieceKind::Signal:
					_rail_plan_overlay[pp.tile.base()].push_back({plan.get(), i, p.track, true});
					break;
				case RailPieceKind::Bridge:
				case RailPieceKind::Tunnel: {
					const TileIndexDiffC d = TileIndexDiffCByDiagDir(p.dir);
					for (uint n = 0; n <= p.length; n++) {
						const TileIndex t = TileXY(TileX(pp.tile) + d.x * n, TileY(pp.tile) + d.y * n);
						const bool end = n == 0 || n == p.length;
						if (!end && p.kind == RailPieceKind::Tunnel) continue;
						_rail_plan_overlay[t.base()].push_back({plan.get(), i, DiagDirToDiagTrack(p.dir), end});
					}
					break;
				}
			}
		}
	}
	MarkWholeScreenDirty();
}

const std::vector<std::unique_ptr<RailPlan>> &GetRailPlans()
{
	return _rail_plans;
}

RailPlan *GetRailPlan(uint32_t id)
{
	for (auto &plan : _rail_plans) {
		if (plan->id == id) return plan.get();
	}
	return nullptr;
}

/**
 * Place a plan of a layout on the map. Nothing is built until the plan is started.
 * @param layout The layout, already rotated.
 * @param origin The tile of the north corner.
 * @param name Name of the plan.
 * @return The plan, or nullptr when the layout does not fit on the map.
 */
RailPlan *PlaceRailPlan(const RailLayout &layout, TileIndex origin, std::string name)
{
	if (layout.Empty() || origin == INVALID_TILE) return nullptr;
	if (TileX(origin) + layout.w >= Map::MaxX() || TileY(origin) + layout.h >= Map::MaxY()) return nullptr;
	if (TileX(origin) == 0 && !_settings_game.construction.freeform_edges) return nullptr;
	if (TileY(origin) == 0 && !_settings_game.construction.freeform_edges) return nullptr;

	auto plan = std::make_unique<RailPlan>();
	plan->id = _next_rail_plan_id++;
	plan->name = std::move(name);
	plan->origin = origin;
	plan->w = layout.w;
	plan->h = layout.h;
	for (const RailLayoutPiece &p : layout.pieces) {
		RailPlanPiece pp;
		pp.piece = p;
		pp.tile = TileXY(TileX(origin) + p.x, TileY(origin) + p.y);
		const RailType rt = ResolveRailType(p);
		if (rt != INVALID_RAILTYPE || p.kind == RailPieceKind::Signal) {
			if (PieceExists(pp, rt)) {
				pp.state = RailPlanPieceState::Done;
			} else {
				CommandCost test = TestPiece(pp, rt);
				pp.estimate = test.Succeeded() ? test.GetCost() : FallbackEstimate(pp, rt);
			}
		} else {
			pp.estimate = 0;
		}
		plan->pieces.push_back(pp);
	}
	RailPlan *result = plan.get();
	ResetCursor(*result);
	_rail_plans.push_back(std::move(plan));
	if (result->CountState(RailPlanPieceState::Done) == result->pieces.size()) result->state = RailPlanState::Done;
	RebuildRailPlanOverlay();
	InvalidateRailPlansWindow();
	return result;
}

/** Forget the commands of a plan that wait for their result; their pieces go back to pending. */
static void DropInFlight(uint32_t plan_id)
{
	for (auto it = _rail_plan_in_flight.begin(); it != _rail_plan_in_flight.end();) {
		if (plan_id != 0 && it->plan != plan_id) {
			++it;
			continue;
		}
		RailPlan *plan = GetRailPlan(it->plan);
		if (plan != nullptr && it->piece < plan->pieces.size()) {
			RailPlanPiece &pp = plan->pieces[it->piece];
			if (pp.state == RailPlanPieceState::InFlight) pp.state = RailPlanPieceState::Pending;
			ResetCursor(*plan);
		}
		it = _rail_plan_in_flight.erase(it);
	}
}

void RemoveRailPlan(uint32_t id)
{
	DropInFlight(id);
	_rail_plan_cursor.erase(id);
	_rail_plans.erase(std::remove_if(_rail_plans.begin(), _rail_plans.end(), [id](const auto &plan) { return plan->id == id; }), _rail_plans.end());
	RebuildRailPlanOverlay();
	InvalidateRailPlansWindow();
}

void ClearRailPlans()
{
	_rail_plan_in_flight.clear();
	_rail_plan_cursor.clear();
	_rail_plans.clear();
	RebuildRailPlanOverlay();
	InvalidateRailPlansWindow();
}

/** Start building all of a plan, or resume a paused plan. */
void StartRailPlan(uint32_t id)
{
	RailPlan *plan = GetRailPlan(id);
	if (plan == nullptr) return;
	for (RailPlanPiece &pp : plan->pieces) {
		if (pp.state == RailPlanPieceState::Pending) pp.wanted = true;
	}
	plan->state = RailPlanState::Building;
	ResetCursor(*plan);
	plan->UpdateState();
	InvalidateRailPlansWindow();
}

/** Pause a building plan; commands already sent still finish. */
void PauseRailPlan(uint32_t id)
{
	RailPlan *plan = GetRailPlan(id);
	if (plan == nullptr) return;
	if (plan->state == RailPlanState::Building || plan->state == RailPlanState::WaitingForMoney) plan->state = RailPlanState::Paused;
	InvalidateRailPlansWindow();
}

/** Resume a paused plan: the pieces chosen before go on. */
void ResumeRailPlan(uint32_t id)
{
	RailPlan *plan = GetRailPlan(id);
	if (plan == nullptr || plan->state != RailPlanState::Paused) return;
	plan->state = RailPlanState::Building;
	ResetCursor(*plan);
	plan->UpdateState();
	InvalidateRailPlansWindow();
}

/** Try the failed pieces of a plan again. */
void RetryRailPlan(uint32_t id)
{
	RailPlan *plan = GetRailPlan(id);
	if (plan == nullptr) return;
	bool any = false;
	for (RailPlanPiece &pp : plan->pieces) {
		if (pp.state != RailPlanPieceState::Failed) continue;
		pp.state = RailPlanPieceState::Pending;
		pp.wanted = true;
		pp.error = INVALID_STRING_ID;
		pp.error_text = {};
		MarkPieceDirty(pp);
		any = true;
	}
	if (!any) return;
	plan->state = RailPlanState::Building;
	ResetCursor(*plan);
	InvalidateRailPlansWindow();
}

/**
 * Build the pieces of all plans that lie in a rectangle of the map, and nothing else of them for now.
 * @param corner1 One corner of the rectangle.
 * @param corner2 The opposite corner.
 * @return Number of pieces that are to be built.
 */
uint BuildRailPlanArea(TileIndex corner1, TileIndex corner2)
{
	const TileArea area(corner1, corner2);
	uint count = 0;
	for (auto &plan : _rail_plans) {
		bool any = false;
		for (RailPlanPiece &pp : plan->pieces) {
			if (pp.state != RailPlanPieceState::Pending) continue;
			bool inside = area.Contains(pp.tile);
			if (pp.piece.kind == RailPieceKind::Bridge || pp.piece.kind == RailPieceKind::Tunnel) inside = inside || area.Contains(OtherEndTile(pp));
			if (!inside) continue;
			pp.wanted = true;
			any = true;
			count++;
		}
		if (any) {
			plan->state = RailPlanState::Building;
			ResetCursor(*plan);
		}
	}
	InvalidateRailPlansWindow();
	return count;
}

/* Paste tool preview. */

/**
 * Set the layout the paste tool shows at the cursor.
 * @param layout The layout, already rotated; nullptr when the tool closes.
 */
void SetRailPastePreview(const RailLayout *layout)
{
	_rail_paste_preview.active = layout != nullptr;
	_rail_paste_preview.cells.clear();
	if (layout != nullptr) {
		_rail_paste_preview.w = layout->w;
		_rail_paste_preview.h = layout->h;
		_rail_paste_preview.cells.resize(static_cast<size_t>(layout->w) * layout->h);
		auto add = [&](int x, int y, RailPlanTileMark mark) {
			if (x < 0 || y < 0 || x >= layout->w || y >= layout->h) return;
			_rail_paste_preview.cells[static_cast<size_t>(y) * layout->w + x].push_back(mark);
		};
		for (const RailLayoutPiece &p : layout->pieces) {
			switch (p.kind) {
				case RailPieceKind::Track:
					add(p.x, p.y, {p.kind, p.track, false, RailPlanMarkColour::Preview});
					break;
				case RailPieceKind::Depot:
					add(p.x, p.y, {p.kind, p.track, true, RailPlanMarkColour::Preview});
					break;
				case RailPieceKind::Signal:
					break;
				case RailPieceKind::Bridge:
				case RailPieceKind::Tunnel: {
					const TileIndexDiffC d = TileIndexDiffCByDiagDir(p.dir);
					for (uint n = 0; n <= p.length; n++) {
						const bool end = n == 0 || n == p.length;
						if (!end && p.kind == RailPieceKind::Tunnel) continue;
						add(p.x + d.x * n, p.y + d.y * n, {p.kind, DiagDirToDiagTrack(p.dir), end, RailPlanMarkColour::Preview});
					}
					break;
				}
			}
		}
	}
	MarkWholeScreenDirty();
}

/* Overlay. */

bool RailPlanOverlayActive()
{
	return _rail_paste_preview.active || !_rail_plans.empty();
}

/**
 * Get the marks the overlay draws on a tile.
 * @param tile The tile.
 * @param preview_origin North corner of the paste tool preview, or INVALID_TILE.
 * @param[out] marks The marks.
 */
void GetRailPlanTileMarks(TileIndex tile, TileIndex preview_origin, std::vector<RailPlanTileMark> &marks)
{
	marks.clear();
	auto it = _rail_plan_overlay.find(tile.base());
	if (it != _rail_plan_overlay.end()) {
		for (const RailPlanOverlayEntry &e : it->second) {
			const RailPlanPiece &pp = e.plan->pieces[e.piece];
			RailPlanMarkColour colour;
			switch (pp.state) {
				case RailPlanPieceState::Pending: colour = RailPlanMarkColour::Pending; break;
				case RailPlanPieceState::InFlight: colour = RailPlanMarkColour::InFlight; break;
				case RailPlanPieceState::Failed: colour = RailPlanMarkColour::Failed; break;
				default: continue;
			}
			/* Signals only show when they failed: the track they sit on shows them otherwise. */
			if (pp.piece.kind == RailPieceKind::Signal && colour != RailPlanMarkColour::Failed) continue;
			marks.push_back({pp.piece.kind, e.track, e.whole_tile, colour});
		}
	}
	if (_rail_paste_preview.active && preview_origin != INVALID_TILE) {
		const uint x = TileX(tile) - TileX(preview_origin);
		const uint y = TileY(tile) - TileY(preview_origin);
		if (x < _rail_paste_preview.w && y < _rail_paste_preview.h) {
			for (const RailPlanTileMark &m : _rail_paste_preview.cells[static_cast<size_t>(y) * _rail_paste_preview.w + x]) marks.push_back(m);
		}
	}
}

/* Queue. */

uint RailPlanCommandsInFlight()
{
	return static_cast<uint>(_rail_plan_in_flight.size());
}

static std::vector<uint8_t> SerialisePayload(const CommandPayloadBase &payload)
{
	std::vector<uint8_t> buffer;
	BufferSerialisationRef serialiser(buffer, SHRT_MAX);
	payload.Serialise(serialiser);
	return buffer;
}

static void SetPieceResult(RailPlan &plan, uint32_t index, const CommandCost &res)
{
	RailPlanPiece &pp = plan.pieces[index];
	if (res.Succeeded()) {
		pp.state = RailPlanPieceState::Done;
		pp.error = INVALID_STRING_ID;
	} else if (res.GetErrorMessage() == STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY) {
		/* Not a failure of the piece: wait for the money and send it again. */
		pp.state = RailPlanPieceState::Pending;
		if (plan.state == RailPlanState::Building) plan.state = RailPlanState::WaitingForMoney;
		ResetCursor(plan);
	} else {
		FailPiece(pp, res);
	}
	MarkPieceDirty(pp);
	plan.UpdateState();
	InvalidateRailPlansWindow();
}

/**
 * Called for every command of the local company that was executed, also the ones of other origins.
 * Finds the command of a plan it belongs to, if any, and takes its result.
 */
void RailPlansOnCommandExecuted(Commands cmd, TileIndex tile, const CommandPayloadBase &payload, const CommandCost &res)
{
	if (_rail_plan_in_flight.empty()) return;
	std::optional<std::vector<uint8_t>> data;
	for (auto it = _rail_plan_in_flight.begin(); it != _rail_plan_in_flight.end(); ++it) {
		if (it->cmd != cmd || it->tile != tile) continue;
		if (!data.has_value()) data = SerialisePayload(payload);
		if (it->payload != *data) continue;

		const RailPlanInFlight entry = std::move(*it);
		_rail_plan_in_flight.erase(it);
		RailPlan *plan = GetRailPlan(entry.plan);
		if (plan == nullptr || entry.piece >= plan->pieces.size()) return;
		if (plan->pieces[entry.piece].state != RailPlanPieceState::InFlight) return;
		SetPieceResult(*plan, entry.piece, res);
		return;
	}
}

/** Result of trying to send the next piece of a plan. */
enum class SendResult : uint8_t {
	Sent,    ///< A command was sent.
	Blocked, ///< The plan waits: for earlier pieces or for money.
	Nothing, ///< The plan has nothing to send.
};

static SendResult TrySendNextPiece(RailPlan &plan)
{
	size_t &cursor = _rail_plan_cursor[plan.id];
	/* Do not resolve too many pieces without commands in one go. */
	uint budget = 256;
	for (; cursor < plan.pieces.size(); cursor++) {
		RailPlanPiece &pp = plan.pieces[cursor];
		if (pp.state != RailPlanPieceState::Pending || !pp.wanted) continue;
		if (budget-- == 0) return SendResult::Blocked;

		/* Pieces wait until all pieces of an earlier kind have their result: signals need their track. */
		for (const RailPlanInFlight &f : _rail_plan_in_flight) {
			if (f.plan == plan.id && plan.pieces[f.piece].piece.kind < pp.piece.kind) return SendResult::Blocked;
		}

		const RailType rt = ResolveRailType(pp.piece);
		if (rt == INVALID_RAILTYPE && pp.piece.kind != RailPieceKind::Signal) {
			FailPiece(pp, CommandCost(STR_RAIL_PLAN_ERROR_RAILTYPE));
			continue;
		}
		if (PieceExists(pp, rt)) {
			pp.state = RailPlanPieceState::Done;
			MarkPieceDirty(pp);
			continue;
		}
		const CommandCost test = TestPiece(pp, rt);
		if (test.Failed()) {
			FailPiece(pp, test);
			continue;
		}
		pp.estimate = test.GetCost();

		Money available = GetAvailableMoney(_local_company);
		if (available != Money(INT64_MAX)) {
			available -= static_cast<Money>(_settings_client.gui.rail_plan_money_reserve);
			for (const RailPlanInFlight &f : _rail_plan_in_flight) available -= f.cost;
			if (test.GetCost() > 0 && test.GetCost() > available) {
				plan.state = RailPlanState::WaitingForMoney;
				return SendResult::Blocked;
			}
		}

		const uint32_t serial = _rail_plan_next_serial++;
		const uint32_t index = static_cast<uint32_t>(cursor);
		pp.state = RailPlanPieceState::InFlight;
		MarkPieceDirty(pp);
		cursor++;
		const bool posted = VisitPieceCommand(pp, rt, [&](auto cmd_c, TileIndex tile, const auto &payload) -> bool {
			constexpr Commands Tcmd = decltype(cmd_c)::value;
			_rail_plan_in_flight.push_back({serial, plan.id, index, Tcmd, tile, SerialisePayload(payload), _state_ticks, test.GetCost()});
			_rail_plan_max_in_flight = std::max<uint>(_rail_plan_max_in_flight, static_cast<uint>(_rail_plan_in_flight.size()));
			Backup<CompanyID> cur_company(_current_company, _local_company, FILE_LINE);
			const bool ok = DoCommandP<Tcmd>(tile, payload, static_cast<StringID>(0), CommandCallback::None, 0, DCIF_NO_ESTIMATE);
			cur_company.Restore();
			return ok;
		});
		_rail_plan_commands_sent++;

		/* In single player the result came already; in multiplayer a failure of the local test means nothing was sent. */
		auto it = std::find_if(_rail_plan_in_flight.begin(), _rail_plan_in_flight.end(), [serial](const RailPlanInFlight &f) { return f.serial == serial; });
		if (it != _rail_plan_in_flight.end() && (!posted || !_networking)) {
			_rail_plan_in_flight.erase(it);
			RailPlan *still = GetRailPlan(plan.id);
			if (still != nullptr && still->pieces[index].state == RailPlanPieceState::InFlight) {
				SetPieceResult(*still, index, CommandCost(STR_RAIL_PLAN_ERROR_NOT_SENT));
			}
		}
		return SendResult::Sent;
	}
	plan.UpdateState();
	return SendResult::Nothing;
}

/** Handle commands of plans that got no answer for too long: what is on the map tells whether they were built. */
static void CheckInFlightTimeouts()
{
	for (auto it = _rail_plan_in_flight.begin(); it != _rail_plan_in_flight.end();) {
		const bool backwards = _state_ticks < it->sent;
		if (!backwards && (_state_ticks - it->sent).base() < static_cast<int64_t>(RAIL_PLAN_COMMAND_TIMEOUT_TICKS)) {
			++it;
			continue;
		}
		const RailPlanInFlight entry = std::move(*it);
		it = _rail_plan_in_flight.erase(it);
		RailPlan *plan = GetRailPlan(entry.plan);
		if (plan == nullptr || entry.piece >= plan->pieces.size()) continue;
		RailPlanPiece &pp = plan->pieces[entry.piece];
		if (pp.state != RailPlanPieceState::InFlight) continue;
		const RailType rt = ResolveRailType(pp.piece);
		SetPieceResult(*plan, entry.piece, PieceExists(pp, rt) ? CommandCost() : CommandCost(STR_RAIL_PLAN_ERROR_NO_ANSWER));
	}
}

/**
 * Run the queue of the plans; called once per run of the game loop.
 * Sends at most one command per game tick in multiplayer and only while fewer than RAIL_PLAN_MAX_IN_FLIGHT_NETWORK
 * commands wait for their result; in single player up to RAIL_PLAN_MAX_PER_TICK_LOCAL commands per tick.
 */
void RailPlansOnGameLoop()
{
	static uint32_t last_game_id = 0;
	static CompanyID last_company = CompanyID::Invalid();
	static StateTicks last_tick{};

	if (_game_mode != GameMode::Normal) {
		if (!_rail_plan_in_flight.empty()) DropInFlight(0);
		return;
	}

	/* Plans belong to one game: a different game drops them. */
	const uint32_t game_id = CurrentRailPresetGameId();
	if (game_id != last_game_id) {
		if (!_rail_plans.empty()) ClearRailPlans();
		last_game_id = game_id;
	}

	/* Another company: the plans stop, as they would build for it. */
	if (_local_company != last_company) {
		DropInFlight(0);
		for (auto &plan : _rail_plans) {
			if (plan->state == RailPlanState::Building || plan->state == RailPlanState::WaitingForMoney) plan->state = RailPlanState::Paused;
		}
		last_company = _local_company;
		InvalidateRailPlansWindow();
	}

	if (_state_ticks == last_tick) return;
	last_tick = _state_ticks;

	CheckInFlightTimeouts();
	if (_rail_plans.empty() || _pause_mode.Any() || !Company::IsValidID(_local_company)) return;

	/* Plans waiting for money try again now and then. */
	if ((_state_ticks.base() % RAIL_PLAN_MONEY_RETRY_TICKS) == 0) {
		for (auto &plan : _rail_plans) {
			if (plan->state == RailPlanState::WaitingForMoney) {
				plan->state = RailPlanState::Building;
				ResetCursor(*plan);
				InvalidateRailPlansWindow();
			}
		}
	}

	uint budget = _networking ? 1 : RAIL_PLAN_MAX_PER_TICK_LOCAL;
	uint sent = 0;
	bool progress = true;
	while (budget > 0 && progress) {
		progress = false;
		const size_t count = _rail_plans.size();
		for (size_t n = 0; n < count && budget > 0; n++) {
			if (_networking && (_rail_plan_in_flight.size() >= RAIL_PLAN_MAX_IN_FLIGHT_NETWORK || _network_client_commands_sent > 0)) {
				budget = 0;
				break;
			}
			if (_rail_plans.empty()) break;
			_rail_plan_round_robin %= _rail_plans.size();
			RailPlan &plan = *_rail_plans[_rail_plan_round_robin];
			_rail_plan_round_robin++;
			if (plan.state != RailPlanState::Building) continue;
			const RailPlanState before = plan.state;
			if (TrySendNextPiece(plan) == SendResult::Sent) {
				budget--;
				sent++;
				progress = true;
			}
			if (plan.state != before) InvalidateRailPlansWindow();
		}
	}
	_rail_plan_max_sent_per_tick = std::max(_rail_plan_max_sent_per_tick, sent);
	if (sent > 0) InvalidateRailPlansWindow();
}

/* Debug bridge watches for the harness tests. */

static std::string DumpRailPlans()
{
	format_buffer buf;
	for (const auto &plan : _rail_plans) {
		buf.format("{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{};", plan->id, to_underlying(plan->state), plan->pieces.size(),
				plan->CountState(RailPlanPieceState::Done), plan->CountState(RailPlanPieceState::Failed),
				plan->CountState(RailPlanPieceState::Pending), plan->CountState(RailPlanPieceState::InFlight),
				plan->origin.base(), plan->w, plan->h, plan->RemainingCost());
	}
	return buf.to_string();
}

static std::string DumpRailPlanFailures()
{
	format_buffer buf;
	for (const auto &plan : _rail_plans) {
		for (const RailPlanPiece &pp : plan->pieces) {
			if (pp.state == RailPlanPieceState::Failed) buf.format("{}:{}:{}:{};", plan->id, to_underlying(pp.piece.kind), pp.tile.base(), pp.error.base());
		}
	}
	return buf.to_string();
}

DEBUG_BRIDGE_WATCH("rail_plan.plans", DumpRailPlans());
DEBUG_BRIDGE_WATCH("rail_plan.failures", DumpRailPlanFailures());
DEBUG_BRIDGE_WATCH("rail_plan.in_flight", _rail_plan_in_flight.size());
DEBUG_BRIDGE_WATCH("rail_plan.sent", _rail_plan_commands_sent);
DEBUG_BRIDGE_WATCH("rail_plan.max_in_flight", _rail_plan_max_in_flight);
DEBUG_BRIDGE_WATCH("rail_plan.max_sent_per_tick", _rail_plan_max_sent_per_tick);
DEBUG_BRIDGE_WATCH("rail_plan.preview", _rail_paste_preview.active ? fmt::format("{}x{}", _rail_paste_preview.w, _rail_paste_preview.h) : std::string{});
