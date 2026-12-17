# ES-DE development

This repository is the ES-DE C++ frontend (`es-core` and `es-app`). These rules
are for people and agents working in this tree; reviewers check them on every
diff alongside `.clang-format` and the test suites.

## Architecture and size limits

- **Layering:** Keep dependencies one-way:
  `es-core` -> `es-app/src/profiles/` -> `es-app/src/` models -> `es-app/src/views/` and `es-app/src/guis/`.
  Model and profile modules (such as `FileData` and `profiles/*`) must not
  include GUI headers (`GuiMsgBox`, `GuiOptionEditor`, etc.) or push modal
  dialogs directly; return structured results and let the view/GUI layer handle
  presentation.
- **File and function size:** Keep new production `.cpp` files under about 800
  lines and new production functions under about 120 lines. Split distinct
  responsibilities (parsing, subprocess execution, caching, UI construction)
  into separate modules or focused helpers rather than growing monoliths.
- **Do not grow:** `es-app/src/FileData.cpp` (especially
  `FileData::launchGameInternal`) is a recorded size exception. Place new
  profile, preset, and launch-orchestration logic in dedicated modules under
  `es-app/src/profiles/` rather than expanding `FileData.cpp`.

## Reuse before duplicating

One schema or contract lives in one parser, and shared helpers live in one
module:

- **JSON:** Use and extend `es-app/src/profiles/ProfileJson.{h,cpp}` for object
  parsing, recursive duplicate-key detection, allowed-key checks, and option-set
  or scalar value validation. Do not copy-paste RapidJSON helpers across files.
- **SQLite:** Use `es-app/src/profiles/ProfileSqlite.h` for RAII statements,
  transactions, binding, and column helpers.
- **Temporary files:** Use `es-app/src/profiles/TemporaryFile.h` for `mkstemp`
  files and full writes (`writeAll`).
- **Strings and paths:** Use `es-core/src/utils/StringUtil.h` (`trim`,
  `stringToWideString`) and `es-core/src/utils/FileSystemUtil.h` instead of
  reimplementing trimming or path handling.
- **Test support:** Put shared test helpers (temp directories, command quoting,
  fixture loaders) in `es-app/tests/ProfileDatabaseTestSupport.h` or a shared
  test support header rather than duplicating them across `*Tests.cpp`.

## GUI and lifecycle rules

- **`SwitchComponent` initial state:** `SwitchComponent(bool)` loads `off.svg`
  unconditionally in its constructor. Always call `setState(value)` immediately
  after constructing a `SwitchComponent` with a non-default state.
- **No synchronous self-destruction in input handlers:** Never call `delete this`
  or tear down the GUI stack synchronously inside a `ComponentList::input()`
  accept handler. Defer teardown and post-close launches via `Window::defer()`.
- **No `pushGui` inside a `GuiComponent` constructor:** Pushing a `GuiMsgBox`
  inside a dialog's constructor places it underneath the dialog being pushed.
  Defer startup error dialogs or construct them after the parent is on the
  stack.
- **No `mWindow` shadowing:** `GuiComponent` already provides protected
  `mWindow`. Do not declare a private `Window* mWindow` in subclasses.
- **Modal menu contract:** Every modal GUI must override `input()` (handling
  `"b"` to close/back out) and `getHelpPrompts()`. Use `mMenu.addButton(...)`
  for footer actions, pass `updateRowSize = false` when adding rows in a loop
  (updating once at the end), and do not call `setSelectable(true)` on disabled
  or inert rows.
- **No blocking I/O on the UI thread:** Never read/parse JSON files from disk or
  spawn subprocesses inside `GamelistBase::populateList()` or
  `GamelistView::updateView()`. Derive or cache per-game display state without
  blocking scrolling or list population.
- **Display hand-off (`Window::init`):** When `mGuiStack.size() > 1` survives a
  display `deinit()`/`init()` or resize, keep `mTopScale = 1.0f` and
  `mInvalidatedCachedBackground = true` so open menus do not shrink or fade from
  blank. Always check `Window::init()` return values and pair `deinit`/`init`
  with an RAII scope guard.
- **Post-launch dialogs and RBAC:** Push launch-error or recovery dialogs only
  after `ViewController::doLaunch()` finishes reloading the gamelist (otherwise
  `reloadGamelistView()` clears dialog help prompts and restarts background
  video). Enforce `ProfileRbac` and `UIModeController` checks on every mutating
  dialog action, and refresh both source-system and collection views when game
  state changes.
- **Confirmation for destructive actions:** Destructive user actions (such as
  deleting a preset with cascading default cleanup) require a confirmation
  `GuiMsgBox`.

## SQLite and schema rules

- Clear `std::string& error` on entry in every fallible store method.
- Wrap multi-statement mutations and check-then-write sequences in explicit
  `BEGIN IMMEDIATE` / `COMMIT` / `ROLLBACK` transactions via `ProfileSqlite.h`.
  If `COMMIT` fails, roll back using a separate local `rollbackError` string so
  the original error is preserved and the shared `sqlite3*` handle is never left
  with an active transaction.
- Never execute `PRAGMA journal_mode = WAL` on `OpenMode::readOnly` handles or
  before a schema migration commits; a rejected database must stay
  byte-identical on disk. Verify the returned journal mode in `readWrite` mode.
- Guard version-specific store methods against resolved read-only databases
  whose `schemaVersion()` predates the required tables.
- Whenever the profile schema changes, update the seeded schema in
  `es-app/tests/ui/run_ui_tests.py` and keep a unit test verifying `sqlite_master`
  DDL parity between Python and C++.

## Process, FD, and platform safety

- Set `FD_CLOEXEC` on pipes and temporary FDs before `fork()`. In the child,
  guard `dup2()` and `close()` so closed parent stdio FDs (0/1/2) are never
  clobbered. Save `errno` before calling cleanup syscalls.
- Prefer `poll()` over `select()`/`FD_SET` (which overflows `fd_set` when
  `fd >= FD_SETSIZE`). Handle `EINTR` explicitly, check `pclose() == -1` before
  `WIFEXITED`/`WIFSIGNALED`, fail safely on `poll()`/`waitpid()` errors (never
  leave `status = 0` as exit 0), and never `kill()` or `waitpid()` an
  already-reaped PID.
- Cap captured stdout/stderr incrementally while reading; never read an
  unbounded temporary file into memory before truncating.
- Avoid hardcoding `/tmp`; resolve a runtime or temp directory portably.
- Guard POSIX-only process/FD code for `_WIN64`, `__IOS__`, and `__ANDROID__`,
  and use `Utils::String::stringToWideString()` when opening narrow UTF-8 paths
  on Windows.

## Build targets and test hygiene

- **Target separation:** Never compile test hooks, global test pointers, or
  synthetic test shortcuts into shipped production targets (`es-app-objects`).
  Follow the `es-app-ui-test-stub` vs `es-app-ui-test-driver` split in
  `es-app/CMakeLists.txt`.
- **Retire temporary scaffolding:** If a temporary UI-test shortcut verb is
  added before a real UI screen exists, remove it in the ticket that lands the
  real UI entry point.
- **Test isolation:** Always isolate `TestEnvironment::appDataDirectory()`,
  `XDG_RUNTIME_DIR`, and any mutated `Settings::getInstance()` values (restore
  them on exit) so tests never read or execute scripts from the host's
  `$HOME/ES-DE`. Scope temporary directories by PID and remove them via RAII.
- **Negative-path coverage:** Every parser, validator, persistence store,
  resolver, and RBAC branch requires failure-case and malformed-input tests
  alongside happy-path tests. Guard POSIX-only tests with `#if !defined(_WIN64)`,
  pass `PYTHON3_EXECUTABLE` from CMake instead of hardcoding `"python3"`, and
  avoid wall-clock timeout assertions that flake under load.

## Style, localization, and logging

- Format C++ changes against `.clang-format` (`ColumnLimit: 100`,
  `BreakBeforeTernaryOperators: false`, `SortIncludes: true`,
  `SpacesInParentheses: false`, `FixNamespaceComments: true`). Include the
  SPDX header with a brief file-purpose comment at the top of new source files.
- Wrap all user-facing strings in `_()` and use ALL CAPS for ES-DE menu titles
  and dialog labels. Do not concatenate untranslated lowercase internal error
  messages directly into localized uppercase dialogs without clean formatting.
- Use lowerCamelCase for enum values under `es-app/src/profiles/` (`readWrite`,
  `readOnly`, etc.).
- Reserve `Class::method():` prefixes for `LogDebug`. Never silence fallible
  load or mutation calls with `(void)` without logging the failure.
