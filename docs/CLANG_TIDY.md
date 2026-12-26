# clang-tidy

*Status: steps 1 to 4 built (the config, `tools/tidy.py`, every `bugprone-*` check but
six and three more, and a CI step that fails the job, §2 and §4). Part of [STABILITY.md](in-progress/STABILITY.md) §5. Last updated: 2026-12-02.*

## 1. The idea

clang-tidy finds bugs the compiler doesn't: a variable used after it was moved, a
`string_view` left pointing at a temporary, an `optional` read without a check. It also
has thousands of style rules, which usdcc doesn't use.

So `.clang-tidy` lists only checks that find bugs, and only ones the code has no
findings of: **every check in it is an error**. A check goes in with the pull request
that clears its findings. Nothing is refactored for clang-tidy's sake.

A survey of `src/` with every check group on (2026-12-01, clang-tidy 19.1, 13 minutes
on 14 cores) found 44,671 findings. About 43,000 were style
(`modernize-use-trailing-return-type` alone 2,130), and are left out for good.

## 2. Running it

```
python tools/tidy.py                     # the files this branch changes against master
python tools/tidy.py src/cpp/usd/src/stage.cpp src/cpp/core/include/usdcc/core/signal.h
python tools/tidy.py --all               # every file of src/ and tests/
python tools/tidy.py --all --checks='-*,bugprone-unchecked-optional-access'
```

- **Without files**, it checks the files the branch changes (committed, staged,
  unstaged or new), and shows findings in a header only when the branch changes that
  header. A changed header is checked through one file that includes it.
- **`--checks`** adds to `.clang-tidy`'s checks, for looking at one before it goes in.
  Its findings are errors too (`WarningsAsErrors: '*'`).
- It exits with 1 on any error, 0 otherwise.

What it needs:

- **A Ninja build folder**, built once (`build/` unless `--build-dir`): clang-tidy reads
  the compile commands from `ninja -t compdb`, and moc's and uic's headers must exist.
  `tools/build.py` uses Ninja on Linux and macOS. Visual Studio's build has no compile
  database: on Windows, configure a second folder with `-G Ninja`.
- **A clang-tidy**: `--clang-tidy`, `$CLANG_TIDY`, `external/libclang/bin` (the
  libclang 19.1 that `tools/build_pyside.py` fetches, which has clang-tidy and clazy;
  from a worktree, the main checkout's), or `clang-tidy` on `PATH`.

What it changes in the compile commands (written to `build/tidy/compile_commands.json`):

- The precompiled headers are the compiler's own format, which a clang-tidy of another
  version can't read. The `.pch` is dropped and `cmake_pch.hxx` (which includes
  `cmake/pch/*.h`) is read as text.
- On macOS: the SDK (`-isysroot`), which Apple's compiler finds itself and LLVM's
  doesn't, and `NAN` and `INFINITY`, which the macOS 27 SDK's `math.h` doesn't give
  LLVM 19 and libc++'s `<complex>` needs.

Cost: about 2 seconds a file, nearly all of it parsing. A branch's few files take
seconds.

## 3. When a finding isn't a bug

Keep it, with the check's name and a reason:

```cpp
sharedCache().release();  // NOLINT(bugprone-unused-return-value): leaked on purpose, see above
```

`NOLINTNEXTLINE(check)` is for the line below. No bare `NOLINT`: it hides every check.

## 4. Steps

1. **The config and the runner** (built). `bugprone-use-after-move` and
   `bugprone-dangling-handle`, the two [STABILITY.md](in-progress/STABILITY.md) §5 names: no
   findings in `src/` or `tests/`. `--all` takes 2½ minutes on 18 cores with these two;
   about 6 with step 2's checks, the analyzer's most of the difference.
2. **Bug checks with few findings** (built). Their findings in `src/` and `tests/`, and
   what became of them:

   | Check | Findings | |
   |---|---|---|
   | `bugprone-unchecked-optional-access` | 51 in `src/` | none could be empty: most were one `optional` read twice (through `->`, or a second call) and now bind it once; 13 `NOLINT`s where another function guarantees it |
   | `clang-analyzer-core.CallAndMessage` | 7 | the analyzer not knowing `QString()` is empty or a list isn't; rewritten, 2 `NOLINT`s |
   | `bugprone-integer-division` | 10 | all meant: half a screen (now `/ 2.0`) and rows of a grid (now an `int` of their own) |
   | `bugprone-incorrect-roundings` | 6 | `x + 0.5` on values never negative; now `std::lround` |
   | `bugprone-misplaced-widening-cast` | 2 | widened before multiplying |
   | `bugprone-unused-return-value` | 2 | the test server didn't check `bind()`, and fails loudly now; 1 `NOLINT` (a leak on purpose) |
   | `bugprone-parent-virtual-call` | 1 | `CodeEditor` skipped `TextView::keyPressEvent`; harmless while its auto-indent is off, fixed |
   | `bugprone-signed-char-misuse` | 1 | ASCII quotes, 1 `NOLINT` |

   In `tests/`, `bugprone-unchecked-optional-access` had 97 more and is off there
   (`tests/.clang-tidy`): a test `CHECK`s an optional and then uses it, and `CHECK`
   carries on after a failure, so an empty one crashes the test, which the harness
   reports as that test's failure.

   Left out at first: `bugprone-empty-catch`, whose 7 findings swallow errors on purpose.
   Step 4 added it with a `NOLINT` beside each.

3. **CI** (built): a `clang-tidy` step in build.yml's `linux` job, for a pull request,
   after the build. It runs `tools/tidy.py --base <the pull request's base> --github`:
   the files the pull request changes, or every file when it changes a `.clang-tidy`,
   with each finding as an annotation beside its line.
   - clang-tidy 19.1.0, as `external/libclang` has, is PyPI's `clang-tidy` wheel at a
     pinned SHA-256. The runner's own is 18, and `tools/tidy.py` refuses anything older
     than 19: `.clang-tidy`'s `ExcludeHeaderFilterRegex` is new in 19.
   - At first `continue-on-error`, so a finding marked the step failed, not the job. It
     stayed green on the pull requests after it, and step 4 dropped that line: a finding
     now fails the `linux` job, which master requires.
   - x64 only. A pull request's few files take a minute or two; one that changes a
     `.clang-tidy` checks all of them, about 20 minutes more on the runner's 4 cores.
   - Tried on its first two pull requests, #179 (4 files) and #180 (2 files): GCC's
     compile commands and its precompiled header parse without changes, and neither had
     a finding.

4. **The rest of `bugprone-*`, and three more** (built). The checks
   [CODE_ASSESSMENT.md](CODE_ASSESSMENT.md) §6 recommended next, surveyed with
   `tools/tidy.py --all --checks=...` on macOS (2026-12-02, 564 files): 1,363 findings,
   nearly all from five checks. `.clang-tidy` now has `bugprone-*` less the six below,
   and `performance-for-range-copy` and `cppcoreguidelines-pro-type-member-init`:

   | Check | Findings | |
   |---|---|---|
   | `cppcoreguidelines-pro-type-member-init` | 72 | `GfVec3d`, `GfMatrix4d` and pointers left uninitialized: members of tools, gizmos and dialogs, and locals assigned later. Each is now `{}` (clang-tidy's own fix); `AxisSpec`'s two `HudItem`s are `HudItem::None` |
   | `bugprone-empty-catch` | 7 | left out in step 2; now in, so new code can't swallow an error without saying why. The 7 swallow on purpose (an update check that mustn't stop the app starting, logging inside `std::terminate`, a number that doesn't parse): 7 `NOLINT`s with their reasons |
   | `bugprone-switch-missing-default-case` | 4 | switches on an `int` (a role, a column, a random number): a `default` each |
   | `bugprone-unused-local-non-trivial-variable` | 2 | removed |
   | `bugprone-unused-raii` | 1 | a test's `std::ofstream(path)` that makes an empty file: `.close()` says so |
   | `bugprone-multi-level-implicit-pointer-conversion` | 1 | `&hardware` to `void*` for VideoToolbox: a `static_cast` |
   | `bugprone-suspicious-stringview-data-usage` | 1 | `std::from_chars(text.data(), end)`, which has the end: 1 `NOLINT` |
   | `bugprone-pointer-arithmetic-on-polymorphic-object` | 1 | UsdPhysics' array of collision group descs behind a base pointer, indexed as its own type: 1 `NOLINT` |
   | `performance-for-range-copy` | 0 | |
   | the other `bugprone-*` | 0 | |

   Left out, with their counts in `src/` and `tests/`:

   | Check | Findings | Why |
   |---|---|---|
   | `bugprone-easily-swappable-parameters` | 243 | Any two neighbouring parameters of one type (`int row, int column`). A rename or a type for each, not a bug fix |
   | `bugprone-exception-escape` | 237 | 220 lambdas, mostly Qt slots, 12 destructors and 5 `main`s, which call code that may throw (`std::string`, Qt, OpenUSD). Whether it does in practice, clang-tidy can't tell, and a `try` in each wouldn't make them better |
   | `bugprone-narrowing-conversions` | 85 | `int` and `qsizetype` against `size_t` and `double`, as `-Wconversion`, which is off for the same reason ([BUILD_OPTIONS.md](in-progress/BUILD_OPTIONS.md) §13) |
   | `bugprone-implicit-widening-of-multiplication-result` | 85 | Mostly sizes and times written as products of `int` literals (`8 * 1024 * 1024`, `24 * 60 * 60`) given to 64-bit constants, far from overflowing; a cast at each |
   | `bugprone-reserved-identifier` | 25 | All are overrides whose names OpenUSD chose: `ArResolver`'s `_Resolve`, `_OpenAsset` and the rest, and `HdSceneIndexObserver`'s `_PrimsAdded` |
   | `bugprone-branch-clone` | 9 | One was real, a `?:` with the same text both ways in `primvar_edit.cpp` (fixed). The 8 others are a branch per case on purpose, often with a comment each, which merged would read worse |
   | `performance-unnecessary-value-param` | 135 | 64 in one test (`blender_mesh_conversion_test.cpp`), the rest a few in each of many files, mostly `std::function`s and containers taken by value. A copy, not a bug; its fix-its can make them `const&` in one pass when fewer pull requests are open on those files |
   | `concurrency-mt-unsafe` | 20 | `getenv`, `setenv` and `unsetenv`, in tests (13) and at startup, before other threads; each would be a `NOLINT` |
   | `cppcoreguidelines-special-member-functions` | 335 | A destructor without the copy and move members, nearly all in `QObject` subclasses, which can't be copied anyway |

   Still left out from step 2: `clang-analyzer-cplusplus.NewDeleteLeaks` (22, probably
   Qt's parents owning widgets). If one of these is wanted, it can run on a branch's
   changed files only.

   The survey is macOS's files: code only Linux or Windows compiles wasn't in it. This
   pull request's CI ran every file on Linux, as a change to `.clang-tidy` does.

Qt's own checks (clazy, in `external/libclang/bin`) found `range-loop-detach` 27 times
and `non-pod-global-static` 11 times in two UI files. Not planned yet.

## 5. Not known yet

- Windows: a Ninja build folder with MSVC's compile commands, untried.
- Editors: clangd reads `.clang-tidy`, but Xcode's clangd showed no clang-tidy
  findings when tried.
