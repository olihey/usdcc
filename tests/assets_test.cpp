// usdcc_assets (docs/in-progress/REMOTE_ASSETS.md): asset paths, the configuration, contexts,
// stacks and their overlay rules, the disk cache, and CachingResolver through
// OpenUSD itself, on the fake:// protocol (assets_fake_protocol.cpp) with a
// transport over folders on disk. No network. Runs in usdcc_assets_tests.
#include "test_harness.h"
#include "assets_memory_store.h"

#include "usdcc/assets/activity.h"
#include "usdcc/assets/config.h"
#include "usdcc/assets/config_editor.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/credentials.h"
#include "usdcc/assets/logins.h"
#include "usdcc/assets/disk_cache.h"
#include "usdcc/assets/hash.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/no_wait.h"
#include "usdcc/assets/paths.h"
#include "usdcc/assets/server_calls.h"
#include "usdcc/assets/sources.h"
#include "usdcc/assets/transport.h"
#include "usdcc/assets/uri.h"
#include "usdcc/assets/versioning.h"

#include <pxr/base/tf/getenv.h>
#include <pxr/base/tf/setenv.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/assetInfo.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContext.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/ar/resolverScopedCache.h>
#include <pxr/usd/ar/timestamp.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace usdcc::assets;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

namespace fs = std::filesystem;

std::string readFile(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

void writeFile(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

// A server is a folder: an endpoint's URL is its path. With switches for what a real
// one does wrong, and counters for what was asked of it.
class FakeTransport : public Transport {
public:
    std::atomic<int> lists{0};
    std::atomic<int> stats{0};
    std::atomic<int> fetches{0};
    std::atomic<bool> canList{true};
    std::atomic<int> fetchDelayMs{0};
    std::atomic<int> listDelayMs{0};
    // A server's own operations and what the user may do (docs/done/ASSET_PATH_ACTIONS.md §6).
    std::atomic<int> rightsAsked{0};
    std::atomic<int> rightsDelayMs{0};
    std::string lastCall;  // "<endpoint id> <operation> <path> <json>"

    void setUnreachable(const std::string& endpointId, bool unreachable) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (unreachable) {
            m_unreachable.insert(endpointId);
        } else {
            m_unreachable.erase(endpointId);
        }
    }

    Result<Entry> stat(const Endpoint& endpoint, const std::string& path, Cancel&) override {
        ++stats;
        if (isUnreachable(endpoint)) return Result<Entry>::failure(Status::Unreachable, "the test says so");
        const fs::path file = fromUtf8(endpoint.url + path);
        std::error_code error;
        if (!fs::exists(file, error)) return Result<Entry>::failure(Status::Missing);
        return Result<Entry>::success(entryOf(file));
    }

    Result<std::vector<Entry>> list(const Endpoint& endpoint, const std::string& folder, Cancel& cancel) override {
        if (!canList) return Transport::list(endpoint, folder, cancel);
        ++lists;
        if (listDelayMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(listDelayMs.load()));
        using Listed = Result<std::vector<Entry>>;
        if (isUnreachable(endpoint)) return Listed::failure(Status::Unreachable, "the test says so");
        const fs::path directory = fromUtf8(endpoint.url + folder);
        std::error_code error;
        if (!fs::is_directory(directory, error)) return Listed::failure(Status::Missing);
        std::vector<Entry> entries;
        for (const fs::directory_entry& each : fs::directory_iterator(directory, error)) entries.push_back(entryOf(each.path()));
        return Listed::success(std::move(entries));
    }

    Result<Entry> fetch(const Endpoint& endpoint, const std::string& path, const fs::path& into, const std::string&,
                        Progress&, Cancel&) override {
        ++fetches;
        if (isUnreachable(endpoint)) return Result<Entry>::failure(Status::Unreachable, "the test says so");
        if (fetchDelayMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(fetchDelayMs.load()));
        const fs::path file = fromUtf8(endpoint.url + path);
        std::error_code error;
        fs::copy_file(file, into, fs::copy_options::overwrite_existing, error);
        if (error) return Result<Entry>::failure(Status::Missing, error.message());
        return Result<Entry>::success(entryOf(file));
    }

    // "echo" answers with what it was given, "refuse" is NotAllowed.
    Result<std::string> call(const Endpoint& endpoint, const std::string& path, const std::string& operation,
                             const std::string& json, Cancel& cancel) override {
        if (isUnreachable(endpoint)) return Result<std::string>::failure(Status::Unreachable, "the test says so");
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            lastCall = endpoint.id + " " + operation + " " + path + " " + json;
        }
        if (operation == "echo") return Result<std::string>::success("{\"got\": " + json + "}");
        if (operation == "refuse") return Result<std::string>::failure(Status::NotAllowed, "you may not");
        return Transport::call(endpoint, path, operation, json, cancel);
    }
    std::vector<std::string> operations() const override { return {"echo", "refuse"}; }
    // PROD's users may read and move labels; TEST doesn't say.
    Result<std::set<std::string>> rights(const Endpoint& endpoint, Cancel& cancel) override {
        ++rightsAsked;
        if (rightsDelayMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(rightsDelayMs.load()));
        if (isUnreachable(endpoint)) return Result<std::set<std::string>>::failure(Status::Unreachable, "the test says so");
        if (endpoint.id == "prod") return Result<std::set<std::string>>::success({"read", "move_labels"});
        return Transport::rights(endpoint, cancel);
    }
    std::string called() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return lastCall;
    }

private:
    bool isUnreachable(const Endpoint& endpoint) {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_unreachable.count(endpoint.id) > 0;
    }

    static Entry entryOf(const fs::path& file) {
        Entry entry;
        entry.name = toUtf8(file.filename());
        std::error_code error;
        entry.isFolder = fs::is_directory(file, error);
        if (!entry.isFolder) {
            entry.size = fs::file_size(file, error);
            // The content's hash: two writes within one tick of the file time still differ.
            entry.etag = stableHash(readFile(file), 16);
        }
        // Whole seconds, as HTTP's Last-Modified has.
        entry.modified = 1700000000.0;
        return entry;
    }

    std::mutex m_mutex;
    std::set<std::string> m_unreachable;
};

FakeTransport& transport() {
    static const std::shared_ptr<FakeTransport> instance = []() {
        auto made = std::make_shared<FakeTransport>();
        registerTransport("fake", made);
        return made;
    }();
    return *instance;
}

// Two servers, PROD and TEST, with a shot whose model TEST overrides:
//   prod/shots/shot.usda   references ../chars/hero.usda
//   prod/chars/hero.usda   origin "prod", sublayer ./geo.usda, asset ./tex.txt
//   test/chars/hero.usda   the same, origin "test"
//   prod/chars/geo.usda    only on PROD
//   prod/chars/tex.txt, test/chars/tex.txt
struct Fixture {
    fs::path root;
    Config config;

    explicit Fixture(bool testIsOptional = false) {
        static std::atomic<int> counter{0};
        root = fs::temp_directory_path() /
               ("usdcc-assets-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(counter.fetch_add(1)));
        fs::create_directories(root);

        writeFile(root / "prod/shots/shot.usda",
                  "#usda 1.0\n(\n    defaultPrim = \"Shot\"\n)\n\n"
                  "def Xform \"Shot\"\n{\n    def \"Hero\" (\n        references = @../chars/hero.usda@\n    )\n    {\n    }\n}\n");
        const std::string hero =
            "#usda 1.0\n(\n    defaultPrim = \"Hero\"\n    subLayers = [\n        @./geo.usda@\n    ]\n)\n\n"
            "def Xform \"Hero\"\n{\n    custom string origin = \"ORIGIN\"\n    custom asset tex = @./tex.txt@\n}\n";
        std::string prodHero = hero;
        prodHero.replace(prodHero.find("ORIGIN"), 6, "prod");
        std::string testHero = hero;
        testHero.replace(testHero.find("ORIGIN"), 6, "test");
        writeFile(root / "prod/chars/hero.usda", prodHero);
        writeFile(root / "test/chars/hero.usda", testHero);
        writeFile(root / "prod/chars/geo.usda",
                  "#usda 1.0\n\nover \"Hero\"\n{\n    def Cube \"Geo\"\n    {\n        custom string geoOrigin = \"prod\"\n    }\n}\n");
        writeFile(root / "prod/chars/tex.txt", "prod texture");
        writeFile(root / "test/chars/tex.txt", "test texture");

        Endpoint prod;
        prod.id = "prod";
        prod.scheme = "fake";
        prod.url = toUtf8(root / "prod");
        prod.readOnly = true;
        Endpoint test;
        test.id = "test";
        test.scheme = "fake";
        test.url = toUtf8(root / "test");
        test.optional = testIsOptional;
        config.environment = "prod";
        config.endpoints["prod"] = prod;
        config.endpoints["test"] = test;
        config.environments["prod"]["fake"]["studio"] = {"prod"};
        config.environments["test"]["fake"]["studio"] = {"test", "prod"};

        FakeTransport& fake = transport();
        fake.canList = true;
        fake.fetchDelayMs = 0;
        fake.listDelayMs = 0;
        fake.setUnreachable("test", false);
        fake.setUnreachable("prod", false);
        setDefaultConfig(config);
        DiskCache::setSharedRoot(root / "cache");
        // Nothing remembered between calls unless a test asks for it.
        setLookupLifetime(std::chrono::milliseconds(0));
        forgetLookups();
    }

    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    ArResolverContext context(const std::string& environment) const { return ArResolverContext(Context(config, environment)); }
};

std::string stringAttribute(const UsdStageRefPtr& stage, const char* prim, const char* attribute) {
    std::string value;
    if (const UsdPrim found = stage->GetPrimAtPath(SdfPath(prim))) found.GetAttribute(TfToken(attribute)).Get(&value);
    return value;
}

std::string contentOf(const std::shared_ptr<ArAsset>& asset) {
    if (!asset) return "<not opened>";
    const std::shared_ptr<const char> buffer = asset->GetBuffer();
    return buffer ? std::string(buffer.get(), asset->GetSize()) : std::string();
}

// The copies of a file named `stem` the cache holds: their names are hashes, so by
// the path in their records.
int cachedVersions(const fs::path& cache, const std::string& stem) {
    int count = 0;
    std::error_code error;
    for (const fs::directory_entry& each : fs::recursive_directory_iterator(cache, error)) {
        if (each.path().extension() != ".meta") continue;
        fs::path version = each.path();
        version.replace_extension();
        if (fs::exists(version) && readFile(each.path()).find("/" + stem + ".") != std::string::npos) ++count;
    }
    return count;
}

}  // namespace

// --- Asset paths ----------------------------------------------------------------------

USDCC_TEST(assets_uri_parses_and_normalizes) {
    Uri uri;
    CHECK(parseUri("WebDAV://Studio/chars/./hero/../hero/hero.usd", &uri), "a logical path parses");
    CHECK(uri.scheme == "webdav" && uri.name == "studio", "scheme and name are lowercased: %s %s", uri.scheme.c_str(),
          uri.name.c_str());
    CHECK(uri.path == "/chars/hero/hero.usd", "dots are collapsed: %s", uri.path.c_str());
    CHECK(uri.stackId.empty() && uri.logical() == "webdav://studio/chars/hero/hero.usd", "logical: %s", uri.logical().c_str());
    CHECK(uri.folder() == "/chars/hero" && uri.fileName() == "hero.usd", "folder and file name");

    CHECK(parseUri("webdav://studio~7c21//a//b.usd", &uri) && uri.stackId == "7c21" && uri.path == "/a/b.usd",
          "a resolved path carries its stack id, slashes deduplicated: %s", uri.path.c_str());
    CHECK(uri.withStack("p0d0") == "webdav://studio~p0d0/a/b.usd" && uri.logical() == "webdav://studio/a/b.usd",
          "with and without an id");
    CHECK(parseUri("webdav://studio/top.usd", &uri) && uri.folder() == "/", "a file at the root is in /");

    CHECK(parseUri("webdav://studio/a%20b/%41%2fc.usd", &uri) && uri.path == "/a%20b/A%2Fc.usd",
          "percent-encoding is made canonical: %s", uri.path.c_str());

    std::string why;
    CHECK(!parseUri("webdav:///chars/hero.usd", &uri, &why) && !why.empty(), "no name is an error: %s", why.c_str());
    CHECK(!parseUri("webdav://Stu dio/x.usd", &uri, &why), "a name with a space is refused");
    CHECK(!parseUri("webdav://studio/../x.usd", &uri, &why), "a path above the root is refused: %s", why.c_str());
    CHECK(!parseUri("webdav://studio/x.usd?v=2", &uri, &why), "a query string is refused: %s", why.c_str());
    CHECK(!parseUri("chars/hero.usd", &uri, &why), "a relative path isn't a URI");
}

USDCC_TEST(assets_uri_anchors_to_a_logical_path) {
    Uri anchor;
    Uri result;
    CHECK(parseUri("webdav://studio~7c21/shots/s010/shot.usd", &anchor), "the anchor is a resolved path");
    CHECK(anchorPath(anchor, "../../chars/hero.usd", &result) && result.logical() == "webdav://studio/chars/hero.usd",
          "anchored: %s", result.logical().c_str());
    CHECK(result.stackId.empty(), "and without the anchor's stack id");
    CHECK(anchorPath(anchor, "./tex/a.png", &result) && result.path == "/shots/s010/tex/a.png", "a sibling folder");
    CHECK(!anchorPath(anchor, "../../../x.usd", &result), "not above the root");
    CHECK(stableHash("abc", 8) == stableHash("abc", 8) && stableHash("abc", 8) != stableHash("abd", 8) &&
              stableHash("abc", 8).size() == 8,
          "a stable hash of the asked length");
}

// --- Configuration and contexts ----------------------------------------------------------

USDCC_TEST(assets_config_parses) {
    const Result<Config> parsed = Config::parse(R"({
        "environment": "prod",
        "endpoints": {
            "prod": { "scheme": "webdav", "url": "https://dav.studio.local/assets/", "credential": "studio-dav",
                      "readOnly": true, "mirrors": ["https://dav2.studio.local/assets"] },
            "test": { "scheme": "webdav", "url": "https://dav-test.studio.local/assets", "optional": true }
        },
        "environments": {
            "prod": { "webdav": { "studio": ["prod"] } },
            "test": { "webdav": { "studio": ["test", "prod"] } }
        }
    })");
    CHECK(parsed.ok(), "a valid configuration parses: %s", parsed.message.c_str());
    const Config& config = parsed.value;
    CHECK(config.environment == "prod" && config.endpoints.size() == 2, "its environment and endpoints");
    const Endpoint& prod = config.endpoints.at("prod");
    CHECK(prod.url == "https://dav.studio.local/assets" && prod.readOnly && prod.credential == "studio-dav" &&
              prod.mirrors.size() == 1,
          "an endpoint, its URL without the trailing slash: %s", prod.url.c_str());
    CHECK(config.endpoints.at("test").optional && !config.endpoints.at("test").readOnly, "flags default to off");
    CHECK(config.environments.at("test").at("webdav").at("studio") == std::vector<std::string>({"test", "prod"}),
          "a stack, top first");
}

USDCC_TEST(assets_config_says_what_is_wrong) {
    const Result<Config> broken = Config::parse(R"({
        "environment": "nowhere",
        "endpoints": {
            "prod": { "scheme": "webdav" },
            "bucket": { "scheme": "s3", "url": "https://bucket.example.com" }
        },
        "environments": {
            "prod": { "webdav": { "Studio": ["prod"], "lib": ["gone"], "mixed": ["bucket"] } }
        }
    })");
    CHECK(!broken.ok(), "a broken configuration is refused");
    const std::string& message = broken.message;
    CHECK(message.find("no \"url\"") != std::string::npos, "an endpoint without a URL: %s", message.c_str());
    CHECK(message.find("'gone'") != std::string::npos, "a stack naming an endpoint that isn't there");
    CHECK(message.find("one protocol") != std::string::npos, "a stack mixing protocols");
    CHECK(message.find("lowercase") != std::string::npos, "a name in capitals");
    CHECK(message.find("'nowhere'") != std::string::npos, "a default environment that isn't there");
    CHECK(!Config::parse("[1, 2").ok() && !Config::parse("[]").ok(), "and text that isn't a JSON object");
}

// --- Writing the configuration, and the Asset Servers editor's model (§10.1) -------------

namespace {
const char* kEditableConfig = R"({
    "environment": "prod",
    "futureKey": { "kept": [1, 2, 3] },
    "http": { "hosts": { "assets.example.com": { "credential": "web", "insecure": true, "note": "kept" } },
              "allow": ["*.studio.local"], "proxy": "kept" },
    "s3": { "allow": ["studio-*"] },
    "endpoints": {
        "prod": { "scheme": "webdav", "url": "https://dav.studio.local/assets", "credential": "studio-dav",
                  "readOnly": true, "mirrors": ["https://dav2.studio.local/assets"], "extra": { "deep": true } },
        "test": { "scheme": "webdav", "url": "https://dav-test.studio.local/assets" },
        "bucket": { "scheme": "s3", "url": "https://minio.studio.local/assets", "region": "eu-central-1",
                    "bucketInHost": false, "retries": 3 }
    },
    "environments": {
        "prod": { "webdav": { "studio": ["prod"] }, "s3": { "lib": ["bucket"] } },
        "test": { "webdav": { "studio": ["test", "prod"] } }
    }
})";
}  // namespace

USDCC_TEST(assets_config_writes_what_it_read) {
    const Result<Config> parsed = Config::parse(kEditableConfig);
    CHECK(parsed.ok(), "the sample parses: %s", parsed.message.c_str());
    const std::string written = parsed.value.toJson();
    const Result<Config> again = Config::parse(written);
    CHECK(again.ok(), "what it writes parses again: %s", again.message.c_str());
    CHECK(again.value.toJson() == written, "and writes the same text a second time");
    CHECK(written.find("\"futureKey\"") != std::string::npos && written.find("\"proxy\"") != std::string::npos &&
              written.find("\"note\"") != std::string::npos && written.find("\"deep\"") != std::string::npos,
          "keys it doesn't know stay, at every level:\n%s", written.c_str());
    const Endpoint& bucket = again.value.endpoints.at("bucket");
    CHECK(bucket.options.at("region") == "eu-central-1" && bucket.options.at("bucketInHost") == "false" &&
              bucket.options.at("retries") == "3",
          "an S3 endpoint's own keys come back as they were");
    CHECK(written.find("\"bucketInHost\": false") != std::string::npos &&
              written.find("\"retries\": 3") != std::string::npos,
          "with their JSON types:\n%s", written.c_str());
    CHECK(written.find("\n    ") != std::string::npos, "indented, as a person would edit it");

    Config edited = parsed.value;
    edited.endpoints.at("bucket").options["region"] = "us-east-1";
    edited.endpoints.at("bucket").options["bucketInHost"] = "true";
    edited.endpoints.at("test").readOnly = true;
    const std::string changed = edited.toJson();
    CHECK(changed.find("\"region\": \"us-east-1\"") != std::string::npos &&
              changed.find("\"bucketInHost\": true") != std::string::npos,
          "a changed option is written, a flag as a bool:\n%s", changed.c_str());
    const Result<Config> reread = Config::parse(changed);
    CHECK(reread.ok() && reread.value.endpoints.at("test").readOnly, "and a changed flag is read back");

    Config fresh;
    Endpoint endpoint;
    endpoint.id = "dav";
    endpoint.scheme = "webdav";
    endpoint.url = "http://127.0.0.1:5000";
    fresh.endpoints["dav"] = endpoint;
    fresh.environments["prod"]["webdav"]["studio"] = {"dav"};
    const Result<Config> fromNothing = Config::parse(fresh.toJson());
    CHECK(fromNothing.ok() && fromNothing.value.endpoints.at("dav").url == endpoint.url,
          "a configuration made from nothing writes a file that reads back: %s", fresh.toJson().c_str());
}

USDCC_TEST(assets_config_editor_edits_servers_and_stacks) {
    const Result<Config> parsed = Config::parse(kEditableConfig);
    ConfigEditor editor(parsed.value);
    CHECK(!editor.modified() && editor.problems().empty(), "unchanged, and nothing wrong");

    Endpoint extra;
    extra.id = "prod";
    extra.scheme = "webdav";
    extra.url = "https://x";
    CHECK(!editor.addServer(extra).empty(), "an id in use is refused");
    extra.id = "with space";
    CHECK(!editor.addServer(extra).empty(), "an id with a space is refused");
    extra.id = "lib2";
    CHECK(editor.addServer(extra).empty() && editor.modified(), "a new server");

    const std::string inUse = editor.removeServer("prod");
    CHECK(inUse.find("environment 'test', webdav://studio") != std::string::npos,
          "a server in use isn't removed, and where it's used is named: %s", inUse.c_str());
    CHECK(editor.renameServer("prod", "live").empty(), "renaming one");
    CHECK(editor.config().environments.at("test").at("webdav").at("studio") ==
                  std::vector<std::string>({"test", "live"}) &&
              editor.config().environments.at("prod").at("webdav").at("studio") == std::vector<std::string>({"live"}),
          "renames it in every stack");
    CHECK(!editor.renameServer("live", "test").empty(), "not onto an id in use");

    CHECK(editor.setStack("test", "webdav", "studio", {"live", "test"}).empty(), "a stack reordered");
    const Result<Config> written = Config::parse(editor.config().toJson());
    CHECK(written.ok() && written.value.environments.at("test").at("webdav").at("studio") ==
                              std::vector<std::string>({"live", "test"}),
          "is written in that order");
    CHECK(!editor.setStack("test", "webdav", "studio", {"live", "bucket"}).empty(), "a stack holds one protocol");
    CHECK(!editor.setStack("test", "webdav", "studio", {"live", "live"}).empty(), "a server once");
    CHECK(!editor.setStack("test", "webdav", "studio", {}).empty(), "and at least one");

    CHECK(editor.duplicateEnvironment("prod", "staging").empty(), "Duplicate");
    CHECK(editor.config().environments.at("staging") == editor.config().environments.at("prod"),
          "copies the names and stacks");
    CHECK(!editor.duplicateEnvironment("prod", "staging").empty(), "not onto one that exists");
    CHECK(!editor.addName("staging", "Studio", "test").empty(), "a name in capitals is refused");
    CHECK(editor.addName("staging", "shots", "test").empty() &&
              editor.config().environments.at("staging").at("webdav").at("shots") == std::vector<std::string>({"test"}),
          "a name with its first server, for that server's protocol");
    CHECK(editor.removeName("staging", "webdav", "shots").empty(), "and removed");
    CHECK(editor.renameEnvironment("prod", "live").empty() && editor.config().environment == "live",
          "renaming the default environment renames the default too");
    CHECK(editor.removeEnvironment("live").empty() && editor.config().environment.empty(),
          "removing it clears the default");
    CHECK(!editor.removeServer("bucket").empty(), "the copy's stacks count as uses too");
    CHECK(editor.removeName("staging", "s3", "lib").empty() && editor.removeServer("bucket").empty(),
          "a server no stack uses any more is removed");
    CHECK(editor.problems().empty(), "still nothing wrong");

    editor.config().endpoints.at("test").url.clear();
    editor.config().environment = "nowhere";
    const std::vector<std::string> problems = editor.problems();
    const auto names = [&problems](const std::string& text) {
        return std::any_of(problems.begin(), problems.end(),
                           [&text](const std::string& problem) { return problem.find(text) != std::string::npos; });
    };
    CHECK(names("endpoint 'test' has no \"url\"") && names("'nowhere'"),
          "each problem as Config::parse() names it, one per line (%zu)", problems.size());
    CHECK(!editor.save().ok(), "and nothing is saved while there are any");
}

USDCC_TEST(assets_config_editor_saves_and_notices_changes) {
    const fs::path folder =
        fs::temp_directory_path() /
        ("usdcc-config-editor-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path file = folder / "assets.json";
    writeFile(file, kEditableConfig);
    {
        ConfigEditor editor(file);
        CHECK(editor.loadProblem().empty() && editor.writable(), "a file it can read and write");
        CHECK(editor.save().ok(), "saving it unchanged");
        const Result<Config> saved = Config::load(file);
        CHECK(saved.ok() && readFile(file).find("\"futureKey\"") != std::string::npos,
              "writes the same configuration, unknown keys kept");
        CHECK(saved.ok() && saved.value.toJson() == readFile(file), "as toJson() has it");

        editor.config().endpoints.at("test").credential = "tester";
        // Someone else writes the file meanwhile, a little bigger so the change shows whatever the clock.
        writeFile(file, std::string(kEditableConfig) + "\n\n");
        CHECK(editor.changedOnDisk(), "a file changed on disk since it was read is noticed");
        CHECK(!editor.save().ok(), "and not overwritten without asking");
        CHECK(editor.save(true).ok() && !editor.changedOnDisk() && !editor.modified(), "unless told to");
        const Result<Config> overwritten = Config::load(file);
        CHECK(overwritten.ok() && overwritten.value.endpoints.at("test").credential == "tester", "with the change");

        const fs::path mine = folder / "mine" / "assets.json";
        CHECK(editor.saveAs(mine).ok() && editor.file() == mine && fs::exists(mine), "Save a Copy as Mine");
    }
    writeFile(file, "{ \"endpoints\": [ }");
    {
        ConfigEditor editor(file);
        CHECK(!editor.loadProblem().empty(), "a broken file says why it can't be read");
    }
    {
        ConfigEditor editor(folder / "new" / "assets.json");
        CHECK(editor.loadProblem().empty() && editor.config().endpoints.empty() && editor.writable(),
              "a file that isn't there yet is an empty configuration that can be written");
    }
    std::error_code error;
    fs::remove_all(folder, error);
}

USDCC_TEST(assets_context_holds_stacks_and_no_secrets) {
    Fixture fixture;
    fixture.config.endpoints["test"].credential = "studio-test";
    const Context test(fixture.config, "test");
    const Context prod(fixture.config, "prod");
    const Context testAgain(fixture.config, "test");

    const std::shared_ptr<const Stack> stack = test.stack("fake", "studio");
    CHECK(stack && stack->endpoints.size() == 2 && stack->endpoints[0].id == "test" && stack->endpoints[1].id == "prod",
          "the test environment stacks TEST over PROD");
    CHECK(stack && stack->id.size() == 8 && findStack(stack->id) == stack, "its id finds it again");
    const std::shared_ptr<const Stack> prodStack = prod.stack("fake", "studio");
    CHECK(prodStack && stack && prodStack->id != stack->id, "another environment's stack has another id");
    CHECK(!test.stack("fake", "lib") && !test.stack("webdav", "studio"), "no stack for an unknown name or scheme");
    CHECK(test.names("fake") == std::vector<std::string>({"prod", "studio", "test"}),
          "its names: the one it gives, and each server by its id");

    CHECK(test == testAgain && !(test == prod), "equal when environment and stacks are");
    CHECK(hash_value(test) == hash_value(testAgain) && (test < prod) != (prod < test), "hashed and ordered");
    CHECK(ArResolverContext(test) == ArResolverContext(testAgain), "and as an ArResolverContext");

    PXR_NS::TfSetenv("USDCC_ASSETS_STUDIO_TEST_PASSWORD", "hunter2");
    const std::string text = ArResolverContext(test).GetDebugString();
    CHECK(text.find("studio-test") != std::string::npos && text.find("test=") != std::string::npos,
          "the debug string names endpoints and credential ids: %s", text.c_str());
    CHECK(text.find("hunter2") == std::string::npos, "and no secret");
    PXR_NS::TfUnsetenv("USDCC_ASSETS_STUDIO_TEST_PASSWORD");

    const Context nowhere(fixture.config, "staging");
    CHECK(nowhere.names("fake").empty(), "an environment the configuration doesn't have has no names");
    CHECK(nowhere.whyNoName("lib") == "the environment 'staging' has no server named 'lib'", "and says so: %s",
          nowhere.whyNoName("lib").c_str());
}

// Servers alone are a configuration (docs/in-progress/REMOTE_ASSETS.md §4.1): each is a name by
// itself, with no environment and in any of its configuration's.
USDCC_TEST(assets_servers_are_names_by_themselves) {
    Fixture fixture;
    transport();
    const std::string url = fixture.config.endpoints["prod"].url;
    const Result<Config> parsed = Config::parse(R"({ "endpoints": { "nas": { "scheme": "fake", "url": "somewhere" } } })");
    CHECK(parsed.ok() && parsed.value.chosenEnvironment().empty(), "servers with no environment are a configuration: %s",
          parsed.message.c_str());
    Config config = parsed.value;
    config.endpoints["nas"].url = url;
    config.endpoints["test"] = fixture.config.endpoints["test"];
    // Ids a path can't spell: one with capitals, and a source's.
    config.endpoints["NAS"] = config.endpoints["nas"];
    config.endpoints["studio-a/nas"] = config.endpoints["nas"];

    const Context none(config, "");
    CHECK(none.names("fake") == std::vector<std::string>({"nas", "test"}), "each server whose id can be a name is one");
    const std::shared_ptr<const Stack> stack = none.stack("fake", "nas");
    CHECK(stack && stack->endpoints.size() == 1 && stack->endpoints[0].url == url && findStack(stack->id) == stack,
          "a stack of that one server, found by its id");
    CHECK(!none.stack("webdav", "nas"), "of its own protocol only");
    CHECK(none.whyNoName("lib") == "there is no server named 'lib'", "a name it lacks: %s", none.whyNoName("lib").c_str());
    CHECK(none == Context(config, "") && !(none == Context(fixture.config, "prod")), "compared as any context");

    // In an environment too, beside the names it gives.
    const Context prod(fixture.config, "prod");
    const std::shared_ptr<const Stack> alone = prod.stack("fake", "test");
    CHECK(prod.names("fake") == std::vector<std::string>({"prod", "studio", "test"}) && alone &&
              alone->endpoints.size() == 1 && alone->endpoints[0].id == "test",
          "an environment has its names, and each server by its id");
    // A name the environment gives a stack is that stack, whatever server has the id.
    Config overlaid = fixture.config;
    overlaid.environments["test"]["fake"]["prod"] = {"test", "prod"};
    const std::shared_ptr<const Stack> given = Context(overlaid, "test").stack("fake", "prod");
    CHECK(given && given->endpoints.size() == 2 && given->endpoints[0].id == "test", "the environment's stack wins over the id");
    const std::shared_ptr<const Stack> plain = Context(overlaid, "prod").stack("fake", "prod");
    CHECK(plain && plain->endpoints.size() == 1, "in another environment the id is the server alone");
    const Context unknown(config, "staging");
    CHECK(unknown.names("fake").empty(), "an environment that isn't configured has no names, servers or not");

    // A source's servers are names in its own environments, and yours aren't there.
    Config merged = config;
    merged.endpoints.erase("studio-a/nas");
    merged.endpoints["studio-a/lib"] = config.endpoints["nas"];
    merged.environments["studio-a/prod"]["fake"]["studio"] = {"studio-a/lib"};
    merged.environments["mine"]["fake"]["studio"] = {"nas"};
    CHECK(Context(merged, "studio-a/prod").names("fake") == std::vector<std::string>({"lib", "studio"}),
          "a source's environment has its own servers by their ids, and none of yours");
    CHECK(Context(merged, "mine").names("fake") == std::vector<std::string>({"nas", "studio", "test"}) &&
              !Context(merged, "").stack("fake", "lib"),
          "and yours have none of a source's");
    CHECK(ownName("nas", "mine") == "nas" && ownName("nas", "") == "nas" && ownName("NAS", "").empty() &&
              ownName("nas", "studio-a/prod").empty() && ownName("studio-a/lib", "studio-a/prod") == "lib" &&
              ownName("studio-a/lib", "mine").empty(),
          "ownName() says which");
    CHECK(environmentsWithName(merged, "fake", "nas") == std::vector<std::string>({"mine"}) &&
              environmentsWithName(merged, "fake", "lib") == std::vector<std::string>({"studio-a/prod"}),
          "an environment is offered for a name that is a server's id in it");

    // Through OpenUSD, with no context given: what usdcat would do.
    setDefaultConfig(config);
    const UsdStageRefPtr stage = UsdStage::Open("fake://nas/shots/shot.usda");
    CHECK(stage, "a stage opens from a server named by its id");
    if (stage) {
        CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "prod" &&
                  stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "prod",
              "and its relative references come from that server");
        CHECK(stage->GetRootLayer()->GetResolvedPath().GetPathString() == "fake://nas~" + stack->id + "/shots/shot.usda",
              "its resolved path names the stack: %s", stage->GetRootLayer()->GetResolvedPath().GetPathString().c_str());
    }
    ArResolver& resolver = ArGetResolver();
    CHECK(!resolver.Resolve("fake://test/chars/hero.usda").empty(), "the other server by its id");
    CHECK(resolver.Resolve("fake://test/chars/geo.usda").empty(), "which is only itself: PROD's file isn't behind it");
    CHECK(resolver.Resolve("fake://studio/chars/hero.usda").empty(), "and no name nobody gave");
    const Result<std::vector<ListedEntry>> listed = listUri("fake://nas/chars/", none);
    CHECK(listed.ok() && listed.value.size() == 3, "its folders are listed, as the picker does: %s", listed.message.c_str());
}

USDCC_TEST(assets_credentials_come_from_the_callback_then_the_environment) {
    CHECK(!credentialFor("studio-dav") && !credentialFor(""), "nothing known gives nothing");

    PXR_NS::TfSetenv("USDCC_ASSETS_STUDIO_DAV_USER", "ada");
    PXR_NS::TfSetenv("USDCC_ASSETS_STUDIO_DAV_PASSWORD", "secret");
    std::optional<Credential> credential = credentialFor("studio-dav");
    CHECK(credential && credential->user == "ada" && credential->password == "secret" && credential->token.empty(),
          "from USDCC_ASSETS_<ID>_USER and _PASSWORD");

    setCredentialCallback([](const std::string& id) -> std::optional<Credential> {
        if (id != "studio-dav") return std::nullopt;
        Credential made;
        made.token = "from-the-dialog";
        return made;
    });
    credential = credentialFor("studio-dav");
    CHECK(credential && credential->token == "from-the-dialog", "the host's callback is asked first");
    PXR_NS::TfSetenv("USDCC_ASSETS_OTHER_TOKEN", "t0ken");
    credential = credentialFor("other");
    CHECK(credential && credential->token == "t0ken", "and the environment when it doesn't know the id");

    setCredentialCallback({});
    PXR_NS::TfUnsetenv("USDCC_ASSETS_STUDIO_DAV_USER");
    PXR_NS::TfUnsetenv("USDCC_ASSETS_STUDIO_DAV_PASSWORD");
    PXR_NS::TfUnsetenv("USDCC_ASSETS_OTHER_TOKEN");
}

USDCC_TEST(assets_known_logins_are_the_saved_and_the_named_ones) {
    ScopedMemoryStore store;
    store->logins["test"] = {"ada", "secret"};
    store->logins["dav"] = {"bob", "secret"};
    store->logins["host.example"] = {"", "", "t0ken"};
    const Result<Config> config = Config::parse(R"({
        "endpoints": {
            "prod": { "scheme": "webdav", "url": "https://a", "credential": "dav" },
            "bucket": { "scheme": "s3", "url": "s3://b", "credential": "keys" },
            "amazon": { "scheme": "s3", "url": "s3://c", "credential": "aws:studio" }
        },
        "http": { "hosts": { "host.example": {}, "open.example": {}, "in.example": { "credential": "dav" } } }
    })");
    CHECK(config.ok(), "the configuration parses");
    PXR_NS::TfSetenv("USDCC_ASSETS_KEYS_USER", "key");
    const std::vector<KnownLogin> logins = knownLogins(config.value);
    PXR_NS::TfUnsetenv("USDCC_ASSETS_KEYS_USER");
    CHECK(logins.size() == 5, "aws:studio, dav, host.example, keys, test; not the anonymous open.example: %zu", logins.size());
    if (logins.size() != 5) return;
    CHECK(logins[0].id == "aws:studio" && logins[0].aws && !logins[0].saved, "AWS's own");
    CHECK(logins[1].id == "dav" && logins[1].saved && logins[1].user == "bob" && logins[1].uses.size() == 2,
          "one a server and a host share");
    CHECK(logins[2].id == "host.example" && logins[2].uses.size() == 1, "one a host uses by its address");
    CHECK(logins[3].id == "keys" && !logins[3].saved && logins[3].variables && logins[3].s3, "one only in variables, an S3 key");
    CHECK(logins[4].id == "test" && logins[4].saved && logins[4].uses.empty(), "and a saved one nothing uses");
}

USDCC_TEST(assets_credentials_in_the_system_store) {
#if defined(_WIN32)
    // A name no one else uses, gone again at the end: this is the user's own Credential Manager.
    const std::string id = "usdcc-test-" + stableHash(std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()), 8);
    CHECK(!storedCredential(id) && !credentialFor(id), "an id nothing has stored gives nothing");

    Credential login;
    login.user = "ada";
    login.password = "sÃ©cret";  // not ASCII
    std::string error;
    CHECK(storeCredential(id, login, &error), "a user and password are stored: %s", error.c_str());
    bool listed = false;
    for (const StoredCredential& each : storedCredentials()) listed = listed || (each.id == id && each.user == "ada");
    CHECK(listed, "it's in the list, with its user");
    std::optional<Credential> stored = storedCredential(id);
    CHECK(stored && stored->user == "ada" && stored->password == login.password && stored->token.empty(), "and read back as they were");
    stored = credentialFor(id);
    CHECK(stored && stored->user == "ada", "which is where credentialFor() finds them, without a callback");

    Credential token;
    token.token = "t0ken";
    CHECK(storeCredential(id, token, &error), "a token replaces them: %s", error.c_str());
    stored = storedCredential(id);
    CHECK(stored && stored->token == "t0ken" && stored->user.empty() && stored->password.empty(), "and is read back as a token");

    CHECK(forgetStoredCredential(id) && !storedCredential(id), "forgotten, it's gone");
#elif defined(__linux__) || defined(__APPLE__)
    // A keyring of its own only, never the user's: by hand on Linux, in CI's macOS job
    // (docs/in-progress/ASSET_SOURCES.md §10.5, §10.6).
#if defined(__APPLE__)
    const std::string storeName = "your Keychain";
#else
    const std::string storeName = "your keyring";
#endif
    if (PXR_NS::TfGetenv("USDCC_TEST_KEYRING").empty()) return;
    CHECK(canStoreCredentials() && credentialStoreName() == storeName, "there is a keyring");
    std::string error;
    CHECK(!storedCredential("studio-a/dav"), "nothing in it");
    CHECK(storeCredential("studio-a/dav", {"ada",
                                           "s\xc3\xa9"
                                           "cret"},
                          &error),
          "a user and password are stored: %s", error.c_str());
    std::optional<Credential> stored = storedCredential("studio-a/dav");
    CHECK(stored && stored->user == "ada" && stored->password ==
                                                 "s\xc3\xa9"
                                                 "cret" &&
              stored->token.empty(),
          "and read back");
    CHECK(storeCredential("other", {"bob", "pw"}, &error) && storedCredentials().size() == 2 &&
              storedCredentials()[1].user == "ada",
          "listed with their users");
    CHECK(storeCredential("studio-a/dav", {"eve", "pw2"}, &error), "another user replaces it");
    stored = storedCredential("studio-a/dav");
    CHECK(stored && stored->user == "eve" && stored->password == "pw2" && storedCredentials().size() == 2, "with one left");
    Credential token;
    token.token = "t0ken";
    CHECK(storeCredential("studio-a/dav", token, &error), "a token too");
    stored = storedCredential("studio-a/dav");
    CHECK(stored && stored->token == "t0ken" && stored->user.empty(), "read back as a token");
    std::vector<std::thread> threads;
    std::atomic<int> read{0};
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&read]() {
            for (int n = 0; n < 50; ++n) read += credentialFor("other") ? 1 : 0;
        });
    }
    for (std::thread& thread : threads) thread.join();
    CHECK(read == 400, "from any thread (%d)", read.load());
    CHECK(forgetStoredCredential("studio-a/dav") && !storedCredential("studio-a/dav"), "forgotten, it's gone");
    CHECK(forgetStoredCredential("other") && !forgetStoredCredential("other") && storedCredentials().empty(), "and the other");
#else
    CHECK(!storedCredential("anything"), "no system store on this platform yet");
#endif
}

// --- Stacks ----------------------------------------------------------------------------

USDCC_TEST(assets_stack_first_endpoint_with_the_file_wins) {
    Fixture fixture;
    const Context test(fixture.config, "test");
    const Stack& stack = *test.stack("fake", "studio");

    Found found = findInStack(stack, "/chars/hero.usda", nullptr);
    CHECK(found.status == Status::Ok && found.endpoint.id == "test", "TEST's file wins over PROD's: %s", found.endpoint.id.c_str());
    found = findInStack(stack, "/chars/geo.usda", nullptr);
    CHECK(found.status == Status::Ok && found.endpoint.id == "prod", "a file only PROD has comes from PROD");
    found = findInStack(stack, "/shots/shot.usda", nullptr);
    CHECK(found.status == Status::Ok && found.endpoint.id == "prod", "also from a folder TEST doesn't have at all");
    found = findInStack(stack, "/chars/nothing.usda", nullptr);
    CHECK(found.status == Status::Missing, "a file nobody has is missing");
    found = findInStack(stack, "/chars", nullptr);
    CHECK(found.status == Status::Missing, "a folder isn't a file");

    const Result<std::vector<ListedEntry>> listed = listFolder(stack, "/chars");
    CHECK(listed.ok() && listed.value.size() == 3, "a folder lists as the union of both: %d entries", int(listed.value.size()));
    if (listed.ok() && listed.value.size() == 3) {
        CHECK(listed.value[0].entry.name == "geo.usda" && listed.value[0].origin == "prod", "geo.usda from PROD");
        CHECK(listed.value[1].entry.name == "hero.usda" && listed.value[1].origin == "test", "hero.usda from TEST");
        CHECK(listed.value[2].entry.name == "tex.txt" && listed.value[2].origin == "test", "tex.txt from TEST");
    }
    CHECK(listFolder(stack, "/nowhere").status == Status::Missing, "a folder nobody has is missing");
}

USDCC_TEST(assets_stack_unreachable_is_not_missing) {
    Fixture fixture;
    transport().setUnreachable("test", true);
    {
        const Context test(fixture.config, "test");
        const Found found = findInStack(*test.stack("fake", "studio"), "/chars/geo.usda", nullptr);
        CHECK(found.status == Status::Unreachable && found.endpoint.id == "test",
              "with TEST down, PROD's file is not handed out instead: %s", statusName(found.status));
        CHECK(listFolder(*test.stack("fake", "studio"), "/chars").status == Status::Unreachable, "nor its listing");

        ArResolverContextBinder binder{ArResolverContext(test)};
        CHECK(ArGetResolver().Resolve("fake://studio/chars/geo.usda").empty(), "so the path doesn't resolve");
    }
    {
        Fixture optional(true);
        transport().setUnreachable("test", true);
        const Context test(optional.config, "test");
        const Found found = findInStack(*test.stack("fake", "studio"), "/chars/hero.usda", nullptr);
        CHECK(found.status == Status::Ok && found.endpoint.id == "prod", "an optional endpoint that is down is skipped");
    }
    transport().setUnreachable("test", false);
}

USDCC_TEST(assets_stack_works_without_listings) {
    Fixture fixture;
    FakeTransport& fake = transport();
    fake.canList = false;
    const int statsBefore = fake.stats;
    const int listsBefore = fake.lists;
    const Context test(fixture.config, "test");
    const Stack& stack = *test.stack("fake", "studio");
    Found found = findInStack(stack, "/chars/hero.usda", nullptr);
    CHECK(found.status == Status::Ok && found.endpoint.id == "test", "a protocol that can't list is asked per file");
    found = findInStack(stack, "/chars/geo.usda", nullptr);
    CHECK(found.status == Status::Ok && found.endpoint.id == "prod", "through the stack as well");
    CHECK(fake.stats > statsBefore && fake.lists == listsBefore, "with stat, and no listing");
    CHECK(listFolder(stack, "/chars").status == Status::NotSupported, "and it can't be browsed");
    fake.canList = true;
}

// --- The disk cache --------------------------------------------------------------------

// --- A server's own operations, rights, forgetting (docs/done/ASSET_PATH_ACTIONS.md §6, §7) ---

USDCC_TEST(assets_call_goes_to_the_server_that_has_the_path) {
    Fixture f;
    FakeTransport& fake = transport();
    const Context test(f.config, "test");  // TEST over PROD
    Cancel cancel;
    Result<std::string> answer = callUri("fake://studio/chars/geo.usda", test, "echo", "{\"label\": 1}", cancel);
    CHECK(answer.ok() && answer.value == "{\"got\": {\"label\": 1}}", "answered: %s %s", statusName(answer.status),
          answer.value.c_str());
    CHECK(fake.called() == "prod echo /chars/geo.usda {\"label\": 1}", "on PROD, which has it: %s", fake.called().c_str());
    CHECK(callUri("fake://studio/chars/hero.usda", test, "echo", "{}", cancel).ok() &&
              fake.called().rfind("test echo", 0) == 0,
          "on TEST, the upper, for a file both have: %s", fake.called().c_str());
    CHECK(callUri("fake://studio/new/made.usda", test, "echo", "{}", cancel).ok() && fake.called().rfind("test ", 0) == 0,
          "a path none has: the stack's first");
    CHECK(callUri("fake://studio/chars/hero.usda", test, "refuse", "{}", cancel).status == Status::NotAllowed, "refused");
    CHECK(callUri("fake://studio/chars/hero.usda", test, "nothing", "{}", cancel).status == Status::NotSupported,
          "an operation the protocol hasn't");
    CHECK(callUri("fake://nowhere/a.usda", test, "echo", "{}", cancel).status == Status::Error, "a name with no server");
    fake.setUnreachable("test", true);
    const Result<std::string> down = callUri("fake://studio/chars/hero.usda", test, "echo", "{}", cancel);
    CHECK(down.status == Status::Unreachable && fake.called().rfind("test ", 0) == 0,
          "TEST down: not sent to PROD instead: %s", statusName(down.status));
    fake.setUnreachable("test", false);
    CHECK((operationsOf("fake://studio/x.usda") == std::vector<std::string>{"echo", "refuse"}) &&
              operationsOf("nope://x/y").empty() && operationsOf("/local/a.usda").empty(),
          "the protocol's operations");
}

USDCC_TEST(assets_rights_are_asked_once_without_waiting) {
    Fixture f;
    FakeTransport& fake = transport();
    forgetRights();
    std::atomic<int> told{0};
    setAnswerListener([&told]() { ++told; });
    const auto waitFor = [&told](int count) {
        for (int i = 0; i < 500 && told.load() < count; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return told.load() >= count;
    };
    const Endpoint prod = f.config.endpoints.at("prod");
    const int asked = fake.rightsAsked;
    fake.rightsDelayMs = 100;
    CHECK(!knownRights(prod) && !knownRights(prod), "unknown at first, the menu doesn't wait");
    CHECK(waitFor(1), "the listener is told when the answer comes");
    const auto known = knownRights(prod);
    CHECK(known && known->ok() && known->value == std::set<std::string>({"read", "move_labels"}), "then known");
    CHECK(fake.rightsAsked == asked + 1, "asked once: %d", fake.rightsAsked.load() - asked);
    fake.rightsDelayMs = 0;

    const Endpoint test = f.config.endpoints.at("test");
    CHECK(!knownRights(test) && waitFor(2) && knownRights(test)->status == Status::NotSupported,
          "a server that doesn't say: NotSupported, kept");
    Endpoint chosen;
    CHECK(rightsEndpoint("fake://studio/chars/geo.usda", Context(f.config, "test"), "prod", &chosen) && chosen.id == "prod",
          "the server that answered counts");
    CHECK(rightsEndpoint("fake://studio/chars/geo.usda", Context(f.config, "test"), "", &chosen) && chosen.id == "test",
          "else the stack's first");
    Cancel cancel;
    CHECK(askRights(prod, cancel).ok(), "asked and waited for, for a script");
    forgetRights();
    CHECK(!knownRights(prod), "forgotten: unknown again");
    CHECK(waitFor(3), "and asked again");
    setAnswerListener(nullptr);
}

namespace {

// Revisions of fake:// files, pinned after their name as the asset server's are: every file has
// 14 (newest), 12 (approved) and 11.
class FakeVersioning : public Versioning {
public:
    std::atomic<int> asked{0};
    std::atomic<int> delayMs{0};
    std::string lastPath, lastUrl;
    std::mutex mutex;

    Pin parse(const std::string& assetPath) const override { return parseFilePin(assetPath); }
    std::string withPin(const std::string& assetPath, const std::string& pin) const override {
        return withFilePin(assetPath, pin);
    }
    Result<std::vector<Revision>> revisions(const Endpoint& endpoint, const std::string& path, Cancel&) override {
        if (delayMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delayMs.load()));
        ++asked;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            lastPath = path;
            lastUrl = endpoint.url;
        }
        return Result<std::vector<Revision>>::success(
            {{"14", {}, 300, "ana", "rim light"}, {"12", {"approved"}, 200, "ben", "first look"}, {"11", {}, 100, "ana", ""}});
    }
};

}  // namespace

USDCC_TEST(assets_file_pins) {
    CHECK(parseFilePin("fake://studio/chars/hero.usda@12").base == "fake://studio/chars/hero.usda" &&
              parseFilePin("fake://studio/chars/hero.usda@12").pin == "12",
          "the pin after the file's name");
    CHECK(parseFilePin("fake://studio/chars/hero.usda@approved").pin == "approved" && parseFilePin("hero.usda@3").pin == "3",
          "a label, and a relative path");
    CHECK(parseFilePin("fake://studio/chars/hero.usda").pin.empty(), "none: the newest");
    CHECK(parseFilePin("fake://studio/chars@12/hero.usda").pin.empty() && parseFilePin("hero@3.usda").pin.empty() &&
              parseFilePin("fake://studio/me@studio.txt").pin.empty() && parseFilePin("fake://studio/v@2").pin.empty() &&
              parseFilePin("fake://studio/a.usda@Big").pin.empty() && parseFilePin("fake://studio/a.usda@012").pin.empty(),
          "a folder's '@', one inside the name, a name without an extension and what isn't a pin are no pin");
    CHECK(parseFilePin("fake://studio/me@studio.txt@4").base == "fake://studio/me@studio.txt" &&
              parseFilePin("fake://studio/me@studio.txt@4").pin == "4",
          "a name with an '@' of its own, pinned");
    CHECK(withFilePin("fake://studio/chars/hero.usda@12", "approved") == "fake://studio/chars/hero.usda@approved", "pinned again");
    CHECK(withFilePin("fake://studio/chars/hero.usda@12", "") == "fake://studio/chars/hero.usda", "the newest");
    CHECK(withFilePin("./hero.usda", "12") == "./hero.usda@12", "relative stays relative");
    CHECK(withFilePin("fake://studio/chars/v", "12") == "fake://studio/chars/v", "a name without an extension can't be pinned");
}

USDCC_TEST(assets_revisions_are_asked_once_without_waiting) {
    Fixture f;
    transport();
    const auto versioning = std::make_shared<FakeVersioning>();
    registerVersioning("fake", versioning);
    std::atomic<int> told{0};
    setAnswerListener([&told]() { ++told; });
    const auto waitFor = [&told](int count) {
        for (int i = 0; i < 500 && told.load() < count; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return told.load() >= count;
    };
    CHECK(versioningOf("fake://studio/chars/hero.usda") == versioning && !versioningOf("./chars/hero.usda") &&
              !versioningOf("webdav://x/a.usda"),
          "a scheme's, and none for a relative path");

    const Context test(f.config, "test");
    versioning->delayMs = 100;
    CHECK(!knownRevisions("fake://studio/chars/hero.usda@12", test, "") &&
              !knownRevisions("fake://studio/chars/hero.usda", test, ""),
          "unknown at first, whatever the pin: the menu doesn't wait");
    CHECK(waitFor(1), "the listener is told when they come");
    const auto known = knownRevisions("fake://studio/chars/hero.usda@approved", test, "");
    CHECK(known && known->ok() && known->value.size() == 3 && known->value.front().id == "14", "then known, newest first");
    CHECK(versioning->asked == 1, "asked once for the file: %d", versioning->asked.load());
    {
        const std::lock_guard<std::mutex> lock(versioning->mutex);
        CHECK(versioning->lastPath == "/chars/hero.usda@12" && !versioning->lastUrl.empty(),
              "the server's own path, pin and all: %s", versioning->lastPath.c_str());
    }
    versioning->delayMs = 0;

    const std::vector<Revision>& revisions = known->value;
    CHECK(revisionFor(revisions, "") == &revisions[0], "no pin: the newest");
    CHECK(revisionFor(revisions, "approved") == &revisions[1] && revisionFor(revisions, "12") == &revisions[1],
          "a label and an id");
    CHECK(!revisionFor(revisions, "13"), "one the server doesn't have");

    // A resolver of its own, with no server here: the whole URI.
    registerVersioning("plain", versioning);
    Cancel cancel;
    const Revisions plain = askRevisions("plain://anywhere/set@3/a.usda", test, "", cancel);
    {
        const std::lock_guard<std::mutex> lock(versioning->mutex);
        CHECK(plain.ok() && versioning->lastPath == "plain://anywhere/set@3/a.usda" && versioning->lastUrl.empty(),
              "no server: the URI itself: %s", versioning->lastPath.c_str());
    }
    registerVersioning("plain", nullptr);
    CHECK(knownRevisions("plain://anywhere/set/a.usda", test, "")->status == Status::NotSupported,
          "a scheme without versioning: not supported");

    // A label moved on the server: the file's list is asked again.
    const int before = versioning->asked;
    forgetUris({"fake://studio/chars/hero.usda"}, test);
    CHECK(!knownRevisions("fake://studio/chars/hero.usda", test, "") && waitFor(3) && versioning->asked == before + 1,
          "forgotten with the path, and asked again");
    registerVersioning("fake", nullptr);
    setAnswerListener(nullptr);
}

USDCC_TEST(assets_forgetting_a_path_asks_again) {
    Fixture f;
    FakeTransport& fake = transport();
    setLookupLifetime(std::chrono::seconds(60));
    std::atomic<int> told{0};
    setAnswerListener([&told]() { ++told; });
    const Context test(f.config, "test");
    const std::string uri = "fake://studio/chars/hero.usda";
    CHECK(findUri(uri, test).status == Status::Ok, "found");
    const int lists = fake.lists;
    CHECK(findUri(uri, test).status == Status::Ok && fake.lists == lists, "remembered: no server asked");
    forgetUris({uri, "fake://nowhere/x.usda"}, test);
    CHECK(told.load() == 1, "the panels told once");
    CHECK(findUri(uri, test).status == Status::Ok && fake.lists > lists, "forgotten: asked again");
    setAnswerListener(nullptr);
    setLookupLifetime(std::chrono::milliseconds(0));
}

USDCC_TEST(assets_cache_keeps_versions_side_by_side) {
    Fixture fixture;
    DiskCache cache(fixture.root / "own-cache");
    const Endpoint& prod = fixture.config.endpoints.at("prod");
    Entry first;
    first.etag = "one";
    Entry second;
    second.etag = "two";

    CHECK(!cache.find(prod, "/chars/hero.usda", first), "nothing there at first");
    int downloads = 0;
    const auto downloadOf = [&downloads](const std::string& text, const Entry& entry) {
        return [&downloads, text, entry](const fs::path& into) {
            ++downloads;
            writeFile(into, text);
            return Result<Entry>::success(entry);
        };
    };
    const Result<fs::path> one = cache.ensure(prod, "/chars/hero.usda", first, downloadOf("version one", first));
    const Result<fs::path> two = cache.ensure(prod, "/chars/hero.usda", second, downloadOf("version two", second));
    CHECK(one.ok() && two.ok() && one.value != two.value, "two versions of one path are two files");
    CHECK(readFile(one.value) == "version one" && readFile(two.value) == "version two", "each with its own bytes");
    CHECK(one.value.extension() == ".usda" && toUtf8(one.value.filename()).find("hero") == std::string::npos,
          "named by hashes, with the file's extension: %s", toUtf8(one.value.filename()).c_str());
    fs::path record = one.value;
    record += ".meta";
    CHECK(fs::exists(record) && readFile(record).find("\"one\"") != std::string::npos, "with a record of its ETag beside it");

    const Result<fs::path> again = cache.ensure(prod, "/chars/hero.usda", first, downloadOf("never", first));
    CHECK(again.ok() && again.value == one.value && downloads == 2, "a version that's there isn't downloaded again");
    CHECK(cache.find(prod, "/chars/hero.usda", first).has_value(), "and is found");

    const Endpoint& test = fixture.config.endpoints.at("test");
    const Result<fs::path> other = cache.ensure(test, "/chars/hero.usda", first, downloadOf("test's", first));
    CHECK(other.ok() && other.value != one.value && readFile(one.value) == "version one",
          "the same path on another endpoint is another file");

    const Result<fs::path> failed = cache.ensure(prod, "/chars/gone.usda", first, [](const fs::path&) {
        return Result<Entry>::failure(Status::Unreachable, "down");
    });
    CHECK(failed.status == Status::Unreachable && !cache.find(prod, "/chars/gone.usda", first),
          "a failed download leaves nothing behind");

    const std::string awkward = "/a%20b/" + std::string(200, 'x') + ".usd";
    const fs::path hashed = cache.fileFor(prod, awkward, first);
    const fs::path plain = cache.fileFor(prod, "/x.usd", first);
    CHECK(hashed.extension() == ".usd" && toUtf8(hashed.lexically_relative(fixture.root)).size() ==
                                              toUtf8(plain.lexically_relative(fixture.root)).size(),
          "a long path's name is no longer than a short one's: %s", toUtf8(hashed.filename()).c_str());
    CHECK(cache.fileFor(prod, "/x.u$d", first).extension().empty() && cache.fileFor(prod, "/x?.usd", first).extension().empty(),
          "an extension that isn't letters and digits, or one after a query, is left off");
}

USDCC_TEST(assets_cache_downloads_once_for_many_threads) {
    Fixture fixture;
    DiskCache cache(fixture.root / "own-cache");
    const Endpoint& prod = fixture.config.endpoints.at("prod");
    Entry version;
    version.etag = "one";
    std::atomic<int> downloads{0};
    std::atomic<int> succeeded{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&]() {
            const Result<fs::path> file = cache.ensure(prod, "/big.usdc", version, [&downloads, &version](const fs::path& into) {
                ++downloads;
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                writeFile(into, "bytes");
                return Result<Entry>::success(version);
            });
            if (file.ok() && readFile(file.value) == "bytes") ++succeeded;
        });
    }
    for (std::thread& thread : threads) thread.join();
    CHECK(downloads == 1, "eight threads asking for one version download it once: %d", downloads.load());
    CHECK(succeeded == 8, "and all eight get the file: %d", succeeded.load());
}

// A cache folder that can't be written (here: a file where the folder should be, as an
// unwritable or full disk would): the download fails with a reason, at once. It used to
// try for the download's lock in a loop with no pause and no end.
USDCC_TEST(assets_cache_that_cannot_be_written_fails) {
    Fixture fixture;
    const fs::path notAFolder = fixture.root / "not-a-folder";
    writeFile(notAFolder, "a file");
    DiskCache cache(notAFolder);
    const Endpoint& prod = fixture.config.endpoints.at("prod");
    Entry version;
    version.etag = "one";
    bool downloaded = false;
    const auto started = std::chrono::steady_clock::now();
    const Result<fs::path> file = cache.ensure(prod, "/hero.usda", version, [&downloaded, &version](const fs::path& into) {
        downloaded = true;
        writeFile(into, "bytes");
        return Result<Entry>::success(version);
    });
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    CHECK(file.status == Status::Error && !file.message.empty(), "it fails with a reason: status %d, \"%s\"",
          int(file.status), file.message.c_str());
    CHECK(!downloaded, "nothing is downloaded");
    CHECK(took.count() < 2000, "at once: %lld ms", static_cast<long long>(took.count()));
}

// Servers on Linux tell Hero.usd from hero.usd, and Apache's and nginx's ETags come
// from the size and the time, which two copies of one file share. Windows and macOS
// don't tell the names apart, and Windows drops a trailing dot and refuses device names.
USDCC_TEST(assets_cache_names_by_hash_not_by_path) {
    Fixture fixture;
    DiskCache cache(fixture.root / "own-cache");
    const Endpoint& prod = fixture.config.endpoints.at("prod");
    Entry same;
    same.etag = "\"1a2b-5f3c\"";
    const auto content = [&same](const std::string& text) {
        return [text, &same](const fs::path& into) {
            writeFile(into, text);
            return Result<Entry>::success(same);
        };
    };
    const Result<fs::path> lower = cache.ensure(prod, "/chars/hero.usda", same, content("lower"));
    const Result<fs::path> upper = cache.ensure(prod, "/chars/Hero.usda", same, content("upper"));
    const Result<fs::path> folder = cache.ensure(prod, "/Chars/hero.usda", same, content("folder"));
    const Result<fs::path> dotted = cache.ensure(prod, "/chars./hero.usda", same, content("dotted"));
    CHECK(lower.ok() && upper.ok() && folder.ok() && dotted.ok(), "all four are downloaded");
    CHECK(readFile(lower.value) == "lower" && readFile(upper.value) == "upper" && readFile(folder.value) == "folder" &&
              readFile(dotted.value) == "dotted",
          "paths that differ in case or a trailing dot, with one ETag, keep their own bytes");

    for (const char* device : {"/con.usda", "/aux/x.usda", "/nul/com1.usda", "/lpt1"}) {
        const Result<fs::path> file = cache.ensure(prod, device, same, content(device));
        CHECK(file.ok() && readFile(file.value) == device, "a Windows device name is cached too: %s", device);
    }
    const std::string deep = "/" + std::string(300, 'd') + "/" + std::string(200, 'e') + ".usda";
    const Result<fs::path> longOne = cache.ensure(prod, deep, same, content("deep"));
    CHECK(longOne.ok() && readFile(longOne.value) == "deep", "and a 500 character path");

    // Offline: the newest version of the path asked for, not of one sharing its name on Windows.
    const auto anyUpper = cache.findAny(prod, "/chars/Hero.usda");
    CHECK(anyUpper && readFile(anyUpper->first) == "upper", "offline finds the path's own copy");
    CHECK(!cache.findAny(prod, "/chars/HERO.usda"), "and none for a path that isn't cached");
}

// A copy from the layout before hashes (its record beside it) goes at the next trim;
// a file that isn't the cache's stays.
USDCC_TEST(assets_cache_drops_the_old_layout) {
    Fixture fixture;
    const fs::path root = fixture.root / "own-cache";
    const fs::path old = root / "a1b2c3d4e5f6" / "chars" / "hero@3f9a1c2e.usd";
    fs::path oldRecord = old;
    oldRecord += ".meta";
    const fs::path stranger = root / "notes@home.txt";
    writeFile(old, "old");
    writeFile(oldRecord, "{}");
    writeFile(stranger, "mine");
    DiskCache cache(root);
    cache.trim();
    CHECK(!fs::exists(old) && !fs::exists(oldRecord), "the old copy and its record go, under the limit or not");
    CHECK(fs::exists(stranger), "a file without a record isn't touched");
}

USDCC_TEST(assets_cache_limit_the_app_sets_wins) {
    Fixture fixture;
    DiskCache cache(fixture.root / "own-cache");
    CHECK(cache.limit() == DiskCache::kDefaultLimit, "twenty gigabytes unless set");
    cache.setConfigLimit(5000);
    CHECK(cache.limit() == 5000, "the configuration's, when the app sets none");
    cache.setLimit(7000);
    CHECK(cache.limit() == 7000, "the app's over it");
    cache.setConfigLimit(3000);
    CHECK(cache.limit() == 7000, "a configuration read again doesn't take it back");
    cache.setLimit(std::nullopt);
    CHECK(cache.limit() == 3000, "the app's choice forgotten (its setting at the default): the configuration's");
    cache.setConfigLimit(std::nullopt);
    CHECK(cache.limit() == DiskCache::kDefaultLimit, "neither: the default");
}

USDCC_TEST(assets_cache_lower_limit_trims_at_the_next_download) {
    Fixture fixture;
    const Endpoint& prod = fixture.config.endpoints.at("prod");
    const auto downloadOf = [](const Entry& entry) {
        return [entry](const fs::path& into) {
            writeFile(into, std::string(1000, 'x'));
            return Result<Entry>::success(entry);
        };
    };
    {
        // Another process's, which handed these out long ago.
        DiskCache before(fixture.root / "own-cache");
        for (const char* name : {"/a.usda", "/b.usda", "/c.usda"}) {
            Entry version;
            version.etag = name;
            CHECK(before.ensure(prod, name, version, downloadOf(version)).ok(), "%s downloaded", name);
        }
    }
    DiskCache cache(fixture.root / "own-cache");
    cache.setLimit(10000);
    Entry d;
    d.etag = "d";
    CHECK(cache.ensure(prod, "/d.usda", d, downloadOf(d)).ok() && cache.size() == 4000,
          "within the limit, nothing goes: %d bytes", int(cache.size()));
    cache.setLimit(1500);
    CHECK(cache.size() == 4000, "a lower limit alone removes nothing yet");
    Entry e;
    e.etag = "e";
    const Result<fs::path> latest = cache.ensure(prod, "/e.usda", e, downloadOf(e));
    CHECK(latest.ok() && fs::exists(latest.value), "the next download is kept");
    CHECK(cache.size() <= 2000, "and trims to the new limit, though it added little: %d bytes", int(cache.size()));
}

USDCC_TEST(assets_cache_clears_all_but_what_is_in_use) {
    Fixture fixture;
    const Endpoint& prod = fixture.config.endpoints.at("prod");
    const fs::path root = fixture.root / "own-cache";
    DiskCache other(root);
    std::vector<fs::path> files;
    for (const char* name : {"/a.usda", "/sub/b.usda"}) {
        Entry version;
        version.etag = name;
        const Result<fs::path> file = other.ensure(prod, name, version, [&version](const fs::path& into) {
            writeFile(into, std::string(100, 'x'));
            return Result<Entry>::success(version);
        });
        CHECK(file.ok(), "%s downloaded", name);
        files.push_back(file.value);
    }
    const fs::path folder = files.front().parent_path();
    const fs::path stalePart = folder / "z@1.usda.1-0.part";
    const fs::path freshPart = folder / "y@1.usda.2-0.part";
    writeFile(stalePart, "cut off");
    writeFile(freshPart, "still coming");
    fs::last_write_time(stalePart, fs::file_time_type::clock::now() - std::chrono::minutes(5));
    fs::create_directories(folder / "y@1.usda.lock");

    const DiskCache::Cleared none = other.clear();
    CHECK(none.files == 0 && none.kept == 2 && fs::exists(files[0]) && fs::exists(files[1]),
          "versions this process just handed out stay: %d removed, %d kept", int(none.files), int(none.kept));

    DiskCache cache(root);
    const DiskCache::Cleared cleared = cache.clear();
    CHECK(cleared.files == 2 && cleared.bytes == 200 && cleared.kept == 0, "the rest go: %d files, %d bytes",
          int(cleared.files), int(cleared.bytes));
    CHECK(cache.size() == 0 && !fs::exists(files[0]) && !fs::exists(files[1]), "nothing left in the cache");
    fs::path record = files[0];
    record += ".meta";
    CHECK(!fs::exists(record), "nor their records");
    CHECK(!fs::exists(stalePart) && fs::exists(freshPart), "a download cut off goes, one still written to stays");
    CHECK(fs::is_directory(folder / "y@1.usda.lock"), "a download's lock is its owner's to remove");
}

// --- Through OpenUSD -------------------------------------------------------------------

USDCC_TEST(assets_resolver_is_registered_for_its_scheme) {
    transport();
    const std::vector<std::string> schemes = ArGetRegisteredURISchemes();
    CHECK(std::find(schemes.begin(), schemes.end(), "fake") != schemes.end(), "OpenUSD knows the fake:// scheme");
}

USDCC_TEST(assets_stage_composes_through_the_overlay) {
    Fixture fixture;
    transport();
    const UsdStageRefPtr stage = UsdStage::Open("fake://studio/shots/shot.usda", fixture.context("test"));
    CHECK(stage, "a stage opens from the fake server");
    if (!stage) return;
    CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "test", "the model comes from TEST: %s",
          stringAttribute(stage, "/Shot/Hero", "origin").c_str());
    CHECK(stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "prod", "its sublayer, which only PROD has, from PROD");

    const std::string stackId = Context(fixture.config, "test").stack("fake", "studio")->id;
    const SdfLayerHandle root = stage->GetRootLayer();
    CHECK(root->GetIdentifier() == "fake://studio/shots/shot.usda", "the root's identifier is logical: %s",
          root->GetIdentifier().c_str());
    CHECK(root->GetResolvedPath().GetPathString() == "fake://studio~" + stackId + "/shots/shot.usda",
          "its resolved path names the stack: %s", root->GetResolvedPath().GetPathString().c_str());
    int remote = 0;
    for (const SdfLayerHandle& layer : stage->GetUsedLayers()) {
        if (layer->IsAnonymous()) continue;
        ++remote;
        CHECK(layer->GetIdentifier().find('~') == std::string::npos, "no identifier carries a stack id: %s",
              layer->GetIdentifier().c_str());
        CHECK(layer->GetResolvedPath().GetPathString().find("~" + stackId + "/") != std::string::npos,
              "every resolved path does: %s", layer->GetResolvedPath().GetPathString().c_str());
    }
    CHECK(remote == 3, "three layers: the shot, the model and its sublayer (%d)", remote);

    SdfAssetPath tex;
    stage->GetPrimAtPath(SdfPath("/Shot/Hero")).GetAttribute(TfToken("tex")).Get(&tex);
    CHECK(tex.GetResolvedPath() == "fake://studio~" + stackId + "/chars/tex.txt", "an asset attribute resolves: %s",
          tex.GetResolvedPath().c_str());
    CHECK(contentOf(ArGetResolver().OpenAsset(ArResolvedPath(tex.GetResolvedPath()))) == "test texture",
          "and opens with no context bound, as Hydra does, to TEST's file");

    std::string flattened;
    stage->Flatten()->ExportToString(&flattened);
    CHECK(flattened.find("@fake://studio/chars/tex.txt@") != std::string::npos,
          "flattening writes the logical path:\n%s", flattened.c_str());

    ArAssetInfo info;
    {
        ArResolverContextBinder binder(fixture.context("test"));
        const ArResolvedPath resolved = ArGetResolver().Resolve("fake://studio/chars/geo.usda");
        info = ArGetResolver().GetAssetInfo("fake://studio/chars/geo.usda", resolved);
    }
    CHECK(info.resolverInfo.IsHolding<std::string>() && info.resolverInfo.UncheckedGet<std::string>() == "prod",
          "the asset info says which endpoint delivered a file");
    CHECK(info.repoPath == "fake://studio/chars/geo.usda",
          "and its repository path is the path that names it, which Sdf anchors a package's contents to: %s",
          info.repoPath.c_str());
}

USDCC_TEST(assets_two_stages_use_two_environments) {
    Fixture fixture;
    transport();
    const UsdStageRefPtr test = UsdStage::Open("fake://studio/shots/shot.usda", fixture.context("test"));
    const UsdStageRefPtr prod = UsdStage::Open("fake://studio/shots/shot.usda", fixture.context("prod"));
    CHECK(test && prod, "the same root opens in two environments");
    if (!test || !prod) return;
    CHECK(stringAttribute(test, "/Shot/Hero", "origin") == "test" && stringAttribute(prod, "/Shot/Hero", "origin") == "prod",
          "each composes its own model");
    CHECK(test->GetRootLayer() != prod->GetRootLayer() &&
              test->GetRootLayer()->GetIdentifier() == prod->GetRootLayer()->GetIdentifier(),
          "on two layers with one identifier");
    // With no context, the default configuration's environment: prod.
    const UsdStageRefPtr plain = UsdStage::Open("fake://studio/shots/shot.usda");
    CHECK(plain && stringAttribute(plain, "/Shot/Hero", "origin") == "prod", "no context means the default environment");
}

USDCC_TEST(assets_open_downloads_once_and_keeps_old_versions) {
    Fixture fixture;
    FakeTransport& fake = transport();
    ArResolverContextBinder binder(fixture.context("prod"));
    ArResolver& resolver = ArGetResolver();
    const ArResolvedPath resolved = resolver.Resolve("fake://studio/chars/tex.txt");
    CHECK(!resolved.empty(), "the texture resolves");

    fake.fetchDelayMs = 150;
    const int fetchesBefore = fake.fetches;
    std::atomic<int> right{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 6; ++i) {
        threads.emplace_back([&]() {
            if (contentOf(ArGetResolver().OpenAsset(resolved)) == "prod texture") ++right;
        });
    }
    for (std::thread& thread : threads) thread.join();
    fake.fetchDelayMs = 0;
    CHECK(right == 6 && fake.fetches - fetchesBefore == 1, "six threads opening one file download it once: %d downloads",
          fake.fetches - fetchesBefore);

    const std::shared_ptr<ArAsset> old = resolver.OpenAsset(resolved);
    CHECK(fake.fetches - fetchesBefore == 1, "opening it again downloads nothing");

    writeFile(fixture.root / "prod/chars/tex.txt", "prod texture, second version");
    const std::shared_ptr<ArAsset> fresh = resolver.OpenAsset(resolved);
    CHECK(contentOf(fresh) == "prod texture, second version", "a changed file is downloaded as a new version: %s",
          contentOf(fresh).c_str());
    CHECK(contentOf(old) == "prod texture", "while an asset opened before keeps its bytes");
    CHECK(cachedVersions(fixture.root / "cache", "tex") == 2, "both versions are in the cache: %d",
          cachedVersions(fixture.root / "cache", "tex"));
}

// The activity listener hears of each file the resolver opens: a download, or a file
// the cache already had.
USDCC_TEST(assets_open_tells_downloads_and_cache_hits) {
    struct Recorder : ActivityListener {
        std::mutex mutex;
        std::vector<std::string> downloads;
        std::vector<std::string> hits;
        void started(const std::string& url) override {
            std::lock_guard<std::mutex> lock(mutex);
            downloads.push_back(url);
        }
        void fromCache(const std::string& url) override {
            std::lock_guard<std::mutex> lock(mutex);
            hits.push_back(url);
        }
    };
    Fixture fixture;
    transport();
    const auto recorder = std::make_shared<Recorder>();
    setActivityListener(recorder);
    ArResolverContextBinder binder(fixture.context("prod"));
    ArResolver& resolver = ArGetResolver();
    const ArResolvedPath resolved = resolver.Resolve("fake://studio/chars/tex.txt");
    CHECK(!resolved.empty(), "the texture resolves");

    CHECK(contentOf(resolver.OpenAsset(resolved)) == "prod texture", "the first open reads the server's file");
    CHECK(recorder->downloads.size() == 1 && recorder->hits.empty(), "as a download: %zu started, %zu from the cache",
          recorder->downloads.size(), recorder->hits.size());
    CHECK(contentOf(resolver.OpenAsset(resolved)) == "prod texture", "the second open reads it too");
    CHECK(recorder->downloads.size() == 1 && recorder->hits.size() == 1,
          "from the cache: %zu started, %zu from the cache", recorder->downloads.size(), recorder->hits.size());
    CHECK(!recorder->hits.empty() && recorder->hits.front() == recorder->downloads.front(),
          "named by the same URL as its download: %s", recorder->hits.empty() ? "" : recorder->hits.front().c_str());
    setActivityListener(nullptr);
}

USDCC_TEST(assets_timestamp_changes_with_the_winner) {
    Fixture fixture;
    transport();
    ArResolverContextBinder binder(fixture.context("test"));
    ArResolver& resolver = ArGetResolver();
    const std::string path = "fake://studio/chars/geo.usda";
    const ArResolvedPath resolved = resolver.Resolve(path);
    const ArTimestamp fromProd = resolver.GetModificationTimestamp(path, resolved);
    CHECK(fromProd.IsValid() && fromProd == resolver.GetModificationTimestamp(path, resolved), "a timestamp, the same when asked again");

    // The same bytes and the same time, now on TEST: only the winner changes.
    fs::copy_file(fixture.root / "prod/chars/geo.usda", fixture.root / "test/chars/geo.usda");
    CHECK(resolver.Resolve(path) == resolved, "the resolved path stays what it was");
    const ArTimestamp fromTest = resolver.GetModificationTimestamp(path, resolved);
    CHECK(fromTest.IsValid() && fromTest != fromProd, "the timestamp changes when TEST gets the file, so Reload notices");

    writeFile(fixture.root / "test/chars/geo.usda", "#usda 1.0\n");
    CHECK(resolver.GetModificationTimestamp(path, resolved) != fromTest, "and when the file itself changes");
}

USDCC_TEST(assets_scope_asks_each_folder_once) {
    Fixture fixture;
    FakeTransport& fake = transport();
    ArResolverContextBinder binder(fixture.context("test"));
    ArResolver& resolver = ArGetResolver();
    {
        ArResolverScopedCache scope;
        const int before = fake.lists;
        resolver.Resolve("fake://studio/chars/hero.usda");
        resolver.Resolve("fake://studio/chars/geo.usda");
        resolver.Resolve("fake://studio/chars/tex.txt");
        resolver.Resolve("fake://studio/chars/udim.1002.exr");
        CHECK(fake.lists - before == 2, "four files of one folder cost one listing per endpoint in a scope: %d",
              fake.lists - before);

        fs::remove(fixture.root / "test/chars/hero.usda");
        const ArAssetInfo info = resolver.GetAssetInfo("fake://studio/chars/hero.usda", resolver.Resolve("fake://studio/chars/hero.usda"));
        CHECK(info.resolverInfo.IsHolding<std::string>() && info.resolverInfo.UncheckedGet<std::string>() == "test",
              "and the scope keeps seeing the state it started with");
    }
    const ArAssetInfo after = resolver.GetAssetInfo("fake://studio/chars/hero.usda", resolver.Resolve("fake://studio/chars/hero.usda"));
    CHECK(after.resolverInfo.IsHolding<std::string>() && after.resolverInfo.UncheckedGet<std::string>() == "prod",
          "outside it, the change is seen");

    setLookupLifetime(std::chrono::milliseconds(60000));
    forgetLookups();
    const int before = fake.lists;
    resolver.Resolve("fake://studio/chars/geo.usda");
    resolver.Resolve("fake://studio/chars/tex.txt");
    CHECK(fake.lists - before == 2, "outside a scope, answers are kept for the lifetime set: %d", fake.lists - before);
    setLookupLifetime(std::chrono::milliseconds(0));
}

// Many files of one folder, as a composition resolves a folder of layers or textures: each
// is resolved, then asked for its info and time, as OpenUSD does. A file's lookup used to
// copy the folder's whole listing, so the folder cost time in the square of its size.
USDCC_TEST(assets_scope_resolves_a_large_folder_quickly) {
    Fixture fixture;
    FakeTransport& fake = transport();
    constexpr int kFiles = 4000;
    for (int i = 0; i < kFiles; ++i) writeFile(fixture.root / "prod/big" / ("layer" + std::to_string(i) + ".usda"), "#usda 1.0\n");
    ArResolverContextBinder binder(fixture.context("test"));
    ArResolver& resolver = ArGetResolver();
    const int before = fake.lists;
    int resolved = 0;
    const auto start = std::chrono::steady_clock::now();
    {
        ArResolverScopedCache scope;
        for (int i = 0; i < kFiles; ++i) {
            const std::string path = "fake://studio/big/layer" + std::to_string(i) + ".usda";
            const ArResolvedPath found = resolver.Resolve(path);
            if (!found) continue;
            if (resolver.GetAssetInfo(path, found).resolverInfo.IsEmpty()) continue;
            if (!resolver.GetModificationTimestamp(path, found).IsValid()) continue;
            ++resolved;
        }
    }
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    std::printf("  %d files of one folder resolved, with info and time, in %lld ms\n", kFiles,
                static_cast<long long>(took.count()));
    CHECK(resolved == kFiles, "every file resolves: %d of %d", resolved, kFiles);
    CHECK(fake.lists - before == 2, "with one listing per endpoint: %d", fake.lists - before);
}

// Composition resolves on several threads at once; they wait for one listing of a folder
// rather than each asking the server for it.
USDCC_TEST(assets_threads_share_one_listing_of_a_folder) {
    Fixture fixture;
    FakeTransport& fake = transport();
    fake.listDelayMs = 200;
    constexpr int kThreads = 8;
    for (int i = 0; i < kThreads; ++i) writeFile(fixture.root / "prod/many" / ("f" + std::to_string(i) + ".usda"), "#usda 1.0\n");
    const ArResolverContext context = fixture.context("prod");
    const int before = fake.lists;
    std::atomic<int> resolved{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&context, &resolved, i]() {
            ArResolverContextBinder binder(context);
            if (ArGetResolver().Resolve("fake://studio/many/f" + std::to_string(i) + ".usda")) ++resolved;
        });
    }
    for (std::thread& thread : threads) thread.join();
    fake.listDelayMs = 0;
    CHECK(resolved == kThreads, "every thread resolves its file: %d", resolved.load());
    CHECK(fake.lists - before == 1, "%d threads at once list the folder once: %d", kThreads, fake.lists - before);
}

USDCC_TEST(assets_identifiers_and_missing_names) {
    Fixture fixture;
    transport();
    ArResolver& resolver = ArGetResolver();
    CHECK(resolver.CreateIdentifier("FAKE://Studio/a/../chars/hero.usda") == "fake://studio/chars/hero.usda", "one spelling: %s",
          resolver.CreateIdentifier("FAKE://Studio/a/../chars/hero.usda").c_str());
    const ArResolvedPath anchor("fake://studio~0badf00d/shots/shot.usda");
    CHECK(resolver.CreateIdentifier("../chars/hero.usda", anchor) == "fake://studio/chars/hero.usda",
          "a relative path against a resolved one is logical");
    CHECK(resolver.CreateIdentifier("C:/textures/wood.png", anchor) == "C:/textures/wood.png" ||
              resolver.CreateIdentifier("/textures/wood.png", anchor) == "/textures/wood.png",
          "a path on disk stays what it is");
    CHECK(resolver.IsContextDependentPath("fake://studio/chars/hero.usda") &&
              !resolver.IsContextDependentPath("fake://studio~0badf00d/chars/hero.usda"),
          "a logical path depends on the context, a resolved one doesn't");

    ArResolverContextBinder binder(fixture.context("prod"));
    CHECK(resolver.Resolve("fake://lib/chars/hero.usda").empty(), "a name the environment doesn't have doesn't resolve");
    CHECK(resolver.Resolve("fake://studio~0badf00d/chars/hero.usda").empty(), "nor a stack id nobody made");
    CHECK(resolver.Resolve("fake://studio/chars/nothing.usda").empty(), "nor a file that isn't there");
    std::string whyNot;
    CHECK(!resolver.CanWriteAssetToPath(resolver.Resolve("fake://studio/chars/tex.txt"), &whyNot) && !whyNot.empty(),
          "and nothing can be written yet: %s", whyNot.c_str());
}

// --- Sources (docs/in-progress/ASSET_SOURCES.md §3-§5) ----------------------------------

namespace {
void writeText(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}
}  // namespace

USDCC_TEST(assets_sources_are_named_with_their_aliases) {
    const fs::path folder = fs::temp_directory_path() / ("usdcc-sources-" + stableHash(std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()), 8));
    writeText(folder / "studio" / "a.json", R"({
        "name": "studio-a",
        "environment": "prod",
        "endpoints": {
            "nas": { "scheme": "webdav", "url": "https://a.invalid", "credential": "dav" },
            "aws": { "scheme": "s3", "url": "s3://bucket", "credential": "aws:studio" }
        },
        "environments": { "prod": { "webdav": { "server1": ["nas"] }, "s3": { "bucket": ["aws"] } } },
        "http": { "hosts": { "shared.example": { "credential": "dav" } }, "allow": ["*", "*.a.example"] }
    })");
    writeText(folder / "b.json", R"({
        "endpoints": { "nas": { "scheme": "webdav", "url": "https://b.invalid", "credential": "studio-a-dav" } },
        "environments": { "prod": { "webdav": { "server1": ["nas"] } } },
        "http": { "hosts": { "shared.example": { "credential": "x" } } }
    })");
    writeText(folder / "mine.json", R"({
        "defaultEnvironment": "mine",
        "sources": [ { "alias": "studio-a", "path": "studio/a.json" }, { "alias": "b", "path": "b.json" },
                     { "alias": "gone", "path": "nowhere.json" } ],
        "endpoints": { "home": { "scheme": "webdav", "url": "https://home.invalid", "credential": "studio-a-dav" } },
        "environments": { "local": { "webdav": { "studio": ["home"] } } },
        "mixed": {
            "mine": { "extends": ["studio-a/prod", "b/prod"], "webdav": { "server1": ["home", "studio-a/nas"] } },
            "clash": { "extends": ["studio-a/prod", "b/prod"] }
        }
    })");
    const Result<Config> personal = Config::load(folder / "mine.json");
    CHECK(personal.ok(), "the personal file parses: %s", personal.message.c_str());
    if (!personal.ok()) return;
    CHECK(personal.value.environment == "mine" && personal.value.sources.size() == 3 && personal.value.isMixed("mine") &&
              !personal.value.isMixed("local"),
          "its sources, mixed environments and default");

    const std::vector<LoadedSource> sources = loadSources(personal.value, folder / "mine.json");
    CHECK(sources.size() == 3 && sources[0].problem.empty() && sources[1].problem.empty() && !sources[2].problem.empty(),
          "relative to its folder; one that isn't there says so");
    MergeProblems problems;
    const Config merged = mergeSources(personal.value, sources, &problems);
    CHECK(merged.endpoints.count("home") && merged.endpoints.count("studio-a/nas") && merged.endpoints.count("b/nas"),
          "servers named with their aliases, the personal ones as they are");
    CHECK(merged.endpoints.at("studio-a/nas").credential == "studio-a/dav" &&
              merged.endpoints.at("studio-a/aws").credential == "aws:studio",
          "and their logins, but for AWS's own");
    CHECK(merged.environments.count("studio-a/prod") && merged.environments.count("b/prod") && merged.environments.count("local"),
          "environments too");
    CHECK(merged.environments.at("mine").at("webdav").at("server1") == std::vector<std::string>({"home", "studio-a/nas"}),
          "a mixed one's own stack replaces what it extends");
    CHECK(merged.environments.at("mine").at("s3").count("bucket"), "and it has the names of what it extends");
    CHECK(!merged.environments.count("clash") || !merged.environments.at("clash").count("webdav"),
          "a name two extended environments have differently isn't guessed");
    const std::string all = [&]() {
        std::string text;
        for (const std::string& line : problems.all()) text += line + "\n";
        return text;
    }();
    CHECK(all.find("'clash'") != std::string::npos && all.find("'gone'") != std::string::npos, "both are said:\n%s", all.c_str());
    CHECK(merged.httpHosts.at("shared.example").credential == "studio-a/dav" && all.find("shared.example") != std::string::npos,
          "a web host two sources have: the first one's, said");
    CHECK(std::find(merged.httpAllow.begin(), merged.httpAllow.end(), "*") == merged.httpAllow.end() &&
              std::find(merged.httpAllow.begin(), merged.httpAllow.end(), "*.a.example") != merged.httpAllow.end(),
          "a source's bare * isn't taken");
    CHECK(all.find("STUDIO_A_DAV") != std::string::npos, "two logins with one spelling of variables are said");
    PXR_NS::TfSetenv("USDCC_ASSETS_STUDIO_A_DAV_USER", "who");
    CHECK(!credentialFromVariables("studio-a/dav") && !credentialFromVariables("studio-a-dav"), "and neither reads them");
    PXR_NS::TfUnsetenv("USDCC_ASSETS_STUDIO_A_DAV_USER");
    setAmbiguousCredentialVariables({});

    const std::vector<std::string> withName = environmentsWithName(merged, "webdav", "server1");
    CHECK(withName == std::vector<std::string>({"b/prod", "mine", "studio-a/prod"}), "which environments have a name (%zu)",
          withName.size());
    CHECK(offeredEnvironments(merged, "webdav", "server1") == std::vector<std::string>({"b/prod", "mine", "studio-a/prod"}),
          "what's offered for it");
    writeText(folder / "studio" / "a.json", R"({ "name": "studio-a", "environment": "prod",
        "endpoints": { "nas": { "scheme": "webdav", "url": "https://a.invalid" } },
        "environments": { "prod": { "webdav": { "server1": ["nas"] } }, "test": { "webdav": { "server1": ["nas"] } } } })");
    const Config twice = mergeSources(personal.value, loadSources(personal.value, folder / "mine.json"));
    const std::vector<std::string> offered = offeredEnvironments(twice, "webdav", "server1");
    CHECK(std::count(offered.begin(), offered.end(), "studio-a/prod") == 1 &&
              std::count(offered.begin(), offered.end(), "studio-a/test") == 0,
          "a source's default stands for it");
    const Context context(merged, "studio-a/prod");
    CHECK(context.stack("webdav", "server1") && context.stack("webdav", "server1")->endpoints.front().url == "https://a.invalid",
          "a source's environment resolves through its servers");

    // Written back: an older usdcc's keys as they were, the new ones where it doesn't look.
    const std::string json = personal.value.toJson();
    const Result<Config> again = Config::parse(json);
    CHECK(again.ok() && again.value.isMixed("mine") && again.value.extends.at("mine").size() == 2 && again.value.environment == "mine",
          "it writes what it read:\n%s", json.c_str());
    CHECK(json.find("\"mixed\"") != std::string::npos && json.find("\"defaultEnvironment\"") != std::string::npos &&
              json.find("\"environment\"") == std::string::npos,
          "mixed ones under \"mixed\", and the default under \"defaultEnvironment\"");
    CHECK(suggestedAlias(Config(), "C:/x/Studio B Assets.json") == "studio-b-assets", "an alias from a file name");

    const Result<Config> slashed = Config::parse(R"({ "endpoints": { "a/b": { "scheme": "webdav", "url": "https://x" } } })");
    CHECK(!slashed.ok(), "a file can't spell another source's ids");
    fs::remove_all(folder);
}

// --- SHA-256 (hash.h): what an asset server is told of a file before it's sent ------------

USDCC_TEST(assets_sha256_matches_the_standard) {
    // FIPS 180-4's own examples.
    CHECK(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "of nothing");
    CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "of \"abc\": %s", sha256Hex("abc").c_str());
    CHECK(sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "of 56 bytes, which is two blocks");
    CHECK(sha256Hex(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "of a million a's");

    // Around the edges of a block, against Python's hashlib, and in pieces of every size.
    const std::pair<size_t, const char*> expected[] = {
        {55, "1deace58c745f3ecadde68a5923f494c3703fa73f0306483ccb898a5826e8d70"},
        {56, "06dbe23685750e4d3881ded95047abaf93fa8f9c5d3501dc57c717a72ff1398e"},
        {63, "47fb38b12335c9298d09280515c0666489a189d1554bb0ac1a0740806ce9d8b6"},
        {64, "dfa798724b1a8014994f363e5da7474ed26ce3757fb29e07aa47ad5a9352d37b"},
        {65, "dd2eab5a5507d7717c63ce953d9ac61752c21e664425ad1227054722a0d97f69"},
        {119, "c6e0f435df5d7d265baacca31e0602c00aa22fa6d3819aed664649294c743756"},
        {120, "17eb8960823a644bde3065620bb9d45931fe8993fd8eb692a17aff0fd725db6a"},
        {1000003, "cfac01d21a4a2bf8dc11816e3b83d63d19e7f04b1921d5ae47379a08cf856cdd"},
    };
    const auto content = [](size_t size) {
        std::string bytes(size, '\0');
        for (size_t i = 0; i < size; ++i) bytes[i] = static_cast<char>((i * 7 + 3) % 251);
        return bytes;
    };
    for (const auto& [size, hex] : expected) {
        const std::string bytes = content(size);
        CHECK(sha256Hex(bytes) == hex, "of %d bytes: %s", int(size), sha256Hex(bytes).c_str());
    }
    const std::string bytes = content(1000);
    int wrong = 0;
    for (size_t piece = 1; piece <= 200; ++piece) {
        Sha256 hash;
        for (size_t at = 0; at < bytes.size(); at += piece) hash.update(bytes.data() + at, std::min(piece, bytes.size() - at));
        const std::array<uint8_t, 32> digest = hash.digest();
        Sha256 whole;
        whole.update(bytes.data(), bytes.size());
        wrong += digest != whole.digest();
    }
    CHECK(wrong == 0, "the same in pieces of 1 to 200 bytes as in one: %d differ", wrong);

    // A file's, read in blocks: one larger than a block of the reader's.
    const fs::path folder = fs::temp_directory_path() / ("usdcc-assets-hash-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    const fs::path file = folder / fromUtf8(
                                       "gr\xc3\xb6\xc3\x9f"
                                       "e.bin");
    const std::string large = content(3 * 1024 * 1024 + 17);
    std::ofstream(file, std::ios::binary) << large;
    Cancel cancel;
    const Result<std::string> hashed = sha256HexOfFile(file, cancel);
    CHECK(hashed.ok() && hashed.value == sha256Hex(large), "a file of three megabytes and a bit, with a name outside ASCII: %s", hashed.message.c_str());
    std::ofstream(folder / "empty.bin", std::ios::binary).close();
    CHECK(sha256HexOfFile(folder / "empty.bin", cancel).value == sha256Hex(""), "and an empty one");
    CHECK(sha256HexOfFile(folder / "nothing.bin", cancel).status == Status::Error, "a file that isn't there is an error");
    cancel.cancel();
    CHECK(sha256HexOfFile(file, cancel).status == Status::Cancelled, "and a cancelled one is cancelled");

    // How long a save reads a file once more for (docs/in-progress/ASSET_SERVER.md §16 #9), when
    // asked: USDCC_TIME_SHA256 is the megabytes to hash.
    const int megabytes = std::atoi(TfGetenv("USDCC_TIME_SHA256").c_str());
    if (megabytes > 0) {
        const fs::path big = folder / "big.bin";
        {
            std::ofstream out(big, std::ios::binary);
            const std::string block = content(1024 * 1024);
            for (int i = 0; i < megabytes; ++i) out.write(block.data(), std::streamsize(block.size()));
        }
        Cancel go;
        for (int run = 0; run < 2; ++run) {
            const auto started = std::chrono::steady_clock::now();
            const Result<std::string> timed = sha256HexOfFile(big, go);
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            std::printf("  SHA-256 of a file of %d MB, run %d: %.2f s, %.0f MB/s (%s)\n", megabytes, run + 1, seconds, megabytes / seconds,
                        timed.value.substr(0, 12).c_str());
        }
    }
    fs::remove_all(folder);
}
