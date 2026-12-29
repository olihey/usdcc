#pragma once

// Which schema types are OpenUSD's own: a USD plugin pack in the same installation can bring
// more (docs/in-progress/USD_PLUGINS.md), which a test of USD's own types leaves out.

#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/tf/type.h>
#include <pxr/usd/usd/schemaRegistry.h>

#include <filesystem>
#include <string>

namespace usdcc::test {

// Whether `type` comes from the folder OpenUSD's own libraries are in, lib/usd. False for a
// type no plugin declares.
inline bool isOpenUsdType(const PXR_NS::TfType& type) {
    // The folder with the plugins' folders: lib/usd for lib/usd/usdGeom/resources.
    const auto pluginsFolder = [](const PXR_NS::PlugPluginPtr& plugin) {
        return std::filesystem::path(plugin->GetResourcePath()).lexically_normal().parent_path().parent_path();
    };
    PXR_NS::PlugRegistry& plugins = PXR_NS::PlugRegistry::GetInstance();
    const PXR_NS::PlugPluginPtr usd = plugins.GetPluginWithName("usd");
    const PXR_NS::PlugPluginPtr plugin = type.IsUnknown() ? PXR_NS::PlugPluginPtr() : plugins.GetPluginForType(type);
    return usd && plugin && pluginsFolder(plugin) == pluginsFolder(usd);
}

// The same for a prim type by its name in a scene, such as "Cube".
inline bool isOpenUsdType(const std::string& name) {
    return isOpenUsdType(PXR_NS::UsdSchemaRegistry::GetTypeFromSchemaTypeName(PXR_NS::TfToken(name)));
}

}  // namespace usdcc::test
