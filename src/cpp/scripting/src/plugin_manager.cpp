// pybind11 (and with it Python.h) first: Python.h must precede the standard
// headers.
#if USDCC_HAS_PYTHON
#include <pybind11/embed.h>
#include <pybind11/stl.h>
#endif

#include "usdcc/core/qt_text.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/scripting/plugin_manager.h"

#include "usdcc/assets/studio_config.h"

#include "usdcc/core/build_features.h"
#include "usdcc/core/log.h"
#include "usdcc/plugin/plugin.h"
#include "usdcc/core/settings.h"
#include "usdcc/scripting/app_module.h"
#include "usdcc/scripting/pack_store.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/python_settings.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/settings.h"

#include <pxr/base/js/value.h>
#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QLibrary>
#include <QStringList>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <functional>
#include <utility>
#include <tuple>
#include <optional>
#include <map>
#include <set>
#include <sstream>
#include <string_view>

namespace usdcc::scripting {

namespace {
constexpr const char* kManifestName = "usdcc-plugin.json";
// What makes a folder among the downloaded packs a finished one (pack_store.h).
constexpr const char* kPackRecordName = "pack.json";
constexpr auto kDisabledKey = "Plugins/disabled";
constexpr auto kCrashedKey = "Plugins/crashed";
constexpr const char* kLeftOutReason = "Left out of this build.";

// A plugin of a feature this build was configured without (docs/in-progress/BUILD_OPTIONS.md).
bool leftOutOfBuild(const std::string& id) {
    const usdcc::core::BuildFeature* feature = usdcc::core::featureOfPlugin(id);
    return feature && !feature->included;
}

// A list from plugInfo.json: an array of strings, or one string.
std::vector<std::string> jsStrings(const PXR_NS::JsObject& object, const std::string& key) {
    std::vector<std::string> strings;
    const auto found = object.find(key);
    if (found == object.end()) return strings;
    if (found->second.IsString()) {
        strings.push_back(found->second.GetString());
    } else if (found->second.IsArray()) {
        for (const PXR_NS::JsValue& value : found->second.GetJsArray()) {
            if (value.IsString()) strings.push_back(value.GetString());
        }
    }
    return strings;
}

std::string jsString(const PXR_NS::JsObject& object, const std::string& key) {
    const auto found = object.find(key);
    return found != object.end() && found->second.IsString() ? found->second.GetString() : std::string();
}

// "name: a, b, c", or just the name with nothing to list.
std::string listed(const std::string& name, const std::vector<std::string>& items, const std::string& before = {},
                   const std::string& after = {}) {
    if (items.empty()) return name;
    std::string text = name + ": ";
    for (std::size_t i = 0; i < items.size(); ++i) text += (i ? ", " : "") + before + items[i] + after;
    return text;
}

bool endsWith(const std::string& text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// What one USD plugin adds, read from its Info: each type it declares, by what
// it derives from, and its metadata fields.
std::vector<PluginContribution> describeUsdPlugin(const PXR_NS::PlugPluginPtr& plug) {
    std::vector<PluginContribution> parts;
    const PXR_NS::JsObject info = plug->GetMetadata();
    if (const auto types = info.find("Types"); types != info.end() && types->second.IsObject()) {
        for (const auto& [typeName, value] : types->second.GetJsObject()) {
            const PXR_NS::JsObject type = value.IsObject() ? value.GetJsObject() : PXR_NS::JsObject();
            const std::vector<std::string> bases = jsStrings(type, "bases");
            const auto anyBase = [&bases](const std::function<bool(const std::string&)>& test) {
                return std::any_of(bases.begin(), bases.end(), test);
            };
            const auto hasBase = [&anyBase](std::string_view name) {
                return anyBase([name](const std::string& base) { return base == name; });
            };
            if (const std::string schemaKind = jsString(type, "schemaKind"); !schemaKind.empty()) {
                // The name it's used by in USD files: its alias, as for UsdGeomSphere's "Sphere".
                std::string name = typeName;
                if (const auto alias = type.find("alias"); alias != type.end() && alias->second.IsObject()) {
                    const std::string aliasName = jsString(alias->second.GetJsObject(), "UsdSchemaBase");
                    if (!aliasName.empty()) name = aliasName;
                }
                parts.push_back({schemaKind.find("API") != std::string::npos ? "API schema" : "Prim type", name});
            } else if (hasBase("ArResolver")) {
                parts.push_back({"Asset resolver", listed(typeName, jsStrings(type, "uriSchemes"), "", "://")});
            } else if (hasBase("ArPackageResolver")) {
                parts.push_back({"Package resolver", listed(typeName, jsStrings(type, "extensions"), ".")});
            } else if (anyBase([](const std::string& base) { return endsWith(base, "FileFormat"); })) {
                const std::string id = jsString(type, "formatId");
                parts.push_back({"File format", listed(id.empty() ? typeName : id, jsStrings(type, "extensions"), ".")});
            } else if (hasBase("HdRendererPlugin")) {
                const std::string shown = jsString(type, "displayName");
                parts.push_back({"Render delegate", shown.empty() ? typeName : shown});
            } else if (anyBase([](const std::string& base) { return base.rfind("UsdImaging", 0) == 0 && endsWith(base, "Adapter"); })) {
                std::string forType = jsString(type, "primTypeName");
                if (forType.empty()) forType = jsString(type, "apiSchemaName");
                parts.push_back({"Imaging adapter", forType.empty() ? typeName : typeName + " for " + forType});
            } else if (hasBase("HioImage")) {
                parts.push_back({"Image format", listed(typeName, jsStrings(type, "imageTypes"), ".")});
            } else if (hasBase("HdSceneIndexPlugin")) {
                parts.push_back({"Scene index plugin", typeName});
            } else if (anyBase([](const std::string& base) {
                           return endsWith(base, "ParserPlugin") || endsWith(base, "DiscoveryPlugin");
                       })) {
                parts.push_back({"Shader plugin", typeName});
            } else {
                parts.push_back({"USD type", bases.empty() ? typeName : typeName + " (" + bases.front() + ")"});
            }
        }
    }
    if (const auto fields = info.find("SdfMetadata"); fields != info.end() && fields->second.IsObject()) {
        for (const auto& field : fields->second.GetJsObject()) parts.push_back({"Metadata field", field.first});
    }
    // Shaders, textures, a generatedSchema.usda: something, though no type says what.
    if (parts.empty()) parts.push_back({"USD plugin", plug->GetName()});
    return parts;
}

// For comparing paths: absolute, normalized, '/' between parts and at the end,
// and in lower case on Windows.
std::string comparablePath(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::path full = std::filesystem::weakly_canonical(std::filesystem::absolute(path, error), error);
    if (full.empty()) full = path.lexically_normal();
    const std::u8string text = full.generic_u8string();
    std::string result(text.begin(), text.end());
#ifdef _WIN32
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
    if (result.empty() || result.back() != '/') result += '/';
    return result;
}

std::string toUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

using usdcc::core::toPath;

using usdcc::core::toQString;

QStringList settingList(const char* key) { return usdcc::ui::appSettings().value(key).toStringList(); }

void setSettingList(const char* key, const QStringList& list) {
    QSettings settings = usdcc::ui::appSettings();
    if (list.isEmpty()) {
        settings.remove(key);
    } else {
        settings.setValue(key, list);
    }
}

std::vector<std::filesystem::path> environmentFolders(const char* name) {
    std::vector<std::filesystem::path> folders;
    const QString value = qEnvironmentVariable(name);
    for (const QString& folder : value.split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        folders.push_back(toPath(folder));
    }
    return folders;
}

std::vector<std::string> stringList(const QJsonValue& value) {
    std::vector<std::string> list;
    for (const QJsonValue& item : value.toArray()) list.push_back(item.toString().toStdString());
    return list;
}

// Why a manifest's package index (python.indexes) can't be used, or empty. Only a
// plain https URL: no other scheme (a file: or http: one could point anywhere, or be
// read in the clear), and no user name or password in it.
std::string packageIndexProblem(const std::string& index) {
    const QUrl url(QString::fromStdString(index), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host().isEmpty()) {
        return "Its manifest's package index \"" + index + "\" isn't an https URL.";
    }
    if (!url.userInfo().isEmpty()) return "Its manifest's package index \"" + index + "\" has a user name or password in it.";
    if (url.hasQuery() || url.hasFragment()) return "Its manifest's package index \"" + index + "\" has a query or fragment.";
    return {};
}

// The reason it can't be used, or empty.
std::string parseManifest(const std::filesystem::path& file, PluginManifest& manifest) {
    QFile input(toQString(file));
    if (!input.open(QIODevice::ReadOnly)) return "Its manifest can't be read.";
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(input.readAll(), &error);
    if (!document.isObject()) return "Its manifest isn't valid JSON: " + error.errorString().toStdString() + ".";
    const QJsonObject json = document.object();

    const QString id = json.value("id").toString();
    if (id.isEmpty()) return "Its manifest has no \"id\".";
    if (!QRegularExpression(QStringLiteral("^[A-Za-z0-9._-]+$")).match(id).hasMatch()) {
        return "Its id \"" + id.toStdString() + "\" has characters other than letters, digits, '.', '_' and '-'.";
    }
    manifest.id = id.toStdString();
    manifest.name = json.value("name").toString().toStdString();
    manifest.version = json.value("version").toString().toStdString();
    manifest.description = json.value("description").toString().toStdString();
    manifest.api = json.value("api").toInt();
    const QJsonObject python = json.value("python").toObject();
    manifest.pythonModule = python.value("module").toString().toStdString();
    manifest.pythonRequires = stringList(python.value("requires"));
    manifest.pythonIndexes = stringList(python.value("indexes"));
    manifest.usdFolders = stringList(json.value("usd"));
    manifest.usdDeferredFolders = stringList(json.value("usd_deferred"));
    manifest.rendererHints = stringList(json.value("renderer_hints"));
    manifest.dependsOn = stringList(json.value("requires"));
    const QJsonObject native = json.value("native").toObject();
    manifest.nativeLibrary = native.value("library").toString().toStdString();
    const QJsonObject builtFor = native.value("built_for").toObject();
    for (auto it = builtFor.begin(); it != builtFor.end(); ++it) {
        manifest.builtFor[it.key().toStdString()] = it.value().toString().toStdString();
    }

    if (manifest.name.empty()) return "Its manifest has no \"name\".";
    if (manifest.version.empty()) return "Its manifest has no \"version\".";
    if (manifest.api != kPluginApiVersion) {
        return "It was made for plugin API " + std::to_string(manifest.api) + ", and this app has API " +
               std::to_string(kPluginApiVersion) + ".";
    }
    if (python.contains("requires") && manifest.pythonModule.empty()) {
        return "Its manifest has \"python\" \"requires\" with no \"module\".";
    }
    if (python.contains("indexes") && manifest.pythonRequires.empty()) {
        return "Its manifest has \"python\" \"indexes\" with no \"requires\".";
    }
    for (const std::string& index : manifest.pythonIndexes) {
        if (const std::string problem = packageIndexProblem(index); !problem.empty()) return problem;
    }
    if (json.contains("native")) {
        if (manifest.nativeLibrary.empty()) return "Its manifest's \"native\" names no \"library\".";
        const auto app = pluginBuildInfo();
        if (manifest.builtFor.empty()) return "Its manifest doesn't say what its C++ part was built for.";
        // First the platform, which says the most.
        for (const char* key : {"platform", "compiler", "qt", "usd", "usdcc"}) {
            const auto built = manifest.builtFor.find(key);
            const std::string plugin = built == manifest.builtFor.end() ? "an unknown one" : built->second;
            const std::string ours = app.at(key);
            if (plugin != ours) {
                return std::string("Its C++ part was built for ") + key + " " + plugin + ", and this app has " + ours + ".";
            }
        }
    }
    return {};
}

std::filesystem::path nativeLibraryPath(const PluginManifest& manifest) {
#if defined(_WIN32)
    const char* extension = ".dll";
#elif defined(__APPLE__)
    const char* extension = ".so";
#else
    const char* extension = ".so";
#endif
    return manifest.folder / "bin" / USDCC_BUILT_FOR_PLATFORM / usdcc::core::utf8Path(manifest.nativeLibrary + extension);
}

// A library and what it exports. Its own DLLs are found next to it. Never unloaded.
struct LoadedLibrary {
    std::function<void*(const char*)> symbol;
    std::string error;
};

LoadedLibrary loadLibrary(const std::filesystem::path& given) {
    LoadedLibrary loaded;
    // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR needs a full path: a relative one (from
    // `--plugin-path build/plugins`) fails with "The parameter is incorrect".
    std::error_code absoluteError;
    const std::filesystem::path absolute = std::filesystem::absolute(given, absoluteError);
    const std::filesystem::path& path = absoluteError ? given : absolute;
#if defined(_WIN32)
    // No system error box for a library that isn't one, or for one that can't load: the error
    // comes back here instead (a box would wait for a click, as on Windows on Arm's CI runner).
    DWORD previousMode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previousMode);
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const DWORD code = module ? ERROR_SUCCESS : GetLastError();
    SetThreadErrorMode(previousMode, nullptr);
    if (!module) {
        wchar_t* text = nullptr;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                       reinterpret_cast<wchar_t*>(&text), 0, nullptr);
        loaded.error = text ? QString::fromWCharArray(text).trimmed().toStdString() : "error " + std::to_string(code);
        if (text) LocalFree(text);
        // Windows doesn't say which: it's the library or something it links.
        if (code == ERROR_MOD_NOT_FOUND) {
            loaded.error += " A DLL it links is missing, perhaps built against other libraries than this app's (a debug Qt, say).";
        }
        return loaded;
    }
    loaded.symbol = [module](const char* name) { return reinterpret_cast<void*>(GetProcAddress(module, name)); };
#else
    auto library = std::make_shared<QLibrary>(toQString(path));
    library->setLoadHints(QLibrary::PreventUnloadHint);
    if (!library->load()) {
        loaded.error = library->errorString().toStdString();
        return loaded;
    }
    loaded.symbol = [library](const char* name) { return reinterpret_cast<void*>(library->resolve(name)); };
#endif
    return loaded;
}
}  // namespace

std::vector<std::string> pluginTypes(const PluginManifest& manifest) {
    std::vector<std::string> types;
    if (!manifest.nativeLibrary.empty()) types.emplace_back("C++");
    if (!manifest.pythonModule.empty()) types.emplace_back("Python");
    if (!manifest.usdFolders.empty() || !manifest.usdDeferredFolders.empty()) types.emplace_back("USD");
    return types;
}

std::map<std::string, std::string> pluginBuildInfo() {
    return {{"platform", USDCC_BUILT_FOR_PLATFORM},
            {"compiler", USDCC_BUILT_FOR_COMPILER},
            {"qt", USDCC_BUILT_FOR_QT},
            {"usd", USDCC_BUILT_FOR_USD},
            {"usdcc", USDCC_BUILT_FOR_USDCC}};
}

struct PluginManager::NativePlugin {
    usdcc::plugin::Host host;
    usdcc::plugin::DeactivateFunction deactivate = nullptr;
};

std::filesystem::path PluginManager::userFolder() {
    return toPath(usdcc::ui::userDataFolder() + "/plugins");
}

std::filesystem::path PluginManager::shippedFolder() {
    // A deployed usdcc has bin/usdcc.exe next to plugins/ (in a macOS bundle, Contents/Resources).
    return toPath(usdcc::ui::installFolder()) / "plugins";
}

std::vector<std::filesystem::path> PluginManager::addedFolders() {
    std::vector<std::filesystem::path> folders;
    if (!usdcc::core::Settings::instance().contains(kPluginFoldersKey)) return folders;
    const QString value = QString::fromStdString(usdcc::core::Settings::instance().get<std::string>(kPluginFoldersKey));
    for (const QString& folder : value.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        if (!folder.trimmed().isEmpty()) folders.push_back(toPath(folder.trimmed()));
    }
    return folders;
}

namespace {
// The folders always looked in, as the setting lists them: the studio configs' (looked in
// before the user's, docs/done/STUDIO_CONFIG.md §7), the user's, and after the added ones the
// shipped.
std::vector<usdcc::core::SettingDefinition::FixedFolder> pluginFixedFolders() {
    std::vector<usdcc::core::SettingDefinition::FixedFolder> folders;
    for (const usdcc::assets::StudioFolder& folder : usdcc::assets::studio().pluginFolders) {
        folders.push_back({.label = folder.config + "'s plugins", .folder = toUtf8(folder.folder)});
    }
    folders.push_back({.label = "Your plugins", .folder = toUtf8(PluginManager::userFolder())});
    folders.push_back({.label = "Shipped with usdcc", .folder = toUtf8(PluginManager::shippedFolder()), .after = true});
    return folders;
}
}  // namespace

void definePluginSettings() {
    usdcc::core::Settings::instance().define(
        {.key = kPluginFoldersKey,
         .category = "Plugins",
         .group = "Folders",
         .label = "Plugin folders",
         .description = "Folders of plugins, looked in from the top: the first holding a plugin's id wins. "
                        "Your plugins and the ones shipped with usdcc are always looked in.",
         .type = usdcc::core::SettingType::FolderList,
         .defaultValue = std::string(),
         .fixedFolders = pluginFixedFolders(),
         .appliesAtNextStart = true});
}

PluginManager::Options PluginManager::defaultOptions(const std::vector<std::filesystem::path>& extraFolders,
                                                     bool enabled) {
    Options options;
    options.enabled = enabled;
    options.folders = extraFolders;
    for (const auto& folder : environmentFolders("USDCC_PLUGIN_PATH")) options.folders.push_back(folder);
    // The studio configs' (docs/done/STUDIO_CONFIG.md §7), and the plugins they require.
    for (const usdcc::assets::StudioFolder& folder : usdcc::assets::studio().pluginFolders) options.folders.push_back(folder.folder);
    for (const usdcc::assets::StudioPlugin& plugin : usdcc::assets::studio().requiredPlugins) {
        options.required[plugin.id] = plugin.config;
    }
    options.folders.push_back(userFolder());
    for (const auto& folder : addedFolders()) options.folders.push_back(folder);
    // After what the user put somewhere, before what usdcc ships.
    if (const PackStore::Options packs = PackStore::defaultOptions(); !packs.platform.empty()) {
        options.packsFolder = PackStore(packs).folder();
        options.folders.push_back(options.packsFolder);
    }
    options.folders.push_back(shippedFolder());

    options.pythonPackageFolders = environmentFolders("USDCC_PYTHON_PATH");
    for (const auto& folder : extraPackageFoldersSetting()) options.pythonPackageFolders.push_back(folder);
    if (usdcc::core::Settings::instance().contains(kPackagesFolderKey)) options.packagesRoot = packagesFolderSetting();
    const QString local = usdcc::ui::userDataFolder();
    options.crashMarker = toPath(local + "/plugin-activating.txt");
    return options;
}

bool PluginManager::turnedOff(const Options& options, const std::filesystem::path& folder) {
    PluginManifest manifest;
    // Refused or not: the lists go by the id, which is all that is asked of the manifest here.
    parseManifest(folder / kManifestName, manifest);
    if (manifest.id.empty()) return false;
    // As applySettings() decides it. A start that ended while this plugin was being
    // activated turns it off, whatever the lists say so far.
    std::error_code error;
    if (!options.crashMarker.empty() && std::filesystem::exists(options.crashMarker, error)) {
        std::ifstream input(options.crashMarker, std::ios::binary);
        std::string activating;
        std::getline(input, activating);
        if (activating == manifest.id) return true;
    }
    const QString id = QString::fromStdString(manifest.id);
    if (!settingList(kDisabledKey).contains(id)) return false;
    return options.required.count(manifest.id) == 0 || settingList(kCrashedKey).contains(id);
}

PluginManager::PluginManager(Options options) : m_options(std::move(options)) {}

PluginManager::~PluginManager() = default;

std::string PluginManager::activateNative(PluginInfo& plugin) {
    const std::filesystem::path path = nativeLibraryPath(plugin.manifest);
    std::error_code error;
    if (!std::filesystem::exists(path, error)) return "Its C++ library " + toUtf8(path) + " doesn't exist.";
    const LoadedLibrary library = loadLibrary(path);
    if (!library.symbol) return "Its C++ library can't be loaded: " + library.error;
    const auto activateFunction = reinterpret_cast<usdcc::plugin::ActivateFunction>(library.symbol("usdcc_plugin_activate"));
    if (!activateFunction) return "Its C++ library has no usdcc_plugin_activate().";
    // Built against the Host this app passes (usdcc/plugin/plugin.h): another one's layout
    // would be read wrong, so it isn't called at all.
    const auto hostVersion = reinterpret_cast<usdcc::plugin::HostVersionFunction>(library.symbol("usdcc_plugin_host_version"));
    const auto hostSize = reinterpret_cast<usdcc::plugin::HostSizeFunction>(library.symbol("usdcc_plugin_host_size"));
    if (!hostVersion || !hostSize) {
        return "Its C++ library doesn't say which plugin Host it was built for. Build it with this usdcc's "
               "usdcc_add_plugin(), or USDCC_PLUGIN_HOST_INFO() in one of its sources.";
    }
    if (const int version = hostVersion(); version != usdcc::plugin::kHostVersion || hostSize() != sizeof(usdcc::plugin::Host)) {
        return "Its C++ library was built for plugin Host " + std::to_string(version) + " (" + std::to_string(hostSize()) +
               " bytes), and this app has Host " + std::to_string(usdcc::plugin::kHostVersion) + " (" +
               std::to_string(sizeof(usdcc::plugin::Host)) + " bytes). Build it again against this usdcc.";
    }

    // It lives as long as this manager, as the plugin's callbacks may hold it.
    auto native = std::make_unique<NativePlugin>();
    usdcc::plugin::Host& host = native->host;
    host.id = plugin.manifest.id;
    host.name = plugin.manifest.name;
    host.version = plugin.manifest.version;
    host.folder = plugin.manifest.folder;
    if (const AppContext* context = currentAppContext()) {
        host.stageManager = context->stageManager;
        host.undoManager = context->undoManager;
        host.toolSet = context->toolSet;
        host.mainWindow = context->mainWindow;
        host.viewPanels = context->viewPanels;
    }
    host.peers = m_peers;
    host.note = [this, id = plugin.manifest.id](const std::string& kind, const std::string& name) {
        addContribution(id, kind, name);
    };
    native->deactivate = reinterpret_cast<usdcc::plugin::DeactivateFunction>(library.symbol("usdcc_plugin_deactivate"));
    usdcc::plugin::Host* hostPointer = &host;
    m_native[plugin.manifest.id] = std::move(native);
    try {
        activateFunction(*hostPointer);
    } catch (const std::exception& failure) {
        return std::string("usdcc_plugin_activate() threw: ") + failure.what();
    } catch (...) {
        return "usdcc_plugin_activate() threw.";
    }
    return {};
}

PluginInfo* PluginManager::findMutable(const std::string& id) {
    const auto it = std::find_if(m_plugins.begin(), m_plugins.end(),
                                 [&id](const PluginInfo& plugin) { return plugin.manifest.id == id; });
    return it == m_plugins.end() ? nullptr : &*it;
}

const PluginInfo* PluginManager::find(const std::string& id) const {
    return const_cast<PluginManager*>(this)->findMutable(id);
}

void PluginManager::readManifests() {
    std::error_code error;
    for (const std::filesystem::path& root : m_options.folders) {
        const bool packs = !m_options.packsFolder.empty() && root == m_options.packsFolder;
        std::vector<std::filesystem::path> folders;
        for (const auto& entry : std::filesystem::directory_iterator(root, error)) {
            if (entry.is_regular_file(error) || !std::filesystem::exists(entry.path() / kManifestName, error)) continue;
            // A pack is there once its record is, which an install writes last; one
            // marked for removal is as good as gone.
            if (packs && (!std::filesystem::exists(entry.path() / kPackRecordName, error) ||
                          m_options.packsRemoved.count(toUtf8(entry.path().filename())))) {
                continue;
            }
            folders.push_back(entry.path());
        }
        std::sort(folders.begin(), folders.end());
        for (const std::filesystem::path& folder : folders) {
            PluginInfo plugin;
            plugin.manifest.folder = folder;
            plugin.pack = packs;
            std::string problem = parseManifest(folder / kManifestName, plugin.manifest);
            if (packs && problem.empty()) {
                const auto refused = m_options.packsRefused.find(toUtf8(folder.filename()));
                if (refused != m_options.packsRefused.end()) problem = refused->second;
            }
            // Skip retired RTX copies even when their package declarations are
            // invalid, before an unusable ID can affect the native replacement.
            if (plugin.manifest.id == "org.usdcc.rtx-render" && !plugin.manifest.pythonModule.empty()) {
                USDCC_LOG_WARNING("usdcc.plugins",
                                  "Ignoring retired Python RTX plugin in {}. Remove that copy and use native RTX Render.", toUtf8(folder));
                continue;
            }
            if (!problem.empty()) {
                plugin.state = PluginState::Refused;
                plugin.reason = problem;
                if (plugin.manifest.id.empty()) plugin.manifest.id = toUtf8(folder.filename());
                if (plugin.manifest.name.empty()) plugin.manifest.name = plugin.manifest.id;
                m_unusable.insert(plugin.manifest.id);
                USDCC_LOG_WARNING("usdcc.plugins", "{} ({}): {}", plugin.manifest.name, toUtf8(folder), problem);
            }
            // A feature this build left out (docs/in-progress/BUILD_OPTIONS.md §3): refused from
            // any folder, before any of its code or USD files are taken in, so a copy from
            // another build doesn't bring it back.
            if (problem.empty() && leftOutOfBuild(plugin.manifest.id)) {
                plugin.state = PluginState::Refused;
                plugin.reason = kLeftOutReason;
                USDCC_LOG_INFO("usdcc.plugins", "{} ({}): left out of this build, so not loaded", plugin.manifest.name,
                               toUtf8(folder));
            }
            if (const PluginInfo* first = find(plugin.manifest.id)) {
                USDCC_LOG_WARNING("usdcc.plugins", "Ignoring plugin {} in {}: {} has the same id", plugin.manifest.id,
                                  toUtf8(folder), toUtf8(first->manifest.folder));
                continue;
            }
            m_plugins.push_back(std::move(plugin));
        }
    }
}

void PluginManager::applySettings() {
    // A plugin that was being activated when the last start ended.
    std::error_code error;
    if (!m_options.crashMarker.empty() && std::filesystem::exists(m_options.crashMarker, error)) {
        std::ifstream input(m_options.crashMarker, std::ios::binary);
        std::string id;
        std::getline(input, id);
        input.close();
        removeCrashMarker();
        if (!id.empty()) {
            m_crashedLastStart = id;
            QStringList disabled = settingList(kDisabledKey);
            QStringList crashed = settingList(kCrashedKey);
            const QString qid = QString::fromStdString(id);
            if (!disabled.contains(qid)) disabled << qid;
            if (!crashed.contains(qid)) crashed << qid;
            setSettingList(kDisabledKey, disabled);
            setSettingList(kCrashedKey, crashed);
            USDCC_LOG_ERROR("usdcc.plugins", "The last start ended while activating plugin {}: it's now disabled", id);
        }
    }

    const QStringList disabled = settingList(kDisabledKey);
    const QStringList crashed = settingList(kCrashedKey);
    for (PluginInfo& plugin : m_plugins) {
        const QString id = QString::fromStdString(plugin.manifest.id);
        // A required plugin is only off after it crashed a start, never because it was turned off.
        const bool required = m_options.required.count(plugin.manifest.id) != 0;
        if (plugin.state == PluginState::Ready && disabled.contains(id) && (!required || crashed.contains(id))) {
            plugin.state = PluginState::Disabled;
            plugin.reason = crashed.contains(id) ? "It crashed the app while starting, so it was turned off." : "";
        }
    }
}

void PluginManager::orderAndCheckDependencies() {
    // Dependencies first, otherwise by id, so the order doesn't depend on the
    // folder a plugin is in. A cycle's members are refused.
    std::sort(m_plugins.begin(), m_plugins.end(),
              [](const PluginInfo& a, const PluginInfo& b) { return a.manifest.id < b.manifest.id; });
    std::vector<PluginInfo> ordered;
    std::set<std::string> visited;
    std::vector<std::string> stack;
    std::set<std::string> inCycle;
    std::function<void(PluginInfo&)> visit = [&](PluginInfo& plugin) {
        const std::string& id = plugin.manifest.id;
        const auto onStack = std::find(stack.begin(), stack.end(), id);
        if (onStack != stack.end()) {
            inCycle.insert(onStack, stack.end());
            return;
        }
        if (!visited.insert(id).second) return;
        stack.push_back(id);
        for (const std::string& dependency : plugin.manifest.dependsOn) {
            if (PluginInfo* other = findMutable(dependency)) visit(*other);
        }
        stack.pop_back();
        ordered.push_back(plugin);
    };
    for (PluginInfo& plugin : m_plugins) visit(plugin);
    m_plugins = std::move(ordered);

    for (PluginInfo& plugin : m_plugins) {
        if (plugin.state == PluginState::Ready && inCycle.count(plugin.manifest.id)) {
            plugin.state = PluginState::Refused;
            plugin.reason = "Its \"requires\" go round in a circle.";
        }
    }
    refuseDependents();
}

void PluginManager::refuseDependents() {
    // In activation order, so that a refusal carries on down a chain.
    for (PluginInfo& plugin : m_plugins) {
        if (plugin.state != PluginState::Ready && plugin.state != PluginState::Active) continue;
        for (const std::string& dependency : plugin.manifest.dependsOn) {
            const PluginInfo* other = find(dependency);
            std::string why;
            if (!other) {
                why = "It requires " + dependency + ", which isn't installed.";
            } else if (other->state == PluginState::Disabled) {
                why = "It requires " + other->manifest.name + ", which is turned off.";
            } else if (other->state == PluginState::Refused || other->state == PluginState::NeedsPackages ||
                       other->state == PluginState::Failed) {
                why = "It requires " + other->manifest.name + ", which didn't load.";
            }
            if (!why.empty() && plugin.state == PluginState::Ready) {
                plugin.state = PluginState::Refused;
                plugin.reason = why;
                USDCC_LOG_WARNING("usdcc.plugins", "{}: {}", plugin.manifest.name, why);
                break;
            }
        }
    }
}

void PluginManager::registerUsdFolders() {
    std::vector<std::string> folders;
    for (const PluginInfo& plugin : m_plugins) {
        if (plugin.state != PluginState::Ready) continue;
        for (const std::string& folder : plugin.manifest.usdFolders) {
            const std::filesystem::path path = plugin.manifest.folder / usdcc::core::utf8Path(folder);
            std::error_code error;
            if (std::filesystem::exists(path, error)) {
                folders.push_back(toUtf8(path));
            } else {
                USDCC_LOG_WARNING("usdcc.plugins", "{}: its USD folder {} doesn't exist", plugin.manifest.name, toUtf8(path));
            }
        }
    }
    if (folders.empty()) return;
    const PXR_NS::PlugPluginPtrVector registered = PXR_NS::PlugRegistry::GetInstance().RegisterPlugins(folders);
    USDCC_LOG_INFO("usdcc.plugins", "Registered {} USD plugins from {} folders", registered.size(), folders.size());

    // Each USD plugin to the plugin whose folder it's in, for the Plugins panel.
    for (const PXR_NS::PlugPluginPtr& plug : registered) {
        if (!plug) continue;
        const std::string library = comparablePath(usdcc::core::utf8Path(plug->GetPath()));
        const std::string resources = comparablePath(usdcc::core::utf8Path(plug->GetResourcePath()));
        for (PluginInfo& plugin : m_plugins) {
            if (plugin.state != PluginState::Ready || plugin.manifest.usdFolders.empty()) continue;
            const std::string folder = comparablePath(plugin.manifest.folder);
            if (library.rfind(folder, 0) == 0 || resources.rfind(folder, 0) == 0) {
                const std::vector<PluginContribution> parts = describeUsdPlugin(plug);
                plugin.usd.insert(plugin.usd.end(), parts.begin(), parts.end());
                break;
            }
        }
    }
}

void PluginManager::describeDeferredUsdFolders() {
    const auto waits = [](const PluginInfo& plugin) {
        return plugin.state == PluginState::Ready && !plugin.manifest.usdDeferredFolders.empty();
    };
    // Without one, USD isn't asked: it reads every plugInfo.json it knows of for this.
    if (std::none_of(m_plugins.begin(), m_plugins.end(), waits)) return;

    // Whatever registers these folders (the app for the Arnold pack,
    // docs/in-progress/USD_PLUGINS.md §3) has done so by now or won't: USD plugins have to be there
    // before the first stage.
    struct Registered {
        PXR_NS::PlugPluginPtr plug;
        std::string library;
        std::string resources;
    };
    std::vector<Registered> registered;
    for (const PXR_NS::PlugPluginPtr& plug : PXR_NS::PlugRegistry::GetInstance().GetAllPlugins()) {
        if (!plug) continue;
        registered.push_back({plug, comparablePath(usdcc::core::utf8Path(plug->GetPath())),
                              comparablePath(usdcc::core::utf8Path(plug->GetResourcePath()))});
    }
    for (PluginInfo& plugin : m_plugins) {
        if (!waits(plugin)) continue;
        for (const std::string& name : plugin.manifest.usdDeferredFolders) {
            const std::string folder = comparablePath(plugin.manifest.folder / usdcc::core::utf8Path(name));
            bool found = false;
            for (const Registered& one : registered) {
                if (one.library.rfind(folder, 0) != 0 && one.resources.rfind(folder, 0) != 0) continue;
                found = true;
                const std::vector<PluginContribution> parts = describeUsdPlugin(one.plug);
                plugin.usd.insert(plugin.usd.end(), parts.begin(), parts.end());
            }
            if (!found) plugin.usdNotRegistered.push_back(name);
        }
    }
}

void PluginManager::scan() {
    if (!m_options.enabled) {
        USDCC_LOG_INFO("usdcc.plugins", "Plugins skipped (--no-plugins)");
        return;
    }
    readManifests();
    applySettings();
    orderAndCheckDependencies();
    registerUsdFolders();
    describeDeferredUsdFolders();
    USDCC_LOG_INFO("usdcc.plugins", "Found {} plugins", m_plugins.size());
}

void PluginManager::writeCrashMarker(const std::string& id) const {
    if (m_options.crashMarker.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(m_options.crashMarker.parent_path(), error);
    std::ofstream(m_options.crashMarker, std::ios::binary) << id;
}

void PluginManager::removeCrashMarker() const {
    std::error_code error;
    if (!m_options.crashMarker.empty()) std::filesystem::remove(m_options.crashMarker, error);
}

void PluginManager::activate(PythonRuntime& python) {
    const auto needsPython = [](const PluginInfo& plugin) {
        return plugin.state == PluginState::Ready && !plugin.manifest.pythonModule.empty();
    };
    const bool anyPython = std::any_of(m_plugins.begin(), m_plugins.end(), needsPython);

    if (anyPython && !python.isAvailable()) {
        for (PluginInfo& plugin : m_plugins) {
            if (!needsPython(plugin)) continue;
            plugin.state = PluginState::Refused;
            plugin.reason = "It needs Python, which isn't available: " + python.unavailableReason();
        }
        refuseDependents();
    }

#if USDCC_HAS_PYTHON
    // Whether or not a plugin needs them: scripts use these folders too.
    if (python.isAvailable()) {
        std::error_code error;
        m_packageFolders.clear();
        for (const auto& folder : m_options.pythonPackageFolders) {
            if (std::filesystem::is_directory(folder, error)) {
                python.addToPath(folder);
                m_packageFolders.push_back(folder);
            }
        }
        if (!m_options.packagesRoot.empty()) {
            m_environment = std::make_unique<PackageEnvironment>(m_options.packagesRoot, PackageEnvironment::pythonTag(python.version()));
            if (const auto active = m_environment->activeFolder()) {
                python.addToPath(*active);
                m_packageFolders.push_back(*active);
                m_environment->markInUse();
                m_sharedFolder = toUtf8(*active);
            }
            m_environment->removeUnused();
        }
    }
    if (anyPython && python.isAvailable()) {
        std::vector<PluginInfo*> ready;
        for (PluginInfo& plugin : m_plugins) {
            if (needsPython(plugin)) ready.push_back(&plugin);
        }
        checkPythonModules(ready, python);
    }
    refuseDependents();
#endif

    for (PluginInfo& plugin : m_plugins) {
        if (plugin.state != PluginState::Ready) continue;
        refuseDependents();  // one activated just before this may have failed
        if (plugin.state != PluginState::Ready) continue;
        activateOne(plugin);
    }
}

// `python` isn't used, but has to be running: the check imports usdcc._plugins.
void PluginManager::checkPythonModules(const std::vector<PluginInfo*>& plugins, [[maybe_unused]] PythonRuntime& python) {
#if USDCC_HAS_PYTHON
    namespace py = pybind11;
    const EnvironmentRecord record = m_environment ? m_environment->record() : EnvironmentRecord();
    py::gil_scoped_acquire gil;
    try {
        py::list specs;
        const auto addSpec = [&specs](const PluginInfo& plugin, bool loaded) {
            py::dict spec;
            spec["id"] = plugin.manifest.id;
            spec["name"] = plugin.manifest.name;
            spec["module"] = plugin.manifest.pythonModule;
            spec["folder"] = toUtf8(plugin.manifest.folder);
            spec["requires"] = plugin.manifest.pythonRequires;
            spec["loaded"] = loaded;
            specs.append(spec);
        };
        // Those running stay in the picture, for the packages they bring.
        for (const PluginInfo& plugin : m_plugins) {
            if (plugin.state == PluginState::Active && !plugin.manifest.pythonModule.empty()) addSpec(plugin, true);
        }
        for (const PluginInfo* plugin : plugins) addSpec(*plugin, false);
        const auto refused = py::module_::import("usdcc._plugins")
                                 .attr("check_modules")(specs, m_sharedFolder)
                                 .cast<std::map<std::string, std::pair<std::string, bool>>>();
        for (const auto& [id, verdict] : refused) {
            PluginInfo* plugin = findMutable(id);
            if (!plugin || plugin->state != PluginState::Ready) continue;
            plugin->state = verdict.second ? PluginState::NeedsPackages : PluginState::Refused;
            plugin->reason = verdict.first;
            // An install tried this already, and it can't be done. Don't keep
            // offering it, unless the plugin now asks for something else.
            for (const LeftOutPackages& left : record.leftOut) {
                if (verdict.second && left.id == id && left.declared == plugin->manifest.pythonRequires) {
                    plugin->state = PluginState::Refused;
                    plugin->reason = "Its packages couldn't be installed. " + left.why;
                }
            }
            USDCC_LOG_WARNING("usdcc.plugins", "{}: {}", plugin->manifest.name, plugin->reason);
        }
    } catch (std::exception& failure) {
        // The app's own Python is at fault, not any one plugin's.
        USDCC_LOG_ERROR("usdcc.plugins", "Checking the plugins' Python modules failed: {}", failure.what());
        for (PluginInfo* plugin : plugins) {
            plugin->state = PluginState::Refused;
            plugin->reason = "Its Python modules couldn't be checked; the Log panel has the details.";
        }
    }
#else
    (void)plugins;
#endif
}

void PluginManager::activateOne(PluginInfo& plugin) {
    if (plugin.manifest.pythonModule.empty() && plugin.manifest.nativeLibrary.empty()) {
        plugin.state = PluginState::Active;
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    writeCrashMarker(plugin.manifest.id);
    std::string failure;
    if (!plugin.manifest.nativeLibrary.empty()) failure = activateNative(plugin);
#if USDCC_HAS_PYTHON
    if (failure.empty() && !plugin.manifest.pythonModule.empty()) {
        namespace py = pybind11;
        py::gil_scoped_acquire gil;
        std::optional<PythonRuntime::Stoppable> stoppable;
        if (PythonRuntime* python = PythonRuntime::instance()) stoppable.emplace(*python);
        try {
            failure = py::module_::import("usdcc._plugins")
                          .attr("activate")(plugin.manifest.id, plugin.manifest.name, plugin.manifest.version,
                                            plugin.manifest.pythonModule, toUtf8(plugin.manifest.folder))
                          .cast<std::string>();
        } catch (std::exception& error) {
            failure = error.what();
        }
    }
#endif
    removeCrashMarker();
    plugin.failureFile.clear();
    plugin.failureLine = 0;
#if USDCC_HAS_PYTHON
    if (!failure.empty() && !plugin.manifest.pythonModule.empty()) {
        namespace py = pybind11;
        py::gil_scoped_acquire gil;
        try {
            std::tie(plugin.failureFile, plugin.failureLine) =
                py::module_::import("usdcc._plugins").attr("failure_place")(plugin.manifest.id).cast<std::pair<std::string, int>>();
        } catch (std::exception&) {  // NOLINT(bugprone-empty-catch): only where it failed isn't known
            // Only where it failed isn't known.
        }
    }
#endif
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    if (failure.empty()) {
        plugin.state = PluginState::Active;
        USDCC_LOG_INFO("usdcc.plugins", "Activated {} {} in {} ms", plugin.manifest.name, plugin.manifest.version, ms);
    } else {
        plugin.state = PluginState::Failed;
        plugin.reason = failure;
        USDCC_LOG_ERROR("usdcc.plugins", "{} failed to activate: {}", plugin.manifest.name, failure);
    }
}

std::string PluginManager::whyNotReloadable(const std::string& id) const {
    const PluginInfo* plugin = find(id);
    if (!plugin) return "There is no such plugin.";
    if (leftOutOfBuild(id)) return kLeftOutReason;
    if (plugin->state == PluginState::Disabled) return "It's turned off.";
    if (!plugin->manifest.nativeLibrary.empty()) return "It has a C++ part, whose library can't be unloaded. It needs a restart.";
    // A manifest that was broken may be fixed by now, which only reading it will tell.
    if (plugin->manifest.pythonModule.empty() && !m_unusable.count(id)) return "It has no Python to reload.";
    const PythonRuntime* python = PythonRuntime::instance();
    if (!python || !python->isAvailable()) return "Python isn't available.";
    return {};
}

PluginManager::ReloadResult PluginManager::reload(const std::string& id, PythonRuntime& python) {
    ReloadResult result;
#if USDCC_HAS_PYTHON
    namespace py = pybind11;
    PluginInfo* target = findMutable(id);
    if (!target) return result;
    if (const std::string why = whyNotReloadable(id); !why.empty()) {
        result.notes.push_back(why);
        return result;
    }
    if (m_reloading) {
        result.notes.push_back("A reload is running.");
        return result;
    }
    m_reloading = true;

    // It and what requires it, however far, in activation order: those may hold its classes.
    std::vector<PluginInfo*> chain{target};
    for (PluginInfo& plugin : m_plugins) {
        if (&plugin == target || plugin.state == PluginState::Disabled) continue;
        for (const std::string& dependency : plugin.manifest.dependsOn) {
            const bool inChain = std::any_of(chain.begin(), chain.end(), [&](const PluginInfo* each) { return each->manifest.id == dependency; });
            if (inChain) {
                if (plugin.manifest.nativeLibrary.empty()) {
                    chain.push_back(&plugin);
                } else {
                    result.notes.push_back(plugin.manifest.name + " requires it, but has a C++ part, so it goes on using what it had until a restart.");
                }
                break;
            }
        }
    }
    std::stable_sort(chain.begin(), chain.end());  // m_plugins is in activation order

    usdcc::tools::ToolSet* tools = currentAppContext() ? currentAppContext()->toolSet : nullptr;
    const std::string activeTool = tools ? tools->activeId() : std::string();

    std::vector<std::string> panelTypes;
    {
        py::gil_scoped_acquire gil;
        // Guarded, as the end is: thrown out of here, m_reloading would stay set.
        try {
            py::module_ module = py::module_::import("usdcc._plugins");
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                PluginInfo& plugin = **it;
                if (plugin.manifest.pythonModule.empty()) continue;
                try {
                    module.attr("unload")(plugin.manifest.id, plugin.manifest.pythonModule, toUtf8(plugin.manifest.folder));
                } catch (const std::exception& error) {
                    USDCC_LOG_ERROR("usdcc.plugins", "Unloading {} failed: {}", plugin.manifest.name, error.what());
                }
            }
        } catch (const std::exception& error) {
            USDCC_LOG_ERROR("usdcc.plugins", "Unloading the plugins to reload failed: {}", error.what());
        }
    }

    for (PluginInfo* plugin : chain) {
        result.names.push_back(plugin->manifest.name);
        // What it says now. USD files and C++ libraries are only taken in at a start.
        PluginManifest fresh;
        fresh.folder = plugin->manifest.folder;
        const std::string problem = parseManifest(fresh.folder / kManifestName, fresh);
        plugin->contributions.clear();
        if (!problem.empty()) {
            plugin->state = PluginState::Refused;
            plugin->reason = problem;
            m_unusable.insert(plugin->manifest.id);
            USDCC_LOG_WARNING("usdcc.plugins", "{}: {}", plugin->manifest.name, problem);
            continue;
        }
        if (fresh.id != plugin->manifest.id) {
            plugin->state = PluginState::Refused;
            plugin->reason = "Its manifest's id changed, from " + plugin->manifest.id + " to " + fresh.id + ". That takes effect at the next start.";
            continue;
        }
        m_unusable.erase(plugin->manifest.id);
        if (fresh.usdFolders != plugin->manifest.usdFolders || fresh.usdDeferredFolders != plugin->manifest.usdDeferredFolders ||
            fresh.nativeLibrary != plugin->manifest.nativeLibrary) {
            result.notes.push_back(fresh.name + ": a change to its USD or C++ parts takes effect at the next start.");
        }
        plugin->manifest = std::move(fresh);
        plugin->state = PluginState::Ready;
        plugin->reason.clear();
        plugin->failureFile.clear();
        plugin->failureLine = 0;
    }

    std::vector<PluginInfo*> ready;
    for (PluginInfo* plugin : chain) {
        if (plugin->state == PluginState::Ready && !plugin->manifest.pythonModule.empty()) ready.push_back(plugin);
    }
    checkPythonModules(ready, python);
    refuseDependents();

    for (PluginInfo* plugin : chain) {
        refuseDependents();  // one just before this may have failed
        if (plugin->state == PluginState::Ready) activateOne(*plugin);
    }

    {
        py::gil_scoped_acquire gil;
        // Guarded: thrown out of here, m_reloading would stay set, and no reload would run again.
        try {
            py::module_ module = py::module_::import("usdcc._plugins");
            for (PluginInfo* plugin : chain) {
                for (const std::string& type : module.attr("panel_types")(plugin->manifest.id).cast<std::vector<std::string>>()) {
                    panelTypes.push_back(type);
                }
                if (plugin->state == PluginState::Active && !plugin->manifest.pythonModule.empty() &&
                    !module.attr("has_deactivate")(plugin->manifest.id).cast<bool>()) {
                    result.notes.push_back(plugin->manifest.name +
                                           " has no deactivate(): anything it set up directly, such as a QTimer, is still running the old code.");
                }
            }
        } catch (std::exception& error) {
            USDCC_LOG_ERROR("usdcc.plugins", "Finding the reloaded plugins' panels failed: {}", error.what());
        }
    }
    rebuildScriptedPanels(panelTypes);
    if (tools && !activeTool.empty() && tools->tool(activeTool)) tools->setActive(activeTool);

    result.ok = target->state == PluginState::Active;
    if (!result.ok) result.failure = target->reason;
    for (const PluginInfo* plugin : chain) {
        if (plugin != target && plugin->state != PluginState::Active) result.notes.push_back(plugin->manifest.name + " isn't running: " + plugin->reason);
    }
    m_reloading = false;
    changed();
#else
    (void)id;
    (void)python;
#endif
    return result;
}

namespace {
std::filesystem::path templatesFolder(const PythonRuntime& python) {
    std::error_code error;
    for (const std::filesystem::path& path : python.settings().paths) {
        if (std::filesystem::exists(path / "usdcc" / "_templates" / "templates.json", error)) return path / "usdcc" / "_templates";
    }
    return {};
}
}  // namespace

std::vector<PluginManager::Template> PluginManager::templates(const PythonRuntime& python) {
    std::vector<Template> result;
    QFile file(toQString(templatesFolder(python) / "templates.json"));
    if (!file.open(QIODevice::ReadOnly)) return result;
    for (const QJsonValue& value : QJsonDocument::fromJson(file.readAll()).array()) {
        const QJsonObject each = value.toObject();
        result.push_back({each.value("id").toString().toStdString(), each.value("label").toString().toStdString(),
                          each.value("description").toString().toStdString()});
    }
    return result;
}

std::string PluginManager::createPlugin(const std::string& name, const std::filesystem::path& parent, PythonRuntime& python, std::string* error,
                                        const std::string& templateId) {
    const std::vector<Template> known = templates(python);
    QFile sourceFile(toQString(templatesFolder(python) / (templateId + ".py.in")));
    if (std::none_of(known.begin(), known.end(), [&](const Template& each) { return each.id == templateId; }) ||
        !sourceFile.open(QIODevice::ReadOnly)) {
        if (error) *error = "There is no template " + templateId + ".";
        return {};
    }
    const QByteArray source = sourceFile.readAll();
    const QString shown = QString::fromStdString(name).trimmed();
    // What's safe in code and a menu path, as the name goes in both.
    QString title = shown;
    title.remove(QRegularExpression(QStringLiteral("[\"\\\\\\r\\n]"))).replace(QLatin1Char('/'), QLatin1Char(' '));
    title = title.trimmed();
    QString slug = title.toLower();
    slug.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("_"));
    slug.remove(QRegularExpression(QStringLiteral("^_+|_+$")));
    if (slug.isEmpty()) {
        if (error) *error = "A plugin's name needs some letters or digits.";
        return {};
    }

    std::error_code fileError;
    QString folderName = slug;
    QString id = QStringLiteral("user.%1").arg(slug);
    for (int n = 2; std::filesystem::exists(parent / toPath(folderName), fileError) || find(id.toStdString()); ++n) {
        folderName = QStringLiteral("%1_%2").arg(slug).arg(n);
        id = QStringLiteral("user.%1").arg(folderName);
    }
    // "_plugin" keeps it clear of what else Python can import, and a digit from the front.
    const QString module = QStringLiteral("%1_plugin").arg(folderName.at(0).isDigit() ? QStringLiteral("p") + folderName : folderName);
    const std::filesystem::path folder = parent / toPath(folderName);
    const std::filesystem::path package = folder / "python" / toPath(module);
    std::filesystem::create_directories(package, fileError);
    if (fileError) {
        if (error) *error = "Can't create " + toUtf8(package) + ": " + fileError.message();
        return {};
    }

    const QJsonObject manifest{{"id", id},
                               {"name", shown},
                               {"version", "0.1.0"},
                               {"description", ""},
                               {"api", kPluginApiVersion},
                               {"python", QJsonObject{{"module", module}, {"requires", QJsonArray()}}}};
    QFile manifestFile(toQString(folder / kManifestName));
    QFile codeFile(toQString(package / "__init__.py"));
    QString code = QString::fromUtf8(source);
    code.replace(QLatin1String("@TITLE@"), title).replace(QLatin1String("@ID@"), id).replace(QLatin1String("@MODULE@"), module);
    if (!manifestFile.open(QIODevice::WriteOnly) || manifestFile.write(QJsonDocument(manifest).toJson()) < 0 ||
        !codeFile.open(QIODevice::WriteOnly) || codeFile.write(code.toUtf8()) < 0) {
        if (error) *error = "Can't write the plugin's files in " + toUtf8(folder) + ".";
        return {};
    }
    manifestFile.close();
    codeFile.close();

    return addPlugin(folder, python, error);
}

std::string PluginManager::addPlugin(const std::filesystem::path& folder, PythonRuntime& python, std::string* error) {
    PluginInfo plugin;
    plugin.manifest.folder = folder;
    if (const std::string problem = parseManifest(folder / kManifestName, plugin.manifest); !problem.empty()) {
        if (error) *error = problem;
        return {};
    }
    const std::string id = plugin.manifest.id;
    if (const PluginInfo* known = find(id)) {
        std::error_code fileError;
        if (!std::filesystem::equivalent(known->manifest.folder, folder, fileError)) {
            if (error) *error = "There is a plugin with the id " + id + " already, in " + toUtf8(known->manifest.folder) + ".";
            return {};
        }
    } else {
        m_plugins.push_back(std::move(plugin));
    }
    if (const std::string why = whyNotReloadable(id); !why.empty()) {
        // It's listed, for the next start to take in.
        PluginInfo* added = findMutable(id);
        if (added->state == PluginState::Ready) {
            added->state = PluginState::Refused;
            added->reason = "It can only be started with the app. " + why;
        }
        if (error) *error = why;
        changed();
        return {};
    }
    reload(id, python);
    return id;
}

void PluginManager::deactivate(PythonRuntime& python) {
    for (auto it = m_plugins.rbegin(); it != m_plugins.rend(); ++it) {
        if (it->state != PluginState::Active) continue;
#if USDCC_HAS_PYTHON
        if (!it->manifest.pythonModule.empty() && python.isAvailable()) {
            namespace py = pybind11;
            py::gil_scoped_acquire gil;
            try {
                py::module_::import("usdcc._plugins").attr("deactivate")(it->manifest.id);
            } catch (const std::exception& error) {
                USDCC_LOG_ERROR("usdcc.plugins", "{} failed to deactivate: {}", it->manifest.name, error.what());
            }
        }
#else
        (void)python;
#endif
        const auto native = m_native.find(it->manifest.id);
        if (native != m_native.end() && native->second->deactivate) {
            try {
                native->second->deactivate(native->second->host);
            } catch (const std::exception& error) {
                USDCC_LOG_ERROR("usdcc.plugins", "{} failed to deactivate: {}", it->manifest.name, error.what());
            } catch (...) {
                USDCC_LOG_ERROR("usdcc.plugins", "{} failed to deactivate", it->manifest.name);
            }
        }
    }
}

bool PluginManager::isEnabled(const std::string& id) const {
    const QString qid = QString::fromStdString(id);
    if (m_options.required.count(id)) return !settingList(kCrashedKey).contains(qid);
    return !settingList(kDisabledKey).contains(qid);
}

std::string PluginManager::requiredBy(const std::string& id) const {
    const auto found = m_options.required.find(id);
    return found != m_options.required.end() ? found->second : std::string();
}

std::vector<std::string> PluginManager::requiredProblems() const {
    std::vector<std::string> problems;
    if (!m_options.enabled) return problems;
    for (const auto& [id, config] : m_options.required) {
        const PluginInfo* plugin = find(id);
        if (!plugin) {
            problems.push_back(config + " requires the plugin " + id + ", which isn't in any plugin folder.");
        } else if (plugin->state != PluginState::Active) {
            const std::string why = plugin->reason.empty() ? std::string("It isn't running.") : plugin->reason;
            problems.push_back(config + " requires the plugin " + plugin->manifest.name + " (" + id + "): " + why);
        }
    }
    return problems;
}

void PluginManager::setEnabled(const std::string& id, bool enabled) {
    // What a studio config requires stays on (docs/done/STUDIO_CONFIG.md §7).
    if (!enabled && m_options.required.count(id)) return;
    const QString qid = QString::fromStdString(id);
    QStringList disabled = settingList(kDisabledKey);
    disabled.removeAll(qid);
    if (!enabled) disabled << qid;
    setSettingList(kDisabledKey, disabled);
    if (enabled) {
        QStringList crashed = settingList(kCrashedKey);
        crashed.removeAll(qid);
        setSettingList(kCrashedKey, crashed);
    }
    changed();
}

bool PluginManager::hasPendingChanges() const {
    return m_packagesInstalled || std::any_of(m_plugins.begin(), m_plugins.end(), [this](const PluginInfo& plugin) {
               return isEnabled(plugin.manifest.id) == (plugin.state == PluginState::Disabled);
           });
}

void PluginManager::addContribution(const std::string& id, const std::string& kind, const std::string& name) {
    if (PluginInfo* plugin = findMutable(id)) plugin->contributions.push_back({kind, name});
}

std::vector<PackageRequest> PluginManager::packageRequests(PythonRuntime& python, std::vector<std::string>* blocked) const {
    std::vector<PackageRequest> requests;
#if USDCC_HAS_PYTHON
    namespace py = pybind11;
    if (!python.isAvailable()) return requests;
    py::gil_scoped_acquire gil;
    try {
        py::list specs;
        for (const PluginInfo& plugin : m_plugins) {
            // By the setting, not the state: one turned on just now counts.
            if (plugin.manifest.pythonRequires.empty() || m_unusable.count(plugin.manifest.id) || !isEnabled(plugin.manifest.id)) continue;
            py::dict spec;
            spec["id"] = plugin.manifest.id;
            spec["name"] = plugin.manifest.name;
            spec["folder"] = toUtf8(plugin.manifest.folder);
            spec["requires"] = plugin.manifest.pythonRequires;
            specs.append(spec);
        }
        std::vector<std::string> extraFolders;
        for (const auto& folder : m_options.pythonPackageFolders) extraFolders.push_back(toUtf8(folder));
        const py::tuple result = py::module_::import("usdcc._plugins")
                                     .attr("package_requests")(specs, usdcc::core::Settings::instance().get<std::string>(kUserPackagesKey), extraFolders);
        for (const py::handle item : result[0]) {
            const py::dict entry = py::reinterpret_borrow<py::dict>(item);
            PackageRequest request;
            request.id = entry["id"].cast<std::string>();
            request.name = entry["name"].cast<std::string>();
            request.requirements = entry["requirements"].cast<std::vector<std::string>>();
            request.problem = entry["problem"].cast<std::string>();
            if (const PluginInfo* plugin = find(request.id)) {
                request.declared = plugin->manifest.pythonRequires;
                request.indexes = plugin->manifest.pythonIndexes;
            }
            requests.push_back(std::move(request));
        }
        if (blocked) *blocked = result[1].cast<std::vector<std::string>>();
    } catch (std::exception& failure) {
        USDCC_LOG_ERROR("usdcc.plugins", "Working out which Python packages are needed failed: {}", failure.what());
    }
#else
    (void)python;
    (void)blocked;
#endif
    return requests;
}

PackageInstaller::Options PluginManager::installerOptions(const PythonRuntime& python, bool upgrade) const {
    const usdcc::core::Settings& settings = usdcc::core::Settings::instance();
    PackageInstaller::Options options;
    options.root = m_options.packagesRoot;
    options.pythonTag = PackageEnvironment::pythonTag(python.version());
    options.python = python.executable();
    options.uv = PackageInstaller::findUv();
    options.sources.index = settings.get<std::string>(kPackageIndexKey);
    options.sources.wheels = toPath(QString::fromStdString(settings.get<std::string>(kWheelsFolderKey)));
    options.sources.offline = settings.get<bool>(kPackagesOfflineKey);
    options.userPackages = settings.get<std::string>(kUserPackagesKey);
    options.upgrade = upgrade;
    return options;
}

bool PluginManager::packagesPending() const {
    if (std::any_of(m_plugins.begin(), m_plugins.end(), [](const PluginInfo& plugin) { return plugin.state == PluginState::NeedsPackages; })) {
        return true;
    }
    if (m_options.packagesRoot.empty()) return false;
    const QString wanted = QString::fromStdString(usdcc::core::Settings::instance().get<std::string>(kUserPackagesKey)).trimmed();
    if (wanted.isEmpty()) return false;
    return !m_environment || wanted != QString::fromStdString(m_environment->record().userPackages).trimmed();
}

int PluginManager::installPackages(PythonRuntime& python, const std::function<void(const std::string&)>& report) {
    if (!python.isAvailable()) {
        report("Python isn't available: " + python.unavailableReason());
        return 1;
    }
    if (m_options.packagesRoot.empty()) {
        report("There is no shared packages folder.");
        return 1;
    }
    std::vector<std::string> blocked;
    std::vector<PackageRequest> requests = packageRequests(python, &blocked);
    PackageInstaller::Options options = installerOptions(python, false);
    options.blocked = std::move(blocked);
    PackageInstaller installer(std::move(options));

    QEventLoop loop;
    int result = 0;
    QObject::connect(&installer, &PackageInstaller::output, &loop, [&report](const QString& line) { report(line.toStdString()); });
    QObject::connect(&installer, &PackageInstaller::failed, &loop, [&](const QString& reason) {
        report("Failed: " + reason.toStdString());
        result = 1;
        loop.quit();
    });
    QObject::connect(&installer, &PackageInstaller::resolved, &loop, [&](const PackagePlan& plan) {
        for (const LeftOutPackages& left : plan.leftOut) {
            report("Left out " + left.name + ": " + left.why);
            result = 2;
        }
        if (plan.unchanged) {
            report("Everything is up to date.");
            loop.quit();
            return;
        }
        installer.install();
    });
    QObject::connect(&installer, &PackageInstaller::installed, &loop, [&](const QString& folder) {
        report("Installed in " + folder.toStdString());
        loop.quit();
    });
    // resolved() can come before the loop runs only when it fails at once, and then
    // nothing is left to wait for.
    installer.resolve(std::move(requests));
    if (installer.isBusy()) loop.exec();
    return result;
}

}  // namespace usdcc::scripting
