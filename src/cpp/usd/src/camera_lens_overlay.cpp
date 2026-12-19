#include "camera_lens_overlay.h"

#include "fixed_data_sources.h"

#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/tokens.h>

namespace usdcc::usd {

using hd::FixedContainerDataSource;
using hd::FixedTypedDataSource;

CameraLensOverlay::CameraLensOverlay() : m_retained(PXR_NS::HdRetainedSceneIndex::New()), m_sceneIndex(m_retained) {}

void CameraLensOverlay::set(const PXR_NS::SdfPath& camera, double focalLength, const std::optional<CameraLens>& lens) {
    float fStop = 0.0f;
    float focusDistance = 0.0f;
    if (lens && lens->radius > 0.0 && focalLength > 0.0) {
        fStop = static_cast<float>(focalLength / (2.0 * lens->radius));
        focusDistance = static_cast<float>(lens->focusDistance);
    }
    if (camera != m_camera && !m_camera.IsEmpty()) {
        m_retained->RemovePrims({{m_camera}});
        m_camera = {};
        m_fStop = m_focusDistance = 0.0f;
    }
    if (camera.IsEmpty() || (fStop == m_fStop && focusDistance == m_focusDistance)) return;
    m_camera = camera;
    m_fStop = fStop;
    m_focusDistance = focusDistance;
    // Added again rather than dirtied: the data sources hold what they're given, and a lens
    // changes far less often than the view.
    m_retained->AddPrims(
        {{m_camera, PXR_NS::HdPrimTypeTokens->camera,
          FixedContainerDataSource::New(FixedContainerDataSource::Children{
              {PXR_NS::HdCameraSchemaTokens->camera,
               FixedContainerDataSource::New(FixedContainerDataSource::Children{
                   {PXR_NS::HdCameraSchemaTokens->fStop, FixedTypedDataSource<float>::New(fStop)},
                   {PXR_NS::HdCameraSchemaTokens->focusDistance, FixedTypedDataSource<float>::New(focusDistance)}})}})}});
}

}  // namespace usdcc::usd
