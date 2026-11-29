# Stability

A plan for making usdcc more stable, from a survey of the tests, the CI and the crash
history (November 2026). Each phase is its own PR. **Phase 1 (§2) is built**; the rest is
a plan.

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
- **Four bugs**, found by reading the code. Phase 1 fixed them (§2.2); three were
  reproduced first, and are as real as they looked:
  1. `core::Signal::operator()` copied the callback list and called every entry, so a
     listener that an earlier callback destroyed was still called. 178 uses, no test of
     its own. *Reproduced: a segfault.*
  2. Callbacks into Python caught only `py::error_already_set`. A callback that returns
     without raising, but not what C++ asked for, fails in pybind11's conversion with
     `py::cast_error`, which is not one, and went on into Qt's event loop, ending the
     app. *Reproduced, with a correction:* `usdcc.app`'s own wrappers make a plugin's
     answer a `bool` before C++ sees it, so a plugin using the public API couldn't cause
     it. Code that reaches the native module directly could.
  3. The app didn't drop queued Python calls before Python ended, as `usdcc_node` does.
     *Reproduced: a script that leaves a `QTimer.singleShot(0, ...)` behind when it quits
     the app crashed it at exit, three times out of three.*
  4. The session loader's thread had no try/catch, and an exception leaving a `QThread`
     is `std::terminate`. *Not reproduced:* nothing in the tests makes opening a stage
     throw.

Where crashes have come from so far, by commit history: the Hydra/GL viewport (5), the
Python boundary (4), Peers lifetimes (4, all in tests), Qt and the platform (3), then
the USDA panel, undo, remote assets and native plugins (2 each).

## 2. Phase 1: sanitizers, and the four bugs (built)

### 2.1 A sanitizer build

`-DUSDCC_SANITIZE=address;undefined` (`cmake/modules/UsdccSanitizers.cmake`), or
`python tools/build.py --sanitize`, builds everything this tree compiles with
AddressSanitizer and UndefinedBehaviorSanitizer: the libraries, the app, the plugins and
the tests. OpenUSD, Qt, Python and vcpkg's packages stay as they were built, so a bug
inside them shows only where usdcc's code touches the memory. GCC and Clang; MSVC's
`/fsanitize=address` is for later.

```
cmake -S . -B out/sanitize ... "-DUSDCC_SANITIZE=address;undefined"   # a folder of its own
cmake --build out/sanitize --parallel
ctest --test-dir out/sanitize --output-on-failure
```

- UBSan without its `vptr` check, which compares type information across libraries and
  reports objects that are what they say they are (`usdcc_core` hides its symbols, and
  OpenUSD's and Qt's classes aren't instrumented). A finding ends the program
  (`-fno-sanitize-recover`), so a test can't print one and pass.
- Every program the tests run (the test programs, `usdcc` and `usdcc_node`) sets the
  sanitizers' options itself (`src/cpp/app/sanitizer_options.cpp`), so running one by
  hand is the same as under CTest:
  `detect_container_overflow=0` (a `std::vector` that OpenUSD or Qt filled has none of
  the marks instrumented code expects), `new_delete_type_mismatch=0` (it fires inside
  OpenImageIO whenever hdEmbree's render delegate is destroyed), `detect_leaks=0` (a
  later step) and `abort_on_error=1`. `ASAN_OPTIONS` and `UBSAN_OPTIONS` add to them.
- One test is skipped in such a build, and says so: `python_standalone_module` loads
  usdcc's module into a plain python, which has no sanitizer runtime.
- CI: the workflow `sanitize.yml`, on `ubuntu-24.04` x64 with GCC: for each push to
  master, by hand, and for a pull request that changes the sanitizer setup. Not a
  required check until it has stayed green for a while. Its first run built and ran
  the tests, and stopped at the OpenImageIO report above and at the harness's own crash
  check, which UBSan reported before the harness could; both are dealt with. Its second
  stopped at two more: `usdcc_node`, which the tests start, didn't have the options
  (they were in the test harness only), and UBSan's check of enum values on copying a
  `UsdGeomXformOp` made with OpenUSD's default constructor, which leaves its op type
  unset. The tools and `stage_camera.cpp` make their empty ops from an invalid
  attribute instead (`emptyXformOp()`).

*As found on macOS (Apple Silicon, AppleClang), the first time:* the whole build took
about 4.5 minutes with 6 jobs, and the test programs ran from as fast as usual to a
quarter slower (the libraries doing most of the work aren't instrumented). ASan had no
finding in the 16 test programs. UBSan had
one: the Render Settings panel read a `bool` out of a temporary `VtValue`, which OpenUSD
does by swapping it with a `bool` it never set. Fixed in the panel.

### 2.2 The four bugs

| Bug | Fix | Test |
|---|---|---|
| Signal | The list is kept alive while firing, and an entry disconnected during the firing is skipped | `tests/signal_test.cpp`: a callback destroys another listener, destroys the signal, disconnects itself, connects another. The first crashes without the fix |
| Python boundary | `logPythonError()` (`scripting/src/python_object.h`) takes any `std::exception`, and the handlers around calls into Python catch that. Plugin reload's last step is guarded too: thrown out of, it left reloading switched off | `plugin_callback_returning_the_wrong_type_is_logged`: aborts without the fix |
| Queued Python calls | `removePostedEvents(nullptr, QEvent::MetaCall)` after `plugins.deactivate()` in the app | None yet: checked by hand, with a script. The smoke test of §4 is where it belongs |
| Session loader | Opening catches on either thread, as `stage_opener.cpp` does | None |

### 2.3 A last net

- `usdcc::ui::deliverGuarded()` (`ui/event_guard.h`), around `QApplication::notify` in
  the app: an exception leaving an event handler or a slot is logged with the event's
  type and shown as a toast (one every 10 s at most), and the app keeps running. What
  the handler was doing stays half done; the toast says so. The test programs use a
  plain `QApplication`, so an exception in a test still fails it.
- `usdcc::core::installTerminateLog()` (`core/terminate_log.h`): `std::terminate` writes
  a Fatal record naming the exception, which flushes the log's sinks
  ([LOGGING.md](LOGGING.md)), then goes on to abort.
- Tests: `tests/exception_nets_test.cpp`. The terminate handler itself isn't run by a
  test, only what it logs.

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

- Whether the Linux sanitizer run is clean past the two things its first run stopped at
  (§2.1): each test program ended at its first report, so there may be more behind them.
  The job takes about 35 minutes, as long as the linux job.
