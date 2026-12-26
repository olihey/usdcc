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
and how playback runs, with and without the layer. Run that with nothing else on the machine.

The window must be visible: macOS stops drawing one that is covered. VL_WAIT is how many seconds
a picture may take to converge (default 6); it's taken as it is then.
"""

import json
import os
import statistics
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
    from PySide6.QtCore import QCoreApplication, QEventLoop, QTimer
    from PySide6.QtGui import QAction, QImage
    from PySide6.QtWidgets import QApplication
    from pxr import Gf, UsdGeom

    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    other = os.path.join(OUT, "other.usda")
    with open(scene, "w") as file:
        file.write(SCENE)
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
        move = lambda i: camera.Set(Gf.Vec3d(0.02 * (i + 1), 4, 11))
        log["move_without"] = busy(move, 60)
        log["playback_without"] = playback(stage)
        log["converge_without"] = settle(viewport, 60)
        choose(f"addLayer_{LAYER}")
        log["converge_with"] = settle(viewport, 60)
        log["move_with"] = busy(move, 60)
        log["playback_with"] = playback(stage)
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
