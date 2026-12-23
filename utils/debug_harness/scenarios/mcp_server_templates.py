"""
MCP server: train templates. Templates are made from a list of engines and wagons and from an existing train, changed,
bought and deleted, and the trains of a group are rebuilt like a template in the depot.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import vehicle_list as vl  # noqa: E402
from mcp_server_build import CONFIG, build, find_site, money, open_group_list, start  # noqa: E402


def run(ctx):
    b, client = start(ctx, CONFIG, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    x, y = find_site(b, 9, 3)
    client.tool("build_depot", x=x, y=y, type="train", direction="south-west")
    client.tool("build_rail", x=x + 1, y=y, to_x=x + 8, to_y=y)
    depot = {"depot_x": x, "depot_y": y}
    engines = [e for e in client.tool("list_engines", type="train", limit=200)["engines"] if "Rail" in " ".join(e["rail_types"])]
    coal = next(e for e in engines if e["wagon"] and e["cargo"] == "Coal")
    mail = next(e for e in engines if e["wagon"] and e["cargo"] == "Mail")
    first, second = [e for e in engines if not e["wagon"] and e["capacity"] == 0][:2]
    templates = lambda: {t["template_id"]: t for t in client.tool("list_train_templates")["train_templates"]}  # noqa: E731
    units = lambda t: [u["engine_id"] for u in t["units"] if not u.get("rear_part_of_engine")]  # noqa: E731
    vehicles = lambda: set(b.objs("vehicle"))  # noqa: E731
    ctx.check_eq(templates(), {}, "no templates yet")
    none = vehicles()

    # From a list of units.
    before = money(client)
    design = [{"engine_id": first["id"]}, {"engine_id": coal["id"], "count": 3}, {"engine_id": mail["id"]}]
    result = build(ctx, client, "create_train_template", name="Coal and mail", units=design, keep_remaining_vehicles=True)
    template = result["train_template"]
    ctx.check_eq((units(template), template["name"]), ([first["id"], *[coal["id"]] * 3, mail["id"]], "Coal and mail"), "the units in their order")
    ctx.check_eq((template["keep_remaining_vehicles"], template["reuse_vehicles_in_depot"], template["refit_as_template"]), (True, False, True), "the flags")
    ctx.check(money(client) == before and vehicles() == none, "it costs nothing and leaves no vehicle behind")
    ctx.check_eq(templates()[template["template_id"]]["used_by_groups"], [], "listed, and not used")

    # A template which is too long fails on the way: nothing is left over.
    b.console("setting vehicle.max_train_length 2")
    try:
        result = client.tool("create_train_template", units=[{"engine_id": first["id"]}, {"engine_id": coal["id"], "count": 20}])
    except Exception as e:  # noqa: BLE001
        result = {"done": False, "error": str(e)}
    ctx.check(not result["done"] and "long" in result["error"].lower(), f"too long: {result.get('error')}")
    b.step(2)
    ctx.check_eq((len(templates()), vehicles()), (1, none), "no template, and the train on the way to it is removed")
    b.console("setting vehicle.max_train_length 64")

    for what, tool, arguments in (
            ("has to be an engine", "create_train_template", {"units": [{"engine_id": coal["id"]}]}), ("either 'units' or", "create_train_template", {}),
            ("cannot carry", "create_train_template", {"units": [{"engine_id": first["id"]}, {"engine_id": coal["id"], "cargo": "Passengers"}]}),
            ("cannot buy", "create_train_template", {"units": [{"engine_id": 60000}]}), ("at most 100", "create_train_template", {"units": [{"engine_id": first["id"], "count": 99}] * 2}),
            ("no train template", "delete_train_template", {"template_id": 5000}), ("at least one thing", "edit_train_template", {"template_id": template["template_id"]})):
        error = client.tool_error(tool, **arguments)
        ctx.check(what in (error or ""), f"{tool} refused: {error}")

    # Buying from it.
    result = build(ctx, client, "buy_trains_from_template", template_id=template["template_id"], count=2, **depot)
    trains = result["vehicle_ids"]
    models = lambda v: [u["model"] for u in client.tool("get_vehicle", id=v)["units"] if not u.get("rear_part_of_engine")]  # noqa: E731
    wanted = [u["model"] for u in template["units"] if not u.get("rear_part_of_engine")]
    ctx.check_eq([models(v) for v in trains], [wanted] * 2, "two trains as in the template")
    ctx.check_eq(result["cost"], 2 * (first["price"] + 3 * coal["price"] + mail["price"]), "for the price of their units")

    # From a train, and changes.
    copy = build(ctx, client, "create_train_template", from_vehicle_id=trains[0])["train_template"]
    ctx.check_eq(units(copy), units(template), "a template of an existing train")
    result = build(ctx, client, "edit_train_template", template_id=copy["template_id"], reuse_vehicles_in_depot=True, refit_as_template=False, only_when_old=True)
    ctx.check_eq([result["train_template"][k] for k in ("reuse_vehicles_in_depot", "refit_as_template", "only_when_old", "keep_remaining_vehicles")], [True, False, True, False], "changed flags")
    ctx.check_eq(client.tool("rename", what="train_template", id=copy["template_id"], name="Copy")["name"], "Copy", "renamed")
    build(ctx, client, "delete_train_template", template_id=copy["template_id"])
    ctx.check_eq(set(templates()), {template["template_id"]}, "deleted again")

    # Replacing the trains of a group.
    better = client.tool("create_train_template", name="Better", units=[{"engine_id": second["id"]}, {"engine_id": coal["id"], "count": 2}])["train_template"]
    group = client.tool("create_group", name="Coal", vehicle_ids=[trains[0]])["group"]["id"]
    result = build(ctx, client, "use_train_template", group_id=group, template_id=better["template_id"])
    ctx.check_eq(result["group"]["replaced_by_template"]["template_id"], better["template_id"], "the group uses it")
    ctx.check_eq([g["id"] for g in templates()[better["template_id"]]["used_by_groups"]], [group], "also in the list of templates")
    client.tool("add_orders", vehicle_id=trains[0], orders=[{**depot, "depot_action": "always go"}])
    client.tool("start_stop_vehicles", vehicle_ids=[trains[0]], action="start")
    wanted = [u["model"] for u in better["units"] if not u.get("rear_part_of_engine")]
    in_group = lambda: [v["id"] for v in client.tool("list_vehicles", group_id=group)["vehicles"]]  # noqa: E731
    for _ in range(60):
        b.step(37)
        if [models(v) for v in in_group()] == [wanted]:
            break
    ctx.check_eq([models(v) for v in in_group()], [wanted], "the train of the group was rebuilt")
    ctx.check_eq(len(models(trains[1])), 5, "the other one was not")
    cls, number = open_group_list(b, "TRAINS")
    b.click_widget(cls, number, vl.gl_widget("WID_GL_MANAGE_VEHICLES_DROPDOWN"))
    b.wait_frames(3)
    vl.click_dropdown_item(b, 0)
    ctx.screenshot(b, "templates")

    build(ctx, client, "use_train_template", group_id=group, stop=True)
    ctx.check("replaced_by_template" not in client.tool("list_groups")["groups"][0], "the group stops using it")
    ctx.check("No template is set" in (client.tool_error("use_train_template", group_id=group, stop=True) or ""), "only once")
    problems = [line for line in b.console("check_caches") if "mismatch" in line.lower()]
    ctx.check(not problems, "the caches match the map")
