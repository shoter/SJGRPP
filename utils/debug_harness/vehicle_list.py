"""
Vehicle list helpers for scenarios: trains carrying chosen cargoes, the state of the open vehicle list windows, driving
the cargo filter drop down list (click and Ctrl+Click), and the cargo filter as the mass action commands take it.
"""

from __future__ import annotations

import struct

from custom_colour import widget
from ottd import Bridge
from transport import RAILTYPE_RAIL, Builder

CF_ANY, CF_NONE, CF_ENGINES, CF_FREIGHT = 64, 65, 66, 67   # CargoFilterCriteria
VEHICLE_STOPPED = 0x02                     # VehState::Stopped


def vl_widget(name: str) -> int:
    return widget("vehicle_widget.h", "enum VehicleListWidgets", name)


def gl_widget(name: str) -> int:
    return widget("group_widget.h", "enum GroupListWidgets", name)


def build_trains(builder: Builder, depot: int, consists: list[list[str]]) -> tuple[list[int], dict[str, int]]:
    """
    Build a stopped train in the depot for each list of cargo labels, with a wagon for each label.
    Returns the trains and the cargo type of each label.
    """
    rail = lambda e: e["railtypes"] & (1 << RAILTYPE_RAIL)  # noqa: E731
    locos = [e for e in builder.engines() if e["type"] == "rail" and not e["wagon"] and rail(e) and e["capacity"] == 0]
    loco = max(locos, key=lambda e: (e["intro_year"], e["max_speed"]))
    trains, cargo_types = [], {}
    for labels in consists:
        train = builder.build_vehicle(depot, loco["id"])
        for label in labels:
            wagon = builder.pick_engine("rail", label, wagon=True, railtypes=rail)
            w = builder.build_vehicle(depot, wagon["id"])
            builder.cmd("MoveRailVehicle", 0, w, train, 0)
            cargo_types[label] = builder.b.obj("vehicle", w, "cargo_type")["cargo_type"]
        trains.append(train)
    return trains, cargo_types


def windows(b: Bridge) -> list[dict]:
    """The open vehicle list windows: cargo filter (special criteria, selected cargo types), shown vehicles, text of the filter button."""
    out = []
    for item in filter(None, b.get("vehicle_list.windows")["vehicle_list.windows"].split(";")):
        cls, number, special, cargoes, ids, text = item.split(":", 5)
        mask = int(cargoes, 16)
        out.append({"class": int(cls), "number": int(number), "special": int(special),
                    "cargoes": {c for c in range(64) if mask >> c & 1},
                    "vehicles": {int(x) for x in ids.split(",") if x}, "text": text})
    return out


def bv_widget(name: str) -> int:
    return widget("build_vehicle_widget.h", "enum BuildVehicleWidgets", name)


def purchase_windows(b: Bridge) -> list[dict]:
    """
    The lists of the open purchase windows: window number, panel (1 for the wagons of the train window with two panels,
    else 0), cargo filter (special criteria, selected cargo types), shown engines, text of the filter button.
    """
    out = []
    for item in filter(None, b.get("build_vehicle.windows")["build_vehicle.windows"].split(";")):
        number, panel, special, cargoes, ids, text = item.split(":", 5)
        mask = int(cargoes, 16)
        out.append({"number": int(number), "panel": int(panel), "special": int(special),
                    "cargoes": {c for c in range(64) if mask >> c & 1},
                    "engines": {int(x) for x in ids.split(",") if x}, "text": text})
    return out


def dropdown_items(b: Bridge) -> dict[int, tuple[int, int]]:
    """The visible items of the open drop down list: result -> screen position of the item's centre. Empty without a list."""
    out = {}
    for item in filter(None, b.get("dropdown.items")["dropdown.items"].split(";")):
        result, x, y = (int(v) for v in item.split(":"))
        out[result] = (x, y)
    return out


def click_dropdown_item(b: Bridge, result: int, ctrl: bool = False) -> None:
    """Click the item of the open drop down list with the given result. The list applies a click a few frames later."""
    x, y = dropdown_items(b)[result]
    b.move(x, y)
    b.wait_frames(2)
    b.click(x, y, *(["ctrl"] if ctrl else []))
    b.wait_frames(10)


def close_dropdown(b: Bridge, window_class: str, number: int, button: int) -> None:
    """Close the open drop down list without selecting an item, by clicking its button again."""
    if dropdown_items(b):
        b.click_widget(window_class, number, button)
        b.wait_frames(5)


def cargo_filter(cargoes: set[int] | None = None, special: int = CF_ANY) -> bytes:
    """A VehicleListCargoFilter as commands carry it: the special criteria, then the mask of the cargoes."""
    return struct.pack("<BQ", special, sum(1 << c for c in cargoes or ()))


def stopped(b: Bridge, vehicle: int) -> bool:
    return bool(b.obj("vehicle", vehicle, "vehstatus")["vehstatus"] & VEHICLE_STOPPED)
