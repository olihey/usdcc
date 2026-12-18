#include "usdcc/usd/primvar_visualizers.h"

#include <pxr/base/gf/range3d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec3h.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usdGeom/bboxCache.h>
#include <pxr/usd/usdGeom/curves.h>
#include <pxr/usd/usdGeom/gprim.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/pointBased.h>
#include <pxr/usd/usdGeom/primvar.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace usdcc::usd {

using namespace PXR_NS;

namespace {

const GfVec4f kNormalsColor(0.25f, 0.65f, 1.0f, 1.0f);
const GfVec4f kFaceNormalsColor(0.95f, 0.8f, 0.2f, 1.0f);
const GfVec4f kFlippedColor(1.0f, 0.2f, 0.2f, 1.0f);
// How far a face corner's line starts from its point, towards its face's centre: corners of
// one point then stay apart.
constexpr double kCornerPull = 0.15;

int depthOf(const TfType& type) {
    std::vector<TfType> ancestors;
    type.GetAllAncestorTypes(&ancestors);
    return int(ancestors.size());
}

// The value type of a type name's scalar: normal3f, vector3f and float3 are all GfVec3f.
TfType valueTypeOf(const SdfValueTypeName& type) { return type ? type.GetScalarType().GetType() : TfType(); }

// The schema attributes of point-based prims that are drawn as their primvars are. Their
// interpolation is their own metadata's, as GetNormalsInterpolation() and
// GetWidthsInterpolation() read it, or vertex.
constexpr const char* kSchemaSubjects[] = {"normals", "velocities", "accelerations", "widths"};
const GfVec4f kVectorsColor(1.0f, 0.55f, 0.15f, 1.0f);
const GfVec4f kRestOffsetsColor(0.75f, 0.45f, 1.0f, 1.0f);
const GfVec4f kTangentColor(0.95f, 0.25f, 0.25f, 1.0f);
const GfVec4f kBitangentColor(0.3f, 0.9f, 0.3f, 1.0f);
const GfVec4f kWidthsColor(0.3f, 0.85f, 0.85f, 1.0f);
// An arrowhead's lines are this much of the arrow's length.
constexpr double kArrowhead = 0.2;

bool finite(const GfVec3d& v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

// A face's centre and its own normal (the sum of its fan's cross products, so as long as twice
// its area), flipped for a left-handed mesh. False for a face with a corner outside the points.
bool faceFrame(const VtVec3fArray& points, const VtIntArray& indices, std::size_t start, int count, bool leftHanded,
               GfVec3d& centre, GfVec3d& normal) {
    if (count < 1 || start + std::size_t(count) > indices.size()) return false;
    centre = GfVec3d(0.0);
    for (int i = 0; i < count; ++i) {
        const int index = indices[start + std::size_t(i)];
        if (index < 0 || std::size_t(index) >= points.size()) return false;
        centre += GfVec3d(points[std::size_t(index)]);
    }
    centre /= double(count);
    normal = GfVec3d(0.0);
    for (int i = 0; i < count; ++i) {
        const GfVec3d a = GfVec3d(points[std::size_t(indices[start + std::size_t(i)])]) - centre;
        const GfVec3d b = GfVec3d(points[std::size_t(indices[start + std::size_t((i + 1) % count)])]) - centre;
        normal += GfCross(a, b);
    }
    if (leftHanded) normal = -normal;
    return true;
}

// A primvar's values flattened, or else a schema attribute's of that name. False for neither.
bool readNamed(const UsdPrim& prim, const std::string& name, UsdTimeCode time, VtValue& values) {
    const UsdGeomPrimvar primvar = UsdGeomPrimvarsAPI(prim).GetPrimvar(TfToken(name));
    if (primvar && primvar.HasValue()) {
        // Indices outside the values give true, with no value.
        values = VtValue();
        return primvar.ComputeFlattened(&values, time) && !values.IsEmpty();
    }
    const UsdAttribute attribute = prim.GetAttribute(TfToken(name));
    return attribute && attribute.HasAuthoredValue() && attribute.Get(&values, time);
}

// Builds world-space lines from local anchors and directions, keeping to the budget.
class LineMaker {
public:
    LineMaker(const VisualizerInput& input, VisualizerOutput& output, GfVec4f color) : m_input(input), m_output(output), m_color(color) {}

    void plan(std::size_t elements) { planVisualizerLines(elements, m_input.maxLines, m_output); }

    bool wanted(std::size_t element) const { return element % m_output.stride == 0; }

    // `facing`, when not zero, is the face's own normal (local) that `direction` should agree with.
    void add(const GfVec3d& anchor, const GfVec3d& direction, const GfVec3d& facing = GfVec3d(0.0)) {
        const bool flipped = m_input.options.markFlipped && facing != GfVec3d(0.0) && GfDot(direction, facing) < 0.0;
        if (addVisualizerLine(m_input, anchor, direction, VisualizerDirection::Normal, flipped ? kFlippedColor : m_color, m_output) && flipped) ++m_output.flipped;
    }

private:
    const VisualizerInput& m_input;
    VisualizerOutput& m_output;
    GfVec4f m_color;
};

void buildFaceNormals(const VisualizerInput& input, VisualizerOutput& output) {
    const VtIntArray& counts = input.faceVertexCounts;
    LineMaker maker(input, output, kFaceNormalsColor);
    maker.plan(counts.size());
    std::size_t start = 0;
    for (std::size_t face = 0; face < counts.size(); ++face) {
        const int count = counts[face];
        GfVec3d centre(0.0), normal(0.0);
        if (maker.wanted(face) && count >= 3 &&
            faceFrame(input.points, input.faceVertexIndices, start, count, input.leftHanded, centre, normal)) {
            maker.add(centre, normal);
        }
        start += std::size_t(std::max(count, 0));
    }
}

}  // namespace

// --- For writing a visualizer ---------------------------------------------------------

std::vector<GfVec3f> visualizerVectors(const VtValue& value) {
    std::vector<GfVec3f> result;
    const auto copy = [&result](const auto& array) {
        result.reserve(array.size());
        for (const auto& v : array) result.emplace_back(float(v[0]), float(v[1]), float(v[2]));
    };
    if (value.IsHolding<VtVec3fArray>()) {
        copy(value.UncheckedGet<VtVec3fArray>());
    } else if (value.IsHolding<VtVec3dArray>()) {
        copy(value.UncheckedGet<VtVec3dArray>());
    } else if (value.IsHolding<VtVec3hArray>()) {
        copy(value.UncheckedGet<VtVec3hArray>());
    } else if (value.IsHolding<GfVec3f>()) {
        result.push_back(value.UncheckedGet<GfVec3f>());
    } else if (value.IsHolding<GfVec3d>()) {
        result.emplace_back(value.UncheckedGet<GfVec3d>());
    } else if (value.IsHolding<GfVec3h>()) {
        const GfVec3h& v = value.UncheckedGet<GfVec3h>();
        result.emplace_back(float(v[0]), float(v[1]), float(v[2]));
    }
    return result;
}

std::size_t planVisualizerLines(std::size_t elements, std::size_t maxLines, VisualizerOutput& output) {
    const std::size_t budget = std::max<std::size_t>(maxLines, 1);
    output.elements = elements;
    output.stride = elements > budget ? (elements + budget - 1) / budget : 1;
    output.lines.reserve(output.lines.size() + std::min(elements, budget));
    return output.stride;
}

bool addVisualizerLine(const VisualizerInput& input, const GfVec3d& anchor, const GfVec3d& direction, VisualizerDirection kind,
                       const GfVec4f& color, VisualizerOutput& output) {
    if (!finite(anchor) || !finite(direction)) return false;
    GfVec3d world = (kind == VisualizerDirection::Normal ? input.normalToWorld : input.localToWorld).TransformDir(direction);
    const double length = world.GetLength();
    if (length <= 0.0 || !std::isfinite(length)) return false;
    world = input.options.scaleByValue ? world * input.options.length : world / length * input.options.length;
    const GfVec3d start = input.localToWorld.Transform(anchor);
    output.lines.push_back({start, start + world, color});
    return true;
}

void addVisualizerArrowhead(VisualizerOutput& output) {
    if (output.lines.empty()) return;
    const VisualizerLine line = output.lines.back();
    const GfVec3d along = line.b - line.a;
    const double length = along.GetLength();
    if (length <= 0.0) return;
    // Any direction square to the arrow: across the axis it's least along.
    const GfVec3d axis = std::abs(along[0]) <= std::abs(along[1]) && std::abs(along[0]) <= std::abs(along[2]) ? GfVec3d(1, 0, 0)
                         : std::abs(along[1]) <= std::abs(along[2])                                           ? GfVec3d(0, 1, 0)
                                                                                                              : GfVec3d(0, 0, 1);
    const GfVec3d side = GfCross(along, axis).GetNormalized() * (length * kArrowhead * 0.5);
    const GfVec3d back = line.b - along * kArrowhead;
    output.lines.push_back({line.b, back + side, line.color});
    output.lines.push_back({line.b, back - side, line.color});
}

// --- Subjects ---------------------------------------------------------------------------

std::vector<VisualizerSubject> visualizerSubjects(const UsdPrim& prim) {
    std::vector<VisualizerSubject> subjects;
    if (!prim) return subjects;
    for (const UsdGeomPrimvar& primvar : UsdGeomPrimvarsAPI(prim).GetPrimvarsWithValues()) {
        VisualizerSubject subject;
        subject.name = primvar.GetPrimvarName().GetString();
        subject.source = VisualizerSource::Primvar;
        subject.type = primvar.GetTypeName();
        subject.interpolation = primvar.GetInterpolation();
        subject.elementSize = primvar.GetElementSize();
        subject.indexed = primvar.IsIndexed();
        subject.timeVarying = primvar.ValueMightBeTimeVarying();
        subjects.push_back(std::move(subject));
    }
    const auto has = [&subjects](const std::string& name) {
        return std::any_of(subjects.begin(), subjects.end(), [&name](const VisualizerSubject& s) { return s.name == name; });
    };
    if (const UsdGeomPointBased pointBased{prim}) {
        for (const char* name : kSchemaSubjects) {
            const UsdAttribute attribute = prim.GetAttribute(TfToken(name));
            if (!attribute || !attribute.HasAuthoredValue() || has(name)) continue;
            VisualizerSubject subject;
            subject.name = name;
            subject.source = VisualizerSource::Attribute;
            subject.type = attribute.GetTypeName();
            TfToken interpolation;
            subject.interpolation = attribute.GetMetadata(UsdGeomTokens->interpolation, &interpolation) ? interpolation : UsdGeomTokens->vertex;
            subject.timeVarying = attribute.ValueMightBeTimeVarying();
            subjects.push_back(std::move(subject));
        }
    }
    std::sort(subjects.begin(), subjects.end(), [](const VisualizerSubject& a, const VisualizerSubject& b) { return a.name < b.name; });
    if (prim.IsA<UsdGeomMesh>()) {
        VisualizerSubject faces;
        faces.name = kFaceNormalsSubject;
        faces.source = VisualizerSource::Computed;
        faces.interpolation = UsdGeomTokens->uniform;
        const UsdGeomMesh mesh(prim);
        faces.timeVarying = mesh.GetPointsAttr().ValueMightBeTimeVarying() || mesh.GetFaceVertexIndicesAttr().ValueMightBeTimeVarying();
        subjects.push_back(std::move(faces));
    }
    return subjects;
}

// --- Matching ---------------------------------------------------------------------------

std::optional<int> visualizerMatch(const PrimvarVisualizer& visualizer, const TfType& primType, const VisualizerSubject& subject) {
    int score = 0;
    if (!visualizer.primTypes.empty()) {
        std::optional<int> deepest;
        for (const TfType& type : visualizer.primTypes) {
            if (!type.IsUnknown() && primType.IsA(type)) deepest = std::max(deepest.value_or(-1), depthOf(type));
        }
        if (!deepest) return std::nullopt;
        score += 100 * (*deepest + 1);
    }
    const auto& sources = visualizer.sources;
    const bool sourceFits = sources.empty() ? subject.source != VisualizerSource::Computed
                                            : std::find(sources.begin(), sources.end(), subject.source) != sources.end();
    if (!sourceFits) return std::nullopt;
    if (!visualizer.names.empty() || !visualizer.roles.empty()) {
        const bool byName = std::find(visualizer.names.begin(), visualizer.names.end(), subject.name) != visualizer.names.end();
        const bool byRole = subject.type && std::find(visualizer.roles.begin(), visualizer.roles.end(), subject.type.GetRole()) != visualizer.roles.end();
        if (!byName && !byRole) return std::nullopt;
        score += byName ? 10 : 5;
    }
    if (!visualizer.types.empty()) {
        const TfType valueType = valueTypeOf(subject.type);
        const bool fits = std::any_of(visualizer.types.begin(), visualizer.types.end(),
                                      [&valueType](const SdfValueTypeName& type) { return valueTypeOf(type) == valueType; });
        if (valueType.IsUnknown() || !fits) return std::nullopt;
    }
    if (!visualizer.interpolations.empty() &&
        std::find(visualizer.interpolations.begin(), visualizer.interpolations.end(), subject.interpolation) == visualizer.interpolations.end()) {
        return std::nullopt;
    }
    return score;
}

PrimvarVisualizers& PrimvarVisualizers::instance() {
    static PrimvarVisualizers* const visualizers = new PrimvarVisualizers;  // outlives every viewport
    return *visualizers;
}

PrimvarVisualizers::PrimvarVisualizers() { reset(); }

void PrimvarVisualizers::reset() {
    m_visualizers.clear();
    const std::vector<TfToken> placed = {UsdGeomTokens->constant, UsdGeomTokens->uniform, UsdGeomTokens->varying,
                                         UsdGeomTokens->vertex, UsdGeomTokens->faceVarying};
    PrimvarVisualizer normals;
    normals.id = kNormalsVisualizer;
    normals.label = "Normals as Lines";
    normals.primTypes = {TfType::Find<UsdGeomMesh>()};
    normals.names = {"normals"};
    normals.roles = {SdfValueRoleNames->Normal};
    normals.types = {SdfValueTypeNames->Float3, SdfValueTypeNames->Double3, SdfValueTypeNames->Half3};
    normals.interpolations = placed;
    normals.build = buildNormalLines;
    normals.color = kNormalsColor;
    m_visualizers.push_back(std::move(normals));

    PrimvarVisualizer faces;
    faces.id = kFaceNormalsVisualizer;
    faces.label = "Face Normals as Lines";
    faces.primTypes = {TfType::Find<UsdGeomMesh>()};
    faces.names = {kFaceNormalsSubject};
    faces.sources = {VisualizerSource::Computed};
    faces.build = buildNormalLines;
    faces.color = kFaceNormalsColor;
    m_visualizers.push_back(std::move(faces));

    const std::vector<SdfValueTypeName> vectorTypes = {SdfValueTypeNames->Float3, SdfValueTypeNames->Double3, SdfValueTypeNames->Half3};
    PrimvarVisualizer vectors;
    vectors.id = kVectorsVisualizer;
    vectors.label = "Vectors as Arrows";
    vectors.primTypes = {TfType::Find<UsdGeomPointBased>()};
    vectors.names = {"velocities", "accelerations"};
    vectors.roles = {SdfValueRoleNames->Vector};
    vectors.types = vectorTypes;
    vectors.interpolations = {UsdGeomTokens->constant, UsdGeomTokens->varying, UsdGeomTokens->vertex};
    vectors.build = buildVectorArrows;
    vectors.color = kVectorsColor;
    m_visualizers.push_back(std::move(vectors));

    PrimvarVisualizer rest;
    rest.id = kRestOffsetsVisualizer;
    rest.label = "Rest Offsets as Lines";
    rest.primTypes = {TfType::Find<UsdGeomPointBased>()};
    rest.names = {"rest", "Pref", "pref"};
    rest.types = vectorTypes;
    rest.interpolations = {UsdGeomTokens->varying, UsdGeomTokens->vertex};
    rest.build = buildRestOffsets;
    rest.color = kRestOffsetsColor;
    m_visualizers.push_back(std::move(rest));

    PrimvarVisualizer tangents;
    tangents.id = kTangentFramesVisualizer;
    tangents.label = "Tangent Frames";
    tangents.primTypes = {TfType::Find<UsdGeomMesh>()};
    tangents.names = {"tangents", "tangent"};
    tangents.types = vectorTypes;
    tangents.interpolations = placed;
    tangents.alsoReads = {"normals", "bitangents"};
    tangents.build = buildTangentFrames;
    tangents.color = kTangentColor;
    m_visualizers.push_back(std::move(tangents));

    PrimvarVisualizer widths;
    widths.id = kWidthsVisualizer;
    widths.label = "Widths as Crosses";
    widths.primTypes = {TfType::Find<UsdGeomPointBased>()};
    widths.names = {"widths"};
    widths.types = {SdfValueTypeNames->Float, SdfValueTypeNames->Double};
    widths.interpolations = {UsdGeomTokens->constant, UsdGeomTokens->varying, UsdGeomTokens->vertex};
    widths.build = buildWidthCrosses;
    widths.color = kWidthsColor;
    m_visualizers.push_back(std::move(widths));
    ++m_generation;
}

void PrimvarVisualizers::add(PrimvarVisualizer visualizer) {
    const auto it = std::find_if(m_visualizers.begin(), m_visualizers.end(),
                                 [&visualizer](const PrimvarVisualizer& other) { return other.id == visualizer.id; });
    if (it != m_visualizers.end()) {
        *it = std::move(visualizer);
    } else {
        m_visualizers.push_back(std::move(visualizer));
    }
    ++m_generation;
}

bool PrimvarVisualizers::remove(const std::string& id) {
    if (std::erase_if(m_visualizers, [&id](const PrimvarVisualizer& visualizer) { return visualizer.id == id; }) == 0) return false;
    ++m_generation;
    return true;
}

const PrimvarVisualizer* PrimvarVisualizers::find(const std::string& id) const {
    const auto it = std::find_if(m_visualizers.begin(), m_visualizers.end(), [&id](const PrimvarVisualizer& visualizer) { return visualizer.id == id; });
    return it == m_visualizers.end() ? nullptr : &*it;
}

std::vector<const PrimvarVisualizer*> PrimvarVisualizers::matching(const UsdPrim& prim, const VisualizerSubject& subject) const {
    std::vector<std::pair<int, const PrimvarVisualizer*>> scored;
    if (!prim) return {};
    const TfType primType = prim.GetPrimTypeInfo().GetSchemaType();
    for (const PrimvarVisualizer& visualizer : m_visualizers) {
        if (!visualizer.build && !visualizer.buildOnMainThread) continue;
        const std::optional<int> score = visualizerMatch(visualizer, primType, subject);
        if (!score || (visualizer.applies && !visualizer.applies(prim, subject))) continue;
        scored.emplace_back(*score, &visualizer);
    }
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<const PrimvarVisualizer*> result;
    result.reserve(scored.size());
    for (const auto& [score, visualizer] : scored) result.push_back(visualizer);
    return result;
}

// --- Input ------------------------------------------------------------------------------

bool readVisualizerInput(const UsdPrim& prim, const VisualizerSubject& subject, UsdTimeCode time, VisualizerInput& input,
                         const std::vector<std::string>& alsoReads) {
    if (!prim) return false;
    input.prim = prim.GetPath();
    input.primType = prim.GetPrimTypeInfo().GetSchemaType();
    input.subject = subject;
    input.values = VtValue();
    switch (subject.source) {
        case VisualizerSource::Primvar: {
            const UsdGeomPrimvar primvar = UsdGeomPrimvarsAPI(prim).GetPrimvar(TfToken(subject.name));
            if (!primvar || !primvar.HasValue()) return false;
            VtValue values;
            if (primvar.ComputeFlattened(&values, time)) input.values = std::move(values);
            break;
        }
        case VisualizerSource::Attribute: {
            const UsdAttribute attribute = prim.GetAttribute(TfToken(subject.name));
            if (!attribute || !attribute.HasAuthoredValue()) return false;
            attribute.Get(&input.values, time);
            break;
        }
        case VisualizerSource::Computed:
            if (subject.name != kFaceNormalsSubject || !prim.IsA<UsdGeomMesh>()) return false;
            break;
    }
    if (const UsdGeomPointBased pointBased{prim}) pointBased.GetPointsAttr().Get(&input.points, time);
    if (const UsdGeomMesh mesh{prim}) {
        mesh.GetFaceVertexCountsAttr().Get(&input.faceVertexCounts, time);
        mesh.GetFaceVertexIndicesAttr().Get(&input.faceVertexIndices, time);
    }
    if (const UsdGeomCurves curves{prim}) curves.GetCurveVertexCountsAttr().Get(&input.curveVertexCounts, time);
    if (const UsdGeomGprim gprim{prim}) {
        TfToken orientation;
        gprim.GetOrientationAttr().Get(&orientation, time);
        input.leftHanded = orientation == UsdGeomTokens->leftHanded;
    }
    const UsdGeomXformable xformable(prim);
    input.localToWorld = xformable ? xformable.ComputeLocalToWorldTransform(time) : GfMatrix4d(1.0);
    input.normalToWorld = input.localToWorld.GetInverse().GetTranspose();
    input.also.clear();
    for (const std::string& name : alsoReads) {
        VtValue values;
        if (readNamed(prim, name, time, values)) input.also.emplace(name, std::move(values));
    }
    return true;
}

double defaultVisualizerLength(const std::vector<UsdPrim>& prims, UsdTimeCode time) {
    UsdGeomBBoxCache cache(time, {UsdGeomTokens->default_, UsdGeomTokens->render, UsdGeomTokens->proxy});
    GfRange3d bounds;
    for (const UsdPrim& prim : prims) {
        if (prim) bounds.UnionWith(cache.ComputeWorldBound(prim).ComputeAlignedRange());
    }
    const double diagonal = bounds.IsEmpty() ? 0.0 : bounds.GetSize().GetLength();
    return diagonal > 0.0 && std::isfinite(diagonal) ? diagonal * 0.015 : 1.0;
}

// --- Normals ----------------------------------------------------------------------------

void buildNormalLines(const VisualizerInput& input, VisualizerOutput& output) {
    output = VisualizerOutput();
    if (input.options.length <= 0.0) {
        output.problem = "The visualization has no length.";
        return;
    }
    const VtVec3fArray& points = input.points;
    const VtIntArray& counts = input.faceVertexCounts;
    const VtIntArray& indices = input.faceVertexIndices;
    if (points.empty() || counts.empty()) {
        output.problem = "The mesh has no faces.";
        return;
    }
    if (input.subject.source == VisualizerSource::Computed) {
        buildFaceNormals(input, output);
        return;
    }
    if (input.subject.elementSize != 1) {
        output.problem = "Normals with an element size other than 1 can't be drawn.";
        return;
    }
    const std::vector<GfVec3f> normals = visualizerVectors(input.values);
    if (normals.empty()) {
        output.problem = input.values.IsEmpty() ? "The normals couldn't be read: their indices may be outside them."
                                                : "The values aren't vectors of three numbers.";
        return;
    }

    // Each face's centre and own normal, and where it starts in faceVertexIndices.
    std::vector<GfVec3d> centres(counts.size()), faceNormals(counts.size());
    std::vector<std::size_t> starts(counts.size());
    std::vector<bool> valid(counts.size());
    std::size_t corners = 0;
    for (std::size_t face = 0; face < counts.size(); ++face) {
        starts[face] = corners;
        valid[face] = counts[face] >= 3 &&
                      faceFrame(points, indices, corners, counts[face], input.leftHanded, centres[face], faceNormals[face]);
        corners += std::size_t(std::max(counts[face], 0));
    }

    const TfToken& interpolation = input.subject.interpolation;
    const auto expect = [&output, &normals](std::size_t count, const char* of) {
        if (normals.size() == count) return true;
        output.problem = std::to_string(normals.size()) + " normals for " + std::to_string(count) + " " + of + ".";
        return false;
    };
    LineMaker maker(input, output, kNormalsColor);
    if (interpolation == UsdGeomTokens->vertex || interpolation == UsdGeomTokens->varying) {
        if (!expect(points.size(), "points")) return;
        // A point's own normal: the sum of its faces', each as long as twice the face's area.
        std::vector<GfVec3d> pointNormals(points.size(), GfVec3d(0.0));
        for (std::size_t face = 0; face < counts.size(); ++face) {
            if (!valid[face]) continue;
            for (int i = 0; i < counts[face]; ++i) pointNormals[std::size_t(indices[starts[face] + std::size_t(i)])] += faceNormals[face];
        }
        maker.plan(points.size());
        for (std::size_t point = 0; point < points.size(); ++point) {
            if (maker.wanted(point)) maker.add(GfVec3d(points[point]), GfVec3d(normals[point]), pointNormals[point]);
        }
    } else if (interpolation == UsdGeomTokens->faceVarying) {
        if (!expect(corners, "face corners")) return;
        maker.plan(corners);
        for (std::size_t face = 0; face < counts.size(); ++face) {
            if (!valid[face]) continue;
            for (int i = 0; i < counts[face]; ++i) {
                const std::size_t corner = starts[face] + std::size_t(i);
                if (!maker.wanted(corner)) continue;
                const GfVec3d point(points[std::size_t(indices[corner])]);
                maker.add(point + (centres[face] - point) * kCornerPull, GfVec3d(normals[corner]), faceNormals[face]);
            }
        }
    } else if (interpolation == UsdGeomTokens->uniform || interpolation == UsdGeomTokens->constant) {
        const bool constant = interpolation == UsdGeomTokens->constant;
        if (!constant && !expect(counts.size(), "faces")) return;
        maker.plan(counts.size());
        for (std::size_t face = 0; face < counts.size(); ++face) {
            if (valid[face] && maker.wanted(face)) maker.add(centres[face], GfVec3d(normals[constant ? 0 : face]), faceNormals[face]);
        }
    } else {
        output.problem = "Normals with interpolation " + interpolation.GetString() + " can't be placed.";
    }
}

// --- Phase 3: vectors, rest offsets, tangent frames, widths -----------------------------

namespace {

bool hasLength(const VisualizerInput& input, VisualizerOutput& output) {
    if (input.options.length > 0.0) return true;
    output.problem = "The visualization has no length.";
    return false;
}

// Where each value of a point-based prim's subject goes, by its interpolation: a value a point
// for vertex and varying (as many as the points), one for all at the points' centre for
// constant. Empty, with a problem, for any other count or interpolation.
struct Placement {
    GfVec3d anchor;
    std::size_t value;       // which of the values
    GfVec3d facing{0.0};     // a mesh face's own normal, where there is one
};

std::vector<Placement> pointPlacements(const VisualizerInput& input, std::size_t values, const char* what, VisualizerOutput& output) {
    std::vector<Placement> placements;
    const VtVec3fArray& points = input.points;
    const TfToken& interpolation = input.subject.interpolation;
    if (points.empty()) {
        output.problem = "The prim has no points.";
    } else if (interpolation == UsdGeomTokens->constant) {
        GfVec3d centre(0.0);
        for (const GfVec3f& point : points) centre += GfVec3d(point);
        placements.push_back({centre / double(points.size()), 0});
    } else if (interpolation == UsdGeomTokens->vertex || interpolation == UsdGeomTokens->varying) {
        if (values == points.size()) {
            placements.reserve(points.size());
            for (std::size_t point = 0; point < points.size(); ++point) placements.push_back({GfVec3d(points[point]), point});
        } else {
            output.problem = std::to_string(values) + " " + what + " for " + std::to_string(points.size()) + " points.";
        }
    } else {
        output.problem = "Values with interpolation " + interpolation.GetString() + " can't be placed.";
    }
    return placements;
}

// As pointPlacements(), and for a mesh also face corners (pulled towards their face's centre)
// for faceVarying and face centres for uniform.
std::vector<Placement> meshPlacements(const VisualizerInput& input, std::size_t values, const char* what, VisualizerOutput& output) {
    const TfToken& interpolation = input.subject.interpolation;
    if (interpolation != UsdGeomTokens->faceVarying && interpolation != UsdGeomTokens->uniform) {
        return pointPlacements(input, values, what, output);
    }
    std::vector<Placement> placements;
    const VtVec3fArray& points = input.points;
    const VtIntArray& counts = input.faceVertexCounts;
    const VtIntArray& indices = input.faceVertexIndices;
    if (points.empty() || counts.empty()) {
        output.problem = "The mesh has no faces.";
        return placements;
    }
    const bool corners = interpolation == UsdGeomTokens->faceVarying;
    std::size_t expected = corners ? 0 : counts.size();
    if (corners) {
        for (const int count : counts) expected += std::size_t(std::max(count, 0));
    }
    if (values != expected) {
        output.problem = std::to_string(values) + " " + what + " for " + std::to_string(expected) + (corners ? " face corners." : " faces.");
        return placements;
    }
    std::size_t start = 0;
    for (std::size_t face = 0; face < counts.size(); ++face) {
        const std::size_t count = std::size_t(std::max(counts[face], 0));
        GfVec3d centre(0.0), normal(0.0);
        if (count >= 3 && faceFrame(points, indices, start, counts[face], input.leftHanded, centre, normal)) {
            if (corners) {
                for (std::size_t i = 0; i < count; ++i) {
                    const GfVec3d point(points[std::size_t(indices[start + i])]);
                    placements.push_back({point + (centre - point) * kCornerPull, start + i, normal});
                }
            } else {
                placements.push_back({centre, face, normal});
            }
        }
        start += count;
    }
    return placements;
}

}  // namespace

void buildVectorArrows(const VisualizerInput& input, VisualizerOutput& output) {
    output = VisualizerOutput();
    if (!hasLength(input, output)) return;
    const std::vector<GfVec3f> vectors = visualizerVectors(input.values);
    if (vectors.empty()) {
        output.problem = "The values aren't vectors of three numbers.";
        return;
    }
    const std::vector<Placement> placements = pointPlacements(input, vectors.size(), "vectors", output);
    // Each arrow is three lines: the budget counts arrows.
    const std::size_t stride = planVisualizerLines(placements.size(), std::max<std::size_t>(input.maxLines / 3, 1), output);
    for (std::size_t i = 0; i < placements.size(); i += stride) {
        const Placement& placement = placements[i];
        if (addVisualizerLine(input, placement.anchor, GfVec3d(vectors[placement.value]), VisualizerDirection::Vector, kVectorsColor, output)) {
            addVisualizerArrowhead(output);
        }
    }
}

void buildRestOffsets(const VisualizerInput& input, VisualizerOutput& output) {
    output = VisualizerOutput();
    const std::vector<GfVec3f> rest = visualizerVectors(input.values);
    if (rest.empty()) {
        output.problem = "The values aren't points of three numbers.";
        return;
    }
    const VtVec3fArray& points = input.points;
    if (input.subject.interpolation != UsdGeomTokens->vertex && input.subject.interpolation != UsdGeomTokens->varying) {
        output.problem = "Rest positions with interpolation " + input.subject.interpolation.GetString() + " can't be placed.";
        return;
    }
    if (rest.size() != points.size()) {
        output.problem = std::to_string(rest.size()) + " rest positions for " + std::to_string(points.size()) + " points.";
        return;
    }
    const std::size_t stride = planVisualizerLines(points.size(), input.maxLines, output);
    for (std::size_t point = 0; point < points.size(); point += stride) {
        const GfVec3d from(rest[point]), to(points[point]);
        if (!finite(from) || !finite(to) || from == to) continue;
        output.lines.push_back({input.localToWorld.Transform(from), input.localToWorld.Transform(to), kRestOffsetsColor});
    }
}

void buildTangentFrames(const VisualizerInput& input, VisualizerOutput& output) {
    output = VisualizerOutput();
    if (!hasLength(input, output)) return;
    const std::vector<GfVec3f> tangents = visualizerVectors(input.values);
    if (tangents.empty()) {
        output.problem = "The values aren't vectors of three numbers.";
        return;
    }
    // The normals and bitangents only where there is one for each tangent.
    const auto alongside = [&input, &tangents](const char* name) {
        const auto it = input.also.find(name);
        std::vector<GfVec3f> values = it == input.also.end() ? std::vector<GfVec3f>() : visualizerVectors(it->second);
        if (values.size() != tangents.size()) values.clear();
        return values;
    };
    const std::vector<GfVec3f> normals = alongside("normals");
    const std::vector<GfVec3f> bitangents = alongside("bitangents");
    const std::vector<Placement> placements = meshPlacements(input, tangents.size(), "tangents", output);
    const std::size_t stride = planVisualizerLines(placements.size(), std::max<std::size_t>(input.maxLines / 3, 1), output);
    for (std::size_t i = 0; i < placements.size(); i += stride) {
        const Placement& placement = placements[i];
        const GfVec3d tangent(tangents[placement.value]);
        addVisualizerLine(input, placement.anchor, tangent, VisualizerDirection::Vector, kTangentColor, output);
        if (!normals.empty()) {
            const GfVec3d normal(normals[placement.value]);
            addVisualizerLine(input, placement.anchor, normal, VisualizerDirection::Normal, kNormalsColor, output);
            const GfVec3d bitangent = bitangents.empty() ? GfCross(normal, tangent) : GfVec3d(bitangents[placement.value]);
            addVisualizerLine(input, placement.anchor, bitangent, VisualizerDirection::Vector, kBitangentColor, output);
        } else if (!bitangents.empty()) {
            addVisualizerLine(input, placement.anchor, GfVec3d(bitangents[placement.value]), VisualizerDirection::Vector, kBitangentColor, output);
        }
    }
}

void buildWidthCrosses(const VisualizerInput& input, VisualizerOutput& output) {
    output = VisualizerOutput();
    std::vector<double> widths;
    if (input.values.IsHolding<VtFloatArray>()) {
        for (const float width : input.values.UncheckedGet<VtFloatArray>()) widths.push_back(width);
    } else if (input.values.IsHolding<VtDoubleArray>()) {
        for (const double width : input.values.UncheckedGet<VtDoubleArray>()) widths.push_back(width);
    } else if (input.values.IsHolding<float>()) {
        widths.push_back(input.values.UncheckedGet<float>());
    }
    if (widths.empty()) {
        output.problem = "The values aren't numbers.";
        return;
    }
    const VtVec3fArray& points = input.points;
    const bool constant = input.subject.interpolation == UsdGeomTokens->constant;
    if (!constant && input.subject.interpolation != UsdGeomTokens->vertex && input.subject.interpolation != UsdGeomTokens->varying) {
        output.problem = "Widths with interpolation " + input.subject.interpolation.GetString() + " can't be placed.";
        return;
    }
    if (!constant && widths.size() != points.size()) {
        output.problem = std::to_string(widths.size()) + " widths for " + std::to_string(points.size()) + " points.";
        return;
    }
    // A cross a point: three lines.
    const std::size_t stride = planVisualizerLines(points.size(), std::max<std::size_t>(input.maxLines / 3, 1), output);
    for (std::size_t point = 0; point < points.size(); point += stride) {
        const double half = widths[constant ? 0 : point] * 0.5;
        const GfVec3d centre(points[point]);
        if (!finite(centre) || !std::isfinite(half) || half <= 0.0) continue;
        for (int axis = 0; axis < 3; ++axis) {
            GfVec3d offset(0.0);
            offset[axis] = half;
            output.lines.push_back({input.localToWorld.Transform(centre - offset), input.localToWorld.Transform(centre + offset), kWidthsColor});
        }
    }
}

}  // namespace usdcc::usd
