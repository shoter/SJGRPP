"""
The updater program (sjgrpp-updater.exe) from end to end: it downloads a release package from a local web server that
stands in for the releases page, checks it, and replaces the files of a game folder.

Windows only, and only when the program was built (build/sjgrpp-updater.exe); skipped elsewhere.

    python -m unittest discover -s utils/debug_harness/tests -p test_updater.py -v
"""

from __future__ import annotations

import functools
import hashlib
import http.server
import io
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
UPDATER = Path(os.environ.get("SJGRPP_UPDATER", ROOT / "build" / "sjgrpp-updater.exe"))

VERSION = "sjgrpp-0.73.5"
TAG = "build-20261219-3f15676cb"
PACKAGE = f"openttd-{VERSION}-windows-win64.zip"
FOLDER = f"openttd-{VERSION}-windows-win64"

UPDATED, FAILED_UNCHANGED, FAILED_PARTIAL, CANCELLED, BAD_ARGUMENTS = range(5)

OLD_FILES = {
    "openttd.exe": b"old game",
    "sjgrpp-build.txt": b"version=sjgrpp-0.73.5\nbuild=build-20261210-aaaaaaaaa\n",
    "lang/english.lng": b"old language file, longer than the new one",
    "openttd.cfg": b"settings of the player",
    "save/game.sav": b"savegame of the player",
    "baseset/old_only.tar": b"a file that newer builds do not have",
}


def package(version: str = VERSION, tag: str = TAG, build_info: bool = True) -> bytes:
    """A release package: one folder with the game in it."""
    files = {
        "openttd.exe": b"new game" * 50_000,
        "lang/english.lng": b"new language file",
        "lang/polish.lng": b"a file the old build did not have",
        "baseset/opengfx.tar": bytes(range(256)) * 2_000,
    }
    if build_info:
        files["sjgrpp-build.txt"] = f"version={version}\nbuild={tag}\n".encode()
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr(f"{FOLDER}/", b"")
        for name, content in files.items():
            # Stored and compressed files, as both are in packages.
            z.writestr(f"{FOLDER}/{name}", content, zipfile.ZIP_STORED if name.endswith(".tar") else zipfile.ZIP_DEFLATED)
    return data.getvalue()


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


@unittest.skipUnless(sys.platform == "win32" and UPDATER.is_file(), "needs Windows and a built sjgrpp-updater.exe")
class UpdaterTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="sjgrpp-updater-test-")
        self.addCleanup(self.temp.cleanup)
        self.site = Path(self.temp.name) / "site"
        self.install = Path(self.temp.name) / "My Games" / "sjgrpp"  # a path with a space in it
        for name, content in OLD_FILES.items():
            path = self.install / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)

        self.site.mkdir()
        handler = functools.partial(QuietHandler, directory=str(self.site))
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.base_url = f"http://127.0.0.1:{self.server.server_address[1]}/"

    def publish(self, data: bytes | None, checksum: str | None = "", tag: str = TAG) -> None:
        """Put a release on the server; checksum "" is the right one, None leaves the package out of the list."""
        release = self.site / tag
        release.mkdir(exist_ok=True)
        if data is not None:
            (release / PACKAGE).write_bytes(data)
        sums = f"{'0' * 64}  openttd-{VERSION}-windows-win32.zip\n"
        if checksum is not None:
            sums += f"{checksum or hashlib.sha256(data or b'').hexdigest()}  {PACKAGE}\n"
        (release / "SHA256SUMS").write_text(sums, newline="\n")

    def update(self, *extra: str, tag: str = TAG) -> subprocess.CompletedProcess:
        return subprocess.run([str(UPDATER), "--quiet", "--install-dir", str(self.install), "--version", VERSION, "--tag", tag,
                               "--package", PACKAGE, "--base-url", self.base_url, *extra],
                              capture_output=True, text=True, timeout=120)

    def installed(self) -> dict[str, bytes]:
        return {p.relative_to(self.install).as_posix(): p.read_bytes() for p in self.install.rglob("*") if p.is_file()}

    def assert_unchanged(self, result: subprocess.CompletedProcess, message: str) -> None:
        self.assertEqual(result.returncode, FAILED_UNCHANGED, result.stderr)
        self.assertIn(message, result.stderr)
        self.assertEqual(self.installed(), OLD_FILES)

    def test_update_replaces_the_files_of_the_game(self):
        self.publish(package())
        result = self.update()
        self.assertEqual(result.returncode, UPDATED, result.stderr)

        files = self.installed()
        self.assertEqual(files["openttd.exe"], b"new game" * 50_000)
        self.assertEqual(files["lang/english.lng"], b"new language file")
        self.assertEqual(files["lang/polish.lng"], b"a file the old build did not have")
        self.assertEqual(files["baseset/opengfx.tar"], bytes(range(256)) * 2_000)
        self.assertEqual(files["sjgrpp-build.txt"], f"version={VERSION}\nbuild={TAG}\n".encode())

    def test_update_leaves_the_files_of_the_player_alone(self):
        self.publish(package())
        self.assertEqual(self.update().returncode, UPDATED)

        files = self.installed()
        for name in ("openttd.cfg", "save/game.sav", "baseset/old_only.tar"):
            self.assertEqual(files[name], OLD_FILES[name], name)
        self.assertNotIn(FOLDER, {name.split("/")[0] for name in files}, "the folder of the package is not copied as a folder")

    def test_read_only_file_is_replaced(self):
        (self.install / "openttd.exe").chmod(0o444)
        self.addCleanup(lambda: (self.install / "openttd.exe").chmod(0o666))
        self.publish(package())
        self.assertEqual(self.update().returncode, UPDATED)
        self.assertEqual(self.installed()["openttd.exe"], b"new game" * 50_000)

    def test_package_with_wrong_checksum_is_not_installed(self):
        self.publish(package(), checksum="1" * 64)
        self.assert_unchanged(self.update(), "checksum is not the one of the release")

    def test_package_cut_short_is_not_installed(self):
        data = package()
        self.publish(data, checksum=hashlib.sha256(data).hexdigest())
        (self.site / TAG / PACKAGE).write_bytes(data[:len(data) // 2])
        self.assert_unchanged(self.update(), "checksum is not the one of the release")

    def test_package_without_checksum_is_not_installed(self):
        self.publish(package(), checksum=None)
        self.assert_unchanged(self.update(), f"has no checksum for {PACKAGE}")

    def test_package_of_another_version_is_not_installed(self):
        self.publish(package(version="sjgrpp-0.74.0"))
        self.assert_unchanged(self.update(), "is version sjgrpp-0.74.0, not sjgrpp-0.73.5")

    def test_package_of_another_build_is_not_installed(self):
        self.publish(package(tag="build-20261218-c51ef1131"))
        self.assert_unchanged(self.update(), f"is build build-20261218-c51ef1131, not {TAG}")

    def test_package_that_does_not_say_its_version_is_not_installed(self):
        self.publish(package(build_info=False))
        self.assert_unchanged(self.update(), "does not say which version it is")

    def test_file_that_is_no_package_is_not_installed(self):
        self.publish(b"<html>Not Found</html>")
        self.assert_unchanged(self.update(), "not a zip file")

    def test_missing_release_is_not_installed(self):
        self.assert_unchanged(self.update(), "the server answered 404")

    def test_missing_package_is_not_installed(self):
        self.publish(None, checksum="1" * 64)
        self.assert_unchanged(self.update(), "the server answered 404")

    def test_server_that_is_not_there(self):
        self.server.shutdown()
        self.server.server_close()
        self.assert_unchanged(self.update(), "cannot download")

    def test_waits_for_the_game_to_close(self):
        self.publish(package())
        game = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(3)"])
        self.addCleanup(game.kill)
        started = time.monotonic()
        result = self.update("--wait-pid", str(game.pid))
        self.assertEqual(result.returncode, UPDATED, result.stderr)
        self.assertIsNotNone(game.poll(), "the game was closed when the updater was done")
        self.assertGreater(time.monotonic() - started, 1.5)

    def test_game_folder_that_is_not_there(self):
        self.publish(package())
        self.install = self.install / "missing"
        result = self.update()
        self.assertEqual(result.returncode, FAILED_UNCHANGED)
        self.assertIn("cannot write to the folder of the game", result.stderr)

    def test_no_download_is_left_behind(self):
        work = Path(tempfile.gettempdir()) / "sjgrpp-updater"
        before = set(work.glob("work-*")) if work.exists() else set()
        self.publish(package())
        self.assertEqual(self.update().returncode, UPDATED)
        self.publish(package(), checksum="1" * 64)
        self.assertEqual(self.update().returncode, FAILED_UNCHANGED)
        self.assertEqual(set(work.glob("work-*")) - before, set())

    def test_language_of_the_game_is_accepted(self):
        # What the window and the messages say is covered by src/tests/updater_text.cpp; the output for tests stays English.
        for language in ("pl_PL", "en_GB", "de_DE"):
            self.publish(package(), checksum="1" * 64)
            self.assert_unchanged(self.update("--language", language), "checksum is not the one of the release")
        self.publish(package())
        self.assertEqual(self.update("--language", "pl_PL").returncode, UPDATED)

    def test_bad_arguments(self):
        for arguments in ([], ["--install-dir", str(self.install)], ["--install-dir", str(self.install), "--version", VERSION, "--tag", "../x", "--package", PACKAGE],
                          ["--install-dir", str(self.install), "--version", VERSION, "--tag", TAG, "--package", "a/b.zip"],
                          ["--install-dir", str(self.install), "--version", VERSION, "--tag", TAG, "--package", PACKAGE, "--unknown", "x"]):
            result = subprocess.run([str(UPDATER), "--quiet", *arguments], capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, BAD_ARGUMENTS, arguments)
        self.assertEqual(self.installed(), OLD_FILES)


if __name__ == "__main__":
    unittest.main()
