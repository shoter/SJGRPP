"""
Cargo payment calculator: the Cargo Payment Rates window has a "Calculator" button left of its shade box. It opens a
window which takes a cargo, a vehicle type, an amount of cargo, the distance between the stations, the distance
travelled by the vehicle and its average speed, and shows the income of the delivery: the total, the income per tile
travelled and the share of the full payment rate. A checkbox left of the distance travelled makes it the same as the
distance between the stations.

The numbers are typed into the window and its result is read through the 'cargo_payment_calculator' watch. The time in
transit of the calculator is also compared with a real train and a real bus: the ticks they need for a tile at a
constant speed.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from transport import Builder  # noqa: E402
from vehicle_list import click_dropdown_item, dropdown_items  # noqa: E402

WID_TN_GRAPHS = 12
GRMN_CARGO_PAYMENT_RATES = -6

WID_CPR_CALCULATOR = 22

WID_CPC_CARGO = 0
WID_CPC_VEHICLE_TYPE = 1
WID_CPC_AMOUNT = 2
WID_CPC_DISTANCE = 3
WID_CPC_TRAVELLED = 4
WID_CPC_SPEED = 5
WID_CPC_INCOME = 6
WID_CPC_SPEED_LABEL = 12
WID_CPC_SAME_DISTANCE = 13
WID_CPC_INCOME_PER_TILE = 14
WID_CPC_RATE_SHARE = 15

VEH_TRAIN, VEH_ROAD, VEH_SHIP, VEH_AIRCRAFT = range(4)

CARGO_AGING_TICKS = 185
RATES = "CargoPaymentRatesGraph"
CALC = "CargoPaymentCalculator"

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0, "vehicle_breakdowns": 0},
    "locale": {"units_velocity": 1},
    "vehicle": {"plane_speed": 4},
}


def ceil_div(a: int, b: int) -> int:
    return -(-a // b)


def expected_ticks(vehicle_type: int, tiles: int, kmhish: int, plane_speed: int) -> int:
    """Ticks a vehicle needs for a distance, as the game moves vehicles."""
    if vehicle_type == VEH_AIRCRAFT:
        return ceil_div(tiles * 16 * 256 * plane_speed, kmhish * 2)
    return ceil_div(tiles * 16 * 192 * 4, kmhish * 2 * 3)


def state(b) -> dict:
    """The inputs and the result of the calculator."""
    b.wait_frames(2)
    keys = ("cargo", "vehicle_type", "amount", "distance", "travelled", "speed", "kmhish", "ticks", "periods", "income",
            "same", "per_tile", "share")
    values = b.get("cargo_payment_calculator")["cargo_payment_calculator"].split(":")
    return dict(zip(keys, (int(v) for v in values)))


def widget(b, cls: str, index: int) -> dict:
    return next(w for w in b.widgets(cls, 0)["widgets"] if w.get("index") == index)


def type_number(b, widget_id: int, value: int) -> None:
    """Replace the number of an edit box of the calculator."""
    b.click_widget(CALC, 0, widget_id)
    b.wait_frames(2)
    for _ in range(8):
        b.key("backspace")
    b.text(str(value))
    b.wait_frames(2)
    b.key("escape")  # Leave the edit box: a click on a focused one opens the on-screen keyboard.
    b.wait_frames(2)


def choose(b, widget_id: int, result: int) -> None:
    """Choose an item of a drop down list of the calculator."""
    b.click_widget(CALC, 0, widget_id)
    b.wait_frames(3)
    click_dropdown_item(b, result)
    b.wait_frames(2)


def ticks_per_tile(b, vehicle: int, log) -> tuple[float, float] | None:
    """Measure a vehicle driving along an axis at a nearly constant speed: (ticks per tile, speed in its internal unit)."""
    window = 32
    for _ in range(800):
        before = b.obj("vehicle", vehicle, "cur_speed", "x_pos", "y_pos", "direction")
        b.step(window)
        after = b.obj("vehicle", vehicle, "cur_speed", "x_pos", "y_pos", "direction")
        speed = (before["cur_speed"] + after["cur_speed"]) / 2
        if before["cur_speed"] < 40 or abs(after["cur_speed"] - before["cur_speed"]) > speed * 0.1:
            continue
        if before["direction"] != after["direction"] or before["direction"] % 2 == 0:
            continue
        dx, dy = abs(after["x_pos"] - before["x_pos"]), abs(after["y_pos"] - before["y_pos"])
        if min(dx, dy) != 0 or max(dx, dy) < 12:
            continue
        log(f"vehicle {vehicle}: {max(dx, dy)} steps in {window} ticks at speed {before['cur_speed']}..{after['cur_speed']}")
        return window * 16 / max(dx, dy), speed
    return None


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "6262"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")

    # The button, left of the shade box of the Cargo Payment Rates window.
    b.click_widget("MainToolbar", 0, WID_TN_GRAPHS)
    b.wait_frames(2)
    click_dropdown_item(b, GRMN_CARGO_PAYMENT_RATES)
    b.step(2)
    b.wait_frames(4)
    ctx.check_eq(len(b.find_windows(RATES)), 1, "the cargo payment rates window is open")
    widgets = b.widgets(RATES, 0)["widgets"]
    button = widget(b, RATES, WID_CPR_CALCULATOR)
    shade = next(w for w in widgets if w.get("role") == "shadebox")
    caption = next(w for w in widgets if w.get("role") == "caption")
    ctx.check("Calculator" in button.get("text", ""), "the window has a Calculator button")
    ctx.check_eq(button["x"] + button["width"], shade["x"], "the button is directly left of the shade box")
    ctx.check_eq(caption["x"] + caption["width"], button["x"], "the button is right of the caption")
    ctx.check_eq(button["y"], shade["y"], "the button is in the title bar")
    ctx.screenshot(b, "payment_rates_button")

    ctx.check_eq(len(b.find_windows(CALC)), 0, "the calculator is not open yet")
    b.click_widget(RATES, 0, WID_CPR_CALCULATOR)
    b.wait_frames(4)
    ctx.check_eq(len(b.find_windows(CALC)), 1, "the button opens the calculator")
    ctx.check_eq(len(b.find_windows(RATES)), 1, "the cargo payment rates window stays open")

    # What the window opens with: 100 units over 100 tiles by a train at 100 km/h.
    first = state(b)
    ctx.note(f"initial state: {first}")
    ctx.check_eq((first["vehicle_type"], first["amount"], first["distance"], first["travelled"], first["speed"]),
                 (VEH_TRAIN, 100, 100, 100, 100), "the calculator opens with a train, 100 units, 100 tiles and speed 100")
    ctx.check_eq(first["kmhish"], 100, "100 km/h is 100 km-ish/h")
    ctx.check_eq(first["ticks"], 2048, "a train needs 2048 ticks for 100 tiles at 100 km/h")
    ctx.check_eq(first["periods"], 2048 // CARGO_AGING_TICKS, "the time in transit is counted in periods of 185 ticks")
    ctx.check(first["income"] > 0, f"the delivery earns money ({first['income']})")
    income_text = widget(b, CALC, WID_CPC_INCOME).get("text", "")
    ctx.note(f"income text: {income_text!r}")
    ctx.check(f"{first['income']:,}" in income_text, "the window shows the income")
    ctx.check("km/h" in widget(b, CALC, WID_CPC_SPEED_LABEL).get("text", ""), "the speed is asked in km/h")

    # The income per tile travelled and the share of the full rate.
    ctx.check("Total income" in income_text, "the income is named the total income")
    ctx.check_eq(first["per_tile"], first["income"] // 100, "the income per tile is the total over the 100 tiles travelled")
    per_tile_text = widget(b, CALC, WID_CPC_INCOME_PER_TILE).get("text", "")
    share_text = widget(b, CALC, WID_CPC_RATE_SHARE).get("text", "")
    ctx.note(f"per tile text: {per_tile_text!r}, share text: {share_text!r}")
    ctx.check("per tile" in per_tile_text and f"{first['per_tile']:,}" in per_tile_text, "the window shows the income per tile")
    ctx.check(0 < first["share"] <= 100, f"the delivery is paid with a share of the full rate ({first['share']}%)")
    ctx.check(f"{first['share']}%" in share_text, "the window shows the share of the full rate")
    income_w, per_tile_w, share_w = (widget(b, CALC, i) for i in (WID_CPC_INCOME, WID_CPC_INCOME_PER_TILE, WID_CPC_RATE_SHARE))
    ctx.check(income_w["y"] < per_tile_w["y"] < share_w["y"], "the income per tile and the share are below the total income")

    # The checkbox, left of the distance travelled: it is on at first.
    box, travelled_w, distance_w = (widget(b, CALC, i) for i in (WID_CPC_SAME_DISTANCE, WID_CPC_TRAVELLED, WID_CPC_DISTANCE))
    ctx.check_eq(first["same"], 1, "the distance travelled is the distance between the stations at first")
    ctx.check(box["x"] + box["width"] <= travelled_w["x"], "the checkbox is left of the distance travelled")
    ctx.check(box["y"] < travelled_w["y"] + travelled_w["height"] and travelled_w["y"] < box["y"] + box["height"],
              "the checkbox is in the row of the distance travelled")
    ctx.check_eq(travelled_w["x"] + travelled_w["width"], distance_w["x"] + distance_w["width"], "the edit boxes end at the same place")
    b.move(700, 400)  # Away from the button, so its tooltip is not in the picture.
    b.wait_frames(2)
    ctx.screenshot(b, "calculator")

    # The amount and the distance between the stations: the income is proportional to both.
    type_number(b, WID_CPC_AMOUNT, 200)
    s = state(b)
    ctx.check_eq(s["amount"], 200, "the amount of cargo can be typed")
    ctx.check(abs(s["income"] - 2 * first["income"]) <= 2, f"twice the cargo earns twice as much ({s['income']})")
    ctx.check_eq(s["ticks"], first["ticks"], "the amount does not change the time in transit")
    ctx.check(f"{s['income']:,}" in widget(b, CALC, WID_CPC_INCOME).get("text", ""), "the shown income follows the amount")
    type_number(b, WID_CPC_AMOUNT, 100)

    # With the checkbox on the distance travelled follows the distance between the stations and cannot be typed.
    type_number(b, WID_CPC_DISTANCE, 300)
    s = state(b)
    ctx.check_eq((s["distance"], s["travelled"]), (300, 300), "the distance travelled follows the distance between the stations")
    ctx.check_eq(s["ticks"], 3 * first["ticks"], "three times the distance takes three times as long")
    ctx.check_eq(s["per_tile"], s["income"] // 300, "the income per tile is for 300 tiles")
    ctx.check(s["share"] < first["share"], f"the longer way is paid with a smaller share ({s['share']}% < {first['share']}%)")
    type_number(b, WID_CPC_TRAVELLED, 50)  # The disabled edit box takes no focus.
    s = state(b)
    ctx.check_eq((s["same"], s["distance"], s["travelled"]), (1, 300, 300), "the distance travelled cannot be typed while the checkbox is on")
    b.move(700, 400)
    b.wait_frames(2)
    ctx.screenshot(b, "same_distance")

    # Off: the distance travelled is the own one again, and can be typed.
    b.click_widget(CALC, 0, WID_CPC_SAME_DISTANCE)
    s = state(b)
    ctx.check_eq((s["same"], s["distance"], s["travelled"]), (0, 300, 100), "without the checkbox the distance travelled is the own one")
    ctx.check_eq(s["ticks"], first["ticks"], "the time is the one of 100 tiles again")
    ctx.check_eq(s["per_tile"], s["income"] // 100, "the income per tile is for the 100 tiles travelled")
    type_number(b, WID_CPC_TRAVELLED, 150)
    s = state(b)
    ctx.check_eq(s["travelled"], 150, "the distance travelled can be typed again")
    ctx.check_eq(s["per_tile"], s["income"] // 150, "the income per tile follows the distance travelled")

    # On again: the typed distance is kept for later.
    b.click_widget(CALC, 0, WID_CPC_SAME_DISTANCE)
    s = state(b)
    ctx.check_eq((s["same"], s["travelled"]), (1, 300), "the checkbox takes the distance between the stations again")
    b.click_widget(CALC, 0, WID_CPC_SAME_DISTANCE)
    s = state(b)
    ctx.check_eq((s["same"], s["travelled"]), (0, 150), "the typed distance travelled comes back")
    type_number(b, WID_CPC_TRAVELLED, 100)
    type_number(b, WID_CPC_DISTANCE, 100)
    s = state(b)
    ctx.check_eq((s["income"], s["per_tile"], s["share"]), (first["income"], first["per_tile"], first["share"]),
                 "the first numbers give the first results again")

    type_number(b, WID_CPC_DISTANCE, 300)
    s = state(b)
    ctx.check_eq(s["distance"], 300, "the distance between the stations can be typed")
    ctx.check(abs(s["income"] - 3 * first["income"]) <= 3, f"three times the distance earns three times as much ({s['income']})")
    ctx.check_eq(s["ticks"], first["ticks"], "the distance between the stations does not change the time in transit")
    type_number(b, WID_CPC_DISTANCE, 100)
    ctx.check_eq(state(b)["income"], first["income"], "the first numbers give the first income again")

    # The distance travelled and the speed give the time in transit; a slow delivery earns less.
    type_number(b, WID_CPC_TRAVELLED, 1000)
    s = state(b)
    ctx.check_eq(s["travelled"], 1000, "the distance travelled can be typed")
    ctx.check_eq(s["ticks"], 20480, "ten times the way takes ten times as long")
    ctx.check_eq(s["periods"], 20480 // CARGO_AGING_TICKS, "the periods follow the distance travelled")
    ctx.check(s["income"] < first["income"], f"a detour of 900 tiles earns less ({s['income']} < {first['income']})")
    ctx.check_eq(s["per_tile"], s["income"] // 1000, "the income per tile is for the 1000 tiles of the detour")
    ctx.check(s["share"] < first["share"], f"the detour is paid with a smaller share ({s['share']}% < {first['share']}%)")
    ctx.check(f"{s['share']}%" in widget(b, CALC, WID_CPC_RATE_SHARE).get("text", ""), "the shown share follows the detour")
    detour = s["income"]

    type_number(b, WID_CPC_SPEED, 400)
    s = state(b)
    ctx.check_eq(s["speed"], 400, "the speed can be typed")
    ctx.check(397 <= s["kmhish"] <= 400, f"a train shown with 400 km/h has about 398 km-ish/h ({s['kmhish']})")
    ctx.check_eq(s["ticks"], expected_ticks(VEH_TRAIN, 1000, s["kmhish"], 4), "the time follows the speed")
    ctx.check(abs(s["ticks"] - 5120) < 50, f"four times the speed takes about a quarter of the time ({s['ticks']})")
    ctx.check(s["income"] > detour, f"a faster vehicle earns more on the detour ({s['income']} > {detour})")

    type_number(b, WID_CPC_SPEED, 0)
    s = state(b)
    ctx.check_eq(s["periods"], 65535, "a vehicle which does not move is in transit for ever")
    ctx.check(0 <= s["income"] < first["income"] // 50, f"cargo which is that late earns next to nothing ({s['income']})")

    type_number(b, WID_CPC_TRAVELLED, 100)
    type_number(b, WID_CPC_SPEED, 100)
    ctx.check_eq(state(b)["income"], first["income"], "the first numbers give the first income again")

    # The vehicle type: only aircraft take a different time for the same speed.
    b.click_widget(CALC, 0, WID_CPC_VEHICLE_TYPE)
    b.wait_frames(3)
    ctx.check_eq(sorted(dropdown_items(b)), [VEH_TRAIN, VEH_ROAD, VEH_SHIP, VEH_AIRCRAFT], "the four vehicle types can be chosen")
    ctx.screenshot(b, "vehicle_types")
    click_dropdown_item(b, VEH_ROAD)
    s = state(b)
    ctx.check_eq(s["vehicle_type"], VEH_ROAD, "the road vehicle is chosen")
    ctx.check_eq(s["ticks"], 2048, "a road vehicle needs 2048 ticks for 100 tiles at 100 km/h")
    ctx.check_eq(s["income"], first["income"], "the road vehicle earns as much as the train")
    ctx.check_eq(widget(b, CALC, WID_CPC_VEHICLE_TYPE).get("text"), "Road Vehicles", "the window shows the vehicle type")

    choose(b, WID_CPC_VEHICLE_TYPE, VEH_SHIP)
    s = state(b)
    ctx.check_eq(s["ticks"], expected_ticks(VEH_SHIP, 100, s["kmhish"], 4), "the time of a ship")
    choose(b, WID_CPC_VEHICLE_TYPE, VEH_AIRCRAFT)
    s = state(b)
    ctx.check_eq(s["ticks"], expected_ticks(VEH_AIRCRAFT, 100, s["kmhish"], 4), "the time of an aircraft, at plane speed 1/4")
    ctx.check(s["ticks"] > 4 * 2000, "an aircraft at plane speed 1/4 takes four times as long")
    ctx.check(s["income"] < first["income"], f"the slow aircraft earns less than the train ({s['income']} < {first['income']})")
    choose(b, WID_CPC_VEHICLE_TYPE, VEH_TRAIN)
    ctx.check_eq(state(b)["income"], first["income"], "the train gives the first income again")

    # The cargo.
    b.click_widget(CALC, 0, WID_CPC_CARGO)
    b.wait_frames(3)
    cargoes = sorted(dropdown_items(b))
    ctx.check(len(cargoes) >= 5 and first["cargo"] in cargoes, f"the cargoes of the game can be chosen ({cargoes})")
    incomes = {}
    b.click_widget(CALC, 0, WID_CPC_CARGO)  # Close the list again.
    b.wait_frames(3)
    for cargo in cargoes[:5]:
        choose(b, WID_CPC_CARGO, cargo)
        s = state(b)
        ctx.check_eq(s["cargo"], cargo, f"cargo {cargo} is chosen")
        incomes[cargo] = s["income"]
    ctx.note(f"income per cargo: {incomes}")
    ctx.check(len(set(incomes.values())) > 1, "the income depends on the cargo")
    ctx.check_eq(incomes[first["cargo"]], first["income"], "the first cargo gives the first income again")

    # The choices are kept when the window is closed and opened again.
    type_number(b, WID_CPC_AMOUNT, 250)
    b.close_window(CALC, 0)
    b.wait_frames(2)
    ctx.check_eq(len(b.find_windows(CALC)), 0, "the calculator is closed")
    b.click_widget(RATES, 0, WID_CPR_CALCULATOR)
    b.wait_frames(4)
    s = state(b)
    ctx.check_eq((s["amount"], s["cargo"], s["same"]), (250, cargoes[4], 0), "the calculator opens with the last numbers")

    # The velocity unit of the game: 62 mph is 99 km-ish/h.
    type_number(b, WID_CPC_SPEED, 62)
    b.console("setting units_velocity 0")
    b.wait_frames(4)
    s = state(b)
    ctx.check("mph" in widget(b, CALC, WID_CPC_SPEED_LABEL).get("text", ""), "the speed is asked in mph after the unit changed")
    ctx.check(98 <= s["kmhish"] <= 100, f"62 mph is about 99 km-ish/h ({s['kmhish']})")
    ctx.check_eq(s["ticks"], expected_ticks(VEH_TRAIN, 100, s["kmhish"], 4), "the time follows the speed in mph")
    b.console("setting units_velocity 1")
    b.wait_frames(4)
    b.close_window(CALC, 0)
    b.close_window(RATES, 0)

    # Real vehicles: the ticks for a tile at a constant speed are the ones of the calculator.
    b.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    txy = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]
    ox, oy = txy[0]
    txy.sort(key=lambda p: (p[0] - ox) ** 2 + (p[1] - oy) ** 2)

    road = builder.build_road_route(txy[0], txy[1], vehicles=1)
    measured = ticks_per_tile(b, road.vehicles[0], ctx.note)
    ctx.check(measured is not None, "the bus drives at a constant speed along an axis")
    if measured is not None:
        per_tile, speed = measured
        calc = 16 * 192 * 4 / (speed * 3)  # The speed unit of a road vehicle is half a km-ish/h.
        ctx.note(f"bus: {per_tile:.2f} ticks per tile measured, {calc:.2f} calculated at {speed / 2} km-ish/h")
        ctx.check(abs(per_tile - calc) <= calc * 0.08, "the bus needs the ticks per tile of the calculator")

    rail = builder.build_rail_route(txy[0], txy[2] if len(txy) > 2 else txy[1])
    measured = ticks_per_tile(b, rail.vehicles[0], ctx.note)
    ctx.check(measured is not None, "the train drives at a constant speed along an axis")
    if measured is not None:
        per_tile, speed = measured
        calc = 16 * 192 * 4 / (speed * 2 * 3)  # A train moves twice per tick.
        ctx.note(f"train: {per_tile:.2f} ticks per tile measured, {calc:.2f} calculated at {speed} km-ish/h")
        ctx.check(abs(per_tile - calc) <= calc * 0.08, "the train needs the ticks per tile of the calculator")
