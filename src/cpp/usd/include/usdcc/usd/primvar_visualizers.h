#pragma once

// Drawing a primvar in the viewport as lines (docs/done/PRIMVAR_VISUALIZERS.md): what of a prim can
// be drawn, the visualizers that draw it, matched on the prim's type, the data's name, role and
// interpolation, and what they make of it. Qt-free: the viewport reads a prim's data on the
// main thread (readVisualizerInput()) and builds its lines on a worker.

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/tf/type.h>
#include <pxr/base/vt/types.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/valueTypeName.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// Where a subject's data comes from.
enum class VisualizerSource {
    Primvar,    // primvars:<name>
    Attribute,  // a schema's own attribute that isn't a primvar: normals, velocities, accelerations
    Computed    // worked out from the geometry: a mesh's face normals
};

// One thing on a prim that a visualizer can draw.
struct VisualizerSubject {
    std::string name;  // without "primvars:"; a computed one's own name, "faceNormals"
    VisualizerSource source = VisualizerSource::Primvar;
    PXR_NS::SdfValueTypeName type;  // invalid for a computed one
    PXR_NS::TfToken interpolation;  // constant unless authored
    int elementSize = 1;
    bool indexed = false;
    bool timeVarying = false;

    bool operator==(const VisualizerSubject&) const = default;
};

// The name of the computed subject every Mesh has: a normal for each face, from its points.
inline constexpr const char* kFaceNormalsSubject = "faceNormals";

// What of `prim` can be drawn: its primvars with values, the schema's normals,
// velocities and accelerations where they're authored and no primvar of that name hides them
// (primvars:normals wins over normals, as Hydra has it), and for a Mesh its computed face
// normals. By name, the computed ones last.
std::vector<VisualizerSubject> visualizerSubjects(const PXR_NS::UsdPrim& prim);

// How a visualization draws, the same for every prim it's on.
struct PrimvarVisualizerOptions {
    // A vector's line is this long, in world units, whatever its own length. 0: not chosen yet;
    // defaultVisualizerLength() gives one.
    double length = 0.0;
    // The vector's own length times `length` instead: an unnormalized normal shows as one.
    bool scaleByValue = false;
    // Drawn over everything, rather than hidden where the scene is in front.
    bool xray = false;
    // Normals that point away from their face's own normal are drawn in red.
    bool markFlipped = true;

    bool operator==(const PrimvarVisualizerOptions&) const = default;
};

// One thing a viewport draws: a subject by name, with a visualizer and how.
struct PrimvarVisualization {
    std::string subject;     // a VisualizerSubject's name: "normals", kFaceNormalsSubject
    std::string visualizer;  // a PrimvarVisualizer's id
    PrimvarVisualizerOptions options;

    bool operator==(const PrimvarVisualization&) const = default;
};

// What a viewport visualizes, and on which prims.
struct PrimvarVisualizations {
    std::vector<PrimvarVisualization> shown;
    // Every prim of the stage that has the subject, rather than the selected ones and those
    // under them.
    bool allPrims = false;

    bool active() const { return !shown.empty(); }
    bool operator==(const PrimvarVisualizations&) const = default;
};

// What a visualizer is given: one prim's data, owned, so `build` can run on any thread.
struct VisualizerInput {
    PXR_NS::SdfPath prim;
    PXR_NS::TfType primType;
    VisualizerSubject subject;
    // The subject's values flattened through their indices; empty for a computed subject or
    // one that couldn't be read (indices outside the values).
    PXR_NS::VtValue values;
    PXR_NS::VtVec3fArray points;
    PXR_NS::VtIntArray faceVertexCounts;  // a mesh's
    PXR_NS::VtIntArray faceVertexIndices;
    PXR_NS::VtIntArray curveVertexCounts;  // curves'
    bool leftHanded = false;
    PXR_NS::GfMatrix4d localToWorld{1.0};
    // The inverse transpose of localToWorld: what directions are taken into world space by.
    PXR_NS::GfMatrix4d normalToWorld{1.0};
    // The visualizer's alsoReads that the prim has, flattened, by name.
    std::map<std::string, PXR_NS::VtValue> also;
    PrimvarVisualizerOptions options;
    // At most this many lines; past it, every n-th element is drawn.
    std::size_t maxLines = 250000;
};

struct VisualizerLine {
    PXR_NS::GfVec3d a;  // world space
    PXR_NS::GfVec3d b;
    PXR_NS::GfVec4f color;
};

// What a visualizer made of one prim.
struct VisualizerOutput {
    std::vector<VisualizerLine> lines;
    std::size_t elements = 0;  // that it could have drawn
    std::size_t stride = 1;    // every stride-th was drawn, to stay under maxLines
    std::size_t flipped = 0;   // drawn in red with markFlipped
    std::string problem;       // why nothing was drawn, as a sentence; empty when something was
};

struct PrimvarVisualizer {
    std::string id;     // stable: viewports and sessions remember it
    std::string label;  // in the menus: "Normals as Lines"
    // The prim types it's for, each with those derived from it. Empty: any prim.
    std::vector<PXR_NS::TfType> primTypes;
    // Names (without "primvars:") or roles (PXR_NS::SdfValueRoleNames) it reads: one of either
    // is enough. Both empty: any.
    std::vector<std::string> names;
    std::vector<PXR_NS::TfToken> roles;
    // The types of value it can read, as scalars: "float3" stands for "float3[]" too. Empty: any.
    std::vector<PXR_NS::SdfValueTypeName> types;
    // The interpolations it can place. Empty: any.
    std::vector<PXR_NS::TfToken> interpolations;
    // Where the data may come from. Empty: a primvar or a schema attribute.
    std::vector<VisualizerSource> sources;
    // Other primvars or schema attributes `build` reads beside the subject, where the prim has
    // them (VisualizerInput::also): a tangent's normals.
    std::vector<std::string> alsoReads;
    // A last check for what the fields can't say. Main thread.
    std::function<bool(const PXR_NS::UsdPrim& prim, const VisualizerSubject& subject)> applies;
    // Lines for one prim. Called on a worker: it must only read `input`.
    std::function<void(const VisualizerInput& input, VisualizerOutput& output)> build;
    // Instead of `build`, for code that has to run on the main thread, as Python does: called
    // there with the prim and the time too, each time the lines are rebuilt, never per frame.
    std::function<void(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time, const VisualizerInput& input, VisualizerOutput& output)>
        buildOnMainThread;
    // The color of its lines, for the HUD.
    PXR_NS::GfVec4f color{1.0f, 1.0f, 1.0f, 1.0f};
};

// The visualizers: the built-in ones (docs/done/PRIMVAR_VISUALIZERS.md §4) and plugins'. Changed on
// the main thread only, between frames.
class PrimvarVisualizers {
public:
    static PrimvarVisualizers& instance();
    PrimvarVisualizers();

    void add(PrimvarVisualizer visualizer);  // one with the id of another replaces it
    bool remove(const std::string& id);
    // Back to only the built-in ones.
    void reset();
    const std::vector<PrimvarVisualizer>& visualizers() const { return m_visualizers; }
    const PrimvarVisualizer* find(const std::string& id) const;
    // Goes up with every add() and remove(), for whoever caches what matched.
    std::uint64_t generation() const { return m_generation; }

    // Those that can draw `subject` of `prim`, best first: the closest prim type, then a name
    // over a role, then the order they were added in.
    std::vector<const PrimvarVisualizer*> matching(const PXR_NS::UsdPrim& prim, const VisualizerSubject& subject) const;

private:
    std::vector<PrimvarVisualizer> m_visualizers;
    std::uint64_t m_generation = 0;
};

// Whether `visualizer` can draw `subject` of a prim of type `primType`, by its fields alone
// (not `applies`); and how closely, higher being closer. Nothing when it can't.
std::optional<int> visualizerMatch(const PrimvarVisualizer& visualizer, const PXR_NS::TfType& primType,
                                   const VisualizerSubject& subject);

// `subject` of `prim` read for a visualizer: its values flattened, the topology, the transform.
// Main thread, or wherever the stage may be read. False if the prim has no such subject.
// `alsoReads` are read into VisualizerInput::also.
bool readVisualizerInput(const PXR_NS::UsdPrim& prim, const VisualizerSubject& subject, PXR_NS::UsdTimeCode time,
                         VisualizerInput& input, const std::vector<std::string>& alsoReads = {});

// --- For writing a visualizer ---------------------------------------------------------

// Every how many of `elements` is drawn to stay at or under `maxLines`: 1 when they fit. Sets
// `output`'s elements and stride, and reserves its lines.
std::size_t planVisualizerLines(std::size_t elements, std::size_t maxLines, VisualizerOutput& output);
// How a direction is taken into world space.
enum class VisualizerDirection {
    Normal,  // by the inverse transpose (VisualizerInput::normalToWorld): normals
    Vector,  // by localToWorld: velocities, tangents
};
// Adds a line from `anchor`, a point of the prim, along `direction`, a vector of the prim, both
// taken into world space, as long as `input`'s options say: their length, or the vector's own
// times it with scaleByValue. False, and nothing added, for a direction of no length or one that
// isn't finite.
bool addVisualizerLine(const VisualizerInput& input, const PXR_NS::GfVec3d& anchor, const PXR_NS::GfVec3d& direction,
                       VisualizerDirection kind, const PXR_NS::GfVec4f& color, VisualizerOutput& output);
// Adds two short lines at the end of `output`'s last line, back towards its start: an arrowhead.
void addVisualizerArrowhead(VisualizerOutput& output);
// The values of a subject as three numbers each (float3, double3 or half3, as an array or one
// value); empty for any other type.
std::vector<PXR_NS::GfVec3f> visualizerVectors(const PXR_NS::VtValue& values);

// 1.5% of the diagonal of `prims`' world bounds at `time`: a first length for a visualization
// that has none. 1 when they have no bounds.
double defaultVisualizerLength(const std::vector<PXR_NS::UsdPrim>& prims, PXR_NS::UsdTimeCode time);

// What the built-in normals visualizers draw, for tests and for plugins that want the same:
// a line along each normal from where its interpolation puts it (a point, a face corner pulled
// towards its face's centre, a face's centre), or from each face's centre along the face's
// own normal for kFaceNormalsSubject.
void buildNormalLines(const VisualizerInput& input, VisualizerOutput& output);

// Velocities and accelerations of points, as arrows from their points: their direction as long
// as the options say, or their own length times it with scaleByValue.
void buildVectorArrows(const VisualizerInput& input, VisualizerOutput& output);
// A line from each point's rest position (`rest`, `Pref`) to where it is now.
void buildRestOffsets(const VisualizerInput& input, VisualizerOutput& output);
// A mesh's tangents in red, with its bitangents in green and its normals in blue where it has as
// many of them (VisualizerInput::also), from where their interpolation puts them. A bitangent
// the mesh hasn't got is the normal crossed with the tangent.
void buildTangentFrames(const VisualizerInput& input, VisualizerOutput& output);
// A cross of three lines as long as each point's width, along the prim's own axes.
void buildWidthCrosses(const VisualizerInput& input, VisualizerOutput& output);

inline constexpr const char* kNormalsVisualizer = "usdcc.normals";
inline constexpr const char* kFaceNormalsVisualizer = "usdcc.faceNormals";
inline constexpr const char* kVectorsVisualizer = "usdcc.vectors";
inline constexpr const char* kRestOffsetsVisualizer = "usdcc.restOffsets";
inline constexpr const char* kTangentFramesVisualizer = "usdcc.tangentFrames";
inline constexpr const char* kWidthsVisualizer = "usdcc.widths";

}  // namespace usdcc::usd
