"""
Railway copy and paste with construction plans in multiplayer: a client copies a railway, pastes two plans and builds
them at the same time. The plans go through the normal build commands, paced to one command per tick and at most two
waiting for the server: the client must not be kicked (too many commands), nothing may desync, both plans are built
completely, and the server's map has the same railway as the client's.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import rail_copy_paste_lib as L  # noqa: E402

MP_CONFIG = {k: dict(v) for k, v in L.CONFIG.items()}
MP_CONFIG["difficulty"]["money_cheat_in_multiplayer"] = "true"


def run(ctx):
    cluster = ctx.cluster(clients=1, seed=777, company="new", server_config=MP_CONFIG, client_config=L.CONFIG)
    server = cluster.server.bridge
    b = cluster.clients[0].bridge
    b.wait_until(lambda b: b.info()["local_company"] != 255, timeout=60, what="client in its company")
    company = b.info()["local_company"]
    b.docmd("MoneyCheat", 0, 50_000_000)
    client_id = b.info()["client_id"]

    sx, sy = L.find_flat_area(b, 9, 7)
    L.build_sample(b, sx, sy)
    L.copy_area(b, sx, sy, sx + 8, sy + 6)
    original = L.clipboard(b)
    ctx.check(original is not None and len(original.pieces) == 24, "client copied the sample railway (24 pieces)")

    used = [(sx, sy, 9, 7)]
    targets = []
    t0 = None
    for turns in (0, 1):
        w, h = (original.h, original.w) if turns % 2 else (original.w, original.h)
        x, y = L.find_flat_area(b, w, h, avoid=used)
        used.append((x, y, w, h))
        L.rail_toolbar(b)
        if not L.widget_rect(b, "BuildToolbar", L.rat("WID_RAT_PASTE"))["lowered"]:
            L.click(b, "BuildToolbar", L.rat("WID_RAT_PASTE"))
        L.paste_at(b, x, y, turns)
        plan = L.plans(b)[-1]
        ctx.check_eq((plan["w"], plan["h"]), (w, h), f"plan {plan['id']} placed rotated {turns}x")
        if t0 is None:
            t0 = server.info()["tick_counter"]
        L.click(b, "RailPlans", L.rpl("WID_RPL_START"))
        targets.append((plan["id"], x, y, w, h, turns))
    b.key("esc")

    ctx.check(all(L.plan(b, pid)["state"] in (L.BUILDING, L.DONE) for pid, *_ in targets), "both plans started")
    b.wait_until(lambda b: all(L.plan(b, pid)["state"] in (L.DONE, L.DONE_FAILURES) for pid, *_ in targets),
                 timeout=240, what="both plans built")
    ticks = server.info()["tick_counter"] - t0
    L.look_at(b, targets[0][1] + 4, targets[0][2] + 3)
    ctx.screenshot(b, "mp_plans_built")
    for pid, *_ in targets:
        p = L.plan(b, pid)
        ctx.check_eq((p["state"], p["done"], p["failed"]), (L.DONE, p["total"], 0), f"plan {pid} built completely in multiplayer")
    sent = L.stat(b, "sent")
    ctx.note(f"{sent} commands in {ticks} ticks")
    ctx.check(L.stat(b, "max_in_flight") <= 2, f"at most two commands waiting for the server ({L.stat(b, 'max_in_flight')})")
    ctx.check(L.stat(b, "max_sent_per_tick") <= 1, f"at most one command sent per tick ({L.stat(b, 'max_sent_per_tick')})")
    ctx.check(sent >= 48 and ticks >= sent, f"{sent} commands spread over {ticks} ticks")

    info = b.info()
    ctx.check(info["networking"] and info["client_id"] == client_id and info["local_company"] == company,
              "client still connected in its company")
    problems = cluster.health()
    ctx.check(not problems, f"no desync, kick or error: {problems[:5]}")

    # The server has the same railway as the client.
    for pid, x, y, w, h, turns in targets:
        ours, theirs = b.tiles(x, y, w, h), server.tiles(x, y, w, h)
        ctx.check(all(ours[k] == theirs[k] for k in ("type", "owner", "sub", "bits")), f"plan {pid}: server map equals the client's")
        L.copy_area(b, x, y, x + w - 1, y + h - 1)
        ctx.check(L.canonical(L.clipboard(b)) == L.canonical(L.rotate(original, turns)),
                  f"plan {pid}: built railway is the copied one rotated {turns}x")
        b.key("esc")
