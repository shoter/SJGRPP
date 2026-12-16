"""A save the disk refuses (every write and the close fail, as on a full disk) is reported and the game carries on."""

from pathlib import Path


def temp_files(save_dir: Path) -> list[str]:
    """Temporary savegame files: a save is written as <name>.sav.tmp-<random> and renamed once it is complete."""
    return sorted(p.name for p in save_dir.iterdir() if ".tmp-" in p.name)


def wait_for_save(b, path: Path) -> None:
    """Saving runs on its own thread; wait for the file, then let the game loop finish the save."""
    b.wait_until(lambda _: path.exists(), timeout=120, what=f"{path.name} to be written")
    b.step(2)


def error_windows(b) -> list[dict]:
    return b.find_windows("ErrorMessage")


def close_error_windows(b) -> None:
    for w in error_windows(b):
        b.close_window("ErrorMessage", w["number"])
    b.wait_frames(2)


def run(ctx):
    inst = ctx.solo(args=["-g", "-G", "4242"], lockstep=True)
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal", timeout=120, what="game start")
    b.step(10)
    save_dir = inst.dir / "save"
    kept = save_dir / "kept.sav"

    b.console("save kept")
    wait_for_save(b, kept)
    kept_bytes = kept.read_bytes()
    ctx.check(len(kept_bytes) > 1000, f"a normal save is written ({len(kept_bytes)} bytes)")
    ctx.check_eq(temp_files(save_dir), [], "a normal save leaves no temporary file")
    ctx.check_eq(len(error_windows(b)), 0, "a normal save shows no error")

    # Saving on the save thread, over an existing savegame: the way the game crashed for a player.
    b.fail_saves(1)
    seq = b.last_log_seq()
    b.console("save kept")
    line = b.wait_log("File not writeable", timeout_ms=60000, since=seq)["text"]
    ctx.check("Game save failed" in line, f"the failed save is logged as a failed save ({line!r})")
    ctx.check("No space left on device" in line, "the log line gives the reason the disk refused the write")
    b.step(5)
    ctx.check(inst.alive(), "the game survives a save that fails on the save thread")
    ctx.check_eq(len(error_windows(b)), 1, "the failed save shows an error window")
    ctx.screenshot(b, "save_failed")
    ctx.check(kept.read_bytes() == kept_bytes, "the existing savegame is left as it was")
    ctx.check_eq(temp_files(save_dir), [], "the failed save leaves no temporary file")
    close_error_windows(b)

    tick = b.info()["tick_counter"]
    b.step(50)
    ctx.check_eq(b.info()["tick_counter"] - tick, 50, "the game runs on after the failed save")

    after = save_dir / "after.sav"
    b.console("save after")
    wait_for_save(b, after)
    ctx.check(after.stat().st_size > 1000, "the next save works")
    ctx.check_eq(len(error_windows(b)), 0, "the next save shows no error")

    # Saving without the save thread reports the failure to its caller as well.
    b.console("setting threaded_saves 0")
    b.fail_saves(1)
    out = b.console("save refused")
    ctx.check(any("Saving map failed" in l for l in out), f"a failed save on the game thread is reported to the console ({out})")
    b.step(5)
    ctx.check(inst.alive(), "the game survives a save that fails on the game thread")
    ctx.check_eq(len(error_windows(b)), 1, "the failed save on the game thread shows an error window")
    ctx.check(not (save_dir / "refused.sav").exists(), "a failed save creates no savegame")
    ctx.check_eq(temp_files(save_dir), [], "the failed save on the game thread leaves no temporary file")
    close_error_windows(b)

    out = b.console("save direct")
    ctx.check(any("successfully saved" in l for l in out) and (save_dir / "direct.sav").exists(),
              "the next save on the game thread works")
    b.console("setting threaded_saves 1")

    # Two saves in a row fail, each with its own error; nothing stays switched on afterwards.
    b.fail_saves(2)
    for attempt in (1, 2):
        seq = b.last_log_seq()
        b.console("save twice")
        b.wait_log("File not writeable", timeout_ms=60000, since=seq)
        b.step(5)
        ctx.check(inst.alive() and len(error_windows(b)) == 1, f"failed save {attempt} of 2 in a row is reported")
        close_error_windows(b)
    twice = save_dir / "twice.sav"
    ctx.check(not twice.exists(), "two failed saves create no savegame")
    b.console("save twice")
    wait_for_save(b, twice)
    ctx.check(twice.stat().st_size > 1000, "saving works again after the failures")

    b.load_game("after")
    ctx.check_eq(b.info()["game_mode"], "normal", "the savegame made after the failed save loads")
