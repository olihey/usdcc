#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/stage.h"
#include "usdcc/usd/viewport_target_view_panel.h"

#include <functional>
#include <string>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;

namespace usdcc::usd {

class HydraViewportWindow;
class StageManager;
class ViewportViewPanel;
struct ViewportLayer;

// The Viewport Layers panel (docs/in-progress/VIEWPORT_LAYERS.md §6): the layers over a
// viewport's renderer, to put in order, and what each of them is. Edits apply at once.
class USDCC_USD_UI_API ViewportLayersViewPanel : public ViewportTargetViewPanel {
    Q_OBJECT

public:
    // Its id in the ViewPanelRegistry.
    static constexpr const char* kPanelType = "viewportLayers";

    // Follows the current stage when `stage` is the current one, or null.
    explicit ViewportLayersViewPanel(StageManager* stageManager, StageRefPtr stage,
                                     const QString& title = QStringLiteral("Viewport Layers"), QWidget* parent = nullptr);

    ViewPanel* duplicate(QWidget* parent = nullptr) const override;

    // The app sets it: opens a panel on the stage, which may be null.
    static void setOpenHook(std::function<ViewportLayersViewPanel*(const StageRefPtr&)> open);
    // Brings forward a panel that shows the layers of `viewport`, else sets one that isn't
    // pinned to it, else opens one. Null when there is no panel to show and no hook.
    static ViewportLayersViewPanel* showFor(ViewportViewPanel* viewport);

protected:
    void populateOptionsMenu(QMenu* menu) override;
    void showTarget(const Target& shown) override;

private:
    QWidget* makeEditor(QWidget* parent);
    void connectEditor();

    // The viewport the fields are about, as of the last showTarget(); null once it's gone.
    ViewportViewPanel* shownViewport() const;
    HydraViewportWindow* shownWindow() const;
    // The picked layer's id, empty with the base picked.
    std::string picked() const;
    void pick(const std::string& id);
    void editPicked(const std::function<void(ViewportLayer&)>& edit);
    // `up` places towards the top.
    void move(int up);
    // The layers in the list's order, after a drag in it.
    void takeOrder();
    void fillAddMenu(QMenu* menu);
    void fillPasses();
    // The picked layer in the fields.
    void showPicked();

    int m_viewportId = 0;  // ViewportViewPanel::id(), 0 for none
    QLabel* m_note = nullptr;
    QWidget* m_editor = nullptr;
    QListWidget* m_list = nullptr;
    QPushButton* m_add = nullptr;
    QPushButton* m_remove = nullptr;
    QPushButton* m_up = nullptr;
    QPushButton* m_down = nullptr;
    QLineEdit* m_name = nullptr;
    QComboBox* m_renderer = nullptr;
    QComboBox* m_shading = nullptr;
    QComboBox* m_pass = nullptr;
    QComboBox* m_blend = nullptr;
    QDoubleSpinBox* m_opacity = nullptr;
    QComboBox* m_scale = nullptr;
    QCheckBox* m_wait = nullptr;
    QPushButton* m_settings = nullptr;
};

}  // namespace usdcc::usd
