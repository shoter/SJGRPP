/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_plan.h Construction plans of pasted railways, built by a paced queue of ordinary build commands. */

#ifndef RAIL_PLAN_H
#define RAIL_PLAN_H

#include "rail_copy_paste.h"
#include "economy_type.h"
#include "strings_type.h"
#include "command_type.h"

#include <memory>
#include <string>
#include <vector>

/** State of one piece of a plan. */
enum class RailPlanPieceState : uint8_t {
	Pending,  ///< Not built yet.
	InFlight, ///< Its command was sent and the result is not known yet.
	Done,     ///< Built, or it was there already.
	Failed,   ///< Its command failed.
};

/** State of a plan. */
enum class RailPlanState : uint8_t {
	Placed,          ///< Nothing built yet.
	Building,        ///< Its pieces are being sent.
	Paused,          ///< Stopped by the player, or a part of it is built and the rest waits.
	WaitingForMoney, ///< Stopped because the company cannot afford the next piece; resumes by itself.
	Done,            ///< All pieces are built.
	DoneWithFailures,///< All pieces were tried, some failed.
};

/** A piece of a plan, at its tile on the map. */
struct RailPlanPiece {
	RailLayoutPiece piece;
	TileIndex tile = INVALID_TILE;
	RailPlanPieceState state = RailPlanPieceState::Pending;
	bool wanted = false;           ///< Whether the piece is to be built now (all of the plan, or the part the player chose).
	Money estimate = 0;            ///< Estimated cost.
	StringID error = INVALID_STRING_ID; ///< Why it failed.
	EncodedString error_text;           ///< Why it failed, with the parameters of the message.
};

/** A construction plan: a pasted layout at a place on the map. */
struct RailPlan {
	uint32_t id = 0;
	std::string name;
	TileIndex origin = INVALID_TILE; ///< North corner.
	uint16_t w = 0;
	uint16_t h = 0;
	RailPlanState state = RailPlanState::Placed;
	std::vector<RailPlanPiece> pieces;

	uint CountState(RailPlanPieceState state) const;
	Money RemainingCost() const;
	bool Contains(TileIndex tile) const;
	void UpdateState();
};

/** How a piece is drawn in the overlay. */
enum class RailPlanMarkColour : uint8_t {
	Preview,  ///< The layout following the cursor of the paste tool.
	Pending,  ///< Not built yet.
	InFlight, ///< Being built.
	Failed,   ///< Failed.
};

/** A mark the overlay draws on a tile. */
struct RailPlanTileMark {
	RailPieceKind kind;
	Track track;           ///< Track to draw for tracks and the middle of bridges.
	bool whole_tile;       ///< Draw the tile outline (depots, tunnel and bridge ends, failed signals).
	RailPlanMarkColour colour;
};

/* Plans. */
const std::vector<std::unique_ptr<RailPlan>> &GetRailPlans();
RailPlan *GetRailPlan(uint32_t id);
RailPlan *PlaceRailPlan(const RailLayout &layout, TileIndex origin, std::string name);
void RemoveRailPlan(uint32_t id);
void StartRailPlan(uint32_t id);
void PauseRailPlan(uint32_t id);
void ResumeRailPlan(uint32_t id);
void RetryRailPlan(uint32_t id);
uint BuildRailPlanArea(TileIndex corner1, TileIndex corner2);
void ClearRailPlans();

/* Paste tool preview. */
void SetRailPastePreview(const RailLayout *layout);

/* Overlay. */
bool RailPlanOverlayActive();
void GetRailPlanTileMarks(TileIndex tile, TileIndex preview_origin, std::vector<RailPlanTileMark> &marks);

/* Queue. */
void RailPlansOnGameLoop();
void RailPlansOnCommandExecuted(Commands cmd, TileIndex tile, const struct CommandPayloadBase &payload, const CommandCost &res);
uint RailPlanCommandsInFlight();

/** Most commands of plans that may wait for their result at the same time in multiplayer. */
static constexpr uint RAIL_PLAN_MAX_IN_FLIGHT_NETWORK = 2;
/** Most commands of plans sent in one tick in single player. */
static constexpr uint RAIL_PLAN_MAX_PER_TICK_LOCAL = 8;
/** Ticks after which a sent command without an answer counts as lost. */
static constexpr uint RAIL_PLAN_COMMAND_TIMEOUT_TICKS = 740;
/** Ticks between checks whether a plan waiting for money can go on. */
static constexpr uint RAIL_PLAN_MONEY_RETRY_TICKS = 16;

/* GUI. */
void ShowRailPlansWindow(uint32_t select = 0);
void ShowRailPresetsWindow();
void InvalidateRailPlansWindow();

#endif /* RAIL_PLAN_H */
