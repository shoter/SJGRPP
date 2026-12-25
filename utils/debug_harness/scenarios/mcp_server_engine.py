"""
MCP server: everything about a vehicle model before buying it, also when it is not on sale. The refits are measured with a
vehicle which is only there for a moment, the expected dates are compared with what happens when the time comes, and the
lists of models can be kept short.
"""

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import refit_grf  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, build, find_site, money  # noqa: E402
from ottd import free_port  # noqa: E402

START = 1965  # the model of the NewGRF comes a few years later
TICKS_PER_DAY = 74


def everything(client: McpClient, b) -> dict:
    """What asking must not change."""
    company = client.tool("get_company")
    company.pop("sectors", None)
    return {"money": money(client), "company": company, "vehicles": client.tool("list_vehicles")["total"], "random": b.obj("globals", "random.state")}


def run(ctx):
    port = free_port()
    config = {**CONFIG, "newgrf": {refit_grf.FILE: ""},
              "game_creation": {**CONFIG["game_creation"], "starting_year": START},
              "vehicle": {"never_expire_vehicles": "false", "vehicle_intro_randomisation": "false"},
              "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false", "mcp_server_build": "true"}}
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=config, content=refit_grf.make_content(ctx.out / "content"))
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    client = McpClient(port)
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)

    # The list: texts, dates and short results.
    models = client.all_pages("list_engines", "engines", include_unavailable=True)
    model = next(e for e in models if e["name"] == refit_grf.NAME)
    ctx.check_eq((model["purchase_text"], model["has_refit_variants"]), ("\n".join(refit_grf.PURCHASE_TEXT), True), "the text of the purchase window")
    ctx.check(all("purchase_text" not in e and e["has_refit_variants"] is False for e in models if e["id"] != model["id"]), "the other models have neither")
    now = client.tool("get_game_info")["date"]
    coming = client.all_pages("list_engines", "engines", include_unavailable=True, introduced_after=now, introduced_before=f"{START + 5}-12-31", sort_by="introduced")
    ctx.check_eq({e["id"] for e in coming}, {e["id"] for e in models if now <= e["introduced"] <= f"{START + 5}-12-31"}, "what comes in the next years")
    ctx.check(0 < len(coming) < len(models) and [e["introduced"] for e in coming] == sorted(e["introduced"] for e in coming), f"some of the models, the next one first ({len(coming)} of {len(models)})")
    day = coming[0]["introduced"]
    ctx.check(coming[0]["id"] in [e["id"] for e in client.tool("list_engines", include_unavailable=True, introduced_after=day, introduced_before=day)["engines"]], "both days count")
    ctx.check("is not a date" in (client.tool_error("list_engines", introduced_after="1965") or ""), "a year is not a date")
    brief = client.tool("list_engines", include_unavailable=True, brief=True, cargo="Coal", limit=200)
    ctx.check(all(set(e) == {"id", "name", "introduced", "price", "running_cost_per_year", "max_speed", "capacity", "has_refit_variants"} for e in brief["engines"]), "brief results")
    full = {e["id"]: e for e in client.all_pages("list_engines", "engines", include_unavailable=True, cargo="Coal")}
    ctx.check(all(e["capacity"] == full[e["id"]].get("capacity_after_refit", full[e["id"]])["capacity"] for e in brief["engines"]), "with a cargo, the capacity is that for the cargo")
    brief = client.tool("list_engines", include_unavailable=True, brief=True, limit=200)
    size = len(json.dumps(brief, separators=(",", ":"), ensure_ascii=False).encode())
    ctx.check(size * 200 / len(brief["engines"]) < 40 * 1024, f"200 brief results are less than 40 KB ({size} bytes for {len(brief['engines'])})")
    fields = client.tool("list_engines", fields=["price", "purchase_text"], limit=3)["engines"]
    ctx.check(all(set(e) == {"id", "price"} for e in fields), "only the fields which were asked for")

    # Without a depot only the texts are known.
    truck = client.tool("get_engine", engine_id=model["id"])
    ctx.check_eq((truck["refit_source"], truck["purchase_text"]), ("grf_text", model["purchase_text"]), "without a depot there is the text")
    ctx.check("no depot" in truck["note"], f"and a note: {truck['note']}")
    variant = truck["refit_options"][0]["variants"][0]
    ctx.check_eq((variant["capacity"], variant["length_tiles"], variant["running_cost_per_year"]), (model["capacity"], None, None), "only the capacity of the purchase window is known")

    x, y = find_site(b, 8, 4)
    client.tool("build_road", x=x, y=y + 1, to_x=x + 7, to_y=y + 1)
    client.tool("build_depot", x=x + 1, y=y, type="road", direction="south-east")
    client.tool("build_depot", x=x + 4, y=y + 3, type="train", direction="south-west")
    depot = {"depot_x": x + 1, "depot_y": y}

    # A model which is not on sale yet, measured with a vehicle which nobody can buy.
    before = everything(client, b)
    truck = client.tool("get_engine", engine_id=model["id"])
    ctx.check_eq((truck["refit_source"], truck["availability"]["state"], truck["availability"]["own_company_can_buy"]), ("test_build", "not_yet", False), "not on sale yet")
    ctx.check_eq({k: truck[k] for k in model}, model, "with all fields of the list")
    ctx.check_eq([(o["cargoes"], [(v["subtype"], v["text"], v["capacity"]) for v in o["variants"]]) for o in truck["refit_options"]],
                 [([cargo], list(zip(range(3), refit_grf.TEXTS, refit_grf.CAPACITIES))) for cargo in ("Coal", "Wood")], "the variants; a refit to wood costs money, so it is an entry of its own")
    wood = truck["refit_options"][1]["variants"]
    for key in ("length_tiles", "running_cost_per_year", "loading_speed"):
        values = [v[key] for v in wood]
        ctx.check(values == sorted(set(values)), f"{key} grows with the size ({values})")
    one = client.tool("get_engine", engine_id=model["id"], cargo="Wood", **depot)["refit_options"]
    ctx.check_eq([[{k: v[k] for k in v if k != "weight_loaded_t"} for v in o["variants"]] for o in one], [wood], "only for one cargo, in a certain depot")
    ctx.check_eq([v["weight_loaded_t"] - v["weight_empty_t"] for v in one[0]["variants"]], list(refit_grf.CAPACITIES), "then also with the weight of a full one")
    ctx.check("cannot carry Mail" in (client.tool_error("get_engine", engine_id=model["id"], cargo="Mail") or ""), "a cargo which it cannot carry")
    ctx.check("cannot be bought by the company" in (client.tool_error("buy_vehicles", engine_id=model["id"], **depot) or ""), "it still cannot be bought")
    ctx.check(client.tool_error("get_engine", engine_id=65000), "no such model")
    ctx.check(client.tool_error("get_engine", engine_id=model["id"], depot_x=x + 4, depot_y=y + 3), "not in a depot for trains")

    # All models, and nothing is changed by that.
    states = {}
    for e in models:
        info = client.tool("get_engine", engine_id=e["id"])
        states.setdefault(info["availability"]["state"], []).append(info)
        if info["refit_source"] == "test_build" and e["type"] == "train" and not e["wagon"]:
            ctx.check(info["refit_options"][0]["variants"][0]["power_hp"] >= e["power_hp"], f"{e['name']}: the power")
    ctx.check_eq(everything(client, b), before, "money, vehicles, statistics and random numbers are as before")
    ctx.check({"not_yet", "on_sale", "retired"} <= set(states), f"models in all states ({ {k: len(v) for k, v in states.items()} })")
    ctx.check(all(m["availability"]["reason"] for m in states["retired"]), "why models are not sold any more")
    ctx.check([line for line in b.console("check_caches") if "mismatch" in line.lower()] == [], "no wrong caches")

    # A model on sale is as it was told.
    van = next(m for m in states["on_sale"] if m["cargo"] == "Mail" and m["type"] == "road")
    [option] = [o for o in van["refit_options"] if "Mail" in o["cargoes"]]
    [variant] = option["variants"]
    ctx.check_eq((variant["text"], variant["capacity"]), (None, van["capacity"]), "a model without variants has one without a text")
    bought = build(ctx, client, "buy_vehicles", engine_id=van["id"], **depot)["vehicle_ids"][0]
    v = client.tool("get_vehicle", id=bought)
    ctx.check_eq([v[k] for k in ("length_tiles", "running_cost_per_year_moving", "power_hp", "weight_t")], [variant[k] for k in ("length_tiles", "running_cost_per_year", "power_hp", "weight_empty_t")], "the vehicle has the measured values")

    # The next model for everybody and the next one to go: the dates have to be right.
    def soonest(key: str, among: list) -> tuple[str, dict]:
        found = [(m["availability"][key], m["id"], m) for m in among if m["availability"][key]]
        return min(found)[0], min(found)[2]

    sale, new = soonest("general_sale_expected", states["not_yet"] + states.get("preview", []))
    end, old = soonest("retires_expected", states["on_sale"])
    print(f"{new['name']} is expected on {sale}, {old['name']} goes on {end}")
    for day, m, was, then in sorted([(sale, new, ("not_yet", "preview"), "on_sale"), (end, old, ("on_sale",), "retired")], key=lambda t: t[0]):
        state = lambda: client.tool("get_engine", engine_id=m["id"])["availability"]["state"]  # noqa: E731, B023
        last = None
        while (today := client.tool("get_game_info")["date"]) < day:
            last = (today, state())
            b.step(TICKS_PER_DAY * (20 if today[:7] < f"{int(day[:4]) - (day[5:7] == '01')}-{(int(day[5:7]) - 2) % 12 + 1:02}" else 1))
        ctx.check(last is not None and last[1] in was, f"{m['name']}: {last} is before {day}")
        ctx.check_eq((client.tool("get_game_info")["date"], state()), (day, then), f"{m['name']}: on that day it changes")
