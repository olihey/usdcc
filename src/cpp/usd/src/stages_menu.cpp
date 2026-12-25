#include "usdcc/usd/stages_menu.h"

#include "usdcc/ui/view_panel.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/ui/workspace_controller.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/close_stage_dialog.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/stage_diff_view_panel.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_names.h"
#include "usdcc/usd/view_panels_menu.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <DockManager.h>
#include <DockWidget.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>

#include <string>
#include <vector>

namespace usdcc::usd {

StagesMenu::StagesMenu(StageManager* stageManager, const usdcc::ui::ViewPanelRegistry* panelTypes,
                       ads::CDockManager* dockManager, QWidget* window)
    : QMenu(tr("&Stages"), window),
      m_stageManager(stageManager),
      m_panelTypes(panelTypes),
      m_dockManager(dockManager),
      m_window(window) {
    setToolTipsVisible(true);
    connect(this, &QMenu::aboutToShow, this, &StagesMenu::rebuild);
    // Until then: macOS leaves an empty menu out of its menu bar.
    addAction(tr("No stages open"))->setEnabled(false);
}

void StagesMenu::rebuild() {
    // clear() deletes only the actions; the submenus addMenu() made are this
    // menu's children and would pile up.
    for (QMenu* stageMenu : findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly)) {
        stageMenu->deleteLater();
    }
    clear();
    const auto& stages = m_stageManager->stages();
    if (stages.empty()) {
        addAction(tr("No stages open"))->setEnabled(false);
        return;
    }

    const std::vector<std::string> names = shortStageNames(stages);
    for (std::size_t i = 0; i < stages.size(); ++i) {
        const StageRefPtr stage = stages[i];
        const QString name = QString::fromStdString(names[i]);
        QMenu* stageMenu = addMenu(name);
        stageMenu->menuAction()->setToolTip(QString::fromStdString(stage->usdStage()->GetRootLayer()->GetIdentifier()));

        QAction* makeCurrent = stageMenu->addAction(tr("Make &Current"));
        makeCurrent->setObjectName(QStringLiteral("makeCurrent"));
        makeCurrent->setStatusTip(tr("Show %1 in every panel on screen, and make it the current stage").arg(name));
        connect(makeCurrent, &QAction::triggered, this,
                whileStageLives(stage, [this](const StageRefPtr& alive) { makeCurrentEverywhere(alive); }));

        // Queued, as Close Stage below: a message box or file dialog doesn't run inside the menu.
        QAction* save = stageMenu->addAction(tr("&Save Stage"));
        save->setObjectName(QStringLiteral("saveStage"));
        save->setStatusTip(tr("Save every layer of %1 that has unsaved changes").arg(name));
        save->setEnabled(stageHasUnsavedLayers(stage));
        connect(save, &QAction::triggered, this, whileStageLives(stage, [this](const StageRefPtr& alive) {
                    QMetaObject::invokeMethod(
                        this, [this, alive]() { saveStageInteractively(alive, m_window); }, Qt::QueuedConnection);
                }));
        QAction* saveAs = stageMenu->addAction(tr("Save Stage &As..."));
        saveAs->setObjectName(QStringLiteral("saveStageAs"));
        saveAs->setStatusTip(tr("Save %1 to another file, and go on in that file").arg(name));
        connect(saveAs, &QAction::triggered, this, whileStageLives(stage, [this](const StageRefPtr& alive) {
                    QMetaObject::invokeMethod(
                        this, [this, alive]() { saveStageAsInteractively(*m_stageManager, alive, m_window); },
                        Qt::QueuedConnection);
                }));
        // The root layer's file, as the Layer Editor's Copy Path gives it; none for a stage
        // that was never saved. The menu is rebuilt on each show, so it follows Save Stage As.
        const std::string& realPath = stage->usdStage()->GetRootLayer()->GetRealPath();
        const QString path = realPath.empty() ? QString() : displayPath(QString::fromStdString(realPath));
        QAction* copyPath = stageMenu->addAction(tr("Copy &Path"));
        copyPath->setObjectName(QStringLiteral("copyPath"));
        copyPath->setStatusTip(tr("Copy the path of %1's file to the clipboard").arg(name));
        copyPath->setEnabled(!path.isEmpty());
        connect(copyPath, &QAction::triggered, this, [path]() { QApplication::clipboard()->setText(path); });

        // The Stage Diff panel (docs/in-progress/STAGE_DIFF.md §6.1): with another open stage, or a
        // file.
        if (StageDiffViewPanel::canShow()) {
            QMenu* compare = stageMenu->addMenu(tr("Compare &With"));
            compare->setObjectName(QStringLiteral("compareWith"));
            for (std::size_t j = 0; j < stages.size(); ++j) {
                if (j == i) continue;
                QAction* other = compare->addAction(QString::fromStdString(names[j]));
                other->setStatusTip(tr("Show what is different between %1 and %2").arg(name, QString::fromStdString(names[j])));
                connect(other, &QAction::triggered, this,
                        whileStageLives(stage, [weakOther = std::weak_ptr<Stage>(stages[j])](const StageRefPtr& alive) {
                            if (const StageRefPtr otherAlive = weakOther.lock()) StageDiffViewPanel::show(alive, otherAlive);
                        }));
            }
            if (stages.size() > 1) compare->addSeparator();
            QAction* file = compare->addAction(tr("&File..."));
            file->setObjectName(QStringLiteral("compareWithFile"));
            file->setStatusTip(tr("Show what is different between %1 and a file").arg(name));
            connect(file, &QAction::triggered, this, whileStageLives(stage, [this](const StageRefPtr& alive) {
                        QMetaObject::invokeMethod(
                            this, [this, alive]() { StageDiffViewPanel::showWithFile(alive, m_window); }, Qt::QueuedConnection);
                    }));
            QAction* saved = compare->addAction(tr("&Saved File"));
            saved->setObjectName(QStringLiteral("compareWithSaved"));
            saved->setStatusTip(tr("Show what changed in %1's root layer since it was saved").arg(name));
            saved->setEnabled(!realPath.empty());
            connect(saved, &QAction::triggered, this, whileStageLives(stage, [this](const StageRefPtr& alive) {
                        QMetaObject::invokeMethod(
                            this, [this, alive]() { StageDiffViewPanel::showWithSaved(alive, m_window); }, Qt::QueuedConnection);
                    }));
        }
        stageMenu->addSeparator();

        if (m_workspaces) {
            QMenu* workspaces = stageMenu->addMenu(tr("&Workspace"));
            workspaces->setObjectName(QStringLiteral("workspaces"));
            workspaces->setToolTipsVisible(true);
            // With this stage current, so its viewport goes in front and the other
            // panels show it. A check on the active workspace only for the current stage.
            const bool isCurrent = m_stageManager->currentStage() == stage;
            m_workspaces->addWorkspaceActions(
                workspaces, whileStageLives(stage, [this](const StageRefPtr& alive) { m_stageManager->setCurrentStage(alive); }),
                isCurrent);
        }

        QMenu* views = stageMenu->addMenu(tr("&Views"));
        views->setObjectName(QStringLiteral("views"));
        addViewPanelTypeMenus(views, m_stageManager, m_panelTypes, m_dockManager, m_window, stage);

        stageMenu->addSeparator();
        QAction* close = stageMenu->addAction(tr("&Close Stage..."));
        connect(close, &QAction::triggered, this, whileStageLives(stage, [this](const StageRefPtr& alive) {
                    // Queued: the dialog must not run from inside the menu's own event
                    // handling, and the stage is held by value until it does.
                    QMetaObject::invokeMethod(
                        this, [this, alive]() { closeStageInteractively(m_stageManager, alive, m_window); },
                        Qt::QueuedConnection);
                }));
    }
}

void StagesMenu::makeCurrentEverywhere(const StageRefPtr& stage) {
    usdcc::usd::makeCurrentEverywhere(m_stageManager, m_dockManager, stage);
}

void makeCurrentEverywhere(StageManager* stageManager, ads::CDockManager* dockManager, const StageRefPtr& stage) {
    // Current before the panels show it: the focused one would otherwise count as having
    // made it current (ViewPanel::displacedStage()).
    stageManager->setCurrentStage(stage);
    // The panels on screen: open, and the tab in front (a tab behind another,
    // or a closed panel, isn't visible).
    for (ads::CDockWidget* dockWidget : dockManager->dockWidgetsMap()) {
        auto* panel = qobject_cast<usdcc::ui::ViewPanel*>(dockWidget);
        if (panel && !panel->isClosed() && panel->isVisible()) panel->setStage(stage);
    }
}

}  // namespace usdcc::usd
