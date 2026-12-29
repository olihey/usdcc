"""A viewport's setup saved to its stage and back after opening the file again, checked on screen
(docs/done/VIEWPORT_IN_STAGE.md section 10), run by hand, the second line after the first:

    VS_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_stage_setup_check.py
    VS_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/viewport_stage_setup_check.py <folder>/scene.usda

A viewport gets a renderer with a setting of its own, two layers, one of them of a render pass, and
a camera. Its picture is taken, and the setup and the stage are saved. Then the stage is closed and
opened with each choice of Settings > Viewport > The stage's viewport setup, and in the second run
named on the command line. VS_BASE and VS_LAYER are the renderers (default Embree and Storm), and
VS_SETTINGS the base's settings to change, as JSON (default: half of its first number). For Cycles,
whose noise shows whether they are used:

    VS_BASE=HdCyclesPlugin VS_SETTINGS='{"cycles:samples": 1, "cycles:integrator:max_bounce": 0}'

VS_OUT/result.json has how much of the picture differs with each: a lot for `ignored` and `asking`,
next to nothing for `loaded` from the menu, `asked` and `applied`; `noise` is what two pictures of
one viewport differ by. `other_renderer` is without the base's, and `taken` with it back from the
final render, which has to be next to nothing too. `reset` is without the base's settings: more than
`noise` if the picture shows them. `final_settings` is what the final render's prim got. `state` has
what isn't as it was, which has to be empty.
VS_OUT/result-start.json has `started` and `state` for the second run. VS_OUT/*.png are the pictures,
also of the menu and the question. The app quits at the end. The window must be visible: macOS stops
drawing one that is covered.
"""

import json
import os
import time
import traceback

log = {}
OUT = os.environ.get("VS_OUT", "")

SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{
    def Sphere "Sphere"
    {
        color3f[] primvars:displayColor = [(0.85, 0.1, 0.1)]
        double3 xformOp:translate = (-2.2, 1, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def Cube "Cube"
    {
        double size = 1.6
        color3f[] primvars:displayColor = [(0.2, 0.4, 0.9)]
        double3 xformOp:translate = (0, 0.8, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
    def Camera "Camera"
    {
        float focalLength = 30
        float2 clippingRange = (0.1, 100)
        double3 xformOp:translate = (1, 3, 8)
        float3 xformOp:rotateXYZ = (-14, 6, 0)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }
}

def DomeLight "Dome"
{
    float inputs:intensity = 0.6
}

def DistantLight "Sun"
{
    float inputs:intensity = 3
    float3 xformOp:rotateXYZ = (-50, 30, 0)
    uniform token[] xformOpOrder = ["xformOp:rotateXYZ"]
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
    import usdcc.settings
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEventLoop, Qt, QTimer
    from PySide6.QtGui import QImage
    from PySide6.QtWidgets import QAbstractButton, QApplication, QMenu, QMessageBox

    BASE = os.environ.get("VS_BASE", "HdEmbreeRendererPlugin")
    LAYER = os.environ.get("VS_LAYER", "HdStormRendererPlugin")
    WAIT = float(os.environ.get("VS_WAIT", "6"))
    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    started = usdcc.usd.current_stage()
    if started is None:
        with open(scene, "w") as file:
            file.write(SCENE)

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    # Only a strip of the window has to be on the screen, and the user's app stays in front.
    window = usdcc.app.main_window()
    if os.environ.get("VS_STRIP"):
        window.setAttribute(Qt.WA_ShowWithoutActivating)
        screen = QApplication.primaryScreen().geometry()
        window.setGeometry(screen.right() - 160, screen.top() + 80, 1100, 760)

    def picture(viewport, name):
        start = time.time()
        pump(0.5)
        while time.time() - start < WAIT and not viewport.is_converged():
            pump(0.1)
        path = os.path.join(OUT, name + ".png")
        if not viewport.grab(path):
            raise RuntimeError(f"no picture {name}: is the viewport covered?")
        return QImage(path).convertToFormat(QImage.Format_RGB32)

    def differs(a, b):
        a, b = bytes(a.constBits()), bytes(b.constBits())
        if len(a) != len(b):
            return 1.0
        off = sum(1 for i in range(0, len(a), 4) if max(abs(a[i + c] - b[i + c]) for c in range(3)) > 24)
        return round(off / (len(a) // 4), 5)

    PROPERTIES = ("name", "enabled", "renderer", "shading", "render_pass", "blend", "opacity", "render_scale", "wait_for_picture")

    def state(viewport):
        overrides = viewport.display_overrides()
        return {
            "renderer": viewport.renderer(),
            "settings": viewport.renderer_settings(),
            "camera": viewport.camera,
            "base_shown": viewport.base_shown,
            "display": {key: overrides.get(key) for key in ("cameraLight", "complexity")},
            "layers": [{**{name: getattr(layer, name) for name in PROPERTIES}, "settings": layer.renderer_settings()}
                       for layer in viewport.layers()],
        }

    def viewport_on(stage):
        return next(v for v in usdcc.app.viewports() if v.stage() == stage)

    # What isn't as `wanted` says, both as JSON has them.
    def changed(viewport, wanted):
        now = json.loads(json.dumps(state(viewport)))
        return {key: [wanted[key], now[key]] for key in wanted if wanted[key] != now[key]}

    def finish(name):
        log["done"] = True
        with open(os.path.join(OUT, name), "w") as file:
            json.dump(log, file, indent=1)
        os._exit(0)

    if started is not None:
        pump(2)
        viewport = viewport_on(started)
        first = QImage(os.path.join(OUT, "1-set-up.png")).convertToFormat(QImage.Format_RGB32)
        log["started"] = differs(first, picture(viewport, "7-started"))
        with open(os.path.join(OUT, "state.json")) as file:
            log["state"] = changed(viewport, json.load(file))
        finish("result-start.json")

    stage = usdcc.usd.open_stage(scene)
    pump(2)
    viewport = viewport_on(stage)
    log["renderers"] = viewport.renderers()
    viewport.camera = "/World/Camera"
    viewport.set_renderer(BASE)
    defaults = viewport.renderer_settings()
    settings = json.loads(os.environ.get("VS_SETTINGS", "{}"))
    if not settings:
        first_number = next(key for key, value in defaults.items() if type(value) is int and value > 1)
        settings = {first_number: defaults[first_number] // 2}
    for key, value in settings.items():
        viewport.set_renderer_setting(key, value)
    log["settings"] = {key: [defaults[key], value] for key, value in settings.items()}
    viewport.set_display_overrides({"cameraLight": False, "complexity": "veryHigh"})
    lines = viewport.add_layer(LAYER, name="Fine lines")
    lines.shading = "wireframe"
    sphere = viewport.add_layer(LAYER)
    sphere.shading = "wireframeOnShaded"
    sphere.render_pass = "/Render/Sphere"
    sphere.opacity = 0.6
    sphere.blend = "depthTested"
    wanted = state(viewport)
    wanted = json.loads(json.dumps(wanted))
    with open(os.path.join(OUT, "state.json"), "w") as file:
        json.dump(wanted, file)
    first = picture(viewport, "1-set-up")
    stage.GetPrimAtPath("/World").SetCustomDataByKey("drawnAgain", 1)
    log["noise"] = differs(first, picture(viewport, "2-again"))
    log["saved"] = viewport.save_to_stage()
    stage.GetRootLayer().Save()
    log["state"] = {}

    def open_again(choice):
        global stage, viewport
        usdcc.usd.close_stage(stage)
        stage = viewport = None
        pump(0.5)
        usdcc.settings.set("Viewport/stageSetup", choice)
        stage = usdcc.usd.open_stage(scene)
        pump(1.5)
        viewport = viewport_on(stage)

    open_again("Ignore")
    log["ignored"] = differs(first, picture(viewport, "3-ignored"))
    log["left_out"] = viewport.load_from_stage("Main")
    log["loaded"] = differs(first, picture(viewport, "4-loaded"))
    log["state"]["loaded"] = changed(viewport, wanted)

    open_again("Ask")
    log["asking"] = differs(first, picture(viewport, "5-asking"))
    box = next(w for w in QApplication.allWidgets() if isinstance(w, QMessageBox) and w.isVisible())
    log["question"] = [box.text(), box.informativeText()]
    box.grab().save(os.path.join(OUT, "question.png"))
    next(button for button in box.buttons() if button.objectName() == "stageSetupUse").click()
    del box
    log["asked"] = differs(first, picture(viewport, "5-asked"))
    log["state"]["asked"] = changed(viewport, wanted)

    open_again("Apply")
    log["applied"] = differs(first, picture(viewport, "6-applied"))
    log["state"]["applied"] = changed(viewport, wanted)

    # The final render's renderer, there and back.
    log["final"] = viewport.use_for_final_render()
    final = stage.GetPrimAtPath(log["final"])
    log["final_settings"] = {a.GetName(): str(a.Get()) for a in final.GetAuthoredAttributes()}
    for key in viewport.renderer_setting_overrides():
        viewport.reset_renderer_setting(key)
    log["reset"] = differs(first, picture(viewport, "8-reset"))
    viewport.set_renderer(LAYER)
    log["other_renderer"] = differs(first, picture(viewport, "9-other-renderer"))
    log["left_out"] += viewport.take_from_final_render()
    log["taken"] = differs(first, picture(viewport, "10-taken"))
    log["state"]["taken"] = changed(viewport, wanted)

    # The menu, as it is drawn. It is open in a loop of its own, from which it is closed again.
    viewport.save_to_stage("Lighting", open_with=False)
    log["setups"] = viewport.stage_setups()

    def look():
        menus = [w for w in QApplication.allWidgets() if isinstance(w, QMenu)]
        for name, wanted in (("menu", "stageSetupMenu"), ("submenu", "stageSetup:/Render/Viewports/Main")):
            for menu in menus:
                if menu.objectName() == wanted:
                    log[name] = [action.text() for action in menu.actions()]
                    menu.ensurePolished()
                    menu.adjustSize()
                    menu.grab().save(os.path.join(OUT, name + ".png"))
        while QApplication.activePopupWidget() is not None:
            QApplication.activePopupWidget().close()

    for button in [w for w in QApplication.allWidgets() if isinstance(w, QAbstractButton)]:
        if button.toolTip().startswith("Panel options") and button.isVisible() and "menu" not in log:
            QTimer.singleShot(300, look)
            button.click()
            pump(0.5)
    finish("result.json")
except Exception:
    log["error"] = traceback.format_exc()
with open(os.path.join(OUT or ".", "error.json"), "w") as file:
    json.dump(log, file, indent=1)
os._exit(1)
