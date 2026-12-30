# Native UI test scenarios

Runs the `es-de-ui-test` build of the frontend headless, drives it with injected SDL input, and
asserts the rendered scene and the persisted data. The check phase runs `es-ui-tests-baseline`,
twelve legacy shards `es-ui-tests-1` through `es-ui-tests-12`, and four codec shards
`es-codec-ui-tests-1` through `es-codec-ui-tests-4` through CTest.

## How it runs

The frontend executes normally, with `ES_DE_UI_TEST_SCRIPT` pointing at a scenario file. A small
driver compiled into the binary then:

- pushes SDL keyboard, text and controller events into the normal event queue, so
  `InputManager::parseEvent` handles them exactly as it handles a physical device;
- reads the scene from the GUI component tree after each rendered frame;
- captures the frame with `glReadPixels` for hashes;
- fails the scenario, prints the reason and quits.

Without `ES_DE_UI_TEST_SCRIPT` the driver does nothing. The scenario language has no shell or
network primitive; it can inject input, inspect the scene, read the confined harness completion
log, create a confined release marker under `fake-configurator` and quit.

The runner (`run_ui_tests.py`) stages a fresh `HOME` and `ESDE_APPDATA_DIR` from a fixture for
every run, starts the binary with the SDL `offscreen` video driver on Mesa `llvmpipe`, checks the
scenario result and the persisted gamelist, and defaults to one run. When a scenario declares
`runs` greater than one (the eight determinism sentinels below), every run is compared with run 1
for scene text, persisted values, files, databases, snapshots, requests, Wi-Fi state, settings,
logs and supervised state. Independent scenarios run on bounded workers (`--jobs N`, default
`max(1, cpu_count // 2)` -> four on the eight-vCPU builder): the chooser baseline producer runs
first and its cached scene baseline is consumed by the other workers. For parallel CTest runs,
set `LP_NUM_THREADS=2` and round half the available CPU count up for the job limit (`-j 4` on
eight cores). This keeps the software rasterizer threads within the CPU budget on the eight-core
builder. Every `wifi-*` scenario starts its own mock
`nitropied.sock` under its run directory, so the Wi-Fi scenarios do not share a bus name. Each
`PASS` line and `results.json` carries the scenario's `elapsedSeconds`.

## Running

Inside the es-de build directory:

```sh
ctest -R '^es-(ui-tests-baseline|ui-tests-[0-9]+|codec-ui-tests-[0-9]+)$' --output-on-failure
```

The `es-ui-tests-baseline` target runs `chooser-boot` once, writes its scene baseline under the
build's `ui-tests/baselines` directory, and the twelve legacy shards require that fixture target.
The package build's check phase runs the suite together with `es-core-tests`, `es-app-tests`,
`es-ui-runner-check`, `es-hygiene-check` and `es-migration-tests`; the per-shard timeouts remain
300 seconds for legacy shards, 240 seconds for codec shards and 120 seconds for the baseline.

The check phase builds `es-de-ui-test`, the same frontend linked with the real
`UiTestDriver`; the shipped `es-de` links a no-op stub and carries no test hook.
To run a single scenario by hand, point the binary at a fixture and a scenario:

```sh
export ES_DE_UI_EGL_VENDOR_DIR=/run/opengl-driver/share/glvnd/egl_vendor.d
export ES_DE_UI_MESA_DRIVERS=/run/opengl-driver/lib/dri
export ES_DE_UI_LIBGLVND_DIR=/run/opengl-driver/lib
python3 es-app/tests/ui/run_ui_tests.py \
  --binary ./es-de-ui-test \
  --fixtures es-app/tests/ui/fixtures \
  --scenarios es-app/tests/ui/scenarios \
  --work-dir /tmp/es-ui-tests \
  --scenario favourite
```

For a codec scenario such as `gif-replacement`, use `--binary ./es-de-codec-ui-test`.
This executable is available with `BUILD_TESTS=ON` and is kept out of the installation.
The runner supplies the fixed frame step and capture rectangle independently. Scenario
metadata selects the codec suite with `"group": "codec"`.

The runner fails, and does not skip, when no EGL vendor file or no software Mesa driver is found.

## Scenario language

One step per line, `#` starts a comment. Arguments that contain spaces are quoted; `\"` and `\\`
are the only escapes.

| Step | Meaning |
| --- | --- |
| `wait-frames N` | Wait `N` rendered frames. |
| `wait-view system-view\|gamelist N` | Wait up to `N` frames for that view. |
| `wait-text "TEXT" N` | Wait up to `N` frames until the scene shows `TEXT`. |
| `wait-file "PATH" "TEXT" N` | Wait up to `N` frames for `TEXT` in the confined harness completion log. |
| `release "NAME"` | Create exclusive `fake-configurator/release-NAME` marker directory; safe name characters only. |
| `assert-text "TEXT"` | Fail unless the scene shows `TEXT`. |
| `assert-absent "TEXT"` | Fail if the scene shows `TEXT`. |
| `assert-cursor "NAME"` | Fail unless the active gamelist cursor is the named entry. |
| `assert-gui-stack N` | Fail unless the Window GUI stack has exactly `N` entries. |
| `capture NAME` | Print the frame hashes and the scene text under `NAME`. |
| `key NAME down\|up` | Push an SDL keyboard event. |
| `controller NAME down\|up` | Push an SDL controller event from an attached virtual controller. |
| `text "TEXT"` | Push an SDL text input event. |
| `passcode-verify` | Open the real `GuiPasscodePrompt` in verify mode against the scenario's `passcode.hash`. |
| `passcode-verify-nocancel` | The same, with cancellation disabled. |
| `passcode-set DIGITS` | Open the real prompt in set+confirm mode. |
| `passcode-set-nocancel DIGITS` | The same, with cancellation disabled. |
| `expect-exit` | Declare the application exits on its own; the runner accepts a clean exit. |
| `quit` | Quit through an SDL quit event. |

`wait-file` only reads `fake-configurator/invocations.log`, a regular file confined to the
private run directory, with a 64 KiB read cap. `release` creates an exclusive empty marker directory confined to the staged
`fake-configurator` path; an existing destination fails without opening it. Keyboard names are `escape`, `return`, `backspace`,
`insert`, `delete`, `up`, `down`, `left`, `right`, `pageup`, `pagedown`, `home`, `end`, or any SDL
key name. Controller names are `a`, `b`, `x`, `y`, `start`, `back`, `up`, `down`, `left`, `right`,
`leftshoulder`, `rightshoulder`, `lefttrigger` and `righttrigger` (the triggers are axis events).
`passcode-set DIGITS` types `DIGITS` as the passcode the runner expects to verify.

Frame budgets are bounded (1 to 100000). The parser rejects unknown verbs, missing arguments, bad
frame budgets, escaping paths in `wait-file`, an unterminated quote and an empty script; the
parser unit tests are in `es-app/tests/UiTestScriptTests.cpp`.

The passcode verbs exist because the production flows that open the prompt land in later slices.
They push the real modal, so every digit, delete, cancel and submit step travels the same input
path a user's controller or keyboard uses. The prompt's outcome is exposed as scene text
(`passcode-mode=…`, `passcode-result=verified|cancelled|saved`). A verify scenario supplies the
stored hash through its `passcode.hash` expectation, which the runner validates as the exact
`pbkdf2_sha256$100000$<16-byte salt>$<32-byte key>` form.

## Scene assertions

`capture` prints every non-empty `GuiComponent::getValue()` of the visible component tree with its
logical position and size:

```text
[ui-test] capture menu-open text [674,376 687x90] MAIN MENU
```

`assert-text` and `assert-absent` match a substring of those lines, so a scenario asserts the
exact strings the application rendered, not pixels and not OCR. Scenario fixtures assert named,
non-empty data with exact values.

Positions are logical component positions and do not include the theme scaling transform, so use
them for context, not for pixel math. Use the frame hashes for a pixel-level statement and only on
scenes that do not animate.

## Fixtures

A fixture owns one scenario and is staged into the run directory:

```text
fixtures/<scenario>/
  custom_systems/es_systems.xml
  gamelists/<system>/gamelist.xml
  roms/<system>/*.sfc
  settings/es_settings.xml
```

The fixture sets `SaveGamelistsMode` to `on exit` so the persisted result is asserted after a real
quit. The runner copies with `copyfile` and makes the gamelist writable, because the source fixture files
are read-only.

`scenarios/<scenario>.json` declares the number of runs and the persisted values to check. The
default is one run; `runs` must be a positive integer and is rejected otherwise:

```json
{
  "persisted": {
    "./F-Zero (USA).sfc": {"name": "F-Zero", "favorite": "false"},
    "./Super Mario World (USA).sfc": {"name": "Super Mario World", "favorite": "true"}
  },
  "shutdownCommand": "none"
}
```

Only eight determinism sentinels declare `"runs": 2`: `chooser-boot`, `favourite`, `profilesave`,
`profilelaunch`, `preset-picker-list`, `wifi-connect-forget`, `supervised-switch-roundtrip` and
`gif-replacement`. Every other scenario uses the one-run default.

A run fails if the process does not exit 0, does not print `[ui-test] PASS`, prints
`[ui-test] FAIL`, writes a different gamelist than declared, or when a scenario runs more than
once, if any later run differs from run 1 in scene text or any persisted state or file.

### Masking a value that cannot be deterministic

A few persisted values come from the clock rather than from input, for example `lastplayed`,
which the game-end path stamps with the wall clock. A declared file may carry a `mask` list: each
entry is a `pattern` (a regular expression) and a `replace` (the token that stands in for every
match). The rules are applied to the actual file and to the golden, and the masked text is what
the runner compares across the runs when a scenario declares more than one, so all runs must
agree after masking.

```json
{
  "files": [
    {
      "path": "appdata/profile-state/snes.json",
      "golden": "state-after-launch.json",
      "mask": [
        {
          "pattern": "\"lastplayed\": \"[0-9]{8}T[0-9]{6}\"",
          "replace": "\"lastplayed\": \"<TS>\""
        }
      ]
    }
  ]
}
```

A mask is bounded to the file that declares it. Its pattern may not be longer than 200
characters and may not be able to match the empty string; it must match at least once in both the
actual file and the golden; and it must not match again after the replacement. Any of those
failures stops the run with the reason, so a mask cannot quietly become a no-op. Masking is only
for values that cannot be produced deterministically; every other file stays a byte-for-byte
comparison.

## Profile scenarios

`fixtures/profiled/` is the profile-mode fixture: a three-avatar manifest with its images, a
catalog whose entries point into the run directory, and JSON metadata/state files that are the
seed input. The runner substitutes the run directory for `@RUN@` in `catalog.json.in`, exports
`NITROPIE_PROFILE_CATALOG` and `NITROPIE_PROFILE_ID`, and transcodes the JSON into the profile's
`profile.db`; `profile.json` and `profile-state/*.json` are never staged. A `database` expectation
dumps the database and compares it to its golden, and `unchanged: true` also pins the file bytes
and forbids a `-wal`/`-shm` side file. `fixtures/noprofile/` runs without those variables and
asserts that the `PROFILE` entry is absent.

A fixture may also ship `profile-state/<system>.json`; the runner seeds its rows into the profile
database, and the declared goldens prove what the overlay does: a stored favourite sorts first and
appears in the counters, a stored hidden game is absent, and a shared gamelist whose stale
personal tags or preference elements disagree with the database changes nothing on screen.

When the database cannot be resolved (a corrupt or newer schema), the frontend shows the reason
before it offers the library and holds off the start view. `profileunresolved` seeds
`PRAGMA user_version = 3`, so its only button quits and the scenario uses `expect-exit` and pins
the database bytes. `profileflushfail` seeds write-failure triggers on `play_status` so the flush
fails deterministically; the message box names the failed group and the stored rows stay
unchanged. `noprofile-state-ignored` plants a state file without the profile environment and
asserts that legacy mode ignores it.

A scenario can launch the frontend more than once over the same staged data. The expectations
JSON is the scenario; its scripts are named in `launch`, so `profilerestart-part1.txt` and
`profilerestart-part2.txt` belong to the `profilerestart` scenario:

```json
{
  "launch": ["profilerestart-part1.txt", "profilerestart-part2.txt"],
  "database": [
    { "path": "profile/profile.db", "golden": "dump-profile-restart.json" }
  ]
}
```

`preUpgradeSnapshot` independently opens a retained `profile.db.pre-upgrade` snapshot, checks
its version, tables and query results, and with `stableAcrossLaunches` requires byte and
inode/device identity across the launches in one run. `launchActions` creates or removes
run-relative files around a numbered launch, for example a conflicting snapshot sidecar that is
removed before the recovery launch. A `chooser` block may set `profileSchemaVersion` to seed
older v1 databases; read-only chooser scenarios can then assert `unchanged` and `userVersion`.
`database` entries may carry `afterLaunch` for a check between launches and `userVersion` for a
read-only version assertion.

The profile is renamed through the popup's own key grid, driven by the controller, because the
language has no text-append primitive. The popup opens with the name field focused, so the
first Down selects the first key. The grid is a hardcoded unshifted US layout, and the
scenario paths depend on it:

| Key | Grid cells |
| --- | --- |
| `1` | row 0, column 0 (the selected key after the first Down) |
| `2` | row 0, column 1 |
| `3` | row 0, column 2 |
| SPACE | row 4, columns 2-9 |
| CLEAR | row 4, columns 10-11 |
| OK | row 1, column 12 |

The scenarios reach SPACE with two Right and four Down from `1`, reach CLEAR with one more
Right because SPACE spans columns 2-9, and type `2` after moving to row 0. Up from row 0
leaves the grid for the name field, where A accepts the edit. The scenarios assert the field
text with `assert-text` or `wait-text` before accepting, so a missed key fails on a named text
check with the scene dump instead of in the persisted file. The captures print the popup's
field text, which is how the grid path was established: the key that was focused is the one
whose character appears in the field after A.

## Profile switching and logout

The in-app SWITCH PROFILE menu was removed, together with its reduced kid menu. A profile change
is made from the boot chooser: the chooser writes the supervisor's switch request and the
supervisor restarts the target profile. The QUIT menu carries LOGOUT in a multi-profile session:
it writes the same request with `targetProfileId: "chooser"` and the supervisor returns to the
chooser. The runner's `switch` block still stages the two-profile session environment and checks
the request bytes, so the `profile-logout-*` scenarios use it. They cover the happy path (with
the full QUIT menu), a failed settings flush and the collection-edit blocker.
`supervised-switch-roundtrip` drives the real supervisor through two logouts and proves
profile-state isolation; `supervised-start-failure` logs out before the injected failed start.

## Chooser scenarios

A scenario with a `chooser` block runs the boot chooser instead of a normal library. The block
may name the fixture (`fixture`), the committed profile to highlight (`lastProfile`: `david`,
`dolly` or `broken`; default `david`), an optional `notice` (`kind` plus an optional `profile`)
and `extraProfiles`, a list of display names appended as further catalog entries with generated
canonical ids. `chooser-rows` uses three extras for a six-entry, rows-of-four catalog without a
second fixture. The runner stages the chooser contract, not a library:

```text
R/                          session root
  chooser-home/             HOME, empty
  last-profile.json         strict nitropie.profile-last v1
  session-notice.json       only when the block declares a notice
  switch-request.json       written by the frontend, checked by the runner
P/                          the three catalog profiles
  david|dolly|broken/profile.json
  david|dolly|broken/home/... (home, appdata, saves and the four XDG paths)
  avatars/avatars.json plus a generated 1x1 PNG for every manifest entry
  catalog.json              catalog.json.in with @RUN@ substituted
```

`fixtures/chooser-boot/` supplies the metadata files, the avatar manifest and the catalog
template; the tiny PNGs are generated in the runner so the fixture carries no binary assets.
The environment matches the supervisor's chooser child: `NITROPIE_SESSION_MODE=chooser`, a fresh
128-bit `NITROPIE_SESSION_NONCE` per run, `NITROPIE_SESSION_ROOT`, `NITROPIE_SWITCH_REQUEST`,
`NITROPIE_PROFILE_CATALOG` and `NITROPIE_SESSION_NOTICE` only when a notice is staged;
`ESDE_APPDATA_DIR`, `NITROPIE_PROFILE_ID` and the four profile XDG home variables are removed.

The runner owns the write end of the readiness pipe and passes it as `NITROPIE_READY_FD`; after
each launch it asserts that the pipe carried exactly `READY <nonce> chooser\n` and nothing else.
The chooser draws its focus graphically, so the UI test driver adds one scene line,
`chooser focus=<index> entries=<name>|<name>|...`, read from the chooser controller and rendered
nowhere. `chooser-boot` drives the keyboard path through the default mapping. No `es_input.xml`
is staged: ES-DE applies its default keyboard mapping, and when no `es_input.xml` exists it also
applies its default SDL controller mapping, so controller navigation needs no mapping seed and
the controller scenarios exercise the same default path as the appliance.

`exitStatus` replaces the default 0 status comparison; a chooser selection exits 42 and uses
`expect-exit` in its script. `request` checks the switch request: `{"expect": "absent"}` requires
no file, while `{"expect": "bytes", "golden": "..."}` compares the whole file after substituting
only the random `requestId` (32 hex) and the run's `sessionNonce` with the placeholders
`<requestId>` and `<nonce>`, so multiple runs stay comparable. The runner also asserts that the
chooser left no gamelist, collection or input file under its HOME.

Every chooser run is checked by default against a path/type/mode/size/sha256 manifest of the
staged `P` tree and the committed session files (`last-profile.json`, and the notice when
staged): they must be identical before and after the launches, so the chooser never writes
profile state. Set `"unchanged": false` to opt out. Captures are compared by frame hash across
runs for chooser scenarios when more than one run is requested, and `sameFrames` (a list of `[before, after]` capture names)
proves one launch did not change the screen.

`logAbsent` lists substrings that must not occur in the frontend's `logs/es_log.txt`;
`logPresent` lists substrings that must occur. `chooser-no-systems` asserts the absence of
`Populating game systems`, `Parsing gamelist file` and `Checking for available themes`, and
`favourite` carries the same three in `logPresent` as the positive control, proving the strings
are real lines of a normal run. The chooser scenarios are `chooser-boot` (keyboard-only boot,
focus from last-profile), `chooser-navigate` (single-row clamping and inert vertical moves),
`chooser-rows` (six entries, rows of four, column clamping), `chooser-select` (accept, exit 42,
whole request bytes, a second accept after a move must not rewrite it), `chooser-no-escape`
(back/start/X/Y/Back and idle frames leave the screen unchanged) and
`chooser-unresolved-selectable` (the placeholder entry is selectable). The controller-path
scenarios use the same fixture and the UI driver's virtual controller with ES-DE's default
mapping: `chooser-controller-navigate` (D-pad clamping), `chooser-controller-select` (A, exit
42, whole request bytes, a second A after a D-pad move must not rewrite it) and
`chooser-controller-no-escape` (B, Start, Back/Select, X, Y and both shoulders are inert and the
screen is unchanged after 300 idle frames). Their `logPresent` check requires
`Added controller with default configuration`, proving the path under test. These scenarios
stage a minimal `es_settings.xml` with `InputDeviceNotifications=false` so the device-added
popup cannot perturb the scene; no `es_input.xml` is staged, and the runner asserts it stays
absent.

A `chooser.notice` block stages `R/session-notice.json` with a `kind`, an optional `profileId`
(a fixture slug or a canonical UUIDv4) and an optional `message`; `chooser.invalidNotice` writes
an arbitrary raw file instead. The chooser only reads the notice: the supervisor owns it, and
the `unchanged` manifest proves the chooser neither deletes nor rewrites it. The banner shows a
translated headline per kind (a start failure names the profile, or the placeholder for an
unresolved entry) and the supervisor's message as a smaller line, cleaned of control characters
and capped at 160 characters plus `...`. The notice scenarios are
`chooser-notice-start-failed`, `chooser-notice-start-failed-unresolved`,
`chooser-notice-switch-aborted`, `chooser-notice-switch-interrupted`,
`chooser-notice-last-profile-unknown`, `chooser-notice-session-recovered`,
`chooser-notice-invalid` (no banner, `session notice ignored` in the log) and
`chooser-notice-long-message`.

The chooser always offers the SHUTDOWN SYSTEM and REBOOT SYSTEM buttons below the grid.
`chooser-power-shutdown` and `chooser-power-reboot` cover both actions. A scenario declares the expected
platform command as `shutdownCommand` (`poweroff`, `reboot` or `none`); the UI test driver
records the command instead of running it, so a scenario never shuts the build host down.

`sceneBaseline` compares a capture with a capture of an earlier scenario: every baseline line
must still be present, the extra lines are counted (`addedLines`) and the frame hash must stay
the same or change as declared. The notice scenarios use `chooser-boot` as the baseline, proving
the banner adds only its two lines; `chooser-notice-invalid` has zero added lines and the same
frame. `sceneControlFree` fails when a captured scene line contains a control character.

## Supervised scenarios

A scenario with a `supervised` block runs the compiled `nitropie-session` supervisor, which
starts the real frontend as its children. The supervisor is passed with `--supervisor`; when it
is absent the runner fails the scenario instead of skipping it. The packaged check supplies the
path through `NITROPIE_DAEMON_BIN`, because ctest owns the runner's command line.

The runner stages the production shape: four disjoint roots (`L` library, `P` profiles, `R`
session, `B` backups) with the canonical per-profile layout, the catalog and the
neutral `R/chooser-home`. The supervisor checks the staged layout and catalog at
startup. A generated wrapper is the supervisor's `--exec` and `--chooser-exec`: it picks the
driver script from `NITROPIE_SESSION_MODE` and `NITROPIE_PROFILE_ID` plus a per-id start counter
(`chooser.txt`, `<id>-1.txt`, `<id>-2.txt`, ...), records one JSON ledger line per start (mode,
profile, nonce, pid, HOME, XDG_RUNTIME_DIR, script) and execs the real frontend. The scripts live
in a directory named after the scenario, so `supervised-chooser-second/chooser.txt` belongs to
`supervised-chooser-second.json`.

The `supervised.expect` block declares the supervisor exit status, the exact child lifecycle
event order (`child-started`, `child-ready`, `switch-accepted`), the expected starts and their
scripts, the committed last profile and the final session phase. Every other supervisor event
(notices, ready timeouts and rejections, crashes, stragglers, residue) fails the scenario. The
runner also checks that each start got its own nonce and HOME, that the frontend's
XDG_RUNTIME_DIR passed through unchanged, that the session lock was held while the session ran,
and that the favourite flags in each profile's `profile-state/<system>.json` match the declared
values. The whole `L` and `P` trees are manifested before and after the run: the shared library
must stay byte-identical, and each profile's changed set must match `expect.changedPaths`
exactly, so a write outside its own home is a failure. Mesa's shader cache is disabled for these
runs so the per-profile tree contains only the writes the journey makes.

### Injected faults and repeated supervisor starts

Two failure journeys need a fault the real frontend cannot produce, so the runner injects it in
the generated wrapper and the evidence says so. `faults.startFailure` ends a named start before
the frontend exists (`supervised-start-failure`); `faults.crash` runs the frontend as a child,
forwards its readiness line, waits until the watched profile-state file exists (the favourite is
already on disk), then kills the frontend and itself with SIGKILL, so the supervisor sees signal
9 (`supervised-crash-resume`). Neither mutation touches the product code.

A scenario may declare `phases` instead of a single `expect` block. Every phase starts the
supervisor once over the same session root and asserts its own exit status, child lifecycle,
ledger slice and — for the last phase — the committed session state, profile favourites, the
shared library and the exact changed paths. The crash-resume scenario uses two phases: the first
ends with the supervisor's crash status (137, the documented `128 + signal`), the second starts
the supervisor again and expects David to be resumed directly, with no chooser start in that
phase's ledger. A refusal journey (`supervised-refusal`) stages the settings file as a directory
for the active profile so the request-time flush fails; it asserts the message box, the absence
of a switch request and an ordinary exit.

## Known limits

- Mesa `llvmpipe` output is not pixel-identical to the Raspberry Pi GPU. Pixel assertions compare
  frames within a run or on static scenes; text assertions are portable.
- Animated views (system view, transitions) change every frame, so no whole-frame golden hashes
  are used there.
- Views change on wall-clock animations while the driver waits in frames. `wait-view` and
  `wait-text` are used instead of fixed frame counts where the view matters.
- Footer button labels are not emitted in the scene text, so a scenario cannot assert which footer
  buttons a menu shows. `option-editor-submenus` verifies the footer with behavioural key probes
  (move to the button row, press accept, assert the resulting `path=` state) and the captured
  screenshots; `UiTestDriver` is deliberately not widened to emit button labels.
- Textlist entries, including game names in a textlist theme, are drawn by the list component and
  are not children of the GUI tree. Scenario assertions use the metadata panel, the theme's game
  and favourite counters, and the persisted gamelist instead.
- The shipped `es-de` binary links `UiTestDriverStub.cpp` (a no-op stub with no environment hooks);
  only the build-only `es-de-ui-test` binary links `UiTestDriver.cpp`.
  it prints a warning line when active.
- The harness needs an OpenGL ES context. It runs on the SDL offscreen driver with Mesa
  `llvmpipe` and EGL; a missing driver or EGL vendor file is a failure.
