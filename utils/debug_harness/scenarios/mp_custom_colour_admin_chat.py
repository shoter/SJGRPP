"""
Admin port chat on a game hosted by a player (non-dedicated server) whose company has a custom (RGB) colour, black
#000000: an admin port client, like a chat bridge, sends broadcast, company and private chat. The server sends these
in the host's name and prints them in the host company's colour, a text colour that is not a preset company colour.
The host may not crash, the client stays connected and the messages arrive.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (BLACK, AdminClient, ListenServer, check_alive, check_connected, company_of, set_custom_colour,  # noqa: E402
                           wait_message)


def run(ctx):
    game = ListenServer(ctx, clients=1, admin=True).start()
    host, c1 = game.host.bridge, game.clients[0].bridge
    host_company = host.info()["local_company"]
    co1 = company_of(c1)
    id1 = c1.info()["client_id"]
    ctx.check(host_company != 255 and host_company != co1, "the host plays in a company of its own")
    both = (("host", host), ("client1", c1))

    admin = AdminClient(game.admin_port)
    ctx.check(True, "admin port client logged in")

    def chat(action: str, dest_type: str, dest: int, message: str, what: str, receivers) -> None:
        marks = {"host": host.last_log_seq(), "client1": c1.last_log_seq()}
        try:
            admin.chat(action, dest_type, dest, message)
        except OSError as e:
            ctx.note(f"{what}: sending over the admin port failed: {e!r}")
        for name, b in receivers:
            wait_message(ctx, b, name, message, marks[name], what)
        check_alive(ctx, game.instances, what, settle=2.0)
        check_connected(ctx, c1, "client1", what)

    try:
        # Control: admin chat while the host company has a preset colour.
        chat("ChatBroadcast", "Broadcast", 0, "admin broadcast with a preset colour", "preset colour host, admin broadcast", both)

        set_custom_colour(ctx, host, BLACK, "host company")
        host.wait_ticks(5, timeout_ms=10000)

        chat("ChatBroadcast", "Broadcast", 0, "admin broadcast as the black host", "black host, admin broadcast", both)
        chat("ChatTeam", "Team", host_company, "admin company chat as the black host", "black host, admin company chat", (("host", host),))
        chat("ChatClient", "Client", id1, "admin private chat as the black host", "black host, admin private chat", (("client1", c1),))
    finally:
        admin.close()

    host.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, game.instances, "150 ticks later")
    ctx.screenshot(host, "host_chat")
