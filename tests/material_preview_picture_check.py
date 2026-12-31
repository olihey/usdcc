"""The Material Editor's preview in pictures of the window and of its panel, checked on screen
(docs/done/MATERIAL_EDITOR.md section 7.5), run by hand:

    MP_OUT=<folder> usdcc --no-startup-scripts --no-editor-link --script tests/material_preview_picture_check.py

A red material is selected with the Material Editor open, then a green one, and then both are
switched off, so the preview has nothing to show and says so. After each step
`usdcc.app.panel_picture()` and `window_picture()` are taken, and the part of them where the
preview is gets measured: how much of it is red, green, and `plain`, of its most common color. With
the red material it has to be red there, with the green one green, and with none neither: the last
frame isn't drawn over the text. `widgets` is the same part as the widgets alone draw it, which is
plain where the preview's window is. At the end the panel floats over the window with the green
material: its own picture has the preview, and the main window's has no green in it at all.

MP_OUT/result.json has the shares, and "failed" the names of those that aren't as they should be.
MP_OUT/*.png are the pictures. The app quits at the end. The window must be visible: macOS stops
drawing one that is covered. With MP_STRIP set, only a strip of it is on the screen and the app
in front stays there.
"""

import collections
import json
import os
import time
import traceback

OUT = os.environ.get("MP_OUT", "")
log = {"shares": {}, "failed": []}

SCENE = """#usda 1.0
(
    defaultPrim = "World"
    upAxis = "Y"
)

def Xform "World"
{
    def Sphere "Sphere"
    {
        rel material:binding = </World/Looks/Red>
    }
    def Scope "Looks"
    {
        def Material "Red"
        {
            token outputs:surface.connect = </World/Looks/Red/Surface.outputs:surface>
            def Shader "Surface"
            {
                uniform token info:id = "UsdPreviewSurface"
                color3f inputs:diffuseColor = (0.9, 0.02, 0.02)
                float inputs:roughness = 0.7
                token outputs:surface
            }
        }
        def Material "Green"
        {
            token outputs:surface.connect = </World/Looks/Green/Surface.outputs:surface>
            def Shader "Surface"
            {
                uniform token info:id = "UsdPreviewSurface"
                color3f inputs:diffuseColor = (0.02, 0.8, 0.02)
                float inputs:roughness = 0.7
                token outputs:surface
            }
        }
    }
}
"""

try:
    import usdcc.app
    import usdcc.usd
    from PySide6.QtCore import QCoreApplication, QEventLoop, QMetaObject, QPoint, QRect, Qt
    from PySide6.QtGui import QImage
    from PySide6.QtWidgets import QApplication, QLabel, QStackedWidget

    WAIT = float(os.environ.get("MP_WAIT", "10"))
    os.makedirs(OUT, exist_ok=True)
    scene = os.path.join(OUT, "scene.usda")
    with open(scene, "w") as file:
        file.write(SCENE)

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    window = usdcc.app.main_window()
    if os.environ.get("MP_STRIP"):
        window.setAttribute(Qt.WA_ShowWithoutActivating)
        screen = QApplication.primaryScreen().geometry()
        window.setGeometry(screen.right() - 160, screen.top() + 80, 1100, 760)

    usdcc.usd.open_stage(scene)
    pump(2)
    usdcc.app.open_view_panel("materialEditor")
    pump(1)

    # The wrappers are kept: one that is collected takes its children's with it.
    previews = [
        widget
        for widget in QApplication.allWidgets()
        if widget.metaObject().className() == "usdcc::usd::ShadingPreviewWidget" and widget.isVisible()
    ]
    if len(previews) != 1:
        raise RuntimeError(f"{len(previews)} previews on screen, not one: is the Material Editor's shown?")
    preview = previews[0]
    # The preview's window and the text shown without a material are the two pages of it.
    stack = preview.findChild(QStackedWidget)
    panel = preview
    while panel.metaObject().className() != "usdcc::usd::MaterialEditorViewPanel":
        panel = panel.parentWidget()

    # The shares of red and green pixels in `image`, and of those of its most common color.
    def measured(image):
        pixels = bytes(image.convertToFormat(QImage.Format_RGB32).constBits())
        count = len(pixels) // 4
        red = green = 0
        colors = collections.Counter()
        for i in range(0, len(pixels), 4):
            b, g, r = pixels[i], pixels[i + 1], pixels[i + 2]
            colors[(r, g, b)] += 1
            if r > 60 and r > 2 * g and r > 2 * b:
                red += 1
            elif g > 60 and g > 2 * r and g > 2 * b:
                green += 1
        plain = colors.most_common(1)[0][1]
        return {"plain": round(plain / count, 4), "red": round(red / count, 4), "green": round(green / count, 4)}

    # The same of the part of `image` where the preview is. `image` is of `widget`, in its pixels
    # or scaled.
    def shares(image, widget):
        scale = image.width() / widget.width()
        place = QRect(stack.mapTo(widget, QPoint(0, 0)), stack.size())
        part = QRect(
            round(place.x() * scale), round(place.y() * scale), round(place.width() * scale), round(place.height() * scale)
        )
        return measured(image.copy(part))

    def pictures(step):
        data = {"panel": usdcc.app.panel_picture(panel.objectName()), "window": usdcc.app.window_picture()}
        found = {}
        for name, widget in (("panel", panel), ("window", window)):
            if data[name] is None:
                raise RuntimeError(f"no picture of the {name}")
            image = QImage.fromData(data[name])
            image.save(os.path.join(OUT, f"{step}-{name}.png"))
            found[name] = shares(image, widget)
        widgets = panel.grab().toImage()
        widgets.save(os.path.join(OUT, f"{step}-widgets.png"))
        found["widgets"] = shares(widgets, panel)
        log["shares"][step] = found
        return found

    # Waits for the preview to show `color`, as a material's first frame takes its time.
    def shown(step, color):
        end = time.time() + WAIT
        while True:
            pump(0.5)
            found = pictures(step)
            if found["panel"][color] > 0.03 or time.time() > end:
                return found

    other = {"red": "green", "green": "red"}
    for color, material in (("red", "/World/Looks/Red"), ("green", "/World/Looks/Green")):
        usdcc.usd.select([material])
        found = shown(color, color)
        for name in ("panel", "window"):
            if found[name][color] < 0.03 or found[name][other[color]] > 0.005 or found[name]["plain"] > 0.5:
                log["failed"].append(f"{color}-{name}")

    looks = usdcc.usd.current_stage().GetPrimAtPath("/World/Looks")
    looks.SetActive(False)
    pump(1.5)
    found = pictures("none")
    log["text"] = [label.text() for label in stack.findChildren(QLabel) if label.isVisible()]
    for name in ("panel", "window"):
        if found[name]["red"] + found[name]["green"] > 0.005:
            log["failed"].append(f"none-{name}")

    # Floating, the panel is a window of its own, here over the main one.
    looks.SetActive(True)
    usdcc.usd.select(["/World/Looks/Green"])
    shown("green-again", "green")
    QMetaObject.invokeMethod(panel, "setFloating")
    pump(2)
    floating = panel.window()
    floating.move(window.x() + 20, window.y() + 100)
    end = time.time() + WAIT
    while True:
        pump(0.5)
        image = QImage.fromData(usdcc.app.panel_picture(panel.objectName()))
        found = {"panel": shares(image, panel)}
        if found["panel"]["green"] > 0.03 or time.time() > end:
            break
    image.save(os.path.join(OUT, "floating-panel.png"))
    image = QImage.fromData(usdcc.app.window_picture())
    image.save(os.path.join(OUT, "floating-window.png"))
    found["whole_window"] = measured(image)
    log["shares"]["floating"] = found
    if floating is window or found["panel"]["green"] < 0.03:
        log["failed"].append("floating-panel")
    if found["whole_window"]["green"] > 0.0005:
        log["failed"].append("floating-window")
except Exception:
    log["error"] = traceback.format_exc()
if OUT:
    with open(os.path.join(OUT, "result.json"), "w") as file:
        json.dump(log, file, indent=1)
os._exit(0)
