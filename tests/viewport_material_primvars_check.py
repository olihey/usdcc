"""Materials that read primvars, on Storm, once they change in a viewport, checked on screen, run by hand:

    MO_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_material_primvars_check.py

Curves, points, a mesh and a mesh of two GeomSubsets share a MaterialX material that glows green by a primvar of their own
(ND_geompropvalue_float): without the primvar's values they are black. They have to glow as before once the scene materials
are switched off and on again, each time. Curves without a material have to glow once it is bound to them. In a second stage
the material reads no primvar, or one that is 0, and they have to glow once it is edited to read the right one.
MO_OUT/result.json has how green each one is in each picture, and "failed" the pictures that are wrong. MO_STAGE, with
MO_CAMERA, checks another stage instead: only that its picture is the same once its materials are back. The app quits at the
end. The window must be visible: macOS stops drawing one that is covered.
"""

import json
import os
import time
import traceback

OUT = os.environ["MO_OUT"]
STAGE = os.environ.get("MO_STAGE")
CAMERA = os.environ.get("MO_CAMERA", "/World/Camera")
STORM = "HdStormRendererPlugin"
PRIMS = ("Curves", "Points", "Mesh", "Parts", "Late")  # from left to right, a fifth of the picture each
log = {"green": {}, "differs": {}, "failed": []}

VALUES = """float[] primvars:amount = [1, 1, 1, 1] (interpolation = "vertex")
        float[] primvars:dark = [0, 0, 0, 0] (interpolation = "vertex")"""
MATERIAL = """
    def Material "Glow"
    {
        token outputs:mtlx:surface.connect = </World/Glow/Surface.outputs:out>
        def Shader "Amount"
        {
            uniform token info:id = "ND_geompropvalue_float"
            string inputs:geomprop = "amount"
            float outputs:out
        }
        def Shader "Surface"
        {
            uniform token info:id = "ND_standard_surface_surfaceshader"
            float inputs:base = 0
            float inputs:specular = 0
            EMISSION
            color3f inputs:emission_color = (0, 1, 0)
            token outputs:out
        }
    }
"""


def curves(name, x, bound):
    binding = "rel material:binding = </World/Glow>" if bound else ""
    return f"""
    def BasisCurves "{name}" (prepend apiSchemas = ["MaterialBindingAPI"])
    {{
        uniform token type = "linear"
        int[] curveVertexCounts = [2, 2]
        point3f[] points = [({x - 0.3}, -1, 0), ({x - 0.3}, 1, 0), ({x + 0.3}, -1, 0), ({x + 0.3}, 1, 0)]
        float[] widths = [0.4] (interpolation = "constant")
        {VALUES}
        {binding}
    }}
"""


def part(name, face):
    return f"""
        def GeomSubset "{name}" (prepend apiSchemas = ["MaterialBindingAPI"])
        {{
            uniform token elementType = "face"
            uniform token familyName = "materialBind"
            int[] indices = [{face}]
            rel material:binding = </World/Glow>
        }}
"""


SCENE = f"""#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{{
    {MATERIAL}
    {curves("Curves", -4, True)}
    def Points "Points" (prepend apiSchemas = ["MaterialBindingAPI"])
    {{
        point3f[] points = [(-2, -0.7, 0), (-2, -0.5, 0), (-2, 0.5, 0), (-2, 0.7, 0)]
        float[] widths = [0.8, 0.8, 0.8, 0.8] (interpolation = "vertex")
        {VALUES}
        rel material:binding = </World/Glow>
    }}
    def Mesh "Mesh" (prepend apiSchemas = ["MaterialBindingAPI"])
    {{
        uniform token subdivisionScheme = "none"
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(-0.5, -1, 0), (0.5, -1, 0), (0.5, 1, 0), (-0.5, 1, 0)]
        {VALUES}
        rel material:binding = </World/Glow>
    }}
    def Mesh "Parts"
    {{
        uniform token subdivisionScheme = "none"
        int[] faceVertexCounts = [3, 3]
        int[] faceVertexIndices = [0, 1, 2, 0, 2, 3]
        point3f[] points = [(1.5, -1, 0), (2.5, -1, 0), (2.5, 1, 0), (1.5, 1, 0)]
        {VALUES}
        uniform token subsetFamily:materialBind:familyType = "partition"
        {part("Below", 0)}
        {part("Above", 1)}
    }}
    {curves("Late", 4, False)}
    def Camera "Camera"
    {{
        float focalLength = 24
        float horizontalAperture = 24
        float verticalAperture = 12
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (0, 0, 10)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }}
}}
"""

try:
    import usdcc.app
    import usdcc.usd
    from pxr import Sdf, UsdShade
    from PySide6.QtCore import QCoreApplication, QEventLoop
    from PySide6.QtGui import QGuiApplication, QImage

    os.makedirs(OUT, exist_ok=True)
    scenes = {}
    for name, emission in (("reads", "inputs:emission.connect = </World/Glow/Amount.outputs:out>"), ("plain", "inputs:emission = 0")):
        scenes[name] = os.path.join(OUT, name + ".usda")
        with open(scenes[name], "w") as file:
            file.write(SCENE.replace("EMISSION", "float " + emission))

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def picture(name):
        end = time.time() + (30 if STAGE else 6)
        pump(3 if STAGE else 0.6)
        while time.time() < end and not viewport.is_converged():
            pump(0.05)
        log.setdefault("converged", {})[name] = viewport.is_converged()
        windows = [w for w in QGuiApplication.allWindows() if w.metaObject().className().endswith("HydraViewportWindow")]
        if not any(w.isExposed() for w in windows):
            raise RuntimeError(f"the viewport was covered at {name}: its pictures are old ones")
        path = os.path.join(OUT, name + ".png")
        if not viewport.grab(path):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        return QImage(path).convertToFormat(QImage.Format_RGB32)

    # How green the middle of each prim is, 0 to 255: the camera's picture is as wide as the viewport.
    def glows(name, image, wanted):
        found = {}
        for index, prim in enumerate(PRIMS):
            # The curves are two strands beside the middle of their fifth, the points two blobs above and below it.
            dx, dy = (0.3, 0.1) if prim in ("Curves", "Late") else (0, 0.6)
            unit = image.width() / 10
            x, y = image.width() / 2 + (2 * index - 4 + dx) * unit, image.height() / 2 - dy * unit
            color = image.pixelColor(int(x), int(y))
            found[prim] = color.green() - color.red()
        log["green"][name] = found
        if any((found[prim] > 100) != (prim in wanted) for prim in PRIMS):
            log["failed"].append(name)

    # Whether the picture is the one before, or has to be another.
    def compare(name, image, wanted_same):
        a, b = bytes(image.constBits()), bytes(before.constBits())
        off = sum(1 for i in range(0, len(a), 4) if max(abs(a[i + c] - b[i + c]) for c in range(3)) > 2)
        log["differs"][name] = round(off / (len(a) // 4), 5)
        if (off <= 0.0005 * (len(a) // 4)) != wanted_same:
            log["failed"].append(name + (" differs" if wanted_same else " is as before"))

    def bind_late():
        glow = UsdShade.Material(stage.GetPrimAtPath("/World/Glow"))
        UsdShade.MaterialBindingAPI(stage.GetPrimAtPath("/World/Late")).Bind(glow)

    stage = usdcc.usd.open_stage(STAGE or scenes["reads"])
    pump(5 if STAGE else 2)
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    viewport.camera = CAMERA
    viewport.set_renderer(STORM)
    viewport.set_display_overrides({})
    bound = PRIMS[:4]
    before = picture("before")
    if not STAGE:
        glows("before", before, bound)
    for turn in (1, 2):
        viewport.set_display_overrides({"sceneMaterials": False})
        compare(f"off-{turn}", picture(f"off-{turn}"), False)
        viewport.set_display_overrides({})
        back = picture(f"back-{turn}")
        if not STAGE:
            glows(f"back-{turn}", back, bound)
        compare(f"back-{turn}", back, True)
    if not STAGE:
        bind_late()
        glows("bound", picture("bound"), PRIMS)
        UsdShade.MaterialBindingAPI(stage.GetPrimAtPath("/World/Late")).UnbindAllBindings()
        picture("unbound")
        bind_late()
        glows("bound-again", picture("bound-again"), PRIMS)

        usdcc.usd.close_stage(stage)
        stage = usdcc.usd.open_stage(scenes["plain"])
        pump(2)
        viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
        viewport.camera = CAMERA
        glows("plain", picture("plain"), ())
        bind_late()
        glows("plain-bound", picture("plain-bound"), ())
        emission = UsdShade.Shader(stage.GetPrimAtPath("/World/Glow/Surface")).GetInput("emission").GetAttr()
        name = UsdShade.Shader(stage.GetPrimAtPath("/World/Glow/Amount")).GetInput("geomprop")
        name.Set("dark")
        emission.SetConnections(["/World/Glow/Amount.outputs:out"])
        glows("reads-dark", picture("reads-dark"), ())
        name.Set("amount")
        glows("reads-amount", picture("reads-amount"), PRIMS)
        name.Set("dark")
        viewport.set_display_overrides({"sceneMaterials": False})
        picture("dark-off")
        viewport.set_display_overrides({})
        glows("dark-back", picture("dark-back"), ())
        other = UsdShade.Shader.Define(stage, "/World/Glow/Other")
        other.CreateIdAttr("ND_geompropvalue_float")
        other.CreateInput("geomprop", Sdf.ValueTypeNames.String).Set("amount")
        other.CreateOutput("out", Sdf.ValueTypeNames.Float)
        emission.SetConnections(["/World/Glow/Other.outputs:out"])
        glows("reads-by-new-node", picture("reads-by-new-node"), PRIMS)
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT, "result.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(0)
