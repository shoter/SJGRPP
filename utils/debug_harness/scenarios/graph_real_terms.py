"""
Real terms in the company graphs: the Operating Profit, Income and Company Value graphs have a "Real terms" button
left of the caption. When it is on, every amount is raised by the cost inflation since the end of its quarter, so it is
shown in today's money. The game runs three years and some months with 6%..8% cost inflation; the company only pays
loan interest, so its operating profit is negative. The shown values are read through the
'company_graph.windows' watch and compared with values computed here from the inflation history.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from ottd import BridgeError  # noqa: E402
from vehicle_list import click_dropdown_item  # noqa: E402

WID_TN_GRAPHS = 12
WID_GRAPH_REAL_TERMS = 19

GRMN_OPERATING_PROFIT_GRAPH = -1
GRMN_INCOME_GRAPH = -2
GRMN_DELIVERED_CARGO_GRAPH = -3
GRMN_PERFORMANCE_HISTORY_GRAPH = -4
GRMN_COMPANY_VALUE_GRAPH = -5

CONFIG = {
    "game_creation": {"map_x": 6, "map_y": 6, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 2, "max_no_competitors": 0, "vehicle_breakdowns": 0,
                   "initial_interest": 4},
    "economy": {"inflation": "true", "inflation_change_chance": 100,
                "inflation_cost_min": 6, "inflation_cost_max": 8,
                "inflation_income_min": 2, "inflation_income_max": 2},
}


def inflation(b) -> dict:
    """Parse the 'dump_inflation' console command: current cost inflation and the yearly history, 16 bit fractions."""
    out = {"history": []}
    for line in b.console("dump_inflation"):
        key, _, value = line.partition(": ")
        if key == "history":
            year, _cost, _income, prices, _payment = (int(v) for v in value.split())
            out["history"].append((year, prices))
        elif key == "inflation_prices":
            out["current"] = round(float(value) * 65536)
    return out


def trunc_div(a: int, b: int) -> int:
    """Division rounding towards zero, as in C++."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def inflation_at(state: dict, year: int, month: int, months_ago: int) -> int:
    """Cost inflation some months ago: linear between the starts of the years in the history and the present."""
    now = year * 12 + month
    target = now - months_ago
    if target >= now:
        return state["current"]
    next_time, next_value = now, state["current"]
    for hist_year, value in reversed(state["history"]):
        time = hist_year * 12
        if time >= next_time:
            continue
        if time <= target:
            return value + trunc_div((next_value - value) * (target - time), next_time - time)
        next_time, next_value = time, value
    return next_value


def convert(value: int, inflation_then: int, inflation_now: int) -> int:
    return trunc_div(value * inflation_now, inflation_then)


def graph(b, class_name: str) -> dict:
    """The state of an open company graph window: real terms flag and the values of the first company, oldest first."""
    cls = b.find_windows(class_name)[0]["class"]
    for entry in filter(None, b.get("company_graph.windows")["company_graph.windows"].split(";")):
        window_class, real_terms, datasets = entry.split(":")
        if int(window_class) != cls:
            continue
        values = datasets.split("|")[0].partition("=")[2]
        return {"real_terms": real_terms == "1", "values": [None if v == "-" else int(v) for v in values.split(",")]}
    raise AssertionError(f"no graph window {class_name}")


def open_graph(b, result: int, class_name: str) -> None:
    """Close other windows and open a graph from the Graphs menu of the toolbar."""
    for w in b.windows():
        if w["class_name"] not in ("MainWindow", "MainToolbar", "Statusbar"):
            try:
                b.close_window(w["class"], w.get("number", 0))
            except BridgeError:
                pass  # Closed together with its parent.
    b.wait_frames(2)
    b.click_widget("MainToolbar", 0, WID_TN_GRAPHS)
    b.wait_frames(2)
    click_dropdown_item(b, result)
    b.step(2)
    b.wait_frames(4)
    assert len(b.find_windows(class_name)) == 1, f"{class_name} did not open"


def has_button(b, class_name: str) -> bool:
    return any(w["index"] == WID_GRAPH_REAL_TERMS for w in b.widgets(class_name, 0)["widgets"])


def toggle(b, class_name: str) -> None:
    b.click_widget(class_name, 0, WID_GRAPH_REAL_TERMS)
    b.wait_frames(2)
    b.step(2)
    b.wait_frames(2)


def expected_real(b, nominal: list) -> list:
    """The real terms values for the nominal values of a graph, oldest first, computed from the inflation history."""
    state = inflation(b)
    year, month = (int(v) for v in b.info()["date"].split("-")[:2])
    month -= 1
    out = []
    for i, value in enumerate(nominal):
        quarters_ago = len(nominal) - 1 - i
        factor = inflation_at(state, year, month, month % 3 + 3 * quarters_ago)
        out.append(None if value is None else convert(value, factor, state["current"]))
    return out


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")

    # Three years and some months, so that the last quarters lie in a year which has not finished yet.
    while not b.info()["date"].startswith("1993-08"):
        b.step(500)
    state = inflation(b)
    ctx.note(f"date {b.info()['date']}, inflation {state}")
    rise = state["current"] / state["history"][0][1]
    ctx.check(rise > 1.2, f"cost inflation rose by more than 20% since the start of the game ({rise:.3f})")

    # Operating profit: nominal, real terms, and back.
    open_graph(b, GRMN_OPERATING_PROFIT_GRAPH, "OperatingProfitGraph")
    ctx.check(has_button(b, "OperatingProfitGraph"), "operating profit graph has the real terms button")
    nominal = graph(b, "OperatingProfitGraph")
    ctx.note(f"operating profit, nominal: {nominal['values']}")
    ctx.check(not nominal["real_terms"], "real terms is off when the graph opens")
    ctx.check_eq(len(nominal["values"]), 14, "14 finished quarters in three years and seven months")
    ctx.check(all(v is not None and v < 0 for v in nominal["values"]), "the company pays interest in every quarter")
    ctx.screenshot(b, "operating_profit_nominal")

    toggle(b, "OperatingProfitGraph")
    real = graph(b, "OperatingProfitGraph")
    ctx.note(f"operating profit, real terms: {real['values']}")
    ctx.check(real["real_terms"], "a click on the button turns real terms on")
    ctx.check_eq(real["values"], expected_real(b, nominal["values"]), "real terms values are the nominal values raised by the inflation since their quarter")
    ctx.check(all(abs(r) > abs(n) for r, n in zip(real["values"], nominal["values"])), "every real terms amount is larger than the nominal one")
    ratios = [r / n for r, n in zip(real["values"], nominal["values"])]
    ctx.check(all(a > b_ for a, b_ in zip(ratios, ratios[1:])), f"older quarters are raised more ({ratios[0]:.3f} .. {ratios[-1]:.3f})")
    ctx.check(ratios[0] > 1.2 and ratios[-1] < 1.02, "the oldest quarter is raised by over 20%, the last one by under 2%")
    ctx.screenshot(b, "operating_profit_real_terms")

    # A month later the inflation of the running year is known better; the shown values follow.
    month = b.info()["date"][:7]
    while b.info()["date"][:7] == month:
        b.step(200)
    b.step(2)
    later = graph(b, "OperatingProfitGraph")
    ctx.check_eq(later["values"], expected_real(b, nominal["values"]), "real terms values follow the inflation of the next month")
    ctx.check(all(abs(a) > abs(r) for a, r in zip(later["values"], real["values"])), "a month later every amount is worth more of today's money")

    toggle(b, "OperatingProfitGraph")
    ctx.check_eq(graph(b, "OperatingProfitGraph"), nominal, "a second click shows the nominal values again")

    # Income and company value have the button too.
    for result, class_name in ((GRMN_INCOME_GRAPH, "IncomeGraph"), (GRMN_COMPANY_VALUE_GRAPH, "CompanyValueGraph")):
        open_graph(b, result, class_name)
        ctx.check(has_button(b, class_name), f"{class_name} has the real terms button")
        before = graph(b, class_name)
        toggle(b, class_name)
        after = graph(b, class_name)
        ctx.check(after["real_terms"], f"{class_name}: real terms on")
        ctx.check_eq(after["values"], expected_real(b, before["values"]), f"{class_name}: real terms values")
        if class_name == "CompanyValueGraph":
            ctx.note(f"company value: {before['values']} -> {after['values']}")
            ctx.screenshot(b, "company_value_real_terms")

    # Graphs which do not show money do not have it.
    for result, class_name in ((GRMN_DELIVERED_CARGO_GRAPH, "DeliveredCargoGraph"), (GRMN_PERFORMANCE_HISTORY_GRAPH, "PerformanceGraph")):
        open_graph(b, result, class_name)
        ctx.check(not has_button(b, class_name), f"{class_name} has no real terms button")
