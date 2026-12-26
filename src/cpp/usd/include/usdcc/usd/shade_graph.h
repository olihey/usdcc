#pragma once

#include "usdcc/usd/layered_layout.h"

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/valueTypeName.h>
#include <pxr/usd/usd/prim.h>

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

// What the Material Editor draws, read from the stage (docs/done/MATERIAL_EDITOR.md §4). Qt-free:
// UsdShadeGraphModel hands this to QtNodes.

// What color a port is.
enum class ShadePortType {
    Color,
    Float,
    Integer,
    Vector,
    Matrix,
    String,
    Token,
    Asset,
    Terminal,
    Other
};

struct ShadeGraphPort {
    PXR_NS::TfToken attribute;  // inputs:x or outputs:x, which needn't exist yet
    std::string label;
    std::string typeName;
    ShadePortType type = ShadePortType::Other;
    std::string page;
    // The shading system's own type where its definition says, as MDL's do ("mdlType"):
    // several MDL structs are all token in USD (docs/done/MATERIAL_EDITOR.md §3.5).
    std::string nativeType;
    bool authored = false;
    bool connected = false;
    // Connected to something this level can't draw a line to: outside it, or missing.
    std::string outsideSource;
};

// A node's lines, top to bottom.
struct ShadeGraphRow {
    enum class Kind {
        Output,
        Input,
        Page
    };
    Kind kind = Kind::Input;
    int port = -1;     // into the node's out or in
    std::string page;  // Page: its name
    bool open = false;
};

// Shader and NodeGraph are prims. Inputs and Outputs stand for the level's own interface;
// a Material's Outputs is the node holding its terminals, with the Material's name.
enum class ShadeNodeKind {
    Shader,
    NodeGraph,
    Inputs,
    Outputs
};

struct ShadeGraphNode {
    ShadeNodeKind kind = ShadeNodeKind::Shader;
    PXR_NS::SdfPath path;  // Inputs and Outputs: the level's prim
    std::string caption;
    std::string subtitle;
    std::string context;  // Shader: "surface", "pattern", ...
    std::string shadingSystem;  // Shader with a definition: "glslfx", "mtlx", ...
    std::string warning;  // why it can't be drawn as it should, such as having no definition
    std::optional<PXR_NS::GfVec2f> position;  // as stored: a node's size is about 1 (see below)
    std::optional<PXR_NS::GfVec3f> displayColor;
    std::vector<ShadeGraphPort> in;
    std::vector<ShadeGraphPort> out;
    std::vector<ShadeGraphRow> rows;
};

struct ShadeGraphConnection {
    std::size_t fromNode = 0;
    std::size_t fromPort = 0;
    std::size_t toNode = 0;
    std::size_t toPort = 0;
};

// A UsdUIBackdrop: behind the nodes, carrying what's on it when moved.
struct ShadeGraphBackdrop {
    PXR_NS::SdfPath path;
    std::string description;
    PXR_NS::GfVec2f position = PXR_NS::GfVec2f(0, 0);   // as stored, like a node's
    PXR_NS::GfVec2f size = PXR_NS::GfVec2f(2, 1.5f);    // the same
    std::optional<PXR_NS::GfVec3f> displayColor;
};

struct ShadeGraph {
    std::vector<ShadeGraphNode> nodes;
    std::vector<ShadeGraphConnection> connections;
    std::vector<ShadeGraphBackdrop> backdrops;
};

// Whether a page's ports are listed, when someone has opened or closed it. Otherwise it
// starts open if something in it is authored or connected. By pageKey().
using ShadePageStates = std::map<std::string, bool>;
std::string pageKey(const PXR_NS::SdfPath& node, const std::string& page);

// The Material or NodeGraph to show for a selected prim, or an invalid one:
// - a Material itself;
// - the container a Shader or NodeGraph is in, which draws it as a node. A NodeGraph
//   that isn't inside anything is its own level;
// - otherwise, the Material bound to it.
PXR_NS::UsdPrim shadeLevelFor(const PXR_NS::UsdPrim& prim);

// The containers from the outermost down to `level`, for a breadcrumb.
std::vector<PXR_NS::UsdPrim> shadeLevelChain(const PXR_NS::UsdPrim& level);

// Everything drawn at `level`, a Material or NodeGraph:
// - a Shader shows its definition's ports, not only the authored ones, except those
//   that can't be connected, are hidden or have a false shownIf;
// - a page that's closed still lists what's connected, and so does a node with an
//   expansionState of closed or minimized, which has no pages;
// - a NodeGraph inside it is one node, its interface as ports.
ShadeGraph readShadeGraph(const PXR_NS::UsdPrim& level, const ShadePageStates& pages = {});

// A definition's inputs that have no attribute yet and can be offered, for the Attribute Editor.
std::vector<ShadeGraphPort> unauthoredInputs(const PXR_NS::UsdPrim& shader);

// One of a Shader's inputs as a parameter editor lists it (docs/done/MATERIAL_EDITOR.md §7.1): from
// its definition, authored or not, then what's authored that the definition doesn't know.
struct ShaderInputInfo {
    PXR_NS::TfToken attribute;  // inputs:x, which needn't exist yet
    std::string label;          // the definition's, or the name made readable
    std::string page;           // the definition's, "" for none; ":" nests
    std::string help;
    PXR_NS::SdfValueTypeName type;
    PXR_NS::VtValue defaultValue;   // the definition's; empty if it has none
    std::vector<PXR_NS::TfToken> options;  // the allowed values of a token or string input
    std::vector<std::pair<std::string, int>> intOptions;  // an int's named values: an MDL enum's
    std::optional<std::pair<double, double>> softRange;
    std::optional<std::pair<double, double>> hardRange;
    bool fromDefinition = false;
    bool authored = false;     // it has an attribute
    bool connected = false;
    // Its shownIf holds, or it has none. Something authored or connected is listed anyway.
    bool shown = true;
    // A definition's input marked hidden, or with widget "null": never listed unless authored.
    bool hidden = false;
};
std::vector<ShaderInputInfo> shaderInputs(const PXR_NS::UsdPrim& shader);
// A definition's default for an input, as text. Empty if it has none.
std::string defaultValueText(const PXR_NS::UsdPrim& shader, const PXR_NS::TfToken& attribute);

// What Find looks at in a node (docs/done/MATERIAL_EDITOR.md §4.1). Any is all of them.
enum class ShadeFindField {
    Any,
    Name,
    Type,
    ShadingSystem,
    Context
};

// A node Find found: a Shader or NodeGraph, and the level it's drawn on.
struct ShadeFindMatch {
    PXR_NS::SdfPath path;
    PXR_NS::SdfPath level;
};

// The Shaders and NodeGraphs under `root`, at any depth, whose `field` holds every word of
// `text`, ignoring case. In the stage's order, depth first. Nothing for an empty text.
// - Name: the prim's name.
// - Type: the definition's label, name, identifier and function, or the info:id of a shader
//   with none; "NodeGraph" for a NodeGraph.
// - ShadingSystem: "glslfx", "mtlx", ..., and its profile's display name, "MaterialX".
// - Context: "surface", "pattern", ...
std::vector<ShadeFindMatch> findShadeNodes(const PXR_NS::UsdPrim& root, const std::string& text, ShadeFindField field = ShadeFindField::Any);
// The Material, or NodeGraph standing alone, that `level` is in: what Find searches.
PXR_NS::UsdPrim shadeFindRoot(const PXR_NS::UsdPrim& level);

// A node as it's drawn, in pixels: its size, and how far down from its top each port is.
struct ShadeNodeBox {
    float width = 200.0f;
    float height = 100.0f;
    std::vector<float> in;
    std::vector<float> out;
};

// Where nodes go, each one's top-left in pixels: a layered layout (layered_layout.h), left to
// right, with the level's inputs in a column of their own on the left and what it ends in on
// the right.
std::vector<PXR_NS::GfVec2f> layoutShadeGraph(const ShadeGraph& graph, const std::vector<ShadeNodeBox>& boxes);
// The same knowing only each node's height: a node's width, and its ports spread down it in
// its rows' order.
std::vector<ShadeNodeBox> shadeNodeBoxes(const ShadeGraph& graph, const std::vector<float>& heights);
std::vector<PXR_NS::GfVec2f> layoutShadeGraph(const ShadeGraph& graph, const std::vector<float>& heights);
// Only the nodes `chosen` says, near where they are, `current` (layeredLayoutOf). Every node's
// position, the others' as they are.
std::vector<PXR_NS::GfVec2f> layoutShadeNodes(const ShadeGraph& graph, const std::vector<ShadeNodeBox>& boxes,
                                              const std::vector<PXR_NS::GfVec2f>& current, const std::vector<bool>& chosen);
// How good a layout is: crossings, lines through nodes, overlaps.
LayeredLayoutQuality shadeLayoutQuality(const ShadeGraph& graph, const std::vector<ShadeNodeBox>& boxes,
                                        const std::vector<PXR_NS::GfVec2f>& positions);

// Whether a dragged node is being shaken: its mouse going back and forth, quickly.
class ShakeDetector {
public:
    void reset();
    // A mouse position along the axis, at a time in milliseconds. True once, when it's a shake.
    bool addMove(double position, double milliseconds);

private:
    struct Turn {
        double milliseconds = 0;
    };
    std::vector<Turn> m_turns;
    double m_lastPosition = 0;
    double m_extreme = 0;
    int m_direction = 0;
    bool m_started = false;
    bool m_fired = false;
};

// ui:nodegraph:node:pos isn't in pixels. USD's docs: "assume that the size of a node is
// approximately 1.0x1.0". This many pixels make one, as a node here is about that wide.
inline constexpr float kShadeNodePixels = 200.0f;

}  // namespace usdcc::usd
