// Packaging with a server (docs/in-progress/STAGE_PACKAGE.md §10): a stage on disk packaged to a
// folder on a WebDAV server inside this program, package.json last; and a stage on the server
// packaged to disk, its files under _external/webdav/. Both packages resolve inside
// themselves. And a .usdz onto the server, which is one upload. Runs in usdcc_ui_tests,
// with WebDAV in the build.
#include "test_harness.h"

#include "assets_test_server.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/disk_cache.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/transport.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/stage_package.h"

#include <pxr/usd/usd/stage.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <chrono>
#include <filesystem>

PXR_NAMESPACE_USING_DIRECTIVE
namespace assets = usdcc::assets;
using usdcc::test::FolderServer;
using usdcc::test::ServerRequest;
using usdcc::test::TestServer;

namespace {

std::filesystem::path pathOf(const QString& file) { return std::filesystem::path(file.toStdWString()); }

// One writable WebDAV server, nas1, over a folder.
struct Nas {
    QTemporaryDir folder;
    FolderServer files;
    TestServer server;
    std::vector<std::string> puts;  // the paths uploaded, in order

    Nas() : server([this](const ServerRequest& request) {
                if (request.method == "PUT") puts.push_back(request.target);
                return serveFolder(files, request);
            }) {
        files.root = pathOf(folder.filePath(QStringLiteral("nas")));
        QDir().mkpath(folder.filePath(QStringLiteral("nas")));  // the server's root is there
        assets::DiskCache::setSharedRoot(pathOf(folder.filePath(QStringLiteral("cache"))));
        assets::setLookupLifetime(std::chrono::milliseconds(0));
        assets::Endpoint endpoint;
        endpoint.id = "nas1";
        endpoint.scheme = "webdav";
        endpoint.url = server.url();
        assets::Config config;
        config.endpoints["nas1"] = endpoint;
        assets::setDefaultConfig(config);
    }
    ~Nas() { assets::useDefaultConfigFile(); }

    QString path(const QString& rel) const { return QDir(folder.filePath(QStringLiteral("nas"))).filePath(rel); }
};

bool write(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

}  // namespace

USDCC_TEST(package_stage_server) {
    assets::loadProtocolPlugins();
    if (!assets::transportFor("webdav")) {
        CHECK(false, "the WebDAV protocol plugin isn't loaded");
        return;
    }
    Nas nas;
    QTemporaryDir local;
    const QString project = local.filePath(QStringLiteral("project"));
    CHECK(write(project + "/assets/tex/wood.png", "wood") &&
              write(project + "/assets/box.usda",
                    "#usda 1.0\n(\n    defaultPrim = \"Box\"\n)\ndef Cube \"Box\"\n{\n"
                    "    asset wood = @./tex/wood.png@\n}\n") &&
              write(project + "/shots/shot.usda",
                    "#usda 1.0\ndef Xform \"World\" (\n    references = @../assets/box.usda@\n)\n{\n}\n"),
          "the project is written");

    // --- A stage on disk, packaged onto the server ---
    const UsdStageRefPtr stage = UsdStage::Open((project + "/shots/shot.usda").toStdString());
    if (!stage) return;
    const usdcc::usd::PackagePlan plan = usdcc::usd::scanPackage(stage);
    CHECK(plan.ok(), "scanned: %s", qPrintable(plan.error));
    const QString url = QStringLiteral("webdav://nas1/deliveries/sh010");
    const usdcc::usd::PackageResult up = usdcc::usd::writePackage(plan, url);
    CHECK(up.ok && up.folder == url, "uploaded: %s", qPrintable(up.error));
    CHECK(QFileInfo::exists(nas.path("deliveries/sh010/shot.usda")) &&
              read(nas.path("deliveries/sh010/resources/assets/tex/wood.png")) == "wood",
          "the files are on the server");
    CHECK(!nas.puts.empty() && QString::fromStdString(nas.puts.back()).endsWith("/package.json"),
          "package.json is uploaded last: %s", nas.puts.empty() ? "nothing" : nas.puts.back().c_str());
    const QStringList problems = usdcc::usd::checkPackage(url);
    CHECK(problems.isEmpty(), "it resolves inside itself on the server: %s", qPrintable(problems.join("; ")));
    const usdcc::usd::PackageResult again = usdcc::usd::writePackage(plan, url);
    CHECK(!again.ok, "a package there isn't replaced unless asked");
    CHECK(usdcc::usd::writePackage(plan, url, true).ok, "and is when asked");
    CHECK(QDir(QDir::tempPath()).entryList({"usdcc-package-*"}, QDir::Dirs).isEmpty(), "no staging folder left behind");

    // --- The same stage as a .usdz on the server: one file ---
    usdcc::usd::PackageOptions asUsdz;
    asUsdz.container = usdcc::usd::PackageOptions::Container::Usdz;
    const usdcc::usd::PackagePlan usdzPlan = usdcc::usd::scanPackage(stage, asUsdz);
    const QString usdzUrl = QStringLiteral("webdav://nas1/deliveries/sh010.usdz");
    nas.puts.clear();
    const usdcc::usd::PackageResult usdzUp = usdcc::usd::writePackage(usdzPlan, usdzUrl);
    CHECK(usdzUp.ok && usdzUp.folder == usdzUrl && usdzUp.stage == usdzUrl, "the .usdz uploaded: %s", qPrintable(usdzUp.error));
    CHECK(nas.puts.size() == 1 && QFileInfo(nas.path("deliveries/sh010.usdz")).isFile(), "as one file: %d upload(s)",
          int(nas.puts.size()));
    const QStringList usdzProblems = usdcc::usd::checkPackage(usdzUrl);
    CHECK(usdzProblems.isEmpty(), "it resolves inside itself on the server: %s", qPrintable(usdzProblems.join("; ")));
    CHECK(!usdcc::usd::writePackage(usdzPlan, usdzUrl).ok, "a .usdz there isn't replaced unless asked");
    CHECK(usdcc::usd::writePackage(usdzPlan, usdzUrl, true).ok, "and is when asked");
    CHECK(QDir(QDir::tempPath()).entryList({"usdcc-package-*"}, QDir::Dirs).isEmpty(), "no staging folder left behind");

    // --- That package on the server, opened, and packaged to disk ---
    const std::string onServer = (url + "/shot.usda").toStdString();
    const UsdStageRefPtr remote = UsdStage::Open(onServer, usdcc::usd::stageResolverContext(onServer));
    CHECK(remote && remote->GetPrimAtPath(SdfPath("/World")), "the package opens from the server");
    if (!remote) return;
    const usdcc::usd::PackagePlan down = usdcc::usd::scanPackage(remote);
    CHECK(down.ok() && down.stage == "shot.usda", "scanned from the server: %s", qPrintable(down.error));
    bool external = false;
    for (const usdcc::usd::PackageFile& file : down.files) {
        if (file.remote && file.dest.startsWith("resources/_external/webdav/nas1/deliveries/sh010/")) external = true;
    }
    CHECK(external, "the server's files under _external/webdav/");
    const QString folder = local.filePath(QStringLiteral("from_server"));
    const usdcc::usd::PackageResult written = usdcc::usd::writePackage(down, folder);
    CHECK(written.ok, "written to disk: %s", qPrintable(written.error));
    const QStringList localProblems = usdcc::usd::checkPackage(folder);
    CHECK(localProblems.isEmpty(), "it resolves inside itself on disk: %s", qPrintable(localProblems.join("; ")));
}
