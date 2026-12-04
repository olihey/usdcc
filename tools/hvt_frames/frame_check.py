# Run inside usdcc (--script) by run.py: a frame per shading mode and display option of the
# viewport, set through its own options menu (modal: a timer armed before the click triggers
# the entry by its objectName, then closes the menu), saved as PNGs with result.json.
# Run once with the engine and once with HVT; compare_frames.py compares the two folders.
# Needs PySide6 in usdcc's Python. See README.md.
import json
import os
import time
import traceback

OUT = os.environ["HVT_FRAMES_OUT"]
STAGE = os.environ["HVT_FRAMES_STAGE"]
result = {"steps": [], "frames": []}


def log(*parts):
    result["steps"].append(" ".join(str(p) for p in parts))


def finish():
    with open(os.path.join(OUT, "result.json"), "w") as f:
        json.dump(result, f, indent=1)
    os._exit(0)


try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QEvent, QPoint, QPointF, Qt, QTimer
    from PySide6.QtGui import QAction, QGuiApplication, QMouseEvent, QSurface
    from PySide6.QtWidgets import QApplication
except Exception:
    result["error"] = traceback.format_exc()
    finish()

state = {"button": None}


class Menu:
    """Yielded by steps(): trigger the options-menu entry with this objectName."""

    def __init__(self, name):
        self.name = name


class ListMenu:
    """Yielded by steps(): the objectNames of the options-menu entries that start with
    `prefix` go into state["listed"], nothing triggered."""

    def __init__(self, prefix):
        self.prefix = prefix


def menu_buttons():
    return [w for w in QApplication.allWidgets() if w.objectName() == "panelMenuButton" and w.isVisible()]


def run_menu(name=None, prefix=None):
    """Opens a panel's options menu and triggers `name` in it, or lists the entries that start
    with `prefix`. True if it was found."""
    buttons = [state["button"]] if state["button"] else menu_buttons()
    for button in buttons:
        found = {}
        tries = {"left": 30}

        def pick():
            popup = QApplication.activePopupWidget()
            if popup is None:
                # Not open yet (a busy frame): look again, for up to 3 s.
                tries["left"] -= 1
                if tries["left"] > 0:
                    QTimer.singleShot(100, pick)
                return
            actions = popup.findChildren(QAction)
            if prefix is not None:  # none is an answer too: an older build without them
                found["names"] = [a.objectName() for a in actions if a.objectName().startswith(prefix)]
            for action in actions if name is not None else []:
                if action.objectName() == name:
                    found["enabled"] = action.isEnabled()
                    action.trigger()
                    found["checked"] = action.isChecked()
                    break
            popup.close()

        QTimer.singleShot(300, pick)
        button.click()  # QMenu::exec: returns once pick() closes it
        if found:
            state["button"] = button
            if prefix is not None:
                state["listed"] = found["names"]
                log("menu entries", prefix, found["names"])
            else:
                log("menu", name, "enabled", found["enabled"], "checked", found["checked"])
            return True
    state["listed"] = []
    log("menu", name or prefix, "NOT FOUND")
    return False


def gl_window():
    windows = [w for w in QGuiApplication.allWindows()
               if w.surfaceType() == QSurface.SurfaceType.OpenGLSurface and w.isExposed()]
    return windows[0] if windows else None


def click(window, x, y):
    """A left click at (x, y) in the window's own coordinates, as a mouse would send it."""
    local = QPointF(x, y)
    screen = QPointF(window.mapToGlobal(QPoint(int(x), int(y))))
    for kind, buttons in ((QEvent.Type.MouseButtonPress, Qt.MouseButton.LeftButton),
                          (QEvent.Type.MouseButtonRelease, Qt.MouseButton.NoButton)):
        QGuiApplication.sendEvent(window, QMouseEvent(kind, local, screen, Qt.MouseButton.LeftButton, buttons,
                                                      Qt.KeyboardModifier.NoModifier))


def viewport_of(stage):
    """The viewport showing `stage`, the newest if several do. Not active_viewport(): the
    profile's layout may keep more than one viewport, and the active one may be hidden in a
    tab, where it never draws."""
    layer = stage.GetRootLayer().identifier
    found = None
    for vp in usdcc.app.viewports():
        shown = vp.stage()
        if shown is not None and shown.GetRootLayer().identifier == layer:
            found = vp
    return found


def wait_for_viewport(stage):
    """Yields until the viewport showing `stage` has converged (30 s at most); its viewport,
    or None, is left in state["vp"]."""
    deadline = time.time() + 30
    state["vp"] = None
    while time.time() < deadline:
        state["vp"] = viewport_of(stage)
        if state["vp"] and state["vp"].is_converged():
            return
        yield 100


def settle(vp, ms=700):
    deadline = time.time() + 90
    yield ms
    while time.time() < deadline and not vp.is_converged():
        yield 200
    yield 300


def grab(vp, name):
    path = os.path.join(OUT, name + ".png")
    ok = vp.grab(path)
    result["frames"].append(name)
    log("grab", name, ok, "converged", vp.is_converged())


def steps():
    win = usdcc.app.main_window()
    win.showNormal()
    screen = QApplication.primaryScreen().availableGeometry()
    win.setGeometry(screen.x() + 40, screen.y() + 40, 2000, 1300)
    yield 1000
    log("window", win.geometry().width(), win.geometry().height(), win.devicePixelRatio())
    # Another stage first, so the frames below are drawn after a change of stage.
    other = os.path.normpath(os.path.join(os.path.dirname(STAGE), "..", "..", "test_data", "cube_and_sphere.usda"))
    first = None
    if os.path.exists(other):
        first = usdcc.usd.open_stage(other)
        yield from wait_for_viewport(first)
        if state["vp"]:
            yield from settle(state["vp"], 1000)
            grab(state["vp"], "other_stage")
    stage = usdcc.usd.open_stage(STAGE)
    # A second stage opens beside the first: the viewport shows the current one.
    usdcc.usd.set_current_stage(stage)
    if first is not None:
        usdcc.usd.close_stage(first)
    log("opened", os.path.basename(stage.GetRootLayer().identifier), "viewports", len(usdcc.app.viewports()))
    yield from wait_for_viewport(stage)
    vp = state["vp"]
    if not vp:
        log("no viewport")
        return
    log("renderer", vp.renderer())
    yield from settle(vp, 1000)
    grab(vp, "storm_base")
    if os.environ.get("HVT_FRAMES_ONLY") == "outline":  # run.py --only-outline
        yield from outline(stage, vp)
        return
    usdcc.app.main_window().grab().save(os.path.join(OUT, "window_start.png"))

    for mode in ("flat", "wireframeOnShaded", "wireframe", "hiddenLine"):
        yield Menu("shading_" + mode)
        yield from settle(vp)
        grab(vp, "storm_shading_" + mode)
    yield Menu("shading_smooth")

    for level in ("medium", "high", "veryHigh"):
        yield Menu("complexity_" + level)
        yield from settle(vp)
        grab(vp, "storm_complexity_" + level)
    yield Menu("complexity_low")

    toggles = ("showGuidesAction", "showProxyAction", "showRenderAction", "sceneLightsAction", "cameraLightAction",
               "domeLightAction", "sceneMaterialsAction", "cullBackfacesAction")
    for toggle in toggles:
        yield Menu(toggle)
        yield from settle(vp)
        grab(vp, "storm_" + toggle)
        yield Menu(toggle)

    yield Menu("renderScale_50")
    yield from settle(vp)
    grab(vp, "storm_renderScale_50")
    yield Menu("renderScale_100")

    usdcc.usd.select(["/World/Box", "/World/Subdiv"], stage)
    yield from settle(vp)
    grab(vp, "storm_selected")
    usdcc.usd.select([], stage)

    yield from settle(vp)
    grab(vp, "storm_base_again")

    # Colour (step 4): each of View Transform's views; the default one is the base frame.
    yield ListMenu("colorView_")
    views = [n for n in state["listed"] if n != "colorView_default"]
    for view in views:
        yield Menu(view)
        yield from settle(vp)
        grab(vp, "storm_" + view)
    yield Menu("colorView_default")

    # Instances (step 5): the highlight of a native instance and of a point instancer.
    for path in ("/World/InstA", "/World/Scatter"):
        usdcc.usd.select([path], stage)
        yield from settle(vp)
        grab(vp, "storm_selected_" + path.rsplit("/", 1)[1])
    usdcc.usd.select([], stage)

    # Picking (step 5): a click on each point of a grid, and what it selected.
    window = gl_window()
    result["picks"] = []
    if window:
        columns, rows = 16, 10
        for row in range(rows):
            for column in range(columns):
                x = window.width() * (column + 0.5) / columns
                y = window.height() * (row + 0.5) / rows
                click(window, x, y)
                yield 150
                result["picks"].append([column, row, [str(p) for p in usdcc.usd.selected_paths(stage)]])
        log("picks", len(result["picks"]), "hit", sum(1 for p in result["picks"] if p[2]))
        usdcc.usd.select([], stage)
        yield from settle(vp)
    else:
        log("picks: no GL window")

    # Color By (step 6): a float primvar on a ramp, and the display colour.
    for primvar in ("heat", "displayColor"):
        try:
            vp.set_primvar_coloring(primvar)
            log("color by", primvar, vp.primvar_coloring())
        except Exception as error:
            log("color by", primvar, "FAILED", error)
        yield from settle(vp)
        grab(vp, "storm_colorBy_" + primvar)
    vp.set_primvar_coloring(None)
    yield from settle(vp)
    grab(vp, "storm_base_end")

    if "HdEmbreeRendererPlugin" in vp.renderers():
        log("set embree", vp.set_renderer("HdEmbreeRendererPlugin"))
        yield from settle(vp, 1500)
        grab(vp, "embree_base")
        # Renderer settings (step 6): what the viewport hands the renderer, then one changed.
        result["embree_settings"] = {k: repr(v) for k, v in vp.renderer_settings().items()}
        if "enableAmbientOcclusion" in result["embree_settings"]:
            vp.set_renderer_setting("enableAmbientOcclusion", True)
            yield from settle(vp, 1500)
            grab(vp, "embree_ambientOcclusion")
            vp.reset_renderer_setting("enableAmbientOcclusion")
            yield from settle(vp, 1500)
        for view in views[:2]:
            yield Menu(view)
            yield from settle(vp, 1500)
            grab(vp, "embree_" + view)
        yield Menu("colorView_default")
        vp.set_primvar_coloring("heat")
        yield from settle(vp, 1500)
        grab(vp, "embree_colorBy_heat")
        vp.set_primvar_coloring(None)
        yield from settle(vp, 1500)
        for toggle in ("sceneLightsAction", "sceneMaterialsAction", "showGuidesAction"):
            yield Menu(toggle)
            yield from settle(vp, 1500)
            grab(vp, "embree_" + toggle)
            yield Menu(toggle)
        yield Menu("complexity_high")
        yield from settle(vp, 1500)
        grab(vp, "embree_complexity_high")
        yield Menu("complexity_low")
        usdcc.app.main_window().grab().save(os.path.join(OUT, "window_end.png"))
        log("set storm", vp.set_renderer("HdStormRendererPlugin"))
        yield 500

    yield from outline(stage, vp)
    yield from effects(stage)


OUTLINE_SELECTIONS = (("none", []), ("InstA", ["/World/InstA"]), ("Scatter", ["/World/Scatter"]),
                      ("Box", ["/World/Box"]), ("BoxAndSubdiv", ["/World/Box", "/World/Subdiv"]),
                      ("World", ["/World"]))


def outline(stage, vp):
    """Phase 3's outline, where the build has it: each selection in the Outline style drawn by
    SelectionOverlay and by HVT (Viewport/hvtOutline), and in Solid, which shows where the
    selected prims are. outline_check.py compares where they draw."""
    import usdcc.settings
    try:
        usdcc.settings.get("Viewport/hvtOutline")
    except KeyError:
        log("outline: not in this build")
        return
    for mode in ("solid", "overlay", "hvt"):
        yield Menu("selectionStyle_solid" if mode == "solid" else "selectionStyle_outline")
        usdcc.settings.set("Viewport/hvtOutline", mode == "hvt")
        for name, paths in OUTLINE_SELECTIONS:
            usdcc.usd.select(paths, stage)
            yield from settle(vp)
            grab(vp, f"outline_{mode}_{name}")
    # InstA alone, InstB (in front of it, another instance of the same prototype) switched off:
    # the outline InstA should have with InstB there too (VIEWPORT_SELECTION.md §7).
    usdcc.usd.select([], stage)
    stage.GetPrimAtPath("/World/InstB").SetActive(False)
    for mode in ("solid", "hvt"):
        yield Menu("selectionStyle_solid" if mode == "solid" else "selectionStyle_outline")
        usdcc.settings.set("Viewport/hvtOutline", mode == "hvt")
        for name, paths in (("none", []), ("InstA", ["/World/InstA"])):
            usdcc.usd.select(paths, stage)
            yield from settle(vp)
            grab(vp, f"outline_{mode}_{name}_alone")
    usdcc.usd.select([], stage)
    stage.GetPrimAtPath("/World/InstB").ClearActive()
    usdcc.settings.reset("Viewport/hvtOutline")
    yield from settle(vp)


def effects(stage):
    """Phase 2's effects, where the build has them, on a stage of their own: things standing on
    a ground, so ambient occlusion has contacts and creases to find. A frame without, with
    ambient occlusion, FXAA and both; AO in Wireframe, where it is off; and on Embree.
    effects_check.py checks each against the frame without."""
    yield ListMenu("ambientOcclusionAction")
    if not state["listed"]:
        log("effects: not in this build")
        return
    path = os.path.join(os.path.dirname(STAGE), "effects_stage.usda")
    effects_stage = usdcc.usd.open_stage(path)
    usdcc.usd.set_current_stage(effects_stage)
    usdcc.usd.close_stage(stage)
    yield from wait_for_viewport(effects_stage)
    vp = state["vp"]
    if not vp:
        log("effects: no viewport")
        return
    state["button"] = None  # the panel may be another one now
    yield from settle(vp, 1000)
    grab(vp, "effects_storm_base")
    for name, entries in (("ao", ["ambientOcclusionAction"]), ("fxaa", ["fxaaAction"]),
                          ("both", ["ambientOcclusionAction", "fxaaAction"])):
        for entry in entries:
            yield Menu(entry)
        yield from settle(vp)
        grab(vp, "effects_storm_" + name)
        for entry in entries:
            yield Menu(entry)
    yield Menu("shading_wireframe")
    yield from settle(vp)
    grab(vp, "effects_storm_wireframe")
    yield Menu("ambientOcclusionAction")
    yield from settle(vp)
    grab(vp, "effects_storm_wireframe_ao")
    yield Menu("ambientOcclusionAction")
    yield Menu("shading_smooth")
    yield from settle(vp)
    grab(vp, "effects_storm_base_again")
    if "HdEmbreeRendererPlugin" in vp.renderers():
        log("set embree", vp.set_renderer("HdEmbreeRendererPlugin"))
        yield from settle(vp, 1500)
        grab(vp, "effects_embree_base")
        for name, entry in (("ao", "ambientOcclusionAction"), ("fxaa", "fxaaAction")):
            yield Menu(entry)
            yield from settle(vp, 1500)
            grab(vp, "effects_embree_" + name)
            yield Menu(entry)
        log("set storm", vp.set_renderer("HdStormRendererPlugin"))
        yield 500


gen = steps()


def tick():
    try:
        step = next(gen)
        while isinstance(step, (Menu, ListMenu)):
            if isinstance(step, Menu):
                run_menu(name=step.name)
            else:
                run_menu(prefix=step.prefix)
            step = next(gen)
        QTimer.singleShot(step, tick)
    except StopIteration:
        finish()
    except Exception:
        result["error"] = traceback.format_exc()
        finish()


QTimer.singleShot(1500, tick)
