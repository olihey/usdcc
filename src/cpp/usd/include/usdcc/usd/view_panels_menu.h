#pragma once

#include "usdcc/core/export.h"
#include "usdcc/usd/stage.h"

#include <QMenu>

namespace ads {
class CDockManager;
}

namespace usdcc::ui {
class ViewPanelRegistry;
}

namespace usdcc::usd {

class StageManager;

// Fills `menu` with a submenu per registered ViewPanel type (objectName "views.<id>"),
// alphabetical: the open panels of that type, each as "<title> (<its stage>)" (a second
// one alike as "<title> 2 (<its stage>)"), alphabetical by title and then in the order
// their stages were opened, and below them "Create New".
//
// With a `stage` (Stages > a stage > Views): picking a panel brings it to the front
// switched to `stage`, if it showed another, and Create New opens one showing `stage`.
// They hold `stage` weakly: once it has closed, they do nothing.
// Without (View > View Panels): picking a panel brings it to the front as it is, and
// Create New opens one showing the current stage at the time.
//
// The actions are children of `menu`; `stageManager`, `panelTypes` and `dockManager`
// must outlive it. `window` parents the new panels.
USDCC_USD_UI_API void addViewPanelTypeMenus(QMenu* menu, StageManager* stageManager,
                                            const usdcc::ui::ViewPanelRegistry* panelTypes,
                                            ads::CDockManager* dockManager, QWidget* window,
                                            const StageRefPtr& stage = {});

// View > View Panels: addViewPanelTypeMenus() without a stage, rebuilt each time it opens.
class USDCC_USD_UI_API ViewPanelsMenu : public QMenu {
    Q_OBJECT

public:
    ViewPanelsMenu(StageManager* stageManager, const usdcc::ui::ViewPanelRegistry* panelTypes,
                   ads::CDockManager* dockManager, QWidget* window, QWidget* parent = nullptr);

private:
    void rebuild();

    StageManager* m_stageManager;
    const usdcc::ui::ViewPanelRegistry* m_panelTypes;
    ads::CDockManager* m_dockManager;
    QWidget* m_window;
};

}  // namespace usdcc::usd
