// A viewport's setup as prims of the stage (docs/in-progress/VIEWPORT_IN_STAGE.md): written and
// read again field by field, also over one in a sublayer; which one a stage opens with; and that
// final renders don't take its RenderSettings prims for theirs. Everything runs twice: here
// without the schema, and in the usdcc_viewport_schema test with it.
#include "test_harness.h"

#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/render/viewport_setup.h"
#include "usdcc/usd/viewport_schema.h"

#include <pxr/usd/pcp/node.h>
#include <pxr/usd/pcp/primIndex.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/primDefinition.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/schemaRegistry.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/xform.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/usd/usdRender/tokens.h>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::render;

namespace {

const SdfPath kMain("/Render/Viewports/Main");
const SdfPath kBase("/Render/Viewports/Main/Base");
const SdfPath kLines("/Render/Viewports/Main/Lines");

// A renderer with a setting of each kind.
class PathsRenderer : public FinalRenderer {
public:
    explicit PathsRenderer(std::string id = "test.paths") : m_id(std::move(id)) {}
    std::string id() const override { return m_id; }
    std::string name() const override { return "Test Paths"; }
    std::vector<std::string> namespaces() const override { return {"paths"}; }
    std::vector<RenderSettingField> settingsSchema() const override {
        using Type = RenderSettingField::Type;
        const auto field = [](const char* key, Type type, VtValue byDefault) {
            RenderSettingField result;
            result.attribute = settingAttribute("paths", key);
            result.rendererKey = TfToken(key);
            result.type = type;
            result.defaultValue = std::move(byDefault);
            return result;
        };
        std::vector<RenderSettingField> fields{
            field("samples", Type::Int, VtValue(16)), field("clamp", Type::Float, VtValue(1.0f)),
            field("caustics", Type::Bool, VtValue(false)), field("mode", Type::Choice, VtValue(std::string("fast"))),
            field("log:file", Type::String, VtValue(std::string()))};
        fields[0].role = roles::samples;
        fields[3].choices = {"fast", "best"};
        return fields;
    }
    std::unique_ptr<RenderTaskHandle> start(const RenderTask&, TaskCallbacks) override { return nullptr; }

private:
    std::string m_id;
};

struct Installed {
    std::shared_ptr<PathsRenderer> renderer = std::make_shared<PathsRenderer>();
    Installed() { FinalRenderers::instance().add(renderer); }
    ~Installed() { FinalRenderers::instance().remove(renderer->id()); }
};

UsdStageRefPtr sceneStage() {
    UsdStageRefPtr stage = UsdStage::CreateInMemory("shot.usda");
    UsdGeomCamera::Define(stage, SdfPath("/World/Cam"));
    return stage;
}

// A setup with something other than the default in every field.
ViewportSetup fullSetup() {
    ViewportSetup setup;
    setup.name = "My View";
    setup.orbit = {GfVec3d(1, 2, 3), 25.0, -30.0, 12.5, 4.0, 55.0, "top", true, 7.5};
    setup.camera = SdfPath("/World/Cam");
    setup.resolution = "1280x720";
    setup.aov = "depth";
    setup.ambientOcclusion = true;
    setup.fxaa = false;

    ViewportSetupRenderer base;
    base.id = "Base";
    base.name = "The base";
    base.enabled = false;
    base.renderer = "test.paths";
    base.settings = {{TfToken("samples"), VtValue(32)},
                     {TfToken("clamp"), VtValue(2.5f)},
                     {TfToken("caustics"), VtValue(true)},
                     {TfToken("mode"), VtValue(std::string("best"))},
                     {TfToken("log:file"), VtValue(std::string("render.log"))}};
    base.display.shading = "wireframe";
    base.display.complexity = "high";
    base.display.sceneMaterials = false;
    base.display.cullBackfaces = true;
    base.display.sceneLights = false;
    base.display.cameraLight = true;
    base.display.domeLight = true;
    base.display.domeLightTextures = false;
    base.display.colorView = "Raw";
    base.display.purposes = std::vector<TfToken>{TfToken("default"), TfToken("proxy")};
    base.renderPass = SdfPath("/Render/Sky");
    base.renderScale = 50;

    ViewportSetupRenderer lines;
    lines.id = "Lines";
    lines.name = "Lines, thin";
    lines.enabled = false;
    lines.renderer = "test.paths";
    lines.settings = {{TfToken("samples"), VtValue(4)}};
    lines.display.shading = "hiddenLine";
    lines.renderPass = SdfPath("/Render/Characters");
    lines.renderScale = 25;
    lines.opacity = 0.25;
    lines.blend = "depthTested";
    lines.waitForPicture = true;
    setup.renderers = {base, lines};
    return setup;
}

// Every field on its own: to its default, or to another value where the default isn't special.
struct Change {
    const char* name;
    std::function<void(ViewportSetup&)> apply;
};
std::vector<Change> changes() {
    return {
        {"nothing", [](ViewportSetup&) {}},
        {"name", [](ViewportSetup& s) { s.name.clear(); }},
        {"target", [](ViewportSetup& s) { s.orbit.target = GfVec3d(0); }},
        {"distance", [](ViewportSetup& s) { s.orbit.distance = 10.0; }},
        {"yaw", [](ViewportSetup& s) { s.orbit.yaw = 45.0; }},
        {"pitch", [](ViewportSetup& s) { s.orbit.pitch = 20.0; }},
        {"roll", [](ViewportSetup& s) { s.orbit.roll = 0.0; }},
        {"fov", [](ViewportSetup& s) { s.orbit.fov.reset(); }},
        {"view", [](ViewportSetup& s) { s.orbit.view = "persp"; }},
        {"orthographic", [](ViewportSetup& s) { s.orbit.orthographic = false; }},
        {"size", [](ViewportSetup& s) { s.orbit.size = 10.0; }},
        {"camera", [](ViewportSetup& s) { s.camera = SdfPath(); }},
        {"resolution to fill", [](ViewportSetup& s) { s.resolution = "fill"; }},
        {"resolution to the render settings'", [](ViewportSetup& s) { s.resolution = "renderSettings"; }},
        {"aov", [](ViewportSetup& s) { s.aov.reset(); }},
        {"ambient occlusion", [](ViewportSetup& s) { s.ambientOcclusion.reset(); }},
        {"fxaa", [](ViewportSetup& s) { s.fxaa.reset(); }},
        {"base name", [](ViewportSetup& s) { s.renderers[0].name.clear(); }},
        {"base enabled", [](ViewportSetup& s) { s.renderers[0].enabled = true; }},
        {"a setting less", [](ViewportSetup& s) { s.renderers[0].settings.erase(TfToken("samples")); }},
        {"another setting", [](ViewportSetup& s) { s.renderers[0].settings[TfToken("mode")] = VtValue(std::string("fast")); }},
        {"no settings", [](ViewportSetup& s) { s.renderers[0].settings.clear(); }},
        {"shading", [](ViewportSetup& s) { s.renderers[0].display.shading.reset(); }},
        {"complexity", [](ViewportSetup& s) { s.renderers[0].display.complexity.reset(); }},
        {"materials", [](ViewportSetup& s) { s.renderers[0].display.sceneMaterials.reset(); }},
        {"culling", [](ViewportSetup& s) { s.renderers[0].display.cullBackfaces.reset(); }},
        {"scene lights", [](ViewportSetup& s) { s.renderers[0].display.sceneLights.reset(); }},
        {"camera light", [](ViewportSetup& s) { s.renderers[0].display.cameraLight = false; }},
        {"dome light", [](ViewportSetup& s) { s.renderers[0].display.domeLight.reset(); }},
        {"dome map", [](ViewportSetup& s) { s.renderers[0].display.domeLightTextures = true; }},
        {"color view", [](ViewportSetup& s) { s.renderers[0].display.colorView.reset(); }},
        {"purposes", [](ViewportSetup& s) { s.renderers[0].display.purposes.reset(); }},
        {"base pass", [](ViewportSetup& s) { s.renderers[0].renderPass = SdfPath(); }},
        {"base scale", [](ViewportSetup& s) { s.renderers[0].renderScale.reset(); }},
        {"layer name", [](ViewportSetup& s) { s.renderers[1].name.clear(); }},
        {"layer enabled", [](ViewportSetup& s) { s.renderers[1].enabled = true; }},
        {"layer settings", [](ViewportSetup& s) { s.renderers[1].settings.clear(); }},
        {"layer shading", [](ViewportSetup& s) { s.renderers[1].display.shading.reset(); }},
        {"layer pass", [](ViewportSetup& s) { s.renderers[1].renderPass = SdfPath(); }},
        {"layer scale", [](ViewportSetup& s) { s.renderers[1].renderScale.reset(); }},
        {"opacity", [](ViewportSetup& s) { s.renderers[1].opacity = 1.0; }},
        {"blend", [](ViewportSetup& s) { s.renderers[1].blend = "over"; }},
        {"wait", [](ViewportSetup& s) { s.renderers[1].waitForPicture = false; }},
        {"a layer less", [](ViewportSetup& s) { s.renderers.pop_back(); }},
        {"another layer",
         [](ViewportSetup& s) {
             ViewportSetupRenderer more;
             more.id = "More";
             more.renderer = "test.paths";
             s.renderers.push_back(more);
         }},
        {"everything", [](ViewportSetup& s) {
             ViewportSetupRenderer base;
             base.id = "Base";
             s = ViewportSetup();
             s.renderers = {base};
         }},
    };
}

bool write(const UsdStageRefPtr& stage, const SdfPath& path, ViewportSetup setup) {
    std::string error;
    const bool ok = writeViewportSetup(stage, path, setup, &error);
    if (!ok) std::printf("  writing: %s\n", error.c_str());
    return ok;
}

ViewportSetup read(const UsdStageRefPtr& stage, const SdfPath& path) {
    std::string error;
    std::optional<ViewportSetup> setup = readViewportSetup(stage, path, &error);
    if (!setup) std::printf("  reading: %s\n", error.c_str());
    return setup.value_or(ViewportSetup());
}

std::string text(const SdfLayerHandle& layer) {
    std::string result;
    layer->ExportToString(&result);
    return result;
}

UsdStageRefPtr stageFromText(const std::string& usda) {
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous("shot.usda");
    return layer->ImportFromString(usda) ? UsdStage::Open(layer) : UsdStageRefPtr();
}

}  // namespace

// First, as nothing can have made a stage yet.
USDCC_TEST(viewport_setup_schema) {
    const char* folder = std::getenv("USDCC_TEST_VIEWPORT_SCHEMA");
    if (!folder) {
        std::printf("  skipped: the schema isn't registered (run the usdcc_viewport_schema test)\n");
        return;
    }
    CHECK(usdcc::usd::registerViewportSchema(folder), "registered from %s", folder);
    CHECK(usdcc::usd::registerViewportSchema(folder), "again: no error");
    const UsdPrimDefinition* definition =
        UsdSchemaRegistry::GetInstance().FindConcretePrimDefinition(TfToken(usdcc::usd::kViewportPrimType));
    CHECK(definition, "OpenUSD knows the type");
    if (!definition) return;
    // A setup without a value is read as the schema says it is.
    UsdStageRefPtr stage = sceneStage();
    const UsdPrim prim = stage->DefinePrim(kMain, TfToken(usdcc::usd::kViewportPrimType));
    const ViewportSetupOrbit orbit;
    const auto number = [&prim](const char* name) {
        double value = -1.0;
        prim.GetAttribute(TfToken(name)).Get(&value);
        return value;
    };
    CHECK(number(viewportattr::orbitDistance) == orbit.distance && number(viewportattr::orbitYaw) == orbit.yaw &&
              number(viewportattr::orbitPitch) == orbit.pitch && number(viewportattr::orbitRoll) == orbit.roll &&
              number(viewportattr::orbitSize) == orbit.size,
          "the schema's defaults are the reader's");
    int version = 0;
    prim.GetAttribute(TfToken(viewportattr::version)).Get(&version);
    CHECK(version == kViewportSetupVersion, "and its version: %d", version);
    CHECK(prim.GetRelationship(TfToken(viewportattr::layers)).IsValid(), "and the layers are its relationship");
    // What a save writes of the setup's own is in the schema, with the schema's types.
    CHECK(write(stage, SdfPath("/Render/Viewports/Full"), fullSetup()), "written");
    for (const UsdProperty& property : stage->GetPrimAtPath(SdfPath("/Render/Viewports/Full")).GetAuthoredProperties()) {
        const TfToken name = property.GetName();
        CHECK(!property.IsCustom() && definition->GetSpecType(name) != SdfSpecTypeUnknown, "%s is in the schema", name.GetText());
        const UsdAttribute attr = property.As<UsdAttribute>();
        if (!attr) continue;
        CHECK(definition->GetAttributeDefinition(name).GetTypeName() == attr.GetTypeName(), "%s has its type", name.GetText());
    }
}

USDCC_TEST(viewport_setup_round_trip) {
    Installed installed;
    for (const Change& change : changes()) {
        // On a stage of its own, and over a full one.
        for (const bool over : {false, true}) {
            UsdStageRefPtr stage = sceneStage();
            if (over) write(stage, kMain, fullSetup());
            ViewportSetup setup = fullSetup();
            change.apply(setup);
            CHECK(write(stage, kMain, setup), "%s written", change.name);
            CHECK(read(stage, kMain) == setup, "%s is the same read again%s", change.name, over ? ", over a full setup" : "");
            // As a file, and flattened.
            const UsdStageRefPtr reopened = stageFromText(text(stage->GetRootLayer()));
            CHECK(reopened && read(reopened, kMain) == setup, "%s is the same from the file", change.name);
            const UsdStageRefPtr flat = UsdStage::Open(stage->Flatten());
            CHECK(flat && read(flat, kMain) == setup, "%s is the same flattened", change.name);
        }
    }
}

USDCC_TEST(viewport_setup_over_sublayer) {
    Installed installed;
    for (const Change& change : changes()) {
        const SdfLayerRefPtr below = SdfLayer::CreateAnonymous("below.usda");
        const SdfLayerRefPtr root = SdfLayer::CreateAnonymous("root.usda");
        root->SetSubLayerPaths({below->GetIdentifier()});
        const UsdStageRefPtr stage = UsdStage::Open(root);
        stage->SetEditTarget(below);
        CHECK(write(stage, kMain, fullSetup()), "the sublayer's");
        const std::string before = text(below);
        stage->SetEditTarget(root);
        ViewportSetup setup = fullSetup();
        change.apply(setup);
        CHECK(write(stage, kMain, setup), "%s written over it", change.name);
        CHECK(read(stage, kMain) == setup, "%s wins over the sublayer's", change.name);
        CHECK(text(below) == before, "%s leaves the sublayer alone", change.name);
        // And back to all of it, over the values that were blocked.
        CHECK(write(stage, kMain, fullSetup()) && read(stage, kMain) == fullSetup(), "%s and back", change.name);
    }
}

// The page's own example (§3), as someone else could have written it.
USDCC_TEST(viewport_setup_from_text) {
    Installed installed;
    const UsdStageRefPtr stage = stageFromText(R"(#usda 1.0
(
    customLayerData = {
        dictionary usdcc = {
            string viewportPrimPath = "/Render/Viewports/Main"
        }
    }
)
def Scope "Render"
{
    def Scope "Viewports"
    {
        def UsdccViewport "Main"
        {
            uniform int usdcc:viewport:version = 1
            rel usdcc:viewport:layers = [
                </Render/Viewports/Main/Base>,
                </Render/Viewports/Main/Lines>,
            ]
            def RenderSettings "Base"
            {
                rel camera = </World/Cam>
                uniform token[] includedPurposes = ["default", "proxy"]
                custom string usdcc:render:renderer = "test.paths"
                custom int paths:samples = 32
            }
            def RenderSettings "Lines" (
                displayName = "Lines"
            )
            {
                custom string usdcc:render:renderer = "test.paths"
                custom token usdcc:render:display:shading = "hiddenLine"
                custom double usdcc:viewport:opacity = 0.5
                custom rel usdcc:viewport:renderPass = </Render/Characters>
            }
            def RenderSettings "Parked"
            {
            }
        }
    }
}
)");
    CHECK(stage, "parsed");
    if (!stage) return;
    ViewportSetup expected;
    expected.hasOrbit = false;
    expected.camera = SdfPath("/World/Cam");
    expected.renderers.resize(2);
    expected.renderers[0].id = "Base";
    expected.renderers[0].renderer = "test.paths";
    expected.renderers[0].settings = {{TfToken("samples"), VtValue(32)}};
    expected.renderers[0].display.purposes = std::vector<TfToken>{TfToken("default"), TfToken("proxy")};
    expected.renderers[1].id = "Lines";
    expected.renderers[1].name = "Lines";
    expected.renderers[1].renderer = "test.paths";
    expected.renderers[1].display.shading = "hiddenLine";
    expected.renderers[1].opacity = 0.5;
    expected.renderers[1].renderPass = SdfPath("/Render/Characters");
    CHECK(read(stage, kMain) == expected, "the example, without the one that isn't listed");
    CHECK(stageViewportSetup(stage) == kMain, "which the stage opens with");
    CHECK(viewportSetups(stage) == std::vector<SdfPath>{kMain}, "its only one");
    // Saving leaves what isn't listed, and what isn't usdcc's.
    const UsdPrim base = stage->GetPrimAtPath(kBase);
    base.CreateAttribute(TfToken("studio:note"), SdfValueTypeNames->String).Set(std::string("keep"));
    base.CreateAttribute(TfToken("other:samples"), SdfValueTypeNames->Int).Set(3);
    CHECK(write(stage, kMain, fullSetup()), "written over it");
    CHECK(base.GetAttribute(TfToken("studio:note")).HasAuthoredValue() && base.GetAttribute(TfToken("other:samples")).HasAuthoredValue(),
          "a studio's attribute and another renderer's stay");
    CHECK(stage->GetPrimAtPath(kMain.AppendChild(TfToken("Parked"))), "and a prim that wasn't listed");
}

// Values no usdcc writes: a file by hand, or damaged.
USDCC_TEST(viewport_setup_bad_values) {
    Installed installed;
    const UsdStageRefPtr stage = sceneStage();
    CHECK(write(stage, kMain, fullSetup()), "written");
    const UsdPrim main = stage->GetPrimAtPath(kMain);
    const UsdPrim base = stage->GetPrimAtPath(kBase);
    const UsdPrim lines = stage->GetPrimAtPath(kLines);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    main.GetAttribute(TfToken(viewportattr::orbitDistance)).Set(-5.0);
    main.GetAttribute(TfToken(viewportattr::orbitYaw)).Set(nan);
    main.GetAttribute(TfToken(viewportattr::orbitTarget)).Set(GfVec3d(0, nan, 0));
    main.GetAttribute(TfToken(viewportattr::orbitFov)).Set(400.0);
    main.GetAttribute(TfToken(viewportattr::orbitView)).Set(TfToken("sideways"));
    base.GetAttribute(TfToken(viewportattr::renderScale)).Set(33);
    base.GetAttribute(UsdRenderTokens->resolution).Set(GfVec2i(0, 100000));
    base.GetAttribute(TfToken("paths:samples")).Block();
    lines.GetAttribute(TfToken(viewportattr::opacity)).Set(7.0);
    lines.GetAttribute(TfToken(viewportattr::blend)).Set(TfToken("multiply"));
    ViewportSetup expected = fullSetup();
    const ViewportSetupOrbit orbit;
    expected.orbit.distance = orbit.distance;
    expected.orbit.yaw = orbit.yaw;
    expected.orbit.target = orbit.target;
    expected.orbit.fov.reset();
    expected.orbit.view = orbit.view;
    expected.resolution = "fill";
    expected.renderers[0].renderScale.reset();
    expected.renderers[0].settings.erase(TfToken("samples"));
    expected.renderers[1].opacity = 1.0;
    expected.renderers[1].blend = "over";
    CHECK(read(stage, kMain) == expected, "what makes no sense is the default");

    // The base's prim gone: the layer over it doesn't take its place.
    stage->RemovePrim(kBase);
    ViewportSetup left = read(stage, kMain);
    CHECK(left.renderers.size() == 2 && left.renderers[0] == ViewportSetupRenderer() && left.renderers[1].id == "Lines",
          "a base without a renderer, then the layer");
    // Something that isn't inside the setup, or no RenderSettings.
    UsdRenderSettings::Define(stage, SdfPath("/Render/Settings"));
    UsdGeomXform::Define(stage, kMain.AppendChild(TfToken("Group")));
    main.GetRelationship(TfToken(viewportattr::layers))
        .SetTargets({kLines, SdfPath("/Render/Settings"), kMain.AppendChild(TfToken("Group"))});
    CHECK(read(stage, kMain).renderers.size() == 1, "only RenderSettings inside the setup are renderers");
    main.GetRelationship(TfToken(viewportattr::layers)).ClearTargets(true);
    left = read(stage, kMain);
    CHECK(left.renderers.size() == 1 && left.renderers[0] == ViewportSetupRenderer(), "none listed: a base alone");
}

USDCC_TEST(viewport_setup_names) {
    Installed installed;
    const UsdStageRefPtr stage = sceneStage();
    ViewportSetup setup;
    setup.renderers.resize(5);
    // A viewport's own ids are numbers, which no prim can be called.
    for (std::size_t i = 1; i < setup.renderers.size(); ++i) setup.renderers[i].id = std::to_string(i);
    setup.renderers[1].name = "Thin lines";
    setup.renderers[2].name = "Thin lines";
    setup.renderers[3].name = "Größe";
    setup.renderers[4].renderer = "test.paths";
    std::string error;
    CHECK(writeViewportSetup(stage, kMain, setup, &error), "written: %s", error.c_str());
    std::vector<std::string> ids;
    for (const ViewportSetupRenderer& renderer : setup.renderers) ids.push_back(renderer.id);
    CHECK(ids == std::vector<std::string>({"Base", "Thin_lines", "Thin_lines2", "Größe", "Test_Paths"}),
          "names from what they are called: %s %s %s %s %s", ids[0].c_str(), ids[1].c_str(), ids[2].c_str(), ids[3].c_str(),
          ids[4].c_str());
    CHECK(read(stage, kMain) == setup, "and the setup has them");
    // Again with those ids: the same prims, in another order.
    std::swap(setup.renderers[1], setup.renderers[3]);
    CHECK(writeViewportSetup(stage, kMain, setup, &error) && read(stage, kMain) == setup, "reordered");
    CHECK(stage->GetPrimAtPath(kMain).GetAllChildren().empty() == false &&
              std::distance(stage->GetPrimAtPath(kMain).GetChildren().begin(), stage->GetPrimAtPath(kMain).GetChildren().end()) == 5,
          "no prim more");

    CHECK(newViewportSetupPath(stage, "") == SdfPath("/Render/Viewports/Main2"), "Main is taken");
    CHECK(newViewportSetupPath(stage, "Key light") == SdfPath("/Render/Viewports/Key_light"), "a name with a space");
    CHECK(newViewportSetupPath(stage, "1st") == SdfPath("/Render/Viewports/_1st") ||
              SdfPath::IsValidIdentifier(newViewportSetupPath(stage, "1st").GetName()),
          "a name that starts with a digit: %s", newViewportSetupPath(stage, "1st").GetText());
}

USDCC_TEST(viewport_setup_removed_layer) {
    Installed installed;
    ViewportSetup alone = fullSetup();
    alone.renderers.pop_back();
    const UsdStageRefPtr stage = sceneStage();
    write(stage, kMain, fullSetup());
    CHECK(write(stage, kMain, alone) && !stage->GetPrimAtPath(kLines), "the prim of a layer taken away goes");

    const SdfLayerRefPtr below = SdfLayer::CreateAnonymous("below.usda");
    stage->GetRootLayer()->SetSubLayerPaths({below->GetIdentifier()});
    stage->GetRootLayer()->RemoveRootPrim(stage->GetRootLayer()->GetPrimAtPath(SdfPath("/Render")));
    stage->SetEditTarget(below);
    write(stage, kMain, fullSetup());
    stage->SetEditTarget(stage->GetRootLayer());
    CHECK(write(stage, kMain, alone) && read(stage, kMain) == alone, "one a sublayer has is no longer listed");
    CHECK(stage->GetPrimAtPath(kLines), "and its prim stays there");
}

USDCC_TEST(viewport_setup_missing_renderer) {
    const UsdStageRefPtr stage = sceneStage();
    {
        Installed installed;
        write(stage, kMain, fullSetup());
    }
    const std::string before = text(stage->GetRootLayer());
    ViewportSetup setup = read(stage, kMain);
    CHECK(setup.renderers.size() == 2 && setup.renderers[1].renderer == "test.paths" && setup.renderers[1].settings.empty(),
          "named, without settings");
    CHECK(write(stage, kMain, setup) && text(stage->GetRootLayer()) == before, "saved again, its settings are as they were");
    // The viewport has it switched off, and the user changed what isn't the renderer's.
    setup.renderers[1].enabled = true;
    setup.renderers[1].opacity = 0.75;
    setup.camera = SdfPath();
    CHECK(write(stage, kMain, setup), "saved with changes");
    {
        Installed installed;
        ViewportSetup wanted = fullSetup();
        wanted.renderers[1].opacity = 0.75;
        wanted.camera = SdfPath();
        CHECK(read(stage, kMain) == wanted, "they are written, but not whether it's drawn");
    }
    // Another renderer in its place is written.
    setup.renderers[1].renderer = "test.other";
    CHECK(write(stage, kMain, setup) && read(stage, kMain).renderers[1].renderer == "test.other", "another one is written");
}

USDCC_TEST(viewport_setup_pointer) {
    Installed installed;
    const UsdStageRefPtr stage = sceneStage();
    std::string error;
    write(stage, kMain, fullSetup());
    CHECK(stageViewportSetup(stage).IsEmpty(), "writing one doesn't open the stage with it");
    CHECK(setStageViewportSetup(stage, kMain, &error) && stageViewportSetup(stage) == kMain, "named");
    CHECK(text(stage->GetRootLayer()).find("string viewportPrimPath = \"/Render/Viewports/Main\"") != std::string::npos,
          "in the root layer's customLayerData:\n%s", text(stage->GetRootLayer()).substr(0, 300).c_str());
    // Other values there stay.
    VtDictionary custom = stage->GetRootLayer()->GetCustomLayerData();
    custom.SetValueAtPath("usdcc:validationProfile", VtValue(std::string("Film")));
    custom.SetValueAtPath("studio", VtValue(7));
    stage->GetRootLayer()->SetCustomLayerData(custom);
    const SdfPath other("/Elsewhere/View");
    write(stage, other, fullSetup());
    CHECK(viewportSetups(stage) == std::vector<SdfPath>{kMain}, "one elsewhere isn't found");
    CHECK(setStageViewportSetup(stage, other, &error) && viewportSetups(stage) == std::vector<SdfPath>({kMain, other}),
          "unless the stage opens with it");
    custom = stage->GetRootLayer()->GetCustomLayerData();
    CHECK(custom.GetValueAtPath("usdcc:validationProfile") && custom.GetValueAtPath("studio"), "nothing else is lost");

    for (const char* wrong : {"/World/Cam", "/Nothing", "not a path", "Relative", "/World.prop", "/Render/Viewports/Main/Base"}) {
        stage->GetRootLayer()->SetFieldDictValueByKey(SdfPath::AbsoluteRootPath(), SdfFieldKeys->CustomLayerData,
                                                      TfToken("usdcc:viewportPrimPath"), VtValue(std::string(wrong)));
        CHECK(stageViewportSetup(stage).IsEmpty(), "%s is no setup", wrong);
    }
    stage->GetRootLayer()->SetFieldDictValueByKey(SdfPath::AbsoluteRootPath(), SdfFieldKeys->CustomLayerData,
                                                  TfToken("usdcc:viewportPrimPath"), VtValue(3));
    CHECK(stageViewportSetup(stage).IsEmpty(), "nor is a number");
    CHECK(setStageViewportSetup(stage, SdfPath(), &error) &&
              !stage->GetRootLayer()->GetCustomLayerData().GetValueAtPath("usdcc:viewportPrimPath"),
          "taken away");

    // The session layer as the edit target: nothing reaches the file.
    const std::string before = text(stage->GetRootLayer());
    stage->SetEditTarget(stage->GetSessionLayer());
    CHECK(setStageViewportSetup(stage, kMain, &error) && stageViewportSetup(stage) == kMain, "in the session layer");
    CHECK(text(stage->GetRootLayer()) == before, "and not in the file");
}

USDCC_TEST(viewport_setup_deleted) {
    Installed installed;
    std::string error;
    const UsdStageRefPtr stage = sceneStage();
    const SdfPath other("/Render/Viewports/Other");
    const SdfLayerRefPtr below = SdfLayer::CreateAnonymous("below.usda");
    stage->GetRootLayer()->SetSubLayerPaths({below->GetIdentifier()});
    stage->SetEditTarget(below);
    write(stage, kMain, fullSetup());
    stage->SetEditTarget(stage->GetRootLayer());
    write(stage, kMain, fullSetup());
    write(stage, other, fullSetup());
    setStageViewportSetup(stage, kMain, nullptr);
    CHECK(viewportSetupLayers(stage, kMain, &error).size() == 2, "two layers have it");

    below->SetPermissionToEdit(false);
    CHECK(!removeViewportSetup(stage, kMain, &error) && !error.empty() && stageViewportSetup(stage) == kMain &&
              stage->GetRootLayer()->GetPrimAtPath(kMain),
          "one can't be edited, so none is: %s", error.c_str());
    below->SetPermissionToEdit(true);
    CHECK(removeViewportSetup(stage, kMain, &error) && !stage->GetPrimAtPath(kMain), "gone from both");
    CHECK(stageViewportSetup(stage).IsEmpty() && text(stage->GetRootLayer()).find("viewportPrimPath") == std::string::npos,
          "and the stage no longer names it");
    CHECK(viewportSetups(stage) == std::vector<SdfPath>{other}, "the other one stays");
    CHECK(!removeViewportSetup(stage, kMain, &error) && !removeViewportSetup(stage, SdfPath("/World/Cam"), &error), "nothing to remove");

    // One in a referenced file isn't this stage's to remove.
    const UsdStageRefPtr shot = UsdStage::CreateInMemory();
    shot->OverridePrim(SdfPath("/Render")).GetReferences().AddReference(stage->GetRootLayer()->GetIdentifier(), SdfPath("/Render"));
    error.clear();
    CHECK(shot->GetPrimAtPath(other) && !removeViewportSetup(shot, other, &error) && !error.empty(), "referenced: %s", error.c_str());
}

USDCC_TEST(viewport_setup_refused) {
    Installed installed;
    const UsdStageRefPtr stage = sceneStage();
    std::string error;
    ViewportSetup setup = fullSetup();
    const auto refused = [&](const SdfPath& path, const char* why) {
        const std::string before = text(stage->GetRootLayer());
        error.clear();
        CHECK(!writeViewportSetup(stage, path, setup, &error) && !error.empty(), "%s", why);
        CHECK(text(stage->GetRootLayer()) == before, "%s: and nothing changed", why);
    };
    refused(SdfPath("/World/Cam"), "a prim of another type");
    refused(SdfPath("/World.attr"), "no prim's path");
    refused(SdfPath(), "no path");
    setup.renderers.clear();
    refused(kMain, "no renderer");
    setup = fullSetup();
    write(stage, kMain, setup);
    stage->GetPrimAtPath(kMain).GetAttribute(TfToken(viewportattr::version)).Set(kViewportSetupVersion + 1);
    refused(kMain, "a later version");
    error.clear();
    CHECK(!readViewportSetup(stage, kMain, &error) && !error.empty(), "which isn't read either: %s", error.c_str());
    CHECK(viewportSetups(stage).size() == 1, "but is there");
    CHECK(!readViewportSetup(stage, SdfPath("/World/Cam"), &error) && !readViewportSetup(stage, SdfPath("/No"), &error) &&
              !readViewportSetup(stage, SdfPath(), &error) && !readViewportSetup(nullptr, kMain, &error),
          "nor is anything that is no setup");
    stage->GetPrimAtPath(kMain).GetAttribute(TfToken(viewportattr::version)).Set(kViewportSetupVersion);
    stage->GetRootLayer()->SetPermissionToEdit(false);
    refused(kMain, "a layer that can't be edited");
    CHECK(!setStageViewportSetup(stage, kMain, &error), "nor can it name one");
    stage->GetRootLayer()->SetPermissionToEdit(true);
    // Editing inside a referenced asset, where /Render would be the asset's.
    const SdfLayerRefPtr asset = SdfLayer::CreateAnonymous("asset.usda");
    SdfCreatePrimInLayer(asset, SdfPath("/Asset"));
    const UsdPrim user = stage->DefinePrim(SdfPath("/World/Asset"));
    user.GetReferences().AddReference(asset->GetIdentifier(), SdfPath("/Asset"));
    const auto nodes = user.GetPrimIndex().GetRootNode().GetChildrenRange();
    CHECK(nodes.first != nodes.second, "referenced");
    if (nodes.first == nodes.second) return;
    stage->SetEditTarget(UsdEditTarget(asset, *nodes.first));
    CHECK(stage->GetEditTarget().GetLayer() == asset, "the edit target is the asset's layer");
    refused(kMain, "a layer of an asset");
}

// Editing inside a variant: the setup isn't the variant's.
USDCC_TEST(viewport_setup_outside_variant) {
    Installed installed;
    const UsdStageRefPtr stage = sceneStage();
    UsdVariantSet look = stage->DefinePrim(SdfPath("/Render"), TfToken("Scope")).GetVariantSets().AddVariantSet("look");
    look.AddVariant("a");
    look.AddVariant("b");
    look.SetVariantSelection("a");
    {
        const UsdEditContext context(look.GetVariantEditContext());
        CHECK(write(stage, kMain, fullSetup()), "written");
        CHECK(stage->GetEditTarget().GetMapFunction().IsIdentity() == false, "the edit target is as it was");
    }
    look.SetVariantSelection("b");
    CHECK(read(stage, kMain) == fullSetup(), "there in the other variant too");
}

// §7: final renders and the viewport's opening camera don't take a viewport's settings.
USDCC_TEST(viewport_setup_not_for_final_renders) {
    Installed installed;
    UsdStageRefPtr stage = sceneStage();
    write(stage, kMain, fullSetup());
    CHECK(renderSettingsPrims(stage).empty() && defaultRenderSettings(stage).IsEmpty(), "no settings for a final render");
    CHECK(usdcc::usd::renderSettingsCamera(stage).IsEmpty() && !usdcc::usd::renderSettingsResolution(stage),
          "nor a camera or a resolution of them");
    std::string named;
    stage->GetMetadata(UsdRenderTokens->renderSettingsPrimPath, &named);
    CHECK(named.empty(), "and the stage names none: %s", named.c_str());

    const SdfPath made = createRenderSettings(stage);
    CHECK(made == SdfPath("/Render/Settings") && defaultRenderSettings(stage) == made, "a new one is the default: %s", made.GetText());
    CHECK(renderSettingsPrims(stage) == std::vector<SdfPath>{made}, "and the only one");

    // Naming a viewport's works.
    stage->SetMetadata(UsdRenderTokens->renderSettingsPrimPath, kBase.GetString());
    CHECK(defaultRenderSettings(stage) == kBase && renderSettingsPrims(stage).size() == 2, "unless the stage names it");
    CHECK(usdcc::usd::renderSettingsCamera(stage) == SdfPath("/World/Cam"), "with its camera");
    const ResolvedSpec spec = resolveRenderSpec(stage, kBase, installed.renderer.get());
    CHECK(spec.options.renderer == "test.paths" && spec.resolution == GfVec2i(1280, 720) && spec.namespaced.count("paths:samples") == 1,
          "and it renders with what the viewport had");

    // Final settings the stage doesn't name, as another program has them: named when a setup
    // is saved, for programs that take the first they find.
    stage = sceneStage();
    const SdfPath final("/Final");
    UsdRenderSettings::Define(stage, final);
    write(stage, kMain, fullSetup());
    stage->GetMetadata(UsdRenderTokens->renderSettingsPrimPath, &named);
    CHECK(named == final.GetString(), "the one usdcc uses: %s", named.c_str());
    // A name that is there stays, even if it names nothing at the time.
    stage->SetMetadata(UsdRenderTokens->renderSettingsPrimPath, std::string("/Unloaded/Settings"));
    write(stage, kMain, fullSetup());
    stage->GetMetadata(UsdRenderTokens->renderSettingsPrimPath, &named);
    CHECK(named == "/Unloaded/Settings", "not replaced: %s", named.c_str());
}

USDCC_TEST(viewport_setup_free_text) {
    Installed installed;
    ViewportSetupRenderer renderer = fullSetup().renderers[0];
    CHECK(freeTextSettings(renderer) == std::vector<TfToken>{TfToken("log:file")}, "a file name, and not the choice");
    renderer.settings[TfToken("mode")] = VtValue(std::string("/tmp/evil"));
    CHECK(freeTextSettings(renderer).size() == 2, "a choice that isn't one is text");
    renderer.renderer = "test.none";
    CHECK(freeTextSettings(renderer).empty(), "nothing known of another renderer");
}
