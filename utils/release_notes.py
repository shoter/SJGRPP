#!/usr/bin/env python3
"""
Write the notes of a release (.github/workflows/release-auto.yml).

    release_notes.py --version <version string> [--previous <tag of the previous release>] [--repo DIR] [--out FILE]

The notes start with a "What's new" list for players. Every pull request overwrites release-note.txt in the root of
the repository with one short sentence about its change, so the list of a release is the content that file had in
every commit since the previous release that changed it, newest first. The update window of the game shows these
lists of the releases between the build of the player and the newest one (src/update_check.cpp), so the heading and
the "- " in front of every change are what the game looks for.

Below it are the subjects of the commits since the previous release, as before.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

NOTE_FILE = "release-note.txt"
WHATS_NEW_HEADING = "## What's new"
MAX_COMMITS = 50  # commits listed for a release without a previous one


def git(repo: Path, *args: str, check: bool = True) -> str:
    result = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode != 0:
        if check:
            raise SystemExit(f"git {' '.join(args)} failed: {result.stderr.strip()}")
        return ""
    return result.stdout


def note_lines(text: str) -> list[str]:
    """The changes in the content of the note file: its lines, without list marks and empty lines."""
    lines = []
    for line in text.splitlines():
        line = line.strip()
        if line[:2] in ("- ", "* "):
            line = line[2:].strip()
        if line and not line.startswith("#"):
            lines.append(line)
    return lines


def whats_new(repo: Path, previous: str | None) -> list[str]:
    """What changed for players since the previous release, newest first."""
    if previous:
        commits = git(repo, "log", "--format=%H", f"{previous}..HEAD", "--", NOTE_FILE).split()
        texts = [git(repo, "show", f"{commit}:{NOTE_FILE}", check=False) for commit in commits]  # empty when a commit removed the file
    else:
        texts = [git(repo, "show", f"HEAD:{NOTE_FILE}", check=False)]

    changes: list[str] = []
    for text in texts:
        for line in note_lines(text):
            if line not in changes:
                changes.append(line)
    return changes


def commit_subjects(repo: Path, previous: str | None) -> list[str]:
    args = ["log", "--no-merges", "--pretty=format:- %s (%h)"]
    args += [f"{previous}..HEAD"] if previous else [f"-{MAX_COMMITS}"]
    return git(repo, *args).splitlines()


def release_notes(repo: Path, version: str, previous: str | None) -> str:
    out = [f"Version: `{version}`", ""]
    changes = whats_new(repo, previous)
    if changes:
        out += [WHATS_NEW_HEADING, ""] + [f"- {change}" for change in changes] + [""]
    out += [f"## Changes since {previous}" if previous else "## Recent changes", ""]
    out += commit_subjects(repo, previous)
    return "\n".join(out) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True)
    parser.add_argument("--previous", default="")
    parser.add_argument("--repo", type=Path, default=Path("."))
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()

    notes = release_notes(args.repo, args.version, args.previous or None)
    if args.out:
        args.out.write_text(notes, encoding="utf-8", newline="\n")
    else:
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stdout.write(notes)
    return 0


if __name__ == "__main__":
    sys.exit(main())
