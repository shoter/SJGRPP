"""
Release notes (utils/release_notes.py): the "What's new" list of a release is what release-note.txt held in every
commit since the previous release.

    python -m unittest discover -s utils/debug_harness/tests -p test_release_notes.py -v
"""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import release_notes  # noqa: E402


class ReleaseNotesTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="release-notes-test-")
        self.addCleanup(self.temp.cleanup)
        self.repo = Path(self.temp.name)
        self.git("init", "-q", "-b", "main")
        self.count = 0

    def git(self, *args: str) -> str:
        return subprocess.run(["git", "-C", str(self.repo), "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                               "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false", *args],
                              check=True, capture_output=True, text=True).stdout

    def commit(self, subject: str, note: str | None = None, tag: str | None = None, remove_note: bool = False) -> None:
        """A pull request merged to main: some change, and release-note.txt overwritten with its sentence."""
        self.count += 1
        (self.repo / "code.txt").write_text(f"change {self.count}\n")
        if note is not None:
            (self.repo / release_notes.NOTE_FILE).write_bytes(note.encode("utf-8"))
        if remove_note:
            (self.repo / release_notes.NOTE_FILE).unlink()
        self.git("add", "-A")
        self.git("commit", "-q", "-m", subject)
        if tag:
            self.git("tag", tag)

    def whats_new(self, previous: str | None) -> list[str]:
        return release_notes.whats_new(self.repo, previous)

    def test_one_pull_request_since_the_previous_release(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "The second change.\n")
        self.assertEqual(self.whats_new("build-1"), ["The second change."])

    def test_several_pull_requests_in_one_release_are_listed_newest_first(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "The second change.\n")
        self.commit("Feature: third (#3)", "The third change.\n")
        self.commit("Feature: fourth (#4)", "The fourth change.\n")
        self.assertEqual(self.whats_new("build-1"), ["The fourth change.", "The third change.", "The second change."])

    def test_commit_that_leaves_the_note_alone_adds_nothing(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "The second change.\n")
        self.commit("Fix: forgot the note (#3)")
        self.assertEqual(self.whats_new("build-1"), ["The second change."])

    def test_release_without_a_new_note_has_no_list(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Fix: forgot the note (#2)")
        self.assertEqual(self.whats_new("build-1"), [])
        notes = release_notes.release_notes(self.repo, "v", "build-1")
        self.assertNotIn(release_notes.WHATS_NEW_HEADING, notes)
        self.assertIn("## Changes since build-1", notes)

    def test_first_release_takes_the_note_as_it_is(self):
        self.commit("Feature: first (#1)", "The first change.\n")
        self.commit("Feature: second (#2)", "The second change.\n")
        self.assertEqual(self.whats_new(None), ["The second change."])
        self.assertIn("## Recent changes", release_notes.release_notes(self.repo, "v", None))

    def test_repository_without_a_note(self):
        self.commit("Feature: first (#1)", tag="build-1")
        self.commit("Feature: second (#2)")
        self.assertEqual(self.whats_new("build-1"), [])
        self.assertEqual(self.whats_new(None), [])

    def test_note_is_cleaned_up(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "\r\n  - The second change.  \r\n\r\n* And one more.\r\n# a comment\r\n")
        self.assertEqual(self.whats_new("build-1"), ["The second change.", "And one more."])

    def test_same_sentence_twice_is_listed_once(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "The second change.\n")
        self.commit("Revert (#3)", "Something else.\n")
        self.commit("Feature: second again (#4)", "The second change.\n")
        self.assertEqual(self.whats_new("build-1"), ["The second change.", "Something else."])

    def test_commit_that_removes_the_note(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "The second change.\n")
        self.commit("Remove the note (#3)", remove_note=True)
        self.assertEqual(self.whats_new("build-1"), ["The second change."])

    def test_notes_are_what_the_game_reads(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "Zażółć gęślą jaźń is new.\n")
        self.commit("Feature: third (#3)", "The third change.\n")
        notes = release_notes.release_notes(self.repo, "build-1-2-gabcdef", "build-1")
        lines = notes.splitlines()
        self.assertEqual(lines[:6], ["Version: `build-1-2-gabcdef`", "", "## What's new", "", "- The third change.", "- Zażółć gęślą jaźń is new."])
        self.assertEqual(lines[6:9], ["", "## Changes since build-1", ""])
        self.assertRegex(lines[9], r"^- Feature: third \(#3\) \([0-9a-f]+\)$")
        self.assertRegex(lines[10], r"^- Feature: second \(#2\) \([0-9a-f]+\)$")
        self.assertEqual(len(lines), 11)

    def test_command_line_writes_the_notes(self):
        self.commit("Feature: first (#1)", "The first change.\n", tag="build-1")
        self.commit("Feature: second (#2)", "The second change.\n")
        out = self.repo / "notes.md"
        script = Path(release_notes.__file__)
        subprocess.run([sys.executable, str(script), "--version", "v1", "--previous", "build-1", "--repo", str(self.repo), "--out", str(out)], check=True)
        self.assertEqual(out.read_bytes().decode("utf-8").splitlines()[:5], ["Version: `v1`", "", "## What's new", "", "- The second change."])
        self.assertNotIn(b"\r", out.read_bytes())


if __name__ == "__main__":
    unittest.main()
