// How many frames the viewport draws for a change: a gizmo drag step and a selection change
// are one frame each, however many parts of the viewport they touch (the tool's edit and
// the gizmo, the selection, the gizmo's target and the HUD's counts). And the render
// settings' resolution, cached between frames, follows the stage's edits.
// Runs in usdcc_ui_tests (offscreen): there is no GL, so a frame is counted as it starts
// (HydraViewportWindow::framesStarted()), not drawn.
#include "test_harness.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdRender/settings.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMouseEvent>

#include <memory>

using namespace usdcc::usd;

namespace {
// Lets the event loop run until the viewport has drawn what it was asked to: no new frame
// for a while.
void settle(const HydraViewportWindow* window) {
    QElapsedTimer total, quiet;
    total.start();
    quiet.start();
    int frames = window->framesStarted();
    while (total.elapsed() < 3000 && quiet.elapsed() < 150) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (window->framesStarted() != frames) {
            frames = window->framesStarted();
            quiet.restart();
        }
    }
}

void sendMouse(HydraViewportWindow* window, QEvent::Type type, const QPointF& at, Qt::MouseButton button,
               Qt::MouseButtons buttons) {
    QMouseEvent event(type, at, at, button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &event);
}

// Where `point` is in the window, in its logical pixels.
QPointF pixelOf(const HydraViewportWindow* window, const PXR_NS::GfVec3d& point) {
    const PXR_NS::GfFrustum frustum = window->frustum();
    const PXR_NS::GfVec3d ndc = (frustum.ComputeViewMatrix() * frustum.ComputeProjectionMatrix()).Transform(point);
    return QPointF((ndc[0] + 1.0) / 2.0 * window->width(), (1.0 - ndc[1]) / 2.0 * window->height());
}

PXR_NS::GfVec3d translation(const PXR_NS::UsdStageRefPtr& stage, const char* path) {
    PXR_NS::GfVec3d t(0.0);
    PXR_NS::GfVec3f r, s, pivot;
    PXR_NS::UsdGeomXformCommonAPI::RotationOrder order;
    PXR_NS::UsdGeomXformCommonAPI(stage->GetPrimAtPath(PXR_NS::SdfPath(path)))
        .GetXformVectors(&t, &r, &s, &pivot, &order, PXR_NS::UsdTimeCode::Default());
    return t;
}
}  // namespace

USDCC_TEST(viewport_one_frame_per_change) {
    StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::UsdStageRefPtr usdStage = stage->usdStage();
    PXR_NS::UsdGeomCube::Define(usdStage, PXR_NS::SdfPath("/Cube"));
    auto panel = std::make_unique<ViewportViewPanel>(&stages, stage, toolSet, nullptr);
    HydraViewportWindow* window = panel->hydraWindow();
    panel->resize(640, 480);
    panel->show();
    QElapsedTimer waiting;
    waiting.start();
    while (!window->isExposed() && waiting.elapsed() < 3000) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    CHECK(window->isExposed(), "the viewport is on screen");
    window->setCameraState({PXR_NS::GfVec3d(0.0), 10.0, 30.0, -20.0});
    settle(window);
    CHECK(window->framesStarted() > 0, "it draws once shown: %d", window->framesStarted());

    // The selection: the viewport's, the gizmo's target and the HUD's counts all change.
    int before = window->framesStarted();
    stages.setSelectedPaths(stage, {PXR_NS::SdfPath("/Cube")});
    CHECK(window->framesStarted() == before, "nothing drawn while the change is still being made");
    CHECK(!window->isConverged(), "and the frame it waits for isn't drawn yet");
    settle(window);
    CHECK(window->framesStarted() - before == 1, "a selection change is one frame: %d", window->framesStarted() - before);

    // A drag of the Move gizmo's X handle: the edit (Stage::changed) and the gizmo, one frame
    // a step.
    CHECK(toolSet->setActive(usdcc::tools::kMoveTool), "the Move tool");
    settle(window);
    const double gizmoScale = window->frustum().GetPosition().GetLength() * 0.15;
    const QPointF handle = pixelOf(window, PXR_NS::GfVec3d(0.5 * gizmoScale, 0.0, 0.0));
    before = window->framesStarted();
    sendMouse(window, QEvent::MouseButtonPress, handle, Qt::LeftButton, Qt::LeftButton);
    CHECK(window->isMouseNavigating(), "the press took hold of the gizmo");
    settle(window);
    CHECK(window->framesStarted() - before == 1, "the press is one frame: %d", window->framesStarted() - before);
    for (int step = 1; step <= 3; ++step) {
        before = window->framesStarted();
        const PXR_NS::GfVec3d was = translation(usdStage, "/Cube");
        sendMouse(window, QEvent::MouseMove, handle + QPointF(15.0 * step, 0.0), Qt::NoButton, Qt::LeftButton);
        CHECK(translation(usdStage, "/Cube") != was, "step %d moved the cube", step);
        settle(window);
        CHECK(window->framesStarted() - before == 1, "drag step %d is one frame: %d", step, window->framesStarted() - before);
    }
    sendMouse(window, QEvent::MouseButtonRelease, handle + QPointF(45.0, 0.0), Qt::LeftButton, Qt::NoButton);
    settle(window);
    CHECK(window->isConverged(), "drawn: nothing waits");

    // A burst of camera moves before the next update: one frame.
    before = window->framesStarted();
    for (int i = 0; i < 5; ++i) window->setCameraState({PXR_NS::GfVec3d(0.0), 10.0 + i, 30.0, -20.0});
    settle(window);
    CHECK(window->framesStarted() - before == 1, "five camera moves, one frame: %d", window->framesStarted() - before);
}

USDCC_TEST(viewport_render_settings_gate_follows_edits) {
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::UsdStageRefPtr usdStage = stage->usdStage();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    HydraViewportWindow* window = panel->hydraWindow();
    HydraViewportWindow::DisplayOptions options = window->displayOptions();
    options.resolution = kRenderSettingsResolution;
    window->setDisplayOptions(options);
    CHECK(!window->gateResolution(), "no render settings: no gate");

    // Not the stage's own (no renderSettingsPrimPath): found by walking the stage.
    PXR_NS::UsdRenderSettings settings = PXR_NS::UsdRenderSettings::Define(usdStage, PXR_NS::SdfPath("/Render/Settings"));
    settings.CreateResolutionAttr().Set(PXR_NS::GfVec2i(1920, 1080));
    std::optional<Resolution> resolution = window->gateResolution();
    CHECK(resolution && resolution->width == 1920 && resolution->height == 1080, "a settings prim added is found");
    CHECK(window->gateResolution() == resolution, "and asked again, the same");

    settings.GetResolutionAttr().Set(PXR_NS::GfVec2i(1280, 720));
    resolution = window->gateResolution();
    CHECK(resolution && resolution->width == 1280 && resolution->height == 720, "its resolution edited, the new one");

    usdStage->RemovePrim(PXR_NS::SdfPath("/Render"));
    CHECK(!window->gateResolution(), "removed, gone");

    // Another stage: its own settings, not the last one's answer.
    const StageRefPtr other = stages.createStage();
    PXR_NS::UsdRenderSettings::Define(other->usdStage(), PXR_NS::SdfPath("/S")).CreateResolutionAttr().Set(PXR_NS::GfVec2i(640, 480));
    window->setStage(other->usdStage());
    resolution = window->gateResolution();
    CHECK(resolution && resolution->width == 640 && resolution->height == 480, "another stage's");
}

// A duplicate takes the original's camera once its first engine is up (rendererPluginsChanged).
// That signal comes again whenever its surface is made again (docked, floated, hidden and shown),
// and the copy's camera has moved on by then: it stays where it is.
USDCC_TEST(viewport_duplicate_takes_the_camera_once) {
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    panel->hydraWindow()->setCameraState({PXR_NS::GfVec3d(1.0, 2.0, 3.0), 12.0, 40.0, -15.0});

    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    HydraViewportWindow* window = static_cast<ViewportViewPanel*>(copy.get())->hydraWindow();
    Q_EMIT window->rendererPluginsChanged();  // its first engine
    CHECK(window->cameraState().distance == 12.0 && window->cameraState().yaw == 40.0, "the original's camera");

    window->setCameraState({PXR_NS::GfVec3d(0.0), 30.0, -60.0, -25.0});  // orbited since
    Q_EMIT window->rendererPluginsChanged();  // its surface made again
    CHECK(window->cameraState().distance == 30.0 && window->cameraState().yaw == -60.0,
          "the copy keeps its own camera: %.1f, %.1f", window->cameraState().distance, window->cameraState().yaw);
}
