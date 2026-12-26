#pragma once

// The viewport's lights (docs/done/VIEWPORT_LIGHTS.md): a UsdLux light has no geometry, so Hydra
// draws nothing for it. Here each light of the stage becomes a wireframe built from its own
// attributes (a rect light's width and height, a spot's cone, a distant light's angle), as
// world-space lines the viewport draws over the render, and which a click can hit. A light
// with no size of its own (distant, dome, point) is a symbol of the same size on the screen
// wherever it is. No Qt in here.

#include "usdcc/core/export.h"

#include "usdcc/tools/tool.h"
#include "usdcc/usd/viewport_gizmos.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/range3d.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/notice.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/tf/weakBase.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/notice.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

#include <optional>
#include <vector>

namespace usdcc::usd {

// What a light is drawn as.
enum class LightShape {
    Distant,   // a symbol: a sun and rays along the light's -Z
    Sphere,    // a ball: three circles of its radius, and its outline as the eye sees it
    Point,     // a symbol: a sphere light treated as a point, and any light with no shape of its own
    Disk,      // a circle in the light's XY plane
    Rect,      // a rectangle in the light's XY plane
    Cylinder,  // along the light's X
    Line,      // a cylinder light treated as a line
    Dome,      // a symbol: half a dome, its pole the dome's
    Portal,    // a rectangle within a rectangle
};

// A spot's cone (UsdLuxShapingAPI): the angle off the light's -Z it's cut at, in degrees,
// and how much of it the falloff takes (0-1).
struct LightCone {
    double angle = 90.0;
    double softness = 0.0;
    bool operator==(const LightCone&) const = default;
};

// One light at one time: what its attributes say, with no camera in it.
struct LightDesc {
    PXR_NS::SdfPath path;
    LightShape shape = LightShape::Point;
    PXR_NS::GfMatrix4d toWorld{1.0};
    // inputs:color, times its color temperature's when that's enabled, scaled so that its
    // brightest channel is 1. White for a black one.
    PXR_NS::GfVec3f color{1.0f};
    bool off = false;  // gives no light: no intensity, or black
    // In the light's own units; each only for the shapes that have it.
    double radius = 0.0;  // Sphere, Disk, Cylinder
    double width = 0.0;   // Rect, Portal
    double height = 0.0;  // Rect, Portal
    double length = 0.0;  // Cylinder, Line
    double angle = 0.0;   // Distant: the angle it's seen under, in degrees
    std::optional<LightCone> cone;  // narrower than 90 degrees
    PXR_NS::GfVec3d pole{0.0, 1.0, 0.0};  // Dome: its pole, in the light's own frame
    double guideRadius = 0.0;             // Dome: drawn while it's selected
    bool operator==(const LightDesc&) const = default;
};

// The light `prim` is at `time`, if it is one the viewport draws: not a prim that has
// geometry of its own (a mesh light is its mesh), not invisible, and of one of `purposes`
// (none: default and proxy, what a viewport shows unless told otherwise).
USDCC_USD_UI_API std::optional<LightDesc> describeLight(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time,
                                                        const PXR_NS::TfTokenVector& purposes = {});

// Every light of `stage` that describeLight() has one for, those inside instances too.
USDCC_USD_UI_API std::vector<LightDesc> collectLights(const PXR_NS::UsdStageRefPtr& stage, PXR_NS::UsdTimeCode time,
                                                      const PXR_NS::TfTokenVector& purposes = {});

// The view, a light's lines and a click on them are the gizmos' own (viewport_gizmos.h).
using LightView = GizmoView;
using LightGizmo = PrimGizmo;
using LightHit = GizmoHit;

USDCC_USD_UI_API std::vector<LightGizmo> buildLightGizmos(const std::vector<LightDesc>& lights, const LightView& view);

inline std::optional<LightHit> pickLight(const std::vector<LightGizmo>& gizmos, const LightView& view,
                                         const PXR_NS::GfVec2d& ndc, double tolerancePixels) {
    return pickGizmo(gizmos, view, ndc, tolerancePixels);
}

// The world-space box around the lights at and under `paths`, for Fit to View: a shape's
// own box, and half a metre each way round a light that is drawn as a symbol. nullopt when
// there's no light among them.
USDCC_USD_UI_API std::optional<PXR_NS::GfRange3d> lightBounds(const PXR_NS::UsdStageRefPtr& stage,
                                                              const std::vector<PXR_NS::SdfPath>& paths,
                                                              PXR_NS::UsdTimeCode time,
                                                              const PXR_NS::TfTokenVector& purposes = {});

// A stage's lights, kept between frames (PrimDescCache).
class USDCC_USD_UI_API LightGizmos {
public:
    LightGizmos();
    ~LightGizmos();
    LightGizmos(const LightGizmos&) = delete;
    LightGizmos& operator=(const LightGizmos&) = delete;

    const std::vector<LightDesc>& lights(const PXR_NS::UsdStageRefPtr& stage, PXR_NS::UsdTimeCode time,
                                         const PXR_NS::TfTokenVector& purposes = {});

private:
    PrimDescCache<LightDesc> m_cache;
};

}  // namespace usdcc::usd
