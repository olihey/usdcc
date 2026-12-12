#include "usdcc/usd/exclusive_renderers.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/shader_node_catalog.h"

#include <map>
#include <utility>

namespace usdcc::usd {

namespace {

// Held groups, and by whom.
std::map<std::string, std::string>& holders() {
    static std::map<std::string, std::string> map;
    return map;
}

}  // namespace

std::string exclusiveRendererGroup(const PXR_NS::TfToken& pluginId) {
    return pluginId.GetString().starts_with("HdPrman") ? "RenderMan" : std::string();
}

bool exclusiveRendererInUse(const PXR_NS::TfToken& pluginId) {
    const std::string group = exclusiveRendererGroup(pluginId);
    return !group.empty() && holders().contains(group);
}

ExclusiveRendererClaim::ExclusiveRendererClaim(const PXR_NS::TfToken& pluginId, std::string holder) {
    const std::string group = exclusiveRendererGroup(pluginId);
    if (group.empty()) {
        m_granted = true;
        return;
    }
    if (const auto found = holders().find(group); found != holders().end()) {
        m_refusal = group + " renders in one place at a time, and " + found->second +
                    " has it: switch that to another renderer first";
        return;
    }
    // Read now, while no other delegate of it exists: once held, they can't be (the header).
    rendererSettingDefaults(pluginId);
    renderDelegateShading(pluginId.GetString());
    holders().emplace(group, std::move(holder));
    m_group = group;
    m_granted = true;
    USDCC_LOG_DEBUG("usdcc.viewport", "{} claimed by {} ({})", group, holders()[group], pluginId.GetString());
}

ExclusiveRendererClaim::~ExclusiveRendererClaim() { release(); }

ExclusiveRendererClaim::ExclusiveRendererClaim(ExclusiveRendererClaim&& other) noexcept
    : m_group(std::exchange(other.m_group, {})),
      m_granted(std::exchange(other.m_granted, false)),
      m_refusal(std::move(other.m_refusal)) {}

ExclusiveRendererClaim& ExclusiveRendererClaim::operator=(ExclusiveRendererClaim&& other) noexcept {
    if (this != &other) {
        release();
        m_group = std::exchange(other.m_group, {});
        m_granted = std::exchange(other.m_granted, false);
        m_refusal = std::move(other.m_refusal);
    }
    return *this;
}

void ExclusiveRendererClaim::release() {
    if (!m_group.empty()) {
        holders().erase(m_group);
        USDCC_LOG_DEBUG("usdcc.viewport", "{} released", m_group);
        m_group.clear();
    }
    m_granted = false;
}

}  // namespace usdcc::usd
