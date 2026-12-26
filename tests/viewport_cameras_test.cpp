// The viewport's cameras (docs/done/VIEWPORT_CAMERA.md §11): what a camera is described as from
// its attributes, the lines built for it (a short frustum of one size on the screen, the
// real one when it's selected), the camera looked through left out, a click on the lines,
// the box Fit to View frames, and the cache that follows the stage. Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/camera_gizmos.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>

#include <algorithm>
#include <cmath>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {
UsdStageRefPtr cameraStage() {
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->ImportFromString(R"(#usda 1.0
(
    upAxis = "Y"
    metersPerUnit = 1
)
def Camera "Persp" {
    float focalLength = 50
    float horizontalAperture = 36
    float verticalAperture = 24
    float2 clippingRange = (1, 1000)
    float focusDistance = 8
    double3 xformOp:translate = (0, 2, 10)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
def Camera "Ortho" {
    token projection = "orthographic"
    float horizontalAperture = 40
    float verticalAperture = 20
    double3 xformOp:translate = (5, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
def Camera "Scaled" {
    float3 xformOp:scale = (3, 3, 3)
    uniform token[] xformOpOrder = ["xformOp:scale"]
}
def Camera "Shifted" {
    float focalLength = 50
    float horizontalAperture = 36
    float horizontalApertureOffset = 18
}
def Camera "Hidden" {
    token visibility = "invisible"
}
def Camera "Guide" {
    uniform token purpose = "guide"
}
def Xform "NotACamera" {
}
class Xform "Proto" {
    def Camera "Inner" {
    }
}
def Xform "Instance" (
    instanceable = true
    references = </Proto>
) {
}
)");
    return UsdStage::Open(layer);
}

template <typename T>
const T* find(const std::vector<T>& items, const char* path) {
    const auto it = std::find_if(items.begin(), items.end(), [path](const T& item) { return item.path == SdfPath(path); });
    return it == items.end() ? nullptr : &*it;
}

double reach(const PrimGizmo& gizmo, const GfVec3d& centre) {
    double farthest = 0.0;
    for (const auto& line : gizmo.geometry.lines) {
        farthest = std::max({farthest, (line.a - centre).GetLength(), (line.b - centre).GetLength()});
    }
    return farthest;
}

bool hasEnd(const PrimGizmo& gizmo, const GfVec3d& point) {
    return std::any_of(gizmo.geometry.lines.begin(), gizmo.geometry.lines.end(),
                       [&point](const auto& line) { return GfIsClose(line.a, point, 1e-9) || GfIsClose(line.b, point, 1e-9); });
}

// A view from `distance` up the z axis, looking down it at the origin: 800 pixels square.
GizmoView viewFrom(double distance) {
    GfFrustum frustum;
    frustum.SetPosition(GfVec3d(0, 0, distance));
    frustum.SetPerspective(45.0, 1.0, 0.1, 1000.0);
    GizmoView view;
    view.viewMatrix = frustum.ComputeViewMatrix();
    view.projMatrix = frustum.ComputeProjectionMatrix();
    view.viewport = GfVec2d(800, 800);
    return view;
}

GfVec2d ndcOf(const GizmoView& view, const GfVec3d& point) {
    const GfVec4d clip = GfVec4d(point[0], point[1], point[2], 1.0) * (view.viewMatrix * view.projMatrix);
    return GfVec2d(clip[0] / clip[3], clip[1] / clip[3]);
}
}  // namespace

USDCC_TEST(viewport_cameras_described) {
    const UsdStageRefPtr stage = cameraStage();
    const std::vector<CameraDesc> cameras = collectCameras(stage, UsdTimeCode::Default());

    const CameraDesc* persp = find(cameras, "/Persp");
    CHECK(persp && !persp->orthographic && GfIsClose(persp->window.GetMax(), GfVec2d(0.36, 0.24), 1e-6) &&
              GfIsClose(persp->window.GetMin(), GfVec2d(-0.36, -0.24), 1e-6),
          "a perspective camera: half its aperture over its focal length, at a distance of 1");
    CHECK(persp && persp->nearClip == 1.0 && persp->farClip == 1000.0 && persp->focusDistance == 8.0 &&
              GfIsClose(persp->toWorld.ExtractTranslation(), GfVec3d(0, 2, 10), 1e-9),
          "its clipping range, focus distance and place");
    const CameraDesc* ortho = find(cameras, "/Ortho");
    CHECK(ortho && ortho->orthographic && GfIsClose(ortho->window.GetMax(), GfVec2d(2, 1), 1e-6) && ortho->focusDistance == 0.0,
          "an orthographic camera: its aperture in the stage's units (a tenth of it), no focus");
    const CameraDesc* scaled = find(cameras, "/Scaled");
    CHECK(scaled && GfIsClose(scaled->toWorld.TransformDir(GfVec3d(1, 0, 0)).GetLength(), 1.0, 1e-9),
          "a camera's scale isn't in its frame");
    const CameraDesc* shifted = find(cameras, "/Shifted");
    CHECK(shifted && GfIsClose(shifted->window.GetMin()[0], 0.0, 1e-6) && GfIsClose(shifted->window.GetMax()[0], 0.72, 1e-6),
          "an aperture offset moves what it sees");
    CHECK(!find(cameras, "/Hidden") && !find(cameras, "/Guide") && !find(cameras, "/NotACamera") && !find(cameras, "/Proto/Inner"),
          "not the invisible, a guide, another prim, one in a class");
    CHECK(find(cameras, "/Instance/Inner"), "a camera inside an instance");
    CHECK(find(collectCameras(stage, UsdTimeCode::Default(), {UsdGeomTokens->default_, UsdGeomTokens->guide}), "/Guide"),
          "a guide where guides show");
    const std::optional<CameraDesc> one = describeCamera(stage->GetPrimAtPath(SdfPath("/Persp")), UsdTimeCode::Default());
    CHECK(one && persp && *one == *persp, "one prim's camera is the same");
    CHECK(!describeCamera(stage->GetPrimAtPath(SdfPath("/NotACamera")), UsdTimeCode::Default()) &&
              !describeCamera(UsdPrim(), UsdTimeCode::Default()),
          "none for a prim that isn't a camera");
}

USDCC_TEST(viewport_cameras_gizmos) {
    const UsdStageRefPtr stage = cameraStage();
    const std::vector<CameraDesc> cameras = collectCameras(stage, UsdTimeCode::Default());
    GizmoView view = viewFrom(40);
    const std::vector<PrimGizmo> gizmos = buildCameraGizmos(cameras, view);
    CHECK(gizmos.size() == cameras.size(), "a gizmo for each camera");

    // Not selected: a body and a short frustum of its own shape, 0.8 of a symbol wide.
    const GfVec3d at(0, 2, 10);
    const double size = view.symbolPixels * view.worldPerPixel(at);
    const double length = 0.8 * size / 0.36;
    const PrimGizmo* persp = find(gizmos, "/Persp");
    CHECK(persp && persp->geometry.lines.size() == 12 + 4 + 4 + 3 && !persp->selected && persp->geometry.triangles.empty(),
          "a body, a rectangle, four edges and the mark over its top: %zu lines", persp ? persp->geometry.lines.size() : 0);
    CHECK(persp && hasEnd(*persp, at + GfVec3d(0.8 * size, 0.24 / 0.36 * 0.8 * size, -length)) &&
              hasEnd(*persp, at + GfVec3d(-0.8 * size, -0.24 / 0.36 * 0.8 * size, -length)),
          "the frustum's corners down its -z, in the camera's own shape");
    CHECK(persp && std::count_if(persp->geometry.lines.begin(), persp->geometry.lines.end(),
                                 [&at](const auto& l) { return GfIsClose(l.a, at, 1e-9); }) >= 4,
          "its edges start where the camera sees from");
    CHECK(persp && hasEnd(*persp, at + GfVec3d(0.3 * size, 0.22 * size, 0.6 * size)), "its body is behind that");
    CHECK(persp && std::any_of(persp->geometry.lines.begin(), persp->geometry.lines.end(),
                               [&](const auto& l) { return l.a[1] > at[1] + 0.24 * length + 1e-9 && l.b[1] > at[1] + 0.24 * length + 1e-9; }),
          "a mark above the frustum's top");
    const std::vector<PrimGizmo> farGizmos = buildCameraGizmos(cameras, viewFrom(70));
    CHECK(persp && find(farGizmos, "/Persp") && GfIsClose(reach(*find(farGizmos, "/Persp"), at), reach(*persp, at) * 2.0, 1e-6),
          "the same size on the screen: twice as large in the world from twice as far");

    // An orthographic one: a box.
    const GfVec3d orthoAt(5, 0, 0);
    const double orthoSize = view.symbolPixels * view.worldPerPixel(orthoAt);
    const PrimGizmo* ortho = find(gizmos, "/Ortho");
    CHECK(ortho && ortho->geometry.lines.size() == 12 + 4 + 4 + 4 + 3 &&
              hasEnd(*ortho, orthoAt + GfVec3d(0.8 * orthoSize, 0.4 * orthoSize, 0)) &&
              hasEnd(*ortho, orthoAt + GfVec3d(0.8 * orthoSize, 0.4 * orthoSize, -1.5 * orthoSize)),
          "an orthographic camera: a box of its aperture's shape");

    // Selected: what it really sees, from the near plane to where it's focused.
    view.selection = {SdfPath("/Persp"), SdfPath("/Ortho"), SdfPath("/Instance")};
    view.selectionColor = GfVec4f(0.1f, 0.2f, 0.3f, 1.0f);
    const std::vector<PrimGizmo> selected = buildCameraGizmos(cameras, view);
    const PrimGizmo* selectedPersp = find(selected, "/Persp");
    CHECK(selectedPersp && selectedPersp->selected && selectedPersp->geometry.lines.front().color == view.selectionColor &&
              selectedPersp->geometry.lines.size() == 12 + 4 + 4 + 4 + 3 + 2,
          "selected: in the selection's color, with the near plane and a cross at the focus");
    CHECK(selectedPersp && hasEnd(*selectedPersp, at + GfVec3d(0.36, 0.24, -1)) && hasEnd(*selectedPersp, at + GfVec3d(2.88, 1.92, -8)) &&
              hasEnd(*selectedPersp, at + GfVec3d(-2.88, -1.92, -8)),
          "its near plane at 1 and its frustum out to the focus distance, 8");
    const PrimGizmo* selectedOrtho = find(selected, "/Ortho");
    CHECK(selectedOrtho && hasEnd(*selectedOrtho, orthoAt + GfVec3d(2, 1, -1)) &&
              hasEnd(*selectedOrtho, orthoAt + GfVec3d(-2, -1, -3.0 * 1.5 * orthoSize)),
          "an orthographic one selected: its real size, three short lengths out without a focus");
    CHECK(find(selected, "/Instance/Inner") && find(selected, "/Instance/Inner")->selected && find(selected, "/Scaled") &&
              !find(selected, "/Scaled")->selected,
          "a camera under a selected prim, not the others");

    // The camera the view is seen through isn't drawn.
    const std::vector<PrimGizmo> through = buildCameraGizmos(cameras, view, SdfPath("/Persp"));
    CHECK(through.size() == cameras.size() - 1 && !find(through, "/Persp") && find(through, "/Ortho"),
          "not the camera looked through");
}

USDCC_TEST(viewport_cameras_pick_and_bounds) {
    const UsdStageRefPtr stage = cameraStage();
    const UsdTimeCode time = UsdTimeCode::Default();
    const GizmoView view = viewFrom(40);
    const std::vector<PrimGizmo> gizmos = buildCameraGizmos(collectCameras(stage, time), view);

    // A corner of the perspective camera's frustum.
    const GfVec3d at(0, 2, 10);
    const double size = view.symbolPixels * view.worldPerPixel(at);
    const double length = 0.8 * size / 0.36;
    const GfVec3d corner = at + GfVec3d(0.8 * size, 0.24 / 0.36 * 0.8 * size, -length);
    const std::optional<GizmoHit> hit = pickGizmo(gizmos, view, ndcOf(view, corner), 5.0);
    CHECK(hit && hit->path == SdfPath("/Persp") && GfIsClose(hit->depth, 30.0 + length, 1e-6), "a click on a camera's frustum");
    CHECK(!pickGizmo(gizmos, view, GfVec2d(0.9, -0.9), 5.0), "beside every camera, nothing");

    const std::optional<GfRange3d> persp = cameraBounds(stage, {SdfPath("/Persp")}, time);
    CHECK(persp && GfIsClose(persp->GetMin(), GfVec3d(-0.5, 1.5, 9.5), 1e-9) && GfIsClose(persp->GetMax(), GfVec3d(0.5, 2.5, 10.5), 1e-9),
          "Fit to View: half a metre each way round a camera");
    const std::optional<GfRange3d> two = cameraBounds(stage, {SdfPath("/Persp"), SdfPath("/Ortho")}, time);
    CHECK(two && GfIsClose(two->GetMin(), GfVec3d(-0.5, -0.5, -0.5), 1e-9) && GfIsClose(two->GetMax(), GfVec3d(5.5, 2.5, 10.5), 1e-9),
          "round several");
    CHECK(cameraBounds(stage, {SdfPath("/Instance")}, time).has_value(), "the cameras under a prim");
    CHECK(!cameraBounds(stage, {SdfPath("/NotACamera"), SdfPath("/Hidden"), SdfPath("/Gone")}, time) &&
              !cameraBounds(stage, {}, time) && !cameraBounds(nullptr, {SdfPath("/Persp")}, time),
          "none without a camera that's drawn");
}

USDCC_TEST(viewport_cameras_cache) {
    const UsdStageRefPtr stage = cameraStage();
    CameraGizmos cache;
    const UsdTimeCode time = UsdTimeCode::Default();
    const size_t count = cache.cameras(stage, time).size();
    CHECK(count == collectCameras(stage, time).size() && count == 5, "the stage's cameras: %zu", count);

    UsdGeomCamera persp(stage->GetPrimAtPath(SdfPath("/Persp")));
    persp.GetFocalLengthAttr().Set(100.0f);
    const CameraDesc* edited = find(cache.cameras(stage, time), "/Persp");
    CHECK(edited && GfIsClose(edited->window.GetMax(), GfVec2d(0.18, 0.12), 1e-6), "an edited focal length narrows what it sees");
    persp.GetFocusDistanceAttr().Set(4.0f, UsdTimeCode(1));
    persp.GetFocusDistanceAttr().Set(6.0f, UsdTimeCode(3));
    const CameraDesc* at2 = find(cache.cameras(stage, UsdTimeCode(2)), "/Persp");
    CHECK(at2 && at2->focusDistance == 5.0, "at another time");

    UsdGeomCamera::Define(stage, SdfPath("/New"));
    CHECK(cache.cameras(stage, time).size() == count + 1 && find(cache.cameras(stage, time), "/New"), "a new camera");
    stage->RemovePrim(SdfPath("/New"));
    stage->RemovePrim(SdfPath("/Ortho"));
    CHECK(cache.cameras(stage, time).size() == count - 1 && !find(cache.cameras(stage, time), "/Ortho"), "a camera removed");
    CHECK(cache.cameras(nullptr, time).empty(), "none without a stage");
}
