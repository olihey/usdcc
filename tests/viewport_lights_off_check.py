"""What a viewport's default lights leave behind once they are switched off, checked on screen
(docs/done/VIEWPORT_DISPLAY.md section 3.1), run by hand:

    LO_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_lights_off_check.py

Storm draws a stage with lights of its own. After the camera light, the default dome light or both
were on and are switched off again, the picture has to be the one of a renderer that never had them,
which a switch to another renderer and back makes. LO_OUT/result.json has for each how much of the
picture differs, which has to be 0, and how much the lights themselves changed, which has to be
more. `unlit` is the same with the stage's lights off too. LO_OUT/*.png are the pictures. The app
quits at the end. The window must be visible: macOS stops drawing one that is covered.
"""

import json
import os
import time
import traceback

OUT = os.environ["LO_OUT"]
STORM = "HdStormRendererPlugin"
EMBREE = "HdEmbreeRendererPlugin"
log = {"lights": {}}

SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{
    def Sphere "Sphere"
    {
        double radius = 1.5
        color3f[] primvars:displayColor = [(0.85, 0.4, 0.3)]
        double3 xformOp:translate = (-1.8, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def Cube "Cube"
    {
        double size = 2.4
        color3f[] primvars:displayColor = [(0.8, 0.8, 0.8)]
        double3 xformOp:translate = (1.8, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def DistantLight "Sun"
    {
        float inputs:intensity = 8000
        float3 xformOp:rotateXYZ = (-20, 70, 0)
        uniform token[] xformOpOrder = ["xformOp:rotateXYZ"]
    }
    def Camera "Camera"
    {
        float focalLength = 30
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0, 0, 9)
        uniform token[] xformOpOrder = ["xformOp:translate"]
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
        start = time.time()
        pump(0.5)
        while time.time() - start < 5 and not viewport.is_converged():
            pump(0.1)
        path = os.path.join(OUT, name + ".png")
        if not viewport.grab(path):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        return QImage(path).convertToFormat(QImage.Format_RGB32)

    def differs(a, b):
        a, b = bytes(a.constBits()), bytes(b.constBits())
        if len(a) != len(b):
            return 1.0
        off = sum(1 for i in range(0, len(a), 4) if a[i : i + 3] != b[i : i + 3])
        return round(off / (len(a) // 4), 5)

    def show(**changed):
        options.update(changed)
        viewport.set_display_overrides(options)

    # Storm as it is without anything drawn before.
    def fresh(name):
        viewport.set_renderer(EMBREE)
        pump(0.5)
        viewport.set_renderer(STORM)
        return picture(name)

    stage = usdcc.usd.open_stage(scene)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = "/World/Camera"
    options = {}
    show(showGrid=False, hud=False, lightGizmos="off", background="#000000", cameraLight=False, domeLight=False)
    expected = fresh("off")
    for name, lights in {
        "camera": {"cameraLight": True},
        "dome": {"domeLight": True},
        "both": {"cameraLight": True, "domeLight": True},
    }.items():
        show(**lights)
        on = picture(name + "-on")
        show(cameraLight=False, domeLight=False)
        off = picture(name + "-off")
        log["lights"][name] = {"differs": differs(off, expected), "changed": differs(on, expected)}
    show(cameraLight=True)
    on = picture("unlit-on")
    show(cameraLight=False, sceneLights=False)
    off = picture("unlit-off")
    expected = fresh("unlit")
    log["lights"]["unlit"] = {"differs": differs(off, expected), "changed": differs(on, expected)}
    log["done"] = True
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
