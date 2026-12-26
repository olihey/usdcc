#include "usdcc/usd/shader_node_catalog.h"

#include "usdcc/usd/exclusive_renderers.h"
#include "usdcc/usd/mdl_catalog.h"

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/diagnosticTrap.h>
#include <pxr/base/tf/fileUtils.h>
#include <pxr/base/tf/pathUtils.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/token.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/rendererPlugin.h>
#include <pxr/imaging/hd/rendererPluginHandle.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdr/registry.h>
#include <pxr/usd/sdr/shaderNode.h>
#include <pxr/usd/sdr/shaderProperty.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usd/usdShade/tokens.h>

#include "usdcc/core/log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {
constexpr auto kOtherGroup = "Other";

// Not things to build a material from, whichever renderer they're for.
constexpr std::array<const char*, 6> kHiddenContexts = {"light", "lightFilter", "displayFilter",
                                                        "sampleFilter", "integrator", "displaydriver"};

std::string metadataValue(const SdrShaderNode& node, const char* key) {
    const SdrTokenMap& metadata = node.GetMetadata();
    const auto found = metadata.find(TfToken(key));
    return found == metadata.end() ? std::string() : found->second;
}

bool isTrue(const std::string& value) { return !value.empty() && value != "0" && value != "false" && value != "False"; }

// What differs between a function's typed versions: ND_add_color3 is add's "color3",
// and UsdPrimvarReader_float2 UsdPrimvarReader's "float2".
std::string variantOf(const std::string& name, const std::string& function) {
    std::string variant;
    const std::string marker = "_" + function + "_";
    if (name.compare(0, function.size() + 1, function + "_") == 0) {
        variant = name.substr(function.size() + 1);
    } else if (const std::size_t found = name.find(marker); found != std::string::npos) {
        variant = name.substr(found + marker.size());
    }
    // Without a version at its end: ND_gltf_normalmap_vector3_1_0 is the "vector3" one.
    for (;;) {
        std::size_t digits = variant.size();
        while (digits > 0 && std::isdigit(static_cast<unsigned char>(variant[digits - 1]))) --digits;
        if (digits == variant.size() || (digits > 0 && variant[digits - 1] != '_')) break;
        variant.erase(digits > 0 ? digits - 1 : 0);
    }
    return variant;
}

// "*" at a pattern's end stands for whatever follows.
bool matchesAny(const std::vector<std::string>& patterns, const std::string& identifier) {
    return std::any_of(patterns.begin(), patterns.end(), [&identifier](const std::string& pattern) {
        if (!pattern.empty() && pattern.back() == '*') return identifier.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
        return pattern == identifier;
    });
}

// A profile's group for a node that says none: its identifier's in nodeGroups, else the
// longest "Prefix*" there that it starts with.
std::string profileGroup(const RendererProfile& profile, const std::string& identifier) {
    if (const auto found = profile.nodeGroups.find(identifier); found != profile.nodeGroups.end()) return found->second;
    std::string group;
    std::size_t longest = 0;
    for (const auto& [pattern, name] : profile.nodeGroups) {
        if (pattern.empty() || pattern.back() != '*' || pattern.size() - 1 < longest) continue;
        if (identifier.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0) {
            group = name;
            longest = pattern.size() - 1;
        }
    }
    return group;
}

// A name of USD's own, which stays as it's written: UsdPreviewSurface, UsdPrimvarReader_float2.
bool isUsdName(const std::string& name) {
    return name.size() > 3 && name.compare(0, 3, "Usd") == 0 && std::isupper(static_cast<unsigned char>(name[3]));
}

// How a word of a name reads where a capital letter doesn't do: an abbreviation, a
// color space, or one of MaterialX's names that are several words written as one.
// A word that isn't here gets its capital letter, and still reads as itself.
const std::map<std::string, const char*>& wordNames() {
    static const std::map<std::string, const char*> names = {
        // Abbreviations.
        {"aov", "AOV"},
        {"bsdf", "BSDF"},
        {"ci", "Ci"},
        {"edf", "EDF"},
        {"gltf", "glTF"},
        {"hsv", "HSV"},
        {"ior", "IOR"},
        {"npr", "NPR"},
        {"openpbr", "OpenPBR"},
        {"osl", "OSL"},
        {"pbr", "PBR"},
        {"rgb", "RGB"},
        {"rgba", "RGBA"},
        {"sss", "SSS"},
        {"usd", "USD"},
        {"uv", "UV"},
        {"vdf", "VDF"},
        // Color spaces, in MaterialX's color transforms.
        {"acescg", "ACEScg"},
        {"adobergb", "Adobe RGB"},
        {"ap1", "AP1"},
        {"displayp3", "Display P3"},
        {"g18", "Gamma 1.8"},
        {"g22", "Gamma 2.2"},
        {"lin", "Linear"},
        {"rec709", "Rec.709"},
        {"srgb", "sRGB"},
        // Several words as one.
        {"absval", "Absolute Value"},
        {"cellnoise", "Cell Noise"},
        {"colorcorrect", "Color Correct"},
        {"colorimage", "Color Image"},
        {"colortransform", "Color Transform"},
        {"creatematrix", "Create Matrix"},
        {"crossproduct", "Cross Product"},
        {"disjointover", "Disjoint Over"},
        {"dotproduct", "Dot Product"},
        {"facingratio", "Facing Ratio"},
        {"geomcolor", "Geom Color"},
        {"geompropvalue", "Geom Prop Value"},
        {"geompropvalueuniform", "Geom Prop Value Uniform"},
        {"heighttonormal", "Height to Normal"},
        {"hextiledimage", "Hex Tiled Image"},
        {"hextilednormalmap", "Hex Tiled Normal Map"},
        {"hsvadjust", "HSV Adjust"},
        {"hsvtorgb", "HSV to RGB"},
        {"ifequal", "If Equal"},
        {"ifgreater", "If Greater"},
        {"ifgreatereq", "If Greater or Equal"},
        {"invertmatrix", "Invert Matrix"},
        {"latlongimage", "Lat-Long Image"},
        {"normalmap", "Normal Map"},
        {"premult", "Premultiply"},
        {"ramplr", "Ramp Left-Right"},
        {"ramptb", "Ramp Top-Bottom"},
        {"randomcolor", "Random Color"},
        {"randomfloat", "Random Float"},
        {"rgbtohsv", "RGB to HSV"},
        {"safepower", "Safe Power"},
        {"splitlr", "Split Left-Right"},
        {"splittb", "Split Top-Bottom"},
        {"surfacematerial", "Surface Material"},
        {"texcoord", "Texture Coordinate"},
        {"tiledcircles", "Tiled Circles"},
        {"tiledcloverleafs", "Tiled Cloverleafs"},
        {"tiledhexagons", "Tiled Hexagons"},
        {"tiledimage", "Tiled Image"},
        {"transformmatrix", "Transform Matrix"},
        {"transformnormal", "Transform Normal"},
        {"transformpoint", "Transform Point"},
        {"transformvector", "Transform Vector"},
        {"trianglewave", "Triangle Wave"},
        {"triplanarprojection", "Triplanar Projection"},
        {"unifiednoise", "Unified Noise"},
        {"unpremult", "Unpremultiply"},
        {"viewdirection", "View Direction"},
        {"volumematerial", "Volume Material"},
        {"worleynoise", "Worley Noise"},
    };
    return names;
}

std::string displayWord(const std::string& word, bool first) {
    // A word with a capital letter is somebody's name for it: LamaAdd, OmniPBR, "AOV".
    if (std::any_of(word.begin(), word.end(), [](unsigned char c) { return std::isupper(c) != 0; })) return word;
    // A dimension at its end: "noise2d" is "Noise 2D".
    std::string base = word;
    std::string dimension;
    if (word.size() > 2 && (word.compare(word.size() - 2, 2, "2d") == 0 || word.compare(word.size() - 2, 2, "3d") == 0)) {
        dimension = word[word.size() - 2] == '2' ? " 2D" : " 3D";
        base.erase(base.size() - 2);
    }
    if (const auto found = wordNames().find(base); found != wordNames().end()) return found->second + dimension;
    static const std::set<std::string> small = {"to", "from", "of", "or", "and", "by"};
    if (first || small.count(base) == 0) base[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(base[0])));
    return base + dimension;
}

bool lessNoCase(const std::string& a, const std::string& b) {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                        [](unsigned char x, unsigned char y) { return std::tolower(x) < std::tolower(y); });
}

bool distinctLeaves(const std::vector<ShaderNodeInfo>& nodes) {
    std::set<std::string> seen;
    return std::all_of(nodes.begin(), nodes.end(),
                       [&seen](const ShaderNodeInfo& node) { return !node.leafName.empty() && seen.insert(node.leafName).second; });
}

// Beside its function's other versions, a node reads as what tells it from them.
void nameLeaves(std::vector<ShaderNodeInfo>& nodes) {
    if (nodes.size() < 2) return;  // alone, as its label
    for (ShaderNodeInfo& node : nodes) node.leafName = node.variant;
    if (distinctLeaves(nodes)) return;
    // Identifiers that don't hold their function, as ND_lama_add_bsdf doesn't LamaAdd:
    // what follows the part they share, from a "_" or ":" on.
    const std::string& first = nodes.front().identifier;
    std::size_t shared = first.size();
    for (const ShaderNodeInfo& node : nodes) {
        std::size_t same = 0;
        while (same < shared && same < node.identifier.size() && node.identifier[same] == first[same]) ++same;
        shared = same;
    }
    while (shared > 0 && first[shared - 1] != '_' && first[shared - 1] != ':') --shared;
    for (ShaderNodeInfo& node : nodes) node.leafName = node.identifier.substr(shared);
    if (distinctLeaves(nodes)) return;
    for (ShaderNodeInfo& node : nodes) node.leafName = node.identifier;
}

std::string displayContext(std::string context) {
    if (!context.empty()) context[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(context[0])));
    return context;
}

// Into `parent`, a group's nodes when they're only one: a level holding one thing is no use.
void addGroup(ShaderNodeGroup& parent, ShaderNodeGroup group) {
    if (group.groups.empty() && group.nodes.size() == 1) {
        parent.nodes.push_back(std::move(group.nodes.front()));
    } else {
        parent.groups.push_back(std::move(group));
    }
}

// Whatever the case: "glTF PBR" is among the g's.
void sortLevel(ShaderNodeGroup& group) {
    std::sort(group.groups.begin(), group.groups.end(),
              [](const ShaderNodeGroup& a, const ShaderNodeGroup& b) { return lessNoCase(a.name, b.name); });
    std::sort(group.nodes.begin(), group.nodes.end(), [](const ShaderNodeInfo& a, const ShaderNodeInfo& b) {
        if (lessNoCase(a.leafName, b.leafName)) return true;
        return !lessNoCase(b.leafName, a.leafName) && a.identifier < b.identifier;
    });
}
}  // namespace

std::string shaderDisplayName(const std::string& name) {
    if (isUsdName(name)) return name;
    std::string shown;
    std::size_t start = 0;
    while (start < name.size()) {
        std::size_t end = name.find_first_of("_ ", start);
        if (end == std::string::npos) end = name.size();
        if (end > start) {
            const std::string word = displayWord(name.substr(start, end - start), shown.empty());
            if (!shown.empty()) shown += ' ';
            shown += word;
        }
        start = end + 1;
    }
    return shown.empty() ? name : shown;
}

RendererProfile arnoldRendererProfile() {
    RendererProfile profile;
    profile.shadingSystem = "arnold";
    profile.displayName = "Arnold";
    profile.terminalPrefix = "arnold";
    profile.defaultSurfaceNode = "arnold:standard_surface";
    profile.terminals = {"surface", "displacement", "volume"};
    profile.groupMetadata = "category";
    profile.hiddenGroups = {"Light Filter"};
    // Imagers and operators are in the registry as shaders are, and have no category.
    profile.hiddenNodes = {"arnold:imager_*", "arnold:materialx", "arnold:merge", "arnold:set_parameter",
                           "arnold:disable", "arnold:switch_operator", "arnold:set_transform", "arnold:collection",
                           "arnold:include_graph", "arnold:string_replace"};
    // The shaders that have none.
    profile.nodeGroups = {{"arnold:ramp_float", "Texture"}, {"arnold:ramp_rgb", "Texture"}, {"arnold:cryptomatte", "AOV"}, {"arnold:osl", "Utility"}};
    return profile;
}

RendererProfile renderManRendererProfile() {
    RendererProfile profile;
    profile.shadingSystem = "RmanCpp";
    profile.displayName = "RenderMan";
    profile.terminalPrefix = "ri";
    profile.defaultSurfaceNode = "PxrSurface";
    profile.terminals = {"surface", "displacement", "volume"};
    profile.moreSystems = {"OSL"};
    profile.contextNames = {{"OSL", "pattern"}};
    profile.unnamedOutput = "out";
    // Cameras, and hdPrman's own shaders for USD's preview nodes and MaterialX's.
    profile.hiddenContexts = {"projection"};
    profile.hiddenNodes = {"Usd*", "DisplacementParameters", "StandardSurfaceParameters", "MaterialXSeparate2",
                           "SphericalHarmonicsToColor"};
    // "rendernode/RenderMan/pattern/texture": its last part, "texture".
    profile.groupMetadata = "rfm_classification";
    // The bxdfs and the C++ patterns have none.
    profile.nodeGroups = {{"Lama*", "Lama"}, {"MaterialX*", "MaterialX"}, {"Pxr*", "Pxr"}, {"PxrBakePointCloud", "bake"}, {"PxrBakeTexture", "bake"}, {"PxrSeExpr", "utility"}, {"aaOceanPrmanShader", "texture"}};
    return profile;
}

RendererProfile moonrayRendererProfile() {
    RendererProfile profile;
    profile.shadingSystem = "moonrayClass";
    profile.displayName = "MoonRay";
    profile.terminalPrefix = "moonray";
    profile.defaultSurfaceNode = "DwaBaseMaterial";
    profile.terminals = {"surface", "displacement", "volume"};
    // What isn't a shader, from a MOONRAY_CLASS_PATH with all of MoonRay's classes. The pack
    // has only the shaders.
    profile.hiddenContexts = {"Camera", "DisplayFilter", "Geometry", "GeometrySet", "Joint", "LightFilterSet", "LightSet", "Metadata",
                              "RenderOutput", "SceneObject", "ShadowReceiverSet", "ShadowSet", "TraceSet", "UserData"};
    // MoonRay's copies of USD's preview nodes (by the same names), its tests', and a base class.
    profile.hiddenNodes = {"Usd*", "Test*", "BaseVolume"};
    static const std::vector<std::pair<const char*, std::vector<const char*>>> groups = {
        {"Texture",
         {"AttributeMap", "ImageMap", "ProjectCameraMap", "ProjectCameraMap_v2", "ProjectCylindricalMap",
          "ProjectPlanarMap", "ProjectSphericalMap", "ProjectTriplanarMap", "ProjectTriplanarMap_v2",
          "ProjectTriplanarUdimMap", "UVTransformMap", "OpenVdbMap", "OpenVdbMap_v2"}},
        {"Noise",
         {"NoiseMap_v2", "NoiseWorleyMap_v2", "NoiseWorleyMap_v3", "RandomMap"}},
        {"Pattern",
         {"CheckerboardMap", "GradientMap", "RampMap", "WireframeMap", "ToonMap"}},
        {"Color",
         {"ColorCorrectContrastMap", "ColorCorrectGainOffsetMap", "ColorCorrectGammaMap", "ColorCorrectHsvMap",
          "ColorCorrectHueShiftMap", "ColorCorrectLegacyMap", "ColorCorrectMap", "ColorCorrectSaturationMap",
          "ColorCorrectTMIMap", "ConstantColorMap", "HsvToRgbMap", "RgbToHsvMap", "RgbToLabMap"}},
        {"Math",
         {"BlendMap", "ClampMap", "ConstantScalarMap", "FloatToRgbMap", "LayerMap", "LayerMap_v2", "ListMap",
          "MultiChannelToFloatMap", "NormalToRgbMap", "OpMap", "OpSqrtMap", "RemapMap", "RgbToFloatMap",
          "SwitchColorMap", "SwitchFloatMap"}},
        {"Geometry",
         {"AxisAngleMap", "CurvatureMap", "DeformationMap", "DirectionalMap", "TransformNormalMap",
          "TransformSpaceMap", "TwoSidedMap"}},
        {"Hair",
         {"HairColorPresetsMap", "HairColumnMap", "HairMap", "HairColorCorrectMaterial", "HairDiffuseMaterial",
          "HairLayerMaterial", "HairMaterial_v3", "HairToonMaterial"}},
        {"Normal",
         {"CombineNormalMap", "DistortNormalMap", "ImageNormalMap", "ProjectCameraNormalMap", "ProjectPlanarNormalMap",
          "ProjectTriplanarNormalMap", "ProjectTriplanarNormalMap_v2", "RandomNormalMap", "RgbToNormalMap",
          "SwitchNormalMap"}},
        {"Utility",
         {"DebugMap", "ExtraAovMap", "LODMap"}},
        {"Material",
         {"DwaBaseMaterial", "DwaEmissiveMaterial", "DwaFabricMaterial", "DwaMetalMaterial", "DwaRefractiveMaterial",
          "DwaSkinMaterial", "DwaSolidDielectricMaterial", "DwaToonMaterial", "DwaVelvetMaterial_v2"}},
        {"Layering",
         {"DwaAdjustMaterial", "DwaColorCorrectMaterial", "DwaLayerMaterial", "DwaMixMaterial", "DwaSwitchMaterial",
          "DwaTwoSidedMaterial", "RaySwitchMaterial", "SwitchMaterial"}},
    };
    for (const auto& [group, nodes] : groups) {
        for (const char* node : nodes) profile.nodeGroups[node] = group;
    }
    return profile;
}

bool enableMoonray() {
    if (!PlugRegistry::GetInstance().GetPluginWithName("moonrayShaderParser")) return false;
    ShaderNodeCatalog::instance().setProfile(moonrayRendererProfile());
    return true;
}

int registerShaderDefinitions(const std::string& file, const std::string& shadingSystem) {
    const SdfLayerRefPtr layer = SdfLayer::FindOrOpen(file);
    if (!layer) return 0;
    const std::string uri = layer->GetRealPath().empty() ? file : layer->GetRealPath();
    SdrRegistry& registry = SdrRegistry::GetInstance();
    const SdrIdentifierVec known = registry.GetShaderNodeIdentifiers();
    const std::set<TfToken> had(known.begin(), known.end());
    const std::string prefix = shadingSystem + ":";
    std::vector<TfToken> added;
    for (const SdfPrimSpecHandle& prim : layer->GetRootPrims()) {
        if (prim->GetTypeName() != TfToken("Shader")) continue;
        const SdfAttributeSpecHandle id = layer->GetAttributeAtPath(prim->GetPath().AppendProperty(UsdShadeTokens->infoId));
        if (!id || !id->GetDefaultValue().IsHolding<TfToken>()) continue;
        const TfToken identifier = id->GetDefaultValue().UncheckedGet<TfToken>();
        if (!TfStringStartsWith(identifier.GetString(), prefix) || had.count(identifier)) continue;
        // The prim name as the subIdentifier: without it USD's parser looks for a prim named
        // after the identifier, which "cycles:..." can't be, and the node is invalid.
        registry.AddDiscoveryResult(SdrShaderNodeDiscoveryResult(identifier, SdrVersion().GetAsDefault(), prim->GetName(), TfToken(),
                                                                 TfToken("usda"), TfToken(shadingSystem), uri, uri, std::string(),
                                                                 SdrTokenMap(), std::string(), TfToken(prim->GetName())));
        added.push_back(identifier);
    }
    // Parsed now, where the warning each gives the first time is dropped; Sdr keeps them.
    TfDiagnosticTrap trap;
    for (const TfToken& identifier : added) registry.GetShaderNodeByIdentifier(identifier);
    const std::string invalid = "Invalid prim name '" + prefix;
    trap.EraseMatching([&invalid](const TfDiagnosticBase& diagnostic) { return TfStringStartsWith(diagnostic.GetCommentary(), invalid); });
    return static_cast<int>(added.size());
}

std::string defaultSurfaceIdentifier(const RendererProfile& profile) {
    SdrRegistry& registry = SdrRegistry::GetInstance();
    if (!profile.defaultSurfaceNode.empty() && registry.GetShaderNodeByIdentifier(TfToken(profile.defaultSurfaceNode))) {
        return profile.defaultSurfaceNode;
    }
    if (profile.shadingSystem != "mdl") return std::string();
    // MDL's default names a module, ::OmniPBR's OmniPBR, which needn't be on this machine
    // (docs/done/MATERIAL_EDITOR.md §6, question 7).
    if (!profile.defaultSurfaceNode.empty()) {
        const std::string identifier = MdlCatalog::instance().identifierOf("::" + profile.defaultSurfaceNode, profile.defaultSurfaceNode);
        if (!identifier.empty()) return identifier;
    }
    for (const ShaderNodeInfo& node : ShaderNodeCatalog::instance().nodes()) {
        if (node.shadingSystem == "mdl" && node.context == "surface") return node.identifier;
    }
    return std::string();
}

RendererProfile cyclesRendererProfile() {
    RendererProfile profile;
    profile.shadingSystem = "cycles";
    profile.displayName = "Cycles";
    profile.terminalPrefix = "cycles";
    profile.defaultSurfaceNode = "cycles:principled_bsdf";
    profile.terminals = {"surface", "displacement", "volume"};
    // The world's and lights' shaders, which a material on a prim can't use; and the old
    // MixRGB, which mix_color, mix_float and mix_vector replace, as in Blender.
    profile.hiddenNodes = {"cycles:background_shader", "cycles:ies_light", "cycles:aov_output", "cycles:mix"};
    profile.convertsTypes = true;
    return profile;
}

int enableCyclesNodes(const std::string& file) {
    const int added = registerShaderDefinitions(file, "cycles");
    // Its profile even when the nodes were registered before (a second call): it may have
    // been removed since. Setting it tells the palettes.
    ShaderNodeCatalog::instance().setProfile(cyclesRendererProfile());
    return added;
}

bool enableCycles() {
    const PlugPluginPtr plugin = PlugRegistry::GetInstance().GetPluginWithName("hdCycles");
    if (!plugin) return false;
    const std::string file = TfStringCatPaths(plugin->GetResourcePath(), "cycles_shaders.usda");
    if (!TfIsFile(file)) {
        USDCC_LOG_INFO("usdcc.usd",
                       "Cycles renders, but its pack has no shader nodes for the Material Editor ({} is missing): "
                       "an older pack",
                       file);
        return false;
    }
    const int added = enableCyclesNodes(file);
    USDCC_LOG_INFO("usdcc.usd", "{} Cycles shader nodes for the Material Editor from {}", added, file);
    return true;
}

namespace {
// What Cycles converts between (docs/done/CYCLES_NODES.md §4.3).
bool convertibleType(const SdfValueTypeName& type) {
    if (!type || type.IsArray()) return false;
    const TfType value = type.GetType();
    return value == TfType::Find<bool>() || value == TfType::Find<int>() || value == TfType::Find<float>() ||
           value == TfType::Find<GfVec2f>() || value == TfType::Find<GfVec3f>();
}
}  // namespace

bool shaderTypesConnect(const SdfValueTypeName& receiver, const SdfValueTypeName& source, const std::string& shadingSystem) {
    if (!receiver || !source) return false;
    if (receiver.GetType() == source.GetType()) return true;
    if (shadingSystem.empty()) return false;
    const RendererProfile* profile = ShaderNodeCatalog::instance().profile(shadingSystem);
    return profile && profile->convertsTypes && convertibleType(receiver) && convertibleType(source);
}

std::string nativeTypeOf(const SdrShaderProperty& property) {
    const SdrTokenMap& metadata = property.GetMetadata();
    const auto found = metadata.find(TfToken("mdlType"));
    return found == metadata.end() ? std::string() : found->second;
}

bool nativeTypesConnect(const std::string& receiver, const std::string& source) {
    if (receiver.empty() || source.empty()) return true;
    const auto bare = [](const std::string& type) {
        const std::size_t colon = type.rfind("::");
        return colon == std::string::npos ? type : type.substr(colon + 2);
    };
    return bare(receiver) == bare(source);
}

// Nodes defined in .usda, such as USD's preview ones, say "usda" for their context, and
// usdShade's parser writes that over a "context" in their sdrMetadata. So usdcc's own
// definitions (MDL's, Cycles') say theirs as "usdccContext"; for the others, their outputs
// say what they are.
std::string shaderContextOf(const SdrShaderNode& node) {
    const std::string context = node.GetContext().GetString();
    if (context != "usda" && !context.empty()) return context;
    if (std::string said = metadataValue(node, "usdccContext"); !said.empty()) return said;
    if (std::string said = metadataValue(node, "context"); !said.empty() && said != "usda") return said;
    // In this order: UsdPreviewSurface has a displacement output too.
    const SdrTokenVec& outputs = node.GetShaderOutputNames();
    for (const char* kind : {"surface", "displacement", "volume"}) {
        if (std::find(outputs.begin(), outputs.end(), TfToken(kind)) != outputs.end()) return kind;
    }
    return "pattern";
}

namespace {
// Whether the .mtlx that defines a node marks it as the version to use. Nothing if
// it can't be read, or isn't MaterialX.
std::optional<bool> saysDefaultVersion(const SdrShaderNode& node) {
    std::ifstream stream(node.GetResolvedDefinitionURI());
    if (!stream) return std::nullopt;
    std::stringstream text;
    text << stream.rdbuf();
    const std::string xml = text.str();
    const std::size_t at = xml.find("name=\"" + node.GetIdentifier().GetString() + "\"");
    if (at == std::string::npos) return std::nullopt;
    const std::size_t open = xml.rfind('<', at);
    const std::size_t close = xml.find('>', at);
    if (open == std::string::npos || close == std::string::npos || xml.compare(open, 8, "<nodedef") != 0) return std::nullopt;
    return xml.substr(open, close - open).find("isdefaultversion=\"true\"") != std::string::npos;
}
}  // namespace

// usdMtlx reads a version of two parts and not of three, so standard_surface's
// "1.0.0" and "1.0.1" both reach Sdr with no version at all, and both as the one to
// use. They share a name there, which is how versions of one node are found; which
// of them is current, their .mtlx says.
bool isSupersededShaderNode(const SdrShaderNode& node) {
    if (node.GetShaderVersion()) return false;  // Sdr knows, and says
    const std::string& name = node.GetName();
    const TfToken& identifier = node.GetIdentifier();
    std::vector<SdrShaderNodeConstPtr> others;
    for (SdrShaderNodeConstPtr other : SdrRegistry::GetInstance().GetShaderNodesByName(name, SdrVersionFilterAllVersions)) {
        if (other && other->GetShadingSystem() == node.GetShadingSystem() && other->GetIdentifier() != identifier) others.push_back(other);
    }
    if (others.empty()) return false;
    const std::optional<bool> isDefault = saysDefaultVersion(node);
    if (isDefault && *isDefault) return false;
    if (isDefault) {
        for (SdrShaderNodeConstPtr other : others) {
            if (saysDefaultVersion(*other).value_or(false)) return true;
        }
    }
    // Nothing says: the one the versions are named after is the one to use.
    return identifier != name && std::any_of(others.begin(), others.end(), [&name](SdrShaderNodeConstPtr other) { return other->GetIdentifier() == name; });
}

ShaderNodeCatalog& ShaderNodeCatalog::instance() {
    static ShaderNodeCatalog catalog;
    return catalog;
}

ShaderNodeCatalog::ShaderNodeCatalog() {
    setProfile({"glslfx", "USD Preview", "", "", "UsdPreviewSurface", {"surface", "displacement"}, {}});
    setProfile({"mtlx", "MaterialX", "", "mtlx", "ND_standard_surface_surfaceshader", {"surface"}, {}});
    setProfile({"mdl", "MDL", "", "mdl", "OmniPBR", {"surface", "displacement", "volume"}, {}});
}

void ShaderNodeCatalog::setProfile(RendererProfile profile) {
    std::string system = profile.shadingSystem;
    m_profiles[std::move(system)] = std::move(profile);
    notifyChanged();
}

bool ShaderNodeCatalog::removeProfile(const std::string& shadingSystem) {
    const bool removed = m_profiles.erase(shadingSystem) > 0;
    if (removed) notifyChanged();
    return removed;
}

int ShaderNodeCatalog::subscribe(std::function<void()> changed) {
    const int id = m_nextListener++;
    m_listeners[id] = std::move(changed);
    return id;
}

void ShaderNodeCatalog::unsubscribe(int id) { m_listeners.erase(id); }

void ShaderNodeCatalog::notifyChanged() {
    // A copy: a listener may unsubscribe, or subscribe another.
    const std::map<int, std::function<void()>> listeners = m_listeners;
    for (const auto& [id, changed] : listeners) {
        if (m_listeners.count(id)) changed();
    }
}

const RendererProfile* ShaderNodeCatalog::profile(const std::string& shadingSystem) const {
    const auto found = m_profiles.find(shadingSystem);
    if (found != m_profiles.end()) return &found->second;
    for (const auto& [system, owner] : m_profiles) {
        if (std::find(owner.moreSystems.begin(), owner.moreSystems.end(), shadingSystem) != owner.moreSystems.end()) return &owner;
    }
    return nullptr;
}

std::vector<RendererProfile> ShaderNodeCatalog::profiles() const {
    std::vector<RendererProfile> all;
    for (const auto& [system, profile] : m_profiles) all.push_back(profile);
    return all;
}

ShaderNodeInfo ShaderNodeCatalog::describe(const SdrShaderNode& node) const {
    ShaderNodeInfo info;
    info.identifier = node.GetIdentifier().GetString();
    const std::string name = node.GetName().empty() ? info.identifier : node.GetName();
    info.shadingSystem = node.GetShadingSystem().GetString();
    const RendererProfile* owner = profile(info.shadingSystem);
    info.context = shaderContextOf(node);
    if (owner) {
        if (const auto listed = owner->contextNames.find(info.context); listed != owner->contextNames.end()) info.context = listed->second;
    }
    info.function = node.GetFunction().GetString();
    if (info.function.empty()) info.function = name;
    // Sdr's label is the bare name again for MaterialX, and nothing for Arnold and
    // USD's own nodes. One that says more is kept; else the name, made to read.
    info.label = node.GetLabel().GetString();
    if (info.label.empty()) info.label = metadataValue(node, "ui.name");  // Arnold's "OpenPBR Surface"
    if (info.label.empty() || info.label == info.function || info.label == name || info.label == info.identifier) {
        info.label = shaderDisplayName(info.label.empty() ? name : info.label);
    }
    // From the name: an old version's identifier ends in its version, as ND_UsdUVTexture_23 does.
    info.variant = variantOf(name, info.function);
    info.leafName = info.label;
    info.help = node.GetHelp();

    // The metadata, not GetRole(), which falls back to the node's name. Of a path
    // (RenderMan's "rendernode/RenderMan/pattern/texture"), its last part.
    info.group = metadataValue(node, owner && !owner->groupMetadata.empty() ? owner->groupMetadata.c_str() : "role");
    if (const std::size_t slash = info.group.rfind('/'); slash != std::string::npos) info.group.erase(0, slash + 1);
    if (info.group.empty() && owner) info.group = profileGroup(*owner, info.identifier);
    if (info.group.empty()) info.group = kOtherGroup;

    info.hidden = std::find(kHiddenContexts.begin(), kHiddenContexts.end(), info.context) != kHiddenContexts.end() ||
                  (owner && std::find(owner->hiddenContexts.begin(), owner->hiddenContexts.end(), info.context) != owner->hiddenContexts.end()) ||
                  (owner && std::find(owner->hiddenGroups.begin(), owner->hiddenGroups.end(), info.group) != owner->hiddenGroups.end()) ||
                  (owner && matchesAny(owner->hiddenNodes, info.identifier)) ||
                  // One of a profile's other systems' that its own has too: RenderMan's
                  // OSL PxrDisplace beside its C++ one.
                  (owner && info.shadingSystem != owner->shadingSystem &&
                   SdrRegistry::GetInstance().GetShaderNodeByIdentifierAndType(TfToken(info.identifier), TfToken(owner->shadingSystem))) ||
                  isTrue(metadataValue(node, "hide")) || isTrue(metadataValue(node, "usd.hide")) ||
                  // Kept for old files, as Arnold's "standard" is, and not to start with.
                  isTrue(metadataValue(node, "deprecated")) ||
                  // usdHydra's old nodes, kept for old files, some with no outputs at all.
                  (info.shadingSystem == "glslfx" && info.identifier.rfind("Hw", 0) == 0);
    return info;
}

std::vector<ShaderNodeInfo> ShaderNodeCatalog::allNodes() const {
    std::vector<ShaderNodeInfo> all;
    for (SdrShaderNodeConstPtr node : SdrRegistry::GetInstance().GetAllShaderNodes()) {
        // MaterialX can define several versions of a node, of which the default is the one to use.
        const SdrVersion version = node->GetShaderVersion();
        if (version && !version.IsDefault()) continue;
        if (isSupersededShaderNode(*node)) continue;
        all.push_back(describe(*node));
    }
    std::sort(all.begin(), all.end(), [](const ShaderNodeInfo& a, const ShaderNodeInfo& b) {
        return a.shadingSystem != b.shadingSystem ? a.shadingSystem < b.shadingSystem : a.identifier < b.identifier;
    });
    return all;
}

std::vector<ShaderNodeInfo> ShaderNodeCatalog::nodes() const {
    std::vector<ShaderNodeInfo> shown = allNodes();
    shown.erase(std::remove_if(shown.begin(), shown.end(), [](const ShaderNodeInfo& info) { return info.hidden; }), shown.end());
    return shown;
}

std::vector<ShaderNodeGroup> ShaderNodeCatalog::tree(const std::vector<std::string>& systems) const {
    // System → context → group → function → nodes.
    std::map<std::string, std::map<std::string, std::map<std::string, std::map<std::string, std::vector<ShaderNodeInfo>>>>> levels;
    for (ShaderNodeInfo& info : nodes()) {
        if (!systems.empty() && std::find(systems.begin(), systems.end(), info.shadingSystem) == systems.end()) continue;
        // Under the profile's own system, with those of its other systems.
        const RendererProfile* owner = profile(info.shadingSystem);
        const std::string listed = owner ? owner->shadingSystem : info.shadingSystem;
        levels[listed][info.context][info.group][info.function].push_back(std::move(info));
    }

    std::vector<ShaderNodeGroup> roots;
    for (auto& [system, contexts] : levels) {
        ShaderNodeGroup root;
        const RendererProfile* owner = profile(system);
        root.name = owner ? owner->displayName : system;
        // A context that holds all there is says nothing: Arnold's nodes are all "arnold".
        const bool oneContext = contexts.size() == 1;
        for (auto& [context, groups] : contexts) {
            ShaderNodeGroup contextGroup;
            contextGroup.name = displayContext(context);
            for (auto& [group, functions] : groups) {
                ShaderNodeGroup groupLevel;
                groupLevel.name = shaderDisplayName(group);
                for (auto& [function, versions] : functions) {
                    ShaderNodeGroup functionLevel;
                    functionLevel.name = shaderDisplayName(function);
                    functionLevel.nodes = std::move(versions);
                    nameLeaves(functionLevel.nodes);
                    sortLevel(functionLevel);
                    addGroup(groupLevel, std::move(functionLevel));
                }
                sortLevel(groupLevel);
                addGroup(contextGroup, std::move(groupLevel));
            }
            sortLevel(contextGroup);
            if (oneContext) {
                root.groups = std::move(contextGroup.groups);
                root.nodes = std::move(contextGroup.nodes);
            } else {
                root.groups.push_back(std::move(contextGroup));
            }
        }
        sortLevel(root);
        roots.push_back(std::move(root));
    }
    std::sort(roots.begin(), roots.end(), [](const ShaderNodeGroup& a, const ShaderNodeGroup& b) { return a.name < b.name; });
    return roots;
}

SdrShaderNodeConstPtr ShaderNodeCatalog::definitionOf(const UsdShadeShader& shader) {
    if (!shader) return nullptr;
    TfToken id;
    if (shader.GetShaderId(&id) && !id.IsEmpty()) {
        return SdrRegistry::GetInstance().GetShaderNodeByIdentifier(id);
    }
    // MDL by its module and subIdentifier, through our own parser (§3.5), before any MDL
    // parser plugin (Gatling's) below, so its labels and pages are the same either way.
    const std::vector<std::string> sourceTypes = shader.GetSourceTypes();
    if (std::find(sourceTypes.begin(), sourceTypes.end(), "mdl") != sourceTypes.end()) {
        if (SdrShaderNodeConstPtr node = MdlCatalog::instance().definitionFor(shader)) return node;
    }
    for (const std::string& system : sourceTypes) {
        if (SdrShaderNodeConstPtr node = shader.GetShaderNodeForSourceType(TfToken(system))) return node;
    }
    return nullptr;
}

RenderDelegateShading renderDelegateShading(const std::string& rendererPluginId) {
    // Kept: a delegate says the same each time, and some take a while to make.
    static std::map<std::string, RenderDelegateShading> cache;
    if (const auto found = cache.find(rendererPluginId); found != cache.end()) return found->second;
    const TfToken pluginId(rendererPluginId);
    if (exclusiveRendererInUse(pluginId)) {
        // One made to ask would end the one in use (exclusive_renderers.h). Nothing, and not
        // kept: asked again once that one is gone.
        USDCC_LOG_DEBUG("usdcc.viewport", "Shading systems of {} not read: one of its renderer is in use", rendererPluginId);
        return {};
    }
    RenderDelegateShading shading;
    // From the plugin itself: the registry's own CreateRenderDelegate() first asks whether
    // the plugin can render here, which takes a GPU, and two lists don't.
    HdRendererPluginHandle plugin = HdRendererPluginRegistry::GetInstance().GetOrCreateRendererPlugin(pluginId);
    if (plugin) {
        if (HdRenderDelegate* delegate = plugin->CreateRenderDelegate()) {
            for (const TfToken& system : delegate->GetShaderSourceTypes()) shading.shadingSystems.push_back(system.GetString());
            for (const TfToken& context : delegate->GetMaterialRenderContexts()) {
                shading.materialContexts.push_back(context.GetString());
            }
            plugin->DeleteRenderDelegate(delegate);
        }
    }
    cache.emplace(rendererPluginId, shading);
    return shading;
}

}  // namespace usdcc::usd
