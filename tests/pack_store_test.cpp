// The packs usdcc downloads (docs/in-progress/USD_PLUGINS.md §10): the store in the user's data
// folder, what a start does to it, and a pack found as a plugin. No network and no archive here:
// each test lays its packs out by hand.
#include "test_harness.h"

#include "usdcc/app/startup.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/scripting/in_use_marker.h"
#include "usdcc/scripting/pack_store.h"
#include "usdcc/scripting/plugin_manager.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/arnold_runtime.h"
#include "usdcc/usd/usd_environment.h"

#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QString>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using usdcc::scripting::comparePackVersions;
using usdcc::scripting::InstalledPack;
using usdcc::scripting::InUseMarker;
using usdcc::scripting::PackRecord;
using usdcc::scripting::PackStore;
using usdcc::scripting::PluginInfo;
using usdcc::scripting::PluginManager;
using usdcc::scripting::PluginState;

namespace {
constexpr const char* kVersion = "26.12.2";
constexpr const char* kPlatform = "test-x64";

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// A store in a folder of its own, and usdcc.ini out of the user's way.
struct Store {
    std::filesystem::path top;
    explicit Store(const std::string& name)
        : top(std::filesystem::temp_directory_path() /
              ("usdcc_packs_" + name + "_" + std::to_string(QCoreApplication::applicationPid()))) {
        std::error_code error;
        std::filesystem::remove_all(top, error);
        std::filesystem::create_directories(top / "app-lib");
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(usdcc::ui::userConfigFolder() + "/usdcc.ini");
    }
    ~Store() {
        QFile::remove(usdcc::ui::userConfigFolder() + "/usdcc.ini");
        QStandardPaths::setTestModeEnabled(false);
        std::error_code error;
        std::filesystem::remove_all(top, error);
    }
    PackStore::Options options(const std::string& version = kVersion) const {
        PackStore::Options options;
        options.root = top / "packs";
        options.version = version;
        options.platform = kPlatform;
        options.libraries = top / "app-lib";
        return options;
    }
    void write(const std::filesystem::path& file, const std::string& text) const {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    }
    // A pack as an install leaves it; `finished` false stops before the record.
    std::filesystem::path pack(const std::string& name, const std::string& version = kVersion, bool finished = true,
                               const std::string& usd = {}) const {
        const std::filesystem::path folder = PackStore(options(version)).folder() / name;
        write(folder / "usdcc-plugin.json", "{\"id\": \"org.usdcc.pack." + name + "\", \"name\": \"" + name +
                                                "\", \"version\": \"1.0\", \"api\": 1, \"usd\": [\"plugin/usd\"]}");
        write(folder / "plugin/usd/plugInfo.json", usd.empty() ? "{\"Plugins\": []}" : usd);
        if (finished) {
            PackRecord record;
            record.name = name;
            record.title = name;
            record.version = "1.0";
            record.usdcc = version;
            record.platform = kPlatform;
            record.content = "abc";
            PackStore::writeRecord(folder, record);
        }
        return folder;
    }
};

std::vector<std::string> names(const std::vector<InstalledPack>& packs) {
    std::vector<std::string> list;
    for (const InstalledPack& pack : packs) list.push_back(pack.record.name);
    return list;
}

const InstalledPack* find(const std::vector<InstalledPack>& packs, const std::string& name) {
    const auto found = std::find_if(packs.begin(), packs.end(), [&name](const InstalledPack& pack) { return pack.record.name == name; });
    return found == packs.end() ? nullptr : &*found;
}

// What was logged, to count the records that say something.
struct Collect : usdcc::core::LogSink {
    std::mutex mutex;
    std::vector<usdcc::core::LogRecord> records;
    void onRecord(const usdcc::core::LogRecord& record) override {
        std::lock_guard lock(mutex);
        records.push_back(record);
    }
    int count(const std::string& text) {
        std::lock_guard lock(mutex);
        int n = 0;
        for (const usdcc::core::LogRecord& record : records) {
            if (contains(record.message, text)) ++n;
        }
        return n;
    }
};
}  // namespace

USDCC_TEST(pack_versions_in_order) {
    CHECK(comparePackVersions("26.12.1", "26.12.2") == -1, "the counter");
    CHECK(comparePackVersions("26.12.10", "26.12.9") == 1, "as numbers, not text");
    CHECK(comparePackVersions("27.1.1", "26.12.9") == 1, "the year first");
    CHECK(comparePackVersions("26.12.1", "v26.12.1+build") == 0, "a leading v and a +suffix don't count");
    CHECK(comparePackVersions("26.12.1-beta.1", "26.12.1") == -1, "a beta comes before its release");
    CHECK(comparePackVersions("26.12.1-beta.2", "26.12.1-beta.10") == -1, "betas by number");
    CHECK(!comparePackVersions("26.12", "26.12.1"), "two numbers aren't a version");
    CHECK(!comparePackVersions("0.0.0-dev", "nonsense"), "nor is text");
}

USDCC_TEST(pack_store_lists_finished_packs) {
    Store sandbox("list");
    PackStore store(sandbox.options());
    CHECK(store.installed().empty(), "nothing in a store that isn't there yet");
    CHECK(store.folder().filename() == std::filesystem::path(std::string(kVersion) + "-" + kPlatform), "a folder per version and platform");

    sandbox.pack("beta");
    sandbox.pack("alpha");
    sandbox.pack("half", kVersion, false);
    sandbox.pack("other", "26.12.3");
    // A record that names another pack: a folder someone copied and renamed.
    const std::filesystem::path renamed = sandbox.pack("renamed");
    PackRecord wrong;
    wrong.name = "something-else";
    PackStore::writeRecord(renamed, wrong);

    CHECK(names(store.installed()) == (std::vector<std::string>{"alpha", "beta"}),
          "the finished packs of this version, by name; not one without its record, nor a renamed folder");
    CHECK(names(store.installed("26.12.3")) == std::vector<std::string>{"other"}, "another version's are its own");
    const std::optional<PackRecord> record = PackStore::readRecord(store.folder() / "alpha");
    CHECK(record && record->usdcc == kVersion && record->platform == kPlatform && record->content == "abc",
          "the record says what it was packed for and what is in it");
}

USDCC_TEST(pack_store_remembers_what_is_wanted) {
    Store sandbox("wanted");
    PackStore store(sandbox.options());
    CHECK(store.wanted().empty(), "nothing wanted at first");
    CHECK(store.setWanted("moonray", true) && store.setWanted("cycles", true) && store.setWanted("moonray", true),
          "packs are added, once each");
    CHECK(store.wanted() == (std::vector<std::string>{"cycles", "moonray"}), "and listed in order");
    CHECK(PackStore(sandbox.options("27.1.1")).wanted() == store.wanted(), "for every version: an update keeps them");
    CHECK(store.setWanted("cycles", false) && store.wanted() == std::vector<std::string>{"moonray"}, "and taken out again");
    CHECK(store.removed() == std::vector<std::string>{"cycles"}, "remembered as removed");
    CHECK(store.setWanted("cycles", true) && store.removed().empty() && store.wanted().size() == 2,
          "until it's installed again");
    CHECK(store.setWanted("moonray", false) && store.setWanted("moonray", false) &&
              store.removed() == std::vector<std::string>{"moonray"},
          "and removed once, however often");
    CHECK(PackStore(sandbox.options("27.1.1")).removed() == store.removed(), "for every version too");
    CHECK(!store.setWanted("../elsewhere", true) && !store.setWanted("", true) && !store.setWanted(".hidden", true),
          "a name is one folder's, nothing else");
}

USDCC_TEST(pack_store_prepares_packs) {
    Store sandbox("prepare");
    const std::filesystem::path good = sandbox.pack("good");
    const std::filesystem::path foreign = sandbox.pack("foreign");
    PackRecord other = *PackStore::readRecord(foreign);
    other.usdcc = "26.12.1";
    PackStore::writeRecord(foreign, other);
    sandbox.write(good / "bin/readme.txt", "");

    PackStore store(sandbox.options());
    const std::vector<InstalledPack> prepared = store.prepare();
    CHECK(names(prepared) == (std::vector<std::string>{"foreign", "good"}), "both are returned");
    CHECK(find(prepared, "good") && find(prepared, "good")->problem.empty(), "one made for this usdcc is loadable: %s",
          find(prepared, "good") ? find(prepared, "good")->problem.c_str() : "missing");
    CHECK(find(prepared, "foreign") && contains(find(prepared, "foreign")->problem, "26.12.1"),
          "one made for another usdcc isn't, and says which");
    CHECK(store.isInUseHere("good") && !store.isInUseHere("foreign"), "and only the first counts as loaded here");
    CHECK(std::filesystem::exists(good / ".in-use") && !std::filesystem::exists(foreign / ".in-use"), "which is marked in use");
#if defined(_WIN32)
    std::filesystem::path bin = good / "bin";
    bin.make_preferred();
    CHECK(qEnvironmentVariable("PATH").contains(QString::fromStdWString(bin.wstring()), Qt::CaseInsensitive),
          "Windows: its bin is on this process's PATH, where the libraries of its plugins find its DLLs");
    const QString before = qEnvironmentVariable("PATH");
    PackStore(sandbox.options()).prepare();
    CHECK(qEnvironmentVariable("PATH") == before, "once");
#else
    std::error_code error;
    CHECK(std::filesystem::is_symlink(good / "lib") && std::filesystem::read_symlink(good / "lib", error) == sandbox.top / "app-lib",
          "its lib is a link to the app's libraries, where its files' RUNPATHs lead");
    // The app somewhere else at the next start, as an AppImage is.
    std::filesystem::create_directories(sandbox.top / "moved-lib");
    PackStore::Options moved = sandbox.options();
    moved.libraries = sandbox.top / "moved-lib";
    PackStore second(moved);
    second.prepare();
    CHECK(std::filesystem::read_symlink(good / "lib", error) == sandbox.top / "app-lib",
          "while a usdcc uses the pack, the link stays where that one loads from");
#endif
}

#if !defined(_WIN32)
USDCC_TEST(pack_store_links_to_the_app_again) {
    Store sandbox("relink");
    const std::filesystem::path good = sandbox.pack("good");
    std::error_code error;
    { PackStore(sandbox.options()).prepare(); }
    std::filesystem::create_directories(sandbox.top / "moved-lib");
    PackStore::Options moved = sandbox.options();
    moved.libraries = sandbox.top / "moved-lib";
    PackStore store(moved);
    const std::vector<InstalledPack> prepared = store.prepare();
    CHECK(std::filesystem::read_symlink(good / "lib", error) == sandbox.top / "moved-lib",
          "with no usdcc using it, the link follows the app to where it is now");
    CHECK(find(prepared, "good") && find(prepared, "good")->problem.empty(), "and the pack is loadable");

    // Without the app's libraries there is nothing to link to, and the pack must not load.
    PackStore::Options none = sandbox.options();
    none.libraries = sandbox.top / "nowhere";
    const std::filesystem::path second = sandbox.pack("second");
    PackStore lost(none);
    const std::vector<InstalledPack> refused = lost.prepare();
    CHECK(find(refused, "second") && !find(refused, "second")->problem.empty(), "a pack whose link can't be made is refused");
    (void)second;
}
#endif

USDCC_TEST(pack_store_removes_packs_at_a_start) {
    Store sandbox("remove");
    const std::filesystem::path going = sandbox.pack("going");
    const std::filesystem::path held = sandbox.pack("held");
    const std::filesystem::path fresh = sandbox.pack("fresh");
    {
        PackStore store(sandbox.options());
        CHECK(store.markRemoved("going", true) && store.markRemoved("held", true), "packs are marked for removal");
        CHECK(!store.markRemoved("nothing", true), "not one that isn't there");
        CHECK(find(store.installed(), "going")->removed && !find(store.installed(), "fresh")->removed, "and listed as marked");
        CHECK(store.markRemoved("going", false) && !find(store.installed(), "going")->removed, "Keep takes the mark back");
        store.markRemoved("going", true);

        std::string error;
        CHECK(store.removeNow("fresh", &error) && !std::filesystem::exists(fresh), "one this usdcc hasn't loaded goes at once: %s",
              error.c_str());
    }
    {
        // Another usdcc still runs with `held`.
        const InUseMarker other(held);
        PackStore store(sandbox.options());
        const std::vector<InstalledPack> prepared = store.prepare();
        CHECK(!std::filesystem::exists(going), "a marked pack nothing uses is deleted at the start");
        CHECK(std::filesystem::exists(held) && find(prepared, "held") && find(prepared, "held")->removed,
              "one another usdcc uses stays, still marked");
        CHECK(!store.isInUseHere("held"), "and isn't loaded here");
        std::string error;
        CHECK(!store.removeNow("held", &error) && !error.empty(), "nor removed at once: %s", error.c_str());
    }
    {
        PackStore store(sandbox.options());
        store.prepare();
        CHECK(!std::filesystem::exists(held), "it goes at the start after that usdcc quit");
    }
    {
        const std::filesystem::path loaded = sandbox.pack("loaded");
        PackStore store(sandbox.options());
        store.prepare();
        std::string error;
        CHECK(!store.removeNow("loaded", &error) && std::filesystem::exists(loaded), "a pack this usdcc loaded can't go at once");
    }
}

USDCC_TEST(pack_store_removes_older_versions) {
    Store sandbox("versions");
    const std::filesystem::path older = sandbox.pack("a", "26.12.1");
    const std::filesystem::path inUse = sandbox.pack("b", "26.11.9");
    const std::filesystem::path newer = sandbox.pack("a", "26.12.3");
    const std::filesystem::path current = sandbox.pack("a");
    std::filesystem::create_directories(sandbox.top / "packs/.downloads");
    std::filesystem::create_directories(sandbox.top / "packs/26.12.1-other-platform/a");
    {
        const InUseMarker other(inUse);
        PackStore store(sandbox.options());
        store.prepare();
        CHECK(!std::filesystem::exists(older.parent_path()), "an older version's packs are deleted: the update left them behind");
        CHECK(std::filesystem::exists(inUse), "not while that version still runs");
        CHECK(std::filesystem::exists(newer), "a newer version's stay: fetched for an update not installed yet");
        CHECK(std::filesystem::exists(current), "and this version's");
        CHECK(std::filesystem::exists(sandbox.top / "packs/.downloads") &&
                  std::filesystem::exists(sandbox.top / "packs/26.12.1-other-platform/a"),
              "nothing else in the store is touched");
    }
    PackStore store(sandbox.options());
    store.prepare();
    CHECK(!std::filesystem::exists(inUse.parent_path()), "it goes once that version has quit");
}

// usdcc_node's store is the app's, in the app's data folder; tidying it is the app's too.
USDCC_TEST(pack_store_of_a_node_is_the_apps) {
    Store sandbox("node");
    const QString own = QCoreApplication::applicationName();
    QCoreApplication::setApplicationName(QStringLiteral("usdcc"));
    const PackStore::Options app = PackStore::defaultOptions();
    QCoreApplication::setApplicationName(QStringLiteral("usdcc-node"));
    const PackStore::Options node = PackStore::nodeOptions(QStringLiteral("usdcc"));
    CHECK(node.root == app.root, "the app's store: %s", node.root.string().c_str());
    CHECK(node.root != PackStore::defaultOptions().root, "not one in the node's own profile");
    CHECK(node.version == app.version && node.platform == app.platform && node.libraries == app.libraries, "for the same usdcc");
    CHECK(app.tidies && !node.tidies, "only the app tidies it");
    QCoreApplication::setApplicationName(own);

    const std::filesystem::path older = sandbox.pack("a", "26.12.1");
    const std::filesystem::path going = sandbox.pack("going");
    const std::filesystem::path kept = sandbox.pack("kept");
    PackStore::Options options = sandbox.options();
    options.tidies = false;
    PackStore store(options);
    store.markRemoved("going", true);
    const PluginManager::Options plugins = usdcc::app::pluginOptions({}, true, store);
    CHECK(std::filesystem::exists(older) && std::filesystem::exists(going), "nothing is deleted");
    CHECK(store.isInUseHere("kept") && !store.isInUseHere("going"), "a pack marked removed isn't loaded all the same");
    CHECK(plugins.packsRemoved.count("going") == 1, "which the plugin manager is told");
    CHECK(plugins.packsFolder == store.folder(), "the plugin manager looks in the store's folder");
    CHECK(std::count(plugins.folders.begin(), plugins.folders.end(), store.folder()) == 1, "once");
    CHECK(std::count(plugins.folders.begin(), plugins.folders.end(), PackStore(PackStore::defaultOptions()).folder()) == 0,
          "and not in the profile's");
}

#ifdef USDCC_NODE_EXE
// The program itself, with a pack in the app's test profile and none in the node's. The pack is
// for another usdcc: the warning says that it was found, and nothing of it is loaded.
USDCC_TEST(pack_of_the_app_is_found_by_the_node) {
    if (PackStore::platformName().empty()) return;
    Store sandbox("node_process");
    const QString profile = QStringLiteral("nodepacks-%1").arg(QCoreApplication::applicationPid());
    const QString appFolder = usdcc::ui::userDataFolder(QStringLiteral("usdcc-test-") + profile);
    const QString nodeFolder = usdcc::ui::userDataFolder(QStringLiteral("usdcc-node-test-") + profile);
    PackStore::Options options = PackStore::defaultOptions();
    options.root = usdcc::core::toPath(appFolder + QStringLiteral("/packs"));
    const std::filesystem::path pack = PackStore(options).folder() / "elsewhere";
    sandbox.write(pack / "usdcc-plugin.json", R"({"id": "org.usdcc.pack.elsewhere", "name": "Elsewhere", "version": "1.0", "api": 1})");
    PackRecord record;
    record.name = "elsewhere";
    record.usdcc = "1.2.3";
    record.platform = options.platform;
    PackStore::writeRecord(pack, record);

    QProcess node;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("USDCC_TEST_PROFILE"), profile);
    environment.insert(QStringLiteral("USDCC_LOG"), QStringLiteral("warning"));
    node.setProcessEnvironment(environment);
    node.setProcessChannelMode(QProcess::MergedChannels);
    node.start(QStringLiteral(USDCC_NODE_EXE), {QStringLiteral("renderers"), QStringLiteral("--no-gpu")});
    CHECK(node.waitForFinished(120000) && node.exitCode() == 0, "usdcc_node lists its renderers");
    const std::string output = node.readAll().toStdString();
    CHECK(contains(output, "It was made for usdcc 1.2.3"), "and found the app's pack: %s", output.c_str());
    CHECK(std::filesystem::exists(pack), "which it leaves alone");
    QDir(appFolder).removeRecursively();
    QDir(nodeFolder).removeRecursively();
    QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/usdcc-node-test-") + profile)
        .removeRecursively();
}
#endif

USDCC_TEST(pack_is_found_as_a_plugin) {
    Store sandbox("plugin");
    const char* usd = R"({"Plugins": [{"Name": "%1", "Type": "resource", "Root": ".", "ResourcePath": ".", "Info": {}}]})";
    const auto plugInfo = [usd](const char* name) { return QString::fromLatin1(usd).arg(QLatin1String(name)).toStdString(); };
    sandbox.pack("ready", kVersion, true, plugInfo("usdccTestPackReady"));
    sandbox.pack("half", kVersion, false, plugInfo("usdccTestPackHalf"));
    sandbox.pack("gone", kVersion, true, plugInfo("usdccTestPackGone"));
    sandbox.pack("broken", kVersion, true, plugInfo("usdccTestPackBroken"));

    PackStore store(sandbox.options());
    PluginManager::Options options;
    options.packsFolder = store.folder();
    options.folders = {store.folder()};
    options.packsRemoved = {"gone"};
    options.packsRefused = {{"broken", "Its libraries can't be found."}};
    PluginManager manager(options);
    manager.scan();

    const PluginInfo* ready = manager.find("org.usdcc.pack.ready");
    CHECK(ready && ready->pack && ready->state == PluginState::Ready, "a finished pack is a plugin, known as a pack");
    CHECK(PXR_NS::PlugRegistry::GetInstance().GetPluginWithName("usdccTestPackReady"), "whose USD folder is registered by scan()");
    CHECK(!manager.find("org.usdcc.pack.half") && !PXR_NS::PlugRegistry::GetInstance().GetPluginWithName("usdccTestPackHalf"),
          "one whose install didn't finish isn't there at all");
    CHECK(!manager.find("org.usdcc.pack.gone") && !PXR_NS::PlugRegistry::GetInstance().GetPluginWithName("usdccTestPackGone"),
          "nor one marked for removal");
    const PluginInfo* broken = manager.find("org.usdcc.pack.broken");
    CHECK(broken && broken->state == PluginState::Refused && contains(broken->reason, "libraries"),
          "one that couldn't be made loadable is listed, refused, with why");
    CHECK(!PXR_NS::PlugRegistry::GetInstance().GetPluginWithName("usdccTestPackBroken"), "and none of it is registered");

    // The same folders as an ordinary plugin folder: no pack.json is asked for.
    PluginManager::Options plain;
    plain.folders = {store.folder()};
    PluginManager ordinary(plain);
    ordinary.scan();
    CHECK(ordinary.find("org.usdcc.pack.half") && !ordinary.find("org.usdcc.pack.half")->pack,
          "only the packs folder is held to it");
}

// What a start asks before there is a plugin manager (PluginManager::turnedOff()): whether
// the scan to come leaves a pack off. The two have to agree.
USDCC_TEST(pack_turned_off_is_known_before_the_scan) {
    Store sandbox("off");
    const std::filesystem::path pack = sandbox.pack("quiet");
    const std::string id = "org.usdcc.pack.quiet";
    PackStore store(sandbox.options());
    PluginManager::Options options;
    options.packsFolder = store.folder();
    options.folders = {store.folder()};
    options.crashMarker = sandbox.top / "marker.txt";
    PluginManager::Options required = options;
    required.required = {{id, "Studio A"}};
    const auto scanned = [&id](const PluginManager::Options& with) {
        PluginManager manager(with);
        manager.scan();
        const PluginInfo* plugin = manager.find(id);
        return plugin ? plugin->state : PluginState::Refused;
    };

    CHECK(!PluginManager::turnedOff(options, pack), "a pack nobody turned off");
    PluginManager(options).setEnabled(id, false);
    CHECK(PluginManager::turnedOff(options, pack), "unticked in the Plugins panel: off at the next start");
    CHECK(!PluginManager::turnedOff(required, pack), "not one a studio config requires, which stays on");
    CHECK(scanned(options) == PluginState::Disabled && scanned(required) == PluginState::Ready, "as the scan has it, both ways");
    PluginManager(options).setEnabled(id, true);
    CHECK(!PluginManager::turnedOff(options, pack), "ticked again");

    // A start that ended while it was being activated: its marker is there until a scan reads it.
    sandbox.write(options.crashMarker, id);
    CHECK(PluginManager::turnedOff(options, pack) && PluginManager::turnedOff(required, pack),
          "a crash turns it off before the scan has said so, required or not");
    CHECK(std::filesystem::exists(options.crashMarker), "and the marker is left for the scan");
    CHECK(scanned(required) == PluginState::Disabled && !std::filesystem::exists(options.crashMarker), "which agrees");
    CHECK(PluginManager::turnedOff(options, pack) && PluginManager::turnedOff(required, pack), "and it stays off at the starts after");
    PluginManager(options).setEnabled(id, true);
    CHECK(!PluginManager::turnedOff(options, pack) && !PluginManager::turnedOff(required, pack), "until it is turned on again");

    sandbox.write(options.crashMarker, "org.usdcc.pack.other");
    CHECK(!PluginManager::turnedOff(options, pack), "another plugin's crash isn't this one's");
    std::filesystem::remove(options.crashMarker);
    CHECK(!PluginManager::turnedOff(options, sandbox.top / "nowhere"), "a folder with no manifest is no plugin that is off");
}

// The Arnold pack keeps its USD plugins in plugin/arnold, which the scan doesn't register: the
// start does (pluginOptions(), src/cpp/app/include/usdcc/app/startup.h), where Settings > Renderers
// names an Arnold folder, and only while the pack's row in View > Side Panels > Plugins is ticked.
// With a pack of no libraries and an Arnold folder with no Arnold in it: a pack that is tried shows
// as the warning that the folder has no Arnold core.
USDCC_TEST(pack_arnold_follows_its_plugins_checkbox) {
    Store sandbox("arnold");
    const std::filesystem::path pack = sandbox.pack("arnold");
    sandbox.write(pack / "plugin/arnold/plugInfo.json", R"({"Includes": ["*/resources/"]})");
    sandbox.write(pack / "usd-plugins/arnold.json", R"({"pack": "arnold", "version": "7.5.4.2"})");
    const std::string id = "org.usdcc.pack.arnold";
    std::filesystem::create_directories(sandbox.top / "arnold-sdk");
    usdcc::core::Settings settings;
    usdcc::usd::defineUsdEnvironmentSettings(settings);
    settings.setValue(usdcc::usd::kUsdArnoldFolderKey, (sandbox.top / "arnold-sdk").generic_string());
#if defined(_WIN32)
    const char* const coreName = "bin/ai.dll";
#elif defined(__APPLE__)
    const char* const coreName = "bin/libai.dylib";
#else
    const char* const coreName = "bin/libai.so";
#endif
    const char* const turnedOff = "The Arnold pack is turned off in View > Side Panels > Plugins";

    const auto sink = std::make_shared<Collect>();
    Collect& captured = *sink;
    usdcc::core::LogHub::instance().addSink(sink, false);
    // A start, as far as the plugin manager's options: USD's settings, then the packs.
    const auto start = [&sandbox, &settings] {
        usdcc::usd::applyUsdEnvironmentSettings(settings);
        PackStore store(sandbox.options());
        return usdcc::app::pluginOptions({}, true, store);
    };
    const std::filesystem::path usdRoot = usdcc::core::utf8Path(usdcc::usd::usdRootFolder());
    if (std::filesystem::is_regular_file(usdRoot / "plugin" / "arnold" / "plugInfo.json")) {
        // This OpenUSD has an Arnold pack of its own (a local build), which comes first and
        // is no plugin: the downloaded one is never asked, ticked or not.
        PluginManager(start()).setEnabled(id, false);
        start();
        CHECK(captured.count(turnedOff) == 0, "nothing waits for the downloaded pack, so nothing is said about it");
        PluginManager(start()).setEnabled(id, true);
    } else {
        const PluginManager::Options options = start();
        CHECK(!options.packsFolder.empty(), "this platform has a folder of packs");
        CHECK(captured.count(coreName) == 1 && captured.count(turnedOff) == 0, "ticked: the pack is tried");

        PluginManager(options).setEnabled(id, false);
        start();
        CHECK(captured.count(coreName) == 1, "unticked: nothing of the pack is tried at the next start");
        CHECK(captured.count(turnedOff) == 1, "and the log says why Arnold is off");
        CHECK(captured.count("no Arnold plugins") == 0, "not that there are no plugins: they are there, turned off");
        const bool asInformation = std::all_of(captured.records.begin(), captured.records.end(), [turnedOff](const usdcc::core::LogRecord& record) {
            return !contains(record.message, turnedOff) || record.level == usdcc::core::LogLevel::Info;
        });
        CHECK(asInformation, "as information, not a warning");

        PluginManager(options).setEnabled(id, true);
        start();
        CHECK(captured.count(coreName) == 2 && captured.count(turnedOff) == 1, "ticked again: tried again");
    }
    usdcc::core::LogHub::instance().removeSink(sink.get());
    // Nothing is left waiting for a later test's start.
    usdcc::core::Settings none;
    usdcc::usd::defineUsdEnvironmentSettings(none);
    usdcc::usd::applyUsdEnvironmentSettings(none);
    usdcc::usd::enableArnoldPack("");
}

// RenderMan's pack keeps its plugins in plugin/prman, as Arnold's in plugin/arnold, and
// goes the same way: tried where Settings > Renderers names a RenderMan folder and its
// row in View > Side Panels > Plugins is ticked. With a RenderMan folder with no
// RenderMan in it, a pack that is tried shows as the warning that it has no libprman.
USDCC_TEST(pack_renderman_follows_its_plugins_checkbox) {
    Store sandbox("prman");
    const std::filesystem::path pack = sandbox.pack("prman");
    sandbox.write(pack / "plugin/prman/plugInfo.json", R"({"Includes": ["plugin/usd/*/resources/"]})");
    sandbox.write(pack / "usd-plugins/prman.json", R"({"pack": "prman", "version": "OpenUSD 26.11 for RenderMan 28"})");
    const std::string id = "org.usdcc.pack.prman";
    std::filesystem::create_directories(sandbox.top / "renderman");
    usdcc::core::Settings settings;
    usdcc::usd::defineUsdEnvironmentSettings(settings);
    settings.setValue(usdcc::usd::kUsdRenderManFolderKey, (sandbox.top / "renderman").generic_string());
#if defined(_WIN32)
    const char* const library = "lib/libprman.dll";
#elif defined(__APPLE__)
    const char* const library = "lib/libprman.dylib";
#else
    const char* const library = "lib/libprman.so";
#endif
    const char* const turnedOff = "The RenderMan pack is turned off in View > Side Panels > Plugins";

    const auto sink = std::make_shared<Collect>();
    Collect& captured = *sink;
    usdcc::core::LogHub::instance().addSink(sink, false);
    const auto start = [&sandbox, &settings] {
        usdcc::usd::applyUsdEnvironmentSettings(settings);
        PackStore store(sandbox.options());
        return usdcc::app::pluginOptions({}, true, store);
    };
    const std::filesystem::path usdRoot = usdcc::core::utf8Path(usdcc::usd::usdRootFolder());
    if (std::filesystem::is_regular_file(usdRoot / "plugin" / "prman" / "plugInfo.json")) {
        // A pack beside OpenUSD (a local build) comes first: the downloaded one isn't asked.
        PluginManager(start()).setEnabled(id, false);
        start();
        CHECK(captured.count(turnedOff) == 0, "nothing waits for the downloaded pack, so nothing is said about it");
        PluginManager(start()).setEnabled(id, true);
    } else {
        const PluginManager::Options options = start();
        CHECK(captured.count(library) == 1 && captured.count(turnedOff) == 0, "ticked: the pack is tried");
        CHECK(captured.count("no RenderMan plugins") == 0, "not said to be missing: the downloaded pack has them");

        PluginManager(options).setEnabled(id, false);
        start();
        CHECK(captured.count(library) == 1, "unticked: nothing of the pack is tried at the next start");
        CHECK(captured.count(turnedOff) == 1, "and the log says why RenderMan is off");

        PluginManager(options).setEnabled(id, true);
        start();
        CHECK(captured.count(library) == 2 && captured.count(turnedOff) == 1, "ticked again: tried again");
    }
    usdcc::core::LogHub::instance().removeSink(sink.get());
    usdcc::core::Settings none;
    usdcc::usd::defineUsdEnvironmentSettings(none);
    usdcc::usd::applyUsdEnvironmentSettings(none);
    usdcc::usd::enableRenderManPack("");
}

USDCC_TEST(pack_folder_is_in_the_default_search_order) {
    Store sandbox("order");
    const PluginManager::Options options = PluginManager::defaultOptions({}, true);
    const auto position = [&options](const std::filesystem::path& folder) {
        return int(std::find(options.folders.begin(), options.folders.end(), folder) - options.folders.begin());
    };
    CHECK(!options.packsFolder.empty(), "this platform has a folder of packs");
    CHECK(options.packsFolder == PackStore(PackStore::defaultOptions()).folder(), "the store's, for this version");
    CHECK(position(PluginManager::userFolder()) < position(options.packsFolder) &&
              position(options.packsFolder) < position(PluginManager::shippedFolder()),
          "after the user's own plugins, before the shipped ones");
}
