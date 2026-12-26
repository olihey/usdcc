// Studio configs (docs/done/STUDIO_CONFIG.md): reading one, finding several and the order they
// apply in, what they come to together, their environment variables, one fetched from a
// URL with and without a kept copy, and their asset servers as sources. Runs in
// usdcc_assets_tests; the URLs are a server inside the test program.
#include "test_harness.h"

#include "assets_test_server.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/paths.h"
#include "usdcc/assets/sources.h"
#include "usdcc/assets/studio_config.h"

#include <pxr/base/tf/setenv.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace usdcc::assets;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

namespace fs = std::filesystem;

// A folder of a test's own, gone with it; and no studio left set for the next test.
struct Scratch {
    fs::path root;
    Scratch() {
        static std::atomic<int> counter{0};
        root = fs::temp_directory_path() /
               ("usdcc-studio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(counter.fetch_add(1)));
        fs::create_directories(root);
    }
    ~Scratch() {
        setStudio(Studio());
        std::error_code error;
        fs::remove_all(root, error);
    }
    fs::path write(const std::string& name, const std::string& text) const {
        const fs::path file = root / name;
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        return file;
    }
    StudioOptions options() const {
        StudioOptions options;
        options.workingFolder = root;
        options.copiesFolder = root / "copies";
        options.timeout = std::chrono::milliseconds(30000);
        return options;
    }
};

std::vector<std::string> names(const std::vector<LoadedStudioConfig>& configs, bool usedOnly = true) {
    std::vector<std::string> list;
    for (const LoadedStudioConfig& config : configs) {
        if (!usedOnly || config.problem.empty()) list.push_back(config.config.name);
    }
    return list;
}

std::vector<std::string> folders(const std::vector<StudioFolder>& from, const fs::path& root) {
    std::vector<std::string> list;
    for (const StudioFolder& folder : from) list.push_back(toUtf8(folder.folder.lexically_relative(root)) + "@" + folder.config);
    return list;
}

int filesIn(const fs::path& folder) {
    int count = 0;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        (void)entry;
        ++count;
    }
    return count;
}

// Serves texts by their path, or 503 for everything while `down`.
struct ConfigServer {
    std::mutex mutex;
    std::map<std::string, std::string> files;
    bool down = false;
    usdcc::test::TestServer server{[this](const usdcc::test::ServerRequest& request) {
        std::lock_guard<std::mutex> lock(mutex);
        usdcc::test::ServerResponse response;
        const auto found = files.find(request.target);
        if (down) {
            response.code = 503;
        } else if (found == files.end()) {
            response.code = 404;
        } else {
            response.headers.push_back({"Content-Type", "application/json"});
            response.body = found->second;
        }
        return response;
    }};
    ConfigServer() { allowLoopbackSources(true); }
    ~ConfigServer() { allowLoopbackSources(false); }
    void serve(const std::string& path, const std::string& text) {
        std::lock_guard<std::mutex> lock(mutex);
        files[path] = text;
    }
    void setDown(bool value) {
        std::lock_guard<std::mutex> lock(mutex);
        down = value;
    }
    std::string url(const std::string& path) const { return server.url() + path; }
};

}  // namespace

USDCC_TEST(studio_config_parse) {
    const Result<StudioConfig> parsed = StudioConfig::parse(R"({
        "name": "studio-a", "label": "Studio A", "keepCopy": true, "keepCopyDays": 7,
        "info": { "support": "https://wiki.studio-a.example/usdcc", "message": "Ask #pipeline." },
        "settings": { "Color/config": "//nas/ocio/config.ocio", "Python/offline": true, "USD/threadLimit": 8,
                      "USD/pluginFolders": ["//nas/usd/a", "//nas/usd/b"] },
        "defaults": { "Appearance/uiScale": 125, "Navigation/zoomSpeed": 1.5 },
        "plugins": { "folders": ["plugins", "plugins"], "required": ["com.studio-a.pipeline"] },
        "scripts": { "startup": ["startup"] },
        "workspaces": { "folders": ["workspaces"], "default": "studio.layout" },
        "validation": { "folders": ["rules"] },
        "themes": { "folders": ["themes"] },
        "assets": { "config": "assets.json", "environment": "prod" },
        "env": { "VRAY_AUTH": "//nas/licences", "PATH": "//nas/bin;${PATH}" },
        "include": [ "shows/a.json", { "url": "https://studio-a.example/dept.json", "required": true } ],
        "somethingNewer": { "kept": "quiet" }
    })");
    CHECK(parsed.ok(), "a whole config parses, unknown keys and all: %s", parsed.message.c_str());
    if (!parsed.ok()) return;
    const StudioConfig& config = parsed.value;
    CHECK(config.name == "studio-a" && config.shownName() == "Studio A" && config.keepCopy && config.keepCopyDays == 7,
          "its name, label and copy rule");
    CHECK(config.support == "https://wiki.studio-a.example/usdcc" && config.message == "Ask #pipeline.", "its info");
    std::map<std::string, StudioValue> settings(config.settings.begin(), config.settings.end());
    CHECK(settings.size() == 4 && settings["Color/config"] == StudioValue(std::string("//nas/ocio/config.ocio")) &&
              settings["Python/offline"] == StudioValue(true) && settings["USD/threadLimit"] == StudioValue(8),
          "locked settings keep their types");
    CHECK(settings["USD/pluginFolders"] == StudioValue(std::string("//nas/usd/a;//nas/usd/b")), "a list is one folder list");
    std::map<std::string, StudioValue> defaults(config.defaults.begin(), config.defaults.end());
    CHECK(defaults["Appearance/uiScale"] == StudioValue(125) && defaults["Navigation/zoomSpeed"] == StudioValue(1.5), "defaults too");
    CHECK(config.pluginFolders == std::vector<std::string>({"plugins"}) &&
              config.requiredPlugins == std::vector<std::string>({"com.studio-a.pipeline"}),
          "plugin folders, once each, and the required plugins");
    CHECK(config.startupScriptFolders.size() == 1 && config.workspaceFolders.size() == 1 && config.defaultWorkspace == "studio.layout" &&
              config.validationFolders.size() == 1 && config.themeFolders.size() == 1,
          "the other folders, and the default workspace");
    CHECK(config.assetsConfig == "assets.json" && config.assetsEnvironment == "prod", "the asset servers");
    CHECK(config.env.size() == 2, "the variables");
    CHECK(config.includes.size() == 2 && config.includes[0].location == "shows/a.json" && !config.includes[0].required &&
              config.includes[1].location == "https://studio-a.example/dept.json" && config.includes[1].required,
          "includes, a required one among them");

    const Result<StudioConfig> empty = StudioConfig::parse("{}");
    CHECK(empty.ok() && empty.value.name.empty() && !empty.value.keepCopy, "an empty object is a config that does nothing");

    const Result<StudioConfig> broken = StudioConfig::parse(R"json({
        "name": "Studio A", "keepCopy": "yes", "settings": { "noGroup": 1, "A/b": { "x": 1 } },
        "plugins": { "folders": "plugins" }, "env": { "A": 1 }, "include": [ 5 ],
        "info": { "support": "javascript:alert(1)" }
    })json");
    CHECK(!broken.ok(), "one with mistakes isn't used");
    const auto says = [&broken](const char* text) { return broken.message.find(text) != std::string::npos; };
    CHECK(says("\"name\"") && says("\"keepCopy\"") && says("noGroup") && says("A/b") && says("\"folders\"") && says("\"env\"") &&
              says("\"include\"") && says("\"support\""),
          "and every mistake is said, one a line:\n%s", broken.message.c_str());
    CHECK(!StudioConfig::parse("[1, 2]").ok() && !StudioConfig::parse("{ not json").ok(), "nor what isn't a JSON object");
}

USDCC_TEST(studio_config_order_and_includes) {
    Scratch scratch;
    scratch.write("machine/20-b.json", R"({ "name": "machine-b" })");
    scratch.write("machine/10-a.json", R"({ "name": "machine-a", "include": ["../shared/facility.json"] })");
    scratch.write("machine/notes.txt", "not a config");
    scratch.write("shared/facility.json", R"({ "name": "facility", "include": ["../machine/10-a.json"] })");
    scratch.write("env/one.json", R"({ "include": [ { "path": "show.json" }, { "path": "gone.json", "required": true } ] })");
    scratch.write("env/show.json", R"({ "name": "show" })");
    scratch.write("env/two.json", R"({ "name": "show" })");
    scratch.write("cli.json", R"({ "name": "cli" })");
    scratch.write("broken.json", "{ nope");

    StudioOptions options = scratch.options();
    options.machineFolders = {scratch.root / "machine"};
    options.environment = " env/one.json ; " + toUtf8(scratch.root / "env/two.json") + ";;broken.json";
    options.commandLine = {"cli.json", "env/one.json"};
    const std::vector<LoadedStudioConfig> loaded = loadStudioConfigs(options);

    CHECK(names(loaded) == std::vector<std::string>({"machine-a", "facility", "machine-b", "one", "show", "cli"}),
          "the machine's in name order, then the variable's, then the command line's, includes after their config");
    CHECK(loaded.size() == 11, "and those that aren't used are listed too: %d", int(loaded.size()));
    const auto of = [&loaded](const std::string& ending) -> const LoadedStudioConfig* {
        const LoadedStudioConfig* last = nullptr;
        for (const LoadedStudioConfig& config : loaded) {
            if (config.location.size() >= ending.size() &&
                config.location.compare(config.location.size() - ending.size(), ending.size(), ending) == 0) {
                last = &config;
            }
        }
        return last;
    };
    CHECK(loaded[0].origin == toUtf8(scratch.root / "machine") && loaded[1].origin == "included by machine-a",
          "each says where it was found");
    CHECK(loaded[2].config.name == "10-a" && !loaded[2].problem.empty() && !loaded[2].required, "an include loop is read once");
    CHECK(loaded[4].config.name == "one" && loaded[4].origin == "USDCC_STUDIO_CONFIG" && loaded[4].problem.empty(),
          "a config with no name is named after its file");
    CHECK(of("env/one.json")->problem.find("twice") != std::string::npos, "and one listed twice is read once");
    const LoadedStudioConfig* gone = of("gone.json");
    CHECK(gone && !gone->problem.empty() && gone->required, "an include that isn't there is required when it says so");
    const LoadedStudioConfig* two = of("two.json");
    CHECK(two && two->problem.find("already named 'show'") != std::string::npos, "a second config of one name is refused");
    CHECK(of("broken.json") && of("broken.json")->problem.find("JSON") != std::string::npos, "one that isn't JSON says so");
    CHECK(of("cli.json")->origin == "--studio-config" && of("show.json")->origin == "included by one", "and the rest");

    const Studio studio = Studio::merge(loaded);
    CHECK(studio.configs.size() == loaded.size() && studio.missingRequired().size() == 1 &&
              studio.missingRequired().front().find("gone.json") != std::string::npos,
          "the required one that's missing is what keeps usdcc from starting");

    options.required = true;
    options.machineFolders.clear();
    options.environment = "nowhere.json";
    options.commandLine.clear();
    const Studio required = Studio::merge(loadStudioConfigs(options));
    CHECK(required.missingRequired().size() == 1, "USDCC_STUDIO_CONFIG_REQUIRED makes the listed ones required");

    CHECK(splitStudioList("a.json; https://x.example/b.json ;;C:\\c.json") ==
              std::vector<std::string>({"a.json", "https://x.example/b.json", "C:\\c.json"}),
          "the list is split at ';', which a URL and a drive letter don't have");
}

USDCC_TEST(studio_config_merge) {
    Scratch scratch;
    // Absolute on every platform: "/abs" has no drive on Windows, and would be relative there.
    const std::string absolute = toUtf8(scratch.root / "elsewhere" / "plugins");
    scratch.write("facility.json", R"({
        "name": "facility", "label": "Facility",
        "settings": { "Color/config": "facility.ocio", "Python/offline": true },
        "defaults": { "Appearance/uiScale": 110, "Appearance/theme": "Facility Dark" },
        "plugins": { "folders": ["plugins", ")" +
                                       absolute + R"("], "required": ["com.facility.pipeline"] },
        "scripts": { "startup": ["startup"] },
        "workspaces": { "folders": ["workspaces"], "default": "facility.layout" },
        "validation": { "folders": ["rules"] }, "themes": { "folders": ["themes"] },
        "assets": { "config": "assets.json", "environment": "prod" },
        "env": { "USDCC_STUDIO_CONFIG": "x", "BAD NAME": "x", "TOOLS": "/facility/tools" }
    })");
    scratch.write("show/show.json", R"({
        "name": "show",
        "settings": { "Color/config": "show.ocio", "Python/offline": true, "USD/threadLimit": 8 },
        "defaults": { "Appearance/uiScale": 125 },
        "plugins": { "folders": ["../plugins", "plugins"], "required": ["com.facility.pipeline", "com.show.tools"] },
        "workspaces": { "default": "show.layout" },
        "assets": { "config": "https://show.example/assets.json", "environment": "other/test" },
        "env": { "TOOLS": "/show/tools:${TOOLS}" }
    })");
    StudioOptions options = scratch.options();
    options.commandLine = {"facility.json", "show/show.json", "missing.json"};
    const Studio studio = Studio::merge(loadStudioConfigs(options));

    CHECK(studio.configs.size() == 3 && studio.configs[0].shownName() == "Facility" && !studio.configs[2].used(),
          "every config is listed, the one that's missing too");
    CHECK(std::get<std::string>(studio.locked.at("Color/config").value) == "facility.ocio" &&
              studio.locked.at("Color/config").config == "Facility",
          "a lock is the first config's");
    CHECK(studio.locked.count("USD/threadLimit") && studio.locked.at("USD/threadLimit").config == "show", "a later one adds its own");
    CHECK(studio.warnings.size() == 3, "the lock that lost and the two variables that can't be set are said: %d",
          int(studio.warnings.size()));
    bool lost = false;
    for (const std::string& warning : studio.warnings) lost = lost || warning.find("show locks Color/config") != std::string::npos;
    CHECK(lost, "the same value locked twice isn't a conflict, a different one is");
    CHECK(std::get<int>(studio.defaults.at("Appearance/uiScale").value) == 125 && studio.defaults.at("Appearance/uiScale").config == "show" &&
              studio.defaults.at("Appearance/theme").config == "Facility",
          "a default is the last config's");

    CHECK(folders(studio.pluginFolders, scratch.root) ==
              std::vector<std::string>({"plugins@Facility", "elsewhere/plugins@Facility", "show/plugins@show"}),
          "folders are relative to their config, joined in order, each once");
    CHECK(folders(studio.startupScriptFolders, scratch.root) == std::vector<std::string>({"startup@Facility"}) &&
              studio.workspaceFolders.size() == 1 && studio.validationFolders.size() == 1 && studio.themeFolders.size() == 1,
          "each kind in its own list");
    CHECK(studio.requiredPlugins.size() == 2 && studio.requiredPlugins[0].id == "com.facility.pipeline" &&
              studio.requiredPlugins[0].config == "Facility" && studio.requiredPlugins[1].config == "show",
          "required plugins once each, with who asked first");
    CHECK(studio.defaultWorkspace.id == "show.layout" && studio.defaultWorkspace.config == "show", "the default workspace is the last one's");

    CHECK(studio.assetSources.size() == 2 && studio.assetSources[0].alias == "facility" && studio.assetSources[0].studio &&
              studio.assetSources[0].path == toUtf8(scratch.root / "assets.json") && !studio.assetSources[0].keepCopy,
          "an asset servers file is a source named after its config, kept in no file");
    CHECK(studio.assetSources[1].url == "https://show.example/assets.json" && studio.assetsEnvironment == "other/test",
          "a URL stays one, and a qualified environment as written");
    StudioOptions only = scratch.options();
    only.commandLine = {"facility.json"};
    const Studio first = Studio::merge(loadStudioConfigs(only));
    CHECK(first.assetsEnvironment == "facility/prod", "an environment of its own file is named with the config");

    const auto variables = studioEnvironment(studio, [](const std::string& name) {
        return name == "TOOLS" ? std::string("/usr/tools") : std::string();
    });
    CHECK(variables.size() == 2 && variables[0] == std::make_pair(std::string("TOOLS"), std::string("/facility/tools")) &&
              variables[1].second == "/show/tools:/facility/tools",
          "a later config's variable sees what an earlier one set");
    CHECK(studio.find("Facility") && studio.find("facility") == studio.find("Facility") && !studio.find("nobody"),
          "a config is found by its label or its name");
}

USDCC_TEST(studio_config_variables) {
    const auto lookup = [](const std::string& name) { return name == "HOME" ? std::string("/home/me") : std::string(); };
    CHECK(expandVariables("${HOME}/bin:${NOPE}:x", lookup) == "/home/me/bin::x", "${NAME} is the variable, or nothing");
    CHECK(expandVariables("$${HOME} ${HOME", lookup) == "${HOME} ${HOME", "$${ is a literal, and an open one is left alone");

    // Within one config, every value sees the environment as it was before that config.
    Studio studio;
    studio.env = {{"A", "${B}-a", "one", 0}, {"B", "${A}-b", "one", 0}, {"A", "${A}+${B}", "two", 1}};
    const auto variables = studioEnvironment(studio, [](const std::string& name) { return name; });
    CHECK(variables.size() == 3 && variables[0].second == "B-a" && variables[1].second == "A-b" && variables[2].second == "B-a+A-b",
          "one config's variables don't depend on their order: %s, %s, %s", variables[0].second.c_str(),
          variables[1].second.c_str(), variables[2].second.c_str());
}

USDCC_TEST(studio_config_from_a_url) {
    Scratch scratch;
    ConfigServer server;
    const std::string absolute = toUtf8(scratch.root / "nas" / "plugins");
    server.serve("/usdcc/studio.json", R"({ "name": "studio-a", "settings": { "Python/offline": true },
        "plugins": { "folders": ["plugins", ")" +
                                           absolute + R"("] }, "assets": { "config": "assets.json" },
        "include": ["dept/lighting.json"] })");
    server.serve("/usdcc/dept/lighting.json", R"({ "name": "lighting" })");
    StudioOptions options = scratch.options();
    options.environment = server.url("/usdcc/studio.json");

    std::vector<LoadedStudioConfig> loaded = loadStudioConfigs(options);
    CHECK(names(loaded) == std::vector<std::string>({"studio-a", "lighting"}), "fetched, and its include beside it: %s",
          loaded.empty() ? "nothing" : loaded.front().problem.c_str());
    CHECK(loaded.size() == 2 && loaded[0].isUrl() && loaded[0].checked > 0 && !loaded[0].fromCopy &&
              loaded[1].location == server.url("/usdcc/dept/lighting.json"),
          "a relative include is a URL beside it");
    CHECK(filesIn(options.copiesFolder) == 0, "and nothing of it is written to disk");
    Studio studio = Studio::merge(loaded);
    CHECK(studio.pluginFolders.size() == 1 && toUtf8(studio.pluginFolders[0].folder) == absolute && studio.warnings.size() == 1,
          "a folder beside a URL can't be: it is left out, and said");
    CHECK(studio.assetSources.size() == 1 && studio.assetSources[0].url == server.url("/usdcc/assets.json") &&
              !studio.assetSources[0].keepCopy,
          "its asset servers file is a URL beside it, held in memory too");

    // Unreachable with no copy: not used, and usdcc doesn't start when it's required.
    server.setDown(true);
    options.required = true;
    loaded = loadStudioConfigs(options);
    CHECK(loaded.size() == 1 && !loaded[0].problem.empty(), "unreachable, with no copy, it isn't used: %s", loaded[0].problem.c_str());
    CHECK(Studio::merge(loaded).missingRequired().size() == 1, "which a required one doesn't allow");
    CHECK(filesIn(options.copiesFolder) == 0, "still nothing on disk");

    // A config that says keepCopy is kept, and used while the server can't be reached.
    server.setDown(false);
    server.serve("/usdcc/studio.json", R"({ "name": "studio-a", "keepCopy": true, "settings": { "Python/offline": true } })");
    loaded = loadStudioConfigs(options);
    CHECK(loaded.size() == 1 && loaded[0].problem.empty() && filesIn(options.copiesFolder) == 1, "with keepCopy there is a copy");
    server.setDown(true);
    loaded = loadStudioConfigs(options);
    CHECK(loaded.size() == 1 && loaded[0].problem.empty() && loaded[0].fromCopy && loaded[0].config.settings.size() == 1,
          "which is used while the URL can't be reached: %s", loaded[0].problem.c_str());
    studio = Studio::merge(loaded);
    CHECK(studio.missingRequired().empty() && studio.configs[0].fromCopy, "so a required one still starts");

    // What it serves is broken: the last good copy stands in.
    server.setDown(false);
    server.serve("/usdcc/studio.json", "{ not json");
    loaded = loadStudioConfigs(options);
    CHECK(loaded[0].problem.empty() && loaded[0].fromCopy, "a broken new version leaves the copy in use");

    // Once the config stops saying keepCopy, its copy goes.
    server.serve("/usdcc/studio.json", R"({ "name": "studio-a" })");
    loaded = loadStudioConfigs(options);
    CHECK(loaded[0].problem.empty() && !loaded[0].fromCopy && filesIn(options.copiesFolder) == 0, "without keepCopy the copy is removed");
    server.setDown(true);
    CHECK(!loadStudioConfigs(options)[0].problem.empty(), "and isn't there to fall back on");

    // A copy older than keepCopyDays isn't used.
    server.setDown(false);
    server.serve("/usdcc/studio.json", R"({ "name": "studio-a", "keepCopy": true, "keepCopyDays": 0.000001 })");
    CHECK(loadStudioConfigs(options)[0].problem.empty() && filesIn(options.copiesFolder) == 1, "kept again");
    server.setDown(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    loaded = loadStudioConfigs(options);
    CHECK(!loaded[0].problem.empty() && loaded[0].problem.find("too old") != std::string::npos && filesIn(options.copiesFolder) == 0,
          "a copy past its days is neither used nor kept: %s", loaded[0].problem.c_str());

    allowLoopbackSources(false);
    options.environment = "http://studio.example/studio.json";
    CHECK(loadStudioConfigs(options)[0].problem.find("https://") != std::string::npos, "and only https:// is fetched");
}

USDCC_TEST(studio_config_asset_sources) {
    Scratch scratch;
    scratch.write("studio/assets.json", R"({
        "environment": "prod",
        "endpoints": { "nas": { "scheme": "webdav", "url": "https://dav.studio-a.invalid/assets" } },
        "environments": { "prod": { "webdav": { "studio": ["nas"] } } }
    })");
    scratch.write("studio/studio.json", R"({ "name": "studio-a", "assets": { "config": "assets.json", "environment": "prod" } })");
    const fs::path personalFile = scratch.write("mine/assets.json", R"({
        "sources": [ { "alias": "studio-a", "path": "elsewhere.json" } ],
        "endpoints": { "home": { "scheme": "webdav", "url": "https://home.invalid" } },
        "environments": { "local": { "webdav": { "studio": ["home"] } } }
    })");
    StudioOptions options = scratch.options();
    options.commandLine = {"studio/studio.json"};
    setStudio(Studio::merge(loadStudioConfigs(options)));

    const Result<Config> personal = Config::load(personalFile);
    CHECK(personal.ok(), "the personal file parses: %s", personal.message.c_str());
    if (!personal.ok()) return;
    const std::vector<LoadedSource> sources = loadSources(personal.value, personalFile);
    CHECK(sources.size() == 2 && sources[0].entry.studio && sources[0].entry.alias == "studio-a" && sources[0].problem.empty(),
          "the studio's source comes first, without being in the personal file");
    CHECK(!sources[1].problem.empty() && sources[1].problem.find("studio config") != std::string::npos,
          "and a personal source can't take its name: %s", sources[1].problem.c_str());
    const Config merged = mergeSources(personal.value, sources);
    CHECK(merged.endpoints.count("studio-a/nas") && merged.environments.count("studio-a/prod") && merged.environments.count("local"),
          "its servers and environments are named with the config");
    CHECK(loadSources(personal.value, {}).size() == 1, "a source's own file gets none of them");
    CHECK(personal.value.toJson().find("dav.studio-a.invalid") == std::string::npos, "and nothing of it is saved with the personal file");

    // With no personal file at all, the studio's servers and its environment are what there is.
    TfSetenv("USDCC_ASSETS_CONFIG", toUtf8(scratch.root / "nobody/assets.json"));
    const Config alone = Config::loadDefault();
    CHECK(alone.endpoints.count("studio-a/nas") && alone.environment == "studio-a/prod",
          "a seat with no file of its own starts in the studio's environment: '%s'", alone.environment.c_str());
    // The user's own choice stays theirs.
    TfSetenv("USDCC_ASSETS_CONFIG", toUtf8(scratch.write("chosen/assets.json", R"({
        "environment": "local",
        "endpoints": { "home": { "scheme": "webdav", "url": "https://home.invalid" } },
        "environments": { "local": { "webdav": { "studio": ["home"] } } }
    })")));
    CHECK(Config::loadDefault().environment == "local", "and one that has chosen keeps its choice");
    TfUnsetenv("USDCC_ASSETS_CONFIG");

    setStudio(Studio());
    CHECK(loadSources(personal.value, personalFile).size() == 1, "without a studio config, only the file's own sources");
}

USDCC_TEST(studio_config_asset_source_in_memory) {
    Scratch scratch;
    ConfigServer server;
    server.serve("/assets.json", R"({
        "endpoints": { "nas": { "scheme": "webdav", "url": "https://dav.studio-a.invalid/assets" } },
        "environments": { "prod": { "webdav": { "studio": ["nas"] } } }
    })");
    TfSetenv("USDCC_ASSET_SOURCES", toUtf8(scratch.root / "source-copies"));
    setFetchSourcesAtLoad(false);

    SourceEntry entry;
    entry.alias = "studio-a";
    entry.url = server.url("/assets.json");
    entry.studio = true;
    entry.keepCopy = false;
    CHECK(refreshSource(entry, std::chrono::milliseconds(30000), true).what == Refreshed::Changed, "fetched");
    LoadedSource loaded = loadSource(entry, {});
    CHECK(loaded.problem.empty() && loaded.config.endpoints.count("nas"), "and in use: %s", loaded.problem.c_str());
    CHECK(filesIn(scratch.root / "source-copies") == 0, "with nothing of it on disk");
    forgetSourceCopy(entry);
    CHECK(!loadSource(entry, {}).problem.empty(), "forgotten, it is gone from memory too");

    // The same source kept in a file, then no longer: the file goes.
    entry.keepCopy = true;
    CHECK(refreshSource(entry, std::chrono::milliseconds(30000), true).what == Refreshed::Changed &&
              filesIn(scratch.root / "source-copies") == 1,
          "a kept one is a file, as before");
    entry.keepCopy = false;
    CHECK(refreshSource(entry, std::chrono::milliseconds(30000), true).what != Refreshed::Failed &&
              filesIn(scratch.root / "source-copies") == 0,
          "which is removed once the config stops saying keepCopy");
    forgetSourceCopy(entry);

    setFetchSourcesAtLoad(true);
    TfUnsetenv("USDCC_ASSET_SOURCES");
}
