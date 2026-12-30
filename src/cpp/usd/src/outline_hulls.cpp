#include "usdcc/usd/outline_hulls.h"

#include "usdcc/usd/stage.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/range3d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/base/work/loops.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/propertySpec.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/editTarget.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <unordered_map>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {

// The rays sent from each part to see what it wraps.
constexpr std::size_t kSamples = 256;
// The share of them that has to find a surface facing the part.
constexpr double kFacingShare = 0.8;
// The share that may find the part closer to a surface around it: then it lines that one.
constexpr double kLiningShare = 0.5;
// How far from the model an outline is at most, as a share of the part's diagonal, and of the
// diagonal of all that has its material: a button's outline is as thick as the coat's.
constexpr double kPartGap = 0.05;
constexpr double kGroupGap = 0.02;
// An outline follows its model: a gap this many times the middle one isn't part of it.
constexpr double kGapSpread = 4.0;
// How clearly a part is inside out, or not, from -1 to 1. Flat parts are neither.
constexpr double kTurned = 0.02;
// The share of a material's area on a mesh that has to be outline for its unclear parts to be too.
constexpr double kGroupShare = 0.8;

struct Triangle {
    std::array<GfVec3f, 3> p{};
    std::uint32_t part = 0;
};

GfVec3d normalOf(const Triangle& t) { return GfCross(GfVec3d(t.p[1] - t.p[0]), GfVec3d(t.p[2] - t.p[0])); }

enum class Verdict {
    Model,
    Unclear,
    Outline
};

// Faces of one mesh with one material that hang together by their edges.
struct Part {
    std::size_t mesh = 0;
    std::size_t group = 0;  // one per mesh and material
    std::vector<int> faces;
    std::size_t firstTriangle = 0;
    std::size_t triangles = 0;
    double area = 0.0;
    double diagonal = 0.0;
    Verdict verdict = Verdict::Unclear;
};

struct Group {
    GfRange3d range;
    double area = 0.0;
    double outline = 0.0;
};

struct MeshFaces {
    SdfPath path;
    std::size_t solidFaces = 0;  // with three corners or more
};

struct Scene {
    std::vector<MeshFaces> meshes;
    std::vector<Group> groups;
    std::vector<Part> parts;
    std::vector<Triangle> triangles;  // each part's together
};

// --- Rays ----------------------------------------------------------------------------

// A tree of boxes over a scene's triangles.
class BoxTree {
public:
    explicit BoxTree(const std::vector<Triangle>& triangles) : m_triangles(triangles), m_order(triangles.size()) {
        std::iota(m_order.begin(), m_order.end(), std::uint32_t(0));
        if (triangles.empty()) return;
        m_nodes.reserve(triangles.size() / 2 + 1);
        build(0, std::uint32_t(triangles.size()));
    }

    // Calls hit(distance, triangle) for each triangle the ray meets between `nearest` and
    // `farthest`, in no order. It returns how far to look from then on.
    template <typename Hit>
    void trace(const GfVec3d& from, const GfVec3d& direction, double nearest, double farthest, Hit&& hit) const {
        if (m_nodes.empty()) return;
        std::array<std::uint32_t, 64> stack{};
        std::size_t depth = 0;
        stack[depth++] = 0;
        while (depth > 0) {
            const std::uint32_t at = stack[--depth];
            const Node& node = m_nodes[at];
            if (!meets(node, from, direction, nearest, farthest)) continue;
            if (node.count == 0) {
                stack[depth++] = node.next;
                stack[depth++] = at + 1;
                continue;
            }
            for (std::uint32_t i = node.next; i < node.next + node.count; ++i) {
                const Triangle& triangle = m_triangles[m_order[i]];
                const std::optional<double> distance = meets(triangle, from, direction);
                if (distance && *distance >= nearest && *distance <= farthest) farthest = hit(*distance, triangle);
            }
        }
    }

private:
    struct Node {
        GfVec3f low{0.0f};
        GfVec3f high{0.0f};
        std::uint32_t next = 0;   // the second child, or a leaf's first triangle
        std::uint32_t count = 0;  // a leaf's triangles; 0 for two children, the first right after it
    };

    static bool meets(const Node& node, const GfVec3d& from, const GfVec3d& direction, double nearest, double farthest) {
        for (int axis = 0; axis < 3; ++axis) {
            if (std::abs(direction[axis]) < 1e-12) {
                if (from[axis] < node.low[axis] || from[axis] > node.high[axis]) return false;
                continue;
            }
            double in = (node.low[axis] - from[axis]) / direction[axis];
            double out = (node.high[axis] - from[axis]) / direction[axis];
            if (in > out) std::swap(in, out);
            nearest = std::max(nearest, in);
            farthest = std::min(farthest, out);
        }
        // A flat box is met at one distance, give or take the rounding.
        return nearest <= farthest + 1e-9 * (1.0 + std::abs(farthest));
    }

    static std::optional<double> meets(const Triangle& t, const GfVec3d& from, const GfVec3d& direction) {
        const GfVec3d a(t.p[0]);
        const GfVec3d ab = GfVec3d(t.p[1]) - a;
        const GfVec3d ac = GfVec3d(t.p[2]) - a;
        const GfVec3d across = GfCross(direction, ac);
        const double det = GfDot(ab, across);
        if (det == 0.0) return std::nullopt;
        const GfVec3d offset = from - a;
        const double u = GfDot(offset, across) / det;
        if (!(u >= -1e-6 && u <= 1.0 + 1e-6)) return std::nullopt;
        const GfVec3d other = GfCross(offset, ab);
        const double v = GfDot(direction, other) / det;
        if (!(v >= -1e-6 && u + v <= 1.0 + 1e-6)) return std::nullopt;
        return GfDot(ac, other) / det;
    }

    void build(std::uint32_t first, std::uint32_t last) {
        const std::size_t at = m_nodes.size();
        m_nodes.emplace_back();
        GfVec3f low(std::numeric_limits<float>::max());
        GfVec3f high(std::numeric_limits<float>::lowest());
        for (std::uint32_t i = first; i < last; ++i) {
            for (const GfVec3f& p : m_triangles[m_order[i]].p) {
                for (int axis = 0; axis < 3; ++axis) {
                    low[axis] = std::min(low[axis], p[axis]);
                    high[axis] = std::max(high[axis], p[axis]);
                }
            }
        }
        m_nodes[at].low = low;
        m_nodes[at].high = high;
        if (last - first <= 4) {
            m_nodes[at].next = first;
            m_nodes[at].count = last - first;
            return;
        }
        const GfVec3f size = high - low;
        const int axis = size[0] >= size[1] && size[0] >= size[2] ? 0 : size[1] >= size[2] ? 1
                                                                                           : 2;
        const std::uint32_t middle = first + (last - first) / 2;
        std::nth_element(m_order.begin() + first, m_order.begin() + middle, m_order.begin() + last,
                         [&](std::uint32_t a, std::uint32_t b) { return centre(a, axis) < centre(b, axis); });
        build(first, middle);
        m_nodes[at].next = std::uint32_t(m_nodes.size());
        build(middle, last);
    }

    float centre(std::uint32_t triangle, int axis) const {
        const auto& p = m_triangles[triangle].p;
        return p[0][axis] + p[1][axis] + p[2][axis];
    }

    const std::vector<Triangle>& m_triangles;
    std::vector<std::uint32_t> m_order;
    std::vector<Node> m_nodes;
};

// --- The parts of a stage --------------------------------------------------------------

struct Joined {
    std::vector<int> parent;
    explicit Joined(std::size_t count) : parent(count) { std::iota(parent.begin(), parent.end(), 0); }
    int root(int i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    }
    void join(int a, int b) { parent[root(a)] = root(b); }
};

struct Topology {
    VtIntArray counts;
    VtIntArray indices;
};

// The mesh's faces at `time`; nothing when they don't fit together, or `points` of them.
std::optional<Topology> readTopology(const UsdGeomMesh& mesh, const UsdTimeCode& time, std::size_t points) {
    Topology topology;
    if (!mesh.GetFaceVertexCountsAttr().Get(&topology.counts, time) || !mesh.GetFaceVertexIndicesAttr().Get(&topology.indices, time)) {
        return std::nullopt;
    }
    std::size_t corners = 0;
    for (const int count : topology.counts) {
        if (count < 0) return std::nullopt;
        corners += std::size_t(count);
    }
    if (corners != topology.indices.size()) return std::nullopt;
    for (const int index : topology.indices) {
        if (index < 0 || std::size_t(index) >= points) return std::nullopt;
    }
    return topology;
}

// For each point, the first one in the same place: a file splits a point at every UV or
// normal seam, and a part goes on across one.
std::vector<int> weldedPoints(const VtVec3fArray& points) {
    std::unordered_map<GfVec3f, int, TfHash> first;
    first.reserve(points.size());
    std::vector<int> welded(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) welded[i] = first.try_emplace(points[i], int(i)).first->second;
    return welded;
}

// For each face, which part of its mesh it is in, as the number of one of the part's faces.
std::vector<int> partOfFaces(const Topology& topology, const std::vector<int>& welded, const std::vector<int>& materials) {
    struct Edge {
        int a;
        int b;
        int material;
        int face;
    };
    std::vector<Edge> edges;
    edges.reserve(topology.indices.size());
    std::size_t corner = 0;
    for (std::size_t face = 0; face < topology.counts.size(); ++face) {
        const std::size_t count = std::size_t(topology.counts[face]);
        for (std::size_t i = 0; i < count; ++i) {
            const int a = welded[std::size_t(topology.indices[corner + i])];
            const int b = welded[std::size_t(topology.indices[corner + (i + 1) % count])];
            if (a != b) edges.push_back({std::min(a, b), std::max(a, b), materials[face], int(face)});
        }
        corner += count;
    }
    const auto key = [](const Edge& e) { return std::array<int, 3>{e.a, e.b, e.material}; };
    std::sort(edges.begin(), edges.end(), [&](const Edge& x, const Edge& y) { return key(x) < key(y); });
    Joined joined(topology.counts.size());
    for (std::size_t i = 1; i < edges.size(); ++i) {
        if (key(edges[i - 1]) == key(edges[i])) joined.join(edges[i].face, edges[i - 1].face);
    }
    std::vector<int> part(topology.counts.size());
    for (std::size_t face = 0; face < part.size(); ++face) part[face] = joined.root(int(face));
    return part;
}

void addMesh(Scene& scene, const UsdGeomMesh& mesh, UsdGeomXformCache& transforms) {
    const UsdTimeCode time = UsdTimeCode::EarliestTime();
    VtVec3fArray points;
    if (!mesh.GetPointsAttr().Get(&points, time) || points.empty()) return;
    const std::optional<Topology> topology = readTopology(mesh, time, points.size());
    if (!topology || topology->counts.empty()) return;

    const GfMatrix4d toWorld = transforms.GetLocalToWorldTransform(mesh.GetPrim());
    std::vector<GfVec3f> world(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) world[i] = GfVec3f(toWorld.Transform(GfVec3d(points[i])));
    TfToken orientation;
    mesh.GetOrientationAttr().Get(&orientation, time);
    const bool flipped = (orientation == UsdGeomTokens->leftHanded) != (toWorld.GetDeterminant() < 0.0);

    // 0 is the mesh's own material, then one for each subset that binds one.
    std::vector<int> materials(topology->counts.size(), 0);
    int material = 0;
    for (const UsdGeomSubset& subset : UsdShadeMaterialBindingAPI(mesh).GetMaterialBindSubsets()) {
        ++material;
        VtIntArray faces;
        subset.GetIndicesAttr().Get(&faces, time);
        for (const int face : faces) {
            if (face >= 0 && std::size_t(face) < materials.size()) materials[std::size_t(face)] = material;
        }
    }

    std::vector<std::size_t> firstCorner(topology->counts.size());
    std::size_t corner = 0;
    std::map<int, std::vector<int>> parts;
    const std::vector<int> partOf = partOfFaces(*topology, weldedPoints(points), materials);
    MeshFaces entry{mesh.GetPath(), 0};
    for (std::size_t face = 0; face < topology->counts.size(); ++face) {
        firstCorner[face] = corner;
        corner += std::size_t(topology->counts[face]);
        if (topology->counts[face] < 3) continue;
        ++entry.solidFaces;
        parts[partOf[face]].push_back(int(face));
    }

    std::vector<std::size_t> groupOf(std::size_t(material) + 1, std::numeric_limits<std::size_t>::max());
    for (auto& [root, faces] : parts) {
        std::size_t& group = groupOf[std::size_t(materials[std::size_t(root)])];
        if (group == std::numeric_limits<std::size_t>::max()) {
            group = scene.groups.size();
            scene.groups.emplace_back();
        }
        Part part;
        part.mesh = scene.meshes.size();
        part.group = group;
        part.firstTriangle = scene.triangles.size();
        GfRange3d range;
        for (const int face : faces) {
            const std::size_t first = firstCorner[std::size_t(face)];
            for (int i = 1; i + 1 < topology->counts[std::size_t(face)]; ++i) {
                Triangle triangle;
                triangle.part = std::uint32_t(scene.parts.size());
                triangle.p = {world[std::size_t(topology->indices[first])], world[std::size_t(topology->indices[first + std::size_t(i)])],
                              world[std::size_t(topology->indices[first + std::size_t(i) + 1])]};
                if (flipped) std::swap(triangle.p[1], triangle.p[2]);
                // Leaves out triangles without an area, or with a point that isn't a number.
                const double area = normalOf(triangle).GetLength() / 2.0;
                if (!(area > 0.0) || !std::isfinite(area)) continue;
                part.area += area;
                for (const GfVec3f& p : triangle.p) range.UnionWith(GfVec3d(p));
                scene.triangles.push_back(triangle);
            }
        }
        part.faces = std::move(faces);
        part.triangles = scene.triangles.size() - part.firstTriangle;
        part.diagonal = range.IsEmpty() ? 0.0 : range.GetSize().GetLength();
        scene.groups[group].range.UnionWith(range);
        scene.groups[group].area += part.area;
        scene.parts.push_back(std::move(part));
    }
    scene.meshes.push_back(std::move(entry));
}

// --- Which parts are outline -------------------------------------------------------------

// How far a part's faces look away from its middle: 1 for a ball, -1 for one turned inside out,
// about 0 for something flat.
double outwardness(const Scene& scene, const Part& part) {
    GfVec3d middle(0.0);
    for (std::size_t i = part.firstTriangle; i < part.firstTriangle + part.triangles; ++i) {
        const Triangle& t = scene.triangles[i];
        middle += GfVec3d(t.p[0] + t.p[1] + t.p[2]) / 3.0 * (normalOf(t).GetLength() / 2.0);
    }
    middle /= part.area;
    double sum = 0.0;
    for (std::size_t i = part.firstTriangle; i < part.firstTriangle + part.triangles; ++i) {
        const Triangle& t = scene.triangles[i];
        sum += GfDot(GfVec3d(t.p[0] + t.p[1] + t.p[2]) / 3.0 - middle, normalOf(t)) / 2.0;
    }
    return sum / (part.area * part.diagonal / 2.0);
}

// Whether `part`, which is inside out, wraps a surface that faces it. Rays go from places spread
// evenly over its area.
bool wrapsModel(const Scene& scene, const BoxTree& tree, std::uint32_t index) {
    const Part& part = scene.parts[index];
    const double farthest = std::max(part.diagonal * kPartGap,
                                     scene.groups[part.group].range.GetSize().GetLength() * kGroupGap);
    // An outline can have no thickness in places, where rounding puts either surface first.
    const double touching = farthest * 1e-3;
    std::vector<double> gaps;
    gaps.reserve(kSamples);
    std::size_t lining = 0;
    std::size_t triangle = part.firstTriangle;
    double passed = normalOf(scene.triangles[triangle]).GetLength() / 2.0;
    for (std::size_t sample = 0; sample < kSamples; ++sample) {
        const double wanted = part.area * (double(sample) + 0.5) / double(kSamples);
        while (passed < wanted && triangle + 1 < part.firstTriangle + part.triangles) {
            ++triangle;
            passed += normalOf(scene.triangles[triangle]).GetLength() / 2.0;
        }
        const Triangle& t = scene.triangles[triangle];
        // A place in the triangle, from a sequence that spreads evenly.
        double u = std::fmod(0.5 + double(sample) * 0.7548776662466927, 1.0);
        double v = std::fmod(0.5 + double(sample) * 0.5698402909980532, 1.0);
        if (u + v > 1.0) {
            u = 1.0 - u;
            v = 1.0 - v;
        }
        const GfVec3d from = GfVec3d(t.p[0]) + GfVec3d(t.p[1] - t.p[0]) * u + GfVec3d(t.p[2] - t.p[0]) * v;
        const GfVec3d inward = normalOf(t).GetNormalized();

        std::optional<double> gap;
        tree.trace(from, inward, -touching, farthest, [&](double distance, const Triangle& met) {
            if (met.part == index || GfDot(normalOf(met), inward) >= 0.0) return gap ? *gap : farthest;
            gap = distance;
            return distance;
        });
        if (!gap) continue;
        gaps.push_back(*gap);
        // A lining is inside out too, over what wears it, but closer to what it lines.
        bool lined = false;
        tree.trace(from, -inward, -touching, *gap, [&](double, const Triangle& met) {
            if (met.part != index && GfDot(normalOf(met), inward) < 0.0) lined = true;
            return *gap;
        });
        if (lined) ++lining;
    }
    if (double(gaps.size()) < kFacingShare * double(kSamples)) return false;
    if (double(lining) >= kLiningShare * double(gaps.size())) return false;
    std::nth_element(gaps.begin(), gaps.begin() + std::ptrdiff_t(gaps.size() / 2), gaps.end());
    const double middle = gaps[gaps.size() / 2];
    // Two surfaces in one place aren't an outline: a drink and the glass around it.
    if (middle <= touching) return false;
    const auto follows = std::count_if(gaps.begin(), gaps.end(), [&](double gap) { return gap <= middle * kGapSpread; });
    return double(follows) >= kFacingShare * double(kSamples);
}

void judge(Scene& scene) {
    const BoxTree tree(scene.triangles);
    WorkParallelForN(scene.parts.size(), [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            Part& part = scene.parts[i];
            if (part.triangles == 0 || !(part.diagonal > 0.0)) continue;
            const double outward = outwardness(scene, part);
            if (outward > kTurned) {
                part.verdict = Verdict::Model;
            } else if (outward < -kTurned && wrapsModel(scene, tree, std::uint32_t(i))) {
                part.verdict = Verdict::Outline;
            }
        } }, 1);
    for (const Part& part : scene.parts) {
        if (part.verdict == Verdict::Outline) scene.groups[part.group].outline += part.area;
    }
    for (Part& part : scene.parts) {
        const Group& group = scene.groups[part.group];
        if (part.verdict == Verdict::Unclear && group.outline > 0.0 && group.outline >= group.area * kGroupShare) {
            part.verdict = Verdict::Outline;
        }
    }
}

// --- Editing ---------------------------------------------------------------------------

// One attribute's new value, at a time of the stage or at the default one.
struct ValueEdit {
    UsdAttribute attribute;
    UsdTimeCode time;
    VtValue value;
};

// The edits to one mesh, collected before any is made: a mesh is done whole or not at all.
struct MeshEdits {
    std::vector<ValueEdit> values;
    std::vector<UsdPrim> deactivate;
    std::string refusal;  // a sentence; empty when it can be done
};

std::string layerName(const SdfLayerHandle& layer) { return layer ? layer->GetDisplayName() : "an unknown layer"; }

// Why an opinion of the edit target on `path` wouldn't show over those in `specs`, of which only
// those `says` is true for count. Empty when it would.
template <typename Specs, typename Says>
std::string hiddenBy(const UsdStagePtr& stage, const SdfPath& path, const Specs& specs, const std::string& what, const Says& says) {
    const UsdEditTarget& target = stage->GetEditTarget();
    const SdfPath targetPath = target.MapToSpecPath(path);
    const bool inVariant = targetPath.ContainsPrimVariantSelection();
    const SdfLayerHandleVector stack = stage->GetLayerStack(/*includeSessionLayers=*/true);
    const auto targetPlace = std::find(stack.begin(), stack.end(), target.GetLayer());
    for (const auto& spec : specs) {
        if (!spec || !says(spec)) continue;
        const SdfLayerHandle layer = spec->GetLayer();
        const auto place = std::find(stack.begin(), stack.end(), layer);
        if (place == stack.end()) continue;
        // What any layer of the stage says of the prim itself is stronger than its variants.
        const bool hides = spec->GetPath() == path ? inVariant || place < targetPlace : spec->GetPath() == targetPath && place < targetPlace;
        if (!hides) continue;
        if (layer == target.GetLayer()) return "Its " + what + " is set outside the variant, which is stronger than the variant.";
        return "A stronger layer, " + layerName(layer) + ", has its " + what + ": an edit in " + layerName(target.GetLayer()) + " wouldn't show.";
    }
    return {};
}

std::string primRefusal(const UsdPrim& prim) {
    const SdfLayerHandle layer = prim.GetStage()->GetEditTarget().GetLayer();
    if (!layer) return "The stage has no edit target.";
    if (!layer->PermissionToEdit()) return layerName(layer) + ", the edit target, is locked.";
    if (!editTargetReaches(prim)) return "The edit target's variant doesn't reach it.";
    return {};
}

void deactivate(MeshEdits& edits, const UsdPrim& prim) {
    if (edits.refusal.empty()) {
        edits.refusal = hiddenBy(prim.GetStage(), prim.GetPath(), prim.GetPrimStack(), "active state", [](const SdfPrimSpecHandle& spec) { return spec->HasActive(); });
    }
    edits.deactivate.push_back(prim);
}

// Adds an edit for each time `attribute` has a value at, the default one too: change(value)
// makes the new one, and returns whether there is one.
template <typename Change>
void changeValues(MeshEdits& edits, const UsdAttribute& attribute, const Change& change) {
    if (!attribute || !attribute.HasAuthoredValue()) return;
    if (edits.refusal.empty()) {
        edits.refusal = hiddenBy(attribute.GetStage(), attribute.GetPath(), attribute.GetPropertyStack(), attribute.GetName().GetString(), [](const SdfPropertySpecHandle& spec) {
            return spec->HasField(SdfFieldKeys->Default) || spec->HasField(SdfFieldKeys->TimeSamples);
        });
    }
    std::vector<double> samples;
    attribute.GetTimeSamples(&samples);
    std::vector<UsdTimeCode> times(samples.begin(), samples.end());
    times.push_back(UsdTimeCode::Default());
    for (const UsdTimeCode& time : times) {
        VtValue value;
        if (attribute.Get(&value, time) && change(value)) edits.values.push_back({attribute, time, std::move(value)});
    }
}

// Keeps the elements `kept` of an array that has `count` of them, `size` values each. Leaves one
// of another length as it is: it didn't fit its mesh before either.
void keepElements(MeshEdits& edits, const UsdAttribute& attribute, const VtIntArray& kept, std::size_t count, int size = 1) {
    changeValues(edits, attribute, [&](VtValue& value) {
        if (size < 1 || !value.IsArrayValued() || value.GetArraySize() != count * std::size_t(size)) return false;
        if (kept.empty()) {
            value = attribute.GetTypeName().GetDefaultValue();
            return true;
        }
        VtValue left;
        std::string error;
        if (!UsdGeomPrimvar::ComputeFlattened(&left, value, kept, size, &error) || !error.empty() || left.IsEmpty()) return false;
        value = std::move(left);
        return true;
    });
}

// Keeps the faces of a list of them, by their new numbers. Returns whether any is left.
bool keepFaces(MeshEdits& edits, const UsdAttribute& attribute, const std::vector<int>& newFace) {
    bool any = false;
    changeValues(edits, attribute, [&](VtValue& value) {
        if (!value.IsHolding<VtIntArray>() || value.GetArraySize() == 0) return false;
        VtIntArray left;
        for (const int face : value.UncheckedGet<VtIntArray>()) {
            if (face >= 0 && std::size_t(face) < newFace.size() && newFace[std::size_t(face)] >= 0) left.push_back(newFace[std::size_t(face)]);
        }
        any = any || !left.empty();
        value = VtValue::Take(left);
        return true;
    });
    return any;
}

MeshEdits cutFaces(const UsdGeomMesh& mesh, const std::vector<int>& faces) {
    MeshEdits edits;
    const UsdAttribute countsAttr = mesh.GetFaceVertexCountsAttr();
    const UsdAttribute indicesAttr = mesh.GetFaceVertexIndicesAttr();
    if (countsAttr.GetNumTimeSamples() > 1 || indicesAttr.GetNumTimeSamples() > 1) {
        edits.refusal = "Its faces are animated.";
        return edits;
    }
    VtIntArray counts;
    countsAttr.Get(&counts, UsdTimeCode::EarliestTime());

    VtIntArray keptFaces;
    VtIntArray keptCorners;
    std::vector<int> newFace(counts.size(), -1);
    std::size_t corners = 0;
    for (std::size_t face = 0; face < counts.size(); ++face) {
        if (!std::binary_search(faces.begin(), faces.end(), int(face))) {
            newFace[face] = int(keptFaces.size());
            keptFaces.push_back(int(face));
            for (int i = 0; i < counts[face]; ++i) keptCorners.push_back(int(corners) + i);
        }
        corners += std::size_t(counts[face]);
    }

    keepElements(edits, countsAttr, keptFaces, counts.size());
    keepElements(edits, indicesAttr, keptCorners, corners);
    const auto keepOf = [&](const UsdAttribute& attribute, const TfToken& interpolation, int size) {
        if (interpolation == UsdGeomTokens->uniform) keepElements(edits, attribute, keptFaces, counts.size(), size);
        if (interpolation == UsdGeomTokens->faceVarying) keepElements(edits, attribute, keptCorners, corners, size);
    };
    keepOf(mesh.GetNormalsAttr(), mesh.GetNormalsInterpolation(), 1);
    for (const UsdGeomPrimvar& primvar : UsdGeomPrimvarsAPI(mesh).GetPrimvarsWithAuthoredValues()) {
        if (primvar.IsIndexed()) {
            keepOf(primvar.GetIndicesAttr(), primvar.GetInterpolation(), 1);
        } else {
            keepOf(primvar.GetAttr(), primvar.GetInterpolation(), primvar.GetElementSize());
        }
    }
    keepFaces(edits, mesh.GetHoleIndicesAttr(), newFace);
    for (const UsdGeomSubset& subset : UsdGeomSubset::GetAllGeomSubsets(mesh)) {
        TfToken element;
        subset.GetElementTypeAttr().Get(&element);
        if (element == UsdGeomTokens->face && !keepFaces(edits, subset.GetIndicesAttr(), newFace)) deactivate(edits, subset.GetPrim());
    }
    return edits;
}

// Whether something other than its subsets is below the mesh: deactivating it would take that too.
bool hasOtherChildren(const UsdPrim& prim) {
    const auto children = prim.GetChildren();
    return std::any_of(children.begin(), children.end(), [](const UsdPrim& child) { return !child.IsA<UsdGeomSubset>(); });
}

void author(const UsdStagePtr& stage, const std::vector<MeshEdits>& all) {
    const UsdEditTarget& target = stage->GetEditTarget();
    const SdfLayerHandle layer = target.GetLayer();
    const SdfLayerOffset toLayer = target.GetMapFunction().GetTimeOffset().GetInverse();
    const SdfChangeBlock block;
    for (const MeshEdits& edits : all) {
        for (const ValueEdit& edit : edits.values) {
            const SdfPath path = target.MapToSpecPath(edit.attribute.GetPath());
            if (!layer->HasSpec(path) &&
                !SdfJustCreatePrimAttributeInLayer(layer, path, edit.attribute.GetTypeName(), edit.attribute.GetVariability(), edit.attribute.IsCustom())) {
                continue;
            }
            if (edit.time.IsDefault()) {
                layer->SetField(path, SdfFieldKeys->Default, edit.value);
            } else {
                layer->SetTimeSample(path, toLayer * edit.time.GetValue(), edit.value);
            }
        }
        for (const UsdPrim& prim : edits.deactivate) {
            const SdfPath path = target.MapToSpecPath(prim.GetPath());
            if (SdfJustCreatePrimInLayer(layer, path)) layer->SetField(path, SdfFieldKeys->Active, false);
        }
    }
}

}  // namespace

std::vector<OutlineHull> findOutlineHulls(const UsdStagePtr& stage) {
    Scene scene;
    UsdGeomXformCache transforms(UsdTimeCode::EarliestTime());
    for (const UsdPrim& prim : stage->Traverse()) {
        if (const UsdGeomMesh mesh(prim); mesh) addMesh(scene, mesh, transforms);
    }
    judge(scene);

    std::vector<OutlineHull> hulls(scene.meshes.size());
    for (const Part& part : scene.parts) {
        if (part.verdict != Verdict::Outline) continue;
        std::vector<int>& faces = hulls[part.mesh].faces;
        faces.insert(faces.end(), part.faces.begin(), part.faces.end());
    }
    for (std::size_t i = 0; i < hulls.size(); ++i) {
        hulls[i].mesh = scene.meshes[i].path;
        hulls[i].whole = hulls[i].faces.size() == scene.meshes[i].solidFaces;
        std::sort(hulls[i].faces.begin(), hulls[i].faces.end());
    }
    std::erase_if(hulls, [](const OutlineHull& hull) { return hull.faces.empty(); });
    return hulls;
}

OutlineRemoval removeOutlineHulls(const UsdStagePtr& stage) {
    OutlineRemoval removal;
    for (const UsdPrim& prim : stage->Traverse()) {
        if (prim.IsInstance()) ++removal.instances;
    }
    std::vector<MeshEdits> all;
    for (const OutlineHull& hull : findOutlineHulls(stage)) {
        const UsdGeomMesh mesh(stage->GetPrimAtPath(hull.mesh));
        const bool whole = hull.whole && !hasOtherChildren(mesh.GetPrim());
        MeshEdits edits;
        std::string refusal = primRefusal(mesh.GetPrim());
        if (refusal.empty()) {
            if (whole) {
                deactivate(edits, mesh.GetPrim());
            } else {
                edits = cutFaces(mesh, hull.faces);
            }
            refusal = edits.refusal;
        }
        if (!refusal.empty()) {
            removal.skipped.emplace_back(hull.mesh, std::move(refusal));
            continue;
        }
        if (whole) {
            removal.deactivated.push_back(hull.mesh);
        } else {
            removal.cut.emplace_back(hull.mesh, hull.faces.size());
        }
        all.push_back(std::move(edits));
    }
    if (!all.empty()) author(stage, all);
    return removal;
}

}  // namespace usdcc::usd
