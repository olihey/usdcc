// The Render Settings panel (docs/FINAL_RENDER.md §5.1): New makes the prims as one undo step,
// the Image tab writes the resolution, the Renderer tab is made from the renderer's settings
// and writes and clears them, and the Render Queue lists a job. Runs in usdcc_ui_tests (offscreen).
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/render/render_menu.h"
#include "usdcc/usd/render/render_queue_panel.h"
#include "usdcc/usd/render/render_scheduler.h"
#include "usdcc/usd/render/render_settings_view_panel.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_display.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdRender/settings.h>

#include <QApplication>
#include <QImage>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::render;

USDCC_TEST(render_settings_panel) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini")));
    registerHydraFinalRenderers();

    usdcc::usd::StageManager stages;
    const usdcc::usd::StageRefPtr stage = stages.createStage();
    UsdGeomCamera::Define(stage->usdStage(), SdfPath("/Cam"));
    auto undo = std::make_shared<usdcc::usd::UndoManager>();
    auto panel = std::make_unique<RenderSettingsViewPanel>(&stages, stage, undo, QStringLiteral("Render Settings"));

    auto* pages = panel->findChild<QStackedWidget*>();
    CHECK(pages && pages->currentIndex() == 0, "no RenderSettings: the page that says so");
    CHECK(panel->settingsPath().IsEmpty(), "and no prim");

    auto* create = panel->findChild<QPushButton*>(QStringLiteral("renderSettingsCreateEmpty"));
    CHECK(create != nullptr, "a Create button");
    if (!create) return;
    create->click();
    CHECK(panel->settingsPath() == SdfPath("/Render/Settings"), "New made /Render/Settings: %s", panel->settingsPath().GetText());
    CHECK(pages->currentIndex() == 1, "and the tabs show");
    QUndoStack* history = undo->stack(stage);
    CHECK(history && history->count() == 1 && history->undoText() == QStringLiteral("Create Render Settings"), "one undo step");

    // Image: the resolution.
    QApplication::processEvents();
    auto* width = panel->findChild<QSpinBox*>(QStringLiteral("renderSettingsWidth"));
    CHECK(width && width->value() == 1920, "the default width shows: %d", width ? width->value() : -1);
    if (width) {
        width->setValue(640);
        Q_EMIT width->editingFinished();
    }
    GfVec2i resolution(0);
    UsdRenderSettings(stage->usdStage()->GetPrimAtPath(panel->settingsPath())).GetResolutionAttr().Get(&resolution);
    CHECK(resolution == GfVec2i(640, 1080), "the width written to the prim: %d × %d", resolution[0], resolution[1]);
    auto* camera = panel->findChild<QComboBox*>(QStringLiteral("renderSettingsCamera"));
    CHECK(camera && camera->currentData().toString() == QStringLiteral("/Cam"), "New aimed it at the stage's camera");

    // Renderer: Embree's settings, written and cleared.
    auto* renderer = panel->findChild<QComboBox*>(QStringLiteral("renderSettingsRenderer"));
    const int embree = renderer ? renderer->findData(QStringLiteral("HdEmbreeRendererPlugin")) : -1;
    CHECK(embree > 0, "Embree in the renderer list");
    if (embree <= 0) return;
    renderer->setCurrentIndex(embree);
    QApplication::processEvents();
    CHECK(panel->rendererId() == "HdEmbreeRendererPlugin", "picked");
    std::string authored;
    UsdAttribute rendererAttr = stage->usdStage()->GetPrimAtPath(panel->settingsPath()).GetAttribute(TfToken(jobattr::renderer));
    CHECK(rendererAttr && rendererAttr.Get(&authored) && authored == "HdEmbreeRendererPlugin", "and written as usdcc:render:renderer");
    auto* page = panel->findChild<QWidget*>(QStringLiteral("renderSettingsRendererPage"));
    auto* form = page ? qobject_cast<QFormLayout*>(page->layout()) : nullptr;
    CHECK(form && form->rowCount() > 3, "the Renderer tab has Embree's settings: %d rows", form ? form->rowCount() : 0);
    // Max Bounces, an int: the spin box in its row.
    QSpinBox* bounces = nullptr;
    QToolButton* reset = nullptr;
    for (int row = 0; form && row < form->rowCount(); ++row) {
        auto* label = form->itemAt(row, QFormLayout::LabelRole) ? qobject_cast<QLabel*>(form->itemAt(row, QFormLayout::LabelRole)->widget()) : nullptr;
        if (!label || label->text() != QStringLiteral("Max Bounces")) continue;
        QWidget* field = form->itemAt(row, QFormLayout::FieldRole)->widget();
        bounces = field->findChild<QSpinBox*>();
        reset = field->findChild<QToolButton*>();
    }
    CHECK(bounces && reset, "Max Bounces with its reset");
    if (!bounces || !reset) return;
    CHECK(!reset->isEnabled(), "not authored: nothing to reset");
    bounces->setValue(3);
    Q_EMIT bounces->editingFinished();
    QApplication::processEvents();
    const UsdAttribute attr = stage->usdStage()->GetPrimAtPath(panel->settingsPath()).GetAttribute(TfToken("embree:ty:maxBounces"));
    int value = 0;
    CHECK(attr && attr.Get(&value) && value == 3, "written as embree:ty:maxBounces");
    // The panel refreshes on a timer.
    QTest::qWaitFor([reset]() { return reset->isEnabled(); }, 2000);
    CHECK(reset->isEnabled(), "authored: reset is on");
    reset->click();
    CHECK(!stage->usdStage()->GetPrimAtPath(panel->settingsPath()).GetAttribute(TfToken("embree:ty:maxBounces")),
          "reset clears it");

    // Undo takes the whole lot back.
    while (history->canUndo()) history->undo();
    CHECK(!stage->usdStage()->GetPrimAtPath(SdfPath("/Render/Settings")), "undone, the prim's gone");
    QTest::qWaitFor([pages]() { return pages->currentIndex() == 0; }, 2000);
    CHECK(pages->currentIndex() == 0, "and the panel says there's none");

    // The queue lists a job.
    RenderScheduler scheduler;  // without workers: the job waits
    RenderQueueSidePanel queue(&scheduler);
    JobRequest request;
    request.stage = stage->usdStage();
    request.rendererOverride = "HdEmbreeRendererPlugin";
    request.viewportCamera = usdcc::usd::RenderCamera();
    std::string error;
    RenderJobPtr job = makeRenderJob(request, &error);
    CHECK(job != nullptr, "a job: %s", error.c_str());
    if (!job) return;
    scheduler.submit(job);
    CHECK(queue.tree()->topLevelItemCount() == 1 && queue.tree()->topLevelItem(0)->childCount() == 1, "the queue lists it, with its task");
    CHECK(queue.tree()->topLevelItem(0)->text(1) == QStringLiteral("Queued"), "queued: %s", qPrintable(queue.tree()->topLevelItem(0)->text(1)));
    scheduler.cancel(job->id);
    CHECK(queue.tree()->topLevelItem(0)->text(1) == QStringLiteral("Cancelled"), "then cancelled");
}

// The Display tab (docs/FINAL_RENDER.md §2.4): what isn't set follows the viewport (Settings >
// Viewport's without one); a change is kept in the prim, and ↺ follows the viewport again.
USDCC_TEST(render_settings_panel_display) {
    TestSettings testSettings;
    QTemporaryDir dir;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), dir.filePath(QStringLiteral("ui.ini")));
    usdcc::usd::defineViewportDisplaySettings();
    usdcc::core::Settings::instance().setValue(usdcc::usd::kViewportCullBackfacesKey, true);

    usdcc::usd::StageManager stages;
    const usdcc::usd::StageRefPtr stage = stages.createStage();
    UsdGeomCamera::Define(stage->usdStage(), SdfPath("/Cam"));
    CHECK(viewportRenderDisplay(stage).cullBackfaces, "no viewport: Settings > Viewport's");
    auto undo = std::make_shared<usdcc::usd::UndoManager>();
    auto panel = std::make_unique<RenderSettingsViewPanel>(&stages, stage, undo, QStringLiteral("Render Settings"));
    if (auto* create = panel->findChild<QPushButton*>(QStringLiteral("renderSettingsCreateEmpty"))) create->click();
    QApplication::processEvents();
    const UsdPrim prim = stage->usdStage()->GetPrimAtPath(panel->settingsPath());
    CHECK(prim.IsValid(), "a RenderSettings prim");

    auto* cull = panel->findChild<QCheckBox*>(QStringLiteral("renderDisplay_cullBackfaces"));
    auto* reset = panel->findChild<QToolButton*>(QStringLiteral("renderDisplayReset_cullBackfaces"));
    auto* proxy = panel->findChild<QCheckBox*>(QStringLiteral("renderDisplay_proxy"));
    auto* render = panel->findChild<QCheckBox*>(QStringLiteral("renderDisplay_render"));
    auto* shading = panel->findChild<QComboBox*>(QStringLiteral("renderDisplay_shading"));
    CHECK(cull && reset && proxy && shading, "the Display tab's controls");
    if (!cull || !reset || !proxy || !render || !shading) return;
    CHECK(cull->isChecked() && !reset->isEnabled(), "Cull backfaces as the viewport has it, not set here");
    CHECK(!proxy->isChecked() && render->isChecked(), "purposes: the render one, not the viewport's proxy");
    CHECK(!prim.GetAttribute(TfToken(displayattr::cullBackfaces)), "nothing written to show it");

    cull->setChecked(false);
    bool value = true;
    const UsdAttribute attr = prim.GetAttribute(TfToken(displayattr::cullBackfaces));
    CHECK(attr && attr.Get(&value) && !value, "unchecked: written to the prim");
    QTest::qWaitFor([reset]() { return reset->isEnabled(); }, 2000);
    CHECK(reset->isEnabled() && !cull->isChecked(), "set here: ↺ is on");

    shading->setCurrentIndex(shading->findData(QStringLiteral("wireframe")));
    proxy->setChecked(true);
    QApplication::processEvents();
    VtArray<TfToken> purposes;
    UsdRenderSettings(prim).GetIncludedPurposesAttr().Get(&purposes);
    CHECK(purposes == (VtArray<TfToken>{TfToken("default"), TfToken("proxy"), TfToken("render")}),
          "purposes as includedPurposes: %zu", purposes.size());
    const RenderDisplayOverrides overrides = readDisplayOverrides(prim);
    CHECK(overrides.shading == std::string("wireframe") && overrides.purposes, "shading and purposes set here");

    reset->click();
    QTest::qWaitFor([cull]() { return cull->isChecked(); }, 2000);
    CHECK(!prim.GetAttribute(TfToken(displayattr::cullBackfaces)) && cull->isChecked(), "↺: the viewport's again");
    auto* all = panel->findChild<QPushButton*>(QStringLiteral("renderDisplayFollowAll"));
    if (all) all->click();
    CHECK(readDisplayOverrides(prim) == RenderDisplayOverrides{}, "Follow Viewport for All clears them all");
}

// Cull Backfaces reaches the frame (docs/FINAL_RENDER.md §2.4): with Storm, a single-sided quad
// seen from behind is there without it and gone with it; doubleSided, it stays. Storm needs
// OpenGL, so it's here, in the UI tests; skipped where there's none.
USDCC_TEST(render_settings_cull_backfaces_storm) {
    registerHydraFinalRenderers();
    const std::shared_ptr<FinalRenderer> storm = FinalRenderers::instance().find("HdStormRendererPlugin");
    if (!storm || !storm->setupProblem().empty()) {
        std::printf("    no Storm here: skipped\n");
        return;
    }
    UsdStageRefPtr stage = UsdStage::CreateInMemory("cull.usda");
    UsdGeomCamera camera = UsdGeomCamera::Define(stage, SdfPath("/Cam"));
    UsdGeomXformCommonAPI(camera).SetTranslate(GfVec3d(0, 0, 10));
    UsdGeomMesh quad = UsdGeomMesh::Define(stage, SdfPath("/Quad"));
    // Clockwise seen from the camera at +Z: its front faces away.
    quad.CreatePointsAttr().Set(VtVec3fArray{{-1, -1, 0}, {-1, 1, 0}, {1, 1, 0}, {1, -1, 0}});
    quad.CreateFaceVertexCountsAttr().Set(VtIntArray{4});
    quad.CreateFaceVertexIndicesAttr().Set(VtIntArray{0, 1, 2, 3});
    const SdfPath path = createRenderSettings(stage);
    const UsdPrim prim = stage->GetPrimAtPath(path);
    UsdRenderSettings(prim).GetResolutionAttr().Set(GfVec2i(16, 12));
    QTemporaryDir dir;
    setJobOption(prim, jobattr::output, VtValue((dir.path() + "/cull").toStdString()));
    setJobOption(prim, jobattr::timeLimit, VtValue(20.0));

    // The middle pixel's alpha, or -1 when it didn't render.
    std::string why;
    const auto covered = [&](bool cull, bool doubleSided) {
        quad.CreateDoubleSidedAttr().Set(doubleSided);
        RenderScheduler scheduler;
        scheduler.addWorker(std::make_shared<LocalWorker>());
        QImage frame;
        QObject::connect(&scheduler, &RenderScheduler::frameRendered, [&frame](const QString&, int, const QImage& image) { frame = image; });
        JobRequest request;
        request.stage = stage;
        request.settings = path;
        request.rendererOverride = "HdStormRendererPlugin";
        RenderDisplay display;
        display.cullBackfaces = cull;
        // The unlit stage gets Hydra's dome: its map hidden, what nothing covers is transparent.
        display.domeLightTextures = false;
        request.display = display;
        RenderJobPtr job = makeRenderJob(request, &why);
        if (!job) return -1.0f;
        scheduler.submit(job);
        const auto ended = [&job]() {
            return job->status == RenderJob::Status::Done || job->status == RenderJob::Status::Failed ||
                   job->status == RenderJob::Status::Cancelled;
        };
        QTest::qWaitFor(ended, 60000);
        why = job->error;
        if (job->status != RenderJob::Status::Done || frame.size() != QSize(16, 12)) return -1.0f;
        return reinterpret_cast<const float*>(frame.constScanLine(6))[8 * 4 + 3];
    };
    const float shown = covered(false, false);
    if (shown < 0 && why.find("OpenGL") != std::string::npos) {
        std::printf("    no OpenGL here (%s): skipped\n", why.c_str());
        return;
    }
    const float culled = covered(true, false);
    const float twoSided = covered(true, true);
    // Facing the camera, culling keeps it.
    quad.GetPointsAttr().Set(VtVec3fArray{{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}});
    const float front = covered(true, false);

    CHECK(shown > 0.5f, "seen from behind, there without culling (alpha %.2f) %s", shown, why.c_str());
    CHECK(culled >= 0.0f && culled < 0.5f, "gone with Cull Backfaces (alpha %.2f)", culled);
    CHECK(twoSided > 0.5f, "doubleSided, it stays (alpha %.2f)", twoSided);
    CHECK(front > 0.5f, "facing the camera, it stays (alpha %.2f)", front);
}
