"""
MCP server: get_last_disconnect tells why a client lost the connection to a server (kick, shutdown, crash of the
server) or could not join it, and join_last_game brings the player back to the server and into their company.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mcp_client import McpClient  # noqa: E402
from ottd import free_port, parse_enum  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 7, "map_y": 7, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 2, "max_no_competitors": 0, "industry_density": 2},
}
SPECTATOR = 255
WID_QS_OK = parse_enum("widgets/misc_widget.h", "enum QueryStringWidgets")["WID_QS_OK"]


def in_menu(b):
    i = b.info()
    return not i["networking"] and i["game_mode"] == "menu"


def run(ctx):
    port = free_port()
    client_config = {"gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false"}}
    cluster = ctx.cluster(clients=1, seed=4242, company="new", server_config=CONFIG, client_config=client_config)
    server = cluster.server
    address = f"127.0.0.1:{cluster.server_port}"
    b = cluster.clients[0].bridge
    b.wait_until(lambda b: b.info()["local_company"] != SPECTATOR, timeout=60, what="client in its company")
    company = b.info()["local_company"]

    mcp = McpClient(port)
    mcp.initialize()
    lost = mcp.tool("get_last_disconnect")
    ctx.check_eq(lost, {"connection": "connected", "last_disconnect": None, "last_failed_join": None}, "nothing is reported before anything went wrong")
    ctx.check("does not allow" in (mcp.tool_error("join_last_game") or ""), "joining needs the permission of the player")
    b.console("setting gui.mcp_server_build 1")
    ctx.check_eq(mcp.tool("join_last_game")["state"], "already connected", "while connected there is nothing to join")

    # Kicked: the reason, the text of the kick, and where the player was.
    server.bridge.console(f'kick {b.info()["client_id"]} "testing the kick"')
    b.wait_until(in_menu, timeout=30, what="main menu after the kick")
    lost = mcp.tool("get_last_disconnect")
    ctx.note(f"kicked: {lost}")
    ctx.screenshot(b, "kicked")
    ctx.check_eq(lost["connection"], "not connected", "after the kick the client is not connected")
    last = lost["last_disconnect"]
    ctx.check_eq((last["reason"], last["detail"]), ("kicked", "testing the kick"), "a kick is reported with its text")
    ctx.check_eq((last["server_address"], last["company_id"]), (address, company), "with the server and the company")
    ctx.check(last["seconds_ago"] < 30 and last["date"].startswith("1990"), "and with the time")
    ctx.check(lost["last_failed_join"] is None, "a kick is not a failed join")

    joined = mcp.tool("join_last_game")
    ctx.note(f"joined: {joined}")
    ctx.check_eq((joined["state"], joined["server_address"]), ("joined", address), "join_last_game goes back to the server")
    ctx.check_eq(joined["own_company"]["id"], company, "and into the company of the player")
    ctx.check_eq(b.info()["local_company"], company, "the game agrees")
    ctx.check_eq(mcp.tool("get_company")["id"], company, "the other tools work again")
    ctx.screenshot(b, "rejoined")

    # Leaving on purpose is not an error.
    b.console("part")
    b.wait_until(in_menu, timeout=30, what="main menu after leaving")
    ctx.check_eq(mcp.tool("get_last_disconnect")["last_disconnect"]["reason"], "kicked", "leaving on purpose is not reported")

    # Never close a game of the player.
    b.console("newgame")
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=60, what="single player game")
    ctx.check("Another game is open" in (mcp.tool_error("join_last_game") or ""), "a single player game is not closed")
    ctx.check_eq(b.info()["game_mode"], "normal", "it goes on")
    b.console("part")
    b.wait_until(in_menu, timeout=30, what="main menu after the single player game")

    # A password which the game does not know: only the player can type it.
    server.bridge.console("set server_password srv")
    ctx.check_eq(mcp.tool("join_last_game")["state"], "password needed", "the assistant is told that a password is needed")
    query = b.find_windows("QueryString")[0]
    b.text("srv")
    b.click_widget("QueryString", query["number"], WID_QS_OK)
    joined = mcp.tool("join_last_game")
    ctx.check(joined["state"] in ("joined", "already connected"), f"a second call waits for the join which is going on ({joined})")
    b.wait_until(lambda b: b.info()["local_company"] == company, timeout=30, what="company after the password")

    # The server disappears without a word.
    server.proc.kill()
    server.proc.wait()
    b.wait_until(in_menu, timeout=60, what="main menu after the server died")
    last = mcp.tool("get_last_disconnect")["last_disconnect"]
    ctx.note(f"server died: {last}")
    ctx.check_eq(last["reason"], "connection lost", "a dead server is a lost connection")
    ctx.check(last["detail"] and last["seconds_since_last_packet"] >= 0, "with the error of the network")

    # Joining fails while the server is down, and this does not hide why the connection was lost.
    error = mcp.tool_error("join_last_game") or ""
    ctx.check("could not connect" in error and address in error, f"the reason of a failed join is told ({error})")
    lost = mcp.tool("get_last_disconnect")
    ctx.check_eq((lost["last_failed_join"]["reason"], lost["last_failed_join"]["while"]), ("could not connect", "connecting"), "the failed join is reported")
    ctx.check_eq(lost["last_disconnect"]["reason"], "connection lost", "next to the lost connection")

    # The server is back with a new game, without the company of the player.
    server.stop()
    server.start("-G", "4242", wait=120)
    server.bridge.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="new game of the server")
    b.wait_until(in_menu, timeout=30, what="main menu")
    joined = mcp.tool("join_last_game")
    ctx.check_eq((joined["state"], joined["own_company"]), ("joined", None), "without the company the player is a spectator")
    ctx.check("does not exist any more" in joined["note"], "and the assistant is told why")

    # The server is shut down properly. Its last message is lost when its process ends before the client has read it
    # (the system then resets the connection), so that is a lost connection for the client.
    server.stop()
    b.wait_until(in_menu, timeout=60, what="main menu after the shutdown")
    last = mcp.tool("get_last_disconnect")["last_disconnect"]
    ctx.note(f"server stopped: {last}")
    ctx.check(last["reason"] == "server shut down" or (last["reason"] == "connection lost" and last["detail"]), "a shutdown is reported, or the error of the network when its message was lost")
    ctx.check_eq(last["company_id"], None, "the player was a spectator")

    # The lost connections above are wanted; read their messages, so that only others count as problems.
    server.start("-G", "4242", wait=120)
    problems = [p for p in cluster.health() if "desync" in p.lower() or "not running" in p]
    ctx.check(not problems, "no desync and no crash: " + "; ".join(problems[:5]))
