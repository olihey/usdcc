#pragma once

// RenderMan in usdcc (docs/RENDERMAN.md): off unless Settings > Renderers >
// RenderMan names a RenderMan folder. The pack (deps/usd-plugins/prman.json) has
// hdPrman and the rest of OpenUSD's third_party/renderman, and nothing of RenderMan
// itself, which each user installs from Pixar. It is in plugin/prman, beside
// OpenUSD's plugin/usd but not on its plugin path: RenderMan's shader parser needs
// libprman when OpenUSD's shader registry first loads it, and a user without a
// RenderMan would get errors.
//
// With a folder set, enableRenderMan() checks that it is a RenderMan of the major
// version the pack was built for, sets RMANTREE (hdPrman finds RenderMan by it),
// makes libprman findable for the plugins, and registers the pack's plugins with
// OpenUSD. On Windows the plugins import DLLs, found on PATH: RenderMan's bin and
// lib, and the pack's plugin/usd, where the XPU loaders find hdPrmanLoader.dll, go
// after what PATH has. On macOS and Linux libprman is loaded, globally: the plugins
// take its symbols from the one already loaded.
// applyUsdEnvironmentSettings() calls it at start-up, before anything makes a
// stage or asks for a renderer. Qt-free.

#include <string>
#include <string_view>

namespace usdcc::usd {

// What enableRenderMan() found and did.
struct RenderManStatus {
    bool enabled = false;
    int version = 0;           // RenderMan's major version, from its include/prmanapi.h; 0 if unknown
    int packVersion = 0;       // the RenderMan the pack was built for
    std::string pluginFolder;  // the pack's, whose plugins it registers
    bool noPlugins = false;    // there is no pack under the root that was looked in
    std::string message;       // what was done, or why not: a line for the log
};

// RenderMan's major version from the text of its include/prmanapi.h
// (_PRMANAPI_VERSION_MAJOR_), 0 if it says none.
int renderManVersionFromHeader(std::string_view header);

// The RenderMan major version a pack's "version" names ("OpenUSD 26.11 for
// RenderMan 28"), 0 if it names none.
int renderManVersionFromPack(std::string_view packVersion);

// Turns RenderMan on from `rendermanFolder`, a RenderMan Pro Server install (the
// folder with include/prmanapi.h and lib/libprman), with the pack under `usdRoot`
// (default: usdRootFolder(), arnold_runtime.h). An empty folder does nothing.
// Logs nothing: the caller logs `message`.
RenderManStatus enableRenderMan(const std::string& rendermanFolder, const std::string& usdRoot = {});

}  // namespace usdcc::usd
