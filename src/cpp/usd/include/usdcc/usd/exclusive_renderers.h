#pragma once

// Render delegates a process can have only one of at a time. RenderMan's (hdPrman) runs one
// Riley per process: making a second delegate ends the first one's Riley and leaves that
// delegate in place, which then crashes at its next sync (third_party/renderman/plugin/hdPrman/
// rendererPlugin.cpp in OpenUSD). Its loaders all share that one RenderMan, so they count as
// one renderer here ("RenderMan").
//
// Whatever keeps such a delegate (a viewport's render index, a final render) holds an
// ExclusiveRendererClaim for as long as it does. While one is held, nothing else in usdcc makes
// a delegate of that renderer: another viewport or final render is refused, and what is read
// from a delegate made for the purpose (its settings and AOVs, renderer_settings.h; its shading
// systems, shader_node_catalog.h) comes from what was read before the claim. Main thread only.

#include <pxr/base/tf/token.h>

#include <string>

namespace usdcc::usd {

// The renderer `pluginId` belongs to if a process can have only one of it: "RenderMan" for
// hdPrman's plugins ("HdPrmanLoaderRendererPlugin", "HdPrmanXpuLoaderRendererPlugin", ...).
// Empty for every other plugin.
std::string exclusiveRendererGroup(const PXR_NS::TfToken& pluginId);

// Whether a claim on `pluginId`'s renderer is held. False for a plugin of no group.
bool exclusiveRendererInUse(const PXR_NS::TfToken& pluginId);

class ExclusiveRendererClaim {
public:
    // Holds nothing.
    ExclusiveRendererClaim() = default;

    // Claims `pluginId`'s renderer for `holder` ("a viewport", "a final render", said in the
    // message of a claim it refuses). Granted at once for a plugin of no group. For one of a
    // group that's free, it first reads what the app asks a delegate for (its settings and
    // AOVs, and its shading systems), through a delegate made and freed here, while no other
    // of it exists; then holds it. Not granted while another claim on it is held.
    ExclusiveRendererClaim(const PXR_NS::TfToken& pluginId, std::string holder);
    ~ExclusiveRendererClaim();

    ExclusiveRendererClaim(ExclusiveRendererClaim&& other) noexcept;
    ExclusiveRendererClaim& operator=(ExclusiveRendererClaim&& other) noexcept;
    ExclusiveRendererClaim(const ExclusiveRendererClaim&) = delete;
    ExclusiveRendererClaim& operator=(const ExclusiveRendererClaim&) = delete;

    bool granted() const { return m_granted; }
    // Why it wasn't granted, to show: "RenderMan renders in one place at a time, and a viewport
    // has it: ...". Empty when it was.
    const std::string& refusal() const { return m_refusal; }

    // Lets it go now, as the destructor does.
    void release();

private:
    std::string m_group;  // held, if not empty
    bool m_granted = false;
    std::string m_refusal;
};

}  // namespace usdcc::usd
