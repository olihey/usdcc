"""The size a resolution is rendered at, checked on screen (docs/done/VIEWPORT_CAMERA.md section 4),
run by hand:

    VR_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_resolution_check.py

Fine stripes tell how many pixels Hydra drew: `steps` is how much neighbouring pixels in the gate
differ (root mean square). It is highest with a pixel drawn for each on screen (Fill Viewport, or
the cap), and lower the coarser the picture, or the more pixels of a larger one are averaged. Then the size of a playblast's pictures,
for a resolution smaller and one larger than the window, with the cap, with the scene around the
gate, and with Fill Viewport. VR_RENDERER is the renderer (default Storm). VR_OUT/result.json has it
all; VR_OUT/*.png are the pictures. The app quits at the end. The window must be visible.
"""

import json
import os
import time
import traceback

OUT = os.environ["VR_OUT"]
RENDERER = os.environ.get("VR_RENDERER", "HdStormRendererPlugin")
log = {"renderer": RENDERER, "steps": {}, "playblast": {}}

SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{
    def Camera "Camera"
    {
        float focalLength = 30
        float2 clippingRange = (0.1, 200)
        double3 xformOp:translate = (0, 0, 12)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
%s
}
"""
BAR = """    def Cube "Bar%d"
    {
        double size = 1
        color3f[] primvars:displayColor = [(0.9, 0.9, 0.9)]
        double3 xformOp:translate = (%g, 0, 0)
        float3 xformOp:scale = (0.02, 5, 0.02)
        float3 xformOp:rotateXYZ = (0, 0, 20)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ", "xformOp:scale"]
    }"""

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEventLoop, Qt
    from PySide6.QtGui import QGuiApplication, QImage

    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    with open(scene, "w") as file:
        file.write(SCENE % "\n".join(BAR % (i, -4 + i * 0.08) for i in range(100)))

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def steps(path, shape):
        """How much neighbouring pixels across the middle of the gate differ, root mean square."""
        image = QImage(path).convertToFormat(QImage.Format_Grayscale8)
        wide, high = shape
        across = min(image.width(), image.height() * wide / high)
        left, right = int((image.width() - across) / 2) + 4, int((image.width() + across) / 2) - 4
        rows, line = bytes(image.constBits()), image.bytesPerLine()
        total = count = 0
        for y in range(image.height() * 2 // 5, image.height() * 3 // 5, 7):
            for x in range(left, right - 1):
                total += (rows[y * line + x] - rows[y * line + x + 1]) ** 2
                count += 1
        return round((total / count) ** 0.5, 2)

    stage = usdcc.usd.open_stage(scene)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = "/World/Camera"
    viewport.set_renderer(RENDERER)
    base = {"background": "#202020", "cameraGizmos": "off", "showGrid": False, "hud": True}
    cases = {
        "160x120": {},
        "640x480": {},
        "640x480-half": {"renderScale": 50},
        "640x480-outside": {"renderOutsideGate": True},
        "640x480-capped": {"capResolution": True},
        "4000x3000": {},
        "4000x3000-capped": {"capResolution": True},
        "fill": {},
    }
    for name, options in cases.items():
        size = name.split("-")[0]
        viewport.set_display_overrides({**base, **options, "resolution": size})
        pump(0.4)
        end = time.time() + 5
        while time.time() < end and not viewport.is_converged():
            pump(0.05)
        path = os.path.join(OUT, name + ".png")
        if not viewport.grab(path):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        shape = tuple(map(int, size.split("x"))) if size != "fill" else (QImage(path).width(), QImage(path).height())
        log["steps"][name] = steps(path, shape)
        # With the grid too: it is drawn at the picture's size.
        viewport.set_display_overrides({**base, **options, "resolution": size, "showGrid": True})
        files = viewport.playblast(os.path.join(OUT, f"blast-{name}.####.png"), 1, 1, 1)
        frame = QImage(files[0])
        log["playblast"][name] = [frame.width(), frame.height()]
        # The window's own picture again afterwards.
        pump(0.2)
        after = os.path.join(OUT, "after.png")
        viewport.grab(after)
        log["window_after"] = [QImage(after).width(), QImage(after).height()]
    window = QImage(os.path.join(OUT, "fill.png"))
    log["window"] = [window.width(), window.height()]
    log["done"] = True
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
