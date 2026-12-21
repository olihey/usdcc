#pragma once

// PrismRT in usdcc (docs/PRISMRT.md §4.1). The pack (deps/usd-plugins/prismrt.json) has the
// render delegate, the MDL SDK, DXC and the denoisers, and compiles its materials from the
// MaterialX libraries OpenUSD has. Four things PrismRT reads from variables only:
//
// - PRISM_MATERIALX_LIBRARY_PATH, where MaterialX's libraries are: without it every picture
//   is its magenta error material.
// - PRISM_VK_OIDN_WEIGHTS, the folder of the Vulkan denoiser's prefilter networks, which the
//   pack keeps with the delegate's resources and not beside prism.dll, where PrismRT looks
//   without it. Without them the Vulkan device denoises on the CPU.
// - PRISM_MDL_SDK_LIBRARY, the MDL SDK's library, which PrismRT opens by its name alone. On
//   Windows the pack's bin is on PATH, where it is found. On macOS the pack keeps it in the
//   delegate's lib folder, where dlopen() doesn't look: without it every material is magenta.
// - PRISM_DXC, the HLSL compiler the GPU devices compile their kernels with, which PrismRT
//   looks for on PATH without it. On Windows the pack's bin is there. On macOS the pack keeps
//   it in the delegate's bin folder: without it the Metal device isn't used, and PrismRT
//   renders on the CPU.
//
// Qt-free.

#include <string>
#include <vector>

namespace usdcc::usd {

inline constexpr const char* kPrismRtMaterialXVariable = "PRISM_MATERIALX_LIBRARY_PATH";
inline constexpr const char* kPrismRtWeightsVariable = "PRISM_VK_OIDN_WEIGHTS";
inline constexpr const char* kPrismRtMdlVariable = "PRISM_MDL_SDK_LIBRARY";
inline constexpr const char* kPrismRtDxcVariable = "PRISM_DXC";

// The first of `folders` that PrismRT can use as MaterialX's "libraries" folder: it has
// stdlib/stdlib_defs.mtlx and, in mdl, the MDL modules. "" if none has.
std::string prismRtMaterialXLibraries(const std::vector<std::string>& folders);

// The folder of vk_oidn's prefilter networks in the resources of an hdPrism plugin, whose
// resource folder is `resources`: its vk_oidn folder, if it has every network. "" if not.
std::string prismRtDenoiserWeights(const std::string& resources);

// The MDL SDK's library, libmdl_sdk.so (on macOS too), in the lib folder beside the resource
// folder `resources` of an hdPrism plugin, if it is there. "" if not, and always on Windows,
// where the pack has it in bin.
std::string prismRtMdlLibrary(const std::string& resources);

// The program dxc in the bin folder beside the resource folder `resources` of an hdPrism
// plugin, if it is there. "" if not, and always on Windows, where the pack's bin is on PATH.
std::string prismRtDxc(const std::string& resources);

// What applyPrismRtEnvironment() set: each "" when it set nothing.
struct PrismRtEnvironment {
    std::string materialX;  // PRISM_MATERIALX_LIBRARY_PATH
    std::string weights;    // PRISM_VK_OIDN_WEIGHTS
    std::string mdl;        // PRISM_MDL_SDK_LIBRARY
    std::string dxc;        // PRISM_DXC
};

// Sets PRISM_MATERIALX_LIBRARY_PATH to OpenUSD's MaterialX libraries, and
// PRISM_VK_OIDN_WEIGHTS, PRISM_MDL_SDK_LIBRARY and PRISM_DXC to the files of the hdPrism
// plugin OpenUSD has registered, each unless the environment has it already, which wins.
// Called at start-up after the plugins are registered, a downloaded pack's too, and before a
// renderer is asked for: PrismRT reads them when its delegate is made, a GPU device starts,
// or it first denoises. With no PrismRT pack the variables do nothing.
PrismRtEnvironment applyPrismRtEnvironment();

}  // namespace usdcc::usd
