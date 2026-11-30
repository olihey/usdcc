#pragma once

#include "usdcc/core/export.h"

#include <string>
#include <vector>

namespace usdcc::usd {

// Settings > Materials > MDL (docs/MATERIAL_EDITOR.md §3.5): the folders MDL modules are
// found in, beside MDL_USER_PATH and MDL_SYSTEM_PATH.
inline constexpr const char* kMdlSearchPathsKey = "Materials/mdlSearchPaths";

// Defines the setting and starts using it: MdlCatalog searches its folders and the
// environment's, and their modules are parsed on another thread and given to Sdr when
// done, so the palette fills in a moment after start. Again whenever the setting changes.
// After the plugin scan: Sdr is created by the first use, and finds only the parsers of
// plugins registered by then.
USDCC_USD_UI_API void defineMdlSettings();

// The folders MdlCatalog searches, in order: the setting's, then the environment's.
USDCC_USD_UI_API std::vector<std::string> mdlSearchFolders();

}  // namespace usdcc::usd
