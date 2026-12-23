"""
MCP server: vehicle groups and autoreplace rules. Groups are made, nested, filled and deleted through the MCP server, and
a rule for a group replaces only the buses of this group when they visit the depot.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_server_build import CONFIG, build, bus_line, find_site, open_group_list, start  # noqa: E402


def run(ctx):
    b, client = start(ctx, CONFIG, mcp_server_build="true")
    for _ in range(5):
        b.docmd("MoneyCheat", 0, 20_000_000)
    x, y = find_site(b, 14, 5)
    stops, depot = bus_line(client, x, y)
    models = client.tool("list_engines", type="road", cargo="Passengers")["engines"]
    ctx.check(len(models) >= 2, f"at least two bus models ({[m['name'] for m in models]})")
    old, new = models[0], models[1]
    buses = client.tool("buy_vehicles", engine_id=old["id"], count=4, **depot)["vehicle_ids"]
    client.tool("add_orders", vehicle_id=buses[0], orders=[{"station_id": s} for s in stops])
    client.tool("share_or_copy_orders", vehicle_ids=[buses[1]], from_vehicle_id=buses[0], action="share")
    group_of = lambda v: client.tool("get_vehicle", id=v).get("group", {}).get("id")  # noqa: E731
    groups = lambda: {g["id"]: g for g in client.tool("list_groups")["groups"]}  # noqa: E731

    # Groups.
    result = build(ctx, client, "create_group", name="City Zażółć", vehicle_ids=[buses[0]], with_shared_orders=True)
    city = result["group"]["id"]
    ctx.check_eq((result["group"]["name"], result["group"]["type"], result["group"]["vehicles_without_subgroups"]), ("City Zażółć", client.tool("get_vehicle", id=buses[0])["type"], 2), "a group with the bus and the one which shares its orders")
    ctx.check_eq([group_of(v) for v in buses], [city, city, None, None], "the others are in no group")
    inner = build(ctx, client, "create_group", parent_group_id=city, vehicle_ids=[buses[2]])["group"]
    ctx.check_eq((inner["parent"]["id"], groups()[city]["vehicles_with_subgroups"]), (city, 3), "a group inside it")
    build(ctx, client, "move_to_group", vehicle_ids=[buses[1], buses[3]], group_id=inner["id"])
    ctx.check_eq([group_of(v) for v in buses], [city, inner["id"], inner["id"], inner["id"]], "moved into the inner group")
    build(ctx, client, "move_to_group", vehicle_ids=[buses[3]], no_group=True)
    ctx.check_eq(group_of(buses[3]), None, "and one out of it")
    ctx.check(client.tool_error("edit_group", group_id=city, parent_group_id=inner["id"]), "a group cannot be inside itself")
    build(ctx, client, "edit_group", group_id=inner["id"], top_level=True)
    ctx.check("parent" not in groups()[inner["id"]], "the inner group is on its own")
    build(ctx, client, "edit_group", group_id=inner["id"], parent_group_id=city, ignore_rules_for_all_vehicles=True)
    ctx.check(groups()[inner["id"]]["ignores_rules_for_all_vehicles"] and groups()[inner["id"]]["parent"]["id"] == city, "back inside, with a flag")
    build(ctx, client, "edit_group", group_id=city, ignore_rules_for_all_vehicles=False, also_subgroups=True)
    ctx.check(not groups()[inner["id"]]["ignores_rules_for_all_vehicles"], "the flag is changed for the inner group too")
    before = groups()
    estimate = client.tool("estimate_cost", tool="create_group", arguments={"type": "train", "name": "x"})
    ctx.check(estimate["possible"] and groups() == before, "an estimate makes no group")

    for what, tool, arguments in (
            ("no group with id", "delete_group", {"group_id": 5000}), ("for the type", "create_group", {"type": "train", "vehicle_ids": [buses[0]]}),
            ("Give the 'type'", "create_group", {"name": "x"}), ("either 'group_id' or 'no_group'", "move_to_group", {"vehicle_ids": [buses[0]]}),
            ("Only groups of trains", "edit_group", {"group_id": city, "remove_wagons_to_keep_length": True}), ("at least one thing", "edit_group", {"group_id": city}),
            ("at most", "create_group", {"type": "train", "name": "n" * 200}), ("Only groups of trains", "use_train_template", {"group_id": city, "stop": True})):
        error = client.tool_error(tool, **arguments)
        ctx.check(what in (error or ""), f"{tool} refused: {error}")

    # Autoreplace: only the vehicles of the group.
    result = build(ctx, client, "set_autoreplace", from_engine_id=old["id"], to_engine_id=new["id"], group_id=city)
    ctx.check_eq([(r["from"]["engine_id"], r["to"]["engine_id"], r["only_when_old"]) for r in result["autoreplace_rules_here"]], [(old["id"], new["id"], False)], "the rule")
    ctx.check_eq(groups()[city]["autoreplace_rules"], result["autoreplace_rules_here"], "list_groups shows it")
    build(ctx, client, "set_autoreplace", from_engine_id=old["id"], to_engine_id=new["id"], only_when_old=True)
    ctx.check(client.tool("list_groups")["autoreplace_rules_for_all_vehicles"][0]["only_when_old"], "a rule for all vehicles")
    build(ctx, client, "set_autoreplace", from_engine_id=old["id"], to_engine_id=old["id"], vehicles_without_group=True)
    ctx.check_eq(len(client.tool("list_groups")["autoreplace_rules_for_vehicles_without_group"]), 1, "and one for those without a group")
    build(ctx, client, "set_autoreplace", from_engine_id=old["id"], remove=True, vehicles_without_group=True)
    build(ctx, client, "set_autoreplace", from_engine_id=old["id"], remove=True)
    ctx.check_eq((client.tool("list_groups")["autoreplace_rules_for_all_vehicles"], len(groups()[city]["autoreplace_rules"])), ([], 1), "removed, but that of the group stays")
    loco = next(e for e in client.tool("list_engines", type="train", limit=200)["engines"] if not e["wagon"])
    for what, arguments in (("There is no rule", {"from_engine_id": new["id"], "remove": True}), ("cannot be bought", {"from_engine_id": old["id"], "to_engine_id": loco["id"]}),
                            ("either 'to_engine_id' or 'remove'", {"from_engine_id": old["id"]}), ("The group is for", {"from_engine_id": loco["id"], "to_engine_id": loco["id"], "group_id": city})):
        error = client.tool_error("set_autoreplace", **arguments)
        ctx.check(what in (error or ""), f"set_autoreplace refused: {error}")

    model_of = lambda v: client.tool("get_vehicle", id=v)["units"][0]["model"]  # noqa: E731
    client.tool("add_orders", vehicle_id=buses[3], orders=[{"station_id": s} for s in stops])
    line = [buses[0], buses[3]]
    client.tool("start_stop_vehicles", vehicle_ids=line, action="start")
    b.step(100)
    client.tool("send_to_depot", vehicle_ids=line, action="service", **depot)
    fleet = lambda: client.tool("list_vehicles", type="road")["vehicles"]  # noqa: E731
    for _ in range(60):
        b.step(37)
        if any(v.get("model") == new["name"] for v in fleet()) or not any(v["id"] == buses[0] for v in fleet()):
            break
    in_city = [v["id"] for v in client.tool("list_vehicles", group_id=city)["vehicles"] if group_of(v["id"]) == city]
    ctx.check_eq([model_of(v) for v in in_city], [new["name"]], "the bus of the group was replaced in the depot and is still in the group")
    b.step(400)
    ctx.check_eq(model_of(buses[3]), old["name"], "the bus without a group was not")

    open_group_list(b, "ROADVEHS")
    ctx.screenshot(b, "groups")

    # Deleting.
    build(ctx, client, "delete_group", group_id=city)
    ctx.check_eq((groups(), {group_of(v["id"]) for v in fleet()}, len(fleet())), ({}, {None}, 4), "both groups are gone, the vehicles stay")
    problems = [line for line in b.console("check_caches") if "mismatch" in line.lower()]
    ctx.check(not problems, "the caches match the map")
