// How many frames the viewport draws for a change: a gizmo drag step and a selection change
// are one frame each, however many parts of the viewport they touch (the tool's edit and
// the gizmo, the selection, the gizmo's target and the HUD's counts). And the render
// settings' resolution, cached between frames, follows the stage's edits. Also what a viewport
// has before its first frame.
// Runs in usdcc_ui_tests (offscreen): there is no GL, so a frame is counted as it starts
// (HydraViewportWindow::framesStarted()), not drawn.
#include "test_harness.h"

#include "usdcc/core/log.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/render/viewport_setup.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdRender/settings.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>

#include <memory>
#include <string>
#include <vector>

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

// A viewport restored from a session has the session's view only from its first frame. One in a
// background tab may be saved or duplicated before that: with the view it is to start with.
USDCC_TEST(viewport_keeps_a_restored_view_until_it_draws) {
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::SdfPath shot("/Shot");
    PXR_NS::UsdGeomCamera::Define(stage->usdStage(), shot);
    const auto make = [&]() {
        return std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    };
    auto panel = make();
    panel->hydraWindow()->setRendererPlugin(PXR_NS::TfToken("HdEmbreeRendererPlugin"));
    panel->hydraWindow()->setCameraState({PXR_NS::GfVec3d(1.0, 2.0, 3.0), 42.0, 12.0, -15.0});
    panel->hydraWindow()->setFieldOfView(33.0);
    CHECK(panel->hydraWindow()->setStageCamera(shot), "looks through the camera");
    const QJsonObject saved = panel->saveSessionState();

    auto restored = make();
    restored->restoreSessionState(saved);
    CHECK(restored->hydraWindow()->cameraState().distance != 42.0, "not applied before the first frame");
    CHECK(restored->saveSessionState() == saved, "saved again as it was");
    CHECK(restored->stageSetup() == panel->stageSetup(), "and as a stage's setup");

    std::unique_ptr<usdcc::ui::ViewPanel> copy(restored->duplicate());
    CHECK(copy->saveSessionState() == saved, "a duplicate has it too");
    HydraViewportWindow* window = static_cast<ViewportViewPanel*>(copy.get())->hydraWindow();
    Q_EMIT window->rendererPluginsChanged();  // its first engine
    CHECK(window->cameraState().distance == 42.0 && window->fieldOfView() == 33.0 && window->stageCamera() == shot,
          "which its first frame shows");

    // What is asked for before the first frame comes before the session's.
    auto asked = make();
    asked->restoreSessionState(saved);
    asked->setRenderer(PXR_NS::TfToken("HdStormRendererPlugin"));
    PXR_NS::UsdGeomCamera::Define(stage->usdStage(), PXR_NS::SdfPath("/Other"));
    CHECK(asked->lookThrough(PXR_NS::SdfPath("/Other")), "looks through another camera");
    CHECK(asked->saveSessionState().value(QStringLiteral("renderer")).toString() == QLatin1String("HdStormRendererPlugin"),
          "the renderer asked for is saved");
    Q_EMIT asked->hydraWindow()->rendererPluginsChanged();
    CHECK(asked->hydraWindow()->stageCamera() == PXR_NS::SdfPath("/Other"), "which the first frame keeps");
    CHECK(asked->hydraWindow()->cameraState().distance == 42.0, "with the session's own camera behind it");
    CHECK(asked->hydraWindow()->currentRendererPlugin() == PXR_NS::TfToken("HdStormRendererPlugin"), "and the renderer");

    // A stage's setup too.
    const PXR_NS::SdfPath setup = panel->saveStageSetup();
    CHECK(!setup.IsEmpty(), "the setup is saved");
    auto loaded = make();
    QJsonObject other = saved;
    other.insert(QStringLiteral("camera"), QJsonObject{{QStringLiteral("distance"), 7.0}});
    loaded->restoreSessionState(other);
    CHECK(loaded->loadStageSetup(setup, false), "loaded before the first frame");
    CHECK(loaded->saveSessionState().value(QStringLiteral("camera")) == saved.value(QStringLiteral("camera")), "has its camera");
    Q_EMIT loaded->hydraWindow()->rendererPluginsChanged();
    CHECK(loaded->hydraWindow()->cameraState().distance == 42.0 && loaded->hydraWindow()->stageCamera() == shot,
          "which the first frame keeps");

    // From then on it's the view it has.
    window->setCameraState({PXR_NS::GfVec3d(0.0), 30.0, -60.0, -25.0});
    const QJsonObject camera = copy->saveSessionState().value(QStringLiteral("camera")).toObject();
    CHECK(camera.value(QStringLiteral("distance")).toDouble() == 30.0 && !camera.contains(QStringLiteral("path")),
          "moved since, the session has the new view");
}

// A session's renderer that isn't available here: another one stands in for it, which a toast
// says, and a save keeps the session's until the user picks one.
USDCC_TEST(viewport_keeps_a_session_renderer_that_is_missing) {
    struct ToastSink : usdcc::core::LogSink {
        std::vector<std::string> toasts;
        void onRecord(const usdcc::core::LogRecord& record) override {
            if (record.toast && record.toast->title == "Renderer not available") toasts.push_back(record.message);
        }
    };
    const auto sink = std::make_shared<ToastSink>();
    usdcc::core::LogHub::instance().addSink(sink, false);
    const PXR_NS::TfToken storm("HdStormRendererPlugin");
    const PXR_NS::TfToken embree("HdEmbreeRendererPlugin");
    const QString elsewhere = QStringLiteral("HdElsewhereRendererPlugin");
    const auto rendererOf = [](const usdcc::ui::ViewPanel& panel) {
        return panel.saveSessionState().value(QStringLiteral("renderer")).toString();
    };
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    const auto make = [&]() {
        return std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    };
    const QJsonObject settings{{elsewhere, QJsonObject{{QStringLiteral("quality"), 3}}}};
    const QJsonObject saved{{QStringLiteral("renderer"), elsewhere}, {QStringLiteral("rendererSettings"), settings}};
    // Its first engine, which is Storm's.
    const auto start = [&](ViewportViewPanel& panel) {
        panel.hydraWindow()->setRendererPlugin(storm);
        Q_EMIT panel.hydraWindow()->rendererPluginsChanged();
    };

    auto panel = make();
    panel->restoreSessionState(saved);
    CHECK(sink->toasts.empty() && rendererOf(*panel) == elsewhere, "before the first frame the session's");
    start(*panel);
    CHECK(panel->hydraWindow()->currentRendererPlugin() == storm, "Storm stands in");
    CHECK(sink->toasts.size() == 1 && sink->toasts.front().find("HdElsewhereRendererPlugin") != std::string::npos, "a toast says so");
    CHECK(rendererOf(*panel) == elsewhere, "the session keeps its own");
    CHECK(panel->saveSessionState().value(QStringLiteral("rendererSettings")).toObject() == settings, "with its settings");
    Q_EMIT panel->hydraWindow()->rendererPluginsChanged();
    CHECK(sink->toasts.size() == 1 && rendererOf(*panel) == elsewhere, "also when the surface is made again");

    // A duplicate knows it too, and doesn't tell again.
    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(rendererOf(*copy) == elsewhere, "a duplicate keeps it");
    start(*static_cast<ViewportViewPanel*>(copy.get()));
    CHECK(sink->toasts.size() == 1 && rendererOf(*copy) == elsewhere, "after its first frame too");

    // Picking one replaces it, also the one that stood in.
    static_cast<ViewportViewPanel*>(copy.get())->setRenderer(embree);
    CHECK(rendererOf(*copy) == QLatin1String("HdEmbreeRendererPlugin"), "another one is picked");
    // The menu's entry for the one in use tells rendererChanged() as well.
    Q_EMIT panel->hydraWindow()->rendererChanged();
    CHECK(rendererOf(*panel) == QLatin1String("HdStormRendererPlugin"), "the stand-in is picked");

    // The next session has nothing of it.
    panel->restoreSessionState(saved);
    panel->restoreSessionState({{QStringLiteral("renderer"), QStringLiteral("HdStormRendererPlugin")}});
    start(*panel);
    CHECK(sink->toasts.size() == 1 && rendererOf(*panel) == QLatin1String("HdStormRendererPlugin"), "one that is there");
    usdcc::core::LogHub::instance().removeSink(sink.get());
}

// A workspace's entry may have a panel's state and a camera: the camera goes on top of the
// state's, whether the viewport has drawn or not (docs/done/WORKSPACES.md §7.1).
USDCC_TEST(viewport_workspace_camera_replaces_a_restored_one) {
    StageManager stages;
    const StageRefPtr stage = stages.createStage();
    const PXR_NS::SdfPath shot("/Shot");
    PXR_NS::UsdGeomCamera::Define(stage->usdStage(), shot);
    const auto make = [&]() {
        return std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    };
    auto panel = make();
    panel->hydraWindow()->setRendererPlugin(PXR_NS::TfToken("HdEmbreeRendererPlugin"));
    panel->hydraWindow()->setCameraState({PXR_NS::GfVec3d(1.0, 2.0, 3.0), 42.0, 12.0, -15.0});
    panel->hydraWindow()->setFieldOfView(33.0);
    panel->hydraWindow()->setDetachedFrom(shot);
    const QJsonObject detached = panel->saveSessionState();
    CHECK(detached.value(QStringLiteral("camera")).toObject().contains(QStringLiteral("detachedFrom")), "has left the camera");
    CHECK(panel->lookThrough(shot), "looks through the camera");
    const QJsonObject saved = panel->saveSessionState();

    const QString view = QStringLiteral("view");
    const QJsonObject specs[] = {
        {{view, QStringLiteral("top")}},
        {{view, QStringLiteral("persp")}, {QStringLiteral("yaw"), 225.0}, {QStringLiteral("fit"), QStringLiteral("none")}},
        {{QStringLiteral("target"), QJsonArray{4.0, 5.0, 6.0}}, {QStringLiteral("distance"), 9.0}, {QStringLiteral("fov"), 50.0}},
        {{QStringLiteral("path"), QStringLiteral("first")}},
    };
    for (const QJsonObject& state : {saved, detached}) {
        for (const QJsonObject& spec : specs) {
            const std::string name = QJsonDocument(spec).toJson(QJsonDocument::Compact).toStdString();
            auto drawn = make();
            drawn->restoreSessionState(state);
            Q_EMIT drawn->hydraWindow()->rendererPluginsChanged();
            drawn->applyWorkspaceCamera(spec);
            const QJsonValue wanted = drawn->saveSessionState().value(QStringLiteral("camera"));
            CHECK(wanted != state.value(QStringLiteral("camera")), "%s changes the camera", name.c_str());

            auto waiting = make();
            waiting->restoreSessionState(state);
            waiting->applyWorkspaceCamera(spec);
            const QJsonObject before = waiting->saveSessionState();
            CHECK(before.value(QStringLiteral("camera")) == wanted, "%s before the first frame", name.c_str());
            CHECK(before.value(QStringLiteral("renderer")) == state.value(QStringLiteral("renderer")), "with the state's renderer");
            CHECK(waiting->workspaceCamera() == drawn->workspaceCamera(), "a workspace saves the same");
            Q_EMIT waiting->hydraWindow()->rendererPluginsChanged();
            CHECK(waiting->saveSessionState().value(QStringLiteral("camera")) == wanted, "%s after it", name.c_str());
        }
    }

    // A workspace saved before the first frame has the view that waits, and a later session's
    // camera comes after the workspace's.
    auto top = make();
    top->applyWorkspaceCamera(specs[0]);
    auto restored = make();
    restored->restoreSessionState(top->saveSessionState());
    CHECK(restored->workspaceCamera() == top->workspaceCamera() && restored->workspaceView() == top->workspaceView(), "the view that waits");
    top->restoreSessionState(saved);
    Q_EMIT top->hydraWindow()->rendererPluginsChanged();
    CHECK(top->hydraWindow()->stageCamera() == shot && top->hydraWindow()->cameraState().distance == 42.0, "the later session's");
}
