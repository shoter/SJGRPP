/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file mcp_tools_wait.cpp Tool of the MCP server which waits until something happens in the game. */

#include "stdafx.h"
#include "mcp_tools_build.h"
#include "company_base.h"
#include "company_func.h"
#include "core/format.hpp"
#include "date_func.h"
#include "openttd.h"
#include "string_func.h"
#include "strings_func.h"
#include "vehicle_base.h"

#include <charconv>

#include "safeguards.h"

static constexpr int64_t DEFAULT_WAIT_SECONDS = 50; ///< Many clients give up after a minute.
static constexpr int64_t MAX_WAIT_SECONDS = 300;

static const std::vector<std::string_view> WAIT_EVENTS{"order", "unloaded", "in depot"};

/** Read a date in the form 1950-12-31. */
static CalTime::Date ParseDate(const std::string &text)
{
	uint parts[3];
	const char *pos = text.data();
	const char *const end = pos + text.size();
	bool valid = true;
	for (uint i = 0; i < 3 && valid; i++) {
		if (i != 0) valid = pos != end && *pos++ == '-';
		if (!valid) break;
		auto [next, error] = std::from_chars(pos, end, parts[i]);
		valid = error == std::errc{} && next != pos;
		pos = next;
	}
	static constexpr uint DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	valid = valid && pos == end && parts[0] <= static_cast<uint>(CalTime::MAX_YEAR.base()) && IsInsideMM(parts[1], 1, 13) && parts[2] >= 1;
	if (valid) {
		const bool leap_day = parts[1] == 2 && CalTime::IsLeapYear(CalTime::Year(parts[0]));
		valid = parts[2] <= DAYS[parts[1] - 1] + (leap_day ? 1 : 0);
	}
	if (!valid) throw McpToolError{fmt::format("'{}' is not a date, give it as year-month-day like '1950-12-31'", text)};
	return CalTime::ConvertYMDToDate(CalTime::Year(parts[0]), static_cast<CalTime::Month>(parts[1] - 1), static_cast<CalTime::Day>(parts[2]));
}

/** Waits for the first of several events. */
struct WaitJob final : McpToolJob {
	/** A vehicle which is watched. */
	struct Watched {
		VehicleID id;
		uint carried;                ///< Cargo when it was looked at the last time.
		bool has_unloaded = false;   ///< Whether the cargo became less.
		EconTime::Date last_service; ///< When it was in a depot before.
	};

	std::vector<Watched> vehicles;
	std::string event;
	std::optional<int64_t> order_index;
	std::optional<int64_t> money;
	std::optional<CalTime::Date> date;
	const CompanyID company = _local_company;
	const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
	std::chrono::seconds timeout;

	WaitJob(const McpArgs &args) : event(args.Str("vehicle_event")), order_index(args.OptInt("order_index")), money(args.OptInt("money_at_least")), timeout(args.Int("timeout_seconds", DEFAULT_WAIT_SECONDS))
	{
		if (args.Has("date")) this->date = ParseDate(args.Str("date"));
		if (this->money.has_value() && !Company::IsValidID(this->company)) throw McpToolError{"The player has no company, so 'money_at_least' cannot be used"};
		if (args.Has("vehicle_ids") != args.Has("vehicle_event")) throw McpToolError{"Give 'vehicle_ids' and 'vehicle_event' together"};
		if (this->order_index.has_value() != (this->event == "order")) throw McpToolError{"'order_index' is needed for the 'vehicle_event' 'order', and only for this"};
		if (!args.Has("vehicle_ids") && !this->money.has_value() && !this->date.has_value()) throw McpToolError{"Give at least one thing to wait for: 'vehicle_ids' with 'vehicle_event', 'money_at_least' or 'date'"};
		if (!args.Has("vehicle_ids")) return;

		for (const auto &item : args.List("vehicle_ids")) {
			const VehicleID id(static_cast<uint32_t>(item.get<int64_t>()));
			const Vehicle *v = Vehicle::GetIfValid(id);
			if (v == nullptr || v->type >= VehicleType::CompanyEnd || !v->IsPrimaryVehicle()) throw McpToolError{fmt::format("There is no vehicle with id {}, use list_vehicles", id.base())};
			if (this->order_index.has_value() && *this->order_index >= v->GetNumOrders()) throw McpToolError{fmt::format("The vehicle {} has {} orders, and the first one has the index 0", id.base(), v->GetNumOrders())};
			this->vehicles.push_back({id, McpVehicleCarried(v), false, v->date_of_last_service});
		}
	}

	/** Whether what is waited for has happened to a vehicle. */
	bool HasHappened(Watched &w, const Vehicle *v) const
	{
		if (this->event == "order") return v->cur_real_order_index == *this->order_index;
		if (this->event == "in depot") {
			/* A short service can begin and end between two frames. */
			return v->IsInDepot() || v->date_of_last_service != w.last_service;
		}

		const uint carried = McpVehicleCarried(v);
		if (carried < w.carried) w.has_unloaded = true;
		w.carried = carried;
		if (!w.has_unloaded) return false;
		for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
			if (u->vehicle_flags.Test(VehicleFlag::CargoUnloading)) return false;
		}
		return true;
	}

	/** Describe the state of the game after waiting. */
	void Finish(std::string_view what, const std::vector<VehicleID> &happened)
	{
		const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - this->started);
		this->result = {{"event", what}, {"waited_seconds", waited.count() / 100 / 10.0}, {"date", McpDate(CalTime::CurDate())}};
		if (const Company *c = Company::GetIfValid(this->company); c != nullptr) this->result["money"] = McpMoney(c->money);
		if (_pause_mode.Any()) this->result["paused"] = true;
		if (this->vehicles.empty()) return;

		static const nlohmann::json FIELDS = {{"fields", {"name", "status", "x", "y", "cargo", "destination"}}};
		McpJson list = McpJson::array();
		for (const Watched &w : this->vehicles) {
			const Vehicle *v = Vehicle::GetIfValid(w.id);
			if (v == nullptr || !v->IsPrimaryVehicle()) {
				list.push_back({{"id", w.id.base()}, {"gone", true}});
				continue;
			}
			McpJson json = McpVehicleBrief(v);
			McpKeepFields(json, McpArgs{FIELDS}, {});
			json["current_order_index"] = v->cur_real_order_index;
			json["event_happened"] = std::ranges::find(happened, w.id) != happened.end();
			list.push_back(std::move(json));
		}
		this->result["vehicles"] = std::move(list);
	}

	bool Step(std::chrono::steady_clock::time_point) override
	{
		std::vector<VehicleID> happened;
		bool gone = false;
		for (Watched &w : this->vehicles) {
			const Vehicle *v = Vehicle::GetIfValid(w.id);
			if (v == nullptr || !v->IsPrimaryVehicle()) {
				gone = true;
			} else if (this->HasHappened(w, v)) {
				happened.push_back(w.id);
			}
		}

		const Company *c = Company::GetIfValid(this->company);
		std::string_view what;
		if (!happened.empty()) {
			what = "vehicle";
		} else if (gone) {
			what = "vehicle is gone";
		} else if (this->money.has_value() && c != nullptr && McpMoney(c->money) >= *this->money) {
			what = "money";
		} else if (this->date.has_value() && CalTime::CurDate() >= *this->date) {
			what = "date";
		} else if (std::chrono::steady_clock::now() - this->started >= this->timeout) {
			what = "timeout";
		} else {
			return false;
		}
		this->Finish(what, happened);
		return true;
	}
};

static McpToolResult WaitFor(const McpArgs &args)
{
	return std::make_unique<WaitJob>(args);
}

/* ---- List of tools ---- */

void McpAddWaitTools(std::vector<McpToolDef> &tools)
{
	tools.push_back({"wait_for", "Wait",
			"Wait until something happens in the game, instead of asking again and again. Ends with the first event of any kind, or with the event 'timeout', and tells the new state of the vehicles, the money and the date. Events which are already true end it at once. The game goes on meanwhile.",
			{
				McpVehicleIdsParam("Vehicles to watch, needs 'vehicle_event'; one of them is enough", false),
				{"vehicle_event", McpParamType::String, "order: the vehicle goes on with the order 'order_index', so it is on the way there or already there. unloaded: it has unloaded cargo and is ready with it. in depot: it is in a depot", false, WAIT_EVENTS},
				{"order_index", McpParamType::Integer, "Index of the order, 0 for the first one", false, {}, 0, UINT16_MAX},
				{"money_at_least", McpParamType::Integer, "Until the company of the player has this much money", false, {}, INT64_MIN, INT64_MAX},
				{"date", McpParamType::String, "Until this date in the game, like '1950-12-31'"},
				{"timeout_seconds", McpParamType::Integer, fmt::format("Longest time to wait in real seconds, {} by default. Many clients end calls after 60 seconds: call again after a timeout", DEFAULT_WAIT_SECONDS), false, {}, 1, MAX_WAIT_SECONDS},
			}, WaitFor});
}
