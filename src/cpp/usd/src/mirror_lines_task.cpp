#include "mirror_lines_task.h"

#include <pxr/imaging/hd/changeTracker.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/hgiConversions.h>
#include <pxr/imaging/hgi/blitCmds.h>
#include <pxr/imaging/hgi/blitCmdsOps.h>
#include <pxr/imaging/hgi/hgi.h>

#include <algorithm>
#include <cstddef>

namespace usdcc::usd {

std::ostream& operator<<(std::ostream& out, const MirrorLinesTaskParams& params) {
    return out << "MirrorLinesTask: " << params.color << " " << params.reflected << " " << params.layers.size();
}

MirrorLinesTask::MirrorLinesTask(PXR_NS::HdSceneDelegate*, const PXR_NS::SdfPath& id) : HdxTask(id) {}

MirrorLinesTask::~MirrorLinesTask() {
    if (m_texture) _GetHgi()->DestroyTexture(&m_texture);
}

void MirrorLinesTask::_Sync(PXR_NS::HdSceneDelegate* delegate, PXR_NS::HdTaskContext*, PXR_NS::HdDirtyBits* dirtyBits) {
    if ((*dirtyBits) & PXR_NS::HdChangeTracker::DirtyParams) _GetTaskParams(delegate, &m_params);
    *dirtyBits = PXR_NS::HdChangeTracker::Clean;
}

void MirrorLinesTask::Prepare(PXR_NS::HdTaskContext*, PXR_NS::HdRenderIndex* renderIndex) {
    // Looked up for each frame: a buffer made again keeps its path.
    const auto bufferAt = [renderIndex](const PXR_NS::SdfPath& path) {
        return path.IsEmpty() ? nullptr
                              : static_cast<PXR_NS::HdRenderBuffer*>(
                                    renderIndex->GetBprim(PXR_NS::HdPrimTypeTokens->renderBuffer, path));
    };
    m_color = bufferAt(m_params.color);
    m_reflected = bufferAt(m_params.reflected);
}

void MirrorLinesTask::Execute(PXR_NS::HdTaskContext* context) {
    // With no line in view the color stays as the frame has it.
    const bool any = std::any_of(m_params.layers.begin(), m_params.layers.end(), [](const MirrorLinesLayer& layer) {
        return layer.lines && !layer.lines->coverage.empty() && layer.opacity > 0.0f;
    });
    if (!any || !m_color || !m_reflected) return;
    const std::size_t width = m_color->GetWidth(), height = m_color->GetHeight();
    if (width == 0 || height == 0 || m_reflected->GetWidth() != width || m_reflected->GetHeight() != height) return;

    const PXR_NS::HdFormat format = m_color->GetFormat();
    m_picture.resize(width * height * PXR_NS::HdDataSizeOfFormat(format));
    m_color->Resolve();
    const auto* const color = static_cast<const std::byte*>(m_color->Map());
    if (color) std::copy(color, color + m_picture.size(), m_picture.begin());
    m_color->Unmap();
    m_reflected->Resolve();
    const void* const reflected = m_reflected->Map();
    const bool done = color && takeMirrorLines(format, m_picture.data(), m_reflected->GetFormat(), reflected, width,
                                               height, m_params.layers);
    m_reflected->Unmap();
    if (!done) return;

    // The size and the format of the color it replaces, as the tasks after this one draw into
    // both by turns.
    const PXR_NS::GfVec3i size(static_cast<int>(width), static_cast<int>(height), 1);
    const PXR_NS::HgiFormat textureFormat = PXR_NS::HdxHgiConversions::GetHgiFormat(format);
    if (m_texture && (m_texture->GetDescriptor().dimensions != size || m_texture->GetDescriptor().format != textureFormat))
        _GetHgi()->DestroyTexture(&m_texture);
    if (m_texture) {
        PXR_NS::HgiTextureCpuToGpuOp copy;
        copy.bufferByteSize = m_picture.size();
        copy.cpuSourceBuffer = m_picture.data();
        copy.gpuDestinationTexture = m_texture;
        const PXR_NS::HgiBlitCmdsUniquePtr commands = _GetHgi()->CreateBlitCmds();
        commands->CopyTextureCpuToGpu(copy);
        _GetHgi()->SubmitCmds(commands.get());
    } else {
        PXR_NS::HgiTextureDesc desc;
        desc.debugName = "usdcc color under lines in mirrors";
        desc.dimensions = size;
        desc.format = textureFormat;
        desc.usage = PXR_NS::HgiTextureUsageBitsColorTarget | PXR_NS::HgiTextureUsageBitsShaderRead;
        desc.initialData = m_picture.data();
        desc.pixelsByteSize = m_picture.size();
        m_texture = _GetHgi()->CreateTexture(desc);
    }
    if (m_texture) (*context)[PXR_NS::HdAovTokens->color] = PXR_NS::VtValue(m_texture);
}

}  // namespace usdcc::usd
