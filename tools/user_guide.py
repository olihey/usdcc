"""Makes the user guide (docs/USER_GUIDE.md): its screenshots, taken in the built app, and its site.

    python tools/user_guide.py screenshots   # docs/user/pages/images/*.png, from the app
    python tools/user_guide.py build         # the site, into docs/user/site
    python tools/user_guide.py serve         # the site at http://127.0.0.1:8000, rebuilt on a change

`screenshots` starts the usdcc that tools/build.py built, with a profile of its own
(USDCC_TEST_PROFILE) and no plugins or startup scripts, and runs docs/user/screenshots.py in
it; the app quits when the pictures are written. It needs a display the viewport can draw
on, but nothing has to be in front: the pictures are the window's own (usdcc.app.grab_window()).

`build` and `serve` run MkDocs at the versions docs/user/requirements.txt pins: through uv
when there is one on PATH, else the mkdocs of the Python that runs this script
(`pip install -r docs/user/requirements.txt`).

Standard library only.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import CONFIGURATIONS, MACOS, REPO, WINDOWS, cache_value, fail, run  # noqa: E402
import build  # noqa: E402

GUIDE = REPO / "docs/user"
IMAGES = GUIDE / "pages/images"
SCRIPT = GUIDE / "screenshots.py"
PROFILE = "userguide"


def screenshots(args):
    exe = build.executable(args.configuration)
    if not exe.exists():
        fail(f"{exe} isn't built; run tools/build.py first.")
    environment = dict(os.environ)
    environment["USDCC_TEST_PROFILE"] = PROFILE
    environment["USDCC_GUIDE_IMAGES"] = str(IMAGES)
    environment["USDCC_GUIDE_REPO"] = str(REPO)
    if args.only:
        environment["USDCC_GUIDE_ONLY"] = ",".join(args.only)
    # As tools/build.py launches it: USD's libraries and plugins aren't beside a build's usdcc.
    usd_install = cache_value(build.BUILD_DIR, "USD_INSTALL")
    if usd_install:
        if not MACOS:
            variable = "PATH" if WINDOWS else "LD_LIBRARY_PATH"
            folders = [os.path.join(usd_install, "lib")] + ([os.path.join(usd_install, "bin")] if WINDOWS else [])
            environment[variable] = os.pathsep.join(folders + [environment.get(variable, "")]).rstrip(os.pathsep)
        environment["PXR_PLUGINPATH_NAME"] = os.path.join(usd_install, "plugin", "usd")
    IMAGES.mkdir(parents=True, exist_ok=True)
    report = IMAGES / ".screenshots.log"
    report.unlink(missing_ok=True)
    command = [str(exe), "--no-startup-scripts", "--no-plugins", "--script", str(SCRIPT)]
    print("Taking the screenshots in", exe)
    try:
        subprocess.run(command, env=environment, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        fail(f"usdcc was still running after {args.timeout} s; it was stopped.")
    # The script's own account: the app's exit code says nothing about the pictures.
    text = report.read_text(encoding="utf-8") if report.exists() else ""
    report.unlink(missing_ok=True)
    print(text, end="")
    if "done" not in text.splitlines()[-1:]:
        fail("The screenshots weren't all taken.")


def mkdocs(arguments):
    requirements = GUIDE / "requirements.txt"
    if shutil.which("uvx"):
        command = ["uvx", "--with-requirements", requirements, "mkdocs"]
    else:
        command = [sys.executable, "-m", "mkdocs"]
    run(command + arguments + ["--config-file", GUIDE / "mkdocs.yml"])


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    shots = commands.add_parser("screenshots", help="take the guide's screenshots in the built app")
    shots.add_argument("--configuration", choices=CONFIGURATIONS, default="RelWithDebInfo",
                       help="the build to run (default: RelWithDebInfo)")
    shots.add_argument("--only", action="append", metavar="NAME",
                       help="take only this picture (its file's name without .png), repeatable")
    shots.add_argument("--timeout", type=int, default=300, help="seconds to give the app (default: 300)")
    commands.add_parser("build", help="build the site into docs/user/site")
    commands.add_parser("serve", help="serve the site locally, rebuilding it on a change")
    args = parser.parse_args()
    if args.command == "screenshots":
        screenshots(args)
    elif args.command == "build":
        mkdocs(["build", "--clean"])
    else:
        mkdocs(["serve"])


if __name__ == "__main__":
    main()
