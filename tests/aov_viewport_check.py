"""The AOVs of a renderer in usdcc's viewport, checked from its pictures (docs/done/VIEWPORT_DISPLAY.md
section 8), run by hand on a screen:

    AOV_OUT=<folder> AOV_RENDERER=HdStormRendererPlugin usdcc --no-startup-scripts --script tests/aov_viewport_check.py

Takes the viewport's own picture (Viewport.grab()) of two overlapping cubes for each AOV named in
AOV_NAMES (Storm's by default), clicking both cubes and the background in each, then of color again,
which must look like the first picture. Each is
AOV_OUT/<n>-<aov>.png, and AOV_OUT/result.json has what the checks found. The app quits at the end.
"""

import json
import os
import time
import traceback

OUT = os.environ["AOV_OUT"]
RENDERER = os.environ.get("AOV_RENDERER", "HdStormRendererPlugin")
NAMES = os.environ.get("AOV_NAMES", "depth,Neye,primId").split(",")
WAIT = float(os.environ.get("AOV_WAIT", "30"))
log = {"renderer": RENDERER, "steps": [], "checks": {}}

SCENE = """#usda 1.0
(
    upAxis = "Y"
)
def Cube "Near"
{
    double size = 2
    color3f[] primvars:displayColor = [(0.9, 0.2, 0.2)]
    double3 xformOp:translate = (-0.8, 1, 1.5)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
def Cube "Far"
{
    double size = 2
    color3f[] primvars:displayColor = [(0.2, 0.4, 0.9)]
    double3 xformOp:translate = (1, 1, -2)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
"""

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEvent, QEventLoop, QPointF, Qt
    from PySide6.QtGui import QGuiApplication, QImage, QMouseEvent

    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    with open(scene, "w") as file:
        file.write(SCENE)

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def shoot(viewport, name):
        viewport.set_display_overrides({} if name == "color" else {"aov": name})
        start = time.time()
        pump(0.5)
        while time.time() - start < WAIT and not viewport.is_converged():
            pump(0.1)
        path = os.path.join(OUT, f"{len(log['steps']):02d}-{name.replace(':', '_')}.png")
        grabbed = viewport.grab(path)
        image = QImage(path).convertToFormat(QImage.Format_RGB32)
        if not viewport.is_converged():
            raise RuntimeError(f"{name}: no finished frame (is the window covered?)")
        log["steps"].append({"aov": name, "grabbed": grabbed, "converged": viewport.is_converged()})
        return image

    def click(x, y):
        """The paths selected by a click at a fraction of the viewport's size."""
        target = next(
            w for w in QGuiApplication.allWindows() if "HydraViewportWindow" in w.metaObject().className() and w.isVisible()
        )
        at = QPointF(target.width() * x, target.height() * y)
        for kind, buttons in ((QEvent.MouseButtonPress, Qt.LeftButton), (QEvent.MouseButtonRelease, Qt.NoButton)):
            event = QMouseEvent(kind, at, target.mapToGlobal(at), Qt.LeftButton, buttons, Qt.NoModifier)
            QCoreApplication.sendEvent(target, event)
            pump(0.2)
        return [str(path) for path in usdcc.usd.selected_paths()]

    usdcc.usd.open_stage(scene)
    # A covered viewport doesn't draw.
    window = usdcc.app.main_window()
    window.raise_()
    window.activateWindow()
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    log["switched"] = viewport.set_renderer(RENDERER)
    color = shoot(viewport, "color")
    for name in NAMES:
        picture = shoot(viewport, name)
        log["checks"][f"{name} is another picture"] = not picture.isNull() and picture != color
        # Nothing is there: the viewport's background, not the AOV's.
        log["checks"][f"{name} leaves the background"] = picture.pixel(5, 5) == color.pixel(5, 5)
        # After the picture, which the selection's outline would be in.
        clicked = [click(0.31, 0.42), click(0.7, 0.39), click(0.9, 0.9)]
        log["steps"][-1]["clicked"] = clicked
        log["checks"][f"{name}: a click finds the prim"] = clicked == [["/Near"], ["/Far"], []]
    # A path tracer's samples differ a little from one render to the next.
    back = shoot(viewport, "color")
    far = 0
    for y in range(0, color.height(), 4):
        for x in range(0, color.width(), 4):
            a, b = color.pixelColor(x, y), back.pixelColor(x, y)
            far += max(abs(a.red() - b.red()), abs(a.green() - b.green()), abs(a.blue() - b.blue())) > 8
    log["checks"]["color comes back"] = back.size() == color.size() and far * 16 < color.width() * color.height() / 200
    log["done"] = True
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
