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
    from PySide6.QtCore import QTimer
    from PySide6.QtGui import QAction
    from PySide6.QtWidgets import QApplication, QMenu
except Exception:
    result["error"] = traceback.format_exc()
    finish()

state = {"button": None}


class Menu:
    """Yielded by steps(): trigger the options-menu entry with this objectName."""

    def __init__(self, name):
        self.name = name


def menu_buttons():
    return [w for w in QApplication.allWidgets() if w.objectName() == "panelMenuButton" and w.isVisible()]


def run_menu(name):
    """Opens a panel's options menu and triggers `name` in it. True if it was found."""
    buttons = [state["button"]] if state["button"] else menu_buttons()
    for button in buttons:
        found = {}

        def pick():
            popup = QApplication.activePopupWidget()
            if popup is None:
                return
            for action in popup.findChildren(QAction):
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
            log("menu", name, "enabled", found["enabled"], "checked", found["checked"])
            return True
    log("menu", name, "NOT FOUND")
    return False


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
    stage = usdcc.usd.open_stage(STAGE)
    log("opened", os.path.basename(stage.GetRootLayer().identifier))
    deadline = time.time() + 30
    vp = None
    while time.time() < deadline:
        vp = usdcc.app.active_viewport()
        if vp and vp.is_converged():
            break
        yield 100
    if not vp:
        log("no viewport")
        return
    log("renderer", vp.renderer())
    yield from settle(vp, 1000)
    grab(vp, "storm_base")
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

    if "HdEmbreeRendererPlugin" in vp.renderers():
        log("set embree", vp.set_renderer("HdEmbreeRendererPlugin"))
        yield from settle(vp, 1500)
        grab(vp, "embree_base")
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


gen = steps()


def tick():
    try:
        step = next(gen)
        while isinstance(step, Menu):
            run_menu(step.name)
            step = next(gen)
        QTimer.singleShot(step, tick)
    except StopIteration:
        finish()
    except Exception:
        result["error"] = traceback.format_exc()
        finish()


QTimer.singleShot(1500, tick)
