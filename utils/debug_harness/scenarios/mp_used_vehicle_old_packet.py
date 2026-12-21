"""
Multiplayer used vehicles in the old packet, which builds with the version name "sjgrpp-0.73.5" use so that they
understand the builds of that name from before a used vehicle could be bought with a refit and a schedule: the buy
button of the used vehicle window buys the vehicle as it is, the schedule buttons are disabled and the cargo the list
is filtered by is not refitted to.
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

PASSENGERS = 0
ROWS = 8  # the list of the window is created 8 rows high


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config={"vehicle": FULL_MARKET})
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    everyone = (("server", server), ("client1", c1), ("client2", c2))
    for _, b in everyone:
        b.old_used_vehicle_packet(True)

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
    engines = {e["id"]: e for e in c1.engines()}

    def buses():
        cands = [lst for lst in listings(c1) if lst["engine"] in engines and engines[lst["engine"]]["type"] == "road"
                 and engines[lst["engine"]]["cargo"] == PASSENGERS]
        return [lst for lst in cands if um.buy(c1, depot, lst["id"], test=True, old_packet=True)["success"]]

    ctx.check(refill_market_until(server, lambda _: len(buses()) >= 3, clients=(c1, c2)),
              "the market offers used buses for the depot of client1")

    def vehicles_everywhere(what):
        reference = sorted(server.objs("vehicle"))
        for name, b in everyone[1:]:
            ctx.check_eq(sorted(b.objs("vehicle")), reference, f"{name} has the same vehicles as the server ({what})")
        ctx.check(c1.info()["networking"], f"client1 is still connected ({what})")
        return set(reference)

    # ---- the window of the depot: no schedule, no refit ----
    c1.console(f"scrollto instant {depot}")
    c1.wait_frames(5)
    pos = c1.tile_screen(depot % mx, depot // mx)
    c1.click(pos["x"], pos["y"])
    c1.wait_frames(3)
    c1.click_widget("VehicleDepot", depot, vl.widget("depot_widget.h", "enum DepotWidgets", "WID_D_BUILD_USED"))
    c1.wait_frames(3)

    def widgets():
        return {w["index"]: w for w in c1.widgets(um.WINDOW_CLASS, depot)["widgets"]}

    share_w, copy_w, buy_w = (um.uv_widget(n) for n in ("WID_UV_SHARE_SCHEDULE", "WID_UV_COPY_SCHEDULE", "WID_UV_BUY"))
    ws = widgets()
    ctx.check(ws[share_w]["disabled"] and ws[copy_w]["disabled"], "old packet: 'Shared' and 'Copy schedule from' are disabled")
    c1.click_widget(um.WINDOW_CLASS, depot, copy_w)
    c1.wait_frames(3)
    ctx.check(not um.schedule(c1)[depot]["picking"], "old packet: clicking the disabled 'Copy schedule from' does nothing")

    c1.click_widget(um.WINDOW_CLASS, depot, um.uv_widget("WID_UV_CARGO_FILTER_DROPDOWN"))
    c1.wait_frames(3)
    vl.click_dropdown_item(c1, PASSENGERS)
    state = um.schedule(c1)[depot]
    ctx.check_eq(state, {"source": None, "share": state["share"], "picking": False, "cargo": None},
                 "old packet: the list filtered by passengers does not refit, and no schedule is chosen")

    can = {lst["id"] for lst in buses()}
    shown = next(w for w in um.windows(c1).values() if w["listings"])
    row = next((i for i, lid in enumerate(shown["listings"][:ROWS]) if lid in can), None)
    if not ctx.check(row is not None, "a listed bus can be bought into the depot"):
        return
    lst = ws[um.uv_widget("WID_UV_LIST")]
    c1.click(lst["x"] + lst["width"] // 3, lst["y"] + lst["height"] * (2 * row + 1) // (2 * ROWS))
    c1.wait_frames(4)
    ctx.check(not widgets()[buy_w]["disabled"], "old packet: the buy button is enabled for the selected bus")
    ctx.screenshot(c1, "old_packet_window")

    before = vehicles_everywhere("before buying")
    count = len(listings(server))
    c1.click_widget(um.WINDOW_CLASS, depot, buy_w)
    sync()
    new = sorted(vehicles_everywhere("after the buy button") - before)
    if ctx.check(len(new) >= 1, "old packet: the buy button bought a vehicle"):
        ctx.check_eq(um.schedule_of(server, new[0])["count"], 0, "the bought vehicle has no orders")
        for name, b in everyone:
            ctx.check_eq(b.obj("vehicle", new[0], "owner")["owner"], c1.info()["local_company"], f"{name}: the bought vehicle belongs to client1")
    ctx.check_eq(len(listings(server)), count - 1, "the bought vehicle left the market")

    # ---- the command as a build from before the refit and the schedule sends it: the listing and the client ----
    before = vehicles_everywhere("before the command")
    res = um.buy(c1, depot, buses()[0]["id"], old_packet=True)
    ctx.check(res["success"], f"the purchase without options in the old packet is accepted ({res.get('error')})")
    sync()
    new = sorted(vehicles_everywhere("after the command") - before)
    ctx.check(len(new) >= 1 and int(res.get("result_data", -1)) == new[0], "the command bought a vehicle everywhere")
    ctx.check(um.schedule_of(server, bus)["count"] > 0, "the bus of the route kept its orders")

    # The packet of builds which do have the options is not understood, as by an older server.
    try:
        refused = not um.buy(c1, depot, buses()[0]["id"], cargo=PASSENGERS, source=bus, test=True).get("success")
    except BridgeError as e:
        refused = "deserialise" in str(e)
    ctx.check(refused, "the packet with the options is refused while the old packet is used")

    for name, b in everyone:
        ctx.check_eq(len(listings(b)), count - 2, f"{name}: two vehicles left the market")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
