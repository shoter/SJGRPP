"""
Remote console on a game hosted by a player (non-dedicated server) whose company has a custom (RGB) colour, black
#000000: a client with the rcon password runs "say", "say_company" and "say_client" on the server. The messages are
sent in the host's name and printed in the host company's colour while the console output is redirected to the rcon
client. The host may not crash, and the rcon client may not be dropped for receiving a text colour that is not a
preset company colour.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (BLACK, RCON_PASSWORD, ListenServer, check_alive, check_connected, company_of, console,  # noqa: E402
                           set_custom_colour, wait_message)


def run(ctx):
    game = ListenServer(ctx, clients=1).start()
    host, c1 = game.host.bridge, game.clients[0].bridge
    host_company = host.info()["local_company"]
    co1 = company_of(c1)
    id1 = c1.info()["client_id"]
    ctx.check(host_company != 255 and host_company != co1, "the host plays in a company of its own")

    def rcon(command: str, what: str, needle: str) -> None:
        mark = c1.last_log_seq()
        console(ctx, c1, "client1", f'rcon {RCON_PASSWORD} "{command}"')
        wait_message(ctx, c1, "client1", needle, mark, what)
        check_alive(ctx, game.instances, what, settle=2.0)
        check_connected(ctx, c1, "client1", what)

    # Control: rcon chat while the host company has a preset colour.
    rcon('say \\"rcon say with a preset colour\\"', "preset colour host, rcon say", "rcon say with a preset colour")

    set_custom_colour(ctx, host, BLACK, "host company")
    host.wait_ticks(5, timeout_ms=10000)

    rcon('say \\"rcon say as the black host\\"', "black host, rcon say", "rcon say as the black host")
    rcon(f'say_company {co1 + 1} \\"rcon company chat as the black host\\"', "black host, rcon say_company",
         "rcon company chat as the black host")
    rcon(f'say_client {id1} \\"rcon private chat as the black host\\"', "black host, rcon say_client",
         "rcon private chat as the black host")
    # These two are no chat for client1, so the text can only reach it as the redirected console output of the host.
    rcon(f'say_company {host_company + 1} \\"rcon chat to the black host company\\"', "black host, rcon say_company to the host company",
         "rcon chat to the black host company")
    rcon('say_client 1 \\"rcon private chat to the black host itself\\"', "black host, rcon say_client to the host",
         "rcon private chat to the black host itself")

    host.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, game.instances, "150 ticks later")
    ctx.screenshot(c1, "client1_rcon")
