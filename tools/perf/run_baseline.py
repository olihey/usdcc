"""Runs tools/perf/drive_app.py in the real app on each test stage, several times, and
prints the median of each action (docs/PERFORMANCE_BASELINE.md).

    python3 tools/perf/run_baseline.py --stages <folder of make_stages.py> --out <folder>
        [--runs 3] [--platform offscreen|cocoa|xcb|windows] [--only deep_100k,anim_1000]
        [--profile "open stage"] [--app <usdcc executable>]

Each run starts a fresh app on a fresh copy of the stage (the run deletes prims and
saves), with a test profile (USDCC_TEST_PROFILE=perf-baseline, whose data folders are
wiped first, so no session or layout carries over), no startup scripts, no plugins and no
editor link. `--platform offscreen` has no viewport rendering (Hydra needs a real
window); `cocoa` (macOS) shows the window and includes viewport frames.

Writes <out>/<stage>__<platform>__<run>.json per run and <out>/summary-<platform>.json
and .md with the medians. With --profile, each run samples that action with macOS
`sample` (<out>/<stage>__<platform>__<run>.<action>.sample.txt).

Needs PXR_PLUGINPATH_NAME for OpenUSD's plugins when the app needs it (macOS dev builds):
it is passed through from the environment.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROFILE = "perf-baseline"
METRICS = ("busy", "sync", "cpu", "latency", "per_step", "max_step", "over_16ms")


def default_app() -> Path:
    if sys.platform == "darwin":
        return ROOT / "build/src/cpp/app/usdcc.app/Contents/MacOS/usdcc"
    if sys.platform == "win32":
        return ROOT / "build/src/cpp/app/usdcc.exe"
    return ROOT / "build/src/cpp/app/usdcc"


def wipe_profile() -> None:
    """The test profile's data folders (Qt's test-mode standard paths)."""
    home = Path.home() / ".qttest"
    for folder in (home / "Library/Application Support", home / "Library/Preferences",
                   home / "share", home / "config", home / "cache"):
        target = folder / f"usdcc-test-{PROFILE}"
        if target.exists():
            shutil.rmtree(target)


def run_once(app: Path, stage: Path, out: Path, platform: str, profile: str, skip: str, timeout: float) -> dict:
    work = out.parent / "work"
    work.mkdir(parents=True, exist_ok=True)
    copy = work / f"{out.stem}{stage.suffix}"
    shutil.copyfile(stage, copy)
    wipe_profile()
    env = dict(os.environ, USDCC_TEST_PROFILE=PROFILE, QT_QPA_PLATFORM=platform,
               PYTHONDONTWRITEBYTECODE="1", PERF_STAGE=str(copy), PERF_OUT=str(out))
    if profile:
        env["PERF_PROFILE"] = profile
    else:
        env.pop("PERF_PROFILE", None)
    env["PERF_SKIP"] = skip
    cmd = [str(app), "--no-startup-scripts", "--no-plugins", "--no-editor-link",
           "--script", str(ROOT / "tools/perf/drive_app.py")]
    log = out.with_suffix(".log")
    start = time.perf_counter()
    with open(log, "w") as handle:
        code = subprocess.run(cmd, env=env, stdout=handle, stderr=subprocess.STDOUT, timeout=timeout,
                              check=False).returncode
    took = time.perf_counter() - start
    data = json.loads(out.read_text()) if out.exists() else {"actions": [], "notes": ["no output"]}
    data["exit_code"] = code
    data["run_seconds"] = took
    out.write_text(json.dumps(data, indent=1))
    copy.unlink(missing_ok=True)
    return data


def medians(runs: list[dict]) -> list[dict]:
    names: list[str] = []
    for run in runs:
        for action in run["actions"]:
            if action["name"] not in names:
                names.append(action["name"])
    table = []
    for name in names:
        rows = [a for run in runs for a in run["actions"] if a["name"] == name]
        entry = {"name": name, "n": len(rows)}
        for key in METRICS:
            values = [r[key] for r in rows if key in r]
            if values:
                entry[key] = statistics.median(values)
                entry[key + "_all"] = values
        for key in ("rows", "selected", "prims"):
            if rows and key in rows[0]:
                entry[key] = rows[0][key]
        table.append(entry)
    return table


def ms(value: float | None) -> str:
    if value is None:
        return "–"
    value *= 1000
    return f"{value:,.0f}" if value >= 10 else f"{value:.1f}"


def markdown(summary: dict) -> str:
    lines = []
    for stage, data in summary["stages"].items():
        lines.append(f"### {stage} ({summary['platform']}, median of {data['runs']} runs, "
                     f"peak RSS {data['peak_rss_mb']:.0f} MB)\n")
        lines.append("| Action | busy ms | sync ms | CPU ms | done after ms | per step ms | worst step ms | steps > 16.7 ms |")
        lines.append("|---|---:|---:|---:|---:|---:|---:|---:|")
        for a in data["actions"]:
            over = a.get("over_16ms")
            paced = "per_step" in a  # its wall time is the 1/60 s pacing, not work
            sync = None if paced else a.get("sync")
            latency = None if paced else a.get("latency")
            lines.append(f"| {a['name']} | {ms(a.get('busy'))} | {ms(sync)} | {ms(a.get('cpu'))} | "
                         f"{ms(latency)} | {ms(a.get('per_step'))} | {ms(a.get('max_step'))} | "
                         f"{'–' if over is None else f'{over:.0f}'} |")
        if data["notes"]:
            lines.append("")
            lines += [f"- {n.strip().splitlines()[-1]}" for n in data["notes"] if "Traceback" in n]
            lines += [f"- {n}" for n in data["notes"] if n.startswith("skipped")]
        lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--stages", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--only", default="")
    parser.add_argument("--profile", default="", help="action names to sample (macOS), separated by \"|\"")
    parser.add_argument("--app", type=Path, default=default_app())
    parser.add_argument("--timeout", type=float, default=3600)
    parser.add_argument("--skip", default="", help="action names not to run, separated by \"|\"")
    parser.add_argument("--report", type=Path, help="only print the table of an existing summary-*.json")
    parser.add_argument("--summarize", action="store_true",
                        help="don't run: take the medians of the run files already in --out")
    args = parser.parse_args()
    if args.report:
        print(markdown(json.loads(args.report.read_text())))
        return 0
    if not args.stages or not args.out:
        parser.error("--stages and --out are needed")

    args.out.mkdir(parents=True, exist_ok=True)
    stages = sorted(args.stages.glob("*.usd*"))
    if args.only:
        wanted = set(args.only.split(","))
        stages = [s for s in stages if s.stem in wanted]
    summary = {"platform": args.platform, "app": str(args.app), "stages": {}}
    for stage in stages:
        runs = []
        if args.summarize:
            runs = [json.loads(f.read_text()) for f in sorted(args.out.glob(f"{stage.stem}__{args.platform}__*.json"))]
            if not runs:
                continue
        for n in range(1, 0 if args.summarize else args.runs + 1):
            out = args.out / f"{stage.stem}__{args.platform}__{n}.json"
            data = run_once(args.app, stage, out, args.platform, args.profile, args.skip, args.timeout)
            print(f"{stage.stem} run {n}: {len(data['actions'])} actions, exit {data['exit_code']}, "
                  f"{data['run_seconds']:.0f} s", flush=True)
            runs.append(data)
        summary["stages"][stage.stem] = {
            "runs": len(runs),
            "peak_rss_mb": statistics.median(r.get("peak_rss_mb", 0) for r in runs),
            "notes": sorted({n for r in runs for n in r.get("notes", [])}),
            "actions": medians(runs),
        }
    name = f"summary-{args.platform}" + (f"-{'_'.join(sorted(args.only.split(',')))}" if args.only else "")
    (args.out / f"{name}.json").write_text(json.dumps(summary, indent=1))
    text = markdown(summary)
    (args.out / f"{name}.md").write_text(text)
    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
