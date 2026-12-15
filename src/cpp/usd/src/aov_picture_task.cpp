#include "aov_picture_task.h"

#include "usdcc/usd/aov_picture.h"

#include <pxr/imaging/hd/changeTracker.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hgi/hgi.h>

#include <cstdint>
#include <vector>

namespace usdcc::usd {

std::ostream& operator<<(std::ostream& out, const AovPictureTaskParams& params) {
    return out << "AovPictureTask: " << params.aov << " " << params.buffer << " " << params.primIds;
}

AovPictureTask::AovPictureTask(PXR_NS::HdSceneDelegate*, const PXR_NS::SdfPath& id) : HdxTask(id) {}

AovPictureTask::~AovPictureTask() {
    if (m_texture) _GetHgi()->DestroyTexture(&m_texture);
}

void AovPictureTask::_Sync(PXR_NS::HdSceneDelegate* delegate, PXR_NS::HdTaskContext*, PXR_NS::HdDirtyBits* dirtyBits) {
    if ((*dirtyBits) & PXR_NS::HdChangeTracker::DirtyParams) _GetTaskParams(delegate, &m_params);
    *dirtyBits = PXR_NS::HdChangeTracker::Clean;
}

void AovPictureTask::Prepare(PXR_NS::HdTaskContext*, PXR_NS::HdRenderIndex* renderIndex) {
    // Looked up for each frame: a buffer made again keeps its path.
    const auto bufferAt = [renderIndex](const PXR_NS::SdfPath& path) {
        return path.IsEmpty() ? nullptr
                              : static_cast<PXR_NS::HdRenderBuffer*>(
                                    renderIndex->GetBprim(PXR_NS::HdPrimTypeTokens->renderBuffer, path));
    };
    m_buffer = bufferAt(m_params.buffer);
    m_primIds = bufferAt(m_params.primIds);
}

void AovPictureTask::Execute(PXR_NS::HdTaskContext* context) {
    if (!m_buffer) return;
    m_buffer->Resolve();
    const PXR_NS::GfVec3i size(static_cast<int>(m_buffer->GetWidth()), static_cast<int>(m_buffer->GetHeight()), 1);
    const void* data = m_buffer->Map();
    const bool masked = m_primIds && m_primIds != m_buffer && m_primIds->GetFormat() == PXR_NS::HdFormatInt32 &&
                        m_primIds->GetWidth() == m_buffer->GetWidth() && m_primIds->GetHeight() == m_buffer->GetHeight();
    if (masked) m_primIds->Resolve();
    const std::vector<std::uint8_t> picture =
        aovPicture(m_params.aov, m_buffer->GetFormat(), data, m_buffer->GetWidth(), m_buffer->GetHeight(),
                   masked ? static_cast<const std::int32_t*>(m_primIds->Map()) : nullptr);
    if (masked) m_primIds->Unmap();
    m_buffer->Unmap();
    if (picture.empty()) return;

    if (m_texture) _GetHgi()->DestroyTexture(&m_texture);
    PXR_NS::HgiTextureDesc desc;
    desc.debugName = "usdcc AOV picture";
    desc.dimensions = size;
    desc.format = PXR_NS::HgiFormatUNorm8Vec4;
    desc.usage = PXR_NS::HgiTextureUsageBitsColorTarget | PXR_NS::HgiTextureUsageBitsShaderRead;
    desc.initialData = picture.data();
    desc.pixelsByteSize = picture.size();
    m_texture = _GetHgi()->CreateTexture(desc);
    if (m_texture) (*context)[PXR_NS::HdAovTokens->color] = PXR_NS::VtValue(m_texture);
}

}  // namespace usdcc::usd
