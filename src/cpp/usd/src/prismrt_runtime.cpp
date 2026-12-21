#include "usdcc/usd/prismrt_runtime.h"

#include "usdcc/core/log.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/usd/usd_environment.h"

#include <pxr/base/arch/env.h>
#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>
#include <pxr/usd/usdMtlx/utils.h>

#include <filesystem>
#include <system_error>

namespace usdcc::usd {

namespace {

// The networks PrismRT's Vulkan denoiser reads (src/device/vulkan/vulkan_denoiser.cpp).
constexpr const char* kPrefilterModels[] = {"rt_alb", "rt_alb_large", "rt_nrm", "rt_nrm_large"};

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

}  // namespace

std::string prismRtMaterialXLibraries(const std::vector<std::string>& folders) {
    for (const std::string& folder : folders) {
        const std::filesystem::path libraries = core::utf8Path(folder);
        std::error_code error;
        if (std::filesystem::is_regular_file(libraries / "stdlib" / "stdlib_defs.mtlx", error) &&
            std::filesystem::is_directory(libraries / "mdl", error)) {
            return folder;
        }
    }
    return {};
}

std::string prismRtDenoiserWeights(const std::string& resources) {
    if (resources.empty()) return {};
    const std::filesystem::path folder = core::utf8Path(resources) / "vk_oidn";
    for (const char* model : kPrefilterModels) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(folder / (std::string(model) + ".vkoidnw"), error)) return {};
    }
    return utf8(folder);
}

std::string prismRtMdlLibrary(const std::string& resources) {
#if defined(_WIN32)
    (void)resources;
    return {};
#else
    if (resources.empty()) return {};
    // The SDK's own name on macOS too, which PrismRT asks for (src/material/mdl/loader.h).
    const std::filesystem::path library = (core::utf8Path(resources) / ".." / "lib" / "libmdl_sdk.so").lexically_normal();
    std::error_code error;
    return std::filesystem::is_regular_file(library, error) ? utf8(library) : std::string();
#endif
}

std::string prismRtDxc(const std::string& resources) {
    if (resources.empty()) return {};
#if defined(_WIN32)
    constexpr const char* kProgram = "dxc.exe";
#else
    constexpr const char* kProgram = "dxc";
#endif
    const std::filesystem::path program = core::utf8Path(resources).parent_path() / "bin" / kProgram;
    std::error_code error;
    return std::filesystem::is_regular_file(program, error) ? utf8(program) : std::string();
}

PrismRtEnvironment applyPrismRtEnvironment() {
    PrismRtEnvironment set;
    if (PXR_NS::ArchGetEnv(kPrismRtMaterialXVariable).empty()) {
        set.materialX = prismRtMaterialXLibraries(PXR_NS::UsdMtlxStandardLibraryPaths());
        if (set.materialX.empty()) {
            USDCC_LOG_DEBUG("usdcc.usd", "No MaterialX libraries with MDL modules for PrismRT in OpenUSD's own folders");
        } else {
            setUsdEnvironmentVariable(kPrismRtMaterialXVariable, set.materialX, "usdcc");
            USDCC_LOG_DEBUG("usdcc.usd", "{}={} (for the PrismRT pack)", kPrismRtMaterialXVariable, set.materialX);
        }
    }
    // Asked of the registry, not of the plugin: nothing of PrismRT is loaded for it.
    const PXR_NS::PlugPluginPtr plugin = PXR_NS::PlugRegistry::GetInstance().GetPluginWithName("hdPrism");
    const std::string resources = plugin ? plugin->GetResourcePath() : std::string();
    if (PXR_NS::ArchGetEnv(kPrismRtWeightsVariable).empty()) {
        set.weights = prismRtDenoiserWeights(resources);
        if (!set.weights.empty()) {
            setUsdEnvironmentVariable(kPrismRtWeightsVariable, set.weights, "usdcc");
            USDCC_LOG_DEBUG("usdcc.usd", "{}={} (for the PrismRT pack)", kPrismRtWeightsVariable, set.weights);
        }
    }
    if (PXR_NS::ArchGetEnv(kPrismRtMdlVariable).empty()) {
        set.mdl = prismRtMdlLibrary(resources);
        if (!set.mdl.empty()) {
            setUsdEnvironmentVariable(kPrismRtMdlVariable, set.mdl, "usdcc");
            USDCC_LOG_DEBUG("usdcc.usd", "{}={} (for the PrismRT pack)", kPrismRtMdlVariable, set.mdl);
        }
    }
    if (PXR_NS::ArchGetEnv(kPrismRtDxcVariable).empty()) {
        set.dxc = prismRtDxc(resources);
        if (!set.dxc.empty()) {
            setUsdEnvironmentVariable(kPrismRtDxcVariable, set.dxc, "usdcc");
            USDCC_LOG_DEBUG("usdcc.usd", "{}={} (for the PrismRT pack)", kPrismRtDxcVariable, set.dxc);
        }
    }
    return set;
}

}  // namespace usdcc::usd
