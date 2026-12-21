"""
Used vehicles bought with a schedule and a refit: the BuyUsedVehicle command copies or shares the orders of another
vehicle and refits to a cargo, a purchase whose schedule can't be given leaves the listing on the market, and the
used vehicle window of a depot has 'Shared', 'Copy schedule from' and 'Clear', and refits to the cargo it is filtered by.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import used_market as um  # noqa: E402
import vehicle_list as vl  # noqa: E402
from transport import Builder  # noqa: E402
from used_vehicles import FULL_MARKET, TICKS_PER_DAY, listings, refill_market_until  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0},
    "vehicle": FULL_MARKET,
}
PASSENGERS = 0
ROWS = 8  # the list of the window is created 8 rows high


def schedule_of(b, vehicle: int) -> dict:
    """The order list of a vehicle (None without orders) and the number of orders in it."""
    state = um.schedule_of(b, vehicle)
    return {"list": state["list"], "count": state["count"]}


def depot_widget(name: str) -> int:
    return vl.widget("depot_widget.h", "enum DepotWidgets", name)


def widgets(b, number: int) -> dict[int, dict]:
    return {w["index"]: w for w in b.widgets(um.WINDOW_CLASS, number)["widgets"]}


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "5151"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2 * TICKS_PER_DAY)

    b.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    txy = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]
    ox, oy = txy[0]
    txy.sort(key=lambda p: (p[0] - ox) ** 2 + (p[1] - oy) ** 2)
    route = builder.build_road_route(txy[0], txy[1], vehicles=1)
    depot, bus = route.depot_tile, route.vehicles[0]
    bus_schedule = schedule_of(b, bus)
    ctx.check_eq(bus_schedule["count"], 2, "the bus of the route has two orders")

    engines = {e["id"]: e for e in b.engines()}

    def market():
        """Listings that can be bought into the depot, split in buses and lorries."""
        cands = [lst for lst in listings(b) if lst["engine"] in engines and engines[lst["engine"]]["type"] == "road"]
        results = builder.test_many([("BuyUsedVehicle", depot, lst["id"], um.INVALID_CARGO, um.INVALID_VEHICLE, 0, 0) for lst in cands])
        ok = [lst for lst, res in zip(cands, results) if res.get("success")]
        buses = [lst for lst in ok if engines[lst["engine"]]["cargo"] == PASSENGERS]
        lorries = [lst for lst in ok if engines[lst["engine"]]["cargo"] != PASSENGERS]
        return buses, lorries

    ctx.check(refill_market_until(b, lambda _: len(market()[0]) >= 8 and len(market()[1]) >= 3),
              "the market offers used buses and lorries for the depot")
    buses, lorries = market()
    price = {lid: p["price"] for lid, p in um.prices(b).items()}

    def bought(res, what):
        ctx.check(res["success"], f"{what}: bought ({res.get('error')})")
        return int(res["result_data"])

    # ---- the command: no schedule, a copy, a shared schedule ----
    lst = buses.pop()
    res = um.buy(b, depot, lst["id"])
    plain = bought(res, "no schedule")
    ctx.check_eq(schedule_of(b, plain)["count"], 0, "no schedule: the vehicle has no orders")
    ctx.check_eq(res["cost"], price[lst["id"]], "no schedule, no refit: the vehicle costs its used price")

    lst = buses.pop()
    res = um.buy(b, depot, lst["id"], source=bus)
    copy = bought(res, "copied schedule")
    copy_schedule = schedule_of(b, copy)
    ctx.check_eq(copy_schedule["count"], 2, "copied schedule: the vehicle has the two orders of the bus")
    ctx.check(copy_schedule["list"] != bus_schedule["list"], "copied schedule: the orders are its own")
    ctx.check_eq(res["cost"], price[lst["id"]], "copied schedule: the schedule is free")

    lst = buses.pop()
    res = um.buy(b, depot, lst["id"], source=bus, share=True)
    shared = bought(res, "shared schedule")
    ctx.check_eq(schedule_of(b, shared), bus_schedule, "shared schedule: the vehicle shares the orders of the bus")
    ctx.check_eq(schedule_of(b, copy)["list"], copy_schedule["list"], "shared schedule: the copy bought before keeps its own orders")

    # ---- the command: refit (the original road vehicles can't be refitted, the cargo ships can) ----
    ship_depot = builder.build_ship_route(txy[0], vehicles=1).depot_tile
    cargoes = list(range(32))

    def refittable_ships():
        """(listing, default cargo, cargo, cost) of the used ships for which a refit is charged."""
        out = []
        prices = um.prices(b)
        for lst in listings(b):
            if lst["engine"] not in engines or engines[lst["engine"]]["type"] != "ship":
                continue
            default = engines[lst["engine"]]["cargo"]
            tests = builder.test_many([("BuyUsedVehicle", ship_depot, lst["id"], c, um.INVALID_VEHICLE, 0, 0) for c in cargoes])
            out += [(lst, default, c, r["cost"]) for c, r in zip(cargoes, tests)
                    if r.get("success") and c != default and r["cost"] > prices[lst["id"]]["price"]]
        return out

    ctx.check(refill_market_until(b, lambda _: len({x[0]["id"] for x in refittable_ships()}) >= 2), "the market offers used ships that can be refitted")
    price = {lid: p["price"] for lid, p in um.prices(b).items()}
    buses, lorries = market()
    lst, default, cargo, cost = refittable_ships()[0]
    same = um.buy(b, ship_depot, lst["id"], cargo=default, test=True)
    ctx.check_eq(same["cost"], price[lst["id"]], "refit to the cargo the vehicle already carries: nothing to pay")
    res = um.buy(b, ship_depot, lst["id"], cargo=cargo)
    v = bought(res, "refit")
    ctx.check_eq(b.obj("vehicle", v, "cargo_type")["cargo_type"], cargo, f"refit: the ship carries cargo {cargo} instead of {default}")
    ctx.check(res["cost"] == cost > price[lst["id"]], f"refit: the used price plus the refit ({res['cost']} > {price[lst['id']]})")
    ctx.check_eq(b.obj("vehicle", v, "value")["value"], price[lst["id"]], "refit: the value of the ship is its used price")
    ctx.check(not um.buy(b, ship_depot, refittable_ships()[0][0]["id"], cargo=200, test=True)["success"], "a cargo that does not exist is refused")

    # ---- the command: schedules that can't be given ----
    lst = buses[-1]
    missing = max(b.objs("vehicle")) + 1000
    ctx.check(not um.buy(b, depot, lst["id"], source=missing, test=True)["success"], "the schedule of a vehicle that does not exist is refused")
    ctx.check(not um.buy(b, depot, lst["id"], source=missing, share=True)["success"], "... also when buying")
    for share in (False, True):
        what = "shared with" if share else "copied from"
        lorry = lorries[0]
        count, vehicles = len(listings(b)), set(b.objs("vehicle"))
        money = b.obj("company", 0, "money")["money"]
        res = um.buy(b, depot, lorry["id"], source=bus, share=share)
        ctx.check(not res["success"], f"a lorry can't get a schedule {what} a bus ({res.get('error')})")
        ctx.check(lorry["id"] in {x["id"] for x in listings(b)} and len(listings(b)) == count, f"{what}: the lorry stays on the market")
        ctx.check_eq(set(b.objs("vehicle")), vehicles, f"{what}: no vehicle is left in the depot")
        ctx.check_eq(b.obj("company", 0, "money")["money"], money, f"{what}: nothing was paid")
    res = um.buy(b, depot, lorries[0]["id"])
    bought(res, "the lorry without a schedule")

    # ---- the window of the depot ----
    b.console(f"scrollto instant {depot}")
    b.wait_frames(3)
    pos = b.tile_screen(depot % mx, depot // mx)
    b.click(pos["x"], pos["y"])
    b.wait_frames(3)
    b.click_widget("VehicleDepot", depot, depot_widget("WID_D_BUILD_USED"))
    b.wait_frames(3)
    share_w, copy_w, clear_w = (um.uv_widget(n) for n in ("WID_UV_SHARE_SCHEDULE", "WID_UV_COPY_SCHEDULE", "WID_UV_CLEAR_SCHEDULE"))

    state = um.schedule(b)[depot]
    ctx.check_eq(state, {"source": None, "share": False, "picking": False, "cargo": None}, "depot window: no schedule and no refit at first")
    ws = widgets(b, depot)
    ctx.check(all(w in ws and ws[w]["width"] > 0 for w in (share_w, copy_w, clear_w)), "depot window: has the checkbox and both schedule buttons")
    ctx.check(ws[share_w]["x"] < ws[copy_w]["x"] < ws[clear_w]["x"] and ws[share_w]["y"] == ws[copy_w]["y"],
              "depot window: the checkbox is left of 'Copy schedule from', 'Clear' right of it")
    ctx.check(ws[clear_w]["disabled"], "depot window: 'Clear' is disabled without a chosen vehicle")
    ctx.screenshot(b, "schedule_none")

    # Choose the vehicle to take the schedule of: click the button, then a vehicle in the depot.
    b.click_widget(um.WINDOW_CLASS, depot, copy_w)
    b.wait_frames(3)
    ctx.check(um.schedule(b)[depot]["picking"], "'Copy schedule from' waits for a click on a vehicle")
    matrix = {w["index"]: w for w in b.widgets("VehicleDepot", depot)["widgets"]}[depot_widget("WID_D_MATRIX")]
    in_depot = {plain, copy, shared}

    def click_vehicle(matrix):
        """Click the first vehicle of the depot window: it is drawn right of its number."""
        for dx in (12, 20, 30, 40, 50):
            b.click(matrix["x"] + dx, matrix["y"] + 8)
            b.wait_frames(3)
            if um.schedule(b)[depot]["source"] is not None:
                break

    click_vehicle(matrix)
    state = um.schedule(b)[depot]
    source = state["source"]
    ctx.check(source is not None and not state["picking"], f"clicking a vehicle in the depot chooses it ({source})")
    if source is None:
        return
    if schedule_of(b, source)["count"] == 0:
        # The clicked vehicle is the one bought without a schedule: give it one, so that there is something to take.
        ctx.check(b.docmd("CloneOrder", 0, 1, source, bus)["success"], "gave the chosen vehicle the orders of the bus")
    source_schedule = schedule_of(b, source)
    ctx.check(source in in_depot and source_schedule["count"] == 2, "the chosen vehicle is one of the depot and has a schedule")
    ctx.check(not widgets(b, depot)[clear_w]["disabled"], "'Clear' is enabled with a chosen vehicle")

    def buy_first_row(what, depot=depot, can=None):
        """Select the first row that can be bought into the depot and click the buy button; returns the new vehicle."""
        state = next(w for w in um.windows(b).values() if w["listings"])
        if can is None:
            can = {lst["id"] for lst in market()[0] + market()[1]}
        row = next((i for i, lid in enumerate(state["listings"][:ROWS]) if lid in can), None)
        if not ctx.check(row is not None, f"{what}: a listed vehicle can be bought into the depot"):
            return None
        lst = widgets(b, depot)[um.uv_widget("WID_UV_LIST")]
        b.click(lst["x"] + lst["width"] // 3, lst["y"] + lst["height"] * (2 * row + 1) // (2 * ROWS))
        b.wait_frames(4)
        before = set(b.objs("vehicle"))
        b.click_widget(um.WINDOW_CLASS, depot, um.uv_widget("WID_UV_BUY"))
        b.step(3)
        b.wait_frames(3)
        new = sorted(set(b.objs("vehicle")) - before)
        if not ctx.check(len(new) >= 1, f"{what}: the buy button bought a vehicle"):
            return None
        return new[0]

    # Filter the list by passengers: the bought vehicle is refitted to them, and takes a copy of the schedule.
    b.click_widget(um.WINDOW_CLASS, depot, um.uv_widget("WID_UV_CARGO_FILTER_DROPDOWN"))
    b.wait_frames(3)
    vl.click_dropdown_item(b, PASSENGERS)
    state = um.schedule(b)[depot]
    ctx.check_eq(state["cargo"], PASSENGERS, "filtering the list by passengers refits bought vehicles to passengers")
    ctx.check_eq(state["source"], source, "changing the filter keeps the chosen vehicle")
    v = buy_first_row("copy")
    if v is not None:
        got = schedule_of(b, v)
        ctx.check(got["count"] == 2 and got["list"] != source_schedule["list"], f"unchecked 'Shared': the bought vehicle has its own copy of the schedule ({got})")
        ctx.check_eq(b.obj("vehicle", v, "cargo_type")["cargo_type"], PASSENGERS, "the bought vehicle carries passengers")
    ctx.check_eq(um.schedule(b)[depot]["source"], source, "the chosen vehicle is kept for the next purchase")

    b.click_widget(um.WINDOW_CLASS, depot, share_w)
    b.wait_frames(3)
    ctx.check(um.schedule(b)[depot]["share"], "the checkbox switches to a shared schedule")
    ctx.screenshot(b, "schedule_shared")
    v = buy_first_row("shared")
    if v is not None:
        ctx.check_eq(schedule_of(b, v), source_schedule, "checked 'Shared': the bought vehicle shares the schedule of the chosen vehicle")

    b.click_widget(um.WINDOW_CLASS, depot, clear_w)
    b.wait_frames(3)
    state = um.schedule(b)[depot]
    ctx.check(state["source"] is None and state["share"], "'Clear' forgets the chosen vehicle and leaves the checkbox")
    ctx.check(widgets(b, depot)[clear_w]["disabled"], "'Clear' is disabled again")
    v = buy_first_row("cleared")
    if v is not None:
        ctx.check_eq(schedule_of(b, v)["count"], 0, "after 'Clear' the bought vehicle has no orders")

    # The ship depot: the list filtered by a cargo refits the bought ship to it.
    b.close_window(um.WINDOW_CLASS, depot)
    b.wait_frames(2)
    # The windows of the bought vehicles are in the way of the click on the depot.
    for w in b.windows():
        if w["class_name"] in ("VehicleView", "VehicleDepot"):
            b.close_window(w["class_name"], w["number"])
    b.console(f"scrollto instant {ship_depot}")
    b.wait_frames(3)
    pos = b.tile_screen(ship_depot % mx, ship_depot // mx)
    b.click(pos["x"], pos["y"])
    b.wait_frames(3)
    ship_depot = next(w["number"] for w in b.windows() if w["class_name"] == "VehicleDepot")  # the depot has two tiles
    b.click_widget("VehicleDepot", ship_depot, depot_widget("WID_D_BUILD_USED"))
    b.wait_frames(3)
    lst, default, cargo, _ = refittable_ships()[0]
    b.click_widget(um.WINDOW_CLASS, ship_depot, um.uv_widget("WID_UV_CARGO_FILTER_DROPDOWN"))
    b.wait_frames(3)
    vl.click_dropdown_item(b, cargo)
    ctx.check_eq(um.schedule(b)[ship_depot]["cargo"], cargo, f"ship depot: the list is filtered by cargo {cargo}")
    ctx.screenshot(b, "refit_filter")
    v = buy_first_row("refit", ship_depot, {x[0]["id"] for x in refittable_ships() if x[2] == cargo})
    if v is not None:
        ctx.check_eq(b.obj("vehicle", v, "cargo_type")["cargo_type"], cargo, f"ship depot: the bought ship was refitted to cargo {cargo}")
    b.click_widget(um.WINDOW_CLASS, ship_depot, um.uv_widget("WID_UV_CARGO_FILTER_DROPDOWN"))
    b.wait_frames(3)
    vl.click_dropdown_item(b, vl.CF_ANY)
    b.close_window(um.WINDOW_CLASS, ship_depot)
    b.close_window("VehicleDepot", ship_depot)
    b.wait_frames(2)
    b.console(f"scrollto instant {depot}")
    b.wait_frames(3)
    pos = b.tile_screen(depot % mx, depot // mx)
    b.click(pos["x"], pos["y"])
    b.wait_frames(3)
    b.click_widget("VehicleDepot", depot, depot_widget("WID_D_BUILD_USED"))
    b.wait_frames(3)

    # Clicking the button twice stops choosing; a chosen vehicle that is sold is forgotten.
    b.click_widget(um.WINDOW_CLASS, depot, copy_w)
    b.wait_frames(3)
    b.click_widget(um.WINDOW_CLASS, depot, copy_w)
    b.wait_frames(3)
    ctx.check(not um.schedule(b)[depot]["picking"], "clicking 'Copy schedule from' again stops choosing")
    b.click_widget(um.WINDOW_CLASS, depot, copy_w)
    b.wait_frames(3)
    matrix = {w["index"]: w for w in b.widgets("VehicleDepot", depot)["widgets"]}[depot_widget("WID_D_MATRIX")]
    click_vehicle(matrix)
    chosen = um.schedule(b)[depot]["source"]
    ctx.check(chosen is not None, "a vehicle is chosen again")
    if chosen is not None:
        ctx.check(b.docmd("SellVehicle", depot, chosen, 0, 0)["success"], "sold the chosen vehicle")
        b.wait_frames(3)
        ctx.check(um.schedule(b)[depot]["source"] is None, "the sold vehicle is no longer chosen")

    # The checkbox is remembered; the window opened from a vehicle list has no depot, so no schedule row.
    b.close_window(um.WINDOW_CLASS, depot)
    b.wait_frames(2)
    b.click_widget("VehicleDepot", depot, depot_widget("WID_D_BUILD_USED"))
    b.wait_frames(3)
    ctx.check(um.schedule(b)[depot]["share"] and um.schedule(b)[depot]["source"] is None,
              "a reopened window remembers the checkbox, not the vehicle")
    b.close_window(um.WINDOW_CLASS, depot)
    b.wait_frames(2)
    um.open_window(b, "road")
    ws = widgets(b, um.VEHICLE_TYPES["road"])
    ctx.check(all(w not in ws or ws[w]["width"] == 0 for w in (share_w, copy_w, clear_w)), "the view-only window has no schedule row")
