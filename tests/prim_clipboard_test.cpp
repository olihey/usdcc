// Copy, Cut, Paste and Duplicate for prims (docs/COPY_AND_FLATTEN.md §4): what goes on the
// clipboard, where a paste lands, and the menu entries. Runs in usdcc_ui_tests (Qt's
// offscreen platform), as the clipboard is the application's.
#include "test_harness.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/vec3d.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QShortcut>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeView>
#include <QUndoStack>

#include <memory>

using usdcc::usd::PrimMenuContext;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
namespace prim_clipboard = usdcc::usd::prim_clipboard;
using prim_clipboard::Command;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

// Two stages in one manager. The first has /World at (10, 0, 0) with /World/Chair at
// (1, 2, 3) in it, and /Other/Lamp. The second has an empty /Set.
struct TwoStages {
    StageManager manager;
    UndoManager undo;
    StageRefPtr from = manager.createStage();
    StageRefPtr to = manager.createStage();

    TwoStages() {
        const UsdStageRefPtr& a = from->usdStage();
        UsdGeomXformCommonAPI(a->DefinePrim(SdfPath("/World"), TfToken("Xform"))).SetTranslate(GfVec3d(10, 0, 0));
        UsdGeomXformCommonAPI(a->DefinePrim(SdfPath("/World/Chair"), TfToken("Xform"))).SetTranslate(GfVec3d(1, 2, 3));
        a->DefinePrim(SdfPath("/World/Chair/Seat"), TfToken("Cube"));
        a->DefinePrim(SdfPath("/Other"), TfToken("Xform"));
        a->DefinePrim(SdfPath("/Other/Lamp"), TfToken("SphereLight"));
        to->usdStage()->DefinePrim(SdfPath("/Set"), TfToken("Xform"));
        QGuiApplication::clipboard()->clear();
    }

    void select(const StageRefPtr& stage, std::vector<SdfPath> paths) { manager.setSelectedPaths(stage, std::move(paths)); }
    bool run(Command command, const StageRefPtr& stage) { return prim_clipboard::run(command, undo, &manager, stage, nullptr); }
};

UsdPrim primAt(const StageRefPtr& stage, const char* path) { return stage->usdStage()->GetPrimAtPath(SdfPath(path)); }

GfVec3d worldPlace(const StageRefPtr& stage, const char* path) {
    return UsdGeomXformCache(UsdTimeCode(0.0)).GetLocalToWorldTransform(primAt(stage, path)).ExtractTranslation();
}

bool sameSpot(const GfVec3d& a, const GfVec3d& b) { return GfIsClose(a, b, 1e-6); }

QAction* named(QMenu& menu, const char* name) { return menu.findChild<QAction*>(QString::fromLatin1(name)); }

}  // namespace

// Copy in one stage, Paste in another: under the selected prim, else the default prim, else
// at the root, where it stood, and one undo step in the stage it went to. The selection
// stays, so a second paste lands beside the first.
USDCC_TEST(prim_clipboard_copy_and_paste_between_stages) {
    TwoStages test;
    CHECK(!prim_clipboard::canPaste() && !test.run(Command::Paste, test.to), "an empty clipboard was pasted");
    CHECK(!test.run(Command::Copy, test.from), "nothing selected was copied");

    test.select(test.from, {SdfPath("/World/Chair")});
    CHECK(test.run(Command::Copy, test.from) && prim_clipboard::canPaste(), "the chair wasn't copied");
    const QMimeData* data = QGuiApplication::clipboard()->mimeData();
    CHECK(data && data->hasFormat(QString::fromLatin1(prim_clipboard::kMimeType)) && data->text().startsWith("#usda"),
          "the clipboard doesn't hold the prims as USDA, under their own type and as text");
    CHECK(test.undo.stack(test.from)->count() == 0, "copying changed the stage it copied from");

    // Nothing selected and no default prim: at the root.
    CHECK(test.run(Command::Paste, test.to) && primAt(test.to, "/Chair/Seat").GetTypeName() == "Cube", "not pasted at the root");
    CHECK(sameSpot(worldPlace(test.to, "/Chair"), GfVec3d(11, 2, 3)), "the paste doesn't stand where the chair stood");
    CHECK(test.manager.selectedPaths(test.to).empty(), "pasting changed the selection");
    CHECK(test.undo.stack(test.to)->count() == 1 && test.undo.stack(test.to)->text(0) == "Paste Chair", "not one undo step");

    // One prim selected: under it.
    test.select(test.to, {SdfPath("/Set")});
    CHECK(test.run(Command::Paste, test.to) && primAt(test.to, "/Set/Chair"), "not pasted under the selected prim");
    CHECK(test.run(Command::Paste, test.to) && primAt(test.to, "/Set/Chair1") && !primAt(test.to, "/Set/Chair/Chair"),
          "a second paste didn't land beside the first");

    // Nothing selected, with a default prim: under that. The name is taken there.
    test.to->usdStage()->SetDefaultPrim(primAt(test.to, "/Set"));
    test.select(test.to, {});
    CHECK(test.run(Command::Paste, test.to) && primAt(test.to, "/Set/Chair2"), "not pasted under the default prim");

    // The source can close: the clipboard holds all of it.
    test.manager.closeStage(test.from);
    CHECK(test.run(Command::Paste, test.to) && primAt(test.to, "/Set/Chair3/Seat"), "not pasted after the source closed");

    QUndoStack* stack = test.undo.stack(test.to);
    const int steps = stack->count();
    stack->undo();
    CHECK(steps == 5 && !primAt(test.to, "/Set/Chair3") && primAt(test.to, "/Set/Chair2"), "undo took back more or less than one paste");
}

// Cut is a copy and a delete, and a paste brings the prims back: a step each.
USDCC_TEST(prim_clipboard_cut_and_paste) {
    TwoStages test;
    test.select(test.from, {SdfPath("/World/Chair")});
    CHECK(test.run(Command::Cut, test.from) && !primAt(test.from, "/World/Chair") && prim_clipboard::canPaste(),
          "the chair wasn't cut");
    QUndoStack* stack = test.undo.stack(test.from);
    CHECK(stack->count() == 1, "cutting isn't one undo step: %d", stack->count());

    test.select(test.from, {SdfPath("/Other")});
    CHECK(test.run(Command::Paste, test.from) && primAt(test.from, "/Other/Chair/Seat"), "the cut chair wasn't pasted");
    CHECK(sameSpot(worldPlace(test.from, "/Other/Chair"), GfVec3d(11, 2, 3)), "under another parent it doesn't stand where it stood");
    stack->undo();
    stack->undo();
    CHECK(primAt(test.from, "/World/Chair/Seat") && !primAt(test.from, "/Other/Chair"), "two undos didn't put the chair back");
}

// Duplicate puts each prim beside itself, whatever their parents, as one step.
USDCC_TEST(prim_clipboard_duplicate) {
    TwoStages test;
    QGuiApplication::clipboard()->setText(QStringLiteral("kept"));
    test.select(test.from, {SdfPath("/World/Chair"), SdfPath("/World/Chair/Seat"), SdfPath("/Other/Lamp")});
    CHECK(test.run(Command::Duplicate, test.from), "not duplicated");
    CHECK(primAt(test.from, "/World/Chair1/Seat") && primAt(test.from, "/Other/Lamp1").GetTypeName() == "SphereLight" &&
              !primAt(test.from, "/World/Chair/Seat1"),
          "the copies aren't beside the prims");
    CHECK(sameSpot(worldPlace(test.from, "/World/Chair1"), GfVec3d(11, 2, 3)), "the copy isn't where the chair is");
    CHECK(test.manager.selectedPaths(test.from) == std::vector<SdfPath>({SdfPath("/World/Chair1"), SdfPath("/Other/Lamp1")}),
          "the copies aren't selected");
    QUndoStack* stack = test.undo.stack(test.from);
    CHECK(stack->count() == 1 && stack->text(0) == "Duplicate 2 Prims", "not one step: %d, \"%s\"", stack->count(),
          qPrintable(stack->text(0)));
    CHECK(QGuiApplication::clipboard()->text() == "kept", "duplicating used the clipboard");
    stack->undo();
    CHECK(!primAt(test.from, "/World/Chair1") && !primAt(test.from, "/Other/Lamp1"), "undo left a copy");

    test.select(test.from, {SdfPath("/Other/Lamp")});
    CHECK(test.run(Command::Duplicate, test.from) && stack->text(stack->index() - 1) == "Duplicate Lamp", "one prim isn't named in the step");
    test.select(test.from, {});
    CHECK(!test.run(Command::Duplicate, test.from), "nothing selected was duplicated");
}

// A USDA file copied as text in an editor is prims too; other text isn't.
USDCC_TEST(prim_clipboard_plain_text) {
    TwoStages test;
    QGuiApplication::clipboard()->setText(QStringLiteral("#usda 1.0\ndef Cube \"Box\"\n{\n    double size = 4\n}\n"));
    CHECK(prim_clipboard::canPaste() && test.run(Command::Paste, test.to) && primAt(test.to, "/Box").GetTypeName() == "Cube",
          "USDA text wasn't pasted");
    QGuiApplication::clipboard()->setText(QStringLiteral("/World/Chair"));
    CHECK(!prim_clipboard::canPaste() && !test.run(Command::Paste, test.to), "a line of text was taken for prims");
}

// The four entries, in the prim menu and where nothing is selected: greyed out with the
// reason when they can't run, and doing what the keys do.
USDCC_TEST(prim_clipboard_menu_entries) {
    TwoStages test;
    test.select(test.from, {SdfPath("/World/Chair")});
    {
        QMenu menu;
        prim_clipboard::addMenuEntries(&menu, &test.undo, &test.manager, [&test]() { return test.from; }, nullptr);
        QAction* cut = named(menu, "primCut");
        QAction* copy = named(menu, "primCopy");
        QAction* paste = named(menu, "primPaste");
        QAction* duplicate = named(menu, "primDuplicate");
        CHECK(cut && copy && paste && duplicate, "an entry is missing");
        if (!cut || !copy || !paste || !duplicate) return;
        CHECK(copy->isEnabled() && cut->isEnabled() && duplicate->isEnabled() && !paste->isEnabled() &&
                  paste->toolTip() == "The clipboard holds no prims",
              "with a prim selected and an empty clipboard, the wrong entries are greyed out");
        copy->trigger();
        Q_EMIT menu.aboutToShow();
        CHECK(paste->isEnabled(), "Paste is still greyed out after Copy: %s", qPrintable(paste->toolTip()));
        duplicate->trigger();
        CHECK(primAt(test.from, "/World/Chair1"), "the Duplicate entry didn't duplicate");
        test.select(test.from, {});
        Q_EMIT menu.aboutToShow();
        CHECK(!copy->isEnabled() && !cut->isEnabled() && !duplicate->isEnabled() && paste->isEnabled(),
              "with nothing selected, the wrong entries are greyed out");
    }
    {
        // The prim menu has them when it knows whose selection it is for.
        QMenu menu;
        PrimMenuContext context;
        context.undo = &test.undo;
        context.stageManager = &test.manager;
        context.stage = test.to;
        context.clicked = SdfPath("/Set");
        context.paths = {SdfPath("/Set")};
        test.select(test.to, {SdfPath("/Set")});
        usdcc::usd::populatePrimMenu(&menu, context);
        QAction* paste = named(menu, "primPaste");
        CHECK(paste && paste->isEnabled() && named(menu, "primCopy") && named(menu, "primCut") && named(menu, "primDuplicate"),
              "the prim menu lacks an entry");
        if (paste) paste->trigger();
        CHECK(primAt(test.to, "/Set/Chair"), "Paste in the prim menu didn't paste under the prim");
    }
    {
        // On the empty space it is Paste alone, and as with nothing selected, whatever is.
        QMenu menu;
        test.select(test.to, {SdfPath("/Set")});
        usdcc::usd::populateEmptySpaceMenu(&menu, &test.manager, test.to, &test.undo);
        QAction* paste = named(menu, "primPaste");
        CHECK(paste && paste->isEnabled() && !named(menu, "primCopy") && !named(menu, "primDuplicate"),
              "the empty space's menu doesn't have Paste alone");
        if (paste) paste->trigger();
        CHECK(primAt(test.to, "/Chair"), "Paste on the empty space didn't paste at the root");
    }
}

// The keys in the viewport: its native window gets them, and its panel runs the command on
// the stage's selection, as it does for Delete.
USDCC_TEST(prim_clipboard_viewport_keys) {
    // A scale controller of its own: without one the panel makes one that stays, and is the
    // one every later test gets.
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini"))};
    StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.createStage();
    const UsdStageRefPtr& usd = stage->usdStage();
    for (const char* path : {"/World", "/World/A", "/World/B"}) usd->DefinePrim(SdfPath(path), TfToken("Xform"));
    auto panel = std::make_unique<usdcc::usd::ViewportViewPanel>(&stages, stage, toolSet, undo);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    QGuiApplication::clipboard()->clear();
    const auto press = [window](Command command) {
        const QKeyCombination key = prim_clipboard::shortcut(command)[0];
        QKeyEvent event(QEvent::KeyPress, key.key(), key.keyboardModifiers());
        QCoreApplication::sendEvent(window, &event);
    };

    stages.setSelectedPaths(stage, {SdfPath("/World/A")});
    press(Command::Duplicate);
    CHECK(usd->GetPrimAtPath(SdfPath("/World/A1")) && undo->stack(stage)->count() == 1, "the key didn't duplicate the selection");
    press(Command::Copy);
    stages.setSelectedPaths(stage, {SdfPath("/World/B")});
    press(Command::Paste);
    CHECK(prim_clipboard::canPaste() && usd->GetPrimAtPath(SdfPath("/World/B/A1")), "the keys didn't copy and paste");
    press(Command::Cut);
    CHECK(!usd->GetPrimAtPath(SdfPath("/World/B")), "the key didn't cut the selection");
}

// The keys in the Outliner: the tree's own, so they are its only while it has the focus.
USDCC_TEST(prim_clipboard_outliner_keys) {
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale{*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini"))};
    QStandardPaths::setTestModeEnabled(true);
    {
        StageManager stages;
        auto undo = std::make_shared<UndoManager>();
        const StageRefPtr stage = stages.createStage();
        const UsdStageRefPtr& usd = stage->usdStage();
        for (const char* path : {"/World", "/World/A", "/World/B"}) usd->DefinePrim(SdfPath(path), TfToken("Xform"));
        stages.setCurrentStage(stage);
        usdcc::usd::OutlinerViewPanel panel(&stages, stage, undo, QStringLiteral("Outliner"));
        auto* tree = panel.findChild<QTreeView*>();
        QGuiApplication::clipboard()->clear();
        // The shortcut of a key, pressed.
        const auto press = [tree](Command command) {
            for (QShortcut* key : tree->findChildren<QShortcut*>()) {
                if (key->key() != prim_clipboard::shortcut(command)) continue;
                CHECK(key->context() == Qt::WidgetShortcut, "a key of the tree is the whole window's");
                Q_EMIT key->activated();
                return true;
            }
            return false;
        };
        stages.setSelectedPaths(stage, {SdfPath("/World/A")});
        CHECK(press(Command::Duplicate) && usd->GetPrimAtPath(SdfPath("/World/A1")), "the tree has no key that duplicates");
        CHECK(press(Command::Copy) && prim_clipboard::canPaste(), "the tree has no key that copies");
        stages.setSelectedPaths(stage, {SdfPath("/World/B")});
        CHECK(press(Command::Paste) && usd->GetPrimAtPath(SdfPath("/World/B/A1")), "the tree has no key that pastes");
        CHECK(press(Command::Cut) && !usd->GetPrimAtPath(SdfPath("/World/B")), "the tree has no key that cuts");
    }
    QStandardPaths::setTestModeEnabled(false);
}
