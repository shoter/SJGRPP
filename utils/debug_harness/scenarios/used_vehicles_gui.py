"""
Used vehicle window: the discount of every listing follows from its price, the list can be sorted by discount in both
directions, and selecting a listing shows the details the purchase window shows plus those of the used vehicle, in a
panel that grows to fit them.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import used_market as um  # noqa: E402
from transport import Builder  # noqa: E402
from used_vehicles import BUY_PLAIN, FULL_MARKET, SELL_TO_USED_MARKET, TICKS_PER_DAY, buyable_listings, listings, refill_market_until  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0},
    "vehicle": FULL_MARKET,
}
LINE_HEIGHT = 10  # normal font, unscaled GUI


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "6262"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2 * TICKS_PER_DAY)

    engine_type = {e["id"]: e["type"] for e in b.engines()}
    kinds = {"train": "rail", "road": "road", "ship": "ship", "aircraft": "aircraft"}

    def discounts_of(kind):
        listed = um.prices(b)
        return {listed[lst["id"]]["discount"] for lst in listings(b) if engine_type.get(lst["engine"]) == kinds[kind]}

    # A list in which every vehicle has the same discount would be sorted whatever the window does.
    ctx.check(refill_market_until(b, lambda market: all(len(discounts_of(k)) >= 3 for k in kinds)),
              "market has listings with different discounts of every vehicle type")

    listed = um.prices(b)
    ctx.check_eq(len(listed), len(listings(b)), "every listing has a price and a discount")
    ctx.check(not um.discount_problems(listed),
              f"discount is the percentage off the price of a new vehicle, at most {um.MAX_DISCOUNT}% "
              f"({um.discount_problems(listed)[:3]})")
    ages = {lst["id"]: lst["age"] for lst in listings(b)}
    engines = {lst["id"]: lst["engine"] for lst in listings(b)}
    older_cheaper = all(listed[a]["discount"] <= listed[c]["discount"] for a in listed for c in listed
                        if engines[a] == engines[c] and ages[a] <= ages[c])
    ctx.check(older_cheaper, "an older vehicle of a model never has a smaller discount than a newer one")

    for kind in kinds:
        state = um.open_window(b, kind)
        of_kind = [lst["id"] for lst in listings(b) if engine_type.get(lst["engine"]) == kinds[kind]]
        ctx.check(sorted(state["listings"]) == sorted(of_kind), f"{kind}: the window lists every used vehicle of its type ({len(of_kind)})")
        ctx.check_eq(state["details_lines"], 0, f"{kind}: no details without a selected vehicle")

        state = um.sort_by(b, kind, "discount")
        ctx.check(state["sort"] == "discount" and not state["descending"], f"{kind}: sort criteria set to discount ({state['sort']})")
        ctx.check(um.is_sorted_by_discount(state, listed), f"{kind}: sorted by discount, smallest first")
        state = um.sort_by(b, kind, "discount", descending=True)
        ctx.check(um.is_sorted_by_discount(state, listed, descending=True), f"{kind}: sorted by discount, largest first")
        ctx.check(sorted(state["listings"]) == sorted(of_kind), f"{kind}: sorting keeps every listing")

        before = um.panel_height(b, kind)
        state = um.select_row(b, kind, 0)
        ctx.check_eq(state["selected"], state["listings"][0], f"{kind}: clicking the first row selects the largest discount")
        ctx.check(state["details_lines"] >= um.MIN_DETAILS_LINES,
                  f"{kind}: details show the purchase information and the used vehicle's own ({state['details_lines']} lines)")
        after = um.panel_height(b, kind)
        ctx.check(after >= before and after >= state["details_lines"] * LINE_HEIGHT,
                  f"{kind}: details panel is high enough for its text ({after}px for {state['details_lines']} lines)")
        ctx.screenshot(b, f"used_{kind}")

        # The sort criteria is remembered when the window is opened again.
        b.close_window(um.WINDOW_CLASS, um.VEHICLE_TYPES[kind])
        b.wait_frames(2)
        state = um.open_window(b, kind)
        ctx.check(state["sort"] == "discount" and state["descending"] and um.is_sorted_by_discount(state, listed, descending=True),
                  f"{kind}: reopened window is still sorted by discount")
        state = um.sort_by(b, kind, "name")
        ctx.check_eq(state["sort"], "name", f"{kind}: sort criteria set back to name")
        b.close_window(um.WINDOW_CLASS, um.VEHICLE_TYPES[kind])
        b.wait_frames(2)

    # A vehicle with a name and a previous owner has more details than fit the panel: the panel grows.
    b.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    txy = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]
    ox, oy = txy[0]
    txy.sort(key=lambda p: (p[0] - ox) ** 2 + (p[1] - oy) ** 2)
    depot = builder.build_road_route(txy[0], txy[1], vehicles=1).depot_tile
    listing = max(buyable_listings(b, depot), key=lambda lst: lst["age"])
    res = b.docmd("BuyUsedVehicle", depot, listing["id"], *BUY_PLAIN, 0)
    ctx.check(res["success"], f"bought a used road vehicle ({res.get('error')})")
    vid = int(res["result_data"])
    ctx.check(b.docmd("RenameVehicle", 0, vid, "Harness bus")["success"], "named the bought vehicle")
    ctx.check(b.docmd("SellVehicle", depot, vid, SELL_TO_USED_MARKET, 0)["success"], "sold it back to the market")
    sold = [lst for lst in listings(b) if lst["seller"] == 0]
    ctx.check(len(sold) == 1 and sold[0]["history"] == 1, f"the sold vehicle is listed with a previous owner ({sold})")
    resold = um.prices(b)[sold[0]["id"]]
    ctx.check_eq(resold["discount"], listed[listing["id"]]["discount"], "selling a vehicle back does not change its discount")

    um.open_window(b, "road")
    before = um.panel_height(b, "road")
    b.click_widget(um.WINDOW_CLASS, um.VEHICLE_TYPES["road"], um.uv_widget("WID_UV_FILTER"))
    b.text("Harness bus")
    b.wait_frames(3)
    state = um.windows(b)[um.VEHICLE_TYPES["road"]]
    ctx.check_eq(state["listings"], [sold[0]["id"]], "the name filter finds the named vehicle")
    state = um.select_row(b, "road", 0)
    ctx.check_eq(state["selected"], sold[0]["id"], "the named vehicle is selected")
    plain = um.MIN_DETAILS_LINES + 2  # name and the owner below "Previous owners:"
    ctx.check(state["details_lines"] >= plain, f"details include the name and the previous owner ({state['details_lines']} lines)")
    after = um.panel_height(b, "road")
    ctx.check(after > before and after >= state["details_lines"] * LINE_HEIGHT,
              f"details panel grew to fit the text ({before}px -> {after}px for {state['details_lines']} lines)")
    ctx.screenshot(b, "used_road_previous_owner")
    b.close_window(um.WINDOW_CLASS, um.VEHICLE_TYPES["road"])
    b.wait_frames(2)
    listed = um.prices(b)

    # Listings age at the start of the year: discounts grow, never shrink, and the open window follows.
    um.open_window(b, "road")
    um.sort_by(b, "road", "discount")
    b.step(367 * TICKS_PER_DAY)
    b.wait_frames(3)
    aged = um.prices(b)
    kept = [lid for lid in aged if lid in listed]
    ctx.check(len(kept) > 0 and all(aged[lid]["discount"] >= listed[lid]["discount"] for lid in kept),
              f"a year later no listing has a smaller discount ({len(kept)} listings kept)")
    ctx.check(not um.discount_problems(aged), "discounts still follow from the prices a year later")
    state = um.windows(b)[um.VEHICLE_TYPES["road"]]
    ctx.check(um.is_sorted_by_discount(state, aged) and set(state["listings"]) <= set(aged),
              "the open window is sorted by the new discounts")
