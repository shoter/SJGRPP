"""
Copy and paste of railways in multiplayer: a client pastes a few hundred pieces on a dedicated server. A paste is a
queue of ordinary build commands on the client, sent a few at a time: at most one per frame of the server and at most
four of which the result did not come back yet, where the server takes two commands of a client per frame and drops a
client with sixteen waiting (network.commands_per_frame, network.max_commands_in_queue).

Checks that the client copies and pastes 224 pieces without being dropped and without desync, that it never had more
than four commands under way, that commands the player gives during the paste still work, that the server and the
other client have the pasted railways exactly as the source, that a paste over railways of another company only fails
there, that the game has the same unique id on the server and both clients, and that a preset saved for 'This game'
carries that id.
"""

import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_clipboard as rc  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "quantity_sea_lakes": 0, "number_towns": 0, "industry_density": 0,
                   "max_no_competitors": 0, "vehicle_breakdowns": 0},
    "construction": {"freeform_edges": "true"},
}

W, H = 14, 8
MAX_IN_FLIGHT = 4   # RailPastePacing::NetworkClient()


def connected(server, name: str) -> bool:
    return name in "\n".join(server.console("clients"))


def run(ctx):
    cluster = ctx.cluster(clients=2, seed=4713, company="new", server_config=CONFIG)
    server = cluster.server.bridge
    c1, c2 = (c.bridge for c in cluster.clients)
    for b in (c1, c2):
        b.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
    mx = rc.map_size(c1)

    src, dst, blocked, spare = rc.find_flat(c1, W, H, 4)
    ctx.note(f"source at {src}, paste at {dst}, paste with obstacle at {blocked}")

    # --- The unique id of the game is the same for everybody on the server.
    ids = {name: rc.state(b)["game_id"] for name, b in (("server", server), ("client1", c1), ("client2", c2))}
    ctx.check(ids["server"] != 0 and len(set(ids.values())) == 1, f"the server and both clients have the same unique id of the game ({ids})")

    # --- Source: eight lines of track with a path signal on every tile.
    def tile(origin, dx, dy):
        return (origin[1] + dy) * mx + origin[0] + dx

    for row in range(H):
        res = c1.docmd("BuildRailroadTrack", tile(src, W - 1, row), tile(src, 0, row), rc.RAILTYPE_RAIL, rc.TRACK_X, 0, False)
        ctx.check(res["success"], f"client1 builds line {row}: {res.get('error')}")
        res = c1.docmd("BuildSignalTrack", tile(src, 0, row), tile(src, W - 1, row), rc.TRACK_X, rc.SIG_PATH_ONE_WAY, rc.ELECTRIC, 0, False, 0, 1)
        ctx.check(res["success"], f"client1 builds the signals of line {row}: {res.get('error')}")

    rc.gui_copy(c1, *src, W, H)
    st = rc.state(c1)
    total = st["clipboard"]["pieces"]
    ctx.check_eq((st["clipboard"]["track"], st["clipboard"]["signal"]), (W * H, W * H), "client1 copied the track and signal of every tile")

    # --- Paste, with the player building something else meanwhile.
    rc.gui_paste(c1, *dst, W, H)
    ctx.check(rc.state(c1)["paste"]["active"], "the paste started")
    started = time.monotonic()
    seen_in_flight = 0
    manual = 0
    while (st := rc.state(c1))["paste"]["active"]:
        seen_in_flight = max(seen_in_flight, st["paste"]["in_flight"])
        if manual < 6 and st["paste"]["built"] > 10 * (manual + 1):
            res = c1.docmd("BuildSingleRail", tile(spare, manual, 0), rc.RAILTYPE_RAIL, rc.TRACK_Y, 0)
            ctx.check(res["success"], f"a command of the player during the paste is executed ({manual + 1}): {res.get('error')}")
            manual += 1
        if time.monotonic() - started > 300:
            ctx.check(False, f"the paste did not finish in 300 seconds: {st['paste']}")
        time.sleep(0.05)
    seconds = time.monotonic() - started
    result = rc.state(c1)["paste"]
    ctx.note(f"paste of {total} pieces took {seconds:.1f} s ({total / seconds:.1f} commands per second), most under way: {result['max_in_flight']}")
    ctx.check_eq((result["built"], result["failed"], result["total"]), (total, 0, total), "every piece was built")
    ctx.check_eq(manual, 6, "the player gave six commands during the paste")
    ctx.check(1 <= result["max_in_flight"] <= MAX_IN_FLIGHT and seen_in_flight <= MAX_IN_FLIGHT,
              f"never more than {MAX_IN_FLIGHT} commands were under way ({result['max_in_flight']})")
    ctx.check(c1.info()["networking"] and connected(server, "client1"), "client1 is still connected to the server")
    ctx.screenshot(c1, "client1_pasted")

    # --- Everybody has the same railways.
    server.wait_ticks(20, timeout_ms=30000)
    c1.wait_ticks(5, timeout_ms=30000)
    c2.wait_ticks(5, timeout_ms=30000)
    want = rc.rail_tiles(server, *src, W, H)
    ctx.check_eq(len(want), W * H, "the server has the source")
    ctx.check(rc.rail_tiles(server, *dst, W, H) == want, "the server has the pasted railways exactly as the source")
    ctx.check(rc.rail_tiles(c2, *dst, W, H) == want, "client2 has them too")
    ctx.check(rc.rail_tiles(c1, *dst, W, H) == want, "and client1")
    before = rc.pieces(c1)
    rc.gui_copy(c1, *dst, W, H)
    ctx.check(rc.pieces(c1) == before, "a copy of the pasted area equals the copy of the source, signals included")
    ctx.screenshot(c2, "client2_sees_paste")

    # --- Railways of another company in the way: the paste fails there only, and is not sent there.
    for col in (3, 9):
        res = c2.docmd("BuildRailroadTrack", tile(blocked, col, H - 1), tile(blocked, col, 0), rc.RAILTYPE_RAIL, rc.TRACK_Y, 0, False)
        ctx.check(res["success"], f"client2 builds a line across the place of the next paste: {res.get('error')}")
    c1.wait_ticks(10, timeout_ms=30000)
    rc.gui_paste(c1, *blocked, W, H)
    c1.wait_until(lambda b: not rc.state(b)["paste"]["active"], timeout=300, interval=0.2, what="second paste")
    result = rc.state(c1)["paste"]
    # On the 16 tiles of client2 neither the track nor its signal can be built.
    ctx.check_eq((result["built"], result["failed"], result["total"]), (total - 32, 32, total), "the pieces on tiles of client2 fail, the rest is built")
    ctx.check(result["max_in_flight"] <= MAX_IN_FLIGHT, f"again never more than {MAX_IN_FLIGHT} commands under way ({result['max_in_flight']})")
    ctx.check_eq(len(c1.find_windows("ErrorMessage")), 1, "client1 gets one message for the whole paste")
    ctx.check(c1.info()["networking"] and connected(server, "client1"), "client1 is still connected")
    server.wait_ticks(20, timeout_ms=30000)
    owners = {k: v[3] for k, v in rc.rail_tiles(server, *blocked, W, H).items()}
    co1, co2 = c1.info()["local_company"], c2.info()["local_company"]
    ctx.check(all(owner == (co2 if k[0] in (3, 9) else co1) for k, owner in owners.items()) and len(owners) == W * H,
              "on the server the lines of client2 are untouched and all other tiles have the railways of client1")

    # --- A preset of 'This game' on a server carries the unique id of the server's game.
    rc.show_clipboard(c1)
    c1.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_SCOPE_GAME"))
    c1.wait_frames(1)
    c1.click_widget(rc.CLIPBOARD, 0, rc.rcb("WID_RCB_SAVE"))
    c1.wait_frames(2)
    c1.text("Server yard")
    c1.key("enter")
    c1.wait_frames(2)
    ctx.check_eq(rc.state(c1)["game"], ["Server yard"], "client1 saved a preset for this game")
    files = list(Path(cluster.clients[0].dir).rglob("rail_presets.json"))
    ctx.check(len(files) == 1, "in a file of its own personal directory")
    saved = json.loads(files[0].read_text(encoding="utf-8"))["presets"]
    ctx.check_eq([(p["name"], p["game_id"]) for p in saved], [("Server yard", ids["server"])], "with the unique id of the game of the server")
    ctx.check_eq(rc.state(c2)["game"], [], "client2 has its own presets, not those of client1")
    ctx.check(not list(Path(cluster.server.dir).rglob("rail_presets.json")), "nothing was stored on the server")

    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
