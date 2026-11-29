# Stability

A plan for making usdcc more stable, from a survey of the tests, the CI and the crash
history (November 2026). **Nothing here is built yet.** Each phase is its own PR; §2 is
the first.

## 1. Where things stand

More tests is not the first lever. The suite is already large: about 1,030 C++ cases in
7 programs, run on 5 platforms for every PR ([CI.md](CI.md)), and 163 of the 182 `usd`
headers are included by a test. What is missing is everything around the tests.

- **Nothing checks memory or thread safety.** No ASan, UBSan or TSan, no STL hardening,
  no warnings policy, no static analysis, no assertions in usdcc's own code. A test only
  fails on a wrong value or a hard crash.
- **Field crashes are invisible.** The shipped app has no crash handler and no terminate
  handler; only the test harness reports a crash (`tests/test_harness.cpp`). The
  changelog and the issue tracker hold almost no crash reports, which says more about
  reporting than about stability.
- **Three paths never run on a PR:**
  - the viewport rendering: its GL context and Hydra engine are not created on Qt's
    `offscreen` platform;
  - the real app's startup and shutdown: `src/cpp/app/main.cpp` (1,986 lines) has no
    tests, and `tools/ci/smoke_test.py` runs only in `release.yml`;
  - malformed input files.
- **Four suspected bugs**, found by reading the code and not yet reproduced:
  1. `core::Signal::operator()` copies the callback list and calls every entry, so a
     listener an earlier callback destroyed is still called
     (`src/cpp/core/include/usdcc/core/signal.h`). 178 uses, no test of its own.
  2. Python callbacks call `.cast<bool>()` inside a `try` that catches only
     `py::error_already_set` (`src/cpp/scripting/src/app_module.cpp`,
     `scripted_view_panel.cpp`, `scripted_primvar_view.cpp`). A plugin whose `applies=`
     returns a str throws `py::cast_error` through Qt's event loop, which ends the app.
     `scripted_tool.cpp` already catches it.
  3. The app does not drop queued Python calls before Python ends. `usdcc_node` does
     (`removePostedEvents` in `src/cpp/node/main.cpp`); `src/cpp/app/main.cpp` does not.
  4. A worker lambda in `src/cpp/scripting/src/session_controller.cpp` (`runOffThread`)
     has no try/catch, and an exception leaving a `QThread` is `std::terminate`.

Where crashes have come from so far, by commit history: the Hydra/GL viewport (5), the
Python boundary (4), Peers lifetimes (4, all in tests), Qt and the platform (3), then
the USDA panel, undo, remote assets and native plugins (2 each).

## 2. Phase 1: sanitizers, and the four bugs

### 2.1 A sanitizer build

- `cmake/modules/UsdccSanitizers.cmake`: a cache option `USDCC_SANITIZE` (empty, or
  `address;undefined`) for usdcc's targets and tests. OpenUSD and Qt stay as built.
  GCC and Clang first; MSVC's `/fsanitize=address` later.
- `tools/build.py --sanitize` passes it on.
- The tests' environment (`tests/CMakeLists.txt`, where `QT_QPA_PLATFORM=offscreen` is
  set): `ASAN_OPTIONS=detect_leaks=0:detect_container_overflow=0`, as OpenUSD passes
  `std::vector` across the boundary uninstrumented and leaks are a later step, and
  `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`.
- CI: a `sanitize` job in `build.yml`, `ubuntu-24.04` x64 only, on pushes to master and
  on dispatch. Not a required check until it has stayed green for a while.
- What it finds in usdcc's code is fixed if small, and otherwise listed in
  `tests/sanitizer_suppressions.txt` with a reason, so the job starts green.

### 2.2 The four bugs, each with a test

| Bug | Fix | Test |
|---|---|---|
| Signal | Keep the list alive while firing; skip an entry that was disconnected | `tests/signal_test.cpp`: a callback destroys another listener, destroys the signal, connects during a fire |
| Python boundary | One helper that takes the GIL and catches `error_already_set`, `cast_error` and `std::exception`, used at every callback site | `usdcc_python_tests`: `applies` returns a str, returns a list, raises |
| Queued Python calls | `removePostedEvents(nullptr, QEvent::MetaCall)` after `plugins.deactivate()` in the app | Covered by the smoke test of §4 |
| Worker thread | Catch in the lambda and carry the error back, as `stage_opener.cpp` does | With the session tests |

### 2.3 A last net

- `QApplication::notify` overridden in the app: an exception leaving a slot is logged
  and shown as a toast, and the app keeps running.
- `std::set_terminate`: log, and flush the log's sinks, as `tf_diagnostic_bridge.cpp`
  does for a `TF_FATAL_ERROR` ([LOGGING.md](LOGGING.md)).

### 2.4 Checking it

- The normal build and the whole suite stay green.
- A second build folder with `-DUSDCC_SANITIZE=address;undefined` runs the whole suite;
  every report is fixed or suppressed with a reason.
- Each new test fails without its fix.
- By hand: a prim menu action whose `applies` returns `"yes"`, then a right-click on a
  prim. The app logs an error and stays up.

## 3. Phase 2: crash reports from the field

- The harness's crash reporter (an exception filter and DbgHelp on Windows, signals and
  `backtrace()` elsewhere) moves into `src/cpp/core`, for the harness and the app both.
  A crash writes a report next to the log files: the stack, the version, the platform
  and the end of the log.
- On the next start, a "usdcc quit unexpectedly" toast with Show Report and Report
  Issue, which opens a filled-in GitHub issue. Nothing is sent on its own.
- A guard on "On start: Last session" ([SESSIONS.md](SESSIONS.md)), like the plugins'
  crash marker (`plugin_manager.cpp`): a session that crashed while being restored is
  skipped once.

## 4. Phase 3: running what the tests don't reach

- **The smoke test on PRs.** `tools/ci/smoke_test.py` against the build on the Linux
  x64 job, with a clean exit required. Its `os._exit(0)` shortcut goes, so that
  shutdown is tested.
- **Rendering.** A small `usdcc_render_tests` under xvfb with the `xcb` platform and
  llvmpipe, which is how Linux CI already runs: show the viewport, open
  `test_data/cube_and_sphere`, render, check the frame isn't blank, switch stage, undo,
  close.
- **Malformed input.** Cut-off and corrupted copies of the `test_data` files (`.usda`,
  `.usdc`, `.usdz`) opened through `StageManager` and the USDA panel: an error, no
  crash. Under §2.1's job this is a cheap fuzzer too.

## 5. Phase 4: measure, then fill the gaps

- A `USDCC_COVERAGE` option (llvm-cov) and a dispatch-only workflow that publishes the
  report. No percentage to reach.
- First places to look, as no test includes their headers or only one does:
  `property_editors.cpp`, `layer_ops`, the transform gizmo tools,
  `ui/peers_controller.cpp`, `app_updates.cpp`, `mdns_discovery.cpp`.
- The tests themselves:
  - one shared `waitFor` (21 private copies today, with timeouts from 2 to 60 s);
  - no fixed `QTest::qWait` delays (16 files);
  - tests that skip themselves say so in a summary;
  - a nightly `ctest --repeat until-fail:5` to find flaky ones.
- Warnings: `-Wall -Wextra` and `/W4` on usdcc's targets, cleaned module by module,
  then as errors. A small clang-tidy set that doesn't fail the build
  (`bugprone-use-after-move`, `bugprone-dangling-handle`).

## 6. Phase 5: structure

- `USDCC_ASSERT`, on in the tests' builds, and a main-thread assert where a stage's
  changes fan out (`src/cpp/usd/src/stage.cpp`) and in `StageManager`: a stage edited
  from a Python thread fails loudly instead of reaching widgets.
- The detached threads are joined or cancelled at shutdown (`no_wait.cpp`,
  `asset_picker.cpp`, `app_updates.cpp`, `pack_installer.cpp`), and `quick_exit` goes
  where it can ([PANEL_BUSY.md](PANEL_BUSY.md) §5.3).
- A TSan job for `usdcc_assets_tests` and `usdcc_peers_tests` only: many threads, few
  uninstrumented dependencies.
- Autosave and recovering a stage after a crash: a product decision, listed so it isn't
  forgotten.

## 7. Not known yet

- The four bugs of §1 come from reading the code. Their tests are what will confirm
  them.
- Whether ASan runs cleanly against the prebuilt OpenUSD, TBB and the embedded Python.
  Linux with GCC is the likeliest to work, so it goes first.
- How long the sanitizer job takes on CI.
