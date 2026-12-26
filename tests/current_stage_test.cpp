// The current stage (docs/done/CURRENT_STAGE.md): it follows the focused view
// panel (CurrentStageTracker), Edit > Undo acts on it and names the step
// (CurrentStageUndoGroup), and the window title says which it is. Runs in
// usdcc_ui_tests (Qt's offscreen platform).
#include "test_harness.h"
#include "usdcc/assets/config.h"
#include "usdcc/assets/context.h"
#include "usdcc/usd/asset_environment.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/session_stages.h"

#include "usdcc/ui/current_stage_tracker.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/side_panel.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/current_stage_ui.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_names.h"
#include "usdcc/usd/stages_menu.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/view_panels_menu.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidgetTab.h>

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QStandardPaths>
#include <QContextMenuEvent>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUndoStack>

#include <algorithm>
#include <memory>

using usdcc::ui::CurrentStageTracker;
using usdcc::ui::MainWindow;
using usdcc::usd::OutlinerViewPanel;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {
// Settings in Qt's test-mode folder, never the user's.
struct TestMode {
    TestMode() { QStandardPaths::setTestModeEnabled(true); }
    ~TestMode() { QStandardPaths::setTestModeEnabled(false); }
};

// A panel that builds its rows afresh for another stage, deleting the old ones at once.
class RebuildingPanel : public usdcc::ui::ViewPanel {
public:
    RebuildingPanel(StageManager* stages, const StageRefPtr& stage, QWidget* parent)
        : ViewPanel(stages, stage, QStringLiteral("Rebuilding"), parent) {
        rebuild();
        refreshStageCombo();
    }
    ViewPanel* duplicate(QWidget* parent) const override {
        return new RebuildingPanel(stageManager(), currentStage(), parent);
    }

protected:
    void populateOptionsMenu(QMenu* /*menu*/) override {}
    void onStageChanged(const StageRefPtr& /*stage*/) override { rebuild(); }

private:
    void rebuild() {
        qDeleteAll(m_rows);
        m_rows.clear();
        for (int i = 0; i < 100; ++i) m_rows.append(new QWidget(this));
    }
    QList<QWidget*> m_rows;
};
}  // namespace

USDCC_TEST(current_stage_follows_focus) {
    TestMode testMode;
    // Its own UI scale, gone with the test (MainWindow would otherwise make
    // an app-wide one that outlives it).
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();
    const StageRefPtr three = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    auto* a = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("A"), &window);
    auto* b = new OutlinerViewPanel(&stages, three, undo, QStringLiteral("B"), &window);
    auto* empty = new OutlinerViewPanel(&stages, nullptr, undo, QStringLiteral("Empty"), &window);
    // Side by side: ADS reports focus only on a panel that is visible.
    docks->addDockWidget(ads::LeftDockWidgetArea, a);
    docks->addDockWidget(ads::CenterDockWidgetArea, b);
    docks->addDockWidget(ads::RightDockWidgetArea, empty);
    window.resize(900, 500);
    window.show();
    QApplication::processEvents();
    CurrentStageTracker tracker(docks, &stages);
    CHECK(stages.currentStage() == one, "the first stage opened is current to begin with");

    docks->setDockWidgetFocused(b);
    CHECK(stages.currentStage() == three && tracker.focusedPanel() == b, "focusing B makes its stage current");
    docks->setDockWidgetFocused(empty);
    CHECK(stages.currentStage() == three, "a panel with no stage keeps the current one");
    docks->setDockWidgetFocused(a);
    CHECK(stages.currentStage() == one, "focusing A makes its stage current");
    a->setStage(two);
    CHECK(stages.currentStage() == two, "the focused panel switching stages switches it too");
    b->setStage(one);
    CHECK(stages.currentStage() == two, "another panel switching doesn't");

    // A script made another stage current; closing it goes back to the
    // focused panel's, not to the first stage open.
    docks->setDockWidgetFocused(b);
    b->setStage(three);
    CHECK(stages.currentStage() == three, "setup: B, focused, shows three");
    stages.setCurrentStage(two);
    stages.closeStage(two);
    CHECK(stages.currentStage() == three, "closed: the focused panel's stage takes over, not the first one");
}

USDCC_TEST(current_stage_stays_while_a_stage_dropdown_is_open) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    auto* a = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("A"), &window);
    auto* b = new OutlinerViewPanel(&stages, two, undo, QStringLiteral("B"), &window);
    docks->addDockWidget(ads::LeftDockWidgetArea, a);
    docks->addDockWidget(ads::CenterDockWidgetArea, b);
    window.resize(900, 500);
    window.show();
    QApplication::processEvents();
    CurrentStageTracker tracker(docks, &stages);
    docks->setDockWidgetFocused(a);
    CHECK(stages.currentStage() == one && tracker.focusedPanel() == a, "setup: A, showing one, is focused");

    QComboBox* combo = nullptr;
    for (QComboBox* candidate : b->findChildren<QComboBox*>()) {
        if (candidate->findData(static_cast<qlonglong>(two->cacheId())) >= 0) combo = candidate;
    }
    CHECK(combo != nullptr, "B's stage dropdown");
    if (!combo) return;
    const int indexOfTwo = combo->findData(static_cast<qlonglong>(two->cacheId()));
    // Opens B's dropdown and picks `row` with the keyboard, as a click on it does.
    const auto open = [&]() {
        combo->showPopup();
        QApplication::processEvents();
    };
    const auto pick = [&](int row) {
        combo->view()->setCurrentIndex(combo->model()->index(row, 0));
        QTest::keyClick(combo->view(), Qt::Key_Return);
        QApplication::processEvents();
    };

    open();
    CHECK(QApplication::focusWidget() == combo->view(), "setup: the open list has the focus");
    CHECK(stages.currentStage() == one && tracker.focusedPanel() == a && docks->focusedDockWidget() == a,
          "opening B's dropdown leaves A focused and its stage current");
    pick(0);
    CHECK(b->followsCurrentStage() && b->currentStage() == one,
          "Follow Current Stage switches B to the stage that was current");
    CHECK(stages.currentStage() == one && tracker.focusedPanel() == b && docks->focusedDockWidget() == b,
          "and B, picked in, is the focused one");

    docks->setDockWidgetFocused(a);
    open();
    pick(indexOfTwo);
    CHECK(b->currentStage() == two && !b->followsCurrentStage() && stages.currentStage() == two &&
              tracker.focusedPanel() == b,
          "a stage picked in an unfocused panel's dropdown becomes current");

    docks->setDockWidgetFocused(a);
    CHECK(stages.currentStage() == one, "setup: A focused again");
    open();
    pick(indexOfTwo);
    CHECK(stages.currentStage() == two && tracker.focusedPanel() == b, "so does the stage it already showed");

    docks->setDockWidgetFocused(a);
    open();
    QTest::keyClick(combo->view(), Qt::Key_Escape);
    QApplication::processEvents();
    CHECK(stages.currentStage() == one && tracker.focusedPanel() == a, "closed without a pick: nothing changes");
    docks->setDockWidgetFocused(b);
    CHECK(stages.currentStage() == two && tracker.focusedPanel() == b, "and a click in B still focuses it");
}

// The panel worked in has made its own stage current, so following the current stage means
// the one it took over from.
USDCC_TEST(current_stage_follow_picked_in_the_focused_panel) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();
    const StageRefPtr three = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    auto* a = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("A"), &window);
    auto* b = new OutlinerViewPanel(&stages, two, undo, QStringLiteral("B"), &window);
    ads::CDockAreaWidget* area = docks->addDockWidget(ads::CenterDockWidgetArea, a);
    docks->addDockWidgetTabToArea(b, area);
    window.resize(900, 500);
    window.show();
    a->setAsCurrentTab();
    QApplication::processEvents();
    CurrentStageTracker tracker(docks, &stages);
    docks->setDockWidgetFocused(a);
    CHECK(stages.currentStage() == one && tracker.focusedPanel() == a, "setup: A, showing one, is focused");

    QComboBox* combo = nullptr;
    for (QComboBox* candidate : b->findChildren<QComboBox*>()) {
        if (candidate->findData(static_cast<qlonglong>(two->cacheId())) >= 0) combo = candidate;
    }
    CHECK(combo != nullptr, "B's stage dropdown");
    if (!combo) return;
    const auto rowOf = [&](const StageRefPtr& stage) { return combo->findData(static_cast<qlonglong>(stage->cacheId())); };
    const auto entryNames = [&](const StageRefPtr& stage) {
        return combo->itemText(0) == QStringLiteral("Follow Current Stage (%1)").arg(combo->itemText(rowOf(stage)));
    };
    const auto pick = [&](int row) {
        combo->showPopup();
        QApplication::processEvents();
        combo->view()->setCurrentIndex(combo->model()->index(row, 0));
        QTest::keyClick(combo->view(), Qt::Key_Return);
        QApplication::processEvents();
    };

    // B is behind A: its tab has to be clicked first.
    QTest::mouseClick(b->tabWidget(), Qt::LeftButton);
    QApplication::processEvents();
    CHECK(tracker.focusedPanel() == b && stages.currentStage() == two, "B's tab clicked: its stage is current");
    CHECK(b->displacedStage() == one && entryNames(one), "the entry names the stage B took over from: %s",
          qPrintable(combo->itemText(0)));
    pick(0);
    CHECK(b->followsCurrentStage() && b->currentStage() == one && stages.currentStage() == one,
          "Follow Current Stage goes back to it");
    CHECK(!b->displacedStage() && entryNames(one), "and nothing is displaced: %s", qPrintable(combo->itemText(0)));

    pick(rowOf(two));
    pick(rowOf(three));
    CHECK(stages.currentStage() == three && b->displacedStage() == one, "from stage to stage: still the first one");
    pick(0);
    CHECK(b->currentStage() == one && stages.currentStage() == one, "and back to it");

    // Made current some other way, a stage was chosen: it's the one to follow.
    pick(rowOf(two));
    CHECK(b->displacedStage() == one, "setup: B took over from one");
    stages.setCurrentStage(three);
    CHECK(!b->displacedStage() && entryNames(three), "a script's choice counts: %s", qPrintable(combo->itemText(0)));
    pick(0);
    CHECK(b->currentStage() == three && stages.currentStage() == three, "and is followed");

    pick(rowOf(two));
    usdcc::usd::makeCurrentEverywhere(&stages, docks, one);
    CHECK(!b->displacedStage() && b->currentStage() == one, "so does Make Current");

    // The stage it took over from closed since.
    pick(rowOf(two));
    CHECK(b->displacedStage() == one, "setup: B took over from one again");
    stages.closeStage(one);
    CHECK(!b->displacedStage() && entryNames(two), "closed: B's own is all there is: %s", qPrintable(combo->itemText(0)));
    pick(0);
    CHECK(b->followsCurrentStage() && b->currentStage() == two && stages.currentStage() == two, "and it stays on it");

    // Another panel focused: nothing is kept for later.
    pick(rowOf(three));
    CHECK(b->displacedStage() == two, "setup: B took over from two");
    a->setStage(two);
    a->setAsCurrentTab();
    docks->setDockWidgetFocused(a);
    CHECK(!b->displacedStage() && a->displacedStage() == three, "each focused panel its own");
}

USDCC_TEST(current_stage_undo_and_title) {
    StageManager stages;
    UndoManager undo;
    CHECK(usdcc::usd::windowTitle(stages) == "usdcc", "no stage: just the app's name");
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();
    const QString titleOne = usdcc::usd::windowTitle(stages);
    CHECK(titleOne.startsWith("usdcc - "), "the title names the stage: [%s]", qPrintable(titleOne));

    usdcc::usd::CurrentStageUndoGroup group(undo, stages);
    QAction* undoAction = group.createUndoAction(nullptr, QStringLiteral("&Undo"));
    undo.apply(one, "Add Apple", [&]() { return bool(one->usdStage()->DefinePrim(SdfPath("/Apple"))); });
    undo.apply(two, "Add Pear", [&]() { return bool(two->usdStage()->DefinePrim(SdfPath("/Pear"))); });

    CHECK(undoAction->isEnabled() && undoAction->text() == "&Undo Add Apple", "current is one: [%s]",
          qPrintable(undoAction->text()));
    stages.setCurrentStage(two);
    CHECK(undoAction->text() == "&Undo Add Pear", "current is two: [%s]", qPrintable(undoAction->text()));
    CHECK(usdcc::usd::windowTitle(stages) ==
              "usdcc - " + QString::fromStdString(usdcc::usd::shortStageNames(stages.stages())[1]),
          "the title follows: [%s]", qPrintable(usdcc::usd::windowTitle(stages)));
    undoAction->trigger();
    CHECK(!two->usdStage()->GetPrimAtPath(SdfPath("/Pear")) && one->usdStage()->GetPrimAtPath(SdfPath("/Apple")),
          "Undo undoes two's edit, not one's");
    CHECK(!undoAction->isEnabled(), "nothing left to undo on two: disabled");

    // Closing a stage drops its history (main.cpp: UndoManager::removeStage).
    stages.closeStage(two);
    undo.removeStage(two);
    CHECK(stages.currentStage() == one && undoAction->text() == "&Undo Add Apple", "back on one: [%s]",
          qPrintable(undoAction->text()));
    delete undoAction;
}

// Stages > a stage: Make Current, Save Stage, Save Stage As and Copy Path first, then the panel
// types under Views, then Close Stage. Make Current switches the panels on screen only.
USDCC_TEST(stages_menu_make_current) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    auto* left = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Left"), &window);
    auto* front = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Front"), &window);
    auto* behind = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Behind"), &window);
    auto* closed = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Closed"), &window);
    docks->addDockWidget(ads::LeftDockWidgetArea, left);
    ads::CDockAreaWidget* area = docks->addDockWidget(ads::CenterDockWidgetArea, behind);
    docks->addDockWidgetTabToArea(front, area);
    docks->addDockWidget(ads::RightDockWidgetArea, closed);
    window.resize(900, 500);
    window.show();
    front->setAsCurrentTab();
    closed->toggleView(false);
    QApplication::processEvents();

    usdcc::ui::ViewPanelRegistry types;
    types.add(QStringLiteral("outliner"), QStringLiteral("Outliner"), {});
    usdcc::usd::StagesMenu menu(&stages, &types, docks, &window);
    Q_EMIT menu.aboutToShow();
    const QList<QMenu*> stageMenus = menu.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    CHECK(stageMenus.size() == 2, "a submenu per stage: [%d]", int(stageMenus.size()));
    if (stageMenus.size() != 2) return;
    QMenu* second = stageMenus[1];
    const QList<QAction*> actions = second->actions();
    QMenu* views = second->findChild<QMenu*>(QStringLiteral("views"));
    CHECK(actions.size() == 8 && actions[0]->objectName() == QStringLiteral("makeCurrent") &&
              actions[0]->text() == QStringLiteral("Make &Current") && actions[1]->objectName() == QStringLiteral("saveStage") &&
              actions[2]->objectName() == QStringLiteral("saveStageAs") &&
              actions[3]->objectName() == QStringLiteral("copyPath") && actions[4]->isSeparator() && views &&
              actions[5] == views->menuAction() && actions[5]->text() == QStringLiteral("&Views") &&
              actions[7]->text() == QStringLiteral("&Close Stage..."),
          "Make Current, Save Stage, Save Stage As..., Copy Path, a separator, Views, a separator, Close Stage...: [%d]",
          int(actions.size()));
    CHECK(!actions[1]->isEnabled() && actions[2]->isEnabled(), "nothing to save in a new stage; Save As can");
    CHECK(!actions[3]->isEnabled(), "a stage never saved has no path to copy");
    CHECK(views && views->actions().size() == 1 && views->actions()[0]->text() == QStringLiteral("Outliner"),
          "Views lists the panel types");

    actions[0]->trigger();
    CHECK(left->currentStage() == two && front->currentStage() == two, "the panels on screen show it");
    CHECK(behind->currentStage() == one && closed->currentStage() == one, "a tab behind and a closed panel don't");
    CHECK(stages.currentStage() == two, "and it is the current stage");
}

// Stages > a stage > Copy Path: the path of the stage's root layer file, with the
// system's separators.
USDCC_TEST(stages_menu_copy_path) {
    TestMode testMode;
    QTemporaryDir dir;
    // Before the MainWindow, which would otherwise create the app's own scale controller
    // and leave it behind for the scale_controller tests.
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       dir.filePath(QStringLiteral("ui.ini")));
    const QString file = dir.filePath(QStringLiteral("shot.usda"));
    PXR_NS::UsdStage::CreateNew(file.toStdString())->GetRootLayer()->Save();
    StageManager stages;
    const StageRefPtr stage = stages.openStage(file.toStdString());
    CHECK(stage, "opened %s", qPrintable(file));
    if (!stage) return;

    MainWindow window;
    usdcc::ui::ViewPanelRegistry types;
    usdcc::usd::StagesMenu menu(&stages, &types, window.dockManager(), &window);
    Q_EMIT menu.aboutToShow();
    const QList<QMenu*> stageMenus = menu.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    QAction* copyPath = stageMenus.size() == 1 ? stageMenus[0]->findChild<QAction*>(QStringLiteral("copyPath")) : nullptr;
    CHECK(copyPath && copyPath->isEnabled(), "a saved stage has Copy Path");
    if (!copyPath) return;
    QApplication::clipboard()->clear();
    copyPath->trigger();
    const QString copied = QApplication::clipboard()->text();
    CHECK(QFileInfo(copied).canonicalFilePath() == QFileInfo(file).canonicalFilePath() &&
              copied == QDir::toNativeSeparators(copied),
          "copies its file: [%s]", qPrintable(copied));
}

// Stages > a stage: its entries hold it weakly. The menu is kept until it next opens, and a
// stage closed since then (with its own Close Stage..., say) isn't kept in memory by it.
USDCC_TEST(stages_menu_lets_a_closed_stage_go) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();
    stages.setCurrentStage(two);

    MainWindow window;
    usdcc::ui::ViewPanelRegistry types;
    types.add(QStringLiteral("outliner"), QStringLiteral("Outliner"), {});
    usdcc::usd::StagesMenu menu(&stages, &types, window.dockManager(), &window);
    Q_EMIT menu.aboutToShow();
    const QList<QMenu*> stageMenus = menu.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    CHECK(stageMenus.size() == 2, "a submenu per stage");
    if (stageMenus.size() != 2) return;
    QAction* makeCurrent = stageMenus[0]->findChild<QAction*>(QStringLiteral("makeCurrent"));
    const std::weak_ptr<usdcc::usd::Stage> weak = one;
    stages.closeStage(one);
    one.reset();
    CHECK(weak.expired(), "closed, the stage is gone");
    if (makeCurrent) makeCurrent->trigger();  // does nothing
    CHECK(stages.stages().size() == 1 && stages.currentStage() == two, "and Make Current did nothing");
}

// Stages > a stage > Views > a type: the open panels of that type, then Create New. Picking
// one brings it to the front, showing that stage.
USDCC_TEST(stages_menu_views_open_panels) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    auto* front = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Outliner"), &window);
    auto* behind = new OutlinerViewPanel(&stages, two, undo, QStringLiteral("Outliner"), &window);
    auto* closed = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Closed"), &window);
    auto* untyped = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Untyped"), &window);
    for (usdcc::ui::ViewPanel* panel : {static_cast<usdcc::ui::ViewPanel*>(front), static_cast<usdcc::ui::ViewPanel*>(behind),
                                        static_cast<usdcc::ui::ViewPanel*>(closed)}) {
        panel->setProperty(usdcc::ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("outliner"));
    }
    front->setObjectName(QStringLiteral("a"));
    behind->setObjectName(QStringLiteral("b"));
    closed->setObjectName(QStringLiteral("c"));
    untyped->setObjectName(QStringLiteral("d"));
    ads::CDockAreaWidget* area = docks->addDockWidget(ads::CenterDockWidgetArea, behind);
    docks->addDockWidgetTabToArea(front, area);
    docks->addDockWidget(ads::RightDockWidgetArea, closed);
    docks->addDockWidget(ads::LeftDockWidgetArea, untyped);
    window.resize(900, 500);
    window.show();
    front->setAsCurrentTab();
    closed->toggleView(false);
    QApplication::processEvents();

    usdcc::ui::ViewPanelRegistry types;
    types.add(QStringLiteral("outliner"), QStringLiteral("Outliner"),
              [&stages, undo](const StageRefPtr& stage, const QString& title, QWidget* parent) -> usdcc::ui::ViewPanel* {
                  return new OutlinerViewPanel(&stages, stage, undo, title, parent);
              });
    usdcc::usd::StagesMenu menu(&stages, &types, docks, &window);
    Q_EMIT menu.aboutToShow();
    const QList<QMenu*> stageMenus = menu.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    CHECK(stageMenus.size() == 2, "a submenu per stage");
    if (stageMenus.size() != 2) return;
    QMenu* outliners = stageMenus[0]->findChild<QMenu*>(QStringLiteral("views.outliner"));
    CHECK(outliners != nullptr, "Views has a submenu per type");
    if (!outliners) return;
    const QList<QAction*> entries = outliners->actions();
    QStringList texts;
    for (QAction* entry : entries) texts << (entry->isSeparator() ? QStringLiteral("|") : entry->text());
    CHECK(entries.size() == 4 && entries[0]->objectName() == QStringLiteral("openPanel") &&
              entries[1]->objectName() == QStringLiteral("openPanel") && entries[2]->isSeparator() &&
              entries[3]->objectName() == QStringLiteral("createNew") && entries[3]->text() == QStringLiteral("Create &New"),
          "the open panels of the type (not the closed one, nor one without the type), then Create New: %s",
          qPrintable(texts.join(QLatin1Char(','))));
    if (entries.size() != 4) return;
    const std::vector<std::string> names = usdcc::usd::shortStageNames(stages.stages());
    CHECK(names.size() == 2 &&
              entries[0]->text() == QStringLiteral("Outliner (%1)").arg(QString::fromStdString(names[0])) &&
              entries[1]->text() == QStringLiteral("Outliner (%1)").arg(QString::fromStdString(names[1])),
          "each named with the stage it shows, in brackets: %s", qPrintable(texts.join(QLatin1Char(','))));

    behind->setFollowsCurrentStage(true);
    stages.setCurrentStage(two);
    entries[1]->trigger();
    QApplication::processEvents();
    CHECK(behind->currentStage() == one && !behind->followsCurrentStage(), "picked: it shows the menu's stage");
    CHECK(!behind->isClosed() && behind->dockAreaWidget() && behind->dockAreaWidget()->currentDockWidget() == behind,
          "and is in front");
    CHECK(front->currentStage() == one, "the other panel is left alone");

    // Now both show the first stage: the second is numbered.
    Q_EMIT menu.aboutToShow();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // the old submenus
    QMenu* rebuilt = menu.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly).value(0);
    QMenu* again = rebuilt ? rebuilt->findChild<QMenu*>(QStringLiteral("views.outliner")) : nullptr;
    CHECK(again && again->actions().size() == 4 &&
              again->actions()[1]->text() == QStringLiteral("Outliner 2 (%1)").arg(QString::fromStdString(names[0])),
          "same title and stage told apart");
    if (!again || again->actions().size() != 4) return;
    QAction* createNew = again->actions()[3];

    const int before = int(docks->dockWidgetsMap().size());
    createNew->trigger();
    QApplication::processEvents();
    CHECK(int(docks->dockWidgetsMap().size()) == before + 1, "Create New opens another panel");
}

// View > View Panels: as Stages > a stage > Views, without a stage. Picking a panel brings
// it to the front as it is; Create New opens one showing the current stage.
USDCC_TEST(view_panels_menu) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr one = stages.createStage();
    const StageRefPtr two = stages.createStage();

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    auto* front = new OutlinerViewPanel(&stages, one, undo, QStringLiteral("Outliner"), &window);
    auto* behind = new OutlinerViewPanel(&stages, two, undo, QStringLiteral("Outliner"), &window);
    for (usdcc::ui::ViewPanel* panel : {static_cast<usdcc::ui::ViewPanel*>(front), static_cast<usdcc::ui::ViewPanel*>(behind)}) {
        panel->setProperty(usdcc::ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("outliner"));
    }
    front->setObjectName(QStringLiteral("a"));
    behind->setObjectName(QStringLiteral("b"));
    ads::CDockAreaWidget* area = docks->addDockWidget(ads::CenterDockWidgetArea, behind);
    docks->addDockWidgetTabToArea(front, area);
    window.resize(900, 500);
    window.show();
    front->setAsCurrentTab();
    QApplication::processEvents();

    usdcc::ui::ViewPanelRegistry types;
    types.add(QStringLiteral("outliner"), QStringLiteral("Outliner"),
              [&stages, undo](const StageRefPtr& stage, const QString& title, QWidget* parent) -> usdcc::ui::ViewPanel* {
                  return new OutlinerViewPanel(&stages, stage, undo, title, parent);
              });
    // Registered after Outliner, listed before it.
    types.add(QStringLiteral("attributes"), QStringLiteral("Attributes"),
              [&stages, undo](const StageRefPtr& stage, const QString& title, QWidget* parent) -> usdcc::ui::ViewPanel* {
                  return new OutlinerViewPanel(&stages, stage, undo, title, parent);
              });
    // Opened only from elsewhere (as a primvar view's own panel is): not in the menu.
    types.add(QStringLiteral("unlisted"), QStringLiteral("Unlisted"), {}, /*listedInMenu=*/false);
    for (const char* title : {"Zeta", "alpha", "Beta"}) window.addSidePanel(new usdcc::ui::SidePanel(QString::fromLatin1(title)), Qt::RightDockWidgetArea);
    window.buildViewMenu();
    Q_EMIT window.sidePanelsMenu()->aboutToShow();
    QStringList sidePanelTitles;
    for (const QAction* action : window.sidePanelsMenu()->actions()) {
        if (action->text() == QLatin1String("Zeta") || action->text() == QLatin1String("alpha") || action->text() == QLatin1String("Beta"))
            sidePanelTitles << action->text();
    }
    CHECK(sidePanelTitles == QStringList({"alpha", "Beta", "Zeta"}), "Side Panels, alphabetical: %s",
          qPrintable(sidePanelTitles.join(QLatin1Char(','))));
    auto* menu = new usdcc::usd::ViewPanelsMenu(&stages, &types, docks, &window, window.viewMenu());
    window.insertViewMenuEntry(menu);
    const QList<QAction*> top = window.viewMenu()->actions();
    const qsizetype sidePanelsAt = top.indexOf(window.sidePanelsMenu()->menuAction());
    CHECK(sidePanelsAt >= 0 && top.value(sidePanelsAt + 1) == menu->menuAction(), "View > View Panels, under Side Panels");

    Q_EMIT menu->aboutToShow();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // the constructor's submenus
    QMenu* outliners = menu->findChild<QMenu*>(QStringLiteral("views.outliner"));
    CHECK(outliners != nullptr, "a submenu per type");
    CHECK(menu->actions().size() == 2 && menu->actions()[0]->text() == QStringLiteral("Attributes"),
          "the types alphabetical");
    CHECK(!menu->findChild<QMenu*>(QStringLiteral("views.unlisted")), "a type not listed in the menu isn't in it");
    if (!outliners) return;
    const QList<QAction*> entries = outliners->actions();
    CHECK(entries.size() == 4 && entries[0]->objectName() == QStringLiteral("openPanel") &&
              entries[1]->objectName() == QStringLiteral("openPanel") && entries[2]->isSeparator() &&
              entries[3]->objectName() == QStringLiteral("createNew"),
          "the open panels of the type, then Create New");
    if (entries.size() != 4) return;
    const std::vector<std::string> names = usdcc::usd::shortStageNames(stages.stages());
    CHECK(entries[1]->text() == QStringLiteral("Outliner (%1)").arg(QString::fromStdString(names[1])),
          "each named with the stage it shows");

    stages.setCurrentStage(one);
    behind->setFollowsCurrentStage(false);
    entries[1]->trigger();
    QApplication::processEvents();
    CHECK(behind->currentStage() == two, "picked: it keeps its stage");
    CHECK(behind->dockAreaWidget() && behind->dockAreaWidget()->currentDockWidget() == behind, "and is in front");

    stages.setCurrentStage(two);
    const int before = int(docks->dockWidgetsMap().size());
    entries[3]->trigger();
    QApplication::processEvents();
    CHECK(int(docks->dockWidgetsMap().size()) == before + 1, "Create New opens another panel");
    usdcc::ui::ViewPanel* opened = nullptr;
    for (ads::CDockWidget* dockWidget : docks->dockWidgetsMap()) {
        auto* panel = qobject_cast<usdcc::ui::ViewPanel*>(dockWidget);
        if (panel && panel != front && panel != behind) opened = panel;
    }
    CHECK(opened && opened->currentStage() == two, "showing the current stage");
}

// Stages > a stage > Save Stage saves that stage's edited file layers, whichever stage is
// current. And a panel tab's menu ends with what the app adds (ViewPanel::setTabMenuExtension(),
// main.cpp's Save Stage).
USDCC_TEST(stages_menu_save_stage) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("saved.usda"));
    {
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly), "a stage file");
        file.write("#usda 1.0\n");
    }
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr edited = stages.openStage(path.toStdString());
    const StageRefPtr other = stages.createStage();
    stages.setCurrentStage(other);
    CHECK(edited && !usdcc::usd::stageHasUnsavedLayers(edited), "opened, nothing to save yet");
    if (!edited) return;
    edited->usdStage()->DefinePrim(PXR_NS::SdfPath("/Saved"));
    CHECK(usdcc::usd::stageHasUnsavedLayers(edited), "edited: something to save");

    MainWindow window;
    usdcc::ui::ViewPanelRegistry types;
    usdcc::usd::StagesMenu menu(&stages, &types, window.dockManager(), &window);
    Q_EMIT menu.aboutToShow();
    const QList<QMenu*> stageMenus = menu.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    CHECK(stageMenus.size() == 2, "a submenu per stage");
    if (stageMenus.size() != 2) return;
    QAction* save = stageMenus[0]->findChild<QAction*>(QStringLiteral("saveStage"));
    CHECK(save && save->isEnabled(), "Save Stage is on for the edited stage");
    if (!save) return;
    save->trigger();
    QApplication::processEvents();  // queued, out of the menu
    CHECK(!usdcc::usd::stageHasUnsavedLayers(edited), "and saves it, though another stage is current");
    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly) && file.readAll().contains("def \"Saved\""), "into its file");

    // The tab's menu: the panel's own entries, then the extension's.
    auto* panel = new OutlinerViewPanel(&stages, edited, undo, QStringLiteral("Tab"), &window);
    window.dockManager()->addDockWidget(ads::CenterDockWidgetArea, panel);
    window.show();
    QApplication::processEvents();
    usdcc::ui::ViewPanel* extendedFor = nullptr;
    usdcc::ui::ViewPanel::setTabMenuExtension([&extendedFor](usdcc::ui::ViewPanel* shown, QMenu* tabMenu) {
        extendedFor = shown;
        tabMenu->addAction(QStringLiteral("Extended"))->setObjectName(QStringLiteral("extended"));
    });
    usdcc::ui::ViewPanel::setTabWorkspaceMenu([](QWidget* parent) {
        auto* workspaces = new QMenu(QStringLiteral("Workspace"), parent);
        workspaces->setObjectName(QStringLiteral("tabWorkspaces"));
        return workspaces;
    });
    QStringList shownActions;
    QStringList shownEntries;  // text, "|" for a separator, "menu:<name>" for a submenu
    QTimer::singleShot(0, [&shownActions, &shownEntries]() {
        if (auto* popup = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
            for (QAction* action : popup->actions()) {
                shownActions << action->objectName();
                shownEntries << (action->isSeparator() ? QStringLiteral("|")
                                 : action->menu()      ? QStringLiteral("menu:") + action->menu()->objectName()
                                                       : action->text());
            }
            popup->close();
        }
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(4, 4), panel->tabWidget()->mapToGlobal(QPoint(4, 4)));
    QApplication::sendEvent(panel->tabWidget(), &event);
    usdcc::ui::ViewPanel::setTabMenuExtension({});
    usdcc::ui::ViewPanel::setTabWorkspaceMenu({});
    CHECK(extendedFor == panel && !shownActions.isEmpty() && shownActions.last() == QStringLiteral("extended"),
          "the tab menu ends with the app's entries: %s", qPrintable(shownActions.join(QLatin1Char(','))));
    // ADS's entries without its divider, then the workspaces, then the panel's own.
    const qsizetype close = shownEntries.indexOf(QStringLiteral("Close"));
    CHECK(shownEntries.value(0) == QStringLiteral("Detach") && close > 0 &&
              !shownEntries.mid(0, close).contains(QStringLiteral("|")) &&
              shownEntries.value(close + 1) == QStringLiteral("menu:tabWorkspaces") &&
              shownEntries.value(close + 2) == QStringLiteral("|"),
          "Detach and Close together, Workspace under Close: %s", qPrintable(shownEntries.join(QLatin1Char(','))));
}

// Save Stage As goes on in the new file: it takes the old stage's place in its
// panels, as the current stage, with its selection and unsaved sublayer edits.
USDCC_TEST(save_stage_as_switches_to_the_file) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir dir;
    QDir(dir.path()).mkpath(QStringLiteral("out"));
    {
        QFile anim(dir.filePath(QStringLiteral("anim.usda")));
        if (anim.open(QIODevice::WriteOnly)) anim.write("#usda 1.0\n");
        QFile shot(dir.filePath(QStringLiteral("shot.usda")));
        if (shot.open(QIODevice::WriteOnly)) shot.write("#usda 1.0\n(\n    subLayers = [@./anim.usda@]\n)\ndef \"Chair\" {}\n");
    }
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr other = stages.createStage();
    const StageRefPtr stage = stages.openStage(dir.filePath(QStringLiteral("shot.usda")).toStdString());
    CHECK(stage, "the stage opens");
    if (!stage) return;
    const SdfLayerHandle anim = SdfLayer::Find(dir.filePath(QStringLiteral("anim.usda")).toStdString());
    stage->setEditTargetLayer(anim);
    stage->usdStage()->DefinePrim(SdfPath("/Walk"));
    stage->setEditTargetLayer(stage->usdStage()->GetRootLayer());
    stage->usdStage()->DefinePrim(SdfPath("/Unsaved"));
    stages.setSelectedPaths(stage, {SdfPath("/Chair")});
    stages.setCurrentStage(stage);

    MainWindow window;
    ads::CDockManager* docks = window.dockManager();
    auto* shown = new OutlinerViewPanel(&stages, stage, undo, QStringLiteral("Shown"), &window);
    auto* hidden = new OutlinerViewPanel(&stages, stage, undo, QStringLiteral("Hidden"), &window);
    auto* elsewhere = new OutlinerViewPanel(&stages, other, undo, QStringLiteral("Elsewhere"), &window);
    docks->addDockWidget(ads::LeftDockWidgetArea, shown);
    docks->addDockWidget(ads::CenterDockWidgetArea, hidden);
    docks->addDockWidget(ads::RightDockWidgetArea, elsewhere);
    window.show();
    hidden->toggleView(false);
    QApplication::processEvents();

    QString error;
    const QString path = dir.filePath(QStringLiteral("out/shot_v2.usda"));
    const StageRefPtr saved = usdcc::usd::saveStageAsAndSwitch(stages, stage, path.toStdString(), &error);
    CHECK(saved && saved != stage, "a new stage: %s", qPrintable(error));
    if (!saved) return;
    CHECK(QFileInfo(QString::fromStdString(saved->usdStage()->GetRootLayer()->GetRealPath())) == QFileInfo(path) &&
              !saved->usdStage()->GetRootLayer()->IsDirty(),
          "on the new file, saved");
    CHECK(std::find(stages.stages().begin(), stages.stages().end(), stage) == stages.stages().end() &&
              stages.stages().size() == 2,
          "in the old stage's place");
    CHECK(shown->currentStage() == saved && hidden->currentStage() == saved && elsewhere->currentStage() == other,
          "its panels, closed ones too, show the new one; others don't change");
    CHECK(stages.currentStage() == saved, "it is current");
    CHECK(stages.selectedPaths(saved) == std::vector<SdfPath>({SdfPath("/Chair")}), "with the selection");
    CHECK(saved->usdStage()->GetPrimAtPath(SdfPath("/Unsaved")) && saved->usdStage()->GetPrimAtPath(SdfPath("/Walk")),
          "the root's unsaved edit, and the sublayer's, still unsaved");
    CHECK(anim && anim->IsDirty() && saved->usdStage()->HasLocalLayer(anim), "in the same sublayer");

    // Its own file: a plain save, the same stage.
    saved->usdStage()->DefinePrim(SdfPath("/More"));
    CHECK(usdcc::usd::saveStageAsAndSwitch(stages, saved, path.toStdString(), &error) == saved &&
              !saved->usdStage()->GetRootLayer()->IsDirty(),
          "its own file: saved in place");
}

// Panels that delete widgets of theirs as they switch: Save Stage As goes on to the next
// panel without touching those. Reading a deleted widget crashes for certain only under a
// checking allocator (Guard Malloc, AddressSanitizer).
USDCC_TEST(save_stage_as_with_panels_that_delete_widgets) {
    TestMode testMode;
    QTemporaryDir settings;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       settings.filePath(QStringLiteral("ui.ini")));
    QTemporaryDir dir;
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    QWidget window;
    QList<RebuildingPanel*> panels;
    for (int i = 0; i < 4; ++i) panels.append(new RebuildingPanel(&stages, stage, &window));

    QString error;
    const StageRefPtr saved =
        usdcc::usd::saveStageAsAndSwitch(stages, stage, dir.filePath(QStringLiteral("shot.usda")).toStdString(), &error);
    CHECK(saved && saved != stage, "a new stage: %s", qPrintable(error));
    CHECK(std::all_of(panels.begin(), panels.end(), [&](const auto* panel) { return panel->currentStage() == saved; }),
          "every panel shows it");
}

USDCC_TEST(asset_environment_switches_by_reopening) {
    using usdcc::usd::AssetEnvironmentButton;
    QTemporaryDir dir;
    {
        QFile anim(dir.filePath(QStringLiteral("anim.usda")));
        if (anim.open(QIODevice::WriteOnly)) anim.write("#usda 1.0\n");
        QFile shot(dir.filePath(QStringLiteral("shot.usda")));
        if (shot.open(QIODevice::WriteOnly)) shot.write("#usda 1.0\n(\n    subLayers = [@./anim.usda@]\n)\ndef \"Chair\" {}\n");
    }
    usdcc::assets::setDefaultConfig(usdcc::assets::Config::parse(R"({
        "environment": "prod",
        "endpoints": { "a": { "scheme": "webdav", "url": "https://a.invalid" } },
        "environments": { "prod": { "webdav": { "studio": ["a"] } }, "test": { "webdav": { "studio": ["a"] } } }
    })")
                                        .value);
    StageManager stages;
    auto undo = std::make_shared<UndoManager>();
    const StageRefPtr stage = stages.openStage(dir.filePath(QStringLiteral("shot.usda")).toStdString());
    const StageRefPtr memory = stages.createStage();
    CHECK(stage && memory, "the stages open");
    if (!stage || !memory) return;
    CHECK(usdcc::usd::stageAssetEnvironment(stage->usdStage()) == "prod" &&
              usdcc::usd::stageAssetEnvironment(memory->usdStage()) == "prod",
          "in the default environment, one in memory too");
    memory->usdStage()->DefinePrim(SdfPath("/Made"));
    const SdfLayerHandle anim = SdfLayer::Find(dir.filePath(QStringLiteral("anim.usda")).toStdString());
    stage->setEditTargetLayer(anim);
    stage->usdStage()->DefinePrim(SdfPath("/Walk"));
    stages.setSelectedPaths(stage, {SdfPath("/Chair")});
    stages.setCurrentStage(stage);

    // Not a MainWindow: one made here leaves the UI scale's later tests failing.
    QWidget window;
    ads::CDockManager docks(&window);
    AssetEnvironmentButton button(&stages, &window);
    CHECK(button.text() == QStringLiteral("prod") && !button.property("attention").toBool(), "the button says which");

    int asked = 0;
    auto answer = AssetEnvironmentButton::Answer::Cancel;
    button.ask = [&](const QString&) {
        ++asked;
        return answer;
    };
    button.pick("test", {stage});
    CHECK(asked == 1 && stage->pendingAssetEnvironment().empty(), "Cancel changes nothing");
    answer = AssetEnvironmentButton::Answer::Later;
    button.pick("test", {stage});
    CHECK(stage->pendingAssetEnvironment() == "test" && usdcc::usd::stageAssetEnvironment(stage->usdStage()) == "prod",
          "Later keeps it in the one it has");
    CHECK(button.text() == QStringLiteral("prod \u2192 test") && button.property("attention").toBool(), "which the button shows: %s",
          qPrintable(button.text()));
    const QJsonObject session = usdcc::usd::session_stages::capture(stages, stage);
    {
        const UsdStageRefPtr restored = usdcc::usd::session_stages::open(session);
        CHECK(restored && usdcc::usd::stageAssetEnvironment(restored) == "test", "a session restores it in the pending one");
    }
    button.pick("prod", {stage});
    CHECK(asked == 2 && stage->pendingAssetEnvironment().empty(), "picking its own undoes it, with no question");

    answer = AssetEnvironmentButton::Answer::Reload;
    button.pick("test", {stage, memory});
    CHECK(asked == 3, "asked once for both");
    // Opened on a worker, one after the other, with a window that can cancel meanwhile.
    const auto isOpen = [&stages](const StageRefPtr& which) {
        return std::find(stages.stages().begin(), stages.stages().end(), which) != stages.stages().end();
    };
    CHECK(QTest::qWaitFor([&] { return !isOpen(stage) && !isOpen(memory); }, 20000), "both reopened");
    CHECK(stages.stages().size() == 2, "each in the old one's place");
    const StageRefPtr now = stages.currentStage();
    CHECK(now && now != stage && usdcc::usd::stageAssetEnvironment(now->usdStage()) == "test" &&
              now->pendingAssetEnvironment().empty(),
          "reopened in it, and current");
    CHECK(stages.selectedPaths(now) == std::vector<SdfPath>({SdfPath("/Chair")}), "with its selection");
    CHECK(now->editTargetLayer() == anim && anim->IsDirty() && now->usdStage()->GetPrimAtPath(SdfPath("/Walk")),
          "its edit target, and the unsaved edit in the same layer");
    const StageRefPtr other = stages.stages()[0] == now ? stages.stages()[1] : stages.stages()[0];
    CHECK(usdcc::usd::stageAssetEnvironment(other->usdStage()) == "test" && other->usdStage()->GetPrimAtPath(SdfPath("/Made")),
          "the one in memory with what's in it");

    QString error;
    usdcc::usd::setAssetFolderFile(dir.filePath(QStringLiteral("folders.json")).toStdString());
    const std::string root = now->usdStage()->GetRootLayer()->GetIdentifier();
    const auto item = [&button](const QString& text) -> QAction* {
        button.fillMenu();
        for (QAction* action : button.environmentMenu()->actions()) {
            if (action->text() == text) return action;
        }
        return nullptr;
    };
    CHECK(usdcc::usd::rememberedEnvironment(root).empty(), "switching remembers nothing by itself");
    CHECK(item(QStringLiteral("Use test for This Folder")), "it's offered");
    item(QStringLiteral("Use test for This Folder"))->trigger();
    CHECK(usdcc::usd::rememberedEnvironment(root) == "test" && button.toolTip().contains(QStringLiteral("folder")),
          "remembered when asked, and said");
    CHECK(item(QStringLiteral("Forget test for This Folder")) && !item(QStringLiteral("Use test for This Folder")), "and to be forgotten");
    item(QStringLiteral("Forget test for This Folder"))->trigger();
    CHECK(usdcc::usd::rememberedEnvironment(root).empty(), "which it is");
    usdcc::usd::setAssetFolderFile({});
    StageRefPtr reopened = now;
    const auto answered = [&](const StageRefPtr& newStage, const QString& why) {
        reopened = newStage;
        error = why;
    };
    usdcc::usd::reopenInEnvironment(stages, now, "nowhere", nullptr, answered);
    CHECK(!reopened && !error.isEmpty() && stages.currentStage() == now, "an unknown environment leaves it alone, said at once");
    usdcc::usd::setReopenGuard([](const StageRefPtr&) { return QStringLiteral("shared"); });
    reopened = now;
    usdcc::usd::reopenInEnvironment(stages, now, "prod", nullptr, answered);
    CHECK(!reopened && error == QStringLiteral("shared"), "nor is one that's shared reopened");
    CHECK(!item(QStringLiteral("prod"))->isEnabled() && item(QStringLiteral("shared")), "its menu says why, and switches nothing");
    const int before = asked;
    button.pick("prod", {now});
    CHECK(asked == before && now->pendingAssetEnvironment().empty(), "nor is it asked about, or kept for later");
    usdcc::usd::setReopenGuard({});

    // Save As goes on in the environment it's in; what's pending stays to come.
    now->setPendingAssetEnvironment("prod");
    const StageRefPtr saved =
        usdcc::usd::saveStageAsAndSwitch(stages, now, dir.filePath(QStringLiteral("v2.usda")).toStdString(), &error);
    CHECK(saved && usdcc::usd::stageAssetEnvironment(saved->usdStage()) == "test" && saved->pendingAssetEnvironment() == "prod",
          "Save Stage As doesn't switch it");
    usdcc::assets::useDefaultConfigFile();
}
