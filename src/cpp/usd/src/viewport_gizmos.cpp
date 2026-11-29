#include "usdcc/usd/viewport_gizmos.h"

#include <pxr/base/gf/vec4d.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <algorithm>
#include <cmath>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

using usdcc::tools::GizmoGeometry;

namespace {
constexpr double kSymbolMetres = 0.5;

float luminance(const GfVec3f& color) { return 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2]; }
}  // namespace

double GizmoView::worldPerPixel(const GfVec3d& point) const {
    const GfVec3d eye = viewMatrix.Transform(point);
    // The clip-space w: how far in front of the eye in a perspective, 1 in an orthographic.
    const double w = eye[0] * projMatrix[0][3] + eye[1] * projMatrix[1][3] + eye[2] * projMatrix[2][3] + projMatrix[3][3];
    const double zoom = std::abs(projMatrix[1][1]) * std::max(viewport[1], 1.0);
    return zoom > 0.0 ? 2.0 * std::max(std::abs(w), 1e-9) / zoom : 0.0;
}

std::optional<GizmoHit> pickGizmo(const std::vector<PrimGizmo>& gizmos, const GizmoView& view, const GfVec2d& ndc,
                                  double tolerancePixels) {
    const GfMatrix4d toClip = view.viewMatrix * view.projMatrix;
    const bool perspective = view.projMatrix[2][3] != 0.0;
    const GfVec2d half(view.viewport[0] / 2.0, view.viewport[1] / 2.0);
    const GfVec2d cursor((ndc[0] + 1.0) * half[0], (ndc[1] + 1.0) * half[1]);
    constexpr double kInFront = 1e-5;  // as the overlay's shader cuts a line off before the eye

    std::optional<GizmoHit> best;
    for (const PrimGizmo& gizmo : gizmos) {
        for (const GizmoGeometry::Line& line : gizmo.geometry.lines) {
            GfVec4d a = GfVec4d(line.a[0], line.a[1], line.a[2], 1.0) * toClip;
            GfVec4d b = GfVec4d(line.b[0], line.b[1], line.b[2], 1.0) * toClip;
            if (a[3] < kInFront && b[3] < kInFront) continue;  // behind the eye
            if (a[3] < kInFront) a += (b - a) * ((kInFront - a[3]) / (b[3] - a[3]));
            if (b[3] < kInFront) b += (a - b) * ((kInFront - b[3]) / (a[3] - b[3]));
            // Farther or nearer than the view reaches: the middle of the line decides.
            const double middle = (a[2] / a[3] + b[2] / b[3]) / 2.0;
            if (middle < -1.0 || middle > 1.0) continue;
            const GfVec2d pa((a[0] / a[3] + 1.0) * half[0], (a[1] / a[3] + 1.0) * half[1]);
            const GfVec2d pb((b[0] / b[3] + 1.0) * half[0], (b[1] / b[3] + 1.0) * half[1]);
            const GfVec2d along = pb - pa;
            const double lengthSquared = along.GetLengthSq();
            const double t = lengthSquared > 1e-12 ? std::clamp(GfDot(cursor - pa, along) / lengthSquared, 0.0, 1.0) : 0.0;
            if ((pa + along * t - cursor).GetLength() > tolerancePixels) continue;
            // In a perspective w is the depth, and it's 1/w that runs evenly along the
            // line on the screen. Orthographic, the depth itself does.
            double depth = 0.0;
            if (perspective) {
                depth = 1.0 / ((1.0 - t) / a[3] + t / b[3]);
            } else {
                const double za = -view.viewMatrix.Transform(line.a)[2], zb = -view.viewMatrix.Transform(line.b)[2];
                depth = za + (zb - za) * t;
            }
            if (!best || depth < best->depth) best = GizmoHit{gizmo.path, depth};
        }
    }
    return best;
}

namespace gizmos {

bool isShown(const UsdPrim& prim, UsdTimeCode time, const TfTokenVector& purposes) {
    const UsdGeomImageable imageable{prim};
    if (!imageable) return true;
    if (imageable.ComputeVisibility(time) == UsdGeomTokens->invisible) return false;
    const TfToken purpose = imageable.ComputePurpose();
    return purpose == UsdGeomTokens->default_ ||
           (purposes.empty() ? purpose == UsdGeomTokens->proxy
                             : std::find(purposes.begin(), purposes.end(), purpose) != purposes.end());
}

GfVec3f readableColor(const GfVec3f& color, const GfVec3f& background) {
    const float behind = luminance(background);
    if (std::abs(luminance(color) - behind) >= 0.08f) return color;
    const GfVec3f ink(behind < 0.5f ? 1.0f : 0.0f);
    return color * 0.4f + ink * 0.6f;
}

bool isSelected(const SdfPath& path, const std::vector<SdfPath>& selection) {
    return std::any_of(selection.begin(), selection.end(), [&path](const SdfPath& selected) { return path.HasPrefix(selected); });
}

double symbolExtent(const UsdStageRefPtr& stage) {
    const double metresPerUnit = stage ? UsdGeomGetStageMetersPerUnit(stage) : 1.0;
    return kSymbolMetres / (metresPerUnit > 0.0 ? metresPerUnit : 1.0);
}

}  // namespace gizmos

}  // namespace usdcc::usd
