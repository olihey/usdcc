// The shader node catalog (docs/done/MATERIAL_EDITOR.md §3): what SdrRegistry holds, grouped
// for a palette, against the real preview and MaterialX nodes of the USD build.
#include "test_harness.h"

#include "usdcc/usd/mdl_catalog.h"
#include "usdcc/usd/shader_node_catalog.h"

#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdr/registry.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/sdr/shaderNode.h>
#include <pxr/usd/sdr/shaderProperty.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/shader.h>

#include <algorithm>
#include <functional>
#include <set>
#include <string>

using usdcc::usd::RendererProfile;
using usdcc::usd::ShaderNodeCatalog;
using usdcc::usd::ShaderNodeGroup;
using usdcc::usd::ShaderNodeInfo;

PXR_NAMESPACE_USING_DIRECTIVE

namespace {
const ShaderNodeGroup* childNamed(const std::vector<ShaderNodeGroup>& groups, const std::string& name) {
    const auto found = std::find_if(groups.begin(), groups.end(), [&name](const ShaderNodeGroup& group) { return group.name == name; });
    return found == groups.end() ? nullptr : &*found;
}

const ShaderNodeInfo* nodeNamed(const std::vector<ShaderNodeInfo>& nodes, const std::string& identifier) {
    const auto found = std::find_if(nodes.begin(), nodes.end(), [&identifier](const ShaderNodeInfo& node) { return node.identifier == identifier; });
    return found == nodes.end() ? nullptr : &*found;
}

std::size_t countNodes(const ShaderNodeGroup& group) {
    std::size_t count = group.nodes.size();
    for (const ShaderNodeGroup& child : group.groups) count += countNodes(child);
    return count;
}

const ShaderNodeInfo* nodeUnder(const ShaderNodeGroup& group, const std::string& identifier) {
    if (const ShaderNodeInfo* node = nodeNamed(group.nodes, identifier)) return node;
    for (const ShaderNodeGroup& child : group.groups) {
        if (const ShaderNodeInfo* node = nodeUnder(child, identifier)) return node;
    }
    return nullptr;
}

// What reads the same as something beside it, anywhere under `group`.
void collectTwins(const ShaderNodeGroup& group, const std::string& path, std::vector<std::string>& twins) {
    std::set<std::string> seen;
    const auto see = [&](const std::string& name) {
        if (name.empty() || !seen.insert(name).second) twins.push_back(path + "/" + (name.empty() ? "(nothing)" : name));
    };
    for (const ShaderNodeGroup& child : group.groups) see(child.name);
    for (const ShaderNodeInfo& node : group.nodes) see(node.leafName);
    for (const ShaderNodeGroup& child : group.groups) collectTwins(child, path + "/" + child.name, twins);
}
}  // namespace

USDCC_TEST(shader_catalog_counts_match_the_registry) {
    ShaderNodeCatalog catalog;
    const std::vector<ShaderNodeInfo> all = catalog.allNodes();
    std::size_t expected = 0;
    for (SdrShaderNodeConstPtr node : SdrRegistry::GetInstance().GetAllShaderNodes()) {
        const SdrVersion version = node->GetShaderVersion();
        if ((!version || version.IsDefault()) && !usdcc::usd::isSupersededShaderNode(*node)) ++expected;
    }
    CHECK(expected > 100, "the USD build has preview and MaterialX nodes: %d", int(expected));
    CHECK(all.size() == expected, "every current version is listed: %d of %d", int(all.size()), int(expected));

    const std::vector<ShaderNodeInfo> shown = catalog.nodes();
    const auto hidden = std::count_if(all.begin(), all.end(), [](const ShaderNodeInfo& node) { return node.hidden; });
    CHECK(hidden > 0, "some are hidden: %d", int(hidden));
    CHECK(shown.size() == all.size() - std::size_t(hidden), "the rest are shown");

    std::size_t inTree = 0;
    for (const ShaderNodeGroup& root : catalog.tree()) inTree += countNodes(root);
    CHECK(inTree == shown.size(), "and the tree holds exactly those: %d of %d", int(inTree), int(shown.size()));

    for (const ShaderNodeInfo& node : all) {
        CHECK(!node.label.empty(), "%s has a label", node.identifier.c_str());
        CHECK(node.leafName == node.label, "%s reads as its label outside the tree: %s", node.identifier.c_str(), node.leafName.c_str());
        CHECK(node.context != "usda", "%s has a real context", node.identifier.c_str());
        CHECK(!node.group.empty(), "%s has a group", node.identifier.c_str());
    }
}

USDCC_TEST(shader_catalog_hides_lights) {
    ShaderNodeCatalog catalog;
    const std::vector<ShaderNodeInfo> all = catalog.allNodes();
    const ShaderNodeInfo* usdLight = nodeNamed(all, "DomeLight");
    CHECK(usdLight && usdLight->hidden, "a USD light is hidden");
    const ShaderNodeInfo* mtlxLight = nodeNamed(all, "ND_spot_light");
    CHECK(mtlxLight && mtlxLight->hidden, "so is a MaterialX one");
    const std::vector<ShaderNodeInfo> shown = catalog.nodes();
    CHECK(!nodeNamed(shown, "ND_spot_light"), "and neither is offered");
    const ShaderNodeInfo* old = nodeNamed(all, "HwUvTexture_1");
    CHECK(old && old->hidden, "nor usdHydra's old nodes");
    CHECK(nodeNamed(shown, "UsdUVTexture") != nullptr, "while the preview's own are");

    // A renderer can hide more.
    RendererProfile profile = *catalog.profile("mtlx");
    profile.hiddenContexts = {"volume"};
    catalog.setProfile(profile);
    const std::vector<ShaderNodeInfo> withVolumesHidden = catalog.allNodes();
    const ShaderNodeInfo* volume = nodeNamed(withVolumesHidden, "ND_mix_volumeshader");
    CHECK(volume && volume->hidden, "a profile adds contexts to hide");
}

USDCC_TEST(shader_catalog_groups_preview_nodes) {
    ShaderNodeCatalog catalog;
    const std::vector<ShaderNodeGroup> tree = catalog.tree({"glslfx"});
    CHECK(tree.size() == 1 && tree.front().name == "USD Preview", "only that system, under its display name");
    if (tree.empty()) return;
    const ShaderNodeGroup& root = tree.front();

    // USD's preview nodes all say "usda" for their context: their outputs tell.
    const ShaderNodeGroup* surface = childNamed(root.groups, "Surface");
    CHECK(surface != nullptr, "UsdPreviewSurface makes a Surface context");
    if (surface) CHECK(nodeNamed(surface->nodes, "UsdPreviewSurface") != nullptr, "holding it directly: a group of one collapses");

    const ShaderNodeGroup* pattern = childNamed(root.groups, "Pattern");
    CHECK(pattern != nullptr, "the others are patterns");
    if (!pattern) return;
    const ShaderNodeGroup* primvar = childNamed(pattern->groups, "Primvar");
    CHECK(primvar != nullptr, "grouped by role");
    if (primvar) {
        const ShaderNodeGroup* reader = childNamed(primvar->groups, "UsdPrimvarReader");
        CHECK(reader != nullptr && reader->nodes.size() > 1, "typed versions under their function");
        if (reader) {
            const ShaderNodeInfo* float2 = nodeNamed(reader->nodes, "UsdPrimvarReader_float2");
            CHECK(float2 != nullptr, "a reader is there");
            if (float2) {
                CHECK(float2->label == "UsdPrimvarReader_float2", "with its name for a label, as Sdr has none, and USD's names stay");
                CHECK(float2->leafName == "float2", "and reading as its type beside the others: %s", float2->leafName.c_str());
            }
        }
    }
    const std::vector<ShaderNodeInfo> all = catalog.allNodes();
    const ShaderNodeInfo* uvTexture = nodeNamed(all, "UsdUVTexture");
    CHECK(uvTexture && uvTexture->context == "pattern", "UsdUVTexture is a pattern");
    const ShaderNodeInfo* previewSurface = nodeNamed(all, "UsdPreviewSurface");
    CHECK(previewSurface && previewSurface->context == "surface", "and UsdPreviewSurface a surface, despite its displacement output");
}

USDCC_TEST(shader_catalog_groups_materialx_nodes) {
    ShaderNodeCatalog catalog;
    const std::vector<ShaderNodeGroup> tree = catalog.tree({"mtlx"});
    CHECK(tree.size() == 1 && tree.front().name == "MaterialX", "under its display name");
    if (tree.empty()) return;
    const ShaderNodeGroup& root = tree.front();
    CHECK(!childNamed(root.groups, "Light"), "no lights");

    const ShaderNodeGroup* surface = childNamed(root.groups, "Surface");
    CHECK(surface != nullptr, "a Surface context");
    if (surface) {
        const ShaderNodeGroup* pbr = childNamed(surface->groups, "PBR");
        CHECK(pbr != nullptr, "with nodegroup pbr, as a name to read");
        if (pbr) {
            // Each is its function's only node, and reads as the function: not as "surfaceshader",
            // the part of the identifier they all end in.
            const ShaderNodeInfo* standard = nodeNamed(pbr->nodes, "ND_standard_surface_surfaceshader");
            CHECK(standard && standard->leafName == "Standard Surface", "holding standard_surface: %s", standard ? standard->leafName.c_str() : "not there");
            const ShaderNodeInfo* openPbr = nodeNamed(pbr->nodes, "ND_open_pbr_surface_surfaceshader");
            CHECK(openPbr && openPbr->leafName == "Open PBR Surface", "and open_pbr_surface: %s", openPbr ? openPbr->leafName.c_str() : "not there");
            const ShaderNodeInfo* gltf = nodeNamed(pbr->nodes, "ND_gltf_pbr_surfaceshader");
            CHECK(gltf && gltf->leafName == "glTF PBR" && gltf->function == "gltf_pbr", "and gltf_pbr, still with MaterialX's name for it");
            const ShaderNodeInfo* preview = nodeNamed(pbr->nodes, "ND_UsdPreviewSurface_surfaceshader");
            CHECK(preview && preview->leafName == "UsdPreviewSurface", "USD's name stays as it is");
        }
        const ShaderNodeInfo* mix = nodeNamed(surface->nodes, "ND_mix_surfaceshader");
        CHECK(mix && mix->leafName == "Mix", "a group of one gives its node up, under its own name");
    }
    // standard_surface 1.0.0 has no version in Sdr, and is named after the one that replaced it.
    const std::vector<ShaderNodeInfo> all = catalog.allNodes();
    CHECK(!nodeNamed(all, "ND_standard_surface_surfaceshader_100"), "an old version isn't listed");
    const ShaderNodeInfo* uvTexture = nodeNamed(all, "ND_UsdUVTexture_23");
    CHECK(uvTexture && uvTexture->variant.empty(), "a version in an identifier isn't a variant: %s", uvTexture ? uvTexture->variant.c_str() : "");
    const ShaderNodeInfo* normalMap = nodeNamed(all, "ND_gltf_normalmap_vector3_1_0");
    CHECK(normalMap && normalMap->variant == "vector3" && normalMap->label == "glTF Normal Map", "nor at a variant's end: %s",
          normalMap ? normalMap->variant.c_str() : "");

    const ShaderNodeGroup* pattern = childNamed(root.groups, "Pattern");
    CHECK(pattern != nullptr, "a Pattern context");
    if (!pattern) return;
    const ShaderNodeGroup* math = childNamed(pattern->groups, "Math");
    CHECK(math != nullptr, "with nodegroup math");
    if (!math) return;
    const ShaderNodeGroup* add = childNamed(math->groups, "Add");
    CHECK(add != nullptr && add->nodes.size() > 3, "one nodedef per signature, under their function");
    if (add) {
        const ShaderNodeInfo* color3 = nodeNamed(add->nodes, "ND_add_color3");
        CHECK(color3 != nullptr, "ND_add_color3 is one");
        if (color3) CHECK(color3->variant == "color3" && color3->leafName == "color3", "its variant says which: %s", color3->variant.c_str());
    }
    CHECK(childNamed(pattern->groups, "Procedural 2D") && childNamed(pattern->groups, "Color Transform"), "groups have names to read");
    const ShaderNodeInfo* position = nodeUnder(*pattern, "ND_position_vector3");
    CHECK(position && position->leafName == "Position", "a function of one type reads as the function, not the type: %s",
          position ? position->leafName.c_str() : "not there");

    // Lama's identifiers don't hold their function: ND_lama_add_bsdf is a LamaAdd.
    const ShaderNodeGroup* pbr = childNamed(pattern->groups, "PBR");
    const ShaderNodeGroup* lamaAdd = pbr ? childNamed(pbr->groups, "LamaAdd") : nullptr;
    CHECK(lamaAdd != nullptr && lamaAdd->nodes.size() == 2, "LamaAdd has two");
    if (lamaAdd) {
        const ShaderNodeInfo* bsdf = nodeNamed(lamaAdd->nodes, "ND_lama_add_bsdf");
        const ShaderNodeInfo* edf = nodeNamed(lamaAdd->nodes, "ND_lama_add_edf");
        CHECK(bsdf && edf && bsdf->leafName == "bsdf" && edf->leafName == "edf", "told apart by where their identifiers differ: %s, %s",
              bsdf ? bsdf->leafName.c_str() : "", edf ? edf->leafName.c_str() : "");
    }
}

USDCC_TEST(shader_catalog_no_two_read_the_same) {
    ShaderNodeCatalog catalog;
    std::vector<std::string> twins;
    for (const ShaderNodeGroup& root : catalog.tree()) collectTwins(root, root.name, twins);
    std::string listed;
    for (std::size_t i = 0; i < twins.size() && i < 8; ++i) listed += twins[i] + "; ";
    CHECK(twins.empty(), "beside each other in the palette: %d do: %s", int(twins.size()), listed.c_str());
}

USDCC_TEST(shader_catalog_display_names) {
    using usdcc::usd::shaderDisplayName;
    const auto reads = [](const char* name, const char* expected) {
        const std::string shown = shaderDisplayName(name);
        CHECK(shown == expected, "%s reads as \"%s\": \"%s\"", name, expected, shown.c_str());
    };
    reads("standard_surface", "Standard Surface");
    reads("open_pbr_surface", "Open PBR Surface");
    reads("oren_nayar_diffuse_bsdf", "Oren Nayar Diffuse BSDF");
    reads("rgba_to_float", "RGBA to Float");
    reads("and", "And");
    reads("noise2d", "Noise 2D");
    reads("cellnoise3d", "Cell Noise 3D");
    reads("heighttonormal", "Height to Normal");
    reads("combine3", "Combine3");
    reads("srgb_texture_to_lin_rec709", "sRGB Texture to Linear Rec.709");
    reads("procedural2d", "Procedural 2D");
    reads("pbr", "PBR");
    // Somebody's own names stay as they're written.
    reads("UsdPreviewSurface", "UsdPreviewSurface");
    reads("UsdPrimvarReader_float2", "UsdPrimvarReader_float2");
    reads("standard_surface_to_UsdPreviewSurface", "Standard Surface to UsdPreviewSurface");
    reads("LamaConductor", "LamaConductor");
    reads("OmniPBR", "OmniPBR");
    reads("User Data", "User Data");
    reads("", "");
}

USDCC_TEST(shader_catalog_profile_groups_and_hides) {
    ShaderNodeCatalog catalog;
    // What Arnold's needs, on MaterialX's nodes: Arnold's aren't here.
    RendererProfile profile = *catalog.profile("mtlx");
    profile.groupMetadata = "mtlxNodeType";
    profile.hiddenGroups = {"vector2"};
    profile.hiddenNodes = {"ND_image_*", "ND_add_float"};
    catalog.setProfile(profile);
    std::vector<ShaderNodeInfo> all = catalog.allNodes();
    const ShaderNodeInfo* addColor = nodeNamed(all, "ND_add_color3");
    CHECK(addColor && addColor->group == "color3" && !addColor->hidden, "grouped by the metadata its profile names: %s",
          addColor ? addColor->group.c_str() : "");
    const ShaderNodeInfo* addVector = nodeNamed(all, "ND_add_vector2");
    CHECK(addVector && addVector->hidden, "a group can be hidden");
    const ShaderNodeInfo* addFloat = nodeNamed(all, "ND_add_float");
    CHECK(addFloat && addFloat->hidden, "and a node");
    const ShaderNodeInfo* image = nodeNamed(all, "ND_image_color3");
    CHECK(image && image->hidden, "and all that start alike");
    const ShaderNodeInfo* tiled = nodeNamed(all, "ND_tiledimage_color3");
    CHECK(tiled && !tiled->hidden, "and no others");

    // Nodes that say nothing can be given a group.
    profile = *catalog.profile("mtlx");
    profile.groupMetadata = "no such metadata";
    profile.hiddenGroups.clear();
    profile.hiddenNodes.clear();
    profile.nodeGroups = {{"ND_add_float", "Sums"}};
    // And with one context left, it isn't a level.
    profile.hiddenContexts = {"surface", "displacement", "volume"};
    catalog.setProfile(profile);
    all = catalog.allNodes();
    addFloat = nodeNamed(all, "ND_add_float");
    CHECK(addFloat && addFloat->group == "Sums", "a node without one takes its profile's: %s", addFloat ? addFloat->group.c_str() : "");
    addColor = nodeNamed(all, "ND_add_color3");
    CHECK(addColor && addColor->group == "Other", "and the rest are Other");
    const std::vector<ShaderNodeGroup> tree = catalog.tree({"mtlx"});
    CHECK(tree.size() == 1 && !childNamed(tree.front().groups, "Pattern") && childNamed(tree.front().groups, "Other"),
          "a system's only context gives its groups to the system");
    if (!tree.empty()) {
        const ShaderNodeInfo* lone = nodeNamed(tree.front().nodes, "ND_add_float");
        CHECK(lone != nullptr, "and its lone nodes");
    }

    const RendererProfile arnold = usdcc::usd::arnoldRendererProfile();
    CHECK(arnold.shadingSystem == "arnold" && arnold.displayName == "Arnold" && arnold.terminalPrefix == "arnold", "Arnold's profile");
    CHECK(arnold.groupMetadata == "category", "groups by category, as arnold-usd gives no role");
    CHECK(std::find(arnold.hiddenGroups.begin(), arnold.hiddenGroups.end(), "Light Filter") != arnold.hiddenGroups.end(), "without light filters");
    CHECK(arnold.nodeGroups.count("arnold:ramp_rgb") == 1, "and places the shaders that have none");

    const RendererProfile moonray = usdcc::usd::moonrayRendererProfile();
    CHECK(moonray.shadingSystem == "moonrayClass" && moonray.terminalPrefix == "moonray" &&
              moonray.defaultSurfaceNode == "DwaBaseMaterial" && moonray.terminals.size() == 3,
          "MoonRay's profile");
    CHECK(moonray.nodeGroups.at("NoiseMap_v2") == "Noise" && moonray.nodeGroups.at("DwaBaseMaterial") == "Material" &&
              moonray.nodeGroups.at("ImageNormalMap") == "Normal",
          "groups its classes, which say none");
    CHECK(std::find(moonray.hiddenNodes.begin(), moonray.hiddenNodes.end(), "Usd*") != moonray.hiddenNodes.end(),
          "without its copies of USD's nodes");
}

USDCC_TEST(shader_catalog_profiles) {
    ShaderNodeCatalog catalog;
    const RendererProfile* mtlx = catalog.profile("mtlx");
    CHECK(mtlx && mtlx->terminalPrefix == "mtlx" && mtlx->defaultSurfaceNode == "ND_standard_surface_surfaceshader", "MaterialX's");
    const RendererProfile* mdl = catalog.profile("mdl");
    CHECK(mdl && mdl->terminals.size() == 3, "MDL's connects three terminals");
    const RendererProfile* preview = catalog.profile("glslfx");
    CHECK(preview && preview->terminalPrefix.empty(), "the preview's terminal has no prefix");
    CHECK(!catalog.profile("arnold"), "nothing for a renderer not here: enableArnold() adds Arnold's");

    catalog.setProfile({"testsystem", "Test System", "", "test", "Node", {"surface"}, {}});
    CHECK(catalog.profile("testsystem") && catalog.profile("testsystem")->displayName == "Test System", "a plugin can add one");
    catalog.setProfile({"testsystem", "Renamed", "", "test", "Node", {"surface"}, {}});
    CHECK(catalog.profile("testsystem")->displayName == "Renamed", "and replace it");
    CHECK(catalog.removeProfile("testsystem") && !catalog.profile("testsystem"), "and remove it");
    CHECK(!catalog.removeProfile("testsystem"), "which is gone");
}

// A profile over two shading systems, as RenderMan's over RmanCpp and OSL
// (renderManRendererProfile()): here the preview's with MaterialX's, which are both in the
// USD build.
USDCC_TEST(shader_catalog_profile_over_two_systems) {
    ShaderNodeCatalog catalog;
    CHECK(catalog.removeProfile("mtlx"), "MaterialX listed as nobody's own");
    RendererProfile profile = *catalog.profile("glslfx");
    profile.moreSystems = {"mtlx"};
    profile.contextNames = {{"pattern", "utility"}};
    profile.groupMetadata = "no such metadata";
    // The longest prefix wins, and a whole identifier over any.
    profile.nodeGroups = {{"ND_*", "All"}, {"ND_add_*", "Sums"}, {"ND_add_float", "One"}};
    catalog.setProfile(profile);

    const RendererProfile* found = catalog.profile("mtlx");
    CHECK(found && found->shadingSystem == "glslfx", "found by its other system");
    const std::vector<ShaderNodeInfo> all = catalog.allNodes();
    const ShaderNodeInfo* addFloat = nodeNamed(all, "ND_add_float");
    const ShaderNodeInfo* addColor = nodeNamed(all, "ND_add_color3");
    const ShaderNodeInfo* multiply = nodeNamed(all, "ND_multiply_float");
    CHECK(addFloat && addFloat->shadingSystem == "mtlx", "a node keeps its own system");
    CHECK(addFloat && addFloat->context == "utility", "its context listed as the profile says: %s", addFloat ? addFloat->context.c_str() : "");
    CHECK(addFloat && addFloat->group == "One", "a group by its identifier: %s", addFloat ? addFloat->group.c_str() : "");
    CHECK(addColor && addColor->group == "Sums", "by the longest prefix: %s", addColor ? addColor->group.c_str() : "");
    CHECK(multiply && multiply->group == "All", "by a shorter one: %s", multiply ? multiply->group.c_str() : "");

    const std::vector<ShaderNodeGroup> tree = catalog.tree();
    CHECK(!childNamed(tree, "MaterialX") && !childNamed(tree, "mtlx"), "no root of its own for the other system");
    const ShaderNodeGroup* preview = childNamed(tree, "USD Preview");
    CHECK(preview && nodeUnder(*preview, "ND_add_float") && nodeUnder(*preview, "UsdPreviewSurface"),
          "both systems' nodes under the profile's name");
    const std::vector<ShaderNodeGroup> onlyMtlx = catalog.tree({"mtlx"});
    CHECK(onlyMtlx.size() == 1 && onlyMtlx.front().name == "USD Preview" && !nodeUnder(onlyMtlx.front(), "UsdPreviewSurface"),
          "asked for one system, only its nodes, under the profile's name");

    const RendererProfile renderman = usdcc::usd::renderManRendererProfile();
    CHECK(renderman.shadingSystem == "RmanCpp" && renderman.displayName == "RenderMan" && renderman.terminalPrefix == "ri" &&
              renderman.defaultSurfaceNode == "PxrSurface" && renderman.terminals.size() == 3,
          "RenderMan's profile");
    CHECK(renderman.moreSystems == std::vector<std::string>{"OSL"} && renderman.contextNames.at("OSL") == "pattern",
          "with its OSL patterns as patterns");
    CHECK(renderman.unnamedOutput == "out" && renderman.groupMetadata == "rfm_classification",
          "bxdfs connected from outputs:out, patterns grouped by their classification");
}

USDCC_TEST(shader_catalog_says_it_changed) {
    ShaderNodeCatalog catalog;
    int heard = 0;
    const int id = catalog.subscribe([&heard]() { ++heard; });
    catalog.setProfile({"testsystem", "Test System", "", "test", "Node", {"surface"}, {}});
    CHECK(heard == 1, "a profile added: %d", heard);
    catalog.removeProfile("testsystem");
    CHECK(heard == 2, "removed: %d", heard);
    catalog.removeProfile("testsystem");
    CHECK(heard == 2, "not when there was nothing to remove: %d", heard);
    catalog.notifyChanged();
    CHECK(heard == 3, "definitions registered, as a plugin says: %d", heard);
    catalog.unsubscribe(id);
    catalog.notifyChanged();
    CHECK(heard == 3, "nothing once unsubscribed: %d", heard);

    // A listener that unsubscribes another during the call: that one isn't called.
    int second = 0;
    int other = 0;
    const int first = catalog.subscribe([&catalog, &other]() { catalog.unsubscribe(other); });
    other = catalog.subscribe([&second]() { ++second; });
    catalog.notifyChanged();
    CHECK(second == 0, "a listener gone before its turn isn't called");
    catalog.unsubscribe(first);
}

USDCC_TEST(shader_catalog_definition_of_a_prim) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();

    UsdShadeShader preview = UsdShadeShader::Define(stage, SdfPath("/Preview"));
    preview.SetShaderId(TfToken("UsdPreviewSurface"));
    SdrShaderNodeConstPtr node = ShaderNodeCatalog::definitionOf(preview);
    CHECK(node && node->GetIdentifier() == "UsdPreviewSurface", "by info:id");

    UsdShadeShader mtlx = UsdShadeShader::Define(stage, SdfPath("/Mtlx"));
    mtlx.SetShaderId(TfToken("ND_standard_surface_surfaceshader"));
    node = ShaderNodeCatalog::definitionOf(mtlx);
    CHECK(node && node->GetShadingSystem() == "mtlx", "whichever system it's in");

    UsdShadeShader unknown = UsdShadeShader::Define(stage, SdfPath("/Unknown"));
    unknown.SetShaderId(TfToken("no_such_node"));
    CHECK(!ShaderNodeCatalog::definitionOf(unknown), "an unknown id has none");
    CHECK(!ShaderNodeCatalog::definitionOf(UsdShadeShader::Define(stage, SdfPath("/Empty"))), "nor has a shader with no id");
    CHECK(!ShaderNodeCatalog::definitionOf(UsdShadeShader()), "nor an invalid one");

    // MDL by its asset, with no search folders: known only where a plugin parses MDL, as
    // Gatling's does (it registers an MDL parser plugin, and ships OmniPBR.mdl); else there's
    // no definition, and asking doesn't fail (docs/done/MATERIAL_EDITOR.md §3.5). Whether Sdr lists
    // "mdl" as a source type doesn't say, as MdlCatalog's own nodes are MDL too.
    const std::vector<std::string> searchPaths = usdcc::usd::MdlCatalog::instance().searchPaths();
    usdcc::usd::MdlCatalog::instance().setSearchPaths({});
    UsdShadeShader mdl = UsdShadeShader::Define(stage, SdfPath("/Mdl"));
    mdl.SetSourceAsset(SdfAssetPath("OmniPBR.mdl"), TfToken("mdl"));
    mdl.SetSourceAssetSubIdentifier(TfToken("OmniPBR"), TfToken("mdl"));
    const bool mdlParsed = static_cast<bool>(PlugRegistry::GetInstance().GetPluginWithName("hdGatling"));
    node = ShaderNodeCatalog::definitionOf(mdl);
    if (mdlParsed) {
        CHECK(node && node->GetSourceType() == "mdl", "with Gatling's MDL parser, OmniPBR's definition: %s",
              node ? node->GetIdentifier().GetText() : "none");
    } else {
        CHECK(!node, "without an MDL parser or search folder, none, and asking doesn't fail");
    }
    usdcc::usd::MdlCatalog::instance().setSearchPaths(searchPaths);
}

USDCC_TEST(shader_catalog_render_delegate) {
    const usdcc::usd::RenderDelegateShading storm = usdcc::usd::renderDelegateShading("HdStormRendererPlugin");
    const auto hasSystem = [&storm](const char* system) {
        return std::find(storm.shadingSystems.begin(), storm.shadingSystems.end(), system) != storm.shadingSystems.end();
    };
    CHECK(hasSystem("glslfx"), "Storm reads glslfx: %d systems", int(storm.shadingSystems.size()));
    CHECK(hasSystem("mtlx"), "and MaterialX");
    CHECK(!hasSystem("mdl"), "and not MDL");
    const bool mtlxContext = std::find(storm.materialContexts.begin(), storm.materialContexts.end(), "mtlx") != storm.materialContexts.end();
    CHECK(mtlxContext, "with outputs:mtlx:surface");

    CHECK(usdcc::usd::renderDelegateShading("NoSuchPlugin").shadingSystems.empty(), "an unknown plugin has nothing");

    // Filtered by what it reads, a palette has what it can show.
    ShaderNodeCatalog catalog;
    const std::vector<ShaderNodeGroup> tree = catalog.tree(storm.shadingSystems);
    CHECK(childNamed(tree, "MaterialX") && childNamed(tree, "USD Preview"), "the tree can be filtered by it");
}

// Cycles' generated definitions (docs/done/CYCLES_NODES.md §4): test_data's are what
// tools/cycles_shaders.py writes for a few of Cycles' nodes (tests/cycles_shaders_test.py
// checks that), so this reads what the cycles pack has.
USDCC_TEST(shader_catalog_cycles_nodes) {
    const std::string file = std::string(USDCC_TEST_DATA_DIR) + "/cycles/cycles_shaders.usda";
    const int added = usdcc::usd::enableCyclesNodes(file);
    // Sdr can't forget a node: another test in this process may have added them first.
    CHECK(added == 11 || added == 0, "the file's nodes are registered: %d", added);
    CHECK(usdcc::usd::enableCyclesNodes(file) == 0, "and not twice");
    CHECK(usdcc::usd::registerShaderDefinitions(std::string(USDCC_TEST_DATA_DIR) + "/cycles/no_such_file.usda", "cycles") == 0,
          "a file that isn't there adds nothing");

    const SdrShaderNodeConstPtr principled = SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken("cycles:principled_bsdf"));
    CHECK(principled && principled->IsValid(), "Sdr has a valid cycles:principled_bsdf");
    if (!principled) return;
    CHECK(principled->GetShadingSystem() == "cycles", "of the shading system cycles: %s", principled->GetShadingSystem().GetText());
    const SdrShaderPropertyConstPtr base = principled->GetShaderInput(TfToken("base_color"));
    CHECK(base && base->GetTypeAsSdfType().GetSdfType() == SdfValueTypeNames->Color3f, "base_color is a color3f");
    CHECK(principled->GetShaderOutput(TfToken("BSDF")), "its output is BSDF, the name a terminal finds");
    const SdrShaderNodeConstPtr math = SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken("cycles:math"));
    const SdrShaderPropertyConstPtr type = math ? math->GetShaderInput(TfToken("math_type")) : nullptr;
    CHECK(type && !type->IsConnectable() && type->GetOptions().size() > 30, "math_type is a choice, not a port");

    const ShaderNodeCatalog& catalog = ShaderNodeCatalog::instance();
    const RendererProfile* cycles = catalog.profile("cycles");
    CHECK(cycles && cycles->displayName == "Cycles" && cycles->terminalPrefix == "cycles" && cycles->convertsTypes,
          "Cycles' profile is set, converting types");
    const std::vector<ShaderNodeInfo> all = catalog.allNodes();
    const ShaderNodeInfo* surface = nodeNamed(all, "cycles:principled_bsdf");
    CHECK(surface && surface->label == "Principled BSDF" && surface->group == "Shader" && surface->context == "surface",
          "the principled BSDF reads as Blender's, a shader in the surface context: %s, %s, %s", surface ? surface->label.c_str() : "",
          surface ? surface->group.c_str() : "", surface ? surface->context.c_str() : "");
    const ShaderNodeInfo* noise = nodeNamed(all, "cycles:noise_texture");
    CHECK(noise && noise->group == "Texture" && noise->context == "pattern", "a texture is a pattern");
    const ShaderNodeInfo* displacement = nodeNamed(all, "cycles:displacement");
    CHECK(displacement && displacement->context == "displacement", "the displacement node a displacement");
    const ShaderNodeInfo* world = nodeNamed(all, "cycles:background_shader");
    const ShaderNodeInfo* legacy = nodeNamed(all, "cycles:mix");
    CHECK(world && world->hidden && legacy && legacy->hidden, "the world's shader and the old MixRGB are hidden");
    CHECK(!nodeNamed(all, "cycles:output") && !nodeNamed(all, "cycles:convert_float_to_color"), "a graph's own nodes aren't there at all");

    const std::vector<ShaderNodeGroup> tree = catalog.tree({"cycles"});
    const ShaderNodeGroup* root = childNamed(tree, "Cycles");
    CHECK(root && nodeUnder(*root, "cycles:mix_closure") && !nodeUnder(*root, "cycles:background_shader"),
          "the palette has a Cycles root with its shaders, without the hidden ones");
    std::vector<std::string> twins;
    if (root) collectTwins(*root, "Cycles", twins);
    CHECK(twins.empty(), "no two of Cycles' read the same: %s", twins.empty() ? "" : twins.front().c_str());
}
