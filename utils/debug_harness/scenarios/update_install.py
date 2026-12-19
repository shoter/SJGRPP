"""
Accepting an update: "Yes" in the update window closes the game, the updater program downloads the package of the
offered build, checks it, puts its files in the folder of the game, and starts the game again the way it was started.

The releases page is a web server of this test, and the package holds a marker file in place of a game. Only Windows
installs updates; elsewhere "Yes" tells so and the game carries on.
"""

import functools
import hashlib
import http.server
import io
import json
import shutil
import sys
import threading
import time
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import widget  # noqa: E402
from ottd import Bridge  # noqa: E402

VERSION = "sjgrpp-0.73.5"
OWN_BUILD = "build-20261210-aaaaaaaaa"
OWN_TIME = "2026-12-10T12:00:00Z"
NEW_BUILD = "build-20261219-bbbbbbbbb"
PLATFORM = "win64"
PACKAGE = f"openttd-{VERSION}-windows-{PLATFORM}.zip"
FOLDER = f"openttd-{VERSION}-windows-{PLATFORM}"
WINDOW = "UpdateAvailable"
MARKER_DIR = "update-install-test"


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


def wait_for(condition, timeout: float, step: float = 0.25) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if condition():
            return True
        time.sleep(step)
    return condition()


def run(ctx):
    inst = ctx.solo(args=[])
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "menu", timeout=120, what="main menu")

    releases = ctx.out / "releases.json"
    releases.write_text(json.dumps([{
        "tag_name": NEW_BUILD, "published_at": "2026-12-19T10:00:00Z", "draft": False, "prerelease": False,
        "body": "## What's new\n\n- The game updates itself.\n",
        "assets": [{"name": PACKAGE}, {"name": "SHA256SUMS"}],
    }]), encoding="utf-8")

    def offer_and_accept(bridge) -> None:
        ctx.check_eq(bridge.update_offer(releases, VERSION, OWN_BUILD, OWN_TIME, PLATFORM)["offered"], True, "the update is offered")
        bridge.wait_frames(3)
        bridge.click_widget(WINDOW, 0, widget("update_widget.h", "enum UpdateWidgets", "WID_UPD_YES"))

    if sys.platform != "win32":
        offer_and_accept(b)
        b.wait_frames(3)
        ctx.check(not b.find_windows(WINDOW), "Yes closes the update window")
        ctx.check_eq(len(b.find_windows("ErrorMessage")), 1, "where updates are not installed, Yes says that the update could not be started")
        ctx.check(inst.alive() and b.info()["game_mode"] == "menu", "and the game carries on")
        return

    game_dir = inst.exe.parent
    marker = game_dir / MARKER_DIR / "marker.txt"
    build_info = game_dir / "sjgrpp-build.txt"
    content = f"installed by the update test at {time.time()}"

    # The release: a package with a build info file and the marker, and the checksum list.
    site = ctx.out / "site"
    shutil.rmtree(site, ignore_errors=True)  # of an earlier run
    (site / NEW_BUILD).mkdir(parents=True)
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr(f"{FOLDER}/sjgrpp-build.txt", f"version={VERSION}\nbuild={NEW_BUILD}\n")
        z.writestr(f"{FOLDER}/{MARKER_DIR}/marker.txt", content)
    (site / NEW_BUILD / PACKAGE).write_bytes(data.getvalue())
    (site / NEW_BUILD / "SHA256SUMS").write_text(f"{hashlib.sha256(data.getvalue()).hexdigest()}  {PACKAGE}\n", newline="\n")

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(QuietHandler, directory=str(site)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    restarted = None
    try:
        shutil.rmtree(marker.parent, ignore_errors=True)
        b.updater_args(f"--quiet --base-url http://127.0.0.1:{server.server_address[1]}/")
        offer_and_accept(b)

        ctx.check(wait_for(lambda: not inst.alive(), 30), "Yes closes the game")
        ctx.check_eq(inst.proc.returncode, 0, "the game closed in the normal way")
        ctx.check(wait_for(marker.is_file, 60), "the updater program put the files of the package in the folder of the game")
        ctx.check_eq(marker.read_text(), content, "the installed file is the one of the package")
        ctx.check_eq(build_info.read_text(), f"version={VERSION}\nbuild={NEW_BUILD}\n", "the folder of the game says which build it holds now")
        ctx.check(not (game_dir / FOLDER).exists(), "the folder of the package is not copied as a folder")

        # The game comes back by itself, started as before: headless, with the same config and debug bridge.
        restarted = Bridge(inst.port)
        try:
            restarted.connect(wait=60)
            restarted.wait_until(lambda b: b.info()["game_mode"] == "menu", timeout=120, what="main menu after the update")
            running = True
        except Exception as e:  # noqa: BLE001 - whatever kept it from starting is the failure
            running = False
            print(f"  game did not come back: {e}")
        ctx.check(running, "the updater program started the game again, the way it was started before")
    finally:
        if restarted is not None and restarted.sock is not None:
            restarted.quit()
            restarted.close()
        server.shutdown()
        server.server_close()
        shutil.rmtree(marker.parent, ignore_errors=True)
        build_info.unlink(missing_ok=True)
