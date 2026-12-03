"""Runs inside usdcc (``--script``) and times common actions on one stage.

Started by tools/perf/run_baseline.py, which sets:

    PERF_STAGE    the stage to open (a fresh copy: the run deletes prims and saves)
    PERF_OUT      the JSON file to write the timings to
    PERF_SAMPLE_SECONDS, PERF_SAMPLE_MS  optional: how long `sample` runs (30) and its
                  interval in ms (1)
    PERF_SKIP     optional: action names not to run, separated by "|". A skipped action has
                  no entry; when "save" is one of them, the stage is closed unsaved at the
                  end, so quitting doesn't stop at the unsaved-edits question
    PERF_PROFILE  optional: action names separated by "|"; each runs under macOS
                  `sample` (output next to PERF_OUT, <run>.<action>.sample.txt)

See docs/PERFORMANCE_BASELINE.md for what is measured and how to read it.

How an action is timed. The action runs from the event loop (a zero-length timer after
the --script run ends, so its edits are ordinary undo steps, not part of the script's
one). Then the event loop is pumped until it has been quiet for SETTLE_QUIET seconds,
longer than the longest debounce in the app (the USDA view's 500 ms), so deferred panel
refreshes, the Outliner's model updates and (on screen) viewport frames are included.

- ``sync``: the call itself, until it returns.
- ``busy``: ``sync`` plus the time spent inside each event-loop pump afterwards: the
  main (UI) thread's work for the action, without the idle waits. This is the number
  the report ranks by.
- ``cpu``: the main thread's CPU time over the same span (``time.thread_time``). Lower
  than ``busy`` when the main thread waits (on TBB workers, the GPU, the disk).
- ``latency``: from the start until the last pump that did work (> 3 ms), i.e. until
  the app was done.

Paced actions (a transform drag, a scrub) do one step per 1/60 s, as mouse moves and a
playing timeline would, and also report the busiest step (``max_step``) and how many
steps went over a 60 Hz frame (``over_16ms``).
"""

from __future__ import annotations

import gc
import json
import math
import os
import resource
import signal
import subprocess
import sys
import time
import traceback
from pathlib import Path

from pxr import Gf, Sdf, Usd, UsdGeom
from PySide6.QtCore import QEvent, QMetaObject, QPointF, Qt, QTimer
from PySide6.QtGui import QAction, QGuiApplication, QMouseEvent, QShortcut
from PySide6.QtWidgets import QApplication, QMenu, QTreeView, QWidget
from usdcc import app, tools, usd

SETTLE_QUIET = 0.7  # s without work before an action counts as done
SETTLE_CAP = 300.0  # s, give up waiting
ACTIVE = 0.003  # s, a pump taking longer than this did work
STEP = 1.0 / 60.0  # s between the steps of a drag or a scrub
STEPS = 100

PANELS = [  # (panel type id, name in the report)
    ("attributes", "Property Sheet"),
    ("dopeSheet", "Dope Sheet"),
    ("curveEditor", "Curve Editor"),
    ("materialEditor", "Material Editor"),
    ("layers", "Layer Editor"),
    ("usda", "USDA view"),
    ("dependencies", "Dependencies"),
    ("schemas", "Schemas"),
    ("validation", "Validation"),
]

pc = time.perf_counter
results: list[dict] = []
notes: list[str] = []
out_path = Path(os.environ["PERF_OUT"])
profile_actions = [n for n in os.environ.get("PERF_PROFILE", "").split("|") if n]
skip_actions = [n for n in os.environ.get("PERF_SKIP", "").split("|") if n]


def pump() -> float:
    t = pc()
    QApplication.processEvents()
    return pc() - t


def settle() -> tuple[float, float]:
    """Pumps until quiet. Returns (busy seconds, seconds until the last busy pump)."""
    start = pc()
    busy = 0.0
    last_active = start
    while True:
        d = pump()
        busy += d
        now = pc()
        if d > ACTIVE:
            last_active = now
        if now - last_active > SETTLE_QUIET or now - start > SETTLE_CAP:
            break
        time.sleep(0.002)
    return busy, last_active - start


def annotate(name: str, **fields) -> None:
    """Adds fields to the entry of the action just measured, by name: a skipped or failed
    action has none, and its fields must not land on the action before it."""
    if results and results[-1]["name"] == name:
        results[-1].update(fields)
        write()


def record(name: str, sync: float, busy: float, cpu: float, latency: float, **extra) -> None:
    entry = {"name": name, "sync": sync, "busy": busy, "cpu": cpu, "latency": latency, **extra}
    results.append(entry)
    write()


def write() -> None:
    usage = resource.getrusage(resource.RUSAGE_SELF)
    rss = usage.ru_maxrss / (1024 * 1024 if sys.platform == "darwin" else 1024)
    out_path.write_text(json.dumps({"stage": os.environ["PERF_STAGE"], "actions": results,
                                    "peak_rss_mb": rss, "notes": notes}, indent=1))


class Sampler:
    """macOS `sample` on this process for the action named in PERF_PROFILE."""

    def __init__(self, name: str):
        seconds = os.environ.get("PERF_SAMPLE_SECONDS", "30")  # sample stops by itself after this
        interval = os.environ.get("PERF_SAMPLE_MS", "1")
        self.proc = None
        if name not in profile_actions or sys.platform != "darwin":
            return
        slug = "".join(c if c.isalnum() else "_" for c in name)
        target = out_path.with_name(f"{out_path.stem}.{slug}.sample.txt")
        self.proc = subprocess.Popen(["sample", str(os.getpid()), seconds, interval, "-mayDie",
                                      "-file", str(target)],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1.0)  # let it attach

    def stop(self) -> None:
        if self.proc:
            self.proc.send_signal(signal.SIGINT)  # sample writes its report when interrupted
            self.proc.wait(120)


def skipped(name: str) -> bool:
    if name not in skip_actions:
        return False
    notes.append(f"skipped: {name}")
    write()
    return True


def measure(name: str, fn, **extra) -> bool:
    """Times fn() plus the work it leaves for the event loop. False when skipped or failed."""
    if skipped(name):
        return False
    settle()
    gc.collect()
    sampler = Sampler(name)
    try:
        c0 = time.thread_time()
        t0 = pc()
        value = fn()
        sync = pc() - t0
        busy, latency = settle()
        cpu = time.thread_time() - c0
    except Exception:  # noqa: BLE001 - a failed action is noted and the run goes on
        notes.append(f"{name}: {traceback.format_exc()}")
        write()
        return False
    finally:
        sampler.stop()
    if isinstance(value, dict):
        extra.update(value)
    record(name, sync, sync + busy, cpu, sync + latency, **extra)
    return True


def measure_paced(name: str, step_fn, steps: int = STEPS, begin=None, end=None) -> bool:
    """step_fn(i) once per 1/60 s; busy is the main thread's work over all steps. False
    when skipped or failed."""
    if skipped(name):
        return False
    settle()
    gc.collect()
    sampler = Sampler(name)
    try:
        c0 = time.thread_time()
        t0 = pc()
        busy = 0.0
        if begin:
            busy += _timed(begin)
        worst = 0.0
        over = 0
        for i in range(steps):
            s0 = pc()
            step_fn(i)
            # Work for this step: the call plus the pumps until the next step is due.
            work = pc() - s0
            while True:
                work += pump()
                if pc() - s0 >= STEP:
                    break
                time.sleep(0.001)
            busy += work
            worst = max(worst, work)
            over += work > STEP + 0.0005
        if end:
            busy += _timed(end)
        more, _latency = settle()
        busy += more
        cpu = time.thread_time() - c0
        wall = pc() - t0
    except Exception:  # noqa: BLE001 - a failed action is noted and the run goes on
        notes.append(f"{name}: {traceback.format_exc()}")
        write()
        return False
    finally:
        sampler.stop()
    record(name, wall, busy, cpu, wall, steps=steps, max_step=worst, over_16ms=over,
           per_step=(busy / steps))
    return True


def _timed(fn) -> float:
    t = pc()
    fn()
    return pc() - t


# ---------------------------------------------------------------- the stage's own choices


def all_prims(stage: Usd.Stage) -> list[Usd.Prim]:
    predicate = Usd.TraverseInstanceProxies(Usd.PrimAllPrimsPredicate)
    return [p for p in Usd.PrimRange(stage.GetPseudoRoot(), predicate) if not p.IsPseudoRoot()]


def choices(stage: Usd.Stage) -> dict:
    """The prim to select and move, and the prims a large delete removes, per test stage."""
    name = Path(os.environ["PERF_STAGE"]).stem.split("__")[0]
    if name == "deep_100k":
        leaves = [p.GetPath() for p in stage.Traverse()
                  if p.GetName().startswith("g6_") and str(p.GetPath()).startswith(("/World/g0_0/", "/World/g0_1/"))]
        return {"one": "/World/g0_3/g1_3/g2_3/g3_3/g4_3/g5_3/g6_3", "delete": leaves}
    if name == "heavy_mesh":
        return {"one": "/World/grid0", "delete": [f"/World/grid{i}" for i in range(4)]}
    if name == "anim_1000":
        return {"one": "/World/anim000", "delete": [f"/World/anim{i:03d}" for i in range(125)]}
    if name == "instancing":
        return {"one": "/World/Props/prop00000",
                "delete": [f"/World/Props/prop{i:05d}" for i in range(5000)]}
    root = stage.GetDefaultPrim() or stage.GetPseudoRoot()
    kids = [c.GetPath() for c in root.GetChildren()]
    return {"one": str(kids[0]) if kids else str(root.GetPath()), "delete": kids[: max(1, len(kids) // 2)]}


# ---------------------------------------------------------------- finding the app's widgets

_window: list = []


def main_window() -> QWidget:
    """The main window, through one wrapper kept for the whole run: when a temporary
    wrapper of it is collected, shiboken marks the wrappers of the children found
    through it as deleted."""
    if not _window:
        _window.append(app.main_window())
    return _window[0]



def class_of(obj) -> str:
    """The C++ class name, or "" for a stale wrapper: shiboken can hand back the Python
    object of a deleted QObject whose address a new one reuses."""
    try:
        return obj.metaObject().className()
    except RuntimeError:
        return ""


def view_panels(class_name: str | None = None) -> list[QWidget]:
    found = [c for c in main_window().findChildren(QWidget)
             if class_of(c).endswith("ViewPanel") and "Menu" not in class_of(c)]
    if class_name:
        found = [c for c in found if class_of(c) == f"usdcc::usd::{class_name}"]
    return found


def outliner_tree() -> QTreeView:
    return view_panels("OutlinerViewPanel")[0].findChild(QTreeView)


def shift_click_expand(tree: QTreeView) -> None:
    """Shift+click on the first row's arrow: the Outliner expands the whole subtree
    (OutlinerViewPanel::setSubtreeExpanded)."""
    root = tree.model().index(0, 0)
    rect = tree.visualRect(root)
    pos = QPointF(rect.left() - tree.indentation() / 2, rect.center().y())
    glob = QPointF(tree.viewport().mapToGlobal(pos.toPoint()))
    for kind, buttons in ((QEvent.MouseButtonPress, Qt.LeftButton), (QEvent.MouseButtonRelease, Qt.NoButton)):
        QApplication.sendEvent(tree.viewport(), QMouseEvent(kind, pos, glob, Qt.LeftButton, buttons, Qt.ShiftModifier))


def shown_rows(tree: QTreeView) -> int:
    model = tree.model()
    count = 0
    stack = [model.index(r, 0) for r in range(model.rowCount())]
    while stack:
        index = stack.pop()
        count += 1
        if tree.isExpanded(index):
            stack.extend(model.index(r, 0, index) for r in range(model.rowCount(index)))
    return count


def selection_menu_action(object_name: str) -> QAction:
    menu = next(m for m in main_window().findChildren(QMenu)
                if class_of(m) == "usdcc::usd::SelectionMenu")
    menu.aboutToShow.emit()  # it builds its entries when it opens
    return menu.findChild(QAction, object_name)


def delete_selected_from_outliner() -> None:
    """The Outliner's Delete key (OutlinerViewPanel::deleteSelected)."""
    tree = outliner_tree()
    shortcut = next(s for s in tree.findChildren(QShortcut))
    shortcut.activated.emit()


# ---------------------------------------------------------------- the run


def translate_writer(stage: Usd.Stage, path: str):
    """Writes a translate on `path` the way a Move gizmo drag does: on the existing
    xformOp:translate at the current time (a key if it is animated), or through
    XformCommonAPI when the prim has none."""
    prim = stage.GetPrimAtPath(path)
    attr = prim.GetAttribute("xformOp:translate")

    def write(i: int) -> None:
        offset = Gf.Vec3d(0.01 * (i + 1), 0.0, 0.0)
        if attr and attr.IsValid():
            time = Usd.TimeCode(usd.current_time()) if attr.GetNumTimeSamples() else Usd.TimeCode.Default()
            base = attr.Get(time) or Gf.Vec3d()
            attr.Set(Gf.Vec3d(base) + offset * 0.01, time)
        else:
            UsdGeom.XformCommonAPI(prim).SetTranslate(offset)

    return write


def viewport_window():
    """The first viewport's Hydra window (a QWindow inside its panel)."""
    for window in QGuiApplication.allWindows():
        if class_of(window).endswith("HydraViewportWindow") and window.isVisible():
            return window
    return None


def gizmo_drag(stage: Usd.Stage, path: str):
    """The Move tool's gizmo, dragged by its centre handle (a screen-plane move) with
    mouse events sent to the viewport window: press on the prim's origin as the viewport
    camera projects it, 100 moves 2 px apart, release. Returns (begin, step, end) for
    measure_paced(), or None without a viewport window."""
    window = viewport_window()
    if window is None:
        return None
    prim = stage.GetPrimAtPath(path)
    state: dict = {}

    def send(kind, pos, buttons):
        glob = QPointF(window.mapToGlobal(pos.toPoint()))
        button = Qt.NoButton if kind == QEvent.MouseMove else Qt.LeftButton
        QApplication.sendEvent(window, QMouseEvent(kind, pos, glob, button, buttons, Qt.NoModifier))

    def begin():
        camera = app.active_viewport_camera()
        world = UsdGeom.Xformable(prim).ComputeLocalToWorldTransform(Usd.TimeCode(usd.current_time())).ExtractTranslation()
        eye = camera.transform.GetInverse().Transform(world)
        tan = math.tan(math.radians(camera.fov_y) / 2.0)
        x = (eye[0] / -eye[2]) / (tan * camera.aspect)
        y = (eye[1] / -eye[2]) / tan
        state["start"] = QPointF((x + 1.0) / 2.0 * window.width(), (1.0 - y) / 2.0 * window.height())
        state["before"] = Gf.Vec3d(world)
        state["undo"] = usd.undo_text(stage)
        send(QEvent.MouseButtonPress, state["start"], Qt.LeftButton)

    def step(i: int):
        send(QEvent.MouseMove, state["start"] + QPointF(2.0 * (i + 1), 0.0), Qt.LeftButton)

    def end():
        send(QEvent.MouseButtonRelease, state["start"] + QPointF(2.0 * STEPS, 0.0), Qt.NoButton)

    def check() -> dict:
        after = UsdGeom.Xformable(prim).ComputeLocalToWorldTransform(Usd.TimeCode(usd.current_time())).ExtractTranslation()
        return {"moved": (after - state["before"]).GetLength() > 1e-9, "undo_step": usd.undo_text(stage),
                "press_px": [round(state["start"].x()), round(state["start"].y())],
                "window_px": [window.width(), window.height()]}

    return begin, step, end, check


def run() -> None:
    path = os.environ["PERF_STAGE"]
    stage_box: dict = {}

    def open_stage():
        stage_box["stage"] = usd.open_stage(path)

    measure("open stage", open_stage)
    stage = stage_box["stage"]
    usd.set_current_stage(stage)
    pick = choices(stage)
    every = [p.GetPath() for p in all_prims(stage)]
    notes.append(f"prims (with instance proxies): {len(every)}")

    measure("select one prim", lambda: usd.select([pick["one"]]))
    measure("select none", lambda: usd.select([]))
    measure("select all (Selection > All)", lambda: selection_menu_action("selectAll").trigger(),
            selected=len(every))
    measure("select none after all", lambda: usd.select([]))

    tree = outliner_tree()

    def expand():
        shift_click_expand(tree)

    if measure("expand whole Outliner", expand):
        annotate("expand whole Outliner", rows=shown_rows(tree))

    measure("select one prim, Outliner expanded", lambda: usd.select([pick["one"]]))
    measure("select all, Outliner expanded", lambda: selection_menu_action("selectAll").trigger())
    measure("select one prim again", lambda: usd.select([pick["one"]]))

    write_translate = translate_writer(stage, pick["one"])
    edit_box: dict = {}

    def begin_drag():
        edit_box["edit"] = usd.edit("Move", stage)
        edit_box["edit"].__enter__()

    def end_drag():
        edit_box["edit"].__exit__(None, None, None)

    measure_paced("transform drag, 100 moves", write_translate, begin=begin_drag, end=end_drag)

    def set_transform_100():
        for i in range(STEPS):
            with usd.edit("Move", stage):
                write_translate(i)

    measure("set transform 100x (100 undo steps)", set_transform_100)

    tools.set_active_tool("move")
    app.fit_all_views(selection=True)
    settle()
    gizmo = gizmo_drag(stage, pick["one"])
    if gizmo:
        # The check reads what begin() saw: only after a drag that ran.
        if measure_paced("gizmo drag (Move tool), 100 mouse moves", gizmo[1], begin=gizmo[0], end=gizmo[2]):
            annotate("gizmo drag (Move tool), 100 mouse moves", **gizmo[3]())
    else:
        notes.append("gizmo drag: no viewport window")

    start, _ = usd.time_range(stage)
    usd.set_current_time(start, stage)
    measure_paced("scrub 100 frames", lambda i: usd.set_current_time(start + 1 + i, stage))
    usd.set_current_time(start, stage)

    opened = []
    for panel_id, label in PANELS:
        before = set(map(id, view_panels()))

        def open_panel(panel_id=panel_id):
            app.open_view_panel(panel_id, stage)

        measure(f"open {label}", open_panel)
        opened += [p for p in view_panels() if id(p) not in before]

    main_window().grab().save(str(out_path.with_suffix(".panels.png")))
    measure_paced("scrub 100 frames, panels open", lambda i: usd.set_current_time(start + 1 + i, stage))
    usd.set_current_time(start, stage)
    measure_paced("transform drag, panels open", write_translate, begin=begin_drag, end=end_drag)
    if gizmo and measure_paced("gizmo drag, panels open", gizmo[1], begin=gizmo[0], end=gizmo[2]):
        annotate("gizmo drag, panels open", **gizmo[3]())

    def close_panels():
        for panel in opened:
            QMetaObject.invokeMethod(panel, "closeDockWidget")

    measure("close the panels", close_panels)

    usd.select(pick["delete"])
    settle()
    victims = [Sdf.Path(str(p)) for p in pick["delete"]]

    def present() -> int:
        return sum(1 for p in victims if stage.GetPrimAtPath(p))

    if measure("delete (Outliner Delete key)", delete_selected_from_outliner, prims=len(victims)):
        annotate("delete (Outliner Delete key)", left_after=present())
    if measure("undo delete", lambda: usd.undo(stage)):
        annotate("undo delete", back_after=present())
    if measure("redo delete", lambda: usd.redo(stage)):
        annotate("redo delete", left_after=present())
    layer = stage.GetRootLayer()
    file = Path(layer.realPath)
    before = (layer.dirty, file.stat().st_mtime_ns)
    # Queued by the action: it runs in the first pump of the settle.
    if measure("save (File > Save Stage)", lambda: main_window().findChild(QAction, "fileSaveStage").trigger()):
        annotate("save (File > Save Stage)", dirty_before=before[0], dirty_after=layer.dirty,
                 file_written=file.stat().st_mtime_ns != before[1])


def close_unsaved() -> None:
    """Closes the stages with unsaved edits (save skipped, or an action failed before it):
    quitting would otherwise ask about them, and offscreen nobody answers. The stage is a
    copy made for the run."""
    for stage in usd.stages():
        if any(layer.dirty for layer in stage.GetLayerStack()):
            notes.append(f"closed unsaved: {stage.GetRootLayer().identifier}")
            usd.close_stage(stage)


def main() -> None:
    try:
        run()
    except Exception:  # noqa: BLE001 - a failed action is noted and the run goes on
        notes.append(traceback.format_exc())
    try:
        close_unsaved()
    except Exception:  # noqa: BLE001 - noted; the quit may then stop at the question
        notes.append(traceback.format_exc())
    write()
    QTimer.singleShot(0, QApplication.quit)


QTimer.singleShot(0, main)
