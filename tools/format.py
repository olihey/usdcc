"""Formats usdcc's C++ with clang-format and the root .clang-format, or checks it is (#234).

Without files, it takes those this branch changes against master: committed, staged,
unstaged or new. A branch that changes .clang-format or .clang-format-ignore has every
file taken. .clang-format-ignore leaves out vendored and generated code.

    python tools/format.py                        # format what this branch changes
    python tools/format.py --check                # only say what isn't formatted (CI)
    python tools/format.py src/cpp/usd/src/stage.cpp
    python tools/format.py --all                  # every file of src/, tests/ and tools/

The clang-format is the one .clang-format is pinned to, VERSION, as CI runs it: other
versions format a little differently. It is taken from --clang-format, $CLANG_FORMAT or
PATH; `pip install clang-format==22.1.8` installs it.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import REPO, fail

VERSION = "22.1.8"
SUFFIXES = (".cpp", ".cc", ".cxx", ".mm", ".h", ".hpp", ".hxx", ".inl")
# usdcc's own code; .clang-format-ignore takes out what in it isn't.
FORMATTED_DIRS = ("src", "tests", "tools")
CONFIG_FILES = (".clang-format", ".clang-format-ignore")


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("files", nargs="*", type=Path, help="files to format")
    parser.add_argument(
        "--all", action="store_true", help="every file of src/, tests/ and tools/"
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="change nothing: fail if a file isn't formatted",
    )
    parser.add_argument(
        "--base",
        help="what the branch is compared with (default: its merge base with master)",
    )
    parser.add_argument("--clang-format", type=Path, help="the clang-format to run")
    parser.add_argument(
        "--any-version",
        action="store_true",
        help=f"run a clang-format other than {VERSION}",
    )
    parser.add_argument(
        "--jobs", type=int, default=os.cpu_count() or 2, help="files at a time"
    )
    return parser.parse_args(argv)


def git(*arguments):
    result = subprocess.run(
        ["git", *arguments], cwd=REPO, check=False, capture_output=True, text=True
    )
    return result.stdout if result.returncode == 0 else None


def find_clang_format(given):
    for candidate in (
        given,
        os.environ.get("CLANG_FORMAT"),
        shutil.which("clang-format"),
    ):
        if candidate and Path(candidate).is_file():
            return Path(candidate)
    fail(
        f"No clang-format: `pip install clang-format=={VERSION}`, or pass --clang-format or set CLANG_FORMAT."
    )


def version_of(clang_format):
    output = subprocess.run(
        [str(clang_format), "--version"], check=False, capture_output=True, text=True
    ).stdout
    match = re.search(r"version (\d+\.\d+\.\d+)", output)
    return match.group(1) if match else output.strip()


def formatted(path):
    relative = path.relative_to(REPO)
    return (
        relative.parts[0] in FORMATTED_DIRS
        and path.suffix in SUFFIXES
        and path.is_file()
    )


def every_file():
    listed = git("ls-files", "--", *FORMATTED_DIRS) or ""
    return [REPO / name for name in listed.splitlines()]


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
    names = set((changed + untracked).splitlines())
    if names & set(CONFIG_FILES):
        print("The branch changes the clang-format config: every file is taken.")
        return every_file()
    return [REPO / name for name in sorted(names) if name]


def run(clang_format, check, paths):
    command = (
        [str(clang_format), "--dry-run", "-Werror"]
        if check
        else [str(clang_format), "-i"]
    )
    result = subprocess.run(
        [*command, *map(str, paths)],
        cwd=REPO,
        check=False,
        capture_output=True,
        text=True,
    )
    return result.returncode, result.stderr


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    clang_format = find_clang_format(args.clang_format)
    version = version_of(clang_format)
    if version != VERSION and not args.any_version:
        fail(
            f"{clang_format} is clang-format {version}; .clang-format is pinned to {VERSION} "
            f"(`pip install clang-format=={VERSION}`). --any-version runs it anyway."
        )
    if args.files:
        paths = [path.resolve() for path in args.files]
    elif args.all:
        paths = every_file()
    else:
        paths = changed_files(args.base)
    paths = sorted(path for path in paths if formatted(path))
    if not paths:
        print("No C++ file to format.")
        return 0

    verb = "Checking" if args.check else "Formatting"
    print(f"{verb} {len(paths)} file(s) with clang-format {version}", flush=True)
    batches = [paths[i : i + 50] for i in range(0, len(paths), 50)]
    failed, messages = False, []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
        for returncode, stderr in pool.map(
            lambda batch: run(clang_format, args.check, batch), batches
        ):
            failed |= returncode != 0
            if stderr.strip():
                messages.append(stderr.rstrip())
    for message in messages:
        print(message)
    if args.check and failed:
        unformatted = sorted(
            {
                line.split(":")[0]
                for message in messages
                for line in message.splitlines()
                if ": error: code should be clang-formatted" in line
            }
        )
        print(
            f"{len(unformatted)} file(s) not formatted. Run `python tools/format.py` and commit the result."
        )
        return 1
    if failed:
        print("clang-format failed.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
