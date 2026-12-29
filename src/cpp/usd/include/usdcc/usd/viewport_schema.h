#pragma once

// The prim type that holds how a viewport is set up (docs/in-progress/VIEWPORT_IN_STAGE.md §3.4):
// a codeless schema that usdcc ships, in resources/schemas/usdccViewport. The renderers of a setup
// are RenderSettings prims inside its prim, and a final render has to leave those alone (§7).
// Everything here works without the schema too, as the type's name stays in the file.

#include <pxr/usd/usd/prim.h>

#include <filesystem>

namespace usdcc::usd {

inline constexpr const char* kViewportPrimType = "UsdccViewport";

// Registers the schema from `folder`, the one with its plugInfo.json. Before anything makes a
// stage: OpenUSD reads its schemas once. False, with a line in the log, if it isn't there.
bool registerViewportSchema(const std::filesystem::path& folder);

// Whether `prim` holds a viewport's setup.
bool isViewportSetup(const PXR_NS::UsdPrim& prim);

// Whether `prim` is directly inside a viewport's setup, where a RenderSettings prim is that
// viewport's and not one for final renders.
bool isInViewportSetup(const PXR_NS::UsdPrim& prim);

}  // namespace usdcc::usd
