"""
Multiplayer vehicle list cargo filter with several cargoes: a client selects two cargoes in its vehicle list and uses
"start all", and creates a group from a list filtered by two cargoes; the server and the other client apply the
commands to the same trains.
"""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import vehicle_list as vl  # noqa: E402
from transport import Builder  # noqa: E402

SERVER_CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0, "vehicle_breakdowns": 0},
}
CONSISTS = [["PASS"], ["PASS", "MAIL"], ["MAIL", "COAL"], ["PASS", "MAIL", "COAL"], ["COAL"]]


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=7373, company="new", server_config=SERVER_CONFIG,
                          client_config={"gui": {"advanced_vehicle_list": 0}})
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    everyone = (("server", server), ("client1", c1), ("client2", c2))

    def settle():
        server.wait_ticks(30, timeout_ms=30000)
        for b in (c1, c2):
            b.wait_ticks(1, timeout_ms=10000)

    server.docmd("MoneyCheatAdmin", 0, 50_000_000, as_company=c1.info()["local_company"])
    settle()
    builder = Builder(c1, log=print)
    mx = server.info()["map"]["x"]
    depot = next(t for t in (30 * mx + 30 + i for i in range(0, 4000, 7)) if c1.docmd("BuildTrainDepot", t, 0, 0)["success"])
    trains, cargo = vl.build_trains(builder, depot, CONSISTS)
    carried = {t: {cargo[label] for label in labels} for t, labels in zip(trains, CONSISTS)}
    p, m, c = cargo["PASS"], cargo["MAIL"], cargo["COAL"]

    def carrying(*cargoes):
        return sorted(t for t in trains if set(cargoes) <= carried[t])

    # Client 1 selects passengers and mail in its train list.
    c1.call("show", "trains")
    c1.wait_frames(3)
    number = next(w["number"] for w in c1.windows() if w["class_name"] == "TrainList")
    c1.click_widget("TrainList", number, vl.vl_widget("WID_VL_FILTER_BY_CARGO"))
    c1.wait_frames(3)
    vl.click_dropdown_item(c1, p, ctrl=True)
    vl.click_dropdown_item(c1, m, ctrl=True)
    ctx.check(len(vl.dropdown_items(c1)) > 0, "the drop down list stays open while cargoes are selected with Ctrl+Click")
    vl.close_dropdown(c1, "TrainList", number, vl.vl_widget("WID_VL_FILTER_BY_CARGO"))
    ctx.check(not vl.dropdown_items(c1), "the drop down list closes when its button is clicked again")
    shown = vl.windows(c1)[0]
    ctx.check_eq(sorted(shown["cargoes"]), sorted([p, m]), "client1 selected passengers and mail")
    ctx.check_eq(sorted(shown["vehicles"]), carrying(p, m), "client1's list shows the trains carrying passengers and mail")
    ctx.screenshot(c1, "client1_passengers_and_mail")

    # "Start all" of the filtered list reaches the server with both cargoes.
    c1.click_widget("TrainList", number, vl.vl_widget("WID_VL_START_ALL"))
    settle()
    for name, b in everyone:
        ctx.check_eq(sorted(t for t in trains if not vl.stopped(b, t)), carrying(p, m), f"{name}: only the trains carrying passengers and mail are started")
    c1.click_widget("TrainList", number, vl.vl_widget("WID_VL_STOP_ALL"))
    settle()
    for name, b in everyone:
        ctx.check_eq(sorted(t for t in trains if not vl.stopped(b, t)), [], f"{name}: stop all with the filter stops them again")

    # A group made from the list filtered by mail and coal.
    default_group = server.obj("vehicle", trains[0], "group_id")["group_id"]
    res = c1.docmd_hex("CreateGroupFromList", 0, struct.pack("<I", number) + vl.cargo_filter({m, c}) + b"Mail and coal\0")
    ctx.check(res["success"], f"client1 created a group from the list filtered by mail and coal ({res.get('error')})")
    settle()
    for name, b in everyone:
        grouped = sorted(t for t in trains if b.obj("vehicle", t, "group_id")["group_id"] != default_group)
        ctx.check_eq(grouped, carrying(m, c), f"{name}: the group has the trains carrying mail and coal")

    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
