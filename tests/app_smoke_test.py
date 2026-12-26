"""The built app, started for real and told to quit (docs/in-progress/STABILITY.md section 4).

The other tests link usdcc's libraries into programs of their own, so none of them runs
main(): the start-up order, a stage given on the command line, the session saved at quit
and restored at the next start, and the order things are torn down in. Each test here starts
build's usdcc on Qt's offscreen platform in a test profile of its own (USDCC_TEST_PROFILE,
so nothing of the user's is read or written), runs a script in it that says what it saw and
quits, and wants an exit code of 0.

    python tests/app_smoke_test.py --app build/src/cpp/app/usdcc --data test_data

CTest gives the environment the app needs from its build folder (OpenUSD's libraries and
plugins), as for the UI tests. PySide6 is needed: without it a script can't quit the app.

Offscreen, a viewport has no OpenGL and draws nothing. USDCC_SMOKE_RENDER names a Qt platform
that has it (xcb under Xvfb on Linux CI); test_viewport_renders then starts the app on it and
wants a picture that isn't one flat colour. Without it that test is skipped.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

APP = None
DATA = None
TIMEOUT_SECONDS = 180

# What every script starts with: `result` is what the test reads back, when(condition, then)
# waits for something the app does on its own time (a stage opening on its thread), and
# finish() writes the result and quits. Whatever a step raises ends up in result["error"].
PRELUDE = r'''
import json, os, sys, traceback
from PySide6 import QtCore, QtWidgets
import usdcc.app, usdcc.settings, usdcc.usd

result = {"version": usdcc.app.version(), "data_folder": usdcc.app.user_data_folder()}

def modal_dialog():
    """The dialog that is up and waiting for an answer, if one is."""
    for widget in QtWidgets.QApplication.topLevelWidgets():
        if isinstance(widget, QtWidgets.QDialog) and widget.isVisible() and widget.isModal():
            return widget
    return None

def said_by(dialog):
    parts = [dialog.windowTitle()]
    if isinstance(dialog, QtWidgets.QMessageBox):
        parts += [dialog.text(), dialog.informativeText()]
    return " | ".join(part for part in parts if part)

def write_result():
    with open(RESULT, "w", encoding="utf-8") as f:
        json.dump(result, f)

def answer_questions():
    # A question the app asks on its way out (unsaved layers): noted, and answered with the
    # button that throws the changes away, or the test would wait for someone to click.
    dialog = modal_dialog()
    if dialog is None:
        return
    result.setdefault("asked", []).append(said_by(dialog))
    write_result()
    discard = None
    if isinstance(dialog, QtWidgets.QMessageBox):
        discard = next((b for b in dialog.buttons() if dialog.buttonRole(b) == QtWidgets.QMessageBox.DestructiveRole), None)
    discard.click() if discard else dialog.close()

_answering = QtCore.QTimer()
_answering.setInterval(100)
_answering.timeout.connect(answer_questions)

def finish():
    write_result()
    _answering.start()
    QtWidgets.QApplication.quit()

def guarded(step):
    def run():
        try:
            step()
        except Exception:
            result["error"] = traceback.format_exc()
            finish()
    return run

def when(condition, then, waited=0):
    """Calls then() once condition() is true, or finishes with an error after 60 s."""
    def check():
        try:
            ready = condition()
        except Exception:
            result["error"] = traceback.format_exc()
            return finish()
        if ready:
            return guarded(then)()
        if waited >= 60000:
            result["error"] = "waited 60 s for: " + condition.__name__
            return finish()
        when(condition, then, waited + 100)
    QtCore.QTimer.singleShot(100, check)

def stage_is_open():
    return usdcc.usd.current_stage() is not None
'''

OPEN_EDIT_UNDO = r'''
def check():
    stage = usdcc.usd.current_stage()
    result["file"] = stage.GetRootLayer().realPath
    result["prims"] = len(list(stage.Traverse()))
    result["viewports"] = len(usdcc.app.viewports())
    with usdcc.usd.edit("Smoke Edit"):
        stage.DefinePrim("/SmokeTest", "Xform")
    result["added"] = bool(stage.GetPrimAtPath("/SmokeTest"))
    usdcc.usd.undo()
    result["undone"] = not stage.GetPrimAtPath("/SmokeTest")
    # And one left in, so quitting has unsaved changes to ask about.
    with usdcc.usd.edit("Left Unsaved"):
        stage.DefinePrim("/LeftUnsaved", "Xform")
    finish()

when(stage_is_open, check)
'''

# A call still queued when the event loop ends holds a Python callable, which PySide lets go
# of through Python. The app drops such calls before Python ends; it used to crash at exit.
QUIT_WITH_A_CALL_QUEUED = r'''
def never_runs():
    result["ran"] = True

def leave():
    finish()                                  # quit() first...
    QtCore.QTimer.singleShot(0, never_runs)   # ...so this one is never got to
    QtCore.QTimer.singleShot(60000, never_runs)

when(stage_is_open, leave)
'''

# A file that can't be opened, named on the command line and then opened from Python: the app
# starts with no stage, and the call raises.
BROKEN_FILE = r'''
def check():
    result["stages"] = len(usdcc.usd.stages())
    result["window"] = usdcc.app.main_window().isVisible()
    try:
        usdcc.usd.open_stage(BROKEN)
        result["raised"] = None
    except Exception as error:
        result["raised"] = type(error).__name__
    result["stages_after"] = len(usdcc.usd.stages())
    finish()

QtCore.QTimer.singleShot(500, guarded(check))
'''

SET_LAST_SESSION = r'''
def check():
    usdcc.settings.set("Sessions/onStart", "Last session")
    result["file"] = usdcc.usd.current_stage().GetRootLayer().realPath
    finish()

when(stage_is_open, check)
'''

RESTORED = r'''
def check():
    result["on_start"] = usdcc.settings.get("Sessions/onStart")
    result["file"] = usdcc.usd.current_stage().GetRootLayer().realPath
    result["sessions"] = usdcc.app.sessions()
    finish()

when(stage_is_open, check)
'''

# The stage named on the command line, edited, closed without saving and opened again: the edit
# went with it. No Python reference to the stage is kept across the close.
REOPENED_CLEAN = r'''
import gc

def edit_and_close():
    result["file"] = usdcc.usd.current_stage().GetRootLayer().realPath
    with usdcc.usd.edit("Left Over"):
        usdcc.usd.current_stage().DefinePrim("/LeftOver", "Cube")
    usdcc.usd.close_stage(usdcc.usd.current_stage())
    gc.collect()
    QtCore.QTimer.singleShot(300, guarded(reopen))

def reopen():
    result["stages_closed"] = len(usdcc.usd.stages())
    stage = usdcc.usd.open_stage(result["file"])
    result["left_over"] = bool(stage.GetPrimAtPath("/LeftOver"))
    result["dirty"] = stage.GetRootLayer().dirty
    del stage
    finish()

when(stage_is_open, edit_and_close)
'''

# The stages open once the session and the file named after it are both in.
STAGES = r'''
def check():
    result["stages"] = [stage.GetRootLayer().realPath for stage in usdcc.usd.stages()]
    result["file"] = usdcc.usd.current_stage().GetRootLayer().realPath
    finish()

when(stage_is_open, check)
'''



# Every menu in the menu bar shown once, as opening it does, then the stage closed: no menu keeps
# it. A menu's actions live until it is next built; one holding the stage it was built for kept
# that stage in memory, and the edits closing it threw away came back with the file.
MENUS_LET_GO = r'''
import gc, shiboken6
from pxr import Sdf

def menus():
    return [widget for widget in QtWidgets.QApplication.allWidgets()
            if isinstance(widget, QtWidgets.QMenu) and shiboken6.isValid(widget)]

def shown_from(owner):
    return [menu for menu in menus() if any(o is owner for o in menu.menuAction().associatedObjects())]

def show(menu, shown):
    # aboutToShow builds a menu; then its submenus, as they are now.
    if any(menu is seen for seen in shown):
        return
    shown.append(menu)
    menu.aboutToShow.emit()
    for submenu in shown_from(menu):
        show(submenu, shown)

def show_and_close():
    stage = usdcc.usd.current_stage()
    result["file"] = stage.GetRootLayer().realPath
    del stage
    # The menu bar's menus: those whose action is on one. (findChildren() can hand back a
    # wrapper of a menu bar Qt has deleted since: the window's own, replaced by the title bar's.)
    shown = []
    for menu in menus():
        if any(isinstance(o, QtWidgets.QMenuBar) and shiboken6.isValid(o) for o in menu.menuAction().associatedObjects()):
            show(menu, shown)
    result["shown"] = len(shown)
    stage = usdcc.usd.current_stage()
    usdcc.usd.close_stage(stage)
    del stage
    gc.collect()
    QtCore.QTimer.singleShot(500, guarded(check))

def check():
    gc.collect()
    result["stages"] = len(usdcc.usd.stages())
    result["held"] = Sdf.Layer.Find(result["file"]) is not None
    finish()

when(stage_is_open, show_and_close)
'''

# With nothing to restore the app has no stage: it only has to be up.
STARTED = r'''
def check():
    result["stages"] = len(usdcc.usd.stages())
    result["window"] = usdcc.app.main_window().isVisible()
    finish()

QtCore.QTimer.singleShot(500, guarded(check))
'''

RENDER = r'''
from pxr import Sdf

# The overlays that are made from the stage: the selection outline (a Hydra engine of its own)
# and the colliders. Each held the stage it was made from, and kept it after it was closed.
usdcc.settings.set("Viewport/selectionStyle", "Outline")
usdcc.settings.set("Viewport/showColliders", True)

def has_drawn():
    viewport = usdcc.app.active_viewport() or (usdcc.app.viewports() or [None])[0]
    return viewport is not None and stage_is_open() and viewport.is_converged()

def select():
    stage = usdcc.usd.current_stage()
    result["file"] = stage.GetRootLayer().realPath
    usdcc.usd.select(["/World/Box"], stage)
    when(has_drawn, check)

def check():
    viewport = usdcc.app.active_viewport() or usdcc.app.viewports()[0]
    result["renderer"] = viewport.renderer()
    result["grabbed"] = viewport.grab(PICTURE)
    # How many different colours the picture has, on a grid of 64 by 64 or so.
    from PySide6 import QtGui
    image = QtGui.QImage(PICTURE)
    step = max(1, min(image.width(), image.height()) // 64)
    result["size"] = [image.width(), image.height()]
    result["colours"] = len({image.pixel(x, y) for x in range(0, image.width(), step) for y in range(0, image.height(), step)})
    # Then what the viewport has to live through: an edit, its undo, and its stage closing.
    stage = usdcc.usd.current_stage()
    with usdcc.usd.edit("Smoke Edit"):
        stage.DefinePrim("/SmokeTest", "Cube")
    QtCore.QTimer.singleShot(300, guarded(undo))

def undo():
    usdcc.usd.undo()
    QtCore.QTimer.singleShot(300, guarded(close))

def close():
    usdcc.usd.close_stage(usdcc.usd.current_stage())
    QtCore.QTimer.singleShot(300, guarded(done))

def done():
    import gc
    gc.collect()
    result["stages"] = len(usdcc.usd.stages())
    result["held"] = Sdf.Layer.Find(result["file"]) is not None
    finish()

when(has_drawn, select)
'''


class AppSmokeTest(unittest.TestCase):
    def setUp(self):
        self.work = Path(tempfile.mkdtemp(prefix="usdcc-smoke-"))
        self.profiles = []
        self.launches = 0
        self.scene = self.work / "scene.usda"
        shutil.copyfile(DATA / "cube_and_sphere.usda", self.scene)

    def tearDown(self):
        shutil.rmtree(self.work, ignore_errors=True)
        for folder in self.profiles:
            # A test profile's own folders only: "usdcc-test-<profile>" under Qt's test location.
            if "usdcc-test-smoke-" in str(folder):
                shutil.rmtree(folder, ignore_errors=True)

    def profile(self):
        return f"smoke-{os.getpid()}-{self._testMethodName.replace('_', '-')}"

    def launch(self, body, arguments=(), platform="offscreen", profile=None, **values):
        """Starts the app with `body` as its script; returns (exit code, what the script said)."""
        self.launches += 1
        result = self.work / f"result-{self.launches}.json"
        script = self.work / f"check-{self.launches}.py"
        values = dict(values, RESULT=str(result))
        script.write_text("".join(f"{name} = {value!r}\n" for name, value in values.items()) + PRELUDE + body,
                          encoding="utf-8")
        environment = dict(os.environ)
        environment["QT_QPA_PLATFORM"] = platform
        environment["USDCC_TEST_PROFILE"] = profile or self.profile()
        environment["USDCC_LOG_STDERR"] = "1"
        log = self.work / f"output-{self.launches}.txt"
        command = [str(APP), "--no-startup-scripts", "--no-editor-link", "--script", str(script), *map(str, arguments)]
        with open(log, "wb") as output:
            process = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
            try:
                code = process.wait(timeout=TIMEOUT_SECONDS)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
                code = "no exit within %d s" % TIMEOUT_SECONDS
        said = json.loads(result.read_text(encoding="utf-8")) if result.is_file() else {}
        said["output"] = log.read_text(encoding="utf-8", errors="replace")[-4000:]
        if said.get("data_folder"):
            for folder in (Path(said["data_folder"]), Path(said["data_folder"].replace("Application Support", "Preferences"))):
                if folder not in self.profiles:
                    self.profiles.append(folder)
        return code, said

    def assertRan(self, code, said):
        self.assertNotIn("error", said, said.get("error"))
        self.assertEqual(code, 0, "the app's exit code; the end of its output:\n" + said["output"])
        self.assertIn("version", said, "the script never ran; the end of the app's output:\n" + said["output"])

    def run_and_read(self, *arguments):
        """Starts the app with `arguments` alone; returns its exit code, stdout and stderr."""
        environment = dict(os.environ, QT_QPA_PLATFORM="offscreen", USDCC_TEST_PROFILE=self.profile())
        # Both would put other text on the streams, or hide that the capture keeps this text.
        environment.pop("USDCC_LOG_STDERR", None)
        environment.pop("USDCC_NO_STREAM_CAPTURE", None)
        done = subprocess.run([str(APP), *arguments], env=environment, stdin=subprocess.DEVNULL, capture_output=True,
                              timeout=TIMEOUT_SECONDS)
        return done.returncode, done.stdout.decode("utf-8", "replace"), done.stderr.decode("utf-8", "replace")

    def test_help_is_printed(self):
        for option in ("--help", "--help-all"):
            with self.subTest(option):
                code, out, err = self.run_and_read(option)
                self.assertEqual(code, 0, err)
                self.assertIn("--no-startup-scripts", out)
                self.assertNotIn("--no-startup-scripts", err)

    def test_wrong_arguments_are_named(self):
        for arguments, message in ((["--nonsense"], "Unknown option 'nonsense'"),
                                   (["--script"], "Missing value after '--script'")):
            with self.subTest(arguments[0]):
                code, out, err = self.run_and_read(*arguments)
                self.assertEqual(code, 1, err)
                self.assertIn(message, err)
                self.assertNotIn(message, out)

    def test_opens_a_stage_edits_undoes_and_quits(self):
        code, said = self.launch(OPEN_EDIT_UNDO, [self.scene])
        self.assertRan(code, said)
        self.assertEqual(Path(said["file"]).name, "scene.usda")
        self.assertGreater(said["prims"], 1)
        self.assertGreaterEqual(said["viewports"], 1, "the default workspace has a viewport")
        self.assertTrue(said["added"] and said["undone"], said)
        self.assertEqual(len(said.get("asked", [])), 1, "quitting asked once about the unsaved layer")
        self.assertIn("unsaved", said["asked"][0])  # not its title, which macOS doesn't show
        self.assertIn("scene.usda", said["asked"][0])
        self.assertEqual(self.scene.read_bytes(), (DATA / "cube_and_sphere.usda").read_bytes(), "Discard left the file alone")

    def test_quits_with_a_python_call_still_queued(self):
        code, said = self.launch(QUIT_WITH_A_CALL_QUEUED, [self.scene])
        self.assertRan(code, said)
        self.assertNotIn("ran", said)

    def test_a_file_that_cannot_be_opened(self):
        for name, content in (("cut_off.usdc", (DATA / "cube_and_sphere.usda").read_bytes()[:40]),
                              ("not_usd.usda", b"\x00\x01 this is not a layer \xff\xfe" * 50)):
            with self.subTest(name):
                broken = self.work / name
                broken.write_bytes(content)
                code, said = self.launch(BROKEN_FILE, [broken], BROKEN=str(broken))
                self.assertRan(code, said)
                self.assertEqual((said["stages"], said["stages_after"]), (0, 0))
                self.assertTrue(said["window"])
                self.assertTrue(said["raised"], "open_stage() raises for it")

    def test_the_last_session_comes_back(self):
        code, said = self.launch(SET_LAST_SESSION, [self.scene])
        self.assertRan(code, said)
        code, said = self.launch(RESTORED)  # no file named: what it opens is the session's
        self.assertRan(code, said)
        self.assertEqual(said["on_start"], "Last session")
        self.assertEqual(Path(said["file"]).name, "scene.usda")

    def test_the_stage_on_the_command_line_closes_for_good(self):
        code, said = self.launch(REOPENED_CLEAN, [self.scene])
        self.assertRan(code, said)
        self.assertEqual(said["stages_closed"], 0)
        self.assertFalse(said["left_over"], "opened again, it still has the edit made before it was closed")
        self.assertFalse(said["dirty"])

    def test_a_session_and_a_file_it_has_open_one_stage(self):
        code, said = self.launch(SET_LAST_SESSION, [self.scene])
        self.assertRan(code, said)
        # The session opens scene.usda; named again after it, it isn't opened a second time.
        code, said = self.launch(STAGES, ["--open-session", "Last session", self.scene])
        self.assertRan(code, said)
        self.assertEqual([Path(path).name for path in said["stages"]], ["scene.usda"])
        self.assertEqual(Path(said["file"]).name, "scene.usda")

    def test_no_menu_keeps_a_closed_stage(self):
        code, said = self.launch(MENUS_LET_GO, [self.scene])
        self.assertRan(code, said)
        self.assertGreater(said["shown"], 20, "the menus weren't found: nothing was tested")
        self.assertEqual(said["stages"], 0)
        self.assertFalse(said["held"], "closed, the stage is still in memory: a menu's actions hold it")

    def test_a_damaged_last_session_does_not_stop_the_start(self):
        code, said = self.launch(SET_LAST_SESSION, [self.scene])
        self.assertRan(code, said)
        sessions = Path(said["data_folder"]) / "sessions"
        saved = sorted(sessions.glob("*.json"))
        self.assertTrue(saved, f"no session was saved in {sessions}")
        damaged = {"cut off": lambda text: text[: len(text) // 2],
                   "not JSON": lambda text: "\x00\x01 not a session",
                   "a stage that is gone": lambda text: text.replace("scene.usda", "gone.usda"),
                   "the wrong kinds of value": lambda text: json.dumps({"version": "x", "stages": 7, "panels": "none"})}
        original = saved[0].read_text(encoding="utf-8")
        for what, damage in damaged.items():
            with self.subTest(what):
                saved[0].write_text(damage(original), encoding="utf-8")
                code, said = self.launch(STARTED)
                self.assertRan(code, said)
                self.assertTrue(said["window"])
                # Each start saves a session again at quit: put the damage back in for the next.

    @unittest.skipUnless(os.environ.get("USDCC_SMOKE_RENDER"), "USDCC_SMOKE_RENDER names no Qt platform with OpenGL")
    def test_viewport_renders(self):
        picture = self.work / "viewport.png"
        code, said = self.launch(RENDER, [self.scene], platform=os.environ["USDCC_SMOKE_RENDER"], PICTURE=str(picture))
        self.assertRan(code, said)
        self.assertTrue(said["grabbed"], "the viewport had a picture to write")
        self.assertEqual(said["stages"], 0)
        self.assertFalse(said["held"], "closed, the stage is still in memory: the viewport's overlays hold it")
        self.assertGreater(said["colours"], 8, f"{said['renderer']} drew one flat colour, or nearly, at {said['size']}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--app", required=True, type=Path, help="the usdcc program to start")
    parser.add_argument("--data", required=True, type=Path, help="the repository's test_data folder")
    args, rest = parser.parse_known_args()
    APP, DATA = args.app.resolve(), args.data.resolve()
    unittest.main(argv=[sys.argv[0], *rest])
