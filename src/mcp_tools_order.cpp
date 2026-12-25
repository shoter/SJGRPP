/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_order.cpp Tools of the MCP server about the orders of vehicles. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "cargotype.h"
#include "company_func.h"
#include "depot_map.h"
#include "engine_base.h"
#include "infrastructure_func.h"
#include "order_base.h"
#include "order_cmd.h"
#include "session_stats.h"
#include "settings_type.h"
#include "station_base.h"
#include "string_func.h"
#include "tracerestrict.h"
#include "unit_conversion.h"
#include "vehicle_base.h"
#include "vehicle_func.h"
#include "waypoint_base.h"
#include "network/network.h"

#include "safeguards.h"

static constexpr int64_t MAX_ORDERS = 100;          ///< Largest number of orders for one call.
static constexpr size_t MAX_LABEL_LENGTH = NUM_CARGO - 1; ///< Largest number of bytes of the text of a label, which is what the game can store.

static constexpr McpChoice<OrderLoadType> LOAD_CHOICES[] = {
	{"if available", OrderLoadType::LoadIfPossible}, {"full load of all cargoes", OrderLoadType::FullLoad}, {"full load of any cargo", OrderLoadType::FullLoadAny}, {"none", OrderLoadType::NoLoad},
};
static constexpr McpChoice<OrderLoadType> CARGO_LOAD_CHOICES[] = {
	{"if available", OrderLoadType::LoadIfPossible}, {"full load", OrderLoadType::FullLoad}, {"none", OrderLoadType::NoLoad},
};
static constexpr McpChoice<OrderUnloadType> UNLOAD_CHOICES[] = {
	{"if accepted", OrderUnloadType::UnloadIfPossible}, {"unload all", OrderUnloadType::Unload}, {"transfer", OrderUnloadType::Transfer}, {"none", OrderUnloadType::NoUnload},
};
static constexpr McpChoice<OrderDepotAction> DEPOT_CHOICES[] = {
	{"always go", DA_ALWAYS_GO}, {"service if needed", DA_SERVICE}, {"stop", DA_STOP}, {"unbunch", DA_UNBUNCH}, {"sell", DA_SELL},
};
static constexpr McpChoice<OrderStopLocation> PLATFORM_CHOICES[] = {
	{"near end", OrderStopLocation::NearEnd}, {"middle", OrderStopLocation::Middle}, {"far end", OrderStopLocation::FarEnd}, {"through", OrderStopLocation::Through},
};
static constexpr McpChoice<DiagDirection> TRAVEL_CHOICES[] = {
	{"any", DiagDirection::Invalid}, {"north-east", DiagDirection::NE}, {"south-east", DiagDirection::SE}, {"south-west", DiagDirection::SW}, {"north-west", DiagDirection::NW},
};
static constexpr McpChoice<FerryAction> FERRY_CHOICES[] = {
	{"none", FerryAction::None}, {"board", FerryAction::Board}, {"leave", FerryAction::Leave},
};
static constexpr McpChoice<OrderSlotSubType> SLOT_CHOICES[] = {
	{"try to acquire", OSST_TRY_ACQUIRE}, {"release", OSST_RELEASE},
};
static constexpr McpChoice<uint8_t> COUNTER_CHOICES[] = {
	{"increase", TRCCOF_INCREASE}, {"decrease", TRCCOF_DECREASE}, {"set", TRCCOF_SET},
};
static constexpr McpChoice<OrderConditionComparator> COMPARE_CHOICES[] = {
	{"==", OrderConditionComparator::Equal}, {"!=", OrderConditionComparator::NotEqual}, {"<", OrderConditionComparator::LessThan},
	{"<=", OrderConditionComparator::LessThanOrEqual}, {">", OrderConditionComparator::MoreThan}, {">=", OrderConditionComparator::MoreThanOrEqual},
};
static constexpr McpChoice<OrderDispatchConditionSources> DEPARTURE_CHOICES[] = {
	{"of this vehicle", ODCS_VEH}, {"last", ODCS_LAST}, {"next", ODCS_NEXT},
};

static constexpr std::string_view REFIT_NONE = "none";         ///< Name of no refit.
static constexpr std::string_view REFIT_AUTO = "any available"; ///< Name of a refit to whatever cargo is waiting.
static constexpr std::string_view NO_COLOUR = "default";       ///< Name of the colour of orders without a colour.

/** Get the name of a value. */
template <typename T, size_t N>
static std::string_view ChoiceName(const McpChoice<T> (&choices)[N], T value)
{
	auto it = std::ranges::find(choices, value, &McpChoice<T>::value);
	return it == std::end(choices) ? std::string_view{"unknown"} : it->name;
}

/* ---- Conditions ---- */

/** What has to be said about a condition. */
enum class ConditionField : uint8_t {
	Compare,   ///< How to compare with a value.
	Value,     ///< A value.
	YesNo,     ///< Whether it has to be so or not.
	Cargo,
	Station,
	Via,       ///< Optionally only the cargo which goes over another station.
	Refit,     ///< Optionally count the capacity after a refit.
	Slot,
	SlotGroup,
	Counter,
	Schedule,  ///< A dispatch schedule, and which of its departures.
};
using ConditionFields = EnumBitSet<ConditionField, uint16_t>;

/** Get what tells conditions about departures of a schedule from each other. */
static constexpr uint16_t DispatchDetail(OrderDispatchConditionModes mode, bool last = false)
{
	return static_cast<uint16_t>((mode << ODCB_MODE_START) | (last ? 1 << ODFLCB_LAST_SLOT : 0));
}

/** A condition of a conditional order, as assistants see it. */
struct ConditionKind {
	std::string_view name;
	OrderConditionVariable variable;
	ConditionFields fields;
	uint16_t min = 0;    ///< Smallest value.
	uint16_t max = 0;    ///< Largest value.
	uint16_t detail = 0; ///< What tells it from other conditions with the same variable.
};

using enum ConditionField;
using OCV = OrderConditionVariable;

static constexpr uint16_t MAX_SMALL_VALUE = 2047; ///< Largest value of variables which are stored in 11 bits.

static const ConditionKind CONDITION_KINDS[] = {
	{"always", OCV::Unconditionally, {}},
	{"load_percent", OCV::LoadPercentage, {Compare, Value}, 0, 100},
	{"cargo_load_percent", OCV::CargoLoadPercentage, {Compare, Value, Cargo}, 0, 100},
	{"cargo_waiting", OCV::CargoWaiting, {YesNo, Cargo, Station}},
	{"cargo_waiting_amount", OCV::CargoWaitingAmount, {Compare, Value, Cargo, Station, Via}, 0, UINT16_MAX},
	{"cargo_waiting_percent_of_capacity", OCV::CargoWaitingAmountPercentage, {Compare, Value, Cargo, Station, Via, Refit}, 0, UINT16_MAX},
	{"cargo_accepted", OCV::CargoAcceptance, {YesNo, Cargo, Station}},
	{"free_platforms", OCV::FreePlatforms, {Compare, Value, Station}, 0, MAX_SMALL_VALUE},
	{"percent_of_times", OCV::Percent, {Value}, 0, 100},
	{"reliability_percent", OCV::Reliability, {Compare, Value}, 0, 100},
	{"max_reliability_percent", OCV::MaxReliability, {Compare, Value}, 0, 100},
	{"needs_service", OCV::RequiresService, {YesNo}},
	{"max_speed", OCV::MaxSpeed, {Compare, Value}, 0, UINT16_MAX},
	{"age_years", OCV::Age, {Compare, Value}, 0, MAX_SMALL_VALUE},
	{"remaining_years", OCV::RemainingLifetime, {Compare, Value}, 0, MAX_SMALL_VALUE},
	{"driving_backwards", OCV::DrivingBackwards, {YesNo}},
	/* The game has no comparators of its own for these: those for equality mean something else than those for true and false. */
	{"slot_full", OCV::SlotOccupancy, {YesNo, Slot}, 0, 0, 0},
	{"slot_empty", OCV::SlotOccupancy, {YesNo, Slot}, 0, 0, 1},
	{"in_slot", OCV::VehicleInSlot, {YesNo, Slot}, 0, 0, 0},
	{"in_slot_or_acquires_it", OCV::VehicleInSlot, {YesNo, Slot}, 0, 0, 1},
	{"in_slot_group", OCV::VehicleInSlotGroup, {YesNo, SlotGroup}},
	{"counter", OCV::CounterValue, {Compare, Value, Counter}, 0, UINT16_MAX},
	{"clock_minute", OCV::TimeDate, {Compare, Value}, 0, 59, TRTDVF_MINUTE},
	{"clock_hour", OCV::TimeDate, {Compare, Value}, 0, 23, TRTDVF_HOUR},
	{"clock_time", OCV::TimeDate, {Compare, Value}, 0, 2359, TRTDVF_HOUR_MINUTE},
	{"day_of_month", OCV::TimeDate, {Compare, Value}, 1, 31, TRTDVF_DAY},
	{"month", OCV::TimeDate, {Compare, Value}, 1, 12, TRTDVF_MONTH},
	{"late_ticks", OCV::Timetable, {Compare, Value}, 0, UINT16_MAX, OTCM_LATENESS},
	{"early_ticks", OCV::Timetable, {Compare, Value}, 0, UINT16_MAX, OTCM_EARLINESS},
	{"departure_is_first", OCV::DispatchSlot, {YesNo, Schedule}, 0, 0, DispatchDetail(ODCM_FIRST_LAST)},
	{"departure_is_last", OCV::DispatchSlot, {YesNo, Schedule}, 0, 0, DispatchDetail(ODCM_FIRST_LAST, true)},
	{"departure_has_tag", OCV::DispatchSlot, {YesNo, Value, Schedule}, 1, 4, DispatchDetail(OCDM_TAG)},
	{"departure_has_route", OCV::DispatchSlot, {YesNo, Value, Schedule}, 0, UINT8_MAX, DispatchDetail(OCDM_ROUTE_ID)},
};

/** Get how many of the units in which the game shows a speed are a whole unit. */
static uint SpeedDecimals(VehicleType type)
{
	return ConvertSpeedToDisplaySpeed(10'000, type) / std::max(1U, ConvertSpeedToUnitDisplaySpeed(10'000, type));
}

/** A change of an order. */
struct OrderChange {
	std::string_view what;           ///< The argument it is for.
	ModifyOrderFlags flag;           ///< What to change; MOF_END for the cargo of a refit.
	uint16_t value;                  ///< The new value.
	bool later = false;              ///< Only possible after the changes before it, so that it cannot be estimated.
	CargoType cargo = INVALID_CARGO; ///< The cargo of changes for a single one, and of a refit.
	std::string text{};              ///< Text of a label.
};
using OrderChanges = std::vector<OrderChange>;

static StationID StationArg(const McpArgs &args, const char *name)
{
	const StationID id(static_cast<uint16_t>(args.Int(name, 0)));
	if (!Station::IsValidID(id)) throw McpToolError{fmt::format("There is no station with id {}, use list_stations", id.base())};
	return id;
}

/** Get a slot which a vehicle can use. */
static TraceRestrictSlotID SlotArg(const McpArgs &args, const Vehicle *v, bool any_type = false)
{
	const TraceRestrictSlotID id(static_cast<uint16_t>(args.Int("slot_id", 0)));
	const TraceRestrictSlot *slot = TraceRestrictSlot::GetIfValid(id);
	if (slot == nullptr || !slot->IsUsableByOwner(v->owner)) throw McpToolError{fmt::format("There is no slot with id {} which the company can use, see list_slots", id.base())};
	if (!any_type && slot->vehicle_type != v->type) throw McpToolError{fmt::format("The slot {} is for vehicles of the type '{}'", id.base(), McpVehicleTypeName(slot->vehicle_type))};
	return id;
}

static TraceRestrictSlotGroupID SlotGroupArg(const McpArgs &args, const char *name, const Vehicle *v)
{
	const TraceRestrictSlotGroupID id(static_cast<uint16_t>(args.Int(name, 0)));
	const TraceRestrictSlotGroup *group = TraceRestrictSlotGroup::GetIfValid(id);
	if (group == nullptr || !group->CompanyCanReferenceSlotGroup(v->owner)) throw McpToolError{fmt::format("There is no slot group with id {} which the company can use; list_slots tells the group of each slot", id.base())};
	if (group->vehicle_type != v->type) throw McpToolError{fmt::format("The slot group {} is for vehicles of the type '{}'", id.base(), McpVehicleTypeName(group->vehicle_type))};
	return id;
}

static TraceRestrictCounterID CounterArg(const McpArgs &args, const Vehicle *v)
{
	const TraceRestrictCounterID id(static_cast<uint16_t>(args.Int("counter_id", 0)));
	const TraceRestrictCounter *counter = TraceRestrictCounter::GetIfValid(id);
	if (counter == nullptr || !counter->IsUsableByOwner(v->owner)) throw McpToolError{fmt::format("There is no counter with id {} which the company can use, see list_counters", id.base())};
	return id;
}

/** Add the changes which make a conditional order have a condition. */
static void AddCondition(OrderChanges &changes, const McpArgs &args, const Vehicle *v)
{
	const std::string variable = args.Str("variable");
	const ConditionKind &kind = *std::ranges::find(CONDITION_KINDS, variable, &ConditionKind::name);

	static constexpr struct {
		const char *name;
		ConditionField field;
		bool required;
	} ARGUMENTS[] = {
		{"compare", Compare, true}, {"value", Value, true}, {"is", YesNo, false}, {"cargo", Cargo, true}, {"station_id", Station, true}, {"via_station_id", Via, false}, {"after_refit", Refit, false},
		{"slot_id", Slot, true}, {"slot_group_id", SlotGroup, true}, {"counter_id", Counter, true}, {"schedule_index", Schedule, true}, {"departure", Schedule, false},
	};
	for (const auto &argument : ARGUMENTS) {
		if (args.Has(argument.name) && !kind.fields.Test(argument.field)) throw McpToolError{fmt::format("The condition '{}' has no '{}'", variable, argument.name)};
		if (!args.Has(argument.name) && kind.fields.Test(argument.field) && argument.required) throw McpToolError{fmt::format("The condition '{}' needs '{}'", variable, argument.name)};
	}
	if ((kind.variable == OCV::FreePlatforms || kind.variable == OCV::DrivingBackwards) && v->type != VehicleType::Train) throw McpToolError{fmt::format("Only trains have the condition '{}'", variable)};

	uint16_t value = 0;
	if (kind.fields.Test(Value)) {
		const int64_t number = args.Int("value", 0);
		if (number < kind.min || number > kind.max) throw McpToolError{fmt::format("The 'value' of '{}' must be from {} to {}", variable, kind.min, kind.max)};
		value = static_cast<uint16_t>(number);
		if (kind.variable == OCV::MaxSpeed) value = static_cast<uint16_t>(std::min<uint>(ConvertDisplaySpeedToSpeed(value * SpeedDecimals(v->type), v->type), MAX_SMALL_VALUE));
		if (kind.detail == TRTDVF_HOUR_MINUTE && kind.variable == OCV::TimeDate && value % 100 > 59) throw McpToolError{"The 'value' of 'clock_time' is hours * 100 + minutes, such as 1430 for 14:30"};
	}

	auto set = [&changes](ModifyOrderFlags flag, uint16_t value) { changes.push_back({"condition", flag, value, true}); };
	changes.push_back({"condition", MOF_COND_VARIABLE, to_underlying(kind.variable)});
	if (kind.fields.Test(Compare)) {
		const OrderConditionComparator comparator = McpChoiceArg(COMPARE_CHOICES, args.Str("compare"));
		if (kind.variable == OCV::Timetable && (comparator == OrderConditionComparator::Equal || comparator == OrderConditionComparator::NotEqual)) throw McpToolError{fmt::format("'{}' can only be compared with '<', '<=', '>' and '>='", variable)};
		set(MOF_COND_COMPARATOR, to_underlying(comparator));
	} else if (kind.fields.Test(YesNo)) {
		const bool is = args.Bool("is", true);
		const bool equality = kind.fields.Test(Slot) && kind.detail != 0;
		set(MOF_COND_COMPARATOR, to_underlying(equality ? (is ? OrderConditionComparator::Equal : OrderConditionComparator::NotEqual) : (is ? OrderConditionComparator::IsTrue : OrderConditionComparator::IsFalse)));
	}

	StationID station = StationID::Invalid();
	if (kind.fields.Test(Station)) {
		station = StationArg(args, "station_id");
		set(MOF_COND_STATION_ID, station.base());
	}
	const uint16_t cargo = kind.fields.Test(Cargo) ? to_underlying(*McpCargoArg(args)) : 0;

	switch (kind.variable) {
		case OCV::Unconditionally:
		case OCV::RequiresService:
		case OCV::DrivingBackwards:
			break;

		case OCV::CargoWaiting:
		case OCV::CargoAcceptance:
			set(MOF_COND_VALUE, cargo);
			break;

		case OCV::CargoLoadPercentage:
			set(MOF_COND_VALUE_2, cargo);
			set(MOF_COND_VALUE, value);
			break;

		case OCV::CargoWaitingAmount:
		case OCV::CargoWaitingAmountPercentage: {
			set(MOF_COND_VALUE_2, cargo);
			set(MOF_COND_VALUE, value);
			const StationID via = args.Has("via_station_id") ? StationArg(args, "via_station_id") : ORDER_NO_VIA_STATION;
			if (via == station) throw McpToolError{"'via_station_id' has to be another station than 'station_id'"};
			set(MOF_COND_VALUE_3, via.base());
			if (kind.fields.Test(Refit)) set(MOF_COND_VALUE_4, args.Bool("after_refit", false) ? 1 : 0);
			break;
		}

		case OCV::SlotOccupancy:
		case OCV::VehicleInSlot:
			set(MOF_COND_VALUE, SlotArg(args, v, kind.variable == OCV::SlotOccupancy).base());
			break;

		case OCV::VehicleInSlotGroup:
			set(MOF_COND_VALUE, SlotGroupArg(args, "slot_group_id", v).base());
			break;

		case OCV::CounterValue:
			set(MOF_COND_VALUE_2, CounterArg(args, v).base());
			set(MOF_COND_VALUE, value);
			break;

		case OCV::TimeDate:
		case OCV::Timetable:
			set(MOF_COND_VALUE_2, kind.detail);
			set(MOF_COND_VALUE, value);
			break;

		case OCV::DispatchSlot: {
			const uint count = v->orders == nullptr ? 0 : v->orders->GetScheduledDispatchScheduleCount();
			const int64_t schedule = args.Int("schedule_index", 0);
			if (schedule >= count) throw McpToolError{fmt::format("The vehicle has {} dispatch schedules, and the first one has the index 0; create_dispatch_schedule makes one", count)};
			set(MOF_COND_VALUE_2, static_cast<uint16_t>(schedule));
			uint16_t bits = kind.detail;
			SB(bits, ODCB_SRC_START, ODCB_SRC_COUNT, McpChoiceArg(DEPARTURE_CHOICES, args.Str("departure", "of this vehicle")));
			if (kind.detail == DispatchDetail(OCDM_TAG)) SB(bits, ODFLCB_TAG_START, ODFLCB_TAG_COUNT, value - 1);
			set(MOF_COND_VALUE, bits);
			if (kind.detail == DispatchDetail(OCDM_ROUTE_ID)) set(MOF_COND_VALUE_3, value);
			break;
		}

		default:
			set(MOF_COND_VALUE, value);
			break;
	}
}

/** Describe the condition of a conditional order, in the form in which it is an argument. */
static McpJson ConditionToJson(const Order &order, const Vehicle *v)
{
	const OrderConditionVariable variable = order.GetConditionVariable();
	const OrderConditionComparator comparator = order.GetConditionComparator();
	const uint16_t stored = order.GetConditionValue();

	uint16_t detail = 0;
	uint value = stored;
	uint cargo = stored;
	switch (variable) {
		case OCV::SlotOccupancy:
		case OCV::VehicleInSlot:
			detail = comparator == OrderConditionComparator::Equal || comparator == OrderConditionComparator::NotEqual;
			break;

		case OCV::TimeDate:
		case OCV::Timetable:
			detail = stored;
			value = order.GetXData();
			break;

		case OCV::DispatchSlot: {
			const auto mode = static_cast<OrderDispatchConditionModes>(GB(stored, ODCB_MODE_START, ODCB_MODE_COUNT));
			detail = DispatchDetail(mode, mode == ODCM_FIRST_LAST && HasBit(stored, ODFLCB_LAST_SLOT));
			value = mode == OCDM_TAG ? GB(stored, ODFLCB_TAG_START, ODFLCB_TAG_COUNT) + 1 : order.GetXData2Low();
			break;
		}

		case OCV::CargoLoadPercentage: value = order.GetXData(); break;
		case OCV::CargoWaitingAmount:
		case OCV::CargoWaitingAmountPercentage:
		case OCV::CounterValue: value = order.GetXDataLow(); break;
		case OCV::MaxSpeed: value = ConvertSpeedToUnitDisplaySpeed(value, v->type); break;
		default: break;
	}

	auto kind = std::ranges::find_if(CONDITION_KINDS, [&](const ConditionKind &k) { return k.variable == variable && k.detail == detail; });
	if (kind == std::end(CONDITION_KINDS)) return nullptr;

	auto id = [](auto value, auto invalid) { return value == invalid ? McpJson(nullptr) : McpJson(value.base()); };
	McpJson json = {{"variable", kind->name}};
	if (kind->fields.Test(Compare)) json["compare"] = ChoiceName(COMPARE_CHOICES, comparator);
	if (kind->fields.Test(YesNo)) json["is"] = comparator == OrderConditionComparator::IsTrue || comparator == OrderConditionComparator::Equal;
	if (kind->fields.Test(Value)) json["value"] = value;
	if (kind->fields.Test(Cargo)) json["cargo"] = McpCargoName(static_cast<CargoType>(cargo));
	if (kind->fields.Test(Station)) json["station_id"] = Station::IsValidID(order.GetConditionStationID()) ? McpJson(order.GetConditionStationID().base()) : McpJson(nullptr);
	if (kind->fields.Test(Via) && order.HasConditionViaStation()) json["via_station_id"] = order.GetConditionViaStationID().base();
	if (kind->fields.Test(Refit)) json["after_refit"] = HasBit(order.GetXData2(), 16);
	if (kind->fields.Test(Slot)) json["slot_id"] = id(TraceRestrictSlotID(order.GetXDataLow()), INVALID_TRACE_RESTRICT_SLOT_ID);
	if (kind->fields.Test(SlotGroup)) json["slot_group_id"] = id(TraceRestrictSlotGroupID(order.GetXDataLow()), INVALID_TRACE_RESTRICT_SLOT_GROUP);
	if (kind->fields.Test(Counter)) json["counter_id"] = id(TraceRestrictCounterID(order.GetXDataHigh()), INVALID_TRACE_RESTRICT_COUNTER_ID);
	if (kind->fields.Test(Schedule)) {
		const uint16_t schedule = order.GetConditionDispatchScheduleID();
		json["schedule_index"] = schedule == UINT16_MAX ? McpJson(nullptr) : McpJson(schedule);
		json["departure"] = ChoiceName(DEPARTURE_CHOICES, static_cast<OrderDispatchConditionSources>(GB(stored, ODCB_SRC_START, ODCB_SRC_COUNT)));
	}
	return json;
}

/**
 * Add to the exported form of an order what is hard to understand there, or missing.
 * @param json The exported order.
 * @param order The order.
 * @param v A vehicle with this order.
 */
void McpAddOrderDetails(McpJson &json, const Order &order, const Vehicle *v)
{
	if (order.IsType(OT_CONDITIONAL)) {
		json["jump_to_index"] = order.GetConditionSkipToOrder();
		json["condition"] = ConditionToJson(order, v);
	}
	if ((order.IsType(OT_GOTO_STATION) || order.IsType(OT_GOTO_DEPOT)) && order.IsRefit()) json["refit_to"] = order.IsAutoRefit() ? std::string{REFIT_AUTO} : McpCargoName(order.GetRefitCargo());
	/* The exported form only has it when it is not the default of the player. */
	if (v->type == VehicleType::Train && order.IsType(OT_GOTO_STATION)) json["platform_position"] = ChoiceName(PLATFORM_CHOICES, order.GetStopLocation());
	if (v->type == VehicleType::Road && order.IsType(OT_GOTO_STATION) && order.GetFerryAction() != FerryAction::None) {
		json["car_ferry"] = order.GetFerryAction() == FerryAction::Board ? "wait here and board a ferry" : "leave the ferry here";
	}
	if (v->type == VehicleType::Road && order.IsType(OT_GOTO_WAYPOINT) && order.GetRoadVehTravelDirection() != DiagDirection::Invalid) {
		json["travel_direction"] = ChoiceName(TRAVEL_CHOICES, order.GetRoadVehTravelDirection());
	}
}

/* ---- Orders ---- */

/** Whether a new order of a vehicle passes stations without stopping, by default as in the settings of the player. */
static bool NonStopArg(const McpArgs &args, const Vehicle *v)
{
	if (!v->IsGroundVehicle()) return false;
	return args.Bool("non_stop", _settings_client.gui.new_nonstop || _settings_game.order.nonstop_only);
}

/** What an order is about, for errors. */
static std::string_view OrderKindName(OrderType type)
{
	switch (type) {
		case OT_GOTO_STATION: return "orders to stations";
		case OT_GOTO_DEPOT: return "orders to depots";
		case OT_GOTO_WAYPOINT: return "orders to waypoints";
		case OT_CONDITIONAL: return "conditional orders";
		case OT_SLOT: return "orders about a slot";
		case OT_COUNTER: return "orders about a counter";
		case OT_LABEL: return "labels";
		default: return "other orders";
	}
}

/** Check that arguments fit to the type of the order. */
static void CheckOrderArguments(const McpArgs &args, const Vehicle *v, const Order &order)
{
	static constexpr struct {
		const char *name;
		OrderType type;
		OrderType other = OT_NOTHING;
	} ARGUMENTS[] = {
		{"load", OT_GOTO_STATION}, {"unload", OT_GOTO_STATION}, {"load_by_cargo", OT_GOTO_STATION}, {"stop_here", OT_GOTO_STATION}, {"platform_position", OT_GOTO_STATION}, {"car_ferry", OT_GOTO_STATION},
		{"refit_to", OT_GOTO_STATION, OT_GOTO_DEPOT}, {"refit_cargo", OT_GOTO_STATION, OT_GOTO_DEPOT}, {"travel_direction", OT_GOTO_STATION, OT_GOTO_WAYPOINT}, {"reverse", OT_GOTO_WAYPOINT}, {"depot_action", OT_GOTO_DEPOT},
		{"condition", OT_CONDITIONAL}, {"jump_to", OT_CONDITIONAL}, {"slot_action", OT_SLOT}, {"counter_action", OT_COUNTER}, {"counter_value", OT_COUNTER},
	};
	for (const auto &argument : ARGUMENTS) {
		if (!args.Has(argument.name) || order.IsType(argument.type) || (argument.other != OT_NOTHING && order.IsType(argument.other))) continue;
		throw McpToolError{fmt::format("Only {}{}{} have '{}'", OrderKindName(argument.type), argument.other == OT_NOTHING ? "" : " and ", argument.other == OT_NOTHING ? "" : OrderKindName(argument.other), argument.name)};
	}
	for (const char *name : {"platform_position", "reverse"}) {
		if (args.Has(name) && v->type != VehicleType::Train) throw McpToolError{fmt::format("Only trains have '{}'", name)};
	}
	for (const char *name : {"travel_direction", "car_ferry"}) {
		if (args.Has(name) && v->type != VehicleType::Road) throw McpToolError{fmt::format("Only road vehicles have '{}'", name)};
	}
	if (args.Has("stop_here") && !v->IsGroundVehicle()) throw McpToolError{"Only trains and road vehicles have 'stop_here'"};
	if (args.Has("platform_position") && args.Str("platform_position") == "through") {
		for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
			if (u->cargo_cap > 0 && IsCargoInClass(u->cargo_type, CargoClass::Passengers)) throw McpToolError{"Trains with passengers cannot load while they go 'through' the platform"};
		}
	}
}

/** Tell which cargoes a vehicle can carry, also after a refit. */
static std::string CarriableCargoes(const Vehicle *v)
{
	std::string names;
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
			if (McpEngineCapacity(u->GetEngine(), cs->Index()) == 0) continue;
			names += fmt::format("{}{}", names.empty() ? "" : ", ", McpCargoName(cs->Index()));
			break;
		}
	}
	return names.empty() ? "nothing" : names;
}

/** Get the cargo of a refit, checking that the vehicle can do it. */
static CargoType RefitArg(const McpArgs &args, const Vehicle *v, bool station)
{
	if (args.Has("refit_to") && args.Has("refit_cargo")) throw McpToolError{"'refit_to' and 'refit_cargo' are the same, give only one"};
	std::string name = args.Str(args.Has("refit_to") ? "refit_to" : "refit_cargo");
	if (name == "auto") name = REFIT_AUTO;
	if (name == REFIT_NONE) return CARGO_NO_REFIT;
	if (name == REFIT_AUTO && !station) throw McpToolError{"Only at stations vehicles can be refitted to any available cargo"};

	bool automatic = false;
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) automatic |= u->GetEngine()->info.misc_flags.Test(EngineMiscFlag::AutoRefit);
	if (station && !automatic) throw McpToolError{"This model cannot be refitted at a station, only in a depot"};
	if (name == REFIT_AUTO) return CARGO_AUTO_REFIT;

	const CargoType cargo = McpFindCargo(name);
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
		if (McpEngineCapacity(u->GetEngine(), cargo) != 0) return cargo;
	}
	throw McpToolError{fmt::format("No part of the vehicle {} can carry {}; it can carry: {}", v->index.base(), McpCargoName(cargo), CarriableCargoes(v))};
}

/** Add the changes for loading and unloading. */
static void AddLoading(OrderChanges &changes, const McpArgs &args, const Order &order, bool is_new, bool later)
{
	/* The rules for single cargoes. */
	OrderChanges load_rules, unload_rules;
	if (args.Has("load_by_cargo")) {
		for (const auto &item : args.List("load_by_cargo")) {
			const McpArgs rule{item};
			const CargoType cargo = *McpCargoArg(rule);
			if (!rule.Has("load") && !rule.Has("unload")) throw McpToolError{fmt::format("'load_by_cargo' needs 'load' or 'unload' for {}", McpCargoName(cargo))};
			if (rule.Has("load")) load_rules.push_back({"load_by_cargo", MOF_CARGO_TYPE_LOAD, to_underlying(McpChoiceArg(CARGO_LOAD_CHOICES, rule.Str("load"))), true, cargo});
			if (rule.Has("unload")) unload_rules.push_back({"load_by_cargo", MOF_CARGO_TYPE_UNLOAD, to_underlying(McpChoiceArg(UNLOAD_CHOICES, rule.Str("unload"))), true, cargo});
		}
	}

	/* What the order has for all cargoes becomes the rule of those which are not in the list. */
	if (!unload_rules.empty()) {
		const OrderUnloadType base = args.Has("unload") ? McpChoiceArg(UNLOAD_CHOICES, args.Str("unload")) : order.GetUnloadType();
		if (base != OrderUnloadType::CargoTypeUnload) {
			changes.push_back({"load_by_cargo", MOF_UNLOAD, to_underlying(OrderUnloadType::CargoTypeUnload), later});
			changes.push_back({"load_by_cargo", MOF_CARGO_TYPE_UNLOAD, to_underlying(base), true});
		}
		changes.insert(changes.end(), unload_rules.begin(), unload_rules.end());
	} else if (args.Has("unload") && !is_new) {
		changes.push_back({"unload", MOF_UNLOAD, to_underlying(McpChoiceArg(UNLOAD_CHOICES, args.Str("unload"))), later});
	}
	if (!load_rules.empty()) {
		const OrderLoadType base = args.Has("load") ? McpChoiceArg(LOAD_CHOICES, args.Str("load")) : order.GetLoadType();
		if (base == OrderLoadType::FullLoadAny) throw McpToolError{"With rules for single cargoes, 'load' cannot be 'full load of any cargo'"};
		if (base != OrderLoadType::CargoTypeLoad) {
			changes.push_back({"load_by_cargo", MOF_LOAD, to_underlying(OrderLoadType::CargoTypeLoad), later});
			changes.push_back({"load_by_cargo", MOF_CARGO_TYPE_LOAD, to_underlying(base), true});
		}
		changes.insert(changes.end(), load_rules.begin(), load_rules.end());
	} else if (args.Has("load") && !is_new) {
		changes.push_back({"load", MOF_LOAD, to_underlying(McpChoiceArg(LOAD_CHOICES, args.Str("load"))), later});
	}
}

/**
 * Get the changes which the arguments ask for.
 * @param order The order, in a new one everything is set already which the command to insert it can carry.
 * @param is_new Whether it is a new order.
 */
static OrderChanges GetOrderChanges(const McpArgs &args, const Vehicle *v, const Order &order, bool is_new)
{
	CheckOrderArguments(args, v, order);
	OrderChanges changes;

	bool stops = !order.IsType(OT_GOTO_STATION) || !(order.GetNonStopType() & ONSF_NO_STOP_AT_DESTINATION_STATION);
	const bool stops_before = stops;
	if (!is_new && (args.Has("non_stop") || args.Has("stop_here"))) {
		if (!v->IsGroundVehicle() || !order.IsGotoOrder()) throw McpToolError{"Only orders of trains and road vehicles to stations, waypoints and depots have 'non_stop'"};
		uint8_t non_stop = order.GetNonStopType();
		if (args.Has("non_stop")) SB(non_stop, 0, 1, args.Bool("non_stop", false) ? 1 : 0);
		if (args.Has("stop_here")) SB(non_stop, 1, 1, args.Bool("stop_here", true) ? 0 : 1);
		stops = !order.IsType(OT_GOTO_STATION) || !(non_stop & ONSF_NO_STOP_AT_DESTINATION_STATION);
		changes.push_back({args.Has("non_stop") ? "non_stop" : "stop_here", MOF_NON_STOP, non_stop});
	}
	if (!stops) {
		for (const char *name : {"load", "unload", "load_by_cargo", "refit_to", "refit_cargo", "platform_position"}) {
			if (args.Has(name)) throw McpToolError{fmt::format("The vehicle does not stop at this station, so the order has no '{}'; 'stop_here' lets it stop", name)};
		}
	}

	if (order.IsType(OT_GOTO_STATION)) AddLoading(changes, args, order, is_new, !stops_before);
	if (args.Has("depot_action") && !is_new) changes.push_back({"depot_action", MOF_DEPOT_ACTION, McpChoiceArg(DEPOT_CHOICES, args.Str("depot_action"))});
	if (args.Has("refit_to") || args.Has("refit_cargo")) {
		const bool station = order.IsType(OT_GOTO_STATION);
		const CargoType cargo = RefitArg(args, v, station);
		if (cargo != CARGO_NO_REFIT) {
			if (station && (args.Has("load") ? args.Str("load") == "none" : order.GetLoadType() == OrderLoadType::NoLoad)) throw McpToolError{"Without loading there is no refit at a station"};
			if (!station) {
				/* The game would change the action without telling. */
				const bool always = args.Has("depot_action") ? args.Str("depot_action") == "always go" || args.Str("depot_action") == "unbunch" :
						!order.GetDepotOrderType().Test(OrderDepotTypeFlag::Service) && !(order.GetDepotActionType() & (ODATFB_HALT | ODATFB_SELL));
				if (!always) throw McpToolError{"A refit needs the 'depot_action' 'always go' or 'unbunch'"};
			}
		}
		if (cargo != CARGO_NO_REFIT || !is_new) changes.push_back({"refit_to", MOF_END, 0, true, cargo});
	}
	if (args.Has("platform_position") && !is_new) changes.push_back({"platform_position", MOF_STOP_LOCATION, to_underlying(McpChoiceArg(PLATFORM_CHOICES, args.Str("platform_position")))});
	if (args.Has("travel_direction")) changes.push_back({"travel_direction", MOF_RV_TRAVEL_DIR, to_underlying(McpChoiceArg(TRAVEL_CHOICES, args.Str("travel_direction")))});
	if (args.Has("car_ferry")) changes.push_back({"car_ferry", MOF_FERRY_ACTION, to_underlying(McpChoiceArg(FERRY_CHOICES, args.Str("car_ferry")))});
	if (args.Has("reverse")) changes.push_back({"reverse", MOF_WAYPOINT_FLAGS, args.Bool("reverse", false) ? OrderWaypointFlags{OrderWaypointFlag::Reverse}.base() : uint8_t{0}});

	if (args.Has("condition")) AddCondition(changes, McpArgs{args.Object("condition")}, v);

	if (!is_new) {
		if (args.Has("slot_id")) {
			if (!order.IsType(OT_SLOT)) throw McpToolError{"Only orders about a slot have 'slot_id'; in a condition it is a part of 'condition'"};
			changes.push_back({"slot_id", MOF_SLOT, SlotArg(args, v).base()});
		}
		if (args.Has("counter_id")) {
			if (!order.IsType(OT_COUNTER)) throw McpToolError{"Only orders about a counter have 'counter_id'; in a condition it is a part of 'condition'"};
			changes.push_back({"counter_id", MOF_COUNTER_ID, CounterArg(args, v).base()});
		}
		if (args.Has("counter_action")) changes.push_back({"counter_action", MOF_COUNTER_OP, McpChoiceArg(COUNTER_CHOICES, args.Str("counter_action"))});
	}
	if (args.Has("counter_value")) changes.push_back({"counter_value", MOF_COUNTER_VALUE, static_cast<uint16_t>(args.Int("counter_value", 0))});
	if (args.Has("label")) {
		if (!order.IsType(OT_LABEL) || order.GetLabelSubType() != OLST_TEXT) throw McpToolError{"Only labels with a text have 'label'"};
		std::string text = StrMakeValid(args.Str("label"));
		if (text.size() > MAX_LABEL_LENGTH) throw McpToolError{fmt::format("The text of a label can have at most {} bytes", MAX_LABEL_LENGTH)};
		changes.push_back({"label", MOF_LABEL_TEXT, 0, false, INVALID_CARGO, std::move(text)});
	}
	if (args.Has("colour")) {
		if (order.IsType(OT_IMPLICIT)) throw McpToolError{"Orders which the game has added have no 'colour'"};
		const std::string colour = args.Str("colour");
		changes.push_back({"colour", MOF_COLOUR, static_cast<uint16_t>(colour == NO_COLOUR ? to_underlying(Colours::Invalid) : McpIndexOf(MCP_COLOURS, colour))});
	}
	return changes;
}

/** Add the command for a change of an order. */
static void AddOrderChange(McpGameAction &action, VehicleID id, VehicleOrderID index, const OrderChange &change, const std::string &where)
{
	if (change.flag == MOF_END) {
		action.Add<Commands::OrderRefit>(TileIndex{0}, false, id, index, change.cargo);
	} else {
		action.Add<Commands::ModifyOrder>(TileIndex{0}, false, id, index, change.flag, change.value, change.cargo, change.text);
	}
	McpActionStep &step = action.steps.back();
	step.what = where + std::string{change.what};

	/* The commands refuse to set what is already set. */
	if (change.flag != MOF_UNLOAD && change.flag != MOF_FERRY_ACTION && change.flag != MOF_END) return;
	step.needed = [id, index, flag = change.flag, value = change.value, cargo = change.cargo]() {
		const Vehicle *v = Vehicle::GetIfValid(id);
		if (v == nullptr || index >= v->GetNumOrders()) return true;
		const Order *order = v->GetOrder(index);
		if (flag == MOF_UNLOAD) return to_underlying(order->GetUnloadType()) != value;
		if (flag == MOF_FERRY_ACTION) return to_underlying(order->GetFerryAction()) != value;
		return order->GetRefitCargo() != cargo;
	};
}

/** The things of which a new order needs exactly one. */
static constexpr const char *ORDER_KINDS[] = {"station_id", "waypoint_id", "depot_x", "nearest_depot", "condition", "slot_id", "release_slot_group_id", "counter_id", "label", "show_via_id", "hide_via_id"};

/** Make an order from its description, with what the command to insert it can carry. */
static Order MakeOrder(const McpArgs &args, const Vehicle *v)
{
	const bool nearest = args.Bool("nearest_depot", false);
	const auto kinds = std::ranges::count_if(ORDER_KINDS, [&](const char *name) {
		const std::string_view kind = name;
		if (kind == "depot_x") return args.Has("depot_x") || args.Has("depot_y");
		return kind == "nearest_depot" ? nearest : args.Has(name);
	});
	if (kinds != 1) {
		std::string names;
		for (const char *name : ORDER_KINDS) names += fmt::format("{}'{}'", names.empty() ? "" : ", ", name);
		throw McpToolError{fmt::format("Each order needs exactly one of {}", names)};
	}

	Order order;
	if (args.Has("station_id")) {
		order.MakeGoToStation(StationArg(args, "station_id"));
	} else if (args.Has("waypoint_id")) {
		const StationID id(static_cast<uint16_t>(args.Int("waypoint_id", 0)));
		if (!Waypoint::IsValidID(id)) throw McpToolError{fmt::format("There is no waypoint with id {}", id.base())};
		order.MakeGoToWaypoint(id);
	} else if (args.Has("condition")) {
		if (!args.Has("jump_to")) throw McpToolError{"A conditional order needs 'jump_to'"};
		/* A condition which is never true, so that vehicles do not jump until the real one is set. */
		order.MakeConditional(0);
		order.SetConditionVariable(OCV::LoadPercentage);
		order.SetConditionComparator(OrderConditionComparator::MoreThan);
		order.SetConditionValue(100);
	} else if (args.Has("slot_id")) {
		if (!args.Has("slot_action")) throw McpToolError{"An order about a slot needs 'slot_action'"};
		if (McpChoiceArg(SLOT_CHOICES, args.Str("slot_action")) == OSST_RELEASE) {
			order.MakeReleaseSlot();
		} else {
			order.MakeTryAcquireSlot();
		}
		order.SetDestination(SlotArg(args, v));
	} else if (args.Has("release_slot_group_id")) {
		order.MakeReleaseSlotGroup();
		order.SetDestination(SlotGroupArg(args, "release_slot_group_id", v));
	} else if (args.Has("counter_id")) {
		if (!args.Has("counter_action") || !args.Has("counter_value")) throw McpToolError{"An order about a counter needs 'counter_action' and 'counter_value'"};
		order.MakeChangeCounter();
		order.SetCounterOperation(McpChoiceArg(COUNTER_CHOICES, args.Str("counter_action")));
		order.SetDestination(CounterArg(args, v));
	} else if (args.Has("label")) {
		order.MakeLabel(OLST_TEXT);
	} else if (args.Has("show_via_id") || args.Has("hide_via_id")) {
		const bool show = args.Has("show_via_id");
		const StationID id(static_cast<uint16_t>(args.Int(show ? "show_via_id" : "hide_via_id", 0)));
		if (!BaseStation::IsValidID(id)) throw McpToolError{fmt::format("There is no station or waypoint with id {}", id.base())};
		order.MakeLabel(show ? OLST_DEPARTURES_VIA : OLST_DEPARTURES_REMOVE_VIA);
		order.SetDestination(id);
	} else {
		const DestinationID destination = nearest ? DestinationID(DepotID::Invalid()) : GetDepotDestinationIndex(McpDepotArg(args, v->type, fmt::format("vehicle {}", v->index.base())));
		OrderDepotTypeFlags type{OrderDepotTypeFlag::PartOfOrders};
		OrderDepotActionFlags action = nearest ? ODATFB_NEAREST_DEPOT : ODATF_SERVICE_ONLY;
		switch (McpChoiceArg(DEPOT_CHOICES, args.Str("depot_action", "always go"))) {
			case DA_SERVICE: type.Set(OrderDepotTypeFlag::Service); break;
			case DA_STOP: action |= ODATFB_HALT; break;
			case DA_UNBUNCH: action |= ODATFB_UNBUNCH; break;
			case DA_SELL: action |= ODATFB_HALT | ODATFB_SELL; break;
			default: break;
		}
		order.MakeGoToDepot(destination, type, ONSF_STOP_EVERYWHERE, action);
	}

	CheckOrderArguments(args, v, order);
	if (!order.IsGotoOrder()) {
		if (args.Has("non_stop")) throw McpToolError{"Only orders to stations, waypoints and depots have 'non_stop'"};
		return order;
	}
	if (!v->IsGroundVehicle() && args.Bool("non_stop", false)) throw McpToolError{"Only trains and road vehicles have 'non_stop'"};

	const bool non_stop = NonStopArg(args, v);
	order.SetNonStopType(non_stop ? ONSF_NO_STOP_AT_INTERMEDIATE_STATIONS : ONSF_STOP_EVERYWHERE);
	if (order.IsType(OT_GOTO_WAYPOINT) && non_stop) order.SetNonStopType(ONSF_NO_STOP_AT_ANY_STATION);
	if (order.IsType(OT_GOTO_STATION)) {
		if (!args.Bool("stop_here", true)) order.SetNonStopType(non_stop ? ONSF_NO_STOP_AT_ANY_STATION : ONSF_NO_STOP_AT_DESTINATION_STATION);
		order.SetLoadType(McpChoiceArg(LOAD_CHOICES, args.Str("load", "if available")));
		order.SetUnloadType(McpChoiceArg(UNLOAD_CHOICES, args.Str("unload", "if accepted")));
		order.SetStopLocation(v->type == VehicleType::Train ? _settings_client.gui.stop_location : OrderStopLocation::FarEnd);
		if (args.Has("platform_position")) order.SetStopLocation(McpChoiceArg(PLATFORM_CHOICES, args.Str("platform_position")));
	}
	return order;
}

/** Describe the orders of a vehicle after they were changed. */
static void DescribeOrders(McpJson &json, VehicleID id)
{
	const Vehicle *v = Vehicle::GetIfValid(id);
	if (v == nullptr) return;
	json["number_of_orders"] = v->GetNumOrders();
	if (v->IsOrderListShared()) json["shared_by_vehicles"] = v->orders->GetNumVehicles();
}

/** Describe some orders of a vehicle after they were added or changed, and how many vehicles have them. */
static void DescribeChangedOrders(McpJson &json, VehicleID id, const std::vector<VehicleOrderID> &indices)
{
	DescribeOrders(json, id);
	const Vehicle *v = Vehicle::GetIfValid(id);
	if (v == nullptr) return;
	json["vehicles_with_these_orders"] = v->orders == nullptr ? 1 : v->orders->GetNumVehicles();
	McpJson all = McpOrdersToJson(v);
	McpJson orders = McpJson::array();
	for (VehicleOrderID index : indices) {
		if (index >= all.size()) continue;
		McpJson order = {{"order_index", index}};
		order.update(all[index]);
		orders.push_back(std::move(order));
	}
	json["orders"] = std::move(orders);
}

/** What a new order needs after it was inserted. */
struct NewOrderDetails {
	OrderChanges changes;
	std::optional<VehicleOrderID> jump_to; ///< Order to jump to, in the list with all new orders.
};

static McpGameAction AddOrders(const McpArgs &args)
{
	const Vehicle *v = McpVehicleArg(args);
	const VehicleOrderID old_count = v->GetNumOrders();
	const int64_t position = args.Int("position", old_count);
	if (position > old_count) throw McpToolError{fmt::format("The vehicle has {} orders, so the position can be at most {}", old_count, old_count)};

	McpGameAction action;
	/* Appended orders have no index, so that orders which the player adds at the same time do not matter. */
	const bool append = !args.Has("position");
	const VehicleOrderID index = append ? INVALID_VEH_ORDER_ID : static_cast<VehicleOrderID>(position);
	const size_t new_count = args.List("orders").size();
	std::vector<NewOrderDetails> details;
	for (const auto &item : args.List("orders")) {
		const McpArgs entry{item};
		const std::string where = fmt::format("orders[{}]", details.size());
		try {
			const Order order = MakeOrder(entry, v);
			NewOrderDetails &detail = details.emplace_back(GetOrderChanges(entry, v, order, true), std::nullopt);
			if (entry.Has("jump_to")) {
				const int64_t target = entry.Int("jump_to", 0);
				if (target >= static_cast<int64_t>(old_count + new_count)) throw McpToolError{fmt::format("'jump_to' can be at most {}, the last order after all are added", old_count + new_count - 1)};
				if (target == static_cast<int64_t>(position + details.size() - 1)) throw McpToolError{"An order cannot jump to itself"};
				detail.jump_to = static_cast<VehicleOrderID>(target);
			}
			action.AddPayload<Commands::InsertOrder>(TileIndex{0}, false, InsertOrderCmdData(v->index, index, order));
			action.steps.back().what = where;
		} catch (const McpToolError &e) {
			throw McpToolError{fmt::format("{}: {}", where, e.message)};
		}
	}
	/* In the middle, the last one comes first and all get the same index, so that each is possible without the ones before it, as an estimate needs. */
	if (!append) std::ranges::reverse(action.steps);

	if (std::ranges::any_of(details, [](const NewOrderDetails &d) { return !d.changes.empty() || d.jump_to.has_value(); })) {
		action.then = [id = v->index, details = std::move(details), append, old_count, position](McpGameAction &a, const std::vector<CommandCost> &results) {
			for (size_t i = 0; i < details.size(); i++) {
				VehicleOrderID index = static_cast<VehicleOrderID>(position + i);
				if (append) index = results[i].GetResultData<VehicleOrderID>().value_or(index);
				const std::string where = fmt::format("orders[{}].", i);
				if (details[i].jump_to.has_value()) {
					/* The new orders can have come later than expected, if the player has added others. */
					VehicleOrderID target = *details[i].jump_to;
					if (append && target >= old_count) target = results[target - old_count].GetResultData<VehicleOrderID>().value_or(target);
					AddOrderChange(a, id, index, {"jump_to", MOF_COND_DESTINATION, target}, where);
				}
				for (const OrderChange &change : details[i].changes) AddOrderChange(a, id, index, change, where);
			}
		};
	}
	action.describe = [id = v->index, append, position, new_count](McpJson &json, const std::vector<CommandCost> &results) {
		std::vector<VehicleOrderID> indices;
		for (size_t i = 0; i < std::min(new_count, results.size()); i++) {
			const VehicleOrderID expected = static_cast<VehicleOrderID>(position + i);
			indices.push_back(append ? results[i].GetResultData<VehicleOrderID>().value_or(expected) : expected);
		}
		DescribeChangedOrders(json, id, indices);
	};
	return action;
}

/** Get the index of an order of a vehicle. */
VehicleOrderID McpOrderArg(const McpArgs &args, const char *name, const Vehicle *v)
{
	const int64_t index = args.Int(name, 0);
	if (index >= v->GetNumOrders()) throw McpToolError{fmt::format("The vehicle has {} orders, and the first one has the index 0", v->GetNumOrders())};
	return static_cast<VehicleOrderID>(index);
}

static McpGameAction EditOrder(const McpArgs &args)
{
	const Vehicle *v = McpVehicleArg(args);
	const VehicleID id = v->index;
	const VehicleOrderID index = McpOrderArg(args, "order_index", v);

	OrderChanges changes = GetOrderChanges(args, v, *v->GetOrder(index), false);
	if (args.Has("jump_to")) {
		const VehicleOrderID target = McpOrderArg(args, "jump_to", v);
		if (target == index) throw McpToolError{"An order cannot jump to itself"};
		changes.insert(changes.begin(), {"jump_to", MOF_COND_DESTINATION, target});
	}
	std::optional<VehicleOrderID> move_to;
	if (args.Has("move_to")) {
		if (const VehicleOrderID target = McpOrderArg(args, "move_to", v); target != index) move_to = target;
	}
	if (changes.empty() && !args.Has("move_to")) throw McpToolError{"Give at least one thing to change"};
	if (changes.empty() && !move_to.has_value()) throw McpToolError{"The order is already at this index"};

	auto add_move = [id, index, move_to](McpGameAction &a) {
		if (!move_to.has_value()) return;
		a.Add<Commands::MoveOrder>(TileIndex{0}, false, id, index, *move_to, uint16_t{1});
		a.steps.back().what = "move_to";
	};
	/* What depends on other changes comes after them, and is not a part of estimates. Moving comes last, as it changes the index. */
	const auto first_later = std::ranges::find(changes, true, &OrderChange::later);
	McpGameAction action;
	for (auto it = changes.begin(); it != first_later; ++it) AddOrderChange(action, id, index, *it, {});
	if (first_later == changes.end()) {
		add_move(action);
	} else {
		action.then = [id, index, add_move, later = OrderChanges(first_later, changes.end())](McpGameAction &a, const std::vector<CommandCost> &) {
			for (const OrderChange &change : later) AddOrderChange(a, id, index, change, {});
			add_move(a);
		};
	}
	action.describe = [id, index, move_to](McpJson &json, const std::vector<CommandCost> &) {
		DescribeChangedOrders(json, id, {json.value("done", false) ? move_to.value_or(index) : index});
	};
	return action;
}

static McpGameAction DeleteOrders(const McpArgs &args)
{
	const Vehicle *v = McpVehicleArg(args);
	const bool all = args.Bool("all", false);
	if (all == args.Has("order_index")) throw McpToolError{"Give either 'order_index' or 'all'"};

	McpGameAction action;
	action.Add<Commands::DeleteOrder>(TileIndex{0}, false, v->index, all ? INVALID_VEH_ORDER_ID : McpOrderArg(args, "order_index", v));
	action.describe = [id = v->index](McpJson &json, const std::vector<CommandCost> &) { DescribeOrders(json, id); };
	return action;
}

/* ---- Orders of another vehicle ---- */

/** A change of the orders of a vehicle which waits until it has unloaded. */
struct PendingOrderChange {
	VehicleID vehicle;
	VehicleID from;
	bool share;
	std::optional<VehicleOrderID> start_at;
	std::string error{}; ///< Why it was not possible; empty while it waits.
};

/** The changes which wait, for the game and the company they were made in. */
static struct {
	std::vector<PendingOrderChange> changes;
	std::unique_ptr<McpToolJob> job; ///< The change which is being made now.
	VehicleID job_vehicle;
	CompanyID company;
	bool networking;
	int64_t game;                    ///< When the game was started or loaded.
} _pending_orders;

/** Get what tells the current game from another one. */
static int64_t GameStartTime()
{
	return _game_session_stats.start_time.has_value() ? _game_session_stats.start_time->NanosecondsSinceEpoch() : 0;
}

/** Forget changes of another game or another company. */
static void CheckPendingOrders()
{
	auto &p = _pending_orders;
	if (p.changes.empty() && p.job == nullptr) return;
	if (McpIsGameReadable() && p.company == _local_company && p.networking == _networking && p.game == GameStartTime()) return;
	p.job.reset();
	p.changes.clear();
}

/** Describe the change of the orders of a vehicle which waits, null if there is none. */
McpJson McpPendingOrderChange(const Vehicle *v)
{
	CheckPendingOrders();
	auto it = std::ranges::find(_pending_orders.changes, v->index, &PendingOrderChange::vehicle);
	if (it == _pending_orders.changes.end()) return nullptr;
	McpJson json = {{"action", it->share ? "share" : "copy"}, {"from_vehicle_id", it->from.base()}, {"when", "empty"}};
	if (it->start_at.has_value()) json["start_at_index"] = *it->start_at;
	if (!it->error.empty()) json["error"] = it->error;
	return json;
}

/** Add the commands with which a vehicle gets the orders of another one. */
static void AddCloneOrders(McpGameAction &action, VehicleID id, VehicleID from_id, bool share, std::function<bool()> skip = {})
{
	action.Add<Commands::CloneOrder>(TileIndex{0}, false, share ? CO_SHARE : CO_COPY, id, from_id);
	action.steps.back().what = McpWhatVehicle(id);
	action.steps.back().needed = [id, from_id, share, skip = std::move(skip)]() {
		if (skip && skip()) return false;
		const Vehicle *v = Vehicle::GetIfValid(id);
		const Vehicle *from = Vehicle::GetIfValid(from_id);
		return !share || v == nullptr || from == nullptr || v->FirstShared() != from->FirstShared();
	};
}

/** Add the command to let a vehicle go on with an order. */
static void AddSkipToOrder(McpGameAction &action, VehicleID id, VehicleOrderID index)
{
	action.Add<Commands::SkipToOrder>(TileIndex{0}, false, id, index);
	action.steps.back().what = McpWhatVehicle(id);
	action.steps.back().needed = [id, index]() {
		const Vehicle *v = Vehicle::GetIfValid(id);
		return v == nullptr || v->cur_implicit_order_index != index;
	};
}

/** Give vehicles their new orders once they have unloaded. Has to be called regularly while the game state is not being changed. */
void McpRunPendingOrders()
{
	auto &p = _pending_orders;
	if (p.changes.empty()) return;
	CheckPendingOrders();

	if (p.job != nullptr) {
		std::string error;
		try {
			if (!p.job->Step(std::chrono::steady_clock::now())) return;
			error = p.job->result.value("error", "");
		} catch (const McpToolError &e) {
			error = e.message;
		}
		p.job.reset();
		auto it = std::ranges::find(p.changes, p.job_vehicle, &PendingOrderChange::vehicle);
		if (it == p.changes.end()) return;
		it->error = error;
		if (error.empty()) p.changes.erase(it);
		return;
	}

	std::erase_if(p.changes, [](const PendingOrderChange &c) {
		const Vehicle *v = Vehicle::GetIfValid(c.vehicle);
		return v == nullptr || !v->IsPrimaryVehicle() || v->owner != _local_company;
	});
	for (PendingOrderChange &c : p.changes) {
		if (!c.error.empty()) continue;
		const Vehicle *v = Vehicle::Get(c.vehicle);
		if (McpVehicleCarried(v) != 0) continue;
		const Vehicle *from = Vehicle::GetIfValid(c.from);
		if (from == nullptr || !from->IsPrimaryVehicle() || from->type != v->type) {
			c.error = "The vehicle which had the orders is gone";
			continue;
		}
		McpGameAction action;
		AddCloneOrders(action, c.vehicle, c.from, c.share);
		if (c.start_at.has_value()) {
			action.then = [id = c.vehicle, index = *c.start_at](McpGameAction &a, const std::vector<CommandCost> &) { AddSkipToOrder(a, id, index); };
		}
		p.job = McpStartAction(std::move(action));
		p.job_vehicle = c.vehicle;
		return;
	}
}

/** Whether two vehicles have the same orders, so that the game keeps the current order when one gets those of the other. */
static bool HaveEqualOrders(const Vehicle *a, const Vehicle *b)
{
	if (a->GetNumOrders() != b->GetNumOrders()) return false;
	for (VehicleOrderID i = 0; i < a->GetNumOrders(); i++) {
		if (!a->GetOrder(i)->Equals(*b->GetOrder(i))) return false;
	}
	return true;
}

/** Add copies of orders to those which vehicles have. */
static McpGameAction InsertOrders(const McpArgs &args, const Vehicle *from, const std::vector<VehicleID> &ids)
{
	McpGameAction action;
	std::vector<const Vehicle *> lists;
	for (VehicleID id : ids) {
		const Vehicle *v = Vehicle::Get(id);
		if (v->FirstShared() == from->FirstShared()) throw McpToolError{fmt::format("Vehicle {} shares its orders with the vehicle {}", id.base(), from->index.base())};
		if (std::ranges::find(lists, v->FirstShared()) != lists.end()) throw McpToolError{fmt::format("Vehicle {} shares its orders with another one in the list, and they would be inserted twice", id.base())};
		lists.push_back(v->FirstShared());
		const int64_t position = args.Int("position", v->GetNumOrders());
		if (position > v->GetNumOrders()) throw McpToolError{fmt::format("Vehicle {} has {} orders, so the position can be at most that", id.base(), v->GetNumOrders())};
		action.Add<Commands::InsertOrdersFromVeh>(TileIndex{0}, false, id, from->index, static_cast<VehicleOrderID>(position));
		action.steps.back().what = McpWhatVehicle(id);
	}
	action.describe = [id = ids.front()](McpJson &json, const std::vector<CommandCost> &) { DescribeOrders(json, id); };
	return action;
}

static McpGameAction ShareOrCopyOrders(const McpArgs &args)
{
	const Vehicle *from = McpVehicleArg(args, "from_vehicle_id");
	const std::string name = args.Str("action");
	const bool share = name == "share";
	const bool insert = name == "insert";
	if (args.Has("position") && !insert) throw McpToolError{"Only 'insert' has a 'position'"};
	if (insert && (args.Has("start_at_index") || args.Has("when"))) throw McpToolError{"Only 'share' and 'copy' have 'start_at_index' and 'when'"};
	const std::vector<VehicleID> ids = McpVehiclesArg(args);
	for (VehicleID id : ids) {
		const Vehicle *v = Vehicle::Get(id);
		if (v == from) throw McpToolError{"A vehicle cannot get its own orders: take 'from_vehicle_id' out of 'vehicle_ids'"};
		if (v->type != from->type) throw McpToolError{fmt::format("Vehicle {} is of another type", id.base())};
	}
	if (insert) return InsertOrders(args, from, ids);

	/** What is known of a vehicle before its orders are replaced. */
	struct Before {
		VehicleID id;
		VehicleOrderID index;
		bool waits = false; ///< It has to unload first.
	};
	struct State {
		std::vector<Before> vehicles;

		bool Waits(VehicleID id) const { return std::ranges::find(this->vehicles, id, &Before::id)->waits; }
	};
	auto state = std::make_shared<State>();
	for (VehicleID id : ids) state->vehicles.push_back({id, Vehicle::Get(id)->cur_real_order_index});
	std::optional<VehicleOrderID> start_at;
	if (args.Has("start_at_index")) start_at = McpOrderArg(args, "start_at_index", from);
	const bool when_empty = args.Str("when", "now") == "empty";

	McpGameAction action;
	for (VehicleID id : ids) AddCloneOrders(action, id, from->index, share, [state, id]() { return state->Waits(id); });

	/* A new call replaces what an earlier one has left to do. */
	action.begin = [state, start_at, when_empty, share, from_id = from->index]() {
		auto &p = _pending_orders;
		CheckPendingOrders();
		for (Before &b : state->vehicles) {
			const Vehicle *v = Vehicle::GetIfValid(b.id);
			if (v == nullptr) continue;
			if (p.job != nullptr && p.job_vehicle == b.id) p.job.reset();
			std::erase_if(p.changes, [&b](const PendingOrderChange &c) { return c.vehicle == b.id; });
			b.waits = when_empty && McpVehicleCarried(v) != 0;
			if (b.waits) p.changes.push_back({b.id, from_id, share, start_at});
		}
		p.company = _local_company;
		p.networking = _networking;
		p.game = GameStartTime();
	};
	if (start_at.has_value()) {
		action.then = [state, start_at](McpGameAction &a, const std::vector<CommandCost> &) {
			for (const Before &b : state->vehicles) {
				if (!b.waits) AddSkipToOrder(a, b.id, *start_at);
			}
		};
	}
	action.describe_estimate = [ids, from_id = from->index, start_at, when_empty](McpJson &json) {
		const Vehicle *from = Vehicle::GetIfValid(from_id);
		McpJson list = McpJson::array();
		for (VehicleID id : ids) {
			const Vehicle *v = Vehicle::GetIfValid(id);
			if (v == nullptr || from == nullptr) continue;
			McpJson item = {{"id", id.base()}, {"order_index_before", v->cur_real_order_index}, {"order_index_kept", !start_at.has_value() && HaveEqualOrders(v, from)}};
			if (when_empty && McpVehicleCarried(v) != 0) item["waits_until_empty"] = true;
			list.push_back(std::move(item));
		}
		json["vehicles"] = std::move(list);
	};
	action.describe = [state, from_id = from->index](McpJson &json, const std::vector<CommandCost> &) {
		DescribeOrders(json, from_id);
		McpJson list = McpJson::array();
		bool any_waits = false;
		for (const Before &b : state->vehicles) {
			const Vehicle *v = Vehicle::GetIfValid(b.id);
			if (v == nullptr) continue;
			if (b.waits) {
				any_waits = true;
				list.push_back({{"id", b.id.base()}, {"waits_until_empty", true}});
			} else {
				list.push_back({{"id", b.id.base()}, {"order_index_before", b.index}, {"order_index", v->cur_real_order_index}, {"order_index_kept", v->cur_real_order_index == b.index}});
			}
		}
		json["vehicles"] = std::move(list);
		if (any_waits) json["note"] = "Vehicles with cargo keep their orders until they have unloaded; get_vehicle shows pending_order_change until then. This is lost when the player leaves the game";
	};
	return action;
}

static McpGameAction SkipToOrder(const McpArgs &args)
{
	if (args.Has("vehicle_id") == args.Has("vehicle_ids")) throw McpToolError{"Give either 'vehicle_id' or 'vehicle_ids'"};
	const bool single = args.Has("vehicle_id");
	const std::vector<VehicleID> ids = single ? std::vector<VehicleID>{McpVehicleArg(args)->index} : McpVehiclesArg(args);

	McpGameAction action;
	VehicleOrderID index = 0;
	for (VehicleID id : ids) {
		const Vehicle *v = Vehicle::Get(id);
		if (args.Int("order_index", 0) >= v->GetNumOrders()) throw McpToolError{fmt::format("The vehicle {} has {} orders, and the first one has the index 0", id.base(), v->GetNumOrders())};
		index = McpOrderArg(args, "order_index", v);
		AddSkipToOrder(action, id, index);
	}
	action.describe = [ids, single](McpJson &json, const std::vector<CommandCost> &) {
		McpJson list = McpJson::array();
		for (VehicleID id : ids) {
			const Vehicle *v = Vehicle::GetIfValid(id);
			if (v == nullptr) continue;
			McpJson item = {{"id", id.base()}, {"current_order_index", v->cur_real_order_index}, {"status", McpVehicleStatus(v)}};
			if (single) {
				item.erase("id");
				json.update(item);
			} else {
				list.push_back(std::move(item));
			}
		}
		if (!single) json["vehicles"] = std::move(list);
	};
	return action;
}

static McpGameAction EditOrderList(const McpArgs &args)
{
	const Vehicle *v = McpVehicleArg(args);
	const VehicleID id = v->index;
	const std::string name = args.Str("action");
	if (args.Has("order_index") != (name == "duplicate")) throw McpToolError{"'order_index' is needed for 'duplicate', and only for this"};
	if (v->orders == nullptr) throw McpToolError{"The vehicle has no orders"};

	McpGameAction action;
	if (name == "reverse") {
		if (v->GetNumOrders() < 2) throw McpToolError{"Only two or more orders can be reversed"};
		action.Add<Commands::ReverseOrderList>(TileIndex{0}, false, id, ReverseOrderOperation::Reverse);
	} else if (name == "append reversed") {
		if (v->GetNumOrders() < 3) throw McpToolError{"The way back needs at least three orders, as the first and the last one are not repeated"};
		if (v->HasConditionalOrder()) throw McpToolError{"The way back cannot be added to a list with conditional orders"};
		action.Add<Commands::ReverseOrderList>(TileIndex{0}, false, id, ReverseOrderOperation::AppendReversed);
	} else if (name == "duplicate") {
		const VehicleOrderID index = McpOrderArg(args, "order_index", v);
		if (v->GetOrder(index)->IsType(OT_IMPLICIT)) throw McpToolError{"The game has added this order itself, so it cannot be duplicated"};
		action.Add<Commands::DuplicateOrder>(TileIndex{0}, false, id, index);
	}
	if (args.Has("route_colour")) {
		action.Add<Commands::SetRouteOverlayColour>(TileIndex{0}, false, id, static_cast<Colours>(McpIndexOf(MCP_COLOURS, args.Str("route_colour"))));
		action.steps.back().what = "route_colour";
	}
	if (action.steps.empty()) throw McpToolError{"Give at least one of 'action' and 'route_colour'"};
	action.describe = [id](McpJson &json, const std::vector<CommandCost> &) { DescribeOrders(json, id); };
	return action;
}

/* ---- Other destinations ---- */

/** A destination which vehicles have in their orders. */
struct OrderDestination {
	OrderType type;
	DestinationID id;
};

/** Read one of the two destinations. */
static OrderDestination DestinationArg(const McpArgs &args, VehicleType type, const std::string &prefix)
{
	const std::string station = prefix + "station_id", x = prefix + "depot_x", y = prefix + "depot_y";
	const bool depot = args.Has(x.c_str()) || args.Has(y.c_str());
	if (depot == args.Has(station.c_str())) throw McpToolError{fmt::format("Give either '{}', or '{}' with '{}'", station, x, y)};
	if (depot) {
		const TileIndex tile = McpTileArg(args, x.c_str(), y.c_str());
		if (!IsDepotTile(tile) || GetDepotVehicleType(tile) != type) throw McpToolError{fmt::format("There is no depot or hangar for this type of vehicles at ({}, {})", TileX(tile), TileY(tile))};
		return {OT_GOTO_DEPOT, GetDepotDestinationIndex(tile)};
	}
	const StationID id(static_cast<uint16_t>(args.Int(station.c_str(), 0)));
	const BaseStation *st = BaseStation::GetIfValid(id);
	if (st == nullptr) throw McpToolError{fmt::format("There is no station or waypoint with id {}", id.base())};
	return {Station::IsExpected(st) ? OT_GOTO_STATION : OT_GOTO_WAYPOINT, id};
}

/** Count the vehicles of the company which have a destination in their orders. */
static uint CountVehicles(VehicleType type, const VehicleListCargoFilter &filter, const OrderDestination &destination)
{
	uint count = 0;
	for (const Vehicle *v : Vehicle::IterateTypeFrontOnly(type)) {
		if (v->owner != _local_company || !v->IsPrimaryVehicle() || !filter.Matches(v)) continue;
		for (const Order *order : v->Orders()) {
			if (!order->IsType(destination.type) || order->GetDestination() != destination.id || (destination.type == OT_GOTO_DEPOT && (order->GetDepotActionType() & ODATFB_NEAREST_DEPOT))) continue;
			count++;
			break;
		}
	}
	return count;
}

static McpGameAction ReplaceDestination(const McpArgs &args)
{
	const VehicleType type = *McpVehicleTypeArg(args);
	const OrderDestination from = DestinationArg(args, type, "from_");
	const OrderDestination to = DestinationArg(args, type, "to_");
	if (from.type != to.type) throw McpToolError{"Both have to be stations, both waypoints, or both depots"};
	if (from.id == to.id) throw McpToolError{"Both are the same"};
	if (to.type != OT_GOTO_DEPOT) {
		const BaseStation *st = BaseStation::Get(to.id.ToStationID());
		bool usable = false;
		switch (type) {
			case VehicleType::Train: usable = st->facilities.Test(StationFacility::Train); break;
			case VehicleType::Road: usable = st->facilities.Any({StationFacility::BusStop, StationFacility::TruckStop}); break;
			case VehicleType::Ship: usable = st->facilities.Test(StationFacility::Dock); break;
			case VehicleType::Aircraft: usable = st->facilities.Test(StationFacility::Airport); break;
			default: break;
		}
		if (!usable) throw McpToolError{fmt::format("The new destination is not for vehicles of the type '{}'", McpVehicleTypeName(type))};
	}
	const std::optional<CargoType> cargo = McpCargoArg(args);
	const VehicleListCargoFilter filter = cargo.has_value() ? VehicleListCargoFilter{*cargo} : VehicleListCargoFilter{};
	const uint before = CountVehicles(type, filter, from);
	if (before == 0) throw McpToolError{"No vehicle of the company has the old destination in its orders"};

	McpGameAction action;
	action.Add<Commands::MassChangeOrder>(TileIndex{0}, false, from.id, type, from.type, filter, to.id);
	action.describe_estimate = [before](McpJson &json) {
		json["vehicles"] = before;
		json["note"] = "Orders of vehicles which cannot use the new destination will stay as they are";
	};
	/* The command does not tell when it leaves out vehicles, for example buses when the new station only has a lorry stop. */
	action.describe = [=](McpJson &json, const std::vector<CommandCost> &) {
		const uint left = CountVehicles(type, filter, from);
		json["vehicles_changed"] = before - std::min(before, left);
		if (left == 0) return;
		json["vehicles_not_changed"] = left;
		json["note"] = "Some vehicles cannot use the new destination, their orders are as before";
	};
	return action;
}

/* ---- List of tools ---- */

/** Get the parameters which describe a condition. */
static std::vector<McpParam> ConditionParams()
{
	std::vector<std::string_view> names;
	for (const ConditionKind &kind : CONDITION_KINDS) names.push_back(kind.name);
	return {
		{"variable", McpParamType::String, "What is checked. always: jump each time. Compared with 'value': load_percent, cargo_load_percent, cargo_waiting_amount, cargo_waiting_percent_of_capacity (of the vehicle), free_platforms, reliability_percent, max_reliability_percent (of the model), "
				"max_speed (in the unit of the player), age_years, remaining_years, counter, clock_minute, clock_hour, clock_time (1430 is 14:30), day_of_month, month, late_ticks and early_ticks (timetable). percent_of_times: jump in 'value' percent of the times. "
				"All others are true or not, see 'is': cargo_waiting, cargo_accepted, needs_service, driving_backwards (a train without a cab in front), slot_full, slot_empty, in_slot, in_slot_or_acquires_it (takes the slot if there is room), in_slot_group, "
				"departure_is_first, departure_is_last, departure_has_tag and departure_has_route ('value' is the tag from 1 to 4 or the id of the route)", true, std::move(names)},
		{"compare", McpParamType::String, "How the variable is compared with 'value': the vehicle jumps when 'variable compare value' is true", false, McpChoiceNames(COMPARE_CHOICES)},
		{"value", McpParamType::Integer, "The value to compare with", false, {}, 0, UINT16_MAX},
		{"is", McpParamType::Boolean, "Whether the vehicle jumps when this is true or when it is false, true by default"},
		McpCargoParam("Cargo of the conditions which begin with cargo_"),
		{"station_id", McpParamType::Integer, "Station where the cargo waits or is accepted, or whose platforms are counted", false, {}, 0, UINT16_MAX},
		{"via_station_id", McpParamType::Integer, "Only count waiting cargo whose next station is this one", false, {}, 0, UINT16_MAX},
		{"after_refit", McpParamType::Boolean, "Of cargo_waiting_percent_of_capacity: use the capacity which the vehicle would have after a refit to the cargo"},
		{"slot_id", McpParamType::Integer, "The slot, see list_slots", false, {}, 0, UINT16_MAX},
		{"slot_group_id", McpParamType::Integer, "The group of slots, see list_slots", false, {}, 0, UINT16_MAX},
		{"counter_id", McpParamType::Integer, "The counter, see list_counters", false, {}, 0, UINT16_MAX},
		{"schedule_index", McpParamType::Integer, "The dispatch schedule of the vehicle, 0 for the first one", false, {}, 0, UINT16_MAX},
		{"departure", McpParamType::String, "Which departure of the schedule, by default the one which this vehicle took last", false, McpChoiceNames(DEPARTURE_CHOICES)},
	};
}

void McpAddOrderTools(std::vector<McpToolDef> &tools)
{
	const McpParam vehicle_id{"vehicle_id", McpParamType::Integer, "Id of the vehicle", true};
	McpParam rule_cargo = McpCargoParam("The cargo");
	rule_cargo.required = true;
	std::vector<std::string_view> colours{NO_COLOUR};
	colours.insert(colours.end(), MCP_COLOURS.begin(), MCP_COLOURS.end());

	/* What both new and existing orders have. */
	const std::vector<McpParam> details{
		{"load", McpParamType::String, "How to load at a station, 'if available' by default. A full load waits until the vehicle is full", false, McpChoiceNames(LOAD_CHOICES)},
		{"unload", McpParamType::String, "How to unload at a station, 'if accepted' by default. 'transfer' leaves the cargo there for other vehicles", false, McpChoiceNames(UNLOAD_CHOICES)},
		{"load_by_cargo", McpParamType::List, "Other rules for single cargoes at a station; the cargoes which are not in the list keep 'load' and 'unload'", false, {}, 1, to_underlying(NUM_CARGO), {
			std::move(rule_cargo),
			{"load", McpParamType::String, "How to load it", false, McpChoiceNames(CARGO_LOAD_CHOICES)},
			{"unload", McpParamType::String, "How to unload it", false, McpChoiceNames(UNLOAD_CHOICES)},
		}},
		{"refit_to", McpParamType::String, "Refit the vehicle at this depot, or at this station if the model can do that: name or label of the cargo, 'any available' for the cargo which waits at the station, or 'none'. Of several refits for the cargo it takes the one which fits best to the present one, so a vehicle keeps its size"},
		{"refit_cargo", McpParamType::String, "The same as refit_to; also takes 'auto' for 'any available'"},
		{"depot_action", McpParamType::String, "What to do at a depot, 'always go' (for a service) by default. 'unbunch' waits there to spread the vehicles with the same orders", false, McpChoiceNames(DEPOT_CHOICES)},
		{"non_stop", McpParamType::Boolean, "Pass other stations on the way without stopping, only for trains and road vehicles; in new orders by default as in the settings of the player"},
		{"stop_here", McpParamType::Boolean, "Whether to stop at the station of this order, true by default. false: only go through it, for trains and road vehicles"},
		{"platform_position", McpParamType::String, "Where trains stop at the platform; 'through' moves a train which is longer than the platform on while it loads", false, McpChoiceNames(PLATFORM_CHOICES)},
		{"travel_direction", McpParamType::String, "Direction in which road vehicles drive through the stop or waypoint", false, McpChoiceNames(TRAVEL_CHOICES)},
		{"car_ferry", McpParamType::String, "Of road vehicles: wait at the stop and board a car ferry, or leave the ferry at this station", false, McpChoiceNames(FERRY_CHOICES)},
		{"reverse", McpParamType::Boolean, "Whether trains reverse at the waypoint"},
		{"condition", McpParamType::Object, "Makes a conditional order: the vehicle goes on with the order 'jump_to' when this is true, otherwise with the next one", false, {}, 0, INT32_MAX, ConditionParams()},
		{"slot_id", McpParamType::Integer, "Acquire or release this slot, see list_slots; needs 'slot_action'", false, {}, 0, UINT16_MAX},
		{"counter_id", McpParamType::Integer, "Change this counter, see list_counters; needs 'counter_action' and 'counter_value'", false, {}, 0, UINT16_MAX},
		{"counter_action", McpParamType::String, "How to change the counter", false, McpChoiceNames(COUNTER_CHOICES)},
		{"counter_value", McpParamType::Integer, "By how much, or to which value", false, {}, 0, UINT16_MAX},
		{"label", McpParamType::String, "A text in the list of orders, which does nothing"},
		{"colour", McpParamType::String, "Colour of the order in the list", false, std::move(colours)},
	};

	std::vector<McpParam> order{
		{"station_id", McpParamType::Integer, "Go to this station", false, {}, 0, UINT16_MAX},
		{"waypoint_id", McpParamType::Integer, "Go over this waypoint or buoy", false, {}, 0, UINT16_MAX},
		McpCoordinateParam("depot_x", "Go to the depot or hangar on this tile", false),
		McpCoordinateParam("depot_y", "See depot_x", false),
		{"nearest_depot", McpParamType::Boolean, "Go to the nearest depot"},
		{"jump_to", McpParamType::Integer, "Of a conditional order: index of the order to jump to, 0 for the first one, in the list as it is after all new orders were added", false, {}, 0, UINT16_MAX},
		{"slot_action", McpParamType::String, "Whether to acquire the slot, if there is room, or to release it", false, McpChoiceNames(SLOT_CHOICES)},
		{"release_slot_group_id", McpParamType::Integer, "Release all slots of this group, see list_slots", false, {}, 0, UINT16_MAX},
		{"show_via_id", McpParamType::Integer, "Show this station or waypoint as 'via' on departure boards", false, {}, 0, UINT16_MAX},
		{"hide_via_id", McpParamType::Integer, "Do not show this station or waypoint as 'via' on departure boards any more", false, {}, 0, UINT16_MAX},
	};
	order.insert(order.end(), details.begin(), details.end());
	McpAddActTool(tools, "add_orders", "Add orders",
			"Add one or more orders to a vehicle: to stations, waypoints or depots, conditional orders which jump to another order, orders which change slots and counters, and labels. The vehicle repeats its orders from the first to the last. Vehicles with shared orders all get them. "
			"The result has the new orders and the number of vehicles with these orders. Start a stopped vehicle afterwards with start_stop_vehicles. An estimate checks all arguments and whether the orders can be added.",
			{
				vehicle_id,
				{"orders", McpParamType::List, "The orders, each about one thing: a destination, a condition, a slot, a counter or a label", true, {}, 1, MAX_ORDERS, std::move(order)},
				{"position", McpParamType::Integer, "Index which the first new order gets, 0 for the start; by default they come after the existing orders", false, {}, 0, UINT16_MAX},
			}, AddOrders);

	std::vector<McpParam> edit{
		vehicle_id,
		{"order_index", McpParamType::Integer, "Index of the order, 0 for the first one", true, {}, 0, UINT16_MAX},
		{"jump_to", McpParamType::Integer, "Of a conditional order: index of the order to jump to, before 'move_to' moves anything", false, {}, 0, UINT16_MAX},
		{"move_to", McpParamType::Integer, "New index of the order", false, {}, 0, UINT16_MAX},
	};
	edit.insert(edit.end(), details.begin(), details.end());
	McpAddActTool(tools, "edit_order", "Change an order",
			"Change how a vehicle loads, unloads, stops or is refitted in one of its orders, the condition of a conditional order, other details, or move the order to another place in the list. What is not given stays as it is, but a new 'condition' replaces all of the old one. "
			"For another destination, add a new order and delete the old one, or use replace_destination. get_vehicle lists the orders. Changes all vehicles which share the orders.",
			std::move(edit), EditOrder);

	McpAddActTool(tools, "delete_orders", "Delete orders",
			"Delete one order, for all vehicles which share the orders, or all orders of one vehicle, which then does not share them any more.",
			{
				vehicle_id,
				{"order_index", McpParamType::Integer, "Index of the order, 0 for the first one", false, {}, 0, UINT16_MAX},
				{"all", McpParamType::Boolean, "Delete all orders of this vehicle"},
			}, DeleteOrders, true);

	McpAddActTool(tools, "share_or_copy_orders", "Share or copy orders",
			"Give vehicles the orders of another vehicle of the same type, in place of their own orders or in addition to them. When shared, a later change is a change for all of them. To stop sharing but keep the orders, copy them from a vehicle which shares them.",
			{
				McpVehicleIdsParam("Ids of the vehicles which get the orders"),
				{"from_vehicle_id", McpParamType::Integer, "Id of the vehicle which has the orders", true},
				{"action", McpParamType::String, "What to do: share or copy replace the orders, insert adds a copy to the existing orders", true, {"share", "copy", "insert"}},
				{"position", McpParamType::Integer, "Of insert: index which the first of these orders gets, by default they come after the existing orders", false, {}, 0, UINT16_MAX},
				{"start_at_index", McpParamType::Integer, "Of share and copy: index of the order with which the vehicles go on. By default they keep their current index if both lists are equal, otherwise they begin with the first order", false, {}, 0, UINT16_MAX},
				{"when", McpParamType::String, "Of share and copy: now is the default. empty: a vehicle with cargo keeps its orders until it has unloaded, so that none turns around with its cargo", false, {"now", "empty"}},
			}, ShareOrCopyOrders, true);

	McpAddActTool(tools, "skip_to_order", "Skip to an order",
			"Let vehicles go on with another one of their orders now. Only for these vehicles, also when they share their orders. If one is loading, it leaves the station.",
			{
				{"vehicle_id", McpParamType::Integer, "Id of the vehicle"},
				McpVehicleIdsParam("Instead of vehicle_id: ids of several vehicles", false),
				{"order_index", McpParamType::Integer, "Index of the order, 0 for the first one", true, {}, 0, UINT16_MAX},
			}, SkipToOrder);

	McpAddActTool(tools, "edit_order_list", "Change the list of orders",
			"Reverse the orders of a vehicle, add the way back, duplicate an order, or set the colour of the route. Changes all vehicles which share the orders.",
			{
				vehicle_id,
				{"action", McpParamType::String, "reverse: the last order comes first. append reversed: after A, B, C, D also go to C and B. duplicate: put a copy of an order behind it", false, {"reverse", "append reversed", "duplicate"}},
				{"order_index", McpParamType::Integer, "Of duplicate: index of the order, 0 for the first one", false, {}, 0, UINT16_MAX},
				{"route_colour", McpParamType::String, "Colour in which the map shows the route, white by default", false, MCP_COLOURS},
			}, EditOrderList);

	McpParam type{"type", McpParamType::String, "Type of the vehicles", true, MCP_VEHICLE_TYPES};
	McpAddActTool(tools, "replace_destination", "Replace a destination",
			"Replace a station, a waypoint or a depot by another one in the orders of all vehicles of the company, for example after a station was moved. Everything else in the orders stays as it is.",
			{
				std::move(type),
				{"from_station_id", McpParamType::Integer, "Id of the old station or waypoint", false, {}, 0, UINT16_MAX},
				{"to_station_id", McpParamType::Integer, "Id of the new one", false, {}, 0, UINT16_MAX},
				McpCoordinateParam("from_depot_x", "Tile of the old depot or hangar", false),
				McpCoordinateParam("from_depot_y", "See from_depot_x", false),
				McpCoordinateParam("to_depot_x", "Tile of the new depot or hangar", false),
				McpCoordinateParam("to_depot_y", "See to_depot_x", false),
				McpCargoParam("Only vehicles which carry this cargo"),
			}, ReplaceDestination, true);
}
