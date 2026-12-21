"""
Average inflation: the Economy graph shows the average yearly cost and income inflation since the start of the game,
with compounding: the fixed yearly rate which turns the cumulative inflation of the start into the one of today.
The game starts in 1990 with inflation that began in 1920, so the baseline is not 1.0. It runs 18 years, longer than
the 16 years of history, and the baseline must stay at 1990. Save and load keep it. A game saved the way older builds
save it (without the baseline) gets the oldest year of its history as baseline when loaded, and keeps that from then on.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from variable_inflation import CONFIG, next_year, open_economy_graph  # noqa: E402

WID_GRAPH_FOOTER_CUSTOM = 7


def state(b) -> dict:
    """Parse the 'dump_inflation' console command; cumulative inflation as the 16 bit fixed point number of the game."""
    out = {"history": []}
    for line in b.console("dump_inflation"):
        key, _, value = line.partition(": ")
        if key == "history":
            year, cost, income, prices, payment = (int(v) for v in value.split())
            out["history"].append({"year": year, "cost": cost, "income": income, "prices": prices, "payment": payment})
        elif key in ("cost_rate", "income_rate"):
            out[key] = int(value)
        elif key in ("inflation_prices", "inflation_payment"):
            out[key] = round(float(value) * 65536)
        elif key == "baseline":
            out["base_year"], out["base_prices"], out["base_payment"] = (int(v) for v in value.split())
        elif key == "average":
            out["months"], out["average_cost"], out["average_income"] = (int(v) for v in value.split())
    return out


def expected_average(base: int, current: int, months: int) -> float:
    """Average yearly inflation in hundredths of a percent."""
    return ((current / base) ** (12 / months) - 1) * 10000


def footer(b) -> str:
    return next(w for w in b.widgets("EconomyGraph", 0)["widgets"] if w["index"] == WID_GRAPH_FOOTER_CUSTOM)["text"]


def footer_text(st: dict) -> str:
    """The numbers the footer of the Economy graph must show for a state."""
    return f"since {st['base_year']}: costs {st['average_cost'] / 100:.2f}%, income {st['average_income'] / 100:.2f}%"


def strip_colours(text: str) -> str:
    """Remove the control codes of the game (colours) from a widget text."""
    return "".join(ch for ch in text if ch.isascii() and ch.isprintable())


def check_average(ctx, b, what: str, base_year: int) -> dict:
    """Check baseline year, months and both averages against the cumulative inflation of the game."""
    st = state(b)
    date = b.info()["date"]
    months = (int(date[:4]) - base_year) * 12 + int(date[5:7]) - 1
    ctx.check_eq(st["base_year"], base_year, f"{what}: average measured from {base_year}")
    ctx.check_eq(st["months"], months, f"{what}: months since the baseline on {date}")
    for kind, base, current in (("cost", st["base_prices"], st["inflation_prices"]), ("income", st["base_payment"], st["inflation_payment"])):
        want = expected_average(base, current, months)
        ctx.check(abs(st[f"average_{kind}"] - want) <= 0.51, f"{what}: average {kind} inflation {st[f'average_{kind}']} is {want:.2f} ({base} -> {current} in {months} months)")
    return st


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")

    # Game start: the baseline is the inflation of 1920..1990, and nothing can be averaged yet.
    start = state(b)
    ctx.note(f"at start: {start}")
    ctx.check_eq(start["base_year"], 1990, "baseline is the start year")
    ctx.check(start["base_prices"] > 2 * 65536, f"baseline holds the cost inflation from before the start ({start['base_prices'] / 65536:.2f} times)")
    ctx.check_eq((start["base_prices"], start["base_payment"]), (start["history"][0]["prices"], start["history"][0]["payment"]),
                 "baseline is the cumulative inflation of the start")
    ctx.check_eq((start["months"], start["average_cost"], start["average_income"]), (0, 0, 0), "no average before the first month passed")

    # Three years: the cost rate moves every year, the income rate is fixed at 4%.
    for _ in range(3):
        next_year(b)
    b.step(74 * 31 * 4)  # some months into the year
    st = check_average(ctx, b, "after 3 years", 1990)
    ctx.check(400 <= st["average_income"] <= 412, f"income inflation fixed at 4% averages 4% ({st['average_income']})")
    ctx.check(300 <= st["average_cost"] <= 815, f"average cost inflation within the 3%..8% limits ({st['average_cost']})")
    rates = [h["cost"] for h in st["history"]]
    ctx.check(min(rates) * 10 - 5 <= st["average_cost"] <= max(rates) * 10 + 15, f"average cost inflation {st['average_cost']} lies between the rates of the years {rates}")

    ctx.check(open_economy_graph(ctx, b, lockstep=True), "Graphs > Economy opens the economy graph")
    text = strip_colours(footer(b))
    ctx.note(f"footer: {text}")
    ctx.check_eq(text, "Average yearly inflation " + footer_text(st), "footer of the economy graph after 3 years")
    ctx.screenshot(b, "economy_graph_average_3_years")

    # The footer follows the months while the window is open.
    b.step(74 * 31 * 2)
    b.wait_frames(2)
    later = state(b)
    ctx.check(later["months"] > st["months"], "months pass")
    ctx.check_eq(strip_colours(footer(b)), "Average yearly inflation " + footer_text(later), "footer follows the months")

    # 18 years: the history starts later than the game, the baseline does not.
    while int(b.info()["date"][:4]) < 2008:
        next_year(b)
    st = check_average(ctx, b, "after 18 years", 1990)
    ctx.check(st["history"][0]["year"] > 1990, f"history starts in {st['history'][0]['year']}, after the baseline")
    ctx.check_eq((st["base_prices"], st["base_payment"]), (start["base_prices"], start["base_payment"]), "baseline unchanged after 18 years")
    ctx.check(400 <= st["average_income"] <= 412, f"income inflation still averages 4% ({st['average_income']})")
    ctx.screenshot(b, "economy_graph_average_18_years")

    # Save and load keep the baseline.
    b.save_game("average")
    b.load_game("average")
    loaded = check_average(ctx, b, "after save/load", 1990)
    ctx.check(loaded == st, "inflation state after save/load")

    # A game saved by an older build has no baseline: the oldest year of the history becomes the baseline.
    b.old_inflation_save(True)
    b.save_game("average_old")
    b.old_inflation_save(False)
    b.load_game("average_old")
    old = state(b)
    oldest = old["history"][0]
    ctx.check(old["history"] == st["history"], "old save: rates and history kept")
    ctx.check_eq((old["base_year"], old["base_prices"], old["base_payment"]), (oldest["year"], oldest["prices"], oldest["payment"]),
                 "old save: baseline is the oldest year of the history")
    check_average(ctx, b, "old save", oldest["year"])
    ctx.check(open_economy_graph(ctx, b, lockstep=True), "economy graph opens in the game of the old save")
    ctx.check_eq(strip_colours(footer(b)), "Average yearly inflation " + footer_text(old), "old save: footer names the oldest known year")
    ctx.screenshot(b, "economy_graph_average_old_save")

    # From then on the baseline is kept: it does not follow the history, and it is saved.
    for _ in range(2):
        next_year(b)
    moved = check_average(ctx, b, "old save, 2 years later", oldest["year"])
    ctx.check(moved["history"][0]["year"] > oldest["year"], "history moved on")
    b.save_game("average_resaved")
    b.load_game("average_resaved")
    ctx.check(state(b) == moved, "baseline of the old save kept by a new save")

    # Inflation switched off: the average falls slowly, as nothing rises any more.
    b.console("setting inflation false")
    before = state(b)
    next_year(b)
    after = check_average(ctx, b, "a year without inflation", oldest["year"])
    ctx.check_eq(after["inflation_prices"], before["inflation_prices"], "no inflation applied")
    ctx.check(after["average_cost"] < before["average_cost"], f"average falls without inflation ({before['average_cost']} -> {after['average_cost']})")
