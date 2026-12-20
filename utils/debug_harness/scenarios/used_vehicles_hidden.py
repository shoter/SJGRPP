"""
Used vehicle window: the used vehicles of a model the company has hidden in the purchase window are not listed, the
'Show hidden' button lists them again and is remembered, and the list follows the model being hidden and shown while
the window is open. Hiding is only a filter of the window: the listings stay on the market.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import used_market as um  # noqa: E402
from used_vehicles import FULL_MARKET, TICKS_PER_DAY, listings, refill_market_until  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0},
    "vehicle": FULL_MARKET,
}
KIND = "road"


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "6262"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2 * TICKS_PER_DAY)

    buildable = {e["id"] for e in b.engines("road")}
    engine_type = {e["id"]: e["type"] for e in b.engines()}

    def road_listings(market=None):
        return [lst for lst in (market if market is not None else listings(b)) if engine_type.get(lst["engine"]) == "road"]

    # Two models are needed: one to hide and one that stays.
    ctx.check(refill_market_until(b, lambda market: len({lst["engine"] for lst in road_listings(market)} & buildable) >= 2),
              "market has used road vehicles of at least two models on sale")
    market = road_listings()
    by_id = {lst["id"]: lst for lst in market}
    all_ids = sorted(by_id)
    count = len(listings(b))

    def window():
        return sorted(um.windows(b)[um.VEHICLE_TYPES[KIND]]["listings"])

    state = um.open_window(b, KIND)
    ctx.check(not um.show_hidden(b, KIND), "'Show hidden' is off at first")
    ctx.check_eq(window(), all_ids, "nothing hidden: every used road vehicle is listed")

    # Select a used vehicle of a model that can be hidden: one that is on sale.
    row = next(i for i, lid in enumerate(state["listings"][:8]) if by_id[lid]["engine"] in buildable)
    state = um.select_row(b, KIND, row)
    ctx.check_eq(state["selected"], state["listings"][row], "a used vehicle of a model on sale is selected")
    engine = by_id[state["selected"]]["engine"]
    hidden_ids = sorted(lid for lid, lst in by_id.items() if lst["engine"] == engine)
    shown_ids = sorted(set(all_ids) - set(hidden_ids))
    ctx.check(len(shown_ids) > 0, "used vehicles of other models stay")

    # Hiding the model in the purchase window is this command.
    ctx.check(b.docmd("SetVehicleVisibility", 0, engine, True)["success"], f"hid model {engine}")
    b.wait_frames(3)
    ctx.check_eq(window(), shown_ids, f"the open window no longer lists the {len(hidden_ids)} used vehicle(s) of the hidden model")
    ctx.check_eq(len(listings(b)), count, "the hidden vehicles are still on the market")
    ctx.check_eq(um.windows(b)[um.VEHICLE_TYPES[KIND]]["selected"], 0, "the selected vehicle is deselected when its model is hidden")
    b.move(800, 400)  # no tooltip over the list
    b.wait_frames(2)
    ctx.screenshot(b, "used_road_hidden")

    ctx.check(um.show_hidden(b, KIND, True), "'Show hidden' button switched on")
    ctx.check_eq(window(), all_ids, "'Show hidden' lists the used vehicles of the hidden model again")
    b.move(800, 400)  # no tooltip over the list
    b.wait_frames(2)
    ctx.screenshot(b, "used_road_show_hidden")

    # The button is remembered per vehicle type when the window is opened again.
    b.close_window(um.WINDOW_CLASS, um.VEHICLE_TYPES[KIND])
    b.wait_frames(2)
    um.open_window(b, KIND)
    ctx.check(um.show_hidden(b, KIND), "'Show hidden' is still on in the reopened window")
    ctx.check_eq(window(), all_ids, "the reopened window lists the hidden vehicles")
    um.open_window(b, "train")
    ctx.check(not um.show_hidden(b, "train"), "'Show hidden' of another vehicle type is not changed")
    b.close_window(um.WINDOW_CLASS, um.VEHICLE_TYPES["train"])
    b.wait_frames(2)

    ctx.check(not um.show_hidden(b, KIND, False), "'Show hidden' button switched off")
    ctx.check_eq(window(), shown_ids, "the used vehicles of the hidden model are hidden again")

    ctx.check(b.docmd("SetVehicleVisibility", 0, engine, False)["success"], f"showed model {engine} again")
    b.wait_frames(3)
    ctx.check_eq(window(), all_ids, "showing the model lists its used vehicles again")
