#pragma once

// Takes a layer's lines in mirrors out of the frame's color (mirror_lines.h), before the view
// transform. On the CPU, where the renderers that hand over their reflected light have both.

#include "mirror_lines.h"

#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hdx/task.h>
#include <pxr/imaging/hgi/texture.h>
#include <pxr/usd/sdf/path.h>

#include <cstddef>
#include <ostream>
#include <vector>

namespace usdcc::usd {

struct MirrorLinesTaskParams {
    PXR_NS::SdfPath color;  // the render buffers', in the render index; empty for none
    PXR_NS::SdfPath reflected;
    std::vector<MirrorLinesLayer> layers;
    bool operator==(const MirrorLinesTaskParams&) const = default;
};
std::ostream& operator<<(std::ostream& out, const MirrorLinesTaskParams& params);

class MirrorLinesTask final : public PXR_NS::HdxTask {
public:
    MirrorLinesTask(PXR_NS::HdSceneDelegate* delegate, const PXR_NS::SdfPath& id);
    ~MirrorLinesTask() override;

    void Prepare(PXR_NS::HdTaskContext* context, PXR_NS::HdRenderIndex* renderIndex) override;
    void Execute(PXR_NS::HdTaskContext* context) override;

protected:
    void _Sync(PXR_NS::HdSceneDelegate* delegate, PXR_NS::HdTaskContext* context, PXR_NS::HdDirtyBits* dirtyBits) override;

private:
    MirrorLinesTaskParams m_params;
    PXR_NS::HdRenderBuffer* m_color = nullptr;  // both for the frame being drawn
    PXR_NS::HdRenderBuffer* m_reflected = nullptr;
    std::vector<std::byte> m_picture;
    PXR_NS::HgiTextureHandle m_texture;
};

}  // namespace usdcc::usd
