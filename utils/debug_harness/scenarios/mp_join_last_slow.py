"""
"Join Last" on a slow computer: simulating what was missed while loading the map takes so long that the server runs more
than a day ahead meanwhile. The server then still considers the client to be catching up, and disconnects a client that
asks for its company ("protocol error"). The game has to wait until the server considers it caught up.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from mp_join_last import SPECTATOR, WID_SGI_JOIN_LAST, cfg_value, in_game  # noqa: E402
from ottd import Instance  # noqa: E402

SLOW_MS = 4000  # the server refuses clients that are more than 74 ticks behind, which is 2 seconds


def join_last(player, slow_ms):
    """Close the game, start it again at the main menu and click "Join Last"."""
    player.stop()
    player.start(prepare=False)
    b = player.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "menu" and b.find_windows("SelectGame"), what="main menu")
    b.slow_catch_up(slow_ms)
    b.click_widget("SelectGame", 0, WID_SGI_JOIN_LAST)
    b.wait_until(in_game, timeout=60, what="Join Last to join the server")
    return b


def back_in_company(b, company):
    """Wait until the client is in the company, or is out of the server."""
    b.wait_until(lambda b: not in_game(b) or b.info()["local_company"] == company, timeout=60, what="company or main menu")
    return in_game(b) and b.info()["local_company"] == company


def run(ctx):
    cluster = ctx.cluster(clients=0, seed=4242)
    player = Instance("player", root=ctx.out / "instances", save_config=True)
    ctx.instances.append(player)
    player.start()
    b = player.bridge
    b.console(f"connect 127.0.0.1:{cluster.server_port}#254")
    b.wait_until(lambda b: in_game(b) and b.info()["local_company"] != SPECTATOR, timeout=60, what="new company")
    company = b.info()["local_company"]
    b.console("company_pw secret")
    b.wait_until(lambda b: cfg_value(player, "secrets.cfg", "last_joined_company_pass") == "secret", timeout=20,
                 what="password in secrets.cfg")

    b = join_last(player, SLOW_MS)
    ok = back_in_company(b, company)
    ctx.screenshot(b, "join_last_slow")
    ctx.check(ok, "Join Last gets the player back into the passworded company")
    b.wait_ticks(150, timeout_ms=30000)
    ctx.check(in_game(b), "the player stays on the server")

    problems = [p for p in cluster.health() if "player" in p or "desync" in p.lower()]
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
