#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/stage.h"
#include "usdcc/usd/viewport_target_view_panel.h"

#include <pxr/base/tf/token.h>

#include <functional>
#include <string>
#include <vector>

class QScrollArea;

namespace usdcc::usd {

class StageManager;
class ViewportViewPanel;

// The Viewport Renderer panel (docs/done/VIEWPORT_DISPLAY.md §7): the settings of a viewport's
// render delegate, or of one of its layers' (docs/in-progress/VIEWPORT_LAYERS.md §6), each with a
// Reset button, enabled while it's overridden, that drops the override. Edits apply at once.
// The settings of a renderer with hints are in a collapsible section per group
// (docs/done/RENDERER_HINTS.md §4).
class USDCC_USD_UI_API ViewportRendererViewPanel : public ViewportTargetViewPanel {
    Q_OBJECT

public:
    // Its id in the ViewPanelRegistry.
    static constexpr const char* kPanelType = "viewportRenderer";

    // Follows the current stage when `stage` is the current one, or null.
    explicit ViewportRendererViewPanel(StageManager* stageManager, StageRefPtr stage,
                                       const QString& title = QStringLiteral("Viewport Renderer"), QWidget* parent = nullptr);

    ViewPanel* duplicate(QWidget* parent = nullptr) const override;

    // The app sets it: opens a panel on the stage, which may be null.
    static void setOpenHook(std::function<ViewportRendererViewPanel*(const StageRefPtr&)> open);
    // Brings forward a panel that shows `layer` of `viewport` (empty: its own renderer), else
    // sets one that isn't pinned to it, else opens one. Null when there is no such layer, or
    // no panel to show and no hook.
    static ViewportRendererViewPanel* showFor(ViewportViewPanel* viewport, const std::string& layer = {});

protected:
    void populateOptionsMenu(QMenu* menu) override;
    void showTarget(const Target& shown) override;
    void watchViewport(ViewportViewPanel* viewport) override;

private:
    void build(const Target& shown);

    QScrollArea* m_scroll = nullptr;
    // What the rows are for, and a row each: shows the value, and enables its Reset button.
    Target m_built;
    PXR_NS::TfToken m_builtRenderer;
    bool m_rebuild = true;  // whatever they are for
    std::vector<std::function<void()>> m_updates;
};

}  // namespace usdcc::usd
