"""
A small NewGRF for scenarios about refits: a model with several refits for the same cargo, like the industrial trams of
HEQS. It is made here, so that the tests need neither a compiler for NewGRFs nor a download.

The Uhl Coal Truck becomes a road train of three parts, which carries 20 t of coal or wood in one, two or three of them.
The running costs and the length change with that, the purchase window has a text about it, and a refit to another cargo costs money.
"""

from __future__ import annotations

import struct
from pathlib import Path

from ottd import DEFAULT_CONTENT, SHARED_CONTENT_DIRS, _make_junction

GRFID = b"HRF\x01"
FILE = "harness_refit.grf"
NAME = "Harness Road Train"
TEXTS = ("20t in one trailer", "40t in two trailers", "60t in three trailers")
CAPACITIES = (20, 40, 60)
PURCHASE_TEXT = ("Can haul 20t, 40t or 60t", "Running costs vary with the size")

ROAD, GLOBAL = 0x01, 0x08   # features
TRUCK = 8                   # the Uhl Coal Truck
FAILED = 0x7FFF               # as the target of a switch: the callback fails, so the property is used
SUBTYPE, POSITION, CALLBACK, PARAMETER = 0xF2, 0x40, 0x0C, 0x10  # variables


def _word(value: int) -> bytes:
    return struct.pack("<H", value)


def _result(value: int) -> int:
    """The result of a callback, as the target of a switch."""
    return 0x8000 | value


def _switch(set_id: int, variable: int, mask: int, cases: dict[int, int], default: int, feature: int = ROAD) -> bytes:
    """A variational action 2: the value of the variable chooses another set or a result."""
    ranges = b"".join(_word(target) + _word(value) + _word(value) for value, target in cases.items())
    return bytes([0x02, feature, set_id, 0x85, variable, 0x00]) + _word(mask) + bytes([len(cases)]) + ranges + _word(default)


def make_grf() -> bytes:
    sprites = [
        b"\x08\x08" + GRFID + b"Harness: refits with several sizes\0For the tests of the debug harness\0",
        # The cargo translation table.
        bytes([0x00, GLOBAL, 1, 2, 0, 0x09]) + b"COAL" + b"WOOD",
        bytes([0x00, ROAD, 6, 1, TRUCK])
        + bytes([0x0F, 20])                                # capacity
        + bytes([0x10, 0])                                 # coal by default
        + bytes([0x16]) + struct.pack("<I", 0b11)          # coal and wood
        + bytes([0x17, 1 << 3 | 1 << 4 | 1 << 5])          # callbacks: refit capacity, articulated parts, texts of the refits
        + bytes([0x1A, 32])                                # cost of a refit
        + bytes([0x1B, 0]),                                # not retired early
        bytes([0x04, ROAD, 0x7F, 1, TRUCK]) + NAME.encode() + b"\0",
        bytes([0x04, ROAD, 0xFF, len(TEXTS)]) + _word(0xD000) + b"".join(t.encode() + b"\0" for t in TEXTS),
        bytes([0x04, ROAD, 0xFF, 1]) + _word(0xD000 + len(TEXTS)) + b"\x0D".join(t.encode() for t in PURCHASE_TEXT) + b"\0",
        _switch(0x10, SUBTYPE, 0xFF, {i: _result(i) for i in range(3)}, _result(0x400)),
        _switch(0x11, SUBTYPE, 0xFF, {1: _result(20), 2: _result(20)}, _result(0)),
        _switch(0x12, SUBTYPE, 0xFF, {2: _result(20)}, _result(0)),
        _switch(0x13, POSITION, 0xFF, {0: _result(20), 1: 0x11, 2: 0x12}, _result(20)),
        _switch(0x14, PARAMETER, 0xFF, {1: _result(TRUCK), 2: _result(TRUCK)}, FAILED),
        _switch(0x15, SUBTYPE, 0xFF, {0: _result(40), 1: _result(80), 2: _result(120)}, _result(40)),
        # Parts without cargo are as short as possible.
        _switch(0x16, SUBTYPE, 0xFF, {1: _result(0), 2: _result(0)}, _result(7)),
        _switch(0x17, SUBTYPE, 0xFF, {2: _result(0)}, _result(7)),
        _switch(0x18, POSITION, 0xFF, {0: _result(0), 1: 0x16, 2: 0x17}, _result(0)),
        _switch(0x19, PARAMETER, 0xFF, {0x09: 0x15, 0x0F: 0x13, 0x23: 0x18}, FAILED),
        _switch(0x1A, CALLBACK, 0xFFFF, {0x15: 0x13, 0x16: 0x14, 0x19: 0x10, 0x23: _result(len(TEXTS)), 0x36: 0x19}, FAILED),
        bytes([0x03, ROAD, 1, TRUCK, 0]) + _word(0x1A),
    ]
    return _container(sprites)


def _container(sprites: list[bytes]) -> bytes:
    """The file with these pseudo sprites."""
    count = struct.pack("<I", len(sprites))
    return b"".join(_word(len(data)) + b"\xFF" + data for data in [count, *sprites]) + _word(0)


def make_content(folder: Path, name: str = FILE, data: bytes | None = None) -> Path:
    """A folder with the base sets of the user and only this NewGRF, or another one, for the 'content' of an instance or a cluster."""
    folder.mkdir(parents=True, exist_ok=True)
    for shared in SHARED_CONTENT_DIRS:
        if shared != "newgrf" and (DEFAULT_CONTENT / shared).is_dir():
            _make_junction(folder / shared, DEFAULT_CONTENT / shared)
    (folder / "newgrf").mkdir(exist_ok=True)
    (folder / "newgrf" / name).write_bytes(make_grf() if data is None else data)
    return folder
