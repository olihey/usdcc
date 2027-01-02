#pragma once

#include "usdcc/usd/camera_framing.h"

#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/usd/sdf/path.h>

#include <optional>

namespace usdcc::usd {

// A lens for a camera another scene index makes from matrices alone, as the frame pass makes the
// viewport's: its f-stop and focus distance, laid over that camera's prim by Hydra's
// merging of the scene indices inserted into a render index (docs/done/VIEWPORT_CAMERA.md §3).
class CameraLensOverlay {
public:
    CameraLensOverlay();

    // Sets the lens of the camera at `camera`, or none. `focalLength` is that prim's own, in world
    // units: a renderer works the lens's radius out from it and the f-stop, so the f-stop
    // given is the one that makes the radius right. Nothing is said when nothing changed.
    void set(const PXR_NS::SdfPath& camera, double focalLength, const std::optional<CameraLens>& lens);

    // To insert into the render index before the one the camera is in, which is the weaker then:
    // without a prim until there's a lens.
    const PXR_NS::HdSceneIndexBaseRefPtr& sceneIndex() const { return m_sceneIndex; }

private:
    PXR_NS::HdRetainedSceneIndexRefPtr m_retained;
    PXR_NS::HdSceneIndexBaseRefPtr m_sceneIndex;  // the same
    PXR_NS::SdfPath m_camera;  // the prim in it, empty for none
    float m_fStop = 0.0f;      // what it says: 0 is a pinhole
    float m_focusDistance = 0.0f;
};

}  // namespace usdcc::usd
