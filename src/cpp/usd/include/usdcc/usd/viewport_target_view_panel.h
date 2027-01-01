#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/stage.h"

#include <QString>

#include <functional>
#include <set>
#include <string>
#include <vector>

class QComboBox;
class QHBoxLayout;
struct QMetaObject;

namespace usdcc::usd {

class StageManager;
class ViewportViewPanel;

// A panel about a viewport (docs/done/VIEWPORT_DISPLAY.md §7), or about one of its layers: the
// base of the Viewport Renderer and the Viewport Layers panel.
//
// Its Showing list says which: the viewport of its stage used last, or a viewport or a layer
// picked there, which it stays on.
class USDCC_USD_UI_API ViewportTargetViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    // A viewport by ViewportViewPanel::id(), and one of its layers by id.
    struct Target {
        int viewport = 0;   // 0: none, or as a choice, the one used last
        std::string layer;  // empty: the viewport itself
        bool operator==(const Target&) const = default;
    };

    ~ViewportTargetViewPanel() override;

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

protected:
    // What Showing lists.
    enum class Offers {
        Viewports,
        ViewportsAndLayers
    };

    ViewportTargetViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title, Offers offers, QWidget* parent);

    // Adds the Showing list to the toolbar, after addPanelControls(). Once, before start().
    void addShowing(QHBoxLayout* toolbarLayout, const QString& objectName, const QString& toolTip);
    // The last call of a subclass's constructor. The panel follows the current stage from here
    // when its stage is the current one, or null.
    void start();
    // Shows what `other` does, the same way: for duplicate().
    void takeTargetOf(const ViewportTargetViewPanel& other);

    // Fills the panel's content.
    virtual void showTarget(const Target& shown) = 0;
    // Called once for every viewport there is, to connect to more of it than its layers.
    virtual void watchViewport(ViewportViewPanel* /*viewport*/) {}

    // Brings forward a panel of `type` that shows `wanted` already, else sets one that isn't
    // pinned to it, else the one `open` makes. Null without any.
    using OpenHook = std::function<ViewportTargetViewPanel*(const StageRefPtr&)>;
    static ViewportTargetViewPanel* bringForward(const QMetaObject& type, const Target& wanted, const OpenHook& open);

    void onStageChanged(const StageRefPtr& stage) override;
    void refreshContent() override { refresh(); }
    // One that was picked says which stage it shows.
    bool adoptsOpenedStage() const override { return m_choice.viewport == 0; }

private:
    // The viewport picked, while it exists and is open.
    ViewportViewPanel* chosenViewport() const;
    // Back to the one used last, and to following the current stage if it did before.
    void unpin();
    // Hears of every viewport there is.
    void watchViewports();
    // A viewport came, went, was used, or switched stage or renderer.
    void onViewportsChanged();
    void refreshChoices();

    const Offers m_offers;
    QComboBox* m_showing = nullptr;
    Target m_choice;
    Target m_shown;           // as of the last refresh()
    bool m_followed = false;  // the current stage, before a viewport was picked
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
