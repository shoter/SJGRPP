/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_timetable.cpp Tools of the MCP server for timetables and scheduled dispatch. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "core/format.hpp"
#include "date_func.h"
#include "order_base.h"
#include "schdispatch.h"
#include "strings_func.h"
#include "timetable_cmd.h"
#include "vehicle_base.h"

#include "safeguards.h"

static constexpr int64_t MAX_TIME = 10'000'000;       ///< Longest time in ticks, so that sums of them are small enough.
static constexpr int64_t MAX_START_IN = 400'000;      ///< Latest start of a timetable in ticks, which is what the game allows.
static constexpr int64_t MAX_TIMETABLE_ORDERS = 100;  ///< Largest number of orders for one call.
static constexpr int64_t MAX_DEPARTURES = 513;        ///< Largest number of departures for one call, which is what the game allows.

static constexpr McpChoice<OrderLeaveType> LEAVE_CHOICES[] = {
	{"when timetabled", OLT_NORMAL}, {"as soon as possible", OLT_LEAVE_EARLY}, {"early if any cargo is full", OLT_LEAVE_EARLY_FULL_ANY}, {"early if all cargoes are full", OLT_LEAVE_EARLY_FULL_ALL},
};

/* ---- Timetables ---- */

/** Get a vehicle which has orders. */
static const Vehicle *OrderedVehicleArg(const McpArgs &args)
{
	const Vehicle *v = McpVehicleArg(args);
	if (v->GetNumOrders() == 0) throw McpToolError{fmt::format("The vehicle {} has no orders, use add_orders first", v->index.base())};
	return v;
}

/** Warn when vehicles do not wait for departures although an order has a schedule. */
static void WarnAboutDispatch(McpJson &json, const Vehicle *v)
{
	for (VehicleOrderID i = 0; i < v->GetNumOrders(); i++) {
		if (!v->GetOrder(i)->IsScheduledDispatchOrder(false)) continue;
		if (!v->vehicle_flags.Test(VehicleFlag::ScheduledDispatch)) {
			json["note"] = "Orders have a dispatch schedule, but scheduled dispatch is off for the vehicles: turn it on with control_timetable";
			return;
		}
		if (!v->GetOrder(i)->IsWaitTimetabled()) {
			json["note"] = fmt::format("Vehicles do not wait for the departures at the order {}, because it has no wait time: set 'wait_ticks' with edit_timetable, 0 is enough", i);
			return;
		}
	}
}

/** Describe the timetable of a vehicle after it was changed. */
static void DescribeTimetable(McpJson &json, VehicleID id)
{
	const Vehicle *v = Vehicle::GetIfValid(id);
	if (v == nullptr || v->orders == nullptr) return;
	json["timetable_complete"] = v->orders->IsCompleteTimetable();
	json["duration_ticks"] = v->orders->GetTimetableDurationIncomplete();
	json["automated"] = v->vehicle_flags.Test(VehicleFlag::AutomateTimetable);
	json["keep_vehicles_apart"] = v->vehicle_flags.Test(VehicleFlag::TimetableSeparation);
	json["autofill"] = v->vehicle_flags.Test(VehicleFlag::AutofillTimetable);
	json["scheduled_dispatch"] = v->vehicle_flags.Test(VehicleFlag::ScheduledDispatch);
	json["vehicles_with_these_orders"] = v->orders->GetNumVehicles();
	WarnAboutDispatch(json, v);
}

static McpGameAction EditTimetable(const McpArgs &args)
{
	const Vehicle *v = OrderedVehicleArg(args);

	McpGameAction action;
	bool lost = false;
	size_t number = 0;
	for (const auto &item : args.List("orders")) {
		const McpArgs entry{item};
		const std::string where = fmt::format("orders[{}]", number++);
		const VehicleOrderID index = McpOrderArg(entry, "order_index", v);
		const Order *order = v->GetOrder(index);
		if (order->IsType(OT_IMPLICIT) || order->HasNoTimetableTimes()) throw McpToolError{fmt::format("{}: this kind of order has no times", where)};
		const bool jump = order->IsType(OT_CONDITIONAL);
		for (const char *name : {"travel_ticks", "wait_ticks", "max_speed", "keep_travel_time", "keep_wait_time", "leave"}) {
			if (jump && entry.Has(name)) throw McpToolError{fmt::format("{}: a conditional order only has 'jump_ticks' and 'keep_jump_time', not '{}'", where, name)};
		}
		for (const char *name : {"jump_ticks", "keep_jump_time"}) {
			if (!jump && entry.Has(name)) throw McpToolError{fmt::format("{}: only conditional orders have '{}'", where, name)};
		}

		const size_t before = action.steps.size();
		auto modify = [&](const char *name, ModifyTimetableFlags what, uint32_t value, bool clear = false) {
			action.Add<Commands::ChangeTimetable>(TileIndex{0}, false, v->index, index, what, value, clear ? ModifyTimetableCtrlFlags{ModifyTimetableCtrlFlag::ClearField} : ModifyTimetableCtrlFlags{});
			action.steps.back().what = fmt::format("{}.{}", where, name);
		};
		auto time = [&](const char *name, ModifyTimetableFlags what, const char *fixed_name, bool fixed) {
			if (!entry.Has(name)) return;
			const int64_t ticks = entry.Int(name, 0);
			modify(name, what, static_cast<uint32_t>(std::max<int64_t>(ticks, 0)), ticks < 0);
			if (ticks >= 0 && !entry.Bool(fixed_name, fixed)) lost = true;
		};
		time("travel_ticks", MTF_TRAVEL_TIME, "keep_travel_time", order->IsTravelFixed());
		time("wait_ticks", MTF_WAIT_TIME, "keep_wait_time", order->IsWaitFixed());
		/* The game keeps the time of a jump as the wait time. */
		time("jump_ticks", MTF_WAIT_TIME, "keep_jump_time", order->IsWaitFixed());
		if (entry.Has("keep_jump_time")) modify("keep_jump_time", MTF_SET_WAIT_FIXED, entry.Bool("keep_jump_time", false));
		if (entry.Has("keep_travel_time")) modify("keep_travel_time", MTF_SET_TRAVEL_FIXED, entry.Bool("keep_travel_time", false));
		if (entry.Has("keep_wait_time")) modify("keep_wait_time", MTF_SET_WAIT_FIXED, entry.Bool("keep_wait_time", false));
		if (entry.Has("max_speed")) {
			if (v->type == VehicleType::Aircraft) throw McpToolError{"Aircraft have no 'max_speed' in their timetable"};
			const uint speed = static_cast<uint>(entry.Int("max_speed", 0));
			/* A very low speed must not become 0, which is no limit. */
			modify("max_speed", MTF_TRAVEL_SPEED, speed == 0 ? UINT16_MAX : Clamp<uint>(ConvertDisplaySpeedToKmhishSpeed(speed, v->type), 1, UINT16_MAX - 1));
		}
		if (entry.Has("leave")) {
			const OrderLeaveType leave = McpChoiceArg(LEAVE_CHOICES, entry.Str("leave"));
			if (!order->IsType(OT_GOTO_STATION) && (leave == OLT_LEAVE_EARLY_FULL_ANY || leave == OLT_LEAVE_EARLY_FULL_ALL)) throw McpToolError{fmt::format("{}: only at stations a vehicle can wait for a full load", where)};
			modify("leave", MTF_SET_LEAVE_TYPE, leave);
		}
		if (action.steps.size() == before) throw McpToolError{fmt::format("{}: give at least one thing to change", where)};
	}

	action.describe = [id = v->index, lost](McpJson &json, const std::vector<CommandCost> &) {
		DescribeTimetable(json, id);
		if (const Vehicle *v = Vehicle::GetIfValid(id); lost && v != nullptr && v->vehicle_flags.Test(VehicleFlag::AutomateTimetable)) {
			json["note"] = "The timetable is automated, so the game changes times which are not kept with keep_travel_time or keep_wait_time";
		}
	};
	return action;
}

/** Check that a vehicle can use scheduled dispatch, or that its timetable can keep vehicles apart. */
static void CheckNoUnbunching(const Vehicle *v)
{
	if (v->HasUnbunchingOrder()) throw McpToolError{"The vehicle has an order to unbunch at a depot, which does not go together with scheduled dispatch or with keeping vehicles apart"};
}

static McpGameAction ControlTimetable(const McpArgs &args)
{
	const Vehicle *v = OrderedVehicleArg(args);
	const VehicleID id = v->index;
	const bool all = args.Bool("all_sharing_vehicles", false);

	const bool apart = args.Bool("keep_vehicles_apart", v->vehicle_flags.Test(VehicleFlag::TimetableSeparation));
	const bool dispatch = args.Bool("scheduled_dispatch", v->vehicle_flags.Test(VehicleFlag::ScheduledDispatch));
	if (apart && dispatch && (args.Has("keep_vehicles_apart") || args.Has("scheduled_dispatch"))) throw McpToolError{"'keep_vehicles_apart' and 'scheduled_dispatch' cannot both be on: turn the other one off in the same call"};
	if (args.Bool("keep_vehicles_apart", false) || args.Bool("scheduled_dispatch", false)) CheckNoUnbunching(v);
	const bool automate = args.Bool("automate", v->vehicle_flags.Test(VehicleFlag::AutomateTimetable));
	if (automate && args.Bool("autofill", false)) throw McpToolError{"The timetable is automated, which includes what 'autofill' does"};

	McpGameAction action;
	if (args.Bool("clear_times", false)) {
		for (ModifyTimetableFlags what : {MTF_TRAVEL_TIME, MTF_WAIT_TIME}) {
			action.Add<Commands::BulkChangeTimetable>(TileIndex{0}, false, id, what, uint32_t{0}, ModifyTimetableCtrlFlags{ModifyTimetableCtrlFlag::ClearField});
		}
	}
	if (args.Has("automate")) action.Add<Commands::AutomateTimetable>(TileIndex{0}, false, id, automate);
	if (args.Has("autofill")) action.Add<Commands::AutofillTimetable>(TileIndex{0}, false, id, args.Bool("autofill", false), false);

	/* One of these has to be turned off before the other one can be turned on, which the test for an estimate cannot know. */
	auto add_modes = [args_apart = args.Has("keep_vehicles_apart"), args_dispatch = args.Has("scheduled_dispatch"), apart, dispatch, id](McpGameAction &a, bool value) {
		if (args_apart && apart == value) a.Add<Commands::TimetableSeparation>(TileIndex{0}, false, id, value);
		if (args_dispatch && dispatch == value) a.Add<Commands::SchDispatchSetEnabled>(TileIndex{0}, false, id, value);
	};
	add_modes(action, false);
	if (args.Has("keep_vehicles_apart") && args.Has("scheduled_dispatch") && apart != dispatch) {
		action.then = [add_modes](McpGameAction &a, const std::vector<CommandCost> &) { add_modes(a, true); };
	} else {
		add_modes(action, true);
	}

	if (args.Has("start_in_ticks")) {
		action.Add<Commands::SetTimetableStart>(TileIndex{0}, false, id, all, _state_ticks + args.Int("start_in_ticks", 0));
		action.steps.back().what = "start_in_ticks";
	}
	if (args.Bool("forget_lateness", false)) {
		action.Add<Commands::SetVehicleOnTime>(TileIndex{0}, false, id, all);
		action.steps.back().what = "forget_lateness";
	}
	if (action.steps.empty()) throw McpToolError{"Give at least one thing to change"};
	action.describe = [id](McpJson &json, const std::vector<CommandCost> &) { DescribeTimetable(json, id); };
	return action;
}

/* ---- Scheduled dispatch ---- */

/** Describe a schedule after it was changed. */
static void DescribeSchedule(McpJson &json, VehicleID id, uint index)
{
	const Vehicle *v = Vehicle::GetIfValid(id);
	if (v == nullptr || v->orders == nullptr || index >= v->orders->GetScheduledDispatchScheduleCount()) return;
	const DispatchSchedule &ds = v->orders->GetDispatchScheduleByIndex(index);

	McpJson departures = McpJson::array();
	size_t too_late = 0;
	for (const DispatchSlot &slot : ds.GetScheduledDispatch()) {
		departures.push_back(slot.offset);
		if (slot.offset >= ds.GetScheduledDispatchDuration()) too_late++;
	}
	McpJson orders = McpJson::array();
	for (VehicleOrderID i = 0; i < v->GetNumOrders(); i++) {
		if (v->GetOrder(i)->GetDispatchScheduleIndex() == static_cast<int>(index)) orders.push_back(i);
	}

	McpJson schedule = {{"schedule_index", index}, {"name", McpCleanText(ds.ScheduleName())}, {"duration_ticks", ds.GetScheduledDispatchDuration()},
			{"started_ticks_ago", (_state_ticks - ds.GetScheduledDispatchStartTick()).base()}, {"departures", std::move(departures)}, {"max_delay_ticks", ds.GetScheduledDispatchDelay()},
			{"reuse_departures", ds.GetScheduledDispatchReuseSlots()}, {"used_by_order_index", orders.empty() ? McpJson(nullptr) : orders.front()}};
	if (_settings_time.time_in_minutes) {
		const TickMinutes start = _settings_time.ToTickMinutes(ds.GetScheduledDispatchStartTick());
		schedule["started_at_clock"] = fmt::format("{:02}:{:02}", start.ClockHour(), start.ClockMinute());
	}
	if (too_late != 0) schedule["departures_after_the_end"] = too_late;
	json["schedule"] = std::move(schedule);
	json["scheduled_dispatch"] = v->vehicle_flags.Test(VehicleFlag::ScheduledDispatch);
	WarnAboutDispatch(json, v);
	if (orders.empty()) json["note"] = "The schedule has no effect until an order uses it, see order_index";
}

/** What the arguments say about a schedule, whether it is a new one or not. */
struct ScheduleChange {
	std::string name;
	std::optional<StateTicks> start;
	std::vector<uint32_t> departures;            ///< Single departures.
	std::optional<uint32_t> every;               ///< Time between regular departures.
	uint32_t first = 0;                          ///< The first of the regular departures.
	uint32_t regular = 0;                        ///< Number of regular departures.
	std::optional<uint32_t> max_delay;
	std::optional<bool> reuse;
	std::optional<VehicleOrderID> order;
	bool set_wait = false;                       ///< The order needs a wait time, without which the game ignores its schedule.

	ScheduleChange(const McpArgs &args, const Vehicle *v, uint32_t duration) : name(McpNewNameArg(args, MAX_LENGTH_VEHICLE_NAME_CHARS))
	{
		if (args.Has("start_in_ticks")) this->start = _state_ticks + args.Int("start_in_ticks", 0);
		if (args.Has("departures")) {
			for (const auto &item : args.List("departures")) {
				const int64_t departure = item.get<int64_t>();
				if (departure >= duration) throw McpToolError{fmt::format("The departure {} is not before the end of the schedule, which is {} ticks long", departure, duration)};
				this->departures.push_back(static_cast<uint32_t>(departure));
			}
		}
		if (args.Has("first_departure") && !args.Has("every_ticks")) throw McpToolError{"'first_departure' needs 'every_ticks'; use 'departures' for single ones"};
		if (args.Has("every_ticks")) {
			this->every = static_cast<uint32_t>(args.Int("every_ticks", 1));
			this->first = static_cast<uint32_t>(args.Int("first_departure", 0));
			if (this->first >= duration) throw McpToolError{fmt::format("The first departure is not before the end of the schedule, which is {} ticks long", duration)};
			this->regular = (duration - 1 - this->first) / *this->every + 1;
			if (this->regular > MAX_DEPARTURES) throw McpToolError{fmt::format("These are {} departures, at most {} are possible", this->regular, MAX_DEPARTURES)};
		}
		if (args.Has("max_delay_ticks")) this->max_delay = static_cast<uint32_t>(args.Int("max_delay_ticks", 0));
		if (args.Has("reuse_departures")) this->reuse = args.Bool("reuse_departures", false);
		if (args.Has("order_index")) {
			this->order = McpOrderArg(args, "order_index", v);
			const Order *order = v->GetOrder(*this->order);
			if (!order->IsType(OT_GOTO_STATION) && !order->IsType(OT_GOTO_WAYPOINT) && !order->IsType(OT_GOTO_DEPOT)) throw McpToolError{"Only orders to stations, waypoints and depots can use a schedule"};
			if (order->IsType(OT_GOTO_STATION) && (order->GetNonStopType() & ONSF_NO_STOP_AT_DESTINATION_STATION)) throw McpToolError{"The vehicle does not stop at the station of this order, so it cannot use a schedule"};
			if (order->IsType(OT_GOTO_WAYPOINT) && v->type != VehicleType::Train) throw McpToolError{"Only trains can wait at waypoints"};
			this->set_wait = !order->IsWaitTimetabled();
		}
	}

	/** Add the commands for a schedule which exists. */
	void AddTo(McpGameAction &action, VehicleID id, uint32_t index) const
	{
		const TileIndex tile{0};
		if (!this->name.empty()) action.Add<Commands::SchDispatchRenameSchedule>(tile, false, id, index, this->name);
		if (this->max_delay.has_value()) action.Add<Commands::SchDispatchSetDelay>(tile, false, id, index, *this->max_delay);
		if (this->reuse.has_value()) action.Add<Commands::SchDispatchSetReuseSlots>(tile, false, id, index, *this->reuse);
		if (this->every.has_value()) action.Add<Commands::SchDispatchAdd>(tile, false, id, index, this->first, *this->every, this->regular - 1, uint16_t{0}, DispatchSlotRouteID{0});
		for (uint32_t departure : this->departures) action.Add<Commands::SchDispatchAdd>(tile, false, id, index, departure, uint32_t{0}, uint32_t{0}, uint16_t{0}, DispatchSlotRouteID{0});
		if (this->order.has_value()) action.Add<Commands::ChangeTimetable>(tile, false, id, *this->order, MTF_ASSIGN_SCHEDULE, index, ModifyTimetableCtrlFlags{});
		if (this->set_wait) action.Add<Commands::ChangeTimetable>(tile, false, id, *this->order, MTF_WAIT_TIME, uint32_t{0}, ModifyTimetableCtrlFlags{});
	}
};

static McpGameAction CreateSchedule(const McpArgs &args)
{
	const Vehicle *v = OrderedVehicleArg(args);
	const VehicleID id = v->index;
	const bool enable = args.Bool("enable", true) && !v->vehicle_flags.Test(VehicleFlag::ScheduledDispatch);
	if (enable) {
		if (v->vehicle_flags.Test(VehicleFlag::TimetableSeparation)) throw McpToolError{"The timetable keeps the vehicles apart, which does not go together with scheduled dispatch: turn 'keep_vehicles_apart' off with control_timetable first"};
		CheckNoUnbunching(v);
	}

	const auto [default_start, default_duration] = GetDefaultDispatchScheduleTimes();
	const uint32_t duration = static_cast<uint32_t>(args.Int("duration_ticks", default_duration));
	const ScheduleChange change(args, v, duration);

	McpGameAction action;
	action.Add<Commands::SchDispatchAddNewSchedule>(TileIndex{0}, false, id, change.start.value_or(default_start), duration);
	action.then = [change, id, enable](McpGameAction &a, const std::vector<CommandCost> &results) {
		const auto index = results.empty() ? std::nullopt : results.front().GetResultData<uint32_t>();
		if (!index.has_value()) return;
		change.AddTo(a, id, *index);
		if (enable) a.Add<Commands::SchDispatchSetEnabled>(TileIndex{0}, false, id, true);
	};
	action.describe = [id](McpJson &json, const std::vector<CommandCost> &results) {
		if (const auto index = results.front().GetResultData<uint32_t>(); index.has_value()) DescribeSchedule(json, id, *index);
	};
	return action;
}

/** Get the index of a schedule of a vehicle. */
static uint32_t ScheduleArg(const McpArgs &args, const Vehicle *v)
{
	const uint count = v->orders->GetScheduledDispatchScheduleCount();
	const int64_t index = args.Int("schedule_index", 0);
	if (index >= count) throw McpToolError{fmt::format("The vehicle has {} schedules, and the first one has the index 0", count)};
	return static_cast<uint32_t>(index);
}

static McpGameAction EditSchedule(const McpArgs &args)
{
	const Vehicle *v = OrderedVehicleArg(args);
	const VehicleID id = v->index;
	const uint32_t index = ScheduleArg(args, v);
	const DispatchSchedule &ds = v->orders->GetDispatchScheduleByIndex(index);
	const uint32_t duration = static_cast<uint32_t>(args.Int("duration_ticks", ds.GetScheduledDispatchDuration()));
	const ScheduleChange change(args, v, duration);
	const bool unassign = args.Bool("not_used_by_orders", false);
	if (unassign && change.order.has_value()) throw McpToolError{"Give either 'order_index' or 'not_used_by_orders'"};

	const TileIndex tile{0};
	McpGameAction action;
	if (args.Has("duration_ticks")) action.Add<Commands::SchDispatchSetDuration>(tile, false, id, index, duration);
	if (change.start.has_value()) action.Add<Commands::SchDispatchSetStartDate>(tile, false, id, index, *change.start);
	if (args.Bool("remove_all_departures", false)) action.Add<Commands::SchDispatchClear>(tile, false, id, index);
	if (args.Has("remove_departures")) {
		for (const auto &item : args.List("remove_departures")) {
			const uint32_t offset = static_cast<uint32_t>(item.get<int64_t>());
			if (std::ranges::find(ds.GetScheduledDispatch(), offset, &DispatchSlot::offset) == ds.GetScheduledDispatch().end()) throw McpToolError{fmt::format("The schedule has no departure at {}", offset)};
			action.Add<Commands::SchDispatchRemove>(tile, false, id, index, offset);
		}
	}
	change.AddTo(action, id, index);
	if (args.Bool("forget_last_departure", false)) action.Add<Commands::SchDispatchResetLastDispatch>(tile, false, id, index);
	if (unassign) {
		for (VehicleOrderID i = 0; i < v->GetNumOrders(); i++) {
			if (v->GetOrder(i)->GetDispatchScheduleIndex() == static_cast<int>(index)) action.Add<Commands::ChangeTimetable>(tile, false, id, i, MTF_ASSIGN_SCHEDULE, static_cast<uint32_t>(-1), ModifyTimetableCtrlFlags{});
		}
		if (action.steps.empty()) throw McpToolError{"No order uses this schedule"};
	}
	if (action.steps.empty()) throw McpToolError{"Give at least one thing to change"};
	action.describe = [id, index](McpJson &json, const std::vector<CommandCost> &) { DescribeSchedule(json, id, index); };
	return action;
}

static McpGameAction DeleteSchedule(const McpArgs &args)
{
	const Vehicle *v = OrderedVehicleArg(args);
	McpGameAction action;
	action.Add<Commands::SchDispatchRemoveSchedule>(TileIndex{0}, false, v->index, ScheduleArg(args, v));
	action.describe = [id = v->index](McpJson &json, const std::vector<CommandCost> &) {
		const Vehicle *v = Vehicle::GetIfValid(id);
		if (v == nullptr || v->orders == nullptr) return;
		json["schedules_left"] = v->orders->GetScheduledDispatchScheduleCount();
		json["scheduled_dispatch"] = v->vehicle_flags.Test(VehicleFlag::ScheduledDispatch);
	};
	return action;
}

/* ---- List of tools ---- */

void McpAddTimetableTools(std::vector<McpToolDef> &tools)
{
	const McpParam vehicle_id{"vehicle_id", McpParamType::Integer, "Id of the vehicle. The change is for all vehicles which share its orders", true};
	const McpParam schedule_index{"schedule_index", McpParamType::Integer, "Index of the schedule, 0 for the first one of the vehicle", true, {}, 0, UINT16_MAX};
	const McpParam departure{"", McpParamType::Integer, "", false, {}, 0, INT32_MAX};
	auto with_schedule = [&departure](std::vector<McpParam> params, std::string duration, std::string start) {
		params.push_back({"name", McpParamType::String, "Name of the schedule"});
		params.push_back({"duration_ticks", McpParamType::Integer, std::move(duration), false, {}, 1, INT32_MAX});
		params.push_back({"start_in_ticks", McpParamType::Integer, std::move(start), false, {}, 0, INT32_MAX});
		params.push_back({"every_ticks", McpParamType::Integer, "Add departures with this time between them, until the end of the schedule", false, {}, 1, INT32_MAX});
		params.push_back({"first_departure", McpParamType::Integer, "The first of these regular departures, in ticks from the start of the schedule, 0 by default", false, {}, 0, INT32_MAX});
		params.push_back({"departures", McpParamType::List, "Add these single departures, each in ticks from the start of the schedule", false, {}, 1, MAX_DEPARTURES, {departure}});
		params.push_back({"max_delay_ticks", McpParamType::Integer, "How late a vehicle can still take a departure, 0 by default", false, {}, 0, INT32_MAX});
		params.push_back({"reuse_departures", McpParamType::Boolean, "Whether several vehicles can take the same departure"});
		params.push_back({"order_index", McpParamType::Integer, "Index of the order at which vehicles wait for a departure, 0 for the first one. If it has no wait time, it gets one of 0 ticks, which the game needs; with a longer one vehicles stay at least that long", false, {}, 0, UINT16_MAX});
		return params;
	};

	McpAddActTool(tools, "edit_timetable", "Change a timetable",
			"Set how long a vehicle travels to and waits at the destinations of its orders. All times are in ticks; get_game_info tells how many ticks a minute, second or day of the timetable has. get_vehicle lists the orders with their times. Start it with control_timetable.",
			{
				vehicle_id,
				{"orders", McpParamType::List, "The orders to change", true, {}, 1, MAX_TIMETABLE_ORDERS, {
					{"order_index", McpParamType::Integer, "Index of the order, 0 for the first one", true, {}, 0, UINT16_MAX},
					{"travel_ticks", McpParamType::Integer, "Time to travel to the destination, -1 for none", false, {}, -1, MAX_TIME},
					{"wait_ticks", McpParamType::Integer, "Time to wait at the destination, -1 for none", false, {}, -1, MAX_TIME},
					{"max_speed", McpParamType::Integer, "Do not travel faster than this, in the unit of the player, 0 for no limit", false, {}, 0, UINT16_MAX},
					{"keep_travel_time", McpParamType::Boolean, "Whether an automated timetable leaves the travel time as it is"},
					{"keep_wait_time", McpParamType::Boolean, "Whether an automated timetable leaves the wait time as it is"},
					{"jump_ticks", McpParamType::Integer, "Of a conditional order: time to travel to the next destination when the vehicle jumps, -1 for none", false, {}, -1, MAX_TIME},
					{"keep_jump_time", McpParamType::Boolean, "Whether an automated timetable leaves jump_ticks as it is"},
					{"leave", McpParamType::String, "When to leave, 'when timetabled' by default", false, McpChoiceNames(LEAVE_CHOICES)},
				}},
			}, EditTimetable);

	McpAddActTool(tools, "control_timetable", "Start, fill or automate a timetable",
			"Start a timetable, let the game measure its times, or choose how vehicles with the same orders are spread. The easiest way to keep vehicles of a route apart is automate together with keep_vehicles_apart. What is not given stays as it is.",
			{
				vehicle_id,
				{"automate", McpParamType::Boolean, "Whether the game measures the times all the time and keeps the timetable up to date"},
				{"keep_vehicles_apart", McpParamType::Boolean, "Whether vehicles which share the orders are spread evenly. Not together with scheduled_dispatch"},
				{"scheduled_dispatch", McpParamType::Boolean, "Whether vehicles wait for the departures of the dispatch schedules"},
				{"autofill", McpParamType::Boolean, "Whether this vehicle measures the times once, on its next round"},
				{"clear_times", McpParamType::Boolean, "Delete all travel and wait times first"},
				{"start_in_ticks", McpParamType::Integer, "Start the timetable at the first order in this many ticks, 0 for now", false, {}, 0, MAX_START_IN},
				{"forget_lateness", McpParamType::Boolean, "Let the vehicle count as being on time"},
				{"all_sharing_vehicles", McpParamType::Boolean, "start_in_ticks spreads the starts of all vehicles which share the orders over the time of a round, for which the timetable has to be complete; forget_lateness is for all of them"},
			}, ControlTimetable, true);

	std::vector<McpParam> create = with_schedule({vehicle_id},
			"Length of the schedule, after which it starts again; by default a day of the timetable in minutes or a year, or as the company has set",
			"When the schedule starts, in ticks from now. By default, with a timetable in minutes the start is at 00:00, so that departures are times of the clock");
	create.push_back({"enable", McpParamType::Boolean, "Turn scheduled dispatch on for the vehicles, true by default"});
	McpAddActTool(tools, "create_dispatch_schedule", "Create a dispatch schedule",
			"Let vehicles leave at certain times, for example every 30 minutes, whichever vehicle is there: at one of their orders they wait for the next departure. Not together with keep_vehicles_apart, see control_timetable. All times are in ticks, see get_game_info.",
			std::move(create), CreateSchedule);

	std::vector<McpParam> edit = with_schedule({vehicle_id, schedule_index}, "Length of the schedule, after which it starts again", "Let the schedule start in this many ticks; the departures move with it");
	edit.push_back({"remove_departures", McpParamType::List, "Remove the departures at these times", false, {}, 1, MAX_DEPARTURES, {departure}});
	edit.push_back({"remove_all_departures", McpParamType::Boolean, "Remove all departures before new ones are added"});
	edit.push_back({"forget_last_departure", McpParamType::Boolean, "Let departures be taken again from now, when vehicles wait too long after a change"});
	edit.push_back({"not_used_by_orders", McpParamType::Boolean, "Let no order use this schedule any more"});
	McpAddActTool(tools, "edit_dispatch_schedule", "Change a dispatch schedule",
			"Add or remove departures of a dispatch schedule, or change its other settings. get_vehicle lists the schedules.",
			std::move(edit), EditSchedule, true);

	McpAddActTool(tools, "delete_dispatch_schedule", "Delete a dispatch schedule",
			"Delete a dispatch schedule with all its departures. The schedules after it get a lower index.",
			{vehicle_id, schedule_index}, DeleteSchedule, true);
}
