#include "usdcc/usd/prman_runtime.h"

#include "usdcc/core/utf8_path.h"
#include "usdcc/usd/arnold_runtime.h"
#include "usdcc/usd/shader_node_catalog.h"
#include "usdcc/usd/usd_environment.h"

#include <pxr/base/arch/defines.h>
#include <pxr/base/arch/env.h>
#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>

#if !defined(ARCH_OS_WINDOWS)
#include <dlfcn.h>
#endif

#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace usdcc::usd {

namespace {

std::string readText(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return {};
    std::stringstream text;
    text << stream.rdbuf();
    return text.str();
}

// The number at the start of `text`, after any spaces; 0 if there is none.
int leadingNumber(std::string_view text) {
    std::size_t at = 0;
    while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at;
    int value = 0;
    bool digits = false;
    for (; at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])); ++at) {
        value = value * 10 + (text[at] - '0');
        digits = true;
    }
    return digits ? value : 0;
}

// The "version" the pack's usd-plugins/prman.json gives (tools/build_usd_plugin.py).
std::string packVersionText(const std::filesystem::path& manifest) {
    const std::string text = readText(manifest);
    if (text.empty()) return {};  // no manifest: JsParseString() would call that a coding error
    const PXR_NS::JsValue json = PXR_NS::JsParseString(text);
    if (!json.IsObject()) return {};
    const PXR_NS::JsObject& object = json.GetJsObject();
    const auto found = object.find("version");
    return found != object.end() && found->second.IsString() ? found->second.GetString() : std::string();
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

#if defined(ARCH_OS_WINDOWS)
// `variable` with `folders` after what it has, those it has already left out.
// Windows only: there the plugins' DLLs are found on PATH (enableRenderMan()).
void appendFolders(const char* variable, const std::vector<std::filesystem::path>& folders) {
    std::string setting;
    for (std::filesystem::path folder : folders) {
        folder.make_preferred();
        if (!setting.empty()) setting += ';';
        const std::u8string text = folder.u8string();
        setting.append(text.begin(), text.end());
    }
    const std::string before = PXR_NS::ArchGetEnv(variable);
    const std::string value = mergeSearchPaths(before, setting);
    if (value != before) setUsdEnvironmentVariable(variable, value, before.empty() ? "Settings" : "environment and Settings");
}
#endif

}  // namespace

int renderManVersionFromHeader(std::string_view header) {
    constexpr std::string_view kMacro = "_PRMANAPI_VERSION_MAJOR_";
    for (std::size_t at = header.find(kMacro); at != std::string_view::npos; at = header.find(kMacro, at + 1)) {
        // The #define, not a use of it.
        const std::size_t line = header.rfind('\n', at);
        const std::string_view before = header.substr(line == std::string_view::npos ? 0 : line + 1,
                                                      at - (line == std::string_view::npos ? 0 : line + 1));
        if (before.find("#define") == std::string_view::npos) continue;
        if (const int version = leadingNumber(header.substr(at + kMacro.size()))) return version;
    }
    return 0;
}

int renderManVersionFromPack(std::string_view packVersion) {
    constexpr std::string_view kName = "RenderMan ";
    const std::size_t at = packVersion.rfind(kName);
    return at == std::string_view::npos ? 0 : leadingNumber(packVersion.substr(at + kName.size()));
}

RenderManStatus enableRenderMan(const std::string& rendermanFolder, const std::string& usdRoot) {
    RenderManStatus status;
    if (rendermanFolder.empty()) return status;
    const std::filesystem::path root = usdcc::core::utf8Path(usdRoot.empty() ? usdRootFolder() : usdRoot);
    const std::filesystem::path plugins = root / "plugin" / "prman";
    if (!std::filesystem::is_regular_file(plugins / "plugInfo.json")) {
        status.noPlugins = true;
        status.message = "Settings > Renderers names a RenderMan folder, but this usdcc has no RenderMan plugins (no " +
                         utf8(plugins / "plugInfo.json") +
                         "). Install the RenderMan pack in View > Side Panels > Plugins > Packs, or build them with "
                         "tools/build_usd_plugin.py prman (docs/RENDERMAN.md)";
        return status;
    }
    status.pluginFolder = utf8(plugins);
    status.packVersion = renderManVersionFromPack(packVersionText(root / "usd-plugins" / "prman.json"));
    if (!status.packVersion) {
        status.message = "The RenderMan plugins in " + status.pluginFolder + " don't say which RenderMan they were built for (no " +
                         utf8(root / "usd-plugins" / "prman.json") + "); RenderMan stays off";
        return status;
    }

    const std::filesystem::path folder = usdcc::core::utf8Path(rendermanFolder);
#if defined(ARCH_OS_WINDOWS)
    const char* const libraryName = "lib/libprman.dll";
#elif defined(ARCH_OS_DARWIN)
    const char* const libraryName = "lib/libprman.dylib";
#else
    const char* const libraryName = "lib/libprman.so";
#endif
    const std::filesystem::path header = folder / "include" / "prmanapi.h";
    if (!std::filesystem::is_regular_file(folder / usdcc::core::utf8Path(libraryName)) ||
        !std::filesystem::is_regular_file(header)) {
        status.message = "The RenderMan folder in Settings > Renderers, " + rendermanFolder + ", has no " + libraryName +
                         " or include/prmanapi.h: name a RenderMan Pro Server install. RenderMan stays off";
        return status;
    }
    status.version = renderManVersionFromHeader(readText(header));
    if (status.version != status.packVersion) {
        status.message = "The RenderMan in " + rendermanFolder + " is " +
                         (status.version ? std::to_string(status.version) : std::string("of an unknown version")) +
                         ", but usdcc's RenderMan plugins were built for RenderMan " + std::to_string(status.packVersion) +
                         ". RenderMan stays off";
        status.version = 0;
        return status;
    }

#if !defined(ARCH_OS_WINDOWS)
    // libprman by its full path, and global, before the plugins are registered: hdPrman
    // takes RenderMan's symbols from a libprman that is loaded already, and the shader
    // parser (rmanOslParser) and RtxHioImage ask for it and for libpxrcore by name
    // (@rpath/libprman.dylib), which is the install name of the ones loaded here.
    // hdPrmanLoader loads it the same way, but only when a delegate is made, and the
    // Material Editor asks for RenderMan's nodes before that. Its own libraries come
    // from its folder through its own rpath. It stays loaded.
    const std::filesystem::path library = folder / usdcc::core::utf8Path(libraryName);
    if (!dlopen(utf8(library).c_str(), RTLD_NOW | RTLD_GLOBAL)) {
        const char* error = dlerror();
        status.message = "RenderMan's library, " + utf8(library) + ", didn't load (" + (error ? error : "unknown error") +
                         "). RenderMan stays off";
        status.version = 0;
        return status;
    }
#endif

    // hdPrman finds RenderMan by RMANTREE when its delegate is created. The folder
    // the user named wins over one the environment had.
    std::filesystem::path tree = folder;
    tree.make_preferred();
    const std::string hadTree = PXR_NS::ArchGetEnv("RMANTREE");
    setUsdEnvironmentVariable("RMANTREE", utf8(folder), hadTree.empty() ? "Settings" : "Settings, over the environment's");
#if defined(ARCH_OS_WINDOWS)
    // The plugins import libprman.dll (in lib/, which imports what is in bin/), and the
    // XPU loaders hdPrmanLoader.dll, beside them: Windows finds a DLL a plugin imports on
    // PATH, not in a folder named any other way. After what PATH has, so RenderMan's
    // DLLs (OpenSSL, TBB of its own) don't stand in for others'.
    appendFolders("PATH", {folder / "bin", folder / "lib", plugins / "plugin" / "usd"});
#endif

    // Registered, not put on PXR_PLUGINPATH_NAME: OpenUSD reads that when its
    // libraries load, before main().
    const PXR_NS::PlugPluginPtrVector registered = PXR_NS::PlugRegistry::GetInstance().RegisterPlugins(status.pluginFolder);
    if (registered.empty()) {
        status.message = "OpenUSD registered no plugins from " + status.pluginFolder + ". RenderMan stays off";
        status.version = 0;
        return status;
    }
    // How the Material Editor's palette lists its shaders (docs/done/MATERIAL_EDITOR.md §3.3).
    ShaderNodeCatalog::instance().setProfile(renderManRendererProfile());
    status.enabled = true;
    status.message = "RenderMan " + std::to_string(status.version) + " from " + rendermanFolder + ", with " +
                     std::to_string(registered.size()) + " plugins from " + status.pluginFolder +
                     " (Settings > Renderers)" +
                     (!hadTree.empty() && hadTree != utf8(folder) && hadTree != utf8(tree) ? "; RMANTREE was " + hadTree : "");
    return status;
}

}  // namespace usdcc::usd
