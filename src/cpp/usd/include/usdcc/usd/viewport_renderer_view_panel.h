#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/stage.h"

#include <pxr/base/tf/token.h>

#include <functional>
#include <set>
#include <string>
#include <vector>

class QComboBox;
class QScrollArea;

namespace usdcc::usd {

class StageManager;
class ViewportViewPanel;

// The Viewport Renderer panel (docs/done/VIEWPORT_DISPLAY.md §7): the settings of a viewport's
// render delegate, or of one of its layers' (docs/in-progress/VIEWPORT_LAYERS.md §6), each with a
// Reset button, enabled while it's overridden, that drops the override. Edits apply at once.
// The settings of a renderer with hints are in a collapsible section per group
// (docs/done/RENDERER_HINTS.md §4).
//
// Its Showing list says whose: the viewport of its stage used last, or a viewport or a layer
// picked there, which it stays on.
class USDCC_USD_UI_API ViewportRendererViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    // Its id in the ViewPanelRegistry.
    static constexpr const char* kPanelType = "viewportRenderer";

    // Whose settings: a viewport by ViewportViewPanel::id(), and one of its layers by id.
    struct Target {
        int viewport = 0;   // 0: none, or as a choice, the one used last
        std::string layer;  // empty: the viewport's own renderer
        bool operator==(const Target&) const = default;
    };

    // Follows the current stage when `stage` is the current one, or null.
    explicit ViewportRendererViewPanel(StageManager* stageManager, StageRefPtr stage,
                                       const QString& title = QStringLiteral("Viewport Renderer"), QWidget* parent = nullptr);
    ~ViewportRendererViewPanel() override;

    ViewPanel* duplicate(QWidget* parent = nullptr) const override;
    // What was picked in Showing: the viewport by its objectName, and the layer.
    QJsonObject saveSessionState() const override;
    void restoreSessionState(const QJsonObject& state) override;

    // Stays on `target`, whose viewport's stage becomes the panel's: it stops following the
    // current stage. Without a viewport: the one used last, following the current stage again if
    // it did before. Nothing for a viewport or a layer that isn't there.
    void setTarget(const Target& target);
    // What it shows. A viewport picked and closed gives way to the one used last until it is
    // open again.
    Target target() const;
    // Whether it stays on a viewport that was picked, not on the one used last.
    bool isPinned() const;

    // Shows what target() says now. It does so by itself whenever it can be seen.
    void refresh();

    // The app sets it: opens a panel on the stage, which may be null.
    static void setOpenHook(std::function<ViewportRendererViewPanel*(const StageRefPtr&)> open);
    // Brings forward a panel that shows `layer` of `viewport` (empty: its own renderer), else
    // sets one that isn't pinned to it, else opens one. Null when there is no such layer, or
    // no panel to show and no hook.
    static ViewportRendererViewPanel* showFor(ViewportViewPanel* viewport, const std::string& layer = {});

protected:
    void populateOptionsMenu(QMenu* menu) override;
    void onStageChanged(const StageRefPtr& stage) override;
    void refreshContent() override { refresh(); }
    // One that was picked says which stage it shows.
    bool adoptsOpenedStage() const override { return m_choice.viewport == 0; }

private:
    // The viewport picked, while it exists and is open.
    ViewportViewPanel* chosenViewport() const;
    // Back to the one used last, and to following the current stage if it did before.
    void unpin();
    // Hears of every viewport there is: its layers and its settings.
    void watchViewports();
    // A viewport came, went, was used, or switched stage or renderer.
    void onViewportsChanged();
    void refreshChoices();
    void build(const Target& shown);

    QComboBox* m_showing = nullptr;
    QScrollArea* m_scroll = nullptr;
    Target m_choice;
    bool m_followed = false;  // the current stage, before a viewport was picked
    // What the rows are for, and a row each: shows the value, and enables its Reset button.
    Target m_built;
    PXR_NS::TfToken m_builtRenderer;
    bool m_rebuild = true;  // whatever they are for
    std::vector<std::function<void()>> m_updates;
    // Each entry of Showing, in its order.
    struct Choice {
        Target target;
        QString text;
        bool operator==(const Choice&) const = default;
    };
    std::vector<Choice> m_choices;
    std::set<int> m_watched;  // viewports, by id
    usdcc::core::Signal<>::Connection m_viewportsConnection;
    usdcc::core::Signal<>::Connection m_activeViewportConnection;
};

}  // namespace usdcc::usd
