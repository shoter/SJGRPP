# Debug harness

Tooling for automated testing and debugging: run the game without a window while still rendering the GUI,
drive and inspect it over a localhost socket, orchestrate multiplayer setups, run scenario tests and collect
crash/desync diagnostics.

## Pieces

| Piece | Where | What |
|---|---|---|
| Headless video driver | `src/video/headless_v.*` | `-v headless` – full GUI rendered into an in-memory frame buffer, no OS window. `-v headless:lockstep` starts in lockstep mode. |
| Debug bridge | `src/debug_bridge.*` | Line-based TCP server on `127.0.0.1`, enabled by env `OTTD_DEBUG_BRIDGE=<port>` or console `debug_bridge <port>`. Works with any video driver (headless, dedicated, normal window). |
| Object reflection | `src/debug_bridge_reflect.cpp` | Read any *saved* field of vehicles, companies, towns, stations, industries and the date/tick globals by name, using the savegame descriptor tables. |
| Python client | `utils/debug_harness/ottd.py` | `Bridge` (client) and `Instance` (isolated game process). |
| CLI | `utils/debug_harness/ottdctl.py` | One-shot or REPL access to a bridge. |
| Multiplayer | `utils/debug_harness/mp.py` | Dedicated server + N headless clients; `up`/`status`/`health`/`down`. |
| Scenarios | `utils/debug_harness/scenario.py`, `scenarios/` | Scripted tests with checks, screenshots, auto-collection on failure. |
| Collector | `utils/debug_harness/collect.py` | Bundle logs, crash logs/dumps/saves, desync logs, bridge log, final screenshot. |
| Build helper | `utils/debug_harness/build.cmd` | MSVC + Ninja build into `build/` (set `VCPKG_INSTALLED` to reuse an existing vcpkg tree). |

Automation mode (`OTTD_DEBUG_BRIDGE` or `OTTD_AUTOMATION` set) suppresses the Windows error message box and the
crash dialog, so crashes write their crash log/dump/save/screenshot and exit instead of waiting for a click.

## Quick start

```
utils\debug_harness\build.cmd
python utils/debug_harness/scenario.py utils/debug_harness/scenarios/solo_smoke.py utils/debug_harness/scenarios/mp_join.py
```

Manual session:

```
python utils/debug_harness/mp.py up --clients 2 --session mp      # dedicated server + 2 headless clients
python utils/debug_harness/ottdctl.py --session mp client1 screenshot c1.png
python utils/debug_harness/ottdctl.py --session mp server console clients
python utils/debug_harness/mp.py health --session mp
python utils/debug_harness/collect.py --session mp
python utils/debug_harness/mp.py down --session mp
```

Single instance from Python:

```python
from ottd import Instance
with Instance("solo", mode="headless", lockstep=True) as inst:
    inst.start("-g", "-G", "1")                     # new game, seed 1
    b = inst.bridge
    b.wait_until(lambda b: b.info()["game_mode"] == "normal")
    b.step(100)                                     # exactly 100 ticks
    print(b.obj("vehicle", 12, "cur_speed", "tile"))
    b.screenshot("frame.png")
```

Instances live in `build/harness_runs/<name>/` (override with `OTTD_RUN_ROOT`): that directory is the
instance's personal dir (config, saves, autosave, screenshots, crash files, `stdout.log`, `stderr.log`,
`command_line.txt`). Content folders (`content_download`, `baseset`, `newgrf`, `ai`, `game`) are junctions to
`~/Documents/OpenTTD` (override with `OTTD_CONTENT_DIR`), so base sets and NewGRFs are found.

## Bridge protocol

One request per line, `command arg1 "arg 2" ...`; one JSON response line: `{"ok":true,"result":...}` or
`{"ok":false,"error":"..."}`. Commands (`help` lists them):

- `info` – game mode, date, tick counters, pause state, network role, client id, company, screen size, lockstep state.
- `console <line>` – run a console command and return its output lines. All existing console tooling is
  reachable this way (`dump_vehicle`, `dump_tile`, `dump_info`, `setting`, `save`, `load`, `pause`, `join`, ...).
  Note that `load` takes a savegame name from the instance's `save` directory (not a path) and only queues the load;
  use `Bridge.save_game(name)` / `Bridge.load_game(name)` in Python, which wait until the savegame is really loaded.
- `log [since] [max]`, `wait_log <substring> [timeout_ms] [since]` – ring buffer (10000 lines) of console and
  `Debug()` output with sequence numbers.
- `get <name>...`, `watches` – watch expressions (see below) and probe values.
- `probes [prefix]`, `probe_clear` – values recorded with `DebugBridge::Probe()`.
- `obj_types`, `objs <type> [all]`, `obj <type> <id> [field...]`, `obj_schema <type> <id>` – reflection.
  Types: `vehicle`, `company`, `town`, `station`, `industry`, `globals`. Sub-structures are listed by name
  only (`"<structlist>"`); fields that are not saved (caches) are not available – use watches/probes for those.
- `screenshot [path] [screen|viewport|world|minimap]` – `screen` is the raw frame buffer (needs a GUI driver).
  Taken after the next redraw, without the in-game "screenshot saved" message.
- `windows`, `widgets <class> <number>`, `close_window <class> <number>` – window list (with source file:line of
  the window definition), widget rectangles/strings/state; frame widgets without an ID come with a `role`
  (`closebox`, `caption`, ...). The Python client maps class/type numbers to enum names.
- `move`, `click <x> <y> [right] [ctrl] [shift]`, `click_widget <class> <number> <widget> [...]`,
  `drag x1 y1 x2 y2 [steps]`, `wheel x y delta`, `key <name|char> [ctrl] [shift] [alt]`, `text <string>`.
- `tile_screen <tx> <ty>`, `screen_tile <x> <y>` – map/screen coordinate conversion via the main viewport.
- `resize <w> <h>`.
- `lockstep on|off`, `step <n>` (lockstep only; replies after the ticks ran and were drawn),
  `wait_ticks <n> [timeout_ms]`, `wait_frames <n>`.
- `quit`, `crash yes-really [segv]` (to test crash tooling).
- `rail_capture <x> <y> <w> <h>` � what the copy tool of the rail toolbar takes from an area for the local company:
  size, pieces (`items`) and the text form of the blueprint. `rail_clipboard [text]` � the text that export and
  import of the blueprint library use as the clipboard of the system (under automation the real clipboard is not
  touched); without text it is read. `rail_blueprints_reload` � read the file with the blueprints again. Watches:
  `rail_blueprint.paste` (state and counters of the paste queue), `rail_blueprint.clipboard`,
  `rail_blueprint.library`, `rail_blueprint.presets`, `rail_blueprint.game_key` and `rail_blueprint.message`;
  `utils/debug_harness/rail_blueprint.py` has helpers for all of them.
- `old_cargo_filter_packet <0|1>` – send and expect the cargo filter of vehicle lists in commands as the single byte of
  older builds, which is what builds with the version name `sjgrpp-0.73.5` do. Set it on the server and every client.
- `old_used_vehicle_packet <0|1>` � send and expect the purchase of a used vehicle without the refit and the schedule,
  as older builds do, which is what builds with the version name `sjgrpp-0.73.5` do. Set it on the server and every
  client. `used_market.buy(..., old_packet=True)` sends that packet.
- `old_inflation_save <0|1>` - save games, and send the map to joining clients, without the baseline of the average
  inflation, as builds from before the average was shown do (`b.old_inflation_save()`).
- `slow_catch_up <ms>` - the next join of a server takes this much longer to simulate the frames missed while loading the
  map, as on a slow computer; the server gets that much further ahead of the client (`b.slow_catch_up(ms)`).
- `update_offer <file> <version> <build> <build_time> <platform>` – do what the game does with the list of releases
  it downloads when the main menu opens (GitHub API JSON, here read from `<file>`), as if it were the given build:
  open the update window for the newest build of `<version>`, unless that build is skipped. Returns
  `{"offered": false}` or `{"offered": true, "tag", "package", "changes": [...]}`.
- `updater_args <arguments>` – one argument with the text to add to the command line of the updater program, which
  the game starts when "Yes" is clicked in the update window; a test gives it `--quiet --base-url <its server>`.
- `fail_saves <count>` – the next `<count>` savegame files fail to write and close as on a full disk ("no space left"),
  to test that a failed save is reported and the game carries on; `0` stops it.

Commands run on the game thread from `InputLoop()`, i.e. at the same point GUI input is processed, so they
are safe to use with game state; in multiplayer, commands issued from a client go through the normal command
queue exactly like GUI actions.

## Lockstep vs real time

The headless driver runs in real time by default. In lockstep (`-v headless:lockstep` or `lockstep on`) a
running game only advances when asked (`step <n>`), which makes single player tests deterministic. Mode
switches, world generation and the intro game keep ticking. Lockstep is not available in network games; use
`wait_ticks` and `wait_log` there.

## Exposing values from game code

```cpp
#include "debug_bridge.h"

/* At namespace scope in any .cpp: evaluated on every "get"/"watches". */
DEBUG_BRIDGE_WATCH("pf.cache_size", _pf_cache.size());

/* Anywhere (any thread): latest value + hit count + tick; a single branch when the bridge is off. */
DebugBridge::Probe("yapf.last_cost", cost);
```

## Notes

- `-x` is passed so harness runs never write the config back; every start regenerates `openttd.cfg` and
  `private.cfg` in the instance dir.
- Desync investigation: start the cluster with `--debug desync=2` (writes `commands-out.log` in the instance
  dirs), `mp.py health` reports desync/disconnect lines, and `collect.py` bundles everything including
  `dump_desync_msgs` output from still-running instances.

## Game commands from Python

`docmd [test] [as <company>] <command> <tile> <field>...` issues any game command whose payload is a simple tuple
(`cmds [filter]` lists commands and their field types) as the local company, through the same network-safe path as the
GUI; it replies once the command was executed (in multiplayer after the server round trip) with success, cost, error,
result data (e.g. the new vehicle id) and the station on the command tile. `test` only runs the command's test.
`as <company>` is server-only (e.g. `MoneyCheatAdmin` to give a company money). `docmd_hex` takes a raw serialised
payload, `order <vehicle> station|waypoint|depot <dest> [options]` appends orders. `engines [type]` and
`tiles [x y w h]` provide what route planning needs. `utils/debug_harness/transport.py` builds road, rail, air and
ship routes with these (A* over the tile dump, every piece test-run before building).

## Full test

`python utils/debug_harness/full_test.py --profile quick|normal|max-28|sharing [--clients N]`: dedicated server + N headless
clients, each building all transport types, then the game runs (quick: 3 game months, normal: 2 years, max-28: 28
companies on 1024x1024 for 2 years, each adding a route every month; sharing: 1 year with infrastructure sharing for
every transport type and inflation, every client runs a bus on the next client's road route and client1's train runs on
client2's rail route, the server doubles the price inflation halfway; at each state comparison the fees must equal
setting x inflation on every instance and fees paid must equal fees received). The server tops up company money monthly.
Checks: crashes/desyncs/disconnects, paused server/client state comparison, game speed and tick times (`fps`),
memory, command latency, join times, vehicles moving and earning, rejoin/spectator/save churn, a save the disk refuses
(reported by a client and the server, both play on), save reload. A rejoining client that is not in the game after
90 seconds is a warning (`join_stalled_<client>.png` and `_stderr.log` in the results show what it was doing) and is
started once more; only a second stall fails the run. Results in
`build/harness_runs/full/<run>/` (summary.txt, report.json, perf.csv); `--save-baseline` / `--baseline` compare
performance between runs. `--setting NAME=VALUE` (repeatable) changes a game setting on the server before the clients
join, e.g. `--setting debug.chicken_bits=512` to check every realistic braking lookahead cutoff against all items (a
mismatch logs "cutoff mismatch" and asserts).
Exit code 1 on any failed check.

## CI (GitHub Actions)

`.github/workflows/game-tests.yml` builds the game once on Linux, then runs each test as a separate parallel job:
pull requests to `main` and pushes to `main` run `scenarios` (all `scenarios/*.py`), `quick`, `normal`, `max-28` and
`sharing`; "Run workflow" accepts any comma-separated subset. Runs on `main` are never cancelled by newer pushes. Full tests run with `--perf-report-only`: performance is
reported but only correctness (crashes, desyncs, state/cache mismatches, gameplay) fails a job. Each test job writes its
own summary; the `Report` job combines all results with `utils/debug_harness/ci_report.py` into the run summary and a
PR comment (updated in place). Artifacts `game-test-<name>` hold report.json, perf.csv, events.log, screenshots and the
crash/desync bundle (`collected/`) of a failed test. The harness unit tests (`utils/debug_harness/tests/`), the C++ unit
tests and the AI/GS regression tests run in the build job; their results (artifact `pr-tests-unit`) only feed the PR
tests report, `CI - Build` is what gates on the C++ and regression tests.

### PR tests report

`.github/workflows/pr-tests.yml` keeps one PR comment, *Tests in this PR*, listing what the PR adds, changes, renames
and removes: Catch2 test cases and sections (`src/tests/`), harness scenarios with each `ctx.check()` message, full
test profiles (`PROFILES`) and `self.check()` names in `full_test.py`, harness unit tests and AI/GS regression tests
(`regression/`), with totals per category and a link to each test. It runs on every PR push and posts the list at once
(results pending); when `Game tests` finished it calls the same workflow, which fills in each new and changed test's
result: ctest JUnit for C++ and regression tests, `scenario.py`'s `result.json` for scenarios and their checks (check
messages are matched with their f-string placeholders as wildcards), `full_test.py`'s `report.json` per profile for full
test checks. When the PR changes game code under `src/` but no game test (anything but harness unit tests), the report
shows a warning; it never fails a check. Locally: `python utils/debug_harness/pr_tests.py report --base origin/main`
(`--results <downloaded artifacts>` adds results, see `--help`).

### Performance history

`.github/workflows/perf-history.yml` runs after every `Game tests` run of a push to `main`: it downloads that run's
results and records each full test's perf summary (and whether it passed) for the commit in `history.json` on the
`perf-history` orphan branch, then regenerates that branch's `README.md` (tables of recent runs) and `charts/*.svg`
(trends of game loop avg/p95, server memory and command round trip per profile). The main `README.md` embeds two of
the charts, so they update without commits to `main`.

On pull requests the `Report` job compares the PR's full tests with the `main` run of the PR's base commit (else the
latest recorded run) and posts a second PR comment, *Full test performance vs main*: every metric with its change,
flagged 🔴/🟢 only when it is larger than 5%, a per-metric floor and twice the standard deviation of the last 10 `main`
runs, plus Mermaid trend charts of the last 20 `main` runs with the PR as the last point. Locally:
`python utils/debug_harness/perf_history.py compare <results dir> --history history.json` (see `--help`).

Run the same locally on Linux: build `openttd`, put a base set into `$OTTD_CONTENT_DIR/baseset`, then
`python3 utils/debug_harness/full_test.py --profile quick --perf-report-only`.
