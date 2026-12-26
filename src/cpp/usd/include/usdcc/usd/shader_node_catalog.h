#pragma once

#include <pxr/pxr.h>
#include <pxr/usd/sdf/valueTypeName.h>
#include <pxr/usd/sdr/declare.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
class UsdShadeShader;
PXR_NAMESPACE_CLOSE_SCOPE

namespace usdcc::usd {

// One shader node definition, as the Material Editor's palette shows it.
struct ShaderNodeInfo {
    std::string identifier;
    std::string label;          // never empty, and made to read: "Open PBR Surface" for open_pbr_surface
    std::string shadingSystem;  // "glslfx", "mtlx", "arnold", ...
    std::string context;        // "surface", "pattern", ...: never Sdr's "usda"
    std::string group;          // its role, or what its profile groups by, or "Other"
    std::string function;       // what's the same across a node's typed versions: "add"
    std::string variant;        // what differs: "color3" for ND_add_color3; else empty
    std::string leafName;       // what a palette leaf reads: its label, or in tree(), beside
                                // its function's other versions, what tells them apart
    std::string help;
    bool hidden = false;        // not for a palette: a light, an old usdHydra node, deprecated, or marked hidden
};

// How the editor treats a shading system. Plugins can add their own.
struct RendererProfile {
    std::string shadingSystem;
    std::string displayName;
    std::string icon;                 // an image path; may be empty
    std::string terminalPrefix;       // "" for outputs:surface, "mtlx" for outputs:mtlx:surface
    std::string defaultSurfaceNode;   // what "New Material" creates
    std::vector<std::string> terminals;       // what "New Material" connects: "surface", ...
    std::vector<std::string> hiddenContexts;  // beyond the ones hidden for everybody
    std::string groupMetadata;                // what groups its nodes, where that isn't "role": Arnold's "category"
    std::vector<std::string> hiddenGroups;    // groups of what aren't shaders: Arnold's "Light Filter"
    std::vector<std::string> hiddenNodes;     // identifiers, or with a "*" at the end, what they start with
    std::map<std::string, std::string> nodeGroups;  // identifier → group, for nodes that say none
    // Whether the renderer converts between value types where a connection needs it, as
    // Cycles does (a float into a color): the editor then connects bool, int, float,
    // float2 and the three-float types to each other between this system's nodes
    // (shaderTypesConnect(), docs/done/CYCLES_NODES.md §4.3).
    bool convertsTypes = false;
    // Other shading systems listed as this one's, under its name: RenderMan's OSL
    // patterns beside its RmanCpp bxdfs. profile() finds it by these too. A node of one
    // of them that the profile's own system also has, by its identifier, isn't listed.
    std::vector<std::string> moreSystems;
    // A context listed as another: RenderMan's OSL nodes say "OSL", and are patterns.
    std::map<std::string, std::string> contextNames;
    // The output its nodes that declare none connect from, as its scenes have it:
    // RenderMan's bxdfs and displacement, outputs:out. Such a node gets that port
    // (shade_graph.h), and New Material connects it to the surface terminal.
    std::string unnamedOutput;
};

// A level of the palette, from shading system down to a node's typed versions.
// A group holding only one node gives it to its parent, and so does the one
// context of a system that has no other.
struct ShaderNodeGroup {
    std::string name;
    std::vector<ShaderNodeGroup> groups;
    std::vector<ShaderNodeInfo> nodes;
};

// What a render delegate can read (HdRenderDelegate).
struct RenderDelegateShading {
    std::vector<std::string> shadingSystems;
    std::vector<std::string> materialContexts;  // "" is outputs:surface
};

// Which shader nodes exist, from SdrRegistry, grouped for a palette
// (docs/done/MATERIAL_EDITOR.md §3). Qt-free. Reads the registry each time, so that
// definitions registered later are seen.
class ShaderNodeCatalog {
public:
    static ShaderNodeCatalog& instance();

    ShaderNodeCatalog();

    // Replaces any profile for its shading system.
    void setProfile(RendererProfile profile);
    bool removeProfile(const std::string& shadingSystem);
    // Null if there's none, as for a system nothing has described yet.
    const RendererProfile* profile(const std::string& shadingSystem) const;
    std::vector<RendererProfile> profiles() const;

    // Each node's default version, sorted by system, then identifier. Hidden
    // ones are included and marked, so callers can count them.
    std::vector<ShaderNodeInfo> allNodes() const;
    // Without the hidden ones.
    std::vector<ShaderNodeInfo> nodes() const;

    // Shading system → context → group → typed versions, the groups under names
    // made to read (shaderDisplayName()). Only `systems`, if any are given, such
    // as those of a render delegate.
    std::vector<ShaderNodeGroup> tree(const std::vector<std::string>& systems = {}) const;

    // The one way to ask what defines a shader prim: by its info:id, or by its
    // source asset or code. An MDL shader's comes from MdlCatalog, which parses its
    // module the first time (docs/done/MATERIAL_EDITOR.md §3.5). Null if nothing does.
    static PXR_NS::SdrShaderNodeConstPtr definitionOf(const PXR_NS::UsdShadeShader& shader);

    // What shows the catalog, such as a palette, hears through these that it
    // changed: a profile came or went, or definitions were registered (Sdr can't
    // say so, so whoever registers calls notifyChanged()). Main thread only.
    int subscribe(std::function<void()> changed);
    void unsubscribe(int id);
    void notifyChanged();

private:
    ShaderNodeInfo describe(const PXR_NS::SdrShaderNode& node) const;

    std::map<std::string, RendererProfile> m_profiles;
    std::map<int, std::function<void()>> m_listeners;
    int m_nextListener = 1;
};

// A node's context, "surface", "pattern" and so on, never Sdr's "usda" (§3.2). A node
// defined in .usda may say it as "usdccContext" in its sdrMetadata, as Cycles' and MDL's do.
std::string shaderContextOf(const PXR_NS::SdrShaderNode& node);

// Whether it's an old version of a node that Sdr doesn't know to be one, such as
// MaterialX's standard_surface 1.0.0 (§3.2): its .mtlx says another is the default.
// The catalog leaves these out.
bool isSupersededShaderNode(const PXR_NS::SdrShaderNode& node);

// A node's, function's or group's name as a palette shows it (§3.2):
// "open_pbr_surface" is "Open PBR Surface", "heighttonormal" "Height to Normal",
// "procedural2d" "Procedural 2D". USD's own names (UsdPreviewSurface) stay.
std::string shaderDisplayName(const std::string& name);

// What "a new surface" of a system creates (shade_actions::addSurface()): its profile's
// defaultSurfaceNode where Sdr has it; for MDL, OmniPBR where a search folder has it, else
// the first MDL material there is. Empty if there's none: no MDL module was found.
std::string defaultSurfaceIdentifier(const RendererProfile& profile);

// Arnold's profile, which enableArnold() adds (arnold_runtime.h): arnold-usd gives
// its nodes one context and no role, so they group by their "category".
RendererProfile arnoldRendererProfile();

// RenderMan's, which enableRenderMan() adds (prman_runtime.h): its bxdfs and
// displacement (RmanCpp) and its OSL patterns, as one system. The patterns group by
// their rfm_classification, the bxdfs by their names (docs/RENDERMAN.md).
RendererProfile renderManRendererProfile();

// MoonRay's, which enableMoonray() adds where its nodes are (docs/done/MOONRAY.md §5). Its classes
// have no group, so the profile says.
RendererProfile moonrayRendererProfile();

// Adds it if OpenUSD found the plugin that gives Sdr MoonRay's nodes. False without.
bool enableMoonray();

// Gives Sdr the shader nodes of a definitions file written as usdShaders' shaderDefs.usda
// is, one Shader prim each, whose info:id has a "<system>:" prefix, as V-Ray's and
// Cycles' generated ones (docs/done/MATERIAL_EDITOR.md §3.4): the prim name is the
// subIdentifier, the file the URI. Parses them all, dropping the warning each would give
// the first time (USD's parser first tries the identifier as a prim name). Returns how
// many it added: none if the file can't be read, or they were there already. Doesn't
// notify the catalog.
int registerShaderDefinitions(const std::string& file, const std::string& shadingSystem);

// Cycles' profile (docs/done/CYCLES_NODES.md §4.2): its nodes group by the role the
// generator wrote, and it converts between value types.
RendererProfile cyclesRendererProfile();

// Cycles' nodes from a definitions file (tools/cycles_shaders.py writes it), with
// Cycles' profile; the catalog is told. How many nodes it added.
int enableCyclesNodes(const std::string& file);

// Where the cycles pack has them: cycles_shaders.usda in the hdCycles plugin's resources.
// False if OpenUSD has no hdCycles, or that has no such file (an older pack).
bool enableCycles();

// Whether a connection from `source` to `receiver` can be made between nodes of
// `shadingSystem` (empty: not known): the same value type, or for a system whose profile
// converts types, two of bool, int, float, float2 and the three-float types. A token
// (a closure, a surface) only ever connects to a token.
bool shaderTypesConnect(const PXR_NS::SdfValueTypeName& receiver, const PXR_NS::SdfValueTypeName& source,
                        const std::string& shadingSystem);

// A definition's port's type in its shading system's own terms, where it says: MDL's
// "mdlType" metadata ("::base::texture_return"). Empty where it doesn't.
std::string nativeTypeOf(const PXR_NS::SdrShaderProperty& property);

// Whether two ports of those native types connect: yes when either isn't known, else when
// they name the same type, however qualified ("base::texture_return" is
// "::base::texture_return"). MDL's structs are all token in USD, so USD's types can't tell
// them apart (docs/done/MATERIAL_EDITOR.md §3.5).
bool nativeTypesConnect(const std::string& receiver, const std::string& source);

// Asks a render delegate plugin ("HdStormRendererPlugin"). Empty if it can't be
// created. V-Ray and RTX don't run as delegates in this process, so their plugins
// declare the same through their profiles.
RenderDelegateShading renderDelegateShading(const std::string& rendererPluginId);

}  // namespace usdcc::usd
