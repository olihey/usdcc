#pragma once

// The Render Settings view panel (docs/done/FINAL_RENDER.md §5.1): a stage's RenderSettings prim,
// edited through a form, with undo; and its RenderPass prims
// (docs/in-progress/RENDER_PASSES.md §5), each rendered with such settings, in a Pass tab of their
// own while one is shown. The Output tab is UsdRender's and usdcc's own; the Renderer tab is built
// from the chosen renderer's settings, and AOVs lists the first product's RenderVars. Display has
// how Hydra draws: the active viewport's, until the prim sets one for itself (§2.4). At the bottom,
// where the job goes (this instance, peers, which render queue rooms: app state, not the stage's)
// and the Render buttons.

#include "usdcc/core/export.h"
#include "usdcc/core/signal.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/render/final_renderer.h"
#include "usdcc/usd/render/render_settings_form.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>

#include <functional>
#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QToolButton;
class QWidget;

namespace usdcc::usd {
class UndoManager;
}

namespace usdcc::render {

class RenderPassTab;

class USDCC_USD_UI_API RenderSettingsViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    RenderSettingsViewPanel(usdcc::usd::StageManager* stageManager, usdcc::usd::StageRefPtr stage,
                            std::shared_ptr<usdcc::usd::UndoManager> undoManager, const QString& title,
                            QWidget* parent = nullptr);
    ~RenderSettingsViewPanel() override;

    ViewPanel* duplicate(QWidget* parent = nullptr) const override;

    // The RenderSettings prim shown, or empty for none.
    const PXR_NS::SdfPath& settingsPath() const { return m_settingsPath; }
    void setSettingsPath(const PXR_NS::SdfPath& path);
    // The RenderPass prim shown, or empty for none: the full scene. With one, the settings shown
    // are the ones it renders with, and picking others changes the pass.
    const PXR_NS::SdfPath& passPath() const { return m_passPath; }
    void setPassPath(const PXR_NS::SdfPath& path);
    // Makes a pass named `name` that renders with the settings shown, and shows it.
    void createPass(const QString& name);
    RenderPassTab* passTab() const { return m_passTab; }
    // The renderer whose settings the Renderer tab shows.
    std::string rendererId() const;

    // The AOV list's context menu, for `clicked` (null: the empty space): Add AOV with the
    // renderer's AOVs, and Remove the selected ones. A click on an unselected AOV selects it alone.
    void fillAovMenu(QMenu* menu, QListWidgetItem* clicked);

    QJsonObject saveSessionState() const override;
    void restoreSessionState(const QJsonObject& state) override;

protected:
    void populateOptionsMenu(QMenu* menu) override;
    void onStageChanged(const usdcc::usd::StageRefPtr& stage) override;

private:
    void connectStage();
    void refresh();
    void refreshValues();
    void fillPassCombo();
    void refreshPassTab();
    void duplicatePass();
    void deletePass();
    // The settings copied for the pass shown, which then renders with the copy.
    void copySettingsForPass();
    PXR_NS::UsdPrim passPrim() const;
    void fillSettingsCombo();
    void fillRendererCombo();
    void fillCameraCombo();
    void buildRendererForm();
    void refreshRendererForm();
    void fillAovs();
    // A RenderVar of the renderer's AOV `source` under the first product, as one undo step.
    void addAov(const std::string& source);
    // The RenderVars selected in the AOV list, and taking them out of the products, as one step.
    PXR_NS::SdfPathVector selectedAovs() const;
    void removeSelectedAovs();
    // The Display tab: the viewport's values, with the prim's over them.
    void buildDisplayTab();
    void refreshDisplay();
    // Follows the active viewport's display, to show what an unset option takes from it.
    void watchActiveViewport();
    void refreshNodes();
    void refreshDispatch();
    void fillRoomsMenu();
    // Render on: this instance, peers, and each render queue in the rooms.
    void fillDistribute();
    // One undo step on the panel's stage; `edit` returns whether it changed anything.
    void edit(const QString& description, const std::function<bool()>& edit);
    void createSettings();
    void render(bool animation);
    PXR_NS::UsdPrim settingsPrim() const;
    // Where the image's resolution and camera are written: the first product when it has its own.
    PXR_NS::UsdPrim imagePrim(const char* attribute) const;

    std::shared_ptr<usdcc::usd::UndoManager> m_undo;
    PXR_NS::SdfPath m_settingsPath;
    PXR_NS::SdfPath m_passPath;
    bool m_refreshing = false;
    bool m_editing = false;
    std::string m_formRenderer;  // what the Renderer tab was built for
    std::vector<RenderSettingField> m_fields;

    QComboBox* m_passCombo = nullptr;
    QToolButton* m_passCreate = nullptr;
    QToolButton* m_passDuplicate = nullptr;
    QToolButton* m_passDelete = nullptr;
    QLabel* m_passProblem = nullptr;     // why the pass can't be rendered
    QWidget* m_sharedRow = nullptr;      // "Used by 2 passes", and the copy button
    QLabel* m_sharedLabel = nullptr;
    RenderPassTab* m_passTab = nullptr;  // among the tabs only while a pass is shown
    QPushButton* m_renderPasses = nullptr;
    QComboBox* m_settingsCombo = nullptr;
    QPushButton* m_createButton = nullptr;
    QPushButton* m_emptyCreate = nullptr;  // on the "no settings" page
    QComboBox* m_rendererCombo = nullptr;
    QLabel* m_rendererProblem = nullptr;
    QStackedWidget* m_stack = nullptr;  // the tabs, or the "no settings" page
    QTabWidget* m_tabs = nullptr;

    QComboBox* m_cameraCombo = nullptr;
    QSpinBox* m_width = nullptr;
    QSpinBox* m_height = nullptr;
    QDoubleSpinBox* m_pixelAspect = nullptr;

    QCheckBox* m_stageRange = nullptr;
    QDoubleSpinBox* m_frameStart = nullptr;
    QDoubleSpinBox* m_frameEnd = nullptr;
    QDoubleSpinBox* m_frameStep = nullptr;
    QLineEdit* m_output = nullptr;
    QLabel* m_outputExample = nullptr;
    QComboBox* m_format = nullptr;
    QSpinBox* m_tilesX = nullptr;
    QSpinBox* m_tilesY = nullptr;
    QDoubleSpinBox* m_timeLimit = nullptr;
    QComboBox* m_distribute = nullptr;
    QComboBox* m_delivery = nullptr;
    QToolButton* m_rooms = nullptr;
    QLabel* m_nodes = nullptr;

    RenderSettingsForm* m_rendererPage = nullptr;  // the Renderer tab

    // Each Display row's: shows `overrides` over `viewport`.
    std::vector<std::function<void(const RenderDisplay& viewport, const RenderDisplayOverrides& overrides)>> m_displayRefreshers;
    QMetaObject::Connection m_viewportDisplayConnection;
    usdcc::core::Signal<>::Connection m_activeViewportConnection;

    QListWidget* m_aovList = nullptr;
    QComboBox* m_aovName = nullptr;
    QPushButton* m_aovRemove = nullptr;  // on while AOVs are selected

    void refreshContent() override { refresh(); }
    usdcc::core::Signal<const usdcc::usd::StageChanges&>::Connection m_stageConnection;
    usdcc::core::Signal<>::Connection m_renderersConnection;
};

}  // namespace usdcc::render
