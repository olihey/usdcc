#pragma once

#include "usdcc/core/export.h"

#include <string>
#include <vector>

namespace usdcc::usd {

// Settings > Materials > MDL (docs/done/MATERIAL_EDITOR.md §3.5): the folders MDL modules are
// found in, beside MDL_USER_PATH and MDL_SYSTEM_PATH.
inline constexpr const char* kMdlSearchPathsKey = "Materials/mdlSearchPaths";

// Defines the setting and starts using it: MdlCatalog searches its folders and the
// environment's, and their modules are parsed on another thread and given to Sdr when
// done, so the palette fills in a moment after start. Again whenever the setting changes.
// After the plugin scan: Sdr is created by the first use, and finds only the parsers of
// plugins registered by then.
USDCC_USD_UI_API void defineMdlSettings();

// The folders MdlCatalog searches, in order: the setting's, the environment's, then those
// added by plugins (addMdlSearchFolders()).
USDCC_USD_UI_API std::vector<std::string> mdlSearchFolders();

// Folders a plugin knows modules are in, under `source`, searched after the others: the RTX
// plugin's runtime's own MDL library (docs/done/MATERIAL_EDITOR.md §3.5, milestone B). Replaces
// what `source` added before; empty takes them away. Those that aren't folders are left out.
// Used at once if defineMdlSettings() ran, else when it does. Main thread.
USDCC_USD_UI_API void addMdlSearchFolders(const std::string& source, const std::vector<std::string>& folders);

}  // namespace usdcc::usd
