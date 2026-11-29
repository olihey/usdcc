"""The render network's screenshots (docs/USER_GUIDE.md §3), inside usdcc, for

    python tools/user_guide.py network-screenshots

which starts the other programs and runs this file twice with `usdcc --script`:

- USDCC_GUIDE_SCENARIO=relay: a relay runs. This instance hosts a render queue room through
  it, writes the room's link to USDCC_GUIDE_WORK/link.json, and waits for the usdcc_node that
  user_guide.py then starts with that link. It renders a frame on that node.
- USDCC_GUIDE_SCENARIO=queue: a queue server and a node run. This instance joins the queue's
  room (USDCC_GUIDE_QUEUE_LINK) and sends it a frame.

The pictures go to USDCC_GUIDE_IMAGES. The artist is "Anna", the scene docs/user's sample.
What happened goes to USDCC_GUIDE_WORK/<scenario>.json; the app quits at the end.
"""

import json
import os
import time
import traceback

SCENARIO = os.environ["USDCC_GUIDE_SCENARIO"]
IMAGES = os.environ["USDCC_GUIDE_IMAGES"]
WORK = os.environ["USDCC_GUIDE_WORK"]
SCENE = os.path.join(os.environ["USDCC_GUIDE_REPO"], "docs/user/pages/sample/table.usda")
report = {}


def save():
    with open(os.path.join(WORK, SCENARIO + ".json"), "w", encoding="utf-8") as file:
        json.dump(report, file, indent=1, default=str)


try:
    import usdcc.app
    import usdcc.peers
    import usdcc.render
    import usdcc.settings
    import usdcc.usd
    from PySide6 import QtCore, QtWidgets
    from PySide6.QtCore import QCoreApplication, QEventLoop

    english = QtCore.QLocale(QtCore.QLocale.English, QtCore.QLocale.UnitedStates)
    QtCore.QLocale.setDefault(english)
    window = usdcc.app.main_window()
    window.setLocale(english)
    window.showNormal()
    window.resize(1440, 900)

    # --- Helpers ----------------------------------------------------------------

    def pump(seconds):
        end = time.time() + seconds
        while time.time() < end:
            QCoreApplication.processEvents(QEventLoop.AllEvents, 20)

    def wait(condition, seconds):
        end = time.time() + seconds
        while time.time() < end:
            if condition():
                return True
            pump(0.1)
        return False

    def menu_action(menu, entry):
        for bar in window.findChildren(QtWidgets.QMenuBar):
            for action in bar.actions():
                if action.menu() and action.text().replace("&", "") == menu:
                    for item in action.menu().actions():
                        if item.text().replace("&", "") == entry:
                            return item
        raise RuntimeError(f"no {menu} > {entry}")

    def panel_of_class(name):
        return next(w for w in window.findChildren(QtWidgets.QWidget) if w.metaObject().className().endswith(name))

    def float_panel(panel, width, height):
        """Floats a panel in a window of its own, `width` x `height` points, so it can be as
        big as the picture needs. A docked side panel is as narrow as its column."""
        QtCore.QMetaObject.invokeMethod(panel, "setFloating")
        pump(0.8)
        panel.window().resize(width, height)
        panel.window().move(60, 60)
        pump(0.8)

    def fit_trees(widget):
        for tree in widget.findChildren(QtWidgets.QTreeView):
            tree.expandAll()
            if isinstance(tree, QtWidgets.QTreeWidget):
                for column in range(tree.columnCount()):
                    tree.resizeColumnToContents(column)
        pump(0.3)

    def tree_text(widget):
        rows = []
        for tree in widget.findChildren(QtWidgets.QTreeWidget):
            item = QtWidgets.QTreeWidgetItemIterator(tree)
            while item.value():
                rows.append(" | ".join(item.value().text(c) for c in range(tree.columnCount())))
                item += 1
        return rows

    def grab_dialog(name, prepare=None):
        """Grabs the next dialog that opens, after `prepare(dialog)`, then closes it. A dialog
        is a window of its own, so it is grabbed itself, not through the main window."""
        taken = {}

        def take():
            dialogs = [w for w in QtWidgets.QApplication.topLevelWidgets()
                       if isinstance(w, QtWidgets.QDialog) and w.isVisible()]
            if dialogs:
                if prepare:
                    prepare(dialogs[0])
                    pump(0.5)
                taken["ok"] = dialogs[0].grab().save(os.path.join(IMAGES, name + ".png"))
                dialogs[0].reject()

        QtCore.QTimer.singleShot(1200, take)
        return taken

    def render_settings_panel():
        menu_action("Render", "Render Settings").trigger()
        pump(1.5)
        return panel_of_class("RenderSettingsViewPanel")

    def render_on(panel, text):
        """Render Settings > Render on: "Peers only", "Queue: Studio queue", ..."""
        for box in panel.findChildren(QtWidgets.QComboBox):
            if box.findText(text) >= 0:
                box.setCurrentText(text)
                pump(0.5)
                return [box.itemText(i) for i in range(box.count())]
        raise RuntimeError(f"Render on has no '{text}'")

    def frame_table(stage):
        # Render Frame looks through the active viewport's camera when the stage has no
        # RenderSettings prim, as the sample hasn't.
        usdcc.usd.select(["/World/Table", "/World/Props"], stage)
        usdcc.app.fit_all_views(selection=True)
        usdcc.usd.select([], stage)
        pump(1.5)

    def render_and_wait(stage, seconds=240):
        job = usdcc.render.render_frame(stage, renderer="HdEmbreeRendererPlugin")
        report["job"] = job
        return job

    def ended(job):
        found = usdcc.render.job(job)
        return bool(found) and found.status in ("done", "failed", "cancelled")

    usdcc.settings.set("Peers/name", "Anna")
    stage = usdcc.usd.open_stage(SCENE)
    pump(2)

    # --- Through a relay --------------------------------------------------------

    if SCENARIO == "relay":
        # What the pictures show: a studio's relay. The real one is set before hosting.
        usdcc.settings.set("Peers/relayUrl", "wss://relay.studio.example")
        usdcc.settings.set("Peers/relayToken", "the-token-from-relay.token")

        def search_relay(dialog):
            dialog.findChildren(QtWidgets.QLineEdit)[0].setText("relay")

        taken = grab_dialog("relay-settings", search_relay)
        usdcc.settings.show("Peers")
        pump(2)
        report["relay-settings"] = taken.get("ok")

        menu_action("Render", "Swarm").trigger()
        pump(1.5)
        host_button = window.findChild(QtWidgets.QPushButton, "swarmHost")

        def fill_host(dialog):
            for box in dialog.findChildren(QtWidgets.QCheckBox):
                box.setChecked(True)  # Through the relay
            for line in dialog.findChildren(QtWidgets.QLineEdit):
                if line.echoMode() == QtWidgets.QLineEdit.Normal:
                    line.setText("Table renders")
                    break

        taken = grab_dialog("relay-host-dialog", fill_host)
        host_button.click()
        pump(2)
        report["relay-host-dialog"] = taken.get("ok")

        usdcc.settings.set("Peers/relayUrl", os.environ["USDCC_GUIDE_RELAY"])
        usdcc.settings.set("Peers/relayToken", os.environ["USDCC_GUIDE_RELAY_TOKEN"])
        room = usdcc.peers.host("Table renders", through_relay=True, type="render_queue")
        if not wait(lambda: room.link != "", 20):
            raise RuntimeError("the relay didn't give the room an id")
        with open(os.path.join(WORK, "link.json"), "w", encoding="utf-8") as file:
            json.dump({"link": room.link, "fingerprint": room.me.fingerprint}, file)
        report["link"] = room.link
        if not wait(lambda: len(room.peers()) >= 2, 120):
            raise RuntimeError("no node joined the room")
        report["peers"] = [(p.name, p.app) for p in room.peers()]
        pump(2)

        report["render_on"] = render_on(render_settings_panel(), "Peers only")
        swarm = host_button
        while swarm and not swarm.metaObject().className().endswith("SwarmSidePanel"):
            swarm = swarm.parentWidget()
        float_panel(swarm, 980, 300)
        frame_table(stage)
        job = render_and_wait(stage)
        wait(lambda: any("Rendering" in row for row in tree_text(swarm)), 90)
        fit_trees(swarm)
        report["swarm"] = tree_text(swarm)
        swarm.grab().save(os.path.join(IMAGES, "swarm-node.png"))

        wait(lambda: ended(job), 240)
        found = usdcc.render.job(job)
        report["status"], report["error"] = found.status, found.error
        pump(1.5)
        queue = panel_of_class("RenderQueueSidePanel")
        float_panel(queue, 900, 640)
        fit_trees(queue)
        pump(0.5)
        queue.grab().save(os.path.join(IMAGES, "render-queue-peers.png"))

    # --- A queue server ---------------------------------------------------------

    elif SCENARIO == "queue":
        room = usdcc.peers.join(os.environ["USDCC_GUIDE_QUEUE_LINK"], type="render_queue")
        if not wait(lambda: room.is_open, 30):
            raise RuntimeError("couldn't join the queue's room")
        report["peers"] = [(p.name, p.kind) for p in room.peers()]
        pump(2)

        settings = render_settings_panel()
        report["render_on"] = render_on(settings, "Queue: Studio queue")
        float_panel(settings, 760, 640)
        # Its Render box, at the bottom.
        box = next((g for g in settings.findChildren(QtWidgets.QGroupBox) if g.title().replace("&", "") == "Render"),
                   settings)
        box.grab().save(os.path.join(IMAGES, "render-settings-queue.png"))

        frame_table(stage)
        job = render_and_wait(stage)
        wait(lambda: ended(job), 240)
        found = usdcc.render.job(job)
        report["status"], report["queue"], report["error"] = found.status, found.queue, found.error
        pump(2)
        menu_action("Render", "Render Queue").trigger()
        pump(1)
        queue = panel_of_class("RenderQueueSidePanel")
        float_panel(queue, 900, 300)
        fit_trees(queue)
        queue.grab().save(os.path.join(IMAGES, "render-queue-server.png"))
    report["done"] = True
except Exception:
    report["error_trace"] = traceback.format_exc()
save()
os._exit(0)
