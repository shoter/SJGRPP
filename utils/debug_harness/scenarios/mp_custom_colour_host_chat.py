"""
A player hosting the game (non-dedicated server) whose own company has a custom (RGB) colour, black #000000, types
public, company and private chat. The host prints its own chat lines in its company's colour, a text colour that is
not a preset company colour: the host may not crash, the client stays connected and the messages arrive.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import BLACK, ListenServer, check_alive, check_connected, company_of, console, set_custom_colour, wait_message  # noqa: E402


def run(ctx):
    game = ListenServer(ctx, clients=1).start()
    host, c1 = game.host.bridge, game.clients[0].bridge
    host_company = host.info()["local_company"]
    co1 = company_of(c1)
    id1 = c1.info()["client_id"]
    ctx.check(host_company != 255 and host_company != co1, "the host plays in a company of its own")
    both = (("host", host), ("client1", c1))

    def say(command: str, what: str, needle: str, receivers) -> None:
        marks = {"host": host.last_log_seq(), "client1": c1.last_log_seq()}
        console(ctx, host, "host", command)
        for name, b in receivers:
            wait_message(ctx, b, name, needle, marks[name], what)
        check_alive(ctx, game.instances, what, settle=2.0)
        check_connected(ctx, c1, "client1", what)

    # Control: chat of the host while its company has a preset colour.
    say('say "chat of the preset colour host"', "preset colour host types chat", "chat of the preset colour host", both)

    set_custom_colour(ctx, host, BLACK, "host company")
    host.wait_ticks(5, timeout_ms=10000)

    say('say "public chat of the black host"', "black host types public chat", "public chat of the black host", both)
    say(f'say_company {co1 + 1} "company chat of the black host"', "black host types company chat", "company chat of the black host",
        (("client1", c1),))
    say(f'say_client {id1} "private chat of the black host"', "black host types private chat", "private chat of the black host",
        (("client1", c1),))

    host.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, game.instances, "150 ticks later")
    ctx.screenshot(host, "host_chat")
    ctx.screenshot(c1, "client1_chat")
