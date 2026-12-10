"""
Giving money as a company with a custom (RGB) colour: client1 turns its company black (#000000) and gives money to
client2's company from the company window. The transfer is announced to everybody in the giving company's colour, so
no chat message has to be typed for a text colour which is not a preset company colour to reach the server and all
clients. Nobody may crash or lose the connection, and the money has to arrive.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (BLACK, SMALL_MAP, check_alive, check_connected, company_of, open_company_window,  # noqa: E402
                           set_custom_colour, widget, window_names)

AMOUNT = 100_000
ARRIVED = AMOUNT - 20_000  # the receiving company keeps paying its bills meanwhile


def give_money(ctx, b, dest_company: int, what: str) -> None:
    """Company window of the other company > Give money > amount > OK."""
    open_company_window(b, dest_company)
    b.click_widget("Company", dest_company, widget("company_widget.h", "enum CompanyWidgets", "WID_C_GIVE_MONEY"))
    b.wait_frames(3)
    ctx.check(any(n == "QueryString" for n, _ in window_names(b)), f"{what}: the amount query opened")
    b.text(str(AMOUNT))
    b.wait_frames(2)
    query = next(w for w in b.windows() if w["class_name"] == "QueryString")
    b.click_widget("QueryString", query["number"], widget("misc_widget.h", "enum QueryStringWidgets", "WID_QS_OK"))
    b.wait_frames(3)


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config=SMALL_MAP)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    co1, co2 = company_of(c1), company_of(c2)
    setting = " ".join(server.console("setting give_money")).lower()
    ctx.check("is: 'true'" in setting or "is: 'on'" in setting, f"giving money is allowed on the server ({setting})")

    # Only money which is not borrowed can be given away.
    for company in (co1, co2):
        server.docmd("MoneyCheatAdmin", 0, 1_000_000, as_company=company)

    def money(company: int) -> int:
        return server.obj("company", company, "money")["money"]

    def transfer(giver, giver_name: str, dest: int, what: str) -> None:
        before = money(dest)
        give_money(ctx, giver, dest, what)
        try:
            server.wait_until(lambda b: money(dest) >= before + ARRIVED, timeout=10, what="money to arrive")
        except Exception as e:  # noqa: BLE001 - the checks below say what went wrong
            ctx.note(f"{what}: {e!r}")
        check_alive(ctx, cluster.instances, what, settle=2.0)
        for name, b in (("client1", c1), ("client2", c2)):
            check_connected(ctx, b, name, what)
        ctx.check(money(dest) >= before + ARRIVED, f"{what}: the money arrived")

    # Control: a company with a preset colour gives money.
    transfer(c2, "client2", co1, "preset colour company gives money")

    set_custom_colour(ctx, c1, BLACK, "black company")
    server.wait_ticks(5, timeout_ms=10000)
    transfer(c1, "client1", co2, "black company gives money")

    server.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, cluster.instances, "150 ticks later")
    ctx.screenshot(c2, "client2_after_gift")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
