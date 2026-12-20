"""
Nearby chain of an industry: the industry window has a 'Nearby Chain' button between 'Industry Chain' and 'Cargo Graph'.
It opens a window that lists, per cargo the industry accepts, the industries on the map that produce it, and per cargo
it produces the industries that accept it, by type, nearest first. Ticking an industry (or a cargo, for all its
industries) draws a line to it in the main view. A drop down list sets the maximum distance of the listed industries
(200, 500, 1000, 2000 tiles or a custom value) and 'Hide unsectored' leaves out the industries outside the sectors the
company owns building rights in.

Checks the button, the list against one computed here from the industries of the map, the presets and a custom value
of the maximum distance and that the choice is kept in the settings, the tick boxes and the lines they draw, the button
that opens an industry, 'Hide unsectored' with no rights and with one sector, that the lines go when the window closes,
and that 'Hide unsectored' is disabled in a game without sectors.
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import vehicle_list as vl  # noqa: E402
from custom_colour import read_png, widget  # noqa: E402

CONFIG = {
    "game_creation": {"map_x": 9, "map_y": 9, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 2, "max_no_competitors": 0, "vehicle_breakdowns": 0, "industry_density": 5},
    "economy": {"sectors": "true", "sector_size": 8192, "sector_price_per_tile": 100},
}
NO_SECTORS = {**CONFIG, "economy": {"sectors": "false"}}

# Cargoes of the temperate climate, and what its industry types produce and accept.
PASSENGERS, COAL, MAIL, OIL, LIVESTOCK, GOODS, GRAIN, WOOD, IRON_ORE, STEEL, VALUABLES = range(11)
IT_FACTORY, IT_STEEL_MILL = 6, 8
TEMPERATE = {   # type: (produced, accepted)
    0: ({COAL}, set()),                             # coal mine
    1: (set(), {COAL}),                             # power station
    2: ({GOODS}, {WOOD}),                           # sawmill
    3: ({WOOD}, set()),                             # forest
    4: ({GOODS}, {OIL}),                            # oil refinery
    5: ({OIL, PASSENGERS}, set()),                  # oil rig
    6: ({GOODS}, {LIVESTOCK, GRAIN, STEEL}),        # factory
    8: ({STEEL}, {IRON_ORE}),                       # steel mill
    9: ({GRAIN, LIVESTOCK}, set()),                 # farm
    11: ({OIL}, set()),                             # oil wells
    12: ({VALUABLES}, {VALUABLES}),                 # bank
    18: ({IRON_ORE}, set()),                        # iron ore mine
}
ACCEPT_ORDER = {IT_FACTORY: [LIVESTOCK, GRAIN, STEEL], IT_STEEL_MILL: [IRON_ORE]}
PRESETS = [200, 500, 1000, 2000]
CUSTOM = -1
LINE_SUPPLIER = (128, 196, 252)   # light blue: cargo comes to the industry
LINE_CLIENT = (252, 252, 0)       # yellow: cargo goes from the industry


def icl(name: str) -> int:
    return widget("industry_widget.h", "enum IndustryChainLinksWidgets", name)


def iv(name: str) -> int:
    return widget("industry_widget.h", "enum IndustryViewWidgets", name)


def sector_of(b, tile: int) -> int:
    return int(re.search(r"sector (-?\d+)", " ".join(b.console(f"sectors {tile}")))[1])


def read_industries(b) -> dict[int, dict]:
    mx = b.info()["map"]["x"]
    out = {}
    for i in b.objs("industry"):
        o = b.obj("industry", i, "type", "location.tile", "location.w", "location.h")
        t, w, h = o["location.tile"], o["location.w"], o["location.h"]
        out[i] = {"type": o["type"], "x": t % mx, "y": t // mx, "w": w, "h": h,
                  "centre": (t // mx + h // 2) * mx + t % mx + w // 2,
                  "corners": (t, t + w - 1, t + (h - 1) * mx, t + (h - 1) * mx + w - 1)}
    return out


def distance(a: dict, c: dict) -> int:
    """Manhattan distance between the centres of two industries, as the window counts it."""
    def axis(p, s):
        v = (a[p] * 2 + a[s]) - (c[p] * 2 + c[s])
        return abs(v) // 2
    return axis("x", "w") + axis("y", "h")


def expected_links(industries: dict, self_id: int, max_distance: int, only: set[int] | None = None) -> dict:
    """What the window of an industry lists: {'S<cargo>' or 'C<cargo>': [(type, [(industry, distance), ...]), ...]}."""
    me = industries[self_id]
    produced, accepted = TEMPERATE[me["type"]]
    out = {}
    for side, cargoes in (("S", accepted), ("C", produced)):
        for cargo in cargoes:
            groups: dict[int, list] = {}
            for i, other in industries.items():
                if i == self_id or (only is not None and i not in only):
                    continue
                if cargo not in TEMPERATE[other["type"]][0 if side == "S" else 1]:
                    continue
                d = distance(me, other)
                if d <= max_distance:
                    groups.setdefault(other["type"], []).append((i, d))
            for entries in groups.values():
                entries.sort(key=lambda e: (e[1], e[0]))
            out[f"{side}{cargo}"] = sorted(groups.items(), key=lambda g: (g[1][0][1], g[0]))
    return out


def windows(b) -> dict[int, dict]:
    """The open nearby chain windows by industry: maximum distance, 'Hide unsectored', ticked industries, links."""
    out = {}
    for item in filter(None, b.get("industry_chain.windows")["industry_chain.windows"].split(";")):
        number, max_distance, hide, can_hide, ticked, links = item.split("|")
        parsed = {}
        order = []
        for link in links.split():
            key, groups = link.split("=")
            order.append(key)
            parsed[key] = [(int(t), [tuple(int(v) for v in e.split("@")) for e in entries.split(",")])
                           for t, entries in re.findall(r"\[(\d+):([^\]]*)\]", groups)]
        side, ids = (ticked.split(":") + [""])[:2] if ticked else ("", "")
        out[int(number)] = {"max": int(max_distance), "hide": hide == "1", "can_hide": can_hide == "1", "ticked_cargo": side,
                            "ticked": sorted(int(x) for x in ids.split(",") if x), "links": parsed, "order": order}
    return out


def cells(b, number: int) -> dict[tuple[str, str, int], tuple[int, int]]:
    """The visible tick boxes and buttons of a window: (kind, side and cargo, industry) -> centre on the screen."""
    out = {}
    for item in filter(None, b.get("industry_chain.cells")["industry_chain.cells"].split(";")):
        num, rest = item.split("|")
        if int(num) != number:
            continue
        for cell in rest.split():
            m = re.match(r"([GTN])([SC]\d+):(-?\d+)@(-?\d+),(-?\d+)", cell)
            out[(m[1], m[2], int(m[3]))] = (int(m[4]), int(m[5]))
    return out


def map_lines(b) -> dict[int, set[str]]:
    """The lines on the map by the industry of the window: 'from>to' tiles, with 's' for a supplier or 'c' for a client."""
    out = {}
    for item in filter(None, b.get("industry_chain.lines")["industry_chain.lines"].split(";")):
        industry, lines = item.split(":")
        out[int(industry)] = set(lines.split(","))
    return out


def count(links: dict) -> int:
    return sum(len(entries) for groups in links.values() for _, entries in groups)


def same_links(ctx, actual: dict, expected: dict, message: str) -> None:
    diff = {k: (actual.get(k), expected.get(k)) for k in set(actual) | set(expected) if actual.get(k) != expected.get(k)}
    ctx.check(not diff, f"{message} ({count(expected)} industries{f'; got, expected: {diff}' if diff else ''})")


def settle(b) -> None:
    b.step(2)
    b.wait_frames(3)


def click_cell(b, number: int, key: tuple[str, str, int]) -> None:
    """Click a tick box or button of the list, scrolling the list to it first."""
    if key not in cells(b, number):
        panel = widgets_of(b, "IndustryChainLinks", number)[icl("WID_ICL_PANEL")]
        over = panel["x"] + panel["width"] // 2, panel["y"] + panel["height"] // 2
        b.wheel(*over, -10000)
        b.wait_frames(2)
        for _ in range(400):
            if key in cells(b, number):
                break
            b.wheel(*over, 1)
            b.wait_frames(2)
    x, y = cells(b, number)[key]
    b.click(x, y)
    settle(b)


def widgets_of(b, cls: str, number: int) -> dict:
    return {w["index"]: w for w in b.widgets(cls, number)["widgets"] if "index" in w and w["index"] >= 0 and w["width"] > 0 and w["height"] > 0}


def choose_distance(ctx, b, number: int, value: int, what: str) -> None:
    b.click_widget("IndustryChainLinks", number, icl("WID_ICL_DISTANCE"))
    b.wait_frames(3)
    items = vl.dropdown_items(b)
    ctx.check(set(PRESETS + [CUSTOM]) <= set(items), f"{what}: the drop down list offers 200, 500, 1000, 2000 and a custom distance ({sorted(items)})")
    vl.click_dropdown_item(b, value)
    settle(b)


def count_colour(path: str, colour: tuple[int, int, int], skip: list[dict]) -> int:
    """Pixels of a colour in a screenshot, outside the given windows."""
    width, height, pixels = read_png(path)
    n = 0
    for y in range(height):
        row = pixels[y * width:(y + 1) * width]
        if colour not in row:
            continue
        for x, p in enumerate(row):
            if p == colour and not any(w["left"] <= x < w["left"] + w["width"] and w["top"] <= y < w["top"] + w["height"] for w in skip):
                n += 1
    return n


def pick(industries: dict, type_: int, need: list[str], max_distance: int) -> int:
    """An industry of a type whose list within a distance has industries for these links; the one nearest to the middle of the map."""
    mid = {"x": 256, "y": 256, "w": 0, "h": 0}
    for i in sorted((i for i, o in industries.items() if o["type"] == type_), key=lambda i: distance(industries[i], mid)):
        links = expected_links(industries, i, max_distance)
        if all(sum(len(e) for _, e in links[k]) >= 2 for k in need):
            return i
    raise AssertionError(f"no industry of type {type_} with {need} within {max_distance} tiles")


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=CONFIG)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(2)
    industries = read_industries(b)
    ids = sorted(industries)
    unknown = {o["type"] for o in industries.values()} - set(TEMPERATE)
    ctx.check(not unknown and len(industries) >= 50, f"the map has many industries of the temperate types ({len(industries)}, unknown types {unknown})")

    factory = pick(industries, IT_FACTORY, [f"S{LIVESTOCK}", f"S{STEEL}"], 200)
    mill = pick(industries, IT_STEEL_MILL, [f"C{STEEL}"], 500)
    ctx.note(f"factory {factory}, steel mill {mill}")

    # The button of the industry window.
    b.call("show", "industry", ids.index(factory))
    settle(b)
    view = widgets_of(b, "IndustryView", factory)
    chain, nearby, graph = view[iv("WID_IV_DISPLAY")], view.get(iv("WID_IV_NEARBY")), view[iv("WID_IV_GRAPH")]
    ctx.check(nearby is not None and "Nearby Chain" in nearby["text"], f"the industry window has a 'Nearby Chain' button ({nearby})")
    ctx.check(chain["x"] + chain["width"] == nearby["x"] and nearby["x"] + nearby["width"] == graph["x"] and nearby["y"] == chain["y"],
              "it is between 'Industry Chain' and 'Cargo Graph'")
    ctx.screenshot(b, "industry_window")
    b.click_widget("IndustryView", factory, iv("WID_IV_NEARBY"))
    settle(b)
    ctx.check_eq([w["number"] for w in b.find_windows("IndustryChainLinks")], [factory], "a click opens the nearby chain window of the industry")

    # The list.
    state = windows(b)[factory]
    ctx.check_eq(state["max"], 500, "the maximum distance is 500 tiles at first")
    ctx.check_eq(state["order"], [f"S{c}" for c in ACCEPT_ORDER[IT_FACTORY]] + [f"C{GOODS}"], "the accepted cargoes come first, in the order of the industry, then the produced ones")
    same_links(ctx, state["links"], expected_links(industries, factory, 500), "it lists the suppliers within 500 tiles by type, nearest first, with the distances")
    ctx.check_eq(state["links"][f"C{GOODS}"], [], "no industry accepts the goods of a factory")
    ctx.check(not state["ticked"] and not map_lines(b), "nothing is ticked and no line is drawn")
    ctx.screenshot(b, "nearby_chain_500")

    # The maximum distance: presets.
    for value in (200, 2000, 1000):
        choose_distance(ctx, b, factory, value, f"{value} tiles")
        state = windows(b)[factory]
        ctx.check_eq(state["max"], value, f"{value} tiles: the maximum distance is set")
        same_links(ctx, state["links"], expected_links(industries, factory, value), f"{value} tiles: the list has the industries within that distance")
        ctx.check(f"'{value}'" in " ".join(b.console("setting industry_chain_max_distance")), f"{value} tiles: the choice is kept in the settings")
    near, far = expected_links(industries, factory, 200), expected_links(industries, factory, 2000)
    ctx.check(count(near) < count(expected_links(industries, factory, 500)) < count(far), f"a larger distance lists more industries ({count(near)}, {count(far)})")
    ctx.screenshot(b, "nearby_chain_1000")

    # The maximum distance: a custom value.
    choose_distance(ctx, b, factory, CUSTOM, "custom")
    ctx.check_eq(len(b.find_windows("QueryString")), 1, "'Custom...' asks for the distance")
    for _ in range(8):
        b.key("backspace")
    b.text("137")
    b.key("enter")
    settle(b)
    state = windows(b)[factory]
    ctx.check_eq(state["max"], 137, "the typed distance is set")
    same_links(ctx, state["links"], expected_links(industries, factory, 137), "and the list has the industries within it")
    b.click_widget("IndustryChainLinks", factory, icl("WID_ICL_DISTANCE"))
    b.wait_frames(3)
    ctx.check_eq(sorted(vl.dropdown_items(b)), sorted(PRESETS + [137, CUSTOM]), "the drop down list has the custom distance next to the presets")
    ctx.screenshot(b, "distance_dropdown")
    vl.click_dropdown_item(b, 200)
    settle(b)
    ctx.check_eq(windows(b)[factory]["max"], 200, "a preset can be chosen again")

    # A second window starts with the last chosen distance.
    b.call("show", "industry_nearby_chain", ids.index(mill))
    settle(b)
    ctx.check_eq(windows(b)[mill]["max"], 200, "a new window starts with the last chosen distance")
    choose_distance(ctx, b, mill, 500, "the window of the steel mill")
    ctx.check_eq((windows(b)[mill]["max"], windows(b)[factory]["max"]), (500, 200), "each window has its own distance")
    same_links(ctx, windows(b)[mill]["links"], expected_links(industries, mill, 500), "the steel mill lists its iron ore mines and the factories it delivers to")
    b.close_window("IndustryChainLinks", mill)
    b.close_window("IndustryView", factory)
    settle(b)

    # Tick boxes: lines from the suppliers to the factory.
    b.console(f"scrollto {industries[factory]['centre']}")
    for _ in range(3):
        b.click_widget("MainToolbar", 0, widget("toolbar_widget.h", "enum ToolbarNormalWidgets", "WID_TN_ZOOM_OUT"))
    settle(b)
    chain_window = b.find_windows("IndustryChainLinks")
    plain = ctx.screenshot(b, "map_no_lines")
    centre = industries[factory]["centre"]
    livestock, steel = f"S{LIVESTOCK}", f"S{STEEL}"
    farms = [i for _, entries in near[livestock] for i, _ in entries]
    mills = [i for _, entries in near[steel] for i, _ in entries]
    visible = cells(b, factory)
    ctx.check(("G", livestock, -1) in visible and all(("T", livestock, i) in visible and ("N", livestock, i) in visible for i in farms),
              "every cargo has a tick box, and every industry a tick box and a button")

    def line(other: int, supplier: bool) -> str:
        return f"{industries[other]['centre']}>{centre}s" if supplier else f"{centre}>{industries[other]['centre']}c"

    click_cell(b, factory, ("T", livestock, farms[0]))
    ctx.check_eq((windows(b)[factory]["ticked_cargo"], windows(b)[factory]["ticked"]), (livestock, [farms[0]]), "a click on the tick box of an industry ticks it")
    ctx.check_eq(map_lines(b), {factory: {line(farms[0], True)}}, "and draws a line from the centre of the supplier to the centre of the industry")
    click_cell(b, factory, ("T", livestock, farms[1]))
    ctx.check_eq(map_lines(b), {factory: {line(farms[0], True), line(farms[1], True)}}, "a second industry of the cargo adds its line")
    click_cell(b, factory, ("T", livestock, farms[0]))
    ctx.check_eq(map_lines(b), {factory: {line(farms[1], True)}}, "a click on a ticked box removes its line")

    click_cell(b, factory, ("G", livestock, -1))
    ctx.check_eq(windows(b)[factory]["ticked"], sorted(farms), "the tick box of the cargo ticks all its industries")
    ctx.check_eq(map_lines(b), {factory: {line(i, True) for i in farms}}, "and draws a line from each of them")
    with_lines = ctx.screenshot(b, "map_supplier_lines")
    before, after = count_colour(plain, LINE_SUPPLIER, chain_window), count_colour(with_lines, LINE_SUPPLIER, chain_window)
    ctx.check(after > before + 40, f"the lines are drawn in the main view, in light blue ({before} -> {after} pixels)")

    click_cell(b, factory, ("T", steel, mills[0]))
    ctx.check_eq((windows(b)[factory]["ticked_cargo"], windows(b)[factory]["ticked"]), (steel, [mills[0]]), "ticking an industry of another cargo starts over with that one")
    ctx.check_eq(map_lines(b), {factory: {line(mills[0], True)}}, "only its line is left")
    click_cell(b, factory, ("G", steel, -1))
    click_cell(b, factory, ("G", steel, -1))
    ctx.check(not windows(b)[factory]["ticked"] and not map_lines(b), "the tick box of a cargo with all ticked unticks them, and the lines go")

    # The button with the town opens the industry.
    click_cell(b, factory, ("N", steel, mills[0]))
    ctx.check_eq([w["number"] for w in b.find_windows("IndustryView")], [mills[0]], "a click on the name of an industry opens its window")
    b.close_window("IndustryView", mills[0])

    # Lines to the clients of a steel mill, next to those of the factory.
    click_cell(b, factory, ("T", livestock, farms[0]))
    b.call("show", "industry_nearby_chain", ids.index(mill))
    settle(b)
    choose_distance(ctx, b, mill, 500, "the steel mill")
    clients = [i for _, entries in expected_links(industries, mill, 500)[f"C{STEEL}"] for i, _ in entries]
    click_cell(b, mill, ("G", f"C{STEEL}", -1))
    mill_centre = industries[mill]["centre"]
    ctx.check_eq(map_lines(b), {factory: {line(farms[0], True)}, mill: {f"{mill_centre}>{industries[i]['centre']}c" for i in clients}},
                 "the lines of a produced cargo go from the industry to its clients; each window has its own lines")
    b.console(f"scrollto {mill_centre}")
    settle(b)
    both = b.find_windows("IndustryChainLinks")
    shot = ctx.screenshot(b, "map_client_lines")
    ctx.check(count_colour(shot, LINE_CLIENT, both) > count_colour(plain, LINE_CLIENT, both) + 40, "the lines to clients are yellow")
    b.close_window("IndustryChainLinks", mill)
    settle(b)
    ctx.check_eq(map_lines(b), {factory: {line(farms[0], True)}}, "closing a window removes its lines and leaves those of the other")

    # Hide unsectored.
    choose_distance(ctx, b, factory, 2000, "before hiding")
    click_cell(b, factory, ("G", livestock, -1))
    hide = icl("WID_ICL_HIDE_UNSECTORED")
    w = widgets_of(b, "IndustryChainLinks", factory)[hide]
    ctx.check("Hide unsectored" in w["text"] and not w["disabled"] and not w["lowered"], f"the window has a 'Hide unsectored' button, off at first ({w})")
    b.click_widget("IndustryChainLinks", factory, hide)
    settle(b)
    state = windows(b)[factory]
    ctx.check(state["hide"] and widgets_of(b, "IndustryChainLinks", factory)[hide]["lowered"], "a click lowers it")
    same_links(ctx, state["links"], expected_links(industries, factory, 2000, only=set()), "without building rights anywhere no industry is listed")
    ctx.check(not state["ticked"] and not map_lines(b), "and the ticks and lines of the hidden industries are gone")
    ctx.screenshot(b, "hide_unsectored_no_rights")

    farm = far[livestock][0][1][0][0]
    sector = sector_of(b, industries[farm]["corners"][0])
    res = b.docmd("BuySectorRights", 0, sector)
    ctx.check(res["success"], f"buy sector {sector}: {res.get('error')}")
    settle(b)
    owned = {i for i, o in industries.items() if any(sector_of(b, c) == sector for c in o["corners"])}
    expected = expected_links(industries, factory, 2000, only=owned)
    ctx.check(farm in owned and 0 < count(expected) < count(far), f"sector {sector} has some of the listed industries ({count(expected)} of {count(far)})")
    same_links(ctx, windows(b)[factory]["links"], expected, "with rights in one sector, the industries of that sector are listed again")
    ctx.screenshot(b, "hide_unsectored_one_sector")

    b.click_widget("IndustryChainLinks", factory, hide)
    settle(b)
    ctx.check(not windows(b)[factory]["hide"], "a second click raises the button")
    same_links(ctx, windows(b)[factory]["links"], far, "and every industry within the distance is listed again")

    # Closing the window removes its lines.
    click_cell(b, factory, ("G", livestock, -1))
    ctx.check(len(map_lines(b)[factory]) == len(windows(b)[factory]["ticked"]) > 0, "lines are drawn again")
    b.close_window("IndustryChainLinks", factory)
    settle(b)
    ctx.check(not map_lines(b), "closing the window removes its lines")

    # A game without sectors: the button is disabled and hides nothing.
    inst2 = ctx.solo(args=["-g", "-G", "777"], lockstep=True, config=NO_SECTORS, name="no_sectors")
    b2 = inst2.bridge
    b2.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b2.step(2)
    industries2 = read_industries(b2)
    factory2 = pick(industries2, IT_FACTORY, [f"S{LIVESTOCK}"], 500)
    b2.call("show", "industry_nearby_chain", sorted(industries2).index(factory2))
    settle(b2)
    state = windows(b2)[factory2]
    ctx.check_eq(state["max"], 500, "a new game starts with 500 tiles")
    ctx.check(widgets_of(b2, "IndustryChainLinks", factory2)[hide]["disabled"] and not state["can_hide"], "without sectors the 'Hide unsectored' button is disabled")
    b2.click_widget("IndustryChainLinks", factory2, hide)
    settle(b2)
    same_links(ctx, windows(b2)[factory2]["links"], expected_links(industries2, factory2, 500), "and no industry is hidden")
    ctx.screenshot(b2, "no_sectors")
