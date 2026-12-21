#pragma once

// PrismRT in usdcc (docs/PRISMRT.md §4.1). The pack (deps/usd-plugins/prismrt.json) has the
// render delegate, the MDL SDK, DXC and the denoisers, and compiles its materials from the
// MaterialX libraries OpenUSD has. Two things PrismRT reads from variables only:
//
// - PRISM_MATERIALX_LIBRARY_PATH, where MaterialX's libraries are: without it every picture
//   is its magenta error material.
// - PRISM_VK_OIDN_WEIGHTS, the folder of the Vulkan denoiser's prefilter networks, which the
//   pack keeps with the delegate's resources and not beside prism.dll, where PrismRT looks
//   without it. Without them the Vulkan device denoises on the CPU.
//
// Qt-free.

#include <string>
#include <vector>

namespace usdcc::usd {

inline constexpr const char* kPrismRtMaterialXVariable = "PRISM_MATERIALX_LIBRARY_PATH";
inline constexpr const char* kPrismRtWeightsVariable = "PRISM_VK_OIDN_WEIGHTS";

// The first of `folders` that PrismRT can use as MaterialX's "libraries" folder: it has
// stdlib/stdlib_defs.mtlx and, in mdl, the MDL modules. "" if none has.
std::string prismRtMaterialXLibraries(const std::vector<std::string>& folders);

// The folder of vk_oidn's prefilter networks in the resources of an hdPrism plugin, whose
// resource folder is `resources`: its vk_oidn folder, if it has every network. "" if not.
std::string prismRtDenoiserWeights(const std::string& resources);

// What applyPrismRtEnvironment() set: each "" when it set nothing.
struct PrismRtEnvironment {
    std::string materialX;  // PRISM_MATERIALX_LIBRARY_PATH
    std::string weights;    // PRISM_VK_OIDN_WEIGHTS
};

// Sets PRISM_MATERIALX_LIBRARY_PATH to OpenUSD's MaterialX libraries, and
// PRISM_VK_OIDN_WEIGHTS to the networks of the hdPrism plugin OpenUSD has registered, each
// unless the environment has it already, which wins. Called at start-up after the plugins
// are registered, a downloaded pack's too, and before a renderer is asked for: PrismRT reads
// the first when its delegate is made, the second at its first denoise. With no PrismRT
// pack the variables do nothing.
PrismRtEnvironment applyPrismRtEnvironment();

}  // namespace usdcc::usd
