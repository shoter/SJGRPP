"""
Multiplayer vehicle list cargo filter in the old packet, which builds with the version name "sjgrpp-0.73.5" use so that
they understand the builds of that name from before several cargoes could be selected: the depot's and the vehicle
list's "start all" and "stop all" work with no cargo or one cargo selected, and with two cargoes selected the actions
which send the filter are not offered.
"""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import vehicle_list as vl  # noqa: E402
from custom_colour import widget  # noqa: E402
from transport import Builder  # noqa: E402

SERVER_CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0, "vehicle_breakdowns": 0},
}
CONSISTS = [["PASS"], ["PASS", "MAIL"], ["MAIL", "COAL"], ["COAL"]]


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=7373, company="new", server_config=SERVER_CONFIG,
                          client_config={"gui": {"advanced_vehicle_list": 0}})
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    everyone = (("server", server), ("client1", c1), ("client2", c2))
    for _, b in everyone:
        b.old_cargo_filter_packet(True)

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
    p, m = cargo["PASS"], cargo["MAIL"]

    def check_running(expected, what):
        for name, b in everyone:
            ctx.check_eq(sorted(t for t in trains if not vl.stopped(b, t)), sorted(expected), f"{name}: {what}")
        ctx.check(c1.info()["networking"], f"client1 is still connected ({what})")

    # The "start all" flag of the depot window.
    c1.console(f"scrollto instant {depot}")
    c1.wait_frames(5)
    pt = c1.tile_screen(depot % mx, depot // mx)
    c1.click(pt["x"], pt["y"])
    c1.wait_frames(3)
    c1.click_widget("VehicleDepot", depot, widget("depot_widget.h", "enum DepotWidgets", "WID_D_START_ALL"))
    settle()
    check_running(trains, "the depot's start all starts every train")
    c1.close_window("VehicleDepot", depot)

    # The train list without a filter.
    c1.call("show", "trains")
    c1.wait_frames(3)
    number = next(w["number"] for w in c1.windows() if w["class_name"] == "TrainList")
    start, stop, cargo_button = (vl.vl_widget(n) for n in ("WID_VL_START_ALL", "WID_VL_STOP_ALL", "WID_VL_FILTER_BY_CARGO"))

    def disabled(index):
        return next(w for w in c1.widgets("TrainList", number)["widgets"] if w["index"] == index)["disabled"]

    c1.click_widget("TrainList", number, stop)
    settle()
    check_running([], "stop all without a filter stops every train")

    # One cargo fits in the old packet.
    c1.click_widget("TrainList", number, cargo_button)
    c1.wait_frames(3)
    vl.click_dropdown_item(c1, p, ctrl=True)
    vl.close_dropdown(c1, "TrainList", number, cargo_button)
    c1.wait_frames(3)
    ctx.check(not disabled(start) and not disabled(stop), "one cargo selected: start all and stop all are enabled")
    c1.click_widget("TrainList", number, start)
    settle()
    check_running([t for t in trains if p in carried[t]], "start all with passengers selected starts the passenger trains")
    c1.click_widget("TrainList", number, stop)
    settle()
    check_running([], "stop all with passengers selected stops them again")

    # Two cargoes do not: the buttons are disabled and nothing is sent.
    c1.click_widget("TrainList", number, cargo_button)
    c1.wait_frames(3)
    vl.click_dropdown_item(c1, m, ctrl=True)
    vl.close_dropdown(c1, "TrainList", number, cargo_button)
    c1.wait_frames(3)
    ctx.check_eq(sorted(vl.windows(c1)[0]["cargoes"]), sorted([p, m]), "client1 selected passengers and mail")
    ctx.check(disabled(start) and disabled(stop), "two cargoes selected: start all and stop all are disabled")
    c1.click_widget("TrainList", number, start)
    settle()
    check_running([], "clicking the disabled start all does nothing")
    c1.click_widget("TrainList", number, vl.vl_widget("WID_VL_MANAGE_VEHICLES_DROPDOWN"))
    c1.wait_frames(5)
    ctx.screenshot(c1, "two_cargoes_actions_disabled")
    vl.close_dropdown(c1, "TrainList", number, vl.vl_widget("WID_VL_MANAGE_VEHICLES_DROPDOWN"))

    # The command as a build from before several cargoes could be selected sends it: the filter is one byte.
    res = c1.docmd_hex("CreateGroupFromList", 0, struct.pack("<IB", number, m) + b"Mail\0")
    ctx.check(res["success"], f"a group is created from the list with the filter as one byte ({res.get('error')})")
    settle()
    default_group = server.obj("vehicle", trains[0], "group_id")["group_id"]
    for name, b in everyone:
        grouped = sorted(t for t in trains if b.obj("vehicle", t, "group_id")["group_id"] != default_group)
        ctx.check_eq(grouped, sorted(t for t in trains if m in carried[t]), f"{name}: the group has the trains carrying mail")

    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
