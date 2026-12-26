// MDL in the Material Editor (docs/done/MATERIAL_EDITOR.md §3.5): our parser of .mdl
// signatures, and MdlCatalog, which gives Sdr what it reads, against the small
// modules in test_data/mdl written for these tests.
#include "test_harness.h"

#include "usdcc/usd/mdl_catalog.h"
#include "usdcc/usd/mdl_module.h"
#include "usdcc/usd/shade_graph.h"
#include "usdcc/usd/shader_node_catalog.h"

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/sdr/registry.h>
#include <pxr/usd/sdr/shaderNode.h>
#include <pxr/usd/sdr/shaderProperty.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/shader.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>
#include <filesystem>
#include <string>

using usdcc::usd::MdlCatalog;
using usdcc::usd::MdlDefinition;
using usdcc::usd::MdlModule;
using usdcc::usd::MdlParameter;
using usdcc::usd::ShaderNodeCatalog;

PXR_NAMESPACE_USING_DIRECTIVE

namespace {
std::string mdlFolder() { return std::string(USDCC_TEST_DATA_DIR) + "/mdl"; }

const MdlParameter* paramNamed(const MdlDefinition& definition, const std::string& name) {
    const auto found = std::find_if(definition.params.begin(), definition.params.end(), [&name](const MdlParameter& p) { return p.name == name; });
    return found == definition.params.end() ? nullptr : &*found;
}

// The catalog, searching test_data/mdl, with its cache in a fresh temp folder.
MdlCatalog& testCatalog() {
    MdlCatalog& catalog = MdlCatalog::instance();
    catalog.setSearchPaths({mdlFolder()});
    std::error_code error;
    const std::filesystem::path cache = std::filesystem::temp_directory_path(error) / "usdcc-mdl-tests";
    catalog.setCacheFolder(cache.generic_string());
    return catalog;
}
}  // namespace

USDCC_TEST(mdl_module_names) {
    using usdcc::usd::mdlModuleNameFor;
    CHECK(mdlModuleNameFor("/lib/mdl/OmniPBR.mdl", "/lib/mdl") == "::OmniPBR", "a module at the root");
    CHECK(mdlModuleNameFor("/lib/mdl/OmniSurface/OmniImage.mdl", "/lib/mdl/") == "::OmniSurface::OmniImage", "in a package: %s",
          mdlModuleNameFor("/lib/mdl/OmniSurface/OmniImage.mdl", "/lib/mdl/").c_str());
    CHECK(mdlModuleNameFor("/other/x.mdl", "/lib/mdl").empty(), "none outside the folder");
    CHECK(usdcc::usd::mdlIdentifier("::OmniSurface::OmniImage", "f(float)") == "mdl:OmniSurface::OmniImage::f(float)", "identifier");
}

USDCC_TEST(mdl_module_types) {
    using usdcc::usd::usdTypeOfMdl;
    CHECK(usdTypeOfMdl("color", false) == SdfValueTypeNames->Color3f, "color is color3f");
    CHECK(usdTypeOfMdl("float3", false) == SdfValueTypeNames->Float3, "float3");
    CHECK(usdTypeOfMdl("texture_2d", false) == SdfValueTypeNames->Asset, "a texture is an asset");
    CHECK(usdTypeOfMdl("float4x4", false) == SdfValueTypeNames->Matrix4d, "a matrix");
    CHECK(usdTypeOfMdl("material", false) == SdfValueTypeNames->Token, "a material is a token");
    CHECK(usdTypeOfMdl("::base::texture_return", false) == SdfValueTypeNames->Token, "and a struct");
    CHECK(usdTypeOfMdl("my_enum", true) == SdfValueTypeNames->Int, "an enum is an int");
    CHECK(usdTypeOfMdl("float[3]", false) == SdfValueTypeNames->Token, "an array connects only");
}

USDCC_TEST(mdl_module_parses_signatures) {
    MdlCatalog& catalog = testCatalog();
    const std::shared_ptr<const MdlModule> module = catalog.module("::usdcc_test_base");
    CHECK(module, "the module is found and read");
    if (!module) return;
    CHECK(module->errors.empty(), "with nothing it couldn't read: %s", module->errors.empty() ? "" : module->errors.front().c_str());
    CHECK(std::find(module->structs.begin(), module->structs.end(), "pattern_return") != module->structs.end(), "its struct");

    const MdlDefinition* surface = module->definition("usdcc_surface");
    CHECK(surface && surface->isMaterial, "the material, through its let body");
    if (!surface) return;
    CHECK(surface->label == "usdcc Surface", "its display name: %s", surface->label.c_str());
    CHECK(surface->help == "A surface for tests", "its description");
    CHECK(surface->outputType == SdfValueTypeNames->Token, "a material's output is a token");
    CHECK(surface->params.size() == 13, "13 parameters: %d", int(surface->params.size()));
    CHECK(!surface->params.empty() && surface->params.front().name == "roughness", "ui_order puts roughness first");

    const MdlParameter* base = paramNamed(*surface, "base_color");
    CHECK(base && base->usdType == SdfValueTypeNames->Color3f, "base_color is a color3f");
    CHECK(base && base->label == "Base Color" && base->page == "Albedo", "with its label and page");
    CHECK(base && base->defaultValue == VtValue(GfVec3f(0.8f, 0.5f, 0.25f)), "and its default");

    const MdlParameter* roughness = paramNamed(*surface, "roughness");
    CHECK(roughness && roughness->page == "Reflection:Specular", "nested groups: %s", roughness ? roughness->page.c_str() : "");
    CHECK(roughness && roughness->hardRange == std::make_pair(0.0, 1.0), "the hard range");
    CHECK(roughness && roughness->softRange == std::make_pair(0.0, 0.8), "the soft range");
    CHECK(roughness && roughness->defaultValue == VtValue(0.5f), "1.0f-style numbers");

    const MdlParameter* thin = paramNamed(*surface, "thin_walled");
    CHECK(thin && thin->uniform && thin->defaultValue == VtValue(false), "a uniform bool");
    const MdlParameter* albedo = paramNamed(*surface, "albedo_texture");
    CHECK(albedo && albedo->usdType == SdfValueTypeNames->Asset && albedo->defaultValue == VtValue(SdfAssetPath()), "no texture");
    const MdlParameter* normal = paramNamed(*surface, "normal_texture");
    CHECK(normal && normal->defaultValue == VtValue(SdfAssetPath("./normal.png")), "a texture's file");

    const MdlParameter* blend = paramNamed(*surface, "blend");
    CHECK(blend && blend->usdType == SdfValueTypeNames->Int, "an enum from an imported module is an int");
    CHECK(blend && blend->enumOptions.size() == 3 && blend->enumOptions.back() == std::make_pair(std::string("blend_screen"), 5),
          "with its values");
    CHECK(blend && blend->defaultValue == VtValue(0), "and its default by name");
    const MdlParameter* wrap = paramNamed(*surface, "wrap");
    CHECK(wrap && wrap->usdType == SdfValueTypeNames->Int && wrap->defaultValue == VtValue(1), "the standard library's tex::wrap_mode");

    const MdlParameter* offset = paramNamed(*surface, "offset");
    CHECK(offset && offset->defaultValue == VtValue(GfVec3f(0.0f, 1.0f, -2.5f)), "a float3 with a negative");
    const MdlParameter* tiling = paramNamed(*surface, "tiling");
    CHECK(tiling && tiling->defaultValue == VtValue(GfVec2f(1.0f, 1.0f)), "a float2 from one number");
    const MdlParameter* noise = paramNamed(*surface, "noise");
    CHECK(noise && noise->defaultValue.IsEmpty(), "an expression has no default");
    const MdlParameter* label = paramNamed(*surface, "label");
    CHECK(label && label->defaultValue == VtValue(std::string("hello")), "a string");
    const MdlParameter* samples = paramNamed(*surface, "samples");
    CHECK(samples && samples->hidden, "anno::hidden");
    const MdlParameter* pattern = paramNamed(*surface, "pattern");
    CHECK(pattern && pattern->usdType == SdfValueTypeNames->Token && pattern->mdlType == "pattern_return", "a struct parameter");

    // Presets: the base's parameters with their own defaults, followed through a preset and
    // into another module.
    const MdlDefinition* red = module->definition("usdcc_red");
    CHECK(red && red->presetOf == "usdcc_surface" && red->params.size() == surface->params.size(), "a (*) preset");
    if (red) {
        CHECK(paramNamed(*red, "base_color")->defaultValue == VtValue(GfVec3f(1.0f, 0.0f, 0.0f)), "with its colour");
        CHECK(paramNamed(*red, "blend")->defaultValue == VtValue(1), "and an enum by name");
        CHECK(red->label == "Red", "its own label");
    }
    const MdlDefinition* rough = module->definition("usdcc_red_rough");
    CHECK(rough && paramNamed(*rough, "roughness") && paramNamed(*rough, "roughness")->defaultValue == VtValue(0.9f),
          "a preset of a preset");
    CHECK(rough && paramNamed(*rough, "base_color")->defaultValue == VtValue(GfVec3f(1.0f, 0.0f, 0.0f)), "keeps its base's");
    const MdlDefinition* shared = module->definition("usdcc_shared_preset");
    CHECK(shared && shared->params.size() == 1 && shared->params.front().defaultValue == VtValue(3.0f), "a preset of another module's");

    // Functions: a struct's return, overloads, hidden, and what isn't exported.
    const MdlDefinition* make = module->definition("make_pattern");
    CHECK(make && !make->isMaterial && make->returnType == "pattern_return" && make->outputType == SdfValueTypeNames->Token,
          "a function returning a struct");
    CHECK(module->definition("scale(float3,float)") && module->definition("scale(float3,float3)"), "overloads by signature");
    const MdlDefinition* scale = module->definition("scale(float3,float)");
    CHECK(scale && scale->outputType == SdfValueTypeNames->Float3, "returning a float3");
    const MdlDefinition* hidden = module->definition("hidden_helper");
    CHECK(hidden && hidden->hidden, "a hidden function is marked");
    CHECK(!module->definition("private_helper"), "and one not exported isn't there");
}

USDCC_TEST(mdl_module_from_text) {
    // Without a resolver: what's in another module is unknown, and nothing fails.
    const MdlModule module = usdcc::usd::parseMdlSource(
        "mdl 1.7;\nimport ::other::*;\nexport material m(other_enum e = a, float f = 2) = material();\n"
        "export material p(*) = ::other::base(x: 1);\n",
        "::text");
    CHECK(module.definitions.size() == 2, "both: %d", int(module.definitions.size()));
    const MdlDefinition* m = module.definition("m");
    CHECK(m && m->params.size() == 2 && m->params[0].usdType == SdfValueTypeNames->Token, "an unknown enum is a token");
    CHECK(m && m->params[1].defaultValue == VtValue(2.0f), "an int literal for a float");
    CHECK(!module.errors.empty(), "the preset whose base can't be found is said");
}

USDCC_TEST(mdl_catalog_registers_definitions) {
    MdlCatalog& catalog = testCatalog();
    const auto modules = catalog.modules();
    CHECK(modules.count("::usdcc_test_base") && modules.count("::library::usdcc_test_shared"), "both modules are listed: %d",
          int(modules.size()));
    catalog.registerAll();

    SdrRegistry& registry = SdrRegistry::GetInstance();
    const SdrShaderNodeConstPtr surface = registry.GetShaderNodeByIdentifier(TfToken("mdl:usdcc_test_base::usdcc_surface"));
    CHECK(surface && surface->IsValid(), "Sdr has the material");
    if (!surface) return;
    CHECK(surface->GetShadingSystem() == "mdl" && surface->GetSourceType() == "mdl", "as MDL: %s", surface->GetSourceType().GetText());
    CHECK(usdcc::usd::shaderContextOf(*surface) == "surface", "a surface");
    CHECK(surface->GetLabel() == "usdcc Surface", "with its label: %s", surface->GetLabel().GetText());
    const SdrShaderPropertyConstPtr roughness = surface->GetShaderInput(TfToken("roughness"));
    CHECK(roughness && roughness->GetPage() == "Reflection:Specular", "an input's page");
    CHECK(roughness && roughness->GetLabel() == "Roughness", "and label");
    CHECK(roughness && roughness->GetDefaultValueAsSdfType() == VtValue(0.5f), "and default");
    const SdrShaderPropertyConstPtr blend = surface->GetShaderInput(TfToken("blend"));
    CHECK(blend && blend->GetOptions().size() == 3, "an enum's options: %d", blend ? int(blend->GetOptions().size()) : -1);
    const SdrTokenVec& inputs = surface->GetShaderInputNames();
    CHECK(!inputs.empty() && inputs.front() == "roughness" && inputs.size() > 1 && inputs[1] == "base_color",
          "inputs in MDL's order, not by name: %s", inputs.empty() ? "" : inputs.front().GetText());
    const SdrShaderPropertyConstPtr normal = surface->GetShaderInput(TfToken("normal_texture"));
    const VtValue texture = normal ? normal->GetDefaultValueAsSdfType() : VtValue();
    CHECK(texture.IsHolding<SdfAssetPath>() && texture.UncheckedGet<SdfAssetPath>().GetAssetPath() == "./normal.png",
          "a texture's default as the module writes it");
    const VtValue authored = usdcc::usd::mdlAuthoredValue(*surface, texture, std::string());
    CHECK(authored.IsHolding<SdfAssetPath>() && authored.UncheckedGet<SdfAssetPath>().GetAssetPath() == mdlFolder() + "/normal.png",
          "authored in an unsaved layer: absolute, from the module's folder");
    const VtValue beside = usdcc::usd::mdlAuthoredValue(*surface, texture, mdlFolder() + "/library");
    CHECK(beside.IsHolding<SdfAssetPath>() && beside.UncheckedGet<SdfAssetPath>().GetAssetPath() == "../normal.png",
          "and relative to a saved layer: %s", beside.IsHolding<SdfAssetPath>() ? beside.UncheckedGet<SdfAssetPath>().GetAssetPath().c_str() : "");
    const SdrShaderPropertyConstPtr out = surface->GetShaderOutput(TfToken("out"));
    CHECK(out && out->GetTypeAsSdfType().GetSdfType() == SdfValueTypeNames->Token, "outputs:out, a token");
    const SdrShaderPropertyConstPtr pattern = surface->GetShaderInput(TfToken("pattern"));
    CHECK(pattern && usdcc::usd::nativeTypeOf(*pattern) == "pattern_return", "MDL's own type is kept");

    // In the palette, under MDL, grouped by module.
    const std::vector<usdcc::usd::ShaderNodeGroup> tree = ShaderNodeCatalog::instance().tree({"mdl"});
    CHECK(tree.size() == 1 && tree.front().name == "MDL", "MDL in the tree: %d", int(tree.size()));
    const std::vector<usdcc::usd::ShaderNodeInfo> nodes = ShaderNodeCatalog::instance().allNodes();
    const auto info = std::find_if(nodes.begin(), nodes.end(),
                                   [](const usdcc::usd::ShaderNodeInfo& node) { return node.identifier == "mdl:usdcc_test_base::hidden_helper"; });
    CHECK(info != nodes.end() && info->hidden, "a hidden definition is hidden");
    const auto red = std::find_if(nodes.begin(), nodes.end(),
                                  [](const usdcc::usd::ShaderNodeInfo& node) { return node.identifier == "mdl:usdcc_test_base::usdcc_red"; });
    CHECK(red != nodes.end() && red->group == "usdcc_test_base", "grouped by module: %s", red != nodes.end() ? red->group.c_str() : "");
}

USDCC_TEST(mdl_catalog_finds_a_shaders_definition) {
    testCatalog();
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const auto mdlShader = [&stage](const char* path, const char* asset, const char* sub) {
        UsdShadeShader shader = UsdShadeShader::Define(stage, SdfPath(path));
        shader.SetSourceAsset(SdfAssetPath(asset), TfToken("mdl"));
        if (sub) shader.SetSourceAssetSubIdentifier(TfToken(sub), TfToken("mdl"));
        return shader;
    };
    SdrShaderNodeConstPtr node = ShaderNodeCatalog::definitionOf(mdlShader("/A", "usdcc_test_base.mdl", "usdcc_red"));
    CHECK(node && node->GetIdentifier() == "mdl:usdcc_test_base::usdcc_red", "by module and subIdentifier: %s",
          node ? node->GetIdentifier().GetText() : "none");
    node = ShaderNodeCatalog::definitionOf(mdlShader("/B", "library/usdcc_test_shared.mdl", "usdcc_shared_material"));
    CHECK(node && node->GetIdentifier() == "mdl:library::usdcc_test_shared::usdcc_shared_material", "in a package: %s",
          node ? node->GetIdentifier().GetText() : "none");
    node = ShaderNodeCatalog::definitionOf(mdlShader("/C", "usdcc_test_base.mdl", "scale(float3,float3)"));
    CHECK(node && node->GetShaderOutput(TfToken("out")), "an overload by its signature");
    const std::string absolute = mdlFolder() + "/usdcc_test_base.mdl";
    node = ShaderNodeCatalog::definitionOf(mdlShader("/D", absolute.c_str(), "usdcc_surface"));
    CHECK(node && node->GetIdentifier() == "mdl:usdcc_test_base::usdcc_surface", "by an absolute path");

    // What can't be found has none, and says why.
    UsdShadeShader missing = mdlShader("/E", "OmniNotHere.mdl", "OmniNotHere");
    CHECK(!ShaderNodeCatalog::definitionOf(missing), "a missing module has none");
    const std::string why = MdlCatalog::instance().whyNoDefinition(missing);
    CHECK(why.find("OmniNotHere.mdl") != std::string::npos, "and says which: %s", why.c_str());
    CHECK(!ShaderNodeCatalog::definitionOf(mdlShader("/F", "usdcc_test_base.mdl", "no_such")), "nor a definition it hasn't");
}

USDCC_TEST(mdl_native_types_connect) {
    using usdcc::usd::nativeTypesConnect;
    CHECK(nativeTypesConnect("", "pattern_return"), "unknown connects");
    CHECK(nativeTypesConnect("base::texture_return", "::base::texture_return"), "however qualified");
    CHECK(!nativeTypesConnect("pattern_return", "::base::texture_return"), "two structs don't");
}

namespace {
// A fresh folder of its own in the temp folder.
std::filesystem::path freshFolder(const char* name) {
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::temp_directory_path(error) / name;
    std::filesystem::remove_all(folder, error);
    std::filesystem::create_directories(folder, error);
    return folder;
}

void writeText(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}
}  // namespace

// A module edited while the app runs is read again: its definitions get identifiers of their
// own, as Sdr keeps the old ones, which the palette hides.
USDCC_TEST(mdl_catalog_reads_an_edited_module_again) {
    MdlCatalog& catalog = testCatalog();
    const std::filesystem::path folder = freshFolder("usdcc-mdl-edited-test");
    const std::filesystem::path file = folder / "usdcc_edited.mdl";
    writeText(file, "mdl 1.6;\nexport material edited(float x = 1.0) = material();\n");
    catalog.setSearchPaths({folder.generic_string()});
    const std::string first = catalog.identifierOf("::usdcc_edited", "edited");
    CHECK(first == "mdl:usdcc_edited::edited", "first as usual: %s", first.c_str());

    writeText(file, "mdl 1.6;\nexport material edited(float x = 1.0, color y = color(1.0)) = material();\n");
    std::error_code error;
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file, error) + std::chrono::seconds(5), error);
    const std::string second = catalog.identifierOf("::usdcc_edited", "edited");
    CHECK(second == "mdl:usdcc_edited~2::edited", "then a new one: %s", second.c_str());
    const SdrShaderNodeConstPtr node = SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken(second));
    CHECK(node && node->GetShaderInput(TfToken("y")), "with the new parameter");
    const std::vector<usdcc::usd::ShaderNodeInfo> nodes = ShaderNodeCatalog::instance().allNodes();
    const auto old = std::find_if(nodes.begin(), nodes.end(), [&first](const usdcc::usd::ShaderNodeInfo& info) { return info.identifier == first; });
    CHECK(old != nodes.end() && old->hidden, "and the old one hidden");

    // A shader naming it finds the new one.
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdShadeShader shader = UsdShadeShader::Define(stage, SdfPath("/S"));
    shader.SetSourceAsset(SdfAssetPath("usdcc_edited.mdl"), TfToken("mdl"));
    shader.SetSourceAssetSubIdentifier(TfToken("edited"), TfToken("mdl"));
    const SdrShaderNodeConstPtr found = ShaderNodeCatalog::definitionOf(shader);
    CHECK(found && found->GetIdentifier() == second, "a shader finds the new one");
    testCatalog();
}

// What isn't found isn't looked for again on every read, until the search folders change.
USDCC_TEST(mdl_catalog_remembers_what_it_didnt_find) {
    MdlCatalog& catalog = testCatalog();
    const std::filesystem::path folder = freshFolder("usdcc-mdl-later-test");
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdShadeShader shader = UsdShadeShader::Define(stage, SdfPath("/S"));
    shader.SetSourceAsset(SdfAssetPath("usdcc_later.mdl"), TfToken("mdl"));
    shader.SetSourceAssetSubIdentifier(TfToken("later"), TfToken("mdl"));
    CHECK(!catalog.definitionFor(shader), "not there");
    CHECK(catalog.whyNoDefinition(shader).find("Can't find the MDL module usdcc_later.mdl") == 0, "and says so: %s",
          catalog.whyNoDefinition(shader).c_str());
    writeText(folder / "usdcc_later.mdl", "mdl 1.6;\nexport material later() = material();\n");
    catalog.setSearchPaths({mdlFolder(), folder.generic_string()});
    CHECK(catalog.definitionFor(shader), "found once the search folders change");
    CHECK(catalog.whyNoDefinition(shader).empty(), "with nothing to say");
    testCatalog();
}

// An MDL enum is an int whose values have names: the parameters pane lists them.
USDCC_TEST(mdl_enum_inputs_have_named_values) {
    testCatalog();
    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdShadeShader shader = UsdShadeShader::Define(stage, SdfPath("/S"));
    shader.SetSourceAsset(SdfAssetPath("usdcc_test_base.mdl"), TfToken("mdl"));
    shader.SetSourceAssetSubIdentifier(TfToken("usdcc_surface"), TfToken("mdl"));
    const std::vector<usdcc::usd::ShaderInputInfo> inputs = usdcc::usd::shaderInputs(shader.GetPrim());
    const auto blend = std::find_if(inputs.begin(), inputs.end(), [](const usdcc::usd::ShaderInputInfo& input) { return input.attribute == "inputs:blend"; });
    CHECK(blend != inputs.end() && blend->intOptions.size() == 3, "blend's three values");
    CHECK(blend != inputs.end() && blend->intOptions.size() == 3 && blend->intOptions[2] == std::make_pair(std::string("blend_screen"), 5),
          "by name and number");
}

// What a snapshot for a renderer that doesn't know the search folders gets: bare module paths
// a search folder has, by file; others left, the missing ones said once.
USDCC_TEST(mdl_anchor_modules_in_a_layer) {
    testCatalog();
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    UsdStageRefPtr stage = UsdStage::Open(layer);
    const auto mdlShader = [&stage](const char* path, const char* asset) {
        UsdShadeShader::Define(stage, SdfPath(path)).SetSourceAsset(SdfAssetPath(asset), TfToken("mdl"));
    };
    mdlShader("/A", "usdcc_test_base.mdl");
    mdlShader("/B", "./usdcc_test_base.mdl");
    mdlShader("/C", "missing.mdl");
    mdlShader("/D", "missing.mdl");
    const usdcc::usd::MdlAnchoring result = usdcc::usd::anchorMdlModules(layer);
    CHECK(result.anchored == 1 && result.missing == std::vector<std::string>{"missing.mdl"}, "one anchored, one missing: %d, %d",
          result.anchored, int(result.missing.size()));
    SdfAssetPath a, b;
    UsdShadeShader(stage->GetPrimAtPath(SdfPath("/A"))).GetSourceAsset(&a, TfToken("mdl"));
    UsdShadeShader(stage->GetPrimAtPath(SdfPath("/B"))).GetSourceAsset(&b, TfToken("mdl"));
    CHECK(a.GetAssetPath() == mdlFolder() + "/usdcc_test_base.mdl", "by its file: %s", a.GetAssetPath().c_str());
    CHECK(b.GetAssetPath() == "./usdcc_test_base.mdl", "the layer's own left alone");
}
