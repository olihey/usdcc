# Stability

A plan for making usdcc more stable, from a survey of the tests, the CI and the crash
history (November 2026). Each phase is its own PR. **Phases 1 (§2) and 3 (§4) are
built**; the rest is a plan.

## 1. Where things stand

More tests is not the first lever. The suite is already large: about 1,030 C++ cases in
7 programs, run on 5 platforms for every PR ([CI.md](../CI.md)), and 163 of the 182 `usd`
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
  - the real app's startup and shutdown: `src/cpp/app/src/main.cpp` (1,986 lines) has no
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
  sanitizers' options itself (`src/cpp/app/src/sanitizer_options.cpp`), so running one by
  hand is the same as under CTest:
  `detect_container_overflow=0` (a `std::vector` that OpenUSD or Qt filled has none of
  the marks instrumented code expects), `new_delete_type_mismatch=0` (it fires inside
  OpenImageIO whenever hdEmbree's render delegate is destroyed), `detect_leaks=0` (a
  later step) and `abort_on_error=1`. `ASAN_OPTIONS` and `UBSAN_OPTIONS` add to them.
- One test is skipped in such a build, and says so: `python_standalone_module` loads
  usdcc's module into a plain python, which has no sanitizer runtime.
- CI: the workflow `sanitize.yml`, on `ubuntu-24.04` x64 with GCC: every night on
  master, by hand, and for a pull request that changes the sanitizer setup
  ([CI.md](../CI.md) §4.2). Not a required check until it has stayed green for a while.
  Its first run built and ran the tests, and stopped at the OpenImageIO report above and at the harness's own crash
  check, which UBSan reported before the harness could; both are dealt with. Its second
  stopped at two more: `usdcc_node`, which the tests start, didn't have the options
  (they were in the test harness only), and UBSan's check of enum values on copying a
  `UsdGeomXformOp` made with OpenUSD's default constructor, which leaves its op type
  unset. The tools and `stage_camera.cpp` make their empty ops from an invalid
  attribute instead (`emptyXformOp()`). Its third stopped at one: `UsdPhysicsCollisionGroupDesc`
  has a flag OpenUSD leaves unset, which usdcc gave its value only after copying the
  whole description. `physics_desc.cpp` now copies those member by member.
- A static library that a shared one has inside is linked into a test program with care:
  on Linux, a global that both have is an `odr-violation`, which ends the program before
  its first test (AppleClang's ASan doesn't report it). `usdcc_audio` is one: on Linux only
  `usdcc_audio_tests` calls its decoder and its output, which bring miniaudio along.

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
| Queued Python calls | `removePostedEvents(nullptr, QEvent::MetaCall)` after `plugins.deactivate()` in the app | `usdcc_app_smoke` (§4.1): the app exits with a segfault without the fix |
| Session loader | Opening catches on either thread, as `stage_opener.cpp` does | None |

### 2.3 A last net

- `usdcc::ui::deliverGuarded()` (`ui/event_guard.h`), around `QApplication::notify` in
  the app: an exception leaving an event handler or a slot is logged with the event's
  type and shown as a toast (one every 10 s at most), and the app keeps running. What
  the handler was doing stays half done; the toast says so. The test programs use a
  plain `QApplication`, so an exception in a test still fails it.
- `usdcc::core::installTerminateLog()` (`core/terminate_log.h`): `std::terminate` writes
  a Fatal record naming the exception, which flushes the log's sinks
  ([LOGGING.md](../done/LOGGING.md)), then goes on to abort.
- Tests: `tests/exception_nets_test.cpp`. The terminate handler itself isn't run by a
  test, only what it logs.

## 3. Phase 2: crash reports from the field

- The harness's crash reporter (an exception filter and DbgHelp on Windows, signals and
  `backtrace()` elsewhere) moves into `src/cpp/core`, for the harness and the app both.
  A crash writes a report next to the log files: the stack, the version, the platform
  and the end of the log.
- On the next start, a "usdcc quit unexpectedly" toast with Show Report and Report
  Issue, which opens a filled-in GitHub issue. Nothing is sent on its own.
- A guard on "On start: Last session" ([SESSIONS.md](../done/SESSIONS.md)), like the plugins'
  crash marker (`plugin_manager.cpp`): a session that crashed while being restored is
  skipped once.

## 4. Phase 3: running what the tests don't reach (built)

### 4.1 The app, started for real

`usdcc_app_smoke` (`tests/app_smoke_test.py`) is a CTest test like the others, so it runs
for every pull request on every platform that has PySide6. It starts the build's own usdcc,
offscreen and in a test profile of its own (`USDCC_TEST_PROFILE`), with a script that says
what it saw and quits, and wants an exit code of 0. About 30 seconds for nine starts:

- a stage named on the command line opens; an edit, its undo, and an edit left in: quitting
  asks about the unsaved layer, Discard leaves the file as it was;
- quitting with a Python call still queued (§2.2);
- a file that can't be opened, on the command line and through `usdcc.usd.open_stage()`:
  the app starts with no stage, and the call raises;
- "On start: Last session" brings the stage back at the next start;
- a Last session that is cut off, isn't JSON, names a stage that is gone, or has the wrong
  kinds of value: the app still starts;
- `--help` and wrong arguments, without a script: the text is on stdout or stderr, with the
  exit code 0 or 1.

This is not `tools/ci/smoke_test.py`, as first planned: that one checks a deploy, and what
it checks (nothing loaded from outside the deploy) has no meaning for a build folder.

### 4.2 Rendering

Offscreen, a viewport has no OpenGL and draws nothing, so no test saw Hydra draw. With
`USDCC_SMOKE_RENDER` naming a Qt platform that has OpenGL, `usdcc_app_smoke` also starts
the app on it: the viewport has to draw, its picture (`Viewport.grab()`) has to have more
than a handful of colours, and then it lives through an edit, an undo and its stage
closing. The linux job of `build.yml` sets it to `xcb`, under Xvfb with llvmpipe.

It can't run offscreen, which is how the tests run on macOS, so the pull request's linux
check was its first run: the viewport drew, and the test passed.

### 4.3 Damaged files

`tests/damaged_files_test.cpp`, in `usdcc_tests`: test_data's stages as `.usda`, `.usdc`
and `.usdz`, damaged the same way every run, then opened as the app opens a file, read as
the panels read one, and closed. 123 files, and 12 stages whose sublayer, reference and
payload are damaged. Each either opens or is refused with an error. The plugin packs'
formats too: `.gltf`, `.obj`, `.stl`.

Binary files are only cut off, and `.ply` is left out, because of what the first runs found.
Neither is usdcc's code, and both end the app for a user who opens such a file:

- **OpenUSD 26.8 fills memory on a `.usdz` with a few changed bytes.** `materials.usda` as
  a `.usdz` with about one byte in 200 flipped (the test's second and third sets of
  flips, before they were taken out). In the test program the system ended the process
  (exit 137). Opened alone with `Usd.Stage.Open()` in a process with a limit, each passed
  2 GB within half a second and was stopped there. One of them logs where it goes wrong:
  the crate reader wants to read 89,657,442,496 bytes from a 2,534-byte file. The 24
  `.usdc` files flipped the same way were refused or opened without this; why the
  package's path differs wasn't looked into.
- **The PLY reader crashes and hangs on a cut-off file.** `triangle.ply` cut at a quarter
  of its length: a segfault in `adobe::usd::importPly`. Cut at nine tenths: it never
  returns (stopped after 60 s).

Both want reporting upstream, and the PLY reader a patch in the pack
([USD_PLUGINS.md](USD_PLUGINS.md)). What usdcc could do itself, for any file format, is to
open a file it hasn't seen in a process of its own first. That is a design of its own, and
not planned here.

## 5. Phase 4: measure, then fill the gaps

- A `USDCC_COVERAGE` option (llvm-cov) and a dispatch-only workflow that publishes the
  report. No percentage to reach.
- First places to look, as no test includes their headers or only one does:
  `property_editors.cpp`, `layer_ops`, the transform gizmo tools,
  `ui/peers_controller.cpp`, `app_updates.cpp`, `mdns_discovery.cpp`.
- The tests themselves:
  - one shared `waitFor` (21 private copies today, with timeouts from 2 to 60 s);
  - no fixed `QTest::qWait` delays (16 files then, 23 on 2026-12-25);
  - tests that skip themselves say so in a summary;
  - a nightly `ctest --repeat until-fail:5` to find flaky ones.
- Warnings: `-Wall -Wextra` and `/W4` on usdcc's targets, cleaned module by module,
  then as errors. The warning set is built and its findings fixed
  ([BUILD_OPTIONS.md](BUILD_OPTIONS.md) §13), and CI builds with warnings as errors;
  `-Wconversion` is next.
- clang-tidy, with only the bug checks the code has no findings of, each an error:
  `bugprone-use-after-move` and `bugprone-dangling-handle` first. The config,
  `tools/tidy.py`, its checks and a step in the linux job, which a finding fails, are
  built ([CLANG_TIDY.md](../CLANG_TIDY.md) §4).

## 6. Phase 5: structure

- `USDCC_ASSERT`, on in the tests' builds, and a main-thread assert where a stage's
  changes fan out (`src/cpp/usd/src/stage.cpp`) and in `StageManager`: a stage edited
  from a Python thread fails loudly instead of reaching widgets.
- The detached threads are joined or cancelled at shutdown (`no_wait.cpp`,
  `asset_picker.cpp`, `app_updates.cpp`, `pack_installer.cpp`), and `quick_exit` goes
  where it can ([PANEL_BUSY.md](../done/PANEL_BUSY.md) §5.3).
- A TSan job for `usdcc_assets_tests` and `usdcc_peers_tests` only: many threads, few
  uninstrumented dependencies.
- Autosave and recovering a stage after a crash: a product decision, listed so it isn't
  forgotten.

## 7. Not known yet

- Whether the Linux sanitizer run is clean past what its first three runs stopped at
  (§2.1): a test program ends at its first report, so there may be more behind each.
  The job takes about 35 minutes, as long as the linux job.
