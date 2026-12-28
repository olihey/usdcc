#include "usdcc/usd/thumbnail_scene.h"

#include "usdcc/usd/camera_framing.h"

#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/math.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usdGeom/bboxCache.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdLux/domeLight.h>
#include <pxr/usd/usdLux/lightAPI.h>
#include <pxr/usd/usdLux/tokens.h>
#include <pxr/usd/usdShade/material.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace usdcc::usd {

namespace {

using PXR_NS::GfFrustum;
using PXR_NS::GfRange3d;
using PXR_NS::GfVec3d;
using PXR_NS::SdfPath;
using PXR_NS::TfToken;
using PXR_NS::UsdGeomTokens;
using PXR_NS::UsdPrim;
using PXR_NS::UsdStageRefPtr;

constexpr double kFieldOfView = 30.0;  // degrees
// The subject's share of the picture.
constexpr double kFill = 0.92;

const SdfPath& lightPath() {
    static const SdfPath path("/__usdccThumbnailLight");
    return path;
}

GfRange3d boundsOf(const UsdStageRefPtr& stage, PXR_NS::UsdTimeCode time, const PXR_NS::TfTokenVector& purposes) {
    PXR_NS::UsdGeomBBoxCache cache(time, purposes, true);
    return cache.ComputeWorldBound(stage->GetPseudoRoot()).ComputeAlignedRange();
}

bool isFinite(const GfRange3d& range) {
    const double size = range.GetSize().GetLength();
    return std::isfinite(size) && std::isfinite(range.GetMidpoint().GetLength());
}

// A surface Storm can draw: MaterialX, its own GLSLFX, or the one for every renderer.
bool hasSurface(const UsdPrim& prim) {
    return static_cast<bool>(PXR_NS::UsdShadeMaterial(prim).ComputeSurfaceSource({TfToken("glslfx"), TfToken("mtlx")}));
}

void lightWith(const UsdStageRefPtr& stage, const std::string& hdri, const std::vector<UsdPrim>& lights) {
    const PXR_NS::UsdEditContext context(stage, stage->GetSessionLayer());
    // By their intensity, as a light can be geometry too.
    for (const UsdPrim& light : lights) PXR_NS::UsdLuxLightAPI(light).CreateIntensityAttr().Set(0.0f);
    const PXR_NS::UsdLuxDomeLight dome = PXR_NS::UsdLuxDomeLight::Define(stage, lightPath());
    if (!hdri.empty()) dome.CreateTextureFileAttr().Set(PXR_NS::SdfAssetPath(hdri));
    dome.CreateTextureFormatAttr().Set(PXR_NS::UsdLuxTokens->latlong);
    if (UsdGeomGetStageUpAxis(stage) == UsdGeomTokens->z) dome.AddRotateXOp().Set(90.0f);
}

ThumbnailScene materialScene(const UsdStageRefPtr& stage, const UsdPrim& material, const std::string& shape, const std::string& hdri) {
    ThumbnailScene scene;
    if (!hasSurface(material)) {
        scene.why = "its material has no surface that Storm can draw";
        return scene;
    }
    auto onShape = std::make_unique<ShadingPreviewStage>(stage);
    onShape->setEnvironment({.hdriFile = hdri});
    if (!onShape->setShape(shape, &scene.why) || !onShape->setMaterial(material.GetPath(), &scene.why)) return scene;
    if (const auto camera = onShape->shapeCamera()) {
        const double distance = (camera->target - camera->eye).GetLength();
        scene.view.view.SetLookAt(camera->eye, camera->target, GfVec3d::YAxis());
        GfFrustum frustum;
        frustum.SetPerspective(camera->verticalFov, 1.0, distance / 100.0, distance * 100.0);
        scene.view.projection = frustum.ComputeProjectionMatrix();
    } else {
        scene.view = thumbnailViewOf(onShape->shapeBounds(), false);
    }
    scene.material = material.GetPath();
    scene.stage = onShape->stage();
    scene.onShape = std::move(onShape);
    return scene;
}

}  // namespace

ThumbnailView thumbnailViewOf(const GfRange3d& bounds, bool zUp) {
    GfVec3d toEye = zUp ? GfVec3d(1.0, -1.6, 0.8) : GfVec3d(1.0, 0.8, 1.6);
    toEye.Normalize();
    const GfVec3d middle = bounds.GetMidpoint();
    const GfVec3d up = zUp ? GfVec3d::ZAxis() : GfVec3d::YAxis();
    // A point has a size too, or there is no view of it.
    const double radius = std::max(bounds.GetSize().GetLength() / 2.0, 1e-4);
    PXR_NS::GfMatrix4d turned;
    turned.SetLookAt(middle + toEye, middle, up);
    // How far back each corner is inside the picture.
    const double slope = std::tan(PXR_NS::GfDegreesToRadians(kFieldOfView / 2.0)) * kFill;
    double distance = radius * 1.01;
    for (size_t i = 0; i < 8; ++i) {
        const GfVec3d corner = turned.TransformDir(bounds.GetCorner(i) - middle);
        distance = std::max(distance, corner[2] + std::max(std::abs(corner[0]), std::abs(corner[1])) / slope);
    }
    ThumbnailView result;
    result.view.SetLookAt(middle + toEye * distance, middle, up);
    GfFrustum frustum;
    frustum.SetPerspective(kFieldOfView, 1.0, std::max(distance - radius * 1.1, distance / 1000.0), distance + radius * 1.1);
    result.projection = frustum.ComputeProjectionMatrix();
    return result;
}

ThumbnailScene makeThumbnailScene(const PrivateStage& file, const std::string& shape, const std::string& hdri) {
    ThumbnailScene scene;
    const UsdStageRefPtr& stage = file.stage;
    if (!stage) {
        scene.why = file.error;
        return scene;
    }
    if (const UsdPrim prim = stage->GetDefaultPrim(); prim && prim.IsA<PXR_NS::UsdShadeMaterial>()) {
        return materialScene(stage, prim, shape, hdri);
    }

    UsdPrim material;
    std::vector<UsdPrim> cameras;
    std::vector<UsdPrim> lights;
    for (const UsdPrim& prim : stage->Traverse()) {
        if (prim.IsA<PXR_NS::UsdGeomCamera>()) cameras.push_back(prim);
        if (prim.HasAPI<PXR_NS::UsdLuxLightAPI>()) lights.push_back(prim);
        if (!material && prim.IsA<PXR_NS::UsdShadeMaterial>() && hasSurface(prim)) material = prim;
    }
    scene.time = stage->HasAuthoredTimeCodeRange() ? PXR_NS::UsdTimeCode(stage->GetStartTimeCode()) : PXR_NS::UsdTimeCode::EarliestTime();

    GfRange3d bounds = boundsOf(stage, scene.time, {UsdGeomTokens->default_, UsdGeomTokens->render});
    if (bounds.IsEmpty()) {
        bounds = boundsOf(stage, scene.time, {UsdGeomTokens->default_, UsdGeomTokens->render, UsdGeomTokens->proxy});
        scene.proxies = !bounds.IsEmpty();
    }
    if (bounds.IsEmpty() && material) return materialScene(stage, material, shape, hdri);
    if (bounds.IsEmpty() || !isFinite(bounds)) {
        scene.why = bounds.IsEmpty() ? "there is nothing in it to draw" : "its bounds have no size";
        return scene;
    }

    UsdPrim camera = stage->GetPrimAtPath(renderSettingsCamera(stage));
    if (!camera || !camera.IsA<PXR_NS::UsdGeomCamera>()) camera = cameras.size() == 1 ? cameras.front() : UsdPrim();
    if (camera) {
        const GfFrustum frustum = stageCameraFrustum(PXR_NS::UsdGeomCamera(camera).GetCamera(scene.time), 1.0);
        scene.view = {frustum.ComputeViewMatrix(), frustum.ComputeProjectionMatrix()};
        scene.camera = camera.GetPath();
    } else {
        scene.view = thumbnailViewOf(bounds, UsdGeomGetStageUpAxis(stage) == UsdGeomTokens->z);
    }
    lightWith(stage, hdri, lights);
    scene.stage = stage;
    return scene;
}

}  // namespace usdcc::usd
