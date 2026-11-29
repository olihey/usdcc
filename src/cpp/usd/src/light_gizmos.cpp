#include "usdcc/usd/light_gizmos.h"

#include "wire_shapes.h"

#include <pxr/base/gf/bbox3d.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/gprim.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdLux/blackbody.h>
#include <pxr/usd/usdLux/cylinderLight.h>
#include <pxr/usd/usdLux/diskLight.h>
#include <pxr/usd/usdLux/distantLight.h>
#include <pxr/usd/usdLux/domeLight.h>
#include <pxr/usd/usdLux/domeLight_1.h>
#include <pxr/usd/usdLux/lightAPI.h>
#include <pxr/usd/usdLux/portalLight.h>
#include <pxr/usd/usdLux/rectLight.h>
#include <pxr/usd/usdLux/shapingAPI.h>
#include <pxr/usd/usdLux/sphereLight.h>
#include <pxr/usd/usdLux/tokens.h>

#include <algorithm>
#include <cmath>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

using usdcc::tools::GizmoGeometry;
using wire::kPi;
using wire::Lines;

namespace {

constexpr float kOffAlpha = 0.35f;
constexpr double kSymbolMetres = 0.5;  // lightBounds(): each way round a symbol

const GfVec3d kX(1, 0, 0), kY(0, 1, 0), kZ(0, 0, 1);

double radians(double degrees) { return degrees * kPi / 180.0; }

// A light the viewport draws a shape for: one with no geometry of its own. A mesh or a
// volume that lights (MeshLightAPI, VolumeLightAPI) is drawn by Hydra as what it is.
bool isLight(const UsdPrim& prim) { return prim.HasAPI<UsdLuxLightAPI>() && !prim.IsA<UsdGeomGprim>(); }

template <typename T>
T valueOf(const UsdAttribute& attribute, UsdTimeCode time, T fallback) {
    T value;
    return attribute && attribute.Get(&value, time) ? value : fallback;
}

std::optional<LightDesc> describe(const UsdPrim& prim, UsdTimeCode time, const TfTokenVector& purposes,
                                  UsdGeomXformCache& xforms) {
    if (!prim || !prim.IsActive() || !isLight(prim)) return std::nullopt;
    if (const UsdGeomImageable imageable{prim}) {
        if (imageable.ComputeVisibility(time) == UsdGeomTokens->invisible) return std::nullopt;
        const TfToken purpose = imageable.ComputePurpose();
        const bool shown = purpose == UsdGeomTokens->default_ ||
                           (purposes.empty() ? purpose == UsdGeomTokens->proxy
                                             : std::find(purposes.begin(), purposes.end(), purpose) != purposes.end());
        if (!shown) return std::nullopt;
    }

    LightDesc desc;
    desc.path = prim.GetPath();
    desc.toWorld = xforms.GetLocalToWorldTransform(prim);

    const UsdLuxLightAPI light(prim);
    GfVec3f color = valueOf(light.GetColorAttr(), time, GfVec3f(1.0f));
    if (valueOf(light.GetEnableColorTemperatureAttr(), time, false)) {
        color = GfCompMult(color, UsdLuxBlackbodyTemperatureAsRgb(valueOf(light.GetColorTemperatureAttr(), time, 6500.0f)));
    }
    const float brightest = std::max({color[0], color[1], color[2]});
    desc.off = valueOf(light.GetIntensityAttr(), time, 1.0f) <= 0.0f || brightest <= 0.0f;
    desc.color = brightest > 0.0f ? color / brightest : GfVec3f(1.0f);
    for (int i = 0; i < 3; ++i) desc.color[i] = std::clamp(desc.color[i], 0.0f, 1.0f);

    const auto size = [time](const UsdAttribute& attribute) { return std::abs(double(valueOf(attribute, time, 0.0f))); };
    if (const UsdLuxDistantLight distant{prim}) {
        desc.shape = LightShape::Distant;
        desc.angle = size(distant.GetAngleAttr());
    } else if (const UsdLuxSphereLight sphere{prim}) {
        desc.radius = size(sphere.GetRadiusAttr());
        const bool point = valueOf(sphere.GetTreatAsPointAttr(), time, false) || desc.radius <= 0.0;
        desc.shape = point ? LightShape::Point : LightShape::Sphere;
    } else if (const UsdLuxDiskLight disk{prim}) {
        desc.shape = LightShape::Disk;
        desc.radius = size(disk.GetRadiusAttr());
    } else if (const UsdLuxRectLight rect{prim}) {
        desc.shape = LightShape::Rect;
        desc.width = size(rect.GetWidthAttr());
        desc.height = size(rect.GetHeightAttr());
    } else if (const UsdLuxCylinderLight cylinder{prim}) {
        desc.length = size(cylinder.GetLengthAttr());
        desc.radius = size(cylinder.GetRadiusAttr());
        const bool line = valueOf(cylinder.GetTreatAsLineAttr(), time, false) || desc.radius <= 0.0;
        desc.shape = line ? LightShape::Line : LightShape::Cylinder;
    } else if (const UsdLuxPortalLight portal{prim}) {
        desc.shape = LightShape::Portal;
        desc.width = size(portal.GetWidthAttr());
        desc.height = size(portal.GetHeightAttr());
    } else if (const UsdLuxDomeLight dome{prim}) {
        desc.shape = LightShape::Dome;
        desc.guideRadius = size(dome.GetGuideRadiusAttr());
    } else if (const UsdLuxDomeLight_1 dome1{prim}) {
        desc.shape = LightShape::Dome;
        desc.guideRadius = size(dome1.GetGuideRadiusAttr());
        // "scene": the pole is the stage's up axis.
        TfToken axis = valueOf(dome1.GetPoleAxisAttr(), time, UsdLuxTokens->scene);
        if (axis == UsdLuxTokens->scene) axis = UsdGeomGetStageUpAxis(prim.GetStage());
        desc.pole = axis == UsdGeomTokens->z ? kZ : kY;
    } else {
        desc.shape = LightShape::Point;  // a geometry light, a plugin's, an API on some other prim
    }

    // The attribute is there with the API applied, or when it was written without it.
    if (const UsdAttribute coneAngle = UsdLuxShapingAPI(prim).GetShapingConeAngleAttr()) {
        const double angle = valueOf(coneAngle, time, 90.0f);
        if (angle > 0.0 && angle < 90.0) {
            const double softness = valueOf(UsdLuxShapingAPI(prim).GetShapingConeSoftnessAttr(), time, 0.0f);
            desc.cone = LightCone{angle, std::clamp(softness, 0.0, 1.0)};
        }
    }
    return desc;
}

std::vector<SdfPath> findLights(const UsdStageRefPtr& stage) {
    std::vector<SdfPath> paths;
    for (const UsdPrim& prim : UsdPrimRange(stage->GetPseudoRoot(), UsdTraverseInstanceProxies())) {
        if (isLight(prim)) paths.push_back(prim.GetPath());
    }
    return paths;
}

bool isSymbol(LightShape shape) {
    return shape == LightShape::Distant || shape == LightShape::Point || shape == LightShape::Dome;
}

// The largest distance from a shape's middle to its edge along an axis, in its own units.
double ownSize(const LightDesc& light) {
    return std::max({light.radius, light.width / 2.0, light.height / 2.0, light.length / 2.0});
}

// A light's own axes in the world, without its scale: what a symbol is turned by.
struct Frame {
    GfVec3d origin, x, y, z;
    double scale = 1.0;  // the longest of its axes
};

Frame frameOf(const GfMatrix4d& toWorld) {
    Frame frame;
    frame.origin = toWorld.ExtractTranslation();
    GfVec3d x = toWorld.TransformDir(kX), y = toWorld.TransformDir(kY), z = toWorld.TransformDir(kZ);
    frame.scale = std::max({x.GetLength(), y.GetLength(), z.GetLength()});
    // The light shines along its z, so that is kept, and the others made square to it.
    if (z.Normalize() < 1e-12) z = kZ;
    x -= z * GfDot(x, z);
    if (x.Normalize() < 1e-12) {
        x = std::abs(z[0]) < 0.9 ? kX : kY;
        x -= z * GfDot(x, z);
        x.Normalize();
    }
    y = GfCross(z, x);
    frame.x = x;
    frame.y = y;
    frame.z = z;
    return frame;
}

// A line from `from` along `direction` (a unit) with a head of four barbs, which shows
// from any side.
void arrow(Lines& lines, const GfVec3d& from, const GfVec3d& direction, const GfVec3d& sideA, const GfVec3d& sideB,
           double length) {
    if (length <= 0.0) return;
    const GfVec3d tip = from + direction * length;
    lines.add(from, tip);
    const GfVec3d neck = tip - direction * (length * 0.25);
    for (const GfVec3d& side : {sideA, -sideA, sideB, -sideB}) lines.add(tip, neck + side * (length * 0.1));
}

void rectangle(Lines& lines, double halfWidth, double halfHeight) {
    const GfVec3d corners[] = {GfVec3d(-halfWidth, -halfHeight, 0), GfVec3d(halfWidth, -halfHeight, 0),
                               GfVec3d(halfWidth, halfHeight, 0), GfVec3d(-halfWidth, halfHeight, 0)};
    for (int i = 0; i < 4; ++i) lines.add(corners[i], corners[(i + 1) % 4]);
}

// What the eye sees a light from: where it is, or for an orthographic view the way it looks.
struct Eye {
    GfVec3d position;
    GfVec3d forward;
    bool perspective = true;
};

// The outline of a sphere of `radius` round its frame's origin as the eye sees it, in that
// frame: the circle where the lines of sight touch it, which is what makes three circles
// read as a ball. Touching lines stay touching under the light's transform, so it holds
// for a scaled sphere too. Nothing from inside it.
void outline(Lines& lines, double radius, const GfMatrix4d& toWorld, const Eye& eye) {
    double determinant = 0.0;
    const GfMatrix4d toLocal = toWorld.GetInverse(&determinant);
    if (determinant == 0.0 || radius <= 0.0) return;
    GfVec3d centre(0.0), axis;
    double ring = radius;
    if (eye.perspective) {
        // Seen from a point, the circle is a little nearer the eye than the middle, and smaller.
        axis = toLocal.Transform(eye.position);
        const double distance = axis.Normalize();
        if (distance <= radius) return;
        centre = axis * (radius * radius / distance);
        ring = radius * std::sqrt(1.0 - (radius * radius) / (distance * distance));
    } else {
        axis = toLocal.TransformDir(eye.forward);
        if (axis.Normalize() < 1e-12) return;
    }
    GfVec3d u = std::abs(axis[0]) < 0.9 ? kX : kY;
    u -= axis * GfDot(u, axis);
    u.Normalize();
    lines.circle(centre, u, GfCross(axis, u), ring, 48);
}

// A shape with a size of its own, in the light's own frame.
Lines shapeLines(const LightDesc& light) {
    Lines lines;
    const GfVec3d origin(0.0);
    switch (light.shape) {
        case LightShape::Sphere:
            lines.circle(origin, kX, kY, light.radius, 32);
            lines.circle(origin, kY, kZ, light.radius, 32);
            lines.circle(origin, kZ, kX, light.radius, 32);
            break;
        case LightShape::Disk:
            lines.circle(origin, kX, kY, light.radius, 32);
            lines.add(-kX * light.radius, kX * light.radius);
            lines.add(-kY * light.radius, kY * light.radius);
            arrow(lines, origin, -kZ, kX, kY, light.radius);
            break;
        case LightShape::Rect: {
            const double w = light.width / 2.0, h = light.height / 2.0;
            rectangle(lines, w, h);
            lines.add(GfVec3d(-w, -h, 0), GfVec3d(w, h, 0));
            lines.add(GfVec3d(-w, h, 0), GfVec3d(w, -h, 0));
            lines.add(GfVec3d(0, h, 0), GfVec3d(0, h * 1.2, 0));  // its top: a texture's up
            arrow(lines, origin, -kZ, kX, kY, std::max(w, h));
            break;
        }
        case LightShape::Portal: {
            const double w = light.width / 2.0, h = light.height / 2.0;
            rectangle(lines, w, h);
            rectangle(lines, w * 0.8, h * 0.8);
            arrow(lines, origin, -kZ, kX, kY, std::max(w, h));
            break;
        }
        case LightShape::Cylinder: {
            const double half = light.length / 2.0;
            lines.circle(kX * half, kY, kZ, light.radius);
            lines.circle(-kX * half, kY, kZ, light.radius);
            for (const GfVec3d& side : {kY, -kY, kZ, -kZ}) lines.add(side * light.radius + kX * half, side * light.radius - kX * half);
            break;
        }
        case LightShape::Line:
            lines.add(-kX * (light.length / 2.0), kX * (light.length / 2.0));
            break;
        default: break;  // a symbol: symbolLines()
    }
    return lines;
}

// A light with no size of its own, in the world: `size` across half of it.
Lines symbolLines(const LightDesc& light, const Frame& frame, double size, const GfVec3d& right, const GfVec3d& up) {
    Lines lines;
    const GfVec3d& o = frame.origin;
    switch (light.shape) {
        case LightShape::Distant: {
            // A sun, and rays the way it shines. They part by the angle it's seen under.
            lines.circle(o, frame.x, frame.y, size * 0.45, 20);
            const double spread = std::tan(radians(std::min(light.angle / 2.0, 60.0)));
            const double length = size * 1.6;
            arrow(lines, o, -frame.z, frame.x, frame.y, length);
            for (const GfVec3d& side : {frame.x, -frame.x, frame.y, -frame.y}) {
                const GfVec3d direction = (-frame.z + side * spread).GetNormalized();
                lines.add(o + side * (size * 0.3), o + side * (size * 0.3) + direction * length);
            }
            break;
        }
        case LightShape::Dome: {
            // Half a dome: its rim, two arcs over the top, and its pole.
            GfVec3d pole = light.toWorld.TransformDir(light.pole);
            if (pole.Normalize() < 1e-12) pole = kY;
            GfVec3d u = frame.x - pole * GfDot(frame.x, pole);
            if (u.Normalize() < 1e-12) u = (frame.y - pole * GfDot(frame.y, pole)).GetNormalized();
            const GfVec3d v = GfCross(pole, u);
            const double radius = size * 0.6;
            lines.circle(o, u, v, radius);
            lines.arc(o, u, pole, radius, 0.0, kPi, 16);
            lines.arc(o, v, pole, radius, 0.0, kPi, 16);
            lines.add(o + pole * radius, o + pole * size);
            break;
        }
        default: {
            // A point: a ring facing the eye, and rays round it.
            lines.circle(o, right, up, size * 0.3, 16);
            for (int i = 0; i < 8; ++i) {
                const double angle = i * kPi / 4.0;
                const GfVec3d direction = std::cos(angle) * right + std::sin(angle) * up;
                lines.add(o + direction * (size * 0.45), o + direction * (size * 0.75));
            }
            break;
        }
    }
    return lines;
}

// A spot's cone from the light along its -Z, `slant` long down its side, and the circle
// the falloff begins at.
void coneLines(Lines& lines, const LightCone& cone, const Frame& frame, double slant) {
    const auto ring = [&](double degrees) {
        const double angle = radians(degrees);
        return std::pair<GfVec3d, double>(frame.origin - frame.z * (slant * std::cos(angle)), slant * std::sin(angle));
    };
    const auto [centre, radius] = ring(cone.angle);
    lines.circle(centre, frame.x, frame.y, radius, 32);
    for (const GfVec3d& side : {frame.x, -frame.x, frame.y, -frame.y}) lines.add(frame.origin, centre + side * radius);
    if (cone.softness > 0.0 && cone.softness < 1.0) {
        const auto [innerCentre, innerRadius] = ring(cone.angle * (1.0 - cone.softness));
        lines.circle(innerCentre, frame.x, frame.y, innerRadius, 32);
    }
}

float luminance(const GfVec3f& color) { return 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2]; }

// `color`, or nearer to white or black when it wouldn't show on `background`.
GfVec3f readable(const GfVec3f& color, const GfVec3f& background) {
    const float behind = luminance(background);
    if (std::abs(luminance(color) - behind) >= 0.08f) return color;
    const GfVec3f ink(behind < 0.5f ? 1.0f : 0.0f);
    return color * 0.4f + ink * 0.6f;
}

bool isSelected(const SdfPath& path, const std::vector<SdfPath>& selection) {
    return std::any_of(selection.begin(), selection.end(), [&path](const SdfPath& selected) { return path.HasPrefix(selected); });
}

}  // namespace

std::optional<LightDesc> describeLight(const UsdPrim& prim, UsdTimeCode time, const TfTokenVector& purposes) {
    UsdGeomXformCache xforms(time);
    return describe(prim, time, purposes, xforms);
}

std::vector<LightDesc> collectLights(const UsdStageRefPtr& stage, UsdTimeCode time, const TfTokenVector& purposes) {
    std::vector<LightDesc> lights;
    if (!stage) return lights;
    UsdGeomXformCache xforms(time);
    for (const SdfPath& path : findLights(stage)) {
        if (std::optional<LightDesc> desc = describe(stage->GetPrimAtPath(path), time, purposes, xforms)) {
            lights.push_back(std::move(*desc));
        }
    }
    return lights;
}

double LightView::worldPerPixel(const GfVec3d& point) const {
    const GfVec3d eye = viewMatrix.Transform(point);
    // The clip-space w: how far in front of the eye in a perspective, 1 in an orthographic.
    const double w = eye[0] * projMatrix[0][3] + eye[1] * projMatrix[1][3] + eye[2] * projMatrix[2][3] + projMatrix[3][3];
    const double zoom = std::abs(projMatrix[1][1]) * std::max(viewport[1], 1.0);
    return zoom > 0.0 ? 2.0 * std::max(std::abs(w), 1e-9) / zoom : 0.0;
}

std::vector<LightGizmo> buildLightGizmos(const std::vector<LightDesc>& lights, const LightView& view) {
    std::vector<LightGizmo> gizmos;
    gizmos.reserve(lights.size());
    const GfMatrix4d eyeToWorld = view.viewMatrix.GetInverse();
    const GfVec3d right = eyeToWorld.TransformDir(kX).GetNormalized();
    const GfVec3d up = eyeToWorld.TransformDir(kY).GetNormalized();
    const Eye eye{eyeToWorld.ExtractTranslation(), eyeToWorld.TransformDir(-kZ).GetNormalized(), view.projMatrix[2][3] != 0.0};

    for (const LightDesc& light : lights) {
        LightGizmo gizmo;
        gizmo.path = light.path;
        gizmo.selected = isSelected(light.path, view.selection);
        const GfVec3f shown = readable(light.color, view.background);
        const GfVec4f color =
            gizmo.selected ? view.selectionColor : GfVec4f(shown[0], shown[1], shown[2], light.off ? kOffAlpha : 1.0f);
        const auto add = [&gizmo, &color](const GfVec3d& a, const GfVec3d& b) { gizmo.geometry.lines.push_back({a, b, color}); };

        const Frame frame = frameOf(light.toWorld);
        const double symbol = view.symbolPixels * view.worldPerPixel(frame.origin);
        if (isSymbol(light.shape)) {
            for (const auto& [a, b] : symbolLines(light, frame, symbol, right, up).segments) add(a, b);
            // A selected dome also shows its guide radius, as the symbol is: half a dome,
            // its rim and two arcs over its pole, in the light's own frame.
            if (light.shape == LightShape::Dome && gizmo.selected && light.guideRadius > 0.0) {
                Lines guide;
                const GfVec3d across = GfCross(light.pole, kX);
                guide.circle(GfVec3d(0.0), kX, across, light.guideRadius, 64);
                guide.arc(GfVec3d(0.0), kX, light.pole, light.guideRadius, 0.0, kPi, 32);
                guide.arc(GfVec3d(0.0), across, light.pole, light.guideRadius, 0.0, kPi, 32);
                for (const auto& [a, b] : guide.segments) add(light.toWorld.Transform(a), light.toWorld.Transform(b));
            }
        } else {
            Lines shape = shapeLines(light);
            if (light.shape == LightShape::Sphere) outline(shape, light.radius, light.toWorld, eye);
            for (const auto& [a, b] : shape.segments) add(light.toWorld.Transform(a), light.toWorld.Transform(b));
        }
        if (light.cone) {
            Lines cone;
            coneLines(cone, *light.cone, frame, 3.0 * std::max(ownSize(light) * frame.scale, symbol));
            for (const auto& [a, b] : cone.segments) add(a, b);
        }
        gizmos.push_back(std::move(gizmo));
    }
    return gizmos;
}

std::optional<LightHit> pickLight(const std::vector<LightGizmo>& gizmos, const LightView& view, const GfVec2d& ndc,
                                  double tolerancePixels) {
    const GfMatrix4d toClip = view.viewMatrix * view.projMatrix;
    const bool perspective = view.projMatrix[2][3] != 0.0;
    const GfVec2d half(view.viewport[0] / 2.0, view.viewport[1] / 2.0);
    const GfVec2d cursor((ndc[0] + 1.0) * half[0], (ndc[1] + 1.0) * half[1]);
    constexpr double kInFront = 1e-5;  // as the overlay's shader cuts a line off before the eye

    std::optional<LightHit> best;
    for (const LightGizmo& gizmo : gizmos) {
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
            if (!best || depth < best->depth) best = LightHit{gizmo.path, depth};
        }
    }
    return best;
}

std::optional<GfRange3d> lightBounds(const UsdStageRefPtr& stage, const std::vector<SdfPath>& paths, UsdTimeCode time,
                                     const TfTokenVector& purposes) {
    if (!stage) return std::nullopt;
    const double metresPerUnit = UsdGeomGetStageMetersPerUnit(stage);
    const double symbol = kSymbolMetres / (metresPerUnit > 0.0 ? metresPerUnit : 1.0);
    UsdGeomXformCache xforms(time);
    GfRange3d bounds;
    for (const SdfPath& path : paths) {
        const UsdPrim root = stage->GetPrimAtPath(path.GetPrimPath());
        if (!root) continue;
        for (const UsdPrim& prim : UsdPrimRange(root, UsdTraverseInstanceProxies())) {
            const std::optional<LightDesc> light = describe(prim, time, purposes, xforms);
            if (!light) continue;
            GfRange3d box;
            if (!isSymbol(light->shape)) {
                const double r = light->radius, w = light->width / 2.0, h = light->height / 2.0, l = light->length / 2.0;
                GfVec3d half(0.0);
                switch (light->shape) {
                    case LightShape::Sphere: half = GfVec3d(r); break;
                    case LightShape::Disk: half = GfVec3d(r, r, 0); break;
                    case LightShape::Cylinder: half = GfVec3d(l, r, r); break;
                    case LightShape::Line: half = GfVec3d(l, 0, 0); break;
                    default: half = GfVec3d(w, h, 0); break;  // Rect, Portal
                }
                box = GfBBox3d(GfRange3d(-half, half), light->toWorld).ComputeAlignedRange();
            }
            // A symbol, and a shape with no size to speak of.
            if (box.IsEmpty() || box.GetSize().GetLength() < symbol * 1e-3) {
                const GfVec3d origin = light->toWorld.ExtractTranslation();
                box = GfRange3d(origin - GfVec3d(symbol), origin + GfVec3d(symbol));
            }
            bounds.UnionWith(box);
        }
    }
    if (bounds.IsEmpty()) return std::nullopt;
    return bounds;
}

LightGizmos::LightGizmos() = default;

LightGizmos::~LightGizmos() { TfNotice::Revoke(m_key); }

const std::vector<LightDesc>& LightGizmos::lights(const UsdStageRefPtr& stage, UsdTimeCode time, const TfTokenVector& purposes) {
    if (UsdStageWeakPtr(stage) != m_stage) {
        TfNotice::Revoke(m_key);
        m_stage = stage;
        m_pathsDirty = true;
        if (stage) m_key = TfNotice::Register(TfCreateWeakPtr(this), &LightGizmos::onChanged, UsdStageWeakPtr(stage));
    }
    if (m_pathsDirty) {
        m_paths = stage ? findLights(stage) : std::vector<SdfPath>();
        m_pathsDirty = false;
        m_dirty = true;
    }
    if (m_dirty || time != m_time || purposes != m_purposes) {
        m_lights.clear();
        if (stage) {
            UsdGeomXformCache xforms(time);
            for (const SdfPath& path : m_paths) {
                if (std::optional<LightDesc> desc = describe(stage->GetPrimAtPath(path), time, purposes, xforms)) {
                    m_lights.push_back(std::move(*desc));
                }
            }
        }
        m_time = time;
        m_purposes = purposes;
        m_dirty = false;
    }
    return m_lights;
}

void LightGizmos::onChanged(const UsdNotice::ObjectsChanged& notice, const UsdStageWeakPtr&) {
    // Prims came, went or changed what they are: which of them are lights is to find again.
    if (!notice.GetResyncedPaths().empty()) m_pathsDirty = true;
    m_dirty = true;
}

}  // namespace usdcc::usd
