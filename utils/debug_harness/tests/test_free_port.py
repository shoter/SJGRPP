"""
Ports for the games of a test: the system may offer a port again which was given to another game that has not used it
yet, and then the server of a multiplayer test cannot start.

    python -m unittest discover -s utils/debug_harness/tests -p test_free_port.py -v
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import ottd  # noqa: E402


class FreePortTest(unittest.TestCase):
    def test_a_port_is_not_given_twice(self) -> None:
        offered = iter([50001, 50001, 50001, 50002])
        with mock.patch.object(ottd, "_used_ports", set()), mock.patch.object(ottd.socket, "socket") as sock:
            sock.return_value.__enter__.return_value.getsockname.side_effect = lambda: ("127.0.0.1", next(offered))
            self.assertEqual([ottd.free_port(), ottd.free_port()], [50001, 50002])


if __name__ == "__main__":
    unittest.main()
