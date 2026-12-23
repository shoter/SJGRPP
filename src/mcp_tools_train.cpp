/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_train.cpp Tools of the MCP server about signals, routing restrictions and why trains wait. */

#include "stdafx.h"
#include "mcp_tools_internal.h"
#include "company_func.h"
#include "station_type.h"
#include "pbs.h"
#include "rail_map.h"
#include "settings_type.h"
#include "signal_func.h"
#include "station_base.h"
#include "strings_func.h"
#include "tracerestrict.h"
#include "train.h"
#include "tunnelbridge_map.h"
#include "vehicle_base.h"
#include "vehicle_func.h"
#include "pathfinder/follow_track.hpp"

#include "table/strings.h"

#include <set>

#include "safeguards.h"

extern TileIndex VehiclePosTraceRestrictPreviousSignalCallback(const Train *v, const void *, TraceRestrictPBSEntrySignalAuxField mode);

static constexpr std::string_view TRACK_NAMES[] = {"x", "y", "upper", "lower", "left", "right"};
static_assert(lengthof(TRACK_NAMES) == TRACK_END);

static constexpr std::string_view SIGNAL_TYPES[] = {"block", "entry presignal", "exit presignal", "combo presignal", "path", "one-way path", "programmable presignal", "no entry"};
static_assert(lengthof(SIGNAL_TYPES) == to_underlying(SignalType::End));

static constexpr size_t MAX_TILES_AHEAD = 1000; ///< Number of tiles which are looked at to find what is in the way of a train.

static std::string_view SignalColour(SignalState state)
{
	return state == SignalState::Green ? "green" : "red";
}

static std::string TraceRestrictSlotName(const TraceRestrictSlot *slot)
{
	return McpCleanText(slot->name);
}

/** Describe a slot and the vehicles in it. */
static McpJson SlotToJson(const TraceRestrictSlot *slot)
{
	McpJson json = {
		{"id", slot->index.base()},
		{"name", TraceRestrictSlotName(slot)},
		{"company", McpOwner(slot->owner)},
		{"vehicle_type", McpVehicleTypeName(slot->vehicle_type)},
		{"for_all_companies", slot->flags.Test(TraceRestrictSlot::Flag::Public)},
		{"occupied", slot->occupants.size()},
		{"room_for", slot->max_occupancy},
	};
	if (const TraceRestrictSlotGroup *group = TraceRestrictSlotGroup::GetIfValid(slot->parent_group); group != nullptr) {
		json["slot_group"] = McpCleanText(group->name);
		json["slot_group_id"] = group->index.base();
	}
	McpJson vehicles = McpJson::array();
	for (VehicleID id : slot->occupants) {
		if (const Vehicle *v = Vehicle::GetIfValid(id); v != nullptr) vehicles.push_back({{"id", id.base()}, {"name", McpCleanText(GetString(STR_VEHICLE_NAME, v->index))}, {"status", McpVehicleStatus(v)}});
	}
	json["vehicles"] = std::move(vehicles);
	return json;
}

/** Add the slots and counters which a program uses. */
static void AddSlotsAndCounters(McpJson &json, const TraceRestrictProgram &prog)
{
	std::set<TraceRestrictSlotID> slots;
	std::set<TraceRestrictCounterID> counters;
	for (auto iter : prog.IterateInstructions()) {
		const TraceRestrictInstructionItem item = iter.Instruction();
		switch (item.GetType()) {
			case TRIT_SLOT:
			case TRIT_COND_TRAIN_IN_SLOT:
			case TRIT_COND_SLOT_OCCUPANCY:
				slots.insert(item.GetValueAsSlot());
				break;
			case TRIT_COUNTER:
			case TRIT_COND_COUNTER_VALUE:
				counters.insert(item.GetValueAsCounter());
				break;
			default:
				break;
		}
	}
	for (TraceRestrictSlotID id : slots) {
		if (const TraceRestrictSlot *slot = TraceRestrictSlot::GetIfValid(id); slot != nullptr) json["slots"].push_back(SlotToJson(slot));
	}
	for (TraceRestrictCounterID id : counters) {
		if (const TraceRestrictCounter *counter = TraceRestrictCounter::GetIfValid(id); counter != nullptr) json["counters"].push_back({{"id", id.base()}, {"name", McpCleanText(counter->name)}, {"value", counter->value}});
	}
}

static McpJson ProgramToJson(const TraceRestrictProgram &prog, Owner owner)
{
	McpJson json = {{"program", McpJson::array()}};
	for (const std::string &line : GetTraceRestrictProgramText(prog, owner)) {
		/* Keep the spaces at the begin. */
		const size_t indent = std::min(line.find_first_not_of(' '), line.size());
		json["program"].push_back(std::string(indent, ' ') + McpCleanText(line.substr(indent)));
	}
	AddSlotsAndCounters(json, prog);
	return json;
}

/** Describe the signals on a tile with rails, for each track. */
McpJson McpSignals(TileIndex tile)
{
	McpJson list = McpJson::array();
	for (Track track = TRACK_BEGIN; track < TRACK_END; track++) {
		if (!HasTrack(tile, track) || !HasSignalOnTrack(tile, track)) continue;
		McpJson json = {
			{"track", TRACK_NAMES[track]},
			{"type", SIGNAL_TYPES[to_underlying(GetSignalType(tile, track))]},
			{"semaphore", GetSignalVariant(tile, track) == SignalVariant::Semaphore},
		};
		McpJson lights = McpJson::object();
		static constexpr std::string_view SIDES[] = {"north-east", "south-east", "south-west", "north-west"};
		for (Trackdir td : {TrackToTrackdir(track), ReverseTrackdir(TrackToTrackdir(track))}) {
			if (HasSignalOnTrackdir(tile, td)) lights[std::string(SIDES[to_underlying(TrackdirToExitdir(td))])] = SignalColour(GetSignalStateByTrackdir(tile, td));
		}
		json["for_trains_leaving_to"] = std::move(lights);
		if (const TraceRestrictProgram *prog = GetExistingTraceRestrictProgram(tile, track); prog != nullptr && !prog->items.empty()) json["routing_restriction"] = ProgramToJson(*prog, GetTileOwner(tile));
		list.push_back(std::move(json));
	}
	return list;
}

/** Looks along the tracks in front of a train for signals and for other trains. */
class TrackAhead {
	/** A piece of track which is reached. */
	struct Node {
		TileIndex tile;
		Trackdir trackdir;
		uint distance;     ///< Tiles from the end of the reserved path.
		uint signals;      ///< Signals for the train up to here.
	};

	const Train *train;
	std::set<std::pair<TileIndex, Trackdir>> seen;
	std::set<VehicleID> trains;

	void AddTrain(const Train *t, const Node &node, bool reserved)
	{
		t = t->First();
		if (t == this->train || !this->trains.insert(t->index).second) return;
		McpJson json = {
			{"id", t->index.base()}, {"name", McpCleanText(GetString(STR_VEHICLE_NAME, t->index))}, {"company", McpOwner(t->owner)}, {"status", McpVehicleStatus(t)},
			{"how", reserved ? "has reserved the track" : "is on the track"}, {"tiles_ahead", node.distance}, {"behind_signals", node.signals},
		};
		McpSetTile(json, node.tile);
		this->in_the_way.push_back(std::move(json));
	}

	/** Tell what a routing restriction means for the train. */
	McpJson RestrictionToJson(const TraceRestrictProgram &prog, const Node &node) const
	{
		McpJson json = ProgramToJson(prog, GetTileOwner(node.tile));
		/* Without permitted slot operations this changes nothing. */
		TraceRestrictProgramResult out;
		prog.Execute(this->train, TraceRestrictProgramInput(node.tile, node.trackdir, &VehiclePosTraceRestrictPreviousSignalCallback, nullptr), out);
		McpJson effects = McpJson::array();
		if (out.flags & TRPRF_DENY) effects.push_back("the train may not go this way");
		if (out.flags & TRPRF_WAIT_AT_PBS) effects.push_back("the train has to wait at this signal");
		if (out.flags & TRPRF_REVERSE_AT) effects.push_back("the train turns around at this signal");
		if (out.flags & TRPRF_RESERVE_THROUGH) effects.push_back("a path may not end at this signal");
		if (!(prog.actions_used_flags & TRPAUF_PBS_RES_END_SIMULATE) && !IsWaitingPositionFreeTraceRestrictExecute(&prog, this->train, node.tile, node.trackdir)) effects.push_back("no path may end at this signal now");
		if (out.penalty != 0) effects.push_back(fmt::format("the way costs {} more for the pathfinder", out.penalty));
		/* Whether it could enter a slot is not part of the result, as that would need permission to enter it. */
		for (auto iter : prog.IterateInstructions()) {
			const TraceRestrictInstructionItem item = iter.Instruction();
			if (item.GetType() != TRIT_SLOT || (item.GetCombinedAuxCondOpField() != TRSCOF_ACQUIRE_WAIT && item.GetCombinedAuxCondOpField() != TRSCOF_PBS_RES_END_ACQ_WAIT)) continue;
			const TraceRestrictSlot *slot = TraceRestrictSlot::GetIfValid(item.GetValueAsSlot());
			if (slot == nullptr || slot->IsOccupant(this->train->index) || slot->occupants.size() < slot->max_occupancy) continue;
			effects.push_back(fmt::format("if the program gets to this line, the train has to wait because the slot '{}' is full", TraceRestrictSlotName(slot)));
		}
		json["effect_on_this_train"] = std::move(effects);
		return json;
	}

	/** Add the signal for the train on a track, if there is one. */
	bool AddSignal(const Node &node)
	{
		const Track track = TrackdirToTrack(node.trackdir);
		McpJson json = {{"tiles_ahead", node.distance}, {"after_signals", node.signals}};
		McpSetTile(json, node.tile);
		json["track"] = TRACK_NAMES[track];
		if (IsTileType(node.tile, TileType::Railway) && HasSignals(node.tile) && HasSignalOnTrackdir(node.tile, node.trackdir)) {
			json["type"] = SIGNAL_TYPES[to_underlying(GetSignalType(node.tile, track))];
			json["light"] = SignalColour(GetSignalStateByTrackdir(node.tile, node.trackdir));
		} else if (IsTunnelBridgeSignalSimulationEntranceTile(node.tile) && TrackdirEntersTunnelBridge(node.tile, node.trackdir)) {
			json["type"] = "signal of a tunnel or bridge";
			json["light"] = SignalColour(GetTunnelBridgeEntranceSignalState(node.tile));
		} else {
			return false;
		}
		if (const TraceRestrictProgram *prog = GetExistingTraceRestrictProgram(node.tile, track); prog != nullptr && !prog->items.empty()) json["routing_restriction"] = this->RestrictionToJson(*prog, node);
		this->signals.push_back(std::move(json));
		return true;
	}

public:
	McpJson signals = McpJson::array();    ///< The signals which were found.
	McpJson in_the_way = McpJson::array(); ///< The trains which were found.
	bool complete = true;                  ///< Whether all tracks up to the second signal were looked at.

	TrackAhead(const Train *train) : train(train) {}

	/** Look along all ways from the end of the path of the train, up to the second signal. */
	void Search(TileIndex tile, Trackdir trackdir)
	{
		std::vector<Node> nodes{{tile, trackdir, 0, 0}};
		this->seen.emplace(tile, trackdir);
		for (size_t i = 0; i < nodes.size(); i++) {
			if (i >= MAX_TILES_AHEAD) {
				this->complete = false;
				return;
			}
			const Node node = nodes[i];
			CFollowTrackRail ft(this->train, this->train->GetIndirectCompatibleRailTypes());
			if (!ft.Follow(node.tile, node.trackdir)) continue;
			ft.new_td_bits &= DiagdirReachesTrackdirs(ft.exitdir);
			if (ft.tiles_skipped == 0 && Rail90DegTurnDisallowedTilesFromTrackdir(ft.old_tile, ft.new_tile, ft.old_td, _settings_game.pf.forbid_90_deg)) ft.new_td_bits &= ~TrackdirCrossesTrackdirs(node.trackdir);

			for (TrackdirBits bits = ft.new_td_bits; bits != TRACKDIR_BIT_NONE; bits = KillFirstBit(bits)) {
				Node next{ft.new_tile, FindFirstTrackdir(bits), node.distance + 1 + ft.tiles_skipped, node.signals};
				if (!this->seen.emplace(next.tile, next.trackdir).second) continue;
				/* The back of a one-way signal. */
				if (HasOnewaySignalBlockingTrackdir(next.tile, next.trackdir)) continue;

				if (this->AddSignal(next)) {
					next.signals++;
					/* The train only needs the track up to the second signal. */
					if (next.signals >= 2) continue;
				}
				this->LookForTrains(next);
				nodes.push_back(next);
			}
		}
	}

private:
	void LookForTrains(const Node &node)
	{
		const TrackBits wanted = TrackToTrackBits(TrackdirToTrack(node.trackdir));
		for (const Train *t : VehiclesOnTile<VehicleType::Train>(node.tile)) {
			if (t->IsVirtual() || t->track == TRACK_BIT_DEPOT) continue;
			if ((t->track & TRACK_BIT_WORMHOLE) || TracksOverlap((t->track & TRACK_BIT_MASK) | wanted) || (t->track & wanted)) this->AddTrain(t, node, false);
		}
		for (TrackBits reserved = GetReservedTrackbits(node.tile); reserved != TRACK_BIT_NONE; reserved = KillFirstBit(reserved)) {
			const Track track = FindFirstTrack(reserved);
			const TrackBits bit = TrackToTrackBits(track);
			if (bit != wanted && !TracksOverlap(bit | wanted)) continue;
			if (const Train *t = GetTrainForReservation(node.tile, track); t != nullptr) this->AddTrain(t, node, true);
		}
	}
};

static McpToolResult ExplainTrain(const McpArgs &args)
{
	const Train *t = Train::GetIfValid(VehicleID(static_cast<uint32_t>(args.Int("id", 0))));
	if (t == nullptr) throw McpToolError{fmt::format("There is no train with id {}, use list_vehicles", args.Int("id", 0))};
	t = t->First();
	if (!t->IsPrimaryVehicle() || t->IsVirtual()) throw McpToolError{"This is a wagon without an engine"};

	const Train *front = t->GetMovingFront();
	const std::string_view status = McpVehicleStatus(t);
	McpJson json = {{"id", t->index.base()}, {"name", McpCleanText(GetString(STR_VEHICLE_NAME, t->index))}, {"status", status}, {"speed", McpSpeed(t->GetDisplaySpeed(), t->type)}};
	McpSetTile(json, front->tile);
	if (t->flags.Test(VehicleRailFlag::Stuck)) json["waits_for_ticks"] = t->wait_counter;

	McpJson slots = McpJson::array();
	std::vector<TraceRestrictSlotID> in_slots;
	TraceRestrictGetVehicleSlots(t->index, in_slots);
	for (TraceRestrictSlotID id : in_slots) {
		if (const TraceRestrictSlot *slot = TraceRestrictSlot::GetIfValid(id); slot != nullptr) slots.push_back({{"id", id.base()}, {"name", TraceRestrictSlotName(slot)}});
	}
	if (!slots.empty()) json["is_in_slots"] = std::move(slots);

	if (t->vehstatus.Test(VehState::Crashed) || t->IsOverseas()) return json;

	/* From the depot the way begins at its exit, so there is nothing to follow yet. */
	TileIndex tile = front->tile;
	Trackdir trackdir = front->GetVehicleTrackdir();
	if (!IsRailDepotTile(tile)) {
		const PBSTileInfo end = FollowTrainReservation(t, nullptr, FollowTrainReservationFlag::OkayUnused);
		if (end.tile != INVALID_TILE && end.trackdir != INVALID_TRACKDIR) {
			tile = end.tile;
			trackdir = end.trackdir;
		}
	}
	McpJson end;
	McpSetTile(end, tile);
	json["its_path_ends_at"] = std::move(end);

	TrackAhead ahead(t);
	ahead.Search(tile, trackdir);
	json["signals_ahead"] = std::move(ahead.signals);
	json["trains_ahead"] = std::move(ahead.in_the_way);
	if (!ahead.complete) json["only_nearest_tiles_searched"] = MAX_TILES_AHEAD;
	json["note"] = "signals_ahead and trains_ahead are what is on all tracks the train can reach from the end of its path, up to the second signal; the train may need only some of these tracks. A path signal stays red until a train reserves a path through it.";
	return json;
}

static McpToolResult ListSlots(const McpArgs &args)
{
	const std::optional<CompanyID> company = McpCompanyArg(args);
	std::vector<const TraceRestrictSlot *> slots;
	for (const TraceRestrictSlot *slot : TraceRestrictSlot::Iterate()) {
		if (company.has_value() && slot->owner != *company) continue;
		if (args.Bool("full", false) && slot->occupants.size() < slot->max_occupancy) continue;
		if (!McpNameMatches(args, TraceRestrictSlotName(slot))) continue;
		slots.push_back(slot);
	}
	return McpPage(args, "slots", slots, 50, SlotToJson);
}

static McpToolResult ListCounters(const McpArgs &args)
{
	const std::optional<CompanyID> company = McpCompanyArg(args);
	std::vector<const TraceRestrictCounter *> counters;
	for (const TraceRestrictCounter *counter : TraceRestrictCounter::Iterate()) {
		if (company.has_value() && counter->owner != *company) continue;
		if (!McpNameMatches(args, McpCleanText(counter->name))) continue;
		counters.push_back(counter);
	}
	return McpPage(args, "counters", counters, 50, [](const TraceRestrictCounter *counter) {
		return McpJson{{"id", counter->index.base()}, {"name", McpCleanText(counter->name)}, {"company", McpOwner(counter->owner)}, {"for_all_companies", counter->flags.Test(TraceRestrictCounter::Flag::Public)}, {"value", counter->value}};
	});
}

void McpAddTrainTools(std::vector<McpToolDef> &tools)
{
	tools.push_back({"explain_train", "Why a train waits",
			"Find out why a train waits: where its reserved path ends, the signals in front of it with their routing restrictions and what these mean for this train, the slots and counters they use, and the trains which are on or have reserved the tracks ahead.",
			{McpIdParam("Id of the train, from list_vehicles")}, ExplainTrain});

	std::vector<McpParam> params{
		McpCompanyParam("Only slots of this company"),
		McpNameParam(),
		{"full", McpParamType::Boolean, "Only slots without room for another vehicle"},
	};
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_slots", "Slots", "List the slots of routing restrictions with the vehicles which occupy them.", std::move(params), ListSlots});

	params = {McpCompanyParam("Only counters of this company"), McpNameParam()};
	McpAddPageParams(params, 50, 200);
	tools.push_back({"list_counters", "Counters", "List the counters of routing restrictions with their values.", std::move(params), ListCounters});
}
