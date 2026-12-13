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

// The schema attributes that are drawn as their primvars are, with their interpolation.
struct SchemaVector {
    const char* name;
    bool normals;  // its interpolation is GetNormalsInterpolation()'s; the others' is vertex
};
constexpr SchemaVector kSchemaVectors[] = {{"normals", true}, {"velocities", false}, {"accelerations", false}};

// A value or an array of them as GfVec3f: empty for any other type.
std::vector<GfVec3f> vectorsOf(const VtValue& value) {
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

// Builds world-space lines from local anchors and directions, keeping to the budget.
class LineMaker {
public:
    LineMaker(const VisualizerInput& input, VisualizerOutput& output, GfVec4f color)
        : m_input(input), m_output(output), m_color(color) {
        m_normalMatrix = input.localToWorld.GetInverse().GetTranspose();
    }

    void plan(std::size_t elements) {
        m_output.elements = elements;
        const std::size_t budget = std::max<std::size_t>(m_input.maxLines, 1);
        m_output.stride = elements > budget ? (elements + budget - 1) / budget : 1;
        m_output.lines.reserve(std::min(elements, budget));
    }

    bool wanted(std::size_t element) const { return element % m_output.stride == 0; }

    // `facing`, when not zero, is the face's own normal (local) that `direction` should agree with.
    void add(const GfVec3d& anchor, const GfVec3d& direction, const GfVec3d& facing = GfVec3d(0.0)) {
        if (!finite(anchor) || !finite(direction)) return;
        GfVec3d world = m_normalMatrix.TransformDir(direction);
        const double length = world.GetLength();
        if (length <= 0.0) return;
        const PrimvarVisualizerOptions& options = m_input.options;
        world = options.scaleByValue ? world * options.length : world / length * options.length;
        GfVec4f color = m_color;
        if (options.markFlipped && facing != GfVec3d(0.0) && GfDot(direction, facing) < 0.0) {
            color = kFlippedColor;
            ++m_output.flipped;
        }
        const GfVec3d start = m_input.localToWorld.Transform(anchor);
        m_output.lines.push_back({start, start + world, color});
    }

private:
    const VisualizerInput& m_input;
    VisualizerOutput& m_output;
    GfVec4f m_color;
    GfMatrix4d m_normalMatrix{1.0};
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
        for (const SchemaVector& vector : kSchemaVectors) {
            const UsdAttribute attribute = prim.GetAttribute(TfToken(vector.name));
            if (!attribute || !attribute.HasAuthoredValue() || has(vector.name)) continue;
            VisualizerSubject subject;
            subject.name = vector.name;
            subject.source = VisualizerSource::Attribute;
            subject.type = attribute.GetTypeName();
            subject.interpolation = vector.normals ? pointBased.GetNormalsInterpolation() : UsdGeomTokens->vertex;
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
        if (!visualizer.build) continue;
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

bool readVisualizerInput(const UsdPrim& prim, const VisualizerSubject& subject, UsdTimeCode time, VisualizerInput& input) {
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
    const std::vector<GfVec3f> normals = vectorsOf(input.values);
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

}  // namespace usdcc::usd
