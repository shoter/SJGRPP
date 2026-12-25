"""
MCP server: vehicles with several refits for the same cargo, from a small NewGRF. The refits are listed, chosen when buying
and refitting, kept when the cargo changes, by clones and by orders, and the estimates tell what the vehicle would be like.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import refit_grf  # noqa: E402
from mcp_client import McpClient  # noqa: E402
from mcp_server_build import CONFIG, build, find_site, money  # noqa: E402
from ottd import free_port  # noqa: E402


def state(client: McpClient, vehicle: int) -> dict:
    """What a vehicle can carry, and its length; aircraft have none."""
    v = client.tool("get_vehicle", id=vehicle)
    return {"cargo": {name: c["capacity"] for name, c in v["cargo"].items()}, "length": v.get("length_tiles")}


def fleet(client: McpClient) -> int:
    return client.tool("list_vehicles")["total"]


def run(ctx):
    port = free_port()
    config = {**CONFIG, "newgrf": {refit_grf.FILE: ""}, "vehicle": {"never_expire_vehicles": "true"},
              "difficulty": {**CONFIG["difficulty"], "vehicle_costs_in_depot": 8},
              "gui": {"mcp_server": "true", "mcp_server_port": port, "autosave_on_exit": "false", "mcp_server_build": "true"}}
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True, config=config, content=refit_grf.make_content(ctx.out / "content"))
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    client = McpClient(port)
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)

    models = client.tool("list_engines", type="road", limit=200)["engines"]
    model = next(e for e in models if e["name"] == refit_grf.NAME)
    plain = next(e for e in models if e["cargo"] == "Mail")
    ctx.check_eq((model["has_refit_variants"], plain["has_refit_variants"]), (True, False), "list_engines tells which model has refits to choose from")
    truck = {"engine_id": model["id"]}

    x, y = find_site(b, 10, 4)
    client.tool("build_road", x=x, y=y + 1, to_x=x + 9, to_y=y + 1)
    client.tool("build_depot", x=x + 1, y=y, type="road", direction="south-east")
    client.tool("build_depot", x=x + 8, y=y, type="road", direction="south-east")
    depot = {"depot_x": x + 1, "depot_y": y}

    # The list. Asking builds a vehicle for a moment, of which nothing may be left.
    before = (money(client), fleet(client))
    def variants(engine: int, cargo: str, **where) -> list[dict]:
        """The refits of a model for a cargo."""
        found = client.tool("get_engine", engine_id=engine, cargo=cargo, **where)["refit_options"]
        ctx.check_eq([o["cargoes"] for o in found], [[cargo]], "the refits for the cargo")
        return found[0]["variants"]

    options = {"refit_options": variants(model["id"], "Wood")}
    ctx.check_eq([o["text"] for o in options["refit_options"]], list(refit_grf.TEXTS), "the texts of the refits")
    ctx.check_eq([o["capacity"] for o in options["refit_options"]], list(refit_grf.CAPACITIES), "their capacities")
    ctx.check_eq([o["subtype"] for o in options["refit_options"]], [0, 1, 2], "their subtypes")
    ctx.check_eq([o.get("default", False) for o in options["refit_options"]], [True, False, False], "the first one is the default")
    ctx.check(all(o["refit_cost"] > 0 for o in options["refit_options"]), "another cargo costs money")
    lengths = [o["length_tiles"] for o in options["refit_options"]]
    costs = [o["running_cost_per_year"] for o in options["refit_options"]]
    ctx.check(lengths == sorted(set(lengths)) and costs == sorted(set(costs)), f"the longer, the more expensive to run ({lengths}, {costs})")
    coal = variants(model["id"], "Coal", **depot)
    ctx.check_eq(([o["capacity"] for o in coal], [o["refit_cost"] for o in coal]), ([20, 40, 60], [0, 0, 0]), "the own cargo, in a certain depot")
    ctx.check_eq((money(client), fleet(client)), before, "nothing is bought or paid")

    # A model without variants.
    result = variants(plain["id"], "Mail")
    ctx.check_eq([(o["subtype"], o["capacity"], o["text"]) for o in result], [(0, plain["capacity"], None)], "a model without variants has one")
    result = build(ctx, client, "buy_vehicles", engine_id=plain["id"], **depot)
    ctx.check_eq((result["capacity"], result["refit_subtype"]), (plain["capacity"], 0), "it is bought as before")
    build(ctx, client, "buy_vehicles", engine_id=plain["id"], refit_capacity=plain["capacity"], **depot)

    # A wagon next to free wagons of the same model, which the wagon for the test must not join or count.
    client.tool("build_depot", x=x + 4, y=y + 3, type="train", direction="south-west")
    rail = {"depot_x": x + 4, "depot_y": y + 3}
    wagon = next(e for e in client.tool("list_engines", type="train", cargo="Coal", limit=200)["engines"] if e["wagon"] and "maglev" not in str(e["rail_types"]).lower() and "monorail" not in str(e["rail_types"]).lower())
    result = client.tool("buy_vehicles", engine_id=wagon["id"], count=2, **rail)
    wagons = result["vehicle_ids"]
    ctx.check_eq(result["capacity"], wagon["capacity"], "the capacity of each of two new wagons, which are coupled")
    result = variants(wagon["id"], "Coal", **rail)
    ctx.check_eq([o["capacity"] for o in result], [wagon["capacity"]], "a wagon alone, not with the free ones in the depot")
    ctx.check_eq([b.obj("vehicle", w, "cargo_cap")["cargo_cap"] for w in wagons], [wagon["capacity"]] * 2, "the free wagons stay as they are")

    # Errors, which buy nothing.
    before = (money(client), fleet(client))
    error = client.tool_error("buy_vehicles", **truck, **depot, cargo="Wood", refit_capacity=50)
    ctx.check("possible: 20, 40, 60" in (error or ""), f"no such capacity: {error}")
    error = client.tool_error("buy_vehicles", **truck, **depot, refit_subtype=3)
    ctx.check("possible: 0, 1, 2" in (error or ""), f"no such subtype: {error}")
    error = client.tool_error("buy_vehicles", **truck, **depot, refit_subtype=1, refit_capacity=40)
    ctx.check("not both" in (error or ""), f"only one of them: {error}")
    ctx.check(client.tool_error("buy_vehicles", **truck, **depot, cargo="Mail", refit_capacity=20), "a cargo which it cannot carry")
    ctx.check_eq((money(client), fleet(client)), before, "nothing was bought")

    # Buying.
    result = build(ctx, client, "buy_vehicles", **truck, **depot, cargo="Wood")
    small = result["vehicle_ids"][0]
    ctx.check_eq((result["capacity"], result["refit_subtype"], state(client, small)), (20, 0, {"cargo": {"Wood": 20}, "length": lengths[0]}), "without a choice it is the smallest")
    arguments = {**truck, **depot, "cargo": "Wood", "refit_capacity": 60, "count": 3}
    estimate = client.tool("estimate_cost", tool="buy_vehicles", arguments=arguments)
    ctx.check_eq(estimate["expected"], {"cargo": "Wood", "capacity": 60, "refit_subtype": 2}, "the estimate tells the capacity")
    result = build(ctx, client, "buy_vehicles", **arguments)
    ctx.check_eq((result["times_done"], len(set(result["vehicle_ids"])), result["capacity"], result["refit_subtype"], result["refit_text"]), (3, 3, 60, 2, refit_grf.TEXTS[2]), "three large ones")
    ctx.check_eq([state(client, v) for v in result["vehicle_ids"]], [{"cargo": {"Wood": 60}, "length": lengths[2]}] * 3, "all of them, as listed")
    big = result["vehicle_ids"][0]
    v = client.tool("get_vehicle", id=big)
    ctx.check(v["running_cost_per_year_moving"] == costs[2] > v["running_cost_per_year"], f"in the depot it costs less than on the way ({v['running_cost_per_year']}, {v['running_cost_per_year_moving']})")
    result = build(ctx, client, "buy_vehicles", **truck, **depot, refit_subtype=1)
    ctx.check_eq((result["cargo"], result["capacity"]), ("Coal", 40), "by the subtype, with the own cargo")

    # Refits.
    def refit(vehicle: int, cargo: str, **choice) -> tuple:
        estimate = client.tool("estimate_cost", tool="refit_vehicles", arguments={"vehicle_ids": [vehicle], "cargo": cargo, **choice})
        told = build(ctx, client, "refit_vehicles", vehicle_ids=[vehicle], cargo=cargo, **choice)["vehicles"][0]
        now = state(client, vehicle)["cargo"]
        ctx.check(estimate["expected"]["vehicles"][0]["capacity"] == told["capacity"] == now[cargo], f"estimate, result and vehicle agree ({estimate['expected']}, {told}, {now})")
        return told["capacity"], told["refit_subtype"]

    ctx.check_eq(refit(small, "Wood", refit_capacity=60), (60, 2), "a small one becomes a large one")
    ctx.check_eq(refit(small, "Wood", refit_subtype=0), (20, 0), "and small again")
    ctx.check_eq(refit(big, "Coal"), (60, 2), "with another cargo it keeps its size")
    ctx.check_eq(refit(small, "Coal"), (20, 0), "also the small one")
    options = client.tool("list_refit_options", vehicle_id=big, cargo="Wood")["refit_options"][0]["variants"]
    ctx.check_eq([(o["capacity"], o.get("default", False), o.get("present", False)) for o in options], [(20, False, False), (40, False, False), (60, True, False)], "of a vehicle, the default is the present size")
    fields = ("cargo_type", "cargo_subtype", "cargo_cap", "refit_cap", "next")
    def parts() -> list:
        """What a list must not change, for all parts of the vehicle."""
        found, part = [], big
        while part is not None:
            found.append(b.obj("vehicle", part, *fields))
            part = found[-1]["next"]["id"] if found[-1]["next"] else None
        return found
    before = (parts(), state(client, big), money(client))
    listed = client.tool("list_refit_options", vehicle_id=big)
    ctx.check_eq((parts(), state(client, big), money(client)), before, "a list changes no part of the vehicle and costs nothing")
    ctx.check_eq((listed["engine_id"], listed["model"]), (model["id"], refit_grf.NAME), "the model of the vehicle")
    ctx.check_eq(listed["current"], [{"cargo": "Coal", "capacity": 60, "refit_subtype": 2, "refit_text": refit_grf.TEXTS[2]}], "what it carries now")
    ctx.check_eq([g["cargoes"] for g in listed["refit_options"]], [["Coal"], ["Wood"]], "all cargoes, first that which it carries")
    ctx.check_eq([[(o["capacity"], o.get("present", False)) for o in g["variants"]] for g in listed["refit_options"]],
                 [[(20, False), (40, False), (60, True)], [(20, False), (40, False), (60, False)]], "all sizes of each, and what it has now is marked")
    ctx.check(client.tool_error("list_refit_options", vehicle_id=big, cargo="Mail"), "a cargo which the vehicle cannot carry")
    before = [state(client, v) for v in (small, big)]
    error = client.tool_error("refit_vehicles", vehicle_ids=[small, big], cargo="Wood", refit_capacity=50)
    ctx.check("possible: 20, 40, 60" in (error or "") and [state(client, v) for v in (small, big)] == before, f"nothing is refitted: {error}")

    # Clones.
    clone = client.tool("clone_vehicle", vehicle_id=big, **depot)["vehicle_ids"][0]
    ctx.check_eq(state(client, clone), {"cargo": {"Coal": 60}, "length": lengths[2]}, "a clone has the same size")

    # A batch, in which only the estimate of a new vehicle is known.
    steps = [{"tool": "buy_vehicles", "arguments": {**truck, **depot, "refit_capacity": 40}},
             {"tool": "refit_vehicles", "arguments": {"vehicle_ids": "$1.vehicle_ids", "cargo": "Wood", "refit_capacity": 60}}]
    before = (money(client), fleet(client))
    estimate = client.tool("estimate_batch", steps=steps)
    ctx.check(estimate["possible"] and estimate["steps"][0]["expected"]["capacity"] == 40, f"estimate of a batch ({estimate['steps']})")
    ctx.check_eq((money(client), fleet(client)), before, "it changes nothing")
    result = client.tool("execute_batch", steps=steps)
    ctx.check(result["done"] and result["steps"][1]["vehicles"][0]["capacity"] == 60, f"the batch ({result})")

    # Orders: the refit in the depot at the other end keeps the size.
    result = client.tool("add_orders", vehicle_id=big, orders=[{"depot_x": x + 8, "depot_y": y, "refit_to": "Wood"}])
    ctx.check(result["done"], f"a depot order with a refit ({result})")
    client.tool("start_stop_vehicles", vehicle_ids=[big], action="start")
    for _ in range(40):
        b.step(74)
        if "Wood" in state(client, big)["cargo"]:
            break
    ctx.check_eq(state(client, big), {"cargo": {"Wood": 60}, "length": lengths[2]}, "refitted by its order, with the same size")

    # An aircraft carries mail next to its passengers, which is not its refit.
    ax, ay = find_site(b, 5, 4, [(x, y, 10, 5)])
    hangar = client.tool("build_airport", x=ax, y=ay, airport_type="commuter")["hangars"][0]
    plane = min((e for e in client.tool("list_engines", type="aircraft", limit=200)["engines"] if e["cargo"] == "Passengers" and "Mail" in e["refittable_to"]), key=lambda e: e["price"])
    v = client.tool("buy_vehicles", engine_id=plane["id"], depot_x=hangar["x"], depot_y=hangar["y"])["vehicle_ids"][0]
    listed = client.tool("list_refit_options", vehicle_id=v)
    ctx.check_eq({c["cargo"]: c["capacity"] for c in listed["current"]}, state(client, v)["cargo"], "what the aircraft carries")
    ctx.check_eq([g["cargoes"] for g in listed["refit_options"] if any(o.get("present") for o in g["variants"])], [["Passengers"]], "only the passengers are its refit")
    cargoes = [c for g in listed["refit_options"] for c in g["cargoes"]]
    ctx.check(len(cargoes) == len(set(cargoes)) and set(plane["refittable_to"]) <= set(cargoes), f"each cargo once ({cargoes})")
    variants = [g["variants"] for g in listed["refit_options"]]
    ctx.check(all(v not in variants[:i] for i, v in enumerate(variants)), "no two entries have the same refits")

    # The refit cannot be paid: the new vehicle is sold again.
    price = client.tool("estimate_cost", tool="buy_vehicles", arguments={**truck, **depot})["cost"]
    client.tool("change_loan", action="decrease", maximum=True)
    b.docmd("MoneyCheat", 0, price - b.obj("company", 0, "money")["money"])
    before = (money(client), fleet(client))
    result = client.tool("buy_vehicles", **truck, **depot, cargo="Wood", refit_capacity=60)
    ctx.check(not result["done"] and "Refit" in result["error"] and result["vehicle_ids"] == [] and result["cost"] == 0, f"the refit cannot be paid ({result})")
    ctx.check_eq((money(client), fleet(client)), before, "the vehicle is not kept, and its price is paid back")
    for _ in range(2):
        b.docmd("MoneyCheat", 0, 20_000_000)

    # The sizes side by side, as the player sees them.
    b.console(f"scrollto {(y << CONFIG['game_creation']['map_x']) + x + 1}")
    b.wait_frames(2)
    pos = b.tile_screen(x + 1, y)
    b.click(pos["x"], pos["y"])
    b.wait_frames(5)
    ctx.check(any(w["class_name"] == "VehicleDepot" for w in b.windows()), "the depot window is open")
    ctx.screenshot(b, "depot_with_sizes")
