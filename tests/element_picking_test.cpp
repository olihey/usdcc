// Picking a prim's elements on the CPU (docs/done/PRIMVAR_VIEWER.md §21): the shape read from a
// mesh, curves and an instancer, a click, a marquee with and without the faces turned away, a
// brush's weights, neighbours, and elements of one domain as another. Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/element_picking.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/math.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <algorithm>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {
// Two quads side by side in z = 0, facing +z, sharing the edge between points 1 and 4; a cube
// moved to x = 10; three curves; an instancer.
const char* const kStage = R"(#usda 1.0
def Mesh "Grid"
{
    int[] faceVertexCounts = [4, 4]
    int[] faceVertexIndices = [0, 1, 4, 3, 1, 2, 5, 4]
    point3f[] points = [(0, 0, 0), (1, 0, 0), (2, 0, 0), (0, 1, 0), (1, 1, 0), (2, 1, 0)]
}

def Mesh "Broken"
{
    int[] faceVertexCounts = [3, 3]
    int[] faceVertexIndices = [0, 1, 2, 0, 1, 9]
    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
}

def Xform "Moved" (
)
{
    double3 xformOp:translate = (10, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def Mesh "Grid"
    {
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    }
}

def Mesh "LeftHanded"
{
    uniform token orientation = "leftHanded"
    int[] faceVertexCounts = [4]
    int[] faceVertexIndices = [0, 1, 2, 3]
    point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
}

def Xform "Mirrored"
{
    double3 xformOp:scale = (1, 1, -1)
    uniform token[] xformOpOrder = ["xformOp:scale"]

    def Mesh "Grid"
    {
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    }
}

def BasisCurves "Curves"
{
    uniform token type = "linear"
    int[] curveVertexCounts = [2, 3, 2]
    point3f[] points = [(0, 0, 0), (0, 1, 0), (1, 0, 0), (1, 1, 0), (1, 2, 0), (2, 0, 0), (2, 1, 0)]
}

def PointInstancer "Instancer"
{
    point3f[] positions = [(0, 0, 0), (5, 0, 0)]
    int[] protoIndices = [0, 0]
}
)";

UsdStageRefPtr makeStage() {
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(kStage);
    return UsdStage::Open(layer);
}

ElementShape shapeOf(const UsdStageRefPtr& stage, const char* path) {
    return *elementShape(stage->GetPrimAtPath(SdfPath(path)), UsdTimeCode::Default());
}

// A camera at (1, 0.5, 5) looking down -z at the grid, or from behind it at z = -5.
ElementView viewFrom(double z) {
    GfFrustum frustum;
    frustum.SetPerspective(60.0, 1.0, 0.1, 100.0);
    frustum.SetPosition(GfVec3d(1.0, 0.5, z));
    if (z < 0) frustum.SetRotation(GfRotation(GfVec3d(0, 1, 0), 180.0));
    ElementView view;
    view.view = frustum.ComputeViewMatrix();
    view.projection = frustum.ComputeProjectionMatrix();
    view.pixels = GfVec2d(1000.0, 1000.0);
    return view;
}

GfRay rayThrough(const GfVec2d& ndc) {
    GfFrustum frustum;
    frustum.SetPerspective(60.0, 1.0, 0.1, 100.0);
    frustum.SetPosition(GfVec3d(1.0, 0.5, 5.0));
    return frustum.ComputePickRay(ndc);
}

GfVec2d ndcOf(const ElementView& view, const GfVec3d& world) { return *view.project(world); }

std::vector<std::size_t> list(std::initializer_list<std::size_t> items) { return items; }
}  // namespace

USDCC_TEST(element_picking_shape) {
    const UsdStageRefPtr stage = makeStage();
    const ElementShape grid = shapeOf(stage, "/Grid");
    CHECK(grid.isMesh(), "the grid is a mesh");
    CHECK(grid.count(kPointsDomain) == 6 && grid.count(kFacesDomain) == 2 && grid.count(kCornersDomain) == 8,
          "6 points, 2 faces, 8 corners");
    // 4 + 4 edges less the one they share.
    CHECK(grid.count(kEdgesDomain) == 7, "7 edges, got %zu", grid.count(kEdgesDomain));
    CHECK(grid.edges[grid.cornerEdges[1]] == std::make_pair(1, 4), "corner 1 runs from point 1 to 4");
    CHECK(grid.cornerEdges[1] == grid.cornerEdges[7], "the shared edge is one: from corner 1 and corner 7");
    CHECK(grid.faceOfCorner(3) == 0 && grid.faceOfCorner(4) == 1, "corners know their faces");
    CHECK(GfIsClose(*grid.centre(kFacesDomain, 1), GfVec3d(1.5, 0.5, 0), 1e-9), "a face's centre is its middle");
    CHECK(GfIsClose(*grid.centre(kCornersDomain, 0), GfVec3d(0.125, 0.125, 0), 1e-9), "a corner's mark is a quarter in");
    CHECK(GfIsClose(*grid.centre(kEdgesDomain, grid.cornerEdges[1]), GfVec3d(1, 0.5, 0), 1e-9), "an edge's centre is its middle");

    const ElementShape moved = shapeOf(stage, "/Moved/Grid");
    CHECK(GfIsClose(moved.points[2], GfVec3d(11, 1, 0), 1e-9), "points are in world space");

    const ElementShape broken = shapeOf(stage, "/Broken");
    CHECK(broken.faceValid[0] && !broken.faceValid[1], "a face with a point out of range is left out");
    CHECK(!broken.centre(kFacesDomain, 1), "and has no centre");

    const ElementShape curves = shapeOf(stage, "/Curves");
    CHECK(curves.count(kCurvesDomain) == 3 && !curves.isMesh(), "three curves");
    CHECK(GfIsClose(*curves.centre(kCurvesDomain, 1), GfVec3d(1, 1, 0), 1e-9), "a curve's centre is its middle point");

    const ElementShape instancer = shapeOf(stage, "/Instancer");
    CHECK(instancer.instances && instancer.count(kInstancesDomain) == 2 && instancer.count(kPointsDomain) == 0,
          "an instancer has instances, not points");
    CHECK(!elementShape(stage->GetPseudoRoot(), UsdTimeCode::Default()), "a prim without points has no shape");
}

USDCC_TEST(element_picking_click) {
    const UsdStageRefPtr stage = makeStage();
    const ElementShape grid = shapeOf(stage, "/Grid");
    const ElementView view = viewFrom(5.0);

    // Just inside the right quad, near point 2 at (2, 0).
    const GfVec2d nearPoint2 = ndcOf(view, GfVec3d(1.9, 0.1, 0));
    const GfRay ray = rayThrough(nearPoint2);
    const std::optional<SurfaceHit> hit = hitSurface(grid, ray);
    CHECK(hit && hit->face == 1, "the ray hits the right face");
    CHECK(hit && GfIsClose(hit->point, GfVec3d(1.9, 0.1, 0), 1e-6), "where the cursor is");
    CHECK(pickElement(grid, kFacesDomain, view, nearPoint2, ray, 8.0) == std::optional<std::size_t>(1), "face 1");
    // Only what the cursor is on: not the nearest of the face from anywhere on it.
    const auto at = [&](const char* domain, const GfVec3d& point) {
        const GfVec2d ndc = ndcOf(view, point);
        return pickElement(grid, domain, view, ndc, rayThrough(ndc), 8.0);
    };
    CHECK(at(kPointsDomain, GfVec3d(1.99, 0.01, 0)) == std::optional<std::size_t>(2), "on point 2");
    CHECK(at(kCornersDomain, GfVec3d(1.875, 0.125, 0)) == std::optional<std::size_t>(5), "on corner 5's mark, point 2's in face 1");
    for (const char* domain : {kPointsDomain, kCornersDomain, kEdgesDomain}) {
        CHECK(!at(domain, GfVec3d(1.5, 0.5, 0)), "none from the face's middle: %s", domain);
    }
    CHECK(at(kFacesDomain, GfVec3d(1.5, 0.5, 0)) == std::optional<std::size_t>(1), "but the face");
    // On the shared edge away from its middle, from the left face.
    const GfVec2d nearShared = ndcOf(view, GfVec3d(0.99, 0.8, 0));
    const std::optional<std::size_t> edge = pickElement(grid, kEdgesDomain, view, nearShared, rayThrough(nearShared), 8.0);
    CHECK(edge && grid.edges[*edge] == std::make_pair(1, 4), "the shared edge");

    // Off the mesh: a point within the tolerance, nothing else.
    const GfVec2d outside = ndcOf(view, GfVec3d(2.02, 1.02, 0));
    const GfRay missing = rayThrough(outside);
    CHECK(!hitSurface(grid, missing), "the ray misses");
    CHECK(pickElement(grid, kPointsDomain, view, outside, missing, 20.0) == std::optional<std::size_t>(5), "point 5 is near");
    CHECK(!pickElement(grid, kPointsDomain, view, outside, missing, 1.0), "not within a pixel");
    CHECK(pickElement(grid, kEdgesDomain, view, outside, missing, 20.0).has_value(), "an edge too");
    CHECK(!pickElement(grid, kFacesDomain, view, outside, missing, 20.0), "no face off the mesh");

    const ElementShape curves = shapeOf(stage, "/Curves");
    const GfVec2d onCurve = ndcOf(view, GfVec3d(1, 1, 0));
    CHECK(pickElement(curves, kCurvesDomain, view, onCurve, rayThrough(onCurve), 4.0) == std::optional<std::size_t>(1), "the middle curve");
}

USDCC_TEST(element_picking_rect) {
    const UsdStageRefPtr stage = makeStage();
    const ElementShape grid = shapeOf(stage, "/Grid");
    const ElementView front = viewFrom(5.0);
    // Around the right half: points 1, 2, 4, 5 and face 1.
    const GfVec2d low = ndcOf(front, GfVec3d(0.9, -0.1, 0)), high = ndcOf(front, GfVec3d(2.1, 1.1, 0));
    CHECK(elementsInRect(grid, kPointsDomain, front, low, high, false) == list({1, 2, 4, 5}), "the right four points");
    CHECK(elementsInRect(grid, kFacesDomain, front, low, high, false) == list({1}), "the right face");
    // Face 0's corners on points 1 and 4 are marked a quarter of the way into it, outside.
    CHECK(elementsInRect(grid, kCornersDomain, front, low, high, false) == list({4, 5, 6, 7}), "face 1's corners");

    // From behind, the faces are turned away: nothing but through them.
    const ElementView back = viewFrom(-5.0);
    const GfVec2d everywhereLow(-1, -1), everywhereHigh(1, 1);
    CHECK(elementsInRect(grid, kFacesDomain, back, everywhereLow, everywhereHigh, false).empty(), "faces turned away");
    CHECK(elementsInRect(grid, kPointsDomain, back, everywhereLow, everywhereHigh, false).empty(), "and their points");
    CHECK(elementsInRect(grid, kFacesDomain, back, everywhereLow, everywhereHigh, true).size() == 2, "through the surface");
    CHECK(elementsInRect(grid, kEdgesDomain, back, everywhereLow, everywhereHigh, true).size() == 7, "every edge");

    // A left-handed quad winding towards +z faces -z: seen from behind, not from in front.
    const ElementShape left = shapeOf(stage, "/LeftHanded");
    CHECK(elementsInRect(left, kFacesDomain, front, everywhereLow, everywhereHigh, false).empty(), "left-handed: turned away");
    CHECK(elementsInRect(left, kFacesDomain, back, everywhereLow, everywhereHigh, false).size() == 1, "and facing from behind");
    // Mirrored in z, its front turns to -z as well.
    const ElementShape mirrored = shapeOf(stage, "/Mirrored/Grid");
    CHECK(mirrored.flipped && elementsInRect(mirrored, kFacesDomain, back, everywhereLow, everywhereHigh, false).size() == 1,
          "a negative scale flips it");
}

USDCC_TEST(element_picking_brush) {
    CHECK(brushFalloff(BrushFalloff::Smooth, 0.0, 1.0) == 1.0, "full in the middle");
    CHECK(GfIsClose(brushFalloff(BrushFalloff::Smooth, 0.5, 1.0), 0.5, 1e-12), "half way");
    CHECK(brushFalloff(BrushFalloff::Linear, 0.25, 1.0) == 0.75, "linear");
    CHECK(brushFalloff(BrushFalloff::Constant, 0.99, 1.0) == 1.0, "constant");
    CHECK(brushFalloff(BrushFalloff::Constant, 1.01, 1.0) == 0.0, "nothing outside");

    const UsdStageRefPtr stage = makeStage();
    const ElementShape grid = shapeOf(stage, "/Grid");
    const ElementView front = viewFrom(5.0);
    const auto weights = brushElements(grid, kPointsDomain, front, GfVec3d(1, 0, 0), 1.05, BrushFalloff::Linear, false);
    std::vector<std::size_t> points;
    for (const auto& [point, weight] : weights) points.push_back(point);
    CHECK(points == list({0, 1, 2, 4}), "the points within reach of (1, 0)");
    const auto full = std::find_if(weights.begin(), weights.end(), [](const auto& each) { return each.first == 1; });
    CHECK(full != weights.end() && GfIsClose(full->second, 1.0, 1e-12), "full weight at the middle");
    CHECK(brushElements(grid, kPointsDomain, viewFrom(-5.0), GfVec3d(1, 0, 0), 1.05, BrushFalloff::Linear, false).empty(),
          "nothing on faces turned away");

    CHECK(front.pixelsPerUnit(GfVec3d(1, 0.5, 0)) > 100.0, "a unit five away is wide on screen");
}

USDCC_TEST(element_picking_neighbours) {
    const UsdStageRefPtr stage = makeStage();
    const ElementShape grid = shapeOf(stage, "/Grid");
    const auto points = elementNeighbours(grid, kPointsDomain);
    CHECK(points[1] == list({0, 2, 4}), "point 1 has three along edges");
    const auto faces = elementNeighbours(grid, kFacesDomain);
    CHECK(faces[0] == list({1}) && faces[1] == list({0}), "the faces share an edge");
    const auto corners = elementNeighbours(grid, kCornersDomain);
    // Corner 1 (point 1, face 0): corners 0 and 2 in its face, corner 4 on the same point.
    CHECK(corners[1] == list({0, 2, 4}), "corner 1's neighbours");
    const ElementShape curves = shapeOf(stage, "/Curves");
    CHECK(elementNeighbours(curves, kPointsDomain)[3] == list({2, 4}), "a curve's points along it");
}

USDCC_TEST(element_picking_convert) {
    const UsdStageRefPtr stage = makeStage();
    const ElementShape grid = shapeOf(stage, "/Grid");
    const SdfPath path("/Grid");
    const PrimvarElements shared{path, kEdgesDomain, {grid.cornerEdges[1]}};
    CHECK(convertElements(grid, shared, kPointsDomain).indices == list({1, 4}), "an edge's two points");
    CHECK(convertElements(grid, shared, kCornersDomain).indices == list({1, 2, 4, 7}), "its faces' corners on it");
    CHECK(convertElements(grid, shared, kFacesDomain).indices == list({0, 1}), "the faces it's on");

    const PrimvarElements face{path, kFacesDomain, {1}};
    CHECK(convertElements(grid, face, kPointsDomain).indices == list({1, 2, 4, 5}), "a face's points");
    CHECK(convertElements(grid, face, kCornersDomain).indices == list({4, 5, 6, 7}), "its corners");
    CHECK(convertElements(grid, face, kEdgesDomain).indices.size() == 4, "its edges");

    const PrimvarElements three{path, kPointsDomain, {1, 2, 4}};
    CHECK(convertElements(grid, three, kFacesDomain).indices.empty(), "no face has all its points among three");
    CHECK(convertElements(grid, three, kCornersDomain).indices == list({1, 2, 4, 5, 7}), "the corners on them");
    CHECK(convertElements(grid, three, kPointsDomain) == three, "the same domain as it is");

    CHECK(domainOfInterpolation(grid, UsdGeomTokens->faceVarying) == kCornersDomain, "faceVarying is over corners");
    CHECK(domainOfInterpolation(grid, UsdGeomTokens->uniform) == kFacesDomain, "uniform over faces");
    CHECK(domainOfInterpolation(grid, UsdGeomTokens->varying) == kPointsDomain, "varying over points");
    CHECK(domainOfInterpolation(grid, UsdGeomTokens->constant).empty(), "constant over nothing picked");
    const ElementShape curves = shapeOf(stage, "/Curves");
    CHECK(domainOfInterpolation(curves, UsdGeomTokens->uniform) == kCurvesDomain, "a curve's uniform is per curve");
    CHECK(domainOfInterpolation(curves, UsdGeomTokens->varying).empty(), "its varying is per segment end");
    const ElementShape instancer = shapeOf(stage, "/Instancer");
    CHECK(domainOfInterpolation(instancer, UsdGeomTokens->vertex) == kInstancesDomain, "an instancer's are per instance");
}
