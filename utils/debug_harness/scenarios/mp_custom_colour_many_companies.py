"""
More companies than preset colours: with 16 companies in the game every preset colour is taken, so the 17th company
gets a generated custom colour, a colour of the game's palette, without anybody touching the colour picker. A client joins as that 17th company
and chats; its chat lines are printed in a text colour that is not a preset company colour. Nobody may crash or lose
the connection, and the message has to arrive.
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import (PALETTE, PICKABLE, PRESET_COLOURS, SMALL_MAP, check_alive, check_connected, company_colours, company_of,  # noqa: E402
                           console, rgb_of, run_of, wait_message)
from ottd import Instance  # noqa: E402

CONFIG = {k: dict(v) for k, v in SMALL_MAP.items()}
CONFIG["difficulty"]["max_no_competitors"] = 27
CONFIG["network"] = {"max_companies": 28}


def preset_colours(server) -> list[str]:
    """The preset colour name the server lists for each company."""
    return [m.group(1) for line in server.console("companies") if (m := re.match(r"#:\d+\(([^)]*)\)", line))]


def run(ctx):
    cluster = ctx.cluster(clients=1, seed=4242, company="new", server_config=CONFIG)
    server = cluster.server.bridge
    c1 = cluster.clients[0].bridge
    company_of(c1)

    # Fill the game up to 16 companies: they take all 16 preset colours.
    while len(server.objs("company")) < PRESET_COLOURS:
        before = len(server.objs("company"))
        server.console("start_ai")
        server.wait_until(lambda b: len(b.objs("company")) > before, timeout=20, what="AI company to start")
    colours = preset_colours(server)
    ctx.check_eq(len(colours), PRESET_COLOURS, "16 companies are in the game")
    ctx.check_eq(len(set(colours)), PRESET_COLOURS, f"the 16 companies use all 16 preset colours ({sorted(colours)})")

    # The 17th company is founded by a client joining the game.
    late = Instance("client2", mode="headless", root=cluster.root)
    cluster.clients.append(late)
    ctx.instances.append(late)
    cluster.start_client(late)
    c2 = late.bridge
    co2 = company_of(c2)
    cluster.write_state()
    colours = preset_colours(server)
    ctx.check_eq(len(colours), PRESET_COLOURS + 1, "the joining client founded the 17th company")
    ctx.check_eq(len(set(colours)), PRESET_COLOURS, "the 17th company has no preset colour of its own, so its colour is a generated custom colour")
    ctx.note(f"company {co2} of client2 is listed with the nearest preset colour '{colours[-1]}'")
    # The generated colour is a colour of the game's palette which is shaded with its own palette run and is not
    # nearly black; server and clients agree on it.
    seen = {name: company_colours(b).get(co2, {}).get("custom1", 0) for name, b in (("server", server), ("client1", c1), ("client2", c2))}
    ctx.check_eq(len(set(seen.values())), 1, f"server and clients agree on the colour of the 17th company ({seen})")
    generated = seen["server"]
    index = next((i for i in PICKABLE if generated >> 24 == 1 and PALETTE[i] == rgb_of(generated)), None)
    ctx.check(index is not None, f"the generated colour #{generated & 0xFFFFFF:06X} is a palette colour which can be picked (index {index})")
    if index is not None:
        ctx.check(len(run_of(index)) >= 8 and max(PALETTE[index]) >= 96,
                  f"the generated colour is part of a long palette run and not too dark (run of {len(run_of(index))}, {PALETTE[index]})")
    check_alive(ctx, cluster.instances, "17th company founded", settle=2.0)

    marks = {name: b.last_log_seq() for name, b in (("server", server), ("client1", c1), ("client2", c2))}
    console(ctx, c2, "client2", 'say "chat from the 17th company"')
    for name, b in (("server", server), ("client1", c1), ("client2", c2)):
        wait_message(ctx, b, name, "chat from the 17th company", marks[name], "17th company public chat")
    check_alive(ctx, cluster.instances, "17th company public chat", settle=2.0)
    for name, b in (("client1", c1), ("client2", c2)):
        check_connected(ctx, b, name, "17th company public chat")

    server.wait_ticks(150, timeout_ms=30000)
    check_alive(ctx, cluster.instances, "150 ticks later")
    ctx.screenshot(c1, "client1_chat")
    problems = cluster.health()
    ctx.check(not problems, "no desync/disconnect messages: " + "; ".join(problems[:5]))
