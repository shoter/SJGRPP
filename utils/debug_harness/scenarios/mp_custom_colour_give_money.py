"""
Giving money as a company with a custom (RGB) colour: client1 turns its company black (#000000) and gives money to
client2's company from the company window. The transfer is announced to everybody in the giving company's colour, so
no chat message has to be typed for a text colour which is not a preset company colour to reach the server and all
clients. Nobody may crash or lose the connection, the money has to arrive, and the receiver's chat box has to announce
the gift in the giving company's custom colour (for black, which has no bright shade, in a grey).
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (BLACK, SMALL_MAP, chat_box, check_alive, check_connected, company_of, nearest_palette_colour,  # noqa: E402
                           open_company_window, set_custom_colour, widget, window_names)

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

    def gifts(b) -> list[dict]:
        """The gift announcements in a chat box, newest first."""
        return [line for line in chat_box(b) if f"{AMOUNT:,}" in line["text"]]

    def transfer(giver, giver_name: str, dest: int, receiver, what: str) -> tuple:
        """Give money; returns the colour of the announcement in the receiver's chat box."""
        before = money(dest)
        announced = len(gifts(receiver))
        give_money(ctx, giver, dest, what)
        try:
            server.wait_until(lambda b: money(dest) >= before + ARRIVED, timeout=10, what="money to arrive")
        except Exception as e:  # noqa: BLE001 - the checks below say what went wrong
            ctx.note(f"{what}: {e!r}")
        check_alive(ctx, cluster.instances, what, settle=2.0)
        for name, b in (("client1", c1), ("client2", c2)):
            check_connected(ctx, b, name, what)
        ctx.check(money(dest) >= before + ARRIVED, f"{what}: the money arrived")
        try:
            receiver.wait_until(lambda b: len(gifts(b)) > announced, timeout=10, what="the gift to be announced")
        except Exception as e:  # noqa: BLE001 - the check below says what went wrong
            ctx.note(f"{what}: {e!r}")
        lines = gifts(receiver)
        ctx.check(len(lines) > announced, f"{what}: the receiver's chat box announces the gift ({lines[:1]})")
        ctx.check(lines[0]["palette"], f"{what}: the announcement is drawn in a company colour ({lines[0]})")
        return lines[0]["rgb"]

    # Control: a company with a preset colour gives money.
    transfer(c2, "client2", co1, c1, "preset colour company gives money")

    set_custom_colour(ctx, c1, BLACK, "black company")
    server.wait_ticks(5, timeout_ms=10000)
    rgb = transfer(c1, "client1", co2, c2, "black company gives money")
    ctx.check(max(rgb) - min(rgb) <= 24 and max(rgb) >= 90, f"the gift of the black company is announced in a grey ({rgb})")

    set_custom_colour(ctx, c1, nearest_palette_colour(0, 230, 0), "lime company")
    server.wait_ticks(5, timeout_ms=10000)
    rgb = transfer(c1, "client1", co2, c2, "lime company gives money")
    ctx.check(rgb[1] >= rgb[0] + 40 and rgb[1] >= rgb[2] + 40, f"the gift of the lime company is announced in green ({rgb})")

    server.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, cluster.instances, "150 ticks later")
    ctx.screenshot(c2, "client2_after_gift")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
