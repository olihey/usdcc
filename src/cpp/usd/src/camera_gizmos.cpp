#include "usdcc/usd/camera_gizmos.h"

#include <pxr/base/gf/camera.h>
#include <pxr/base/gf/frustum.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>

#include <algorithm>
#include <array>
#include <cmath>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {

// A light blue: not a light's white, nor the selection's orange.
const GfVec3f kCameraColor(0.55f, 0.72f, 0.95f);

// In symbols (GizmoView::symbolPixels): the body, and the short frustum of a camera that
// isn't selected, which is as wide as kShortExtent at its far end unless that would make
// it shorter than kShortMin or longer than kShortMax.
constexpr double kBodyWidth = 0.3, kBodyHeight = 0.22, kBodyDepth = 0.6;
constexpr double kShortExtent = 0.8, kShortMin = 0.4, kShortMax = 2.5, kShortBox = 1.5;
constexpr double kUnfocusedLengths = 3.0;  // selected, no focus distance: so many short ones

std::optional<CameraDesc> describe(const UsdPrim& prim, UsdTimeCode time, const TfTokenVector& purposes, UsdGeomXformCache&) {
    if (!prim || !prim.IsActive()) return std::nullopt;
    const UsdGeomCamera schema(prim);
    if (!schema || !gizmos::isShown(prim, time, purposes)) return std::nullopt;

    const GfCamera camera = schema.GetCamera(time);
    const GfFrustum frustum = camera.GetFrustum();
    CameraDesc desc;
    desc.path = prim.GetPath();
    desc.toWorld = camera.GetTransform();
    desc.toWorld.Orthonormalize(false);  // as its frustum is: a camera's scale doesn't change what it sees
    desc.orthographic = camera.GetProjection() == GfCamera::Orthographic;
    desc.window = frustum.GetWindow();
    desc.nearClip = frustum.GetNearFar().GetMin();
    desc.farClip = frustum.GetNearFar().GetMax();
    desc.focusDistance = std::max(0.0, double(camera.GetFocusDistance()));
    return desc;
}

std::vector<SdfPath> findCameras(const UsdStageRefPtr& stage) {
    std::vector<SdfPath> paths;
    for (const UsdPrim& prim : UsdPrimRange(stage->GetPseudoRoot(), UsdTraverseInstanceProxies())) {
        if (prim.IsA<UsdGeomCamera>()) paths.push_back(prim.GetPath());
    }
    return paths;
}

// Builds one camera's lines, in its own frame: x to its right, y up, `depth` in front.
struct Builder {
    const CameraDesc& camera;
    PrimGizmo& gizmo;
    GfVec4f color;

    GfVec3d at(double x, double y, double depth) const { return camera.toWorld.Transform(GfVec3d(x, y, -depth)); }
    void line(const GfVec3d& a, const GfVec3d& b) { gizmo.geometry.lines.push_back({a, b, color}); }

    // The corners of what it sees `depth` in front, the window times `scale`: left bottom,
    // right bottom, right top, left top.
    std::array<GfVec3d, 4> corners(double depth, double scale) const {
        const GfVec2d lo = camera.window.GetMin() * scale, hi = camera.window.GetMax() * scale;
        return {at(lo[0], lo[1], depth), at(hi[0], lo[1], depth), at(hi[0], hi[1], depth), at(lo[0], hi[1], depth)};
    }
    void rectangle(const std::array<GfVec3d, 4>& c) {
        for (size_t i = 0; i < 4; ++i) line(c[i], c[(i + 1) % 4]);
    }

    // The body: a box behind where it sees from.
    void body(double size) {
        const double w = size * kBodyWidth, h = size * kBodyHeight, d = size * kBodyDepth;
        const auto corner = [&](int i) { return at(i & 1 ? w : -w, i & 2 ? h : -h, i & 4 ? -d : 0.0); };
        for (int i = 0; i < 8; ++i) {
            for (int bit : {1, 2, 4}) {
                if (!(i & bit)) line(corner(i), corner(i | bit));
            }
        }
    }

    // A triangle over the top of the rectangle `depth` in front: which way is up.
    void upMark(double depth, double scale) {
        const GfVec2d lo = camera.window.GetMin() * scale, hi = camera.window.GetMax() * scale;
        const double middle = (lo[0] + hi[0]) / 2.0, width = hi[0] - lo[0], height = hi[1] - lo[1];
        const GfVec3d left = at(middle - width * 0.15, hi[1] + height * 0.05, depth);
        const GfVec3d right = at(middle + width * 0.15, hi[1] + height * 0.05, depth);
        const GfVec3d top = at(middle, hi[1] + height * 0.3, depth);
        line(left, right);
        line(right, top);
        line(top, left);
    }

    // From `from` in front out to `to`: a rectangle at each, and the edges between them. A
    // perspective's edges start where it sees from; `scale` is the window's at a depth of 1
    // for it, and the window's own for an orthographic one.
    void frustum(double from, double to, double scale) {
        // Not `near` and `far`: Windows' headers define both as macros.
        const bool box = camera.orthographic;
        const std::array<GfVec3d, 4> back = corners(to, box ? scale : scale * to);
        rectangle(back);
        if (box || from > 0.0) {
            const std::array<GfVec3d, 4> front = corners(from, box ? scale : scale * from);
            rectangle(front);
            if (box) {
                for (size_t i = 0; i < 4; ++i) line(front[i], back[i]);
            }
        }
        if (!box) {
            const GfVec3d eye = at(0, 0, 0);
            for (const GfVec3d& corner : back) line(eye, corner);
        }
    }
};

}  // namespace

std::optional<CameraDesc> describeCamera(const UsdPrim& prim, UsdTimeCode time, const TfTokenVector& purposes) {
    UsdGeomXformCache xforms(time);
    return describe(prim, time, purposes, xforms);
}

std::vector<CameraDesc> collectCameras(const UsdStageRefPtr& stage, UsdTimeCode time, const TfTokenVector& purposes) {
    std::vector<CameraDesc> cameras;
    if (!stage) return cameras;
    UsdGeomXformCache xforms(time);
    for (const SdfPath& path : findCameras(stage)) {
        if (std::optional<CameraDesc> desc = describe(stage->GetPrimAtPath(path), time, purposes, xforms)) {
            cameras.push_back(std::move(*desc));
        }
    }
    return cameras;
}

std::vector<PrimGizmo> buildCameraGizmos(const std::vector<CameraDesc>& cameras, const GizmoView& view,
                                         const SdfPath& lookedThrough) {
    std::vector<PrimGizmo> result;
    result.reserve(cameras.size());
    const GfVec3f shown = gizmos::readableColor(kCameraColor, view.background);
    for (const CameraDesc& camera : cameras) {
        if (camera.path == lookedThrough) continue;
        PrimGizmo gizmo;
        gizmo.path = camera.path;
        gizmo.selected = gizmos::isSelected(camera.path, view.selection);
        Builder builder{camera, gizmo, gizmo.selected ? view.selectionColor : GfVec4f(shown[0], shown[1], shown[2], 1.0f)};

        const double size = view.symbolPixels * view.worldPerPixel(camera.toWorld.ExtractTranslation());
        const GfVec2d lo = camera.window.GetMin(), hi = camera.window.GetMax();
        const double extent = std::max({std::abs(lo[0]), std::abs(hi[0]), std::abs(lo[1]), std::abs(hi[1]), 1e-9});
        // The short frustum: its length, and what its window is scaled by (at a depth of 1
        // for a perspective, which then widens with the depth).
        const double shortLength =
            camera.orthographic ? size * kShortBox : std::clamp(size * kShortExtent / extent, size * kShortMin, size * kShortMax);
        const double shortScale = camera.orthographic ? size * kShortExtent / extent : 1.0;

        builder.body(size);
        if (!gizmo.selected) {
            builder.frustum(0.0, shortLength, shortScale);
            builder.upMark(shortLength, camera.orthographic ? shortScale : shortLength);
        } else {
            // What it really sees: from the near plane to where it's focused.
            const bool focused = camera.focusDistance > camera.nearClip;
            double to = focused ? camera.focusDistance : shortLength * kUnfocusedLengths;
            if (camera.farClip > camera.nearClip) to = std::min(to, camera.farClip);
            if (to <= camera.nearClip) to = camera.nearClip * 2.0;
            builder.frustum(camera.nearClip, to, 1.0);
            builder.upMark(to, camera.orthographic ? 1.0 : to);
            if (focused) {
                // A cross in the middle of the plane it's focused on.
                const double scale = camera.orthographic ? 1.0 : to;
                const GfVec2d middle = (lo + hi) * (scale / 2.0), arm = (hi - lo) * (scale * 0.06);
                builder.line(builder.at(middle[0] - arm[0], middle[1], to), builder.at(middle[0] + arm[0], middle[1], to));
                builder.line(builder.at(middle[0], middle[1] - arm[1], to), builder.at(middle[0], middle[1] + arm[1], to));
            }
        }
        result.push_back(std::move(gizmo));
    }
    return result;
}

std::optional<GfRange3d> cameraBounds(const UsdStageRefPtr& stage, const std::vector<SdfPath>& paths, UsdTimeCode time,
                                      const TfTokenVector& purposes) {
    if (!stage) return std::nullopt;
    const GfVec3d symbol(gizmos::symbolExtent(stage));
    UsdGeomXformCache xforms(time);
    GfRange3d bounds;
    for (const SdfPath& path : paths) {
        const UsdPrim root = stage->GetPrimAtPath(path.GetPrimPath());
        if (!root) continue;
        for (const UsdPrim& prim : UsdPrimRange(root, UsdTraverseInstanceProxies())) {
            if (const std::optional<CameraDesc> camera = describe(prim, time, purposes, xforms)) {
                const GfVec3d origin = camera->toWorld.ExtractTranslation();
                bounds.UnionWith(GfRange3d(origin - symbol, origin + symbol));
            }
        }
    }
    if (bounds.IsEmpty()) return std::nullopt;
    return bounds;
}

CameraGizmos::CameraGizmos() : m_cache(&findCameras, &describe) {}

CameraGizmos::~CameraGizmos() = default;

const std::vector<CameraDesc>& CameraGizmos::cameras(const UsdStageRefPtr& stage, UsdTimeCode time, const TfTokenVector& purposes) {
    return m_cache.get(stage, time, purposes);
}

}  // namespace usdcc::usd
