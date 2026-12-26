"""
A small NewGRF for scenarios about the looks of stations: designs for road stops, waypoints and a railway station, some of
which do not allow everything. Like refit_grf.py it is made here. The pictures are sprites of the base graphics.
"""

from __future__ import annotations

import struct
from pathlib import Path

from refit_grf import _container, _result, _switch, _word, make_content as _make_content

GRFID = b"HSD\x01"
GRF_ID = GRFID.hex().upper()
GRF_NAME = "Harness: designs of stations"
FILE = "harness_stations.grf"

STATIONS, ROAD_STOPS = 0x04, 0x14           # features
TRANSMITTER, LIGHTHOUSE, GRASS = 0x0A29, 0x0A2A, 0x0F8D  # sprites of the base graphics
CALLBACK, AVAILABLE = 0x0C, 0x13             # variable with the number of the callback, and the callback for the availability
ALL_STOPS, BUS, TRUCK = 2, 0, 1              # stop types
DRIVE_THROUGH_ONLY, ROAD_ONLY, TRAM_ONLY = 1 << 3, 1 << 5, 1 << 6  # flags

CLASS, CLASS_NAME = "HRNA", "Harness stops"
WAYPOINT_CLASS_NAME = "Harness waypoints"
RAIL_CLASS, RAIL_CLASS_NAME = "HRNS", "Harness stations"

# Name, class, stop types, flags, sprite, whether it is offered. The index in the class is the order in it.
STOPS = [
    ("Mast stop", CLASS, ALL_STOPS, 0, TRANSMITTER, True),
    ("Truck lane", CLASS, TRUCK, DRIVE_THROUGH_ONLY, LIGHTHOUSE, True),
    ("Tram halt", CLASS, ALL_STOPS, TRAM_ONLY, LIGHTHOUSE, True),
    ("Future stop", CLASS, ALL_STOPS, 0, LIGHTHOUSE, False),
    ("Bus bay", CLASS, BUS, ROAD_ONLY, LIGHTHOUSE, True),
    ("Road beacon", "WAYP", ALL_STOPS, 0, LIGHTHOUSE, True),
]
MAST, TRUCK_LANE, TRAM_HALT, FUTURE, BUS_BAY = range(5)
RAIL_NAME = "Harness halt"
PLATFORMS_NOT_ALLOWED = [2]


def make_grf() -> bytes:
    names = [CLASS_NAME, WAYPOINT_CLASS_NAME, RAIL_CLASS_NAME, RAIL_NAME, *(s[0] for s in STOPS)]
    text = {name: _word(0xD000 + i) for i, name in enumerate(names)}
    sprites = [
        b"\x08\x08" + GRFID + GRF_NAME.encode() + b"\0For the tests of the debug harness\0",
        bytes([0x04, ROAD_STOPS, 0xFF, len(names)]) + _word(0xD000) + b"".join(n.encode() + b"\0" for n in names),
    ]
    for i, (name, cls, stop_type, flags, sprite, offered) in enumerate(STOPS):
        sprites += [
            bytes([0x00, ROAD_STOPS, 6, 1, i])
            + b"\x08" + cls.encode()
            + bytes([0x09, stop_type])
            + b"\x0A" + text[name]
            + b"\x0B" + text[CLASS_NAME if cls == CLASS else WAYPOINT_CLASS_NAME]
            + bytes([0x11, 0 if offered else 1])                       # callbacks: availability
            + b"\x12" + struct.pack("<I", flags),
            # A layout: the ground and one sprite in the middle of the back.
            bytes([0x02, ROAD_STOPS, 0x01, 1]) + struct.pack("<II", GRASS, sprite) + bytes([1, 1, 0, 3, 3, 40]),
            _switch(0x02, CALLBACK, 0xFFFF, {AVAILABLE: _result(0)}, 0x01, ROAD_STOPS),
            bytes([0x03, ROAD_STOPS, 1, i, 0]) + _word(0x01 if offered else 0x02),
        ]
    sprites += [
        bytes([0x00, STATIONS, 4, 1, 0])
        + b"\x08" + RAIL_CLASS.encode()
        + bytes([0x0C, sum(1 << (n - 1) for n in PLATFORMS_NOT_ALLOWED)])
        + b"\x1C" + text[RAIL_NAME]
        + b"\x1D" + text[RAIL_CLASS_NAME],
        _switch(0x03, CALLBACK, 0xFFFF, {}, _result(0), STATIONS),
        bytes([0x03, STATIONS, 1, 0, 0]) + _word(0x03),
    ]
    return _container(sprites)


def design(stop: int) -> dict:
    """What the tools tell about the design of a road stop of the main class."""
    return {"newgrf": True, "grf_id": GRF_ID, "grf_name": GRF_NAME, "class_id": CLASS, "class_name": CLASS_NAME, "index": stop, "name": STOPS[stop][0]}


def make_content(folder: Path) -> Path:
    """A folder with the base sets of the user and only this NewGRF."""
    return _make_content(folder, FILE, make_grf())
