// Panels made in Python (docs/SCRIPTING.md §8). Side panels (phase 5): a
// usdcc.ui.SidePanel subclass docked with usdcc.app.add_side_panel() is in the
// window and its View menu, belongs to the window, and goes back where the
// saved layout had it when a later session adds it again. View panels (M1): a
// usdcc.ui.ViewPanel subclass registered with register_view_panel() opens as
// a ScriptedViewPanel that follows its stage, fills its options menu, floats,
// and duplicates. Needs PySide6 (tools/build_pyside.py); without it this
// file isn't built.
#include "python_test_app.h"
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/scripting/app_module.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/scripted_view_panel.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/side_panel.h"
#include "usdcc/ui/options_menu_view.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/stage_manager.h"

#include <DockManager.h>

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>

#include <filesystem>
#include <fstream>
#include <memory>

using usdcc::scripting::AppContextScope;
using usdcc::scripting::ScriptedViewPanel;
using usdcc::test::pythonTestApp;
using usdcc::ui::MainWindow;

namespace {
QMenu* viewMenu(MainWindow& window) {
    for (QAction* action : window.mainMenuBar()->actions()) {
        if (action->menu() && action->text() == QObject::tr("&View")) return action->menu();
    }
    return nullptr;
}

bool inViewMenu(MainWindow& window, const QString& text) {
    QMenu* menu = viewMenu(window) ? window.sidePanelsMenu() : nullptr;
    if (!menu) return false;
    for (const QAction* action : menu->actions()) {
        if (action->text() == text) return true;
    }
    return false;
}

// Lets the shown window settle (MainWindow::layoutSettled()), as the app
// waits for it before running startup scripts.
bool waitUntilSettled(MainWindow& window) {
    QElapsedTimer timer;
    timer.start();
    while (!window.isLayoutSettled() && timer.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    return window.isLayoutSettled();
}

// Defines the panel class and docks one; the script's namespace (and with it
// Python's reference to the panel) is gone once this returns.
bool addNotesPanel(const char* area) {
    return pythonTestApp().python.runString(std::string(R"(
import usdcc.app, usdcc.ui
from PySide6 import QtWidgets

class Notes(usdcc.ui.SidePanel):
    def __init__(self):
        super().__init__("Notes")
        self.setWidget(QtWidgets.QLabel("Notes from Python"))

usdcc.app.add_side_panel(Notes(), ")") + area + "\")\n",
                                                "add_notes.py");
}
}  // namespace

USDCC_TEST(python_side_panel) {
    TestSettings settings;
    auto& app = pythonTestApp();
    {
        MainWindow window;
        const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window});
        window.buildViewMenu();
        window.restoreLayout();
        window.show();
        CHECK(waitUntilSettled(window), "the shown window's layout settles");

        const auto title = app.python.evaluate("__import__('usdcc.app').app.main_window().windowTitle()");
        CHECK(title && *title == "usdcc", "main_window() is the window as a QMainWindow: %s",
              title ? title->c_str() : "?");

        CHECK(addNotesPanel("left"), "a Python panel is added");
        auto* notes = window.findChild<usdcc::ui::SidePanel*>(QStringLiteral("Notes"));
        CHECK(notes, "it's in the window, and still there after the script's namespace went");
        if (!notes) return;
        QCoreApplication::processEvents();
        CHECK(notes->area() == Qt::LeftDockWidgetArea && notes->isVisible(),
              "docked on the left and shown, also once the window has handled its events");
        CHECK(inViewMenu(window, QStringLiteral("Notes")), "listed in View > Side Panels");

        CHECK(!app.python.runString("import usdcc.app\nfrom PySide6 import QtWidgets\n"
                                    "usdcc.app.add_side_panel(QtWidgets.QDockWidget('Plain'))\n"),
              "anything but a usdcc.ui.SidePanel is refused");
        CHECK(!app.python.runString("import usdcc.app, usdcc.ui\n"
                                    "usdcc.app.add_side_panel(usdcc.ui.SidePanel('Lost'), 'middle')\n"),
              "and so is an unknown area");

        window.close();  // saves the layout, with Notes on the left
    }
    {
        // The next session: the layout is restored before the script runs,
        // and the panel goes back to the left although it asks for the bottom.
        MainWindow window;
        const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window});
        window.buildViewMenu();
        window.restoreLayout();
        CHECK(addNotesPanel("bottom"), "added again in the next session");
        auto* notes = window.findChild<usdcc::ui::SidePanel*>(QStringLiteral("Notes"));
        CHECK(notes && notes->area() == Qt::LeftDockWidgetArea,
              "back where the saved layout had it: area %d", notes ? int(notes->area()) : -1);

        delete notes;
        CHECK(!inViewMenu(window, QStringLiteral("Notes")), "a deleted panel leaves the View menu");
    }
    const auto noWindow = app.python.evaluate("__import__('usdcc.app').app.is_embedded()");
    CHECK(noWindow && *noWindow == "True", "the test app's own context is back");
}

namespace {
QString labelText(QWidget* panel) {
    // In its content: the options column has a label of its own.
    auto* view = qobject_cast<usdcc::ui::ViewPanel*>(panel);
    QWidget* content = view && view->contentWidget() ? view->contentWidget() : panel;
    const auto labels = content->findChildren<QLabel*>();
    return labels.isEmpty() ? QString() : labels.back()->text();
}

std::vector<ScriptedViewPanel*> scriptedPanels(MainWindow& window) {
    std::vector<ScriptedViewPanel*> panels;
    for (ads::CDockWidget* dock : window.dockManager()->dockWidgetsMap()) {
        if (auto* panel = qobject_cast<ScriptedViewPanel*>(dock)) panels.push_back(panel);
    }
    return panels;
}
}  // namespace

// usdcc.app.grab_window(): the window, a widget's part of it, and a rectangle of it, as
// files (docs/USER_GUIDE.md §3).
USDCC_TEST(python_grab_window) {
    TestSettings settings;
    auto& app = pythonTestApp();
    MainWindow window;
    const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window});
    window.buildViewMenu();
    window.restoreLayout();
    window.show();
    CHECK(waitUntilSettled(window), "the shown window's layout settles");
    CHECK(addNotesPanel("left"), "a Python panel is added");
    QCoreApplication::processEvents();

    QTemporaryDir folder;
    const std::string dir = folder.path().toStdString();
    CHECK(app.python.runString("import usdcc.app\n"
                               "from PySide6 import QtWidgets\n"
                               "folder = r'" + dir + "'\n"
                               "window = usdcc.app.main_window()\n"
                               "label = next(l for l in window.findChildren(QtWidgets.QLabel) if l.text() == 'Notes from Python')\n"
                               "assert usdcc.app.grab_window(folder + '/window.png')\n"
                               "assert usdcc.app.grab_window(folder + '/label.png', widget=label)\n"
                               "assert usdcc.app.grab_window(folder + '/part.png', rect=(10, 20, 30, 40))\n"
                               "assert not usdcc.app.grab_window(folder + '/outside.png', rect=(100000, 0, 10, 10))\n"
                               "assert not usdcc.app.grab_window(folder + '/empty.png', rect=(0, 0, 0, 10))\n"
                               "assert not usdcc.app.grab_window(folder + '/no/such/folder.png')\n",
                               "grab_window.py"),
          "grab_window() writes the window, a widget's part and a rectangle, and says when it can't");

    const qreal ratio = window.devicePixelRatioF();
    const auto pixels = [ratio](const QSize& size) { return QSize(qRound(size.width() * ratio), qRound(size.height() * ratio)); };
    const QImage whole(folder.filePath("window.png"));
    CHECK(whole.size() == pixels(window.size()), "the whole window, at the screen's pixel density: %dx%d", whole.width(),
          whole.height());
    QLabel* label = nullptr;
    for (QLabel* candidate : window.findChildren<QLabel*>()) {
        if (candidate->text() == "Notes from Python") label = candidate;
    }
    CHECK(label, "the panel's label is in the window");
    if (!label) return;
    const QImage labelImage(folder.filePath("label.png"));
    CHECK(labelImage.size() == pixels(label->size()), "a widget's part is as big as the widget: %dx%d",
          labelImage.width(), labelImage.height());
    const QPoint corner = label->mapTo(&window, QPoint(0, 0));
    CHECK(!labelImage.isNull() && labelImage.pixel(0, 0) == whole.pixel(qRound(corner.x() * ratio), qRound(corner.y() * ratio)),
          "and is the window's picture at the widget's place");
    CHECK(QImage(folder.filePath("part.png")).size() == pixels(QSize(30, 40)), "a rectangle's part is as big as asked");
    CHECK(!QFile::exists(folder.filePath("outside.png")) && !QFile::exists(folder.filePath("empty.png")),
          "nothing is written for a part that isn't in the window");
    window.close();
}

USDCC_TEST(python_view_panel) {
    TestSettings settings;
    auto& app = pythonTestApp();
    const auto file = std::filesystem::temp_directory_path() /
                      ("usdcc_view_panel_" + std::to_string(QCoreApplication::applicationPid()) + ".usda");
    std::ofstream(file) << "#usda 1.0\ndef Xform \"World\"\n{\n    def Cube \"Box\"\n    {\n    }\n}\n";
    const usdcc::usd::StageRefPtr stage = app.stages.openStage(file.string());
    {
        MainWindow window;
        usdcc::ui::ViewPanelRegistry registry;
        registry.add(QStringLiteral("builtin"), QStringLiteral("Built-in"),
                     [](const usdcc::usd::StageRefPtr&, const QString&, QWidget*) { return nullptr; });
        const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window, &registry});

        CHECK(app.python.runString("stage_id = " + std::to_string(stage->cacheId()) + R"(
import usdcc.app, usdcc.ui, usdcc.usd
from PySide6 import QtWidgets

class PrimCount(usdcc.ui.ViewPanel):
    def create_widget(self):
        self.label = QtWidgets.QLabel("not yet")
        return self.label
    def stage_changed(self, stage):
        self.label.setText("no stage" if stage is None else "%d prims" % len(list(stage.Traverse())))
    def populate_options_menu(self, menu):
        menu.addAction("Count Inactive Prims")

usdcc.app.register_view_panel("prim_count", "Prim Count", PrimCount)
stage = [s for s in usdcc.usd.stages() if usdcc.usd.stage_id(s) == stage_id][0]
panel = usdcc.app.open_view_panel("prim_count", stage)
assert isinstance(panel, PrimCount) and panel.stage == stage, panel
assert ("prim_count", "Prim Count") in usdcc.app.view_panel_types()
import builtins
builtins.usdcc_test_prim_count = panel
)", "register_view_panel.py"),
              "a Python view panel type is registered and opened");
        const auto* entry = registry.find(QStringLiteral("prim_count"));
        CHECK(entry && entry->displayName == "Prim Count", "it's a type like the built-in ones (the Stages menu's)");

        const auto panels = scriptedPanels(window);
        CHECK(panels.size() == 1, "one panel docked: %d", int(panels.size()));
        if (panels.size() != 1) return;
        ScriptedViewPanel* panel = panels.front();
        CHECK(panel->currentStage() == stage && labelText(panel) == "2 prims",
              "it shows the stage, and its Python widget saw it: [%s]", qPrintable(labelText(panel)));

        QMenu menu;
        panel->populateOptionsMenu(&menu);
        CHECK(!menu.actions().isEmpty() && menu.actions().back()->text() == "Count Inactive Prims",
              "Python fills the options menu");

        panel->setStage(nullptr);
        CHECK(labelText(panel) == "no stage", "a stage change reaches Python: [%s]", qPrintable(labelText(panel)));
        panel->setStage(stage);

        panel->setFloating();
        CHECK(panel->isFloating(), "it undocks into a floating window, like any view panel");

        std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
        CHECK(copy && copy->currentStage() == stage && labelText(copy.get()) == "2 prims",
              "Duplicate makes another instance on the same stage: [%s]",
              copy ? qPrintable(labelText(copy.get())) : "?");
        copy.reset();

        // Busy (docs/PANEL_BUSY.md §6): on the UI thread it shows at once; Cancel reaches
        // Python; from a thread it updates and ends on its own.
        CHECK(app.python.runString("import builtins\n"
                                   "busy = builtins.usdcc_test_prim_count.busy('Counting', cancellable=True)\n"
                                   "busy.progress = 0.5\n"
                                   "busy.detail = 'half way'\n"
                                   "builtins.usdcc_test_busy = busy\n"),
              "busy() from Python");
        const auto* overlay = panel->findChild<QWidget*>(QStringLiteral("busyOverlay"));
        const auto* busyText = panel->findChild<QLabel*>(QStringLiteral("busyText"));
        CHECK(panel->isBusy() && overlay && overlay->isVisible() && busyText && busyText->text() == "Counting",
              "on the UI thread the card shows at once");
        auto* cancel = panel->findChild<QPushButton*>(QStringLiteral("busyCancel"));
        if (cancel) cancel->click();
        const auto cancelled = app.python.evaluate("__import__('builtins').usdcc_test_busy.cancelled");
        CHECK(cancelled && *cancelled == "True", "Cancel reaches Python: %s", cancelled ? cancelled->c_str() : "?");
        CHECK(app.python.runString("import builtins, threading\n"
                                   "builtins.usdcc_test_busy.finish()\n"
                                   "panel = builtins.usdcc_test_prim_count\n"
                                   "def work():\n"
                                   "    with panel.busy('In a thread') as b:\n"
                                   "        b.progress = 1.0\n"
                                   "worker = threading.Thread(target=work)\n"
                                   "worker.start()\n"
                                   "worker.join()\n"),
              "busy() from a Python thread");
        QElapsedTimer busyWait;
        busyWait.start();
        while (panel->isBusy() && busyWait.elapsed() < 3000) QApplication::processEvents(QEventLoop::AllEvents, 10);
        CHECK(!panel->isBusy(), "and ends with its with block");

        // What a session keeps of it: what save_state() returns, given back to restore_state().
        CHECK(app.python.runString("import usdcc._plugins\n"
                                   "cls = usdcc._plugins.panel_class('prim_count')\n"
                                   "cls.save_state = lambda self: {'zoom': 2, 'path': '/World'}\n"
                                   "cls.restore_state = lambda self, state: setattr(type(self), 'restored', state)\n"),
              "a Python panel keeps a state");
        const QJsonObject state = panel->saveSessionState();
        CHECK(state.value("python").toObject().value("zoom").toInt() == 2, "saveSessionState() holds what save_state() returned");
        panel->restoreSessionState(state);
        const auto restored = app.python.evaluate(""
                                                  "sorted(__import__('usdcc._plugins', fromlist=['x']).panel_class('prim_count').restored.items())");
        CHECK(restored && *restored == "[('path', '/World'), ('zoom', 2)]", "and restore_state() gets it back: %s",
              restored ? restored->c_str() : "?");

        // A panel with its own options panel: the button shows and hides it, and opens no menu.
        CHECK(app.python.runString("stage_id = " + std::to_string(stage->cacheId()) + R"(
import usdcc.app, usdcc.ui, usdcc.usd
from PySide6 import QtWidgets

class WithOptions(usdcc.ui.ViewPanel):
    def create_widget(self):
        return QtWidgets.QLabel("content")
    def create_options_panel(self):
        self.options = QtWidgets.QCheckBox("Count Inactive Prims")
        self.options.setObjectName("pythonOptions")
        return self.options

usdcc.app.register_view_panel("with_options", "With Options", WithOptions)
usdcc.app.open_view_panel("with_options", [s for s in usdcc.usd.stages() if usdcc.usd.stage_id(s) == stage_id][0])
)", "options_panel.py"),
              "a Python panel with an options panel opens");
        ScriptedViewPanel* withOptions = nullptr;
        for (ScriptedViewPanel* scripted : scriptedPanels(window)) {
            if (scripted->windowTitle() == "With Options") withOptions = scripted;
        }
        CHECK(withOptions && withOptions->hasOptionsPanel(), "Python gave it one");
        CHECK(!panel->hasOptionsPanel(), "one that doesn't keeps its menu");
        if (withOptions) {
            auto* button = withOptions->findChild<QToolButton*>(QStringLiteral("panelMenuButton"));
            CHECK(button != nullptr, "the options button");
            if (button) button->click();  // a menu would block here, until closed
            QWidget* popup = withOptions->optionsPopup();
            CHECK(popup && popup->isVisible(), "the button opens it in a popup");
            auto* box = popup ? popup->findChild<QWidget*>(QStringLiteral("pythonOptions")) : nullptr;
            CHECK(box && !box->isHidden(), "the Python widget, in it");
            if (popup) popup->close();
            withOptions->setOptionsPinned(true);
            CHECK(withOptions->isOptionsPinned() && box && !box->isHidden() && !popup->isAncestorOf(box), "and pinned beside the panel");
            withOptions->setOptionsPinned(false);
        }

        // options_changed() reaches the panel: a pinned menu is built again.
        panel->setOptionsPinned(true);
        const int builds = panel->pinnedMenu() ? panel->pinnedMenu()->rebuildCount() : -1;
        CHECK(app.python.runString("import gc\nfrom usdcc import ui\n"
                                   "[o for o in gc.get_objects() if type(o).__name__ == 'PrimCount'][0].options_changed()\n",
                                   "options_changed.py"),
              "a Python panel says its options changed");
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 80) QCoreApplication::processEvents();
        CHECK(panel->pinnedMenu() && panel->pinnedMenu()->rebuildCount() == builds + 1, "and its pinned menu is built again: %d",
              panel->pinnedMenu() ? panel->pinnedMenu()->rebuildCount() - builds : -1);
        panel->setOptionsPinned(false);

        CHECK(!app.python.runString("import usdcc.app, usdcc.ui\n"
                                    "class X(usdcc.ui.ViewPanel): pass\n"
                                    "usdcc.app.register_view_panel('builtin', 'Mine', X)\n"),
              "a built-in type can't be replaced");
        CHECK(!app.python.runString("import usdcc.app\nusdcc.app.register_view_panel('plain', 'Plain', object)\n"),
              "only usdcc.ui.ViewPanel subclasses are accepted");

        CHECK(app.python.runString("stage_id = " + std::to_string(stage->cacheId()) + R"(
import usdcc.app, usdcc.ui, usdcc.usd
class Broken(usdcc.ui.ViewPanel):
    def create_widget(self):
        raise RuntimeError("broken panel")
usdcc.app.register_view_panel("broken", "Broken", Broken)
usdcc.app.open_view_panel("broken", [s for s in usdcc.usd.stages() if usdcc.usd.stage_id(s) == stage_id][0])
)", "broken_panel.py"),
              "a panel whose Python code raises still opens");
        bool saysWhy = false;
        for (ScriptedViewPanel* scripted : scriptedPanels(window)) {
            if (!scripted->pythonPanel()) saysWhy = labelText(scripted).contains("failed");
        }
        CHECK(saysWhy, "and says its code failed instead of showing content");
    }
    app.stages.closeStage(stage);
    std::filesystem::remove(file);
}

// usdcc.ui.set_prim_icon() and prim_icon() (docs/PRIM_ICONS.md phase 2). Here, as usdcc.ui
// needs PySide6.
USDCC_TEST(python_prim_icons) {
    auto& app = pythonTestApp();
    const auto evaluate = [&app](const std::string& expression) {
        return app.python.evaluate(expression).value_or("<raised>");
    };
    const std::filesystem::path svg = std::filesystem::temp_directory_path() / "usdcc_python_prim_icon.svg";
    std::ofstream(svg) << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\"><path d=\"M4 4h16v16H4z\" "
                          "stroke=\"currentColor\" fill=\"none\"/></svg>";
    const std::string path = svg.generic_string();
    CHECK(evaluate("__import__('usdcc.ui').ui.prim_icon('Cube')") == "cube", "a built-in icon's name");
    CHECK(app.python.runString("import usdcc.ui\nusdcc.ui.set_prim_icon('PipelineThing', r'" + path + "')\n"), "set");
    CHECK(evaluate("__import__('usdcc.ui').ui.prim_icon('PipelineThing')") == "file:" + path, "the file's");
    CHECK(app.python.runString("import usdcc.ui\nusdcc.ui.set_prim_icon('PipelineThing', None)\n") &&
              evaluate("__import__('usdcc.ui').ui.prim_icon('PipelineThing')") == "circle-dashed",
          "and back");
    CHECK(evaluate("__import__('usdcc.ui').ui.set_prim_icon('X', 'C:/no/such/icon.svg')") == "<raised>",
          "a file that isn't there raises");
    std::error_code error;
    std::filesystem::remove(svg, error);
}
