#pragma once

// Shows an AOV in place of the color (docs/done/VIEWPORT_DISPLAY.md §8): reads its render buffer,
// makes aovPicture() of it and hands that on as the frame's color, with the frame's depth as it
// is. Read on the CPU, so every delegate's formats look the same on every graphics API.

#include <pxr/base/tf/token.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hdx/task.h>
#include <pxr/imaging/hgi/texture.h>
#include <pxr/usd/sdf/path.h>

#include <ostream>

namespace usdcc::usd {

struct AovPictureTaskParams {
    PXR_NS::TfToken aov;
    PXR_NS::SdfPath buffer;  // the render buffer's, in the render index; empty for none
    PXR_NS::SdfPath primIds;  // that of aovPicture()'s `primIds`; empty for none
    bool operator==(const AovPictureTaskParams&) const = default;
};
std::ostream& operator<<(std::ostream& out, const AovPictureTaskParams& params);

class AovPictureTask final : public PXR_NS::HdxTask {
public:
    AovPictureTask(PXR_NS::HdSceneDelegate* delegate, const PXR_NS::SdfPath& id);
    ~AovPictureTask() override;

    void Prepare(PXR_NS::HdTaskContext* context, PXR_NS::HdRenderIndex* renderIndex) override;
    void Execute(PXR_NS::HdTaskContext* context) override;

protected:
    void _Sync(PXR_NS::HdSceneDelegate* delegate, PXR_NS::HdTaskContext* context, PXR_NS::HdDirtyBits* dirtyBits) override;

private:
    AovPictureTaskParams m_params;
    PXR_NS::HdRenderBuffer* m_buffer = nullptr;  // both for the frame being drawn
    PXR_NS::HdRenderBuffer* m_primIds = nullptr;
    PXR_NS::HgiTextureHandle m_texture;
};

}  // namespace usdcc::usd
