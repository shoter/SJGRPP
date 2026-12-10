"""
Helpers for the custom (RGB) company colour scenarios: setting custom colours, checking that no instance crashed,
starting a non-dedicated ("listen") server from the GUI, opening company windows and a minimal admin port client.
"""

from __future__ import annotations

import socket
import struct
import time
import zlib
from pathlib import Path

from ottd import BridgeError, Instance, free_port, parse_enum

SPECTATOR = 255
DEFAULT_LIVERY = 0  # LiveryScheme::Default
PRESET_COLOURS = 16  # Colours::End

SMALL_MAP = {
    "game_creation": {"map_x": 8, "map_y": 8, "starting_year": 1990, "landscape": "temperate"},
    "difficulty": {"terrain_type": 0, "number_towns": 3, "max_no_competitors": 0, "vehicle_breakdowns": 0},
}

RCON_PASSWORD = "harness-rcon"
ADMIN_PASSWORD = "harness-admin"


def custom_colour(r: int, g: int, b: int) -> int:
    """MakeCustomColour(): bit 24 marks the value as a custom colour."""
    return (1 << 24) | (r << 16) | (g << 8) | b


BLACK = custom_colour(0, 0, 0)
WHITE = custom_colour(255, 255, 255)
# Colours which are not close to the "normal" shade of any preset company colour.
AWKWARD_COLOURS = {"black": BLACK, "white": WHITE, "magenta": custom_colour(255, 0, 255), "lime": custom_colour(0, 255, 0)}


def read_png(path: str) -> tuple[int, int, list[tuple[int, int, int]]]:
    """Decode an 8 bit, non-interlaced PNG (RGB, RGBA or palette) into (width, height, RGB pixels)."""
    data = Path(path).read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"{path} is no PNG"
    pos, idat, plte = 8, b"", b""
    width = height = colour_type = 0
    while pos < len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        kind, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height = int.from_bytes(body[0:4], "big"), int.from_bytes(body[4:8], "big")
            depth, colour_type, interlace = body[8], body[9], body[12]
            assert depth == 8 and interlace == 0 and colour_type in (2, 3, 6), f"unsupported PNG {body.hex()}"
        elif kind == b"PLTE":
            plte = body
        elif kind == b"IDAT":
            idat += body
    bpp = {2: 3, 3: 1, 6: 4}[colour_type]
    raw = zlib.decompress(idat)
    stride = width * bpp
    prev = bytearray(stride)
    pixels: list[tuple[int, int, int]] = []
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], (prev[i - bpp] if i >= bpp else 0)
            if f == 1:
                line[i] = (line[i] + a) & 0xFF
            elif f == 2:
                line[i] = (line[i] + b) & 0xFF
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
        prev = line
        if colour_type == 3:
            pixels += [tuple(plte[3 * v:3 * v + 3]) for v in line]
        else:
            pixels += [tuple(line[i:i + 3]) for i in range(0, stride, bpp)]
    return width, height, pixels


def chat_box(b) -> list[dict]:
    """
    The messages of the chat box, newest first: {"palette": the text colour is a company colour from the palette,
    "rgb": that colour, "text": the message}.
    """
    lines = []
    for line in b.get("network.chat_messages")["network.chat_messages"].split("\n"):
        if not line:
            continue
        palette, rgb, text = line.split(":", 2)
        lines.append({"palette": palette == "1", "rgb": tuple(int(v) for v in rgb.split(",")), "text": text})
    return lines


def chat_box_line(b, needle: str, timeout: float = 10.0) -> dict | None:
    """The newest chat box message with the text, waiting for it to show up; None when it does not."""
    deadline = time.monotonic() + timeout
    while True:
        for line in chat_box(b):
            if needle in line["text"]:
                return line
        if time.monotonic() > deadline:
            return None
        time.sleep(0.2)


def widget(header: str, enum_decl: str, name: str) -> int:
    return parse_enum(f"widgets/{header}", enum_decl)[name]


def set_custom_colour(ctx, b, colour: int, what: str, as_company: int | None = None, secondary: bool = True) -> None:
    """Give the default livery of the (local) company a custom primary (and secondary) colour, like the colour picker does."""
    for primary in (True, False) if secondary else (True,):
        res = b.docmd("SetCompanyColour", 0, DEFAULT_LIVERY, primary, 0, colour, as_company=as_company)
        ctx.check(res["success"], f"{what}: {'primary' if primary else 'secondary'} colour set to custom #{colour & 0xFFFFFF:06X} ({res.get('error')})")


def crash_summary(inst: Instance) -> str:
    """The assertion/crash message of an instance, if it left a crash log."""
    for f in inst.crash_files():
        if f.suffix == ".log" and f.name.startswith("crash"):
            for line in f.read_text(encoding="utf-8", errors="replace").splitlines():
                if "Assertion failed" in line or line.strip().startswith("Message:"):
                    return line.strip()
            return f.name
    return ""


def check_alive(ctx, instances, what: str, settle: float = 0.0) -> None:
    """Every instance must still run, answer on its bridge and have written no crash or desync files."""
    deadline = time.monotonic() + settle
    while time.monotonic() < deadline and all(i.alive() for i in instances):
        time.sleep(0.2)
    for inst in instances:
        problems = []
        if not inst.alive():
            problems.append(f"process exited with code {inst.proc.returncode if inst.proc else '?'}")
        else:
            try:
                inst.bridge.ping()
            except (OSError, BridgeError) as e:
                problems.append(f"bridge unreachable: {e}")
        files = [f.name for f in inst.crash_files()]
        if files:
            problems.append(f"crash files {files} {crash_summary(inst)}")
        ctx.check(not problems, f"{what}: {inst.name} is alive without crash files" + (": " + "; ".join(problems) if problems else ""))
    # A message which did not arrive is reported after the crash checks, as those say more about the cause.
    missing = getattr(ctx, "custom_colour_missing", [])
    ctx.custom_colour_missing = []
    ctx.check(not missing, f"{what}: every expected message arrived" + (f": missing {missing}" if missing else ""))


def check_connected(ctx, b, name: str, what: str) -> None:
    info = b.info()
    ctx.check(info["networking"] and info["game_mode"] == "normal", f"{what}: {name} is still connected to the game")


def wait_message(ctx, b, name: str, needle: str, since: int, what: str, timeout_ms: int = 10000) -> None:
    """
    The text must be printed on the console of the instance (debug output which repeats the text does not count).
    The check is soft so that the crash checks still run; check_alive() fails the scenario for a missing message.
    """
    ok = False
    deadline = time.monotonic() + timeout_ms / 1000
    try:
        while not ok:
            left = int((deadline - time.monotonic()) * 1000)
            if left <= 0:
                break
            line = wait_console_line(b, needle, since, left)
            ok = line is not None
    except (OSError, BridgeError) as e:
        ctx.note(f"{what}: waiting for the message on {name} failed: {e!r}")
    if not ok:
        if not hasattr(ctx, "custom_colour_missing"):
            ctx.custom_colour_missing = []
        ctx.custom_colour_missing.append(f"'{needle}' on {name}")
    ctx.check(ok, f"{what}: {name} shows the message", soft=True)


def wait_console_line(b, needle: str, since: int, timeout_ms: int) -> dict | None:
    """Wait for a console line (not a debug line) with the text; None when the time is up."""
    deadline = time.monotonic() + timeout_ms / 1000
    while True:
        left = int((deadline - time.monotonic()) * 1000)
        if left <= 0:
            return None
        try:
            line = b.wait_log(needle, timeout_ms=left, since=since)
        except BridgeError as e:
            if "timeout" in str(e):
                return None
            raise
        if line.get("source") == "console":
            return line
        since = line["seq"]


def console(ctx, b, name: str, command: str) -> None:
    """Run a console command on an instance which may not survive it; the checks afterwards tell what happened."""
    try:
        b.console(command)
    except (OSError, BridgeError) as e:
        ctx.note(f"{name}: console command '{command}' failed: {e!r}")


def company_of(b) -> int:
    return b.wait_until(lambda b: (c := b.info()["local_company"]) != SPECTATOR and c is not None and (c,), timeout=60,
                        what="client in its company")[0]


def window_names(b) -> list[tuple[str, int]]:
    return [(w["class_name"], w.get("number", 0)) for w in b.windows()]


def click_dropdown_row(b, row: int, rows: int) -> None:
    """
    Click a row of the open dropdown menu, which has the given number of rows. The menu applies a click a few frames
    later, so wait for that.
    """
    menu = next(w for w in b.windows() if w["class_name"] == "DropdownMenu")
    x, y = menu["left"] + menu["width"] // 2, menu["top"] + menu["height"] * (2 * row + 1) // (2 * rows)
    b.wait_frames(3)
    b.move(x, y)
    b.wait_frames(2)
    b.click(x, y)
    b.wait_frames(10)


def open_company_window(b, company: int) -> None:
    """
    Open the company window of a company from the toolbar's company menu. In a network game the menu starts with
    "Online players" and "Spectate", followed by the companies in order.
    """
    if ("Company", company) in window_names(b):
        return
    companies = sorted(b.objs("company"))
    b.click_widget("MainToolbar", 0, widget("toolbar_widget.h", "enum ToolbarNormalWidgets", "WID_TN_COMPANIES"))
    b.wait_frames(3)
    click_dropdown_row(b, 2 + companies.index(company), 2 + len(companies))
    if ("Company", company) not in window_names(b):
        raise RuntimeError(f"could not open the company window of company {company}: {window_names(b)}")


class ListenServer:
    """
    A non-dedicated server: a headless game with a GUI whose player hosts the game and plays in company 0, started the
    way a player does it (Multiplayer > Start server > New game), plus clients joining it.
    """

    def __init__(self, ctx, clients: int = 1, config: dict | None = None, admin: bool = False):
        self.ctx = ctx
        self.root = ctx.out / "instances" / "listen"
        self.server_port = free_port()
        self.admin_port = free_port()
        cfg = {k: dict(v) for k, v in SMALL_MAP.items()}
        cfg["network"] = {"rcon_password": RCON_PASSWORD, "max_companies": 28}
        if admin:
            cfg["network"].update({"admin_password": ADMIN_PASSWORD, "allow_insecure_admin_login": "true",
                                   "server_admin_port": self.admin_port})
        for section, values in (config or {}).items():
            cfg.setdefault(section, {}).update(values)
        self.host = Instance("host", mode="headless", root=self.root, server_port=self.server_port, config=cfg)
        self.clients = [Instance(f"client{i + 1}", mode="headless", root=self.root) for i in range(clients)]
        ctx.instances += self.instances

    @property
    def instances(self) -> list[Instance]:
        return [self.host] + self.clients

    def start(self, timeout: float = 120.0) -> "ListenServer":
        self.host.start(wait=timeout)
        b = self.host.bridge
        b.wait_until(lambda b: b.info()["game_mode"] == "menu", timeout=timeout, what="main menu")
        steps = (
            ("SelectGame", widget("intro_widget.h", "enum SelectGameIntroWidgets", "WID_SGI_PLAY_NETWORK")),
            ("Network", widget("network_widget.h", "enum NetworkGameWidgets", "WID_NG_START")),
            ("Network", widget("network_widget.h", "enum NetworkStartServerWidgets", "WID_NSS_GENERATE_GAME")),
            ("GenerateLandscape", widget("genworld_widget.h", "enum GenerateLandscapeWidgets", "WID_GL_GENERATE_BUTTON")),
        )
        for cls, wid in steps:
            win = b.wait_until(lambda b: [w for w in b.windows() if w["class_name"] == cls][-1:], timeout=30, what=f"{cls} window")[0]
            b.click_widget(cls, win["number"], wid)
            b.wait_frames(5)
        b.wait_until(lambda b: (i := b.info())["game_mode"] == "normal" and i["networking"] and i["network_server"],
                     timeout=timeout, what="hosted game")
        for client in self.clients:
            client.start("-n", f"127.0.0.1:{self.server_port}#254", wait=timeout)
            client.bridge.wait_until(lambda b: (i := b.info())["networking"] and i["game_mode"] == "normal" and i["client_id"] != 0,
                                     timeout=timeout, what=f"{client.name} to join")
        return self


class AdminClient:
    """Just enough of the admin port protocol to log in with a password and send chat messages."""

    def __init__(self, port: int, password: str = ADMIN_PASSWORD, timeout: float = 10.0):
        self.packet_types = parse_enum("network/core/tcp_admin.h", "enum class PacketAdminType", "PacketAdminType")
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.send("AdminJoin", self.string(password) + self.string("harness-admin") + self.string("1.0"))
        seen = set()
        while "ServerWelcome" not in seen:
            seen.add(self.receive())

    @staticmethod
    def string(s: str) -> bytes:
        return s.encode("utf-8") + b"\0"

    def send(self, packet_type: str, payload: bytes) -> None:
        self.sock.sendall(struct.pack("<HB", 3 + len(payload), self.packet_types[packet_type]) + payload)

    def _read(self, n: int) -> bytes:
        data = b""
        while len(data) < n:
            chunk = self.sock.recv(n - len(data))
            if not chunk:
                raise ConnectionError("admin connection closed by the server")
            data += chunk
        return data

    def receive(self) -> str:
        """Read one packet and return the name of its type."""
        size, packet_type = struct.unpack("<HB", self._read(3))
        self._read(size - 3)
        name = next((n for n, v in self.packet_types.items() if v == packet_type), str(packet_type))
        if name in ("ServerError", "ServerFull", "ServerBanned"):
            raise ConnectionError(f"admin port answered {name}")
        return name

    def chat(self, action: str, dest_type: str, dest: int, message: str) -> None:
        actions = parse_enum("network/network_type.h", "enum class NetworkAction", "NetworkAction")
        dest_types = parse_enum("network/network_type.h", "enum class NetworkChatDestinationType", "NetworkChatDestinationType")
        self.send("AdminChat", struct.pack("<BBI", actions[action], dest_types[dest_type], dest) + self.string(message))

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass
