#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_manager.h"

#include <QObject>
#include <QPointer>

namespace ads {
class CDockManager;
class CDockWidget;
}  // namespace ads

namespace usdcc::ui {

class ViewPanel;

// Makes StageManager's current stage the stage of the view panel that last
// had focus (docs/done/CURRENT_STAGE.md §2): a panel gaining focus (ADS's
// focusedDockWidgetChanged) or the focused panel switching stages makes its
// stage current. Focus anywhere else, or on a panel with no stage, keeps the
// current stage. When the current stage is closed, the focused panel's stage
// (if it has another) takes over before StageManager falls back to the first
// open one.
//
// A panel's Stage dropdown is the exception: opening it moves the keyboard focus into the
// panel, but the panel counts as focused only once an entry is picked. Until then the
// focus stays with the panel that had it, so Follow Current Stage, picked in a panel that
// shows another stage, switches it to the stage that was current.
//
// The focused panel is told which stage its own took over from
// (ViewPanel::setDisplacedStage()), until the focus moves to another panel or something
// else changes the current stage.
class USDCC_UI_API CurrentStageTracker : public QObject {
    Q_OBJECT

public:
    CurrentStageTracker(ads::CDockManager* dockManager, usdcc::usd::StageManager* stageManager,
                        QObject* parent = nullptr);

    ViewPanel* focusedPanel() const { return m_focused; }

private:
    void onFocusChanged(ads::CDockWidget* old, ads::CDockWidget* now);
    void follow(ViewPanel* panel);
    // Makes the focused panel's `stage` current.
    void makeCurrent(const usdcc::usd::StageRefPtr& stage);

    ads::CDockManager* m_dockManager;
    usdcc::usd::StageManager* m_stageManager;
    QPointer<ViewPanel> m_focused;
    bool m_makingCurrent = false;  // the current stage changes because of the focused panel
    QMetaObject::Connection m_focusedStageConnection;
    // To the panel whose Stage dropdown last took the focus without the panel being followed.
    QMetaObject::Connection m_pickedConnection;
    usdcc::core::Signal<usdcc::usd::StageRefPtr>::Connection m_stageClosedConnection;
    usdcc::core::Signal<usdcc::usd::StageRefPtr>::Connection m_currentStageConnection;
};

}  // namespace usdcc::ui
