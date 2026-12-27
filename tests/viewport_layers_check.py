"""The layers over a viewport's renderer, checked from its pictures
(docs/in-progress/VIEWPORT_LAYERS.md section 9), run by hand where the renderers are:

    VL_OUT=<folder> VL_BASE=HdCyclesPlugin VL_LAYER=HdStormRendererPlugin \\
        usdcc --no-startup-scripts --no-editor-link --script tests/viewport_layers_check.py

Shows a scene in VL_BASE with a layer of VL_LAYER over it (Storm in Hidden Line, another one
smooth shaded), made with the viewport's own menu, and after each step (a camera move, an edit,
a resize, the window hidden and shown, another stage and back, the opacity, the base's renderer
switched and back) takes the viewport's picture (Viewport.grab()) with the layer and without it.
VL_OUT/<n>-<step>.png and <n>-<step>-base.png are those; VL_OUT/result.json says how many pixels
the layer changed. The app quits at the end, which is the exit check.

With VL_TIMES=1 it measures instead: how long the main thread is busy per step of a camera move,
how many frames come and what each costs while the renderers refine after one, and how playback
runs, with and without the layer. Run that with nothing else on the machine.
VL_STAGE=<file> does it on that stage (tools/perf/make_stages.py makes large ones), and measures
as well how long the layer's start and edits hold the main thread, and the memory it takes.
VL_SHADING=<id> gives a Storm layer another shading than Hidden Line, VL_CYCLES=<n> hides and shows
the layer that often at the end, to see whether its memory comes back.

The window must be visible: macOS stops drawing one that is covered, and VL_TIMES gives up then. VL_WAIT is how many seconds
a picture may take to converge (default 6); it's taken as it is then.
"""

import ctypes
import json
import os
import statistics
import sys
import time
import traceback

OUT = os.environ["VL_OUT"]
BASE = os.environ.get("VL_BASE", "HdCyclesPlugin")
LAYER = os.environ.get("VL_LAYER", "HdStormRendererPlugin")
WAIT = float(os.environ.get("VL_WAIT", "6"))
STORM = "HdStormRendererPlugin"
log = {"base": BASE, "layer": LAYER, "steps": []}


def save():
    with open(os.path.join(OUT, "result.json"), "w") as file:
        json.dump(log, file, indent=1)


STAGE = os.environ.get("VL_STAGE")
SHADING = os.environ.get("VL_SHADING")


class Memory:
    """This process's footprint on macOS, with what it has on the GPU: rusage_info_v4 of <sys/resource.h>."""

    def __init__(self):
        self.libc = ctypes.CDLL(None) if sys.platform == "darwin" else None

    def _field(self, index):
        info = (ctypes.c_uint64 * 64)()
        if self.libc.proc_pid_rusage(os.getpid(), 4, ctypes.byref(info)):
            return None
        return round(info[2 + index] / 1e9, 2)  # after the 16 bytes of ri_uuid

    # In GB: now, and the most since start().
    def read(self):
        return {"now_gb": self._field(7), "peak_gb": self._field(33)} if self.libc else None

    def start(self):
        if self.libc:
            self.libc.proc_reset_footprint_interval(os.getpid())


# Without this macOS slows an app that was started in the background down after some 20 seconds (App
# Nap): it draws 7 frames a second then where it drew 120.
def stay_awake():
    if sys.platform != "darwin":
        return
    objc = ctypes.CDLL("/usr/lib/libobjc.dylib")
    for function in (objc.objc_getClass, objc.sel_registerName):
        function.restype, function.argtypes = ctypes.c_void_p, [ctypes.c_char_p]

    def send(target, name, *args, types=()):
        call = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, *types)(("objc_msgSend", objc))
        return call(target, objc.sel_registerName(name), *args)

    options = 0x00FFFFFF | 0xFF00000000  # NSActivityUserInitiated and NSActivityLatencyCritical
    reason = send(objc.objc_getClass(b"NSString"), b"stringWithUTF8String:", b"Timing", types=(ctypes.c_char_p,))
    process = send(objc.objc_getClass(b"NSProcessInfo"), b"processInfo")
    types = (ctypes.c_uint64, ctypes.c_void_p)
    activity = send(process, b"beginActivityWithOptions:reason:", options, reason, types=types)
    send(activity, b"retain")  # it ends with the app


# VL_STAGE with a camera that sees all of it, and lights.
def with_camera(path):
    from pxr import Usd, UsdGeom

    stage = Usd.Stage.Open(path)
    cache = UsdGeom.BBoxCache(stage.GetStartTimeCode(), [UsdGeom.Tokens.default_])
    box = cache.ComputeWorldBound(stage.GetPseudoRoot()).ComputeAlignedRange()
    centre, reach = box.GetMidpoint(), max(box.GetSize())
    up = "Z" if UsdGeom.GetStageUpAxis(stage) == UsdGeom.Tokens.z else "Y"
    turn, away = ((65, 0, 0), (0, -0.9, 0.42)) if up == "Z" else ((-25, 0, 0), (0, 0.42, 0.9))
    where = [round(c + 1.7 * reach * a, 4) for c, a in zip(centre, away)]
    return f"""#usda 1.0
(
    defaultPrim = "World"
    subLayers = [@{path}@]
    upAxis = "{up}"
    startTimeCode = {stage.GetStartTimeCode():g}
    endTimeCode = {stage.GetEndTimeCode():g}
    timeCodesPerSecond = {stage.GetTimeCodesPerSecond():g}
)

def DistantLight "Sun"
{{
    float inputs:intensity = 2
    float3 xformOp:rotateXYZ = ({turn[0] - 25}, 30, 0)
    uniform token[] xformOpOrder = ["xformOp:rotateXYZ"]
}}

def DomeLight "Sky"
{{
    float inputs:intensity = 0.4
}}

over "World"
{{
    def Camera "Camera"
    {{
        float focalLength = 30
        float2 clippingRange = ({reach / 1000:g}, {reach * 10:g})
        double3 xformOp:translate = {tuple(where)}
        float3 xformOp:rotateXYZ = {turn}
        uniform token[] xformOpOrder = ["!resetXformStack!", "xformOp:translate", "xformOp:rotateXYZ"]
    }}
}}
"""


SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
    startTimeCode = 1
    endTimeCode = 48
    timeCodesPerSecond = 24
)

def Xform "World"
{
    def Mesh "Ground"
    {
        uniform token subdivisionScheme = "none"
        float3[] extent = [(-6, 0, -6), (6, 0, 6)]
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(-6, 0, 6), (6, 0, 6), (6, 0, -6), (-6, 0, -6)]
        color3f[] primvars:displayColor = [(0.5, 0.5, 0.5)]
    }
    def Sphere "Sphere"
    {
        double radius = 1
        color3f[] primvars:displayColor = [(0.85, 0.1, 0.1)]
        double3 xformOp:translate = (-2.5, 1, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def Cube "Cube"
    {
        double size = 1.6
        color3f[] primvars:displayColor = [(0.2, 0.4, 0.9)]
        double3 xformOp:translate.timeSamples = { 1: (0, 0.8, 0), 48: (0, 2.8, 0) }
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def Cone "Cone"
    {
        double radius = 0.7
        double height = 1.6
        color3f[] primvars:displayColor = [(0.2, 0.8, 0.3)]
        double3 xformOp:translate = (2.5, 0.8, 1)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def DistantLight "Sun"
    {
        float inputs:intensity = 2
        float inputs:angle = 1
        float3 xformOp:rotateXYZ = (-50, 30, 0)
        uniform token[] xformOpOrder = ["xformOp:rotateXYZ"]
    }
    def DomeLight "Sky"
    {
        float inputs:intensity = 0.4
    }
    def Camera "Camera"
    {
        float focalLength = 30
        float horizontalAperture = 36
        float verticalAperture = 24
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0, 4, 11)
        float3 xformOp:rotateXYZ = (-18, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }
}
"""

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import SIGNAL, QCoreApplication, QEventLoop, QObject, Qt, QTimer
    from PySide6.QtGui import QAction, QGuiApplication, QImage
    from PySide6.QtWidgets import QApplication
    from pxr import Gf, UsdGeom

    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    other = os.path.join(OUT, "other.usda")
    with open(scene, "w") as file:
        file.write(with_camera(STAGE) if STAGE else SCENE)
    with open(other, "w") as file:
        file.write(SCENE.replace("double radius = 1\n", "double radius = 0.4\n"))

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def settle(viewport, wait=WAIT):
        start = time.time()
        pump(0.5)  # the change reaches the renderers
        while time.time() - start < wait and not viewport.is_converged():
            pump(0.1)
        return round(time.time() - start, 1)

    # Triggers an entry of the viewport's options menu, as a click would. Whether it's ticked then.
    def choose(*names):
        for _ in range(4):
            found, open_now = [], [True]

            def pick(tries=50):
                if not open_now[0]:
                    return  # that menu is gone: the next one is another pick's
                menu = QApplication.activePopupWidget()
                if menu is None:  # not open yet, in a busy frame
                    if tries:
                        QTimer.singleShot(100, lambda: pick(tries - 1))
                    return
                scope = menu
                for name in names[:-1]:
                    scope = next((child for child in menu.findChildren(type(menu)) if child.objectName() == name), None)
                    if scope is None:
                        break
                action = scope and next((a for a in scope.findChildren(QAction) if a.objectName() == names[-1]), None)
                if action:
                    action.trigger()
                    found.append(action.isChecked())
                while QApplication.activePopupWidget():
                    QApplication.activePopupWidget().close()

            QTimer.singleShot(200, pick)
            button.click()  # returns once the menu is closed
            open_now[0] = False
            if found:
                return found[0]
            pump(0.1)  # it closed by itself: a click elsewhere on the desktop does that
        raise RuntimeError(f"no menu entry {names}")

    def pixels(path):
        image = QImage(path).convertToFormat(QImage.Format_RGB32).scaled(320, 180)
        return [(c.red(), c.green(), c.blue()) for y in range(180) for x in range(320) for c in [image.pixelColor(x, y)]]

    shot = [0]

    def step(name, viewport):
        shot[0] += 1
        entry = {"step": name, "renderer": viewport.renderer()}
        paths = []
        for suffix, on in (("", True), ("-base", False)):
            if not on and choose("viewportLayer_1", "layerShow"):
                raise RuntimeError(f"{name}: the layer was off already")
            entry["seconds" + suffix] = settle(viewport)
            entry["converged" + suffix] = viewport.is_converged()
            paths.append(os.path.join(OUT, f"{shot[0]:02d}-{name}{suffix}.png"))
            entry["grabbed" + suffix] = viewport.grab(paths[-1])
        if not choose("viewportLayer_1", "layerShow"):
            raise RuntimeError(f"{name}: the layer was on already")
        both, base = pixels(paths[0]), pixels(paths[1])
        differ = sum(max(abs(a - b) for a, b in zip(p, q)) > 24 for p, q in zip(both, base))
        entry["changed_by_layer"] = round(differ / len(both), 4)
        log["steps"].append(entry)
        save()

    # The main thread's time per change, without the waiting: the longest event handling after it
    # is the frame.
    def busy(change, count):
        times = []
        for i in range(count):
            change(i)
            start = time.perf_counter()
            longest = 0.0
            while time.perf_counter() - start < 0.05:
                before = time.perf_counter()
                QCoreApplication.processEvents(QEventLoop.AllEvents, 1)
                longest = max(longest, time.perf_counter() - before)
            times.append(longest * 1000.0)
        return {"median_ms": round(statistics.median(times), 1), "max_ms": round(max(times), 1)}

    # The frames that follow `change` until the renderers have converged, at most `wait` seconds of
    # them: how many a second, and how long each held the main thread. The first two have the
    # change itself in them.
    def refining(change, wait=5):
        window = next(w for w in QGuiApplication.allWindows() if w.metaObject().className().endswith("HydraViewportWindow") and w.isExposed())
        drawn, times, ends = [0], [], []
        count = lambda: drawn.__setitem__(0, drawn[0] + 1)
        QObject.connect(window, SIGNAL("frameRendered()"), count)
        change()
        start = time.perf_counter()
        while time.perf_counter() - start < wait and (time.perf_counter() - start < 0.5 or not viewport.is_converged()):
            seen, before = drawn[0], time.perf_counter()
            QCoreApplication.processEvents(QEventLoop.AllEvents, 1)
            if drawn[0] > seen:
                ends.append(time.perf_counter())
                times.append((ends[-1] - before) * 1000.0)
        QObject.disconnect(window, SIGNAL("frameRendered()"), count)
        times, ends = times[2:], ends[2:]
        if len(times) < 5:
            return {"frames": len(times)}  # it converges at once
        return {"frames": len(times), "median_ms": round(statistics.median(times), 1),
                "a_second": round((len(ends) - 1) / (ends[-1] - ends[0]), 1)}

    # Runs `change`, and what comes of it: the longest the main thread was held at once, and how
    # long in all, in seconds.
    def held(change, wait):
        ticks = []
        timer = QTimer()
        timer.setTimerType(Qt.PreciseTimer)
        timer.timeout.connect(lambda: ticks.append(time.perf_counter()))
        timer.start(1)
        ticks.append(time.perf_counter())
        change()
        pump(1)
        settled = settle(viewport, wait)
        timer.stop()
        gaps = [b - a for a, b in zip(ticks, ticks[1:])]
        return {"longest_s": round(max(gaps), 3), "in_all_s": round(sum(gap for gap in gaps if gap > 0.02), 3),
                "settled_s": round(settled + 1, 1)}

    # An edit of one prim, and one that moves everything there is.
    def edits(stage):
        one = next(p for p in stage.Traverse() if p.IsInstance() or p.IsA(UsdGeom.Gprim))
        result = {"one_prim": str(one.GetPath())}
        for name, prim in (("move_one", one), ("move_all", stage.GetPrimAtPath("/World"))):
            xform = UsdGeom.Xformable(prim)
            op = next((o for o in xform.GetOrderedXformOps() if o.GetOpName() == "xformOp:translate"), None) or xform.AddTranslateOp()
            start = op.Get() or Gf.Vec3d(0)
            op.Set(start)
            pump(1)
            result[name] = busy(lambda i: op.Set(start + Gf.Vec3d(0, 0.01 * (i + 1), 0)), 30 if name == "move_one" else 8)
        return result

    def playback(stage):
        frames, connection = [], usdcc.app.connect("time_changed", lambda *_: frames.append(time.perf_counter()))
        usdcc.app.play()
        pump(4)
        usdcc.app.stop()
        connection.disconnect()
        gaps = [(b - a) * 1000.0 for a, b in zip(frames, frames[1:])]
        usdcc.usd.set_current_time(1, stage)
        return {"frames_per_second": round(1000.0 / statistics.mean(gaps), 1) if gaps else None,
                "longest_gap_ms": round(max(gaps), 1) if gaps else None}

    stage = usdcc.usd.open_stage(scene)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    def is_viewport_button(button):
        panel = button.parentWidget()
        while panel and not panel.metaObject().className().endswith("ViewPanel"):
            panel = panel.parentWidget()
        return bool(panel) and "ViewportViewPanel" in panel.metaObject().className()

    # Kept, so that Python's objects for them, and for their parents, stay valid.
    widgets = QApplication.allWidgets()
    button = next((w for w in widgets if w.objectName() == "panelMenuButton" and is_viewport_button(w)), None)
    if button is None:
        raise RuntimeError("no viewport options button")
    viewport.camera = "/World/Camera"
    log["switched"] = viewport.set_renderer(BASE)
    settle(viewport)

    camera = UsdGeom.Xformable(stage.GetPrimAtPath("/World/Camera")).GetOrderedXformOps()[0]
    if os.environ.get("VL_TIMES"):
        stay_awake()
        # Covered, a viewport draws nothing, and what was measured is worth nothing.
        def watch():
            windows = [w for w in QGuiApplication.allWindows() if w.metaObject().className().endswith("HydraViewportWindow")]
            if any(w.isExposed() for w in windows):
                return
            log["error"] = f"the viewport was covered ({len(windows)} viewport windows)"
            save()
            os._exit(1)

        watcher = QTimer()
        watcher.timeout.connect(watch)
        watcher.start(100)
        memory = Memory()
        at = camera.Get()
        side = 0.02 if not STAGE else 0.0005 * UsdGeom.Camera(camera.GetAttr().GetPrim()).GetClippingRangeAttr().Get()[1]

        def measure(name):
            log["converge_" + name] = settle(viewport, 60 if not STAGE else WAIT)
            log["memory_" + name] = memory.read()
            log["move_" + name] = busy(lambda i: camera.Set(at + Gf.Vec3d(side * (i + 1), 0, 0)), 60)
            log["refine_" + name] = refining(lambda: camera.Set(at))
            if STAGE:
                log["edits_" + name] = edits(stage)
            if stage.GetEndTimeCode() > stage.GetStartTimeCode():
                log["playback_" + name] = playback(stage)
            camera.Set(at)
            settle(viewport)
            log["memory_end_" + name] = memory.read()
            viewport.grab(os.path.join(OUT, name + ".png"))
            save()

        measure("without")
        memory.start()
        log["layer_added"] = held(lambda: choose(f"addLayer_{LAYER}"), WAIT)
        if SHADING:
            choose("viewportLayer_1", f"layerShading_{SHADING}")
        measure("with")
        # A hidden layer's renderer is freed: what stays, and whether it grows.
        for _ in range(int(os.environ.get("VL_CYCLES", "1"))):
            choose("viewportLayer_1", "layerShow")
            settle(viewport)
            log.setdefault("memory_hidden", []).append(memory.read())
            log.setdefault("layer_shown_again", []).append(held(lambda: choose("viewportLayer_1", "layerShow"), WAIT))
            log.setdefault("memory_shown_again", []).append(memory.read())
        log["done"] = True
        save()
        os._exit(0)
    choose(f"addLayer_{LAYER}")

    step("first", viewport)
    camera.Set(Gf.Vec3d(-4, 3, 9))
    step("camera-moved", viewport)
    UsdGeom.Xformable(stage.GetPrimAtPath("/World/Sphere")).GetOrderedXformOps()[0].Set(Gf.Vec3d(-2.5, 2.5, 0))
    step("edited", viewport)
    window = usdcc.app.main_window()
    size = window.size()
    window.resize(size.width(), size.height() - 200)
    step("resized", viewport)
    window.resize(size)
    window.hide()
    pump(1)
    window.show()
    step("hidden-and-shown", viewport)
    # The stage closed, and opened again with something else in it.
    stage.GetRootLayer().Save()
    usdcc.usd.close_stage(stage)
    pump(1)
    log["no_stage"] = usdcc.app.active_viewport().stage() is None
    stage = usdcc.usd.open_stage(other)
    usdcc.usd.set_current_stage(stage)
    pump(1)
    log["other_stage"] = os.path.basename(viewport.stage().GetRootLayer().identifier)
    viewport.camera = "/World/Camera"
    step("other-stage", viewport)
    choose("viewportLayer_1", "layerOpacity_50")
    step("half-opacity", viewport)
    choose("viewportLayer_1", "layerOpacity_100")
    viewport.set_renderer(STORM if BASE != STORM else "HdEmbreeRendererPlugin")
    step("base-switched", viewport)
    viewport.set_renderer(BASE)
    step("base-back", viewport)
    choose("viewportLayer_1", "layerRemove")
    settle(viewport)
    log["done"] = True
except Exception:
    log["error"] = traceback.format_exc()
save()
os._exit(0)
