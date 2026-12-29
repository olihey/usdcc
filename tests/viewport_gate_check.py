"""The resolution gate's picture, checked on screen (docs/done/VIEWPORT_CAMERA.md section 4), run
by hand:

    VG_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_gate_check.py

By default Hydra renders the gate alone. For two shapes of gate, and for what else draws in the
viewport (the grid, a selection's outline, layers, also with the renderer under them hidden, Hidden
Line, a render scale), the picture is compared with the one that has the scene around the gate too:
`inside` is how much of the gate differs, which has to be next to nothing with Storm (under 1 %, and
2 % at a render scale: the two pictures are scaled to the gate from slightly different points), and
`outside` how much around it isn't the background, which has to be 0. Then a click on a prim in the
gate and on one outside it, and the size of a playblast's frame, which is the resolution.
VG_RENDERER is the renderer (default Storm). VG_OUT/result.json has it all; VG_OUT/*.png are the
pictures. The app quits at the end. The window must be visible.
"""

import json
import os
import time
import traceback

OUT = os.environ["VG_OUT"]
STORM = "HdStormRendererPlugin"
RENDERER = os.environ.get("VG_RENDERER", STORM)
WAIT = float(os.environ.get("VG_WAIT", "10"))
BACKGROUND = (32, 64, 96)
log = {"renderer": RENDERER, "cases": {}}

SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{
    def Mesh "Ground"
    {
        uniform token subdivisionScheme = "none"
        float3[] extent = [(-40, 0, -40), (40, 0, 40)]
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(-40, -0.01, 40), (40, -0.01, 40), (40, -0.01, -40), (-40, -0.01, -40)]
        color3f[] primvars:displayColor = [(0.5, 0.5, 0.45)]
    }
    def Cube "Middle"
    {
        double size = 2
        color3f[] primvars:displayColor = [(0.85, 0.2, 0.1)]
        double3 xformOp:translate = (0, 1, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def Cube "Long"
    {
        double size = 1
        color3f[] primvars:displayColor = [(0.2, 0.4, 0.9)]
        double3 xformOp:translate = (0, 0.5, -3)
        float3 xformOp:scale = (60, 1, 1)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:scale"]
    }
    def Camera "Camera"
    {
        float focalLength = 30
        float2 clippingRange = (0.1, 200)
        double3 xformOp:translate = (0, 4, 12)
        float3 xformOp:rotateXYZ = (-15, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }
}
"""


def gate_in(window, picture, wide, high):
    """The gate's edges in a picture of the window: fitted in the window, then rounded as gatePixels() does."""
    width, height = window.width(), window.height()
    aspect = wide / high
    w, h = (width, width / aspect) if width / height < aspect else (height * aspect, height)
    x, y = (width - w) / 2, (height - h) / 2
    across, down = picture.width() / width, picture.height() / height
    return int(x * across + 0.5), int(y * down + 0.5), int((x + w) * across + 0.5), int((y + h) * down + 0.5)


try:
    import usdcc.app
    import usdcc.tools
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

    def picture(name):
        start = time.time()
        pump(0.4)
        while time.time() - start < WAIT and not viewport.is_converged():
            pump(0.1)
        path = os.path.join(OUT, name + ".png")
        if not viewport.grab(path):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        return QImage(path).convertToFormat(QImage.Format_RGB32)

    def differs(a, b, gate):
        """The share of the gate that isn't as in `b`, and of what is around it that isn't the background."""
        left, top, right, bottom = gate
        noise = 2 if RENDERER == STORM else 24
        rows_a, rows_b, line = bytes(a.constBits()), bytes(b.constBits()), a.bytesPerLine()
        plain = tuple(reversed(BACKGROUND))
        off = counted = drawn = around = 0
        for y in range(0, a.height(), 2):
            for x in range(0, a.width(), 2):
                at = y * line + x * 4
                here = rows_a[at : at + 3]
                if left <= x < right and top <= y < bottom:
                    counted += 1
                    off += max(abs(p - q) for p, q in zip(here, rows_b[at : at + 3])) > noise
                else:
                    around += 1
                    drawn += max(abs(p - q) for p, q in zip(here, plain)) > 1
        return {"inside": round(off / max(1, counted), 5), "outside": round(drawn / max(1, around), 5), "around": around}

    stage = usdcc.usd.open_stage(scene)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = "/World/Camera"
    viewport.set_renderer(RENDERER)
    window = next(w for w in QGuiApplication.allWindows() if w.metaObject().className().endswith("HydraViewportWindow") and w.isExposed())
    base = {"background": "#%02x%02x%02x" % BACKGROUND, "cameraGizmos": "off", "showGrid": False}

    def layer(blend):
        added = viewport.add_layer(STORM, name="Layer")
        added.shading = "wireframe"
        added.blend = blend
        return added

    layers = []
    cases = [
        ("plain", {}, None),
        ("grid", {"showGrid": True}, None),
        ("outline", {}, lambda: usdcc.usd.select(["/World/Long"])),
        ("wireframe-selection", {"selectionStyle": "wireframe"}, None),
        ("outline-in-frame", {"hvtOutline": True}, None),
        ("hidden-line", {"shading": "hiddenLine"}, lambda: usdcc.usd.select([])),
        ("render-scale", {"renderScale": 50}, None),
        ("layer", {}, lambda: layers.append(layer("over"))),
        ("layer-depth", {}, lambda: setattr(layers[0], "blend", "depthTested")),
        ("layer-alone", {}, None),
    ]
    for shape in ("1080x1080", "2048x858"):
        wide, high = map(int, shape.split("x"))
        for name, options, prepare in cases:
            if prepare and not (layers and name == "layer"):
                prepare()
            elif layers and name == "layer":
                layers[0].blend = "over"
            for entry in layers:
                entry.enabled = name.startswith("layer")
            viewport.base_shown = name != "layer-alone"
            both = []
            for outside in (True, False):
                viewport.set_display_overrides({**base, **options, "resolution": shape, "renderOutsideGate": outside})
                both.append(picture(f"{shape}-{name}-{'whole' if outside else 'gate'}"))
            whole, alone = both
            gate = gate_in(window, alone, wide, high)
            log["cases"][f"{shape}-{name}"] = differs(alone, whole, gate)

    # A click in the gate, and one on the long cube outside it.
    viewport.base_shown = True
    viewport.set_display_overrides({**base, "resolution": "1080x1080"})
    for entry in layers:
        entry.enabled = False
    picture("clicks")
    ratio = window.devicePixelRatio()
    whole = QImage(os.path.join(OUT, "1080x1080-plain-whole.png"))
    gate = gate_in(window, whole, 1080, 1080)

    def blue(x, y):
        color = whole.pixelColor(x, y)
        return color.blue() > color.red() * 1.5 and (color.red(), color.green(), color.blue()) != BACKGROUND

    def on_long(columns):
        return next((x, y) for x in columns for y in range(whole.height()) if blue(x, y) and blue(x, min(y + 6, whole.height() - 1)))

    def click(x, y):
        at = QPointF(x / ratio, (y + 3) / ratio)
        usdcc.usd.select([])
        for kind, buttons in ((QEvent.MouseButtonPress, Qt.LeftButton), (QEvent.MouseButtonRelease, Qt.NoButton)):
            QCoreApplication.sendEvent(window, QMouseEvent(kind, at, window.mapToGlobal(at), Qt.LeftButton, buttons, Qt.NoModifier))
        pump(0.3)
        return [str(path) for path in usdcc.usd.selected_paths()]

    usdcc.tools.set_active_tool("select")
    log["gate"] = gate
    log["click_inside"] = click(*on_long(range(gate[0] + 20, gate[2])))
    log["click_outside"] = click(*on_long(range(10, gate[0] - 10)))
    viewport.set_display_overrides({**base, "resolution": "1080x1080", "renderOutsideGate": True})
    pump(0.5)
    log["click_outside_rendered"] = click(*on_long(range(10, gate[0] - 10)))

    # A playblast has the gate alone.
    viewport.set_display_overrides({**base, "resolution": "1080x1080"})
    pump(0.5)
    files = viewport.playblast(os.path.join(OUT, "blast.####.png"), 1, 1, 1)
    frame = QImage(files[0])
    log["playblast"] = [frame.width(), frame.height()]
    log["window"] = [whole.width(), whole.height()]
    log["done"] = True
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
