"""Runs clang-tidy on usdcc's C++, with the checks of the root .clang-tidy (docs/CLANG_TIDY.md).

Without files, it checks those this branch changes against master: committed, staged,
unstaged or new. Findings in a header are shown only when the branch changes that header.
A branch that changes a .clang-tidy has every file checked.

    python tools/tidy.py                          # what this branch changes
    python tools/tidy.py src/cpp/usd/src/stage.cpp src/cpp/core/include/usdcc/core/signal.h
    python tools/tidy.py --all                    # every file of src/ and tests/
    python tools/tidy.py --all --checks='-*,bugprone-unchecked-optional-access'

It needs a build folder made with Ninja (build/ unless --build-dir), built once, so moc's
and uic's headers are there. Visual Studio's has no compile database: configure a second
build folder with -G Ninja. clang-tidy is taken from --clang-tidy, $CLANG_TIDY,
external/libclang (tools/build_pyside.py fetches it), or PATH.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import MACOS, REPO, WINDOWS, cache_value, fail, warn  # noqa: E402

# .clang-tidy's ExcludeHeaderFilterRegex is new in 19.
MINIMUM_VERSION = 19
SOURCE_SUFFIXES = (".cpp", ".cc", ".cxx", ".mm")
HEADER_SUFFIXES = (".h", ".hpp", ".hxx", ".inl")
# What tools/tidy.py checks: usdcc's own code. Not build/ (moc, uic, generated
# sources) and not external/.
CHECKED_DIRS = ("src", "tests")

# A diagnostic's first line: path:line:column: warning|error: message [check]
DIAGNOSTIC = re.compile(r"^(?P<path>.+?):(?P<line>\d+):(?P<column>\d+): (?P<kind>warning|error|note): ")
# clang-tidy's own summary lines, which say nothing a reader needs.
CHATTER = re.compile(r"^(\d+ (warnings?|errors?)( and \d+ errors?)? generated\.|Suppressed \d+ warnings.*"
                     r"|Use -header-filter=.*|Error while processing .*|Found compiler errors?.*)$")


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("files", nargs="*", type=Path, help="files to check (a header: one file that includes it)")
    parser.add_argument("--all", action="store_true", help="check every file of src/ and tests/")
    parser.add_argument("--base", help="what the branch is compared with (default: its merge base with master)")
    parser.add_argument("--build-dir", type=Path, default=REPO / "build", help="the Ninja build folder (default: build)")
    parser.add_argument("--clang-tidy", type=Path, help="the clang-tidy to run")
    parser.add_argument("--checks", help="clang-tidy's --checks, added to .clang-tidy's (e.g. '-*,bugprone-*')")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2, help="files checked at a time")
    parser.add_argument("--github", action="store_true",
                        help="also print each finding as a GitHub Actions annotation, shown beside the line")
    args = parser.parse_args(argv)
    if args.all and args.files:
        parser.error("--all checks every file; don't name any")
    return args


# --- clang-tidy ---------------------------------------------------------------

def find_clang_tidy(given):
    exe = "clang-tidy.exe" if WINDOWS else "clang-tidy"
    candidates = [given, os.environ.get("CLANG_TIDY")]
    # external/libclang, here or in the main checkout when this is a worktree of it.
    candidates.append(REPO / "external/libclang/bin" / exe)
    common = subprocess.run(["git", "rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=REPO,
                            capture_output=True, text=True)
    if common.returncode == 0 and common.stdout.strip():
        candidates.append(Path(common.stdout.strip()).parent / "external/libclang/bin" / exe)
    candidates.append(shutil.which("clang-tidy"))
    if MACOS:
        candidates += ["/opt/homebrew/opt/llvm/bin/clang-tidy", "/usr/local/opt/llvm/bin/clang-tidy"]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return Path(candidate)
    fail("No clang-tidy found. Install LLVM's (brew install llvm, apt install clang-tidy), run "
         "tools/build_pyside.py, which fetches external/libclang, or pass --clang-tidy.")


def clang_tidy_version(clang_tidy):
    output = subprocess.run([str(clang_tidy), "--version"], capture_output=True, text=True).stdout
    match = re.search(r"version (\d+)\.(\d+)", output)
    return (int(match.group(1)), int(match.group(2))) if match else (0, 0)


# --- The compile database -----------------------------------------------------

def compile_database(build_dir):
    """The build's compile commands, for usdcc's own sources only."""
    if (build_dir / "build.ninja").is_file():
        ninja = cache_value(build_dir, "CMAKE_MAKE_PROGRAM") or shutil.which("ninja") or "ninja"
        result = subprocess.run([ninja, "-C", str(build_dir), "-t", "compdb"], capture_output=True, text=True)
        if result.returncode != 0:
            fail(f"'ninja -t compdb' failed in {build_dir}:\n{result.stderr.strip()}")
        entries = json.loads(result.stdout)
    elif (build_dir / "compile_commands.json").is_file():
        entries = json.loads((build_dir / "compile_commands.json").read_text(encoding="utf-8"))
    else:
        fail(f"{build_dir} has no build.ninja or compile_commands.json. clang-tidy needs a build folder made "
             "with Ninja (tools/build.py uses it on Linux and macOS); on Windows configure one with -G Ninja.")
    database = {}
    roots = [REPO / name for name in CHECKED_DIRS]
    for entry in entries:
        source = Path(entry["directory"], entry["file"]).resolve()
        if source.suffix not in SOURCE_SUFFIXES or not any(source.is_relative_to(root) for root in roots):
            continue
        database.setdefault(source, entry)
    return database


def tidy_arguments(entry, sdk):
    """A compile command, as clang-tidy can take it.

    The precompiled headers are the compiler's own format, which a clang-tidy of another
    version can't read: the header CMake makes for them (cmake_pch.hxx, which includes
    cmake/pch/*.h) is read as text instead. cc1's -include, as the driver's would load a
    cmake_pch.hxx.pch beside it.
    """
    arguments = shlex.split(entry["command"], posix=not WINDOWS) if "command" in entry else list(entry["arguments"])
    result = []
    i = 0
    while i < len(arguments):
        argument = arguments[i]
        following = arguments[i + 1:i + 4]
        if argument == "-Xclang" and following[:1] == ["-include-pch"] and len(following) == 3:
            i += 4  # -Xclang -include-pch -Xclang <file>.pch
            continue
        if argument == "-Xclang" and following[:1] == ["-include"] and len(following) == 3 \
                and following[2].endswith("cmake_pch.hxx"):
            result += ["-Xclang", "-include", "-Xclang", following[2]]
            i += 4
            continue
        if argument == "-include" and i + 1 < len(arguments) and arguments[i + 1].endswith("cmake_pch.hxx"):
            result += ["-Xclang", "-include", "-Xclang", arguments[i + 1]]  # GCC's
            i += 2
            continue
        if argument in ("-Winvalid-pch", "-fpch-preprocess"):
            i += 1
            continue
        result.append(argument)
        i += 1
    # GCC's own warning flags (-Wno-maybe-uninitialized, -Wno-stringop-overflow), which
    # clang-tidy's clang doesn't know: not a finding.
    result.insert(1, "-Wno-unknown-warning-option")
    if sdk and "-isysroot" not in result:
        # Apple's compiler finds the SDK itself, LLVM's doesn't.
        result[1:1] = ["-isysroot", sdk]
    return {"directory": entry["directory"], "file": entry["file"], "arguments": result}


def write_database(database, build_dir):
    sdk = None
    if MACOS:
        sdk = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True).stdout.strip() or None
    folder = build_dir / "tidy"
    folder.mkdir(parents=True, exist_ok=True)
    rewritten = [tidy_arguments(entry, sdk) for entry in database.values()]
    (folder / "compile_commands.json").write_text(json.dumps(rewritten, indent=1), encoding="utf-8")
    return folder


# --- What to check ------------------------------------------------------------

def git(*arguments):
    result = subprocess.run(["git", *arguments], cwd=REPO, capture_output=True, text=True)
    return result.stdout if result.returncode == 0 else None


def changed_files(base):
    if not base:
        for master in ("origin/master", "master"):
            base = (git("merge-base", "HEAD", master) or "").strip()
            if base:
                break
        else:
            fail("No master to compare with: pass --base, files, or --all.")
    changed = git("diff", "--name-only", "--diff-filter=d", base)
    if changed is None:
        fail(f"'git diff {base}' failed: is --base a commit?")
    untracked = git("ls-files", "--others", "--exclude-standard") or ""
    return sorted({REPO / name for name in (changed + untracked).splitlines() if name})


def including_sources(headers, database, build_dir):
    """For each header, one file of the database that includes it: the .cpp of the same
    name when there is one, else the first that Ninja's dependency log names."""
    def module(path):  # src/cpp/usd, src/plugins/http, tests/usd
        parts = path.relative_to(REPO).parts
        return parts[:3] if parts[0] == "src" else parts[:2]

    by_stem = {}
    for source in database:
        by_stem.setdefault(source.stem, []).append(source)
    chosen, unresolved = set(), []
    for header in headers:
        same_name = [source for source in by_stem.get(header.stem, []) if module(source) == module(header)]
        if same_name:
            chosen.add(same_name[0])
        else:
            unresolved.append(header)
    if unresolved and (build_dir / "build.ninja").is_file():
        output_to_source = {}
        for source, entry in database.items():
            if "output" in entry:
                output_to_source[entry["output"]] = source
        ninja = cache_value(build_dir, "CMAKE_MAKE_PROGRAM") or shutil.which("ninja") or "ninja"
        deps = subprocess.run([ninja, "-C", str(build_dir), "-t", "deps"], capture_output=True, text=True).stdout
        wanted = {str(header): header for header in unresolved}
        current = None
        for line in deps.splitlines():
            if line and not line[0].isspace():
                current = output_to_source.get(line.split(":", 1)[0])
            elif current and line.strip():
                dependency = str(Path(build_dir, line.strip()).resolve())
                header = wanted.pop(dependency, None)
                if header:
                    chosen.add(current)
                if not wanted:
                    break
        unresolved = list(wanted.values())
    for header in unresolved:
        warn(f"{header.relative_to(REPO)}: no file of this build includes it, so it isn't checked")
    return chosen


def in_checked_dirs(path):
    return any(path.is_relative_to(REPO / name) for name in CHECKED_DIRS)


def select(args, database):
    """The files to run clang-tidy on, and the headers whose findings are shown."""
    if args.all:
        return sorted(database), None
    if args.files:
        paths = [path.resolve() for path in args.files]
        missing = [path for path in paths if not path.is_file()]
        if missing:
            fail(f"No such file: {', '.join(map(str, missing))}")
        report_headers = None
    else:
        changed = changed_files(args.base)
        configs = [path for path in changed if path.name == ".clang-tidy"]
        if configs:
            # A check added or changed applies to files the branch doesn't touch too.
            names = ", ".join(str(path.relative_to(REPO)) for path in configs)
            print(f"The branch changes {names}: every file is checked.")
            return sorted(database), None
        paths = [path for path in changed if in_checked_dirs(path) and path.is_file()]
        report_headers = [path for path in paths if path.suffix in HEADER_SUFFIXES]
    sources, headers = set(), []
    for path in paths:
        if path.suffix in SOURCE_SUFFIXES:
            if path in database:
                sources.add(path)
            else:
                warn(f"{path.relative_to(REPO) if path.is_relative_to(REPO) else path}: "
                     "not built in this build folder, so it isn't checked")
        elif path.suffix in HEADER_SUFFIXES:
            headers.append(path)
    sources |= including_sources(headers, database, args.build_dir)
    return sorted(sources), report_headers


def posix_regex(text):
    """`text` as a literal in LLVM's (POSIX extended) regular expressions."""
    return re.sub(r"([.^$|()\[\]{}*+?\\])", r"\\\1", text)


def header_filter(report_headers):
    if report_headers is None:
        roots = "|".join(posix_regex(name) for name in CHECKED_DIRS)
        return f"^{posix_regex(REPO.as_posix())}/({roots})/"
    if not report_headers:
        return "^$"  # no header: a path is never empty
    return "^(" + "|".join(posix_regex(path.as_posix()) for path in report_headers) + ")$"


# --- Running it ---------------------------------------------------------------

def check(clang_tidy, database_dir, arguments, source):
    result = subprocess.run([str(clang_tidy), "-p", str(database_dir), "--quiet", *arguments, str(source)],
                            capture_output=True, text=True, errors="replace")
    return source, result.returncode, result.stdout + result.stderr


def annotation(first_line):
    """A finding's first line as a GitHub Actions error annotation (workflow commands)."""
    match = DIAGNOSTIC.match(first_line)
    path = Path(match.group("path"))
    if path.is_relative_to(REPO):
        path = path.relative_to(REPO)
    message = first_line[match.end():]
    title = "clang-tidy"
    checks = re.search(r" \[([^\]]+)\]$", message)
    if checks:
        message = message[:checks.start()]
        title = checks.group(1).split(",")[0]

    def escape(text, property_value=False):
        text = text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
        return text.replace(":", "%3A").replace(",", "%2C") if property_value else text

    return (f"::error file={escape(path.as_posix(), True)},line={match.group('line')},"
            f"col={match.group('column')},title={escape(title, True)}::{escape(message)}")


def diagnostics(output):
    """clang-tidy's output as diagnostics: a warning or error with the lines and notes after it."""
    blocks, block = [], None
    for line in output.splitlines():
        if CHATTER.match(line):
            continue
        match = DIAGNOSTIC.match(line)
        if match and match.group("kind") != "note":
            block = [line]
            blocks.append(block)
        elif block is not None:
            block.append(line)
    return blocks


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    args.build_dir = args.build_dir.resolve()
    clang_tidy = find_clang_tidy(args.clang_tidy)
    major, minor = clang_tidy_version(clang_tidy)
    if major < MINIMUM_VERSION:
        fail(f"{clang_tidy} is clang-tidy {major}.{minor}; .clang-tidy needs {MINIMUM_VERSION} or later "
             "(ExcludeHeaderFilterRegex). Pass --clang-tidy or set CLANG_TIDY.")
    database = compile_database(args.build_dir)
    if not database:
        fail(f"{args.build_dir}'s compile commands have no file of {' or '.join(CHECKED_DIRS)}/.")
    sources, report_headers = select(args, database)
    if not sources:
        print("No C++ file to check.")
        return 0
    database_dir = write_database(database, args.build_dir)

    arguments = [f"--header-filter={header_filter(report_headers)}"]
    if args.checks:
        arguments.append(f"--checks={args.checks}")
    if MACOS:
        # With the macOS 27 SDK, external/libclang's LLVM 19 gets no NAN or INFINITY from
        # math.h, which libc++'s <complex> uses. Defined here, math.h's own definitions
        # only redefine them, in a system header, where nothing is reported.
        arguments += ['--extra-arg=-DNAN=__builtin_nanf("")', "--extra-arg=-DINFINITY=__builtin_inff()"]

    print(f"clang-tidy {major}.{minor} ({clang_tidy}) on {len(sources)} file(s), {args.jobs} at a time", flush=True)
    interactive = sys.stdout.isatty()
    seen, findings, failed = set(), [], []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        futures = [pool.submit(check, clang_tidy, database_dir, arguments, source) for source in sources]
        for done, future in enumerate(concurrent.futures.as_completed(futures), 1):
            source, returncode, output = future.result()
            if returncode != 0:
                failed.append(source)
            for block in diagnostics(output):
                if block[0] not in seen:  # a header's finding comes once for each file including it
                    seen.add(block[0])
                    findings.append(block)
            if interactive:
                print(f"\r[{done}/{len(sources)}]", end="", flush=True)
    if interactive:
        print()

    findings.sort(key=lambda block: block[0])
    for block in findings:
        print("\n".join(block))
    if args.github:
        for block in findings:
            print(annotation(block[0]))
    errors = sum(1 for block in findings if DIAGNOSTIC.match(block[0]).group("kind") == "error")
    print(f"{len(findings)} finding(s), {errors} of them error(s), in {len(sources)} file(s) checked")
    if failed and not errors:
        # clang-tidy failed without a diagnostic we kept: show what it said.
        for source in failed[:3]:
            print(check(clang_tidy, database_dir, arguments, source)[2])
        print(f"clang-tidy failed on {len(failed)} file(s)")
    return 1 if failed or errors else 0


if __name__ == "__main__":
    sys.exit(main())
