"""A layer's lines in mirrors, checked from the viewport's pictures
(docs/in-progress/VIEWPORT_LAYERS.md section 3.1), run by hand where usdcc Render and usdcc NPR are:

    ML_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_mirror_lines_check.py

Shows a red cube over a floor whose left half is a mirror and whose right half glows and reflects a
little, in usdcc Render with a layer of usdcc NPR, and takes the viewport's picture without lines in
mirrors, with them, with the layer at half its opacity, and without the layer. Then the first two over
Storm, which can't tell its reflected light: the lines are plainly over it, on the glow too, so they
were there to be hidden. ML_OUT/result.json has what came of it, and "failed" the names of what isn't as it should be. The app quits at the end.
The window must be visible: macOS stops drawing one that is covered.
"""

import json
import os
import time
import traceback

OUT = os.environ["ML_OUT"]
BASE, LINES = "HdUcrRendererPlugin", "HdUsdccNprRendererPlugin"
SHOW = f"Renderers/{LINES}/npr:reflection:show"
log = {"failed": []}


def half(name, x0, x1, inputs):
    return f"""
    def Mesh "{name}" (prepend apiSchemas = ["MaterialBindingAPI"])
    {{
        uniform token subdivisionScheme = "none"
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [({x0}, 0, 7), ({x1}, 0, 7), ({x1}, 0, -3), ({x0}, 0, -3)]
        rel material:binding = </World/{name}/Look>
        def Material "Look"
        {{
            token outputs:surface.connect = </World/{name}/Look/Surface.outputs:surface>
            def Shader "Surface"
            {{
                uniform token info:id = "UsdPreviewSurface"
                float inputs:roughness = 0
                {inputs}
                token outputs:surface
            }}
        }}
    }}"""


SCENE = f"""#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{{
    def Cube "Cube"
    {{
        double size = 1.6
        color3f[] primvars:displayColor = [(0.8, 0.1, 0.1)]
        double3 xformOp:translate = (0, 2.4, 0)
        float3 xformOp:rotateXYZ = (0, 25, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }}
    def DomeLight "Sky"
    {{
        float inputs:intensity = 0.7
    }}
    def Camera "Camera"
    {{
        float focalLength = 20
        float horizontalAperture = 36
        float verticalAperture = 24
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0, 1.2, 8)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }}
{half("Mirror", -5, 0, "float inputs:metallic = 1")}
{half("Glow", 0, 5, "color3f inputs:emissiveColor = (0.4, 0.4, 0.4)\n                float inputs:ior = 1.9")}
}}
"""

try:
    import usdcc.app
    import usdcc.settings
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
        pump(0.6)
        while time.time() - start < 15 and not viewport.is_converged():
            pump(0.05)
        if not viewport.is_converged():
            log["failed"].append(f"{name}: still not finished")
        path = os.path.join(OUT, name + ".png")
        viewport.grab(path)
        return QImage(path).convertToFormat(QImage.Format_RGB32)

    # How much darker `image` is than `other` in one half of the floor: how many pixels by more than
    # 12 of 255, and the most.
    def darker(image, other, left):
        width, height = image.width(), image.height()
        middle, pixels, most = width // 2, 0, 0
        for y in range(height * 11 // 20, height):
            for x in range(0, middle - 4) if left else range(middle + 4, width):
                a, b = image.pixelColor(x, y), other.pixelColor(x, y)
                by = max(b.red() - a.red(), b.green() - a.green(), b.blue() - a.blue())
                pixels, most = pixels + (by > 12), max(most, by)
        return {"pixels": pixels, "most": most}

    def check(name, right):
        if not right:
            log["failed"].append(name)

    for renderer in (BASE, LINES):
        usdcc.app.renderer_settings_info(renderer)  # defines them
    usdcc.settings.set(SHOW, False)
    stage = usdcc.usd.open_stage(scene)
    pump(1)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = "/World/Camera"
    check("usdcc Render is there", viewport.set_renderer(BASE))
    plain = picture("1-without-layer")
    layer = viewport.add_layer(LINES)
    without = picture("2-no-lines-in-mirrors")
    usdcc.settings.set(SHOW, True)
    whole = picture("3-lines-in-mirrors")
    layer.opacity = 0.5
    softer = picture("4-half-opacity")
    viewport.remove_layer(layer)
    after = picture("5-layer-removed")
    viewport.set_renderer("HdStormRendererPlugin")
    viewport.add_layer(LINES)
    storm = picture("6-over-storm")
    usdcc.settings.set(SHOW, False)
    storm_without = picture("7-over-storm-no-lines-in-mirrors")

    log["mirror"], log["glow"] = darker(whole, without, True), darker(whole, without, False)
    log["mirror_half"] = darker(softer, without, True)
    log["left_over"] = [darker(after, plain, side) for side in (True, False)]
    log["glow_storm"] = darker(storm, storm_without, False)
    check("the mirror has lines", log["mirror"]["pixels"] > 100 and log["mirror"]["most"] > 60)
    check("the glow hides them", log["glow"]["most"] < 40)
    check("which has some", log["glow_storm"]["pixels"] > 100 and log["glow_storm"]["most"] > 60)
    check("half the opacity is weaker", 0 < log["mirror_half"]["most"] < log["mirror"]["most"])
    check("nothing is left of them", all(side["pixels"] < 20 for side in log["left_over"]))
    usdcc.settings.reset(SHOW)
except Exception:
    log["failed"].append("the check itself")
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(1 if log["failed"] else 0)
