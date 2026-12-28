"""A viewport whose own renderer is hidden under its layers, checked on screen
(docs/in-progress/VIEWPORT_LAYERS.md section 5), run by hand:

    BH_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_base_hidden_check.py

Storm as a layer, in Smooth Shaded and with the viewport's own renderer hidden, has to show what Storm shows as the
viewport's own, the grid behind the objects included. It does so over Storm and over BH_BASE (default Embree), at the full
render scale and at half of it. With the layer off too, only the background and the grid are left, and with the viewport's own
renderer back, the picture is as before. BH_OUT/result.json has how much of each picture differs from the one it should
be, and "failed" the names of those that do. The app quits at the end. The window must be visible: macOS stops drawing
one that is covered.
"""

import json
import os
import time
import traceback

OUT = os.environ["BH_OUT"]
STORM = "HdStormRendererPlugin"
BASE = os.environ.get("BH_BASE", "HdEmbreeRendererPlugin")
log = {"base": BASE, "differs": {}, "failed": []}

SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{
    def Sphere "Sphere"
    {
        double radius = 1.2
        color3f[] primvars:displayColor = [(0.85, 0.2, 0.1)]
    }
    def Cube "Cube"
    {
        double size = 1.6
        color3f[] primvars:displayColor = [(0.2, 0.4, 0.9)]
        double3 xformOp:translate = (2.4, 0, -1)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def Camera "Camera"
    {
        float focalLength = 30
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0.5, 3, 9)
        float3 xformOp:rotateXYZ = (-17, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }
}
"""

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEventLoop
    from PySide6.QtGui import QImage

    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    with open(scene, "w") as file:
        file.write(SCENE)

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def picture(name):
        end = time.time() + 6
        pump(0.4)
        while time.time() < end and not viewport.is_converged():
            pump(0.05)
        log.setdefault("converged", {})[name] = viewport.is_converged()
        path = os.path.join(OUT, name + ".png")
        if not viewport.grab(path):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        return QImage(path).convertToFormat(QImage.Format_RGB32)

    # Two of 255 are rounding: the layer's picture is blended over the background, not drawn on it.
    def same(name, a, b):
        a, b = bytes(a.constBits()), bytes(b.constBits())
        off = sum(1 for i in range(0, len(a), 4) if max(abs(a[i + c] - b[i + c]) for c in range(3)) > 2)
        log["differs"][name] = round(off / (len(a) // 4), 5)
        if off > 0.0005 * (len(a) // 4):
            log["failed"].append(name)

    usdcc.usd.open_stage(scene)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = "/World/Camera"
    viewport.set_renderer(STORM)
    wanted = {}
    for scale in (100, 50):
        viewport.set_display_overrides({"renderScale": scale})
        wanted[scale] = picture(f"wanted-{scale}")
    layer = viewport.add_layer(STORM)
    layer.shading = "smooth"
    viewport.base_shown = False
    for renderer, name in ((STORM, "over-storm"), (BASE, "over-base")):
        viewport.set_renderer(renderer)
        for scale in (100, 50):
            viewport.set_display_overrides({"renderScale": scale})
            same(f"{name}-{scale}", picture(f"{name}-{scale}"), wanted[scale])
    viewport.set_renderer(STORM)
    viewport.set_display_overrides({"renderScale": 100})
    layer.enabled = False
    empty = picture("nothing")
    stage = viewport.stage()
    stage.GetPrimAtPath("/World/Sphere").SetActive(False)
    stage.GetPrimAtPath("/World/Cube").SetActive(False)
    viewport.base_shown = True
    same("nothing", empty, picture("nothing-wanted"))
    stage.GetPrimAtPath("/World/Sphere").SetActive(True)
    stage.GetPrimAtPath("/World/Cube").SetActive(True)
    same("shown-again", picture("shown-again"), wanted[100])
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
