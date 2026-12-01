#!/usr/bin/env python3
"""Builds the wheel of usdcc_peers (src/usdcc_peers: the Peers protocol for other programs,
the hub and the relay, docs/PEERS.md section 9) that a release attaches, and checks it.

  python tools/ci/peers_wheel.py --version 26.12.1 --out <folder> [--no-check] [--github-output]

Into `--out` goes usdcc_peers-<version>-py3-none-any.whl, pure Python, so one for every
platform. Its version is the release's, as pip writes it: 26.12.1-beta.1 is 26.12.1b1 in the
file's name, and `usdcc_peers.__version__` says it as usdcc does. From the release it installs
with

  pip install https://github.com/<owner>/<repo>/releases/download/<tag>/usdcc_peers-<version>-py3-none-any.whl

The check installs the wheel into a new environment, with websockets and PyNaCl from PyPI,
and from outside the repo imports it, compares its version and starts `usdcc-relay` and
`usdcc-hub` far enough to print their help. The repo's files aren't touched: the package is
built from a copy.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from _common import REPO, WINDOWS, copy_file, copy_tree, fail, report, run  # noqa: E402

SOURCE = REPO / "src/usdcc_peers"
PACKAGE = "usdcc_peers"
SCRIPTS = ("usdcc-relay", "usdcc-hub")
_VERSION_LINE = re.compile(r'^__version__ = "[^"\n]*"$', re.MULTILINE)


def _stage(folder, version):
    """A copy of the package to build from, with the release's version and the licence."""
    folder.mkdir(parents=True)
    for name in ("pyproject.toml", "README.md"):
        copy_file(SOURCE / name, folder / name)
    copy_file(REPO / "LICENSE", folder / "LICENSE")
    copy_tree(SOURCE / PACKAGE, folder / PACKAGE, exclude_dirs=["__pycache__"])
    init = folder / PACKAGE / "__init__.py"
    text = init.read_text(encoding="utf-8")
    stamped, count = _VERSION_LINE.subn(f'__version__ = "{version}"', text)
    if count != 1:
        fail(f"No single `__version__ = \"...\"` line in {SOURCE / PACKAGE / '__init__.py'}")
    init.write_text(stamped, encoding="utf-8", newline="\n")


def build(version, out_dir):
    """Builds the wheel into `out_dir` and returns its path."""
    out_dir.mkdir(parents=True, exist_ok=True)
    for old in out_dir.glob(f"{PACKAGE}-*.whl"):
        old.unlink()
    with tempfile.TemporaryDirectory(prefix="usdcc_peers_wheel_") as temp:
        stage = Path(temp) / "source"
        _stage(stage, version)
        run([sys.executable, "-m", "pip", "wheel", "--quiet", "--no-deps", "--wheel-dir", out_dir, stage])
    wheels = sorted(out_dir.glob(f"{PACKAGE}-*.whl"))
    if len(wheels) != 1:
        fail(f"Expected one wheel in {out_dir}, found {[wheel.name for wheel in wheels]}")
    wheel = wheels[0]
    if not wheel.name.endswith("-py3-none-any.whl"):
        fail(f"{wheel.name} isn't a pure Python wheel")
    with zipfile.ZipFile(wheel) as archive:
        names = archive.namelist()
    for needed in (f"{PACKAGE}/__init__.py", f"{PACKAGE}/relay.py", f"{PACKAGE}/hub.py"):
        if needed not in names:
            fail(f"{wheel.name} has no {needed}")
    if not any(name.endswith(".dist-info/licenses/LICENSE") for name in names):
        fail(f"{wheel.name} has no licence")
    return wheel


def check(wheel, version):
    """Installs `wheel` into a new environment and starts what it installs, away from the repo."""
    with tempfile.TemporaryDirectory(prefix="usdcc_peers_check_") as temp:
        venv = Path(temp) / "venv"
        run([sys.executable, "-m", "venv", venv])
        bin_dir = venv / ("Scripts" if WINDOWS else "bin")
        python = bin_dir / ("python.exe" if WINDOWS else "python")
        run([python, "-m", "pip", "install", "--quiet", "--disable-pip-version-check", wheel])
        script = (f"import {PACKAGE}, {PACKAGE}.relay, {PACKAGE}.hub\n"
                  f"print({PACKAGE}.__version__)\nprint({PACKAGE}.__file__)\n")
        # -I: nothing from the folder it runs in or from PYTHONPATH.
        lines = subprocess.run([str(python), "-I", "-c", script], cwd=temp, check=True, text=True,
                               stdout=subprocess.PIPE).stdout.split("\n")
        if lines[0] != version:
            fail(f"The installed {PACKAGE} is version '{lines[0]}', not '{version}'")
        if venv.resolve() not in Path(lines[1]).resolve().parents:
            fail(f"{PACKAGE} was imported from {lines[1]}, not from the wheel's install")
        for name in SCRIPTS:
            program = bin_dir / (f"{name}.exe" if WINDOWS else name)
            text = subprocess.run([str(program), "--help"], cwd=temp, check=True, text=True,
                                  stdout=subprocess.PIPE).stdout
            if "--port" not in text:
                fail(f"{name} --help doesn't say what it takes:\n{text}")
        print(f"Installed and started: {PACKAGE} {lines[0]}, {', '.join(SCRIPTS)}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True, help="the release's version, such as 26.12.1")
    parser.add_argument("--out", required=True, type=Path, help="the folder the wheel goes into")
    parser.add_argument("--no-check", action="store_true", help="don't install the wheel to check it")
    parser.add_argument("--github-output", action="store_true", help="give the wheel's path to the workflow")
    args = parser.parse_args()

    wheel = build(args.version, args.out.resolve())
    if not args.no_check:
        check(wheel, args.version)
    report({"wheel": wheel.as_posix(), "name": wheel.name}, github_output=args.github_output)


if __name__ == "__main__":
    main()
