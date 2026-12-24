#include "usdcc/ui/current_stage_tracker.h"

#include "usdcc/ui/view_panel.h"

#include <DockManager.h>
#include <DockWidget.h>

#include <QScopedValueRollback>

namespace usdcc::ui {

CurrentStageTracker::CurrentStageTracker(ads::CDockManager* dockManager, usdcc::usd::StageManager* stageManager,
                                         QObject* parent)
    : QObject(parent), m_dockManager(dockManager), m_stageManager(stageManager) {
    connect(dockManager, &ads::CDockManager::focusedDockWidgetChanged, this, &CurrentStageTracker::onFocusChanged);
    // Runs before StageManager's own fallback to the first open stage, which
    // it then skips, since the closed stage is no longer current.
    m_stageClosedConnection = stageManager->stageClosed.connect([this](const usdcc::usd::StageRefPtr& closed) {
        if (m_stageManager->currentStage() != closed || !m_focused) return;
        const usdcc::usd::StageRefPtr& focusedStage = m_focused->currentStage();
        if (focusedStage && focusedStage != closed) m_stageManager->setCurrentStage(focusedStage);
    });
    m_currentStageConnection = stageManager->currentStageChanged.connect([this](const usdcc::usd::StageRefPtr&) {
        if (m_focused && !m_makingCurrent) m_focused->setDisplacedStage(nullptr);
    });
    follow(qobject_cast<ViewPanel*>(dockManager->focusedDockWidget()));
}

void CurrentStageTracker::onFocusChanged(ads::CDockWidget* old, ads::CDockWidget* now) {
    auto* panel = qobject_cast<ViewPanel*>(now);
    if (!panel || panel == m_focused) return;
    // The keyboard focus moved into the panel's Stage dropdown, which ADS takes for the
    // panel's. Following it here would make the panel's stage current before an entry is
    // picked, and Follow Current Stage would then follow the panel's own stage. So ADS's
    // focus goes back to where it was, and the panel is followed once an entry is picked.
    // Anything else done in the panel moves ADS's focus to it again, as ever.
    if (old && old != now && panel->stageDropdownTakingFocus()) {
        disconnect(m_pickedConnection);
        m_pickedConnection = connect(panel, &ViewPanel::stagePicked, this, [this, panel]() {
            follow(panel);
            m_dockManager->setDockWidgetFocused(panel);
        });
        m_dockManager->setDockWidgetFocused(old);
        return;
    }
    follow(panel);
}

void CurrentStageTracker::follow(ViewPanel* panel) {
    if (!panel || panel == m_focused) return;
    disconnect(m_focusedStageConnection);
    if (m_focused) m_focused->setDisplacedStage(nullptr);
    m_focused = panel;
    m_focusedStageConnection = connect(panel, &ViewPanel::stageChanged, this, &CurrentStageTracker::makeCurrent);
    makeCurrent(panel->currentStage());
}

void CurrentStageTracker::makeCurrent(const usdcc::usd::StageRefPtr& stage) {
    const usdcc::usd::StageRefPtr before = m_stageManager->currentStage();
    if (!stage || stage == before) return;  // a panel with no stage keeps the current one
    {
        const QScopedValueRollback making(m_makingCurrent, true);
        m_stageManager->setCurrentStage(stage);
    }
    if (!m_focused) return;
    // A panel switched from stage to stage took over from the one current before the first.
    const usdcc::usd::StageRefPtr displaced = m_focused->displacedStage();
    if (!displaced) {
        m_focused->setDisplacedStage(before);
    } else if (displaced == stage) {
        m_focused->setDisplacedStage(nullptr);
    }
}

}  // namespace usdcc::ui
