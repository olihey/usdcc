#pragma once

// Picking a prim's elements in the viewport, on the CPU (docs/done/PRIMVAR_VIEWER.md §21): Hydra's
// pick names the prim, and this finds the points, faces, face corners, edges, curves or instances
// on it that a click, a marquee or a brush covers. It works the same for every renderer, as it
// reads the prim, not what a renderer drew. Qt-free.

#include "usdcc/usd/stage.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/ray.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

// The domains as PrimvarElements names them, and edges, which no primvar is over: picked edges
// stand for their points, their faces' corners at either end, or their faces (convertElements()).
inline constexpr const char* kPointsDomain = "points";
inline constexpr const char* kFacesDomain = "faces";
inline constexpr const char* kCornersDomain = "face corners";
inline constexpr const char* kEdgesDomain = "edges";
inline constexpr const char* kCurvesDomain = "curves";
inline constexpr const char* kInstancesDomain = "instances";

// A prim's elements in world space at one time, as picking needs them.
struct ElementShape {
    PXR_NS::SdfPath prim;
    // A point-based prim's points, or a PointInstancer's positions (then `instances`).
    std::vector<PXR_NS::GfVec3d> points;
    bool instances = false;
    // A mesh's faces, those whose indices are all in range: the others are left out of every
    // pick, and their corners too.
    std::vector<int> faceCounts;
    std::vector<int> faceIndices;
    std::vector<std::size_t> faceStarts;  // where each face's corners start in faceIndices
    std::vector<bool> faceValid;
    // Whether the faces wind clockwise round their front: a left-handed mesh, or one mirrored by
    // a transform with a negative determinant, but not both.
    bool flipped = false;
    // A mesh's edges, each pair of points once (the lower first), in the order faces reach them;
    // the edge from each corner to the next one of its face.
    std::vector<std::pair<int, int>> edges;
    std::vector<std::size_t> cornerEdges;
    // A curves prim's curves, as many points each.
    std::vector<int> curveCounts;
    std::vector<std::size_t> curveStarts;

    bool isMesh() const { return !faceCounts.empty(); }
    std::size_t corners() const { return faceIndices.size(); }
    // Which domains it has elements in, as a tool offers them.
    std::vector<std::string> domains() const;
    // How many elements a domain has here; 0 for one it doesn't have.
    std::size_t count(const std::string& domain) const;
    // The face a corner is on.
    std::size_t faceOfCorner(std::size_t corner) const;
    // Where an element is drawn and picked: a point, a face's middle, a mark a quarter of the way
    // from a corner's point to its face's middle (as the overlay draws it), an edge's middle, a
    // curve's middle point.
    std::optional<PXR_NS::GfVec3d> centre(const std::string& domain, std::size_t index) const;
};

// Nothing for a prim with no points or positions.
std::optional<ElementShape> elementShape(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time);

// What a camera sees: the matrices of the frame and its size in pixels.
struct ElementView {
    PXR_NS::GfMatrix4d view{1.0};
    PXR_NS::GfMatrix4d projection{1.0};
    PXR_NS::GfVec2d pixels{1.0, 1.0};

    // A world point's normalized device coordinates ([-1, 1]), and nothing behind the camera.
    std::optional<PXR_NS::GfVec2d> project(const PXR_NS::GfVec3d& world) const;
    bool orthographic() const { return projection[3][3] == 1.0; }
    // Whether a face with this world normal at this world point faces the camera.
    bool facing(const PXR_NS::GfVec3d& point, const PXR_NS::GfVec3d& normal) const;
    // How long a world length at a point is on screen, in pixels, across the view.
    double pixelsPerUnit(const PXR_NS::GfVec3d& point) const;
};

// Where a ray first meets a mesh's faces.
struct SurfaceHit {
    std::size_t face = 0;
    PXR_NS::GfVec3d point{0.0, 0.0, 0.0};
    double distance = 0.0;
};
std::optional<SurfaceHit> hitSurface(const ElementShape& shape, const PXR_NS::GfRay& ray);

// The element of `domain` under the cursor at `ndc`, which a click picks and hovering lights up:
// the face there, or the nearest point, corner's mark, edge or curve that is within `tolerance`
// pixels on screen. On a mesh's surface only those of the face there count. Nothing further away.
std::optional<std::size_t> pickElement(const ElementShape& shape, const std::string& domain, const ElementView& view,
                                       const PXR_NS::GfVec2d& ndc, const PXR_NS::GfRay& ray, double tolerance);

// The elements of `domain` whose centres are inside a rectangle of normalized device coordinates.
// Unless `throughSurface`, a mesh's elements only on faces that face the camera: a point or an edge
// on at least one, a face or corner on its own.
std::vector<std::size_t> elementsInRect(const ElementShape& shape, const std::string& domain, const ElementView& view,
                                        const PXR_NS::GfVec2d& ndcMin, const PXR_NS::GfVec2d& ndcMax, bool throughSurface);

// How a brush's effect fades from its middle to its edge.
enum class BrushFalloff {
    Smooth,  // a smoothstep
    Linear,
    Constant,
};
double brushFalloff(BrushFalloff falloff, double distance, double radius);

// The elements of `domain` whose centres are within `radius` of `centre` (world), each with its
// falloff weight, in (0, 1]. Facing as elementsInRect() has it.
std::vector<std::pair<std::size_t, double>> brushElements(const ElementShape& shape, const std::string& domain,
                                                          const ElementView& view, const PXR_NS::GfVec3d& centre,
                                                          double radius, BrushFalloff falloff, bool throughSurface);

// Each element's neighbours in its domain, for smoothing: points along edges, faces across edges,
// corners on the same point and on either side in their face, curves none.
std::vector<std::vector<std::size_t>> elementNeighbours(const ElementShape& shape, const std::string& domain);

// Elements of one domain as another: points as the corners on them, the faces with all their
// points, or the edges with both; faces as their points, corners and edges; corners as their
// points, faces and the edges from them; edges as their two points, their faces' corners on them,
// or their faces. Unchanged for the same domain; empty for a domain the shape doesn't have.
PrimvarElements convertElements(const ElementShape& shape, const PrimvarElements& elements, const std::string& domain);

// The domain a primvar of this interpolation is over on `shape`; empty for constant and for
// varying on curves, which no tool picks.
std::string domainOfInterpolation(const ElementShape& shape, const PXR_NS::TfToken& interpolation);

}  // namespace usdcc::usd
