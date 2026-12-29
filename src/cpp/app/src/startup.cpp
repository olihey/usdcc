#include "usdcc/app/startup.h"

#include "usdcc/assets/studio_config.h"
#include "usdcc/core/file_log_sink.h"
#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/core/version.h"
#include "usdcc/scripting/pack_store.h"
#include "usdcc/scripting/plugin_manager.h"
#include "usdcc/scripting/validation_rule_files.h"
#include "usdcc/scripting/python_settings.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/mesh_import_actions.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/renderer_hints.h"
#include "usdcc/usd/schema_libraries.h"
#include "usdcc/usd/shader_node_catalog.h"
#include "usdcc/usd/thumbnail_service.h"
#include "usdcc/usd/prismrt_runtime.h"
#include "usdcc/usd/usd_environment.h"
#include "usdcc/usd/viewport_schema.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QSurfaceFormat>

#include <algorithm>

namespace usdcc::app {

void configureLogLevels(const char* source) {
    usdcc::core::setThreadName("main");
    if (const QString spec = qEnvironmentVariable("USDCC_LOG"); !spec.isEmpty()) {
        if (!usdcc::core::LogHub::instance().configureLevels(spec.toStdString())) {
            USDCC_LOG_WARNING(source, "Ignored parts of USDCC_LOG=\"{}\" that aren't valid", spec.toStdString());
        }
    }
}

void setDefaultSurfaceFormat() {
    // Must be set before the application object is made (QSurfaceFormat docs).
    // HgiGL_ScopedStateHolder (Hydra/Storm's save-and-restore-caller's-GL-state
    // wrapper, used so Storm can share a GL context with a foreign renderer like
    // Qt's) queries/pushes legacy state that doesn't exist in a Core profile
    // context: "GL error: invalid enum" from HgiGLPostPendingGLErrors when a Core
    // profile was asked for. A compatibility profile is what it expects.
    QSurfaceFormat format;
#ifdef Q_OS_MACOS
    // macOS has no compatibility profile: 4.1 Core is all there is beyond OpenGL 2.1.
    // Nor does it need one: Storm renders with Metal there (HgiMetal), and Hydra only
    // composites its result into our framebuffer through OpenGL (HgiInteropMetal),
    // which a Core profile does (docs/MACOS.md).
    format.setVersion(4, 1);
    format.setProfile(QSurfaceFormat::CoreProfile);
#else
    format.setVersion(4, 5);
    format.setProfile(QSurfaceFormat::CompatibilityProfile);
    // Without it Qt asks for a forward-compatible context (no deprecated functions),
    // which Mesa answers with a Core profile despite the profile above
    // (docs/LINUX_WSL.md). NVIDIA's Windows driver ignores the flag.
    format.setOption(QSurfaceFormat::DeprecatedFunctions);
#endif
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    // USDCC_GL_DEBUG=1 asks for a debug context: the viewport then logs each GL
    // error the driver reports, at the call that caused it, with a stack.
    if (qEnvironmentVariableIntValue("USDCC_GL_DEBUG") != 0) {
        format.setOption(QSurfaceFormat::DebugContext);
    }
    QSurfaceFormat::setDefaultFormat(format);
}

namespace {

// USDCC_TEST_PROFILE, or empty when it isn't set or can't be part of a folder's name.
QString testProfile() {
    const QString profile = qEnvironmentVariable("USDCC_TEST_PROFILE");
    return profile.contains('/') || profile.contains('\\') ? QString() : profile;
}

}  // namespace

QString profileName(const QString& applicationName) {
    const QString profile = testProfile();
    return profile.isEmpty() ? applicationName : applicationName + "-test-" + profile;
}

bool applyTestProfile(QCoreApplication& app, const QString& applicationName) {
    // Integration tests need isolation before settings, plugins, Python and layouts
    // load. APPDATA alone does not redirect Qt's Windows known folders.
    if (testProfile().isEmpty()) return false;
    QStandardPaths::setTestModeEnabled(true);
    app.setApplicationName(profileName(applicationName));
    return true;
}

ScopedLogSink::ScopedLogSink(std::shared_ptr<usdcc::core::LogSink> sink) : m_sink(std::move(sink)) {
    if (m_sink) usdcc::core::LogHub::instance().addSink(m_sink);
}

ScopedLogSink::~ScopedLogSink() {
    if (m_sink) usdcc::core::LogHub::instance().removeSink(m_sink.get());
}

std::unique_ptr<ScopedLogSink> openLogFile(const char* source, const char* program, QString* path) {
    // Needs the application object for its folder (ui/settings.h).
    const QString logDir = usdcc::ui::userDataFolder() + "/logs";
    auto fileLog = std::make_unique<ScopedLogSink>(usdcc::core::FileLogSink::openInDirectory(usdcc::core::toPath(logDir)));
    if (path) path->clear();
    if (*fileLog) {
        // First, so every log file says which build wrote it.
        USDCC_LOG_INFO(source, "{} {}{} starting", program,
                       usdcc::core::version(), usdcc::core::isReleaseBuild() ? "" : " (development build)");
        const auto& file = static_cast<usdcc::core::FileLogSink&>(*fileLog->get()).path();
        const QString text = usdcc::core::toQString(file);
        if (path) *path = text;
        USDCC_LOG_INFO(source, "Logging to {}", text.toStdString());
    } else {
        USDCC_LOG_WARNING(source, "Could not create a log file in {}", logDir.toStdString());
    }
    return fileLog;
}

bool loadStudio(const char* source, const QStringList& commandLine, bool testProfile, QString* problem) {
    namespace assets = usdcc::assets;
    assets::StudioOptions options = assets::StudioOptions::fromEnvironment();
    if (testProfile) options.machineFolders.clear();
    for (const QString& value : commandLine) options.commandLine.push_back(value.toStdString());
    options.workingFolder = usdcc::core::toPath(QDir::currentPath());
    // Only a config that says "keepCopy" is ever written there (§6).
    options.copiesFolder = usdcc::core::toPath(usdcc::ui::userDataFolder() + "/studio-configs");
    assets::Studio studio = assets::Studio::merge(assets::loadStudioConfigs(options));

    for (const assets::StudioInfo& config : studio.configs) {
        if (!config.used()) {
            USDCC_LOG_WARNING(source, "Studio config {} ({}) isn't used: {}", config.location, config.origin, config.problem);
        } else if (config.fromCopy) {
            const QString when = QDateTime::fromSecsSinceEpoch(qint64(config.checked)).toString(Qt::ISODate);
            USDCC_LOG_WARNING(source, "Studio config {} from {} ({}) can't be reached: its copy of {} is used",
                              config.shownName(), config.location, config.origin, when.toStdString());
        } else {
            USDCC_LOG_INFO(source, "Studio config {} from {} ({})", config.shownName(), config.location, config.origin);
        }
    }
    for (const std::string& warning : studio.warnings) USDCC_LOG_WARNING(source, "Studio configs: {}", warning);

    // Their variables first of all (§8): before the settings, USD's plugins, the renderers and
    // Python read theirs.
    const auto variables = assets::studioEnvironment(
        studio, [](const std::string& name) { return qEnvironmentVariable(name.c_str()).toStdString(); });
    for (const auto& [name, value] : variables) {
        qputenv(name.c_str(), QString::fromStdString(value).toLocal8Bit());
        USDCC_LOG_DEBUG(source, "Studio configs set {}={}", name, value);
    }

    std::map<std::string, usdcc::core::ManagedSetting> locked;
    std::map<std::string, usdcc::core::ManagedSetting> defaults;
    for (const auto& [key, setting] : studio.locked) locked[key] = {setting.value, setting.config};
    for (const auto& [key, setting] : studio.defaults) defaults[key] = {setting.value, setting.config};
    usdcc::core::Settings::instance().setManaged(std::move(locked), std::move(defaults));

    QStringList missing;
    for (const std::string& line : studio.missingRequired()) missing << QString::fromStdString(line);
    assets::setStudio(std::move(studio));
    if (missing.isEmpty()) return true;
    if (problem) {
        *problem = QCoreApplication::translate("usdcc::app",
                                               "A studio config that is required can't be used, so usdcc "
                                               "doesn't start:\n\n%1")
                       .arg(missing.join(QLatin1Char('\n')));
    }
    return false;
}

void logStudioSettingProblems(const char* source, bool unknownKeys) {
    for (const std::string& line : usdcc::core::Settings::instance().managedProblems(unknownKeys)) {
        USDCC_LOG_WARNING(source, "Studio configs: {}", line);
    }
}

namespace {
// Beside the program where usdcc is deployed (tools/deploy.py), else the source's.
std::filesystem::path viewportSchemaFolder() {
    const std::filesystem::path deployed = usdcc::core::toPath(usdcc::ui::installFolder()) / "resources/schemas/usdccViewport";
    std::error_code ignored;
    if (std::filesystem::is_regular_file(deployed / "plugInfo.json", ignored)) return deployed;
    return usdcc::core::toPath(QStringLiteral(USDCC_SCHEMAS_DIR "/usdccViewport"));
}
}  // namespace

void installSettings() {
    // Preferences (docs/done/SETTINGS.md) load from usdcc.ini from here on; every setting
    // defined later starts from its saved value.
    usdcc::ui::installAppSettings();
    // Settings > USD: environment variables OpenUSD reads once, so set before anything
    // uses its plugin registry or asset resolver (docs/done/USD_RUNTIME.md §3).
    usdcc::usd::defineUsdEnvironmentSettings();
    usdcc::usd::applyUsdEnvironmentSettings();
    // After the thread limit, as it reads a plugInfo.json on TBB's threads.
    usdcc::usd::registerViewportSchema(viewportSchemaFolder());
    // The OCIO config, and OCIO for Hydra's color correction, before anything renders
    // (docs/done/COLOR_MANAGEMENT.md).
    usdcc::usd::defineColorManagementSettings();
    usdcc::usd::applyColorManagementSettings();
    // Read by the plugin manager and Python.
    usdcc::scripting::definePythonSettings();
    usdcc::scripting::definePluginSettings();
    usdcc::scripting::defineValidationSettings();
}

std::vector<std::filesystem::path> pluginFolders(const QStringList& values) {
    std::vector<std::filesystem::path> folders;
    for (const QString& folder : values) {
        // Absolute, so the plugins' paths (their libraries, USD folders, Python modules)
        // don't depend on the working directory later on.
        folders.push_back(usdcc::core::toPath(QFileInfo(folder).absoluteFilePath()));
    }
    return folders;
}

usdcc::scripting::PluginManager::Options pluginOptions(const QStringList& pluginPaths, bool enabled,
                                                       usdcc::scripting::PackStore& packs) {
    usdcc::scripting::PluginManager::Options options =
        usdcc::scripting::PluginManager::defaultOptions(pluginFolders(pluginPaths), enabled);
    if (!options.packsFolder.empty()) {
        // The store's folder, which isn't this profile's in usdcc_node.
        std::replace(options.folders.begin(), options.folders.end(), options.packsFolder, packs.folder());
        options.packsFolder = packs.folder();
    }
    std::string arnoldPack;
    bool arnoldPackOff = false;
    std::string rendermanPack;
    bool rendermanPackOff = false;
    if (enabled && !options.packsFolder.empty()) {
        for (const usdcc::scripting::InstalledPack& pack : packs.prepare()) {
            if (pack.removed) {
                options.packsRemoved.insert(pack.record.name);
            } else if (!pack.problem.empty()) {
                options.packsRefused[pack.record.name] = pack.problem;
            } else if (pack.record.name == "arnold") {
                const std::u8string folder = pack.folder.generic_u8string();
                arnoldPack.assign(folder.begin(), folder.end());
                // Its row in View > Side Panels > Plugins, asked here as the manager that
                // will show it doesn't exist yet.
                arnoldPackOff = usdcc::scripting::PluginManager::turnedOff(options, pack.folder);
            } else if (pack.record.name == "prman") {
                // The same for RenderMan's, in plugin/prman.
                const std::u8string folder = pack.folder.generic_u8string();
                rendermanPack.assign(folder.begin(), folder.end());
                rendermanPackOff = usdcc::scripting::PluginManager::turnedOff(options, pack.folder);
            }
        }
    }
    // Other packs keep their plugins in plugin/usd, which the plugin manager registers with
    // OpenUSD when it scans. The Arnold pack keeps them in plugin/arnold, which it doesn't:
    // the first use of OpenUSD's shader registry would start Arnold's core through them, and
    // a user without an Arnold would get errors. So they are registered here instead, and
    // only when Settings > Renderers names an Arnold folder (docs/in-progress/USD_PLUGINS.md §3)
    // and the pack isn't turned off in the Plugins panel, which the scan would have seen to
    // for plugin/usd.
    //
    // Called even when no Arnold pack is installed (arnoldPack is ""): if Settings names an
    // Arnold folder and there are no Arnold plugins anywhere, this is where the warning
    // saying so is logged.
    usdcc::usd::enableArnoldPack(arnoldPack, arnoldPackOff);
    // RenderMan's pack keeps its plugins in plugin/prman for the same reason: RenderMan's
    // shader parser needs libprman when OpenUSD's shader registry loads it.
    usdcc::usd::enableRenderManPack(rendermanPack, rendermanPackOff);
    return options;
}

void configurePluginUsd(const usdcc::scripting::PluginManager& plugins) {
    // The codeless schema libraries the Schemas panel can edit (docs/done/SCHEMAS.md §5.1): in
    // every plugin's usd folders, enabled or not; a new one in the user's plugins folder.
    std::vector<std::string> usdFolders;
    for (const usdcc::scripting::PluginInfo& plugin : plugins.plugins()) {
        for (const std::string& folder : plugin.manifest.usdFolders) {
            const std::u8string text = (plugin.manifest.folder / usdcc::core::utf8Path(folder)).lexically_normal().u8string();
            usdFolders.emplace_back(text.begin(), text.end());
        }
    }
    const std::u8string user = usdcc::scripting::PluginManager::userFolder().u8string();
    usdcc::usd::SchemaLibraries::instance().configure(std::move(usdFolders), std::string(user.begin(), user.end()),
                                                      usdcc::scripting::kPluginApiVersion);
    // How the plugins' render delegates lay out their settings (docs/done/RENDERER_HINTS.md §3),
    // before anything lists a delegate's. A file outside its plugin's folder isn't read.
    for (const usdcc::scripting::PluginInfo& plugin : plugins.plugins()) {
        for (const std::string& hints : plugin.manifest.rendererHints) {
            const std::filesystem::path relative = usdcc::core::utf8Path(hints).lexically_normal();
            if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
                USDCC_LOG_WARNING("usdcc.plugins", "{}: its renderer hints \"{}\" aren't in its folder", plugin.manifest.id, hints);
                continue;
            }
            const std::u8string file = (plugin.manifest.folder / relative).u8string();
            usdcc::usd::addRendererHintsFile(std::string(file.begin(), file.end()));
        }
    }
    // Settings > Assets (docs/in-progress/REMOTE_ASSETS.md §10): which servers a webdav:// path
    // means, before a stage can open one. After the scan, which registers the protocols.
    usdcc::usd::defineAssetSettings();
    usdcc::usd::defineThumbnailSettings();
    // Settings > Import (docs/done/MESH_IMPORT.md §9).
    usdcc::usd::mesh_import::defineImportSettings();
    // The Material Editor's Cycles and MoonRay nodes, which their packs carry beside their
    // delegates (docs/done/CYCLES_NODES.md §4.1, docs/done/MOONRAY.md §5): with them the profiles,
    // whose terminals a Material offers (outputs:cycles:surface, outputs:moonray:surface). After
    // the scan, which registers a downloaded pack's plugins.
    usdcc::usd::enableCycles();
    usdcc::usd::enableMoonray();
    // PrismRT's variables (prismrt_runtime.h): one of them names a folder of the registered
    // hdPrism plugin's.
    usdcc::usd::applyPrismRtEnvironment();
}

void registerRenderers() {
    usdcc::render::defineFinalRenderSettings();
    usdcc::render::registerHydraFinalRenderers();
}

usdcc::peers::Peers::Options peersOptions(bool network) {
    usdcc::ui::PeersController::defineSettings();
    usdcc::peers::Peers::Options options;
    options.profile = usdcc::ui::peersProfile();
    options.identity = &usdcc::ui::peersIdentity;
    options.roomsFolder = usdcc::ui::peersRoomsFolder();
    if (network) options.network = usdcc::peers::createMdnsDiscovery();
    return options;
}

}  // namespace usdcc::app
