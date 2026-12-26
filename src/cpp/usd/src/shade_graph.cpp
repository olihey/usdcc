#include "usdcc/usd/shade_graph.h"
#include "usdcc/usd/mdl_catalog.h"

#include "usdcc/usd/property_categorizer.h"
#include "usdcc/usd/shade_connections.h"
#include "usdcc/usd/shader_node_catalog.h"

#include <pxr/usd/sdf/booleanExpression.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/sdr/shaderNode.h>
#include <pxr/usd/sdr/shaderProperty.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/connectableAPI.h>
#include <pxr/usd/usdShade/input.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>
#include <pxr/usd/usdShade/nodeGraph.h>
#include <pxr/usd/usdShade/output.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usd/usdShade/tokens.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/usd/usdUI/backdrop.h>
#include <pxr/usd/usdUI/nodeGraphNodeAPI.h>
#include <pxr/usd/usdUI/tokens.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <set>
#include <string>
#include <unordered_map>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {
bool isContainer(const UsdPrim& prim) { return prim.IsA<UsdShadeNodeGraph>(); }  // a Material is one too

UsdPrim enclosingContainer(const UsdPrim& prim) {
    for (UsdPrim parent = prim.GetParent(); parent && !parent.IsPseudoRoot(); parent = parent.GetParent()) {
        if (isContainer(parent)) return parent;
    }
    return UsdPrim();
}

ShadePortType portType(const SdfValueTypeName& type, bool isOutput) {
    if (!type) return ShadePortType::Other;
    const TfToken role = type.GetRole();
    if (role == SdfValueRoleNames->Color) return ShadePortType::Color;
    if (role == SdfValueRoleNames->Vector || role == SdfValueRoleNames->Normal || role == SdfValueRoleNames->Point ||
        role == SdfValueRoleNames->TextureCoordinate) {
        return ShadePortType::Vector;
    }
    const SdfValueTypeName scalar = type.GetScalarType();
    if (scalar == SdfValueTypeNames->Token) return isOutput ? ShadePortType::Terminal : ShadePortType::Token;
    if (scalar == SdfValueTypeNames->Asset) return ShadePortType::Asset;
    if (scalar == SdfValueTypeNames->String) return ShadePortType::String;
    if (scalar == SdfValueTypeNames->Float || scalar == SdfValueTypeNames->Double || scalar == SdfValueTypeNames->Half) return ShadePortType::Float;
    if (scalar == SdfValueTypeNames->Int || scalar == SdfValueTypeNames->Bool) return ShadePortType::Integer;
    if (scalar == SdfValueTypeNames->Matrix2d || scalar == SdfValueTypeNames->Matrix3d || scalar == SdfValueTypeNames->Matrix4d) return ShadePortType::Matrix;
    if (scalar.GetDimensions().size > 0) return ShadePortType::Vector;
    return ShadePortType::Other;
}

// A port of the node, before knowing if it's to be shown.
struct Draft {
    ShadeGraphNode node;
    std::vector<std::vector<SdfPath>> inSources;  // parallel to node.in
    std::vector<bool> inOptional;                 // parallel to node.in: only shown while authored or connected
    bool closed = false;                          // Lists only what's connected.
};

ShadeGraphPort portFor(const UsdAttribute& attribute, const std::string& label) {
    ShadeGraphPort port;
    port.attribute = attribute.GetName();
    port.label = label;
    const SdfValueTypeName type = attribute.GetTypeName();
    port.typeName = type.GetAsToken().GetString();
    port.type = portType(type, UsdShadeOutput::IsOutput(attribute));
    port.authored = attribute.HasAuthoredValue() || attribute.HasAuthoredConnections();
    return port;
}

std::vector<SdfPath> sourcesOf(const UsdAttribute& attribute) {
    SdfPathVector sources;
    attribute.GetConnections(&sources);
    return sources;
}

void addInput(Draft& draft, const UsdAttribute& attribute, ShadeGraphPort port, bool optional) {
    std::vector<SdfPath> sources = attribute ? sourcesOf(attribute) : std::vector<SdfPath>();
    port.connected = !sources.empty();
    draft.node.in.push_back(std::move(port));
    draft.inSources.push_back(std::move(sources));
    draft.inOptional.push_back(optional);
}

void readLayout(const UsdPrim& prim, ShadeGraphNode& node, bool* closed) {
    const UsdUINodeGraphNodeAPI api(prim);
    GfVec2f pos{};
    if (api.GetPosAttr().Get(&pos)) node.position = pos;
    GfVec3f color{};
    if (api.GetDisplayColorAttr().Get(&color)) node.displayColor = color;
    TfToken state;
    if (closed && api.GetExpansionStateAttr().Get(&state)) {
        *closed = state == UsdUITokens->closed || state == UsdUITokens->minimized;
    }
}

// Whether a definition's input's shownIf holds for what's authored, or it has none.
bool shownIfHolds(const SdrShaderNode& definition, const SdrShaderProperty& property, const UsdPrim& prim) {
    const SdfBooleanExpression shownIf(property.GetShownIf());
    if (shownIf.IsEmpty()) return true;
    const auto variable = [&definition, &prim](const TfToken& name) -> VtValue {
        VtValue value;
        const UsdAttribute attribute = prim.GetAttribute(TfToken("inputs:" + name.GetString()));
        if (attribute && attribute.Get(&value)) return value;
        SdrShaderPropertyConstPtr other = definition.GetShaderInput(name);
        return other ? other->GetDefaultValueAsSdfType() : VtValue();
    };
    return shownIf.Evaluate(variable);
}

// Whether a definition's input has a port at all, as far as what's authored can't change it.
bool inputIsOffered(const SdrShaderNode& definition, const SdrShaderProperty& property, const UsdPrim& prim) {
    if (!property.IsConnectable() || property.GetWidget() == TfToken("null")) return false;
    return shownIfHolds(definition, property, prim);
}

Draft readShader(const UsdPrim& prim) {
    Draft draft;
    ShadeGraphNode& node = draft.node;
    node.kind = ShadeNodeKind::Shader;
    node.path = prim.GetPath();
    node.caption = prim.GetName().GetString();
    readLayout(prim, node, &draft.closed);

    const UsdShadeShader shader(prim);
    const UsdShadeConnectableAPI connectable(prim);
    SdrShaderNodeConstPtr definition = ShaderNodeCatalog::definitionOf(shader);
    std::set<TfToken> seen;
    if (definition) {
        node.subtitle = definition->GetLabel().GetString();
        if (node.subtitle.empty()) node.subtitle = definition->GetName();
        node.context = shaderContextOf(*definition);
        node.shadingSystem = definition->GetShadingSystem().GetString();
        for (const TfToken& name : definition->GetShaderOutputNames()) {
            SdrShaderPropertyConstPtr property = definition->GetShaderOutput(name);
            const TfToken attributeName(UsdShadeTokens->outputs.GetString() + name.GetString());
            seen.insert(attributeName);
            const UsdAttribute attribute = prim.GetAttribute(attributeName);
            ShadeGraphPort port;
            if (attribute) {
                port = portFor(attribute, name.GetString());
            } else {
                const SdfValueTypeName type = property->GetTypeAsSdfType().GetSdfType();
                port.attribute = attributeName;
                port.label = name.GetString();
                port.typeName = type.GetAsToken().GetString();
                port.type = portType(type, true);
            }
            port.nativeType = nativeTypeOf(*property);
            node.out.push_back(std::move(port));
        }
        // A node that declares no output: its renderer's scenes connect it from one by
        // name all the same (RenderMan's bxdfs, outputs:out).
        if (definition->GetShaderOutputNames().empty()) {
            const RendererProfile* profile = ShaderNodeCatalog::instance().profile(node.shadingSystem);
            if (profile && !profile->unnamedOutput.empty()) {
                const TfToken attributeName(UsdShadeTokens->outputs.GetString() + profile->unnamedOutput);
                seen.insert(attributeName);
                const UsdAttribute attribute = prim.GetAttribute(attributeName);
                ShadeGraphPort port;
                if (attribute) {
                    port = portFor(attribute, profile->unnamedOutput);
                } else {
                    port.attribute = attributeName;
                    port.label = profile->unnamedOutput;
                    port.typeName = SdfValueTypeNames->Token.GetAsToken().GetString();
                    port.type = portType(SdfValueTypeNames->Token, true);
                }
                node.out.push_back(std::move(port));
            }
        }
        for (const TfToken& name : definition->GetShaderInputNames()) {
            SdrShaderPropertyConstPtr property = definition->GetShaderInput(name);
            const TfToken attributeName(UsdShadeTokens->inputs.GetString() + name.GetString());
            seen.insert(attributeName);
            const UsdAttribute attribute = prim.GetAttribute(attributeName);
            const std::string label = property->GetLabel().IsEmpty() ? name.GetString() : property->GetLabel().GetString();
            ShadeGraphPort port;
            if (attribute) {
                port = portFor(attribute, label);
            } else {
                const SdfValueTypeName type = property->GetTypeAsSdfType().GetSdfType();
                port.attribute = attributeName;
                port.label = label;
                port.typeName = type.GetAsToken().GetString();
                port.type = portType(type, false);
            }
            port.page = property->GetPage().GetString();
            port.nativeType = nativeTypeOf(*property);
            bool optional = !inputIsOffered(*definition, *property, prim);
            if (attribute && UsdShadeInput(attribute).GetConnectability() == UsdShadeTokens->interfaceOnly) optional = true;
            addInput(draft, attribute, std::move(port), optional);
        }
    } else {
        TfToken id;
        shader.GetShaderId(&id);
        // An MDL shader names a module instead (docs/done/MATERIAL_EDITOR.md §3.5).
        const std::string mdl = id.IsEmpty() ? MdlCatalog::instance().whyNoDefinition(shader) : std::string();
        node.subtitle = !id.IsEmpty() ? id.GetString() : !mdl.empty() ? std::string("MDL")
                                                                      : std::string("No definition");
        node.warning = !mdl.empty()   ? mdl + ", so only what's authored is shown."
                       : id.IsEmpty() ? std::string("This shader says nothing about what it is.")
                                      : "Nothing here defines " + id.GetString() + ", so only what's authored is shown.";
    }
    // And what's authored that the definition doesn't know about.
    for (const UsdShadeOutput& output : connectable.GetOutputs()) {
        if (seen.count(output.GetFullName())) continue;
        node.out.push_back(portFor(output.GetAttr(), output.GetBaseName().GetString()));
    }
    for (const UsdShadeInput& input : connectable.GetInputs()) {
        if (seen.count(input.GetFullName())) continue;
        addInput(draft, input.GetAttr(), portFor(input.GetAttr(), input.GetBaseName().GetString()), false);
    }
    return draft;
}

Draft readNodeGraph(const UsdPrim& prim) {
    Draft draft;
    draft.node.kind = ShadeNodeKind::NodeGraph;
    draft.node.path = prim.GetPath();
    draft.node.caption = prim.GetName().GetString();
    draft.node.subtitle = "NodeGraph";
    readLayout(prim, draft.node, &draft.closed);
    const UsdShadeConnectableAPI connectable(prim);
    for (const UsdShadeInput& input : connectable.GetInputs()) {
        addInput(draft, input.GetAttr(), portFor(input.GetAttr(), input.GetBaseName().GetString()), false);
    }
    for (const UsdShadeOutput& output : connectable.GetOutputs()) {
        ShadeGraphPort port = portFor(output.GetAttr(), output.GetBaseName().GetString());
        port.type = portType(output.GetTypeName(), true);
        draft.node.out.push_back(std::move(port));
    }
    return draft;
}

// The level's own interface: its inputs hand values to what's inside, so they're sources here,
// and its outputs take them from what's inside.
std::optional<Draft> readInputsEdge(const UsdPrim& level) {
    const std::vector<UsdShadeInput> inputs = UsdShadeConnectableAPI(level).GetInputs();
    if (inputs.empty()) return std::nullopt;
    Draft draft;
    draft.node.kind = ShadeNodeKind::Inputs;
    draft.node.path = level.GetPath();
    draft.node.caption = "Inputs";
    draft.node.subtitle = level.GetName().GetString();
    for (const UsdShadeInput& input : inputs) {
        draft.node.out.push_back(portFor(input.GetAttr(), input.GetBaseName().GetString()));
    }
    return draft;
}

// `systems`: the shading systems of what's inside it. A Material offers their terminals
// before they're authored, connecting to one creating it, so there's somewhere to drop a line.
std::optional<Draft> readOutputsEdge(const UsdPrim& level, const std::set<std::string>& systems) {
    const bool material = level.IsA<UsdShadeMaterial>();
    const std::vector<UsdShadeOutput> outputs = UsdShadeConnectableAPI(level).GetOutputs();
    if (outputs.empty() && !material) return std::nullopt;
    Draft draft;
    draft.node.kind = ShadeNodeKind::Outputs;
    draft.node.path = level.GetPath();
    draft.node.caption = material ? level.GetName().GetString() : std::string("Outputs");
    draft.node.subtitle = material ? std::string("Material") : level.GetName().GetString();
    // A Material has no node outside it, so this one's position is its own. A NodeGraph's
    // belongs to the node it is from outside.
    if (material) readLayout(level, draft.node, nullptr);
    for (const UsdShadeOutput& output : outputs) {
        ShadeGraphPort port = portFor(output.GetAttr(), output.GetBaseName().GetString());
        port.type = ShadePortType::Terminal;
        addInput(draft, output.GetAttr(), std::move(port), false);
    }
    if (material) {
        const auto offer = [&draft](const std::string& name) {
            const TfToken attribute("outputs:" + name);
            const auto same = [&attribute](const ShadeGraphPort& port) { return port.attribute == attribute; };
            if (std::any_of(draft.node.in.begin(), draft.node.in.end(), same)) return;
            ShadeGraphPort port;
            port.attribute = attribute;
            port.label = name;
            port.typeName = "token";
            port.type = ShadePortType::Terminal;
            addInput(draft, UsdAttribute(), std::move(port), false);
        };
        if (systems.empty() && outputs.empty()) offer("surface");
        for (const std::string& system : systems) {
            const RendererProfile* profile = ShaderNodeCatalog::instance().profile(system);
            if (!profile) continue;
            for (const std::string& terminal : profile->terminals) {
                offer(profile->terminalPrefix.empty() ? terminal : profile->terminalPrefix + ":" + terminal);
            }
        }
    }
    return draft;
}

ShadeGraphBackdrop readBackdrop(const UsdPrim& prim) {
    ShadeGraphBackdrop backdrop;
    backdrop.path = prim.GetPath();
    TfToken description;
    if (UsdUIBackdrop(prim).GetDescriptionAttr().Get(&description)) backdrop.description = description.GetString();
    const UsdUINodeGraphNodeAPI api(prim);
    api.GetPosAttr().Get(&backdrop.position);
    api.GetSizeAttr().Get(&backdrop.size);
    GfVec3f color{};
    if (api.GetDisplayColorAttr().Get(&color)) backdrop.displayColor = color;
    return backdrop;
}

void readChildren(const UsdPrim& parent, std::vector<Draft>& drafts, std::vector<ShadeGraphBackdrop>& backdrops) {
    for (const UsdPrim& child : parent.GetChildren()) {
        if (child.IsA<UsdShadeShader>()) {
            drafts.push_back(readShader(child));
        } else if (isContainer(child)) {
            drafts.push_back(readNodeGraph(child));
        } else if (child.IsA<UsdUIBackdrop>()) {
            backdrops.push_back(readBackdrop(child));
        } else {
            readChildren(child, drafts, backdrops);  // through a Scope, say
        }
    }
}

// Keeps the ports to show, in `kept`'s order, and lists its rows.
void arrangeRows(Draft& draft, const ShadePageStates& pageStates) {
    ShadeGraphNode& node = draft.node;
    std::vector<ShadeGraphPort> out;
    for (ShadeGraphPort& port : node.out) {
        if (!draft.closed || port.connected) out.push_back(std::move(port));
    }
    node.out = std::move(out);
    for (std::size_t i = 0; i < node.out.size(); ++i) {
        ShadeGraphRow row;
        row.kind = ShadeGraphRow::Kind::Output;
        row.port = static_cast<int>(i);
        node.rows.push_back(row);
    }

    // Which pages, in order of their first input, and whether each is open.
    std::vector<std::string> pages;
    std::map<std::string, bool> open;
    const auto offered = [&draft, &node](std::size_t i) {
        return !draft.inOptional[i] || node.in[i].connected || node.in[i].authored;
    };
    for (std::size_t i = 0; i < node.in.size(); ++i) {
        if (!offered(i)) continue;
        const ShadeGraphPort& port = node.in[i];
        if (port.page.empty()) continue;
        if (!open.count(port.page)) {
            pages.push_back(port.page);
            open[port.page] = false;
        }
        if (port.authored || port.connected) open[port.page] = true;
    }
    for (const std::string& page : pages) {
        const auto chosen = pageStates.find(pageKey(node.path, page));
        if (chosen != pageStates.end()) open[page] = chosen->second;
    }

    std::vector<ShadeGraphPort> in;
    std::vector<std::vector<SdfPath>> sources;
    const auto listInputs = [&](const std::string& page, bool all) {
        for (std::size_t i = 0; i < node.in.size(); ++i) {
            if (node.in[i].page != page || !offered(i)) continue;
            if (!node.in[i].connected && (draft.closed || !all)) continue;
            ShadeGraphRow row;
            row.kind = ShadeGraphRow::Kind::Input;
            row.port = static_cast<int>(in.size());
            node.rows.push_back(row);
            in.push_back(node.in[i]);
            sources.push_back(draft.inSources[i]);
        }
    };
    listInputs(std::string(), true);
    for (const std::string& page : pages) {
        if (!draft.closed) {
            ShadeGraphRow row;
            row.kind = ShadeGraphRow::Kind::Page;
            row.page = page;
            row.open = open[page];
            node.rows.push_back(row);
        }
        listInputs(page, open[page]);
    }
    node.in = std::move(in);
    draft.inSources = std::move(sources);
}
}  // namespace

std::string pageKey(const SdfPath& node, const std::string& page) { return node.GetString() + "|" + page; }

UsdPrim shadeLevelFor(const UsdPrim& prim) {
    if (!prim) return UsdPrim();
    if (prim.IsA<UsdShadeMaterial>()) return prim;
    if (prim.IsA<UsdShadeShader>()) return enclosingContainer(prim);
    if (isContainer(prim)) {
        const UsdPrim outer = enclosingContainer(prim);
        return outer ? outer : prim;
    }
    // Inside one, as a Scope of shaders is.
    if (const UsdPrim outer = enclosingContainer(prim)) return outer;
    const UsdShadeMaterial bound = UsdShadeMaterialBindingAPI(prim).ComputeBoundMaterial();
    return bound ? bound.GetPrim() : UsdPrim();
}

std::vector<UsdPrim> shadeLevelChain(const UsdPrim& level) {
    std::vector<UsdPrim> chain;
    for (UsdPrim prim = level; prim && !prim.IsPseudoRoot(); prim = prim.GetParent()) {
        if (isContainer(prim)) chain.push_back(prim);
    }
    std::reverse(chain.begin(), chain.end());
    return chain;
}

ShadeGraph readShadeGraph(const UsdPrim& level, const ShadePageStates& pages) {
    ShadeGraph graph;
    if (!level || !isContainer(level)) return graph;

    std::vector<Draft> drafts;
    if (std::optional<Draft> inputs = readInputsEdge(level)) drafts.push_back(std::move(*inputs));
    readChildren(level, drafts, graph.backdrops);
    std::set<std::string> systems;
    for (const Draft& draft : drafts) {
        if (!draft.node.shadingSystem.empty()) systems.insert(draft.node.shadingSystem);
    }
    if (std::optional<Draft> outputs = readOutputsEdge(level, systems)) drafts.push_back(std::move(*outputs));

    // What's connected to tells a port's source it is, before they choose what to show.
    std::set<SdfPath> used;
    for (const Draft& draft : drafts) {
        for (const std::vector<SdfPath>& sources : draft.inSources) used.insert(sources.begin(), sources.end());
    }
    for (Draft& draft : drafts) {
        for (ShadeGraphPort& port : draft.node.out) {
            port.connected = used.count(draft.node.path.AppendProperty(port.attribute)) > 0;
        }
        arrangeRows(draft, pages);
    }

    // Each end, now that their indices are known.
    std::unordered_map<SdfPath, std::pair<std::size_t, std::size_t>, SdfPath::Hash> sourcePorts;
    for (std::size_t n = 0; n < drafts.size(); ++n) {
        const ShadeGraphNode& node = drafts[n].node;
        for (std::size_t p = 0; p < node.out.size(); ++p) sourcePorts[node.path.AppendProperty(node.out[p].attribute)] = {n, p};
    }
    for (std::size_t n = 0; n < drafts.size(); ++n) {
        ShadeGraphNode& node = drafts[n].node;
        for (std::size_t p = 0; p < node.in.size(); ++p) {
            for (const SdfPath& source : drafts[n].inSources[p]) {
                const auto found = sourcePorts.find(source);
                if (found != sourcePorts.end()) {
                    graph.connections.push_back({found->second.first, found->second.second, n, p});
                } else if (node.in[p].outsideSource.empty()) {
                    node.in[p].outsideSource = relativeLabel(source, level);
                }
            }
        }
    }
    for (Draft& draft : drafts) graph.nodes.push_back(std::move(draft.node));
    return graph;
}

namespace {
std::string lowered(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// What `field` of a node says, lower case, words apart.
std::string findText(const UsdPrim& prim, ShadeFindField field) {
    const auto wants = [field](ShadeFindField one) { return field == ShadeFindField::Any || field == one; };
    std::string text;
    const auto add = [&text](const std::string& more) {
        if (more.empty()) return;
        text += lowered(more);
        text += ' ';
    };
    if (wants(ShadeFindField::Name)) add(prim.GetName().GetString());
    if (!prim.IsA<UsdShadeShader>()) {
        if (wants(ShadeFindField::Type)) add("NodeGraph");
        return text;
    }
    const UsdShadeShader shader(prim);
    SdrShaderNodeConstPtr definition = ShaderNodeCatalog::definitionOf(shader);
    if (!definition) {
        if (wants(ShadeFindField::Type)) {
            TfToken id;
            shader.GetShaderId(&id);
            add(id.GetString());
        }
        return text;
    }
    if (wants(ShadeFindField::Type)) {
        add(definition->GetLabel().GetString());
        add(definition->GetName());
        add(definition->GetIdentifier().GetString());
        add(definition->GetFunction().GetString());
    }
    if (wants(ShadeFindField::ShadingSystem)) {
        const std::string system = definition->GetShadingSystem().GetString();
        add(system);
        if (const RendererProfile* profile = ShaderNodeCatalog::instance().profile(system)) add(profile->displayName);
    }
    if (wants(ShadeFindField::Context)) add(shaderContextOf(*definition));
    return text;
}

void findUnder(const UsdPrim& parent, const SdfPath& level, const std::vector<std::string>& words, ShadeFindField field, std::vector<ShadeFindMatch>& found) {
    for (const UsdPrim& child : parent.GetChildren()) {
        const bool shader = child.IsA<UsdShadeShader>();
        const bool container = !shader && isContainer(child);
        if (shader || container) {
            const std::string text = findText(child, field);
            if (std::all_of(words.begin(), words.end(), [&text](const std::string& word) { return text.find(word) != std::string::npos; })) {
                found.push_back({child.GetPath(), level});
            }
        }
        if (shader) continue;
        findUnder(child, container ? child.GetPath() : level, words, field, found);  // into a NodeGraph, or through a Scope
    }
}
}  // namespace

UsdPrim shadeFindRoot(const UsdPrim& level) {
    const std::vector<UsdPrim> chain = shadeLevelChain(level);
    return chain.empty() ? UsdPrim() : chain.front();
}

std::vector<ShadeFindMatch> findShadeNodes(const UsdPrim& root, const std::string& text, ShadeFindField field) {
    std::vector<ShadeFindMatch> found;
    if (!root || !isContainer(root)) return found;
    std::vector<std::string> words;
    for (const std::string& word : TfStringTokenize(lowered(text))) words.push_back(word);
    if (words.empty()) return found;
    findUnder(root, root.GetPath(), words, field, found);
    return found;
}

namespace {

std::vector<LayeredEdge> layeredEdges(const ShadeGraph& graph) {
    std::vector<LayeredEdge> edges;
    for (const ShadeGraphConnection& connection : graph.connections) {
        edges.push_back(LayeredEdge{connection.fromNode, connection.fromPort, connection.toNode, connection.toPort});
    }
    return edges;
}

std::vector<LayeredNode> layeredNodes(const ShadeGraph& graph, const std::vector<ShadeNodeBox>& boxes) {
    std::vector<LayeredNode> nodes;
    for (std::size_t n = 0; n < graph.nodes.size(); ++n) {
        LayeredNode node;
        if (n < boxes.size()) {
            node.width = boxes[n].width;
            node.height = boxes[n].height;
            node.in = boxes[n].in;
            node.out = boxes[n].out;
        }
        // The level's inputs at the far left, used by what's nearest or not, and what it ends in
        // at the far right.
        if (graph.nodes[n].kind == ShadeNodeKind::Inputs) node.side = LayeredNode::Side::First;
        if (graph.nodes[n].kind == ShadeNodeKind::Outputs) node.side = LayeredNode::Side::Last;
        nodes.push_back(std::move(node));
    }
    return nodes;
}

}  // namespace

std::vector<GfVec2f> layoutShadeGraph(const ShadeGraph& graph, const std::vector<ShadeNodeBox>& boxes) {
    std::vector<GfVec2f> positions;
    for (const LayeredPoint& at : layeredLayout(layeredNodes(graph, boxes), layeredEdges(graph))) positions.emplace_back(at.x, at.y);
    return positions;
}

std::vector<GfVec2f> layoutShadeNodes(const ShadeGraph& graph, const std::vector<ShadeNodeBox>& boxes, const std::vector<GfVec2f>& current,
                                      const std::vector<bool>& chosen) {
    std::vector<LayeredPoint> now;
    for (const GfVec2f& position : current) now.push_back(LayeredPoint{position[0], position[1]});
    std::vector<GfVec2f> positions;
    for (const LayeredPoint& at : layeredLayoutOf(layeredNodes(graph, boxes), layeredEdges(graph), now, chosen)) positions.emplace_back(at.x, at.y);
    return positions;
}

std::vector<ShadeNodeBox> shadeNodeBoxes(const ShadeGraph& graph, const std::vector<float>& heights) {
    std::vector<ShadeNodeBox> boxes;
    for (std::size_t n = 0; n < graph.nodes.size(); ++n) {
        const ShadeGraphNode& node = graph.nodes[n];
        ShadeNodeBox box;
        box.width = kShadeNodePixels;
        box.height = n < heights.size() ? heights[n] : 100.0f;
        box.in.assign(node.in.size(), box.height / 2.0f);
        box.out.assign(node.out.size(), box.height / 2.0f);
        // The rows share the height below a caption a fifth of it.
        const float row = node.rows.empty() ? 0.0f : box.height * 0.8f / static_cast<float>(node.rows.size());
        for (std::size_t r = 0; r < node.rows.size(); ++r) {
            const ShadeGraphRow& at = node.rows[r];
            std::vector<float>& ports = at.kind == ShadeGraphRow::Kind::Input ? box.in : box.out;
            if (at.kind == ShadeGraphRow::Kind::Page || at.port < 0 || static_cast<std::size_t>(at.port) >= ports.size()) continue;
            ports[static_cast<std::size_t>(at.port)] = box.height * 0.2f + row * (static_cast<float>(r) + 0.5f);
        }
        boxes.push_back(std::move(box));
    }
    return boxes;
}

std::vector<GfVec2f> layoutShadeGraph(const ShadeGraph& graph, const std::vector<float>& heights) {
    return layoutShadeGraph(graph, shadeNodeBoxes(graph, heights));
}

LayeredLayoutQuality shadeLayoutQuality(const ShadeGraph& graph, const std::vector<ShadeNodeBox>& boxes, const std::vector<GfVec2f>& positions) {
    std::vector<LayeredNode> nodes;
    for (const ShadeNodeBox& box : boxes) nodes.push_back(LayeredNode{box.width, box.height, box.in, box.out});
    std::vector<LayeredPoint> at;
    for (const GfVec2f& position : positions) at.push_back(LayeredPoint{position[0], position[1]});
    return layeredLayoutQuality(nodes, layeredEdges(graph), at);
}

std::vector<ShadeGraphPort> unauthoredInputs(const UsdPrim& shader) {
    std::vector<ShadeGraphPort> ports;
    if (!shader || !shader.IsA<UsdShadeShader>()) return ports;
    Draft draft = readShader(shader);
    for (std::size_t i = 0; i < draft.node.in.size(); ++i) {
        if (!draft.inOptional[i] && !shader.GetAttribute(draft.node.in[i].attribute)) ports.push_back(draft.node.in[i]);
    }
    return ports;
}

std::string defaultValueText(const UsdPrim& shader, const TfToken& attribute) {
    SdrShaderNodeConstPtr definition = ShaderNodeCatalog::definitionOf(UsdShadeShader(shader));
    if (!definition) return std::string();
    const std::string name = attribute.GetString().substr(attribute.GetString().find(':') + 1);
    SdrShaderPropertyConstPtr property = definition->GetShaderInput(TfToken(name));
    if (!property) return std::string();
    const VtValue value = property->GetDefaultValueAsSdfType();
    return value.IsEmpty() ? std::string() : TfStringify(value);
}

namespace {
// A number from a definition's metadata or hints, under any of `keys`.
std::optional<double> metadataNumber(const SdrShaderProperty& property, std::initializer_list<const char*> keys) {
    for (const SdrTokenMap* map : {&property.GetHints(), &property.GetMetadata()}) {
        for (const char* key : keys) {
            const auto it = map->find(TfToken(key));
            if (it == map->end() || it->second.empty()) continue;
            try {
                std::size_t used = 0;
                const double value = std::stod(it->second, &used);
                if (used > 0 && std::isfinite(value)) return value;
            } catch (...) {  // NOLINT(bugprone-empty-catch): not a number: the next key is tried
            }
        }
    }
    return std::nullopt;
}

std::optional<std::pair<double, double>> metadataRange(const SdrShaderProperty& property, std::initializer_list<const char*> lows,
                                                       std::initializer_list<const char*> highs) {
    const std::optional<double> low = metadataNumber(property, lows);
    const std::optional<double> high = metadataNumber(property, highs);
    if (!low || !high || !(*high > *low)) return std::nullopt;
    return std::make_pair(*low, *high);
}

bool isTrue(const std::string& text) { return text == "1" || text == "true" || text == "True"; }
}  // namespace

std::vector<ShaderInputInfo> shaderInputs(const UsdPrim& prim) {
    std::vector<ShaderInputInfo> inputs;
    if (!prim || !prim.IsA<UsdShadeShader>()) return inputs;
    const UsdShadeShader shader(prim);
    const SdrShaderNodeConstPtr definition = ShaderNodeCatalog::definitionOf(shader);
    std::set<TfToken> seen;
    const auto fill = [&prim](ShaderInputInfo& info) {
        const UsdAttribute attribute = prim.GetAttribute(info.attribute);
        info.authored = attribute.IsValid() && attribute.IsDefined();
        if (info.authored) {
            info.type = attribute.GetTypeName();
            info.connected = attribute.HasAuthoredConnections();
        }
    };
    if (definition) {
        for (const TfToken& name : definition->GetShaderInputNames()) {
            const SdrShaderPropertyConstPtr property = definition->GetShaderInput(name);
            if (!property) continue;
            ShaderInputInfo info;
            info.attribute = TfToken(UsdShadeTokens->inputs.GetString() + name.GetString());
            info.fromDefinition = true;
            info.label = property->GetLabel().IsEmpty() ? prettifyIdentifier(name.GetString()) : property->GetLabel().GetString();
            info.page = property->GetPage().GetString();
            info.help = property->GetHelp();
            info.type = property->GetTypeAsSdfType().GetSdfType();
            info.defaultValue = property->GetDefaultValueAsSdfType();
            const SdfValueTypeName scalar = info.type.GetScalarType();
            if (!info.type.IsArray() && (scalar == SdfValueTypeNames->Token || scalar == SdfValueTypeNames->String)) {
                for (const auto& [option, value] : property->GetOptions()) {
                    if (!option.IsEmpty()) info.options.push_back(option);
                }
            } else if (!info.type.IsArray() && scalar == SdfValueTypeNames->Int) {
                // Named numbers, "name:value", as an MDL enum's
                // (docs/done/MATERIAL_EDITOR.md §3.5).
                for (const auto& [option, value] : property->GetOptions()) {
                    try {
                        std::size_t used = 0;
                        const int number = std::stoi(value.GetString(), &used);
                        if (!option.IsEmpty() && used == value.GetString().size()) info.intOptions.emplace_back(option.GetString(), number);
                    } catch (...) {  // NOLINT(bugprone-empty-catch): an option that isn't a number isn't one of the ints
                    }
                }
            }
            info.softRange = metadataRange(*property, {"softmin", "uisoftmin", "softMin"}, {"softmax", "uisoftmax", "softMax"});
            info.hardRange = metadataRange(*property, {"min", "uimin"}, {"max", "uimax"});
            if (!info.softRange && info.hardRange) info.softRange = info.hardRange;  // a slider within what's allowed
            const auto hiddenIt = property->GetMetadata().find(TfToken("hidden"));
            info.hidden = property->GetWidget() == TfToken("null") ||
                          (hiddenIt != property->GetMetadata().end() && isTrue(hiddenIt->second));
            info.shown = shownIfHolds(*definition, *property, prim);
            fill(info);
            seen.insert(info.attribute);
            inputs.push_back(std::move(info));
        }
    }
    for (const UsdShadeInput& input : UsdShadeConnectableAPI(prim).GetInputs()) {
        if (seen.count(input.GetFullName())) continue;
        ShaderInputInfo info;
        info.attribute = input.GetFullName();
        info.label = prettifyIdentifier(input.GetBaseName().GetString());
        fill(info);
        inputs.push_back(std::move(info));
    }
    return inputs;
}

void ShakeDetector::reset() { *this = ShakeDetector(); }

bool ShakeDetector::addMove(double position, double milliseconds) {
    constexpr double kMinimumTravel = 24.0;  // pixels each way: a steady hand doesn't shake
    constexpr double kWindow = 600.0;
    constexpr std::size_t kTurns = 3;
    if (m_fired) return false;
    if (!m_started) {
        m_started = true;
        m_lastPosition = position;
        m_extreme = position;
        return false;
    }
    const int direction = position > m_lastPosition ? 1 : position < m_lastPosition ? -1
                                                                                    : 0;
    m_lastPosition = position;
    if (direction == 0) return false;
    if (m_direction == 0) m_direction = direction;
    if (direction != m_direction) {
        // A turn, if it came far enough since the last.
        if (std::abs(position - m_extreme) >= kMinimumTravel) {
            m_turns.push_back({milliseconds});
            m_extreme = position;
            m_direction = direction;
        }
    } else if ((direction > 0 && position > m_extreme) || (direction < 0 && position < m_extreme)) {
        m_extreme = position;
    }
    while (!m_turns.empty() && milliseconds - m_turns.front().milliseconds > kWindow) m_turns.erase(m_turns.begin());
    if (m_turns.size() >= kTurns) {
        m_fired = true;
        return true;
    }
    return false;
}

}  // namespace usdcc::usd
