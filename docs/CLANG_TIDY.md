# clang-tidy

*Status: steps 1 to 3 built (the config, `tools/tidy.py`, ten checks and a CI step, §2
and §4). Part of [STABILITY.md](STABILITY.md) §5. Last updated: 2026-12-02.*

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
   `bugprone-dangling-handle`, the two [STABILITY.md](STABILITY.md) §5 names: no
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

   Left out: `bugprone-empty-catch`. Its 7 findings swallow errors on purpose (an update
   check that mustn't stop the app starting, logging inside `std::terminate`), most
   with a comment saying so, and it would only ask for a `NOLINT` beside each.

3. **CI** (built): a `clang-tidy` step in build.yml's `linux` job, for a pull request,
   after the build. It runs `tools/tidy.py --base <the pull request's base> --github`:
   the files the pull request changes, or every file when it changes a `.clang-tidy`,
   with each finding as an annotation beside its line.
   - clang-tidy 19.1.0, as `external/libclang` has, is PyPI's `clang-tidy` wheel at a
     pinned SHA-256. The runner's own is 18, and `tools/tidy.py` refuses anything older
     than 19: `.clang-tidy`'s `ExcludeHeaderFilterRegex` is new in 19.
   - `continue-on-error`: a finding marks the step failed, not the job, so it isn't yet
     part of master's required `linux` check. Once it has stayed green for a while,
     dropping that line makes it one.
   - x64 only. A pull request's few files take a minute or two; one that changes a
     `.clang-tidy` checks all of them, about 20 minutes more on the runner's 4 cores.
   - Tried on its first two pull requests, #179 (4 files) and #180 (2 files): GCC's
     compile commands and its precompiled header parse without changes, and neither had
     a finding.

Left out, too many findings to clear for what they find: `bugprone-exception-escape`
(224), `bugprone-easily-swappable-parameters` (189), `bugprone-narrowing-conversions`
(51), `clang-analyzer-cplusplus.NewDeleteLeaks` (22, probably Qt's parents owning
widgets). If one of them is wanted, it can run on a branch's changed files only.

Qt's own checks (clazy, in `external/libclang/bin`) found `range-loop-detach` 27 times
and `non-pod-global-static` 11 times in two UI files. Not planned yet.

## 5. Not known yet

- Windows: a Ninja build folder with MSVC's compile commands, untried.
- Editors: clangd reads `.clang-tidy`, but Xcode's clangd showed no clang-tidy
  findings when tried.
