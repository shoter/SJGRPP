"""
File paths in bridge commands: the game runs in its own directory, so a path that is relative to the directory of the
test (like the --out of the scenarios in the Game tests workflow) has to be sent to it as an absolute path.

    python -m unittest discover -s utils/debug_harness/tests -p test_bridge_paths.py -v
"""

from __future__ import annotations

import os
import shlex
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from ottd import Bridge  # noqa: E402


class RecordingBridge(Bridge):
    """A bridge without a game: it keeps the command lines it would send."""

    def __init__(self) -> None:
        super().__init__(port=0)
        self.lines: list[str] = []

    def raw(self, line: str, timeout: float | None = None) -> dict:
        self.lines.append(line)
        return {"ok": True, "result": {"offered": False, "path": ""}}

    def sent(self) -> list[str]:
        return shlex.split(self.lines[-1])


class BridgePaths(unittest.TestCase):
    def setUp(self) -> None:
        self.old_cwd = os.getcwd()
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.addCleanup(os.chdir, self.old_cwd)
        os.chdir(self.dir.name)
        self.bridge = RecordingBridge()

    def check_absolute(self, sent: str, relative: Path) -> None:
        self.assertTrue(Path(sent).is_absolute(), sent)
        self.assertEqual(Path(sent), relative.resolve())

    def test_update_offer_sends_an_absolute_path(self) -> None:
        relative = Path("results") / "update window" / "few.json"
        self.bridge.update_offer(relative, "sjgrpp-0.73.5", "build-20261210-00000000a", "2026-12-10T10:00:00Z")
        command, path, *rest = self.bridge.sent()
        self.assertEqual(command, "update_offer")
        self.check_absolute(path, relative)
        self.assertEqual(rest, ["sjgrpp-0.73.5", "build-20261210-00000000a", "2026-12-10T10:00:00Z", "win64"])

    def test_update_offer_takes_a_string(self) -> None:
        self.bridge.update_offer("few.json", "v", "b", "t", "win32")
        self.check_absolute(self.bridge.sent()[1], Path("few.json"))

    def test_screenshot_sends_an_absolute_path(self) -> None:
        relative = Path("screenshots") / "00_menu.png"
        self.bridge.screenshot(relative)
        command, path, *_ = self.bridge.sent()
        self.assertEqual(command, "screenshot")
        self.check_absolute(path, relative)


if __name__ == "__main__":
    unittest.main()
