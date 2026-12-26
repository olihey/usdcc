"""Several layers in a viewport: a render pass each, Depth Tested and picking, checked on screen
(docs/in-progress/VIEWPORT_LAYERS.md section 9), run by hand:

    VL_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_layers_edit_check.py

The scene is in four passes: the ground and a wall, a sphere half in the wall, a cube behind it,
and a cone in front. The picture of the whole scene by one renderer is what the passes, drawn as
the base and three Depth Tested layers, have to give together; drawn Over, the cube shows through
the wall. VL_BASE and VL_LAYER are the renderers (default Storm for both). Then clicks on what
only a layer has pick it. VL_OUT/*.png are the pictures, VL_OUT/result.json what was found, and
the app quits at the end. The window must be visible: macOS stops drawing one that is covered.
"""

import json
import math
import os
import time
import traceback

OUT = os.environ["VL_OUT"]
STORM = "HdStormRendererPlugin"
BASE = os.environ.get("VL_BASE", STORM)
LAYER = os.environ.get("VL_LAYER", STORM)
WAIT = float(os.environ.get("VL_WAIT", "6"))
SHAPES = ("Ground", "Wall", "Sphere", "Cube", "Cone")
PASSES = {"Room": ("Ground", "Wall"), "Sphere": ("Sphere",), "Cube": ("Cube",), "Cone": ("Cone",)}
log = {"base": BASE, "layer": LAYER}


def shape(kind, name, at, color, extra=""):
    return f"""
    def {kind} "{name}"
    {{
        color3f[] primvars:displayColor = [{color}]
        double3 xformOp:translate = {at}
        uniform token[] xformOpOrder = ["xformOp:translate"]
        {extra}
    }}"""


def render_pass(name, kept):
    pruned = ", ".join(f"</World/{s}>" for s in SHAPES if s not in kept)
    return f"""
        def RenderPass "{name}" (prepend apiSchemas = ["CollectionAPI:prune"])
        {{
            prepend rel collection:prune:includes = [{pruned}]
        }}"""


SCENE = f"""#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{{
    def Mesh "Ground"
    {{
        uniform token subdivisionScheme = "none"
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(-6, 0, 6), (6, 0, 6), (6, 0, -6), (-6, 0, -6)]
        color3f[] primvars:displayColor = [(0.5, 0.5, 0.5)]
    }}
    {shape("Cube", "Wall", "(0, 1, 0)", "(0.8, 0.7, 0.3)", "double size = 2")}
    {shape("Sphere", "Sphere", "(-1.6, 1, 0.6)", "(0.85, 0.1, 0.1)", "double radius = 1")}
    {shape("Cube", "Cube", "(0.4, 1.4, -2.4)", "(0.2, 0.4, 0.9)", "double size = 2.8")}
    {shape("Cone", "Cone", "(1.6, 0.8, 1.6)", "(0.2, 0.8, 0.3)", "double radius = 0.7\n        double height = 1.6")}
    def Camera "Flat"
    {{
        token projection = "orthographic"
        float horizontalAperture = 120
        float verticalAperture = 80
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0, 4, 11)
        float3 xformOp:rotateXYZ = (-15, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }}
    def Camera "Camera"
    {{
        float focalLength = 30
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0, 4, 11)
        float3 xformOp:rotateXYZ = (-15, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }}
}}

def Scope "Render"
{{{"".join(render_pass(name, kept) for name, kept in PASSES.items())}
}}
"""

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEvent, QEventLoop, QPointF, Qt, QTimer
    from PySide6.QtGui import QAction, QGuiApplication, QImage, QMouseEvent
    from PySide6.QtWidgets import QApplication
    from pxr import Gf, UsdGeom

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
        while time.time() - start < WAIT and not viewport.is_converged():
            pump(0.1)
        path = os.path.join(OUT, name + ".png")
        if not viewport.grab(path):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        return QImage(path).convertToFormat(QImage.Format_RGB32)

    # How much of `a` isn't as in `b`: a pixel differs by more than an edge's rounding.
    def differs(a, b):
        a, b = bytes(a.constBits()), bytes(b.constBits())
        if len(a) != len(b):
            return 1.0
        off = sum(1 for i in range(0, len(a), 4) if max(abs(a[i + c] - b[i + c]) for c in range(3)) > 24)
        return round(off / (len(a) // 4), 5)

    stage = usdcc.usd.open_stage(scene)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = "/World/Camera"
    viewport.set_renderer(BASE)
    # Other ways to look at it, with another depth buffer each.
    def looks(name):
        found = {}
        viewport.camera = "/World/Flat"
        found["orthographic"] = picture(f"{name}-orthographic")
        viewport.camera = "/World/Camera"
        viewport.set_display_overrides({"renderScale": 50})
        found["half_scale"] = picture(f"{name}-half-scale")
        viewport.set_display_overrides({})
        return found

    whole_looks = looks("1-whole")
    whole = picture("1-whole")

    layers = {}
    for name in ("Sphere", "Cube", "Cone"):
        layers[name] = viewport.add_layer(LAYER, name=name)
        layers[name].shading = "smooth"
        layers[name].render_pass = f"/Render/{name}"
    log["over_the_whole_scene"] = differs(picture("2-over-whole"), whole)

    # The base in its pass: from here on the four of them are the scene. A viewport's own pass is
    # its options menu's, which a script has no call for.
    def base_pass(name):
        panels = [w for w in QApplication.allWidgets() if w.objectName() == "panelMenuButton"]
        done = []
        for button in panels:
            def pick():
                menu = QApplication.activePopupWidget()
                action = menu and next((a for a in menu.findChildren(QAction) if a.objectName() == f"renderPass:{name}"), None)
                if action:
                    action.trigger()
                    done.append(name)
                while QApplication.activePopupWidget():
                    QApplication.activePopupWidget().close()

            QTimer.singleShot(400, pick)
            button.click()
            pump(0.5)
            if done:
                return
        raise RuntimeError(f"no pass {name} in a menu")

    base_pass("/Render/Room")
    log["over"] = differs(picture("3-over"), whole)
    for layer in layers.values():
        layer.blend = "depthTested"
    log["depth_tested"] = differs(picture("4-depth-tested"), whole)
    for look, shown in looks("4-depth-tested").items():
        log["depth_tested_" + look] = differs(shown, whole_looks[look])
    layers["Cone"].index = 0
    log["depth_tested_another_order"] = differs(picture("5-depth-tested-order"), whole)
    layers["Cube"].opacity = 0.5
    log["half_a_cube"] = differs(picture("6-half-a-cube"), whole)
    layers["Cube"].opacity = 1.0

    # A click where a point of the scene is, and what it picks.
    window = next(w for w in QGuiApplication.allWindows() if w.metaObject().className().endswith("HydraViewportWindow") and w.isExposed())

    def click(point):
        view = usdcc.app.active_viewport_camera()
        eye = view.transform.GetInverse().Transform(Gf.Vec3d(*point))
        reach = -eye[2] * math.tan(math.radians(view.fov_y) / 2)
        at = QPointF((eye[0] / (reach * view.aspect) + 1) * window.width() / 2, (1 - eye[1] / reach) * window.height() / 2)
        there = QPointF(window.mapToGlobal(at.toPoint()))
        for kind, buttons in ((QEvent.MouseButtonPress, Qt.LeftButton), (QEvent.MouseButtonRelease, Qt.NoButton)):
            QCoreApplication.sendEvent(window, QMouseEvent(kind, at, there, Qt.LeftButton, buttons, Qt.NoModifier))
        pump(0.5)
        return [str(p) for p in usdcc.usd.selected_paths()]

    points = {"Wall": (0, 1.2, 1), "Cone": (1.6, 0.8, 1.9), "Sphere": (-2.1, 1.2, 1.4), "Cube": (0.4, 2.7, -1)}
    usdcc.usd.select([])
    # The nearest wins, the base's or a layer's.
    for name, on in (("with_layers", True), ("without", False)):
        for layer in layers.values():
            layer.enabled = on
        picture(f"7-picking-{name}")
        log["picked_" + name] = {}
        for shown, point in points.items():
            usdcc.usd.select([])
            log["picked_" + name][shown] = click(point)
    for layer in layers.values():
        layer.enabled = True
    layers["Cone"].shading = "hiddenLine"
    layers["Cone"].blend = "over"
    layers["Cube"].renderer = "HdEmbreeRendererPlugin" if LAYER == STORM else STORM
    layers["Cube"].shading = "smooth"
    picture("8-three-renderers")
    log["done"] = True
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
