#!/usr/bin/env python3
"""Builds the wheel of one of usdcc's Python packages that a release attaches, and checks it.

  python tools/ci/peers_wheel.py --version 26.12.1 --out <folder>
                                 [--package usdcc_peers|usdcc_assetserver] [--tag v26.12.1]
                                 [--repository <owner>/<repo>] [--no-check] [--github-output]

The packages:

  usdcc_peers        src/usdcc_peers: the Peers protocol for other programs, the hub and the
                     relay (docs/done/PEERS.md section 9). The one built when none is named.
  usdcc_assetserver  src/usdcc_assetserver: the asset server (docs/in-progress/ASSET_SERVER.md).
  Python 3.13
                     and up, so this script has to be run with one.

Into `--out` goes <package>-<version>-py3-none-any.whl, pure Python, so one for every
platform. Its version is the release's, as pip writes it: 26.12.1-beta.1 is 26.12.1b1 in the
file's name, and `<package>.__version__` says it as usdcc does. From the release it installs
with

  pip install https://github.com/<owner>/<repo>/releases/download/<tag>/<package>-<version>-py3-none-any.whl

Beside it goes <package>.txt, a requirements file of one line: the package, from that URL. A
wheel's name has to say its version, and this file's doesn't, so it gives the package an
address that stays the same from release to release (docs/RELEASE.md section 4):

  pip install -r https://github.com/<owner>/<repo>/releases/latest/download/<package>.txt

`--tag` is the release's tag where it isn't the version (v26.12.1), and `--repository` is
`GITHUB_REPOSITORY` unless given.

The check installs the wheel into a new environment, through a requirements file of the same
form, with what it needs from PyPI, and from outside the repo imports it, compares its version
and starts its commands (`usdcc-relay` and `usdcc-hub`, or `usdcc-assetserver`) far enough to
print their help. The repo's files aren't touched: the package is built from a copy.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from _common import REPO, WINDOWS, copy_file, copy_tree, fail, report, run  # noqa: E402

# Each package: the modules its wheel must have and import, its commands, each with a word its
# help has to say, and a folder of files that aren't modules, which the wheel must have whole.
PACKAGES = {
    "usdcc_peers": {
        "modules": ("relay", "hub"),
        "scripts": {"usdcc-relay": "--port", "usdcc-hub": "--port"},
    },
    "usdcc_assetserver": {
        "modules": ("api.app", "index.sqlite", "store"),
        "scripts": {"usdcc-assetserver": "serve"},
        "data": "web",
    },
}
_VERSION_LINE = re.compile(r'^__version__ = "[^"\n]*"$', re.MULTILINE)


def _stage(package, folder, version):
    """A copy of the package to build from, with the release's version and the licence."""
    source = REPO / "src" / package
    folder.mkdir(parents=True)
    for name in ("pyproject.toml", "README.md"):
        copy_file(source / name, folder / name)
    copy_file(REPO / "LICENSE", folder / "LICENSE")
    copy_tree(source / package, folder / package, exclude_dirs=["__pycache__"])
    init = folder / package / "__init__.py"
    text = init.read_text(encoding="utf-8")
    stamped, count = _VERSION_LINE.subn(f'__version__ = "{version}"', text)
    if count != 1:
        fail(f"No single `__version__ = \"...\"` line in {source / package / '__init__.py'}")
    init.write_text(stamped, encoding="utf-8", newline="\n")


def build(package, version, out_dir):
    """Builds the wheel into `out_dir` and returns its path."""
    out_dir.mkdir(parents=True, exist_ok=True)
    for old in out_dir.glob(f"{package}-*.whl"):
        old.unlink()
    with tempfile.TemporaryDirectory(prefix=f"{package}_wheel_") as temp:
        stage = Path(temp) / "source"
        _stage(package, stage, version)
        run([sys.executable, "-m", "pip", "wheel", "--quiet", "--no-deps", "--wheel-dir", out_dir, stage])
    wheels = sorted(out_dir.glob(f"{package}-*.whl"))
    if len(wheels) != 1:
        fail(f"Expected one wheel in {out_dir}, found {[wheel.name for wheel in wheels]}")
    wheel = wheels[0]
    if not wheel.name.endswith("-py3-none-any.whl"):
        fail(f"{wheel.name} isn't a pure Python wheel")
    with zipfile.ZipFile(wheel) as archive:
        names = archive.namelist()
    modules = PACKAGES[package]["modules"]
    for needed in (f"{package}/__init__.py", *(f"{package}/{module.replace('.', '/')}.py" for module in modules)):
        if needed not in names:
            fail(f"{wheel.name} has no {needed}")
    if data := PACKAGES[package].get("data"):
        source = REPO / "src" / package
        files = [path.relative_to(source).as_posix() for path in (source / package / data).rglob("*")
                 if path.is_file() and not path.name.startswith(".")]
        missing = sorted(set(files) - set(names))
        if missing or not files:
            fail(f"{wheel.name} has no {', '.join(missing) or data}")
    if not any(name.endswith(".dist-info/licenses/LICENSE") for name in names):
        fail(f"{wheel.name} has no licence")
    return wheel


def _requirement(package, url):
    """Returns the line of a requirements file that installs `package` from the wheel at `url`."""
    return f"{package} @ {url}\n"


def write_requirements(package, wheel, repository, tag):
    """Writes <package>.txt beside `wheel`, naming it in the release `tag`, and returns its path."""
    url = f"https://github.com/{repository}/releases/download/{tag}/{wheel.name}"
    path = wheel.parent / f"{package}.txt"
    path.write_text(_requirement(package, url), encoding="utf-8", newline="\n")
    return path


def check(package, wheel, version):
    """Installs `wheel` into a new environment and starts what it installs, away from the repo."""
    modules = ", ".join([package, *(f"{package}.{module}" for module in PACKAGES[package]["modules"])])
    scripts = PACKAGES[package]["scripts"]
    with tempfile.TemporaryDirectory(prefix=f"{package}_check_") as temp:
        venv = Path(temp) / "venv"
        run([sys.executable, "-m", "venv", venv])
        bin_dir = venv / ("Scripts" if WINDOWS else "bin")
        python = bin_dir / ("python.exe" if WINDOWS else "python")
        # As a release's <package>.txt has it, with the wheel's place on this machine.
        requirements = Path(temp) / f"{package}.txt"
        requirements.write_text(_requirement(package, wheel.as_uri()), encoding="utf-8", newline="\n")
        run([python, "-m", "pip", "install", "--quiet", "--disable-pip-version-check", "-r", requirements])
        script = f"import {modules}\nprint({package}.__version__)\nprint({package}.__file__)\n"
        # -I: nothing from the folder it runs in or from PYTHONPATH.
        lines = subprocess.run([str(python), "-I", "-c", script], cwd=temp, check=True, text=True,
                               stdout=subprocess.PIPE).stdout.split("\n")
        if lines[0] != version:
            fail(f"The installed {package} is version '{lines[0]}', not '{version}'")
        if venv.resolve() not in Path(lines[1]).resolve().parents:
            fail(f"{package} was imported from {lines[1]}, not from the wheel's install")
        for name, word in scripts.items():
            program = bin_dir / (f"{name}.exe" if WINDOWS else name)
            text = subprocess.run([str(program), "--help"], cwd=temp, check=True, text=True,
                                  stdout=subprocess.PIPE).stdout
            if word not in text:
                fail(f"{name} --help doesn't say what it takes:\n{text}")
        print(f"Installed and started: {package} {lines[0]}, {', '.join(scripts)}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--version", required=True, help="the release's version, such as 26.12.1")
    parser.add_argument("--out", required=True, type=Path, help="the folder the wheel goes into")
    parser.add_argument("--package", default="usdcc_peers", choices=sorted(PACKAGES), help="which one (usdcc_peers)")
    parser.add_argument("--tag", help="the release's tag, where it isn't the version (v26.12.1)")
    parser.add_argument("--repository", default=os.environ.get("GITHUB_REPOSITORY") or "olihey/usdcc",
                        help="the repository the release is in, as owner/name (GITHUB_REPOSITORY)")
    parser.add_argument("--no-check", action="store_true", help="don't install the wheel to check it")
    parser.add_argument("--github-output", action="store_true", help="give the files' paths to the workflow")
    args = parser.parse_args()

    wheel = build(args.package, args.version, args.out.resolve())
    requirements = write_requirements(args.package, wheel, args.repository, args.tag or args.version)
    if not args.no_check:
        check(args.package, wheel, args.version)
    report({"wheel": wheel.as_posix(), "name": wheel.name, "requirements": requirements.as_posix(),
            "requirements_name": requirements.name}, github_output=args.github_output)


if __name__ == "__main__":
    main()
