// What plugins add to the app (docs/done/PLUGINS.md phases 2 to 4): menu actions, prim
// menu entries, events, tools, panels that come back, the Plugin Manager, and the
// example plugin. Needs PySide6 for the panels; without it this file isn't built.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/core/log.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/scripting/app_module.h"
#include "usdcc/scripting/plugin_manager.h"
#include "usdcc/scripting/plugin_manager_side_panel.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/asset_path_menu.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/primvar_views.h"
#include "usdcc/usd/primvar_visualizers.h"
#include "usdcc/usd/primvars_view_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/tool_rail.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_tool_bars.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/ray.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/xform.h>

#include <DockManager.h>

#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QJsonObject>
#include <QTabWidget>
#include <QTreeWidget>
#include <QUndoStack>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>

using usdcc::scripting::AppContextScope;
using usdcc::scripting::PluginManager;
using usdcc::scripting::PluginManagerSidePanel;
using usdcc::scripting::PluginState;
using usdcc::test::pythonTestApp;
using usdcc::ui::MainWindow;
using usdcc::ui::ViewPanelRegistry;
using usdcc::usd::StageRefPtr;

namespace {
struct TestSettings {
    TestSettings() {
        QStandardPaths::setTestModeEnabled(true);
        remove();
    }
    ~TestSettings() {
        remove();
        QStandardPaths::setTestModeEnabled(false);
    }
    static void remove() {
        QFile::remove(usdcc::ui::userConfigFolder() + "/usdcc.ini");
    }
};

struct Collect : usdcc::core::LogSink {
    std::mutex mutex;
    std::vector<usdcc::core::LogRecord> records;
    void onRecord(const usdcc::core::LogRecord& record) override {
        std::lock_guard lock(mutex);
        records.push_back(record);
    }
    int count(const std::string& text) {
        std::lock_guard lock(mutex);
        int n = 0;
        for (const auto& record : records) n += record.message.find(text) != std::string::npos ? 1 : 0;
        return n;
    }
};

// A stage open in the app, from a scratch file.
struct OpenStage {
    std::filesystem::path file;
    StageRefPtr stage;
    explicit OpenStage(const std::string& name)
        : file(std::filesystem::temp_directory_path() /
               ("usdcc_plugin_" + name + "_" + std::to_string(QCoreApplication::applicationPid()) + ".usda")) {
        std::ofstream(file) << "#usda 1.0\ndef Xform \"A\"\n{\n}\ndef Xform \"B\"\n{\n}\n";
        stage = pythonTestApp().stages.openStage(file.string());
    }
    ~OpenStage() {
        pythonTestApp().stages.closeStage(stage);
        std::error_code error;
        std::filesystem::remove(file, error);
    }
};

bool run(const std::string& code) { return pythonTestApp().python.runString(code); }

std::string evaluated(const std::string& expression) {
    const auto value = pythonTestApp().python.evaluate(expression);
    return value ? *value : "?";
}

QAction* findAction(const QList<QAction*>& actions, const QString& text) {
    for (QAction* action : actions) {
        if (QString(action->text()).remove(QLatin1Char('&')) == text) return action;
    }
    return nullptr;
}

QMenu* findMenu(const QList<QAction*>& actions, const QString& text) {
    QAction* action = findAction(actions, text);
    return action ? action->menu() : nullptr;
}

void flushDeletes() { QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); }
}  // namespace

USDCC_TEST(plugin_menu_action_is_one_undo_step) {
    TestSettings settings;
    auto& app = pythonTestApp();
    OpenStage open("menu");
    MainWindow window;
    for (const char* name : {"&File", "&Create", "&Physics", "&Help", "&Debug"}) {
        window.mainMenuBar()->addMenu(QString::fromLatin1(name));
    }
    const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window});

    CHECK(run(R"(
import usdcc.app, usdcc.usd
def two_edits():
    stage = usdcc.usd.current_stage()
    stage.DefinePrim("/FromMenu1", "Xform")
    stage.DefinePrim("/FromMenu2", "Xform")
usdcc.app.add_menu_action("Tools/Nested/Two Edits", two_edits, shortcut="Ctrl+Shift+F9", tip="Makes two prims")
usdcc.app.add_menu_action("&File/Plugin Save", lambda: None)
def fails():
    usdcc.usd.current_stage().DefinePrim("/BeforeFailing", "Xform")
    raise RuntimeError("the action failed")
usdcc.app.add_menu_action("Tools/Fails", fails)
usdcc.app.add_menu_action("Later/Entry", lambda: None)
)"),
          "the actions are added");

    const QList<QAction*> bar = window.mainMenuBar()->actions();
    QMenu* tools = findMenu(bar, "Tools");
    CHECK(tools, "a new menu is made");
    CHECK(bar.indexOf(tools->menuAction()) == bar.indexOf(findAction(bar, "Create")) + 1, "just after Create");
    QMenu* later = findMenu(bar, "Later");
    CHECK(later && bar.indexOf(later->menuAction()) == bar.indexOf(tools->menuAction()) + 1,
          "a later one after it, before Physics");
    CHECK(findAction(findMenu(bar, "File")->actions(), "Plugin Save"), "an existing menu is added to, ignoring its mnemonic");
    QMenu* nested = findMenu(tools->actions(), "Nested");
    QAction* twoEdits = nested ? findAction(nested->actions(), "Two Edits") : nullptr;
    CHECK(twoEdits, "with a submenu");
    CHECK(twoEdits->shortcut().toString() == "Ctrl+Shift+F9", "and its shortcut");

    QUndoStack* stack = app.undo.stack(open.stage);
    const int before = stack->count();
    twoEdits->trigger();
    const PXR_NS::UsdStageRefPtr usd = open.stage->usdStage();
    CHECK(usd->GetPrimAtPath(PXR_NS::SdfPath("/FromMenu2")), "it ran");
    CHECK(stack->count() == before + 1, "as one undo step: %d", stack->count() - before);
    CHECK(stack->undoText() == "Two Edits", "named after the action");
    stack->undo();
    CHECK(!usd->GetPrimAtPath(PXR_NS::SdfPath("/FromMenu1")) && !usd->GetPrimAtPath(PXR_NS::SdfPath("/FromMenu2")), "undone together");

    auto sink = std::make_shared<Collect>();
    usdcc::core::LogHub::instance().addSink(sink, false);
    findAction(tools->actions(), "Fails")->trigger();
    usdcc::core::LogHub::instance().removeSink(sink.get());
    CHECK(sink->count("the action failed") == 1, "a failing action is logged");
    CHECK(stack->undoText() == "Fails (failed)", "and its step is marked: %s", qPrintable(stack->undoText()));
    stack->undo();

    CHECK(run("usdcc_replaced = []\nimport usdcc.app\nusdcc.app.add_menu_action('Tools/Fails', lambda: usdcc_replaced.append(1))\n"), "adding again");
    CHECK(tools->actions().size() == 2, "replaces rather than adds");
    CHECK(evaluated("__import__('usdcc.app').app.remove_menu_action('Tools/Fails')") == "True", "removing");
    flushDeletes();
    CHECK(tools->actions().size() == 1, "removes it");
    CHECK(!run("import usdcc.app\nusdcc.app.add_menu_action('NoMenu', print)\n"), "a path with no menu raises");
}

USDCC_TEST(plugin_prim_menu_entries) {
    auto& app = pythonTestApp();
    OpenStage open("prim_menu");
    {
        const AppContextScope scope({&app.stages, &app.undo, &app.tools});
        CHECK(run(R"(
import usdcc.app
def mark(stage, paths, clicked):
    for path in paths:
        stage.GetPrimAtPath(path).SetCustomDataByKey("marked", str(clicked))
usdcc.app.add_prim_menu_action("Marks/Mark", mark)
usdcc.app.add_prim_menu_action("Only On A", mark, applies=lambda stage, paths, clicked: clicked.name == "A")
def broken_applies(stage, paths, clicked):
    raise RuntimeError("applies failed")
usdcc.app.add_prim_menu_action("Never", mark, applies=broken_applies)
)"),
              "entries are added");

        usdcc::usd::PrimMenuContext context;
        context.undo = &app.undo;
        context.stage = open.stage;
        context.paths = {PXR_NS::SdfPath("/A"), PXR_NS::SdfPath("/B")};
        context.clicked = PXR_NS::SdfPath("/A");

        QMenu menu;
        usdcc::usd::populatePrimMenu(&menu, context);
        QMenu* marks = findMenu(menu.actions(), "Marks");
        QAction* mark = marks ? findAction(marks->actions(), "Mark") : nullptr;
        CHECK(mark, "at the end of the menu, in a submenu");
        CHECK(findAction(menu.actions(), "Only On A"), "applies() true shows it");
        CHECK(!findAction(menu.actions(), "Never"), "a failing applies() hides it");

        QUndoStack* stack = app.undo.stack(open.stage);
        const int before = stack->count();
        mark->trigger();
        const PXR_NS::UsdStageRefPtr usd = open.stage->usdStage();
        CHECK(usd->GetPrimAtPath(PXR_NS::SdfPath("/B")).GetCustomDataByKey(PXR_NS::TfToken("marked")).Get<std::string>() == "/A",
              "it gets the selection and the clicked prim");
        CHECK(stack->count() == before + 1 && stack->undoText() == "Mark", "as one undo step");
        stack->undo();

        context.clicked = PXR_NS::SdfPath("/B");
        QMenu other;
        usdcc::usd::populatePrimMenu(&other, context);
        CHECK(!findAction(other.actions(), "Only On A"), "applies() false leaves it out");
    }
    CHECK(usdcc::usd::PrimMenuEntries::instance().entries().empty(), "entries end with the app context, while Python is there");
}

// usdcc.app's wrappers make what a plugin's callback returns a bool before C++ sees it. A callback
// that reaches C++ another way (the native module, used directly) and returns something else
// doesn't raise: pybind11's conversion fails, with py::cast_error, which is not a Python
// exception. It's logged and the entry left out, rather than thrown into Qt's event loop.
USDCC_TEST(plugin_callback_returning_the_wrong_type_is_logged) {
    auto& app = pythonTestApp();
    OpenStage open("wrong_type");
    auto sink = std::make_shared<Collect>();
    usdcc::core::LogHub::instance().addSink(sink, false);
    {
        const AppContextScope scope({&app.stages, &app.undo, &app.tools});
        CHECK(run(R"(
import _usdcc_app
_usdcc_app.add_prim_menu_action("wrong.str", "Wrong Str", print, lambda *plain: "yes")
_usdcc_app.add_prim_menu_action("wrong.list", "Wrong List", print, lambda *plain: [1])
_usdcc_app.add_prim_menu_action("right", "Right", print, lambda *plain: True)
)"),
              "entries are added");

        usdcc::usd::PrimMenuContext context;
        context.undo = &app.undo;
        context.stage = open.stage;
        context.paths = {PXR_NS::SdfPath("/A")};
        context.clicked = PXR_NS::SdfPath("/A");

        QMenu menu;
        usdcc::usd::populatePrimMenu(&menu, context);
        CHECK(!findAction(menu.actions(), "Wrong Str"), "a str where a bool is needed leaves the entry out");
        CHECK(!findAction(menu.actions(), "Wrong List"), "and so does a list");
        CHECK(findAction(menu.actions(), "Right"), "the one after them is still asked");
    }
    usdcc::core::LogHub::instance().removeSink(sink.get());
    CHECK(sink->count("returned something unusable") == 2, "each is logged (%d)", sink->count("returned something unusable"));
}

USDCC_TEST(plugin_viewport_menu_entries) {
    auto& app = pythonTestApp();
    OpenStage open("viewport_menu");
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto viewportUndo = std::make_shared<usdcc::usd::UndoManager>();
    {
        const AppContextScope scope({&app.stages, &app.undo, &app.tools});
        usdcc::usd::ViewportViewPanel viewport(&app.stages, open.stage, toolSet, viewportUndo);
        CHECK(run(R"(
import usdcc.app
import sys
usdcc_viewport_menu = sys.usdcc_viewport_menu = {"ran": [], "live": False}
def toggle(viewport):
    usdcc_viewport_menu["ran"].append(viewport.id)
    usdcc_viewport_menu["live"] = not usdcc_viewport_menu["live"]
usdcc.app.add_viewport_menu_action("Share/Broadcast", toggle, checked=lambda viewport: usdcc_viewport_menu["live"])
usdcc.app.add_viewport_menu_action("Never", toggle, applies=lambda viewport: False)
usdcc.app.add_viewport_menu_action("Share/Copy Link", toggle, enabled=lambda viewport: usdcc_viewport_menu["live"])
)"),
              "entries are added");

        QMenu menu;
        usdcc::usd::ViewportMenuEntries::instance().populate(&menu, &viewport);
        QMenu* share = findMenu(menu.actions(), "Share");
        QAction* broadcast = share ? findAction(share->actions(), "Broadcast") : nullptr;
        CHECK(broadcast && broadcast->isCheckable() && !broadcast->isChecked(), "in a submenu, checkable and unchecked");
        CHECK(!findAction(menu.actions(), "Never"), "applies() false leaves it out");
        QAction* copy = share ? findAction(share->actions(), "Copy Link") : nullptr;
        CHECK(copy && !copy->isEnabled(), "enabled() false greys it out");
        if (broadcast) broadcast->trigger();
        const std::string ran = "[" + std::to_string(viewport.id()) + "]";
        CHECK(evaluated("str(__import__('sys').usdcc_viewport_menu['ran'])") == ran, "it gets the viewport: %s, not %s",
              evaluated("str(__import__('sys').usdcc_viewport_menu['ran'])").c_str(), ran.c_str());

        QMenu again;
        usdcc::usd::ViewportMenuEntries::instance().populate(&again, &viewport);
        QMenu* shareAgain = findMenu(again.actions(), "Share");
        QAction* checked = shareAgain ? findAction(shareAgain->actions(), "Broadcast") : nullptr;
        CHECK(checked && checked->isChecked(), "checked() says it's on now");
        QAction* copyNow = shareAgain ? findAction(shareAgain->actions(), "Copy Link") : nullptr;
        CHECK(copyNow && copyNow->isEnabled(), "enabled() true enables it");
    }
    CHECK(usdcc::usd::ViewportMenuEntries::instance().entries().empty(), "entries end with the app context, while Python is there");
}

USDCC_TEST(plugin_events) {
    auto& app = pythonTestApp();
    const AppContextScope scope({&app.stages, &app.undo, &app.tools});
    CHECK(run(R"(
import builtins, usdcc.app
builtins.usdcc_test_events = []
seen = builtins.usdcc_test_events
builtins.usdcc_test_connections = [
    usdcc.app.connect("selection_changed", lambda stage, paths: seen.append(("selection", [str(p) for p in paths]))),
    usdcc.app.connect("stage_opened", lambda stage: seen.append(("opened", stage.GetDefaultPrim().IsValid() or stage is not None))),
    usdcc.app.connect("stage_closed", lambda identifier: seen.append(("closed", identifier.endswith(".usda")))),
    usdcc.app.connect("current_stage_changed", lambda stage: seen.append(("current", stage is not None))),
]
def fails(stage, paths):
    raise RuntimeError("the event callback failed")
builtins.usdcc_test_failing = usdcc.app.connect("selection_changed", fails)
)"),
          "connections are made");
    CHECK(!run("import usdcc.app\nusdcc.app.connect('nothing_like_this', print)\n"), "an unknown event raises");

    auto sink = std::make_shared<Collect>();
    usdcc::core::LogHub::instance().addSink(sink, false);
    {
        OpenStage open("events");
        CHECK(evaluated("('opened', True) in __import__('builtins').usdcc_test_events") == "True", "stage_opened");
        app.stages.setSelectedPaths(open.stage, {PXR_NS::SdfPath("/A")});
        CHECK(evaluated("('selection', ['/A']) in __import__('builtins').usdcc_test_events") == "True", "selection_changed gets Sdf.Paths");
    }
    usdcc::core::LogHub::instance().removeSink(sink.get());
    CHECK(sink->count("the event callback failed") >= 1, "a failing callback is logged");
    CHECK(evaluated("('closed', True) in __import__('builtins').usdcc_test_events") == "True", "stage_closed gets the identifier");

    CHECK(run("import builtins\nfor c in builtins.usdcc_test_connections: c.disconnect()\nbuiltins.usdcc_test_failing.disconnect()\nbuiltins.usdcc_test_events.clear()\n"), "disconnecting");
    OpenStage again("events2");
    CHECK(evaluated("len(__import__('builtins').usdcc_test_events)") == "0", "ends the calls");
}

USDCC_TEST(plugin_python_tool) {
    auto& app = pythonTestApp();
    OpenStage open("tool");
    MainWindow window;
    auto tools = std::make_shared<usdcc::tools::ToolSet>();
    new usdcc::usd::ViewportToolBars(&window, tools, &app.stages);
    const AppContextScope scope({&app.stages, &app.undo, tools.get(), &window});

    CHECK(run(R"(
import builtins, usdcc.tools
from pxr import Gf
class Lift(usdcc.tools.Tool):
    def __init__(self):
        self.height = 2.0
        self.smooth = True
        self.mode = "up"
        self.tint = (1.0, 0.5, 0.0)
        self.pressed = None
    def options(self):
        return [usdcc.tools.number("height", "Height", self.height, 0, 10, 0.5, 1, " m"),
                usdcc.tools.toggle("smooth", "Smooth", self.smooth),
                usdcc.tools.choice("mode", "Mode", self.mode, [("up", "Up"), ("down", "Down")]),
                usdcc.tools.color("tint", "Tint", self.tint)]
    def set_option(self, id, value):
        setattr(self, id, value)
    def build_gizmo(self, ctx):
        gizmo = usdcc.tools.Gizmo()
        gizmo.add_line((0, 0, 0), Gf.Vec3d(0, self.height, 0), (1, 0, 0))
        gizmo.add_triangle((0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 1, 0, 0.5))
        return gizmo
    def mouse_press(self, ctx, ndc, ray):
        builtins.usdcc_test_press = (str(ctx.selection[0]), ctx.stage.GetPrimAtPath(ctx.selection[0]).IsValid(), ndc[0],
                                     ray.GetPoint(0.0)[2], ray.direction[2], ctx.camera_position[1], ctx.target_op,
                                     str(ctx.pick(ndc)), ctx.view_matrix[3][3])
        return usdcc.tools.ToolResult(starts_edit=True)
    def mouse_move(self, ctx, ndc, ray):
        ctx.stage.GetPrimAtPath(ctx.selection[0]).SetCustomDataByKey("lift", ndc[1])
        return usdcc.tools.ToolResult(new_selection=["/B"])
class Broken(usdcc.tools.Tool):
    def build_gizmo(self, ctx):
        raise RuntimeError("the gizmo failed")
class WrongResult(usdcc.tools.Tool):
    def mouse_press(self, ctx, ndc, ray):
        return 42
usdcc.tools.register_tool("test.lift", "Lift", Lift)
usdcc.tools.register_tool("test.broken", "Broken", Broken)
usdcc.tools.register_tool("test.wrong", "Wrong", WrongResult)
)"),
          "the tools are registered");

    CHECK(evaluated("__import__('usdcc.tools').tools.tool_names()") ==
              "['select', 'move', 'rotate', 'scale', 'test.lift', 'test.broken', 'test.wrong']",
          "the built-ins first, then these");
    auto* rail = window.findChild<usdcc::usd::ToolRail*>();
    CHECK(rail && findAction(rail->actions(), "Lift"), "the rail has a button for it");
    CHECK(rail->actions().size() == 7, "one button each: %d", int(rail->actions().size()));
    findAction(rail->actions(), "Lift")->trigger();
    CHECK(tools->activeId() == "test.lift", "clicking it activates it");
    CHECK(run("import usdcc.tools\nusdcc.tools.set_active_tool('select')\nusdcc.tools.set_active_tool('test.lift')\n"), "from Python as well");
    CHECK(findAction(rail->actions(), "Lift")->isChecked(), "and the rail follows");

    usdcc::tools::Tool& tool = tools->activeTool();
    CHECK(tool.name() == "Lift", "named by its label");
    auto options = tool.options();
    CHECK(options.size() == 4 && options[0].type == usdcc::tools::ToolOption::Type::Number && options[0].suffix == " m" &&
              options[1].type == usdcc::tools::ToolOption::Type::Toggle &&
              options[2].type == usdcc::tools::ToolOption::Type::Choice && options[2].choices.size() == 2 &&
              options[3].type == usdcc::tools::ToolOption::Type::Color,
          "its options reach the options bar");
    tools->setActiveOption("height", 5.0);
    tools->setActiveOption("smooth", false);
    tools->setActiveOption("mode", std::string("down"));
    tools->setActiveOption("tint", std::array<double, 3>{0.0, 0.25, 1.0});
    options = tool.options();
    CHECK(std::get<double>(options[0].value) == 5.0 && !std::get<bool>(options[1].value) && std::get<std::string>(options[2].value) == "down" &&
              (std::get<std::array<double, 3>>(options[3].value) == std::array<double, 3>{0.0, 0.25, 1.0}),
          "and come back set");

    usdcc::tools::ToolContext ctx;
    ctx.stage = open.stage->usdStage();
    ctx.selection = {PXR_NS::SdfPath("/A")};
    ctx.viewMatrix.SetIdentity();
    ctx.projMatrix.SetIdentity();
    ctx.cameraPos = PXR_NS::GfVec3d(0, 9, 0);
    ctx.targetOpName = PXR_NS::TfToken("xformOp:translate");
    ctx.pickPrim = [](const PXR_NS::GfVec2d&) { return PXR_NS::SdfPath("/Picked"); };
    const PXR_NS::GfRay ray(PXR_NS::GfVec3d(0, 0, 7), PXR_NS::GfVec3d(0, 0, -1));

    const usdcc::tools::GizmoGeometry gizmo = tool.buildGizmo(ctx);
    CHECK(gizmo.lines.size() == 1 && gizmo.lines[0].b[1] == 5.0 && gizmo.lines[0].color[3] == 1.0f, "a gizmo line, its colour filled out");
    CHECK(gizmo.triangles.size() == 1 && gizmo.triangles[0].color[3] == 0.5f, "and a triangle");

    const usdcc::tools::ToolResult press = tool.mousePress(ctx, PXR_NS::GfVec2d(0.25, 0.5), ray);
    CHECK(press.handled && press.startsEdit, "a press can start an edit");
    CHECK(evaluated("__import__('builtins').usdcc_test_press") == "('/A', True, 0.25, 7.0, -1.0, 9.0, 'xformOp:translate', '/Picked', 1.0)",
          "with the context as Usd and Gf values: %s", evaluated("__import__('builtins').usdcc_test_press").c_str());

    // As the viewport does: one undo session for the drag.
    app.undo.beginEdit(open.stage, QStringLiteral("Lift"));
    const usdcc::tools::ToolResult move = tool.mouseMove(ctx, PXR_NS::GfVec2d(0.25, 0.75), ray);
    tool.mouseMove(ctx, PXR_NS::GfVec2d(0.25, 0.8), ray);
    tool.mouseRelease();
    CHECK(app.undo.endEdit(open.stage), "the drag's edits are one step");
    CHECK(move.newSelection && move.newSelection->front() == PXR_NS::SdfPath("/B"), "a move can select");
    app.undo.stack(open.stage)->undo();
    CHECK(!ctx.stage->GetPrimAtPath(PXR_NS::SdfPath("/A")).HasCustomDataKey(PXR_NS::TfToken("lift")), "undo takes it back");

    // What a tool made in Python costs per mouse move (docs/done/PLUGINS.md §3.8).
    QElapsedTimer timer;
    timer.start();
    constexpr int kMoves = 2000;
    std::size_t drawn = 0;
    for (int i = 0; i < kMoves; ++i) drawn += tool.buildGizmo(ctx).lines.size();
    const double gizmoMs = static_cast<double>(timer.nsecsElapsed()) / 1e6 / kMoves;
    std::printf("Python tool: %.3f ms per gizmo, with a line and a triangle\n", gizmoMs);
    CHECK(drawn == kMoves, "it really was asked each time");
    CHECK(gizmoMs < 16.0, "a gizmo fits in a frame at 60 Hz: %.3f ms", gizmoMs);

    auto sink = std::make_shared<Collect>();
    usdcc::core::LogHub::instance().addSink(sink, false);
    CHECK(tools->setActive("test.broken"), "activating the failing tool");
    tools->activeTool().buildGizmo(ctx);
    tools->activeTool().buildGizmo(ctx);
    CHECK(tools->setActive("test.wrong"), "and one returning nonsense");
    const usdcc::tools::ToolResult wrong = tools->activeTool().mousePress(ctx, PXR_NS::GfVec2d(0, 0), ray);
    usdcc::core::LogHub::instance().removeSink(sink.get());
    CHECK(sink->count("the gizmo failed") == 1, "its failure is logged once, not on every frame");
    CHECK(!wrong.handled, "nonsense is handled as nothing");

    CHECK(tools->setActive("test.lift"), "back to it");
    CHECK(!run("import usdcc.tools\nusdcc.tools.register_tool('move', 'Mine', usdcc.tools.Tool)\n"), "a built-in can't be replaced");
    CHECK(!run("import usdcc.tools\nusdcc.tools.register_tool('test.x', 'X', object)\n"), "it has to be a Tool");
    CHECK(evaluated("__import__('usdcc.tools').tools.unregister_tool('test.lift')") == "True", "removing the active tool");
    flushDeletes();
    CHECK(tools->activeId() == usdcc::tools::kSelectTool, "goes back to Select");
    CHECK(!findAction(rail->actions(), "Lift"), "and takes its button");
    CHECK(!tools->removeTool(usdcc::tools::kMoveTool), "a built-in can't be removed");
}

USDCC_TEST(plugin_panels_come_back) {
    TestSettings settings;
    auto& app = pythonTestApp();
    OpenStage open("panels");

    CHECK(run(R"(
import usdcc.ui
from PySide6 import QtWidgets
class BackPanel(usdcc.ui.ViewPanel):
    def create_widget(self):
        return QtWidgets.QLabel("back")
import builtins
builtins.usdcc_test_back_panel = BackPanel
)"),
          "a panel class");
    const std::string registerIt = "import usdcc.app, builtins\nusdcc.app.register_view_panel('test.back', 'Back', builtins.usdcc_test_back_panel)\n";
    const auto findStage = [&open](const QString&) { return open.stage; };

    {   // A session with the plugin: opens a panel of its type, and quits.
        MainWindow window;
        ViewPanelRegistry registry;
        const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window, &registry});
        CHECK(run(registerIt), "registered");
        CHECK(registry.open("test.back", open.stage, window.dockManager(), &window), "and opened");
        registry.savePanels(window.dockManager());
    }
    flushDeletes();
    {   // One without it: nothing to restore, and the entry has to survive quitting.
        MainWindow window;
        ViewPanelRegistry registry;
        const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window, &registry});
        registry.restorePanels(window.dockManager(), &window, findStage);
        CHECK(window.findChildren<usdcc::ui::ViewPanel*>().isEmpty(), "with the plugin off its panel isn't made");
        registry.savePanels(window.dockManager());
    }
    flushDeletes();
    {   // The plugin back: activated before restoring, as main() does.
        MainWindow window;
        ViewPanelRegistry registry;
        const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window, &registry});
        CHECK(run(registerIt), "registered again");
        registry.restorePanels(window.dockManager(), &window, findStage);
        const auto panels = window.findChildren<usdcc::ui::ViewPanel*>();
        CHECK(panels.size() == 1, "its panel comes back: %d", int(panels.size()));
        CHECK(panels.size() == 1 && panels.front()->currentStage() == open.stage, "showing its stage");

        // Closed: it isn't saved, and isn't listed twice.
        registry.savePanels(window.dockManager());
        const auto saved = usdcc::ui::appSettings().value(QStringLiteral("ViewPanels/opened")).toList();
        CHECK(saved.size() <= 1, "one entry for it: %d", int(saved.size()));
    }
    flushDeletes();
}

USDCC_TEST(plugin_manager_panel) {
    TestSettings settings;
    auto& app = pythonTestApp();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("usdcc_plugin_panel_" + std::to_string(QCoreApplication::applicationPid()));
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const auto write = [&root](const std::filesystem::path& name, const std::string& text) {
        std::filesystem::create_directories((root / name).parent_path());
        std::ofstream(root / name, std::ios::binary) << text;
    };
    write("good/usdcc-plugin.json", R"({"id": "panel.good", "name": "Good One", "version": "2.5", "api": 1,
        "description": "It does good.", "python": {"module": "usdcc_test_panel_good"}})");
    write("good/python/usdcc_test_panel_good/__init__.py", R"(
import usdcc.app, usdcc.ui
class P(usdcc.ui.ViewPanel):
    def create_widget(self):
        from PySide6 import QtWidgets
        return QtWidgets.QLabel()
def activate(plugin):
    usdcc.app.register_view_panel("panel.good.p", "Good Panel", P)
    usdcc.app.add_menu_action("Tools/Good Action", print)
)");
    write("bad/usdcc-plugin.json", R"({"id": "panel.bad", "name": "Bad One", "version": "1", "api": 7})");
    write("off/usdcc-plugin.json", R"({"id": "panel.off", "name": "Off One", "version": "1", "api": 1,
        "python": {"module": "usdcc_test_panel_off"}})");
    write("off/python/usdcc_test_panel_off/__init__.py", "def activate(plugin):\n    pass\n");
    // USD plugins that something else registers when it can, and hasn't (the Arnold pack's).
    write("waiting/usdcc-plugin.json", R"({"id": "panel.waiting", "name": "Waiting One", "version": "1", "api": 1,
        "usd_deferred": ["plugin/own"]})");

    PluginManager::Options options;
    options.folders = {root};
    options.crashMarker = root / "marker.txt";
    PluginManager manager(options);
    manager.setEnabled("panel.off", false);  // read by scan()
    manager.scan();

    MainWindow window;
    ViewPanelRegistry registry;
    const AppContextScope scope({&app.stages, &app.undo, &app.tools, &window, &registry, &manager});
    manager.activate(app.python);

    PluginManagerSidePanel panel(manager);
    panel.resize(360, 500);
    panel.show();
    QCoreApplication::processEvents();
    auto* tree = panel.findChild<QTreeWidget*>();
    CHECK(tree && tree->topLevelItemCount() == 4, "a row each");
    if (!tree) return;
    std::map<QString, QTreeWidgetItem*> rows;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) rows[tree->topLevelItem(i)->text(0)] = tree->topLevelItem(i);
    QTreeWidgetItem* good = rows["Good One"];
    QTreeWidgetItem* bad = rows["Bad One"];
    QTreeWidgetItem* off = rows["Off One"];
    QTreeWidgetItem* waiting = rows["Waiting One"];
    CHECK(good && bad && off && waiting, "found by name");
    if (!good || !bad || !off || !waiting) return;
    CHECK(good->text(1) == "2.5" && good->text(2) == "Running", "version and state");
    CHECK(bad->text(2) == "Not loaded", "and one that didn't load");
    CHECK(off->text(2) == "Off", "and one that's off");
    CHECK(panel.findChildren<QLabel*>("pluginDetails").isEmpty(), "no info pane under the list");

    // The rows under a row, as "text" or "group: child, child".
    const auto children = [](const QTreeWidgetItem* item) {
        QStringList texts;
        for (int i = 0; i < item->childCount(); ++i) {
            const QTreeWidgetItem* child = item->child(i);
            QStringList grand;
            for (int j = 0; j < child->childCount(); ++j) grand << child->child(j)->text(0);
            texts << (grand.isEmpty() ? child->text(0) : child->text(0) + ": " + grand.join(", "));
        }
        return texts;
    };
    const QStringList added = children(good);
    CHECK((added == QStringList{"It does good.", "View panels (1): Good Panel", "Menu actions (1): Tools/Good Action"}),
          "a running one expands to its description and what it added, by kind: %s", qPrintable(added.join(" | ")));
    CHECK(good->childIndicatorPolicy() != QTreeWidgetItem::DontShowIndicator && good->childCount() > 0, "so it has an arrow");
    CHECK(good->child(1)->font(0).bold() && !good->child(1)->child(0)->font(0).bold(), "the kinds in bold");
    CHECK(!(good->child(1)->flags() & Qt::ItemIsUserCheckable) && good->child(1)->data(0, Qt::CheckStateRole).isNull(),
          "with no checkbox");
    const QStringList why = children(bad);
    CHECK(why.size() == 1 && why[0].startsWith("Problem: ") && why[0].contains("API"), "one that didn't load, to why: %s",
          qPrintable(why.join(" | ")));
    CHECK(off->childCount() == 0, "one that's off has no arrow");
    const QStringList unused = children(waiting);
    CHECK(unused == QStringList{"USD folders, not in use (1): plugin/own"},
          "deferred USD folders that nothing registered, said so: %s", qPrintable(unused.join(" | ")));
    CHECK(tree->rootIsDecorated() && tree->visualItemRect(off).x() == tree->visualItemRect(good).x(),
          "but lines up with those that do: %d, %d", tree->visualItemRect(off).x(), tree->visualItemRect(good).x());

    // A plugin opens with its groups open.
    CHECK(!good->isExpanded() && !good->child(1)->isExpanded(), "closed at first");
    good->setExpanded(true);
    CHECK(good->child(1)->isExpanded() && good->child(2)->isExpanded(), "opening a plugin opens its groups");
    // Expanded rows stay so through a refresh, and a group closed by hand stays closed.
    good->child(1)->setExpanded(false);
    panel.refresh();
    for (int i = 0; i < tree->topLevelItemCount(); ++i) rows[tree->topLevelItem(i)->text(0)] = tree->topLevelItem(i);
    good = rows["Good One"];
    bad = rows["Bad One"];
    CHECK(good->isExpanded() && good->child(2)->isExpanded() && !good->child(1)->isExpanded() && !bad->isExpanded(),
          "a refresh keeps what was expanded, and only that");

    QLabel* pending = panel.findChild<QLabel*>("propertyNote");
    CHECK(pending && pending->isHidden(), "nothing pending at first");
    good->setCheckState(0, Qt::Unchecked);
    CHECK(!manager.isEnabled("panel.good"), "unticking turns it off");
    CHECK(!pending->isHidden(), "for the next start, which it says");
    CHECK(manager.find("panel.good")->state == PluginState::Active, "this session it still runs");
    good->setCheckState(0, Qt::Checked);
    CHECK(manager.isEnabled("panel.good") && pending->isHidden(), "ticking it again cancels that");

    std::filesystem::remove_all(root, error);
}

USDCC_TEST(plugin_manager_panel_shows_types) {
    TestSettings settings;
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("usdcc_plugin_types_" + std::to_string(QCoreApplication::applicationPid()));
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const auto manifest = [&root](const std::string& id, const std::string& parts) {
        std::filesystem::create_directories(root / id);
        std::ofstream(root / id / "usdcc-plugin.json", std::ios::binary)
            << R"({"id": ")" << id << R"(", "name": ")" << id << R"(", "version": "1", "api": 1)" << parts << "}";
    };
    const std::string python = R"(, "python": {"module": "usdcc_test_types_mod"})";
    const std::string native = R"(, "native": {"library": "x"})";
    const std::string usd = R"(, "usd": ["usd"])";
    manifest("t.python", python);
    manifest("t.cpp", native);
    manifest("t.usd", usd);
    manifest("t.all", native + python + usd);
    manifest("t.mixed", python + usd);
    manifest("t.deferred", R"(, "usd_deferred": ["own"])");
    manifest("t.nothing", "");

    PluginManager::Options options;
    options.folders = {root};
    PluginManager manager(options);
    manager.scan();

    using usdcc::scripting::pluginTypes;
    const auto typesOf = [&manager](const std::string& id) { return pluginTypes(manager.find(id)->manifest); };
    using Types = std::vector<std::string>;
    CHECK(typesOf("t.python") == Types{"Python"}, "Python");
    CHECK(typesOf("t.cpp") == Types{"C++"}, "C++, whether or not it could load");
    CHECK(typesOf("t.usd") == Types{"USD"}, "USD with no code");
    CHECK(typesOf("t.deferred") == Types{"USD"}, "and with USD folders the scan leaves to something else");
    CHECK((typesOf("t.all") == Types{"C++", "Python", "USD"}), "all, in a fixed order");
    CHECK(typesOf("t.nothing").empty(), "nothing");

    PluginManagerSidePanel panel(manager);
    auto* tree = panel.findChild<QTreeWidget*>();
    CHECK(tree && tree->topLevelItemCount() == 7, "a row each");
    if (!tree) return;
    std::map<QString, QTreeWidgetItem*> rows;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) rows[tree->topLevelItem(i)->text(0)] = tree->topLevelItem(i);

    const auto image = [&tree](QTreeWidgetItem* item) { return item->icon(0).pixmap(tree->iconSize()).toImage(); };
    CHECK(!rows["t.python"]->icon(0).isNull() && !rows["t.cpp"]->icon(0).isNull() && !rows["t.all"]->icon(0).isNull(), "each has an icon");
    CHECK(image(rows["t.python"]) != image(rows["t.cpp"]) && image(rows["t.python"]) != image(rows["t.usd"]) &&
              image(rows["t.cpp"]) != image(rows["t.usd"]),
          "telling them apart");
    CHECK(image(rows["t.all"]) != image(rows["t.cpp"]) && image(rows["t.mixed"]) != image(rows["t.python"]), "and a mix from either part");
    CHECK(image(rows["t.deferred"]) == image(rows["t.usd"]), "deferred USD folders have the USD chip too");
    CHECK(image(rows["t.python"]).size() == image(rows["t.all"]).size(), "the same width, so the names line up");
    CHECK(image(rows["t.nothing"]).size() == image(rows["t.all"]).size(), "even with nothing to show");
    CHECK(tree->iconSize().width() > tree->iconSize().height(), "wide enough for several");

    const QString mixed = rows["t.mixed"]->toolTip(0);
    CHECK(mixed.contains("Type: Python + USD") && mixed.contains("t.mixed"), "the tooltip spells it out: %s", qPrintable(mixed));
    CHECK(!rows["t.nothing"]->toolTip(0).contains("Type:") && rows["t.nothing"]->toolTip(0).startsWith("t.nothing"),
          "no type line with nothing to say");

    std::filesystem::remove_all(root, error);
}

#ifdef USDCC_EXAMPLE_PLUGINS
USDCC_TEST(plugin_example) {
    TestSettings settings;
    auto& app = pythonTestApp();
    OpenStage open("example");
    // The V-Ray plugin is among them: no plugininfo run for its shader nodes.
    run("import os\nos.environ['USDCC_VRAY_SHADER_NODES'] = '0'");
    PluginManager::Options options;
    options.folders = {usdcc::core::utf8Path(USDCC_EXAMPLE_PLUGINS)};
    PluginManager manager(options);
    manager.scan();

    MainWindow window;
    ViewPanelRegistry registry;
    auto tools = std::make_shared<usdcc::tools::ToolSet>();
    new usdcc::usd::ViewportToolBars(&window, tools, &app.stages);
    const AppContextScope scope({&app.stages, &app.undo, tools.get(), &window, &registry, &manager});
    manager.activate(app.python);

    const std::string id = "org.usdcc.measure-example";
    const auto* plugin = manager.find(id);
    CHECK(plugin && plugin->state == PluginState::Active, "it loads: %s", plugin ? plugin->reason.c_str() : "not found");
    CHECK(plugin->contributions.size() == 4, "the Plugin Manager is told of four things: %d", int(plugin->contributions.size()));

    // Its panel, opened as the Stages menu does.
    CHECK(registry.find(QString::fromStdString(id + ".notes")), "its panel type");
    usdcc::ui::ViewPanel* panel = registry.open(QString::fromStdString(id + ".notes"), open.stage, window.dockManager(), &window);
    CHECK(panel, "opens");

    // Its menu action, which edits as one undo step and shows in the panel.
    app.stages.setCurrentStage(open.stage);
    app.stages.setSelectedPaths(open.stage, {PXR_NS::SdfPath("/A")});
    QMenu* menu = findMenu(window.mainMenuBar()->actions(), "Tools");
    QAction* add = menu ? findAction(menu->actions(), "Add Note to Selection") : nullptr;
    CHECK(add, "its menu action");
    QUndoStack* stack = app.undo.stack(open.stage);
    const int before = stack->count();
    add->trigger();
    const PXR_NS::UsdPrim prim = open.stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath("/A"));
    CHECK(prim.HasCustomDataKey(PXR_NS::TfToken("usdccNote")), "adds a note");
    CHECK(stack->count() == before + 1, "as one undo step");

    // Its prim menu entry, only where there's a note.
    usdcc::usd::PrimMenuContext context;
    context.undo = &app.undo;
    context.stage = open.stage;
    context.paths = {PXR_NS::SdfPath("/A")};
    context.clicked = PXR_NS::SdfPath("/A");
    QMenu primMenu;
    usdcc::usd::populatePrimMenu(&primMenu, context);
    QAction* clear = findAction(primMenu.actions(), "Clear Note");
    CHECK(clear, "its prim menu entry");
    clear->trigger();
    CHECK(!prim.HasCustomDataKey(PXR_NS::TfToken("usdccNote")), "clears it");

    // Its tool: a drag along the ground draws a line, and edits nothing.
    CHECK(tools->setActive(id + ".measure"), "its tool");
    usdcc::tools::Tool& tool = tools->activeTool();
    usdcc::tools::ToolContext ctx;
    ctx.stage = open.stage->usdStage();
    const PXR_NS::GfVec3d down(0, -1, 0);
    CHECK(tool.mousePress(ctx, PXR_NS::GfVec2d(0, 0), PXR_NS::GfRay(PXR_NS::GfVec3d(0, 5, 0), down)).handled, "starts on the ground");
    tool.mouseMove(ctx, PXR_NS::GfVec2d(0, 0), PXR_NS::GfRay(PXR_NS::GfVec3d(3, 5, 4), down));
    const auto gizmo = tool.buildGizmo(ctx);
    CHECK(gizmo.lines.size() == 1 && (gizmo.lines[0].b - gizmo.lines[0].a).GetLength() == 5.0, "a 3-4-5 line");
    tool.mouseRelease();
    CHECK(tool.buildGizmo(ctx).lines.empty(), "gone at the end of the drag");
    tools->setActive(usdcc::tools::kSelectTool);

    // The primvar histogram example (docs/done/PRIMVAR_VIEWER.md §15): its view in the Primvars
    // panel.
    {
        const std::string histogram = "org.usdcc.primvar-histogram-example";
        const auto* example = manager.find(histogram);
        CHECK(example && example->state == PluginState::Active, "the histogram example loads: %s", example ? example->reason.c_str() : "not found");
        CHECK(usdcc::usd::PrimvarViews::instance().find(QString::fromStdString(histogram + ".histogram")), "its view");
        const StageRefPtr primvars = app.stages.openStage(std::string(USDCC_TEST_DATA_DIR) + "/broken_primvars.usda");
        usdcc::usd::PrimvarsViewPanel primvarPanel(&app.stages, primvars, nullptr);
        app.stages.setSelectedPaths(primvars, {PXR_NS::SdfPath("/World/Good")});
        const auto tabs = [&primvarPanel]() {
            QStringList names;
            for (int i = 0; i < primvarPanel.tabs()->count(); ++i) names << primvarPanel.tabs()->tabText(i);
            return names;
        };
        primvars->setPrimvarFocus("dirt");
        QCoreApplication::processEvents();
        CHECK(tabs().contains("Histogram"), "a tab where there are numbers: %s", qPrintable(tabs().join(',')));
        auto* summary = primvarPanel.findChild<QLabel*>(QStringLiteral("histogramSummary"));
        CHECK(summary && summary->text() == "6 values from 0 to 5", "counted: %s", summary ? qPrintable(summary->text()) : "");
        primvars->setPrimvarFocus("st");
        QCoreApplication::processEvents();
        CHECK(summary && summary->text() == "8 values from 0 to 1", "a UV set, its first component: %s", summary ? qPrintable(summary->text()) : "");
        primvars->setPrimvarFocus("names");
        QCoreApplication::processEvents();
        CHECK(!tabs().contains("Histogram"), "none for strings");
        app.stages.closeStage(primvars);
    }

    // The primvar spikes example (docs/done/PRIMVAR_VISUALIZERS.md §9): a visualizer from Python,
    // built on the main thread.
    {
        const std::string spikes = "org.usdcc.primvar-spikes-example";
        const auto* example = manager.find(spikes);
        CHECK(example && example->state == PluginState::Active, "the spikes example loads: %s", example ? example->reason.c_str() : "not found");
        const usdcc::usd::PrimvarVisualizer* visualizer = usdcc::usd::PrimvarVisualizers::instance().find(spikes + ".spikes");
        CHECK(visualizer && visualizer->buildOnMainThread && !visualizer->build && visualizer->label == "Values as Spikes", "its visualizer");
        const StageRefPtr primvars = app.stages.openStage(std::string(USDCC_TEST_DATA_DIR) + "/broken_primvars.usda");
        const PXR_NS::UsdPrim good = primvars->usdStage()->GetPrimAtPath(PXR_NS::SdfPath("/World/Good"));
        const std::vector<usdcc::usd::VisualizerSubject> subjects = usdcc::usd::visualizerSubjects(good);
        const auto subjectNamed = [&subjects](const std::string& name) {
            const auto it = std::find_if(subjects.begin(), subjects.end(), [&name](const usdcc::usd::VisualizerSubject& s) { return s.name == name; });
            return it == subjects.end() ? nullptr : &*it;
        };
        const usdcc::usd::VisualizerSubject* dirt = subjectNamed("dirt");
        const auto offered = [&good](const usdcc::usd::VisualizerSubject* subject) {
            std::vector<std::string> ids;
            if (subject) {
                for (const auto* each : usdcc::usd::PrimvarVisualizers::instance().matching(good, *subject)) ids.push_back(each->id);
            }
            return ids;
        };
        CHECK(offered(dirt) == std::vector<std::string>{spikes + ".spikes"}, "offered for a float vertex primvar of a mesh");
        CHECK(offered(subjectNamed("id")).empty(), "not for an int");
        usdcc::usd::VisualizerInput input;
        usdcc::usd::VisualizerOutput output;
        if (visualizer && dirt && usdcc::usd::readVisualizerInput(good, *dirt, PXR_NS::UsdTimeCode::Default(), input)) {
            input.options.length = 1.0;
            visualizer->buildOnMainThread(good, PXR_NS::UsdTimeCode::Default(), input, output);
        }
        CHECK(output.problem.empty() && output.lines.size() == 5 && output.elements == 6, "a spike a point but the one at 0: %zu, %s",
              output.lines.size(), output.problem.c_str());
        CHECK(output.lines.size() == 5 && output.lines[4].a == PXR_NS::GfVec3d(2, 1, 0) && output.lines[4].b == PXR_NS::GfVec3d(2, 1, 1),
              "the largest as long as the length, along the normal");
        app.stages.closeStage(primvars);
    }

    // The versioned files example (docs/done/ASSET_PATH_ACTIONS.md §5): commands on an asset path.
    const std::string versioned = "org.usdcc.versioned-files-example";
    {
        const auto* example = manager.find(versioned);
        CHECK(example && example->state == PluginState::Active, "the versioned files example loads: %s",
              example ? example->reason.c_str() : "not found");
        QTemporaryDir folder;
        for (const char* name : {"chair_v003.usda", "chair_v004.usda"}) {
            std::ofstream(folder.filePath(name).toStdString()) << "#usda 1.0\n";
        }
        std::ofstream(folder.filePath("root.usda").toStdString())
            << "#usda 1.0\ndef Xform \"T\" {\n    asset a = @./chair_v003.usda@\n}\n";
        const StageRefPtr shot = app.stages.openStage(folder.filePath("root.usda").toStdString());
        const PXR_NS::UsdAttribute attribute = shot->usdStage()->GetAttributeAtPath(PXR_NS::SdfPath("/T.a"));
        usdcc::usd::AssetPathContext pathContext = usdcc::usd::attributePathContext(attribute);
        usdcc::usd::bindAssetPathUndo(pathContext, app.undo, shot);
        QMenu pathMenu;
        usdcc::usd::addAssetPathActions(&pathMenu, pathContext);
        QAction* latest = pathMenu.findChild<QAction*>(QString::fromStdString(versioned + ".latest"));
        QAction* previous = pathMenu.findChild<QAction*>(QString::fromStdString(versioned + ".previous"));
        CHECK(latest && latest->isEnabled() && latest->text() == "Use Latest Version", "Use Latest Version, in Versions");
        CHECK(previous && !previous->isEnabled() && previous->toolTip() == "No earlier version",
              "Use Previous Version greyed, with why: %s", previous ? qPrintable(previous->toolTip()) : "");
        QUndoStack* history = app.undo.stack(shot);
        const int steps = history->count();
        if (latest) latest->trigger();
        PXR_NS::SdfAssetPath value;
        attribute.Get(&value);
        CHECK(value.GetAssetPath() == "./chair_v004.usda", "the path rewritten, still relative: %s",
              value.GetAssetPath().c_str());
        CHECK(history->count() == steps + 1 && history->undoText() == "Use Latest Version", "one undo step");
        history->undo();
        attribute.Get(&value);
        CHECK(value.GetAssetPath() == "./chair_v003.usda", "undone");
        app.stages.closeStage(shot);
    }

    manager.deactivate(app.python);
    CHECK(!usdcc::usd::AssetPathActions::instance().find(versioned + ".latest"), "its commands go with it");
}
#endif

// A view of primvars made in Python (docs/done/PRIMVAR_VIEWER.md §9.2). plugin_example checks the
// histogram example, as it activates every example plugin.
USDCC_TEST(plugin_primvar_views) {
    TestSettings settings;
    auto& app = pythonTestApp();
    const StageRefPtr stage = app.stages.openStage(std::string(USDCC_TEST_DATA_DIR) + "/broken_primvars.usda");
    CHECK(stage, "the stage opens");
    if (!stage) return;
    MainWindow window;
    ViewPanelRegistry registry;
    auto tools = std::make_shared<usdcc::tools::ToolSet>();
    const AppContextScope scope({&app.stages, &app.undo, tools.get(), &window, &registry, nullptr});
    usdcc::usd::PrimvarsViewPanel panel(&app.stages, stage, nullptr);
    app.stages.setSelectedPaths(stage, {PXR_NS::SdfPath("/World/Good")});
    stage->setPrimvarFocus("dirt");

    CHECK(run(R"(
from PySide6 import QtWidgets
import builtins, usdcc.primvars, usdcc.ui

seen = builtins.primvar_view_seen = []  # for evaluated(), which has a namespace of its own

class Names(usdcc.ui.PrimvarView):
    def create_widget(self):
        self.label = QtWidgets.QLabel()
        self.label.setObjectName("namesLabel")
        return self.label

    def context_changed(self, context, focus_only):
        primvar = context.focused()
        seen.append((context.primvar, focus_only, len(context.prims), context.selected))
        self.label.setText("%s %s %s" % (context.primvar, primvar.interpolation if primvar else "-", context.focused_prim()))

    def save_state(self):
        return {"shown": self.label.text()}

usdcc.primvars.register_view("test.names", "Names", Names, applies=lambda context: context.primvar != "id")
)"),
          "register_view()");
    QCoreApplication::processEvents();
    const auto tabs = [&panel]() {
        QStringList names;
        for (int i = 0; i < panel.tabs()->count(); ++i) names << panel.tabs()->tabText(i);
        return names;
    };
    CHECK(tabs().mid(0, 2) == (QStringList{"Info", "Values"}) && tabs().contains("Names"), "its tab: %s", qPrintable(tabs().join(',')));
    auto* label = panel.findChild<QLabel*>(QStringLiteral("namesLabel"));
    CHECK(label && label->text() == "dirt vertex /World/Good", "told the context: %s", label ? qPrintable(label->text()) : "");
    stage->setPrimvarFocus("st");
    QCoreApplication::processEvents();
    CHECK(label && label->text() == "st faceVarying /World/Good", "and the focus: %s", label ? qPrintable(label->text()) : "");
    CHECK(evaluated("primvar_view_seen[-1]") == "('st', False, 1, 1)", "a ViewContext: %s", evaluated("primvar_view_seen[-1]").c_str());
    usdcc::usd::PrimvarView* view = panel.view("test.names");
    CHECK(view && view->saveState().value("python").toObject().value("shown").toString() == "st faceVarying /World/Good",
          "its state goes with sessions");
    stage->setPrimvarFocus("id");
    QCoreApplication::processEvents();
    CHECK(!tabs().contains("Names"), "applies() leaves it out");
    CHECK(!run("import usdcc.primvars, usdcc.ui\nusdcc.primvars.register_view('values', 'Mine', usdcc.ui.PrimvarView)"),
          "a built-in one can't be replaced");
    CHECK(evaluated("__import__('usdcc.primvars').primvars.unregister_view('test.names')") == "True" && !usdcc::usd::PrimvarViews::instance().find("test.names"),
          "unregister_view()");

    app.stages.closeStage(stage);
}

#ifdef USDCC_NODE_EXE
// usdcc_node has no main window (docs/in-progress/RENDER_NODE.md §3.3): a plugin that makes a
// panel fails with a Python error, one that makes a plain widget runs, and neither ends the
// process. With OpenGL and without, and for a command that renders nothing.
USDCC_TEST(plugin_panel_under_the_node) {
    TestSettings settings;  // a test profile's folders are Qt's test ones, for the clean-up below
    QTemporaryDir dir;
    const auto write = [&dir](const QString& name, const QByteArray& text) {
        const QString path = dir.filePath(name);
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(), "wrote %s", qPrintable(name));
    };
    write(QStringLiteral("plugins/panel/usdcc-plugin.json"),
          R"({"id": "test.node_panel", "name": "Node Panel", "version": "1.0", "api": 1, "python": {"module": "usdcc_test_node_panel"}})");
    write(QStringLiteral("plugins/panel/python/usdcc_test_node_panel.py"), R"(from PySide6 import QtWidgets
import usdcc.app, usdcc.ui

def activate(plugin):
    panel = usdcc.ui.SidePanel("Node Panel")
    panel.setWidget(QtWidgets.QLabel("Styles"))
    plugin.log.warning("the panel is made")
    usdcc.app.add_side_panel(panel)
)");
    // The label is still there when the node quits.
    write(QStringLiteral("plugins/widget/usdcc-plugin.json"),
          R"({"id": "test.node_widget", "name": "Node Widget", "version": "1.0", "api": 1, "python": {"module": "usdcc_test_node_widget"}})");
    write(QStringLiteral("plugins/widget/python/usdcc_test_node_widget.py"), R"(from PySide6 import QtWidgets
label = None

def activate(plugin):
    global label
    label = QtWidgets.QLabel("Alone")
    plugin.log.warning("the label is made")
)");
    write(QStringLiteral("empty.usda"), "#usda 1.0\n");

    const QString profile = QStringLiteral("nodepanel-%1").arg(QCoreApplication::applicationPid());
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("USDCC_TEST_PROFILE"), profile);
    environment.insert(QStringLiteral("USDCC_LOG"), QStringLiteral("warning"));
    const QStringList commands[] = {{QStringLiteral("renderers")},
                                    {QStringLiteral("renderers"), QStringLiteral("--no-gpu")},
                                    {QStringLiteral("validate"), dir.filePath(QStringLiteral("empty.usda")), QStringLiteral("--fail-on"), QStringLiteral("never")}};
    for (const QStringList& command : commands) {
        const QString line = command.join(QLatin1Char(' '));
        QProcess node;
        node.setProcessEnvironment(environment);
        node.setProcessChannelMode(QProcess::MergedChannels);
        node.start(QStringLiteral(USDCC_NODE_EXE), command + QStringList{QStringLiteral("--plugin-path"), dir.filePath(QStringLiteral("plugins"))});
        const bool finished = node.waitForFinished(120000);
        const QString output = QString::fromUtf8(node.readAll());
        const std::string shown = output.right(3000).toStdString();
        CHECK(finished && node.exitStatus() == QProcess::NormalExit && node.exitCode() == 0, "usdcc_node %s goes on to its end: %d\n%s",
              qPrintable(line), node.exitCode(), shown.c_str());
        CHECK(output.contains(QStringLiteral("the panel is made")) &&
                  output.contains(QStringLiteral("Node Panel failed to activate: RuntimeError: the usdcc app has no main window here")),
              "%s: adding the panel is a logged error\n%s", qPrintable(line), shown.c_str());
        CHECK(output.contains(QStringLiteral("the label is made")) && !output.contains(QStringLiteral("Node Widget failed")),
              "%s: a widget alone is none\n%s", qPrintable(line), shown.c_str());
        // The next start finds no crash (PluginManager::crashedLastStart()).
        CHECK(!output.contains(QStringLiteral("The last start ended")), "%s: and no plugin is turned off\n%s", qPrintable(line), shown.c_str());
    }
    const QString name = QStringLiteral("usdcc-node-test-") + profile;
    QDir(usdcc::ui::userDataFolder(name)).removeRecursively();
    QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QLatin1Char('/') + name).removeRecursively();
}
#endif
