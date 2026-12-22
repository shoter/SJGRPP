"""
Multiplayer used vehicles in the old packet, which builds with the version name "sjgrpp-0.73.5" use so that they
understand the builds of that name from before a used vehicle could be bought with a refit and a schedule: the buy
button of the used vehicle window buys the vehicle as it is, and then sends the schedule (a copy or a shared one) and
the refit to the cargo the list is filtered by as commands of their own, which older servers know.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import used_market as um  # noqa: E402
import vehicle_list as vl  # noqa: E402
from ottd import BridgeError  # noqa: E402
from transport import Builder  # noqa: E402
from used_vehicles import FULL_MARKET, listings, refill_market_until  # noqa: E402

SERVER_CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0},
    "vehicle": FULL_MARKET,
}
PASSENGERS = 0
CO_COPY = 1
ROWS = 8  # the list of the window is created 8 rows high


def depot_widget(name: str) -> int:
    return vl.widget("depot_widget.h", "enum DepotWidgets", name)


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=5151, company="new", server_config=SERVER_CONFIG)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    everyone = (("server", server), ("client1", c1), ("client2", c2))

    def sync():
        server.wait_ticks(100, timeout_ms=30000)
        for b in (c1, c2):
            b.wait_ticks(1, timeout_ms=10000)

    server.wait_ticks(150, timeout_ms=30000)
    c1.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(c1, log=print)
    mx = server.info()["map"]["x"]
    txy = [(xy % mx, xy // mx) for xy in (server.obj("town", t, "xy")["xy"] for t in sorted(server.objs("town")))]
    ox, oy = txy[0]
    txy.sort(key=lambda p: (p[0] - ox) ** 2 + (p[1] - oy) ** 2)
    route = builder.build_road_route(txy[0], txy[1], vehicles=1)
    depot, bus = route.depot_tile, route.vehicles[0]
    ship_depot_tile = builder.build_ship_route(txy[0], vehicles=1).depot_tile
    engines = {e["id"]: e for e in c1.engines()}
    cargoes = list(range(32))

    # What the market offers is looked up with the packet that can test a refit, before the old packet is chosen.
    def market():
        """Listings that can be bought into the road depot, split in buses and lorries."""
        cands = [lst for lst in listings(c1) if lst["engine"] in engines and engines[lst["engine"]]["type"] == "road"]
        ok = [lst for lst in cands if um.buy(c1, depot, lst["id"], test=True).get("success")]
        return ([lst for lst in ok if engines[lst["engine"]]["cargo"] == PASSENGERS],
                [lst for lst in ok if engines[lst["engine"]]["cargo"] != PASSENGERS])

    def refittable_ships():
        """(listing, default cargo, cargo) of the used ships for which a refit is charged."""
        out = []
        prices = um.prices(c1)
        for lst in listings(c1):
            if lst["engine"] not in engines or engines[lst["engine"]]["type"] != "ship":
                continue
            default = engines[lst["engine"]]["cargo"]
            tests = [um.buy(c1, ship_depot_tile, lst["id"], cargo=c, test=True) for c in cargoes]
            out += [(lst, default, c) for c, r in zip(cargoes, tests)
                    if r.get("success") and c != default and r["cost"] > prices[lst["id"]]["price"]]
        return out

    ctx.check(refill_market_until(server, lambda _: len(market()[0]) >= 4 and len(market()[1]) >= 1 and len(refittable_ships()) >= 1,
                                  clients=(c1, c2)),
              "the market offers used buses, a lorry and a ship that can be refitted")
    buses, lorries = market()
    ships = refittable_ships()
    if not (buses and lorries and ships):
        return

    for _, b in everyone:
        b.old_used_vehicle_packet(True)

    def vehicles_everywhere(what):
        reference = sorted(server.objs("vehicle"))
        for name, b in everyone[1:]:
            ctx.check_eq(sorted(b.objs("vehicle")), reference, f"{name} has the same vehicles as the server ({what})")
        ctx.check(c1.info()["networking"], f"client1 is still connected ({what})")
        return set(reference)

    def open_used_window(tile):
        """Open the depot window by a click on the depot, and its used vehicle window; returns the window number."""
        for w in c1.windows():
            if w["class_name"] not in ("MainWindow", "MainToolbar", "Statusbar"):  # also the error of a refused schedule
                try:
                    c1.close_window(w["class_name"], w["number"])
                except BridgeError:
                    pass  # closed together with its parent window
        c1.console(f"scrollto instant {tile}")
        c1.wait_frames(5)
        pos = c1.tile_screen(tile % mx, tile // mx)
        for _ in range(3):
            c1.click(pos["x"], pos["y"])
            c1.wait_frames(5)
            if any(w["class_name"] == "VehicleDepot" for w in c1.windows()):
                break
        number = next(w["number"] for w in c1.windows() if w["class_name"] == "VehicleDepot")  # a ship depot has two tiles
        c1.click_widget("VehicleDepot", number, depot_widget("WID_D_BUILD_USED"))
        c1.wait_frames(3)
        return number

    def widgets(number):
        return {w["index"]: w for w in c1.widgets(um.WINDOW_CLASS, number)["widgets"]}

    def filter_by(number, cargo):
        c1.click_widget(um.WINDOW_CLASS, number, um.uv_widget("WID_UV_CARGO_FILTER_DROPDOWN"))
        c1.wait_frames(3)
        vl.click_dropdown_item(c1, cargo)

    def buy_first_row(what, number, can):
        """Select the first row with a listing of can and click the buy button; returns the new vehicle once everyone has it."""
        shown = next(w for w in um.windows(c1).values() if w["listings"])
        row = next((i for i, lid in enumerate(shown["listings"][:ROWS]) if lid in can), None)
        if not ctx.check(row is not None, f"{what}: a listed vehicle can be bought into the depot"):
            return None
        lst = widgets(number)[um.uv_widget("WID_UV_LIST")]
        c1.click(lst["x"] + lst["width"] // 3, lst["y"] + lst["height"] * (2 * row + 1) // (2 * ROWS))
        c1.wait_frames(4)
        before = set(server.objs("vehicle"))
        c1.click_widget(um.WINDOW_CLASS, number, um.uv_widget("WID_UV_BUY"))
        sync()
        new = sorted(vehicles_everywhere(what) - before)
        if not ctx.check(len(new) >= 1, f"{what}: the buy button bought a vehicle"):
            return None
        return new[0]

    def same_everywhere(what, read):
        reference = read(server)
        for name, b in everyone[1:]:
            ctx.check_eq(read(b), reference, f"{name}: {what} as on the server")
        return reference

    # ---- the window of the road depot ----
    share_w, copy_w = (um.uv_widget(n) for n in ("WID_UV_SHARE_SCHEDULE", "WID_UV_COPY_SCHEDULE"))
    opened = open_used_window(depot)
    ctx.check_eq(opened, depot, "the used vehicle window of the road depot is open")
    ws = widgets(depot)
    ctx.check(not ws[share_w]["disabled"] and not ws[copy_w]["disabled"], "old packet: 'Shared' and 'Copy schedule from' are offered")

    # A vehicle without a schedule, which already carries the cargo of the filter: only the purchase is sent.
    filter_by(depot, PASSENGERS)
    count = len(listings(server))
    plain = buy_first_row("plain", depot, {lst["id"] for lst in buses})
    if plain is None:
        return
    ctx.check_eq(same_everywhere("the plain vehicle has no orders", lambda b: um.schedule_of(b, plain)["count"]), 0,
                 "old packet: a vehicle bought without a schedule has no orders")
    ctx.check_eq(len(listings(server)), count - 1, "the bought vehicle left the market")

    # Give it the orders of the bus, and choose it as the vehicle to take the schedule of: it is the only one in the depot.
    ctx.check(c1.docmd("CloneOrder", 0, CO_COPY, plain, bus)["success"], "gave the plain vehicle the orders of the bus")
    sync()
    for _ in range(3):  # the first click after a command is not always taken
        c1.click_widget(um.WINDOW_CLASS, depot, copy_w)
        c1.wait_frames(5)
        if um.schedule(c1)[depot]["picking"]:
            break
    ctx.check(um.schedule(c1)[depot]["picking"], "old packet: 'Copy schedule from' waits for a click on a vehicle")
    matrix = {w["index"]: w for w in c1.widgets("VehicleDepot", depot)["widgets"]}[depot_widget("WID_D_MATRIX")]
    for dx in (12, 20, 30, 40, 50):
        c1.click(matrix["x"] + dx, matrix["y"] + 8)
        c1.wait_frames(3)
        if um.schedule(c1)[depot]["source"] is not None:
            break
    source = um.schedule(c1)[depot]["source"]
    if not ctx.check_eq(source, plain, "old packet: clicking the vehicle in the depot chooses it"):
        return
    source_schedule = um.schedule_of(server, source)

    # A copy of the schedule, with the list filtered by passengers.
    filter_by(depot, PASSENGERS)
    state = um.schedule(c1)[depot]
    ctx.check(state["cargo"] == PASSENGERS and state["source"] == source, "old packet: the filter and the chosen vehicle are kept")
    ctx.screenshot(c1, "old_packet_window")
    left = {lst["id"] for lst in buses} & {lst["id"] for lst in listings(c1)}
    copy = buy_first_row("copy", depot, left)
    if copy is not None:
        got = same_everywhere("the schedule of the copy", lambda b: um.schedule_of(b, copy))
        ctx.check(got["count"] == source_schedule["count"] > 0 and got["list"] != source_schedule["list"],
                  f"old packet: the bought vehicle has its own copy of the schedule ({got})")

    # A shared schedule.
    for _ in range(3):  # the first click after a command is not always taken
        c1.click_widget(um.WINDOW_CLASS, depot, share_w)
        c1.wait_frames(5)
        if um.schedule(c1)[depot]["share"]:
            break
    ctx.check(um.schedule(c1)[depot]["share"], "old packet: the checkbox switches to a shared schedule")
    left = {lst["id"] for lst in buses} & {lst["id"] for lst in listings(c1)}
    shared = buy_first_row("shared", depot, left)
    if shared is not None:
        got = same_everywhere("the schedule of the shared one", lambda b: um.schedule_of(b, shared))
        ctx.check_eq(got["list"], source_schedule["list"], "old packet: the bought vehicle shares the schedule of the chosen vehicle")
        ctx.check(got["sharing"] > source_schedule["sharing"], f"more vehicles share that schedule than before ({got['sharing']} > {source_schedule['sharing']})")

    # A schedule that can't be given: unlike with the new packet the vehicle has been bought by then, and stays without orders.
    lorry = lorries[0]
    filter_by(depot, engines[lorry["engine"]]["cargo"])
    count = len(listings(server))
    v = buy_first_row("lorry", depot, {lst["id"] for lst in lorries})
    if v is not None:
        ctx.check_eq(same_everywhere("the lorry has no orders", lambda b: um.schedule_of(b, v)["count"]), 0,
                     "old packet: a lorry that can't share the schedule of a bus is bought without orders")
        ctx.check_eq(len(listings(server)), count - 1, "the lorry left the market")
    filter_by(depot, vl.CF_ANY)

    # ---- the ship depot: the refit to the cargo the list is filtered by ----
    lst, default, cargo = ships[0]
    ship_depot = open_used_window(ship_depot_tile)
    filter_by(ship_depot, cargo)
    ctx.check_eq(um.schedule(c1)[ship_depot]["cargo"], cargo, f"ship depot: the list is filtered by cargo {cargo}")
    ship = buy_first_row("refit", ship_depot, {x[0]["id"] for x in ships if x[2] == cargo})
    if ship is not None:
        got = same_everywhere("the cargo of the ship", lambda b: b.obj("vehicle", ship, "cargo_type")["cargo_type"])
        ctx.check_eq(got, cargo, "old packet: the bought ship was refitted to the cargo of the filter")
    filter_by(ship_depot, vl.CF_ANY)

    # ---- the command as a build from before the refit and the schedule sends it: the listing and the client ----
    before = vehicles_everywhere("before the command")
    left = [x for x in buses if x["id"] in {lst["id"] for lst in listings(c1)}]
    res = um.buy(c1, depot, left[0]["id"], old_packet=True)
    ctx.check(res["success"], f"the purchase in the old packet is accepted ({res.get('error')})")
    sync()
    new = sorted(vehicles_everywhere("after the command") - before)
    ctx.check(len(new) >= 1 and int(res.get("result_data", -1)) == new[0], "the command bought a vehicle everywhere")

    # The packet of builds which carry the options in the purchase is not understood, as by an older server.
    # Any listing still on the market will do: with exactly four buses offered, the purchases above took them all.
    other = [x["id"] for x in left[1:]] or [lst["id"] for lst in listings(c1)]
    try:
        refused = not um.buy(c1, depot, other[0], cargo=PASSENGERS, source=bus, test=True).get("success")
    except BridgeError as e:
        refused = "deserialise" in str(e)
    ctx.check(refused, "the packet with the options is refused while the old packet is used")

    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
