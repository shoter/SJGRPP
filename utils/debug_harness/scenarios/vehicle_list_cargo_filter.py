"""
Vehicle list cargo filter with several cargoes: Ctrl+Click in the cargo drop down list adds and removes cargoes without
closing the list, the vehicle list shows the vehicles carrying all of the selected cargoes, a plain click selects one
criteria and closes the list, and the buttons and commands acting on the whole list act on the filtered vehicles.
"""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import vehicle_list as vl  # noqa: E402
from transport import Builder  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0, "vehicle_breakdowns": 0},
    "gui": {"advanced_vehicle_list": 0},
}
CONSISTS = [["PASS"], ["PASS", "MAIL"], ["MAIL", "COAL"], ["PASS", "MAIL", "COAL"], ["COAL"], []]


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "7373"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(10)
    b.docmd("MoneyCheat", 0, 50_000_000)

    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    tile = next(t for t in (30 * mx + 30 + i for i in range(0, 4000, 7)) if b.docmd("BuildTrainDepot", t, 0, 0)["success"])
    trains, cargo = vl.build_trains(builder, tile, CONSISTS)
    carried = {t: {cargo[label] for label in labels} for t, labels in zip(trains, CONSISTS)}
    p, m, c = cargo["PASS"], cargo["MAIL"], cargo["COAL"]

    def carrying(*cargoes):
        return {t for t in trains if set(cargoes) <= carried[t]}

    def state():
        b.wait_frames(3)
        found = vl.windows(b)
        ctx.check_eq(len(found), 1, "one vehicle list window is open")
        return found[0]

    def check_list(cargoes, what, special=vl.CF_ANY):
        s = state()
        ctx.check(s["cargoes"] == set(cargoes) and s["special"] == special, f"{what}: filter is {sorted(cargoes)} ({sorted(s['cargoes'])}, {s['special']})")
        expected = carrying(*cargoes)
        ctx.check_eq(sorted(s["vehicles"]), sorted(expected), f"{what}: the list shows the trains carrying all selected cargoes")
        return s

    def run_list(window_class, filter_widget, label):
        def open_dropdown():
            b.click_widget(window_class, number, filter_widget)
            b.wait_frames(3)
            items = vl.dropdown_items(b)
            ctx.check(len(items) > 0, f"{label}: the cargo drop down list is open")
            return items

        number = next(w["number"] for w in b.windows() if w["class_name"] == window_class)
        s = check_list([], f"{label}: without a filter")
        ctx.check_eq(s["text"], "All cargo types", f"{label}: button names the criteria")

        items = open_dropdown()
        ctx.check_eq(sorted(items), sorted([vl.CF_ANY, vl.CF_FREIGHT, vl.CF_NONE, p, m, c]),
                     f"{label}: the list has the special criteria and the cargoes the trains carry")

        # A plain click selects one cargo and closes the list, as before.
        vl.click_dropdown_item(b, p)
        ctx.check(not vl.dropdown_items(b), f"{label}: a click closes the drop down list")
        s = check_list([p], f"{label}: click on passengers")
        ctx.check_eq(s["text"], "Passengers", f"{label}: button names the cargo")

        # Ctrl+Click adds cargoes and leaves the list open.
        open_dropdown()
        vl.click_dropdown_item(b, m, ctrl=True)
        ctx.check_eq(sorted(vl.dropdown_items(b)), sorted(items), f"{label}: Ctrl+Click leaves the drop down list open, with the same items")
        s = check_list([p, m], f"{label}: Ctrl+Click on mail")
        ctx.check_eq(s["text"], "Passengers, Mail", f"{label}: button lists the selected cargoes")
        ctx.screenshot(b, f"{label}_passengers_and_mail")

        vl.click_dropdown_item(b, c, ctrl=True)
        check_list([p, m, c], f"{label}: Ctrl+Click on coal")
        ctx.check(len(vl.dropdown_items(b)) > 0, f"{label}: the drop down list is still open after a second Ctrl+Click")
        ctx.screenshot(b, f"{label}_three_cargoes")

        # Ctrl+Click on a selected cargo removes it.
        vl.click_dropdown_item(b, p, ctrl=True)
        s = check_list([m, c], f"{label}: Ctrl+Click on the selected passengers")
        ctx.check("Passengers" not in s["text"] and "Mail" in s["text"] and "Coal" in s["text"], f"{label}: button lists mail and coal ({s['text']})")

        # The special criteria are not combined with cargoes.
        vl.click_dropdown_item(b, vl.CF_FREIGHT, ctrl=True)
        s = state()
        ctx.check(s["special"] == vl.CF_FREIGHT and not s["cargoes"], f"{label}: Ctrl+Click on freight selects only freight")
        ctx.check_eq(sorted(s["vehicles"]), sorted(t for t in trains if carried[t] and p not in carried[t]), f"{label}: freight trains are shown")
        vl.click_dropdown_item(b, vl.CF_NONE, ctrl=True)
        ctx.check_eq(sorted(state()["vehicles"]), sorted(t for t in trains if not carried[t]), f"{label}: trains without cargo are shown")
        vl.click_dropdown_item(b, m, ctrl=True)
        check_list([m], f"{label}: Ctrl+Click on mail after a special criteria")
        vl.click_dropdown_item(b, m, ctrl=True)
        s = check_list([], f"{label}: removing the last cargo")
        ctx.check_eq(s["text"], "All cargo types", f"{label}: no cargo selected shows every train")

        # The text filter of the list survives Ctrl+Click.
        vl.click_dropdown_item(b, c, ctrl=True)
        b.text("ma")
        b.wait_frames(3)
        ctx.check_eq(sorted(vl.dropdown_items(b)), [m], f"{label}: typing 'ma' leaves only mail in the list")
        height = next(w for w in b.windows() if w["class_name"] == "DropdownMenu")["height"]
        vl.click_dropdown_item(b, m, ctrl=True)
        check_list([m, c], f"{label}: Ctrl+Click in the list filtered by text")
        ctx.check_eq(sorted(vl.dropdown_items(b)), [m], f"{label}: the list is still filtered by text")
        ctx.check_eq(next(w for w in b.windows() if w["class_name"] == "DropdownMenu")["height"], height,
                     f"{label}: the filtered list keeps its height")
        for _ in range(2):
            b.key("backspace")
        b.wait_frames(3)

        # Closing and opening the list keeps the selection; a plain click then selects one cargo only.
        vl.close_dropdown(b, window_class, number, filter_widget)
        ctx.check(not vl.dropdown_items(b), f"{label}: the drop down list can be closed without a selection")
        check_list([m, c], f"{label}: the selection is kept when the list is closed")
        open_dropdown()
        ctx.screenshot(b, f"{label}_reopened_mail_and_coal")
        return open_dropdown, number

    # ---- plain vehicle list ----
    b.call("show", "trains")
    open_dropdown, number = run_list("TrainList", vl.vl_widget("WID_VL_FILTER_BY_CARGO"), "list")
    vli = number   # the window number of a vehicle list is its packed VehicleListIdentifier

    # "Start all" acts on the filtered trains only (mail and coal are selected).
    vl.close_dropdown(b, "TrainList", number, vl.vl_widget("WID_VL_FILTER_BY_CARGO"))
    ctx.check(not vl.dropdown_items(b), "the drop down list is closed before using the buttons of the window")
    ctx.check(all(vl.stopped(b, t) for t in trains), "every train is stopped in the depot")
    b.click_widget("TrainList", number, vl.vl_widget("WID_VL_START_ALL"))
    b.step(2)
    ctx.check_eq(sorted(t for t in trains if not vl.stopped(b, t)), sorted(carrying(m, c)), "start all starts the trains carrying mail and coal only")
    b.click_widget("TrainList", number, vl.vl_widget("WID_VL_STOP_ALL"))
    b.step(2)
    ctx.check(all(vl.stopped(b, t) for t in trains), "stop all stops them again")

    # A plain click replaces a selection of several cargoes.
    open_dropdown()
    vl.click_dropdown_item(b, c)
    ctx.check(not vl.dropdown_items(b), "a click closes the drop down list with several cargoes selected")
    check_list([c], "click on coal with several cargoes selected")
    open_dropdown()
    vl.click_dropdown_item(b, vl.CF_ANY)
    check_list([], "click on all cargo types")
    b.close_window("TrainList", number)
    b.wait_frames(2)

    # ---- commands with a filter of several cargoes ----
    def group_of(t):
        return b.obj("vehicle", t, "group_id")["group_id"]

    default_group = group_of(trains[0])
    res = b.docmd_hex("CreateGroupFromList", 0, struct.pack("<I", vli) + vl.cargo_filter({p, m}) + b"Passengers and mail\0")
    ctx.check(res["success"], f"created a group from the list filtered by passengers and mail ({res.get('error')})")
    grouped = {t for t in trains if group_of(t) != default_group}
    ctx.check_eq(sorted(grouped), sorted(carrying(p, m)), "the group has the trains carrying passengers and mail")
    ctx.check_eq(len({group_of(t) for t in grouped}), 1, "they are in one group")

    res = b.docmd_hex("MassStartStopVehicle", 0, struct.pack("<BBI", 1, 1, vli) + vl.cargo_filter({p, m, c}))
    ctx.check(res["success"], f"mass start with three cargoes ({res.get('error')})")
    ctx.check_eq(sorted(t for t in trains if not vl.stopped(b, t)), sorted(carrying(p, m, c)), "mass start starts the train carrying all three cargoes only")
    res = b.docmd_hex("MassStartStopVehicle", 0, struct.pack("<BBI", 0, 1, vli) + vl.cargo_filter())
    ctx.check(res["success"] and all(vl.stopped(b, t) for t in trains), "mass stop without a filter stops every train")
    res = b.docmd_hex("MassStartStopVehicle", 0, struct.pack("<BBI", 1, 1, vli) + vl.cargo_filter(special=vl.CF_NONE))
    ctx.check_eq(sorted(t for t in trains if not vl.stopped(b, t)), sorted(t for t in trains if not carried[t]),
                 "mass start with the 'none' criteria starts the train without wagons only")
    b.docmd_hex("MassStartStopVehicle", 0, struct.pack("<BBI", 0, 1, vli) + vl.cargo_filter())

    # ---- group window (advanced vehicle list) ----
    b.console("setting advanced_vehicle_list 2")
    b.call("show", "trains")
    b.wait_frames(3)
    _, number = run_list("TrainList", vl.gl_widget("WID_GL_FILTER_BY_CARGO"), "groups")
    vl.close_dropdown(b, "TrainList", number, vl.gl_widget("WID_GL_FILTER_BY_CARGO"))
    ctx.check(not ctx.health_problems(), "game still running")
