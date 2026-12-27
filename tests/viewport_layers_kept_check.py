"""The pictures a viewport with layers keeps between frames, checked on screen
(docs/in-progress/VIEWPORT_LAYERS.md section 9), run by hand:

    VL_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_layers_kept_check.py

A renderer isn't asked for a finished picture again, so one that should have changed and didn't
would stay on screen. After each kind of change (an edit, the time, the camera, a display option,
the selection, a renderer's settings, a layer's own properties) the viewport's picture is compared
with the one after an edit that shows nowhere, which makes all of them draw again. VL_BASE and
VL_LAYER are the renderers (default Storm for both). VL_OUT/result.json has for each change how
much of the picture is `stale`, which has to be 0 with Storm, and how much the change `changed`,
which has to be more, but for what a renderer doesn't draw (Embree the selection, say); VL_OUT/*.png are the pictures. The app quits at the end. The window must be
visible: macOS stops drawing one that is covered.
"""

import json
import os
import time
import traceback

OUT = os.environ["VL_OUT"]
STORM = "HdStormRendererPlugin"
EMBREE = "HdEmbreeRendererPlugin"
BASE = os.environ.get("VL_BASE", STORM)
LAYER = os.environ.get("VL_LAYER", STORM)
WAIT = float(os.environ.get("VL_WAIT", "4"))
log = {"base": BASE, "layer": LAYER, "changes": {}}

SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
    startTimeCode = 1
    endTimeCode = 48
)

def Xform "World"
{
    def Sphere "Sphere"
    {
        double radius = 1
        color3f[] primvars:displayColor = [(0.85, 0.1, 0.1)]
        double3 xformOp:translate = (-2.2, 1, 0)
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
        color3f[] primvars:displayColor = [(0.2, 0.8, 0.3)]
        double3 xformOp:translate = (2.4, 1, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def DistantLight "Sun"
    {
        float inputs:intensity = 8000
        float3 xformOp:rotateXYZ = (-50, 30, 0)
        uniform token[] xformOpOrder = ["xformOp:rotateXYZ"]
    }
    def DomeLight "Sky"
    {
        float inputs:intensity = 0.2
        asset inputs:texture:file = @sky.png@
    }
    def Camera "Camera"
    {
        float focalLength = 30
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0, 3, 10)
        float3 xformOp:rotateXYZ = (-12, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }
}

def Scope "Render"
{
    def RenderPass "Sphere"
    {
        uniform bool collection:renderVisibility:includeRoot = 0
        rel collection:renderVisibility:includes = </World/Sphere>
    }
}
"""

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEventLoop
    from PySide6.QtGui import QColor, QImage
    from pxr import Gf, UsdGeom

    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    with open(scene, "w") as file:
        file.write(SCENE)

    sky = QImage(64, 32, QImage.Format_RGB32)
    for y in range(sky.height()):
        for x in range(sky.width()):
            sky.setPixelColor(x, y, QColor(60 + 3 * x, 200 - 5 * y, 120))
    sky.save(os.path.join(OUT, "sky.png"))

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

    # How much of `a` isn't as in `b`, by more than rounding, or than a path tracer's noise.
    def differs(a, b):
        noise = 2 if viewport.renderer() == LAYER == STORM else 24
        a, b = bytes(a.constBits()), bytes(b.constBits())
        if len(a) != len(b):
            return 1.0
        off = sum(1 for i in range(0, len(a), 4) if max(abs(a[i + c] - b[i + c]) for c in range(3)) > noise)
        return round(off / (len(a) // 4), 5)

    stage = usdcc.usd.open_stage(scene)
    pump(2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = "/World/Camera"
    viewport.set_renderer(BASE)
    layer = viewport.add_layer(LAYER, name="Layer")
    layer.shading = "wireframe"
    if LAYER != STORM:
        layer.opacity = 0.5  # its surfaces cover the base

    def attribute(prim, name):
        return stage.GetPrimAtPath(f"/World/{prim}").GetAttribute(name)

    def translate(prim, to):
        attribute(prim, "xformOp:translate").Set(Gf.Vec3d(*to))

    options = {}

    def option(**changed):
        options.update(changed)
        viewport.set_display_overrides(options)

    def layer_is(**changed):
        for name, value in changed.items():
            setattr(layer, name, value)

    changes = [
        ("edit", lambda: translate("Sphere", (-2.2, 2, 0))),
        ("color", lambda: attribute("Cone", "primvars:displayColor").Set([(0.9, 0.8, 0.1)])),
        ("time", lambda: usdcc.usd.set_current_time(40, stage)),
        ("camera", lambda: translate("Camera", (1, 3, 9))),
        ("no-camera-light", lambda: option(cameraLight=False)),
        ("sky", lambda: option(domeLightTextures=False)),
        ("background", lambda: option(background="#204060")),
        ("sky-back", lambda: option(domeLightTextures=True)),
        ("light", lambda: attribute("Sun", "inputs:intensity").Set(2000)),
        ("no-scene-lights", lambda: option(sceneLights=False)),
        ("scene-lights", lambda: option(sceneLights=True)),
        ("hidden", lambda: UsdGeom.Imageable(stage.GetPrimAtPath("/World/Cube")).MakeInvisible()),
        ("shown", lambda: UsdGeom.Imageable(stage.GetPrimAtPath("/World/Cube")).MakeVisible()),
        ("complexity", lambda: option(complexity="veryHigh")),
        ("solid-selection", lambda: (option(selectionStyle="solid"), usdcc.usd.select(["/World/Cone"]))),
        ("selection", lambda: usdcc.usd.select(["/World/Cube"])),
        ("selection-color", lambda: option(selectionColor="#30ff60")),
        ("no-selection", lambda: usdcc.usd.select([])),
        ("render-scale", lambda: option(renderScale=25)),
        ("layer-scale", lambda: layer_is(render_scale=100)),
        ("full-scale", lambda: (option(renderScale=100), layer_is(render_scale=None))),
        ("layer-shading", lambda: layer_is(shading="flat") if LAYER == STORM else layer_is(opacity=0.9)),
        ("layer-pass", lambda: layer_is(render_pass="/Render/Sphere")),
        ("layer-opacity", lambda: layer_is(opacity=0.3)),
        ("layer-full-scene", lambda: layer_is(render_pass=None, shading="wireframe", opacity=0.5)),
        ("color-by", lambda: viewport.set_primvar_coloring("displayColor", lit=False)),
        ("no-color-by", lambda: viewport.set_primvar_coloring(None)),
        ("base-renderer", lambda: viewport.set_renderer(EMBREE if BASE == STORM else STORM)),
        ("base-back", lambda: viewport.set_renderer(BASE)),
    ]
    if BASE == EMBREE:
        changes.append(("base-setting", lambda: viewport.set_renderer_setting("enableAmbientOcclusion", False)))
    last = picture("00-start")
    for number, (name, change) in enumerate(changes, 1):
        change()
        kept = picture(f"{number:02d}-{name}")
        stage.GetPrimAtPath("/World").SetCustomDataByKey("drawnAgain", number)
        again = picture(f"{number:02d}-{name}-again")
        log["changes"][name] = {"stale": differs(kept, again), "changed": differs(kept, last)}
        last = again
    log["most_stale"] = max(entry["stale"] for entry in log["changes"].values())
    log["without_effect"] = [name for name, entry in log["changes"].items() if entry["changed"] == 0]
    log["done"] = True
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
