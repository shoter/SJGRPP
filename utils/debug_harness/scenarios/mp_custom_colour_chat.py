"""
Chat of a company with a custom (RGB) colour: client1 gives its company custom colours which are far from every preset
colour (black #000000 first) and sends public, company and private chat messages. Chat lines are printed in the
company's colour, so the server and every client have to cope with a text colour that is not a preset company colour:
nobody may crash or lose the connection, and the messages have to arrive.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (AWKWARD_COLOURS, SMALL_MAP, check_alive, check_connected, company_of, console, set_custom_colour,  # noqa: E402
                           wait_message)


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4242, company="new", server_config=SMALL_MAP)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    co1, co2 = company_of(c1), company_of(c2)
    id2 = c2.info()["client_id"]

    def after(what: str, needle: str, marks: dict, receivers) -> None:
        for name, b in receivers:
            wait_message(ctx, b, name, needle, marks[name], what)
        check_alive(ctx, cluster.instances, what, settle=2.0)
        for name, b in (("client1", c1), ("client2", c2)):
            check_connected(ctx, b, name, what)

    def marks() -> dict:
        return {name: b.last_log_seq() for name, b in (("server", server), ("client1", c1), ("client2", c2))}

    everyone = (("server", server), ("client1", c1), ("client2", c2))

    # Control: chat of a company with a preset colour.
    m = marks()
    console(ctx, c2, "client2", 'say "preset colour chat"')
    after("preset colour public chat", "preset colour chat", m, everyone)

    for label, colour in AWKWARD_COLOURS.items():
        set_custom_colour(ctx, c1, colour, f"{label} company")
        server.wait_ticks(5, timeout_ms=10000)
        m = marks()
        console(ctx, c1, "client1", f'say "public chat from the {label} company"')
        after(f"{label} public chat", f"public chat from the {label} company", m, everyone)

    set_custom_colour(ctx, c1, AWKWARD_COLOURS["black"], "black company again")
    server.wait_ticks(5, timeout_ms=10000)

    m = marks()
    console(ctx, c1, "client1", f'say_company {co2 + 1} "company chat from the black company"')
    after("black company chat to the other company", "company chat from the black company", m, (("client2", c2),))

    m = marks()
    console(ctx, c1, "client1", f'say_company {co1 + 1} "own company chat of the black company"')
    after("black company chat to its own company", "own company chat of the black company", m, (("client1", c1),))

    m = marks()
    console(ctx, c1, "client1", f'say_client {id2} "private chat from the black company"')
    after("black private chat", "private chat from the black company", m, (("client2", c2),))

    # Private chat to the server itself is printed there in the sender's colour.
    m = marks()
    console(ctx, c1, "client1", 'say_client 1 "private chat to the server from the black company"')
    after("black private chat to the server", "private chat to the server from the black company", m, (("server", server),))

    # The game goes on for everyone.
    server.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, cluster.instances, "150 ticks later")
    ctx.screenshot(c2, "client2_chat")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
