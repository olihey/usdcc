#pragma once

#include "usdcc/usd/camera_framing.h"

#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/usd/sdf/path.h>

#include <optional>

namespace usdcc::usd {

// A lens and a shutter for a camera another scene index makes from matrices alone, as HVT's frame
// pass makes the viewport's: laid over that camera's prim by Hydra's merging of the scene indices
// inserted into a render index (docs/done/VIEWPORT_CAMERA.md §3).
class CameraLensOverlay {
public:
    CameraLensOverlay();

    // Sets the lens and the shutter of the camera at `camera`, or none. `focalLength` is that
    // prim's own, in world units: a renderer works the lens's radius out from it and the f-stop,
    // so the f-stop given is the one that makes the radius right. `toWorld` is where the prim is
    // at the frame itself. Nothing is said when nothing changed.
    void set(const PXR_NS::SdfPath& camera, double focalLength, const std::optional<CameraLens>& lens,
             const PXR_NS::GfMatrix4d& toWorld, const std::optional<CameraShutter>& shutter);

    // To insert into the render index, before the scene index that makes the camera: the earlier
    // one wins where both have a value, and the camera's place is in both while it moves. Without
    // a prim until there's a lens or a shutter.
    const PXR_NS::HdSceneIndexBaseRefPtr& sceneIndex() const { return m_sceneIndex; }

private:
    PXR_NS::HdRetainedSceneIndexRefPtr m_retained;
    PXR_NS::HdSceneIndexBaseRefPtr m_sceneIndex;  // the same
    PXR_NS::SdfPath m_camera;  // the prim in it, empty for none
    // What it says.
    struct Said {
        float fStop = 0.0f;  // 0 is a pinhole
        float focusDistance = 0.0f;
        CameraShutter shutter;  // never open: no motion blur
        PXR_NS::GfMatrix4d toWorld{1.0};  // only of a camera that moves
        bool operator==(const Said&) const = default;
    };
    Said m_said;
};

}  // namespace usdcc::usd
