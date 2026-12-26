#pragma once

// Studio configs (docs/done/STUDIO_CONFIG.md): JSON files a studio hosts, read when usdcc starts,
// that lock settings, give defaults, and add folders of plugins, startup scripts, workspaces,
// validation rules and themes, required plugins, asset servers and environment variables.
// Several apply at once, in order from general to specific:
//
//   1. every *.json of the machine's studio.d folder, in name order;
//   2. USDCC_STUDIO_CONFIG, paths and https:// URLs separated by ';';
//   3. --studio-config, each one given;
//   and each config's "include"d ones right after it.
//
// Here, without Qt and without usdcc_core, as this library has the JSON reader and the HTTP
// client: reading and merging them, and the process-wide result everything else asks.
//
//     {
//       "name": "studio-a", "label": "Studio A",
//       "info": { "support": "https://wiki.studio-a.example/usdcc", "message": "Ask #pipeline." },
//       "settings": { "Color/config": "//nas/ocio/config.ocio" },
//       "defaults": { "Appearance/theme": "usdcc Dark" },
//       "plugins": { "folders": ["plugins"], "required": ["com.studio-a.pipeline"] },
//       "scripts": { "startup": ["startup"] },
//       "workspaces": { "folders": ["workspaces"], "default": "studio.layout" },
//       "validation": { "folders": ["rules"] },
//       "themes": { "folders": ["themes"] },
//       "assets": { "config": "assets.json", "environment": "prod" },
//       "env": { "PATH": "//nas/tools/bin;${PATH}" },
//       "include": [ "shows/show-a.json", { "url": "https://…/dept.json", "required": true } ],
//       "keepCopy": false
//     }

#include "usdcc/assets/config.h"
#include "usdcc/assets/result.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace usdcc::assets {

// A setting's value as a config has it: the same alternatives as core::SettingValue.
using StudioValue = std::variant<bool, int, double, std::string>;

struct StudioInclude {
    std::string location;   // a path, relative to the config naming it, or a URL
    bool required = false;  // usdcc doesn't start without it
};

// One config, as its file has it. Unknown keys are ignored.
struct StudioConfig {
    // Its alias (isValidName()): what its asset servers are named with ("studio-a/prod").
    // None in the file: made from the file's name.
    std::string name;
    std::string label;  // what people read ("Studio A"); the name when empty
    // A config fetched from a URL is kept in memory only, unless it says this: then its
    // copy is used while the URL can't be reached, for `keepCopyDays` at most (0: no limit).
    bool keepCopy = false;
    double keepCopyDays = 0;
    std::string support;  // "info": a link, and a line of plain text
    std::string message;
    // "settings" are locked, "defaults" only what a setting starts with. A list of strings
    // is one value, joined with ';', as a folder list setting stores it.
    std::vector<std::pair<std::string, StudioValue>> settings;
    std::vector<std::pair<std::string, StudioValue>> defaults;
    std::vector<std::string> pluginFolders;
    std::vector<std::string> requiredPlugins;
    std::vector<std::string> startupScriptFolders;
    std::vector<std::string> workspaceFolders;
    std::string defaultWorkspace;
    std::vector<std::string> validationFolders;
    std::vector<std::string> themeFolders;
    std::string assetsConfig;       // an asset servers file: a path or a URL
    std::string assetsEnvironment;  // one of its environments, or a qualified one
    std::vector<std::pair<std::string, std::string>> env;  // by name; ${NAME} is the value before
    std::vector<StudioInclude> includes;

    const std::string& shownName() const { return label.empty() ? name : label; }

    // Everything wrong with the text is in the failure's message, one problem per line.
    static Result<StudioConfig> parse(const std::string& json);
};

// A config as it was found and read, used or not.
struct LoadedStudioConfig {
    std::string location;          // its file (UTF-8, absolute) or its URL
    std::string origin;            // "USDCC_STUDIO_CONFIG", "--studio-config", the machine's folder, "included by studio-a"
    bool required = false;
    StudioConfig config;
    std::filesystem::path folder;  // what its relative paths are relative to; empty for a URL's
    std::string problem;           // why it isn't used; empty when it is
    bool fromCopy = false;         // a URL's that couldn't be reached: its kept copy
    double checked = 0;            // a URL's: when it was fetched, seconds since the epoch

    bool isUrl() const { return folder.empty(); }
};

struct StudioOptions {
    // The machine's folders of configs (machineStudioFolder()); none for a test profile.
    std::vector<std::filesystem::path> machineFolders;
    std::string environment;               // USDCC_STUDIO_CONFIG
    std::vector<std::string> commandLine;  // --studio-config
    bool required = false;                 // USDCC_STUDIO_CONFIG_REQUIRED: those two lists' configs
    // Where a URL config that says "keepCopy" is kept; none is kept when empty.
    std::filesystem::path copiesFolder;
    std::chrono::milliseconds timeout{5000};
    // What a relative path on the command line or in the variable is relative to.
    std::filesystem::path workingFolder;

    // The variables, and the machine's folder.
    static StudioOptions fromEnvironment();
};

// %PROGRAMDATA%\usdcc\studio.d, /Library/Application Support/usdcc/studio.d, /etc/usdcc/studio.d.
std::filesystem::path machineStudioFolder();

// USDCC_STUDIO_CONFIG's entries: split at ';', as ':' is part of a URL and of a Windows path.
std::vector<std::string> splitStudioList(const std::string& value);

// Finds and reads them all, in order, each config's includes after it. One that can't be
// read is in the list with its problem. A URL is fetched here: this blocks, for
// `options.timeout` each at most.
std::vector<LoadedStudioConfig> loadStudioConfigs(const StudioOptions& options);

struct StudioFolder {
    std::filesystem::path folder;
    std::string config;  // whose it is, as shown (StudioConfig::shownName())
};

struct StudioSetting {
    StudioValue value;
    std::string config;
};

struct StudioPlugin {
    std::string id;
    std::string config;
};

struct StudioVariable {
    std::string name;
    std::string value;  // as written, ${NAME} not yet replaced
    std::string config;
    int index = 0;      // of its config in Studio::configs
};

// One config, for Help > About and the log.
struct StudioInfo {
    std::string name;
    std::string label;
    std::string location;
    std::string origin;
    std::string problem;  // why it isn't used
    bool required = false;
    bool fromCopy = false;
    double checked = 0;
    std::string support;
    std::string message;

    bool used() const { return problem.empty(); }
    const std::string& shownName() const { return label.empty() ? name : label; }
};

// What the configs come to together (docs/done/STUDIO_CONFIG.md §4):
//   - a locked setting is the first config's that locks it;
//   - a default is the last config's, and a lock beats a default;
//   - lists are joined in order, without duplicates;
//   - single values (the default workspace, the asset environment) are the last config's.
struct Studio {
    std::vector<StudioInfo> configs;  // every one found, in order
    std::map<std::string, StudioSetting> locked;
    std::map<std::string, StudioSetting> defaults;
    std::vector<StudioFolder> pluginFolders;
    std::vector<StudioPlugin> requiredPlugins;
    std::vector<StudioFolder> startupScriptFolders;
    std::vector<StudioFolder> workspaceFolders;
    StudioPlugin defaultWorkspace;  // a workspace's id and whose choice it is
    std::vector<StudioFolder> validationFolders;
    std::vector<StudioFolder> themeFolders;
    // Each config's asset servers file, a read-only source under the config's name.
    std::vector<SourceEntry> assetSources;
    std::string assetsEnvironment;  // qualified ("studio-a/prod")
    std::vector<StudioVariable> env;  // in the order to set them
    // What was left out and why: a lock that lost to an earlier one, a relative folder of a
    // URL's config, a variable that can't be set.
    std::vector<std::string> warnings;

    bool empty() const { return configs.empty(); }
    // The config with that name or label, used or not.
    const StudioInfo* find(const std::string& nameOrLabel) const;
    // The required configs that aren't used, one line each; empty when none.
    std::vector<std::string> missingRequired() const;

    static Studio merge(const std::vector<LoadedStudioConfig>& configs);
};

// The process-wide one. Set once at the start, before anything else asks: reading it is
// safe from any thread after that.
const Studio& studio();
void setStudio(Studio studio);

// The variables to set, in order, with ${NAME} replaced. A config's values see the
// environment as it was before that config: `lookup` and what earlier configs set.
std::vector<std::pair<std::string, std::string>> studioEnvironment(
    const Studio& studio, const std::function<std::string(const std::string&)>& lookup);

// "${NAME}" in `value` replaced by lookup(NAME); "$${" is a literal "${".
std::string expandVariables(const std::string& value, const std::function<std::string(const std::string&)>& lookup);

}  // namespace usdcc::assets
