"""
Used vehicle market helpers for scenarios and the full test: prices and discounts of the listings, and driving the
used vehicle window (opening it, sorting it by discount, selecting a listing).
"""

from __future__ import annotations

from custom_colour import click_dropdown_row, widget
from ottd import Bridge

WINDOW_CLASS = "BuyUsedVehicle"
SHOW_NAMES = {"train": "used_trains", "road": "used_road_vehicles", "ship": "used_ships", "aircraft": "used_aircraft"}
VEHICLE_TYPES = {"train": 0, "road": 1, "ship": 2, "aircraft": 3}   # VehicleType, also the number of the view-only window
SORT_CRITERIA = ["name", "age", "price", "reliability", "max_speed", "running_cost", "discount"]   # UsedVehicleSort
MAX_DISCOUNT = 75          # a used vehicle costs at least 25% of a new one
MIN_DETAILS_LINES = 9      # what the purchase window shows for any model (5+) and for this used vehicle (4+)
INVALID_CARGO = 255
INVALID_VEHICLE = 0xFFFFF


def uv_widget(name: str) -> int:
    return widget("used_vehicle_widget.h", "enum BuyUsedVehicleWidgets", name)


def expected_discount(price: int, new_price: int) -> int:
    """Percent off the price of a new vehicle, rounded to the nearest percent, like GetUsedVehicleDiscountPercent."""
    if new_price <= 0 or price >= new_price:
        return 0
    if price <= 0:
        return 100
    return ((new_price - price) * 100 + new_price // 2) // new_price


def prices(b: Bridge) -> dict[int, dict]:
    """Every listing: {id: {"price", "new_price", "discount"}}."""
    out = {}
    for item in filter(None, b.get("used_vehicles.prices")["used_vehicles.prices"].split(";")):
        lid, price, new_price, discount = (int(x) for x in item.split(":"))
        out[lid] = {"price": price, "new_price": new_price, "discount": discount}
    return out


def discount_problems(listed: dict[int, dict]) -> list[str]:
    """Listings whose discount is not what their prices give, or is outside 0..MAX_DISCOUNT."""
    return [f"listing {lid}: {p}" for lid, p in listed.items()
            if p["discount"] != expected_discount(p["price"], p["new_price"]) or not 0 <= p["discount"] <= MAX_DISCOUNT]


def varuint(value: int) -> bytes:
    """An unsigned integer of more than 16 bits as commands carry it (BufferSend_varuint)."""
    extra = min(62, max(value.bit_length() - 1, 0)) // 7
    first = (0xFF << (8 - extra)) & 0xFF
    return bytes([first | (value >> (8 * extra))]) + (value & ((1 << (8 * extra)) - 1)).to_bytes(extra, "big")


def buy_payload(listing: int, cargo: int = INVALID_CARGO, source: int = INVALID_VEHICLE, share: bool = False,
                old_packet: bool = False) -> bytes:
    """
    The payload of the BuyUsedVehicle command: the listing, the purchase options (the cargo to refit to, the vehicle
    to take the schedule of, whether to share it) and the client. The old packet, of builds named sjgrpp-0.73.5, has
    no options.
    """
    options = b"" if old_packet else bytes([cargo]) + varuint(source) + bytes([int(share)])
    return varuint(listing) + options + varuint(0)


def buy(b: Bridge, depot: int, listing: int, cargo: int = INVALID_CARGO, source: int = INVALID_VEHICLE, share: bool = False,
        test: bool = False, old_packet: bool = False) -> dict:
    """
    Buy a listing into a depot with the BuyUsedVehicle command: refitted to cargo, with the schedule of the vehicle
    source (shared with it, or a copy). old_packet: the game was told to use the old packet (old_used_vehicle_packet).
    """
    return b.docmd_hex("BuyUsedVehicle", depot, buy_payload(listing, cargo, source, share, old_packet), test=test)


def schedule(b: Bridge) -> dict[int, dict]:
    """
    The schedule choice of the open used vehicle windows by window number (the depot's tile): the vehicle to take the
    schedule of (None without one), whether it is shared, whether a vehicle is being chosen, and the cargo a bought
    vehicle is refitted to (None for no refit).
    """
    out = {}
    for item in filter(None, b.get("used_vehicles.schedule")["used_vehicles.schedule"].split(";")):
        number, source, share, picking, cargo = (int(x) for x in item.split(":"))
        out[number] = {"source": None if source < 0 else source, "share": share == 1, "picking": picking == 1,
                       "cargo": None if cargo < 0 else cargo}
    return out


def schedule_of(b: Bridge, vehicle: int) -> dict:
    """The order list of a vehicle (None without orders), the number of orders and of vehicles sharing them."""
    for item in filter(None, b.get("used_vehicles.schedules")["used_vehicles.schedules"].split(";")):
        vid, order_list, count, sharing = (int(x) for x in item.split(":"))
        if vid == vehicle:
            return {"list": None if order_list < 0 else order_list, "count": count, "sharing": sharing}
    raise KeyError(f"vehicle {vehicle} is not a primary vehicle")


def windows(b: Bridge) -> dict[int, dict]:
    """The open used vehicle windows by vehicle type: sort criteria, direction, selected listing, lines of details, listings in display order."""
    out = {}
    for item in filter(None, b.get("used_vehicles.windows")["used_vehicles.windows"].split(";")):
        vtype, sort, descending, selected, lines, ids = item.split(":")
        out[int(vtype)] = {"sort": SORT_CRITERIA[int(sort)], "descending": descending == "1", "selected": int(selected),
                           "details_lines": int(lines), "listings": [int(x) for x in ids.split(",") if x]}
    return out


def show_hidden(b: Bridge, kind: str, show: bool | None = None) -> bool:
    """Whether the open window of a vehicle type shows the used vehicles of hidden models; show sets it with the button first."""
    def state() -> bool:
        items = filter(None, b.get("used_vehicles.show_hidden")["used_vehicles.show_hidden"].split(";"))
        return dict(item.split(":") for item in items)[str(VEHICLE_TYPES[kind])] == "1"

    if show is not None and state() != show:
        b.click_widget(WINDOW_CLASS, VEHICLE_TYPES[kind], uv_widget("WID_UV_SHOW_HIDDEN"))
        b.wait_frames(3)
    return state()


def open_window(b: Bridge, kind: str) -> dict:
    """Open the view-only used vehicle window of a vehicle type and return its state."""
    b.call("show", SHOW_NAMES[kind])
    b.wait_frames(3)
    return windows(b)[VEHICLE_TYPES[kind]]


def sort_by(b: Bridge, kind: str, criteria: str, descending: bool = False) -> dict:
    """Pick the sort criteria from the dropdown of the window and set the direction; returns the window's state."""
    num = VEHICLE_TYPES[kind]
    if windows(b)[num]["sort"] != criteria:
        b.click_widget(WINDOW_CLASS, num, uv_widget("WID_UV_SORT_DROPDOWN"))
        b.wait_frames(3)
        click_dropdown_row(b, SORT_CRITERIA.index(criteria), len(SORT_CRITERIA))
    if windows(b)[num]["descending"] != descending:
        b.click_widget(WINDOW_CLASS, num, uv_widget("WID_UV_SORT_ASCENDING_DESCENDING"))
        b.wait_frames(3)
    return windows(b)[num]


def select_row(b: Bridge, kind: str, row: int = 0) -> dict:
    """Click a visible row of the list; returns the window's state once the details are drawn."""
    num = VEHICLE_TYPES[kind]
    widgets = {w["index"]: w for w in b.widgets(WINDOW_CLASS, num)["widgets"]}
    lst = widgets[uv_widget("WID_UV_LIST")]
    rows = 8  # the list is created 8 rows high
    b.click(lst["x"] + lst["width"] // 3, lst["y"] + lst["height"] * (2 * row + 1) // (2 * rows))
    b.wait_frames(4)  # the panel may grow to fit the details, which takes another paint
    return windows(b)[num]


def panel_height(b: Bridge, kind: str) -> int:
    widgets = {w["index"]: w for w in b.widgets(WINDOW_CLASS, VEHICLE_TYPES[kind])["widgets"]}
    return widgets[uv_widget("WID_UV_PANEL")]["height"]


def is_sorted_by_discount(state: dict, listed: dict[int, dict], descending: bool = False) -> bool:
    discounts = [listed[lid]["discount"] for lid in state["listings"] if lid in listed]
    return discounts == sorted(discounts, reverse=descending)
