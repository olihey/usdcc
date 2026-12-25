#pragma once

// The files Autodesk's Hydra Viewport Toolbox (HVT) reads at run time: its shaders and gizmo
// files (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6 "How it is built"). HVT looks for them
// beside the running program unless told otherwise, and its tasks keep the paths they first get, so
// the folder is set before the first HVT task is made.

#include "usdcc/core/export.h"

#include <QString>

namespace usdcc::usd {

// What usdcc ships of HVT: resources/hvt next to bin/ when deployed (tools/deploy.py), else the
// submodule's include/hvt/resources. Empty when neither is there.
USDCC_USD_UI_API QString hvtResourceFolder();

// Points HVT at hvtResourceFolder(). False, and HVT left as it was, when there is none.
USDCC_USD_UI_API bool useHvtResources();

}  // namespace usdcc::usd
