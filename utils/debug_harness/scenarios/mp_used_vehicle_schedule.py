"""
Multiplayer used vehicles with a schedule: a client buys used vehicles that copy and share the orders of its bus and
that are refitted; the server and the other client see the same vehicles, and a refused purchase changes nothing.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import used_market as um  # noqa: E402
from transport import Builder  # noqa: E402
from used_vehicles import FULL_MARKET, listings, refill_market_until  # noqa: E402
from used_vehicles_schedule import PASSENGERS, schedule_of  # noqa: E402


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config={"vehicle": FULL_MARKET})
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    everyone = (server, c1, c2)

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

    def market():
        cands = [lst for lst in listings(c1) if lst["engine"] in engines and engines[lst["engine"]]["type"] == "road"]
        results = builder.test_many([("BuyUsedVehicle", depot, lst["id"], um.INVALID_CARGO, um.INVALID_VEHICLE, 0, 0) for lst in cands])
        ok = [lst for lst, res in zip(cands, results) if res.get("success")]
        return ([lst for lst in ok if engines[lst["engine"]]["cargo"] == PASSENGERS],
                [lst for lst in ok if engines[lst["engine"]]["cargo"] != PASSENGERS])

    ctx.check(refill_market_until(server, lambda _: len(market()[0]) >= 3 and len(market()[1]) >= 1, clients=(c1, c2)),
              "the market offers used buses and a lorry for the depot of client1")
    buses, lorries = market()

    res = um.buy(c1, depot, buses[0]["id"], source=bus)
    ctx.check(res["success"], f"client1 bought a used bus with a copy of the schedule ({res.get('error')})")
    copy = int(res["result_data"])
    res = um.buy(c1, depot, buses[1]["id"], cargo=PASSENGERS, source=bus, share=True)
    ctx.check(res["success"], f"client1 bought a used bus with a shared schedule ({res.get('error')})")
    shared = int(res["result_data"])

    count = len(listings(server))
    res = um.buy(c1, depot, lorries[0]["id"], source=bus, share=True)
    ctx.check(not res["success"], f"a lorry can't share the schedule of the bus ({res.get('error')})")

    # The other company can't take the schedule of client1's bus as a shared one.
    builder2 = Builder(c2, log=print)
    c2.docmd("MoneyCheat", 0, 50_000_000)
    route2 = builder2.build_road_route(txy[0], txy[2], vehicles=1)
    theirs = [lst for lst in buses[2:] if um.buy(c2, route2.depot_tile, lst["id"], test=True)["success"]]
    if ctx.check(len(theirs) > 0, "client2 can buy a used bus into its own depot"):
        res = um.buy(c2, route2.depot_tile, theirs[0]["id"], source=bus, share=True)
        ctx.check(not res["success"], f"client2 can't share the schedule of client1's bus ({res.get('error')})")

    sync()
    ctx.check_eq(len(listings(server)), count, "the refused purchases left their listings on the market")
    reference = {v: schedule_of(server, v) for v in (bus, copy, shared)}
    ctx.check(reference[copy]["count"] == 2 and reference[copy]["list"] != reference[bus]["list"], f"server: the copy has its own two orders ({reference[copy]})")
    ctx.check_eq(reference[shared], reference[bus], "server: the shared vehicle uses the orders of the bus")
    for name, b in (("client1", c1), ("client2", c2)):
        ctx.check_eq({v: schedule_of(b, v) for v in (bus, copy, shared)}, reference, f"{name} sees the same schedules as the server")
        ctx.check(listings(b) == listings(server), f"{name} sees the same market as the server")
    ctx.check_eq({b.obj("vehicle", shared, "cargo_type")["cargo_type"] for b in everyone}, {PASSENGERS}, "the shared vehicle carries passengers everywhere")

    # Let the bought vehicles run their schedule for a while.
    for v in (copy, shared):
        ctx.check(c1.docmd("StartStopVehicle", 0, v, False)["success"], f"started vehicle {v}")
    server.wait_ticks(600, timeout_ms=60000)
    sync()
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
