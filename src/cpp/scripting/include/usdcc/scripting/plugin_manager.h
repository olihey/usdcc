#pragma once

#include "usdcc/core/signal.h"
#include "usdcc/scripting/package_environment.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace usdcc::ui {
class PeersController;
}  // namespace usdcc::ui

namespace usdcc::scripting {

class PythonRuntime;

// What a plugin's manifest has to name in "api" to load. Raised only when
// something breaks (docs/done/PLUGINS.md §5).
inline constexpr int kPluginApiVersion = 1;

// Settings > Plugins > Plugin folders: folders of plugins besides the user's and the
// shipped ones, which the setting lists fixed (docs/done/PLUGINS.md §1).
inline constexpr const char* kPluginFoldersKey = "Plugins/folders";
// Defines it; before PluginManager::defaultOptions(). Needs the Qt application object.
void definePluginSettings();

// usdcc-plugin.json, in the plugin's folder.
struct PluginManifest {
    std::string id;
    std::string name;
    std::string version;
    std::string description;
    int api = 0;
    std::string pythonModule;
    std::vector<std::string> pythonRequires;  // third-party modules
    // Package indexes besides the usual one, for pythonRequires ("python" "indexes"): https
    // URLs only, shown to the user before installing from them (docs/done/PYTHON_PACKAGES.md §4).
    std::vector<std::string> pythonIndexes;
    std::vector<std::string> usdFolders;      // holding plugInfo.json, relative to `folder`
    // "usd_deferred": USD folders the scan leaves alone, as something else registers them
    // with USD when it can (the Arnold pack's plugin/arnold, once Settings names an Arnold:
    // docs/in-progress/USD_PLUGINS.md §3). Named so that the plugin still counts as a USD one.
    std::vector<std::string> usdDeferredFolders;
    // "renderer_hints": JSON files that lay out a render delegate's settings, relative to
    // `folder` (docs/done/RENDERER_HINTS.md §3).
    std::vector<std::string> rendererHints;
    std::vector<std::string> dependsOn;       // the ids in "requires"
    // The C++ part: bin/<platform>/<library> in `folder`, and what it was built for.
    std::string nativeLibrary;
    std::map<std::string, std::string> builtFor;
    std::filesystem::path folder;
};

// What a plugin is made of, from its manifest: "C++", "Python" and "USD", in that order,
// those it has. Empty for a plugin with none of them. "USD" for deferred USD folders too.
std::vector<std::string> pluginTypes(const PluginManifest& manifest);

// What a C++ plugin has to have been built with, as usdcc_add_plugin() writes it
// in the manifest: platform, compiler, qt, usd and usdcc. std:: and Qt types cross
// the boundary, and USD's symbols carry its version (docs/done/PLUGINS.md §3.2).
std::map<std::string, std::string> pluginBuildInfo();

enum class PluginState {
    Ready,     // scanned; activate() hasn't got to it
    Active,    // running
    Disabled,  // the user turned it off, or it crashed the last start
    Refused,   // won't be loaded, for `reason`; none of its code ran
    NeedsPackages,  // as Refused, and installing Python packages could fix it
    Failed,    // its code ran and raised, for `reason`
};

struct PluginContribution {
    std::string kind;  // "View panel", "Tool", ...
    std::string name;
};

struct PluginInfo {
    PluginManifest manifest;
    PluginState state = PluginState::Ready;
    std::string reason;
    // Where in its Python it failed, when it did and that's known.
    std::string failureFile;
    int failureLine = 0;
    std::vector<PluginContribution> contributions;
    // What its USD folders added, from their plugInfo.json as USD read it: kinds
    // such as "Asset resolver", "File format", "Prim type", "Render delegate"
    // (describeUsdPlugin() in the .cpp). Filled by scan(); a reload keeps it, as
    // USD can't take a plugin back.
    std::vector<PluginContribution> usd;
    // Of the manifest's deferred USD folders, those nothing had registered with USD by
    // the scan: their plugins aren't in use, and `usd` has nothing of them.
    std::vector<std::string> usdNotRegistered;
    // A pack usdcc downloaded (pack_store.h, docs/in-progress/USD_PLUGINS.md §10), not a plugin
    // someone put in a folder.
    bool pack = false;
};

// Finds and runs the plugins (docs/done/PLUGINS.md). Startup has two steps: scan()
// reads the manifests and registers USD plugin folders, running no plugin code,
// and has to come before the first stage (§3.1). activate() runs the plugins'
// code, once the window and registries exist and before the saved layout is
// restored, so their panels come back (§3.3). What a plugin registered can't be
// taken back, so turning one on or off takes effect at the next start (§3.4).
class PluginManager {
public:
    struct Options {
        // Folders of plugin folders, the first holding an id winning.
        std::vector<std::filesystem::path> folders;
        // Ready-made folders of Python packages, for sys.path (§3.10).
        std::vector<std::filesystem::path> pythonPackageFolders;
        // Where the app installs Python packages (docs/done/PYTHON_PACKAGES.md); its
        // environment goes on sys.path after the folders above. Empty for none.
        std::filesystem::path packagesRoot;
        // Names the plugin being activated, so that finding it at the next
        // start means that plugin crashed (§3.6).
        std::filesystem::path crashMarker;
        bool enabled = true;  // false for --no-plugins: nothing is scanned
        // This version's folder of downloaded packs (PackStore::folder()), one of
        // `folders`: what is found there is a pack, and only a finished one (with
        // its pack.json) counts. Empty for none.
        std::filesystem::path packsFolder;
        // Packs there that mustn't load, by their folder's name, as PackStore::prepare()
        // found: refused with a reason, or marked for removal and not listed at all.
        std::map<std::string, std::string> packsRefused;
        std::set<std::string> packsRemoved;
        // The plugins a studio config requires (docs/done/STUDIO_CONFIG.md §7), by id, with the
        // config that says so: they can't be turned off, and requiredProblems() says which
        // of them aren't running.
        std::map<std::string, std::string> required;
    };

    // `extraFolders` (--plugin-path), USDCC_PLUGIN_PATH, the studio configs' folders, the user's folder, the
    // folders added in Settings > Plugins (kPluginFoldersKey, defined by
    // definePluginSettings() by then, or none), the downloaded packs of this version
    // (pack_store.h), then the one shipped with the app. Python packages from USDCC_PYTHON_PATH
    // and the Python settings (python_settings.h, defined by then, or they count
    // as empty). Needs the Qt application object.
    static Options defaultOptions(const std::vector<std::filesystem::path>& extraFolders, bool enabled);
    // <AppLocalData>/plugins.
    static std::filesystem::path userFolder();
    // plugins/ beside bin/ in a deploy (tools/deploy.py): the plugins usdcc ships.
    static std::filesystem::path shippedFolder();
    // The folders added in Settings > Plugins, in order.
    static std::vector<std::filesystem::path> addedFolders();
    // Whether scan() leaves the plugin in `folder` (the one its manifest is in) off: turned
    // off in View > Side Panels > Plugins, or after it crashed a start, the last one included,
    // whose marker scan() has yet to read. For what a start decides about a plugin before
    // there is a manager: the Arnold pack's USD plugins, which scan() doesn't register
    // (pluginOptions() in src/cpp/app/src/startup.cpp). False where the manifest names no id.
    static bool turnedOff(const Options& options, const std::filesystem::path& folder);

    explicit PluginManager(Options options);
    ~PluginManager();

    void scan();
    void activate(PythonRuntime& python);
    // deactivate(plugin) of each active plugin, last activated first.
    void deactivate(PythonRuntime& python);

    // In activation order.
    const std::vector<PluginInfo>& plugins() const { return m_plugins; }
    const PluginInfo* find(const std::string& id) const;
    // Set when scan() found that a plugin crashed the last start; else empty.
    const std::string& crashedLastStart() const { return m_crashedLastStart; }

    // Whether it should load at the next start (kept in usdcc.ini). A required plugin always
    // should, unless it crashed the last start: turning it off does nothing.
    bool isEnabled(const std::string& id) const;
    void setEnabled(const std::string& id, bool enabled);
    // The studio config that requires it; empty when none does.
    std::string requiredBy(const std::string& id) const;
    // After activate(): a line for each required plugin that isn't running, with why.
    // None for --no-plugins, which asks for exactly that.
    std::vector<std::string> requiredProblems() const;
    // Whether anything differs from what this session is running.
    bool hasPendingChanges() const;

    void addContribution(const std::string& id, const std::string& kind, const std::string& name);

    // What C++ plugins get as Host::peers; set before activate(). May stay null.
    void setPeers(usdcc::ui::PeersController* peers) { m_peers = peers; }

    // Why reload() wouldn't do anything for it; empty if it would.
    std::string whyNotReloadable(const std::string& id) const;
    // Whether reload() is going on.
    bool isReloading() const { return m_reloading; }
    struct ReloadResult {
        bool ok = false;                 // the plugin is running again
        std::vector<std::string> names;  // what was reloaded, it and those requiring it
        std::vector<std::string> notes;  // what the user should know, whichever way it went
        std::string failure;             // why it isn't running, when it isn't
    };
    // Puts a Python plugin's changes into effect with no restart (docs/done/PLUGIN_DEV.md):
    // its deactivate(), taking back what it registered, forgetting its modules, reading
    // its manifest and checking its packages again, and activating. Plugins requiring it
    // go with it. Open panels of its view panel types are rebuilt where they are. Why it
    // failed is in its PluginInfo's `reason`. Main thread; not from inside the plugin
    // (usdcc.app.reload_plugin() waits for it to finish).
    ReloadResult reload(const std::string& id, PythonRuntime& python);

    // A start for a new plugin: a file in the usdcc package's _templates.
    struct Template {
        std::string id;
        std::string label;
        std::string description;
    };
    // In the order to list them.
    static std::vector<Template> templates(const PythonRuntime& python);
    // Writes a new Python plugin called `name` into a folder of its own in `parent`, from a
    // template, and starts it with no restart. Its id, or empty with `error` saying why.
    std::string createPlugin(const std::string& name, const std::filesystem::path& parent, PythonRuntime& python, std::string* error,
                             const std::string& templateId = "menu_action");
    // Starts the plugin in `folder`, made since the app started, with no restart. Its id, or
    // empty with `error` saying why; one that was there already is reloaded.
    std::string addPlugin(const std::filesystem::path& folder, PythonRuntime& python, std::string* error);

    // After reload(), createPlugin() and addPlugin(), and when one is turned on or off.
    usdcc::core::Signal<> changed;

    // What should be in the shared packages folder, in the order to resolve it,
    // for the enabled plugins and My packages; and what must never be installed.
    std::vector<PackageRequest> packageRequests(PythonRuntime& python, std::vector<std::string>* blocked) const;
    // How to run the installer, from the settings.
    PackageInstaller::Options installerOptions(const PythonRuntime& python, bool upgrade) const;
    // Whether an install would do something the user is waiting for: a plugin needs
    // packages, or My packages changed.
    bool packagesPending() const;
    // Says an install finished, which takes effect at the next start.
    void noteInstalled() { m_packagesInstalled = true; }
    // The folders of packages on sys.path, in order; set by activate().
    const std::vector<std::filesystem::path>& packageFoldersInUse() const { return m_packageFolders; }
    // Installs what packageRequests() asks for, for --install-plugin-packages.
    // Runs an event loop until it's done. 0 when everything went in, 2 when some
    // was left out, 1 when it failed. What happens goes to `report`.
    int installPackages(PythonRuntime& python, const std::function<void(const std::string&)>& report);

private:
    PluginInfo* findMutable(const std::string& id);
    void readManifests();
    void applySettings();
    void orderAndCheckDependencies();
    void refuseDependents();
    void registerUsdFolders();
    void describeDeferredUsdFolders();
    void writeCrashMarker(const std::string& id) const;
    void removeCrashMarker() const;
    // Loads and activates its library; returns why not, or nothing.
    std::string activateNative(PluginInfo& plugin);
    // Refuses those of `plugins` whose Python packages won't do.
    void checkPythonModules(const std::vector<PluginInfo*>& plugins, PythonRuntime& python);
    void activateOne(PluginInfo& plugin);

    struct NativePlugin;

    Options m_options;
    std::vector<PluginInfo> m_plugins;
    std::string m_crashedLastStart;
    // By id. Libraries are never unloaded (§3.4).
    std::map<std::string, std::unique_ptr<NativePlugin>> m_native;
    // Manifests that can't be used, whose packages shouldn't be installed.
    std::set<std::string> m_unusable;
    std::unique_ptr<PackageEnvironment> m_environment;
    std::vector<std::filesystem::path> m_packageFolders;
    std::string m_sharedFolder;
    bool m_packagesInstalled = false;
    bool m_reloading = false;
    usdcc::ui::PeersController* m_peers = nullptr;
};

}  // namespace usdcc::scripting
