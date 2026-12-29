#include "usdcc/usd/viewport_schema.h"

#include "usdcc/core/log.h"

#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>

namespace usdcc::usd {

bool registerViewportSchema(const std::filesystem::path& folder) {
    const std::u8string text = folder.generic_u8string();
    const std::string path(text.begin(), text.end());
    PXR_NS::PlugRegistry& registry = PXR_NS::PlugRegistry::GetInstance();
    // Nothing comes back for a plugin that is registered already, so it's asked for by name.
    registry.RegisterPlugins(path);
    if (registry.GetPluginWithName("usdccViewport")) return true;
    USDCC_LOG_WARNING("usdcc.usd", "No schema for viewport setups in {}: their prims have an unknown type", path);
    return false;
}

bool isViewportSetup(const PXR_NS::UsdPrim& prim) {
    static const PXR_NS::TfToken type(kViewportPrimType);
    return prim && prim.GetTypeName() == type;
}

bool isInViewportSetup(const PXR_NS::UsdPrim& prim) { return prim && isViewportSetup(prim.GetParent()); }

}  // namespace usdcc::usd
