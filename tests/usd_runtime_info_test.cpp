// Help > USD Runtime and Settings > USD (docs/done/USD_RUNTIME.md): what's collected
// about the OpenUSD the app runs with, TF_DEBUG's flags, and how the settings
// become environment variables.
#include "test_harness.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/usd/arnold_runtime.h"
#include "usdcc/usd/prismrt_runtime.h"
#include "usdcc/usd/prman_runtime.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/usd_environment.h"
#include "usdcc/usd/usd_runtime_info.h"

#include <pxr/base/arch/env.h>
#include <pxr/base/arch/fileSystem.h>
#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/work/threadLimits.h>
#include <pxr/pxr.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace usdcc::usd;

namespace {
const UsdRuntimeInfo::Row* row(const UsdRuntimeInfo& info, const std::string& section, const std::string& name) {
    for (const auto& s : info.overview) {
        if (s.title != section) continue;
        for (const auto& r : s.rows) {
            if (r.name == name) return &r;
        }
    }
    return nullptr;
}

// What was logged, to count the records that say something.
struct Collect : usdcc::core::LogSink {
    std::mutex mutex;
    std::vector<std::string> messages;
    std::vector<usdcc::core::LogLevel> levels;
    void onRecord(const usdcc::core::LogRecord& record) override {
        std::lock_guard lock(mutex);
        messages.push_back(record.message);
        levels.push_back(record.level);
    }
    int count(const std::string& text) {
        std::lock_guard lock(mutex);
        int n = 0;
        for (const std::string& message : messages) {
            if (message.find(text) != std::string::npos) ++n;
        }
        return n;
    }
    // Those logged at `level` only.
    int count(const std::string& text, usdcc::core::LogLevel level) {
        std::lock_guard lock(mutex);
        int n = 0;
        for (size_t i = 0; i < messages.size(); ++i) {
            if (levels[i] == level && messages[i].find(text) != std::string::npos) ++n;
        }
        return n;
    }
};
}  // namespace

USDCC_TEST(usd_runtime_info) {
    const UsdRuntimeInfo info = collectUsdRuntimeInfo();
    const std::string version =
        std::to_string(PXR_MAJOR_VERSION) + "." + std::to_string(PXR_MINOR_VERSION) + "." + std::to_string(PXR_PATCH_VERSION);
    const auto* versionRow = row(info, "OpenUSD", "Version");
    CHECK(versionRow && versionRow->value == version, "the OpenUSD version: %s", versionRow ? versionRow->value.c_str() : "none");
    CHECK(row(info, "Asset resolution", "Primary resolver") && row(info, "Threads", "Worker threads") &&
              row(info, "Shading", "Shader nodes"),
          "the resolver, the threads and the shader registry");

    const auto usd = std::find_if(info.plugins.begin(), info.plugins.end(), [](const auto& p) { return p.name == "usd"; });
    CHECK(usd != info.plugins.end() && usd->type == "library" && !usd->path.empty(), "the usd plugin, a library");
    CHECK(std::is_sorted(info.plugins.begin(), info.plugins.end(), [](const auto& a, const auto& b) { return a.name < b.name; }),
          "plugins by name");

    const auto usda = std::find_if(info.fileFormats.begin(), info.fileFormats.end(),
                                   [](const auto& f) { return f.formatId == "usda"; });
    CHECK(usda != info.fileFormats.end() && usda->extensions == std::vector<std::string>{"usda"} && usda->reading &&
              usda->writing && usda->target == "usd" && !usda->plugin.empty(),
          "usda, from the usd plugin's metadata: %s", usda == info.fileFormats.end() ? "none" : (usda->formatId + " [" + (usda->extensions.empty() ? std::string() : usda->extensions[0]) + "] " + usda->target + " " + std::to_string(usda->reading) + std::to_string(usda->writing) + " " + usda->plugin).c_str());
    CHECK(std::any_of(info.renderers.begin(), info.renderers.end(),
                      [](const auto& r) { return r.id == "HdStormRendererPlugin" && r.displayName == "GL"; }),
          "Storm among the render delegates");

    for (const auto& variable : info.environment) {
        CHECK(isUsdEnvironmentVariable(variable.name), "only USD variables: %s", variable.name.c_str());
    }
    CHECK(isUsdEnvironmentVariable("PXR_PLUGINPATH_NAME") && isUsdEnvironmentVariable("HDST_ENABLE_X") &&
              isUsdEnvironmentVariable("USDCC_LOG") && isUsdEnvironmentVariable("TF_DEBUG"),
          "PXR_, HD, USD and TF_ variables are USD's");
    CHECK(!isUsdEnvironmentVariable("PATH") && !isUsdEnvironmentVariable("HOMEPATH") && !isUsdEnvironmentVariable(""),
          "PATH and HOMEPATH aren't");

    const std::string text = usdRuntimeInfoText(info);
    CHECK(text.find("OpenUSD\n  Version: " + version + "\n") == 0, "the text starts with the version: %s",
          text.substr(0, 40).c_str());
    CHECK(text.find("\nPlugins (") != std::string::npos && text.find("\nFile formats (") != std::string::npos &&
              text.find("\nRender delegates (") != std::string::npos && text.find("\nEnvironment (") != std::string::npos,
          "and has every section");
}

USDCC_TEST(usd_debug_flags) {
    const std::vector<UsdDebugFlag> flags = usdDebugFlags();
    const auto flag = std::find_if(flags.begin(), flags.end(), [](const auto& f) { return f.name == "AR_RESOLVER_INIT"; });
    CHECK(flag != flags.end() && !flag->description.empty(), "TfDebug's flags, with their descriptions");
    if (flag == flags.end()) return;
    const bool was = flag->enabled;
    CHECK(setUsdDebugFlag(flag->name, !was), "a flag turns on or off");
    const auto changed = usdDebugFlags();
    CHECK(std::find_if(changed.begin(), changed.end(), [&](const auto& f) { return f.name == flag->name; })->enabled == !was,
          "at once");
    setUsdDebugFlag(flag->name, was);
    CHECK(!setUsdDebugFlag("NOT_A_FLAG_USDCC", true), "an unknown flag isn't set");
    CHECK(!setUsdDebugFlag("AR_*", true), "nor a pattern");
}

USDCC_TEST(usd_environment_settings) {
    const std::string sep = ARCH_PATH_LIST_SEP;
    CHECK(mergeSearchPaths("", "") == "", "nothing from nothing");
    // No drive letters: the environment's list is split on the platform's
    // separator, which is ':' outside Windows.
    CHECK(mergeSearchPaths("", "/a;/b") == "/a" + sep + "/b", "the setting's folders");
    const std::string environment = "/x" + sep + "/y";
    CHECK(mergeSearchPaths(environment, "/a;/x") == environment + sep + "/a",
          "after the environment's, without the ones already there: %s",
          mergeSearchPaths(environment, "/a;/x").c_str());

    usdcc::core::Settings settings;
    defineUsdEnvironmentSettings(settings);
    std::vector<std::string> pages = settings.categories();
    std::sort(pages.begin(), pages.end());
    CHECK((pages == std::vector<std::string>{"Renderers", "USD"}), "on the USD page, and the Arnold folder on Renderers");
    CHECK(settings.definition(kUsdArnoldFolderKey) && settings.definition(kUsdArnoldFolderKey)->group == "Arnold",
          "in the Arnold group, where Arnold's own settings go");
    // All but the switch for the renderers' settings in groups, which regroups them at once.
    for (const auto* definition : settings.definitions()) {
        CHECK(definition->appliesAtNextStart == (definition->key != usdcc::usd::kRendererSettingsGroupedKey), "%s applies at the next start",
              definition->key.c_str());
    }

    // The MaterialX one, put back afterwards: nothing else here reads it.
    const char* variable = "PXR_MTLX_PLUGIN_SEARCH_PATHS";
    const bool had = PXR_NS::ArchHasEnv(variable);
    const std::string before = PXR_NS::ArchGetEnv(variable);
    PXR_NS::ArchRemoveEnv(variable);
    settings.setValue(kUsdMaterialXFoldersKey, std::string("C:/nodes"));
    applyUsdEnvironmentSettings(settings);
    CHECK(PXR_NS::ArchGetEnv(variable) == "C:/nodes", "a folder setting sets its variable: %s",
          PXR_NS::ArchGetEnv(variable).c_str());
    CHECK(usdEnvironmentSource(variable) == "Settings", "from Settings");
    CHECK(usdEnvironmentSource("PXR_PLUGINPATH_NAME").empty(), "an empty setting leaves its variable alone");
    const auto info = collectUsdRuntimeInfo();
    const auto shown = std::find_if(info.environment.begin(), info.environment.end(), [&](const auto& v) { return v.name == variable; });
    CHECK(shown != info.environment.end() && shown->value == "C:/nodes" && shown->source == "Settings",
          "the runtime info shows it, and where it's from");
#if defined(_WIN32)
    _putenv_s(variable, had ? before.c_str() : "");  // "" removes it
#else
    if (had) {
        setenv(variable, before.c_str(), 1);
    } else {
        unsetenv(variable);
    }
#endif

    // The Cycles device: Metal for "GPU", Cycles' own CPU default otherwise.
    CHECK(cyclesDeviceVariable("GPU") == "METAL" && cyclesDeviceVariable("CPU").empty(), "Cycles device values");
#if defined(__APPLE__)
    {
        const auto* device = settings.definition(kUsdCyclesDeviceKey);
        CHECK(device && device->group == "Cycles" && std::get<std::string>(device->defaultValue) == "CPU",
              "the Cycles device, CPU by default, with Cycles' own settings");
        const char* cycles = "CYCLES_DEVICE";
        const bool hadDevice = PXR_NS::ArchHasEnv(cycles);
        const std::string deviceBefore = PXR_NS::ArchGetEnv(cycles);
        unsetenv(cycles);
        settings.setValue(kUsdCyclesDeviceKey, std::string("GPU"));
        applyUsdEnvironmentSettings(settings);
        CHECK(PXR_NS::ArchGetEnv(cycles) == "METAL" && usdEnvironmentSource(cycles) == "Settings",
              "GPU sets CYCLES_DEVICE=METAL: %s", PXR_NS::ArchGetEnv(cycles).c_str());
        setenv(cycles, "CPU", 1);
        applyUsdEnvironmentSettings(settings);
        CHECK(PXR_NS::ArchGetEnv(cycles) == "CPU" && usdEnvironmentSource(cycles).empty(),
              "the environment's CYCLES_DEVICE wins");
        unsetenv(cycles);
        settings.setValue(kUsdCyclesDeviceKey, std::string("CPU"));
        applyUsdEnvironmentSettings(settings);
        CHECK(!PXR_NS::ArchHasEnv(cycles), "CPU leaves it unset, Cycles' default");
        if (hadDevice) setenv(cycles, deviceBefore.c_str(), 1);
    }
#else
    CHECK(!settings.definition(kUsdCyclesDeviceKey), "no Cycles device setting where the pack has no GPU device");
#endif

    if (PXR_NS::ArchHasEnv("PXR_WORK_THREAD_LIMIT")) return;
    const unsigned threads = PXR_NS::WorkGetConcurrencyLimit();
    settings.setValue(kUsdMaterialXFoldersKey, std::string());
    settings.setValue(kUsdThreadLimitKey, 2);
    applyUsdEnvironmentSettings(settings);
    // Whether TBB takes it depends on whether it has started its threads, which
    // the tests above have done; the app applies it before. So only that it's asked for.
    CHECK(usdEnvironmentSource("PXR_WORK_THREAD_LIMIT") == "Settings" && usdEnvironmentSource(variable).empty(),
          "the thread limit, from Settings");
    PXR_NS::WorkSetConcurrencyLimit(threads);
}

// Settings > USD's plugin folders reach OpenUSD's plugin registry, not only the
// variable: OpenUSD reads PXR_PLUGINPATH_NAME when its libraries load, which in
// this program, as in the app, is long before the setting is applied.
USDCC_TEST(usd_plugin_folders_setting) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "usdcc_plugin_folder_setting_test";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "plugInfo.json")
        << R"({"Plugins": [{"Type": "resource", "Name": "usdccPluginFolderSettingTest", "Root": ".", "ResourcePath": ".", "Info": {}}]})";
    CHECK(!PXR_NS::PlugRegistry::GetInstance().GetPluginWithName("usdccPluginFolderSettingTest"), "not there before");

    const char* variable = "PXR_PLUGINPATH_NAME";
    const bool had = PXR_NS::ArchHasEnv(variable);
    const std::string before = PXR_NS::ArchGetEnv(variable);
    usdcc::core::Settings settings;
    defineUsdEnvironmentSettings(settings);
    settings.setValue(kUsdPluginFoldersKey, folder.generic_string());
    applyUsdEnvironmentSettings(settings);
    CHECK(PXR_NS::ArchGetEnv(variable).find(folder.generic_string()) != std::string::npos, "the variable has it");
    CHECK(PXR_NS::PlugRegistry::GetInstance().GetPluginWithName("usdccPluginFolderSettingTest"),
          "and OpenUSD's plugin registry has its plugin");
    applyUsdEnvironmentSettings(settings);  // again: nothing registered twice, no error

#if defined(_WIN32)
    _putenv_s(variable, had ? before.c_str() : "");
#else
    if (had) {
        setenv(variable, before.c_str(), 1);
    } else {
        unsetenv(variable);
    }
#endif
    std::filesystem::remove_all(folder);
}

// Settings > Renderers > Arnold's folder (docs/in-progress/USD_PLUGINS.md §3), without an Arnold:
// the version rule, where the pack is looked for, and what stops it early.
USDCC_TEST(arnold_runtime) {
    CHECK(arnoldVersionFits("7.5.4.0", "7.5.4.0"), "the Arnold it was built for");
    CHECK(arnoldVersionFits("7.5.4.1", "7.5.4.0") && arnoldVersionFits("7.5.10.0", "7.5.4.0"),
          "a later 7.5, compared as numbers");
    CHECK(!arnoldVersionFits("7.5.2.0", "7.5.4.0"), "not an earlier one: its core lacks what the plugins call");
    CHECK(!arnoldVersionFits("7.6.0.0", "7.5.4.0") && !arnoldVersionFits("8.0.0.0", "7.5.4.0"), "not another 7.x");
    CHECK(!arnoldVersionFits("", "7.5.4.0") && !arnoldVersionFits("7.5.4.0", ""), "not an unknown version");

    const std::filesystem::path root = usdcc::core::utf8Path(usdRootFolder());
    CHECK(std::filesystem::is_regular_file(root / "plugin" / "usd" / "plugInfo.json"),
          "OpenUSD's root, with its plugin/usd: %s", root.generic_string().c_str());

    const std::string before = PXR_NS::ArchGetEnv("PXR_PLUGINPATH_NAME");
    const ArnoldStatus off = enableArnold("");
    CHECK(!off.enabled && off.message.empty(), "no folder, nothing done and nothing said");

    const std::filesystem::path fake = std::filesystem::temp_directory_path() / "usdcc_arnold_runtime_test";
    std::filesystem::remove_all(fake);
    std::filesystem::create_directories(fake / "arnold");
    const std::string fakeRoot = (fake / "usd").generic_string();
    const ArnoldStatus noPack = enableArnold((fake / "arnold").generic_string(), fakeRoot);
#if defined(_WIN32)
    const char* const coreName = "bin/ai.dll";
#elif defined(__APPLE__)
    const char* const coreName = "bin/libai.dylib";
#else
    const char* const coreName = "bin/libai.so";
#endif
    CHECK(!noPack.enabled && noPack.noPlugins && noPack.message.find("no Arnold plugins") != std::string::npos,
          "no pack: %s", noPack.message.c_str());
    CHECK(noPack.message.find("View > Side Panels > Plugins > Packs") != std::string::npos, "and where to get one: %s", noPack.message.c_str());
    std::filesystem::create_directories(fake / "usd" / "plugin" / "arnold");
    std::filesystem::create_directories(fake / "usd" / "usd-plugins");
    std::ofstream(fake / "usd" / "plugin" / "arnold" / "plugInfo.json") << R"({"Includes": ["*/resources/"]})";
    std::ofstream(fake / "usd" / "usd-plugins" / "arnold.json") << R"({"pack": "arnold", "version": "7.5.4.0"})";
    const ArnoldStatus noCore = enableArnold((fake / "arnold").generic_string(), fakeRoot);
    CHECK(!noCore.enabled && !noCore.noPlugins && noCore.packVersion == "7.5.4.0" &&
              noCore.message.find(coreName) != std::string::npos,
          "the pack's version read, and no Arnold core: %s", noCore.message.c_str());

    // A pack usdcc downloaded is laid out the same, in its own folder
    // (docs/in-progress/USD_PLUGINS.md §10): it gets its turn only when the settings named an
    // Arnold folder and OpenUSD's own root had no plugins for it.
    const auto sink = std::make_shared<Collect>();
    Collect& captured = *sink;
    usdcc::core::LogHub::instance().addSink(sink, false);
    usdcc::core::Settings packSettings;
    defineUsdEnvironmentSettings(packSettings);
    applyUsdEnvironmentSettings(packSettings);
    CHECK(!enableArnoldPack(""), "no Arnold folder and no pack: nothing to do");
    CHECK(captured.count("Arnold") == 0, "and nothing to say");
    applyUsdEnvironmentSettings(packSettings);
    CHECK(!enableArnoldPack(fakeRoot), "no Arnold folder: the pack isn't tried");
    CHECK(captured.count("The Arnold pack is installed, and Arnold is off") == 1, "but the log says what it waits for");
    applyUsdEnvironmentSettings(packSettings);
    CHECK(!enableArnoldPack(fakeRoot, true), "no Arnold folder, and the pack turned off in the Plugins panel");
    CHECK(captured.count("The Arnold pack is installed, and Arnold is off") == 1 && captured.count("turned off") == 0,
          "nothing to say: no folder waits for it");
    packSettings.setValue(kUsdArnoldFolderKey, (fake / "arnold").generic_string());
    applyUsdEnvironmentSettings(packSettings);
    if (std::filesystem::is_regular_file(root / "plugin" / "arnold" / "plugInfo.json")) {
        // This OpenUSD has an Arnold pack of its own (a local build): that one is used.
        CHECK(!enableArnoldPack(fakeRoot), "the pack beside OpenUSD comes first");
    } else {
        CHECK(captured.count("no Arnold plugins") == 0, "nothing said yet: a downloaded pack may have them");
        CHECK(!enableArnoldPack(fakeRoot), "the pack is tried, and Arnold stays off without a core");
        CHECK(captured.count(coreName) == 1, "which is what the log says, for the pack's folder");
        CHECK(!enableArnoldPack(fakeRoot), "once: a second call does nothing");
        CHECK(captured.count(coreName) == 1, "and says nothing");
        applyUsdEnvironmentSettings(packSettings);
        CHECK(!enableArnoldPack(""), "no pack either");
        CHECK(captured.count("no Arnold plugins") == 1, "then the folder is said to have no plugins to go with");
        // The pack's row in View > Side Panels > Plugins unticked: as any plugin that is off.
        applyUsdEnvironmentSettings(packSettings);
        CHECK(!enableArnoldPack(fakeRoot, true), "a pack that is turned off isn't tried");
        CHECK(captured.count(coreName) == 1, "nothing looked for the Arnold core in it");
        CHECK(captured.count("no Arnold plugins") == 1, "the folder isn't said to have no plugins: it has, turned off");
        CHECK(captured.count("The Arnold pack is turned off in View > Side Panels > Plugins", usdcc::core::LogLevel::Info) == 1,
              "the log says why Arnold is off, as information");
        CHECK(!enableArnoldPack(fakeRoot, true), "once: a second call does nothing");
        CHECK(captured.count("turned off") == 1, "and says nothing");
    }
    usdcc::core::LogHub::instance().removeSink(sink.get());
    CHECK(PXR_NS::ArchGetEnv("PXR_PLUGINPATH_NAME") == before, "the plugin path left alone when Arnold stays off");
    std::filesystem::remove_all(fake);
}

// Settings > Renderers > RenderMan's folder (docs/RENDERMAN.md), without a RenderMan:
// the versions read, where the pack is looked for, and what stops it early. Nothing
// here turns RenderMan on, so RMANTREE and PATH stay as they were.
USDCC_TEST(prman_runtime) {
    CHECK(renderManVersionFromHeader("/* API */\n#define _PRMANAPI_VERSION_  28\n#define _PRMANAPI_VERSION_MAJOR_  28\n"
                                     "#define _PRMANAPI_VERSION_MINOR_  0\n") == 28,
          "the major version from prmanapi.h");
    CHECK(renderManVersionFromHeader("#if _PRMANAPI_VERSION_MAJOR_ >= 27\n#define _PRMANAPI_VERSION_MAJOR_ 29\n") == 29,
          "from its #define, not a use of it");
    CHECK(renderManVersionFromHeader("int x;\n") == 0, "none: 0");
    CHECK(renderManVersionFromPack("OpenUSD 26.11 for RenderMan 28") == 28, "the pack's, from its version");
    CHECK(renderManVersionFromPack("7.5.4.2") == 0, "none: 0");

    const std::string tree = PXR_NS::ArchGetEnv("RMANTREE");
    const RenderManStatus off = enableRenderMan("");
    CHECK(!off.enabled && off.message.empty(), "no folder, nothing done and nothing said");

    const std::filesystem::path fake = std::filesystem::temp_directory_path() / "usdcc_prman_runtime_test";
    std::filesystem::remove_all(fake);
    std::filesystem::create_directories(fake / "renderman" / "include");
    std::filesystem::create_directories(fake / "renderman" / "lib");
    const std::string fakeRoot = (fake / "usd").generic_string();
    const std::string folder = (fake / "renderman").generic_string();
    const RenderManStatus noPack = enableRenderMan(folder, fakeRoot);
    CHECK(!noPack.enabled && noPack.noPlugins && noPack.message.find("no RenderMan plugins") != std::string::npos,
          "no pack: %s", noPack.message.c_str());

    std::filesystem::create_directories(fake / "usd" / "plugin" / "prman");
    std::filesystem::create_directories(fake / "usd" / "usd-plugins");
    std::ofstream(fake / "usd" / "plugin" / "prman" / "plugInfo.json") << R"({"Includes": ["plugin/usd/*/resources/"]})";
    const RenderManStatus noVersion = enableRenderMan(folder, fakeRoot);
    CHECK(!noVersion.enabled && !noVersion.noPlugins && noVersion.message.find("don't say which RenderMan") != std::string::npos,
          "a pack that doesn't say its RenderMan: %s", noVersion.message.c_str());

    std::ofstream(fake / "usd" / "usd-plugins" / "prman.json") << R"({"pack": "prman", "version": "OpenUSD 26.11 for RenderMan 28"})";
#if defined(_WIN32)
    const char* const library = "lib/libprman.dll";
#elif defined(__APPLE__)
    const char* const library = "lib/libprman.dylib";
#else
    const char* const library = "lib/libprman.so";
#endif
    const RenderManStatus noLibrary = enableRenderMan(folder, fakeRoot);
    CHECK(!noLibrary.enabled && noLibrary.packVersion == 28 && noLibrary.message.find(library) != std::string::npos,
          "the pack's version read, and no RenderMan in the folder: %s", noLibrary.message.c_str());

    std::ofstream(fake / "renderman" / library) << "not a library";
    std::ofstream(fake / "renderman" / "include" / "prmanapi.h") << "#define _PRMANAPI_VERSION_MAJOR_  27\n";
    const RenderManStatus older = enableRenderMan(folder, fakeRoot);
    CHECK(!older.enabled && older.message.find("is 27") != std::string::npos &&
              older.message.find("built for RenderMan 28") != std::string::npos,
          "another RenderMan: %s", older.message.c_str());
    CHECK(PXR_NS::ArchGetEnv("RMANTREE") == tree, "RMANTREE untouched while RenderMan stays off");

#if !defined(_WIN32)
    // Off Windows libprman is loaded before the plugins are registered, which take its
    // symbols from the loaded one: a file that isn't a library leaves RenderMan off.
    std::ofstream(fake / "renderman" / "include" / "prmanapi.h") << "#define _PRMANAPI_VERSION_MAJOR_  28\n";
    const RenderManStatus notALibrary = enableRenderMan(folder, fakeRoot);
    CHECK(!notALibrary.enabled && notALibrary.version == 0 && notALibrary.message.find("didn't load") != std::string::npos,
          "a libprman that doesn't load: %s", notALibrary.message.c_str());
    CHECK(PXR_NS::ArchGetEnv("RMANTREE") == tree, "RMANTREE untouched when libprman doesn't load");
#endif

    usdcc::core::Settings settings;
    defineUsdEnvironmentSettings(settings);
    CHECK(settings.definition(kUsdRenderManFolderKey) && settings.definition(kUsdRenderManFolderKey)->group == "RenderMan" &&
              settings.definition(kUsdRenderManFolderKey)->category == "Renderers",
          "Settings > Renderers > RenderMan");
    std::filesystem::remove_all(fake);
}

USDCC_TEST(prismrt_runtime) {
    const std::filesystem::path fake = std::filesystem::temp_directory_path() / "usdcc_prismrt_runtime_test";
    std::filesystem::remove_all(fake);
    // MaterialX's libraries without the MDL modules, as an OpenUSD built without the MDL
    // generator has them, and with them.
    std::filesystem::create_directories(fake / "plain" / "stdlib");
    std::ofstream(fake / "plain" / "stdlib" / "stdlib_defs.mtlx") << "<materialx/>";
    std::filesystem::create_directories(fake / "with-mdl" / "stdlib");
    std::filesystem::create_directories(fake / "with-mdl" / "mdl");
    std::ofstream(fake / "with-mdl" / "stdlib" / "stdlib_defs.mtlx") << "<materialx/>";
    const std::string missing = (fake / "missing").generic_string();
    const std::string plain = (fake / "plain").generic_string();
    const std::string withMdl = (fake / "with-mdl").generic_string();

    CHECK(prismRtMaterialXLibraries({}).empty(), "no folder, none found");
    CHECK(prismRtMaterialXLibraries({missing, plain}).empty(), "not a folder without the MDL modules");
    CHECK(prismRtMaterialXLibraries({missing, plain, withMdl}) == withMdl, "the first folder PrismRT can use");

    // The denoiser's networks: all four in the resources' vk_oidn folder, or nothing.
    const std::filesystem::path resources = fake / "resources";
    std::filesystem::create_directories(resources / "vk_oidn");
    CHECK(prismRtDenoiserWeights("").empty(), "no plugin, no folder");
    for (const char* model : {"rt_alb", "rt_alb_large", "rt_nrm"}) {
        std::ofstream(resources / "vk_oidn" / (std::string(model) + ".vkoidnw")) << "weights";
    }
    CHECK(prismRtDenoiserWeights(resources.generic_string()).empty(), "not with a network missing");
    std::ofstream(resources / "vk_oidn" / "rt_nrm_large.vkoidnw") << "weights";
    CHECK(prismRtDenoiserWeights(resources.generic_string()) == (resources / "vk_oidn").generic_string(),
          "the folder with all four: %s", prismRtDenoiserWeights(resources.generic_string()).c_str());

    // The MDL SDK's library in the lib folder beside the resources, outside Windows.
    CHECK(prismRtMdlLibrary("").empty(), "no plugin, no library");
    CHECK(prismRtMdlLibrary(resources.generic_string()).empty(), "no library in the plugin's lib folder");
    std::filesystem::create_directories(fake / "lib");
#if defined(_WIN32)
    std::ofstream(fake / "lib" / "libmdl_sdk.dll") << "library";
    CHECK(prismRtMdlLibrary(resources.generic_string()).empty(), "none on Windows, where bin is on PATH");
#else
    const std::filesystem::path mdl = fake / "lib" / "libmdl_sdk.so";
    std::ofstream(mdl) << "library";
    CHECK(prismRtMdlLibrary(resources.generic_string()) == mdl.generic_string(), "the library beside the resources: %s",
          prismRtMdlLibrary(resources.generic_string()).c_str());
#endif

    // DXC: in the bin folder beside the resources, or nothing.
#if defined(_WIN32)
    const char* program = "dxc.exe";
#else
    const char* program = "dxc";
#endif
    CHECK(prismRtDxc("").empty(), "no plugin, no DXC");
    CHECK(prismRtDxc(resources.generic_string()).empty(), "no DXC beside the resources");
    std::filesystem::create_directories(fake / "bin");
    std::ofstream(fake / "bin" / program) << "dxc";
    CHECK(prismRtDxc(resources.generic_string()) == (fake / "bin" / program).generic_string(), "the plugin's DXC: %s",
          prismRtDxc(resources.generic_string()).c_str());

    // The environment's own values win, whatever they are.
    const std::string before = PXR_NS::ArchGetEnv(kPrismRtMaterialXVariable);
    const std::string weightsBefore = PXR_NS::ArchGetEnv(kPrismRtWeightsVariable);
    const std::string mdlBefore = PXR_NS::ArchGetEnv(kPrismRtMdlVariable);
    const std::string dxcBefore = PXR_NS::ArchGetEnv(kPrismRtDxcVariable);
    setUsdEnvironmentVariable(kPrismRtMaterialXVariable, plain, "test");
    setUsdEnvironmentVariable(kPrismRtWeightsVariable, missing, "test");
    setUsdEnvironmentVariable(kPrismRtMdlVariable, missing, "test");
    setUsdEnvironmentVariable(kPrismRtDxcVariable, missing, "test");
    const PrismRtEnvironment set = applyPrismRtEnvironment();
    CHECK(set.materialX.empty() && set.weights.empty() && set.mdl.empty() && set.dxc.empty(), "nothing set over the environment's values");
    CHECK(PXR_NS::ArchGetEnv(kPrismRtMaterialXVariable) == plain && PXR_NS::ArchGetEnv(kPrismRtWeightsVariable) == missing &&
              PXR_NS::ArchGetEnv(kPrismRtMdlVariable) == missing && PXR_NS::ArchGetEnv(kPrismRtDxcVariable) == missing,
          "which stay");
    setUsdEnvironmentVariable(kPrismRtMaterialXVariable, before, "test");
    setUsdEnvironmentVariable(kPrismRtWeightsVariable, weightsBefore, "test");
    setUsdEnvironmentVariable(kPrismRtMdlVariable, mdlBefore, "test");
    setUsdEnvironmentVariable(kPrismRtDxcVariable, dxcBefore, "test");
    std::filesystem::remove_all(fake);
}
