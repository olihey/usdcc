// A viewport left without a stage goes back to how a new one is
// (docs/done/VIEWPORT_DISPLAY.md §9): switched to none, or its stage closed, also where File >
// Close Stage gives it another stage. The viewports are never drawn, so there's no engine.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/close_stage_dialog.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_display.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>

#include <DockManager.h>

#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

#include <memory>
#include <string>

using usdcc::usd::CameraView;
using usdcc::usd::HydraViewportWindow;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::ViewportViewPanel;

namespace {

const PXR_NS::TfToken kEmbree("HdEmbreeRendererPlugin");
const PXR_NS::TfToken kStorm("HdStormRendererPlugin");
const PXR_NS::SdfPath kCamera("/World/Cam");

struct Scene {
    TestSettings settings;
    StageManager stages;
    std::shared_ptr<UndoManager> undo = std::make_shared<UndoManager>();

    StageRefPtr stage() {
        StageRefPtr made = stages.createStage();
        PXR_NS::UsdGeomCamera::Define(made->usdStage(), kCamera);
        return made;
    }
    ViewportViewPanel* viewport(const StageRefPtr& shown, const QString& title = QStringLiteral("Viewport"), QWidget* parent = nullptr) {
        return new ViewportViewPanel(&stages, shown, std::make_shared<usdcc::tools::ToolSet>(), undo, title, parent);
    }
};

// Something of everything a viewport keeps.
void change(ViewportViewPanel& viewport) {
    viewport.setRenderer(kEmbree);
    viewport.setRendererOverride(kEmbree, PXR_NS::TfToken("ambientOcclusionSamples"), PXR_NS::VtValue(3));
    usdcc::usd::ViewportDisplayOverrides display;
    display.showGrid = false;
    display.shading = usdcc::usd::ShadingMode::Wireframe;
    viewport.setDisplayOverrides(display);
    viewport.setCameraNavigation("locked");
    HydraViewportWindow* window = viewport.hydraWindow();
    window->addLayer(kStorm, "Lines");
    window->setBaseShown(false);
    window->setHiddenOverlays({"test.overlay"});
    viewport.setRenderPass(PXR_NS::SdfPath("/Render/Characters"));
    usdcc::usd::PrimvarColoring coloring;
    coloring.primvar = "st";
    viewport.setPrimvarColoring(coloring);
    usdcc::usd::PrimvarVisualizations visualizations;
    visualizations.allPrims = true;
    viewport.setPrimvarVisualizations(visualizations);
    HydraViewportWindow::CameraState camera;
    camera.target = PXR_NS::GfVec3d(1, 2, 3);
    camera.distance = 42.0;
    camera.yaw = 12.0;
    camera.roll = 3.0;
    window->setCameraState(camera);
    window->setFieldOfView(33.0);
    window->setStageCamera(kCamera);
}

// All that a session would keep of it: what it is set to. Without the renderer, which a new
// viewport has none of until it draws.
std::string stateOf(const ViewportViewPanel& viewport) {
    QJsonObject state = viewport.saveSessionState();
    state.remove(QStringLiteral("renderer"));
    return QJsonDocument(state).toJson(QJsonDocument::Compact).toStdString();
}

void checkIsNew(Scene& scene, const ViewportViewPanel& viewport, const char* when) {
    const std::unique_ptr<ViewportViewPanel> fresh(scene.viewport(viewport.currentStage()));
    CHECK(stateOf(viewport) == stateOf(*fresh), "%s: as a new viewport: %s, not %s", when, stateOf(*fresh).c_str(), stateOf(viewport).c_str());
    CHECK(viewport.hydraWindow()->currentRendererPlugin() == usdcc::usd::defaultViewportRenderer(), "%s: the default renderer", when);
    CHECK(viewport.hydraWindow()->displayOptions() == fresh->hydraWindow()->displayOptions(), "%s: and what it draws", when);
}

// Accepts the Close Stage dialog that opens next, which switches the panels to the first stage
// that stays open.
void acceptNextDialog() {
    auto* poll = new QTimer(qApp);
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [poll]() {
        auto* dialog = qobject_cast<usdcc::usd::CloseStageDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        poll->stop();
        poll->deleteLater();
        dialog->accept();
    });
    poll->start();
}

}  // namespace

USDCC_TEST(viewport_without_a_stage_is_as_new) {
    Scene scene;
    const StageRefPtr one = scene.stage();
    const StageRefPtr two = scene.stage();
    const std::unique_ptr<ViewportViewPanel> viewport(scene.viewport(one));
    const std::string before = stateOf(*viewport);

    // From one stage to another, it keeps how it is set up.
    change(*viewport);
    CHECK(stateOf(*viewport) != before, "setup: changed");
    viewport->setStage(two);
    CHECK(viewport->displayOverrides().showGrid == false && viewport->hydraWindow()->cameraState().distance == 42.0 &&
              viewport->hydraWindow()->layers().size() == 1 && viewport->hydraWindow()->currentRendererPlugin() == kEmbree,
          "another stage: kept");

    viewport->setStage(nullptr);
    checkIsNew(scene, *viewport, "no stage");
    viewport->setStage(one);
    checkIsNew(scene, *viewport, "then a stage");

    // A view that waits for the first frame, as a session's does, goes too.
    change(*viewport);
    const QJsonObject session = viewport->saveSessionState();
    viewport->restoreSessionState(session);
    viewport->setStage(nullptr);
    checkIsNew(scene, *viewport, "a restored one");

    // What is set while there is no stage is for the next one.
    viewport->setDisplayOverrides([]() {
        usdcc::usd::ViewportDisplayOverrides display;
        display.showGrid = false;
        return display;
    }());
    viewport->setStage(two);
    CHECK(viewport->displayOverrides().showGrid == false, "set without a stage: kept");

    // The stage closed by a script, say.
    change(*viewport);
    scene.stages.closeStage(two);
    CHECK(!viewport->currentStage(), "its stage closed");
    checkIsNew(scene, *viewport, "closed");
}

USDCC_TEST(viewport_without_a_stage_keeps_the_workspace_camera) {
    Scene scene;
    const std::unique_ptr<ViewportViewPanel> viewport(scene.viewport(scene.stage()));
    viewport->applyWorkspaceCamera(QJsonObject{{QStringLiteral("view"), QStringLiteral("top")}, {QStringLiteral("fov"), 40.0}});
    change(*viewport);
    viewport->setStage(nullptr);
    const HydraViewportWindow* window = viewport->hydraWindow();
    CHECK(window->view() == CameraView::Top && window->isOrthographic() && window->fieldOfView() == 40.0, "the workspace's view");
    CHECK(window->cameraState().target == PXR_NS::GfVec3d(0.0) && window->cameraState().roll == 0.0, "where it starts");
    CHECK(viewport->displayOverrides().isEmpty() && window->layers().empty(), "the rest is as new");
}

USDCC_TEST(viewport_settings_go_with_a_closed_stage) {
    Scene scene;
    QTemporaryDir folder;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()),
                                       folder.filePath(QStringLiteral("ui.ini")));
    const StageRefPtr one = scene.stage();
    const StageRefPtr two = scene.stage();
    usdcc::ui::MainWindow window;
    ViewportViewPanel* set = scene.viewport(one, QStringLiteral("Set"), &window);
    ViewportViewPanel* following = scene.viewport(one, QStringLiteral("Following"), &window);
    ViewportViewPanel* other = scene.viewport(two, QStringLiteral("Other"), &window);
    window.dockManager()->addDockWidget(ads::LeftDockWidgetArea, set);
    window.dockManager()->addDockWidget(ads::RightDockWidgetArea, following);
    window.dockManager()->addDockWidget(ads::RightDockWidgetArea, other);
    following->setFollowsCurrentStage(true);
    scene.stages.setCurrentStage(one);
    change(*set);
    change(*following);
    change(*other);
    const std::string kept = stateOf(*other);

    // Saved as another file, the stage's viewports go on as they are, a following one too.
    const std::string before = stateOf(*set), followingBefore = stateOf(*following);
    QString error;
    const StageRefPtr saved =
        usdcc::usd::saveStageAsAndSwitch(scene.stages, one, folder.filePath(QStringLiteral("saved.usda")).toStdString(), &error);
    CHECK(saved && set->currentStage() == saved && following->currentStage() == saved, "saved: %s", qPrintable(error));
    CHECK(stateOf(*set) == before && stateOf(*following) == followingBefore, "Save Stage As: kept");

    acceptNextDialog();
    CHECK(usdcc::usd::closeStageInteractively(&scene.stages, saved, &window), "closed");
    CHECK(set->currentStage() == two && following->currentStage() == two, "both show the other stage");
    checkIsNew(scene, *set, "switched as its stage closed");
    checkIsNew(scene, *following, "following");
    CHECK(stateOf(*other) == kept, "a viewport of another stage is left alone");
}
