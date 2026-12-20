"""
Growth graph: Graphs > Growth graph shows for every company the change from year to year in percent, of the operating
profit or of the income ("Operating profit %" and "Income %" buttons in the title bar). The figure of a quarter compares
the four quarters ending with it with the four quarters before those. A company runs one bus in its first year and four
from its second year on; the shown figures are read through the 'company_graph.windows' watch and compared with figures
computed here from the amounts of the Income and Operating Profit graphs.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from ottd import BridgeError  # noqa: E402
from transport import Builder  # noqa: E402
from vehicle_list import click_dropdown_item, dropdown_items  # noqa: E402

WID_TN_GRAPHS = 12
WID_GG_OPERATING_PROFIT = 20
WID_GG_INCOME = 21

GRMN_OPERATING_PROFIT_GRAPH = -1
GRMN_INCOME_GRAPH = -2
GRMN_COMPANY_VALUE_GRAPH = -5
GRMN_CARGO_PAYMENT_RATES = -6
GRMN_GROWTH_GRAPH = -11

QUARTERS_PER_YEAR = 4

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"max_no_competitors": 0, "vehicle_breakdowns": 0},
}


def trunc_div(a: int, b: int) -> int:
    """Division rounding towards zero, as in C++."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def expected_growth(amounts: list) -> list:
    """The growth figures for the quarterly amounts of a graph, both oldest first; None where the year before is zero."""
    out = []
    for end in range(2 * QUARTERS_PER_YEAR, len(amounts) + 1):
        current = sum(amounts[end - QUARTERS_PER_YEAR:end])
        previous = sum(amounts[end - 2 * QUARTERS_PER_YEAR:end - QUARTERS_PER_YEAR])
        out.append(None if previous == 0 else trunc_div((current - previous) * 100, abs(previous)))
    return out


def graph(b, class_name: str) -> list:
    """The values the open company graph window shows for the first company, oldest first; None for a gap."""
    cls = b.find_windows(class_name)[0]["class"]
    for entry in filter(None, b.get("company_graph.windows")["company_graph.windows"].split(";")):
        window_class, _real_terms, datasets = entry.split(":")
        if int(window_class) != cls:
            continue
        values = datasets.split("|")[0].partition("=")[2]
        return [None if v == "-" else int(v) for v in values.split(",") if v]
    raise AssertionError(f"no graph window {class_name}")


def open_menu(b) -> dict:
    """Close other windows and open the Graphs menu of the toolbar; returns its items."""
    for w in b.windows():
        if w["class_name"] not in ("MainWindow", "MainToolbar", "Statusbar"):
            try:
                b.close_window(w["class"], w.get("number", 0))
            except BridgeError:
                pass  # Closed together with its parent.
    b.wait_frames(2)
    b.click_widget("MainToolbar", 0, WID_TN_GRAPHS)
    b.wait_frames(2)
    return dropdown_items(b)


def open_graph(b, result: int, class_name: str) -> None:
    """Open a graph from the Graphs menu of the toolbar."""
    open_menu(b)
    click_dropdown_item(b, result)
    b.step(2)
    b.wait_frames(4)
    assert len(b.find_windows(class_name)) == 1, f"{class_name} did not open"


def amounts(b, result: int, class_name: str) -> list:
    open_graph(b, result, class_name)
    return graph(b, class_name)


def select(b, widget: int) -> None:
    b.click_widget("GrowthGraph", 0, widget)
    b.wait_frames(2)
    b.step(2)
    b.wait_frames(2)


def run_until(b, month: str) -> None:
    while not b.info()["date"].startswith(month):
        b.step(500)
    b.step(2)


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "6262"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")

    # The menu entry, below the company value graph.
    items = open_menu(b)
    ctx.check(GRMN_GROWTH_GRAPH in items, "the Graphs menu has the growth graph entry")
    ctx.check(items[GRMN_COMPANY_VALUE_GRAPH][1] < items[GRMN_GROWTH_GRAPH][1] < items[GRMN_CARGO_PAYMENT_RATES][1],
              "the entry is between the company value graph and the cargo payment rates")
    ctx.screenshot(b, "graphs_menu")
    click_dropdown_item(b, GRMN_GROWTH_GRAPH)
    b.step(2)
    b.wait_frames(4)
    ctx.check_eq(len(b.find_windows("GrowthGraph")), 1, "the entry opens the growth graph")
    widgets = {w["index"] for w in b.widgets("GrowthGraph", 0)["widgets"]}
    ctx.check(WID_GG_OPERATING_PROFIT in widgets and WID_GG_INCOME in widgets, "the window has the operating profit and income buttons")
    ctx.check_eq(graph(b, "GrowthGraph"), [], "a new company has no growth figures")

    # One bus in the first year.
    b.docmd("MoneyCheat", 0, 50_000_000)
    builder = Builder(b, log=print)
    mx = b.info()["map"]["x"]
    txy = [(xy % mx, xy // mx) for xy in (b.obj("town", t, "xy")["xy"] for t in sorted(b.objs("town")))]
    ox, oy = txy[0]
    txy.sort(key=lambda p: (p[0] - ox) ** 2 + (p[1] - oy) ** 2)
    route = builder.build_road_route(txy[0], txy[1], vehicles=1)

    # Seven finished quarters are not enough for a figure; three more buses run from the second year on.
    run_until(b, "1991-01")
    builder.add_vehicles(route, 3)
    run_until(b, "1991-11")
    ctx.check_eq(len(amounts(b, GRMN_INCOME_GRAPH, "IncomeGraph")), 7, "seven finished quarters in November of the second year")
    open_graph(b, GRMN_GROWTH_GRAPH, "GrowthGraph")
    ctx.check_eq(graph(b, "GrowthGraph"), [], "no growth figure before two years have passed")

    # The first figure appears with the eighth quarter, in the open window.
    run_until(b, "1992-01")
    b.wait_frames(2)
    first = graph(b, "GrowthGraph")
    ctx.check_eq(len(first), 1, "the first growth figure appears after two years")

    run_until(b, "1993-08")
    income = amounts(b, GRMN_INCOME_GRAPH, "IncomeGraph")
    profit = amounts(b, GRMN_OPERATING_PROFIT_GRAPH, "OperatingProfitGraph")
    ctx.note(f"income per quarter: {income}")
    ctx.note(f"operating profit per quarter: {profit}")
    ctx.check_eq(len(income), 14, "14 finished quarters in three years and seven months")
    ctx.check(all(v is not None and v > 0 for v in income), "the buses earn money in every quarter")
    ctx.check(income != profit, "operating profit and income differ")

    # Operating profit is shown when the window opens.
    open_graph(b, GRMN_GROWTH_GRAPH, "GrowthGraph")
    shown = graph(b, "GrowthGraph")
    ctx.note(f"operating profit growth: {shown}")
    ctx.check_eq(len(shown), 7, "14 quarters give 7 growth figures")
    ctx.check_eq(shown, expected_growth(profit), "the window opens with the growth of the operating profit")
    ctx.check_eq(shown[0], first[0], "the figure of a quarter does not change later")
    ctx.screenshot(b, "growth_operating_profit")

    select(b, WID_GG_INCOME)
    shown = graph(b, "GrowthGraph")
    ctx.note(f"income growth: {shown}")
    ctx.check_eq(shown, expected_growth(income), "Income % shows the growth of the income")
    ctx.check(shown != expected_growth(profit), "the income figures differ from the operating profit figures")
    ctx.check(shown[0] > 100, f"four buses after one: the income of the second year more than doubled ({shown[0]}%)")
    ctx.check(abs(shown[-1]) < abs(shown[0]), f"with the same buses in both years the income changes less ({shown[-1]}%)")
    ctx.screenshot(b, "growth_income")

    select(b, WID_GG_OPERATING_PROFIT)
    ctx.check_eq(graph(b, "GrowthGraph"), expected_growth(profit), "Operating profit % shows the growth of the operating profit again")

    # The other graphs still show amounts.
    ctx.check_eq(amounts(b, GRMN_INCOME_GRAPH, "IncomeGraph"), income, "the income graph still shows the amounts")
