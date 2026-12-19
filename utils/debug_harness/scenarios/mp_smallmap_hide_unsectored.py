"""
Smallmap 'Hide unsectored' for spectators: a spectator owns no sectors, so the button is disabled for them and hides
nothing, also when it was switched on while the client still played in a company.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from custom_colour import SPECTATOR, company_of, console  # noqa: E402
from smallmap_hide_unsectored import CONFIG, map_pixels, open_industry_map, wid, widgets_of  # noqa: E402


def run(ctx):
    cluster = ctx.cluster(clients=1, seed=777, company="new", server_config=CONFIG)
    c1 = cluster.clients[0].bridge
    company = company_of(c1)
    hide = wid("WID_SM_HIDE_UNSECTORED")

    num, widgets = open_industry_map(c1, lambda: c1.wait_frames(3))
    ctx.check(not widgets[hide]["disabled"], f"in company {company} the button is enabled")

    full = map_pixels(ctx, c1, num, "company_all_industries")
    c1.click_widget("SmallMap", num, hide)
    c1.wait_frames(3)
    ctx.check(widgets_of(c1, num)[hide]["lowered"], "a click lowers the button")
    ctx.check(map_pixels(ctx, c1, num, "company_hide_no_rights") != full, "without building rights the industries are hidden")

    console(ctx, c1, "client1", "spectate")
    c1.wait_until(lambda b: b.info()["local_company"] == SPECTATOR, timeout=30, what="client1 spectating")
    c1.wait_frames(3)
    num = c1.find_windows("SmallMap")[0]["number"]
    ctx.check(widgets_of(c1, num)[hide]["disabled"], "for a spectator the button is disabled")
    ctx.check(map_pixels(ctx, c1, num, "spectator") == full, "and a spectator sees every industry")
    c1.click_widget("SmallMap", num, hide)
    c1.wait_frames(3)
    ctx.check(map_pixels(ctx, c1, num, "spectator_after_click") == full, "a click on the disabled button changes nothing")

    problems = cluster.health()
    ctx.check(not problems, f"no desync, crash or disconnect ({problems})")
