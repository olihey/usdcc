// The protocols of remote assets over a real socket (docs/done/HTTP_RESOLVER.md,
// docs/done/WEBDAV_RESOLVER.md), and what phase 3 added to the shared library
// (docs/in-progress/REMOTE_ASSETS.md §13): mirrors, offline mode, the cache's limit and download
// lock, RefreshContext, progress and cancel; and phase 6's writing. The servers are in this program
// (assets_test_server.h), on 127.0.0.1; nothing leaves the machine. Runs in
// usdcc_assets_tests.
#include "test_harness.h"
#include "assets_memory_store.h"

#include "assets_test_server.h"

#include "usdcc/assets/activity.h"
#include "usdcc/assets/caching_resolver.h"
#include "usdcc/assets/config.h"
#include "usdcc/assets/config_editor.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/disk_cache.h"
#include "usdcc/assets/hash.h"
#include "usdcc/assets/http_client.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/paths.h"
#include "usdcc/assets/sources.h"
#include "usdcc/assets/server_calls.h"
#include "usdcc/assets/transport.h"
#include "usdcc/assets/versioning.h"

#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/base/tf/getenv.h>
#include <pxr/base/tf/setenv.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/assetInfo.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContext.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/ar/resolverScopedCache.h>
#include <pxr/usd/ar/writableAsset.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace usdcc::assets;
using usdcc::test::FolderServer;
using usdcc::test::ServerRequest;
using usdcc::test::TestServer;
PXR_NAMESPACE_USING_DIRECTIVE

namespace {

namespace fs = std::filesystem;

// The helpers marked [[maybe_unused]] are used only by the tests of some protocol
// plugins, so a build without those plugins (docs/in-progress/BUILD_OPTIONS.md) would warn.

[[maybe_unused]] std::string readFile(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

void writeFile(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

// A shot referencing a model with a sublayer and two files beside it, one with a
// space in its name. `origin` is written into the model and the two files.
void writeScene(const fs::path& server, const std::string& origin, bool withShotAndGeo) {
    writeFile(server / "chars/hero.usda",
              "#usda 1.0\n(\n    defaultPrim = \"Hero\"\n    subLayers = [\n        @./geo.usda@\n    ]\n)\n\n"
              "def Xform \"Hero\"\n{\n    custom string origin = \"" +
                  origin +
                  "\"\n    custom asset tex = @./tex.txt@\n"
                  "    custom asset grain = @./wood grain.txt@\n}\n");
    writeFile(server / "chars/tex.txt", origin + " texture");
    writeFile(server / "chars/wood grain.txt", origin + " grain");
    if (!withShotAndGeo) return;
    writeFile(server / "shots/shot.usda",
              "#usda 1.0\n(\n    defaultPrim = \"Shot\"\n)\n\n"
              "def Xform \"Shot\"\n{\n    def \"Hero\" (\n        references = @../chars/hero.usda@\n    )\n    {\n    }\n}\n");
    writeFile(server / "chars/geo.usda",
              "#usda 1.0\n\nover \"Hero\"\n{\n    def Cube \"Geo\"\n    {\n        custom string geoOrigin = \"" + origin + "\"\n    }\n}\n");
}

// A folder for a test's servers and cache, and the library's switches as a test expects them.
struct Net {
    fs::path root;

    Net() {
        static std::atomic<int> counter{0};
        root = fs::temp_directory_path() /
               ("usdcc-assets-net-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(counter.fetch_add(1)));
        fs::create_directories(root);
        setDefaultConfig(Config());
        DiskCache::setSharedRoot(root / "cache");
        setLookupLifetime(std::chrono::milliseconds(0));
        // Long enough for a busy machine. 127.0.0.1 no longer goes to macOS's resolver,
        // which has taken over 30 seconds (#178). No test here waits for it to run out.
        setHttpTimeouts(std::chrono::milliseconds(30000), std::chrono::milliseconds(10000));
        setHostCallback({});
        forgetHostAnswers();
        setActivityListener(nullptr);
        loadProtocolPlugins();
    }

    ~Net() {
        setOffline(false);
        setHostCallback({});
        setActivityListener(nullptr);
        setDefaultConfig(Config());
        std::error_code error;
        fs::remove_all(root, error);
    }
};

// TEST over PROD, as two WebDAV servers.
struct TwoServers {
    FolderServer prodFolder;
    FolderServer testFolder;
    TestServer prod;
    TestServer test;
    Config config;

    explicit TwoServers(const Net& net)
        : prod([this](const ServerRequest& request) { return serveFolder(prodFolder, request); }),
          test([this](const ServerRequest& request) { return serveFolder(testFolder, request); }) {
        prodFolder.root = net.root / "prod";
        testFolder.root = net.root / "test";
        writeScene(prodFolder.root, "prod", true);
        writeScene(testFolder.root, "test", false);
        Endpoint prodEndpoint;
        prodEndpoint.id = "prod";
        prodEndpoint.scheme = "webdav";
        prodEndpoint.url = prod.url();
        prodEndpoint.readOnly = true;
        Endpoint testEndpoint;
        testEndpoint.id = "test";
        testEndpoint.scheme = "webdav";
        testEndpoint.url = test.url();
        config.environment = "prod";
        config.endpoints["prod"] = prodEndpoint;
        config.endpoints["test"] = testEndpoint;
        config.environments["prod"]["webdav"]["studio"] = {"prod"};
        config.environments["test"]["webdav"]["studio"] = {"test", "prod"};
        setDefaultConfig(config);
    }

    ArResolverContext context(const std::string& environment) const { return ArResolverContext(Context(config, environment)); }
};

[[maybe_unused]] std::string stringAttribute(const UsdStageRefPtr& stage, const char* prim, const char* attribute) {
    std::string value;
    if (const UsdPrim found = stage->GetPrimAtPath(SdfPath(prim))) found.GetAttribute(TfToken(attribute)).Get(&value);
    return value;
}

[[maybe_unused]] std::string assetAttribute(const UsdStageRefPtr& stage, const char* prim, const char* attribute) {
    SdfAssetPath value;
    if (const UsdPrim found = stage->GetPrimAtPath(SdfPath(prim))) found.GetAttribute(TfToken(attribute)).Get(&value);
    return value.GetResolvedPath();
}

std::string contentOf(const std::shared_ptr<ArAsset>& asset) {
    if (!asset) return "<not opened>";
    const std::shared_ptr<const char> buffer = asset->GetBuffer();
    return buffer ? std::string(buffer.get(), asset->GetSize()) : std::string();
}

[[maybe_unused]] std::string openedContent(const std::string& resolvedPath) {
    return contentOf(ArGetResolver().OpenAsset(ArResolvedPath(resolvedPath)));
}

[[maybe_unused]] std::string deliveredBy(const std::string& assetPath) {
    ArResolver& resolver = ArGetResolver();
    const ArAssetInfo info = resolver.GetAssetInfo(assetPath, resolver.Resolve(assetPath));
    return info.resolverInfo.IsHolding<std::string>() ? info.resolverInfo.UncheckedGet<std::string>() : std::string();
}

[[maybe_unused]] bool sentCredential(const TestServer& server) {
    for (const ServerRequest& request : server.requests()) {
        if (request.headers.count("authorization")) return true;
    }
    return false;
}

[[maybe_unused]] int cachedFiles(const fs::path& cache, const std::string& extension) {
    int count = 0;
    std::error_code error;
    for (const fs::directory_entry& each : fs::recursive_directory_iterator(cache, error)) {
        if (each.is_regular_file(error) && each.path().extension() == extension) ++count;
    }
    return count;
}

}  // namespace

// Each protocol's tests are built only with its plugin (docs/in-progress/BUILD_OPTIONS.md).
#ifdef USDCC_ASSETS_HTTP_PROTOCOL_DIR
// --- http:// ----------------------------------------------------------------------------

USDCC_TEST(assets_http_stage_opens_from_a_url) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "web";
    writeScene(folder.root, "web", true);
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    Config config;
    config.httpAllow = {TestServer::host()};
    setDefaultConfig(config);

    const std::string url = server.url() + "/shots/shot.usda";
    {
        const UsdStageRefPtr stage = UsdStage::Open(url);
        CHECK(stage, "a stage opens from an http:// URL");
        if (!stage) return;
        CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "web" && stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "web",
              "its reference and that layer's sublayer are fetched relative to their layers");
        CHECK(stage->GetRootLayer()->GetIdentifier() == url && stage->GetRootLayer()->GetResolvedPath().GetPathString() == url,
              "identifier and resolved path are the URL: %s", stage->GetRootLayer()->GetResolvedPath().GetPathString().c_str());
        const std::string tex = assetAttribute(stage, "/Shot/Hero", "tex");
        CHECK(tex == server.url() + "/chars/tex.txt" && openedContent(tex) == "web texture", "an asset attribute resolves and opens: %s",
              tex.c_str());
        const std::string grain = assetAttribute(stage, "/Shot/Hero", "grain");
        CHECK(openedContent(grain) == "web grain", "also one with a space in its name: %s", grain.c_str());
        CHECK(server.count("GET") == 5 && server.count("PROPFIND") == 0, "five files, five downloads, and no listing: %d GET",
              server.count("GET"));
    }
    server.forgetRequests();
    const UsdStageRefPtr again = UsdStage::Open(url);
    CHECK(again && stringAttribute(again, "/Shot/Hero", "origin") == "web", "it opens again");
    CHECK(server.count("GET") == 0 && server.count("HEAD") > 0, "asking the server about each file, and downloading none: %d HEAD",
          server.count("HEAD"));
}

USDCC_TEST(assets_http_host_must_be_allowed) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "web";
    writeScene(folder.root, "web", true);
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    const std::string url = server.url() + "/chars/tex.txt";
    ArResolver& resolver = ArGetResolver();

    CHECK(resolver.Resolve(url).empty() && server.requests().empty(), "a host that isn't on the list isn't contacted at all");

    int asked = 0;
    setHostCallback([&asked](const std::string& host) {
        ++asked;
        return host == "127.0.0.1" ? HostAnswer::ThisTime : HostAnswer::No;
    });
    CHECK(!resolver.Resolve(url).empty() && asked == 1, "with a host to ask, it's asked");
    resolver.Resolve(server.url() + "/chars/hero.usda");
    CHECK(asked == 1, "once per host");
    CHECK(resolver.Resolve("http://localhost:" + std::to_string(server.port()) + "/chars/tex.txt").empty() && asked == 2,
          "and a no is a no");
    resolver.Resolve("http://localhost:" + std::to_string(server.port()) + "/chars/tex.txt");
    CHECK(asked == 2, "that is remembered too");

    setHostCallback({});
    forgetHostAnswers();
    TfSetenv("USDCC_HTTP_ALLOW", "*.example.com, 127.0.0.1");
    CHECK(!resolver.Resolve(url).empty(), "USDCC_HTTP_ALLOW allows hosts with nobody to ask");
    TfUnsetenv("USDCC_HTTP_ALLOW");

    CHECK(hostMatches("*", "anything") && hostMatches("*.studio.local", "Dav.Studio.Local") && !hostMatches("*.studio.local", "studio.local") &&
              hostMatches("assets.example.com", "assets.example.com") && !hostMatches("example.com", "assets.example.com"),
          "patterns: everything, a domain's hosts, one host");
}

USDCC_TEST(assets_http_copes_with_what_servers_do) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "web";
    writeScene(folder.root, "web", true);
    FolderServer otherFolder;
    otherFolder.root = net.root / "cdn";
    writeScene(otherFolder.root, "cdn", true);
    TestServer other([&otherFolder](const ServerRequest& request) { return serveFolder(otherFolder, request); });
    folder.redirects["/moved/tex.txt"] = other.url() + "/chars/tex.txt";
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });

    Config config;
    config.httpAllow = {TestServer::host()};
    HttpHost host;
    host.credential = "web";
    host.insecure = true;
    config.httpHosts[TestServer::host()] = host;
    setDefaultConfig(config);
    TfSetenv("USDCC_ASSETS_WEB_USER", "ada");
    TfSetenv("USDCC_ASSETS_WEB_PASSWORD", "secret");
    ArResolver& resolver = ArGetResolver();

    // No HEAD and no ETag, as some static file servers.
    folder.refuseHead = true;
    folder.etags = false;
    const std::string versioned = server.url() + "/chars/tex.txt?v=2";
    CHECK(resolver.Resolve(versioned).GetPathString() == versioned, "a server refusing HEAD is asked for the first byte instead");
    CHECK(openedContent(versioned) == "web texture", "a URL with a query string opens");
    CHECK(cachedFiles(net.root / "cache", ".txt") == 1, "cached under the path's extension, not the query's");
    writeFile(folder.root / "chars/tex.txt", "web texture, changed");
    CHECK(openedContent(versioned) == "web texture, changed", "without an ETag, a changed size is a new version");
    folder.refuseHead = false;
    folder.etags = true;

    CHECK(sentCredential(server), "the host's credential is sent to it");
    const std::string moved = server.url() + "/moved/tex.txt";
    CHECK(resolver.Resolve(moved).GetPathString() == moved && openedContent(moved) == "cdn texture",
          "a redirect to another server is followed: %s", openedContent(moved).c_str());
    CHECK(!other.requests().empty() && !sentCredential(other), "and the credential isn't sent on to it");

    CHECK(resolver.CreateIdentifier("HTTP://LocalHost:80/a/../b.usd") == "http://localhost/b.usd", "one spelling of a URL: %s",
          resolver.CreateIdentifier("HTTP://LocalHost:80/a/../b.usd").c_str());
    const ArResolvedPath layer("https://h.example.com/chars/hero.usd?v=3");
    CHECK(resolver.CreateIdentifier("./tex/a.png?x=1", layer) == "https://h.example.com/chars/tex/a.png?x=1",
          "a relative path keeps its own query string and drops the layer's: %s", resolver.CreateIdentifier("./tex/a.png?x=1", layer).c_str());
    CHECK(resolver.CreateIdentifier("../b.usd", layer) == "https://h.example.com/b.usd", "and goes up as a URL does");
    CHECK(!resolver.IsContextDependentPath(versioned), "a URL means the same in every context");
    std::string whyNot;
    CHECK(!resolver.CanWriteAssetToPath(ArResolvedPath(versioned), &whyNot), "and can't be written to");

    TfUnsetenv("USDCC_ASSETS_WEB_USER");
    TfUnsetenv("USDCC_ASSETS_WEB_PASSWORD");
}

USDCC_TEST(assets_http_missing_and_unreachable) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "web";
    writeScene(folder.root, "web", true);
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    Config config;
    config.httpAllow = {"*"};
    setDefaultConfig(config);
    ArResolver& resolver = ArGetResolver();

    CHECK(!resolver.Resolve(server.url() + "/chars/tex.txt").empty(), "a file that's there resolves");
    CHECK(resolver.Resolve(server.url() + "/chars/nothing.txt").empty(), "a 404 doesn't");
    folder.down = true;
    CHECK(resolver.Resolve(server.url() + "/chars/tex.txt").empty(), "nor a server answering 503");
    folder.down = false;

    const auto started = std::chrono::steady_clock::now();
    CHECK(resolver.Resolve("http://127.0.0.1:" + std::to_string(usdcc::test::unusedPort()) + "/chars/tex.txt").empty(),
          "nor one that isn't there");
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    CHECK(took.count() < 6000, "within the connect timeout: %d ms", int(took.count()));
    CHECK(resolver.Resolve("https://h.example.com/a.usd#frag").empty(), "and a URL with a fragment is refused");
}
#endif  // USDCC_ASSETS_HTTP_PROTOCOL_DIR

#ifdef USDCC_ASSETS_WEBDAV_PROTOCOL_DIR
// --- webdav:// --------------------------------------------------------------------------

USDCC_TEST(assets_webdav_lists_stats_and_fetches) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "prod";
    writeScene(folder.root, "prod", true);
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    Endpoint endpoint;
    endpoint.id = "prod";
    endpoint.scheme = "webdav";
    endpoint.url = server.url();
    const std::shared_ptr<Transport> transport = transportFor("webdav");
    CHECK(transport, "the WebDAV plugin registered its transport when it was loaded");
    if (!transport) return;
    Cancel cancel;
    Progress progress;

    Result<std::vector<Entry>> listed = transport->list(endpoint, "/chars", cancel);
    CHECK(listed.ok() && listed.value.size() == 4, "a folder lists its four files: %s %d", statusName(listed.status), int(listed.value.size()));
    std::sort(listed.value.begin(), listed.value.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    if (listed.value.size() == 4) {
        CHECK(listed.value[0].name == "geo.usda" && listed.value[3].name == "wood grain.txt", "with their real names: '%s'",
              listed.value[3].name.c_str());
        const Entry& tex = listed.value[2];
        CHECK(tex.name == "tex.txt" && !tex.isFolder && tex.size == 12 && !tex.etag.empty() && tex.modified == 1700000000.0,
              "and each one's size, ETag and time: %d bytes, %s, %.0f", int(tex.size), tex.etag.c_str(), tex.modified);
    }
    listed = transport->list(endpoint, "/", cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[0].isFolder && listed.value[1].isFolder, "the root lists its two folders");
    CHECK(transport->list(endpoint, "/nowhere", cancel).status == Status::Missing, "a folder that isn't there is missing");
    CHECK(transport->list(endpoint, "/chars/tex.txt", cancel).status == Status::Missing, "and so is a file asked for as a folder");

    const Result<Entry> stat = transport->stat(endpoint, "/chars/wood grain.txt", cancel);
    CHECK(stat.ok() && stat.value.name == "wood grain.txt" && stat.value.size == 10, "a file with a space in its name stats: %s",
          statusName(stat.status));
    CHECK(transport->stat(endpoint, "/chars/nothing.txt", cancel).status == Status::Missing, "a missing file is missing");

    const fs::path into = net.root / "fetched.txt";
    const Result<Entry> fetched = transport->fetch(endpoint, "/chars/wood grain.txt", into, std::string(), progress, cancel);
    CHECK(fetched.ok() && readFile(into) == "prod grain" && fetched.value.etag == stat.value.etag, "and fetches, with the same ETag");
    CHECK(transport->fetch(endpoint, "/chars/wood grain.txt", into, stat.value.etag, progress, cancel).status == Status::NotModified,
          "asked with the ETag it has, the server says not modified");

    folder.etags = false;
    const Result<Entry> plain = transport->stat(endpoint, "/chars/tex.txt", cancel);
    CHECK(plain.ok() && plain.value.etag.empty() && !plain.value.versionKey().empty(), "a server without ETags still gives a version");
    folder.down = true;
    CHECK(transport->list(endpoint, "/chars", cancel).status == Status::Unreachable, "a 503 is unreachable, not missing");
}

USDCC_TEST(assets_webdav_stage_composes_through_two_servers) {
    Net net;
    TwoServers servers(net);
    const std::string stackId = Context(servers.config, "test").stack("webdav", "studio")->id;
    {
        const UsdStageRefPtr stage = UsdStage::Open("webdav://studio/shots/shot.usda", servers.context("test"));
        CHECK(stage, "a stage opens from two WebDAV servers");
        if (!stage) return;
        CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "test" && stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "prod",
              "the model from TEST, its sublayer from PROD");
        CHECK(stage->GetRootLayer()->GetResolvedPath().GetPathString() == "webdav://studio~" + stackId + "/shots/shot.usda",
              "the root's resolved path names the stack");
        CHECK(openedContent(assetAttribute(stage, "/Shot/Hero", "tex")) == "test texture" &&
                  openedContent(assetAttribute(stage, "/Shot/Hero", "grain")) == "test grain",
              "asset attributes open TEST's files, with no context bound: %s", assetAttribute(stage, "/Shot/Hero", "grain").c_str());
        CHECK(servers.test.count("GET") == 3 && servers.prod.count("GET") == 2,
              "TEST delivers the model and two files, PROD the shot and the sublayer: %d and %d", servers.test.count("GET"),
              servers.prod.count("GET"));
    }
    servers.test.forgetRequests();
    servers.prod.forgetRequests();
    const UsdStageRefPtr again = UsdStage::Open("webdav://studio/shots/shot.usda", servers.context("test"));
    CHECK(again && stringAttribute(again, "/Shot/Hero", "origin") == "test", "it opens again");
    CHECK(servers.test.count("GET") == 0 && servers.prod.count("GET") == 0, "with no downloads");
    CHECK(servers.test.count("PROPFIND") <= 6 && servers.prod.count("PROPFIND") <= 6,
          "and a listing per folder, not a request per file: %d and %d PROPFIND", servers.test.count("PROPFIND"),
          servers.prod.count("PROPFIND"));

    const UsdStageRefPtr prod = UsdStage::Open("webdav://studio/shots/shot.usda", servers.context("prod"));
    CHECK(prod && stringAttribute(prod, "/Shot/Hero", "origin") == "prod", "the prod environment gets PROD's model beside it");
}

USDCC_TEST(assets_webdav_credentials_and_a_server_that_is_down) {
    Net net;
    TwoServers servers(net);
    servers.prodFolder.basicAuth = "ada:secret";
    servers.config.endpoints["prod"].credential = "studio";
    setDefaultConfig(servers.config);
    ArResolver& resolver = ArGetResolver();
    {
        ArResolverContextBinder binder(servers.context("prod"));
        CHECK(resolver.Resolve("webdav://studio/chars/geo.usda").empty(), "without its credential, a server that wants one doesn't resolve");
        TfSetenv("USDCC_ASSETS_STUDIO_USER", "ada");
        TfSetenv("USDCC_ASSETS_STUDIO_PASSWORD", "secret");
        const ArResolvedPath resolved = resolver.Resolve("webdav://studio/chars/geo.usda");
        CHECK(!resolved.empty() && sentCredential(servers.prod), "with it, it does");
        CHECK(openedContent(resolved.GetPathString()).find("geoOrigin") != std::string::npos, "and the file opens");
    }
    {
        servers.testFolder.down = true;
        ArResolverContextBinder binder(servers.context("test"));
        CHECK(resolver.Resolve("webdav://studio/chars/geo.usda").empty(), "with TEST answering 503, PROD's file isn't handed out instead");
        servers.testFolder.down = false;
        CHECK(deliveredBy("webdav://studio/chars/geo.usda") == "prod", "once TEST is back, PROD's file is, as TEST doesn't have it");
    }
    TfUnsetenv("USDCC_ASSETS_STUDIO_USER");
    TfUnsetenv("USDCC_ASSETS_STUDIO_PASSWORD");
}

// A .usdz on a server: Sdf anchors the relative paths inside a package against the
// layer's repository path, so that path has to resolve through WebDAV again, by name and
// by address. It once was the server's http:// URL, and a .usdz's textures went to the
// plain HTTP resolver, unresolved.
USDCC_TEST(assets_webdav_usdz_contents_resolve) {
    Net net;
    TwoServers servers(net);
    const fs::path source = net.root / "package";
    writeFile(source / "scene.usda",
              "#usda 1.0\n(\n    defaultPrim = \"Model\"\n)\n\n"
              "def Xform \"Model\"\n{\n    custom asset tex = @textures/wood.txt@\n}\n");
    writeFile(source / "textures/wood.txt", "zipped texture");
    fs::create_directories(servers.prodFolder.root / "pkg");
    writeFile(servers.prodFolder.root / "env/sky.txt", "outside texture");
    {
        SdfZipFileWriter zip = SdfZipFileWriter::CreateNew(toUtf8(servers.prodFolder.root / "pkg/model.usdz"));
        zip.AddFile(toUtf8(source / "scene.usda"), "scene.usda");
        zip.AddFile(toUtf8(source / "textures/wood.txt"), "textures/wood.txt");
        CHECK(zip.Save(), "a .usdz is made");
    }

    const auto check = [](const UsdStageRefPtr& stage, const std::string& expectedRepo, const char* how) {
        CHECK(stage, "%s: the .usdz opens", how);
        if (!stage) return;
        CHECK(stage->GetRootLayer()->GetRepositoryPath() == expectedRepo, "%s: its repository path names it: %s", how,
              stage->GetRootLayer()->GetRepositoryPath().c_str());
        const std::string tex = assetAttribute(stage, "/Model", "tex");
        CHECK(tex.rfind("webdav://", 0) == 0 && tex.find("model.usdz[textures/wood.txt]") != std::string::npos,
              "%s: a texture inside it resolves inside the package, through WebDAV: %s", how, tex.c_str());
        CHECK(openedContent(tex) == "zipped texture", "%s: and opens with no context bound", how);

        // A file on the server outside the package, written into the package's layer: a
        // relative path stays inside the package, so only the whole path reaches it.
        const std::string folder = expectedRepo.substr(0, expectedRepo.rfind("pkg/"));
        UsdAttribute outside = stage->GetPrimAtPath(SdfPath("/Model")).GetAttribute(TfToken("tex"));
        outside.Set(SdfAssetPath("../env/sky.txt"));
        CHECK(assetAttribute(stage, "/Model", "tex").empty(), "%s: a relative path out of the package doesn't resolve", how);
        outside.Set(SdfAssetPath(folder + "env/sky.txt"));
        const std::string sky = assetAttribute(stage, "/Model", "tex");
        CHECK(openedContent(sky) == "outside texture", "%s: an absolute one does: %s", how, sky.c_str());
    };

    check(UsdStage::Open("webdav://studio/pkg/model.usdz", servers.context("prod")), "webdav://studio/pkg/model.usdz", "by name");

    const std::string address = "webdav://127.0.0.1:" + std::to_string(servers.prod.port()) + "/pkg/model.usdz";
    allowHostOfUrl(address);
    check(UsdStage::Open(address), address, "by address");
}

USDCC_TEST(assets_webdav_by_address) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "nas";
    writeScene(folder.root, "nas", true);
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    ArResolver& resolver = ArGetResolver();
    const std::string url = "webdav://127.0.0.1:" + std::to_string(server.port()) + "/shots/shot.usda";

    CHECK(resolver.Resolve(url).empty() && server.requests().empty(),
          "a server by its address is a host like any other: not contacted until it's allowed");
    allowHostOfUrl(url);
    const UsdStageRefPtr stage = UsdStage::Open(url);
    CHECK(stage, "allowed, a stage opens from webdav://<address>:<port>/...");
    if (!stage) return;
    CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "nas" && stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "nas",
          "its reference and that layer's sublayer come from the same server, relative to their layers");
    CHECK(stage->GetRootLayer()->GetIdentifier() == url && stage->GetRootLayer()->GetResolvedPath().GetPathString() == url,
          "the identifier and resolved path are the address, with no stack id: %s",
          stage->GetRootLayer()->GetResolvedPath().GetPathString().c_str());
    const std::string grain = assetAttribute(stage, "/Shot/Hero", "grain");
    CHECK(openedContent(grain) == "nas grain", "an asset attribute opens with no context bound: %s", grain.c_str());
    CHECK(server.count("PROPFIND") > 0, "asked about with PROPFIND, as a named server is");
    CHECK(!resolver.IsContextDependentPath(url), "an address means the same server in every context");

    CHECK(resolver.CreateIdentifier("WEBDAVS://NAS.Example.com:443/a/../b.usd") == "webdavs://nas.example.com/b.usd",
          "webdavs:// is normalized as a URL, its default port dropped: %s",
          resolver.CreateIdentifier("WEBDAVS://NAS.Example.com:443/a/../b.usd").c_str());
    CHECK(resolver.CreateIdentifier("../tex/a.png", ArResolvedPath("webdav://192.168.1.5:5000/shots/s.usd")) ==
              "webdav://192.168.1.5:5000/tex/a.png",
          "a relative path against an address stays on that server");
    CHECK(resolver.Resolve("webdav://studio/shots/shot.usda").empty(),
          "a plain name that isn't configured is still a name, and not looked up as a host");
}

USDCC_TEST(assets_webdav_by_address_logs_in_under_the_address) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "nas";
    writeScene(folder.root, "nas", true);
    folder.basicAuth = "ada:secret";
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    ArResolver& resolver = ArGetResolver();
    const std::string port = std::to_string(server.port());
    const std::string url = "webdav://127.0.0.1:" + port + "/chars/tex.txt";
    allowHostOfUrl(url);

    CHECK(resolver.Resolve(url).empty() && !sentCredential(server), "with no login saved, nothing is sent and the server refuses");

    // Saved under the host: 127.0.0.1, as USDCC_ASSETS_127_0_0_1_* here.
    TfSetenv("USDCC_ASSETS_127_0_0_1_USER", "ada");
    TfSetenv("USDCC_ASSETS_127_0_0_1_PASSWORD", "secret");
    forgetLookups();
    CHECK(!resolver.Resolve(url).empty() && sentCredential(server), "a login saved under the host is used");
    CHECK(openedContent(resolver.Resolve(url).GetPathString()) == "nas texture", "and the file opens");

    // One saved under host and port wins over the host's.
    TfSetenv("USDCC_ASSETS_127_0_0_1_PASSWORD", "wrong");
    TfSetenv("USDCC_ASSETS_127_0_0_1_" + port + "_USER", "ada");
    TfSetenv("USDCC_ASSETS_127_0_0_1_" + port + "_PASSWORD", "secret");
    forgetLookups();
    CHECK(!resolver.Resolve("webdav://127.0.0.1:" + port + "/chars/geo.usda").empty(),
          "a login saved under host:port is used before the host's");

    TfUnsetenv("USDCC_ASSETS_127_0_0_1_USER");
    TfUnsetenv("USDCC_ASSETS_127_0_0_1_PASSWORD");
    TfUnsetenv("USDCC_ASSETS_127_0_0_1_" + port + "_USER");
    TfUnsetenv("USDCC_ASSETS_127_0_0_1_" + port + "_PASSWORD");
}

// --- Phase 3 ----------------------------------------------------------------------------

USDCC_TEST(assets_mirror_takes_over_from_a_dead_url) {
    Net net;
    TwoServers servers(net);
    const std::string dead = "http://127.0.0.1:" + std::to_string(usdcc::test::unusedPort());
    servers.config.endpoints["prod"].url = dead;
    servers.config.endpoints["prod"].mirrors = {servers.prod.url()};
    setDefaultConfig(servers.config);
    ArResolverContextBinder binder(servers.context("prod"));
    ArResolver& resolver = ArGetResolver();

    const ArResolvedPath resolved = resolver.Resolve("webdav://studio/chars/tex.txt");
    CHECK(!resolved.empty(), "with the endpoint's own URL dead, its mirror answers");
    CHECK(openedContent(resolved.GetPathString()) == "prod texture", "and delivers the file");
    CHECK(isMarkedDown(dead) && !isMarkedDown(servers.prod.url()), "the dead URL is remembered as down");
    const fs::path cached = DiskCache::shared().fileFor(servers.config.endpoints["prod"], "/chars/tex.txt", Entry()).parent_path();
    CHECK(fs::exists(cached), "the file is cached as the endpoint's, whichever URL delivered it");

    servers.config.endpoints["prod"].mirrors.clear();
    setDefaultConfig(servers.config);
    ArResolverContextBinder unmirrored(servers.context("prod"));
    CHECK(resolver.Resolve("webdav://studio/chars/tex.txt").empty(), "without the mirror, it doesn't resolve");
}

USDCC_TEST(assets_offline_resolves_and_opens_from_the_cache) {
    Net net;
    TwoServers servers(net);
    std::string tex;
    {
        const UsdStageRefPtr stage = UsdStage::Open("webdav://studio/shots/shot.usda", servers.context("test"));
        CHECK(stage, "online, the stage opens");
        if (!stage) return;
        tex = assetAttribute(stage, "/Shot/Hero", "tex");
        CHECK(openedContent(tex) == "test texture", "and one of its two files is opened");
    }
    setOffline(true);
    servers.test.forgetRequests();
    servers.prod.forgetRequests();
    {
        const UsdStageRefPtr stage = UsdStage::Open("webdav://studio/shots/shot.usda", servers.context("test"));
        CHECK(stage && stringAttribute(stage, "/Shot/Hero", "origin") == "test" &&
                  stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "prod",
              "offline, it opens the same, TEST's model over PROD's");
        CHECK(openedContent(tex) == "test texture", "the file opened before opens");
        ArResolverContextBinder binder(servers.context("test"));
        CHECK(ArGetResolver().Resolve("webdav://studio/chars/wood grain.txt").empty(), "one never downloaded is missing");
        CHECK(listFolder(*Context(servers.config, "test").stack("webdav", "studio"), "/chars").status == Status::Unreachable,
              "and nothing can be browsed");
    }
    CHECK(servers.test.requests().empty() && servers.prod.requests().empty(), "no server was asked anything: %d and %d requests",
          int(servers.test.requests().size()), int(servers.prod.requests().size()));
    setOffline(false);
    ArResolverContextBinder binder(servers.context("test"));
    CHECK(!ArGetResolver().Resolve("webdav://studio/chars/wood grain.txt").empty(), "back online, it resolves");

    Config offlineConfig = servers.config;
    offlineConfig.offline = true;
    setDefaultConfig(offlineConfig);
    CHECK(isOffline(), "\"offline\" in the configuration turns it on");
}

USDCC_TEST(assets_cache_trims_to_its_limit) {
    Net net;
    DiskCache cache(net.root / "own-cache");
    Endpoint endpoint;
    endpoint.id = "prod";
    endpoint.scheme = "webdav";
    endpoint.url = "https://dav.example.com";
    std::vector<Entry> versions(5);
    const auto now = fs::file_time_type::clock::now();
    for (int i = 0; i < 5; ++i) {
        versions[i].etag = "v" + std::to_string(i);
        const Result<fs::path> file = cache.ensure(endpoint, "/big.bin", versions[i], [&](const fs::path& into) {
            writeFile(into, std::string(1000, char('a' + i)));
            return Result<Entry>::success(versions[i]);
        });
        CHECK(file.ok(), "version %d is cached", i);
        // Last used: version 0 longest ago.
        fs::path record = file.value;
        record += ".meta";
        fs::last_write_time(record, now - std::chrono::minutes(50 - 10 * i));
    }
    CHECK(cache.size() == 5000, "five versions of 1000 bytes: %d", int(cache.size()));
    cache.setLimit(2500);
    cache.trim();
    CHECK(cache.size() == 5000, "a version handed out a moment ago isn't removed");
    cache.trim(std::chrono::seconds(0));
    CHECK(cache.size() == 2000, "trimmed to within the limit: %d bytes", int(cache.size()));
    CHECK(!fs::exists(cache.fileFor(endpoint, "/big.bin", versions[0])) && !fs::exists(cache.fileFor(endpoint, "/big.bin", versions[2])) &&
              fs::exists(cache.fileFor(endpoint, "/big.bin", versions[3])) && fs::exists(cache.fileFor(endpoint, "/big.bin", versions[4])),
          "the ones used longest ago went, the two used last stayed");

    const std::optional<std::pair<fs::path, Entry>> any = cache.findAny(endpoint, "/big.bin");
    CHECK(any && any->second.etag == "v4", "and the one used last is what offline mode finds: %s", any ? any->second.etag.c_str() : "none");
    CHECK(!cache.findAny(endpoint, "/other.bin"), "nothing for a path that was never cached");
}

USDCC_TEST(assets_cache_waits_for_another_process_downloading) {
    Net net;
    DiskCache cache(net.root / "own-cache");
    Endpoint endpoint;
    endpoint.id = "prod";
    endpoint.scheme = "webdav";
    endpoint.url = "https://dav.example.com";
    Entry version;
    version.etag = "one";
    int downloads = 0;
    const DiskCache::Download download = [&downloads, &version](const fs::path& into) {
        ++downloads;
        writeFile(into, "mine");
        return Result<Entry>::success(version);
    };

    // Another process: its lock is there, and a moment later so is the file.
    const fs::path file = cache.fileFor(endpoint, "/shared.bin", version);
    fs::path lock = file;
    lock += ".lock";
    fs::create_directories(lock);
    std::thread other([&file, &lock]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        writeFile(file, "theirs");
        fs::remove(lock);
    });
    const Result<fs::path> waited = cache.ensure(endpoint, "/shared.bin", version, download);
    other.join();
    CHECK(waited.ok() && downloads == 0 && readFile(waited.value) == "theirs", "a version another process is downloading is waited for: %d downloads",
          downloads);

    // A lock nobody has touched for minutes was left by a crash.
    Entry second;
    second.etag = "two";
    fs::path stale = cache.fileFor(endpoint, "/shared.bin", second);
    stale += ".lock";
    fs::create_directories(stale);
    fs::last_write_time(stale, fs::file_time_type::clock::now() - std::chrono::minutes(5));
    const auto started = std::chrono::steady_clock::now();
    const Result<fs::path> taken = cache.ensure(endpoint, "/shared.bin", second, download);
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    CHECK(taken.ok() && downloads == 1 && readFile(taken.value) == "mine" && took.count() < 5000,
          "a stale lock is taken over: %d downloads in %d ms", downloads, int(took.count()));
    CHECK(!fs::exists(stale), "and the lock is gone afterwards");
}

USDCC_TEST(assets_refresh_context_reads_the_configuration_again) {
    Net net;
    TwoServers servers(net);
    const fs::path file = net.root / "assets.json";
    const auto json = [&servers](const char* stack) {
        return std::string("{ \"environment\": \"prod\", \"endpoints\": { ") + "\"prod\": { \"scheme\": \"webdav\", \"url\": \"" +
               servers.prod.url() + "\" }, \"test\": { \"scheme\": \"webdav\", \"url\": \"" + servers.test.url() +
               "\" } }, \"environments\": { \"prod\": { \"webdav\": { \"studio\": " + stack + " } } } }";
    };
    writeFile(file, json("[\"prod\"]"));
    TfSetenv("USDCC_ASSETS_CONFIG", toUtf8(file));
    useDefaultConfigFile();
    setLookupLifetime(std::chrono::milliseconds(60000));

    CHECK(deliveredBy("webdav://studio/chars/hero.usda") == "prod", "the file's configuration is used: %s",
          deliveredBy("webdav://studio/chars/hero.usda").c_str());
    writeFile(file, json("[\"test\", \"prod\"]"));
    CHECK(deliveredBy("webdav://studio/chars/hero.usda") == "prod", "a changed file changes nothing by itself");
    ArGetResolver().RefreshContext(ArResolverContext(*defaultContext()));
    CHECK(deliveredBy("webdav://studio/chars/hero.usda") == "test", "RefreshContext reads it again, and forgets what servers answered: %s",
          deliveredBy("webdav://studio/chars/hero.usda").c_str());

    TfUnsetenv("USDCC_ASSETS_CONFIG");
    setLookupLifetime(std::chrono::milliseconds(0));
}

USDCC_TEST(assets_downloads_report_progress_and_can_be_cancelled) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "web";
    for (const char* name : {"one.bin", "two.bin", "three.bin"}) writeFile(folder.root / name, std::string(3 * 1024 * 1024, 'x'));
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    Config config;
    config.httpAllow = {"*"};
    setDefaultConfig(config);

    struct Listener : ActivityListener {
        std::atomic<int> starts{0};
        std::atomic<int> steps{0};
        std::atomic<int> ends{0};
        std::atomic<bool> carryOn{true};
        std::atomic<int> lastStatus{-1};
        std::atomic<uint64_t> most{0};
        void started(const std::string&) override { ++starts; }
        bool advanced(const std::string&, uint64_t done, uint64_t) override {
            ++steps;
            if (done > most) most = done;
            return carryOn;
        }
        void finished(const std::string&, Status status) override {
            ++ends;
            lastStatus = int(status);
        }
    };
    const std::shared_ptr<Listener> listener = std::make_shared<Listener>();
    setActivityListener(listener);
    ArResolver& resolver = ArGetResolver();

    const std::shared_ptr<ArAsset> one = resolver.OpenAsset(resolver.Resolve(server.url() + "/one.bin"));
    CHECK(one && one->GetSize() == 3 * 1024 * 1024, "a download finishes");
    CHECK(listener->starts == 1 && listener->ends == 1 && listener->lastStatus == int(Status::Ok) && listener->steps > 0 &&
              listener->most == 3 * 1024 * 1024,
          "and the listener sees it start, advance and finish: %d steps to %d bytes", listener->steps.load(), int(listener->most.load()));

    listener->carryOn = false;
    const ArResolvedPath two = resolver.Resolve(server.url() + "/two.bin");
    CHECK(!resolver.OpenAsset(two) && listener->lastStatus == int(Status::Cancelled), "the listener saying no cancels a download");
    CHECK(cachedFiles(net.root / "cache", ".bin") == 1 && cachedFiles(net.root / "cache", ".part") == 0, "leaving nothing in the cache");
    listener->carryOn = true;
    CHECK(resolver.OpenAsset(two), "which then downloads when asked again");

    const ArResolvedPath three = resolver.Resolve(server.url() + "/three.bin");
    folder.delayMs = 400;
    const int startsBefore = listener->starts;
    std::shared_ptr<ArAsset> opened;
    std::thread opener([&opened, &three]() { opened = ArGetResolver().OpenAsset(three); });
    // Once it has started: it then waits for the slow server's reply.
    for (int i = 0; i < 2000 && listener->starts == startsBefore; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    cancelDownloads();
    opener.join();
    folder.delayMs = 0;
    CHECK(!opened && listener->lastStatus == int(Status::Cancelled), "cancelDownloads() stops one that is running");
    CHECK(resolver.OpenAsset(three), "and not ones started afterwards");
}
#endif  // USDCC_ASSETS_WEBDAV_PROTOCOL_DIR

#ifdef USDCC_ASSETS_S3_PROTOCOL_DIR
// --- s3:// (docs/done/S3_RESOLVER.md §10) ------------------------------------------------

namespace {

using usdcc::test::S3Server;

// An S3 server in the test program, over `root`.
struct S3 {
    S3Server bucket;
    TestServer server;

    S3(const fs::path& root, const std::string& name, const std::string& region)
        : server([this](const ServerRequest& request) { return usdcc::test::serveS3(bucket, request); }) {
        bucket.root = root;
        bucket.bucket = name;
        bucket.region = region;
    }
};

// Every page of a folder, as a listing.
Result<std::vector<Entry>> allPagesOf(Transport& transport, const Endpoint& endpoint, const std::string& folder, Cancel& cancel) {
    std::vector<Entry> entries;
    std::string from;
    for (int page = 0; page < 100; ++page) {
        Result<EntryPage> listed = transport.listPage(endpoint, folder, from, cancel);
        if (!listed.ok()) return Result<std::vector<Entry>>::failure(listed.status, listed.message);
        entries.insert(entries.end(), listed.value.entries.begin(), listed.value.entries.end());
        from = listed.value.next;
        if (from.empty()) break;
    }
    return Result<std::vector<Entry>>::success(std::move(entries));
}

// The value of an environment variable for as long as it lives, and none afterwards.
struct EnvVar {
    std::string name;
    EnvVar(std::string variable, const std::string& value) : name(std::move(variable)) { TfSetenv(name, value); }
    ~EnvVar() { TfUnsetenv(name); }
};

}  // namespace

// docs/done/ASSET_PATH_ACTIONS.md §8: S3 describes its options, for the Asset Servers editor's
// fields.
USDCC_TEST(assets_s3_describes_its_options) {
    Net net;
    const std::shared_ptr<Transport> transport = transportFor("s3");
    CHECK(transport, "the S3 plugin registered its transport");
    if (!transport) return;
    const std::vector<OptionField> fields = transport->optionFields();
    CHECK(fields.size() == 2 && fields[0].key == "region" && fields[0].type == OptionField::Type::Text &&
              fields[1].key == "bucketInHost" && fields[1].type == OptionField::Type::Flag &&
              fields[1].defaultValue == "false",
          "a region, as text, and the bucket in the host name, a flag that is off");
    for (const OptionField& field : fields) CHECK(!field.label.empty() && !field.tip.empty(), "each with a label and a tip");
    CHECK(transport->urlHint().find("s3://<bucket>") != std::string::npos, "and a line on what its URLs look like");
}

USDCC_TEST(assets_s3_lists_stats_and_fetches) {
    Net net;
    S3 s3(net.root / "bucket", "assets", "eu-central-1");
    s3.bucket.accessKey = "AKIDS3TEST";
    writeScene(net.root / "bucket/prod", "prod", true);
    writeFile(net.root / "bucket/prod/chars/plus+eq=(1)@x.txt", "awkward");
    writeFile(net.root / "bucket/other/not-ours.txt", "outside the prefix");
    const EnvVar user("USDCC_ASSETS_S3TEST_USER", "AKIDS3TEST");
    const EnvVar password("USDCC_ASSETS_S3TEST_PASSWORD", "secret");
    Endpoint endpoint;
    endpoint.id = "prod";
    endpoint.scheme = "s3";
    endpoint.url = s3.server.url() + "/assets/prod";
    endpoint.credential = "s3test";
    const std::shared_ptr<Transport> transport = transportFor("s3");
    CHECK(transport && transport->canList(), "the S3 plugin registered its transport, which lists");
    if (!transport) return;
    Cancel cancel;
    Progress progress;

    Result<std::vector<Entry>> listed = allPagesOf(*transport, endpoint, "/chars", cancel);
    CHECK(listed.ok() && listed.value.size() == 5, "a folder lists its five keys: %s %d %s", statusName(listed.status),
          int(listed.value.size()), listed.message.c_str());
    CHECK(s3.bucket.wrongRegion == 1, "after one refusal for the region (us-east-1 until told), which named eu-central-1: %d",
          s3.bucket.wrongRegion.load());
    std::sort(listed.value.begin(), listed.value.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    if (listed.value.size() == 5) {
        CHECK(listed.value[2].name == "plus+eq=(1)@x.txt" && listed.value[4].name == "wood grain.txt", "with their real names: '%s'",
              listed.value[2].name.c_str());
        const Entry& tex = listed.value[3];
        CHECK(tex.name == "tex.txt" && !tex.isFolder && tex.size == 12 && !tex.etag.empty() && tex.modified == 1700000000.0,
              "and each one's size, ETag and time: %d bytes, %s, %.0f", int(tex.size), tex.etag.c_str(), tex.modified);
    }
    listed = allPagesOf(*transport, endpoint, "/", cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[0].isFolder && listed.value[1].isFolder,
          "the endpoint's root lists its two folders, not the bucket's: %d", int(listed.value.size()));
    const Result<std::vector<Entry>> nowhere = allPagesOf(*transport, endpoint, "/nowhere", cancel);
    CHECK(nowhere.ok() && nowhere.value.empty(), "a folder no key is in is empty: S3 can't tell it from one that isn't there");
    const Result<std::vector<Entry>> fileAsFolder = allPagesOf(*transport, endpoint, "/chars/tex.txt", cancel);
    CHECK(fileAsFolder.ok() && fileAsFolder.value.empty(), "and so is a file asked for as a folder");
    CHECK(s3.bucket.wrongRegion == 1, "the region is remembered: no second refusal");

    s3.bucket.pageSize = 2;
    const Result<EntryPage> first = transport->listPage(endpoint, "/chars", std::string(), cancel);
    CHECK(first.ok() && first.value.entries.size() == 2 && !first.value.next.empty(), "a page of two keys says where the next starts");
    listed = allPagesOf(*transport, endpoint, "/chars", cancel);
    CHECK(listed.ok() && listed.value.size() == 5, "page after page: all five, once each (%d)", int(listed.value.size()));
    const Result<ListedPage> browsed = listFolderPage(Stack{"prod", "s3", "", {endpoint}}, "/chars");
    CHECK(browsed.ok() && browsed.value.entries.size() == 2 && !browsed.value.next.empty() &&
              listFolderPage(Stack{"prod", "s3", "", {endpoint}}, "/chars", browsed.value.next).value.entries.size() == 2,
          "and browsing goes a page at a time, from where the last one ended");
    s3.bucket.pageSize = 1000;

    const Result<Entry> stat = transport->stat(endpoint, "/chars/plus+eq=(1)@x.txt", cancel);
    CHECK(stat.ok() && stat.value.size == 7 && !stat.value.isFolder, "a key with + = ( ) @ in it stats, escaped as S3 signs it: %s %s",
          statusName(stat.status), stat.message.c_str());
    CHECK(transport->stat(endpoint, "/chars/wood%20grain.txt", cancel).ok(), "a path spelling a space with an escape too");
    CHECK(transport->stat(endpoint, "/chars/nothing.txt", cancel).status == Status::Missing, "a missing key is missing");
    const Result<Entry> root = transport->stat(endpoint, "/", cancel);
    CHECK(root.ok() && root.value.isFolder, "the endpoint's root stats as a folder");
    CHECK(transport->stat(endpoint, "/chars", cancel).status == Status::Missing,
          "a folder isn't a key: resolving asks for files, and a folder is no file");
    CHECK(transport->list(endpoint, "/chars", cancel).status == Status::NotSupported,
          "resolving doesn't list: it asks for each file (HEAD), as a folder of thousands is pages of requests");

    const fs::path into = net.root / "fetched.txt";
    const Result<Entry> fetched = transport->fetch(endpoint, "/chars/wood grain.txt", into, std::string(), progress, cancel);
    CHECK(fetched.ok() && readFile(into) == "prod grain", "a key with a space fetches: %s", fetched.message.c_str());
    CHECK(transport->fetch(endpoint, "/chars/wood grain.txt", into, fetched.value.etag, progress, cancel).status == Status::NotModified,
          "asked with the ETag it has, the server says not modified");

    s3.bucket.missingIs403 = true;
    const Result<Entry> refused = transport->stat(endpoint, "/chars/nothing.txt", cancel);
    CHECK(refused.status == Status::NotAllowed && refused.message.find("s3:ListBucket") != std::string::npos,
          "without s3:ListBucket, a missing key is refused, and says why: %s", refused.message.c_str());
    s3.bucket.missingIs403 = false;
    s3.bucket.refuseList = true;
    const Result<std::vector<Entry>> refusedList = allPagesOf(*transport, endpoint, "/chars", cancel);
    CHECK(refusedList.status == Status::NotAllowed && refusedList.message.find("AccessDenied") != std::string::npos &&
              refusedList.message.find("s3:ListBucket") != std::string::npos &&
              refusedList.message.find("signed with credential 's3test'") != std::string::npos,
          "a refused listing names S3's code, the credential and the permission: %s", refusedList.message.c_str());
    s3.bucket.refuseList = false;

    endpoint.credential = "nobody-saved-this";
    const Result<std::vector<Entry>> unsignedList = allPagesOf(*transport, endpoint, "/chars", cancel);
    CHECK(unsignedList.status == Status::NotAllowed && unsignedList.message.find("nothing is saved under credential") != std::string::npos,
          "a credential id nothing knows goes unsigned, and is refused saying so: %s", unsignedList.message.c_str());
}

USDCC_TEST(assets_s3_stage_composes_through_two_buckets) {
    Net net;
    S3 prod(net.root / "prod", "prod-assets", "us-east-1");
    S3 test(net.root / "test", "test-assets", "us-east-1");
    writeScene(net.root / "prod", "prod", true);
    writeScene(net.root / "test", "test", false);
    Config config;
    Endpoint prodEndpoint;
    prodEndpoint.id = "prod";
    prodEndpoint.scheme = "s3";
    prodEndpoint.url = prod.server.url() + "/prod-assets";
    prodEndpoint.readOnly = true;
    Endpoint testEndpoint = prodEndpoint;
    testEndpoint.id = "test";
    testEndpoint.url = test.server.url() + "/test-assets";
    testEndpoint.readOnly = false;
    config.environment = "test";
    config.endpoints["prod"] = prodEndpoint;
    config.endpoints["test"] = testEndpoint;
    config.environments["prod"]["s3"]["studio"] = {"prod"};
    config.environments["test"]["s3"]["studio"] = {"test", "prod"};
    setDefaultConfig(config);

    const UsdStageRefPtr stage = UsdStage::Open("s3://studio/shots/shot.usda", ArResolverContext(Context(config, "test")));
    CHECK(stage, "a stage opens from two buckets");
    if (!stage) return;
    CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "test" && stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "prod",
          "the model from TEST, its sublayer from PROD");
    CHECK(openedContent(assetAttribute(stage, "/Shot/Hero", "grain")) == "test grain",
          "a texture with a space in its name opens TEST's: %s", assetAttribute(stage, "/Shot/Hero", "grain").c_str());
    int listings = 0;
    for (const TestServer* server : {&prod.server, &test.server}) {
        for (const ServerRequest& request : server->requests()) {
            if (request.target.find("list-type") != std::string::npos) ++listings;
        }
    }
    CHECK(listings == 0, "resolving asked for each file, and listed no folder: %d listings", listings);
}

USDCC_TEST(assets_s3_aws_credentials) {
    Net net;
    S3 s3(net.root / "bucket", "assets", "us-east-1");
    writeFile(net.root / "bucket/a.txt", "a");
    const fs::path aws = net.root / "aws";
    writeFile(aws / "credentials", "[render]\naws_access_key_id = AKIDRENDER\naws_secret_access_key = secret\n");
    writeFile(aws / "process.json",
              "{\"Version\": 1, \"AccessKeyId\": \"AKIDPROCESS\", \"SecretAccessKey\": \"secret\", "
              "\"SessionToken\": \"token-from-the-process\", \"Expiration\": \"2099-01-01T00:00:00Z\"}");
#if defined(_WIN32)
    // The path as Windows writes it: type takes a '/' for a switch.
    const std::u8string native = (aws / "process.json").u8string();
    const std::string printIt = "type \"" + std::string(native.begin(), native.end()) + "\"";
#else
    const std::string printIt = "cat '" + toUtf8(aws / "process.json") + "'";
#endif
    writeFile(aws / "config", "[profile sso]\nregion = eu-west-1\ncredential_process = " + printIt + "\n");
    const EnvVar credentials("AWS_SHARED_CREDENTIALS_FILE", toUtf8(aws / "credentials"));
    const EnvVar configFile("AWS_CONFIG_FILE", toUtf8(aws / "config"));
    const EnvVar noEc2("AWS_EC2_METADATA_DISABLED", "true");
    const std::shared_ptr<Transport> transport = transportFor("s3");
    if (!transport) return;
    Cancel cancel;
    Endpoint endpoint;
    endpoint.id = "prod";
    endpoint.scheme = "s3";
    endpoint.url = s3.server.url() + "/assets";

    s3.bucket.accessKey = "AKIDRENDER";
    endpoint.credential = "aws:render";
    CHECK(transport->stat(endpoint, "/a.txt", cancel).ok(), "a profile's keys in the shared credentials file sign");

    s3.bucket.accessKey = "AKIDPROCESS";
    endpoint.credential = "aws:sso";
    const Result<Entry> fromProcess = transport->stat(endpoint, "/a.txt", cancel);
    CHECK(fromProcess.ok(), "a profile's credential_process signs: %s", fromProcess.message.c_str());
    {
        std::lock_guard<std::mutex> lock(s3.bucket.mutex);
        CHECK(!s3.bucket.sessionTokens.empty() && s3.bucket.sessionTokens.back() == "token-from-the-process",
              "with the session token it printed");
    }

    endpoint.credential = "aws:nobody";
    const Result<Entry> none = transport->stat(endpoint, "/a.txt", cancel);
    CHECK(none.status == Status::NotAllowed && none.message.find("isn't in the AWS shared files") != std::string::npos,
          "a profile that isn't there goes unsigned, and the refusal says where it was looked for: %s", none.message.c_str());

    const EnvVar key("AWS_ACCESS_KEY_ID", "AKIDENVIRONMENT");
    const EnvVar secret("AWS_SECRET_ACCESS_KEY", "secret");
    s3.bucket.accessKey = "AKIDENVIRONMENT";
    endpoint.credential = "aws";
    CHECK(transport->stat(endpoint, "/a.txt", cancel).ok(), "\"aws\" takes the environment's keys first");
}

// An S3 server by its address (docs/done/S3_RESOLVER.md §3.3), as a NAS on the network: https://
// only. The test server has no TLS, as most NAS
// servers haven't: it is refused, saying so, and never asked over plain http:// instead.
// Named in the configuration with an http:// URL, the same server is asked as it says:
// its buckets at its root, a stage from it, a relative path anchored on it.
USDCC_TEST(assets_s3_server_by_address) {
    Net net;
    S3 s3(net.root / "bucket", "media", "us-east-1");
    s3.bucket.accessKey = "AKIDNAS";
    writeScene(net.root / "bucket", "nas", true);
    const std::string authority = "127.0.0.1:" + std::to_string(s3.server.port());
    const std::string uri = "s3://" + authority + "/media/shots/shot.usda";
    ArResolver& resolver = ArGetResolver();

    CHECK(resolver.Resolve(uri).empty(), "an address nobody allowed doesn't resolve");
    allowHostOfUrl(uri);
    const EnvVar user("USDCC_ASSETS_127_0_0_1_USER", "AKIDNAS");
    const EnvVar password("USDCC_ASSETS_127_0_0_1_PASSWORD", "secret");
    const auto plainRequests = [&s3]() { return s3.server.count("GET") + s3.server.count("HEAD"); };
    const auto before = plainRequests();
    const Result<std::vector<ListedEntry>> noTls = listUri("s3://" + authority + "/", *defaultContext());
    CHECK(!noTls.ok() && noTls.message.find("has no TLS") != std::string::npos &&
              noTls.message.find("http:// URL") != std::string::npos,
          "a server without TLS is refused, saying how to ask it over http://: %s", noTls.message.c_str());
    CHECK(plainRequests() == before, "and nothing is asked over plain http:// instead");
    CHECK(!UsdStage::Open(uri), "nor does a stage open from it");

    // As configured: plain http://, because the configuration says so.
    Config config;
    Endpoint nas;
    nas.id = "nas";
    nas.scheme = "s3";
    nas.url = s3.server.url();
    nas.credential = "127.0.0.1";
    config.endpoints["nas"] = nas;
    const std::shared_ptr<Transport> transport = transportFor("s3");
    if (!transport) return;
    Cancel cancel;
    const Result<std::vector<Entry>> buckets = allPagesOf(*transport, nas, "/", cancel);
    CHECK(buckets.ok() && buckets.value.size() == 1 && buckets.value[0].name == "media" && buckets.value[0].isFolder,
          "configured with http://, the server's root lists its buckets: %s", buckets.message.c_str());
    const Result<std::vector<Entry>> shots = allPagesOf(*transport, nas, "/media/shots", cancel);
    CHECK(shots.ok() && shots.value.size() == 1, "and a bucket's folder its files: %s", shots.message.c_str());
    CHECK(transport->stat(nas, "/media/shots/shot.usda", cancel).ok(), "and a file is found");
}

USDCC_TEST(assets_s3_bucket_by_itself) {
    Net net;
    S3 s3(net.root / "bucket", "open-bucket", "eu-west-2");
    writeScene(net.root / "bucket", "bucket", true);
    // Where AWS's tools send a bucket's requests instead of AWS: here.
    const EnvVar endpointUrl("AWS_ENDPOINT_URL_S3", s3.server.url());
    const EnvVar noEc2("AWS_EC2_METADATA_DISABLED", "true");
    Config config;
    Endpoint named;
    named.id = "named";
    named.scheme = "s3";
    named.url = s3.server.url() + "/open-bucket";
    config.endpoints["named"] = named;
    config.environments["other"]["s3"]["configured-name"] = {"named"};
    setDefaultConfig(config);
    ArResolver& resolver = ArGetResolver();

    CHECK(resolver.Resolve("s3://open-bucket/shots/shot.usda").empty(), "a bucket nobody allowed doesn't resolve");
    CHECK(listUri("s3://open-bucket/shots", Context(config, "")).status == Status::NotAllowed, "nor lists");
    s3.bucket.accessKey = "AKIDSOMEONEELSE";
    allowHostOfUrl("s3://open-bucket/");
    const Result<std::vector<ListedEntry>> refused = listUri("s3://open-bucket/shots", Context(config, ""));
    CHECK(refused.status == Status::NotAllowed && refused.message.find("s3://open-bucket:<port>/<bucket>/") != std::string::npos,
          "a refused bucket on AWS says how a server on the network is written: %s", refused.message.c_str());
    s3.bucket.accessKey.clear();
    forgetHostAnswers();
    allowHostOfUrl("s3://open-bucket/shots/shot.usda");
    const std::string resolved = resolver.Resolve("s3://open-bucket/shots/shot.usda").GetPathString();
    CHECK(resolved == "s3://open-bucket/shots/shot.usda", "once the user opened it, it resolves, with no stack id: %s", resolved.c_str());
    const UsdStageRefPtr stage = UsdStage::Open("s3://open-bucket/shots/shot.usda");
    CHECK(stage && stringAttribute(stage, "/Shot/Hero", "origin") == "bucket", "and opens, with its reference beside it");
    // A HEAD's refusal names no region; the byte asked for after it does.
    CHECK(s3.bucket.wrongRegion == 2, "finding the bucket's region from one HEAD's refusal and its GET's, once: %d",
          s3.bucket.wrongRegion.load());
    const Result<std::vector<ListedEntry>> listed = listUri("s3://open-bucket/shots", Context(config, ""));
    CHECK(listed.ok() && listed.value.size() == 1, "and lists, for the picker: %s", listed.message.c_str());

    allowHostOfUrl("s3://configured-name/x.usda");
    CHECK(resolver.Resolve("s3://configured-name/shots/shot.usda").empty(),
          "a name some environment has is never taken for a bucket, allowed or not");
    TfSetenv("USDCC_S3_ALLOW", "open-*");
    forgetHostAnswers();
    CHECK(bucketAllowed("open-bucket") && !bucketAllowed("closed-bucket"), "USDCC_S3_ALLOW allows by pattern");
    TfUnsetenv("USDCC_S3_ALLOW");
}
#endif  // USDCC_ASSETS_S3_PROTOCOL_DIR

#ifdef USDCC_ASSETS_ASSETSERVER_PROTOCOL_DIR
// --- usdcc:// (docs/in-progress/ASSET_SERVER.md §10, docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §5.3) ---

namespace {

using usdcc::test::AssetServerFake;

// An asset server in the test program, over `root` as its library "show": the API on one
// port, the store on another, and a login for it saved as "assets".
struct AssetServer {
    AssetServerFake fake;
    TestServer api;
    TestServer store;
    ScopedMemoryStore logins;
    Endpoint endpoint;
    Config config;

    explicit AssetServer(const fs::path& root)
        : api([this](const ServerRequest& request) { return usdcc::test::serveAssetServerApi(fake, request); }),
          store([this](const ServerRequest& request) { return usdcc::test::serveAssetServerStore(fake, request); }) {
        fake.root = root;
        fake.storeUrl = store.url();
        fs::create_directories(root);
        Credential login;
        login.token = fake.token;
        logins->logins["assets"] = login;
        endpoint.id = "show";
        endpoint.scheme = "usdcc";
        endpoint.url = api.url() + "/api/v1/libraries/show";
        endpoint.credential = "assets";
        config.environment = "prod";
        config.endpoints["show"] = endpoint;
        config.environments["prod"]["usdcc"]["show"] = {"show"};
        setDefaultConfig(config);
    }

    ArResolverContext context() const { return ArResolverContext(Context(config, "prod")); }

    // The API's requests of `method` whose target has `call` in it: "/tree/", "/files/".
    int asked(const std::string& method, const std::string& call) const {
        int count = 0;
        for (const ServerRequest& request : api.requests()) {
            if (request.method == method && request.target.find(call) != std::string::npos) ++count;
        }
        return count;
    }

    // Every request to the API came with the token, and none to the store with any login.
    bool loginsWentWhereTheyBelong() const {
        for (const ServerRequest& request : api.requests()) {
            const auto sent = request.headers.find("authorization");
            if (sent == request.headers.end() || sent->second != "Bearer " + fake.token) return false;
        }
        return !sentCredential(store) && fake.withLogin == 0 && fake.unsignedRequests == 0;
    }

    void forgetRequests() {
        api.forgetRequests();
        store.forgetRequests();
    }
};

}  // namespace

USDCC_TEST(assets_assetserver_lists_stats_and_fetches) {
    Net net;
    AssetServer server(net.root / "show");
    writeScene(server.fake.root, "prod", true);
    writeFile(server.fake.root / "chars/plus+eq=(1)@x#1.txt", "awkward");
    writeFile(server.fake.root / "chars/.versions/old.txt", "older");
    writeFile(server.fake.root / ".asset_info/assets.json", "{}");
    Endpoint& endpoint = server.endpoint;
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    CHECK(transport && transport->canList() && transport->canPut(), "the plugin registered its transport, which lists and writes");
    if (!transport) return;
    Cancel cancel;
    Progress progress;

    Result<std::vector<Entry>> listed = transport->list(endpoint, "/chars", cancel);
    CHECK(listed.ok() && listed.value.size() == 5, "a folder lists its five files, and not its folder that begins with a dot: %s %d %s",
          statusName(listed.status), int(listed.value.size()), listed.message.c_str());
    if (listed.value.size() == 5) {
        CHECK(listed.value[0].name == "geo.usda" && listed.value[2].name == "plus+eq=(1)@x#1.txt" && listed.value[4].name == "wood grain.txt",
              "by name, with their real names: '%s'", listed.value[2].name.c_str());
        const Entry& tex = listed.value[3];
        CHECK(tex.name == "tex.txt" && !tex.isFolder && tex.size == 12 && tex.etag.size() > 2 && tex.etag.front() == '"' &&
                  tex.modified == 1700000000.0,
              "and each one's size, time and ETag, quoted as the store's header has it: %d bytes, %s, %.0f", int(tex.size), tex.etag.c_str(),
              tex.modified);
    }
    listed = transport->list(endpoint, "/", cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[0].isFolder && listed.value[0].name == "chars" && listed.value[1].isFolder,
          "the library's own folder lists its two folders, and not .asset_info: %d", int(listed.value.size()));
    listed = transport->list(endpoint, "/chars/.versions", cancel);
    CHECK(listed.ok() && listed.value.size() == 1, "a folder that begins with a dot is listed when it's asked for itself");
    CHECK(transport->list(endpoint, "/nowhere", cancel).status == Status::Missing, "a folder that isn't there is missing");
    CHECK(transport->list(endpoint, "/chars/tex.txt", cancel).status == Status::Missing, "and so is a file asked for as a folder");

    const Result<Entry> stat = transport->stat(endpoint, "/chars/wood grain.txt", cancel);
    CHECK(stat.ok() && stat.value.name == "wood grain.txt" && stat.value.size == 10 && !stat.value.etag.empty() &&
              stat.value.modified == 1700000000.0,
          "a file with a space in its name stats: %s %s", statusName(stat.status), stat.message.c_str());
    CHECK(transport->stat(endpoint, "/chars/wood%20grain.txt", cancel).ok(), "a path spelling the space with an escape too");
    const Result<Entry> awkward = transport->stat(endpoint, "/chars/plus+eq=(1)@x#1.txt", cancel);
    CHECK(awkward.ok() && awkward.value.size == 7, "a name with + = ( ) @ # in it stats: %s", statusName(awkward.status));
    CHECK(transport->stat(endpoint, "/chars/nothing.txt", cancel).status == Status::Missing, "a missing file is missing");
    const Result<Entry> root = transport->stat(endpoint, "/", cancel);
    CHECK(root.ok() && root.value.isFolder && transport->stat(endpoint, "/chars", cancel).value.isFolder, "the library and a folder stat as folders");

    const fs::path into = net.root / "fetched.txt";
    server.forgetRequests();
    const Result<Entry> fetched = transport->fetch(endpoint, "/chars/wood grain.txt", into, std::string(), progress, cancel);
    CHECK(fetched.ok() && readFile(into) == "prod grain" && fetched.value.etag == stat.value.etag && fetched.value.size == 10,
          "and fetches, with the ETag the listing has: %s %s", statusName(fetched.status), fetched.message.c_str());
    CHECK(server.asked("GET", "/files/") == 1 && server.store.count("GET") == 1, "in two requests: the server for a URL, the store for the file");
    CHECK(transport->fetch(endpoint, "/chars/wood grain.txt", into, stat.value.etag, progress, cancel).status == Status::NotModified,
          "asked with the ETag it has, the store says not modified");
    CHECK(transport->fetch(endpoint, "/chars/plus+eq=(1)@x#1.txt", into, std::string(), progress, cancel).ok() && readFile(into) == "awkward",
          "the awkward name fetches too");
    CHECK(transport->fetch(endpoint, "/chars", into, std::string(), progress, cancel).status == Status::Missing, "a folder is no file");
    CHECK(transport->fetch(endpoint, "/chars/nothing.txt", into, std::string(), progress, cancel).status == Status::Missing,
          "and a file that isn't there is missing");
    CHECK(server.loginsWentWhereTheyBelong(), "the token went to the server with every request, and nothing to the store but the URL: %d %d",
          server.fake.withLogin.load(), server.fake.unsignedRequests.load());

    // A folder with more entries than the server lists at once.
    server.fake.folderLimit = 2;
    const Result<EntryPage> first = transport->listPage(endpoint, "/chars", std::string(), cancel);
    CHECK(first.ok() && first.value.entries.size() == 2 && !first.value.next.empty(), "a page of two says where the next starts");
    std::vector<std::string> names;
    std::string from;
    for (int page = 0; page < 10; ++page) {
        const Result<EntryPage> each = transport->listPage(endpoint, "/chars", from, cancel);
        if (!each.ok()) break;
        for (const Entry& entry : each.value.entries) names.push_back(entry.name);
        from = each.value.next;
        if (from.empty()) break;
    }
    CHECK(names.size() == 5 && names.front() == "geo.usda" && names.back() == "wood grain.txt", "page after page: all five, once each (%d)",
          int(names.size()));
    const Result<std::vector<Entry>> tooMany = transport->list(endpoint, "/chars", cancel);
    CHECK(tooMany.status == Status::NotSupported, "and isn't listed whole: resolving then asks for each file (%s)", statusName(tooMany.status));
    const Result<ListedPage> browsed = listFolderPage(Stack{"show", "usdcc", "", {endpoint}}, "/chars");
    CHECK(browsed.ok() && browsed.value.entries.size() == 2 && !browsed.value.next.empty() &&
              listFolderPage(Stack{"show", "usdcc", "", {endpoint}}, "/chars", browsed.value.next).value.entries.size() == 2,
          "browsing goes a page at a time, from where the last one ended");
    server.fake.folderLimit = 1000;

    // Logins.
    server.logins->logins["assets"].token = "uas_not-this-one";
    const Result<std::vector<Entry>> wrong = transport->list(endpoint, "/chars", cancel);
    CHECK(wrong.status == Status::NotAllowed && wrong.message.find("isn't one this server knows") != std::string::npos,
          "a wrong token isn't allowed, in the server's words: %s", wrong.message.c_str());
    CHECK(transport->stat(endpoint, "/chars/tex.txt", cancel).status == Status::NotAllowed &&
              transport->fetch(endpoint, "/chars/tex.txt", into, std::string(), progress, cancel).status == Status::NotAllowed,
          "for a stat and a fetch too");
    endpoint.credential = "nobody-saved-this";
    const Result<std::vector<Entry>> unsaved = transport->list(endpoint, "/chars", cancel);
    CHECK(unsaved.status == Status::NotAllowed && unsaved.message.find("nothing is saved under credential 'nobody-saved-this'") != std::string::npos,
          "a credential nothing is saved under says so: %s", unsaved.message.c_str());
    endpoint.credential = "a-password";
    server.logins->logins["a-password"] = {"ada", "secret"};
    const Result<std::vector<Entry>> password = transport->list(endpoint, "/chars", cancel);
    CHECK(password.status == Status::NotAllowed && password.message.find("is a user and password, and an asset server takes a token") != std::string::npos,
          "a login that's a user and password says a token is what's taken: %s", password.message.c_str());
    endpoint.credential.clear();
    const Result<std::vector<Entry>> none = transport->list(endpoint, "/chars", cancel);
    CHECK(none.status == Status::NotAllowed && none.message.find("every asset server needs a login") != std::string::npos,
          "and a server with no credential at all: %s", none.message.c_str());
    endpoint.credential = "assets";
    server.logins->logins["assets"].token = server.fake.token;

    // What isn't an asset server, and one that's down.
    FolderServer folder;
    folder.root = server.fake.root;
    TestServer web([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    writeFile(server.fake.root / "tree/index.html", "<html>");
    Endpoint other = endpoint;
    other.url = web.url();
    const Result<EntryPage> page = transport->listPage(other, "/index.html", std::string(), cancel);
    CHECK(page.status == Status::Error && page.message.find("a library's URL") != std::string::npos,
          "a web server's page isn't a listing, and the URL is asked about: %s %s", statusName(page.status), page.message.c_str());
    // The server's address with the library's name, and the address alone: not a library's
    // URL, and the answer says which one is, where a missing folder would be said otherwise.
    other.url = server.api.url() + "/show";
    const Result<EntryPage> shortUrl = transport->listPage(other, "/", std::string(), cancel);
    CHECK(shortUrl.status == Status::Error &&
              shortUrl.message.find("is it " + server.api.url() + "/api/v1/libraries/show?") != std::string::npos,
          "the server's address and the library's name: the library's URL is offered: %s %s", statusName(shortUrl.status),
          shortUrl.message.c_str());
    other.url = server.api.url() + "/";
    const Result<EntryPage> serverUrl = transport->listPage(other, "/", std::string(), cancel);
    CHECK(serverUrl.status == Status::Error && serverUrl.message.find("/api/v1/libraries/<name>") != std::string::npos &&
              serverUrl.message.find("is it") == std::string::npos,
          "the server's address alone: how a library's URL ends: %s %s", statusName(serverUrl.status), serverUrl.message.c_str());
    other.url = server.api.url() + "/api/v1/libraries/nothing";
    const Result<EntryPage> noLibrary = transport->listPage(other, "/", std::string(), cancel);
    CHECK(noLibrary.status == Status::Missing && noLibrary.message.find("no such library") != std::string::npos,
          "a library the server doesn't have is the server's to say: %s %s", statusName(noLibrary.status), noLibrary.message.c_str());
    server.fake.down = true;
    CHECK(transport->list(endpoint, "/chars", cancel).status == Status::Unreachable && transport->stat(endpoint, "/chars/tex.txt", cancel).status == Status::Unreachable,
          "a 503 is unreachable, not missing");
}

USDCC_TEST(assets_assetserver_stage_opens_and_opens_again_from_the_cache) {
    Net net;
    AssetServer server(net.root / "show");
    writeScene(server.fake.root, "prod", true);
    const std::string stackId = Context(server.config, "prod").stack("usdcc", "show")->id;
    {
        const UsdStageRefPtr stage = UsdStage::Open("usdcc://show/shots/shot.usda", server.context());
        CHECK(stage, "a stage opens from an asset server");
        if (!stage) return;
        CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "prod" && stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "prod",
              "with the model it references and that model's sublayer");
        CHECK(stage->GetRootLayer()->GetResolvedPath().GetPathString() == "usdcc://show~" + stackId + "/shots/shot.usda",
              "the root's resolved path names the stack: %s", stage->GetRootLayer()->GetResolvedPath().GetPathString().c_str());
        CHECK(openedContent(assetAttribute(stage, "/Shot/Hero", "tex")) == "prod texture" &&
                  openedContent(assetAttribute(stage, "/Shot/Hero", "grain")) == "prod grain",
              "its asset attributes open, the one with a space in its name too: %s", assetAttribute(stage, "/Shot/Hero", "grain").c_str());
        CHECK(server.store.count("GET") == 5 && server.asked("GET", "/files/") == 5,
              "five files, each a URL from the server and a download from the store: %d and %d", server.asked("GET", "/files/"),
              server.store.count("GET"));
        CHECK(server.asked("HEAD", "/files/") == 0, "and a listing per folder, not a question per file: %d HEAD", server.asked("HEAD", "/files/"));
        CHECK(server.loginsWentWhereTheyBelong(), "the token went to the server only: %d requests to the store came with a login",
              server.fake.withLogin.load());
    }
    server.forgetRequests();
    const UsdStageRefPtr again = UsdStage::Open("usdcc://show/shots/shot.usda", server.context());
    CHECK(again && stringAttribute(again, "/Shot/Hero", "origin") == "prod", "it opens again");
    CHECK(server.store.count("GET") == 0 && server.asked("GET", "/files/") == 0, "from the cache: no download, and no URL asked for (%d, %d)",
          server.store.count("GET"), server.asked("GET", "/files/"));
    CHECK(server.asked("GET", "/tree/") <= 6 && server.asked("HEAD", "/files/") == 0, "with a listing per folder to see nothing changed: %d",
          server.asked("GET", "/tree/"));

    // A file changed on the server is downloaded again, and only that one.
    writeFile(server.fake.root / "chars/tex.txt", "a new texture");
    server.forgetRequests();
    const UsdStageRefPtr changed = UsdStage::Open("usdcc://show/shots/shot.usda", server.context());
    CHECK(changed && openedContent(assetAttribute(changed, "/Shot/Hero", "tex")) == "a new texture" && server.store.count("GET") == 1,
          "a file that changed on the server is downloaded again, alone: %d", server.store.count("GET"));
}

// Revisions (docs/done/FILE_REVISIONS.md, docs/done/ASSET_PATH_ACTIONS.md §4): the protocol's
// versioning, its calls and what the user may do, against the fake's revisions, which are a file's
// own.
USDCC_TEST(assets_assetserver_revisions_publish_pin_and_label) {
    Net net;
    AssetServer server(net.root / "show");
    const std::string one = "#usda 1.0\n(\n    doc = \"one\"\n    subLayers = [@./geo.usda@]\n)\n";
    writeFile(server.fake.root / "props/crate/crate.usda", one);
    writeFile(server.fake.root / "props/crate/geo.usda", "#usda 1.0\n(\n    doc = \"geo one\"\n)\n");
    writeFile(server.fake.root / "props/crate/tex/wood.txt", "wood");
    writeFile(server.fake.root / "loose.txt", "loose");
    const Endpoint& endpoint = server.endpoint;
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    const std::shared_ptr<Versioning> versioning = versioningFor("usdcc");
    CHECK(transport && versioning, "the plugin registered its versioning beside its transport");
    if (!transport || !versioning) return;
    Cancel cancel;
    Progress progress;
    const auto ops = transport->operations();
    CHECK(ops == std::vector<std::string>({"history", "labels", "move_label", "publish", "put_label", "remove_label", "set_labels"}),
          "its operations: %d", int(ops.size()));

    // Text only.
    Pin pin = versioning->parse("usdcc://show/props/crate/crate.usda@12");
    CHECK(pin.base == "usdcc://show/props/crate/crate.usda" && pin.pin == "12", "a pin after the file's name: %s %s", pin.base.c_str(),
          pin.pin.c_str());
    pin = versioning->parse("../crate/tex/wood.txt@approved");
    CHECK(pin.base == "../crate/tex/wood.txt" && pin.pin == "approved", "a label, in a relative path too");
    CHECK(versioning->parse("usdcc://show/props/wood@2.png").pin.empty() && versioning->parse("usdcc://show/me@studio.txt").pin.empty() &&
              versioning->parse("usdcc://show/props/crate@12/a.usd").pin.empty() && versioning->parse("usdcc://show/props/v@2").pin.empty() &&
              versioning->parse("usdcc://show/props/a.usd@Big").pin.empty(),
          "a folder's '@', a name without an extension, and what isn't a number or a label, is no pin");
    CHECK(versioning->withPin("usdcc://show/props/crate/crate.usda@12", "approved") == "usdcc://show/props/crate/crate.usda@approved" &&
              versioning->withPin("usdcc://show/props/crate/crate.usda@12", "") == "usdcc://show/props/crate/crate.usda" &&
              versioning->withPin("usdcc://show/props/crate/crate.usda", "3") == "usdcc://show/props/crate/crate.usda@3",
          "a pin put, changed or taken away after the name");

    // Before anything is published.
    Result<std::vector<Revision>> listed = versioning->revisions(endpoint, "/props/crate/crate.usda", cancel);
    CHECK(listed.ok() && listed.value.empty(), "nothing published, no revisions: %s %s", statusName(listed.status), listed.message.c_str());

    // Publishing a file, and one directly in the library.
    Result<std::string> called = transport->call(endpoint, "/props/crate/crate.usda", "publish", "{\"note\": \"first look\"}", cancel);
    CHECK(called.ok() && called.value.find("\"revision\": 1") != std::string::npos && called.value.find("geo.usda") == std::string::npos,
          "publishing a file makes its revision 1, and no other file's: %s %s", statusName(called.status),
          (called.ok() ? called.value : called.message).c_str());
    called = transport->call(endpoint, "/loose.txt", "publish", "{}", cancel);
    CHECK(called.ok() && called.value.find("\"revision\": 1") != std::string::npos, "a file directly in the library is published too: %s",
          (called.ok() ? called.value : called.message).c_str());
    called = transport->call(endpoint, "/props/crate/crate.usda", "publish", "{}", cancel);
    CHECK(called.ok() && called.value.find("\"published\": []") != std::string::npos, "unchanged, nothing new: %s",
          (called.ok() ? called.value : called.message).c_str());
    writeFile(server.fake.root / "props/crate/crate.usda", "#usda 1.0\n(\n    doc = \"two\"\n    subLayers = [@./geo.usda@]\n)\n");
    called = transport->call(endpoint, "/props/crate/crate.usda@1", "publish", "{}", cancel);
    CHECK(called.ok() && called.value.find("\"revision\": 2") != std::string::npos, "changed, revision 2, from its pinned path too");
    listed = versioning->revisions(endpoint, "/props/crate/crate.usda@1", cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[0].id == "2" && listed.value[1].id == "1" && listed.value[1].note == "first look" &&
              listed.value[1].by == "anna" && listed.value[1].time > 0,
          "the revisions, newest first, with who, when and the note: %d", int(listed.value.size()));
    listed = versioning->revisions(endpoint, "/props/crate/geo.usda", cancel);
    CHECK(listed.ok() && listed.value.empty(), "the file beside it has none of its own");
    listed = versioning->revisions(endpoint, "/props/crate/tex", cancel);
    CHECK(!listed.ok(), "a folder has no revisions: %s", listed.message.c_str());

    // A folder: each file directly in it that changed.
    called = transport->call(endpoint, "/props/crate", "publish", "{\"note\": \"all\"}", cancel);
    CHECK(called.ok() && called.value.find("props/crate/geo.usda") != std::string::npos &&
              called.value.find("\"unchanged\": [\"props/crate/crate.usda\"]") != std::string::npos &&
              called.value.find("wood.txt") == std::string::npos,
          "a folder's publish: the changed one, the unchanged one listed, nothing below: %s", (called.ok() ? called.value : called.message).c_str());

    // Reading a revision.
    const fs::path into = net.root / "pinned.usda";
    CHECK(transport->fetch(endpoint, "/props/crate/crate.usda@1", into, std::string(), progress, cancel).ok() && readFile(into) == one,
          "a pinned path reads what was published");
    const Result<std::vector<Entry>> files = transport->list(endpoint, "/props/crate", cancel);
    CHECK(files.ok() && files.value.size() == 3, "and the revisions' copies aren't listed: %d", int(files.value.size()));

    // Labels.
    called = transport->call(endpoint, "/props/crate/crate.usda@2", "move_label", "{\"label\": \"approved\", \"revision\": 1}", cancel);
    CHECK(called.ok(), "a label put on revision 1: %s", called.message.c_str());
    listed = versioning->revisions(endpoint, "/props/crate/crate.usda@approved", cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[1].labels == std::vector<std::string>{"approved"} && listed.value[0].labels.empty(),
          "the list says where it is");
    CHECK(transport->fetch(endpoint, "/props/crate/crate.usda@approved", into, std::string(), progress, cancel).ok() && readFile(into) == one,
          "and the label reads that revision");
    CHECK(transport->call(endpoint, "/props/crate/crate.usda", "move_label", "{\"label\": \"approved\", \"revision\": \"2\"}", cancel).ok() &&
              transport->fetch(endpoint, "/props/crate/crate.usda@approved", into, std::string(), progress, cancel).ok() &&
              readFile(into).find("two") != std::string::npos,
          "moved, it reads the other");
    called = transport->call(endpoint, "/props/crate/crate.usda", "move_label", "{\"label\": \"Approved!\", \"revision\": 1}", cancel);
    CHECK(!called.ok() && called.message.find("can't be a label") != std::string::npos, "a label that can't be one is refused here");
    called = transport->call(endpoint, "/props/crate/crate.usda", "move_label", "{\"label\": \"approved\", \"revision\": 9}", cancel);
    CHECK(called.status == Status::Missing && called.message.find("no revision 9") != std::string::npos,
          "a revision that isn't there, in the server's words: %s", called.message.c_str());
    CHECK(transport->call(endpoint, "/props/crate/crate.usda", "remove_label", "{\"label\": \"approved\"}", cancel).ok() &&
              transport->call(endpoint, "/props/crate/crate.usda", "remove_label", "{\"label\": \"approved\"}", cancel).status == Status::Missing,
          "a label taken away, once");
    called = transport->call(endpoint, "/props/crate/crate.usda", "history", std::string(), cancel);
    CHECK(called.ok() && called.value.find("\"file\": \"props/crate/crate.usda\"") != std::string::npos, "history is the server's answer as it is");
    CHECK(transport->call(endpoint, "/props/crate/crate.usda", "delete_everything", "{}", cancel).status == Status::NotSupported,
          "an operation it doesn't have isn't supported");

    // What the user may do.
    Result<std::set<std::string>> rights = transport->rights(endpoint, cancel);
    CHECK(rights.ok() && rights.value == std::set<std::string>({"labels", "read", "write"}), "the user's rights in the library: %s %d",
          statusName(rights.status), int(rights.value.size()));
    server.fake.mayLabel = false;
    rights = transport->rights(endpoint, cancel);
    CHECK(rights.ok() && !rights.value.count("labels"), "without the right to move labels");
    called = transport->call(endpoint, "/props/crate/crate.usda", "move_label", "{\"label\": \"approved\", \"revision\": 1}", cancel);
    CHECK(called.status == Status::NotAllowed && called.message.find("may not put 'approved' on") != std::string::npos,
          "and moving one is refused, in the server's words: %s", called.message.c_str());
    server.fake.mayLabel = true;

    // The library's list (docs/done/REVISION_LABELS.md §3): only its labels, a shared one on
    // several revisions, a unique one that moves.
    {
        const std::lock_guard<std::mutex> lock(server.fake.mutex);
        server.fake.kinds.push_back({"review", "Ready for dailies", false, "write", "blue"});
        server.fake.kinds.push_back({"old", "", false, "labels", "", true});
    }
    Result<std::vector<LabelKind>> kinds = versioning->labels(endpoint, cancel);
    CHECK(kinds.ok() && kinds.value.size() == 3 && kinds.value[0].name == "approved" && kinds.value[0].unique && kinds.value[0].needs == "labels" &&
              kinds.value[1].name == "review" && !kinds.value[1].unique && kinds.value[1].needs == "write" && kinds.value[1].color == "blue" &&
              kinds.value[1].description == "Ready for dailies" && !kinds.value[1].retired && kinds.value[2].retired,
          "the library's labels, in its order, with what each is: %s %d", kinds.message.c_str(), int(kinds.value.size()));
    const std::string file = "/props/crate/crate.usda";
    CHECK(transport->call(endpoint, file, "put_label", "{\"label\": \"review\", \"revision\": 1}", cancel).ok() &&
              transport->call(endpoint, file, "put_label", "{\"label\": \"review\", \"revision\": 2}", cancel).ok(),
          "a shared label put on two revisions");
    listed = versioning->revisions(endpoint, file, cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[0].labels == std::vector<std::string>{"review"} &&
              listed.value[1].labels == std::vector<std::string>{"review"},
          "and both have it");
    CHECK(transport->fetch(endpoint, file + "@review", into, std::string(), progress, cancel).ok() && readFile(into).find("two") != std::string::npos,
          "a path pinned to it reads the newest of them");
    CHECK(transport->call(endpoint, file, "remove_label", "{\"label\": \"review\", \"revision\": 2}", cancel).ok() &&
              transport->fetch(endpoint, file + "@review", into, std::string(), progress, cancel).ok() && readFile(into) == one,
          "taken off that one, it reads the other");
    called = transport->call(endpoint, file, "put_label", "{\"label\": \"approved\", \"revision\": 1}", cancel);
    CHECK(called.ok() && called.value.find("moved_from") == std::string::npos, "a unique label put on: %s", called.message.c_str());
    called = transport->call(endpoint, file, "put_label", "{\"label\": \"approved\", \"revision\": 2}", cancel);
    CHECK(called.ok() && called.value.find("\"moved_from\": 1") != std::string::npos, "and on another, it says where it moved from: %s",
          (called.ok() ? called.value : called.message).c_str());
    listed = versioning->revisions(endpoint, file, cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[0].labels == std::vector<std::string>{"approved"} &&
              listed.value[1].labels == std::vector<std::string>{"review"},
          "it's on one revision only");
    called = transport->call(endpoint, file, "put_label", "{\"label\": \"final\", \"revision\": 1}", cancel);
    CHECK(!called.ok() && called.message.find("has no label 'final'") != std::string::npos, "a label the list hasn't is refused: %s",
          called.message.c_str());
    called = transport->call(endpoint, file, "put_label", "{\"label\": \"old\", \"revision\": 1}", cancel);
    CHECK(!called.ok() && called.message.find("retired") != std::string::npos, "and a retired one: %s", called.message.c_str());
    server.fake.mayWrite = false;
    called = transport->call(endpoint, file, "put_label", "{\"label\": \"review\", \"revision\": 2}", cancel);
    CHECK(called.status == Status::NotAllowed, "a label needs the right its list says: %s", called.message.c_str());
    server.fake.mayWrite = true;

    // A folder's listing has each file's labels, and lists the files with one.
    Result<EntryPage> page = transport->listPage(endpoint, "/props/crate", std::string(), cancel);
    const auto entryOf = [&page](const std::string& name) -> const Entry* {
        for (const Entry& entry : page.value.entries) {
            if (entry.name == name) return &entry;
        }
        return nullptr;
    };
    using Labelled = std::vector<std::pair<std::string, std::string>>;
    CHECK(page.ok() && entryOf("crate.usda") && entryOf("crate.usda")->labels == Labelled({{"approved", "2"}, {"review", "1"}}) &&
              entryOf("geo.usda") && entryOf("geo.usda")->labels.empty(),
          "each file's labels, with the revision a pin to it reads");
    page = transport->listLabelled(endpoint, "/props/crate", "review", std::string(), cancel);
    CHECK(page.ok() && page.value.entries.size() == 2 && entryOf("crate.usda") && entryOf("tex") && entryOf("tex")->isFolder,
          "the files with a label, and every folder: %s %d", page.message.c_str(), int(page.value.entries.size()));
    CHECK(server.asked("GET", "/tree/props/crate?label=review") == 1, "the server filters them");
    page = transport->listLabelled(endpoint, "/", "review", std::string(), cancel);
    CHECK(page.ok() && page.value.entries.size() == 1 && entryOf("props"), "a folder above has its folders to go on from: %d",
          int(page.value.entries.size()));
    const Result<ListedPage> browsed = listUriPage("usdcc://show/props/crate/", Context(server.config, "prod"), std::string(), "approved");
    CHECK(browsed.ok() && browsed.value.entries.size() == 2 && browsed.value.entries[0].entry.name == "crate.usda",
          "and so does what the Open dialog lists with: %s", browsed.message.c_str());
    const LabelKinds known = askLabels("usdcc://show/props/crate/crate.usda", Context(server.config, "prod"), std::string(), cancel);
    CHECK(known.ok() && known.value.size() == 3, "the menus' list of labels: %s", known.message.c_str());

    // A server from before a library had a list: `approved`, which moves, and no filter of its own.
    server.fake.hasLabelList = false;
    kinds = versioning->labels(endpoint, cancel);
    CHECK(kinds.ok() && kinds.value.size() == 1 && kinds.value[0].name == "approved" && kinds.value[0].unique && kinds.value[0].needs == "labels",
          "an older server's labels are 'approved': %s", kinds.message.c_str());
    page = transport->listLabelled(endpoint, "/props/crate", "review", std::string(), cancel);
    CHECK(page.ok() && page.value.entries.size() == 1 && entryOf("tex"), "and with a filter its files, which say no label, aren't listed: %d",
          int(page.value.entries.size()));
    server.fake.hasLabelList = true;
    CHECK(transport->call(endpoint, file, "remove_label", "{\"label\": \"approved\"}", cancel).ok() &&
              transport->call(endpoint, file, "remove_label", "{\"label\": \"review\"}", cancel).ok(),
          "the labels taken off again");

    // The list written: by an admin, and only over the one that was read.
    called = transport->call(endpoint, "/", "labels", std::string(), cancel);
    CHECK(called.ok() && called.value.find("\"etag\": \"list-1\"") != std::string::npos, "the list as the server answers it: %s",
          (called.ok() ? called.value : called.message).c_str());
    const std::string written = "{\"labels\": [{\"name\": \"approved\", \"unique\": true}, {\"name\": \"final\", \"needs\": \"admin\"}], \"etag\": \"list-1\"}";
    CHECK(transport->call(endpoint, "/", "set_labels", written, cancel).status == Status::NotAllowed, "writing it needs admin");
    server.fake.isAdmin = true;
    called = transport->call(endpoint, "/", "set_labels", written, cancel);
    CHECK(called.ok() && called.value.find("\"final\"") != std::string::npos && called.value.find("list-2") != std::string::npos,
          "an admin writes it: %s", (called.ok() ? called.value : called.message).c_str());
    called = transport->call(endpoint, "/", "set_labels", written, cancel);
    CHECK(!called.ok() && called.message.find("changed meanwhile") != std::string::npos, "but not over one changed since it was read: %s",
          called.message.c_str());
    server.fake.isAdmin = false;

    // Through usdcc_assets, as the menus ask, and a stage opened at a revision.
    const Context context(server.config, "prod");
    const Revisions asked = askRevisions("usdcc://show/props/crate/crate.usda", context, std::string(), cancel);
    CHECK(asked.ok() && asked.value.size() == 2, "the menus' list: %s %s", statusName(asked.status), asked.message.c_str());
    CHECK(ArGetResolver().GetExtension("usdcc://show/props/crate/crate.usda@1") == "usda" &&
              ArGetResolver().GetExtension("usdcc://show/me@studio.txt") == "txt",
          "the extension of a pinned file is its name's: %s", ArGetResolver().GetExtension("usdcc://show/props/crate/crate.usda@1").c_str());
    writeFile(server.fake.root / "props/crate/geo.usda", "#usda 1.0\n(\n    doc = \"geo newest\"\n)\n");
    const UsdStageRefPtr stage = UsdStage::Open("usdcc://show/props/crate/crate.usda@1", server.context());
    CHECK(stage && stage->GetRootLayer()->GetDocumentation() == "one", "a stage opens at revision 1, as it was published");
    const SdfLayerHandleVector layers = stage ? stage->GetLayerStack(false) : SdfLayerHandleVector();
    CHECK(layers.size() == 2 && layers[1]->GetDocumentation() == "geo newest",
          "and its relative sublayer is the newest: %s", layers.size() == 2 ? layers[1]->GetDocumentation().c_str() : "none");
    const std::optional<fs::path> local = localFile(stage ? stage->GetRootLayer()->GetResolvedPath().GetPathString() : std::string());
    CHECK(local && local->extension() == ".usda", "its copy in the cache keeps the extension: %s", local ? toUtf8(*local).c_str() : "none");
    CHECK(server.loginsWentWhereTheyBelong(), "and the token went to the server only");
}

// docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §3.5: one listing for a small folder, a question
// per file for one the server won't list at once.
USDCC_TEST(assets_assetserver_resolves_by_listing_or_by_file) {
    Net net;
    AssetServer server(net.root / "show");
    char name[32];
    for (int i = 0; i < 1500; ++i) {
        std::snprintf(name, sizeof(name), "big/f%04d.txt", i);
        writeFile(server.fake.root / name, "x");
    }
    for (int i = 0; i < 10; ++i) {
        std::snprintf(name, sizeof(name), "small/s%d.txt", i);
        writeFile(server.fake.root / name, "x");
    }
    ArResolver& resolver = ArGetResolver();
    const ArResolverContextBinder binder(server.context());
    {
        const ArResolverScopedCache scope;
        CHECK(!resolver.Resolve("usdcc://show/small/s1.txt").empty() && !resolver.Resolve("usdcc://show/small/s5.txt").empty() &&
                  !resolver.Resolve("usdcc://show/small/s9.txt").empty() && resolver.Resolve("usdcc://show/small/nothing.txt").empty(),
              "files of a folder of ten resolve, and one that isn't there doesn't");
        CHECK(server.asked("GET", "/tree/small?whole=1") == 1 && server.api.requests().size() == 1,
              "by one listing of the folder: %d requests", int(server.api.requests().size()));
    }
    server.forgetRequests();
    {
        const ArResolverScopedCache scope;
        CHECK(!resolver.Resolve("usdcc://show/big/f0007.txt").empty() && !resolver.Resolve("usdcc://show/big/f0700.txt").empty() &&
                  !resolver.Resolve("usdcc://show/big/f1499.txt").empty() && resolver.Resolve("usdcc://show/big/nothing.txt").empty(),
              "files of a folder of 1,500 resolve, and one that isn't there doesn't");
        CHECK(server.asked("GET", "/tree/big?whole=1") == 1 && server.asked("HEAD", "/files/big/") == 4 && server.api.requests().size() == 5,
              "the folder is asked for once and refused as too many, then each file by itself: %d listings, %d HEAD, %d in all",
              server.asked("GET", "/tree/"), server.asked("HEAD", "/files/"), int(server.api.requests().size()));
    }
    server.forgetRequests();
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    if (!transport) return;
    Cancel cancel;
    const Result<EntryPage> first = transport->listPage(server.endpoint, "/big", std::string(), cancel);
    CHECK(first.ok() && first.value.entries.size() == 1000 && !first.value.next.empty(), "browsing it shows its first thousand: %d",
          int(first.value.entries.size()));
    const Result<EntryPage> second = transport->listPage(server.endpoint, "/big", first.value.next, cancel);
    CHECK(second.ok() && second.value.entries.size() == 500 && second.value.next.empty() && second.value.entries.back().name == "f1499.txt",
          "and then the rest: %d", int(second.value.entries.size()));
}

USDCC_TEST(assets_assetserver_asks_again_for_a_url_that_ran_out) {
    Net net;
    AssetServer server(net.root / "show");
    writeScene(server.fake.root, "prod", false);
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    if (!transport) return;
    Cancel cancel;
    Progress progress;
    const fs::path into = net.root / "fetched.txt";

    server.fake.runOut = 1;
    const Result<Entry> fetched = transport->fetch(server.endpoint, "/chars/tex.txt", into, std::string(), progress, cancel);
    CHECK(fetched.ok() && readFile(into) == "prod texture", "a URL the store refuses as run out is asked for again, and the file arrives: %s %s",
          statusName(fetched.status), fetched.message.c_str());
    CHECK(server.asked("GET", "/files/") == 2 && server.store.count("GET") == 2, "in four requests: %d to the server, %d to the store",
          server.asked("GET", "/files/"), server.store.count("GET"));

    server.forgetRequests();
    server.fake.runOut = 5;
    const Result<Entry> refused = transport->fetch(server.endpoint, "/chars/tex.txt", into, std::string(), progress, cancel);
    CHECK(refused.status == Status::NotAllowed && refused.message.find(server.store.url()) != std::string::npos &&
              refused.message.find("X-Amz") == std::string::npos,
          "once, not for ever: then it's refused, naming the store and nothing of the URL: %s", refused.message.c_str());
    CHECK(server.asked("GET", "/files/") == 2 && server.store.count("GET") == 2, "after two tries: %d and %d", server.asked("GET", "/files/"),
          server.store.count("GET"));
}

// usdcc://join/… is Peers' invite link (docs/done/PEERS.md §5.3), under the same scheme.
USDCC_TEST(assets_assetserver_leaves_invite_links_alone) {
    Net net;
    AssetServer server(net.root / "show");
    writeScene(server.fake.root, "prod", false);
    // Even a server someone named "join".
    server.config.environments["prod"]["usdcc"]["join"] = {"show"};
    setDefaultConfig(server.config);
    ArResolver& resolver = ArGetResolver();
    const ArResolverContextBinder binder(server.context());
    CHECK(!resolver.Resolve("usdcc://show/chars/tex.txt").empty(), "a library's file resolves");
    server.forgetRequests();
    CHECK(resolver.Resolve("usdcc://join/chars/tex.txt").empty() && resolver.Resolve("usdcc://join?room=abc&key=def").empty() &&
              resolver.Resolve("USDCC://Join/chars/tex.txt").empty() &&
              resolver.Resolve("usdcc://join/192.168.1.20:47800#k=abc&s=def").empty() &&
              resolver.Resolve("usdcc://join?relay=wss://relay.studio.example/r/8f3k2m#k=abc&s=def").empty(),
          "an invite link doesn't, in either of its forms");
    CHECK(server.api.requests().empty(), "and no server is asked about it: %d requests", int(server.api.requests().size()));
    CHECK(!UsdStage::Open("usdcc://join/chars/hero.usda", server.context()), "nor does a stage open from one");
}

USDCC_TEST(assets_assetserver_editor_test_button) {
    Net net;
    AssetServer server(net.root / "show");
    writeScene(server.fake.root, "prod", true);
    Cancel cancel;
    const EndpointTest answered = testEndpoint(server.endpoint, cancel);
    CHECK(answered.status == Status::Ok && answered.entries == 2 && answered.summary.find("2 entries") != std::string::npos,
          "Test asks the library for its own folder: %s", answered.summary.c_str());
    server.logins->logins["assets"].token = "uas_not-this-one";
    const EndpointTest refused = testEndpoint(server.endpoint, cancel);
    CHECK(refused.status == Status::NotAllowed && refused.summary.find("'assets'") != std::string::npos,
          "and names the credential a server refused: %s", refused.summary.c_str());
    const std::vector<std::string> schemes = transportSchemes();
    CHECK(std::find(schemes.begin(), schemes.end(), "usdcc") != schemes.end(), "the scheme is among those Asset Servers offers");
}

// Add from Server (docs/in-progress/ASSET_SERVER.md §10): the server's address is enough, and its
// libraries come back as servers, each with its own URL.
USDCC_TEST(assets_assetserver_says_its_libraries) {
    Net net;
    AssetServer server(net.root / "show");
    server.fake.alsoListed = {{"library", "\"read\", \"write\""}, {"labels-only", "\"labels\""}, {"mine", "\"admin\""}};
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    Cancel cancel;
    CHECK(transport && transport->hasEndpoints() && !transport->serverHint().empty(), "the protocol's servers say what they hold");
    if (!transport) return;

    using Found = Result<std::vector<Endpoint>>;
    Endpoint asked;
    asked.scheme = "usdcc";
    asked.credential = "assets";
    const std::string api = server.api.url();
    // The address, what someone types for it, and anything of the server's that names it.
    for (const std::string& address : {api, api + "/", api + "/show", api + "/api/v1", api + "/api/v1/libraries",
                                       api + "/api/v1/libraries/show", api + "/api/v1/libraries/show/"}) {
        asked.url = address;
        const Found found = transport->endpointsOf(asked, cancel);
        CHECK(found.ok() && found.value.size() == 3, "%s: the libraries the login may read (%s %s, %d)", address.c_str(),
              statusName(found.status), found.message.c_str(), int(found.value.size()));
        if (!found.ok() || found.value.size() != 3) continue;
        const Endpoint& show = found.value[0];
        CHECK(show.id == "show" && show.url == api + "/api/v1/libraries/show" && show.scheme == "usdcc" && show.credential == "assets",
              "each under the server's name for it, with its own URL and the login asked with: %s %s", show.id.c_str(), show.url.c_str());
        CHECK(found.value[1].id == "library" && found.value[2].id == "mine" && found.value[2].url == api + "/api/v1/libraries/mine",
              "one it administers too, and none it may only move labels in");
    }
    CHECK(server.loginsWentWhereTheyBelong(), "asked with the token");

    // A server that names another address as its own: the login isn't taken there.
    server.fake.publicUrl = "http://elsewhere.example:8443";
    asked.url = api;
    const Found elsewhere = transport->endpointsOf(asked, cancel);
    CHECK(elsewhere.ok() && elsewhere.value.size() == 3 && elsewhere.value[0].url == api + "/api/v1/libraries/show",
          "a library's URL stays on the server that was asked: %s", elsewhere.ok() ? elsewhere.value[0].url.c_str() : elsewhere.message.c_str());
    server.fake.publicUrl.clear();

    // What doesn't answer as one.
    server.logins->logins["assets"].token = "uas_not-this-one";
    const Found refused = transport->endpointsOf(asked, cancel);
    CHECK(refused.status == Status::NotAllowed && refused.message.find("isn't one this server knows") != std::string::npos,
          "a wrong token is refused, in the server's words: %s %s", statusName(refused.status), refused.message.c_str());
    server.logins->logins["assets"].token = server.fake.token;
    asked.url = "assets.studio.local:8443";
    const Found noAddress = transport->endpointsOf(asked, cancel);
    CHECK(noAddress.status == Status::Error && noAddress.message.find("isn't a server's address") != std::string::npos,
          "what isn't an address: %s %s", statusName(noAddress.status), noAddress.message.c_str());
    FolderServer folder;
    folder.root = server.fake.root;
    TestServer web([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    asked.url = web.url() + "/files";
    const Found other = transport->endpointsOf(asked, cancel);
    CHECK(other.status == Status::Missing && other.message.find("no asset server answers at " + web.url() + "/files/api/v1 or " + web.url() + "/api/v1") != std::string::npos,
          "another server's address, and where it was asked: %s %s", statusName(other.status), other.message.c_str());
    server.fake.down = true;
    asked.url = api;
    CHECK(transport->endpointsOf(asked, cancel).status == Status::Unreachable, "and one that's down is unreachable");
}

// The same against the real server and its S3 store, when one is named. The Linux job of
// build.yml starts src/usdcc_assetserver/compose.yaml and puts test_data/assetserver into
// its library with an S3 tool:
//
//     USDCC_ASSETSERVER_E2E         the library's URL: http://127.0.0.1:8443/api/v1/libraries/show
//     USDCC_ASSETSERVER_E2E_TOKEN   a token that may read it and write to it
namespace {

struct RealAssetServer {
    ScopedMemoryStore logins;
    Credential login;
    Endpoint endpoint;
    Config config;

    // False, and a line saying so, when none is named.
    static bool named() {
        if (!TfGetenv("USDCC_ASSETSERVER_E2E").empty()) return true;
        std::printf("  left out: USDCC_ASSETSERVER_E2E names no asset server\n");
        return false;
    }

    RealAssetServer() {
        login.token = TfGetenv("USDCC_ASSETSERVER_E2E_TOKEN");
        logins->logins["e2e"] = login;
        endpoint.id = "show";
        endpoint.scheme = "usdcc";
        endpoint.url = TfGetenv("USDCC_ASSETSERVER_E2E");
        endpoint.credential = "e2e";
        config.environment = "prod";
        config.endpoints["show"] = endpoint;
        config.environments["prod"]["usdcc"]["show"] = {"show"};
        setDefaultConfig(config);
    }

    ArResolverContext context() const { return ArResolverContext(Context(config, "prod")); }
};

}  // namespace

USDCC_TEST(assets_assetserver_against_a_real_server) {
    if (!RealAssetServer::named()) return;
    Net net;
    RealAssetServer real;
    ScopedMemoryStore& logins = real.logins;
    const Credential& login = real.login;
    const Endpoint& endpoint = real.endpoint;
    const ArResolverContext context = real.context();
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    if (!transport) return;
    Cancel cancel;
    Progress progress;

    // Its two folders, and whatever a run of the saving test before this one left.
    Result<std::vector<Entry>> listed = transport->list(endpoint, "/", cancel);
    const auto folder = [&listed](const char* name) {
        return std::any_of(listed.value.begin(), listed.value.end(), [name](const Entry& entry) { return entry.isFolder && entry.name == name; });
    };
    CHECK(listed.ok() && folder("chars") && folder("shots"), "the library lists its two folders: %s %d %s", statusName(listed.status),
          int(listed.value.size()), listed.message.c_str());
    listed = transport->list(endpoint, "/chars", cancel);
    CHECK(listed.ok() && listed.value.size() == 4, "a folder lists its four files: %s %d %s", statusName(listed.status),
          int(listed.value.size()), listed.message.c_str());
    const Result<Entry> stat = transport->stat(endpoint, "/chars/wood grain.txt", cancel);
    CHECK(stat.ok() && stat.value.size == 13 && stat.value.etag.size() > 2 && stat.value.etag.front() == '"' && stat.value.modified > 0,
          "a file with a space in its name stats, its ETag quoted: %s %d bytes %s %s", statusName(stat.status), int(stat.value.size),
          stat.value.etag.c_str(), stat.message.c_str());
    if (listed.value.size() == 4) {
        CHECK(listed.value[3].name == "wood grain.txt" && listed.value[3].etag == stat.value.etag && listed.value[3].size == 13,
              "which the listing has the same: %s", listed.value[3].etag.c_str());
    }
    CHECK(transport->stat(endpoint, "/chars/nothing.txt", cancel).status == Status::Missing, "a missing file is missing");
    const fs::path into = net.root / "fetched.txt";
    const Result<Entry> fetched = transport->fetch(endpoint, "/chars/wood grain.txt", into, std::string(), progress, cancel);
    CHECK(fetched.ok() && readFile(into) == "library grain" && fetched.value.etag == stat.value.etag,
          "it fetches from the store, with the same ETag: %s %s (%s)", statusName(fetched.status), fetched.message.c_str(),
          fetched.value.etag.c_str());
    CHECK(transport->fetch(endpoint, "/chars/wood grain.txt", into, stat.value.etag, progress, cancel).status == Status::NotModified,
          "asked with the ETag it has, the store says not modified");
    logins->logins["e2e"].token = "uas_not-this-one";
    const Result<std::vector<Entry>> wrong = transport->list(endpoint, "/chars", cancel);
    CHECK(wrong.status == Status::NotAllowed && !wrong.message.empty(), "a wrong token isn't allowed, and the server says why: %s",
          wrong.message.c_str());
    logins->logins["e2e"] = login;

    // Each download the library starts.
    struct Downloads : ActivityListener {
        std::atomic<int> count{0};
        void started(const std::string&) override { ++count; }
    };
    const std::shared_ptr<Downloads> downloads = std::make_shared<Downloads>();
    setActivityListener(downloads);
    {
        const UsdStageRefPtr stage = UsdStage::Open("usdcc://show/shots/shot.usda", context);
        CHECK(stage, "a stage opens from the server");
        if (!stage) return;
        CHECK(stringAttribute(stage, "/Shot/Hero", "origin") == "library" && stringAttribute(stage, "/Shot/Hero/Geo", "geoOrigin") == "library",
              "with the model it references and that model's sublayer");
        CHECK(openedContent(assetAttribute(stage, "/Shot/Hero", "tex")) == "library texture" &&
                  openedContent(assetAttribute(stage, "/Shot/Hero", "grain")) == "library grain",
              "and its two files open");
        CHECK(downloads->count == 5, "in five downloads: %d", downloads->count.load());
    }
    downloads->count = 0;
    const UsdStageRefPtr again = UsdStage::Open("usdcc://show/shots/shot.usda", context);
    CHECK(again && openedContent(assetAttribute(again, "/Shot/Hero", "tex")) == "library texture" && downloads->count == 0,
          "it opens again from the cache, with no download: %d", downloads->count.load());
}
#endif  // USDCC_ASSETS_ASSETSERVER_PROTOCOL_DIR

// --- The Asset Servers editor's Test button (docs/in-progress/REMOTE_ASSETS.md §10.1) -----

USDCC_TEST(assets_editor_test_button_asks_a_server) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "dav";
    writeScene(folder.root, "prod", true);
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    Endpoint endpoint;
    endpoint.id = "prod";
    endpoint.scheme = "webdav";
    endpoint.url = server.url();
    Cancel cancel;

    const EndpointTest answered = testEndpoint(endpoint, cancel);
    CHECK(answered.status == Status::Ok && answered.entries == 2,
          "a server that answers, with its root's entries: %s", answered.summary.c_str());
    CHECK(answered.summary.find("answered in") != std::string::npos && answered.summary.find("2 entries") != std::string::npos,
          "said so: %s", answered.summary.c_str());

    folder.basicAuth = "ada:secret";
    endpoint.credential = "editor-test";
    const EndpointTest refused = testEndpoint(endpoint, cancel);
    CHECK(refused.status == Status::NotAllowed && refused.summary.find("'editor-test'") != std::string::npos,
          "one that wants a login names the credential it refused: %s", refused.summary.c_str());
    TfSetenv("USDCC_ASSETS_EDITOR_TEST_USER", "ada");
    TfSetenv("USDCC_ASSETS_EDITOR_TEST_PASSWORD", "secret");
    CHECK(testEndpoint(endpoint, cancel).status == Status::Ok, "and answers once the login is there");
    TfUnsetenv("USDCC_ASSETS_EDITOR_TEST_USER");
    TfUnsetenv("USDCC_ASSETS_EDITOR_TEST_PASSWORD");

    Endpoint dead = endpoint;
    dead.credential.clear();
    dead.url = "http://127.0.0.1:" + std::to_string(usdcc::test::unusedPort());
    const EndpointTest unreachable = testEndpoint(dead, cancel);
    CHECK(unreachable.status == Status::Unreachable && unreachable.summary.find(dead.url) != std::string::npos,
          "one that doesn't answer is unreachable, naming the URL: %s", unreachable.summary.c_str());
    folder.basicAuth.clear();
    dead.mirrors = {server.url()};
    const EndpointTest mirrored = testEndpoint(dead, cancel);
    CHECK(mirrored.status == Status::Ok && mirrored.url == server.url(),
          "its mirror is tried next, as resolving does: %s", mirrored.summary.c_str());
}

// --- Writing (docs/in-progress/REMOTE_ASSETS.md §6, phase 6) ------------------------------
// The helpers both writing protocols share.
#if defined(USDCC_ASSETS_WEBDAV_PROTOCOL_DIR) || defined(USDCC_ASSETS_S3_PROTOCOL_DIR) || defined(USDCC_ASSETS_ASSETSERVER_PROTOCOL_DIR)

namespace {

// TEST over PROD, PROD read-only, for any protocol that writes. A path's file on a
// server is that path under its root.
struct WriteServers {
    std::string scheme;
    Config config;
    fs::path prodRoot;
    fs::path testRoot;
    std::function<std::vector<ServerRequest>()> prodRequests;
    std::function<std::vector<ServerRequest>()> testRequests;
    std::function<void()> forgetRequests;

    ArResolverContext context(const std::string& environment) const { return ArResolverContext(Context(config, environment)); }
    std::string uri(const std::string& path) const { return scheme + "://studio" + path; }
};

std::vector<ServerRequest> putsOf(const std::vector<ServerRequest>& requests) {
    std::vector<ServerRequest> puts;
    for (const ServerRequest& request : requests) {
        if (request.method == "PUT") puts.push_back(request);
    }
    return puts;
}

int downloadsOf(const std::vector<ServerRequest>& requests) {
    int count = 0;
    for (const ServerRequest& request : requests) count += request.method == "GET" && request.target.find('?') == std::string::npos;
    return count;
}

std::string headerOf(const ServerRequest& request, const char* name) {
    const auto found = request.headers.find(name);
    return found == request.headers.end() ? std::string() : found->second;
}

std::string errorsOf(const TfErrorMark& mark) {
    std::string text;
    for (auto error = mark.GetBegin(); error != mark.GetEnd(); ++error) text += error->GetCommentary() + "\n";
    return text;
}

// `text` written to `assetPath` as Sdf writes a layer, in the context bound: whether
// Close() said it was.
bool writeAsset(const std::string& assetPath, const std::string& text) {
    ArResolver& resolver = ArGetResolver();
    const ArResolvedPath resolved = resolver.ResolveForNewAsset(resolver.CreateIdentifierForNewAsset(assetPath));
    const std::shared_ptr<ArWritableAsset> asset = resolver.OpenAssetForWrite(resolved, ArResolver::WriteMode::Replace);
    if (!asset) return false;
    if (asset->Write(text.data(), text.size(), 0) != text.size()) return false;
    return asset->Close();
}

// What both protocols must do.
void checkWriting(const WriteServers& servers) {
    const char* scheme = servers.scheme.c_str();
    ArResolver& resolver = ArGetResolver();
    {
        ArResolverContextBinder binder(servers.context("test"));
        const std::string note = servers.uri("/new/deep/note.txt");
        const ArResolvedPath resolved = resolver.ResolveForNewAsset(note);
        const std::string stackId = Context(servers.config, "test").stack(servers.scheme, "studio")->id;
        CHECK(resolved.GetPathString() == servers.scheme + "://studio~" + stackId + "/new/deep/note.txt",
              "%s: a new file resolves to where it would be: %s", scheme, resolved.GetPathString().c_str());
        CHECK(resolver.Resolve(note).empty(), "%s: and isn't there yet", scheme);
        std::string why;
        CHECK(resolver.CanWriteAssetToPath(resolved, &why), "%s: it can be written: %s", scheme, why.c_str());
        CHECK(writeAsset(note, "first"), "%s: and is", scheme);
        CHECK(readFile(servers.testRoot / "new/deep/note.txt") == "first" && !fs::exists(servers.prodRoot / "new"),
              "%s: to TEST, the stack's first endpoint that isn't read-only, not to PROD", scheme);
        std::vector<ServerRequest> puts = putsOf(servers.testRequests());
        CHECK(puts.size() == 1 && headerOf(puts[0], "if-none-match") == "*" && headerOf(puts[0], "if-match").empty(),
              "%s: as a new file: only if none is there (%d PUT)", scheme, int(puts.size()));
        if (servers.scheme == "webdav") {
            int folders = 0;
            for (const ServerRequest& request : servers.testRequests()) folders += request.method == "MKCOL";
            CHECK(folders == 2 && fs::is_directory(servers.testRoot / "new/deep"), "webdav: its two folders were made first: %d MKCOL",
                  folders);
        }
        servers.forgetRequests();
        CHECK(deliveredBy(note) == "test" && openedContent(resolver.Resolve(note).GetPathString()) == "first",
              "%s: it resolves, from TEST, and opens", scheme);
        CHECK(downloadsOf(servers.testRequests()) == 0, "%s: from the cache: what was written isn't downloaded again", scheme);
        CHECK(writeAsset(note, "second") && readFile(servers.testRoot / "new/deep/note.txt") == "second",
              "%s: written again, it replaces the version the first write made", scheme);
        puts = putsOf(servers.testRequests());
        CHECK(puts.size() == 1 && !headerOf(puts[0], "if-match").empty() && headerOf(puts[0], "if-match") != "*" &&
                  headerOf(puts[0], "if-none-match").empty(),
              "%s: only if it is still that version: If-Match '%s'", scheme,
              puts.empty() ? "" : headerOf(puts[0], "if-match").c_str());
    }
    {
        // A layer only PROD has, opened and saved in the test environment.
        ArResolverContextBinder binder(servers.context("test"));
        const std::string shot = servers.uri("/shots/shot.usda");
        const std::string prodBefore = readFile(servers.prodRoot / "shots/shot.usda");
        servers.forgetRequests();
        SdfLayerRefPtr layer = SdfLayer::FindOrOpen(shot);
        CHECK(layer && deliveredBy(shot) == "prod", "%s: PROD's shot opens in the test environment", scheme);
        if (!layer) return;
        CHECK(layer->PermissionToSave(), "%s: and may be saved", scheme);
        layer->SetComment("saved in test");
        CHECK(layer->Save(), "%s: and saves", scheme);
        CHECK(readFile(servers.testRoot / "shots/shot.usda").find("saved in test") != std::string::npos,
              "%s: into TEST", scheme);
        CHECK(readFile(servers.prodRoot / "shots/shot.usda") == prodBefore && putsOf(servers.prodRequests()).empty(),
              "%s: PROD is untouched", scheme);
        const std::vector<ServerRequest> puts = putsOf(servers.testRequests());
        CHECK(puts.size() == 1 && headerOf(puts[0], "if-none-match") == "*",
              "%s: only if TEST had none: it was opened from PROD", scheme);
        CHECK(deliveredBy(shot) == "test", "%s: the shot resolves from TEST now", scheme);
        layer->SetComment("saved again");
        CHECK(layer->Save() && readFile(servers.testRoot / "shots/shot.usda").find("saved again") != std::string::npos,
              "%s: saved again, it replaces TEST's version it made", scheme);
    }
    {
        // Someone else's change on the server between opening and saving.
        ArResolverContextBinder binder(servers.context("test"));
        SdfLayerRefPtr model = SdfLayer::FindOrOpen(servers.uri("/chars/hero.usda"));
        CHECK(model, "%s: TEST's model opens", scheme);
        if (!model) return;
        const fs::path onTest = servers.testRoot / "chars/hero.usda";
        writeFile(onTest, readFile(onTest) + "\n# changed meanwhile\n");
        model->SetComment("mine");
        TfErrorMark mark;
        CHECK(!model->Save(), "%s: saving over a file that changed on the server meanwhile fails", scheme);
        const std::string errors = errorsOf(mark);
        mark.Clear();
        CHECK(errors.find("changed on the server 'test' since it was opened") != std::string::npos,
              "%s: saying the file changed on that server: %s", scheme, errors.c_str());
        CHECK(readFile(onTest).find("changed meanwhile") != std::string::npos && readFile(onTest).find("mine") == std::string::npos,
              "%s: and the server keeps the other change", scheme);

        // A file only PROD had, that someone wrote to TEST meanwhile.
        SdfLayerRefPtr geo = SdfLayer::FindOrOpen(servers.uri("/chars/geo.usda"));
        CHECK(geo && deliveredBy(servers.uri("/chars/geo.usda")) == "prod", "%s: PROD's sublayer opens", scheme);
        if (!geo) return;
        writeFile(servers.testRoot / "chars/geo.usda", "#usda 1.0\n# someone else's\n");
        geo->SetComment("mine");
        TfErrorMark again;
        CHECK(!geo->Save(), "%s: saving it fails too", scheme);
        const std::string geoErrors = errorsOf(again);
        again.Clear();
        CHECK(geoErrors.find("changed on the server 'test' since it was opened") != std::string::npos,
              "%s: as a conflict: %s", scheme, geoErrors.c_str());
        CHECK(readFile(servers.testRoot / "chars/geo.usda") == "#usda 1.0\n# someone else's\n", "%s: and TEST keeps its file", scheme);
    }
    {
        // Read-only: PROD by itself, and offline.
        ArResolverContextBinder binder(servers.context("prod"));
        const std::string shot = servers.uri("/shots/shot.usda");
        std::string why;
        CHECK(!resolver.CanWriteAssetToPath(resolver.Resolve(shot), &why) && why.find("read-only (prod)") != std::string::npos,
              "%s: a stack of read-only servers can't be written to, and says why: %s", scheme, why.c_str());
        SdfLayerRefPtr layer = SdfLayer::FindOrOpen(shot);
        CHECK(layer && !layer->PermissionToSave(), "%s: so a layer from it may not be saved", scheme);
        servers.forgetRequests();
        TfErrorMark mark;
        CHECK(!writeAsset(servers.uri("/refused.txt"), "no"), "%s: nor anything written there", scheme);
        mark.Clear();
        CHECK(putsOf(servers.prodRequests()).empty() && !fs::exists(servers.prodRoot / "refused.txt"), "%s: nothing went to PROD", scheme);
    }
    {
        ArResolverContextBinder binder(servers.context("test"));
        setOffline(true);
        std::string why;
        CHECK(!resolver.CanWriteAssetToPath(resolver.ResolveForNewAsset(servers.uri("/offline.txt")), &why) &&
                  why.find("offline") != std::string::npos,
              "%s: offline, nothing can be written: %s", scheme, why.c_str());
        setOffline(false);
    }
    {
        // Export, as .usda and .usdc, and a .usdc saved over itself (it updates its file).
        ArResolverContextBinder binder(servers.context("test"));
        SdfLayerRefPtr shot = SdfLayer::FindOrOpen(servers.uri("/shots/shot.usda"));
        CHECK(shot && shot->Export(servers.uri("/exports/shot copy.usda")), "%s: a layer exports to a new file", scheme);
        if (!shot) return;
        CHECK(readFile(servers.testRoot / "exports/shot copy.usda").find("def Xform \"Shot\"") != std::string::npos,
              "%s: which is on TEST", scheme);
        CHECK(shot->Export(servers.uri("/exports/shot.usdc")), "%s: and as a .usdc", scheme);
        SdfLayerRefPtr crate = SdfLayer::FindOrOpen(servers.uri("/exports/shot.usdc"));
        CHECK(crate && crate->GetPrimAtPath(SdfPath("/Shot")), "%s: which opens again", scheme);
        if (!crate) return;
        SdfPrimSpec::New(crate->GetPseudoRoot(), "Added", SdfSpecifierDef);
        CHECK(crate->Save(), "%s: and saves over itself", scheme);
        const SdfLayerRefPtr check = SdfLayer::OpenAsAnonymous(servers.uri("/exports/shot.usdc"));
        CHECK(check && check->GetPrimAtPath(SdfPath("/Shot")) && check->GetPrimAtPath(SdfPath("/Added")),
              "%s: with what it had and what was added", scheme);
        const UsdStageRefPtr stage = UsdStage::Open(servers.uri("/exports/shot copy.usda"), servers.context("test"));
        CHECK(stage && stringAttribute(stage, "/Shot/Hero", "origin") == "test",
              "%s: the exported copy composes, its reference resolved beside it: %s", scheme,
              stage ? stringAttribute(stage, "/Shot/Hero", "origin").c_str() : "no stage");
    }
}

}  // namespace
#endif  // WebDAV, S3 or the asset server

#ifdef USDCC_ASSETS_WEBDAV_PROTOCOL_DIR
USDCC_TEST(assets_webdav_writes) {
    Net net;
    TwoServers servers(net);
    WriteServers write;
    write.scheme = "webdav";
    write.config = servers.config;
    write.prodRoot = servers.prodFolder.root;
    write.testRoot = servers.testFolder.root;
    write.prodRequests = [&servers]() { return servers.prod.requests(); };
    write.testRequests = [&servers]() { return servers.test.requests(); };
    write.forgetRequests = [&servers]() {
        servers.prod.forgetRequests();
        servers.test.forgetRequests();
    };
    checkWriting(write);

    // A server that refuses: the reply says so.
    servers.testFolder.allowWrite = false;
    ArResolverContextBinder binder(servers.context("test"));
    TfErrorMark mark;
    CHECK(!writeAsset("webdav://studio/refused.txt", "no"), "a server refusing the PUT fails the write");
    const std::string errors = errorsOf(mark);
    mark.Clear();
    CHECK(errors.find("'test' is not allowed") != std::string::npos, "naming the server and why: %s", errors.c_str());
}

USDCC_TEST(assets_webdav_put_compares_a_weak_etag_itself) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "dav";
    writeFile(folder.root / "a.txt", "one");
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    Endpoint endpoint;
    endpoint.id = "dav";
    endpoint.scheme = "webdav";
    endpoint.url = server.url();
    const std::shared_ptr<Transport> transport = transportFor("webdav");
    if (!transport) return;
    Cancel cancel;
    Progress progress;
    const fs::path from = net.root / "upload.txt";
    writeFile(from, "two");
    const Result<Entry> now = transport->stat(endpoint, "/a.txt", cancel);
    const Result<Entry> wrong = transport->put(endpoint, "/a.txt", from, "W/\"other\"", progress, cancel);
    CHECK(wrong.status == Status::Conflict && readFile(folder.root / "a.txt") == "one", "a weak ETag that isn't the file's is a conflict");
    server.forgetRequests();
    const Result<Entry> right = transport->put(endpoint, "/a.txt", from, "W/" + now.value.etag, progress, cancel);
    CHECK(right.ok() && readFile(folder.root / "a.txt") == "two", "one that is writes: %s", right.message.c_str());
    const std::vector<ServerRequest> puts = putsOf(server.requests());
    CHECK(puts.size() == 1 && headerOf(puts[0], "if-match") == "*", "a weak ETag is never sent in If-Match");
    folder.etagOnPut = false;
    writeFile(from, "three");
    const Result<Entry> asked = transport->put(endpoint, "/a.txt", from, right.value.etag, progress, cancel);
    CHECK(asked.ok() && asked.value.etag == transport->stat(endpoint, "/a.txt", cancel).value.etag,
          "a reply without an ETag: the new version is asked for");
}
#endif  // USDCC_ASSETS_WEBDAV_PROTOCOL_DIR

#ifdef USDCC_ASSETS_S3_PROTOCOL_DIR
USDCC_TEST(assets_s3_writes) {
    Net net;
    S3 prod(net.root / "prod", "prod-assets", "us-east-1");
    S3 test(net.root / "test", "test-assets", "us-east-1");
    prod.bucket.accessKey = "AKIDS3TEST";
    test.bucket.accessKey = "AKIDS3TEST";
    const EnvVar user("USDCC_ASSETS_S3TEST_USER", "AKIDS3TEST");
    const EnvVar password("USDCC_ASSETS_S3TEST_PASSWORD", "secret");
    writeScene(net.root / "prod", "prod", true);
    writeScene(net.root / "test", "test", false);
    WriteServers write;
    write.scheme = "s3";
    Endpoint prodEndpoint;
    prodEndpoint.id = "prod";
    prodEndpoint.scheme = "s3";
    prodEndpoint.url = prod.server.url() + "/prod-assets";
    prodEndpoint.credential = "s3test";
    prodEndpoint.readOnly = true;
    Endpoint testEndpoint = prodEndpoint;
    testEndpoint.id = "test";
    testEndpoint.url = test.server.url() + "/test-assets";
    testEndpoint.readOnly = false;
    write.config.environment = "test";
    write.config.endpoints["prod"] = prodEndpoint;
    write.config.endpoints["test"] = testEndpoint;
    write.config.environments["prod"]["s3"]["studio"] = {"prod"};
    write.config.environments["test"]["s3"]["studio"] = {"test", "prod"};
    setDefaultConfig(write.config);
    write.prodRoot = net.root / "prod";
    write.testRoot = net.root / "test";
    write.prodRequests = [&prod]() { return prod.server.requests(); };
    write.testRequests = [&test]() { return test.server.requests(); };
    write.forgetRequests = [&prod, &test]() {
        prod.server.forgetRequests();
        test.server.forgetRequests();
    };
    // Every PUT is signed, its body as UNSIGNED-PAYLOAD: the test server refuses any other.
    checkWriting(write);

    test.bucket.allowWrite = false;
    ArResolverContextBinder binder(write.context("test"));
    TfErrorMark mark;
    CHECK(!writeAsset("s3://studio/refused.txt", "no"), "a bucket refusing the PUT fails the write");
    const std::string errors = errorsOf(mark);
    mark.Clear();
    CHECK(errors.find("AccessDenied") != std::string::npos && errors.find("s3:PutObject") != std::string::npos,
          "with S3's code, and the permission it takes: %s", errors.c_str());
}
#endif  // USDCC_ASSETS_S3_PROTOCOL_DIR

#ifdef USDCC_ASSETS_ASSETSERVER_PROTOCOL_DIR
// --- Saving to an asset server ------------------------------------------------------------
// docs/in-progress/ASSET_SERVER.md §5.2, docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §6.2.

namespace {

// What an asset server answers when it's asked where a file goes.
struct SignedUpload {
    long code = 0;  // the API's answer
    bool exists = false;
    std::string url;
    std::vector<std::string> headers;
};

// A save as some other client makes it, around this process's plugin: the API asked with
// the HTTP client itself. `base` is "any" or "none".
SignedUpload askedByAnother(const Endpoint& endpoint, const std::string& token, const std::string& path, const std::string& content,
                            const std::string& base = "any") {
    Cancel cancel;
    Progress quiet;
    HttpRequest request;
    request.method = "POST";
    request.url = endpoint.url + "/uploads";
    Credential login;
    login.token = token;
    request.explicitCredential = login;
    request.credentialOverHttp = true;
    request.headers.push_back("Content-Type: application/json");
    request.body = "{\"files\": [{\"path\": \"" + path + "\", \"size\": " + std::to_string(content.size()) + ", \"sha256\": \"" +
                   sha256Hex(content) + "\", \"base\": \"" + base + "\"}]}";
    const HttpResponse response = httpRequest(request, quiet, cancel);
    SignedUpload upload;
    upload.code = response.code;
    const JsValue root = JsParseString(response.body);
    if (response.code != 200 || !root.IsObject() || !root.GetJsObject().count("files")) return upload;
    const JsObject file = root.GetJsObject().at("files").GetJsArray().front().GetJsObject();
    upload.exists = file.count("exists") != 0;
    if (file.count("url")) upload.url = file.at("url").GetString();
    if (file.count("headers")) {
        for (const auto& [name, value] : file.at("headers").GetJsObject()) upload.headers.push_back(name + ": " + value.GetString());
    }
    return upload;
}

// The bytes to the store, with the URL and the headers and no login: the store's answer.
long sentToTheStore(const SignedUpload& upload, const std::string& content, const fs::path& scratch) {
    Cancel cancel;
    Progress quiet;
    writeFile(scratch, content);
    HttpRequest request;
    request.method = "PUT";
    request.url = upload.url;
    request.headers = upload.headers;
    request.uploadFrom = scratch;
    return httpRequest(request, quiet, cancel).code;
}

long savedByAnother(const Endpoint& endpoint, const std::string& token, const std::string& path, const std::string& content,
                    const fs::path& scratch, const std::string& base = "any") {
    const SignedUpload upload = askedByAnother(endpoint, token, path, content, base);
    return upload.url.empty() ? upload.code : sentToTheStore(upload, content, scratch);
}

// What the server itself says, corrected by nothing: its answer to `call` under the library's URL.
HttpResponse askedOfTheApi(const Endpoint& endpoint, const std::string& token, const std::string& call, const char* method = "GET") {
    Cancel cancel;
    Progress quiet;
    HttpRequest request;
    request.method = method;
    request.url = endpoint.url + call;
    Credential login;
    login.token = token;
    request.explicitCredential = login;
    request.credentialOverHttp = true;
    return httpRequest(request, quiet, cancel);
}

// The path's content as the resolver opens it now.
std::string contentNow(const std::string& assetPath) {
    return openedContent(ArGetResolver().Resolve(assetPath).GetPathString());
}

}  // namespace

USDCC_TEST(assets_assetserver_saves_a_file) {
    Net net;
    AssetServer server(net.root / "show");
    writeScene(server.fake.root, "prod", true);
    const Endpoint& endpoint = server.endpoint;
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    if (!transport) return;
    Cancel cancel;
    Progress progress;
    const fs::path from = net.root / "upload.txt";
    const fs::path onServer = server.fake.root / "props/new crate/crate.txt";

    // A new file, in folders that aren't there yet.
    writeFile(from, "first");
    const Result<Entry> first = transport->put(endpoint, "/props/new crate/crate.txt", from, std::string(), progress, cancel);
    CHECK(first.ok() && readFile(onServer) == "first", "a new file is saved: %s %s", statusName(first.status), first.message.c_str());
    CHECK(first.value.name == "crate.txt" && first.value.size == 5 && first.value.etag.size() > 2 && first.value.etag.front() == '"' &&
              first.value.etag == transport->stat(endpoint, "/props/new crate/crate.txt", cancel).value.etag,
          "its ETag is the store's own answer, as the server has it afterwards: %s", first.value.etag.c_str());
    std::vector<ServerRequest> puts = putsOf(server.store.requests());
    CHECK(server.asked("POST", "/uploads") == 1 && puts.size() == 1, "in two requests: the server asked where it goes, and the store sent to (%d, %d)",
          server.asked("POST", "/uploads"), int(puts.size()));
    if (puts.size() == 1) {
        CHECK(headerOf(puts[0], "if-none-match") == "*" && headerOf(puts[0], "if-match").empty(), "only if no file is there");
        CHECK(headerOf(puts[0], "x-amz-checksum-sha256") == "p5N7ZLjKpY8Dchu2us9ceMsjX+vg5wsbhM2ZVBRhoI4=" && headerOf(puts[0], "x-amz-meta-by") == "anna",
              "with its SHA-256 and who saves it, as the server answered them: %s", headerOf(puts[0], "x-amz-checksum-sha256").c_str());
    }
    for (const ServerRequest& request : server.api.requests()) {
        if (request.method != "POST") continue;
        const JsValue asked = JsParseString(request.body);
        const JsObject file = asked.IsObject() && asked.GetJsObject().count("files") ? asked.GetJsObject().at("files").GetJsArray().front().GetJsObject()
                                                                                     : JsObject();
        CHECK(file.count("path") && file.at("path").GetString() == "props/new crate/crate.txt" && file.at("size").GetInt() == 5 &&
                  file.at("base").GetString() == "none" &&
                  file.at("sha256").GetString() == "a7937b64b8caa58f03721bb6bacf5c78cb235febe0e70b1b84cd99541461a08e",
              "the server was told the path, the size, the hash and that the file is new: %s", request.body.c_str());
    }

    // Saved again, over the version the first save made; and over a version it isn't.
    server.forgetRequests();
    writeFile(from, "second");
    const Result<Entry> second = transport->put(endpoint, "/props/new%20crate/crate.txt", from, first.value.etag, progress, cancel);
    puts = putsOf(server.store.requests());
    CHECK(second.ok() && readFile(onServer) == "second" && second.value.etag != first.value.etag && puts.size() == 1 &&
              headerOf(puts[0], "if-match") == first.value.etag && headerOf(puts[0], "if-none-match").empty(),
          "saved again, only if it's still the version the first save made: %s %s", statusName(second.status), second.message.c_str());
    writeFile(from, "third");
    const Result<Entry> stale = transport->put(endpoint, "/props/new crate/crate.txt", from, first.value.etag, progress, cancel);
    CHECK(stale.status == Status::Conflict && readFile(onServer) == "second" && stale.message.find("HTTP 412, PreconditionFailed") != std::string::npos &&
              stale.message.find(server.store.url()) != std::string::npos && stale.message.find("X-Amz") == std::string::npos,
          "over a version it isn't any more is a conflict, said by the store, and nothing is written: %s %s", statusName(stale.status),
          stale.message.c_str());
    const Result<Entry> taken = transport->put(endpoint, "/props/new crate/crate.txt", from, std::string(), progress, cancel);
    CHECK(taken.status == Status::Conflict && readFile(onServer) == "second", "and so is a new file where one is: %s", statusName(taken.status));
    server.forgetRequests();
    const Result<Entry> whichever = transport->put(endpoint, "/props/new crate/crate.txt", from, "*", progress, cancel);
    puts = putsOf(server.store.requests());
    CHECK(whichever.ok() && readFile(onServer) == "third" && puts.size() == 1 && headerOf(puts[0], "if-match").empty() &&
              headerOf(puts[0], "if-none-match").empty(),
          "over whichever version is there, with no condition: %s", whichever.message.c_str());

    // The content the server has already isn't sent.
    server.forgetRequests();
    const Result<Entry> same = transport->put(endpoint, "/props/new crate/crate.txt", from, whichever.value.etag, progress, cancel);
    CHECK(same.ok() && same.value.etag == whichever.value.etag && same.value.size == 5 && server.asked("POST", "/uploads") == 1 &&
              server.store.requests().empty(),
          "a file that's that content already is asked about and not sent: %d requests to the store", int(server.store.requests().size()));

    // A URL that ran out on the way to the store.
    server.forgetRequests();
    server.fake.runOut = 1;
    writeFile(from, "fourth");
    const Result<Entry> again = transport->put(endpoint, "/props/new crate/crate.txt", from, "*", progress, cancel);
    CHECK(again.ok() && readFile(onServer) == "fourth" && server.asked("POST", "/uploads") == 2 && server.store.count("PUT") == 2,
          "a URL the store refuses as run out is asked for again, once: %s, %d and %d", statusName(again.status),
          server.asked("POST", "/uploads"), server.store.count("PUT"));
    server.forgetRequests();
    server.fake.runOut = 5;
    writeFile(from, "fifth");
    const Result<Entry> refused = transport->put(endpoint, "/props/new crate/crate.txt", from, "*", progress, cancel);
    CHECK(refused.status == Status::NotAllowed && readFile(onServer) == "fourth" && server.store.count("PUT") == 2 &&
              refused.message.find(server.store.url()) != std::string::npos && refused.message.find("X-Amz") == std::string::npos,
          "and not for ever: refused twice, it names the store and nothing of the URL: %s", refused.message.c_str());
    server.fake.runOut = 0;
    CHECK(server.loginsWentWhereTheyBelong(), "the token went to the server with every request, and nothing to the store but the URL: %d %d",
          server.fake.withLogin.load(), server.fake.unsignedRequests.load());

    // What the server won't sign.
    server.forgetRequests();
    const Result<Entry> ownFolder = transport->put(endpoint, "/.asset_info/assets.json", from, "*", progress, cancel);
    CHECK(ownFolder.status == Status::Error && ownFolder.message.find("can't be saved to") != std::string::npos,
          "a file in a folder of the server's own isn't saved, in the server's words: %s %s", statusName(ownFolder.status), ownFolder.message.c_str());
    const Result<Entry> aFolder = transport->put(endpoint, "/chars", from, std::string(), progress, cancel);
    CHECK(aFolder.status == Status::Error && aFolder.message.find("is a folder") != std::string::npos, "nor a file where a folder is: %s",
          aFolder.message.c_str());
    server.fake.mayWrite = false;
    const Result<Entry> reader = transport->put(endpoint, "/chars/tex.txt", from, "*", progress, cancel);
    CHECK(reader.status == Status::NotAllowed && reader.message.find("'anna' may not write to the library 'show'") != std::string::npos,
          "a login that may only read isn't allowed, in the server's words: %s", reader.message.c_str());
    server.fake.mayWrite = true;
    server.fake.hasUploads = false;
    const Result<Entry> older = transport->put(endpoint, "/chars/tex.txt", from, "*", progress, cancel);
    CHECK(older.status == Status::NotSupported && older.message.find("doesn't take saves") != std::string::npos,
          "a server from before saving says it can't: %s %s", statusName(older.status), older.message.c_str());
    server.fake.hasUploads = true;
    CHECK(server.store.requests().empty() && readFile(server.fake.root / "chars/tex.txt") == "prod texture",
          "and nothing of those went to the store: %d requests", int(server.store.requests().size()));
    server.logins->logins["assets"].token = "uas_not-this-one";
    CHECK(transport->put(endpoint, "/chars/tex.txt", from, "*", progress, cancel).status == Status::NotAllowed, "a wrong token isn't allowed");
    server.logins->logins["assets"].token = server.fake.token;
    Cancel stopped;
    stopped.cancel();
    CHECK(transport->put(endpoint, "/chars/tex.txt", from, "*", progress, stopped).status == Status::Cancelled, "a cancelled save is cancelled");
    CHECK(transport->put(endpoint, "/chars/tex.txt", net.root / "nothing.txt", "*", progress, cancel).status == Status::Error,
          "and a file that isn't on this machine is an error");
    server.fake.down = true;
    CHECK(transport->put(endpoint, "/chars/tex.txt", from, "*", progress, cancel).status == Status::Unreachable, "a server that's down is unreachable");
    server.fake.down = false;

    // The store itself, asked as a client that cheats would: it's the store that holds a save to what was signed.
    const fs::path scratch = net.root / "another.txt";
    const SignedUpload honest = askedByAnother(endpoint, server.fake.token, "chars/cheat.txt", "what was promised", "none");
    CHECK(honest.code == 200 && !honest.url.empty() && honest.headers.size() == 3, "another client is answered a URL and three headers: %d",
          int(honest.headers.size()));
    CHECK(sentToTheStore(honest, "something else", scratch) == 400, "other content than was promised is refused by the store");
    SignedUpload dropped = honest;
    dropped.headers.erase(std::remove_if(dropped.headers.begin(), dropped.headers.end(),
                                         [](const std::string& header) { return header.rfind("if-none-match", 0) == 0; }),
                          dropped.headers.end());
    CHECK(dropped.headers.size() == 2 && sentToTheStore(dropped, "what was promised", scratch) == 403, "and so is a condition left out");
    CHECK(!fs::exists(server.fake.root / "chars/cheat.txt") && sentToTheStore(honest, "what was promised", scratch) == 200 &&
              sentToTheStore(honest, "what was promised", scratch) == 412,
          "what was promised is taken, once");
}

USDCC_TEST(assets_assetserver_writes) {
    Net net;
    AssetServer prod(net.root / "prod");
    AssetServer test(net.root / "test");
    writeScene(prod.fake.root, "prod", true);
    writeScene(test.fake.root, "test", false);
    WriteServers write;
    write.scheme = "usdcc";
    Endpoint prodEndpoint = prod.endpoint;
    prodEndpoint.id = "prod";
    prodEndpoint.readOnly = true;
    Endpoint testEndpoint = test.endpoint;
    testEndpoint.id = "test";
    write.config.environment = "test";
    write.config.endpoints["prod"] = prodEndpoint;
    write.config.endpoints["test"] = testEndpoint;
    write.config.environments["prod"]["usdcc"]["studio"] = {"prod"};
    write.config.environments["test"]["usdcc"]["studio"] = {"test", "prod"};
    setDefaultConfig(write.config);
    write.prodRoot = prod.fake.root;
    write.testRoot = test.fake.root;
    // Where a PUT goes: the stores.
    write.prodRequests = [&prod]() { return prod.store.requests(); };
    write.testRequests = [&test]() { return test.store.requests(); };
    write.forgetRequests = [&prod, &test]() {
        prod.forgetRequests();
        test.forgetRequests();
    };
    // Layers saved, exported and saved over themselves, as to a WebDAV server and a bucket.
    checkWriting(write);
    CHECK(prod.asked("POST", "/uploads") == 0 && putsOf(prod.store.requests()).empty(), "the read-only server was never asked to take a file");
    CHECK(test.fake.withLogin == 0 && prod.fake.withLogin == 0 && test.fake.unsignedRequests == 0, "and no login went to either store");

    test.fake.mayWrite = false;
    ArResolverContextBinder binder(write.context("test"));
    TfErrorMark mark;
    CHECK(!writeAsset("usdcc://studio/refused.txt", "no"), "a login that may only read fails the write");
    const std::string errors = errorsOf(mark);
    mark.Clear();
    CHECK(errors.find("'test' is not allowed") != std::string::npos && errors.find("may not write to the library") != std::string::npos,
          "naming the server, and why in the server's words: %s", errors.c_str());
}

// docs/in-progress/ASSET_SERVER.md §5.2: the server's index learns of a save from the store, a
// moment after. What was saved here is what the file is until then.
USDCC_TEST(assets_assetserver_saves_while_the_server_hasnt_heard) {
    Net net;
    AssetServer server(net.root / "show");
    writeScene(server.fake.root, "prod", true);
    const Endpoint& endpoint = server.endpoint;
    const std::string& token = server.fake.token;
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    if (!transport) return;
    Cancel cancel;
    ArResolver& resolver = ArGetResolver();
    const ArResolverContextBinder binder(server.context());
    const std::string note = "usdcc://show/new/deep/note.txt";
    const std::string tex = "usdcc://show/chars/tex.txt";
    const fs::path scratch = net.root / "another.txt";
    CHECK(contentNow(tex) == "prod texture", "a file opens");
    const std::string texBefore = transport->stat(endpoint, "/chars/tex.txt", cancel).value.etag;

    server.fake.indexBehind = true;
    CHECK(writeAsset(note, "first"), "a new file is saved, in folders that weren't there");
    CHECK(askedOfTheApi(endpoint, token, "/tree/").body.find("\"new\"") == std::string::npos &&
              askedOfTheApi(endpoint, token, "/tree/new/deep").code == 404,
          "which the server's own listing doesn't have yet");
    server.forgetRequests();
    CHECK(!resolver.Resolve(note).empty() && contentNow(note) == "first", "it resolves and opens at once all the same");
    CHECK(server.store.count("GET") == 0, "from the cache: what was saved isn't downloaded (%d)", server.store.count("GET"));
    Result<std::vector<Entry>> listed = transport->list(endpoint, "/new/deep", cancel);
    CHECK(listed.ok() && listed.value.size() == 1 && listed.value[0].name == "note.txt" && listed.value[0].size == 5 && !listed.value[0].etag.empty(),
          "its folder lists it: %s %d", statusName(listed.status), int(listed.value.size()));
    listed = transport->list(endpoint, "/", cancel);
    CHECK(listed.ok() && listed.value.size() == 3 && listed.value[1].name == "new" && listed.value[1].isFolder,
          "and the library lists the folder it's in, in its place by name: %d", int(listed.value.size()));
    listed = transport->list(endpoint, "/new", cancel);
    CHECK(listed.ok() && listed.value.size() == 1 && listed.value[0].name == "deep" && listed.value[0].isFolder, "as does the folder between");
    CHECK(transport->stat(endpoint, "/new/deep", cancel).value.isFolder && transport->stat(endpoint, "/new/deep/note.txt", cancel).value.size == 5 &&
              transport->stat(endpoint, "/new/nothing.txt", cancel).status == Status::Missing,
          "asked about one by one, they're there too, and what wasn't saved isn't");
    const Result<EntryPage> browsed = transport->listPage(endpoint, "/new/deep", std::string(), cancel);
    CHECK(browsed.ok() && browsed.value.entries.size() == 1, "browsing shows it");

    CHECK(writeAsset(note, "second") && contentNow(note) == "second", "saved again over its own save, and opened: the second");
    const std::vector<ServerRequest> puts = putsOf(server.store.requests());
    CHECK(puts.size() == 1 && !headerOf(puts[0], "if-match").empty() && headerOf(puts[0], "if-match") != "*",
          "only if it's still the version the first save made, which the server has never listed: If-Match '%s'",
          puts.empty() ? "" : headerOf(puts[0], "if-match").c_str());

    // A file the server does list, as it was before.
    CHECK(writeAsset(tex, "painted"), "a file that was there is saved over");
    CHECK(askedOfTheApi(endpoint, token, "/tree/chars").body.find(texBefore.substr(1, texBefore.size() - 2)) != std::string::npos,
          "which the server's listing still has as it was");
    CHECK(contentNow(tex) == "painted" && transport->stat(endpoint, "/chars/tex.txt", cancel).value.size == 7, "it opens as it was saved");
    CHECK(writeAsset(tex, "painted twice") && contentNow(tex) == "painted twice", "and again, saved over that save");
    listed = transport->list(endpoint, "/chars", cancel);
    CHECK(listed.ok() && listed.value.size() == 4 && listed.value[2].name == "tex.txt" && listed.value[2].size == 13,
          "the listing has it once, as it was saved, among the others as they are: %d", int(listed.value.size()));
    // In a folder too big to list at once, where a file is asked about by itself.
    server.fake.folderLimit = 2;
    CHECK(transport->list(endpoint, "/chars", cancel).status == Status::NotSupported && contentNow(tex) == "painted twice",
          "and in a folder the server won't list whole, where each file is asked about");
    server.fake.folderLimit = 1000;

    // Someone else saves after: the store holds this process to the version it has.
    CHECK(savedByAnother(endpoint, token, "chars/tex.txt", "theirs", scratch) == 200, "someone else saves over it");
    TfErrorMark mark;
    CHECK(!writeAsset(tex, "mine again"), "saving over that fails");
    const std::string errors = errorsOf(mark);
    mark.Clear();
    CHECK(errors.find("changed on the server 'show' since it was opened") != std::string::npos && readFile(server.fake.root / "chars/tex.txt") == "theirs",
          "as a conflict, and theirs stays: %s", errors.c_str());
    CHECK(savedByAnother(endpoint, token, "new/appeared.txt", "theirs", scratch, "none") == 200, "someone else saves a new file");
    TfErrorMark second;
    CHECK(!writeAsset("usdcc://show/new/appeared.txt", "mine"), "saving a new file where theirs appeared fails");
    const std::string appeared = errorsOf(second);
    second.Clear();
    CHECK(appeared.find("a file is there now that this one wasn't opened from") != std::string::npos &&
              readFile(server.fake.root / "new/appeared.txt") == "theirs",
          "as a conflict too: %s", appeared.c_str());

    // The store's events arrive: the server's word is what counts from here.
    server.fake.heard();
    server.fake.indexBehind = false;
    CHECK(contentNow(tex) == "theirs" && contentNow(note) == "second", "once the server has heard, its listing is the answer: theirs, and this one's");
    listed = transport->list(endpoint, "/new/deep", cancel);
    CHECK(listed.ok() && listed.value.size() == 1, "with each file once: %d", int(listed.value.size()));
    writeFile(server.fake.root / "new/deep/note.txt", "changed on the server");
    CHECK(contentNow(note) == "changed on the server", "and a later change on the server isn't covered up by what was saved here before");
    CHECK(server.loginsWentWhereTheyBelong(), "no login went to the store");
}

// Against the real server and its S3 store, when one is named (above): the store's own
// conditions and checksum, and an index that really is a moment behind.
USDCC_TEST(assets_assetserver_saves_to_a_real_server) {
    if (!RealAssetServer::named()) return;
    Net net;
    RealAssetServer real;
    const Endpoint& endpoint = real.endpoint;
    const std::string token = real.login.token;
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    if (!transport) return;
    Cancel cancel;
    Progress progress;
    ArResolver& resolver = ArGetResolver();
    const ArResolverContextBinder binder(real.context());
    // A folder of this run's own: the library is kept between runs where a person runs this.
    const std::string folder = "saved/run-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    const std::string note = "usdcc://show/" + folder + "/a note.txt";
    const std::string notePath = "/" + folder + "/a note.txt";
    const fs::path scratch = net.root / "another.txt";
    struct Downloads : ActivityListener {
        std::atomic<int> count{0};
        void started(const std::string&) override { ++count; }
    };

    CHECK(resolver.Resolve(note).empty(), "a file that isn't there yet doesn't resolve");
    TfErrorMark saving;
    CHECK(writeAsset(note, "first"), "a new file is saved: %s", errorsOf(saving).c_str());
    saving.Clear();
    CHECK(!resolver.Resolve(note).empty() && contentNow(note) == "first", "and resolves and opens at once, whatever the server has heard");
    const Result<Entry> first = transport->stat(endpoint, notePath, cancel);
    CHECK(first.ok() && first.value.size == 5 && first.value.etag.size() > 2 && first.value.etag.front() == '"',
          "with the store's ETag: %s %s", statusName(first.status), first.value.etag.c_str());
    CHECK(writeAsset(note, "second") && contentNow(note) == "second", "saved again, over the version the first save made");
    const Result<Entry> second = transport->stat(endpoint, notePath, cancel);
    CHECK(second.ok() && second.value.size == 6 && second.value.etag != first.value.etag, "which is another version: %s", second.value.etag.c_str());

    // The file from the store itself, by a download that has nothing in the cache to go on.
    const fs::path into = net.root / "fetched.txt";
    const Result<Entry> fetched = transport->fetch(endpoint, notePath, into, std::string(), progress, cancel);
    CHECK(fetched.ok() && readFile(into) == "second" && fetched.value.etag == second.value.etag,
          "the store has what was saved, under the ETag it answered the save with: %s %s", statusName(fetched.status), fetched.value.etag.c_str());

    // A version that's no longer the file's.
    writeFile(scratch, "stale");
    const Result<Entry> stale = transport->put(endpoint, notePath, scratch, first.value.etag, progress, cancel);
    CHECK(stale.status == Status::Conflict, "saving over a version it isn't any more is a conflict, said by the store: %s %s",
          statusName(stale.status), stale.message.c_str());

    // Someone else's saves, around this process.
    const std::string theirs = "someone else's";
    CHECK(savedByAnother(endpoint, token, folder + "/a note.txt", theirs, scratch) == 200, "someone else saves over it");
    TfErrorMark mark;
    CHECK(!writeAsset(note, "mine"), "saving over that fails");
    const std::string errors = errorsOf(mark);
    mark.Clear();
    CHECK(errors.find("changed on the server 'show' since it was opened") != std::string::npos, "as a conflict: %s", errors.c_str());
    CHECK(savedByAnother(endpoint, token, folder + "/appeared.txt", theirs, scratch, "none") == 200, "someone else saves a new file");
    TfErrorMark another;
    CHECK(!writeAsset("usdcc://show/" + folder + "/appeared.txt", "mine"), "saving a new file where theirs appeared fails");
    CHECK(errorsOf(another).find("a file is there now that this one wasn't opened from") != std::string::npos, "as a conflict too: %s",
          errorsOf(another).c_str());
    another.Clear();
    const SignedUpload cheat = askedByAnother(endpoint, token, folder + "/cheat.txt", "what was promised", "none");
    CHECK(cheat.code == 200 && sentToTheStore(cheat, "something else", scratch) == 400 && sentToTheStore(cheat, "what was promised", scratch) == 200,
          "the store refuses other content than was promised, and takes what was");

    // The store's events arrive, within seconds: the server's own listing has all three, theirs as theirs.
    bool heard = false;
    for (int tries = 0; tries < 300 && !heard; ++tries) {
        const HttpResponse asked = askedOfTheApi(endpoint, token, "/files/" + percentEncodeStrict(folder + "/a note.txt", true), "HEAD");
        const std::string tree = askedOfTheApi(endpoint, token, "/tree/" + percentEncodeStrict(folder, true)).body;
        heard = asked.header("x-usdcc-size") == std::to_string(theirs.size()) && tree.find("appeared.txt") != std::string::npos &&
                tree.find("cheat.txt") != std::string::npos;
        if (!heard) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    CHECK(heard, "the server hears of every save from its store, within half a minute");
    const Result<std::vector<Entry>> listed = transport->list(endpoint, "/" + folder, cancel);
    CHECK(listed.ok() && listed.value.size() == 3 && listed.value[0].name == "a note.txt" && listed.value[0].size == theirs.size(),
          "and its listing is the answer from there: three files, the note as someone else saved it (%d)", int(listed.value.size()));
    const std::shared_ptr<Downloads> downloads = std::make_shared<Downloads>();
    setActivityListener(downloads);
    CHECK(contentNow(note) == theirs && downloads->count == 1, "which opens as theirs, downloaded once: %d", downloads->count.load());

    // A layer, saved as Sdf saves one, and opened again.
    const std::string layerPath = "usdcc://show/" + folder + "/saved.usda";
    const SdfLayerRefPtr shot = SdfLayer::FindOrOpen("usdcc://show/shots/shot.usda");
    CHECK(shot && shot->Export(layerPath), "a layer exports to the server");
    const SdfLayerRefPtr saved = SdfLayer::FindOrOpen(layerPath);
    CHECK(saved && saved->GetPrimAtPath(SdfPath("/Shot")), "and opens from it");
    if (!saved) return;
    saved->SetComment("saved to a real server");
    CHECK(saved->Save(), "it saves over itself");
    const SdfLayerRefPtr check = SdfLayer::OpenAsAnonymous(layerPath);
    CHECK(check && check->GetComment() == "saved to a real server", "with what was changed");
}
// --- Revisions on a real asset server (docs/done/FILE_REVISIONS.md) ----------------------
// Publish, read a revision, label it.

namespace {

// Whether the server's own index has the file, at `etag` when one is given: its folder's listing,
// asked past what this process saved (which the transport answers with until the server has
// heard), and not a HEAD, which asks the store about a file the index doesn't know yet.
bool serverHasHeard(const RealAssetServer& real, const std::string& path, const std::string& etag) {
    const size_t slash = path.rfind('/');
    const std::string folder = path.substr(0, slash), name = path.substr(slash + 1);
    for (int i = 0; i < 100; ++i) {
        Cancel cancel;
        Progress quiet;
        HttpRequest request;
        request.url = real.endpoint.url + "/tree" + percentEncodeStrict(folder, true);
        request.credential = real.endpoint.credential;
        request.credentialOverHttp = true;
        const HttpResponse response = httpRequest(request, quiet, cancel);
        const JsValue root = response.status == Status::Ok && response.code == 200 ? JsParseString(response.body) : JsValue();
        if (root.IsObject() && root.GetJsObject().count("entries") && root.GetJsObject().at("entries").IsArray()) {
            for (const JsValue& entry : root.GetJsObject().at("entries").GetJsArray()) {
                if (!entry.IsObject()) continue;
                const JsObject& listed = entry.GetJsObject();
                const auto named = listed.find("name");
                const auto tag = listed.find("etag");
                if (named == listed.end() || !named->second.IsString() || named->second.GetString() != name) continue;
                if (etag.empty() || (tag != listed.end() && tag->second.IsString() && tag->second.GetString() == etag)) return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}

}  // namespace

USDCC_TEST(assets_assetserver_revisions_on_a_real_server) {
    if (!RealAssetServer::named()) return;
    Net net;
    RealAssetServer real;
    const Endpoint& endpoint = real.endpoint;
    const std::shared_ptr<Transport> transport = transportFor("usdcc");
    const std::shared_ptr<Versioning> versioning = versioningFor("usdcc");
    CHECK(transport && versioning, "the protocol and its versioning");
    if (!transport || !versioning) return;
    Cancel cancel;
    Progress progress;
    const ArResolverContextBinder binder(real.context());
    const Context context(real.config, "prod");
    const std::string folder = "published/run-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    const std::string crate = "usdcc://show/" + folder + "/crate.usda";
    const std::string one = "#usda 1.0\n(\n    doc = \"one\"\n)\n";

    TfErrorMark saving;
    CHECK(writeAsset(crate, one) && writeAsset("usdcc://show/" + folder + "/tex/wood.txt", "wood"), "two files saved: %s",
          errorsOf(saving).c_str());
    saving.Clear();
    CHECK(serverHasHeard(real, "/" + folder + "/crate.usda", "") && serverHasHeard(real, "/" + folder + "/tex/wood.txt", ""),
          "and the server has heard of them");
    Result<std::vector<Revision>> listed = versioning->revisions(endpoint, "/" + folder + "/crate.usda", cancel);
    CHECK(listed.ok() && listed.value.empty(), "nothing published yet: %s %s", statusName(listed.status), listed.message.c_str());

    Result<std::string> called = callUri(crate, context, "publish", "{\"note\": \"first look\"}", cancel);
    CHECK(called.ok() && called.value.find("\"revision\":1") != std::string::npos, "published as revision 1: %s",
          (called.ok() ? called.value : called.message).c_str());
    CHECK(writeAsset(crate, "#usda 1.0\n(\n    doc = \"two\"\n)\n"), "saved again");
    const Result<Entry> saved = transport->stat(endpoint, "/" + folder + "/crate.usda", cancel);
    CHECK(saved.ok() && serverHasHeard(real, "/" + folder + "/crate.usda", saved.value.etag), "and the server has heard of that");
    called = callUri(crate, context, "publish", "{}", cancel);
    CHECK(called.ok() && called.value.find("\"revision\":2") != std::string::npos, "published again: revision 2: %s",
          (called.ok() ? called.value : called.message).c_str());
    listed = versioning->revisions(endpoint, "/" + folder + "/tex/wood.txt", cancel);
    CHECK(listed.ok() && listed.value.empty(), "the other file has no revisions of its own");

    listed = versioning->revisions(endpoint, "/" + folder + "/crate.usda", cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[0].id == "2" && listed.value[1].note == "first look",
          "two revisions, newest first: %d", int(listed.value.size()));
    const fs::path into = net.root / "pinned.usda";
    CHECK(transport->fetch(endpoint, "/" + folder + "/crate.usda@1", into, std::string(), progress, cancel).ok() && readFile(into) == one,
          "revision 1 reads what was published, after the save");
    const UsdStageRefPtr stage = UsdStage::Open(crate + "@1", real.context());
    CHECK(stage && stage->GetRootLayer()->GetDocumentation() == "one", "a stage opens at revision 1");

    const Result<std::set<std::string>> rights = transport->rights(endpoint, cancel);
    CHECK(rights.ok() && rights.value.count("write") && rights.value.count("labels"), "the login may write and move labels: %s",
          rights.message.c_str());
    called = callUri(crate, context, "move_label", "{\"label\": \"approved\", \"revision\": 1}", cancel);
    CHECK(called.ok(), "'approved' put on revision 1: %s", called.message.c_str());
    CHECK(transport->fetch(endpoint, "/" + folder + "/crate.usda@approved", into, std::string(), progress, cancel).ok() && readFile(into) == one,
          "and it reads that revision");
    listed = versioning->revisions(endpoint, "/" + folder + "/crate.usda@approved", cancel);
    CHECK(listed.ok() && listed.value.size() == 2 && listed.value[1].labels == std::vector<std::string>{"approved"}, "the list says so");
    called = callUri(crate, context, "move_label", "{\"label\": \"approved\", \"revision\": 7}", cancel);
    CHECK(called.status == Status::Missing, "a revision that isn't there: %s", called.message.c_str());
    // A library without a list of its own (docs/done/REVISION_LABELS.md §3.1).
    const Result<std::vector<LabelKind>> kinds = versioning->labels(endpoint, cancel);
    CHECK(kinds.ok() && kinds.value.size() == 1 && kinds.value[0].name == "approved" && kinds.value[0].unique,
          "its labels are 'approved', unique: %s %d", kinds.message.c_str(), int(kinds.value.size()));
    called = callUri(crate, context, "put_label", "{\"label\": \"approved\", \"revision\": 2}", cancel);
    CHECK(called.ok() && called.value.find("\"moved_from\":1") != std::string::npos, "put on revision 2, it moves: %s",
          (called.ok() ? called.value : called.message).c_str());
    called = callUri(crate, context, "put_label", "{\"label\": \"final\", \"revision\": 2}", cancel);
    CHECK(!called.ok(), "a label the list hasn't is refused: %s", called.message.c_str());
    const Result<EntryPage> labelled = transport->listLabelled(endpoint, "/" + folder, "approved", std::string(), cancel);
    bool found = false;
    bool others = false;
    for (const Entry& entry : labelled.value.entries) {
        if (entry.name == "crate.usda") {
            found = entry.labels == std::vector<std::pair<std::string, std::string>>({{"approved", "2"}});
        } else if (!entry.isFolder) {
            others = true;
        }
    }
    CHECK(labelled.ok() && found && !others, "the folder's listing has the label, and lists the files with it: %s", labelled.message.c_str());
    TfErrorMark writing;
    CHECK(!writeAsset(crate + "@1", "no"), "a revision can't be saved over");
    writing.Clear();
}

#endif  // USDCC_ASSETS_ASSETSERVER_PROTOCOL_DIR

#ifdef USDCC_ASSETS_HTTP_PROTOCOL_DIR
USDCC_TEST(assets_http_refuses_to_write) {
    Net net;
    FolderServer folder;
    folder.root = net.root / "web";
    writeScene(folder.root, "web", true);
    TestServer server([&folder](const ServerRequest& request) { return serveFolder(folder, request); });
    Config config;
    config.httpAllow = {TestServer::host()};
    setDefaultConfig(config);
    ArResolver& resolver = ArGetResolver();

    std::string why;
    CHECK(!resolver.CanWriteAssetToPath(resolver.Resolve(server.url() + "/shots/shot.usda"), &why) && !why.empty(),
          "an http:// URL can't be written to: %s", why.c_str());
    const std::shared_ptr<Transport> transport = transportFor("http");
    Cancel cancel;
    Progress progress;
    CHECK(transport && !transport->canPut() &&
              transport->put(Endpoint(), "/a.txt", net.root / "a.txt", std::string(), progress, cancel).status == Status::NotSupported,
          "plain HTTP has no put()");
    TfErrorMark mark;
    const SdfLayerRefPtr layer = SdfLayer::FindOrOpen(server.url() + "/shots/shot.usda");
    if (layer) {
        layer->SetComment("mine");
        CHECK(!layer->PermissionToSave() && !layer->Save(), "a layer from a URL isn't saved");
    }
    CHECK(!SdfLayer::CreateNew(server.url() + "/shots/new.usda"), "nor is one made there");
    mark.Clear();
    CHECK(server.count("PUT") == 0, "and the server is never asked to write");
}
#endif  // USDCC_ASSETS_HTTP_PROTOCOL_DIR

// --- Configurations from a URL (docs/in-progress/ASSET_SOURCES.md §7) ---------------------

namespace {

// Serves one configuration, with switches.
struct SourceServer {
    std::mutex mutex;
    std::string text;
    std::string etag = "\"1\"";
    std::string login;  // "user:password"; empty for none
    std::string redirectTo;
    int code = 200;
    usdcc::test::TestServer server{[this](const usdcc::test::ServerRequest& request) {
        std::lock_guard<std::mutex> lock(mutex);
        usdcc::test::ServerResponse response;
        if (!redirectTo.empty() && request.target == "/config.json") {
            response.code = 302;
            response.headers.push_back({"Location", redirectTo});
            return response;
        }
        if (code != 200) {
            response.code = code;
            return response;
        }
        const auto auth = request.headers.find("authorization");
        if (!login.empty() && auth == request.headers.end()) {
            response.code = 401;
            return response;
        }
        const auto known = request.headers.find("if-none-match");
        if (known != request.headers.end() && known->second == etag) {
            response.code = 304;
            return response;
        }
        if (!etag.empty()) response.headers.push_back({"ETag", etag});
        response.body = text;
        return response;
    }};

    void serve(const std::string& now, const std::string& tag) {
        std::lock_guard<std::mutex> lock(mutex);
        text = now;
        etag = tag;
    }
    SourceEntry entry() const { return {"studio-a", "", server.url() + "/config.json"}; }
};

std::string sourceText(const char* url) {
    return std::string(
               "{ \"name\": \"studio-a\", \"environment\": \"prod\", \"endpoints\": { \"nas\": { \"scheme\": \"webdav\", "
               "\"url\": \"") +
           url + "\" } }, \"environments\": { \"prod\": { \"webdav\": { \"server1\": [\"nas\"] } } } }";
}

// Copies in a folder of their own, and no one's logins.
struct SourceScope {
    fs::path folder;
    ScopedMemoryStore store;
    explicit SourceScope(const Net& net) : folder(net.root / "copies") {
        TfSetenv("USDCC_ASSET_SOURCES", toUtf8(folder));
        allowLoopbackSources(true);
        setFetchSourcesAtLoad(false);
    }
    ~SourceScope() {
        allowLoopbackSources(false);
        setFetchSourcesAtLoad(true);
        TfUnsetenv("USDCC_ASSET_SOURCES");
    }
};

constexpr std::chrono::milliseconds kPatience{5000};

}  // namespace

USDCC_TEST(assets_source_urls_are_https) {
    CHECK(badSourceUrl("https://studio.example/assets.json").empty(), "https is fine");
    CHECK(!badSourceUrl("http://studio.example/assets.json").empty() && !badSourceUrl("file:///c/a.json").empty() &&
              !badSourceUrl("studio.example/a.json").empty() && !badSourceUrl("https://").empty(),
          "nothing else is");
    CHECK(!badSourceUrl("https://me:secret@studio.example/a.json").empty(), "nor a login in it");
    CHECK(!badSourceUrl("http://127.0.0.1/a.json").empty(), "loopback neither, outside tests");
    allowLoopbackSources(true);
    CHECK(badSourceUrl("http://127.0.0.1:80/a.json").empty() && !badSourceUrl("http://127.0.0.1.evil.example/a").empty(),
          "and in tests only that");
    allowLoopbackSources(false);
}

USDCC_TEST(assets_source_from_a_url_is_kept) {
    Net net;
    SourceScope scope(net);
    SourceServer server;
    server.serve(sourceText("https://one.invalid"), "\"1\"");
    const SourceEntry entry = server.entry();

    LoadedSource loaded = loadSource(entry, {});
    CHECK(!loaded.problem.empty() && server.server.requests().empty(), "the app's loading never asks the server");
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Changed, "fetched");
    loaded = loadSource(entry, {});
    CHECK(loaded.problem.empty() && loaded.config.endpoints.at("nas").url == "https://one.invalid" && loaded.checked > 0,
          "and read from its copy: %s", loaded.problem.c_str());
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Unchanged &&
              server.server.requests().back().headers.count("if-none-match"),
          "asked again by its ETag");

    server.serve("{ not json", "\"2\"");
    SourceRefresh result = refreshSource(entry, kPatience);
    loaded = loadSource(entry, {});
    CHECK(result.what == Refreshed::Failed && loaded.problem.empty() && !loaded.fetchProblem.empty() &&
              loaded.config.endpoints.count("nas"),
          "what doesn't parse leaves the copy, and is said: %s", loaded.fetchProblem.c_str());
    server.serve("{ \"error\": \"try later\" }", "\"2b\"");
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Failed && loadSource(entry, {}).config.endpoints.count("nas"),
          "and so does an error served as JSON");
    server.code = 503;
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Failed && loadSource(entry, {}).problem.empty(),
          "so does a server that's down");
    server.code = 200;
    server.serve(sourceText("https://two.invalid"), "");
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Changed, "a change is taken");
    loaded = loadSource(entry, {});
    CHECK(loaded.config.endpoints.at("nas").url == "https://two.invalid" && loaded.fetchProblem.empty(), "and used");
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Unchanged, "without ETags the text tells");

    SourceEntry other = entry;
    other.alias = "another";
    CHECK(!loadSource(other, {}).problem.empty(), "another alias has a copy of its own");
    Config personal;
    personal.sources.push_back(entry);
    const Config merged = mergeSources(personal, loadSources(personal, {}));
    CHECK(merged.environments.count("studio-a/prod") && merged.sourceLogins.count("studio-a/@source"), "merged as any source");
    forgetSourceCopy(entry);
    CHECK(!loadSource(entry, {}).problem.empty() && fs::is_empty(scope.folder), "forgotten, nothing is left of it");

    setFetchSourcesAtLoad(true);
    CHECK(loadSource(entry, {}).problem.empty(), "a tool with no copy fetches it once");
    const size_t asked = server.server.requests().size();
    loadSource(entry, {});
    CHECK(server.server.requests().size() == asked, "and then reads the copy");
    forgetSourceCopy(entry);
    setOffline(true);
    CHECK(!loadSource(entry, {}).problem.empty() && server.server.requests().size() == asked, "offline it doesn't");
}

USDCC_TEST(assets_source_logins_stay_with_their_server) {
    Net net;
    SourceScope scope(net);
    SourceServer server;
    server.login = "ada:pw";
    server.serve(sourceText("https://one.invalid"), "\"1\"");
    const SourceEntry entry = server.entry();
    SourceRefresh result = refreshSource(entry, kPatience);
    CHECK(result.wantsLogin && result.problem.find("studio-a/@source") != std::string::npos, "a 401 names the login: %s",
          result.problem.c_str());
    scope.store->logins["studio-a/@source"] = {"ada", "pw"};
    scope.store->logins["@source"] = {"someone", "else"};
    CHECK(refreshSource(entry, kPatience, true).wantsLogin && !server.server.requests().back().headers.count("authorization"),
          "asked anonymously, nothing is sent");
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Changed, "with it, it's fetched");

    SourceServer elsewhere;
    elsewhere.serve(sourceText("https://evil.invalid"), "\"9\"");
    server.redirectTo = elsewhere.server.url() + "/config.json";
    result = refreshSource(entry, kPatience);
    CHECK(result.what == Refreshed::Failed && elsewhere.server.requests().empty(), "a redirect to another host isn't followed: %s",
          result.problem.c_str());
    server.redirectTo = "/moved.json";
    server.serve(sourceText("https://moved.invalid"), "\"3\"");
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Changed, "one on the same host is");
    server.redirectTo = "/config.json";
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Failed, "but not for ever");
    server.redirectTo.clear();
    server.serve(std::string(9 * 1024 * 1024, ' '), "\"4\"");
    CHECK(refreshSource(entry, kPatience).what == Refreshed::Failed, "and nothing larger than a configuration is");
    CHECK(loadSource(entry, {}).config.endpoints.at("nas").url == "https://moved.invalid", "the last good copy stays");
}

USDCC_TEST(assets_http_threads_end) {
    // A thread whose request died in a name lookup has to end: cleaning libcurl up as it did
    // could wait for ever, with the loader lock held.
    Net net;
    for (int round = 0; round < 5; ++round) {
        std::vector<std::thread> threads;
        for (int i = 0; i < 8; ++i) {
            threads.emplace_back([round, i]() {
                HttpRequest request;
                request.url = "https://host-" + std::to_string(round) + "-" + std::to_string(i) + ".invalid/a.json";
                request.connectTimeout = std::chrono::milliseconds(i % 2 ? 1 : 200);
                Progress progress;
                Cancel cancel;
                httpRequest(request, progress, cancel);
            });
        }
        for (std::thread& thread : threads) thread.join();
    }
    CHECK(true, "they did");
}
