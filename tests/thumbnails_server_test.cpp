// Thumbnails of files on a WebDAV server inside this program (docs/in-progress/ASSET_BROWSER.md
// §4.5): those that come with a file are shown, and the files themselves aren't downloaded unless
// the setting says so. Runs in usdcc_ui_tests, which registers the WebDAV plugin at start.
#include "test_harness.h"
#include "test_settings.h"

#include "assets_test_server.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/disk_cache.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/transport.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/usd/asset_browser_view.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/private_stage.h"
#include "usdcc/usd/thumbnail_service.h"

#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>

using namespace usdcc::usd;
namespace assets = usdcc::assets;
using usdcc::test::FolderServer;
using usdcc::test::ServerRequest;
using usdcc::test::TestServer;
using State = ThumbnailService::State;

namespace {

struct Server {
    QTemporaryDir dir;
    FolderServer folder;
    TestServer server;

    Server() : server([this](const ServerRequest& request) { return serveFolder(folder, request); }) {
        folder.root = usdcc::core::toPath(dir.filePath("files"));
        write("tex/wood.png", Qt::red);
        write("tex/stone.png", Qt::red);
        write("tex/plain.png", Qt::red);
        write("tex/.asset_info/wood.png.png", Qt::green);
        write("tex/.thumbs/256x256/stone.png.png", Qt::blue);
        assets::DiskCache::setSharedRoot(usdcc::core::toPath(dir.filePath("downloads")));
        assets::Endpoint endpoint;
        endpoint.id = "studio";
        endpoint.scheme = "webdav";
        endpoint.url = server.url();
        assets::Config config;
        config.environment = "prod";
        config.endpoints["studio"] = endpoint;
        config.environments["prod"]["webdav"]["studio"] = {"studio"};
        assets::setDefaultConfig(config);
    }
    ~Server() { assets::useDefaultConfigFile(); }

    void write(const QString& name, const QColor& color) const {
        const QString file = dir.filePath("files/" + name);
        QDir().mkpath(QFileInfo(file).absolutePath());
        QImage image(40, 40, QImage::Format_RGB32);
        image.fill(color);
        CHECK(image.save(file), "written: %s", qPrintable(name));
    }
    ThumbnailRequest request(const QString& name) const {
        return {"webdav://studio/tex/" + name, quint64(QFileInfo(dir.filePath("files/tex/" + name)).size()), 1000, nullptr};
    }
    int downloads(const std::string& target) const {
        const std::vector<ServerRequest> all = server.requests();
        return int(std::count_if(all.begin(), all.end(), [&](const ServerRequest& each) { return each.method == "GET" && each.target == target; }));
    }
};

template <class Done>
bool waitUntil(Done done) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 10000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

bool isColor(const QImage& image, const QColor& color) { return !image.isNull() && image.pixelColor(5, 5) == color; }

}  // namespace

USDCC_TEST(thumbnails_on_a_server) {
    assets::loadProtocolPlugins();
    CHECK(assets::transportFor("webdav") != nullptr, "the WebDAV protocol plugin is loaded");
    TestSettings settings;
    defineThumbnailSettings();
    Server server;
    const ThumbnailRequest wood = server.request("wood.png");
    const ThumbnailRequest stone = server.request("stone.png");
    const ThumbnailRequest plain = server.request("plain.png");
    ThumbnailService service(server.dir.filePath("cache"));
    const auto settled = [&]() {
        return service.state(wood) != State::Waiting && service.state(stone) != State::Waiting && service.state(plain) != State::Waiting;
    };
    service.want(&service, {wood, stone, plain}, 64);
    CHECK(waitUntil(settled) && isColor(service.image(wood, 64), Qt::green), "one from .asset_info");
    CHECK(isColor(service.image(stone, 64), Qt::blue), "one from .thumbs");
    CHECK(service.state(plain) == State::None, "none for a file without one");
    CHECK(server.downloads("/tex/wood.png") + server.downloads("/tex/stone.png") + server.downloads("/tex/plain.png") == 0,
          "and none of the files was downloaded");
    CHECK(server.server.count("PROPFIND") <= 6, "nor asked for one by one: %d", server.server.count("PROPFIND"));

    usdcc::core::Settings::instance().setValue(kThumbnailsCreateKey, std::string("always"));
    service.want(&service, {plain}, 64);
    CHECK(waitUntil(settled) && isColor(service.image(plain, 64), Qt::red) && server.downloads("/tex/plain.png") == 1,
          "under always, an image is downloaded for it");
    ThumbnailRequest large = server.request("wood.png");
    large.path = "webdav://studio/tex/large.png";
    large.size = ThumbnailService::kMaxServerFile + 1;
    service.want(&service, {large}, 64);
    CHECK(waitUntil([&]() { return service.state(large) == State::None; }) && server.downloads("/tex/large.png") == 0, "unless it's large");
}

// A model there, with what it references: read for its thumbnail only when that's allowed.
USDCC_TEST(thumbnails_models_on_a_server) {
    assets::loadProtocolPlugins();
    TestSettings settings;
    defineThumbnailSettings();
    Server server;
    const auto write = [&](const QString& name, const QByteArray& text) {
        const QString file = server.dir.filePath("files/tex/" + name);
        QDir().mkpath(QFileInfo(file).absolutePath());
        QFile out(file);
        CHECK(out.open(QIODevice::WriteOnly) && out.write(text) == text.size(), "written: %s", qPrintable(name));
    };
    write("asset.usda", "#usda 1.0\n(\n    defaultPrim = \"A\"\n)\ndef \"A\" (\n    prepend payload = @./geo/cube.usda@\n)\n{\n}\n");
    write("geo/cube.usda", "#usda 1.0\n(\n    defaultPrim = \"Cube\"\n)\ndef Cube \"Cube\"\n{\n    asset wood = @../wood.png@\n}\n");
    const ThumbnailRequest asset = server.request("asset.usda");

    usdcc::core::Settings::instance().setValue(kThumbnailsCreateKey, std::string("local"));
    ThumbnailService service(server.dir.filePath("cache"));
    service.want(&service, {asset}, 64);
    CHECK(waitUntil([&]() { return service.state(asset) == State::None; }) && server.downloads("/tex/asset.usda") == 0, "local downloads none");

    const PrivateStage own = openPrivateStage(asset.path.toStdString());
    CHECK(own.stage && own.layers.size() == 2, "its payload is found on the server: %zu %s", own.layers.size(), own.error.c_str());
    if (!own.stage) return;
    PXR_NS::SdfAssetPath wood;
    own.stage->GetPrimAtPath(PXR_NS::SdfPath("/A")).GetAttribute(PXR_NS::TfToken("wood")).Get(&wood);
    CHECK(!wood.GetResolvedPath().empty(), "and its texture: %s", wood.GetAssetPath().c_str());
    CHECK(!openPrivateStage(asset.path.toStdString(), {}, 100).stage, "what comes from there counts for the limit");
}

// The Open dialog's icons, on a server's folder.
USDCC_TEST(thumbnails_in_the_open_dialog_on_a_server) {
    assets::loadProtocolPlugins();
    TestSettings settings;
    defineThumbnailSettings();
    QTemporaryDir ui;
    usdcc::ui::UiScaleController scale(*static_cast<QApplication*>(QCoreApplication::instance()), ui.filePath("ui.ini"));
    Server server;
    AssetPickerOptions options;
    options.start = "webdav://studio/tex/";
    AssetPickerDialog dialog(options);
    AssetBrowserView* view = dialog.entriesView();
    view->setMode(AssetBrowserView::Mode::Icons);
    dialog.show();
    CHECK(waitUntil([&]() { return !dialog.listing(); }) && view->model()->find("wood.png").isValid(), "listed");
    const auto stateOf = [&](const QString& name) { return view->thumbnails().state(view->thumbnailRequest(view->model()->find(name))); };
    CHECK(waitUntil([&]() { return stateOf("wood.png") == State::Ready && stateOf("stone.png") == State::Ready && stateOf("plain.png") == State::None; }),
          "the thumbnails that come with the files: %d %d %d", int(stateOf("wood.png")), int(stateOf("stone.png")), int(stateOf("plain.png")));
    CHECK(server.downloads("/tex/wood.png") + server.downloads("/tex/stone.png") + server.downloads("/tex/plain.png") == 0,
          "no file is downloaded for being looked at");
    dialog.close();
    view->thumbnails().forgetAll();
}
