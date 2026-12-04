"""Runs frame_check.py in usdcc twice, with the engine and with HVT, and compares the frames.

    python tools/hvt_frames/run.py --exe <path to usdcc> [--out <folder>] [--only engine|hvt]

USDCC_VIEWPORT_HVT chose the path until phase 1's step 7; since then usdcc has only HVT,
and the engine's frames come from a build before it (--only engine), see README.md.

usdcc must start as it does for any check: OpenUSD's libraries and plugins found (PATH or
LD_LIBRARY_PATH, PXR_PLUGINPATH_NAME) and Qt's beside the program. This script adds only
what the check needs: a test profile (USDCC_TEST_PROFILE, never the real one), the check's
own variables and USDCC_VIEWPORT_HVT. The viewport draws on screen, so an offscreen
QT_QPA_PLATFORM is cleared (in WSL, set it to xcb). See README.md.
"""

import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def run_one(exe, name, hvt, out_root, stage, profile, timeout, no_ocio):
    out = os.path.join(out_root, name)
    os.makedirs(out, exist_ok=True)
    for entry in os.listdir(out):
        if entry.endswith(".png") or entry == "result.json":
            os.remove(os.path.join(out, entry))
    env = dict(os.environ)
    if env.get("QT_QPA_PLATFORM", "").startswith("offscreen"):  # the viewport must draw on screen
        env.pop("QT_QPA_PLATFORM")
    env["USDCC_TEST_PROFILE"] = profile
    env["HVT_FRAMES_OUT"] = out
    env["HVT_FRAMES_STAGE"] = stage
    if no_ocio:  # a config that isn't there: no OCIO, Hydra's sRGB encode and Raw
        env["OCIO"] = os.path.join(out, "no-such-config.ocio")
    if hvt:
        env["USDCC_VIEWPORT_HVT"] = "1"
    else:
        env.pop("USDCC_VIEWPORT_HVT", None)
    command = [exe, "--no-startup-scripts", "--script", os.path.join(HERE, "frame_check.py")]
    print(f"== {name}: {'HVT' if hvt else 'engine'}", flush=True)
    try:
        code = subprocess.run(command, env=env, timeout=timeout).returncode
    except subprocess.TimeoutExpired:
        print(f"{name}: timed out after {timeout} s")
        return False
    result = os.path.join(out, "result.json")
    if not os.path.exists(result):
        print(f"{name}: no result.json (exit {code})")
        return False
    with open(result) as f:
        text = f.read()
    if '"error"' in text or "NOT FOUND" in text:
        print(text)
        return False
    print(f"{name}: done (exit {code})", flush=True)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True, help="the usdcc program to run")
    parser.add_argument("--out", default=os.path.join(tempfile.gettempdir(), "usdcc_hvt_frames"))
    parser.add_argument("--stage", default=os.path.join(HERE, "frames_stage.usda"))
    parser.add_argument("--profile", default="hvtframes", help="USDCC_TEST_PROFILE (default hvtframes)")
    parser.add_argument("--only", choices=("engine", "hvt"), help="run one path; compare if both folders exist")
    parser.add_argument("--timeout", type=int, default=420, help="seconds per run")
    parser.add_argument("--no-ocio", action="store_true", help="run without an OCIO config (sRGB); folders get _srgb")
    parser.add_argument("--no-compare", action="store_true", help="only make the frames (compare them elsewhere)")
    parser.add_argument("--only-outline", action="store_true",
                        help="phase 3's outline frames only, in the HVT run, and outline_check.py on them")
    args = parser.parse_args()
    if args.only_outline:
        os.environ["HVT_FRAMES_ONLY"] = "outline"
        out = os.path.join(args.out, "outline")
        if not run_one(args.exe, "outline", True, args.out, args.stage, args.profile, args.timeout, args.no_ocio):
            return 1
        return subprocess.run([sys.executable, os.path.join(HERE, "outline_check.py"), out]).returncode

    ok = True
    suffix = "_srgb" if args.no_ocio else ""
    for name, hvt in (("engine", False), ("hvt", True)):
        if args.only and args.only != name:
            continue
        ok = run_one(args.exe, name + suffix, hvt, args.out, args.stage, args.profile, args.timeout, args.no_ocio) and ok
    engine, hvt = os.path.join(args.out, "engine" + suffix), os.path.join(args.out, "hvt" + suffix)
    if ok and not args.no_compare and all(os.path.exists(os.path.join(d, "result.json")) for d in (engine, hvt)):
        compare = [sys.executable, os.path.join(HERE, "compare_frames.py"), engine, hvt, os.path.join(args.out, "diff" + suffix)]
        ok = subprocess.run(compare).returncode == 0 and ok
    # Phase 2's effects, each against the frame without, and phase 3's outline, HVT's against
    # SelectionOverlay's, in the HVT run (none in older builds).
    if ok and not args.no_compare and os.path.exists(os.path.join(hvt, "result.json")):
        for check in ("effects_check.py", "outline_check.py"):
            code = subprocess.run([sys.executable, os.path.join(HERE, check), hvt]).returncode
            ok = code in (0, 2) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
