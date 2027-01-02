"""Runs frame_check.py in a build of usdcc, and compares its frames with an earlier run's.

    python tools/viewport_frames/run.py --exe <path to usdcc> --name <folder> [--against <folder>]

Run it with a build from before a change as `--name before`, then with one that has the change
as `--name after --against before`.

usdcc must start as it does for any check: OpenUSD's libraries and plugins found (PATH or
LD_LIBRARY_PATH, PXR_PLUGINPATH_NAME) and Qt's beside the program. This script adds only
what the check needs: a test profile (USDCC_TEST_PROFILE, never the real one) and the check's
own variables. The viewport draws on screen, so an offscreen QT_QPA_PLATFORM is cleared (in
WSL, set it to xcb). See README.md.
"""

import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def take_frames(exe, out, stage, profile, timeout, no_ocio):
    os.makedirs(out, exist_ok=True)
    for entry in os.listdir(out):
        if entry.endswith(".png") or entry == "result.json":
            os.remove(os.path.join(out, entry))
    env = dict(os.environ)
    if env.get("QT_QPA_PLATFORM", "").startswith("offscreen"):  # the viewport must draw on screen
        env.pop("QT_QPA_PLATFORM")
    env["USDCC_TEST_PROFILE"] = profile
    env["VIEWPORT_FRAMES_OUT"] = out
    env["VIEWPORT_FRAMES_STAGE"] = stage
    if no_ocio:  # a config that isn't there: no OCIO, Hydra's sRGB encode and Raw
        env["OCIO"] = os.path.join(out, "no-such-config.ocio")
    command = [exe, "--no-startup-scripts", "--script", os.path.join(HERE, "frame_check.py")]
    try:
        code = subprocess.run(command, env=env, timeout=timeout).returncode
    except subprocess.TimeoutExpired:
        print(f"{out}: timed out after {timeout} s")
        return False
    result = os.path.join(out, "result.json")
    if not os.path.exists(result):
        print(f"{out}: no result.json (exit {code})")
        return False
    with open(result) as f:
        text = f.read()
    if '"error"' in text or "NOT FOUND" in text:
        print(text)
        return False
    print(f"{out}: done (exit {code})", flush=True)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True, help="the usdcc program to run")
    parser.add_argument("--name", required=True, help="the folder in --out for this run's frames")
    parser.add_argument("--against", help="the folder of an earlier run to compare with")
    parser.add_argument("--out", default=os.path.join(tempfile.gettempdir(), "usdcc_viewport_frames"))
    parser.add_argument("--stage", default=os.path.join(HERE, "frames_stage.usda"))
    parser.add_argument("--profile", default="viewportframes", help="USDCC_TEST_PROFILE (default viewportframes)")
    parser.add_argument("--timeout", type=int, default=420, help="seconds for the run")
    parser.add_argument("--no-ocio", action="store_true", help="run without an OCIO config (sRGB)")
    args = parser.parse_args()
    out = os.path.join(args.out, args.name)
    if not take_frames(args.exe, out, args.stage, args.profile, args.timeout, args.no_ocio):
        return 1
    if not args.against:
        return 0
    compare = [sys.executable, os.path.join(HERE, "compare_frames.py"), os.path.join(args.out, args.against), out,
               os.path.join(args.out, f"{args.against}_{args.name}_diff")]
    return subprocess.run(compare).returncode


if __name__ == "__main__":
    sys.exit(main())
