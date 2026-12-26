#pragma once

// The viewport's cameras (docs/done/VIEWPORT_CAMERA.md §11): Hydra draws nothing for a camera,
// so each one of the stage becomes a wireframe built from its own attributes, a body and
// the frustum it sees through, as world-space lines the viewport draws over the render and
// which a click can hit. As the lights are (light_gizmos.h). No Qt in here.

#include "usdcc/core/export.h"

#include "usdcc/usd/viewport_gizmos.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/range2d.h>
#include <pxr/base/gf/range3d.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

#include <optional>
#include <vector>

namespace usdcc::usd {

// One camera at one time: what its attributes say, with no viewport in it.
struct CameraDesc {
    PXR_NS::SdfPath path;
    // Where it is and how it's turned, without its scale: it looks down its -Z, its Y is up.
    PXR_NS::GfMatrix4d toWorld{1.0};
    bool orthographic = false;
    // What it sees across its view: at a distance of 1 in front of it for a perspective,
    // as large as it is for an orthographic one. From its focal length, apertures and
    // aperture offsets (GfCamera's frustum).
    PXR_NS::GfRange2d window{PXR_NS::GfVec2d(-0.5), PXR_NS::GfVec2d(0.5)};
    double nearClip = 0.0;
    double farClip = 0.0;
    double focusDistance = 0.0;  // 0: none
    bool operator==(const CameraDesc&) const = default;
};

// The camera `prim` is at `time`, if it is one the viewport draws: not invisible, and of
// one of `purposes` (none: default and proxy).
USDCC_USD_UI_API std::optional<CameraDesc> describeCamera(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time,
                                                          const PXR_NS::TfTokenVector& purposes = {});

// Every camera of `stage` that describeCamera() has one for, those inside instances too.
USDCC_USD_UI_API std::vector<CameraDesc> collectCameras(const PXR_NS::UsdStageRefPtr& stage, PXR_NS::UsdTimeCode time,
                                                        const PXR_NS::TfTokenVector& purposes = {});

// Each camera's lines for `view`, but not `lookedThrough`'s: the one the view is seen
// through would only be lines across its own picture.
//
// A body the size of a symbol and, the same size on the screen wherever it is, a short
// frustum of the camera's own shape (a box for an orthographic one) with a triangle over
// its top. Selected, the frustum is the real one instead: from the near clipping plane out
// to the focus distance, with a cross there, or three times the short one without a focus.
USDCC_USD_UI_API std::vector<PrimGizmo> buildCameraGizmos(const std::vector<CameraDesc>& cameras, const GizmoView& view,
                                                          const PXR_NS::SdfPath& lookedThrough = {});

// The world-space box around the cameras at and under `paths`, for Fit to View: half a
// metre each way round each. nullopt when there's no camera among them.
USDCC_USD_UI_API std::optional<PXR_NS::GfRange3d> cameraBounds(const PXR_NS::UsdStageRefPtr& stage,
                                                               const std::vector<PXR_NS::SdfPath>& paths,
                                                               PXR_NS::UsdTimeCode time,
                                                               const PXR_NS::TfTokenVector& purposes = {});

// A stage's cameras, kept between frames (PrimDescCache).
class USDCC_USD_UI_API CameraGizmos {
public:
    CameraGizmos();
    ~CameraGizmos();
    CameraGizmos(const CameraGizmos&) = delete;
    CameraGizmos& operator=(const CameraGizmos&) = delete;

    const std::vector<CameraDesc>& cameras(const PXR_NS::UsdStageRefPtr& stage, PXR_NS::UsdTimeCode time,
                                           const PXR_NS::TfTokenVector& purposes = {});

private:
    PrimDescCache<CameraDesc> m_cache;
};

}  // namespace usdcc::usd
