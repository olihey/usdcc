// The Material Editor's edits (docs/done/MATERIAL_EDITOR.md §4): each is one undo step, and what a
// renderer reads comes out the same after a group and an ungroup.
#include "test_harness.h"

#include "usdcc/usd/mdl_catalog.h"
#include "usdcc/usd/shade_actions.h"
#include "usdcc/usd/shade_graph.h"
#include "usdcc/usd/shader_node_catalog.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdr/registry.h>
#include <pxr/usd/sdr/shaderNode.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/connectableAPI.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usd/usdShade/tokens.h>
#include <pxr/usd/usdShade/utils.h>
#include <pxr/usd/usdUI/backdrop.h>
#include <pxr/usd/usdUI/nodeGraphNodeAPI.h>

#include <QFile>
#include <QTemporaryDir>
#include <QUndoStack>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <sstream>

PXR_NAMESPACE_USING_DIRECTIVE

using namespace usdcc::usd;
namespace actions = usdcc::usd::shade_actions;

namespace {
constexpr auto kNetwork = R"(#usda 1.0
def Material "M"
{
    float inputs:tiling = 2
    token outputs:surface.connect = </M/S.outputs:surface>

    def Shader "S"
    {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor.connect = </M/T.outputs:rgb>
        float inputs:roughness = 0.6
        token outputs:surface
    }
    def Shader "T"
    {
        uniform token info:id = "UsdUVTexture"
        float2 inputs:st.connect = </M/R.outputs:result>
        float inputs:fallback.connect = </M.inputs:tiling>
        float3 outputs:rgb
    }
    def Shader "R"
    {
        uniform token info:id = "UsdPrimvarReader_float2"
        string inputs:varname = "st"
        float2 outputs:result
    }
}
)";

struct Fixture {
    QTemporaryDir temp;
    StageRefPtr stage;
    StageManager stages;
    UndoManager undo;
    QUndoStack* history = nullptr;
    int steps = 0;

    explicit Fixture(const char* text = kNetwork) {
        const QString path = temp.filePath("net.usda");
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly), "test network opens for writing");
        file.write(text);
        file.close();
        stage = stages.openStage(path.toStdString());
        history = undo.stack(stage);
    }
    UsdStageRefPtr usd() const { return stage->usdStage(); }
    UsdPrim prim(const char* path) const { return usd()->GetPrimAtPath(SdfPath(path)); }
    bool oneMoreStep() {
        const bool one = history->index() == steps + 1;
        steps = history->index();
        return one;
    }
    SdfPath source(const char* attribute) const {
        SdfPathVector sources;
        const UsdAttribute attr = usd()->GetAttributeAtPath(SdfPath(attribute));
        if (attr) attr.GetConnections(&sources);
        return sources.empty() ? SdfPath() : sources.front();
    }
};

// What a renderer reads from a terminal: every shader it reaches through any NodeGraphs, with
// each input's value or what produces it. Names of what's between don't count.
void describeShader(const UsdPrim& shader, std::set<SdfPath>& seen, std::ostringstream& out);

void describeInput(const UsdAttribute& attr, std::set<SdfPath>& seen, std::ostringstream& out) {
    const auto producers = UsdShadeUtils::GetValueProducingAttributes(UsdShadeInput(attr));
    for (const auto& producer : producers) {
        if (UsdShadeOutput::IsOutput(producer)) {
            out << "<" << producer.GetPrim().GetName() << "." << producer.GetName() << ">";
            describeShader(producer.GetPrim(), seen, out);
        } else {
            VtValue value;
            if (producer.Get(&value)) out << "=" << value;
        }
    }
}

void describeShader(const UsdPrim& shader, std::set<SdfPath>& seen, std::ostringstream& out) {
    if (!seen.insert(shader.GetPath()).second) return;
    TfToken id;
    UsdShadeShader(shader).GetShaderId(&id);
    out << shader.GetName() << "(" << id << "){";
    std::vector<UsdShadeInput> inputs = UsdShadeConnectableAPI(shader).GetInputs();
    std::sort(inputs.begin(), inputs.end(), [](const UsdShadeInput& a, const UsdShadeInput& b) { return a.GetFullName() < b.GetFullName(); });
    for (const UsdShadeInput& input : inputs) {
        out << input.GetBaseName() << ":";
        describeInput(input.GetAttr(), seen, out);
        out << ";";
    }
    out << "}";
}

std::string network(const UsdPrim& material) {
    std::ostringstream out;
    std::set<SdfPath> seen;
    const auto producers = UsdShadeUtils::GetValueProducingAttributes(UsdShadeOutput(material.GetAttribute(TfToken("outputs:surface"))));
    for (const auto& producer : producers) describeShader(producer.GetPrim(), seen, out);
    return out.str();
}
}  // namespace

USDCC_TEST(shade_actions_create_authors_only_its_id_and_position) {
    Fixture f;
    const SdfPath path = actions::createShader(f.undo, f.stage, SdfPath("/M"), "UsdUVTexture", GfVec2f(1, 2));
    CHECK(f.oneMoreStep(), "one undo step");
    const UsdPrim prim = f.usd()->GetPrimAtPath(path);
    CHECK(prim && prim.IsA<UsdShadeShader>(), "a Shader");
    TfToken id;
    UsdShadeShader(prim).GetShaderId(&id);
    CHECK(id == "UsdUVTexture", "with its id");
    GfVec2f pos{};
    CHECK(UsdUINodeGraphNodeAPI(prim).GetPosAttr().Get(&pos) && pos == GfVec2f(1, 2), "and where it goes");
    CHECK(UsdShadeConnectableAPI(prim).GetInputs().empty() && UsdShadeConnectableAPI(prim).GetOutputs().empty(), "and no inputs or outputs");
    const SdfPath second = actions::createShader(f.undo, f.stage, SdfPath("/M"), "UsdUVTexture", GfVec2f(1, 2));
    CHECK(second != path && f.usd()->GetPrimAtPath(second), "a second has its own name: %s", second.GetText());
    f.history->undo();
    f.history->undo();
    CHECK(!f.usd()->GetPrimAtPath(path), "undo takes it away");
}

// An MDL node names its module and definition, and has no info:id
// (docs/done/MATERIAL_EDITOR.md §3.5).
USDCC_TEST(shade_actions_create_mdl_authors_its_source_asset) {
    MdlCatalog& mdl = MdlCatalog::instance();
    mdl.setSearchPaths({std::string(USDCC_TEST_DATA_DIR) + "/mdl"});
    mdl.registerAll();
    Fixture f;
    const SdfPath path = actions::createShader(f.undo, f.stage, SdfPath("/M"), "mdl:library::usdcc_test_shared::usdcc_shared_material",
                                               GfVec2f(0, 0));
    CHECK(f.oneMoreStep(), "one undo step");
    const UsdShadeShader shader(f.usd()->GetPrimAtPath(path));
    CHECK(shader && path.GetName() == "usdcc_shared_material", "a Shader named after the definition: %s", path.GetText());
    TfToken id;
    CHECK(!shader.GetShaderId(&id) || id.IsEmpty(), "with no info:id");
    SdfAssetPath asset;
    CHECK(shader.GetSourceAsset(&asset, TfToken("mdl")) && asset.GetAssetPath() == "library/usdcc_test_shared.mdl",
          "its module as a search path finds it: %s", asset.GetAssetPath().c_str());
    TfToken sub;
    CHECK(shader.GetSourceAssetSubIdentifier(&sub, TfToken("mdl")) && sub == "usdcc_shared_material", "and its definition");
    const UsdShadeOutput out = shader.GetOutput(TfToken("out"));
    CHECK(out && out.GetTypeName() == SdfValueTypeNames->Token, "and its token outputs:out");
    const SdrShaderNodeConstPtr definition = ShaderNodeCatalog::definitionOf(shader);
    CHECK(definition && definition->GetIdentifier() == "mdl:library::usdcc_test_shared::usdcc_shared_material", "which finds it again");

    const SdfPath overload = actions::createShader(f.undo, f.stage, SdfPath("/M"), "mdl:usdcc_test_base::scale(float3,float)", GfVec2f(1, 0));
    CHECK(overload.GetName() == "scale", "an overload's name is its function's: %s", overload.GetText());
    TfToken overloadSub;
    UsdShadeShader(f.usd()->GetPrimAtPath(overload)).GetSourceAssetSubIdentifier(&overloadSub, TfToken("mdl"));
    CHECK(overloadSub == "scale(float3,float)", "and its subIdentifier its signature");
    const UsdShadeOutput float3Out = UsdShadeShader(f.usd()->GetPrimAtPath(overload)).GetOutput(TfToken("out"));
    CHECK(float3Out && float3Out.GetTypeName() == SdfValueTypeNames->Float3, "a function's output has its type");
    f.history->undo();
    f.history->undo();
    CHECK(!f.usd()->GetPrimAtPath(path), "undo takes it away");
}

// "Add Surface" for MDL: a material whose outputs:out feeds all three of the Material's
// mdl terminals, in one undo step, as Omniverse's files are (docs/done/MATERIAL_EDITOR.md §3.5).
USDCC_TEST(shade_actions_add_mdl_surface) {
    MdlCatalog& mdl = MdlCatalog::instance();
    mdl.setSearchPaths({std::string(USDCC_TEST_DATA_DIR) + "/mdl"});
    mdl.registerAll();
    const RendererProfile* profile = ShaderNodeCatalog::instance().profile("mdl");
    CHECK(profile, "MDL has a profile");
    if (!profile) return;
    // No OmniPBR among the test modules: the first MDL material there is.
    const std::string identifier = defaultSurfaceIdentifier(*profile);
    const SdrShaderNodeConstPtr node = SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken(identifier));
    CHECK(node && node->GetSourceType() == "mdl" && shaderContextOf(*node) == "surface", "an MDL material: %s", identifier.c_str());

    Fixture f;
    UsdShadeMaterial::Define(f.usd(), SdfPath("/Mat"));
    f.steps = f.history->index();
    const SdfPath path = actions::addSurface(f.undo, f.stage, SdfPath("/Mat"), *profile, identifier, GfVec2f(-2, 0));
    CHECK(!path.IsEmpty() && f.oneMoreStep(), "one undo step");
    const UsdShadeMaterial material(f.usd()->GetPrimAtPath(SdfPath("/Mat")));
    for (const char* terminal : {"mdl:surface", "mdl:displacement", "mdl:volume"}) {
        const UsdShadeOutput output = material.GetOutput(TfToken(terminal));
        SdfPathVector sources;
        if (output) output.GetAttr().GetConnections(&sources);
        CHECK(sources.size() == 1 && sources[0] == path.AppendProperty(TfToken("outputs:out")), "%s from its outputs:out", terminal);
    }
    CHECK(material.GetSurfaceOutput(TfToken("mdl")), "which UsdShade finds as MDL's surface");
    f.history->undo();
    CHECK(!f.usd()->GetPrimAtPath(path) && !material.GetOutput(TfToken("mdl:surface")), "undo takes all of it away");
}

// Any other renderer's surface has one output too, but it's only a surface: Cycles'
// principled_bsdf feeds outputs:cycles:surface, not displacement or volume.
USDCC_TEST(shade_actions_add_cycles_surface_only_to_surface) {
    registerShaderDefinitions(std::string(USDCC_TEST_DATA_DIR) + "/cycles/cycles_shaders.usda", "cycles");
    const RendererProfile profile = cyclesRendererProfile();
    Fixture f;
    UsdShadeMaterial::Define(f.usd(), SdfPath("/Mat"));
    const SdfPath path = actions::addSurface(f.undo, f.stage, SdfPath("/Mat"), profile, defaultSurfaceIdentifier(profile), GfVec2f(0, 0));
    CHECK(!path.IsEmpty(), "a principled_bsdf: %s", defaultSurfaceIdentifier(profile).c_str());
    const UsdShadeMaterial material(f.usd()->GetPrimAtPath(SdfPath("/Mat")));
    const UsdShadeOutput surface = material.GetOutput(TfToken("cycles:surface"));
    CHECK(surface && surface.HasConnectedSource(), "connected to the surface");
    CHECK(!material.GetOutput(TfToken("cycles:displacement")) && !material.GetOutput(TfToken("cycles:volume")),
          "and not to displacement or volume");
}

// "./x.mdl" is the layer's, even where a search folder has an x.mdl; and a module outside
// the search folders keeps its own identifiers, and a new node names its file, not the
// search folder's module of the same name (docs/done/MATERIAL_EDITOR.md §3.5).
USDCC_TEST(shade_actions_mdl_beside_the_layer) {
    MdlCatalog& mdl = MdlCatalog::instance();
    mdl.setSearchPaths({std::string(USDCC_TEST_DATA_DIR) + "/mdl"});
    Fixture f;  // net.usda in a folder of its own
    {
        QFile out(f.temp.filePath(QStringLiteral("usdcc_test_base.mdl")));
        CHECK(out.open(QIODevice::WriteOnly), "the module beside the layer is written");
        out.write("mdl 1.6;\nexport material local_only(float x = 1.0) = material();\n");
    }
    const auto mdlShader = [&f](const char* path, const char* asset, const char* sub) {
        UsdShadeShader shader = UsdShadeShader::Define(f.usd(), SdfPath(path));
        shader.SetSourceAsset(SdfAssetPath(asset), TfToken("mdl"));
        shader.SetSourceAssetSubIdentifier(TfToken(sub), TfToken("mdl"));
        return shader;
    };
    const SdrShaderNodeConstPtr local = ShaderNodeCatalog::definitionOf(mdlShader("/Local", "./usdcc_test_base.mdl", "local_only"));
    CHECK(local && TfStringStartsWith(local->GetIdentifier().GetString(), "mdl:usdcc_test_base@"),
          "./ is the layer's module, with an identifier of its own: %s", local ? local->GetIdentifier().GetText() : "none");
    CHECK(!ShaderNodeCatalog::definitionOf(mdlShader("/LocalSurface", "./usdcc_test_base.mdl", "usdcc_surface")),
          "which hasn't the search folder's definitions");
    const SdrShaderNodeConstPtr library = ShaderNodeCatalog::definitionOf(mdlShader("/Library", "usdcc_test_base.mdl", "usdcc_surface"));
    CHECK(library && library->GetIdentifier() == "mdl:usdcc_test_base::usdcc_surface", "a bare name is the search folder's");
    if (!local) return;

    const SdfPath created = actions::createShader(f.undo, f.stage, SdfPath("/M"), local->GetIdentifier().GetString(), GfVec2f(0, 0));
    SdfAssetPath asset;
    UsdShadeShader(f.usd()->GetPrimAtPath(created)).GetSourceAsset(&asset, TfToken("mdl"));
    CHECK(asset.GetAssetPath() == "./usdcc_test_base.mdl", "a new node names its file beside the layer: %s", asset.GetAssetPath().c_str());

    // And a texture default it authors is found from the layer.
    const SdfPath surface = actions::createShader(f.undo, f.stage, SdfPath("/M"), "mdl:usdcc_test_base::usdcc_surface", GfVec2f(1, 0));
    CHECK(actions::authorInput(f.undo, f.stage, surface, TfToken("inputs:normal_texture")), "a texture input is authored");
    SdfAssetPath texture;
    f.usd()->GetPrimAtPath(surface).GetAttribute(TfToken("inputs:normal_texture")).Get(&texture);
    CHECK(TfStringEndsWith(texture.GetAssetPath(), "/mdl/normal.png") && texture.GetAssetPath() != "./normal.png",
          "as a path from this layer to the module's folder: %s", texture.GetAssetPath().c_str());
}

USDCC_TEST(shade_actions_connect_creates_what_it_needs) {
    Fixture f;
    const SdfPath shader = actions::createShader(f.undo, f.stage, SdfPath("/M"), "UsdPreviewSurface", GfVec2f(0, 0));
    f.steps = f.history->index();
    const bool done = actions::connect(f.undo, f.stage, {shader, TfToken("inputs:diffuseColor"), "color3f"}, {SdfPath("/M/T"), TfToken("outputs:rgb"), "float3"});
    CHECK(done && f.oneMoreStep(), "one undo step");
    const UsdAttribute input = f.usd()->GetPrimAtPath(shader).GetAttribute(TfToken("inputs:diffuseColor"));
    CHECK(input && input.GetTypeName() == SdfValueTypeNames->Color3f, "the input is created with its type");
    SdfPathVector sources;
    input.GetConnections(&sources);
    CHECK(sources.size() == 1 && sources[0] == SdfPath("/M/T.outputs:rgb"), "and connected");

    // Replacing, not adding.
    actions::connect(f.undo, f.stage, {shader, TfToken("inputs:diffuseColor"), "color3f"}, {SdfPath("/M/S"), TfToken("outputs:surface"), "token"});
    input.GetConnections(&sources);
    CHECK(sources.size() == 1, "a new source replaces the old");
    f.history->undo();
    f.history->undo();
    CHECK(!f.usd()->GetPrimAtPath(shader).GetAttribute(TfToken("inputs:diffuseColor")), "undoing takes the input away too");
}

USDCC_TEST(shade_actions_author_input_uses_the_default) {
    Fixture f;
    const SdfPath path("/M/S");
    CHECK(actions::authorInput(f.undo, f.stage, path, TfToken("inputs:metallic")) && f.oneMoreStep(), "one undo step");
    float value = -1;
    CHECK(f.prim("/M/S").GetAttribute(TfToken("inputs:metallic")).Get(&value) && value == 0.0f, "with the definition's default: %g", value);
    CHECK(!actions::authorInput(f.undo, f.stage, path, TfToken("inputs:metallic")), "not twice");
    CHECK(!actions::authorInput(f.undo, f.stage, path, TfToken("inputs:notAnInput")), "and not what isn't defined");

    const auto offered = unauthoredInputs(f.prim("/M/S"));
    const auto has = [&offered](const char* name) {
        return std::any_of(offered.begin(), offered.end(), [name](const ShadeGraphPort& port) { return port.attribute == name; });
    };
    CHECK(has("inputs:opacity"), "what's left is offered");
    CHECK(!has("inputs:metallic") && !has("inputs:roughness"), "what's authored isn't");
    CHECK(unauthoredInputs(f.prim("/M")).empty(), "a Material has none");
    CHECK(!defaultValueText(f.prim("/M/S"), TfToken("inputs:opacity")).empty(), "and it says its default");
}

USDCC_TEST(shade_actions_delete_removes_connections_to_it) {
    Fixture f;
    CHECK(actions::deleteNodes(f.undo, f.stage, {SdfPath("/M/T")}) && f.oneMoreStep(), "one undo step");
    CHECK(!f.prim("/M/T"), "the prim goes");
    CHECK(f.source("/M/S.inputs:diffuseColor").IsEmpty(), "and the connection to it");
    CHECK(f.source("/M.outputs:surface") == SdfPath("/M/S.outputs:surface"), "and no other");
    f.history->undo();
    CHECK(f.prim("/M/T") && f.source("/M/S.inputs:diffuseColor") == SdfPath("/M/T.outputs:rgb"), "undoing brings both back");
}

USDCC_TEST(shade_actions_duplicate_keeps_connections_right) {
    Fixture f;
    UsdUINodeGraphNodeAPI::Apply(f.prim("/M/T")).CreatePosAttr().Set(GfVec2f(1, 1));
    f.steps = f.history->index();
    const std::vector<SdfPath> copies = actions::duplicate(f.undo, f.stage, {SdfPath("/M/T"), SdfPath("/M/R")}, GfVec2f(0.5f, 0.5f));
    CHECK(copies.size() == 2 && f.oneMoreStep(), "two copies, one undo step");
    if (copies.size() != 2) return;
    const SdfPath texture = copies[0].GetName() == "T1" ? copies[0] : copies[1];
    const SdfPath reader = copies[0].GetName() == "T1" ? copies[1] : copies[0];
    CHECK(texture == SdfPath("/M/T1") && reader == SdfPath("/M/R1"), "with their own names");
    SdfPathVector sources;
    f.usd()->GetPrimAtPath(texture).GetAttribute(TfToken("inputs:st")).GetConnections(&sources);
    CHECK(sources.size() == 1 && sources[0] == reader.AppendProperty(TfToken("outputs:result")), "connected to each other: %s", sources.empty() ? "" : sources[0].GetText());
    f.usd()->GetPrimAtPath(texture).GetAttribute(TfToken("inputs:fallback")).GetConnections(&sources);
    CHECK(sources.size() == 1 && sources[0] == SdfPath("/M.inputs:tiling"), "and what's outside stays");
    TfToken id;
    UsdShadeShader(f.usd()->GetPrimAtPath(texture)).GetShaderId(&id);
    CHECK(id == "UsdUVTexture", "it's the same kind");
    GfVec2f pos{};
    UsdUINodeGraphNodeAPI(f.usd()->GetPrimAtPath(texture)).GetPosAttr().Get(&pos);
    CHECK(pos == GfVec2f(1.5f, 1.5f), "moved beside it");
    CHECK(f.source("/M/T.inputs:st") == SdfPath("/M/R.outputs:result"), "and the original's as it was");
}

USDCC_TEST(shade_actions_copy_and_paste) {
    Fixture f;
    const std::string text = actions::copyToText(f.stage, {SdfPath("/M/T"), SdfPath("/M/R")});
    CHECK(text.find("UsdUVTexture") != std::string::npos, "the text has them");

    // Into another Material of a new stage: what isn't there is dropped.
    Fixture other(R"(#usda 1.0
def Material "Other"
{
}
)");
    const std::vector<SdfPath> pasted = actions::pasteFromText(other.undo, other.stage, SdfPath("/Other"), text, GfVec2f(0, 0));
    CHECK(pasted.size() == 2 && other.oneMoreStep(), "two nodes, one undo step");
    CHECK(other.prim("/Other/T") && other.prim("/Other/R"), "under the new parent");
    CHECK(other.source("/Other/T.inputs:st") == SdfPath("/Other/R.outputs:result"), "connected to each other");
    CHECK(other.source("/Other/T.inputs:fallback").IsEmpty(), "and not to what isn't there");
    CHECK(actions::pasteFromText(other.undo, other.stage, SdfPath("/Other"), "#usda 1.0\n", GfVec2f(0, 0)).empty(), "text from elsewhere is ignored");
    CHECK(actions::pasteFromText(other.undo, other.stage, SdfPath("/Other"), "not usd", GfVec2f(0, 0)).empty(), "as is what isn't USD");
}

USDCC_TEST(shade_actions_terminals) {
    Fixture f;
    CHECK(actions::addTerminal(f.undo, f.stage, SdfPath("/M"), "mtlx:surface") && f.oneMoreStep(), "one undo step");
    const UsdAttribute terminal = f.prim("/M").GetAttribute(TfToken("outputs:mtlx:surface"));
    CHECK(terminal && terminal.GetTypeName() == SdfValueTypeNames->Token, "a token output");
    CHECK(!actions::addTerminal(f.undo, f.stage, SdfPath("/M"), "mtlx:surface"), "not twice");
    CHECK(actions::removeTerminal(f.undo, f.stage, SdfPath("/M"), TfToken("outputs:mtlx:surface")) && f.oneMoreStep(), "removing is one too");
    CHECK(!f.prim("/M").GetAttribute(TfToken("outputs:mtlx:surface")), "and it goes");
}

USDCC_TEST(shade_actions_add_input) {
    Fixture f;
    actions::InputSpec spec;
    spec.name = "gloss";
    spec.typeName = "float";
    spec.value = VtValue(0.5f);
    spec.connectability = UsdShadeTokens->interfaceOnly;
    spec.displayName = "Glossiness";
    spec.displayGroup = "Surface";
    spec.documentation = "How shiny";
    CHECK(actions::addInput(f.undo, f.stage, SdfPath("/M"), spec) && f.oneMoreStep(), "one undo step");
    const UsdShadeInput input(f.prim("/M").GetAttribute(TfToken("inputs:gloss")));
    CHECK(input && input.GetTypeName() == SdfValueTypeNames->Float, "a float input");
    float value = -1;
    CHECK(input.Get(&value) && value == 0.5f, "with its value: %g", value);
    CHECK(input.GetConnectability() == UsdShadeTokens->interfaceOnly, "its connectability");
    CHECK(input.GetAttr().GetDisplayName() == "Glossiness" && input.GetDisplayGroup() == "Surface" && input.GetDocumentation() == "How shiny",
          "and its display name, group and documentation");
    CHECK(!actions::addInput(f.undo, f.stage, SdfPath("/M"), spec), "not twice");
    CHECK(!actions::inputNameProblem(f.prim("/M"), "gloss").empty(), "and the dialog is told why");

    actions::InputSpec plain;
    plain.typeName = "float";
    for (const char* bad : {"", "1st", "a b", "a::b"}) {
        plain.name = bad;
        CHECK(!actions::addInput(f.undo, f.stage, SdfPath("/M"), plain), "not a name: '%s'", bad);
    }
    plain.name = "ns:weights";
    plain.typeName = "float[]";
    CHECK(actions::addInput(f.undo, f.stage, SdfPath("/M"), plain) && f.oneMoreStep(), "a namespaced array, with no value");
    const UsdAttribute weights = f.prim("/M").GetAttribute(TfToken("inputs:ns:weights"));
    CHECK(weights && weights.GetTypeName() == SdfValueTypeNames->FloatArray && !weights.HasAuthoredValue(), "is created with no value");
    CHECK(UsdShadeInput(weights).GetConnectability() == UsdShadeTokens->full, "and connectable as usual");

    actions::InputSpec mode;
    mode.name = "mode";
    mode.typeName = "token";
    mode.value = VtValue(TfToken("b"));
    mode.allowedTokens = {TfToken("a"), TfToken("b")};
    CHECK(actions::addInput(f.undo, f.stage, SdfPath("/M/S"), mode), "a shader takes one its definition hasn't");
    VtTokenArray allowed;
    CHECK(f.prim("/M/S").GetAttribute(TfToken("inputs:mode")).GetMetadata(SdfFieldKeys->AllowedTokens, &allowed) && allowed.size() == 2,
          "with its allowed tokens");
    CHECK(!actions::inputNameProblem(f.prim("/M/S"), "metallic").empty(), "but not one its definition has");
    CHECK(!actions::addInput(f.undo, f.stage, SdfPath("/M/R"), {"x", "not a type"}), "nor of no type");
    CHECK(!actions::canAddInput(f.usd()->GetPseudoRoot()), "and only shading prims take them");

    f.history->undo();
    f.history->undo();
    f.history->undo();
    CHECK(!f.prim("/M").GetAttribute(TfToken("inputs:gloss")) && !f.prim("/M").GetAttribute(TfToken("inputs:ns:weights")), "undo takes them away");
}

USDCC_TEST(shade_graph_offers_terminals) {
    Fixture f;
    const auto hasIn = [](const ShadeGraph& graph, const char* caption, const char* attribute) {
        for (const ShadeGraphNode& node : graph.nodes) {
            if (node.caption != caption) continue;
            for (const ShadeGraphPort& port : node.in) {
                if (port.attribute == attribute) return true;
            }
        }
        return false;
    };
    const ShadeGraph graph = readShadeGraph(f.prim("/M"));
    CHECK(hasIn(graph, "M", "outputs:surface"), "what's authored");
    CHECK(hasIn(graph, "M", "outputs:displacement"), "and what preview shaders can use, though not authored");
    CHECK(!hasIn(graph, "M", "outputs:mtlx:surface"), "but not what they can't");

    Fixture empty("#usda 1.0\ndef Material \"E\"\n{\n}\n");
    CHECK(hasIn(readShadeGraph(empty.prim("/E")), "E", "outputs:surface"), "an empty Material has somewhere to connect to");
}

USDCC_TEST(shade_actions_group_and_ungroup_keep_the_network) {
    Fixture f;
    const UsdPrim material = f.prim("/M");
    const std::string before = network(material);
    CHECK(before.find("UsdUVTexture") != std::string::npos && before.find("UsdPrimvarReader_float2") != std::string::npos, "it reaches them all: %s", before.c_str());

    const SdfPath graph = actions::group(f.undo, f.stage, {SdfPath("/M/T"), SdfPath("/M/R")});
    CHECK(!graph.IsEmpty() && f.oneMoreStep(), "one undo step");
    CHECK(f.prim("/M/NodeGraph") && f.prim("/M/NodeGraph/T") && f.prim("/M/NodeGraph/R"), "they're inside it");
    CHECK(!f.prim("/M/T") && !f.prim("/M/R"), "and not beside it");
    CHECK(f.source("/M/S.inputs:diffuseColor") == SdfPath("/M/NodeGraph.outputs:rgb"), "the reader goes through an output: %s", f.source("/M/S.inputs:diffuseColor").GetText());
    CHECK(f.source("/M/NodeGraph.outputs:rgb") == SdfPath("/M/NodeGraph/T.outputs:rgb"), "to what's inside");
    CHECK(f.source("/M/NodeGraph/T.inputs:st") == SdfPath("/M/NodeGraph/R.outputs:result"), "what's between them stays between them");
    CHECK(f.source("/M/NodeGraph/T.inputs:fallback") == SdfPath("/M/NodeGraph.inputs:fallback"), "from outside comes through an input");
    CHECK(f.source("/M/NodeGraph.inputs:fallback") == SdfPath("/M.inputs:tiling"), "from where it did");
    CHECK(network(material) == before, "a renderer reads the same:\n%s\n%s", before.c_str(), network(material).c_str());

    const std::vector<SdfPath> back = actions::ungroup(f.undo, f.stage, graph);
    CHECK(back.size() == 2 && f.oneMoreStep(), "two out, one undo step");
    CHECK(f.prim("/M/T") && f.prim("/M/R") && !f.prim("/M/NodeGraph"), "they're beside each other again");
    CHECK(f.source("/M/S.inputs:diffuseColor") == SdfPath("/M/T.outputs:rgb"), "and connected as they were");
    CHECK(f.source("/M/T.inputs:fallback") == SdfPath("/M.inputs:tiling"), "and through to the Material's input");
    CHECK(network(material) == before, "the round trip reads the same:\n%s\n%s", before.c_str(), network(material).c_str());

    f.history->undo();
    f.history->undo();
    CHECK(network(material) == before && f.prim("/M/T") && !f.prim("/M/NodeGraph"), "undoing both too");
}

USDCC_TEST(shade_actions_ungroup_hands_on_a_value) {
    Fixture f(R"(#usda 1.0
def Material "M"
{
    def NodeGraph "G"
    {
        float inputs:amount = 0.25
        float outputs:out.connect = </M/G/Inner.outputs:result>
        def Shader "Inner"
        {
            uniform token info:id = "UsdPrimvarReader_float"
            float inputs:fallback.connect = </M/G.inputs:amount>
            float outputs:result
        }
    }
    def Shader "Reader"
    {
        uniform token info:id = "UsdPreviewSurface"
        float inputs:roughness.connect = </M/G.outputs:out>
    }
}
)");
    actions::ungroup(f.undo, f.stage, SdfPath("/M/G"));
    CHECK(!f.prim("/M/G") && f.prim("/M/Inner"), "it's gone");
    float value = -1;
    const UsdAttribute fallback = f.prim("/M/Inner").GetAttribute(TfToken("inputs:fallback"));
    CHECK(!fallback.HasAuthoredConnections(), "no connection to where nothing is: %d", int(fallback.HasAuthoredConnections()));
    CHECK(fallback.Get(&value) && value == 0.25f, "the input's value goes to what read it: %g", value);
    CHECK(f.source("/M/Reader.inputs:roughness") == SdfPath("/M/Inner.outputs:result"), "and its reader connects through");
}

USDCC_TEST(shade_actions_promote) {
    Fixture f;
    CHECK(actions::promote(f.undo, f.stage, {SdfPath("/M/S"), TfToken("inputs:roughness"), "float"}, SdfPath("/M")) && f.oneMoreStep(), "one undo step");
    float value = -1;
    CHECK(f.prim("/M").GetAttribute(TfToken("inputs:roughness")).Get(&value) && value == 0.6f, "the level's new input has its value: %g", value);
    CHECK(f.source("/M/S.inputs:roughness") == SdfPath("/M.inputs:roughness"), "and it reads from there");

    // One with no value yet takes the definition's.
    CHECK(actions::promote(f.undo, f.stage, {SdfPath("/M/S"), TfToken("inputs:metallic"), "float"}, SdfPath("/M")), "an unauthored one too");
    CHECK(f.prim("/M/S").GetAttribute(TfToken("inputs:metallic")).HasAuthoredConnections(), "is created and connected");
}

USDCC_TEST(shade_actions_positions_and_backdrops) {
    Fixture f;
    CHECK(actions::setPositions(f.undo, f.stage, {{SdfPath("/M/S"), GfVec2f(1, 2)}, {SdfPath("/M/T"), GfVec2f(3, 4)}}) && f.oneMoreStep(), "all of them, one undo step");
    GfVec2f pos{};
    CHECK(UsdUINodeGraphNodeAPI(f.prim("/M/T")).GetPosAttr().Get(&pos) && pos == GfVec2f(3, 4), "stored");

    const SdfPath backdrop = actions::createBackdrop(f.undo, f.stage, SdfPath("/M"), GfVec2f(1, 1), GfVec2f(2, 3));
    CHECK(!backdrop.IsEmpty() && f.oneMoreStep(), "a backdrop, one undo step");
    CHECK(actions::setBackdropDescription(f.undo, f.stage, backdrop, "Texturing") && f.oneMoreStep(), "described");

    const ShadeGraph graph = readShadeGraph(f.prim("/M"));
    CHECK(graph.backdrops.size() == 1, "it's read");
    if (graph.backdrops.empty()) return;
    CHECK(graph.backdrops[0].description == "Texturing", "with its description");
    CHECK(graph.backdrops[0].position == GfVec2f(1, 1) && graph.backdrops[0].size == GfVec2f(2, 3), "where it is");
    CHECK(graph.nodes.size() == 5, "and it isn't a node: %d", int(graph.nodes.size()));

    CHECK(actions::deleteNodes(f.undo, f.stage, {backdrop}) && !f.usd()->GetPrimAtPath(backdrop), "it can go");
}

USDCC_TEST(shade_graph_layout_reduces_crossings) {
    // Two sources feeding two receivers the wrong way round, as authored.
    Fixture f(R"(#usda 1.0
def Material "M"
{
    def Shader "A"
    {
        uniform token info:id = "UsdPreviewSurface"
        float inputs:x.connect = </M/D.outputs:y>
    }
    def Shader "B"
    {
        uniform token info:id = "UsdPreviewSurface"
        float inputs:x.connect = </M/C.outputs:y>
    }
    def Shader "C"
    {
        float outputs:y
    }
    def Shader "D"
    {
        float outputs:y
    }
}
)");
    const ShadeGraph graph = readShadeGraph(f.prim("/M"));
    const std::vector<ShadeNodeBox> boxes = shadeNodeBoxes(graph, std::vector<float>(graph.nodes.size(), 100.0f));
    const LayeredLayoutQuality quality = shadeLayoutQuality(graph, boxes, layoutShadeGraph(graph, boxes));
    CHECK(quality.crossings == 0, "its order avoids them: %d", quality.crossings);
}

USDCC_TEST(shake_detector) {
    ShakeDetector shake;
    bool fired = false;
    for (int i = 0; i < 40; ++i) fired = shake.addMove(i * 10.0, i * 10.0) || fired;
    CHECK(!fired, "a long straight drag isn't one");

    shake.reset();
    double t = 0;
    int firedCount = 0;
    for (double x : {0.0, 40.0, 0.0, 40.0, 0.0, 40.0, 0.0, 40.0}) {
        firedCount += shake.addMove(x, t) ? 1 : 0;
        t += 40;
    }
    CHECK(firedCount == 1, "back and forth quickly is, once: %d", firedCount);

    shake.reset();
    fired = false;
    t = 0;
    for (double x : {0.0, 5.0, 0.0, 5.0, 0.0, 5.0, 0.0, 5.0, 0.0}) {
        fired = shake.addMove(x, t) || fired;
        t += 40;
    }
    CHECK(!fired, "a hand's tremble isn't");

    shake.reset();
    fired = false;
    t = 0;
    for (double x : {0.0, 40.0, 0.0, 40.0, 0.0, 40.0}) {
        fired = shake.addMove(x, t) || fired;
        t += 1000;
    }
    CHECK(!fired, "nor slowly");
}

// Where the moonray pack is (docs/done/MOONRAY.md §7.7), with its nodes as the editor offers them:
// the ports a drag connects, and the terminal. USDCC_TEST_MOONRAY_SCENE keeps the scene, to render
// it.
USDCC_TEST(shade_actions_moonray_network) {
    if (!enableMoonray()) return;
    QFile scene(QStringLiteral(USDCC_TEST_DATA_DIR) + QStringLiteral("/moonray/nodes.usda"));
    CHECK(scene.open(QIODevice::ReadOnly), "the scene is there");
    Fixture f(scene.readAll().constData());
    const SdfPath material("/World/mat");
    f.usd()->GetPrimAtPath(material).GetAttribute(TfToken("outputs:moonray:surface")).Clear();
    for (const char* name : {"base", "checker"}) f.usd()->RemovePrim(material.AppendChild(TfToken(name)));
    f.usd()->GetPrimAtPath(material).RemoveProperty(TfToken("outputs:moonray:surface"));

    const SdfPath base = actions::createShader(f.undo, f.stage, material, moonrayRendererProfile().defaultSurfaceNode, GfVec2f(0, 0));
    const SdfPath map = actions::createShader(f.undo, f.stage, material, "CheckerboardMap", GfVec2f(-2, 0));
    const SdfPath normal = actions::createShader(f.undo, f.stage, material, "RgbToNormalMap", GfVec2f(-2, 2));
    const ShadeGraph graph = readShadeGraph(f.usd()->GetPrimAtPath(material), {{pageKey(base, "Diffuse"), true}, {pageKey(base, "Normal"), true}});
    const auto port = [&graph](const SdfPath& path, ShadeNodeKind kind, const char* name) -> actions::PortRef {
        for (const ShadeGraphNode& node : graph.nodes) {
            if (node.path != path || node.kind != kind) continue;
            for (const auto* ports : {&node.in, &node.out}) {
                for (const ShadeGraphPort& each : *ports) {
                    if (each.attribute == name) return {node.path, each.attribute, each.typeName};
                }
            }
        }
        return {};
    };
    const actions::PortRef albedo = port(base, ShadeNodeKind::Shader, "inputs:albedo");
    const actions::PortRef surface = port(base, ShadeNodeKind::Shader, "outputs:out");
    const actions::PortRef color = port(map, ShadeNodeKind::Shader, "outputs:out");
    const actions::PortRef bump = port(base, ShadeNodeKind::Shader, "inputs:input_normal");
    const actions::PortRef bumped = port(normal, ShadeNodeKind::Shader, "outputs:out");
    const actions::PortRef terminal = port(material, ShadeNodeKind::Outputs, "outputs:moonray:surface");
    CHECK(albedo.typeName == "color3f" && color.typeName == "color3f", "a color and a map: [%s] [%s]", albedo.typeName.c_str(), color.typeName.c_str());
    CHECK(surface.typeName == "token", "the material's output is a terminal: [%s]", surface.typeName.c_str());
    CHECK(bump.typeName == "token" && bumped.typeName == "token", "and so are normal maps");
    CHECK(!terminal.prim.IsEmpty(), "the Material offers outputs:moonray:surface");
    CHECK(actions::connect(f.undo, f.stage, albedo, color) && actions::connect(f.undo, f.stage, terminal, surface) &&
              actions::connect(f.undo, f.stage, bump, bumped),
          "they connect");
    CHECK(f.source("/World/mat.outputs:moonray:surface") == surface.prim.AppendProperty(surface.attribute), "the terminal has its source");
    CHECK(actions::authorInput(f.undo, f.stage, base, TfToken("inputs:show_specular")), "an input of it");
    bool specular = false;
    CHECK(f.usd()->GetPrimAtPath(base).GetAttribute(TfToken("inputs:show_specular")).Get(&specular) && specular, "with MoonRay's default, on");
    // What an unconnected normal map is doesn't matter here: no map makes none.
    actions::deleteNodes(f.undo, f.stage, {normal});
    f.usd()->GetPrimAtPath(map).CreateAttribute(TfToken("inputs:color_A"), SdfValueTypeNames->Color3f).Set(GfVec3f(0.9f, 0.05f, 0.05f));
    f.usd()->GetPrimAtPath(map).CreateAttribute(TfToken("inputs:color_B"), SdfValueTypeNames->Color3f).Set(GfVec3f(0.05f, 0.05f, 0.9f));
    const QByteArray keep = qgetenv("USDCC_TEST_MOONRAY_SCENE");
    if (!keep.isEmpty()) CHECK(f.usd()->GetRootLayer()->Export(keep.toStdString()), "the scene is kept");
}
