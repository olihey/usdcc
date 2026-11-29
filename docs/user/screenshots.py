"""Takes the user guide's screenshots (docs/USER_GUIDE.md §3), inside usdcc:

    python tools/user_guide.py screenshots

which runs this file with `usdcc --script`, in a profile of its own, and with
USDCC_GUIDE_IMAGES (where the pictures go) and USDCC_GUIDE_REPO set. Each picture is one
function below, named in SHOTS; its file is that name with .png. The app quits at the end.

A picture is the window's own (usdcc.app.grab_window()), so nothing on the screen gets
into it, and it is as sharp as the screen: 2880 x 1800 pixels on a display that draws
two pixels a point. Pictures are compared by eye, not by a test: run this after the UI
changes, and look at what `git diff --stat` says changed.

A new picture: write a function that puts the app in the state to show and calls
grab(), add it to SHOTS, and use `images/<name>.png` in a page. The functions run in
SHOTS' order and each starts from what the one before left, so say what a shot needs
(select(), workspace()) rather than rely on it.
"""

import os
import time
import traceback

IMAGES = os.environ["USDCC_GUIDE_IMAGES"]
REPO = os.environ["USDCC_GUIDE_REPO"]
ONLY = [name for name in os.environ.get("USDCC_GUIDE_ONLY", "").split(",") if name]
SCENE = os.path.join(REPO, "docs/user/pages/sample/table.usda")
# In points. Every page is written against this size: a wider window moves the panels.
WINDOW_SIZE = (1440, 900)
report = []


def write_report():
    with open(os.path.join(IMAGES, ".screenshots.log"), "w", encoding="utf-8") as file:
        file.write("\n".join(report) + "\n")


try:
    import usdcc.app
    import usdcc.settings
    import usdcc.tools
    import usdcc.usd
    from PySide6 import QtCore, QtGui, QtWidgets
    from PySide6.QtCore import QCoreApplication, QEventLoop

    window = usdcc.app.main_window()
    # Numbers as the guide writes them (0.5, not 0,5), whatever this machine's language.
    english = QtCore.QLocale(QtCore.QLocale.English, QtCore.QLocale.UnitedStates)
    QtCore.QLocale.setDefault(english)
    window.setLocale(english)

    # --- Helpers ----------------------------------------------------------------

    def pump(seconds=0.5):
        """Lets the app work: an edit reaches the panels and the renderer."""
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def settle(wait=20.0):
        """Waits until every viewport has drawn what it now shows."""
        pump(0.6)
        start = time.time()
        while time.time() - start < wait and not all(v.is_converged() for v in usdcc.app.viewports()):
            pump(0.1)
        pump(0.3)

    def stage():
        found = usdcc.usd.current_stage()
        return found if found else usdcc.usd.open_stage(SCENE)

    def select(*paths):
        usdcc.usd.select(list(paths), stage())

    def workspace(id):
        if usdcc.app.current_workspace() != id:
            usdcc.app.set_workspace(id)
            pump(1.0)

    def frame(*paths):
        """Fits every viewport to `paths`, and leaves nothing selected."""
        select(*paths)
        pump(0.3)
        usdcc.app.fit_all_views(selection=bool(paths))
        select()

    def panel(name):
        """The view or side panel with the object name `name`: "Outliner", "Viewport"."""
        for widget in window.findChildren(QtWidgets.QWidget, name):
            if widget.isVisible():
                return widget
        raise RuntimeError(f"no panel '{name}' on screen")

    def with_tabs(widget):
        """`widget`'s rectangle in the window, with the tab bar above it."""
        parent = widget
        while parent and parent.metaObject().className() != "ads::CDockAreaWidget":
            parent = parent.parentWidget()
        widget = parent or widget
        corner = widget.mapTo(window, QtCore.QPoint(0, 0))
        return (corner.x(), corner.y(), widget.width(), widget.height())

    def expand_outliner():
        for tree in panel("Outliner").findChildren(QtWidgets.QTreeView):
            tree.expandAll()

    def grab(name, rect=None, callouts=()):
        """Writes the window, or `rect` of it, to <name>.png. `callouts` are numbered marks
        to draw on it, each (number, x, y) in the window's coordinates (see at())."""
        settle()
        path = os.path.join(IMAGES, name + ".png")
        if not usdcc.app.grab_window(path, rect=rect):
            raise RuntimeError("the picture couldn't be written")
        if callouts:
            mark(path, callouts, rect[:2] if rect else (0, 0))

    def at(widget, x=0.5, y=0.5):
        """A point in `widget`, as shares of its width and height, in the window's coordinates."""
        if isinstance(widget, str):
            widget = window.findChild(QtWidgets.QWidget, widget)
        corner = widget.mapTo(window, QtCore.QPoint(0, 0))
        return (corner.x() + widget.width() * x, corner.y() + widget.height() * y)

    def mark(path, callouts, origin):
        image = QtGui.QImage(path)
        ratio = window.devicePixelRatioF()
        painter = QtGui.QPainter(image)
        painter.setRenderHint(QtGui.QPainter.Antialiasing)
        painter.scale(ratio, ratio)
        font = painter.font()
        font.setPixelSize(13)
        font.setBold(True)
        painter.setFont(font)
        radius = 11
        for number, x, y in callouts:
            centre = QtCore.QPointF(x - origin[0], y - origin[1])
            painter.setPen(QtGui.QPen(QtGui.QColor("#ffffff"), 2))
            painter.setBrush(QtGui.QColor("#d6336c"))
            painter.drawEllipse(centre, radius, radius)
            box = QtCore.QRectF(centre.x() - radius, centre.y() - radius, 2 * radius, 2 * radius)
            painter.drawText(box, QtCore.Qt.AlignCenter, str(number))
        painter.end()
        image.save(path)

    # --- The pictures -----------------------------------------------------------

    def first_start():
        """The window as it opens, before any stage."""
        for open_stage in usdcc.usd.stages():
            usdcc.usd.close_stage(open_stage)
        workspace("default")
        grab("first-start")

    def window_overview():
        """The whole window on the sample scene, the ball selected."""
        workspace("default")
        frame("/World/Table", "/World/Props")
        expand_outliner()
        select("/World/Props/Ball")
        grab("window-overview")

    def window_numbered():
        """The same, with the numbers docs/user/pages/interface.md explains."""
        workspace("default")
        frame("/World/Table", "/World/Props")
        expand_outliner()
        select("/World/Props/Ball")
        settle()
        move = next(button for button in window.findChildren(QtWidgets.QToolButton) if button.text() == "Move")
        log = next(tab for tab in window.findChildren(QtWidgets.QWidget)
                   if tab.metaObject().className() == "ads::CAutoHideTab" and tab.isVisible())

        def beside_tab(name):
            # In the tab bar, right of the panel's own tab.
            x, y = at(panel(name), 0, 0)
            return (x + 130, y - 12)

        workspace_button = at("titleBarWorkspaceButton")
        status = at(window.statusBar(), 0.82, 0.5)
        grab("window-numbered", callouts=[
            (1, *at("titleBarTitle", 0.32, 0.55)),
            (2, workspace_button[0] - 62, workspace_button[1]),
            (3, *at("toolOptionsBar", 0.08, 0.5)),
            (4, at(move)[0], at(move)[1] + 82),
            (5, *beside_tab("Outliner")),
            (6, *beside_tab("Viewport")),
            (7, *beside_tab("Attributes")),
            (8, at(log)[0] + log.width() / 2 + 18, at(log)[1]),
            (9, *at("timelineBar", 0.516, 0.22)),
            (10, *status),
        ])

    def outliner():
        workspace("default")
        expand_outliner()
        select("/World/Props/Ball")
        grab("outliner", with_tabs(panel("Outliner")))

    def attributes():
        workspace("default")
        select("/World/Props/Ball")
        grab("attributes", with_tabs(panel("Attributes")))

    def viewport():
        workspace("default")
        frame("/World/Table", "/World/Props")
        select("/World/Props/Ball")
        grab("viewport", with_tabs(panel("Viewport")))

    def tools():
        """The tool rail and the tool's options, top left."""
        workspace("default")
        select("/World/Props/Ball")
        usdcc.tools.set_active_tool("move")
        bar = window.findChild(QtWidgets.QWidget, "toolOptionsBar")
        top = bar.mapTo(window, QtCore.QPoint(0, 0)).y()
        grab("tools", (0, top, 520, 170))
        usdcc.tools.set_active_tool("select")

    def move_tool():
        """The Move tool's handles on the ball."""
        workspace("default")
        frame("/World/Table", "/World/Props")
        select("/World/Props/Ball")
        usdcc.tools.set_active_tool("move")
        grab("move-tool", with_tabs(panel("Viewport")))
        usdcc.tools.set_active_tool("select")

    def timeline():
        workspace("default")
        bar = window.findChild(QtWidgets.QWidget, "timelineBar")
        corner = bar.mapTo(window, QtCore.QPoint(0, 0))
        grab("timeline", (corner.x(), corner.y(), bar.width(), bar.height()))

    def workspace_four_view():
        workspace("four-view")
        frame("/World/Table", "/World/Props")
        select("/World/Props/Ball")
        grab("workspace-four-view")
        workspace("default")

    def workspace_layering():
        workspace("layering")
        frame("/World/Table", "/World/Props")
        grab("workspace-layering")
        workspace("default")

    def settings_navigation():
        """Settings > Navigation. A dialog is a window of its own, so it is grabbed itself."""
        taken = {}

        def take():
            dialog = QtWidgets.QApplication.activeModalWidget()
            if not dialog:
                dialogs = [w for w in QtWidgets.QApplication.topLevelWidgets()
                           if isinstance(w, QtWidgets.QDialog) and w.isVisible()]
                dialog = dialogs[0] if dialogs else None
            if dialog:
                dialog.setLocale(english)
                taken["ok"] = dialog.grab().save(os.path.join(IMAGES, "settings-navigation.png"))
                dialog.reject()

        # Before it opens: show() may not return until the dialog closes.
        QtCore.QTimer.singleShot(1500, take)
        usdcc.settings.show("Navigation")
        pump(2.5)
        if not taken.get("ok"):
            raise RuntimeError("the Settings dialog didn't open")

    SHOTS = [first_start, window_overview, window_numbered, outliner, attributes, viewport, tools, move_tool, timeline,
             workspace_four_view, workspace_layering, settings_navigation]

    window.showNormal()
    window.resize(*WINDOW_SIZE)
    pump(1.0)
    failed = 0
    for shot in SHOTS:
        name = shot.__name__
        if ONLY and name.replace("_", "-") not in ONLY and name not in ONLY:
            continue
        try:
            shot()
            report.append(f"ok      {name}")
        except Exception:
            failed += 1
            report.append(f"FAILED  {name}\n{traceback.format_exc()}")
        write_report()
    report.append("failed" if failed else "done")
except Exception:
    report.append(traceback.format_exc())
    report.append("failed")
write_report()
os._exit(0)
