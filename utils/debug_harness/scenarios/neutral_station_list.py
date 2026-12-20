"""
Station list of the neutral stations: the stations menu of the toolbar has a 'Neutral stations' entry above the
companies. It opens a station list with the stations no company built: the stations of industries (oil rigs) and the
overseas stations, also the ones a company controls. The list can be limited to one kind (overseas stations, or the
stations of one type of industry) and the filters of the station list (facilities, name) work in it. 'Served by me'
limits it to the stations the company controls or has vehicles with orders to, where a cargo rating is over 1%.

Checks the menu entry, what the list shows, the kind filter, the facility and name filters, the 'Served by me' filter
(a controlled overseas station; an oil rig only once a ship of the company has loaded there), and that the station
list of a company is as before: no kind filter, its own stations and the oil rig it has orders to.
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import vehicle_list as vl  # noqa: E402
from custom_colour import widget  # noqa: E402
from transport import BuildError, Builder  # noqa: E402

OWNER_NONE = 29
IT_OIL_RIG = 5
NSK_ALL, NSK_OVERSEAS = 0x100, 0x101   # NeutralStationKind
SERVED_REFRESH = 250                   # ticks between rebuilds of the list with 'Served by me' on
EDGE_RANGE = 24                        # oil rigs are built this close to the map edge

CONFIG = {
    "economy": {"overseas_stations": 6, "overseas_fee": 100_000, "inflation": "false"},
    "difficulty": {"max_no_competitors": 0, "vehicle_breakdowns": 0, "quantity_sea_lakes": 3, "number_towns": 2},
    "construction": {"raw_industry_construction": 1},
    "game_creation": {"oil_refinery_limit": 32},
}


def stl(name: str) -> int:
    return widget("station_widget.h", "enum StationListWidgets", name)


def lists(b) -> dict[int, dict]:
    """The open station list windows: window number -> kind of neutral stations, stations shown, text of the kind drop down, caption."""
    out = {}
    for item in filter(None, b.get("station_list.windows")["station_list.windows"].split(";")):
        number, kind, ids, served, kind_text, caption = item.split(":", 5)
        out[int(number)] = {"kind": int(kind), "stations": [int(x) for x in ids.split(",") if x], "served": served == "1", "kind_text": kind_text,
                            "caption": re.sub("[\ue000-\uf8ff]", "", caption)}   # without the colour codes
    return out


def shown(b, number: int = OWNER_NONE) -> list[int]:
    b.wait_frames(3)
    return sorted(lists(b)[number]["stations"])


def widgets_of(b, number: int) -> dict:
    return {w["index"]: w for w in b.widgets("StationList", number)["widgets"] if "index" in w and w["width"] > 0 and w["height"] > 0}


def build_oil_rigs(ctx, builder: Builder, count: int) -> list[tuple[int, int]]:
    """Fund oil rigs on the sea near the map edge, far from each other; returns the north corner of the 6x6 sea area of each."""
    gmap = builder.fresh_map()
    spots = [(x, y) for x in range(3, gmap.sx - 8, 3) for y in range(3, gmap.sy - 8, 3)
             if min(x, y, gmap.sx - x, gmap.sy - y) < EDGE_RANGE and all(gmap.is_sea(x + dx, y + dy) for dx in range(6) for dy in range(6))]
    results = builder.test_many([("BuildIndustry", gmap.tile(x, y), IT_OIL_RIG, 0, True, 1) for x, y in spots[:300]])
    built = []
    for (x, y), res in zip(spots, results):
        if not res["success"] or any(abs(x - bx) + abs(y - by) < 40 for bx, by in built):
            continue
        if builder.cmd("BuildIndustry", gmap.tile(x, y), IT_OIL_RIG, 0, True, 1, allow_fail=True)["success"]:
            built.append((x, y))
        if len(built) == count:
            break
    ctx.check_eq(len(built), count, "oil rigs funded on the sea")
    return built


def build_dock_at_rig(b, builder: Builder, spots: list[tuple[int, int]], rigs: list[int]) -> tuple[int, int, int]:
    """A dock and a ship depot on the sea of an oil rig: (station of the rig, dock station, depot tile)."""
    gmap = builder.fresh_map()
    for x, y in spots:
        try:
            site = builder.overseas_dock_sites(gmap.tile(x + 5, y + 5))[0]   # a sea tile next to the rig
            dock, depot = builder.build_overseas_dock(site)
        except BuildError:
            continue
        rig = min(rigs, key=lambda s: sum(abs(p - q) for p, q in zip(gmap.xy(b.obj("station", s, "xy")["xy"]), (x, y))))
        return rig, dock, depot
    raise BuildError("no dock site on the sea of an oil rig")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "2"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2)
    company = b.info().get("local_company", 0)

    builder = Builder(b, log=lambda *_: None)
    builder.give_money(100_000_000)
    overseas = builder.overseas_stations()
    ctx.check(len(overseas) >= 2, f"the map has overseas stations ({len(overseas)})")

    before = set(b.objs("station"))
    spots = build_oil_rigs(ctx, builder, 2)
    # The station of an oil rig appears when the rig has been built up.
    for _ in range(60):
        if len(set(b.objs("station")) - before) == 2:
            break
        b.step(256)
    rigs = sorted(set(b.objs("station")) - before)
    ctx.check_eq(len(rigs), 2, "each oil rig has a station")
    ctx.check(all(b.obj("station", s, "owner")["owner"] == OWNER_NONE for s in rigs), "nobody owns the stations of the oil rigs")

    served_rig, dock, depot = build_dock_at_rig(b, builder, spots, rigs)
    other_rig = next(s for s in rigs if s != served_rig)
    controlled = sorted(overseas)[0]
    res = b.docmd("OverseasStationControl", 0, controlled, True)
    ctx.check(res["success"], f"the company takes control of overseas station {controlled} ({res.get('error')})")
    b.step(2)
    ctx.check_eq(b.obj("station", controlled, "owner")["owner"], company, "the company owns that overseas station now")
    neutral = sorted(list(overseas) + rigs)
    ctx.note(f"overseas {sorted(overseas)} (controlled: {controlled}), oil rigs {rigs}, company dock {dock} at the sea of oil rig {served_rig}")

    # The toolbar menu: 'Neutral stations' above the companies.
    b.click_widget("MainToolbar", 0, widget("toolbar_widget.h", "enum ToolbarNormalWidgets", "WID_TN_STATIONS"))
    b.wait_frames(3)
    items = vl.dropdown_items(b)
    ctx.check_eq(sorted(items), sorted([OWNER_NONE, company]), "the stations menu has the neutral stations and the company")
    ctx.check(items[OWNER_NONE][1] < items[company][1], "the neutral stations entry is above the companies")
    ctx.screenshot(b, "stations_menu")
    vl.click_dropdown_item(b, OWNER_NONE)
    ctx.check_eq([w["number"] for w in b.find_windows("StationList")], [OWNER_NONE], "a click on it opens the list of neutral stations")

    # What the list shows.
    widgets = widgets_of(b, OWNER_NONE)
    ctx.check_eq(shown(b), neutral, "the list shows the oil rigs and every overseas station")
    ctx.check_eq(lists(b)[OWNER_NONE]["caption"], f"Neutral stations - {len(neutral)} Stations", "the caption counts the neutral stations")
    ctx.check(controlled in shown(b), "also the overseas station a company controls")
    ctx.check(dock not in shown(b), "the station of the company is not in it")
    ctx.screenshot(b, "neutral_stations")

    # The kind filter.
    kind = stl("WID_STL_KINDDROPDOWN")
    ctx.check(kind in widgets, "the list has a kind drop down list")
    ctx.check_eq(lists(b)[OWNER_NONE]["kind_text"], "All kinds", "which shows all kinds at first")

    def choose(value: int, expected: list[int], text: str, what: str) -> None:
        b.click_widget("StationList", OWNER_NONE, kind)
        b.wait_frames(3)
        ctx.check_eq(sorted(vl.dropdown_items(b)), sorted([NSK_ALL, NSK_OVERSEAS, IT_OIL_RIG]), f"{what}: the kinds are all, overseas stations and oil rigs")
        if value == NSK_OVERSEAS:
            ctx.screenshot(b, "kind_dropdown")
        vl.click_dropdown_item(b, value)
        ctx.check_eq(shown(b), expected, f"{what}: the list shows these stations only")
        state = lists(b)[OWNER_NONE]
        ctx.check_eq(state["kind"], value, f"{what}: the kind is selected")
        ctx.check_eq(state["kind_text"], text, f"{what}: the drop down names the kind")
        ctx.check_eq(state["caption"], f"Neutral stations - {len(expected)} Station{'' if len(expected) == 1 else 's'}", f"{what}: the caption counts them")

    choose(NSK_OVERSEAS, sorted(overseas), "Overseas stations", "overseas stations")
    ctx.screenshot(b, "overseas_only")
    choose(IT_OIL_RIG, rigs, "Oil Rig", "oil rigs")
    ctx.screenshot(b, "oil_rigs_only")

    # The facility filter works together with the kind, and does not change the kinds on offer.
    b.click_widget("StationList", OWNER_NONE, stl("WID_STL_TRAIN"))
    ctx.check_eq(shown(b), [], "with the oil rigs selected, the train station filter leaves nothing")
    b.click_widget("StationList", OWNER_NONE, stl("WID_STL_AIRPLANE"))
    ctx.check_eq(shown(b), rigs, "the airport filter shows the oil rigs, which have a heliport")
    b.click_widget("StationList", OWNER_NONE, stl("WID_STL_FACILALL"))
    choose(NSK_ALL, neutral, "All kinds", "all kinds")

    # The name filter.
    b.click_widget("StationList", OWNER_NONE, stl("WID_STL_FILTER"))
    b.wait_frames(2)
    b.text("Oil")
    by_name = shown(b)
    ctx.check(set(rigs) <= set(by_name) and len(by_name) < len(neutral), f"typing 'Oil' in the name filter keeps the oil rigs and drops other stations ({by_name})")

    b.click_widget("StationList", OWNER_NONE, stl("WID_STL_FILTER"))
    b.key("escape")
    ctx.check_eq(shown(b), neutral, "clearing the name filter shows all again")

    # 'Served by me': the stations the company controls or has orders to, with a cargo rating over 1%.
    served = stl("WID_STL_SERVED")
    w = widgets_of(b, OWNER_NONE)
    ctx.check(served in w and "Served by me" in w[served]["text"] and not w[served]["disabled"] and not w[served]["lowered"],
              f"the list has a 'Served by me' button, off at first ({w.get(served)})")
    b.click_widget("StationList", OWNER_NONE, served)
    ctx.check(lists(b)[OWNER_NONE]["served"] and widgets_of(b, OWNER_NONE)[served]["lowered"], "a click lowers it")
    ctx.check_eq(shown(b), [controlled], "served: only the overseas station the company controls; not the others, not the oil rigs")

    ship = builder.build_vehicle(depot, builder.pick_engine("ship", "OIL_")["id"])
    builder.order(ship, "station", served_rig)
    builder.order(ship, "station", dock)
    b.step(SERVED_REFRESH + 6)
    ctx.check_eq(shown(b), [controlled], "served: orders to an oil rig are not enough while no cargo has a rating there")

    builder.start_vehicle(ship)
    for _ in range(80):
        if served_rig in shown(b):
            break
        b.step(SERVED_REFRESH)
    ctx.check_eq(shown(b), sorted([controlled, served_rig]), "served: once the ship has loaded at the oil rig, the list shows that rig by itself")
    ctx.check(other_rig not in shown(b), "served: the oil rig the company has no orders to stays out")
    ctx.screenshot(b, "served_by_me")
    choose(IT_OIL_RIG, [served_rig], "Oil Rig", "served oil rigs")
    choose(NSK_ALL, sorted([controlled, served_rig]), "All kinds", "served, all kinds")

    b.click_widget("StationList", OWNER_NONE, served)
    ctx.check(not lists(b)[OWNER_NONE]["served"], "a second click raises the button")
    ctx.check_eq(shown(b), neutral, "and every neutral station is listed again")

    # The station list of a company is as before.
    b.close_window("StationList", OWNER_NONE)
    b.call("show", "company_stations")
    b.wait_frames(3)
    ctx.check_eq([w["number"] for w in b.find_windows("StationList")], [company], "the station list of the company opens")
    own = shown(b, company)
    ctx.check_eq(own, sorted([dock, controlled, served_rig]),
                 "it shows the dock and the controlled overseas station of the company, and as before the oil rig its ship has orders to")
    cw = widgets_of(b, company)
    ctx.check(kind not in cw and served not in cw, "it has no kind drop down list and no 'Served by me' button")
    caption = lists(b)[company]["caption"]
    ctx.check(caption.endswith("- 3 Stations") and "Neutral" not in caption, f"its caption is as before ({caption})")
    ctx.screenshot(b, "company_stations")
