"""Sums a macOS `sample` report (from run_baseline.py --profile) by owner and by usdcc frame.

    python3 tools/perf/sample_report.py <file>.sample.txt [--thread main] [--top 25] [--skip-idle]

For each sample on the thread, the leaf frame's library says who spent it:
usdcc (the app and libusdcc_*), OpenUSD (libusd_*), Qt (libQt6*), Python, or the system.
Each sample is also charged to the deepest usdcc frame on its stack (with file:line), which
shows which of usdcc's functions led to the time, whoever spent it; samples with no usdcc
frame below the event loop's own (`main`, the Python driver) are "outside usdcc".

Idle samples (the event loop waiting: poll, nanosleep, kevent, mach_msg) are dropped with
--skip-idle, so the shares are of the time the thread worked.
"""

from __future__ import annotations

import argparse
import re
import sys
from collections import Counter
from pathlib import Path

LINE = re.compile(r"^(?P<prefix>[\s+!:|]*)(?P<count>\d+)\s+(?P<rest>.*)$")
SYMBOL = re.compile(r"^(?P<symbol>.*?)\s+\(in (?P<lib>[^)]+)\)(?:\s+\+\s+\S+)?(?:\s+\[[^\]]+\])?(?:\s+(?P<loc>\S+:\d+))?\s*$")
IDLE = ("poll", "nanosleep", "__semwait_signal", "kevent", "mach_msg", "__psynch_cvwait", "__workq_kernreturn",
        "__select", "time_sleep", "qt_safe_poll")
DRIVER = ("main.cpp", "QSingleShotTimerFunctor", "_PyEval_EvalFrameDefault")


def owner(lib: str) -> str:
    if lib == "usdcc" or lib.startswith(("libusdcc", "usdcc")):
        return "usdcc"
    if lib.startswith("libusd_") or lib.startswith("_") and lib.endswith(".so"):
        return "OpenUSD"
    if lib.startswith(("libQt6", "Qt", "libqt")) or "qtadvanceddocking" in lib:
        return "Qt"
    if "python" in lib.lower() or lib.endswith(".abi3.so") or "shiboken" in lib:
        return "Python"
    if lib.startswith(("libtbb", "libosd", "libMaterialX")):
        return "OpenUSD deps"
    return "system"


def parse_thread(text: str, thread: str) -> list[tuple[int, str, str, str, list]]:
    """The call tree of one thread as (depth, symbol, lib, loc, parent-index list)."""
    lines = text.splitlines()
    start = None
    for i, line in enumerate(lines):
        if not (line.lstrip().split(" ", 1)[0].isdigit() and "Thread_" in line):
            continue
        if (thread == "main" and ("main-thread" in line or "Main Thread" in line)) or (thread != "main" and thread in line):
            start = i
            break
    if start is None:
        raise SystemExit(f"no thread matching {thread!r}")
    nodes = []  # (indent, count, symbol, lib, loc, parent)
    stack: list[int] = []
    first_indent = None
    for line in lines[start + 1:]:
        m = LINE.match(line)
        if not m:
            break
        indent = len(m.group("prefix"))
        if first_indent is None:
            first_indent = indent
        if indent < first_indent:
            break
        rest = m.group("rest")
        s = SYMBOL.match(rest)
        symbol, lib, loc = (s.group("symbol"), s.group("lib"), s.group("loc") or "") if s else (rest, "?", "")
        while stack and nodes[stack[-1]][0] >= indent:
            stack.pop()
        parent = stack[-1] if stack else -1
        nodes.append((indent, int(m.group("count")), symbol, lib, loc, parent))
        stack.append(len(nodes) - 1)
    return nodes


def short(symbol: str) -> str:
    symbol = re.sub(r"pxrInternal_v\d+_\d+_\d+__pxrReserved__::", "", symbol)
    symbol = re.sub(r"\(.*\)( const)?$", "", symbol)
    return symbol[:110]


def report(path: Path, thread: str, top: int, skip_idle: bool) -> str:
    nodes = parse_thread(path.read_text(errors="replace"), thread)
    child_sum = Counter()
    for n in nodes:
        if n[5] >= 0:
            child_sum[n[5]] += n[1]
    by_owner: Counter = Counter()
    by_frame: Counter = Counter()
    by_leaf: Counter = Counter()
    total = 0
    idle = 0
    for i, (indent, count, symbol, lib, loc, parent) in enumerate(nodes):
        self_count = count - child_sum[i]
        if self_count <= 0:
            continue
        if any(symbol.startswith(name) for name in IDLE):
            idle += self_count
            if skip_idle:
                continue
        total += self_count
        by_owner[owner(lib)] += self_count
        by_leaf[(short(symbol), lib)] += self_count
        # The deepest usdcc frame on the stack that isn't the event loop or the driver.
        j = i
        charged = "outside usdcc"
        while j >= 0:
            _, _, sym, lb, lc, par = nodes[j]
            if owner(lb) == "usdcc" and not any(d in (lc or sym) for d in DRIVER) and not sym.startswith("main"):
                charged = f"{short(sym)}  {lc}".strip()
                break
            j = par
        by_frame[charged] += self_count
    out = [f"{path.name}: {total} samples on the {thread} thread" + (f" (idle dropped: {idle})" if skip_idle else ""), ""]
    out.append("Spent in (leaf frame's library):")
    for name, n in by_owner.most_common():
        out.append(f"  {100 * n / max(total, 1):5.1f}%  {name}")
    out.append("")
    out.append("Charged to the deepest usdcc frame:")
    for name, n in by_frame.most_common(top):
        out.append(f"  {100 * n / max(total, 1):5.1f}%  {name}")
    out.append("")
    out.append("Leaf functions:")
    for (name, lib), n in by_leaf.most_common(top):
        out.append(f"  {100 * n / max(total, 1):5.1f}%  {name}  ({lib})")
    return "\n".join(out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="+", type=Path)
    parser.add_argument("--thread", default="main")
    parser.add_argument("--top", type=int, default=25)
    parser.add_argument("--skip-idle", action="store_true")
    args = parser.parse_args()
    for path in args.files:
        print(report(path, args.thread, args.top, args.skip_idle))
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
