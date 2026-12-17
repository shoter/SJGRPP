"""
"Join Last" button of the main menu: the game remembers the last server joined (private.cfg), the company the
player was in there (private.cfg) and the passwords of the server and that company (secrets.cfg), and the button goes back to both,
also after the game was closed and started again.
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from ottd import Instance, parse_enum  # noqa: E402

WID_SGI_JOIN_LAST = parse_enum("widgets/intro_widget.h", "enum SelectGameIntroWidgets")["WID_SGI_JOIN_LAST"]
WID_QS_OK = parse_enum("widgets/misc_widget.h", "enum QueryStringWidgets")["WID_QS_OK"]
SPECTATOR = 255


def cfg_value(inst, file, key):
    """Value of a [network] setting in one of the instance's .cfg files, None when it is not there."""
    path = inst.dir / file
    if not path.exists():
        return None
    m = re.search(rf"^{key} = (.*)$", path.read_text(encoding="utf-8"), re.M)
    return m.group(1).strip() if m else None


def join_last_button(b):
    return next(w for w in b.widgets("SelectGame", 0)["widgets"] if w["index"] == WID_SGI_JOIN_LAST)


def in_game(b):
    i = b.info()
    return i["networking"] and i["game_mode"] == "normal" and i["client_id"] != 0


def restart_and_join_last(ctx, player, label, wait=True):
    """Close the game, start it again at the main menu and click "Join Last"."""
    player.stop()
    player.start(prepare=False)
    b = player.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "menu" and b.find_windows("SelectGame"), what="main menu")
    ctx.check(not join_last_button(b)["disabled"], f"{label}: Join Last is enabled after a restart of the game")
    ctx.screenshot(b, "menu_" + label.replace(" ", "_"))
    b.click_widget("SelectGame", 0, WID_SGI_JOIN_LAST)
    if wait:
        b.wait_until(in_game, timeout=120, what=f"{label}: Join Last to join the server")
    return b


def run(ctx):
    cluster = ctx.cluster(clients=0, seed=4242)
    server = cluster.server.bridge
    address = f"127.0.0.1:{cluster.server_port}"

    player = Instance("player", root=ctx.out / "instances", save_config=True)
    ctx.instances.append(player)
    player.start()
    b = player.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "menu" and b.find_windows("SelectGame"), what="main menu")

    # Never joined anything: nothing to go back to.
    button = join_last_button(b)
    ctx.check(button["disabled"], "Join Last is disabled before any server was joined")
    ctx.screenshot(b, "menu_never_joined")

    # Join, found a company, give it a password. All of it is in the .cfg files at once, not only at exit.
    b.console(f"connect {address}#254")
    b.wait_until(lambda b: in_game(b) and b.info()["local_company"] != SPECTATOR, timeout=120, what="new company")
    company = b.info()["local_company"]
    b.console("company_pw secret")
    b.wait_until(lambda b: cfg_value(player, "secrets.cfg", "last_joined_company_pass") == "secret", timeout=20,
                 what="password in secrets.cfg")
    ctx.check_eq(cfg_value(player, "private.cfg", "last_joined"), address, "server address is in private.cfg")
    ctx.check_eq(cfg_value(player, "private.cfg", "last_joined_company"), str(company), "company is in private.cfg")
    ctx.check(cfg_value(player, "private.cfg", "last_joined_company_pass") is None
              and cfg_value(player, "openttd.cfg", "last_joined_company_pass") is None,
              "the password is in secrets.cfg only")
    ctx.check(company in server.objs("company"), "the server has the company")

    # Game closed and started again: Join Last goes back to the server and into the passworded company.
    b = restart_and_join_last(ctx, player, "own company")
    b.wait_until(lambda b: b.info()["local_company"] == company, timeout=30, what="back in the company")
    ctx.check_eq(b.info()["local_company"], company, "Join Last puts the player back in the passworded company")
    ctx.check_eq(cfg_value(player, "secrets.cfg", "last_joined_company_pass"), "secret", "password still remembered")
    ctx.screenshot(b, "rejoined_company")

    # The password was changed behind the player's back: the player gets on the server, as a spectator.
    server.console(f"company_pw {company + 1} other")
    b = restart_and_join_last(ctx, player, "changed password")
    b.wait_ticks(150, timeout_ms=30000)
    ctx.check(in_game(b), "with an outdated password the player still is on the server")
    ctx.check_eq(b.info()["local_company"], SPECTATOR, "with an outdated password the player spectates")

    # Joining the company from inside the game, typing the password: that password is remembered too.
    b.console(f"join {company + 1} other")
    b.wait_until(lambda b: b.info()["local_company"] == company, timeout=30, what="join with the new password")
    b.wait_until(lambda b: cfg_value(player, "secrets.cfg", "last_joined_company_pass") == "other", timeout=20,
                 what="new password in secrets.cfg")
    b = restart_and_join_last(ctx, player, "typed password")
    b.wait_until(lambda b: b.info()["local_company"] == company, timeout=30, what="back in the company again")
    ctx.check_eq(b.info()["local_company"], company, "Join Last uses the password typed when joining the company")

    # A server password typed while joining is remembered, and Join Last sends it.
    server.console("set server_password srv")
    b = restart_and_join_last(ctx, player, "server password", wait=False)
    query = b.wait_until(lambda b: b.find_windows("QueryString"), timeout=60, what="server password dialog")[0]
    ctx.check(cfg_value(player, "secrets.cfg", "last_joined_server_pass") in (None, ""),
              "no server password is known before one was typed")
    b.text("srv")
    b.click_widget("QueryString", query["number"], WID_QS_OK)
    b.wait_until(lambda b: in_game(b) and b.info()["local_company"] == company, timeout=120, what="join with password")
    ctx.check_eq(cfg_value(player, "secrets.cfg", "last_joined_server_pass"), "srv", "server password is in secrets.cfg")
    ctx.check(cfg_value(player, "private.cfg", "last_joined_server_pass") is None
              and cfg_value(player, "openttd.cfg", "last_joined_server_pass") is None,
              "the server password is in secrets.cfg only")
    b = restart_and_join_last(ctx, player, "saved server password")
    ctx.check(not b.find_windows("QueryString"), "Join Last does not ask for the saved server password")
    b.wait_until(lambda b: b.info()["local_company"] == company, timeout=30, what="company on passworded server")
    ctx.check_eq(b.info()["local_company"], company, "Join Last gets into the passworded server and the company")

    # The server password was changed: the join is refused, and the outdated password is dropped so that the
    # next Join Last asks for it.
    server.console("set server_password changed")
    b = restart_and_join_last(ctx, player, "changed server password", wait=False)
    b.wait_until(lambda b: cfg_value(player, "secrets.cfg", "last_joined_server_pass") == "", timeout=60,
                 what="outdated server password dropped")
    ctx.check(not in_game(b), "a wrong saved server password does not get the player in")
    b = restart_and_join_last(ctx, player, "ask again", wait=False)
    query = b.wait_until(lambda b: b.find_windows("QueryString"), timeout=60, what="server password asked again")[0]
    b.text("changed")
    b.click_widget("QueryString", query["number"], WID_QS_OK)
    b.wait_until(lambda b: in_game(b) and b.info()["local_company"] == company, timeout=120, what="join, new password")
    ctx.check_eq(cfg_value(player, "secrets.cfg", "last_joined_server_pass"), "changed",
                 "the new server password is remembered")

    # Leaving the company is remembered as well: Join Last then only joins the server.
    b.console("join 255")
    b.wait_until(lambda b: b.info()["local_company"] == SPECTATOR, timeout=30, what="spectating")
    b.wait_until(lambda b: cfg_value(player, "private.cfg", "last_joined_company") == str(SPECTATOR), timeout=20,
                 what="spectating in private.cfg")
    ctx.check_eq(cfg_value(player, "secrets.cfg", "last_joined_company_pass"), "", "password forgotten on leaving")
    b = restart_and_join_last(ctx, player, "spectator")
    b.wait_ticks(150, timeout_ms=30000)
    ctx.check_eq(b.info()["local_company"], SPECTATOR, "Join Last leaves a player who was spectating a spectator")

    problems = [p for p in cluster.health() if "player" in p or "desync" in p.lower()]
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
