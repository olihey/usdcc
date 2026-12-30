// A viewport's setup kept in its stage (docs/done/VIEWPORT_IN_STAGE.md §4): saving it,
// loading it into another viewport, undo, and the options menu's Stage Setup. The viewports are
// never shown, so there's no engine: the renderers are the ones they would start with.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/render/viewport_setup.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_display.h"
#include "usdcc/usd/viewport_hud.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdRender/pass.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/base/tf/setenv.h>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QUndoStack>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using usdcc::render::FinalRenderer;
using usdcc::render::FinalRenderers;
using usdcc::render::ViewportSetup;
using usdcc::usd::HydraViewportWindow;
using usdcc::usd::RendererSettingValues;
using usdcc::usd::ViewportLayer;
using usdcc::usd::ViewportViewPanel;

namespace {

const PXR_NS::TfToken kEmbree("HdEmbreeRendererPlugin");
const PXR_NS::TfToken kStorm("HdStormRendererPlugin");
const PXR_NS::TfToken kTexts("HdTextsRendererPlugin");
const PXR_NS::TfToken kSamples("ambientOcclusionSamples");
const PXR_NS::SdfPath kMain("/Render/Viewports/Main");

// A renderer with a setting that names a file.
class TextsRenderer : public usdcc::render::HydraFinalRenderer {
public:
    TextsRenderer() : HydraFinalRenderer(kTexts) {}
    std::string name() const override { return "Texts"; }
    std::vector<std::string> namespaces() const override { return {"texts"}; }
    std::vector<usdcc::render::RenderSettingField> settingsSchema() const override {
        usdcc::render::RenderSettingField log, depth;
        log.attribute = "texts:log:file";
        log.rendererKey = PXR_NS::TfToken("log:file");
        log.type = usdcc::render::RenderSettingField::Type::String;
        log.defaultValue = PXR_NS::VtValue(std::string());
        depth.attribute = "texts:depth";
        depth.rendererKey = PXR_NS::TfToken("depth");
        depth.type = usdcc::render::RenderSettingField::Type::Int;
        depth.defaultValue = PXR_NS::VtValue(1);
        depth.role = usdcc::render::roles::maxBounces;
        return {log, depth};
    }
    std::unique_ptr<usdcc::render::RenderTaskHandle> start(const usdcc::render::RenderTask&, usdcc::render::TaskCallbacks) override {
        return nullptr;
    }
};

// One that draws in no viewport, as V-Ray and RTX.
class OfflineRenderer : public FinalRenderer {
public:
    std::string id() const override { return "test.offline"; }
    std::string name() const override { return "Offline"; }
    std::vector<std::string> namespaces() const override { return {"offline"}; }
    std::vector<usdcc::render::RenderSettingField> settingsSchema() const override { return {}; }
    std::unique_ptr<usdcc::render::RenderTaskHandle> start(const usdcc::render::RenderTask&, usdcc::render::TaskCallbacks) override {
        return nullptr;
    }
};

// The renderers the app registers at start, taken away again but for those another test left.
struct Renderers {
    std::vector<std::string> added;
    Renderers() {
        std::vector<std::string> before;
        for (const auto& renderer : FinalRenderers::instance().all()) before.push_back(renderer->id());
        usdcc::render::registerHydraFinalRenderers();
        FinalRenderers::instance().add(std::make_shared<TextsRenderer>());
        FinalRenderers::instance().add(std::make_shared<OfflineRenderer>());
        for (const auto& renderer : FinalRenderers::instance().all()) {
            if (std::find(before.begin(), before.end(), renderer->id()) == before.end()) added.push_back(renderer->id());
        }
    }
    ~Renderers() {
        for (const std::string& id : added) FinalRenderers::instance().remove(id);
    }
};

struct Scene {
    TestSettings settings;
    Renderers renderers;
    usdcc::usd::StageManager stages;
    std::shared_ptr<usdcc::usd::UndoManager> undo = std::make_shared<usdcc::usd::UndoManager>();
    usdcc::usd::StageRefPtr stage = stages.createStage();
    PXR_NS::UsdStageRefPtr usd = stage->usdStage();

    Scene() {
        PXR_NS::UsdGeomCamera::Define(usd, PXR_NS::SdfPath("/World/Cam"));
        PXR_NS::UsdRenderPass::Define(usd, PXR_NS::SdfPath("/Render/Characters"));
    }
    std::unique_ptr<ViewportViewPanel> viewport() {
        return std::make_unique<ViewportViewPanel>(&stages, stage, std::make_shared<usdcc::tools::ToolSet>(), undo);
    }
    std::string text() const {
        std::string result;
        usd->GetRootLayer()->ExportToString(&result);
        return result;
    }
};

// Embree, a Storm layer over it and an Embree one, a pass, a camera, and options of every kind.
void setUp(ViewportViewPanel& viewport) {
    viewport.setRenderer(kEmbree);
    viewport.setRendererOverride(kEmbree, kSamples, PXR_NS::VtValue(3));
    usdcc::usd::ViewportDisplayOverrides display;
    display.shading = usdcc::usd::ShadingMode::FlatShaded;
    display.complexity = usdcc::usd::Complexity::High;
    display.showGuides = true;
    display.showProxy = false;
    display.sceneMaterials = false;
    display.cameraLight = false;
    display.resolution = "1280x720";
    display.renderScale = 50;
    display.fxaa = true;
    display.aov = "depth";
    display.showGrid = false;
    viewport.setDisplayOverrides(display);
    HydraViewportWindow* window = viewport.hydraWindow();
    ViewportLayer lines;
    lines.id = "1";
    lines.name = "Fine lines";
    lines.renderer = kStorm;
    lines.shading = usdcc::usd::ShadingMode::HiddenLine;
    lines.opacity = 0.5;
    lines.blend = usdcc::usd::LayerBlend::DepthTested;
    lines.renderPass = PXR_NS::SdfPath("/Render/Characters");
    ViewportLayer look;
    look.id = "2";
    look.renderer = kEmbree;
    look.settings[kSamples] = PXR_NS::VtValue(5);
    look.enabled = false;
    look.renderScale = 25;
    look.waitForPicture = true;
    window->setLayers({lines, look});
    window->setBaseShown(false);
    viewport.setRenderPass(PXR_NS::SdfPath("/Render/Characters"));
    HydraViewportWindow::CameraState camera;
    camera.target = PXR_NS::GfVec3d(1, 2, 3);
    camera.distance = 42.0;
    camera.yaw = 12.0;
    camera.pitch = -8.0;
    camera.roll = 3.0;
    window->setCameraState(camera);
    window->setFieldOfView(33.0);
    window->setStageCamera(PXR_NS::SdfPath("/World/Cam"));
}

// The setup without the names of its prims, which another viewport may not share.
ViewportSetup unnamed(ViewportSetup setup) {
    for (auto& renderer : setup.renderers) renderer.id.clear();
    return setup;
}

struct Opener : ViewportViewPanel {
    static void populate(ViewportViewPanel* panel, QMenu* menu) { (panel->*(&Opener::populateOptionsMenu))(menu); }
};

// Triggers an entry of Stage Setup, in a menu made afresh as each opening does. `setup`: of
// that setup's submenu.
bool choose(ViewportViewPanel& panel, const char* entry, const PXR_NS::SdfPath& setup = {}) {
    QMenu menu;
    Opener::populate(&panel, &menu);
    const QString name = setup.IsEmpty() ? QStringLiteral("stageSetupMenu") : QStringLiteral("stageSetup:") + QString::fromStdString(setup.GetString());
    const auto* in = menu.findChild<QMenu*>(name);
    auto* action = in ? in->findChild<QAction*>(QString::fromLatin1(entry), Qt::FindDirectChildrenOnly) : nullptr;
    if (!action || !action->isEnabled()) return false;
    action->trigger();
    return true;
}

bool closeTo(double a, double b) { return std::abs(a - b) < 1e-6; }

}  // namespace

USDCC_TEST(viewport_stage_setup_comes_back) {
    Scene scene;
    const auto first = scene.viewport();
    setUp(*first);
    const ViewportSetup wanted = unnamed(first->stageSetup());
    CHECK(wanted.renderers.size() == 3 && wanted.renderers[0].settings.size() == 1 && wanted.renderers[2].settings.size() == 1 &&
              wanted.renderers[1].settings.empty(),
          "only the settings that aren't the renderer's defaults");

    std::string error;
    const std::string before = scene.text();
    CHECK(first->saveStageSetup({}, std::nullopt, &error) == kMain, "saved: %s", error.c_str());
    CHECK(usdcc::render::stageViewportSetup(scene.usd) == kMain, "the stage opens with its first setup");
    const std::string saved = scene.text();

    // The file, opened as another stage, in a viewport that has never seen it.
    const PXR_NS::SdfLayerRefPtr file = PXR_NS::SdfLayer::CreateNew(
        (std::filesystem::temp_directory_path() / "usdcc_viewport_stage_setup.usda").string());
    CHECK(file && file->ImportFromString(saved) && file->Save(), "writing the file");
    const usdcc::usd::StageRefPtr reopened = scene.stages.openStage(file->GetIdentifier());
    CHECK(bool(reopened), "opening it");
    if (reopened) {
        auto second = std::make_unique<ViewportViewPanel>(&scene.stages, reopened, std::make_shared<usdcc::tools::ToolSet>(), scene.undo);
        usdcc::usd::ViewportDisplayOverrides own;
        own.showGrid = true;
        own.colorView = "Raw";
        second->setDisplayOverrides(own);
        CHECK(second->loadStageSetup(kMain, false, nullptr, &error), "loaded: %s", error.c_str());
        CHECK(unnamed(second->stageSetup()) == wanted, "all of it is back");
        CHECK(second->hydraWindow()->layers()[0].name == "Fine lines" && second->hydraWindow()->stageCamera() == PXR_NS::SdfPath("/World/Cam") &&
                  second->hydraWindow()->currentRendererPlugin() == kEmbree && !second->hydraWindow()->isBaseShown(),
              "in the viewport");
        CHECK(second->displayOverrides().showGrid == true, "the grid is the user's");
        CHECK(!second->displayOverrides().colorView, "a view transform the setup hasn't follows Settings");
        // Saving what was loaded changes nothing.
        std::string text, again;
        reopened->usdStage()->GetRootLayer()->ExportToString(&text);
        CHECK(second->saveStageSetup() == kMain, "saved to the setup it was loaded from");
        reopened->usdStage()->GetRootLayer()->ExportToString(&again);
        CHECK(text == again, "nothing to change:\n%s\n%s", text.c_str(), again.c_str());
        CHECK(scene.undo->stack(reopened)->count() == 0, "so nothing to undo");
        second.reset();
        scene.stages.closeStage(reopened);
    }
    std::filesystem::remove(file->GetRealPath());

    // One step, both ways.
    QUndoStack* stack = scene.undo->stack(scene.stage);
    CHECK(stack->count() == 1, "one undo step, not %d", stack->count());
    stack->undo();
    CHECK(scene.text() == before, "undone: the layer is as it was");
    stack->redo();
    CHECK(scene.text() == saved, "and redone");
}

USDCC_TEST(viewport_stage_setup_layers_keep_their_prims) {
    Scene scene;
    const auto viewport = scene.viewport();
    setUp(*viewport);
    HydraViewportWindow* window = viewport->hydraWindow();
    viewport->saveStageSetup();
    const auto names = [&]() {
        std::string all;
        const ViewportSetup setup = *usdcc::render::readViewportSetup(scene.usd, kMain, nullptr);
        for (const auto& renderer : setup.renderers) all += renderer.id + " ";
        return all;
    };
    const std::string saved = names();
    CHECK(saved.rfind("Base Fine_lines ", 0) == 0, "named as the user calls them: %s", saved.c_str());
    window->editLayer("1", [](ViewportLayer& layer) { layer.name = "Thick lines"; });
    window->moveLayer("1", 1);
    viewport->saveStageSetup();
    const ViewportSetup moved = *usdcc::render::readViewportSetup(scene.usd, kMain, nullptr);
    CHECK(moved.renderers.size() == 3 && moved.renderers[2].id == "Fine_lines" && moved.renderers[2].name == "Thick lines",
          "renamed and moved: the same prim");

    // Loading it again keeps the layers, so that their renderers go on.
    CHECK(viewport->loadStageSetup(kMain, false) && window->layer("1") && window->layer("2") && window->layers().size() == 2, "the ids stay");

    // Its id goes to another layer, which is another prim.
    window->removeLayer("1");
    CHECK(window->addLayer(kStorm, "Wire") == "1", "the id is used again");
    viewport->saveStageSetup();
    CHECK(names().find("Wire") != std::string::npos && names().find("Fine_lines") == std::string::npos, "a prim of its own: %s", names().c_str());

    // A viewport that has never saved finds the layers by their renderers.
    const std::string now = names();
    const auto other = scene.viewport();
    setUp(*other);
    other->hydraWindow()->moveLayer("1", 1);
    CHECK(other->saveStageSetup() == kMain && names() == now, "the same prims: %s, before %s", names().c_str(), now.c_str());

    // A duplicate and a session go on with the same setup.
    CHECK(viewport->saveStageSetup("Lighting", false).GetName() == "Lighting", "a second one");
    std::unique_ptr<usdcc::ui::ViewPanel> copy(viewport->duplicate());
    CHECK(static_cast<ViewportViewPanel*>(copy.get())->stageSetupPath().GetName() == "Lighting", "a duplicate");
    const auto restored = scene.viewport();
    CHECK(restored->stageSetupPath() == kMain, "a new viewport: the one the stage opens with");
    restored->restoreSessionState(viewport->saveSessionState());
    CHECK(restored->stageSetupPath().GetName() == "Lighting", "a session");
    const std::string text = scene.text();
    CHECK(restored->saveSessionState().value("stageSetup") == viewport->saveSessionState().value("stageSetup"), "with the layers' prims");
    restored->setStage(nullptr);
    CHECK(restored->stageSetupPath().IsEmpty() && !restored->saveSessionState().contains("stageSetup"), "another stage has none of it");
    CHECK(scene.text() == text, "none of this edits the stage");
}

USDCC_TEST(viewport_stage_setup_names_and_layers) {
    Scene scene;
    const auto viewport = scene.viewport();
    std::string error;
    const PXR_NS::SdfPath named = viewport->saveStageSetup("Key & fill", std::nullopt, &error);
    CHECK(!named.IsEmpty() && scene.usd->GetPrimAtPath(named).GetDisplayName() == "Key & fill", "any name: %s", error.c_str());
    CHECK(usdcc::render::stageViewportSetup(scene.usd).IsEmpty(), "with a name, the stage doesn't open with it unless told");
    CHECK(viewport->stageSetupPath("Key & fill") == named && viewport->stageSetupPath(named.GetString()) == named &&
              viewport->stageSetupPath(named.GetName()) == named,
          "found by its name, its prim's and its path");
    CHECK(viewport->saveStageSetup("Key & fill", true) == named && usdcc::render::stageViewportSetup(scene.usd) == named, "now it does");
    CHECK(viewport->saveStageSetup("Key & fill", false) == named && usdcc::render::stageViewportSetup(scene.usd).IsEmpty(), "and not");

    // With a sublayer as the edit target: the setup there, its name in the root layer, one step.
    const PXR_NS::SdfLayerRefPtr below = PXR_NS::SdfLayer::CreateAnonymous("below.usda");
    scene.usd->GetRootLayer()->SetSubLayerPaths({below->GetIdentifier()});
    scene.usd->SetEditTarget(below);
    const std::string rootBefore = scene.text();
    const int steps = scene.undo->stack(scene.stage)->count();
    const auto other = scene.viewport();
    const PXR_NS::SdfPath main = other->saveStageSetup();
    CHECK(main == kMain && below->GetPrimAtPath(kMain) && !scene.usd->GetRootLayer()->GetPrimAtPath(kMain) &&
              usdcc::render::stageViewportSetup(scene.usd) == kMain,
          "in two layers");
    CHECK(scene.undo->stack(scene.stage)->count() == steps + 1, "one step");
    scene.undo->stack(scene.stage)->undo();
    CHECK(scene.text() == rootBefore && !below->GetPrimAtPath(PXR_NS::SdfPath("/Render")), "undone in both");
    CHECK(other->stageSetupPath() == kMain && other->saveStageSetup() == kMain, "and saved there again");

    // Refused: nothing is changed.
    below->SetPermissionToEdit(false);
    other->hydraWindow()->setFieldOfView(20.0);
    CHECK(other->saveStageSetup({}, std::nullopt, &error).IsEmpty() && error.find("below") != std::string::npos, "why not: %s", error.c_str());
    below->SetPermissionToEdit(true);
    scene.usd->SetEditTarget(scene.usd->GetRootLayer());

    // Deleting: out of both layers, one step, and saving doesn't bring it back.
    const int before = scene.undo->stack(scene.stage)->count();
    CHECK(other->deleteStageSetup(kMain, &error) && !scene.usd->GetPrimAtPath(kMain) && usdcc::render::stageViewportSetup(scene.usd).IsEmpty(),
          "deleted: %s", error.c_str());
    scene.undo->stack(scene.stage)->undo();
    CHECK(scene.undo->stack(scene.stage)->count() == before + 1 && scene.usd->GetPrimAtPath(kMain) &&
              usdcc::render::stageViewportSetup(scene.usd) == kMain,
          "and back with one undo");
    CHECK(viewport->loadStageSetup(kMain, false) && other->setStageOpensWith(named) && viewport->deleteStageSetup(kMain) &&
              viewport->stageSetupPath() == named,
          "a viewport of a deleted setup goes to the stage's");

    const auto empty = std::make_unique<ViewportViewPanel>(&scene.stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), scene.undo);
    CHECK(empty->saveStageSetup().IsEmpty() && !empty->loadStageSetup(kMain, false) && !empty->deleteStageSetup(kMain), "without a stage");
}

USDCC_TEST(viewport_stage_setup_what_is_missing) {
    Scene scene;
    const auto viewport = scene.viewport();
    setUp(*viewport);
    ViewportSetup setup = viewport->stageSetup();
    setup.renderers[0].renderer = kTexts.GetString();
    setup.renderers[0].settings = {{PXR_NS::TfToken("depth"), PXR_NS::VtValue(7)},
                                   {PXR_NS::TfToken("log:file"), PXR_NS::VtValue(std::string("/tmp/there.log"))}};
    setup.renderers[2].renderer = kTexts.GetString();
    setup.renderers[2].settings = {{PXR_NS::TfToken("log:file"), PXR_NS::VtValue(std::string("/tmp/layer.log"))}};
    setup.renderers[2].enabled = true;
    CHECK(usdcc::render::writeViewportSetup(scene.usd, kMain, setup, nullptr), "written");

    // Free text is left out unless asked for.
    const auto careful = scene.viewport();
    std::vector<std::string> leftOut;
    CHECK(careful->loadStageSetup(kMain, false, &leftOut), "loaded");
    CHECK(leftOut == std::vector<std::string>({"texts:log:file", "texts:log:file"}), "%zu left out", leftOut.size());
    const auto settings = careful->rendererOverrides().at(kTexts);
    CHECK(settings.size() == 1 && settings.begin()->second == 7 && careful->hydraWindow()->layers()[1].settings.empty(), "the number isn't");
    CHECK(careful->loadStageSetup(kMain, true, &leftOut) && leftOut.empty() && careful->rendererOverrides().at(kTexts).size() == 2 &&
              careful->hydraWindow()->layers()[1].settings.size() == 1,
          "with it");

    // On a computer without that renderer, and without the camera and the pass.
    FinalRenderers::instance().remove(kTexts.GetString());
    scene.usd->RemovePrim(PXR_NS::SdfPath("/World/Cam"));
    scene.usd->RemovePrim(PXR_NS::SdfPath("/Render/Characters"));
    const auto poor = scene.viewport();
    poor->setRenderer(kStorm);
    HydraViewportWindow* window = poor->hydraWindow();
    CHECK(poor->loadStageSetup(kMain, false), "the rest is loaded");
    CHECK(window->currentRendererPlugin() == kStorm && window->layers().size() == 2 && !window->layers()[1].enabled &&
              window->layers()[1].renderer == kTexts,
          "the renderer it had, and the layer switched off");
    CHECK(window->stageCamera().IsEmpty() && poor->renderPass().IsEmpty() && window->layers()[0].renderPass.IsEmpty() &&
              window->cameraState().distance == 42.0,
          "its own camera and the full scene");
    window->editLayer("1", [](ViewportLayer& layer) { layer.opacity = 0.25; });
    window->editLayer(window->layers()[0].id, [](ViewportLayer& layer) { layer.opacity = 0.25; });
    CHECK(poor->saveStageSetup() == kMain, "saved there");
    FinalRenderers::instance().add(std::make_shared<TextsRenderer>());
    const ViewportSetup after = *usdcc::render::readViewportSetup(scene.usd, kMain, nullptr);
    CHECK(after.renderers[0].renderer == kTexts && after.renderers[0].settings == setup.renderers[0].settings, "the missing base is kept");
    CHECK(after.renderers[2].enabled && after.renderers[2].settings == setup.renderers[2].settings, "and the missing layer");
    CHECK(after.renderers[1].opacity == 0.25, "what was changed is saved");

    // Picking a renderer replaces the missing one.
    FinalRenderers::instance().remove(kTexts.GetString());
    poor->setRenderer(kEmbree);
    poor->saveStageSetup();
    CHECK(usdcc::render::readViewportSetup(scene.usd, kMain, nullptr)->renderers[0].renderer == kEmbree, "until another one is picked");

    // So does one that a session asked for, in a viewport of that setup.
    QJsonObject session = poor->saveSessionState();
    session.insert(QStringLiteral("renderer"), QString::fromStdString(kTexts.GetString()));
    const auto restored = scene.viewport();
    restored->restoreSessionState(session);
    restored->hydraWindow()->setRendererPlugin(kStorm);
    Q_EMIT restored->hydraWindow()->rendererPluginsChanged();
    CHECK(restored->saveStageSetup() == kMain, "saved to the session's setup");
    CHECK(usdcc::render::readViewportSetup(scene.usd, kMain, nullptr)->renderers[0].renderer == kTexts, "the session's renderer is kept");
    CHECK(!restored->stageSetupChanged(), "its stand-in is no change");
}

USDCC_TEST(viewport_stage_setup_opens_the_stage) {
    Scene scene;
    usdcc::usd::defineViewportDisplaySettings();
    const auto author = scene.viewport();
    setUp(*author);
    const ViewportSetup wanted = unnamed(author->stageSetup());
    CHECK(author->saveStageSetup() == kMain, "saved");
    const std::string text = scene.text();
    author->hydraWindow()->setCameraState({});

    // A stage shown as it opens, as the app does it.
    const auto isSetUp = [&wanted](const ViewportViewPanel& viewport) { return unnamed(viewport.stageSetup()) == wanted; };
    CHECK(!isSetUp(*scene.viewport()), "a stage that was open already sets no viewport up");
    ViewportViewPanel::openWithStageSetup(scene.stage);
    CHECK(isSetUp(*author), "the viewport that shows it is set up");
    CHECK(!isSetUp(*scene.viewport()), "but no second one");
    CHECK(scene.text() == text && scene.undo->stack(scene.stage)->count() == 1, "and the stage isn't edited");

    // Given to a viewport later, made with it or switched to it.
    const usdcc::usd::StageRefPtr other = scene.stages.createStage();
    CHECK(other->usdStage()->GetRootLayer()->ImportFromString(text), "another stage");
    ViewportViewPanel::openWithStageSetup(other);
    const auto waiting = scene.viewport();
    CHECK(!isSetUp(*waiting), "a viewport on another stage isn't set up");
    waiting->setStage(other);
    CHECK(isSetUp(*waiting), "the first to show it is");
    waiting->hydraWindow()->setLayers({});
    waiting->setStage(scene.stage);
    waiting->setStage(other);
    CHECK(waiting->hydraWindow()->layers().empty(), "once");
    ViewportViewPanel::openWithStageSetup(other);
    CHECK(waiting->hydraWindow()->layers().size() == 2, "opened again, again");
    // A session's panel says what is shown, whatever the stage says.
    const QJsonObject session = author->saveSessionState();
    waiting->hydraWindow()->setLayers({});
    const QJsonObject bare = waiting->saveSessionState();
    ViewportViewPanel::openWithStageSetup(other);
    waiting->restoreSessionState(bare);
    CHECK(waiting->hydraWindow()->layers().empty(), "a session comes before it");
    CHECK(!session.isEmpty(), "saved in a session");

    // Without a pointer, or with one to nothing.
    CHECK(waiting->setStageOpensWith({}), "no setup named");
    ViewportViewPanel::openWithStageSetup(other);
    CHECK(waiting->hydraWindow()->layers().empty(), "nothing is applied");

    // Settings > Viewport.
    usdcc::core::Settings& settings = usdcc::core::Settings::instance();
    CHECK(settings.setValue(usdcc::usd::kViewportStageSetupKey, std::string(usdcc::usd::kStageSetupIgnore)), "Ignore");
    author->hydraWindow()->setLayers({});
    ViewportViewPanel::openWithStageSetup(scene.stage);
    CHECK(author->hydraWindow()->layers().empty(), "ignored");
    CHECK(settings.setValue(usdcc::usd::kViewportStageSetupKey, std::string(usdcc::usd::kStageSetupAsk)), "Ask");
    for (const bool use : {false, true}) {
        ViewportViewPanel::openWithStageSetup(scene.stage);
        QApplication::processEvents();
        CHECK(!author->findChild<QMessageBox*>(QStringLiteral("stageSetupAsk")), "not before the stage is drawn");
        Q_EMIT author->hydraWindow()->firstFrameRendered();
        QApplication::processEvents();
        const QPointer<QMessageBox> box = author->findChild<QMessageBox*>(QStringLiteral("stageSetupAsk"));
        CHECK(box && author->hydraWindow()->layers().empty(), "asked, and nothing done yet");
        if (!box) break;
        CHECK(box->text().contains(QStringLiteral("Main")), "names it: %s", qPrintable(box->text()));
        box->findChild<QPushButton*>(use ? QStringLiteral("stageSetupUse") : QStringLiteral("stageSetupLeave"))->click();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        CHECK(!box, "the dialog is gone");
        CHECK(author->hydraWindow()->layers().size() == (use ? 2u : 0u), "%s", use ? "used" : "left");
    }
}

USDCC_TEST(viewport_stage_setup_opening_order) {
    Scene scene;
    const auto author = scene.viewport();
    setUp(*author);
    CHECK(author->saveStageSetup() == kMain, "saved");
    const PXR_NS::SdfPath cam("/World/Cam"), renderCam("/World/RenderCam");
    PXR_NS::UsdGeomCamera::Define(scene.usd, renderCam);
    const auto settings = PXR_NS::UsdRenderSettings::Define(scene.usd, PXR_NS::SdfPath("/Render/Final"));
    settings.CreateCameraRel().SetTargets({renderCam});
    scene.usd->SetMetadata(PXR_NS::TfToken("renderSettingsPrimPath"), std::string("/Render/Final"));

    // The setup's camera before that of the render settings.
    const auto opened = scene.viewport();
    CHECK(opened->hydraWindow()->stageCamera() == renderCam, "without the setup, the render settings' camera");
    const auto open = [&scene](ViewportViewPanel& viewport) {
        viewport.setStage(nullptr);
        // The viewports that show it already would be the first.
        const usdcc::usd::StageRefPtr stage = scene.stage;
        ViewportViewPanel::openWithStageSetup(stage);
        viewport.setStage(stage);
    };
    author->setStage(nullptr);
    open(*opened);
    CHECK(opened->hydraWindow()->stageCamera() == cam && opened->hydraWindow()->layers().size() == 2, "the setup's");

    // A setup with the free camera shows that, as it was saved so.
    PXR_NS::UsdPrim main = scene.usd->GetPrimAtPath(kMain);
    PXR_NS::UsdPrim base = scene.usd->GetPrimAtPath(kMain.AppendChild(PXR_NS::TfToken("Base")));
    base.GetRelationship(PXR_NS::TfToken("camera")).ClearTargets(true);
    open(*opened);
    CHECK(opened->hydraWindow()->stageCamera().IsEmpty() && opened->hydraWindow()->cameraState().distance == 42.0, "the free camera");
    // One that says nothing of any camera leaves the render settings'.
    std::vector<PXR_NS::TfToken> orbit;
    for (const PXR_NS::UsdProperty& property : main.GetAuthoredProperties()) {
        if (property.GetName().GetString().find(":orbit:") != std::string::npos) orbit.push_back(property.GetName());
    }
    CHECK(orbit.size() >= 8, "%zu of the free camera", orbit.size());
    for (const PXR_NS::TfToken& name : orbit) main.RemoveProperty(name);
    open(*opened);
    CHECK(opened->hydraWindow()->stageCamera() == renderCam && opened->hydraWindow()->layers().size() == 2, "the render settings' camera");
    base.GetRelationship(PXR_NS::TfToken("camera")).SetTargets({cam});

    // A workspace's camera before the setup's.
    const auto placed = scene.viewport();
    placed->applyWorkspaceCamera(QJsonObject{{QStringLiteral("view"), QStringLiteral("top")}});
    opened->setStage(nullptr);
    open(*placed);
    CHECK(placed->hydraWindow()->view() == usdcc::usd::CameraView::Top && placed->hydraWindow()->stageCamera().IsEmpty(), "the workspace's view");
    CHECK(placed->hydraWindow()->layers().size() == 2 && placed->hydraWindow()->currentRendererPlugin() == kEmbree, "with the setup's renderers");

    // HD_DEFAULT_RENDERER before the setup's renderer, and saving doesn't write it.
    placed->setStage(nullptr);
    PXR_NS::TfSetenv("HD_DEFAULT_RENDERER", kStorm.GetString());
    const auto started = scene.viewport();
    open(*started);
    PXR_NS::TfUnsetenv("HD_DEFAULT_RENDERER");
    CHECK(started->hydraWindow()->currentRendererPlugin() != kEmbree && started->hydraWindow()->layers().size() == 2, "the environment's renderer");
    CHECK(started->saveStageSetup() == kMain, "saved");
    const ViewportSetup kept = *usdcc::render::readViewportSetup(scene.usd, kMain, nullptr);
    CHECK(kept.renderers[0].renderer == kEmbree && kept.renderers[0].settings.size() == 1, "the setup keeps its renderer and settings");
}

USDCC_TEST(viewport_stage_setup_opening_leaves_texts_out) {
    Scene scene;
    const auto viewport = scene.viewport();
    setUp(*viewport);
    ViewportSetup setup = viewport->stageSetup();
    const PXR_NS::TfToken log("log:file"), depth("depth");
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "usdcc_viewport_setup_must_not_be.log";
    setup.renderers[0].renderer = kTexts.GetString();
    setup.renderers[0].settings = {{depth, PXR_NS::VtValue(7)}, {log, PXR_NS::VtValue(file.string())}};
    setup.renderers[2].renderer = kTexts.GetString();
    setup.renderers[2].settings = {{log, PXR_NS::VtValue(file.string())}};
    CHECK(usdcc::render::writeViewportSetup(scene.usd, kMain, setup, nullptr) &&
              usdcc::render::setStageViewportSetup(scene.usd, kMain, nullptr),
          "a stranger's stage");
    ViewportViewPanel::openWithStageSetup(scene.stage);
    const auto has = [&log](const ViewportViewPanel& panel) {
        const auto own = panel.rendererOverrides().find(kTexts);
        bool any = own != panel.rendererOverrides().end() && own->second.count(log);
        for (const ViewportLayer& layer : panel.hydraWindow()->layers()) any = any || layer.settings.count(log);
        return any;
    };
    CHECK(viewport->hydraWindow()->currentRendererPlugin() == kTexts && viewport->rendererOverrides().at(kTexts).at(depth) == 7, "the number is applied");
    CHECK(!has(*viewport) && !std::filesystem::exists(file), "the file's name isn't");

    // Saving keeps what was left out, also after a session. The stand-in's own settings aren't
    // saved, as no delegate lists them.
    const auto texts = [&scene, &log]() {
        const ViewportSetup saved = *usdcc::render::readViewportSetup(scene.usd, kMain, nullptr);
        return static_cast<int>(saved.renderers[0].settings.count(log) + saved.renderers[2].settings.count(log));
    };
    CHECK(viewport->saveStageSetup() == kMain && texts() == 2, "%d kept", texts());
    const auto later = scene.viewport();
    later->restoreSessionState(viewport->saveSessionState());
    // The renderer waits for the first frame, which there is none of here.
    later->setRenderer(kTexts);
    CHECK(later->saveStageSetup() == kMain && texts() == 2, "%d kept after a session", texts());
    // A load of all of it leaves nothing to keep.
    CHECK(viewport->loadStageSetup(kMain, true) && has(*viewport), "all of it");
    viewport->setRendererOverrides({});
    viewport->saveStageSetup();
    CHECK(texts() == 0, "what is taken away then is gone: %d", texts());
}

USDCC_TEST(viewport_final_render_there_and_back) {
    using usdcc::render::readFinalRenderer;
    Scene scene;
    const auto viewport = scene.viewport();
    std::string error;
    CHECK(!viewport->takeFromFinalRender(false, nullptr, &error) && !error.empty(), "nothing to take");
    CHECK(viewport->useForFinalRender(&error).IsEmpty() && !error.empty() && scene.undo->stack(scene.stage)->count() == 0, "no renderer yet");
    setUp(*viewport);
    CHECK(viewport->saveStageSetup() == kMain, "with a setup in the stage");
    const std::string before = scene.text();
    const int steps = scene.undo->stack(scene.stage)->count();

    // The stage has no final render settings: they are made.
    const PXR_NS::SdfPath path("/Render/Settings");
    CHECK(viewport->useForFinalRender(&error) == path && usdcc::render::defaultRenderSettings(scene.usd) == path, "made: %s", error.c_str());
    const auto final = readFinalRenderer(scene.usd, nullptr);
    const RendererSettingValues own = viewport->rendererOverrides().at(kEmbree);
    CHECK(final && final->renderer == kEmbree && final->settings == own && own.size() == 1, "the renderer and the setting set here");
    const auto embree = FinalRenderers::instance().find(kEmbree.GetString());
    CHECK(usdcc::render::rendererValues(usdcc::render::resolveRenderSpec(scene.usd, path, embree.get()), embree->settingsSchema()) == own,
          "which a final render gets");
    const std::string there = scene.text();
    CHECK(scene.undo->stack(scene.stage)->count() == steps + 1, "one step");
    CHECK(viewport->useForFinalRender() == path && scene.undo->stack(scene.stage)->count() == steps + 1 && scene.text() == there, "again: nothing to do");
    scene.undo->stack(scene.stage)->undo();
    CHECK(scene.text() == before, "undone, the prims and the metadata");
    scene.undo->stack(scene.stage)->redo();
    CHECK(scene.text() == there, "and redone");

    // Back, in another viewport, which keeps the rest of what it shows.
    const auto other = scene.viewport();
    other->setRenderer(kStorm);
    ViewportLayer layer;
    layer.id = "1";
    layer.renderer = kStorm;
    other->hydraWindow()->setLayers({layer});
    const HydraViewportWindow::CameraState camera = other->hydraWindow()->cameraState();
    CHECK(other->takeFromFinalRender(false, nullptr, &error), "taken: %s", error.c_str());
    CHECK(other->hydraWindow()->currentRendererPlugin() == kEmbree && other->rendererOverrides().at(kEmbree) == own, "the same values");
    CHECK(other->hydraWindow()->layers().size() == 1 && other->hydraWindow()->cameraState().distance == camera.distance, "the rest stays");
    CHECK(scene.text() == there, "and the stage");

    // Changing one side leaves the other.
    other->setRendererOverride(kEmbree, kSamples, PXR_NS::VtValue(9));
    CHECK(readFinalRenderer(scene.usd, nullptr)->settings == own, "the final render's");
    CHECK(viewport->rendererOverrides().at(kEmbree) == own && usdcc::render::readViewportSetup(scene.usd, kMain, nullptr)->renderers[0].settings == own,
          "the setup's and the other viewport's");
    scene.usd->GetPrimAtPath(path).GetAttribute(PXR_NS::TfToken("embree:ambientOcclusionSamples")).Set(64);
    CHECK(other->rendererOverrides().at(kEmbree).at(kSamples) == 9, "the viewport's");
}

USDCC_TEST(viewport_final_render_replaces) {
    using usdcc::render::readFinalRenderer;
    Scene scene;
    const auto viewport = scene.viewport();
    const PXR_NS::TfToken log("log:file"), depth("depth");
    const PXR_NS::VtValue file(std::string("final.log"));
    const PXR_NS::SdfPath path = usdcc::render::createRenderSettings(scene.usd);
    const PXR_NS::UsdPrim prim = scene.usd->GetPrimAtPath(path);
    const auto custom = [&prim](const char* name, const PXR_NS::SdfValueTypeName& type, const PXR_NS::VtValue& value) {
        prim.CreateAttribute(PXR_NS::TfToken(name), type).Set(value);
    };
    const auto has = [&prim](const char* name) { return prim.GetAttribute(PXR_NS::TfToken(name)).HasAuthoredValue(); };
    const auto& types = PXR_NS::SdfValueTypeNames;
    custom("usdcc:render:renderer", types->String, PXR_NS::VtValue(kTexts.GetString()));
    custom("texts:log:file", types->String, file);
    custom("texts:depth", types->Int, PXR_NS::VtValue(4));
    custom("usdcc:render:maxBounces", types->Int, PXR_NS::VtValue(4));
    custom("offline:quality", types->Int, PXR_NS::VtValue(2));
    custom("usdcc:render:frameStep", types->Double, PXR_NS::VtValue(2.0));

    // Text that can name a file is asked about, and the rest taken.
    std::vector<std::string> leftOut;
    CHECK(viewport->takeFromFinalRender(false, &leftOut) && leftOut == std::vector<std::string>{"texts:log:file"}, "%zu left out", leftOut.size());
    CHECK(viewport->rendererOverrides().at(kTexts) == RendererSettingValues({{depth, PXR_NS::VtValue(4)}}), "the number alone");
    CHECK(viewport->takeFromFinalRender(true, &leftOut) && leftOut.empty() && viewport->rendererOverrides().at(kTexts).at(log) == file, "all of it");

    // A setting the viewport doesn't set goes, with its role, but the final render's files stay.
    viewport->setRendererOverrides({});
    CHECK(viewport->useForFinalRender() == path, "written");
    CHECK(!has("texts:depth") && !has("usdcc:render:maxBounces") && has("texts:log:file"), "its default, and its file");
    CHECK(has("offline:quality") && has("usdcc:render:frameStep") && has("resolution") && has("usdcc:render:renderer"), "the rest stays");
    viewport->setRendererOverride(kTexts, depth, PXR_NS::VtValue(6));
    viewport->useForFinalRender();
    int bounces = 0;
    prim.GetAttribute(PXR_NS::TfToken("usdcc:render:maxBounces")).Get(&bounces);
    CHECK(bounces == 6 && readFinalRenderer(scene.usd, nullptr)->settings.at(depth) == 6, "for other renderers as the role: %d", bounces);
    // The role alone, as another renderer saved it.
    prim.GetAttribute(PXR_NS::TfToken("usdcc:render:maxBounces")).Set(8);
    PXR_NS::UsdPrim(prim).RemoveProperty(PXR_NS::TfToken("texts:depth"));
    CHECK(viewport->takeFromFinalRender(false) && viewport->rendererOverrides().at(kTexts).at(depth) == 8, "the role's value");

    // A weaker layer's value is blocked, and a stronger one's reported.
    const PXR_NS::SdfLayerRefPtr weak = PXR_NS::SdfLayer::CreateAnonymous(".usda");
    CHECK(weak->ImportFromString(R"(#usda 1.0
over "Render"
{
    over "Settings"
    {
        custom int texts:depth = 3
        custom int usdcc:render:maxBounces = 3
    }
}
)"),
          "a sublayer");
    scene.usd->GetRootLayer()->InsertSubLayerPath(weak->GetIdentifier());
    viewport->setRendererOverrides({});
    CHECK(viewport->useForFinalRender() == path && !readFinalRenderer(scene.usd, nullptr)->settings.count(depth), "nothing of the weaker layer's");
    viewport->setRendererOverride(kTexts, depth, PXR_NS::VtValue(5));
    CHECK(viewport->useForFinalRender() == path, "set in the root layer");
    scene.usd->SetEditTarget(weak);
    viewport->setRendererOverride(kTexts, depth, PXR_NS::VtValue(7));
    std::string error, text, after;
    weak->ExportToString(&text);
    CHECK(viewport->useForFinalRender(&error).IsEmpty() && error.find("texts:depth") != std::string::npos, "a stronger layer has it: %s", error.c_str());
    weak->ExportToString(&after);
    CHECK(text == after, "and nothing is changed");
    scene.usd->SetEditTarget(scene.usd->GetRootLayer());

    // One that no viewport draws with, and one that isn't here.
    prim.GetAttribute(PXR_NS::TfToken("usdcc:render:renderer")).Set(std::string("test.offline"));
    CHECK(!viewport->canTakeFromFinalRender(&error) && error.find("Offline") != std::string::npos && !choose(*viewport, "finalRenderTake"), "%s", error.c_str());
    prim.GetAttribute(PXR_NS::TfToken("usdcc:render:renderer")).Set(std::string("HdGoneRendererPlugin"));
    CHECK(!viewport->takeFromFinalRender(true, nullptr, &error) && error.find("HdGone") != std::string::npos, "%s", error.c_str());

    // The menu's entries.
    viewport->setRenderer(kEmbree);
    CHECK(choose(*viewport, "finalRenderUse") && readFinalRenderer(scene.usd, nullptr)->renderer == kEmbree, "Use for Final Render");
    viewport->setRenderer(kStorm);
    CHECK(choose(*viewport, "finalRenderTake") && viewport->hydraWindow()->currentRendererPlugin() == kEmbree, "Take from Final Render");
    prim.GetAttribute(PXR_NS::TfToken("usdcc:render:renderer")).Set(kTexts.GetString());
    for (const char* button : {"stageSetupWithoutTexts", "stageSetupWithTexts"}) {
        viewport->setRendererOverrides({});
        QTimer::singleShot(0, [button]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->findChild<QPushButton*>(QString::fromLatin1(button))->click();
        });
        CHECK(choose(*viewport, "finalRenderTake"), "asked");
        CHECK(viewport->rendererOverrides().at(kTexts).count(log) == (button == std::string("stageSetupWithTexts") ? 1u : 0u), "%s", button);
    }
    scene.usd->GetRootLayer()->SetPermissionToEdit(false);
    CHECK(!choose(*viewport, "finalRenderUse"), "a layer that can't be edited");
    scene.usd->GetRootLayer()->SetPermissionToEdit(true);
}

USDCC_TEST(viewport_stage_setup_menu) {
    Scene scene;
    const auto viewport = scene.viewport();
    CHECK(!choose(*viewport, "stageSetupLoad", kMain), "no setup to load at first");
    CHECK(choose(*viewport, "stageSetupSave") && scene.usd->GetPrimAtPath(kMain), "Save to Stage");
    {
        QMenu menu;
        Opener::populate(viewport.get(), &menu);
        const auto* main = menu.findChild<QMenu*>("stageSetup:/Render/Viewports/Main");
        const auto* opens = main ? main->findChild<QAction*>("stageSetupOpenWith") : nullptr;
        CHECK(opens && opens->isChecked() && main->title().contains("opens with the stage"), "ticked: the stage opens with it");
        CHECK(menu.findChild<QAction*>("stageSetupSave")->toolTip().contains("/Render/Viewports/Main"), "where it is saved");
    }

    // Save As: an existing name says so, an empty one can't be saved.
    const auto answer = [](const std::function<void(QDialog*)>& act) {
        QTimer::singleShot(0, qApp, [act]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            CHECK(dialog, "a dialog is open");
            if (dialog) act(dialog);
        });
    };
    bool checked = false;
    answer([&checked](QDialog* dialog) {
        auto* name = dialog->findChild<QLineEdit*>("stageSetupName");
        auto* where = dialog->findChild<QLabel*>("stageSetupWhere");
        auto* openWith = dialog->findChild<QCheckBox*>("stageSetupOpenWith");
        QPushButton* save = dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
        CHECK(name->text() == "Main2" && !openWith->isChecked(), "a free name, and the stage keeps what it opens with");
        name->setText("  ");
        CHECK(!save->isEnabled(), "no name");
        name->setText("Main");
        CHECK(save->isEnabled() && where->text().contains("Replaces") && openWith->isChecked(), "one that is there");
        name->setText("Lighting");
        CHECK(!where->text().contains("Replaces") && !openWith->isChecked(), "another one");
        openWith->setChecked(true);
        save->click();
        checked = true;
    });
    const PXR_NS::SdfPath lighting("/Render/Viewports/Lighting");
    CHECK(choose(*viewport, "stageSetupSaveAs") && checked && usdcc::render::stageViewportSetup(scene.usd) == lighting, "Save to Stage As...");
    answer([](QDialog* dialog) { dialog->reject(); });
    const std::string text = scene.text();
    CHECK(choose(*viewport, "stageSetupSaveAs") && scene.text() == text, "cancelled");

    CHECK(choose(*viewport, "stageSetupOpenWith", kMain) && usdcc::render::stageViewportSetup(scene.usd) == kMain, "Open Stage With This");
    CHECK(choose(*viewport, "stageSetupOpenWith", kMain) && usdcc::render::stageViewportSetup(scene.usd).IsEmpty(), "and off again");
    viewport->hydraWindow()->setFieldOfView(20.0);
    CHECK(choose(*viewport, "stageSetupLoad", kMain) && viewport->hydraWindow()->fieldOfView() == HydraViewportWindow::verticalFieldOfView(), "Load");
    CHECK(choose(*viewport, "stageSetupDelete", lighting) && !scene.usd->GetPrimAtPath(lighting), "Delete");

    // Free text asks first.
    ViewportSetup texts = viewport->stageSetup();
    texts.renderers[0].renderer = kTexts.GetString();
    texts.renderers[0].settings = {{PXR_NS::TfToken("log:file"), PXR_NS::VtValue(std::string("/tmp/there.log"))}};
    usdcc::render::writeViewportSetup(scene.usd, kMain, texts, nullptr);
    const auto loadWith = [&](const char* button) {
        answer([button](QDialog* dialog) {
            const auto* box = qobject_cast<QMessageBox*>(dialog);
            CHECK(box && box->informativeText().contains("texts:log:file = /tmp/there.log"), "it shows what they are");
            if (auto* chosen = button ? dialog->findChild<QPushButton*>(QString::fromLatin1(button)) : nullptr) {
                chosen->click();
            } else {
                dialog->reject();
            }
        });
        CHECK(choose(*viewport, "stageSetupLoad", kMain), "Load");
        return viewport->rendererOverrides().count(kTexts) == 1;
    };
    CHECK(!loadWith(nullptr) && viewport->hydraWindow()->currentRendererPlugin() != kTexts, "cancelled: nothing is loaded");
    CHECK(!loadWith("stageSetupWithoutTexts") && viewport->hydraWindow()->currentRendererPlugin() == kTexts, "without them");
    CHECK(loadWith("stageSetupWithTexts"), "with them");

    // Where nothing can be written the entries are off and say why.
    scene.usd->GetRootLayer()->SetPermissionToEdit(false);
    QMenu menu;
    Opener::populate(viewport.get(), &menu);
    for (const char* name : {"stageSetupSave", "stageSetupSaveAs", "stageSetupOpenWith", "stageSetupDelete"}) {
        const auto* action = menu.findChild<QAction*>(QString::fromLatin1(name));
        CHECK(action && !action->isEnabled() && action->toolTip().contains("can't be edited"), "%s is off", name);
    }
    CHECK(menu.findChild<QAction*>("stageSetupLoad")->isEnabled(), "Load isn't");
    scene.usd->GetRootLayer()->SetPermissionToEdit(true);
}

USDCC_TEST(viewport_stage_setup_says_what_changed) {
    Scene scene;
    const auto viewport = scene.viewport();
    HydraViewportWindow* window = viewport->hydraWindow();
    setUp(*viewport);
    CHECK(!viewport->stageSetupChanged() && !choose(*viewport, "stageSetupRevert"), "nothing is saved: nothing to have changed from");
    viewport->saveStageSetup();
    CHECK(!viewport->stageSetupChanged() && window->hudInput().changedSetup.isEmpty(), "just saved");

    // Each kind of change, and back.
    const std::vector<std::pair<const char*, std::function<void()>>> changes = {
        {"the camera", [&]() { window->setStageCamera({}); }},
        {"the renderer", [&]() { viewport->setRenderer(kStorm); }},
        {"a setting", [&]() { viewport->setRendererOverride(kEmbree, kSamples, PXR_NS::VtValue(4)); }},
        {"a setting at its default", [&]() { viewport->setRendererOverrides({}); }},
        {"a layer's setting", [&]() { viewport->setLayerSetting("2", kSamples, PXR_NS::VtValue(6)); }},
        {"a layer's opacity", [&]() { window->editLayer("1", [](ViewportLayer& layer) { layer.opacity = 0.75; }); }},
        {"a layer more", [&]() { window->addLayer(kStorm, "Wire"); }},
        {"a layer less", [&]() { window->removeLayer("1"); }},
        {"the layers' order", [&]() { window->moveLayer(window->layers()[0].id, 1); }},
        {"the base shown", [&]() { window->setBaseShown(true); }},
        {"the pass", [&]() { viewport->setRenderPass({}); }},
        {"a display option", [&]() {
             usdcc::usd::ViewportDisplayOverrides display = viewport->displayOverrides();
             display.shading = usdcc::usd::ShadingMode::Wireframe;
             viewport->setDisplayOverrides(display);
         }},
        {"the resolution", [&]() {
             usdcc::usd::ViewportDisplayOverrides display = viewport->displayOverrides();
             display.resolution = "640x480";
             viewport->setDisplayOverrides(display);
         }},
    };
    for (const auto& [what, change] : changes) {
        change();
        CHECK(viewport->stageSetupChanged(), "%s", what);
        viewport->revertStageSetup();
        CHECK(!viewport->stageSetupChanged(), "%s, reverted", what);
    }
    CHECK(window->stageCamera() == PXR_NS::SdfPath("/World/Cam") && window->layers().size() == 2, "as it was saved");

    // How the user works is no part of it.
    usdcc::usd::ViewportDisplayOverrides display = viewport->displayOverrides();
    display.showGrid = true;
    display.hudStats = true;
    viewport->setDisplayOverrides(display);
    CHECK(!viewport->stageSetupChanged(), "the grid and the HUD");

    // The free camera, which the stage camera hides.
    HydraViewportWindow::CameraState camera = window->cameraState();
    window->setStageCamera({});
    viewport->saveStageSetup();
    CHECK(!viewport->stageSetupChanged(), "saved with the free camera");
    camera.yaw += 5.0;
    window->setCameraState(camera);
    CHECK(viewport->stageSetupChanged(), "orbited");

    // The HUD says so, a moment later, and what is done there.
    const auto shown = [&]() {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 300) QApplication::processEvents(QEventLoop::AllEvents, 20);
        return window->hudInput().changedSetup;
    };
    CHECK(shown() == "Main", "named");
    Q_EMIT window->hudMenuRequested(usdcc::usd::HudItem::StageSetupRevert, {});
    CHECK(window->hudInput().changedSetup.isEmpty() && closeTo(window->cameraState().yaw, 12.0), "Revert");
    window->setCameraState(camera);
    Q_EMIT window->hudMenuRequested(usdcc::usd::HudItem::StageSetupSave, {});
    CHECK(window->hudInput().changedSetup.isEmpty() && closeTo(usdcc::render::readViewportSetup(scene.usd, kMain, nullptr)->orbit.yaw, 17.0), "Save");
    scene.undo->stack(scene.stage)->undo();
    CHECK(shown() == "Main", "a save undone is unsaved again");
    CHECK(choose(*viewport, "stageSetupRevert") && !viewport->stageSetupChanged(), "the menu's Revert to Saved");

    // A setup without everything follows Settings, and what isn't here is no change.
    scene.usd->GetPrimAtPath(kMain.AppendChild(PXR_NS::TfToken("Base"))).RemoveProperty(PXR_NS::TfToken("usdcc:render:display:shading"));
    viewport->loadStageSetup(kMain, false);
    CHECK(!viewport->stageSetupChanged(), "no shading in it");
    ViewportSetup missing = *usdcc::render::readViewportSetup(scene.usd, kMain, nullptr);
    missing.camera = PXR_NS::SdfPath("/World/Gone");
    missing.renderers[0].renderPass = PXR_NS::SdfPath("/Render/Gone");
    missing.renderers[0].renderer = "HdGoneRendererPlugin";
    missing.renderers[2].renderer = "HdGoneRendererPlugin";
    missing.renderers[2].enabled = true;
    CHECK(usdcc::render::writeViewportSetup(scene.usd, kMain, missing, nullptr) && viewport->loadStageSetup(kMain, false), "loaded without them");
    CHECK(!viewport->stageSetupChanged(), "a camera, a pass and renderers that are gone");

    // Free text a load left out isn't either, and a revert doesn't ask about it.
    missing.renderers[0].renderer = kTexts.GetString();
    missing.renderers[0].settings = {{PXR_NS::TfToken("log:file"), PXR_NS::VtValue(std::string("/tmp/there.log"))}};
    usdcc::render::writeViewportSetup(scene.usd, kMain, missing, nullptr);
    viewport->loadStageSetup(kMain, false);
    CHECK(!viewport->stageSetupChanged(), "left out");
    window->setBaseShown(!window->isBaseShown());
    viewport->revertStageSetup();
    CHECK(!viewport->stageSetupChanged() && !viewport->rendererOverrides().count(kTexts), "and still is");

    // A session's viewport isn't as the user has it before its first frame.
    const auto restored = scene.viewport();
    restored->restoreSessionState(viewport->saveSessionState());
    CHECK(!restored->stageSetupChanged(), "not known yet");
}

USDCC_TEST(viewport_stage_setup_keeps_its_camera) {
    Scene scene;
    const PXR_NS::SdfPath cam("/World/Cam");
    const PXR_NS::SdfPath other("/World/Other");
    PXR_NS::UsdGeomCamera::Define(scene.usd, other);
    const auto viewport = scene.viewport();
    HydraViewportWindow* window = viewport->hydraWindow();
    setUp(*viewport);
    viewport->saveStageSetup();
    const auto saved = [&]() { return usdcc::render::readViewportSetup(scene.usd, kMain, nullptr)->camera; };
    // As a drag does.
    const auto leave = [&]() {
        window->setStageCamera(cam);
        window->detachFromStageCamera();
        window->frameBox(PXR_NS::GfRange3d(PXR_NS::GfVec3d(-1.0), PXR_NS::GfVec3d(1.0)));
    };

    leave();
    CHECK(window->stageCamera().IsEmpty() && !viewport->stageSetupChanged(), "looking around is no change");
    window->editLayer("1", [](ViewportLayer& layer) { layer.opacity = 0.75; });
    CHECK(viewport->stageSetupChanged(), "a layer is");
    CHECK(viewport->saveStageSetup() == kMain && saved() == cam && !viewport->stageSetupChanged(), "saved with its camera");
    CHECK(window->stageCamera().IsEmpty() && window->detachedFrom() == cam, "the view stays");
    CHECK(choose(*viewport, "stageSetupRevert") && window->stageCamera() == cam, "Revert to Saved is a way back");
    CHECK(!choose(*viewport, "stageSetupRevert"), "nothing to go back to");

    // A duplicate and a restored session know the camera that was left.
    leave();
    const std::unique_ptr<usdcc::ui::ViewPanel> made(viewport->duplicate());
    auto* copy = dynamic_cast<ViewportViewPanel*>(made.get());
    Q_EMIT copy->hydraWindow()->rendererPluginsChanged();
    CHECK(copy->hydraWindow()->stageCamera().IsEmpty() && copy->hydraWindow()->detachedFrom() == cam, "duplicated");
    const auto restored = scene.viewport();
    restored->restoreSessionState(viewport->saveSessionState());
    if (restored->hydraWindow()->detachedFrom().IsEmpty()) Q_EMIT restored->hydraWindow()->rendererPluginsChanged();
    CHECK(restored->hydraWindow()->stageCamera().IsEmpty() && restored->hydraWindow()->detachedFrom() == cam, "restored");

    // Another view that was picked is one, and is what a save stores.
    window->setView(usdcc::usd::CameraView::Top);
    CHECK(viewport->stageSetupChanged(), "a view that was picked");
    viewport->revertStageSetup();
    window->setStageCamera(other);
    CHECK(viewport->stageSetupChanged(), "another camera");
    window->detachFromStageCamera();
    CHECK(viewport->stageSetupChanged(), "looking around from another camera");
    window->setStageCamera(other);
    CHECK(viewport->saveStageSetup() == kMain && saved() == other, "saved with the other one");
    window->setStageCamera({});
    CHECK(viewport->stageSetupChanged() && viewport->saveStageSetup() == kMain && saved().IsEmpty(), "Persp, picked");

    // A new setup is what the viewport shows.
    window->setStageCamera(cam);
    viewport->saveStageSetup();
    leave();
    const PXR_NS::SdfPath second = viewport->saveStageSetup("Second");
    CHECK(second != kMain && usdcc::render::readViewportSetup(scene.usd, second, nullptr)->camera.IsEmpty() && saved() == cam, "another setup");
}

USDCC_TEST(viewport_stage_setup_saved_with_the_stage) {
    Scene scene;
    usdcc::usd::defineViewportDisplaySettings();
    usdcc::core::Settings& settings = usdcc::core::Settings::instance();
    CHECK(settings.get<std::string>(usdcc::usd::kViewportStageSetupOnSaveKey) == usdcc::usd::kStageSetupOnSaveNever, "Never at first");
    const auto choose = [&settings](const char* choice) { settings.setValue(usdcc::usd::kViewportStageSetupOnSaveKey, std::string(choice)); };
    QTemporaryDir folder;
    const std::string path = folder.filePath(QStringLiteral("scene.usda")).toStdString();
    CHECK(PXR_NS::SdfLayer::CreateNew(path)->Save(), "a file");
    const usdcc::usd::StageRefPtr stage = scene.stages.openStage(path);
    const PXR_NS::UsdStageRefPtr usd = stage->usdStage();
    auto viewport = std::make_unique<ViewportViewPanel>(&scene.stages, stage, std::make_shared<usdcc::tools::ToolSet>(), scene.undo);
    HydraViewportWindow* window = viewport->hydraWindow();
    const auto orbit = [&](double yaw) {
        HydraViewportWindow::CameraState camera = window->cameraState();
        camera.yaw = yaw;
        window->setCameraState(camera);
    };
    // The yaw of the setup in the file, not in the open stage.
    const auto onDisk = [&]() -> std::optional<double> {
        const PXR_NS::SdfLayerRefPtr copy = PXR_NS::SdfLayer::CreateAnonymous(".usda");
        if (!copy->Import(path)) return std::nullopt;
        const auto read = usdcc::render::readViewportSetup(PXR_NS::UsdStage::Open(copy), kMain, nullptr);
        return read ? std::optional<double>(read->orbit.yaw) : std::nullopt;
    };
    int asked = 0;
    const auto save = [&](const char* button = nullptr) {
        asked = 0;
        QTimer::singleShot(0, qApp, [&asked, button]() {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            ++asked;
            if (auto* chosen = button ? box->findChild<QPushButton*>(QString::fromLatin1(button)) : nullptr) return chosen->click();
            box->reject();
        });
        const bool saved = usdcc::usd::saveStageInteractively(stage, nullptr);
        QApplication::processEvents();
        return saved;
    };
    const auto edit = [&](const char* name) { usd->DefinePrim(PXR_NS::SdfPath(name)); };

    orbit(10.0);
    CHECK(!usdcc::usd::canSaveStage(stage), "Never: a view is nothing to save");
    edit("/A");
    CHECK(save() && asked == 0 && !onDisk(), "and isn't");

    // Ask, for a stage without a setup: once, and only when something is saved anyway.
    choose(usdcc::usd::kStageSetupOnSaveAsk);
    CHECK(save() && asked == 0, "nothing else to save: not asked");
    edit("/B");
    CHECK(!save() && asked == 1 && usdcc::usd::stageHasUnsavedLayers(stage), "cancelled: nothing is saved");
    CHECK(save("stageSetupSaveWithout") && asked == 1 && !onDisk() && !usdcc::usd::stageHasUnsavedLayers(stage), "without it");
    edit("/C");
    CHECK(save() && asked == 0, "not asked again");

    // Always: the stage gets its first setup, and opens with it.
    choose(usdcc::usd::kStageSetupOnSaveAlways);
    CHECK(usdcc::usd::canSaveStage(stage) && save() && asked == 0 && onDisk() == 10.0 && usdcc::render::stageViewportSetup(usd) == kMain, "the first setup");
    CHECK(!usdcc::usd::canSaveStage(stage), "nothing left to save");
    orbit(20.0);
    CHECK(usdcc::usd::canSaveStage(stage) && save() && onDisk() == 20.0, "a view alone is saved");

    // Ask, for one that has changed.
    choose(usdcc::usd::kStageSetupOnSaveAsk);
    orbit(30.0);
    CHECK(save("stageSetupSaveWithout") && asked == 1 && onDisk() == 20.0 && viewport->stageSetupChanged(), "without it: still changed");
    CHECK(save("stageSetupSaveToo") && asked == 1 && onDisk() == 30.0 && !viewport->stageSetupChanged(), "with it");
    edit("/D");
    CHECK(save() && asked == 0, "not changed: not asked");

    // A viewport that doesn't use the setup leaves it alone. Of two that do, the one used last
    // counts.
    choose(usdcc::usd::kStageSetupOnSaveAlways);
    auto other = std::make_unique<ViewportViewPanel>(&scene.stages, stage, std::make_shared<usdcc::tools::ToolSet>(), scene.undo);
    HydraViewportWindow::CameraState camera = other->hydraWindow()->cameraState();
    camera.yaw = 77.0;
    other->hydraWindow()->setCameraState(camera);
    Q_EMIT other->hydraWindow()->pressed();
    edit("/E");
    CHECK(save() && onDisk() == 30.0, "another viewport's view");
    other->loadStageSetup(kMain, false);
    other->hydraWindow()->setCameraState(camera);
    orbit(40.0);
    CHECK(save() && onDisk() == 77.0, "the one used last");
    other.reset();
    CHECK(viewport->saveStageSetup() == kMain && save() && onDisk() == 40.0, "the other one");

    // Looking around from the setup's camera is nothing to save.
    const PXR_NS::SdfPath cam = PXR_NS::UsdGeomCamera::Define(usd, PXR_NS::SdfPath("/Cam")).GetPath();
    window->setStageCamera(cam);
    CHECK(save() && !usdcc::usd::canSaveStage(stage), "the setup has a camera");
    window->detachFromStageCamera();
    CHECK(!usdcc::usd::canSaveStage(stage), "left by a drag");
    edit("/F");
    CHECK(save() && usdcc::render::readViewportSetup(usd, kMain, nullptr)->camera == cam, "and kept");
    orbit(40.0);
    CHECK(save() && onDisk() == 40.0, "a view that was set");

    // An edit target that isn't saved: the stage is, all the same.
    usd->SetEditTarget(usd->GetSessionLayer());
    orbit(50.0);
    usd->GetRootLayer()->SetComment("more");
    CHECK(save() && onDisk() == 40.0 && !usdcc::usd::stageHasUnsavedLayers(stage) && viewport->stageSetupChanged(), "not into the session layer");
    usd->SetEditTarget(usd->GetRootLayer());
    CHECK(save() && onDisk() == 50.0, "with the root layer again");
    viewport.reset();
    scene.stages.closeStage(stage);

    // A stage in memory: only Save Stage As has a file for it.
    const auto unsaved = scene.viewport();
    CHECK(!usdcc::usd::canSaveStage(scene.stage) && ViewportViewPanel::saveSetupsWithStage(scene.stage, nullptr) && !scene.usd->GetPrimAtPath(kMain),
          "nowhere to save it");
    CHECK(ViewportViewPanel::saveSetupsWithStage(scene.stage, nullptr, true) && scene.usd->GetPrimAtPath(kMain), "to a new file");
}
