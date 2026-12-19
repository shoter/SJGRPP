"""
Update window of the main menu: a newer build of the same version is offered with the changes of every build in
between, the list gets a scrollbar when there are more than six changes, "No" asks again the next time, "Skip this
build" is remembered in private.cfg until there is an even newer build, and builds of a newer version are never offered.

The list of releases is given to the game through the debug bridge; the game takes it from there as it does with the
one it downloads from the releases page when the main menu opens.
"""

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from custom_colour import widget  # noqa: E402

VERSION = "sjgrpp-0.73.5"
OWN_BUILD = "build-20261210-aaaaaaaaa"
OWN_TIME = "2026-12-10T12:00:00Z"
WINDOW = "UpdateAvailable"
MAX_VISIBLE = 6


def wid(name: str) -> int:
    return widget("update_widget.h", "enum UpdateWidgets", name)


def release(day: int, changes: list[str], version: str = VERSION) -> dict:
    """A release as the GitHub API lists it, published on that day of December."""
    notes = "Version: `x`\n\n"
    if changes:
        notes += "## What's new\n\n" + "".join(f"- {c}\n" for c in changes) + "\n"
    notes += "## Changes since build-x\n\n- Feature: a commit subject (#1) (abcdef0123)\n"
    return {
        "tag_name": f"build-202612{day:02}-{day:09x}",
        "published_at": f"2026-12-{day:02}T10:00:00Z",
        "draft": False,
        "prerelease": False,
        "body": notes,
        "assets": [{"name": f"openttd-{version}-windows-{arch}.zip"} for arch in ("win32", "win64")] + [{"name": "SHA256SUMS"}],
    }


def run(ctx):
    inst = ctx.solo(args=[], save_config=True)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "menu", timeout=120, what="main menu")
    b.wait_frames(3)
    ctx.check(not b.find_windows(WINDOW), "a build that is not from the releases page is not offered an update")

    def offer(name: str, releases: list[dict]) -> dict:
        path = ctx.out / f"{name}.json"
        path.write_text(json.dumps(releases), encoding="utf-8")
        result = b.update_offer(path, VERSION, OWN_BUILD, OWN_TIME)
        b.wait_frames(3)
        return result

    def widgets() -> dict:
        return {w["index"]: w for w in b.widgets(WINDOW, 0)["widgets"] if "role" not in w}

    def click(name: str) -> None:
        b.click_widget(WINDOW, 0, wid(name))
        b.wait_frames(3)

    # Three builds since the own one, one of them without a list of changes.
    few = [
        release(13, ["Vehicle lists can be filtered by several cargoes at once.", "The used vehicle window shows the discount."]),
        release(12, []),
        release(11, ["The main menu has a Join Last button."]),
        release(10, ["The own build."]),
        release(9, ["Older than the own build."]),
    ]
    few[3]["tag_name"] = OWN_BUILD
    result = offer("few", few)
    ctx.check_eq(result["offered"], True, "a newer build of the same version is offered")
    ctx.check_eq(result["tag"], few[0]["tag_name"], "the newest build is the one that is offered")
    ctx.check_eq(result["package"], f"openttd-{VERSION}-windows-win64.zip", "the package is the one of the own version and platform")
    ctx.check_eq(result["changes"], ["Vehicle lists can be filtered by several cargoes at once.", "The used vehicle window shows the discount.",
                                     "The main menu has a Join Last button."],
                 "the changes of every build since the own one are listed, newest first")
    ctx.check_eq(len(b.find_windows(WINDOW)), 1, "the update window is open in the main menu")

    w = widgets()
    ctx.check_eq(w[wid("WID_UPD_SCROLLBAR")]["scroll"]["count"], 3, "the list has a row for every change")
    ctx.check_eq(w[wid("WID_UPD_SCROLLBAR")]["width"], 0, "a list of three changes has no scrollbar")
    few_height = w[wid("WID_UPD_CHANGES")]["height"]
    ctx.screenshot(b, "update_window")

    click("WID_UPD_NO")
    ctx.check(not b.find_windows(WINDOW), "No closes the window")
    ctx.check_eq(offer("few_again", few)["offered"], True, "after No the same build is offered again")
    click("WID_UPD_NO")

    # Six changes still fit, the seventh brings the scrollbar.
    six = [release(11 + i, [f"Change number {i + 1} of the builds since yours."]) for i in range(MAX_VISIBLE)]
    ctx.check_eq(len(offer("six", six)["changes"]), MAX_VISIBLE, "six builds with a change each are six changes")
    w = widgets()
    ctx.check_eq(w[wid("WID_UPD_SCROLLBAR")]["width"], 0, "a list of six changes has no scrollbar")
    six_height = w[wid("WID_UPD_CHANGES")]["height"]
    ctx.check(six_height > few_height, f"the list grows with the number of changes ({few_height}px for 3, {six_height}px for 6)")
    click("WID_UPD_NO")

    many = [release(11 + i, [f"Change number {i + 1} of the builds since yours."]) for i in range(9)]
    result = offer("many", many)
    ctx.check_eq(result["changes"][0], "Change number 9 of the builds since yours.", "the newest change is at the top")
    w = widgets()
    scroll = w[wid("WID_UPD_SCROLLBAR")]
    ctx.check(scroll["width"] > 0, f"a list of nine changes has a scrollbar ({scroll['width']}px wide)")
    ctx.check_eq((scroll["scroll"]["count"], scroll["scroll"]["capacity"]), (9, MAX_VISIBLE), "the scrollbar scrolls nine changes, six at a time")
    ctx.check_eq(w[wid("WID_UPD_CHANGES")]["height"], six_height, "the list stays six changes high")
    ctx.screenshot(b, "update_window_scrollbar")

    changes = w[wid("WID_UPD_CHANGES")]
    b.wheel(changes["x"] + changes["width"] // 2, changes["y"] + changes["height"] // 2, 5)
    b.wait_frames(3)
    ctx.check_eq(widgets()[wid("WID_UPD_SCROLLBAR")]["scroll"]["position"], 3, "the mouse wheel scrolls the list to its end")
    ctx.screenshot(b, "update_window_scrolled")

    # Skipping holds for this build, also after a restart, and ends with the next build.
    click("WID_UPD_SKIP")
    ctx.check(not b.find_windows(WINDOW), "Skip this build closes the window")
    ctx.check_eq(offer("many_again", many)["offered"], False, "a skipped build is not offered again")
    ctx.check(not b.find_windows(WINDOW), "no window for a skipped build")
    private = (inst.dir / "private.cfg").read_text(encoding="utf-8")
    ctx.check(f"update_skip_build = {many[-1]['tag_name']}" in private, "the skipped build is written to private.cfg at once")

    even_newer = [release(25, ["One more change."])] + many
    result = offer("even_newer", even_newer)
    ctx.check_eq((result["offered"], result.get("tag")), (True, even_newer[0]["tag_name"]), "a build newer than the skipped one is offered")
    ctx.check_eq(len(result["changes"]), 10, "with the changes of the skipped builds")
    click("WID_UPD_NO")

    # Another version is not an update.
    other_version = [release(26, ["A new version."], version="sjgrpp-0.74.0"), release(10, ["The own build."])]
    ctx.check_eq(offer("other_version", other_version)["offered"], False, "a build of a newer version is not offered")
    ctx.check(not b.find_windows(WINDOW), "no window for a newer version")

    mixed = [release(26, ["A new version."], version="sjgrpp-0.74.0"), release(27, ["Last build of the own version."])]
    result = offer("mixed", mixed)
    ctx.check_eq((result["offered"], result.get("tag"), result.get("changes")), (True, mixed[1]["tag_name"], ["Last build of the own version."]),
                 "next to a newer version, the newest build of the own version is offered with its own changes only")
    click("WID_UPD_NO")

    ctx.check_eq(offer("garbage", {"message": "API rate limit exceeded"})["offered"], False, "an answer that is no list of releases offers nothing")

    # The skipped build is still skipped when the game is started again.
    inst.stop()
    inst.start(prepare=False)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "menu", timeout=120, what="main menu after the restart")
    b.wait_frames(3)
    ctx.check_eq(offer("after_restart", many)["offered"], False, "the skipped build is still skipped after a restart")
    ctx.check_eq(offer("after_restart_newer", even_newer)["offered"], True, "and the newer one is still offered")
