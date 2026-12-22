"""Unit tests of the rejoin handling in full_test.py: python -m unittest discover -s utils/debug_harness/tests"""

from __future__ import annotations

import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import full_test as ft  # noqa: E402

IN_GAME = {"networking": True, "game_mode": "normal", "client_id": 7}
IN_MENU = {"networking": False, "game_mode": "menu", "client_id": 0}


class FakeBridge:
    def __init__(self, state: dict, shots: list):
        self.state = state
        self.shots = shots

    def info(self) -> dict:
        return self.state

    def windows(self) -> list[dict]:
        return [{"class_name": "SelectGame"}, {"class_name": "NetworkStatus"}]

    def screenshot(self, path) -> str:
        self.shots.append(Path(path).name)
        return str(path)

    def wait_until(self, predicate, timeout: float = 30.0, interval: float = 0.1, what: str = "condition"):
        if predicate(self):
            return True
        raise TimeoutError(f"timeout waiting for {what}")


class FakeClient:
    """A client whose first len(stalls) starts end in the main menu."""
    name = "client20"
    proc = None

    def __init__(self, folder: Path, stalls: int):
        self.dir = folder
        self.stalls = stalls
        self.starts: list[tuple] = []
        self.stops = 0
        self.shots: list[str] = []
        self.debug = "net=2"

    def start(self, *args: str, wait: float = 60.0) -> None:
        self.starts.append(args)
        (self.dir / "stderr.log").write_text(f"dbg: [net:3] start {len(self.starts)}\n", encoding="utf-8")

    def stop(self) -> None:
        self.stops += 1

    @property
    def bridge(self) -> FakeBridge:
        return FakeBridge(IN_MENU if len(self.starts) <= self.stalls else IN_GAME, self.shots)


class RejoinTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.test = object.__new__(ft.FullTest)
        self.test.out = Path(self.tmp.name)
        self.test.checks = []
        self.test.t_start = time.monotonic()
        self.test.log = lambda text: None

    def client(self, stalls: int) -> FakeClient:
        return FakeClient(Path(self.tmp.name), stalls)

    def test_join_at_the_first_attempt_reports_nothing(self) -> None:
        client = self.client(stalls=0)
        self.test.start_and_join(client, "-n", "127.0.0.1:3979#20")
        self.assertEqual(client.starts, [("-n", "127.0.0.1:3979#20")])
        self.assertEqual(client.stops, 0)
        self.assertEqual(self.test.checks, [])
        self.assertEqual(client.debug, "net=3")

    def test_stalled_join_is_reported_as_a_warning_and_tried_again(self) -> None:
        client = self.client(stalls=1)
        self.test.start_and_join(client, "-n", "127.0.0.1:3979#20")
        self.assertEqual(client.starts, [("-n", "127.0.0.1:3979#20")] * 2)
        self.assertEqual(client.stops, 1)
        self.assertEqual(len(self.test.checks), 1)
        check = self.test.checks[0]
        self.assertFalse(check["ok"])
        self.assertEqual(check["severity"], "warn")
        self.assertFalse(self.test.failed)
        self.assertEqual(check["name"], "client20 rejoined at the first attempt")
        self.assertIn("game_mode menu, networking False", check["detail"])
        self.assertIn("windows: SelectGame, NetworkStatus", check["detail"])
        self.assertIn("start 1", check["detail"])
        # The screen and the log of the stalled start are kept; the second start overwrites the client's own log.
        self.assertEqual(client.shots, ["join_stalled_client20.png"])
        kept = (Path(self.tmp.name) / "join_stalled_client20_stderr.log").read_text(encoding="utf-8")
        self.assertIn("start 1", kept)

    def test_join_that_stalls_twice_fails(self) -> None:
        client = self.client(stalls=2)
        with self.assertRaises(TimeoutError):
            self.test.start_and_join(client, "-n", "127.0.0.1:3979#20")
        self.assertEqual(len(client.starts), 2)


if __name__ == "__main__":
    unittest.main()
