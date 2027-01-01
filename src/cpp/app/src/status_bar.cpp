// The window's title and status bar: the current stage, the layer edits go to, its asset
// environment, and downloads.

#include "app_context.h"
#include "app_setup.h"

#include "usdcc/ui/current_stage_tracker.h"
#include "usdcc/usd/asset_environment.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/asset_source_refresh.h"
#include "usdcc/usd/current_stage_ui.h"
#include "usdcc/usd/stage_names.h"
#include "usdcc/usd/variant_editor_view_panel.h"

#include <pxr/usd/sdf/layer.h>

#include <QLabel>
#include <QStatusBar>

#include <functional>

namespace usdcc::app {

void setUpStatusBar(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;

    // The current stage follows the focused view panel, and the title says
    // which it is.
    new usdcc::ui::CurrentStageTracker(window.dockManager(), &stageManager, &window);
    auto updateTitle = [&window, &stageManager](const usdcc::usd::StageRefPtr&) {
        window.setWindowTitle(usdcc::usd::windowTitle(stageManager));
    };
    // Opening or closing another stage can change how the current one is
    // named (shortStageNames()).
    ctx.titleOnCurrentStage = stageManager.currentStageChanged.connect(updateTitle);
    ctx.titleOnStageOpened = stageManager.stageOpened.connect(updateTitle);
    ctx.titleOnStageClosed = stageManager.stageClosed.connect(updateTitle);
    updateTitle(nullptr);

    // The status bar says which layer of the current stage edits go to
    // (docs/done/LAYER_EDITOR.md §3), following both the current stage and its
    // edit target.
    auto* editingLabel = new QLabel(&window);
    window.statusBar()->addPermanentWidget(editingLabel);
    // And which asset environment it's in (docs/in-progress/ASSET_SOURCES.md §9).
    window.statusBar()->addPermanentWidget(new usdcc::usd::AssetEnvironmentButton(&stageManager, &window));
    usdcc::core::Signal<>::Connection& editTargetOfCurrent = ctx.editTargetOfCurrent;
    std::function<void()>& updateEditing = ctx.updateEditing;
    updateEditing = [editingLabel, &stageManager]() {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        const PXR_NS::SdfLayerHandle layer = stage ? stage->editTargetLayer() : PXR_NS::SdfLayerHandle();
        const QString variant = stage ? usdcc::usd::variantEditText(*stage) : QString();
        const QString layerName = layer ? QString::fromStdString(layer->GetDisplayName()) : QString();
        editingLabel->setText(!layer              ? QString()
                              : variant.isEmpty() ? QObject::tr("Editing: %1").arg(layerName)
                                                  : QObject::tr("%1, in %2").arg(variant, layerName));
        editingLabel->setToolTip(layer ? QString::fromStdString(layer->GetIdentifier()) : QString());
    };
    ctx.editingOnCurrentStage = stageManager.currentStageChanged.connect(
        [&editTargetOfCurrent, &updateEditing](const usdcc::usd::StageRefPtr& stage) {
            editTargetOfCurrent = stage ? stage->editTargetChanged.connect([&updateEditing]() { updateEditing(); })
                                        : usdcc::core::Signal<>::Connection();
            updateEditing();
        });
    updateEditing();

    // Downloads in the status bar, and a note when a stage asks for a host that isn't allowed.
    usdcc::usd::installAssetActivity(&window);
    (new usdcc::usd::AssetSourceRefresher(&window))->start();
}

}  // namespace usdcc::app
