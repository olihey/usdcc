#include "camera_lens_overlay.h"

#include "fixed_data_sources.h"

#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/xformSchema.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace usdcc::usd {

using hd::FixedContainerDataSource;
using hd::FixedTypedDataSource;

namespace {

// HD_DECLARE_DATASOURCE names these without OpenUSD's namespace.
using PXR_NS::HdDataSourceAllocator;
using PXR_NS::HdDataSourceBase;
using PXR_NS::HdDataSourceBaseHandle;

// A camera's place while its shutter is open.
class MovingCameraDataSource final : public PXR_NS::HdTypedSampledDataSource<PXR_NS::GfMatrix4d> {
public:
    HD_DECLARE_DATASOURCE(MovingCameraDataSource);
    using Time = PXR_NS::HdSampledDataSource::Time;
    using Keys = std::vector<CameraShutter::Key>;

    PXR_NS::VtValue GetValue(Time time) override { return PXR_NS::VtValue(GetTypedValue(time)); }
    PXR_NS::GfMatrix4d GetTypedValue(Time time) override {
        // The frame's own place is exact: the grid, the picks and the gizmos are drawn from it.
        if (time == 0.0f) return m_toWorld;
        const auto next = std::find_if(m_keys.begin(), m_keys.end(), [time](const auto& key) { return key.time >= time; });
        if (next == m_keys.begin()) return m_toWorld * m_keys.front().moved;
        if (next == m_keys.end()) return m_toWorld * m_keys.back().moved;
        const auto& before = *(next - 1);
        const double share = (time - before.time) / (next->time - before.time);
        return m_toWorld * (before.moved * (1.0 - share) + next->moved * share);
    }
    bool GetContributingSampleTimesForInterval(Time, Time, std::vector<Time>* times) override {
        if (times) {
            times->clear();
            for (const CameraShutter::Key& key : m_keys) times->push_back(static_cast<Time>(key.time));
        }
        return true;
    }

private:
    MovingCameraDataSource(const PXR_NS::GfMatrix4d& toWorld, Keys keys) : m_toWorld(toWorld), m_keys(std::move(keys)) {}
    PXR_NS::GfMatrix4d m_toWorld;
    Keys m_keys;  // never empty
};

}  // namespace

CameraLensOverlay::CameraLensOverlay() : m_retained(PXR_NS::HdRetainedSceneIndex::New()), m_sceneIndex(m_retained) {}

void CameraLensOverlay::set(const PXR_NS::SdfPath& camera, double focalLength, const std::optional<CameraLens>& lens,
                            const PXR_NS::GfMatrix4d& toWorld, const std::optional<CameraShutter>& shutter) {
    Said said;
    if (lens && lens->radius > 0.0 && focalLength > 0.0) {
        said.fStop = static_cast<float>(focalLength / (2.0 * lens->radius));
        said.focusDistance = static_cast<float>(lens->focusDistance);
    }
    if (shutter) {
        said.shutter = *shutter;
        if (!shutter->motion.empty()) said.toWorld = toWorld;
    }
    if (camera != m_camera && !m_camera.IsEmpty()) {
        m_retained->RemovePrims({{m_camera}});
        m_camera = {};
        m_said = {};
    }
    if (camera.IsEmpty() || said == m_said) return;
    m_camera = camera;
    m_said = said;
    // Added again rather than dirtied: the data sources hold what they're given, and a lens
    // changes far less often than the view. A camera that moves is another one every frame anyway.
    FixedContainerDataSource::Children prim{
        {PXR_NS::HdCameraSchemaTokens->camera,
         FixedContainerDataSource::New(FixedContainerDataSource::Children{
             {PXR_NS::HdCameraSchemaTokens->fStop, FixedTypedDataSource<float>::New(said.fStop)},
             {PXR_NS::HdCameraSchemaTokens->focusDistance, FixedTypedDataSource<float>::New(said.focusDistance)},
             {PXR_NS::HdCameraSchemaTokens->shutterOpen, FixedTypedDataSource<double>::New(said.shutter.open)},
             {PXR_NS::HdCameraSchemaTokens->shutterClose, FixedTypedDataSource<double>::New(said.shutter.close)}})}};
    if (!said.shutter.motion.empty()) {
        prim.emplace_back(PXR_NS::HdXformSchemaTokens->xform,
                          FixedContainerDataSource::New(FixedContainerDataSource::Children{
                              {PXR_NS::HdXformSchemaTokens->matrix,
                               MovingCameraDataSource::New(said.toWorld, said.shutter.motion)}}));
    }
    m_retained->AddPrims({{m_camera, PXR_NS::HdPrimTypeTokens->camera, FixedContainerDataSource::New(std::move(prim))}});
}

}  // namespace usdcc::usd
