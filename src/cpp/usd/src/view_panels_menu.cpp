#include "usdcc/usd/view_panels_menu.h"

#include "usdcc/ui/view_panel.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_names.h"

#include <DockManager.h>
#include <DockWidget.h>

#include <QAction>
#include <QCollator>
#include <QHash>
#include <QPointer>

#include <algorithm>
#include <string>
#include <vector>

namespace usdcc::usd {

namespace {

// The panels of type `id` (ViewPanelRegistry::kTypeProperty) that aren't closed.
std::vector<usdcc::ui::ViewPanel*> openPanelsOfType(ads::CDockManager* dockManager, const QString& id) {
    std::vector<usdcc::ui::ViewPanel*> panels;
    for (ads::CDockWidget* dockWidget : dockManager->dockWidgetsMap()) {
        auto* panel = qobject_cast<usdcc::ui::ViewPanel*>(dockWidget);
        if (panel && !panel->isClosed() && panel->property(usdcc::ui::ViewPanelRegistry::kTypeProperty).toString() == id) {
            panels.push_back(panel);
        }
    }
    return panels;
}

// Shows `stage` in it, if given, then brings it to the front.
void bringToFront(ads::CDockManager* dockManager, usdcc::ui::ViewPanel* panel, const StageRefPtr& stage) {
    // Gone or closed since the menu was built: nothing to bring.
    if (!panel || panel->isClosed()) return;
    if (stage && panel->currentStage() != stage) {
        // As picking the stage in its dropdown: it stops following the current stage.
        panel->setFollowsCurrentStage(false);
        panel->setStage(stage);
    }
    panel->raise();  // its tab current, or its floating window raised
    dockManager->setDockWidgetFocused(panel);
}

}  // namespace

void addViewPanelTypeMenus(QMenu* menu, StageManager* stageManager, const usdcc::ui::ViewPanelRegistry* panelTypes,
                           ads::CDockManager* dockManager, QWidget* window, const StageRefPtr& stage) {
    const std::vector<StageRefPtr>& stages = stageManager->stages();
    const std::vector<std::string> names = shortStageNames(stages);
    const auto nameOf = [&stages, &names](const StageRefPtr& shown) {
        const auto it = std::find(stages.begin(), stages.end(), shown);
        return shown && it != stages.end() ? QString::fromStdString(names[it - stages.begin()])
                                           : QObject::tr("no stage");
    };
    const QString stageName = stage ? nameOf(stage) : QString();
    // Alphabetical, as the user reads them: case-insensitive, "Viewport 2" before "Viewport 10".
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);
    const auto stageIndex = [&stages](const StageRefPtr& shown) {
        return std::find(stages.begin(), stages.end(), shown) - stages.begin();
    };

    std::vector<const usdcc::ui::ViewPanelRegistry::Entry*> types;
    for (const usdcc::ui::ViewPanelRegistry::Entry& type : panelTypes->entries()) {
        if (type.listedInMenu) types.push_back(&type);
    }
    std::stable_sort(types.begin(), types.end(), [&collator](const auto* a, const auto* b) {
        return collator.compare(a->displayName, b->displayName) < 0;
    });

    for (const usdcc::ui::ViewPanelRegistry::Entry* typeEntry : types) {
        const usdcc::ui::ViewPanelRegistry::Entry& type = *typeEntry;
        QMenu* typeMenu = menu->addMenu(type.displayName);
        typeMenu->setObjectName(QStringLiteral("views.%1").arg(type.id));

        // By title, then by the stage shown in the order the stages were opened.
        std::vector<usdcc::ui::ViewPanel*> panels = openPanelsOfType(dockManager, type.id);
        std::stable_sort(panels.begin(), panels.end(), [&collator, &stageIndex](const auto* a, const auto* b) {
            if (const int order = collator.compare(a->windowTitle(), b->windowTitle()); order != 0) return order < 0;
            return stageIndex(a->currentStage()) < stageIndex(b->currentStage());
        });
        QHash<QString, int> seen;
        for (usdcc::ui::ViewPanel* panel : panels) {
            const StageRefPtr& shown = panel->currentStage();
            const QString shownName = nameOf(shown);
            QString title = panel->windowTitle();
            if (const int count = ++seen[title + QLatin1Char('\n') + shownName]; count > 1) {
                title += QStringLiteral(" %1").arg(count);
            }
            QAction* action = typeMenu->addAction(QStringLiteral("%1 (%2)").arg(title, shownName));
            action->setObjectName(QStringLiteral("openPanel"));
            action->setStatusTip(!stage || shown == stage
                                     ? QObject::tr("Bring this %1 to the front").arg(type.displayName)
                                     : QObject::tr("Bring this %1 to the front, showing %2").arg(type.displayName, stageName));
            const QPointer<usdcc::ui::ViewPanel> guarded(panel);
            if (stage) {
                QObject::connect(action, &QAction::triggered, menu,
                                 whileStageLives(stage, [dockManager, guarded](const StageRefPtr& alive) {
                                     bringToFront(dockManager, guarded, alive);
                                 }));
            } else {
                QObject::connect(action, &QAction::triggered, menu,
                                 [dockManager, guarded]() { bringToFront(dockManager, guarded, nullptr); });
            }
        }
        if (!typeMenu->isEmpty()) typeMenu->addSeparator();

        QAction* create = typeMenu->addAction(QObject::tr("Create &New"));
        create->setObjectName(QStringLiteral("createNew"));
        create->setStatusTip(stage ? QObject::tr("Open a new %1 showing %2").arg(type.displayName, stageName)
                                   : QObject::tr("Open a new %1 showing the current stage").arg(type.displayName));
        const QString id = type.id;
        if (stage) {
            QObject::connect(create, &QAction::triggered, menu,
                             whileStageLives(stage, [panelTypes, dockManager, window, id](const StageRefPtr& alive) {
                                 panelTypes->open(id, alive, dockManager, window);
                             }));
        } else {
            QObject::connect(create, &QAction::triggered, menu, [stageManager, panelTypes, dockManager, window, id]() {
                panelTypes->open(id, stageManager->currentStage(), dockManager, window);
            });
        }
    }
}

ViewPanelsMenu::ViewPanelsMenu(StageManager* stageManager, const usdcc::ui::ViewPanelRegistry* panelTypes,
                               ads::CDockManager* dockManager, QWidget* window, QWidget* parent)
    : QMenu(tr("&View Panels"), parent ? parent : window),
      m_stageManager(stageManager),
      m_panelTypes(panelTypes),
      m_dockManager(dockManager),
      m_window(window) {
    setObjectName(QStringLiteral("viewPanelsMenu"));
    setToolTipsVisible(true);
    connect(this, &QMenu::aboutToShow, this, &ViewPanelsMenu::rebuild);
    rebuild();
}

void ViewPanelsMenu::rebuild() {
    // clear() deletes only the actions; the submenus addMenu() made are this
    // menu's children and would pile up.
    for (QMenu* typeMenu : findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly)) typeMenu->deleteLater();
    clear();
    addViewPanelTypeMenus(this, m_stageManager, m_panelTypes, m_dockManager, m_window);
    // Until a type is registered: macOS leaves an empty menu out.
    if (isEmpty()) addAction(tr("No view panel types"))->setEnabled(false);
}

}  // namespace usdcc::usd
