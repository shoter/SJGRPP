"""
Purchase window cargo filter with several cargoes: Ctrl+Click in the cargo drop down list adds and removes cargoes
without closing the list, the purchase list shows the vehicles which can carry each of the selected cargoes, a new
vehicle is refitted only when exactly one cargo is selected, and the two panels of the train purchase window have
their own selections.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import vehicle_list as vl  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0, "vehicle_breakdowns": 0},
    "gui": {"advanced_vehicle_list": 0, "dual_pane_train_purchase_window": "true"},
}
SHIPS, TRAINS = 2, 0   # window number of the purchase window without a depot: the vehicle type


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "7373"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(10)

    cargo = {e["cargo_label"]: e["cargo"] for e in b.call("engines") if e["capacity"] > 0}
    p, m, c, g, o = (cargo[label] for label in ("PASS", "MAIL", "COAL", "GOOD", "OIL_"))

    def open_purchase(kind, list_class):
        b.call("show", kind)
        b.wait_frames(3)
        number = next(w["number"] for w in b.windows() if w["class_name"] == list_class)
        b.click_widget(list_class, number, vl.vl_widget("WID_VL_AVAILABLE_VEHICLES"))
        b.wait_frames(3)
        b.close_window(list_class, number)
        b.wait_frames(2)

    def state(number, panel=0):
        b.wait_frames(3)
        found = [w for w in vl.purchase_windows(b) if w["number"] == number and w["panel"] == panel]
        ctx.check_eq(len(found), 1, "the purchase list is open")
        return found[0]

    def open_dropdown(number, filter_widget, what):
        b.click_widget("BuildVehicle", number, filter_widget)
        b.wait_frames(3)
        items = vl.dropdown_items(b)
        ctx.check(len(items) > 0, f"{what}: the cargo drop down list is open")
        return items

    def button_text(number, name):
        wid = vl.bv_widget(name)
        return next(w for w in b.widgets("BuildVehicle", number)["widgets"] if w["index"] == wid).get("text", "")

    # ---- ships: the cargo ships can be refitted to several cargoes ----
    open_purchase("ships", "ShipList")
    filter_widget = vl.bv_widget("WID_BV_CARGO_FILTER_DROPDOWN")
    s = state(SHIPS)
    every_ship = s["engines"]
    ctx.check(len(every_ship) >= 5 and s["special"] == vl.CF_ANY and not s["cargoes"], f"without a filter every ship is listed ({len(every_ship)})")
    ctx.check_eq(s["text"], "All cargo types", "button names the criteria")

    # What a single cargo shows, selected by a plain click which closes the list.
    single = {}
    for cid in (c, g, p, o):
        open_dropdown(SHIPS, filter_widget, "ships")
        vl.click_dropdown_item(b, cid)
        ctx.check(not vl.dropdown_items(b), "a click closes the drop down list")
        s = state(SHIPS)
        ctx.check(s["cargoes"] == {cid} and s["special"] == vl.CF_ANY, f"click selects cargo {cid} only ({sorted(s['cargoes'])})")
        single[cid] = s["engines"]
        ctx.check(0 < len(single[cid]) < len(every_ship), f"some ships can carry cargo {cid} ({len(single[cid])} of {len(every_ship)})")
    ctx.check_eq(s["text"], "Oil", "button names the cargo")
    ctx.check(single[c] & single[g] and not single[c] & single[o], "a ship carries coal and goods, no ship carries coal and oil")

    def check_ships(cargoes, what):
        s = state(SHIPS)
        ctx.check(s["cargoes"] == set(cargoes) and s["special"] == vl.CF_ANY, f"{what}: filter is {sorted(cargoes)} ({sorted(s['cargoes'])}, {s['special']})")
        expected = set(every_ship)
        for cid in cargoes:
            expected &= single[cid]
        ctx.check_eq(sorted(s["engines"]), sorted(expected), f"{what}: the list has the ships which can carry each selected cargo")
        return s

    # Ctrl+Click adds cargoes and leaves the list open.
    items = open_dropdown(SHIPS, filter_widget, "ships")
    vl.click_dropdown_item(b, c, ctrl=True)
    ctx.check_eq(sorted(vl.dropdown_items(b)), sorted(items), "Ctrl+Click leaves the drop down list open, with the same items")
    s = check_ships([o, c], "Ctrl+Click on coal with oil selected")
    ctx.check(not s["engines"], "no ship can carry both oil and coal")
    vl.click_dropdown_item(b, o, ctrl=True)
    check_ships([c], "Ctrl+Click on the selected oil")
    vl.click_dropdown_item(b, g, ctrl=True)
    s = check_ships([c, g], "Ctrl+Click on goods")
    ctx.check(len(s["engines"]) > 0, "cargo ships can carry both coal and goods")
    ctx.check("Coal" in s["text"] and "Goods" in s["text"], f"button lists the selected cargoes ({s['text']})")
    ctx.check(len(vl.dropdown_items(b)) > 0, "the drop down list is still open")
    ctx.screenshot(b, "ships_coal_and_goods")
    buy_text = button_text(SHIPS, "WID_BV_BUILD")
    ctx.check("Refit" not in buy_text and "Buy" in buy_text, f"with several cargoes selected the ship is bought without a refit ({buy_text})")

    # With exactly one cargo selected, which is not the cargo the ship carries when bought, the ship is refitted.
    default = {e["id"]: e["cargo"] for e in b.call("engines")}
    defaults = {default[e] for e in s["engines"]}
    ctx.check(len(defaults) == 1 and defaults <= {c, g}, f"the cargo ships carry coal or goods when bought ({defaults})")
    vl.click_dropdown_item(b, defaults.pop(), ctrl=True)
    ctx.check_eq(len(state(SHIPS)["cargoes"]), 1, "one cargo is left selected")
    refit_text = button_text(SHIPS, "WID_BV_BUILD")
    ctx.check("Refit" in refit_text, f"with one cargo selected the ship is bought and refitted ({refit_text})")

    # The special criteria are not combined with cargoes.
    vl.click_dropdown_item(b, vl.CF_ANY, ctrl=True)
    s = state(SHIPS)
    ctx.check(s["special"] == vl.CF_ANY and not s["cargoes"] and s["engines"] == every_ship, "Ctrl+Click on all cargo types shows every ship")
    vl.click_dropdown_item(b, c, ctrl=True)
    vl.click_dropdown_item(b, g, ctrl=True)
    check_ships([c, g], "coal and goods again")

    # The selection is remembered when the window is opened again.
    vl.close_dropdown(b, "BuildVehicle", SHIPS, filter_widget)
    ctx.check(not vl.dropdown_items(b), "the drop down list can be closed without a selection")
    b.close_window("BuildVehicle", SHIPS)
    b.wait_frames(2)
    open_purchase("ships", "ShipList")
    check_ships([c, g], "after opening the window again")
    open_dropdown(SHIPS, filter_widget, "ships")
    ctx.screenshot(b, "ships_reopened_coal_and_goods")

    # A plain click replaces a selection of several cargoes.
    vl.click_dropdown_item(b, p)
    ctx.check(not vl.dropdown_items(b), "a click closes the drop down list with several cargoes selected")
    check_ships([p], "click on passengers with several cargoes selected")
    open_dropdown(SHIPS, filter_widget, "ships")
    vl.click_dropdown_item(b, vl.CF_ANY)
    b.close_window("BuildVehicle", SHIPS)
    b.wait_frames(2)

    # ---- trains: locomotives and wagons have their own cargo filters ----
    open_purchase("trains", "TrainList")
    loco_widget, wagon_widget = vl.bv_widget("WID_BV_CARGO_FILTER_DROPDOWN_LOCO"), vl.bv_widget("WID_BV_CARGO_FILTER_DROPDOWN_WAGON")
    every_loco, every_wagon = state(TRAINS, 0)["engines"], state(TRAINS, 1)["engines"]
    ctx.check(len(every_loco) > 2 and len(every_wagon) > 5, f"locomotives and wagons are listed ({len(every_loco)}, {len(every_wagon)})")

    items = open_dropdown(TRAINS, wagon_widget, "wagons")
    ctx.check(vl.CF_ENGINES not in items and vl.CF_NONE in items, "the wagon list has no 'engines only' criteria")
    vl.click_dropdown_item(b, c, ctrl=True)
    coal_wagons = state(TRAINS, 1)["engines"]
    ctx.check(0 < len(coal_wagons) < len(every_wagon), f"Ctrl+Click on coal shows the coal wagons ({len(coal_wagons)})")
    vl.click_dropdown_item(b, m, ctrl=True)
    s = state(TRAINS, 1)
    ctx.check(s["cargoes"] == {c, m} and not s["engines"], "no wagon can carry both coal and mail")
    ctx.check(len(vl.dropdown_items(b)) > 0, "the drop down list of the wagons is still open")
    s = state(TRAINS, 0)
    ctx.check(s["special"] == vl.CF_ANY and not s["cargoes"] and s["engines"] == every_loco, "the locomotives are not filtered by the selection for wagons")
    ctx.screenshot(b, "trains_wagons_coal_and_mail")
    vl.click_dropdown_item(b, c, ctrl=True)
    mail_wagons = state(TRAINS, 1)["engines"]
    ctx.check(len(mail_wagons) > 0 and not mail_wagons & coal_wagons, "removing coal shows the mail wagons")
    vl.close_dropdown(b, "BuildVehicle", TRAINS, wagon_widget)

    open_dropdown(TRAINS, loco_widget, "locomotives")
    vl.click_dropdown_item(b, p, ctrl=True)
    pass_locos = state(TRAINS, 0)["engines"]
    ctx.check(0 < len(pass_locos) < len(every_loco), f"Ctrl+Click on passengers shows the multiple units ({len(pass_locos)})")
    vl.click_dropdown_item(b, c, ctrl=True)
    s = state(TRAINS, 0)
    both = s["engines"]
    ctx.check(s["cargoes"] == {p, c}, f"Ctrl+Click on coal selects passengers and coal ({sorted(s['cargoes'])})")
    vl.click_dropdown_item(b, p, ctrl=True)
    coal_locos = state(TRAINS, 0)["engines"]
    ctx.check(len(coal_locos) > 0 and len(both) > 0, f"the multiple units can be refitted to coal ({len(coal_locos)}, {len(both)})")
    ctx.check_eq(sorted(both), sorted(pass_locos & coal_locos), "passengers and coal show the locomotives which can carry each of them")
    s = state(TRAINS, 1)
    ctx.check(s["cargoes"] == {m} and s["engines"] == mail_wagons, "the wagons keep their own selection")
    vl.click_dropdown_item(b, vl.CF_NONE, ctrl=True)
    s = state(TRAINS, 0)
    ctx.check(s["special"] == vl.CF_NONE and not s["cargoes"] and s["engines"] == every_loco - pass_locos,
              "Ctrl+Click on 'none' shows the locomotives without cargo only")
    vl.click_dropdown_item(b, vl.CF_ANY)
    ctx.check(not vl.dropdown_items(b), "a click closes the drop down list of the locomotives")
    ctx.check(state(TRAINS, 0)["engines"] == every_loco, "every locomotive is listed again")

    # Leave the remembered filters as they were.
    open_dropdown(TRAINS, wagon_widget, "wagons")
    vl.click_dropdown_item(b, vl.CF_ANY)
    b.close_window("BuildVehicle", TRAINS)
    b.wait_frames(2)

    # ---- buying from a depot: the vehicle is refitted only when exactly one cargo is selected ----
    b.docmd("MoneyCheat", 0, 50_000_000)
    mx = b.info()["map"]["x"]
    depot = next(t for t in (30 * mx + 30 + i for i in range(0, 4000, 7)) if b.docmd("BuildTrainDepot", t, 0, 0)["success"])
    b.console(f"scrollto instant {depot}")
    b.wait_frames(3)
    pos = b.tile_screen(depot % mx, depot // mx)
    b.click(pos["x"], pos["y"])
    b.wait_frames(3)
    b.click_widget("VehicleDepot", depot, vl.widget("depot_widget.h", "enum DepotWidgets", "WID_D_BUILD"))
    b.wait_frames(3)
    default = {e["id"]: e["cargo"] for e in b.call("engines")}

    def buy(what):
        before = set(b.objs("vehicle"))
        b.click_widget("BuildVehicle", depot, vl.bv_widget("WID_BV_COMB_BUILD"))
        b.step(3)
        new = [b.obj("vehicle", v, "engine_type", "cargo_type", "cargo_cap") for v in sorted(set(b.objs("vehicle")) - before)]
        new = [v for v in new if v["cargo_cap"] > 0]
        ctx.check(len(new) > 0, f"{what}: a multiple unit was bought")
        return new[0]

    open_dropdown(depot, loco_widget, "depot locomotives")
    vl.click_dropdown_item(b, c, ctrl=True)
    s = state(depot, 0)
    ctx.check(s["cargoes"] == {c} and len(s["engines"]) > 0, "coal is selected for the locomotives of the depot")
    vl.click_dropdown_item(b, m, ctrl=True)
    ctx.check(state(depot, 0)["cargoes"] == {c, m}, "coal and mail are selected")
    vl.close_dropdown(b, "BuildVehicle", depot, loco_widget)
    v = buy("coal and mail")
    ctx.check(default[v["engine_type"]] not in (c, m), "the multiple unit carries neither coal nor mail when bought")
    ctx.check_eq(v["cargo_type"], default[v["engine_type"]], "with several cargoes selected the new vehicle is not refitted")

    open_dropdown(depot, loco_widget, "depot locomotives")
    vl.click_dropdown_item(b, m, ctrl=True)
    ctx.check(state(depot, 0)["cargoes"] == {c}, "only coal is left selected")
    vl.close_dropdown(b, "BuildVehicle", depot, loco_widget)
    v = buy("coal")
    ctx.check_eq(v["cargo_type"], c, "with one cargo selected the new vehicle is refitted to it")

    open_dropdown(depot, loco_widget, "depot locomotives")
    vl.click_dropdown_item(b, vl.CF_ANY)
    ctx.check(not ctx.health_problems(), "game still running")
