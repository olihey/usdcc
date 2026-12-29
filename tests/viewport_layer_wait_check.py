"""A layer that is waited for, checked on screen (docs/in-progress/VIEWPORT_LAYERS.md section 5),
run by hand:

    LW_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_layer_wait_check.py

Steps through an animation of many spheres, a frame of the viewport for each time, first with the layer as it
is and then with wait_for_picture, and compares each picture with the one the viewport has of the same time once all of
its renderers are done. LW_LAYER is the layer's renderer (default usdcc NPR, which draws in the background), over Storm.
LW_OUT/result.json has for both how much of the picture is `behind` at each step, and how many
`milliseconds` a step took; "failed" is there if one that was waited for was behind. LW_NOISE is what a color may
differ by (default 2; a path tracer needs more). LW_COUNT squared is the number of spheres, and LW_SETTINGS the
layer's renderer settings, as JSON: a path tracer has to be done within half a second to pass. The app quits
at the end. The window must be visible: macOS stops drawing one that is covered.
"""

import json
import os
import time
import traceback

OUT = os.environ["LW_OUT"]
LAYER = os.environ.get("LW_LAYER", "HdUsdccNprRendererPlugin")
NOISE = int(os.environ.get("LW_NOISE", "2"))
COUNT = int(os.environ.get("LW_COUNT", "24"))
SETTINGS = json.loads(os.environ.get("LW_SETTINGS", "{}"))
TIMES = range(2, 12)
log = {"layer": LAYER, "spheres": COUNT * COUNT}

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEventLoop
    from PySide6.QtGui import QImage
    from pxr import Gf, Usd, UsdGeom, UsdLux

    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, "scene.usda")
    scene = Usd.Stage.CreateNew(path)
    scene.SetStartTimeCode(1)
    scene.SetEndTimeCode(TIMES[-1])
    UsdGeom.SetStageUpAxis(scene, UsdGeom.Tokens.y)
    for i in range(COUNT * COUNT):
        sphere = UsdGeom.Sphere.Define(scene, f"/World/Row{i // COUNT}/Sphere{i % COUNT}")
        sphere.CreateRadiusAttr(0.4)
        sphere.CreateDisplayColorAttr([Gf.Vec3f(0.7, 0.7, 0.75)])
        move = sphere.AddTranslateOp()
        for t in range(1, TIMES[-1] + 1):
            move.Set(Gf.Vec3d(i % COUNT - COUNT / 2 + 0.3 * t, i // COUNT - COUNT / 2 + 0.1 * t, 0), t)
    UsdLux.DistantLight.Define(scene, "/World/Sun").CreateIntensityAttr(3)
    camera = UsdGeom.Camera.Define(scene, "/World/Camera")
    camera.CreateFocalLengthAttr(30)
    camera.AddTranslateOp().Set(Gf.Vec3d(2, 1, COUNT * 1.6))
    scene.GetRootLayer().Save()
    del scene

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def picture(name):
        file = os.path.join(OUT, name + ".png")
        if not viewport.grab(file):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        return QImage(file).convertToFormat(QImage.Format_RGB32)

    def differs(a, b):
        a, b = bytes(a.constBits()), bytes(b.constBits())
        off = sum(1 for i in range(0, len(a), 4) if max(abs(a[i + c] - b[i + c]) for c in range(3)) > NOISE)
        return round(off / (len(a) // 4), 5)

    stage = usdcc.usd.open_stage(path)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.set_renderer("HdStormRendererPlugin")
    viewport.camera = "/World/Camera"
    layer = viewport.add_layer(LAYER)
    if LAYER != "HdUsdccNprRendererPlugin":
        layer.opacity = 0.5  # its surfaces cover the base
    for key, value in SETTINGS.items():
        layer.set_renderer_setting(key, value)

    def settled(t):
        usdcc.usd.set_current_time(t, stage)
        pump(0.2)
        end = time.time() + 10
        while time.time() < end and not viewport.is_converged():
            pump(0.05)
        return picture(f"{t:02}-settled")

    wanted = {t: settled(t) for t in TIMES}
    for name, waits in (("as-it-is", False), ("waited-for", True)):
        layer.wait_for_picture = waits
        settled(TIMES[0] - 1)
        shots, took = {}, []
        for t in TIMES:
            start = time.perf_counter()
            usdcc.usd.set_current_time(t, stage)
            QCoreApplication.processEvents()
            shots[t] = viewport.grab(os.path.join(OUT, f"{t:02}-{name}.png"))
            took.append(round(1000 * (time.perf_counter() - start)))
        log[name] = {
            "behind": [differs(QImage(os.path.join(OUT, f"{t:02}-{name}.png")).convertToFormat(QImage.Format_RGB32), wanted[t]) for t in TIMES],
            "milliseconds": took,
            "grabbed": all(shots.values()),
        }
    # A few single pixels of usdcc NPR's differ from one drawing of a scene to the next.
    if max(log["waited-for"]["behind"]) > 0.001:
        log["failed"] = "behind although it was waited for"
except Exception:
    log["error"] = traceback.format_exc()

with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
