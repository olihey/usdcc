// The layers over a viewport's renderer (docs/in-progress/VIEWPORT_LAYERS.md): what
// ViewportLayers asks of each layer's engine, with stand-ins for them, as there is no GL
// here; and the list of them in the window, a duplicate and a session.
#include "test_harness.h"
#include "test_settings.h"

#include "../src/cpp/usd/src/mirror_lines.h"
#include "../src/cpp/usd/src/viewport_hydra.h"
#include "../src/cpp/usd/src/viewport_layers.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_layers_view_panel.h"
#include "usdcc/usd/viewport_renderer_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/half.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdRender/pass.h>

#include <QAbstractItemModel>
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>

#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using usdcc::usd::LayerBlend;
using usdcc::usd::ShadingMode;
using usdcc::usd::ViewportHydra;
using usdcc::usd::ViewportLayer;
using usdcc::usd::ViewportLayers;
using usdcc::usd::ViewportLayersViewPanel;
using usdcc::usd::ViewportRendererViewPanel;
using usdcc::usd::ViewportViewPanel;

namespace {
const PXR_NS::TfToken kEmbree("HdEmbreeRendererPlugin");
const PXR_NS::TfToken kStorm("HdStormRendererPlugin");
const PXR_NS::TfToken kMissing("HdNoSuchRendererPlugin");

// Whether `panel` shows the settings of `layer` of `viewport`; empty: of its own renderer.
bool showsLayer(const ViewportRendererViewPanel& panel, const ViewportViewPanel& viewport, const char* layer) {
    const ViewportRendererViewPanel::Target target = panel.target();
    return target.viewport == viewport.id() && target.layer == layer;
}

// What the engines made for one ViewportLayers were asked, by renderer.
struct Record {
    int made = 0;
    int freed = 0;
    int stagesReleased = 0;
    int scenesLeft = 0;
    int selections = 0;
    bool halted = false;
    bool converged = true;
    int rendersLeft = 0;  // until it has converged, whatever `converged` says
    int throwsLeft = 0;
    std::map<PXR_NS::TfToken, PXR_NS::VtValue> settings;
    PXR_NS::GfVec2i size{0, 0};
    PXR_NS::SdfPath renderPass;
    PXR_NS::SdfPathVector selected;
    PXR_NS::HdFormat format = PXR_NS::HdFormatFloat16Vec4;
    std::vector<PXR_NS::UsdImagingGLRenderParams> rendered;
    std::optional<ViewportHydra::Hit> hit;  // what a pick gives
    bool pickThrows = false;
    std::vector<PXR_NS::UsdImagingGLRenderParams> picked;
    PXR_NS::VtDictionary stats;
    bool tellsMirrorLines = false;
    bool mirrorLinesApart = false;
    std::shared_ptr<const usdcc::usd::MirrorLines> mirrorLines;
    std::vector<std::pair<std::string, PXR_NS::HdCommandArgs>> commands;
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
    PXR_NS::HdCommandDescriptors rendererCommands() const override {
        return {PXR_NS::HdCommandDescriptor(PXR_NS::TfToken("write"), "Write",
                                            {PXR_NS::HdCommandArgDescriptor(PXR_NS::TfToken("file"), PXR_NS::VtValue(std::string()))})};
    }
    bool runRendererCommand(const PXR_NS::TfToken& name, const PXR_NS::HdCommandArgs& args) override {
        m_record.commands.emplace_back(name.GetString(), args);
        return name == "write";
    }
    bool isPauseSupported() const override { return true; }
    bool isStopSupported() const override { return false; }
    bool pauseRenderer() override { return m_record.halted = true; }
    bool resumeRenderer() override {
        m_record.halted = false;
        return true;
    }
    bool stopRenderer() override { return false; }
    bool restartRenderer() override { return false; }
    PXR_NS::VtDictionary renderStats() const override { return m_record.stats; }
    bool isConverged() const override { return m_record.converged && m_record.rendersLeft == 0; }
    void requestColorAov() override {}
    PXR_NS::HdFormat colorBufferFormat() const override { return m_record.format; }
    std::vector<PXR_NS::TfToken> aovs() const override { return {PXR_NS::HdAovTokens->color}; }
    void setAov(const PXR_NS::TfToken&) override {}
    bool tellsMirrorLines() const override { return m_record.tellsMirrorLines; }
    void setMirrorLinesApart(bool apart) override { m_record.mirrorLinesApart = apart; }
    std::shared_ptr<const usdcc::usd::MirrorLines> mirrorLines() const override {
        return m_record.mirrorLinesApart ? m_record.mirrorLines : nullptr;
    }
    bool takesMirrorLines() const override { return false; }
    void setMirrorLines(std::vector<usdcc::usd::MirrorLinesLayer>) override {}
    void setRenderBufferSize(const PXR_NS::GfVec2i& size) override { m_record.size = size; }
    void setRenderViewport(const PXR_NS::GfVec4d&) override {}
    void setCameraState(const PXR_NS::GfMatrix4d&, const PXR_NS::GfMatrix4d&) override {}
    void setCameraLens(const std::optional<usdcc::usd::CameraLens>&) override {}
    void setCameraShutter(const std::optional<usdcc::usd::CameraShutter>&) override {}
    void setLightingState(const PXR_NS::GlfSimpleLightVector&, const PXR_NS::GlfSimpleMaterial&,
                          const PXR_NS::GfVec4f&) override {}
    void setEffects(const Effects&) override {}
    void releaseStage() override { ++m_record.stagesReleased; }
    void leaveSharedScene() override { ++m_record.scenesLeft; }
    bool drawsOutline() const override { return false; }
    void setOutline(const Outline&) override {}
    void render(const PXR_NS::UsdPrim&, const PXR_NS::UsdImagingGLRenderParams& params) override {
        if (m_record.throwsLeft > 0) {
            --m_record.throwsLeft;
            throw std::runtime_error("a stand-in's failure");
        }
        m_record.rendered.push_back(params);
        if (m_record.rendersLeft > 0) --m_record.rendersLeft;
    }
    void setPrimvarColoring(std::shared_ptr<const usdcc::usd::PrimvarColorSceneIndex::State>) override {}
    void setRenderPass(const PXR_NS::SdfPath& pass) override { m_record.renderPass = pass; }
    void setSelectionColor(const PXR_NS::GfVec4f&) override {}
    void setSelected(const PXR_NS::SdfPathVector& paths) override {
        m_record.selected = paths;
        ++m_record.selections;
    }
    std::shared_ptr<const usdcc::usd::SelectedPixels> selectedPixels() override { return nullptr; }
    std::optional<Hit> pick(const PXR_NS::GfMatrix4d&, const PXR_NS::GfMatrix4d&, const PXR_NS::UsdPrim&,
                            const PXR_NS::UsdImagingGLRenderParams& params) override {
        if (m_record.pickThrows) throw std::runtime_error("a stand-in's failure");
        m_record.picked.push_back(params);
        return m_record.hit;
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
    frame.fullSize = QSize(640, 400);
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
    const PXR_NS::SdfPath characters("/Render/Characters");
    PXR_NS::UsdRenderPass::Define(stage, characters);
    frame.selected = {PXR_NS::SdfPath("/World")};

    std::vector<ViewportLayer> layers{layerOf("1", kEmbree, ShadingMode::Wireframe), layerOf("2", kStorm, ShadingMode::Wireframe)};
    layers[0].renderPass = characters;
    layers[1].renderPass = PXR_NS::SdfPath("/Render/Gone");
    CHECK(renderers.draw(layers, frame).empty(), "both can be drawn");
    const Record& embree = records[kEmbree];
    const Record& storm = records[kStorm];
    CHECK(embree.made == 1 && storm.made == 1 && embree.rendered.size() == 1 && storm.rendered.size() == 1, "each once");
    CHECK(embree.size == PXR_NS::GfVec2i(320, 200) && embree.selected == frame.selected,
          "at the render scale's size, with the viewport's selection");
    CHECK(embree.renderPass == characters && storm.renderPass.IsEmpty(), "each its own pass, or the full scene for one that isn't there");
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

USDCC_TEST(viewport_layers_keep_their_pictures) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    ViewportLayers::Frame frame = frameOf(stage);
    std::vector<ViewportLayer> layers{layerOf("1", kEmbree), layerOf("2", kStorm)};
    Record& embree = records[kEmbree];
    Record& storm = records[kStorm];
    // How often each has rendered since the last time.
    std::size_t embreeSeen = 0, stormSeen = 0;
    const auto drawn = [&]() {
        renderers.draw(layers, frame);
        const std::pair<int, int> count(static_cast<int>(embree.rendered.size() - embreeSeen),
                                        static_cast<int>(storm.rendered.size() - stormSeen));
        embreeSeen = embree.rendered.size();
        stormSeen = storm.rendered.size();
        return count;
    };
    const std::pair<int, int> none(0, 0), both(1, 1), one(1, 0), other(0, 1);
    embree.converged = false;
    CHECK(drawn() == both, "both at first");
    CHECK(drawn() == one && drawn() == one && storm.selections == 1, "then the one that refines, alone");
    embree.converged = true;
    CHECK(!renderers.isConverged() && drawn() == one, "finished since its last frame: once more, for what came after it");
    CHECK(drawn() == none && renderers.isConverged(), "then neither");

    layers[0].opacity = 0.5;
    layers[0].blend = LayerBlend::DepthTested;
    layers[0].name = "Glow";
    std::swap(layers[0], layers[1]);
    CHECK(drawn() == none, "how they are blended isn't in their pictures");
    std::swap(layers[0], layers[1]);

    // Whatever is in them.
    ++frame.stageSerial;
    CHECK(drawn() == both, "an edit");
    frame.params.frame = PXR_NS::UsdTimeCode(7.0);
    CHECK(drawn() == both, "the time");
    frame.view = PXR_NS::GfMatrix4d(1.0).SetTranslate(PXR_NS::GfVec3d(1.0, 0.0, 0.0));
    CHECK(drawn() == both, "the camera");
    frame.lens = usdcc::usd::CameraLens{0.1, 5.0};
    CHECK(drawn() == both, "its lens");
    frame.shutter = usdcc::usd::CameraShutter{-0.25, 0.25, {}};
    CHECK(drawn() == both, "its shutter");
    frame.lights.emplace_back();
    CHECK(drawn() == both, "the lights");
    frame.ambient = PXR_NS::GfVec4f(1.0f);
    CHECK(drawn() == both, "the ambient light");
    frame.params.showGuides = true;
    CHECK(drawn() == both && storm.scenesLeft == 0, "a display option");
    frame.size = QSize(160, 100);
    CHECK(drawn() == both, "the size");
    layers[1].shading = ShadingMode::FlatShaded;
    CHECK(drawn() == other, "a layer's own shading");
    layers[0].settings[PXR_NS::TfToken("ambientOcclusionSamples")] = PXR_NS::VtValue(3);
    CHECK(drawn() == one, "or setting");
    layers[0].renderPass = PXR_NS::SdfPath("/Render/Characters");
    PXR_NS::UsdRenderPass::Define(stage, layers[0].renderPass);
    CHECK(drawn() == one, "or pass");
    renderers.settingsChanged();
    CHECK(drawn() == both, "Settings > Renderers");
    renderers.releaseStage();
    CHECK(drawn() == both, "a stage that went");
    CHECK(drawn() == none, "and nothing else");

    // A render scale of its own, of the viewport's size.
    layers[1].renderScale = 100;
    CHECK(drawn() == other && storm.size == PXR_NS::GfVec2i(640, 400) && embree.size == PXR_NS::GfVec2i(160, 100), "sharp over a small one");
    layers[1].renderScale = 25;
    CHECK(drawn() == other && storm.size == PXR_NS::GfVec2i(160, 100), "or small");
    layers[1].renderScale.reset();
    CHECK(drawn() == none, "the viewport's, which is as small");

    // What a shared render index has: they leave it before the viewport's renderer changes it.
    renderers.sceneChanges(frame.params);
    CHECK(storm.scenesLeft == 0, "nothing changes");
    frame.params.complexity = 1.3f;
    renderers.sceneChanges(frame.params);
    CHECK(storm.scenesLeft == 1 && embree.scenesLeft == 1 && drawn() == both, "the complexity");
    renderers.sceneChanges(frame.params);
    CHECK(storm.scenesLeft == 1, "once");
}

USDCC_TEST(viewport_layers_that_are_waited_for) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    const std::chrono::seconds ample(60);  // more than the slowest machine needs
    const std::chrono::milliseconds brief(20);
    renderers.setLongestWaits(ample, ample);
    ViewportLayers::Frame frame = frameOf(stage);
    std::vector<ViewportLayer> layers{layerOf("1", kEmbree)};
    Record& embree = records[kEmbree];
    // How often a frame asks for the picture, of a renderer that has it after `needed` times.
    const auto asked = [&](int needed) {
        embree.rendersLeft = needed;
        const std::size_t before = embree.rendered.size();
        renderers.draw(layers, frame);
        return static_cast<int>(embree.rendered.size() - before);
    };
    CHECK(asked(3) == 1 && !renderers.isConverged(), "not waited for: shown as far as it is");
    layers[0].waitForPicture = true;
    CHECK(asked(3) == 1, "nor once it is, while the picture only refines");
    frame.view.SetTranslate(PXR_NS::GfVec3d(0, 0, -5));
    CHECK(asked(3) == 3 && renderers.isConverged(), "the camera moved: done in the same frame");
    CHECK(asked(0) == 0, "and kept");
    ++frame.stageSerial;
    CHECK(asked(1) == 1, "one that is done at once isn't asked again");
    layers[0].shading = ShadingMode::HiddenLine;
    layers[0].renderer = kStorm;
    records[kStorm].rendersLeft = 4;
    renderers.draw(layers, frame);
    CHECK(records[kStorm].rendered.size() == 4 && records[kStorm].rendered[2].drawMode == PXR_NS::UsdImagingGLDrawMode::DRAW_GEOM_ONLY,
          "Hidden Line again with its surfaces: %zu", records[kStorm].rendered.size());
    layers[0] = layerOf("1", kEmbree);
    layers[0].waitForPicture = true;

    renderers.draw(layers, frame);
    renderers.setRunning(false);
    ++frame.stageSerial;
    CHECK(asked(3) == 1, "a halted one would never be done");
    renderers.setRunning(true);

    // One that takes longer is shown as far as it is, and refines from there.
    renderers.setLongestWaits(brief, brief);
    embree.converged = false;
    ++frame.stageSerial;
    CHECK(asked(0) > 1 && !renderers.isConverged(), "asked until the time is up");
    CHECK(asked(0) == 1, "once a frame after that");

    // One that says how far it has got shows this frame while it refines, so it gets the shorter
    // wait. Another one has nothing of this frame to show before it's done, and gets the longer.
    renderers.setLongestWaits(brief, ample);
    for (const auto& [key, value] : {std::pair("percentDone", PXR_NS::VtValue(12.0)),
                                     std::pair("progressText", PXR_NS::VtValue(std::string("3/25")))}) {
        embree.stats = {{key, value}};
        ++frame.stageSerial;
        CHECK(asked(0) > 1 && !renderers.isConverged(), "%s: until the shorter time is up", key);
    }
    embree.converged = true;
    renderers.setLongestWaits(std::chrono::milliseconds(0), ample);
    ++frame.stageSerial;
    CHECK(asked(3) == 1 && !renderers.isConverged(), "no time for one that refines");
    embree.stats = {{"mirrors", PXR_NS::VtValue(2)}};
    ++frame.stageSerial;
    CHECK(asked(3) == 3 && renderers.isConverged(), "but for one that says nothing of its progress");
    embree.throwsLeft = 1;
    ++frame.stageSerial;
    CHECK(renderers.draw(layers, frame).empty(), "one that fails is started afresh as ever");
}

USDCC_TEST(viewport_layers_have_settings_of_their_own) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    const ViewportLayers::Frame frame = frameOf(stage);
    const PXR_NS::TfToken samples("ambientOcclusionSamples");
    const usdcc::usd::RendererSettingValues defaults = usdcc::usd::rendererSettingDefaults(kEmbree);
    CHECK(defaults.contains(samples), "Embree has the setting");
    if (!defaults.contains(samples)) return;

    std::vector<ViewportLayer> layers{layerOf("1", kEmbree)};
    layers[0].settings[samples] = PXR_NS::VtValue(3);
    layers[0].settings[PXR_NS::TfToken("noSuchSetting")] = PXR_NS::VtValue(1);
    renderers.draw(layers, frame);
    const Record& embree = records[kEmbree];
    CHECK(embree.settings.at(samples) == PXR_NS::VtValue(3), "its own value");
    CHECK(!embree.settings.contains(PXR_NS::TfToken("noSuchSetting")), "but not one its renderer doesn't have");
    layers[0].settings[samples] = PXR_NS::VtValue(5);
    renderers.draw(layers, frame);
    CHECK(embree.settings.at(samples) == PXR_NS::VtValue(5), "an edit reaches it");
    layers[0].settings.clear();
    renderers.draw(layers, frame);
    CHECK(embree.settings.at(samples) == defaults.at(samples) && embree.made == 1, "and without it, the default, in the same engine");
}

USDCC_TEST(viewport_layers_run_commands) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    std::vector<ViewportLayer> layers{layerOf("1", kEmbree), layerOf("2", kStorm)};
    const PXR_NS::TfToken write("write");
    const PXR_NS::HdCommandArgs args{{"file", PXR_NS::VtValue(std::string("a.svg"))}};
    CHECK(renderers.rendererCommands("1").empty() && !renderers.runRendererCommand("1", write, args), "none before it is drawn");
    renderers.draw(layers, frameOf(stage));
    const std::size_t drawn = records[kEmbree].rendered.size();
    CHECK(renderers.rendererCommands("1").size() == 1 && renderers.rendererCommands("3").empty(), "its renderer's, and none of a layer there isn't");
    CHECK(renderers.runRendererCommand("1", write, args), "it runs");
    CHECK(records[kEmbree].commands.size() == 1 && records[kEmbree].commands[0].second == args && records[kStorm].commands.empty(),
          "in that layer's renderer, with its arguments");
    renderers.draw(layers, frameOf(stage));
    CHECK(records[kEmbree].rendered.size() == drawn + 1, "which draws again, as a command may change its picture");
    layers[0].enabled = false;
    renderers.draw(layers, frameOf(stage));
    CHECK(renderers.rendererCommands("1").empty(), "none while it is off");
}

USDCC_TEST(viewport_layers_picking_and_progress) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    const ViewportLayers::Frame frame = frameOf(stage);
    const PXR_NS::SdfPath characters("/Render/Characters");
    PXR_NS::UsdRenderPass::Define(stage, characters);
    std::vector<ViewportLayer> layers{layerOf("1", kEmbree), layerOf("2", kStorm, ShadingMode::HiddenLine)};
    using Hit = ViewportHydra::Hit;
    // The camera looks down -Z, so a point at -2 is in front of one at -5.
    const auto at = [](const char* prim, double z) { return Hit{PXR_NS::SdfPath(prim), PXR_NS::GfVec3d(0.0, 0.0, z)}; };
    const auto picked = [&](const std::vector<ViewportLayer>& from, const std::optional<Hit>& under = std::nullopt) {
        const std::optional<Hit> hit =
            renderers.pick(from, {under, {}}, PXR_NS::GfMatrix4d(1.0), PXR_NS::GfMatrix4d(1.0), stage, frame.params);
        return hit ? hit->prim.GetString() : std::string("nothing");
    };
    Record& embree = records[kEmbree];
    Record& storm = records[kStorm];
    embree.hit = at("/Below", -5.0);
    CHECK(picked(layers) == "nothing", "nothing before they are drawn");
    renderers.draw(layers, frame);
    CHECK(picked(layers) == "/Below" && storm.picked.size() == 1, "the one below, where the one on top has nothing");
    CHECK(!storm.picked.empty() && storm.picked[0].drawMode == PXR_NS::UsdImagingGLDrawMode::DRAW_GEOM_ONLY,
          "Hidden Line by its surfaces");
    storm.hit = at("/Above", -5.0);
    CHECK(picked(layers) == "/Above", "as near: the one on top");
    embree.hit = at("/Below", -2.0);
    CHECK(picked(layers) == "/Below", "the nearest, whichever has it");
    std::vector<ViewportLayer> off = layers;
    off[0].enabled = false;
    CHECK(picked(off) == "/Above", "one that is off isn't asked");

    // With something of the viewport's own there.
    embree.picked.clear();
    storm.picked.clear();
    CHECK(picked(layers, at("/Base", -9.0)) == "/Base" && embree.picked.empty() && storm.picked.empty(),
          "the same pass has the same prims: not asked");
    layers[0].renderPass = characters;
    CHECK(picked(layers, at("/Base", -9.0)) == "/Below" && storm.picked.empty(), "another pass can have one in front of it");
    CHECK(picked(layers, at("/Base", -1.0)) == "/Base" && picked(layers, at("/Base", -2.0)) == "/Base", "or behind it, or as near");
    layers[0].renderPass = {};

    storm.pickThrows = true;
    CHECK(picked(layers) == "/Below" && storm.freed == 1 && !renderers.isConverged(),
          "one that fails is passed over, and started afresh with the next frame");
    renderers.draw(layers, frame);
    CHECK(storm.made == 2, "that is this one");

    CHECK(!renderers.progress("1") && !renderers.progress("3"), "none of one that is done, or isn't there");
    embree.converged = false;
    embree.stats["percentDone"] = PXR_NS::VtValue(43.0);
    embree.stats["progressText"] = PXR_NS::VtValue(std::string("95/256"));
    const std::optional<usdcc::usd::HudProgress> progress = renderers.progress("1");
    CHECK(progress && progress->percentDone == 43.0 && progress->text == "95/256", "what its renderer says while it refines");
}

USDCC_TEST(viewport_layers_that_fail) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    ViewportLayers::Frame frame = frameOf(stage);

    // A renderer that isn't there: the default one made in its place isn't used.
    std::vector<ViewportLayers::Failure> failures = renderers.draw({layerOf("1", kMissing), layerOf("2", kEmbree)}, frame);
    CHECK(failures.size() == 1 && failures[0].id == "1", "named");
    CHECK(records[kStorm].rendered.empty() && records[kStorm].freed == 1, "and not replaced by Storm");
    CHECK(records[kEmbree].rendered.size() == 1, "the other one is drawn");

    // One failure starts it afresh, a second in a row gives it up.
    const std::vector<ViewportLayer> embree{layerOf("2", kEmbree)};
    records[kEmbree].throwsLeft = 1;
    ++frame.stageSerial;  // or its picture still stands
    CHECK(renderers.draw(embree, frame).empty() && !renderers.isConverged(), "failed once: another frame is wanted");
    CHECK(renderers.draw(embree, frame).empty() && records[kEmbree].made == 2 && records[kEmbree].rendered.size() == 2,
          "which draws with a fresh engine");
    records[kEmbree].throwsLeft = 2;
    ++frame.stageSerial;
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

USDCC_TEST(viewport_layers_with_lines_in_mirrors) {
    TestSettings testSettings;
    const auto stage = PXR_NS::UsdStage::CreateInMemory();
    Records records;
    ViewportLayers renderers(standIns(records));
    ViewportLayers::Frame frame = frameOf(stage);
    std::vector<ViewportLayer> layers{layerOf("1", kEmbree), layerOf("2", kStorm)};
    layers[0].opacity = 0.5;
    Record& embree = records[kEmbree];
    Record& storm = records[kStorm];
    embree.tellsMirrorLines = true;
    embree.mirrorLines = std::make_shared<const usdcc::usd::MirrorLines>();

    CHECK(renderers.drawMirrorLines(layers, frame).empty() && embree.made == 0, "nothing for a renderer that takes none");
    renderers.draw(layers, frame);
    CHECK(!embree.mirrorLinesApart && embree.rendered.size() == 1, "and the layer has all lines in its picture");

    frame.mirrorLinesTaken = true;
    std::vector<usdcc::usd::MirrorLinesLayer> lines = renderers.drawMirrorLines(layers, frame);
    CHECK(lines.size() == 1 && lines[0].lines == embree.mirrorLines && lines[0].opacity == 0.5f, "its lines, at its opacity");
    CHECK(embree.mirrorLinesApart && !storm.mirrorLinesApart, "which aren't in its picture any more");
    CHECK(embree.rendered.size() == 2 && storm.rendered.size() == 1, "only that layer is drawn ahead");
    embree.converged = false;
    CHECK(renderers.draw(layers, frame).empty() && embree.rendered.size() == 2, "and not a second time in the frame");
    renderers.drawMirrorLines(layers, frame);
    renderers.draw(layers, frame);
    CHECK(embree.rendered.size() == 3, "but once in the next, as it refines");
    embree.converged = true;
    renderers.drawMirrorLines(layers, frame);
    renderers.draw(layers, frame);
    const std::size_t drawn = embree.rendered.size();
    CHECK(renderers.drawMirrorLines(layers, frame) == lines && renderers.draw(layers, frame).empty() &&
              embree.rendered.size() == drawn,
          "a finished picture still has the same ones");
    embree.mirrorLines.reset();
    CHECK(renderers.drawMirrorLines(layers, frame).empty(), "none in a scene without mirrors");
    layers[0].enabled = false;
    CHECK(renderers.drawMirrorLines(layers, frame).empty() && embree.freed == 1, "or of a layer that is off");

    // Failing ahead is as failing in draw(): a fresh start with the next frame, then given up.
    layers[0].enabled = true;
    embree.throwsLeft = 2;
    CHECK(renderers.drawMirrorLines(layers, frame).empty() && renderers.draw(layers, frame).empty() && !renderers.isConverged(),
          "failed once: another frame is wanted");
    CHECK(embree.throwsLeft == 1, "and it isn't tried twice in one");
    CHECK(renderers.drawMirrorLines(layers, frame).empty(), "failed again");
    const std::vector<ViewportLayers::Failure> failures = renderers.draw(layers, frame);
    CHECK(failures.size() == 1 && failures[0].id == "1", "which draw() names, once");
}

USDCC_TEST(viewport_mirror_lines_in_a_picture) {
    using PXR_NS::GfHalf;
    using usdcc::usd::MirrorLines;
    using usdcc::usd::MirrorLinesLayer;
    const auto half = PXR_NS::HdFormatFloat16Vec4;
    const auto whole = PXR_NS::HdFormatFloat32Vec4;
    const auto close = [](float a, float b) { return std::abs(a - b) < 1e-3f; };

    // The coverage: alpha, whatever else there is.
    const std::vector<float> lines{9, 9, 9, 1, 0, 0, 0, 0.5f, 0, 0, 0, 0, 0, 0, 0, std::nanf("")};
    const auto cover = std::make_shared<const MirrorLines>(usdcc::usd::mirrorLinesOf(whole, lines.data(), 4, 1));
    CHECK(cover->coverage == (std::vector<float>{1, 0.5f, 0, 0}) && cover->width == 4 && cover->height == 1, "from the alpha");
    const std::vector<float> none(16, 0.0f);
    CHECK(usdcc::usd::mirrorLinesOf(whole, none.data(), 4, 1).coverage.empty(), "none, without a line");
    CHECK(usdcc::usd::mirrorLinesOf(PXR_NS::HdFormatUNorm8Vec4, lines.data(), 4, 1).coverage.empty(), "or of another format");

    // A glowing mirror: 3 of its 4 units are its own.
    const auto picture = [] {
        std::vector<GfHalf> pixels;
        for (int i = 0; i < 4; ++i) pixels.insert(pixels.end(), {GfHalf(4.0f), GfHalf(0.5f), GfHalf(0.0f), GfHalf(1.0f)});
        return pixels;
    };
    std::vector<float> reflected;
    for (int i = 0; i < 4; ++i) reflected.insert(reflected.end(), {1.0f, 2.0f, 1.0f, 1.0f});
    std::vector<GfHalf> color = picture();
    CHECK(usdcc::usd::takeMirrorLines(half, color.data(), whole, reflected.data(), 4, 1, {{cover, 1.0f}}), "both formats known");
    CHECK(close(color[0], 3.0f) && close(color[4], 3.5f) && close(color[8], 4.0f), "a line takes the reflected light only");
    CHECK(close(color[1], 0.0f) && close(color[5], 0.25f), "but no more than there is, where noise says so");
    CHECK(close(color[2], 0.0f) && close(color[3], 1.0f), "nor of what isn't there, or the alpha");

    color = picture();
    usdcc::usd::takeMirrorLines(half, color.data(), whole, reflected.data(), 4, 1, {{cover, 0.5f}, {cover, 0.5f}});
    CHECK(close(color[0], 3.25f), "two layers at half their opacity cover three quarters: %g", static_cast<double>(color[0]));

    // While the renderer doesn't know the reflected light: no alpha either.
    color = picture();
    usdcc::usd::takeMirrorLines(half, color.data(), whole, none.data(), 4, 1, {{cover, 1.0f}});
    CHECK(close(color[0], 2.0f) && close(color[4], 3.0f) && close(color[8], 4.0f), "half of everything");

    // Lines of another size: between the nearest pixels.
    const auto small = std::make_shared<const MirrorLines>(MirrorLines{2, 1, {1.0f, 0.0f}});
    color = picture();
    usdcc::usd::takeMirrorLines(half, color.data(), whole, reflected.data(), 4, 1, {{small, 1.0f}});
    CHECK(close(color[0], 3.0f) && close(color[4], 3.25f) && close(color[8], 3.75f) && close(color[12], 4.0f), "scaled up");

    std::vector<GfHalf> kept = picture();
    CHECK(!usdcc::usd::takeMirrorLines(PXR_NS::HdFormatUNorm8Vec4, kept.data(), whole, reflected.data(), 2, 1, {{cover, 1.0f}}) &&
              kept == picture(),
          "display colors are left alone");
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
    layers[0].name = "Lines";
    layers[0].renderScale = 50;
    layers[0].waitForPicture = true;
    layers[0].blend = LayerBlend::DepthTested;
    layers[0].renderPass = PXR_NS::SdfPath("/Render/Characters");
    layers[0].settings[PXR_NS::TfToken("volumeRaymarchingStepSize")] = PXR_NS::VtValue(2.5f);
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
    entries.append(QJsonObject{{"id", "4"}, {"renderer", "HdEmbreeRendererPlugin"}, {"opacity", 7}, {"shading", "sparkly"}, {"blend", "sideways"}, {"renderScale", 60}, {"waitForPicture", "maybe"}, {"renderPass", "not a path"}, {"settings", 3}});
    broken.insert("layers", entries);
    restored->restoreSessionState(broken);
    std::vector<ViewportLayer> kept = layers;
    kept.push_back(layerOf("4", kEmbree));
    CHECK(restored->hydraWindow()->layers() == kept, "an id twice, no renderer or no id; odd values are the defaults");
    restored->restoreSessionState(QJsonObject{});
    CHECK(restored->hydraWindow()->layers().empty(), "an older session has none");
}

USDCC_TEST(viewport_layers_list) {
    TestSettings testSettings;
    usdcc::usd::StageManager stages;
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    const auto ids = [&]() {
        std::string all;
        for (const ViewportLayer& layer : window->layers()) all += layer.id;
        return all;
    };
    CHECK(window->addLayer(kStorm) == "1" && window->addLayer(kEmbree, "Look", LayerBlend::DepthTested) == "2" &&
              window->addLayer(kStorm) == "3",
          "an id each");
    CHECK(window->layer("1")->shading == ShadingMode::HiddenLine && window->layer("2")->shading == ShadingMode::SmoothShaded,
          "Storm in Hidden Line, so what is under it shows");
    CHECK(window->layerTitle(*window->layer("2")) == "Look" && window->layerTitle(*window->layer("1")) == "HdStormRendererPlugin",
          "named, or as its renderer: by its id before there is an engine to ask");
    CHECK(window->moveLayer("1", 1) && ids() == "213", "up by one: %s", ids().c_str());
    CHECK(window->moveLayer("1", 9) && ids() == "231" && window->moveLayer("1", -4) && ids() == "123", "as far as there is");
    CHECK(!window->moveLayer("9", 0) && !window->removeLayer("9") && !window->layer("9") &&
              !window->editLayer("9", [](ViewportLayer& layer) { layer.opacity = 0.0; }),
          "one that isn't there");
    window->editLayer("2", [](ViewportLayer& layer) { layer.settings[PXR_NS::TfToken("x")] = PXR_NS::VtValue(1); });
    CHECK(window->setLayerRenderer("2", kStorm) && window->layer("2")->settings.empty() &&
              window->layer("2")->shading == ShadingMode::HiddenLine,
          "another renderer: none of the old one's settings");
    CHECK(window->removeLayer("2") && ids() == "13" && window->addLayer(kEmbree) == "2", "a freed id is used again");

    window->editLayer("1", [](ViewportLayer& layer) { layer.renderPass = PXR_NS::SdfPath("/Render/Pass"); });
    window->setStage(PXR_NS::UsdStage::CreateInMemory());
    CHECK(window->layer("1")->renderPass.IsEmpty() && window->layers().size() == 3, "another stage: its pass was the last one's");
}

USDCC_TEST(viewport_layers_without_the_base) {
    TestSettings testSettings;
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    int changes = 0;
    QObject::connect(window, &usdcc::usd::HydraViewportWindow::layersChanged, window, [&changes]() { ++changes; });
    window->setBaseShown(false);
    CHECK(window->isBaseShown() && changes == 0 && !panel->saveSessionState().contains("baseShown"), "always shown without layers");

    window->setLayers({layerOf("1", kStorm), layerOf("2", kEmbree)});
    changes = 0;
    window->setBaseShown(false);
    window->setBaseShown(false);
    CHECK(!window->isBaseShown() && changes == 1, "hidden, and said once");
    std::unique_ptr<usdcc::ui::ViewPanel> copy(panel->duplicate());
    CHECK(!static_cast<ViewportViewPanel*>(copy.get())->hydraWindow()->isBaseShown(), "in a duplicate too");
    auto restored = std::make_unique<ViewportViewPanel>(&stages, nullptr, toolSet, nullptr);
    QJsonObject state = panel->saveSessionState();
    restored->restoreSessionState(state);
    CHECK(!restored->hydraWindow()->isBaseShown(), "and in a session");
    state.remove("baseShown");
    restored->restoreSessionState(state);
    CHECK(restored->hydraWindow()->isBaseShown() && restored->hydraWindow()->layers().size() == 2, "an older session shows it");

    window->removeLayer("1");
    CHECK(!window->isBaseShown(), "still hidden with one layer left");
    window->removeLayer("2");
    CHECK(window->isBaseShown(), "and back with the last one gone");
}

USDCC_TEST(viewport_layers_panel) {
    TestSettings testSettings;
    usdcc::usd::StageManager stages;
    auto panel = std::make_unique<ViewportViewPanel>(&stages, nullptr, std::make_shared<usdcc::tools::ToolSet>(), nullptr);
    usdcc::usd::HydraViewportWindow* window = panel->hydraWindow();
    ViewportLayersViewPanel layersPanel(&stages, nullptr);
    layersPanel.show();  // it follows what changes only while it can be seen
    auto* list = layersPanel.findChild<QListWidget*>("layersList");
    auto* name = layersPanel.findChild<QLineEdit*>("layerName");
    auto* shading = layersPanel.findChild<QComboBox*>("layerShading");
    auto* blend = layersPanel.findChild<QComboBox*>("layerBlend");
    auto* renderer = layersPanel.findChild<QComboBox*>("layerRenderer");
    auto* pass = layersPanel.findChild<QComboBox*>("layerPass");
    auto* opacity = layersPanel.findChild<QDoubleSpinBox*>("layerOpacity");
    auto* scale = layersPanel.findChild<QComboBox*>("layerScale");
    auto* wait = layersPanel.findChild<QCheckBox*>("layerWait");
    auto* up = layersPanel.findChild<QPushButton*>("layersUp");
    auto* down = layersPanel.findChild<QPushButton*>("layersDown");
    auto* remove = layersPanel.findChild<QPushButton*>("layersRemove");
    auto* settings = layersPanel.findChild<QPushButton*>("layerSettings");
    CHECK(list && name && shading && blend && renderer && pass && opacity && scale && wait && up && down && remove && settings, "its fields");
    if (!(list && name && shading && blend && renderer && pass && opacity && scale && wait && up && down && remove && settings)) return;
    CHECK(list->count() == 1 && list->item(0)->text() == "Base" && !(list->item(0)->flags() & Qt::ItemIsUserCheckable) &&
              list->item(0)->checkState() == Qt::Checked && !name->isEnabled() && !remove->isEnabled(),
          "only the base without layers, which can't be hidden");

    window->addLayer(kStorm, "Lines");
    window->addLayer(kEmbree);
    CHECK(list->count() == 3 && list->item(0)->text() == "HdEmbreeRendererPlugin" && list->item(1)->text() == "Lines" &&
              list->item(2)->text() == "Base",
          "it follows, the one on top first and the base last");
    list->setCurrentRow(1);
    CHECK(name->isEnabled() && name->text() == "Lines" && shading->isEnabled() && !down->isEnabled() && up->isEnabled(), "Storm's, at the bottom");
    CHECK(shading->currentText() == "Hidden Line" && renderer->currentData().toString() == "HdStormRendererPlugin", "as it is");
    // What the user does to a combo box, which `activated` tells from a program's change.
    const auto choose = [](QComboBox* box, const QString& text) {
        const int at = box->findText(text);
        box->setCurrentIndex(at);
        Q_EMIT box->activated(at);
    };
    choose(shading, "Wireframe");
    choose(blend, "Depth Tested");
    CHECK(scale->currentIndex() == 0, "at the viewport's render scale");
    choose(scale, "50 %");
    opacity->setValue(40.0);
    name->setText("Edges");
    Q_EMIT name->textEdited("Edges");
    const ViewportLayer* edited = window->layer("1");
    CHECK(edited->shading == ShadingMode::Wireframe && edited->blend == LayerBlend::DepthTested && edited->opacity == 0.4 &&
              edited->name == "Edges" && edited->renderScale == 50 && list->item(1)->text() == "Edges",
          "each at once");
    choose(scale, "As the viewport");
    CHECK(!edited->renderScale, "and the viewport's scale again");
    CHECK(!wait->isChecked() && !edited->waitForPicture, "not waited for");
    wait->click();
    CHECK(edited->waitForPicture && wait->isChecked() && !window->layer("2")->waitForPicture, "or waited for");
    CHECK(window->layer("2")->opacity == 1.0 && window->layer("2")->name.empty(), "the other one isn't touched");
    CHECK(pass->count() == 1, "no passes without a stage");

    up->click();
    CHECK(window->layers()[1].id == "1" && list->currentRow() == 0 && list->item(0)->text() == "Edges", "moved up, and still picked");
    down->click();
    CHECK(window->layers()[0].id == "1" && list->currentRow() == 1, "and down");
    list->item(1)->setCheckState(Qt::Unchecked);
    CHECK(!window->layer("1")->enabled, "its tick is Show");
    // As a drag in the list does.
    list->model()->moveRow(QModelIndex(), 1, QModelIndex(), 0);
    QCoreApplication::processEvents();
    CHECK(window->layers()[1].id == "1" && window->layers().size() == 2, "a drag puts them in order");

    // The base: its tick, its place and its own settings.
    list->item(2)->setCheckState(Qt::Unchecked);
    CHECK(!window->isBaseShown() && window->layer("1") && window->layer("2"), "its tick hides it");
    window->setBaseShown(true);
    CHECK(list->item(2)->checkState() == Qt::Checked, "and follows");
    CHECK(!(list->item(2)->flags() & Qt::ItemIsDragEnabled) && (list->item(0)->flags() & Qt::ItemIsDragEnabled), "it stays where it is");
    list->model()->moveRow(QModelIndex(), 1, QModelIndex(), 3);
    QCoreApplication::processEvents();
    CHECK(list->item(2)->text() == "Base" && window->layers()[0].id == "2" && window->layers().size() == 2,
          "also when a layer is dropped under it");
    list->setCurrentRow(2);
    CHECK(!name->isEnabled() && !remove->isEnabled() && !up->isEnabled() && !down->isEnabled() && settings->isEnabled(), "nothing else to edit");
    ViewportRendererViewPanel settingsPanel(&stages, nullptr);
    settingsPanel.show();
    settings->click();
    CHECK(showsLayer(settingsPanel, *panel, ""), "the viewport's own settings");

    // A layer's settings.
    list->setCurrentRow(1);
    settings->click();
    CHECK(showsLayer(settingsPanel, *panel, "2"), "the picked layer's");
    auto* samples = settingsPanel.findChild<QSpinBox*>("rendererSetting_ambientOcclusionSamples");
    CHECK(samples != nullptr, "Embree's");
    if (samples) {
        samples->setValue(7);
        const PXR_NS::TfToken key("ambientOcclusionSamples");
        CHECK(window->layer("2")->settings.contains(key) && window->layer("2")->settings.at(key) == PXR_NS::VtValue(7) &&
                  panel->rendererOverrides().empty(),
              "the layer's, not the viewport's");
    }
    remove->click();
    CHECK(window->layers().size() == 1 && window->layers()[0].id == "1" && list->count() == 2, "Remove");
    CHECK(showsLayer(settingsPanel, *panel, "") && settingsPanel.isPinned(),
          "whose settings give way to the viewport's own");
    CHECK(!panel->showRendererSettings("2"), "and don't open again");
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
        CHECK(layers && layers->actions().size() == 6, "two layers, the base, a separator, Add Layer and Edit Layers");
        if (layers && layers->actions().size() == 6) {
            CHECK(layers->actions()[0]->menu()->objectName() == "viewportLayer_2" &&
                      layers->actions()[1]->menu()->objectName() == "viewportLayer_1" &&
                      layers->actions()[2]->menu()->objectName() == "viewportBase",
                  "the one on top first, the base last");
        }
        auto* storm = menu.findChild<QMenu*>("viewportLayer_1");
        auto* hidden = storm ? storm->findChild<QAction*>("layerShading_hiddenLine") : nullptr;
        auto* full = storm ? storm->findChild<QAction*>("layerOpacity_100") : nullptr;
        CHECK(hidden && hidden->isChecked() && full && full->isChecked(), "its shading and opacity are ticked");
        auto* embree = menu.findChild<QMenu*>("viewportLayer_2");
        CHECK(embree && !embree->findChild<QAction*>("layerShading_hiddenLine"), "only Storm draws the shading modes");
        const QList<QAction*> entries = embree ? embree->actions() : QList<QAction*>();
        const qsizetype last = entries.size() - 1;
        CHECK(last >= 4 && entries[last]->objectName() == "layerRemove" && entries[last - 1]->isSeparator() &&
                  entries[last - 2]->objectName() == "layerRendererSettings" && entries[last - 3]->isSeparator(),
              "Settings in Viewport Renderer between separators, above Remove");
    }
    CHECK(choose("viewportLayer_1", "layerShading_wireframe") && window->layers()[0].shading == ShadingMode::Wireframe, "Shading");
    CHECK(choose("viewportLayer_1", "layerOpacity_25") && window->layers()[0].opacity == 0.25, "Opacity");
    CHECK(choose("viewportLayer_2", "layerWait") && window->layers()[1].waitForPicture && !window->layers()[0].waitForPicture &&
              choose("viewportLayer_2", "layerWait") && !window->layers()[1].waitForPicture,
          "Wait for Its Picture, on and off");
    CHECK(choose("viewportLayer_2", "layerShow") && !window->layers()[1].enabled && window->layers()[0].enabled, "Show");
    CHECK(choose("viewportBase", "baseShow") && !window->isBaseShown() && choose("viewportBase", "baseShow") && window->isBaseShown(),
          "the base's Show, off and on");
    ViewportRendererViewPanel settingsPanel(&stages, nullptr);
    settingsPanel.show();
    CHECK(choose("viewportLayer_2", "layerRendererSettings"), "Settings in Viewport Renderer");
    CHECK(showsLayer(settingsPanel, *panel, "2") &&
              settingsPanel.findChild<QSpinBox*>("rendererSetting_ambientOcclusionSamples"),
          "the layer's own, of its renderer");
    CHECK(choose("viewportLayer_1", "layerRemove") && window->layers().size() == 1 && window->layers()[0].id == "2", "Remove");
}
