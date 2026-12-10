"""
The main colour of a company is its own: a custom colour which is the main (default livery, primary) colour of one
company is refused as main colour of another one, by the command and so on every client alike. It stays fine as
secondary colour and for vehicle types and groups.

The colour picker marks the main colours of the other companies with a cross, and updates the marks while it is open.
Picking a marked colour shows an error and changes nothing.

A colour picker which is open when the client moves to another company or to the spectators is closed: the colour
picked in it was meant for the company the client played then.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (DEFAULT_LIVERY, PALETTE, SMALL_MAP, SPECTATOR, check_alive, check_connected, company_colours, company_of,  # noqa: E402
                           console, open_colour_picker, palette_colour, pick_colour, picker_cell, read_png, window_names)

FIRST = 42    # main colour of the first company, a dark red
SECOND = 100  # main colour of the second company, a green
LATER = 150   # what the first company changes to, a blue
FREE = 70     # a colour nobody uses
BUS = 5       # LiveryScheme::Bus


def wait_colour(ctx, bridges, company: int, colour: int, what: str) -> None:
    for name, b in bridges:
        try:
            b.wait_until(lambda b: company_colours(b).get(company, {}).get("custom1") == colour, timeout=20, what=what)
            ok = True
        except Exception:  # noqa: BLE001
            ok = False
        ctx.check(ok, f"{what}: on {name} company {company} has the main colour #{colour & 0xFFFFFF:06X} ({company_colours(b).get(company)})")


def cell_pixel(ctx, b, index: int, label: str) -> tuple:
    """Colour in the middle of a colour of the picker's grid: the colour itself, or the cross on it."""
    x, y = picker_cell(b, index)
    b.move(5, 300)
    b.wait_frames(3)
    width, _, pixels = read_png(ctx.screenshot(b, label))
    return pixels[y * width + x]


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config=SMALL_MAP)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    co1, co2 = company_of(c1), company_of(c2)
    everyone = (("server", server), ("client1", c1), ("client2", c2))
    first, second, later = palette_colour(FIRST), palette_colour(SECOND), palette_colour(LATER)

    def main_colours() -> dict:
        return {name: {co: v["custom1"] for co, v in company_colours(b).items()} for name, b in everyone}

    # ---- the command ----
    ctx.check(c1.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, True, 0, first)["success"], f"company {co1} takes palette colour {FIRST} as main colour")
    wait_colour(ctx, everyone, co1, first, "first company")

    res = c2.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, True, 0, first)
    ctx.check(not res["success"], f"company {co2} cannot take the main colour of company {co1} as its main colour")
    ctx.note(f"error of the refused colour change: {res.get('error')!r}")
    ctx.check("another company" in str(res.get("error") or ""), "the error says that another company uses the colour", soft=True)
    ctx.check(c2.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, False, 0, first)["success"], "the same colour is fine as secondary colour")
    ctx.check(c2.docmd("SetCompanyColour", 0, BUS, True, 0, first)["success"], "the same colour is fine as primary colour of buses")
    res = c2.docmd("CreateGroup", 0, 0, 0xFFFF)
    ctx.check(res["success"] and c2.docmd("SetGroupLivery", 0, int(res.get("result_data", 0)), True, 0, first)["success"],
              "the same colour is fine as primary colour of a group")
    ctx.check(c1.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, True, 0, first)["success"], f"company {co1} can set its own main colour again")

    ctx.check(c2.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, True, 0, second)["success"], f"company {co2} takes palette colour {SECOND} as main colour")
    wait_colour(ctx, everyone, co2, second, "second company")
    ctx.check(not c1.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, True, 0, second)["success"],
              f"company {co1} cannot take the main colour of company {co2} either")
    server.wait_ticks(5, timeout_ms=10000)
    colours = main_colours()
    ctx.check(all(v == {co1: first, co2: second} for v in colours.values()), f"server and clients agree on the main colours: {colours}")

    # ---- the picker marks the colours of other companies ----
    open_colour_picker(c2, co2)
    ctx.check(cell_pixel(ctx, c2, FIRST, "picker_marks") != PALETTE[FIRST], f"palette colour {FIRST}, the other company's main colour, is crossed out")
    ctx.check_eq(cell_pixel(ctx, c2, SECOND, "picker_own"), PALETTE[SECOND], f"palette colour {SECOND}, the own main colour, is not crossed out")
    ctx.check_eq(cell_pixel(ctx, c2, FREE, "picker_free"), PALETTE[FREE], f"palette colour {FREE}, which nobody uses, is not crossed out")

    # Picking the crossed out colour changes nothing.
    pick_colour(c2, FIRST)
    server.wait_ticks(5, timeout_ms=10000)
    ctx.screenshot(c2, "picked_used_colour")
    ctx.check(any(n == "ErrorMessage" for n, _ in window_names(c2)), f"picking the crossed out colour shows an error ({window_names(c2)})", soft=True)
    colours = main_colours()
    ctx.check(all(v == {co1: first, co2: second} for v in colours.values()), f"picking the crossed out colour changed nothing: {colours}")

    # The marks follow the other company while the picker is open.
    open_colour_picker(c2, co2)
    ctx.check(c1.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, True, 0, later)["success"], f"company {co1} changes to palette colour {LATER}")
    wait_colour(ctx, everyone, co1, later, "first company changed")
    ctx.check_eq(cell_pixel(ctx, c2, FIRST, "picker_marks_updated"), PALETTE[FIRST], f"palette colour {FIRST} is free again and no longer crossed out")
    ctx.check(cell_pixel(ctx, c2, LATER, "picker_marks_updated_2") != PALETTE[LATER], f"palette colour {LATER} is crossed out now")

    # A free colour picked in the window is applied.
    pick_colour(c2, FIRST)
    wait_colour(ctx, everyone, co2, first, "second company picked the freed colour")

    # ---- the picker does not outlive the company it was opened for ----
    open_colour_picker(c2, co2)
    ctx.check(any(n == "CustomColourPicker" for n, _ in window_names(c2)), "picker open before leaving the company")
    console(ctx, c2, "client2", "spectate")
    c2.wait_until(lambda b: b.info()["local_company"] == SPECTATOR, timeout=30, what="client2 spectating")
    c2.wait_frames(5)
    ctx.check(not any(n == "CustomColourPicker" for n, _ in window_names(c2)), f"the picker closed when the client left its company ({window_names(c2)})")
    server.wait_ticks(5, timeout_ms=10000)
    colours = main_colours()
    ctx.check(all(v == {co1: later, co2: first} for v in colours.values()), f"leaving the company changed no colour: {colours}")

    check_alive(ctx, cluster.instances, "at the end", settle=2.0)
    check_connected(ctx, c1, "client1", "at the end")
    check_connected(ctx, c2, "client2", "at the end")
    problems = cluster.health()
    ctx.check(not problems, "no desync or disconnect messages" + (": " + "; ".join(problems[:5]) if problems else ""))
