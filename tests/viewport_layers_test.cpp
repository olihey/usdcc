// The layers over a viewport's renderer (docs/in-progress/VIEWPORT_LAYERS.md): what
// ViewportLayers asks of each layer's engine, with stand-ins for them, as there is no GL
// here; and the list of them in the window, a duplicate and a session.
#include "test_harness.h"
#include "test_settings.h"

#include "../src/cpp/usd/src/viewport_hydra.h"
#include "../src/cpp/usd/src/viewport_layers.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/usd/usd/stage.h>

#include <QAction>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>

#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using usdcc::usd::ShadingMode;
using usdcc::usd::ViewportHydra;
using usdcc::usd::ViewportLayer;
using usdcc::usd::ViewportLayers;
using usdcc::usd::ViewportViewPanel;

namespace {
const PXR_NS::TfToken kEmbree("HdEmbreeRendererPlugin");
const PXR_NS::TfToken kStorm("HdStormRendererPlugin");
const PXR_NS::TfToken kMissing("HdNoSuchRendererPlugin");

// What the engines made for one ViewportLayers were asked, by renderer.
struct Record {
    int made = 0;
    int freed = 0;
    int stagesReleased = 0;
    bool halted = false;
    bool converged = true;
    int throwsLeft = 0;
    std::map<PXR_NS::TfToken, PXR_NS::VtValue> settings;
    PXR_NS::GfVec2i size{0, 0};
    PXR_NS::SdfPath renderPass;
    PXR_NS::SdfPathVector selected;
    PXR_NS::HdFormat format = PXR_NS::HdFormatFloat16Vec4;
    std::vector<PXR_NS::UsdImagingGLRenderParams> rendered;
};
using Records = std::map<PXR_NS::TfToken, Record>;

class StandIn final : public ViewportHydra {
public:
    StandIn(const PXR_NS::TfToken& renderer, Record& record) : m_renderer(renderer), m_record(record) { ++m_record.made; }
    ~StandIn() override { ++m_record.freed; }

    PXR_NS::TfToken rendererId() const override { return m_renderer; }
    bool setRenderer(const PXR_NS::TfToken&) override { return false; }
    PXR_NS::VtValue rendererSetting(const PXR_NS::TfToken& key) const override {
        const auto found = m_record.settings.find(key);
        return found == m_record.settings.end() ? PXR_NS::VtValue() : found->second;
    }
    void setRendererSetting(const PXR_NS::TfToken& key, const PXR_NS::VtValue& value) override { m_record.settings[key] = value; }
    PXR_NS::HdCommandDescriptors rendererCommands() const override { return {}; }
    bool runRendererCommand(const PXR_NS::TfToken&) override { return false; }
    bool isPauseSupported() const override { return true; }
    bool isStopSupported() const override { return false; }
    bool pauseRenderer() override { return m_record.halted = true; }
    bool resumeRenderer() override {
        m_record.halted = false;
        return true;
    }
    bool stopRenderer() override { return false; }
    bool restartRenderer() override { return false; }
    PXR_NS::VtDictionary renderStats() const override { return {}; }
    bool isConverged() const override { return m_record.converged; }
    void requestColorAov() override {}
    PXR_NS::HdFormat colorBufferFormat() const override { return m_record.format; }
    std::vector<PXR_NS::TfToken> aovs() const override { return {PXR_NS::HdAovTokens->color}; }
    void setAov(const PXR_NS::TfToken&) override {}
    void setRenderBufferSize(const PXR_NS::GfVec2i& size) override { m_record.size = size; }
    void setRenderViewport(const PXR_NS::GfVec4d&) override {}
    void setCameraState(const PXR_NS::GfMatrix4d&, const PXR_NS::GfMatrix4d&) override {}
    void setCameraLens(const std::optional<usdcc::usd::CameraLens>&) override {}
    void setLightingState(const PXR_NS::GlfSimpleLightVector&, const PXR_NS::GlfSimpleMaterial&,
                          const PXR_NS::GfVec4f&) override {}
    void setEffects(const Effects&) override {}
    void releaseStage() override { ++m_record.stagesReleased; }
    bool drawsOutline() const override { return false; }
    void setOutline(const Outline&) override {}
    void render(const PXR_NS::UsdPrim&, const PXR_NS::UsdImagingGLRenderParams& params) override {
        if (m_record.throwsLeft > 0) {
            --m_record.throwsLeft;
            throw std::runtime_error("a stand-in's failure");
        }
        m_record.rendered.push_back(params);
    }
    void setPrimvarColoring(std::shared_ptr<const usdcc::usd::PrimvarColorSceneIndex::State>) override {}
    void setRenderPass(const PXR_NS::SdfPath& pass) override { m_record.renderPass = pass; }
    void setSelectionColor(const PXR_NS::GfVec4f&) override {}
    void setSelected(const PXR_NS::SdfPathVector& paths) override { m_record.selected = paths; }
    std::optional<Hit> pick(const PXR_NS::GfMatrix4d&, const PXR_NS::GfMatrix4d&, const PXR_NS::UsdPrim&,
                            const PXR_NS::UsdImagingGLRenderParams&) override {
        return std::nullopt;
    }

private:
    PXR_NS::TfToken m_renderer;
    Record& m_record;
};

// As makeViewportHydra(): Storm for a renderer that isn't there.
ViewportLayers::MakeEngine standIns(Records& records) {
    return [&records](const PXR_NS::TfToken& renderer) -> std::unique_ptr<ViewportHydra> {
        const PXR_NS::TfToken& made = renderer == kMissing ? kStorm : renderer;
        return std::make_unique<StandIn>(made, records[made]);
    };
}

ViewportLayer layerOf(const std::string& id, const PXR_NS::TfToken& renderer, ShadingMode shading = ShadingMode::SmoothShaded) {
    ViewportLayer layer;
    layer.id = id;
    layer.renderer = renderer;
    layer.shading = shading;
    return layer;
}

ViewportLayers::Frame frameOf(const PXR_NS::UsdStageRefPtr& stage) {
    ViewportLayers::Frame frame;
    frame.stage = stage;
    frame.size = QSize(320, 200);
    frame.targetSize = QSize(640, 400);
    frame.params.highlight = true;
    return frame;
}
}  // namespace

USDCC_TEST(viewport_layers_drive_their_engines) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    ViewportLayers::Frame frame = frameOf(stage);
    frame.renderPass = PXR_NS::SdfPath("/Render/Characters");
    frame.selected = {PXR_NS::SdfPath("/World")};

    std::vector<ViewportLayer> layers{layerOf("1", kEmbree, ShadingMode::Wireframe), layerOf("2", kStorm, ShadingMode::Wireframe)};
    CHECK(renderers.draw(layers, frame).empty(), "both can be drawn");
    const Record& embree = records[kEmbree];
    const Record& storm = records[kStorm];
    CHECK(embree.made == 1 && storm.made == 1 && embree.rendered.size() == 1 && storm.rendered.size() == 1, "each once");
    CHECK(embree.size == PXR_NS::GfVec2i(320, 200) && embree.renderPass == frame.renderPass && embree.selected == frame.selected,
          "at the render scale's size, with the viewport's pass and selection");
    if (!embree.rendered.empty() && !storm.rendered.empty()) {
        CHECK(storm.rendered[0].drawMode == PXR_NS::UsdImagingGLDrawMode::DRAW_WIREFRAME, "Storm in the layer's shading");
        CHECK(embree.rendered[0].drawMode == PXR_NS::UsdImagingGLDrawMode::DRAW_SHADED_SMOOTH, "another renderer in Smooth Shaded");
        CHECK(!storm.rendered[0].highlight, "without the selection's highlight");
    }
    const PXR_NS::TfToken& dome = PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility;
    CHECK(embree.settings.contains(dome) && embree.settings.at(dome) == PXR_NS::VtValue(false) && storm.settings.contains(dome) &&
              storm.settings.at(dome) == PXR_NS::VtValue(false),
          "a dome light's map stays out of their pictures");

    // Hidden Line: the surfaces' depth, then the edges.
    layers[1].shading = ShadingMode::HiddenLine;
    renderers.draw(layers, frame);
    CHECK(storm.rendered.size() == 3, "two passes: %zu renders", storm.rendered.size());
    if (storm.rendered.size() == 3) {
        CHECK(storm.rendered[1].drawMode == PXR_NS::UsdImagingGLDrawMode::DRAW_GEOM_ONLY &&
                  storm.rendered[2].drawMode == PXR_NS::UsdImagingGLDrawMode::DRAW_WIREFRAME,
              "the surfaces first");
    }
    CHECK(storm.made == 1, "with the engine it has");

    // Converged only when all are; halted and resumed.
    CHECK(renderers.isConverged(), "both finished");
    records[kEmbree].converged = false;
    CHECK(!renderers.isConverged(), "one refines");
    renderers.setRunning(false);
    CHECK(embree.halted && storm.halted && renderers.isConverged(), "halted, there is nothing to wait for");
    renderers.setRunning(true);
    CHECK(!embree.halted && !storm.halted && !renderers.isConverged(), "and resumed");
    renderers.releaseStage();
    CHECK(embree.stagesReleased == 1 && storm.stagesReleased == 1, "a stage that goes is let go of by both");

    // Switched off or away: its engine is freed.
    layers[0].enabled = false;
    renderers.draw(layers, frame);
    CHECK(embree.freed == 1 && storm.freed == 0, "one off");
    layers[0].enabled = true;
    renderers.draw(layers, frame);
    CHECK(embree.made == 2, "and on again, with another engine");
    renderers.draw({}, frame);
    CHECK(embree.freed == 2 && storm.freed == 1 && renderers.isConverged(), "no layers, no engines");
}

USDCC_TEST(viewport_layers_that_fail) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    const ViewportLayers::Frame frame = frameOf(stage);

    // A renderer that isn't there: the default one made in its place isn't used.
    std::vector<ViewportLayers::Failure> failures = renderers.draw({layerOf("1", kMissing), layerOf("2", kEmbree)}, frame);
    CHECK(failures.size() == 1 && failures[0].id == "1", "named");
    CHECK(records[kStorm].rendered.empty() && records[kStorm].freed == 1, "and not replaced by Storm");
    CHECK(records[kEmbree].rendered.size() == 1, "the other one is drawn");

    // One failure starts it afresh, a second in a row gives it up.
    const std::vector<ViewportLayer> embree{layerOf("2", kEmbree)};
    records[kEmbree].throwsLeft = 1;
    CHECK(renderers.draw(embree, frame).empty() && !renderers.isConverged(), "failed once: another frame is wanted");
    CHECK(renderers.draw(embree, frame).empty() && records[kEmbree].made == 2 && records[kEmbree].rendered.size() == 2,
          "which draws with a fresh engine");
    records[kEmbree].throwsLeft = 2;
    CHECK(renderers.draw(embree, frame).empty(), "failed once again, after a frame that drew");
    failures = renderers.draw(embree, frame);
    CHECK(failures.size() == 1 && failures[0].id == "2" && failures[0].reason == "a stand-in's failure", "and given up");
}

USDCC_TEST(viewport_layers_display_colors) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    records[kEmbree].format = PXR_NS::HdFormatUNorm8Vec4;
    ViewportLayers renderers(standIns(records));
    ViewportLayers::Frame frame = frameOf(stage);
    frame.params.colorCorrectionMode = PXR_NS::HdxColorCorrectionTokens->sRGB;
    renderers.draw({layerOf("1", kEmbree)}, frame);
    CHECK(!renderers.isConverged(), "the first frame, with a view transform it shouldn't have, isn't the last");
    renderers.draw({layerOf("1", kEmbree)}, frame);
    CHECK(records[kEmbree].rendered.size() == 2 &&
              records[kEmbree].rendered.back().colorCorrectionMode == PXR_NS::HdxColorCorrectionTokens->disabled &&
              renderers.isConverged(),
          "8-bit colors get no view transform");
}

USDCC_TEST(viewport_layers_in_the_window_and_sessions) {
    TestSettings testSettings;
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    CHECK(window->layers().empty() && !panel->saveSessionState().contains("layers"), "none at first");

    int changes = 0;
    QObject::connect(window, &usdcc::usd::HydraViewportWindow::layersChanged, window, [&changes]() { ++changes; });
    std::vector<ViewportLayer> layers{layerOf("1", kStorm, ShadingMode::HiddenLine), layerOf("2", kMissing)};
    layers[0].opacity = 0.5;
    layers[1].enabled = false;
    window->setLayers(layers);
    window->setLayers(layers);
    CHECK(window->layers() == layers && changes == 1, "set, and said once");

    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(static_cast<ViewportViewPanel*>(copy.get())->hydraWindow()->layers() == layers, "the duplicate has them");
    const QJsonObject state = panel->saveSessionState();
    auto restored = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    restored->restoreSessionState(state);
    CHECK(restored->hydraWindow()->layers() == layers, "a restored session too, one whose renderer isn't installed included");

    // What isn't a layer is left out.
    QJsonObject broken = state;
    QJsonArray entries = state.value("layers").toArray();
    entries.append(QJsonObject{{"id", "1"}, {"renderer", "HdEmbreeRendererPlugin"}});
    entries.append(QJsonObject{{"id", "3"}});
    entries.append(QJsonObject{{"renderer", "HdEmbreeRendererPlugin"}});
    entries.append(QJsonObject{{"id", "4"}, {"renderer", "HdEmbreeRendererPlugin"}, {"opacity", 7}, {"shading", "sparkly"}});
    broken.insert("layers", entries);
    restored->restoreSessionState(broken);
    std::vector<ViewportLayer> kept = layers;
    kept.push_back(layerOf("4", kEmbree));
    CHECK(restored->hydraWindow()->layers() == kept, "an id twice, no renderer or no id; odd values are the defaults");
    restored->restoreSessionState(QJsonObject{});
    CHECK(restored->hydraWindow()->layers().empty(), "an older session has none");
}

USDCC_TEST(viewport_layers_menu) {
    TestSettings testSettings;
    usdcc::usd::StageManager stages;
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    window->setLayers({layerOf("1", kStorm, ShadingMode::HiddenLine), layerOf("2", kEmbree)});

    // populateOptionsMenu() is protected: reached through a subclass.
    struct Opener : ViewportViewPanel {
        static void populate(ViewportViewPanel* p, QMenu* m) { (p->*(&Opener::populateOptionsMenu))(m); }
    };
    // Triggers one entry of a layer's submenu, in a menu made afresh as each opening does.
    const auto choose = [&](const char* layer, const char* entry) {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        auto* submenu = menu.findChild<QMenu*>(QString::fromLatin1(layer));
        auto* action = submenu ? submenu->findChild<QAction*>(QString::fromLatin1(entry)) : nullptr;
        if (action) action->trigger();
        return action != nullptr;
    };
    {
        QMenu menu;
        Opener::populate(panel.get(), &menu);
        auto* layers = menu.findChild<QMenu*>("viewportLayersMenu");
        CHECK(layers && layers->actions().size() == 4, "two layers, a separator and Add Layer");
        if (layers && layers->actions().size() == 4) {
            CHECK(layers->actions()[0]->menu()->objectName() == "viewportLayer_2" &&
                      layers->actions()[1]->menu()->objectName() == "viewportLayer_1",
                  "the one on top first");
        }
        auto* storm = menu.findChild<QMenu*>("viewportLayer_1");
        auto* hidden = storm ? storm->findChild<QAction*>("layerShading_hiddenLine") : nullptr;
        auto* full = storm ? storm->findChild<QAction*>("layerOpacity_100") : nullptr;
        CHECK(hidden && hidden->isChecked() && full && full->isChecked(), "its shading and opacity are ticked");
        auto* embree = menu.findChild<QMenu*>("viewportLayer_2");
        CHECK(embree && !embree->findChild<QAction*>("layerShading_hiddenLine"), "only Storm draws the shading modes");
    }
    CHECK(choose("viewportLayer_1", "layerShading_wireframe") && window->layers()[0].shading == ShadingMode::Wireframe, "Shading");
    CHECK(choose("viewportLayer_1", "layerOpacity_25") && window->layers()[0].opacity == 0.25, "Opacity");
    CHECK(choose("viewportLayer_2", "layerShow") && !window->layers()[1].enabled && window->layers()[0].enabled, "Show");
    CHECK(choose("viewportLayer_1", "layerRemove") && window->layers().size() == 1 && window->layers()[0].id == "2", "Remove");
}
