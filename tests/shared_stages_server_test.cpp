// Sharing a stage whose root is on a WebDAV server (docs/done/SHARED_STAGE.md §13.14), against a
// server inside this program (assets_test_server.h). Every peer opens the stage from the
// server, so nothing of it is sent; Anna is told of the files on her disk it names by full
// path, and Ben of the one he lacks. The live layers are named beside the root on the
// server, a file brought in while sharing goes to the server, and Keep writes the edits
// there and offers them on the next share. Runs in usdcc_ui_tests, with WebDAV in the build.
#include "test_harness.h"
#include "test_settings.h"

#include "assets_test_server.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/disk_cache.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/transport.h"
#include "usdcc/peers/peers.h"
#include "usdcc/peers/room.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/share/live_layers.h"
#include "usdcc/usd/share/shared_stages.h"
#include "usdcc/usd/share/stage_files.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/stage.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <chrono>
#include <filesystem>

using namespace PXR_NS;
using namespace usdcc::peers;
namespace assets = usdcc::assets;
using usdcc::test::FolderServer;
using usdcc::test::ServerRequest;
using usdcc::test::TestServer;
using usdcc::ui::PeersController;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;
using usdcc::usd::share::SharedStageInfo;
using usdcc::usd::share::SharedStages;
using usdcc::usd::share::StageFile;
using usdcc::usd::share::StageFileList;

namespace {

struct Instance {
    std::unique_ptr<PeersController> peers;
    StageManager stages;
    UndoManager undo;
    std::unique_ptr<SharedStages> shared;
    QStringList asked;               // the text of each question, answered with its first button
    QList<QStringList> askedButtons;  // and its buttons
    int transfers = 0;

    explicit Instance(const QString& name, const QString& folder) {
        Peers::Options options;
        options.profile.name = name;
        options.profile.color = QStringLiteral("#61afef");
        options.roomsFolder = folder;
        options.network = std::make_unique<FakeNetworkDiscovery>(QStringLiteral("shared server stage test"));
        peers = std::make_unique<PeersController>(std::make_unique<Peers>(std::move(options)), nullptr,
                                                  PeersController::Hooks{});
        SharedStages::Hooks hooks;
        hooks.ask = [this](const QString&, const QString& text, const QStringList& buttons) {
            asked << text;
            askedButtons << buttons;
            return 0;
        };
        hooks.notify = [](const QString&, const QString&, const auto&) {};
        hooks.folder = QDir(folder).filePath(QStringLiteral("shared-") + name);
        shared = std::make_unique<SharedStages>(peers.get(), stages, undo, std::move(hooks));
        QObject::connect(shared.get(), &SharedStages::filesProgress, shared.get(),
                         [this](Room*, const QString&, qint64, qint64) { ++transfers; });
    }
    ~Instance() {
        shared.reset();
        for (const StageRefPtr& stage : std::vector<StageRefPtr>(stages.stages())) stages.closeStage(stage);
    }
};

std::filesystem::path pathOf(const QString& file) { return std::filesystem::path(file.toStdWString()); }

// One WebDAV server, nas1, over a folder: a server that is a name by itself
// (docs/in-progress/REMOTE_ASSETS.md §4.1), and writable.
struct Nas {
    QTemporaryDir folder;
    FolderServer files;
    TestServer server;

    Nas() : server([this](const ServerRequest& request) { return serveFolder(files, request); }) {
        files.root = pathOf(folder.filePath(QStringLiteral("nas")));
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

    QString path(const char* rel) const { return QDir(folder.filePath(QStringLiteral("nas"))).filePath(QString::fromLatin1(rel)); }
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

QString authored(const StageRefPtr& stage, const char* attribute) {
    SdfAssetPath value;
    stage->usdStage()->GetPrimAtPath(SdfPath("/World/Tex")).GetAttribute(TfToken(attribute)).Get(&value);
    return QString::fromStdString(value.GetAssetPath());
}

QString resolved(const StageRefPtr& stage, const char* attribute) {
    SdfAssetPath value;
    stage->usdStage()->GetPrimAtPath(SdfPath("/World/Tex")).GetAttribute(TfToken(attribute)).Get(&value);
    return QString::fromStdString(value.GetResolvedPath());
}

}  // namespace

USDCC_TEST(shared_stage_on_a_server) {
    assets::loadProtocolPlugins();
    if (!assets::transportFor("webdav")) {
        CHECK(false, "the WebDAV protocol plugin isn't loaded");
        return;
    }
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    QTemporaryDir localDir;
    Nas nas;
    // On Anna's disk: two files the stage names by their full paths, one Ben won't have,
    // and what is brought in while sharing.
    const QDir local(QFileInfo(localDir.path()).canonicalFilePath());
    const QString lamp = local.filePath(QStringLiteral("ref/lamp.png"));
    const QString gone = local.filePath(QStringLiteral("ref/gone.png"));
    CHECK(write(lamp, QByteArray(900, 'l')) && write(gone, QByteArray(400, 'g')) &&
              write(local.filePath(QStringLiteral("elsewhere/brick.png")), QByteArray(1200, 'b')) &&
              write(local.filePath(QStringLiteral("bens/table.usda")),
                    "#usda 1.0\ndef Xform \"Table\"\n{\n    def Cube \"Top\"\n    {\n    }\n"
                    "    def Shader \"S\"\n    {\n        asset inputs:file = @./table_tex.png@\n    }\n}\n") &&
              write(local.filePath(QStringLiteral("bens/table_tex.png")), QByteArray(700, 't')) &&
              write(nas.path("shots/still.usda"),
                    "#usda 1.0\ndef Xform \"World\"\n{\n"
                    "    def \"Chair\" (\n        references = @../assets/chair.usda@</Chair>\n    )\n    {\n    }\n"
                    "    def Shader \"Tex\"\n    {\n        asset inputs:file = @./tex/wood.png@\n"
                    "        asset inputs:lamp = @" +
                        lamp.toUtf8() + "@\n"
                                        "        asset inputs:gone = @" +
                        gone.toUtf8() + "@\n    }\n}\n") &&
              write(nas.path("assets/chair.usda"), "#usda 1.0\ndef Xform \"Chair\"\n{\n    def Cube \"Seat\"\n    {\n    }\n}\n") &&
              write(nas.path("shots/tex/wood.png"), QByteArray(3000, 'w')),
          "can't write the stage's files");

    Instance anna(QStringLiteral("Anna"), folder.path());
    Instance ben(QStringLiteral("Ben"), folder.path());
    QString error;
    PeersController::HostRequest request;
    request.name = QStringLiteral("Shot");
    request.admission = Admission::Invited;
    request.onNetwork = false;
    Room* annaRoom = anna.peers->host(request, &error);
    CHECK(annaRoom, "couldn't host: %s", qPrintable(error));
    if (!annaRoom) return;
    Room* benRoom = ben.peers->joinLinkOrAddress(annaRoom->link(), {}, &error);
    CHECK(benRoom && QTest::qWaitFor([&] { return benRoom->state() == Room::State::Open; }), "Ben didn't get in");
    if (!benRoom) return;

    const std::string url = "webdav://nas1/shots/still.usda";
    const StageRefPtr annaStage = anna.stages.openStage(url);
    CHECK(annaStage && annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/Chair/Seat")), "the stage didn't open from the server");
    if (!annaStage) return;
    CHECK(anna.shared->share(annaRoom, annaStage, &error), "couldn't share: %s", qPrintable(error));
    // Anna hears of the files on her disk, which the others need at the same paths.
    CHECK(anna.asked.size() == 1 && anna.asked.value(0).contains(lamp) && anna.asked.value(0).contains(gone),
          "Anna was asked %d times: %s", int(anna.asked.size()), qPrintable(anna.asked.value(0)));
    // The live layer is named beside the root on the server, and Save passes it by.
    const SdfLayerHandle annaLive = usdcc::usd::share::liveLayerOf(annaStage->usdStage());
    CHECK(annaLive && !annaLive->IsAnonymous() &&
              QString::fromStdString(annaLive->GetIdentifier()).startsWith(QStringLiteral("webdav://nas1/shots/still.shared-")) &&
              usdcc::usd::layer_actions::unsavedLayers(annaStage).empty(),
          "Anna's live layer is %s", annaLive ? annaLive->GetIdentifier().c_str() : "none");

    CHECK(QTest::qWaitFor([&] { return ben.shared->shared(benRoom).size() == 1; }), "Ben doesn't see the share");
    if (ben.shared->shared(benRoom).isEmpty()) return;
    const SharedStageInfo info = ben.shared->shared(benRoom).first();
    // The list: URLs, and the files on Anna's disk apart, with their sizes; nothing to send.
    CHECK(QTest::qWaitFor([&] { return anna.shared->files(annaRoom, info.id).has_value(); }), "Anna's list isn't ready");
    const StageFileList listed = anna.shared->files(annaRoom, info.id).value_or(StageFileList());
    bool chairListed = false;
    for (const StageFile& file : listed.files) {
        if (file.kind == StageFile::Kind::Url && file.path.endsWith(QStringLiteral("assets/chair.usda"))) chairListed = true;
    }
    CHECK(listed.root.isEmpty() && listed.fileCount() == 0 && chairListed && listed.localFiles.size() == 2 &&
              listed.localFiles.value(0).size > 0,
          "the list has root '%s', %d files, %d on Anna's disk", qPrintable(listed.root), listed.fileCount(),
          int(listed.localFiles.size()));

    // Ben lacks one of the files on Anna's disk: he is told, and can't ask Anna for it.
    CHECK(QFile::remove(gone), "can't take the file away");
    CHECK(ben.shared->open(benRoom, info.id, &error), "Ben couldn't open it: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return ben.shared->isOpen(benRoom, info.id); }), "Ben's stage didn't open (%s)",
          qPrintable(ben.shared->status(benRoom, info.id)));
    CHECK(ben.asked.size() == 1 && ben.asked.value(0).contains(gone) && !ben.asked.value(0).contains(lamp) &&
              ben.askedButtons.value(0).value(0) == QStringLiteral("Open Anyway"),
          "Ben was asked %d times (%s): %s", int(ben.asked.size()), qPrintable(ben.askedButtons.value(0).join(QStringLiteral(", "))),
          qPrintable(ben.asked.value(0)));
    const StageRefPtr benStage = ben.shared->stageOf(benRoom, info.id);
    if (!benStage) return;
    CHECK(usdcc::usd::displayAssetPath(benStage->usdStage()->GetRootLayer()->GetIdentifier()) == url && ben.transfers == 0,
          "Ben's stage is %s, with %d transfers", benStage->usdStage()->GetRootLayer()->GetIdentifier().c_str(), ben.transfers);
    const SdfLayerHandle benLive = usdcc::usd::share::liveLayerOf(benStage->usdStage());
    CHECK(benLive && benLive != annaLive &&
              QString::fromStdString(benLive->GetIdentifier()).startsWith(QStringLiteral("webdav://nas1/shots/still.shared-")),
          "Ben's live layer is %s", benLive ? benLive->GetIdentifier().c_str() : "none");

    annaStage->usdStage()->DefinePrim(SdfPath("/World/FromAnna"), TfToken("Cone"));
    CHECK(QTest::qWaitFor([&] { return bool(benStage->usdStage()->GetPrimAtPath(SdfPath("/World/FromAnna"))); }),
          "Ben doesn't have Anna's edit");

    // A file from Anna's disk goes to the share's folder on the server, named relative to
    // the live layer, and Ben finds it there.
    annaStage->usdStage()
        ->GetPrimAtPath(SdfPath("/World/Tex"))
        .CreateAttribute(TfToken("inputs:brick"), SdfValueTypeNames->Asset)
        .Set(SdfAssetPath(local.filePath(QStringLiteral("elsewhere/brick.png")).toStdString()));
    CHECK(QTest::qWaitFor([&] { return authored(annaStage, "inputs:brick") == QStringLiteral("./still.shared/brick.png"); }),
          "Anna's path is %s", qPrintable(authored(annaStage, "inputs:brick")));
    CHECK(read(nas.path("shots/still.shared/brick.png")).size() == 1200, "the file isn't on the server");
    CHECK(QTest::qWaitFor([&] {
              return authored(benStage, "inputs:brick") == QStringLiteral("./still.shared/brick.png") &&
                     !resolved(benStage, "inputs:brick").isEmpty();
          }),
          "Ben's brick is %s, resolved '%s'", qPrintable(authored(benStage, "inputs:brick")),
          qPrintable(resolved(benStage, "inputs:brick")));
    // The file the stage names on Anna's disk stays as it is.
    annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/Tex")).GetAttribute(TfToken("inputs:lamp")).Set(SdfAssetPath(lamp.toStdString()));
    QTest::qWait(100);
    CHECK(authored(annaStage, "inputs:lamp") == lamp, "the stage's own file was moved: %s", qPrintable(authored(annaStage, "inputs:lamp")));

    // Ben brings a layer that uses a texture: both go to the server, in a folder of their own.
    benStage->usdStage()
        ->DefinePrim(SdfPath("/World/Table"))
        .GetReferences()
        .AddReference(local.filePath(QStringLiteral("bens/table.usda")).toStdString(), SdfPath("/Table"));
    CHECK(QTest::qWaitFor([&] { return bool(annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/Table/Top"))); }, 10000),
          "Anna doesn't have what Ben referenced");
    CHECK(read(nas.path("shots/still.shared/table/table_tex.png")).size() == 700 &&
              read(nas.path("shots/still.shared/table/table.usda")).contains("Table"),
          "Ben's layer and its texture aren't on the server");

    // Keep: the edits beside the stage, on the server, and Ben's session ends.
    CHECK(anna.shared->stop(annaRoom, info.id, SharedStages::Ending::Keep, &error), "couldn't keep: %s", qPrintable(error));
    CHECK(read(nas.path("shots/still.live.usda")).contains("FromAnna"), "the kept edits aren't on the server");
    CHECK(!annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/FromAnna")), "the edits stayed on Anna's stage");
    CHECK(QTest::qWaitFor([&] { return !ben.shared->isOpen(benRoom, info.id); }), "Ben's session didn't end");

    // Shared again: the kept edits are offered, and taken.
    anna.asked.clear();
    CHECK(anna.shared->share(annaRoom, annaStage, &error), "couldn't share again: %s", qPrintable(error));
    CHECK(anna.asked.size() == 2 && anna.asked.value(1).contains(QStringLiteral("still.live.usda")),
          "Anna wasn't offered the kept edits: %s", qPrintable(anna.asked.join(QStringLiteral(" | "))));
    CHECK(annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/FromAnna")) &&
              annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/Table/Top")),
          "the kept edits aren't on the stage");

    // Merged and saved: the root on the server finds what was brought in.
    const QString id = anna.shared->shared(annaRoom).value(0).id;
    CHECK(anna.shared->stop(annaRoom, id, SharedStages::Ending::MergeIntoRoot, &error), "couldn't merge: %s", qPrintable(error));
    const SdfLayerHandle root = annaStage->usdStage()->GetRootLayer();
    CHECK(usdcc::usd::layer_actions::saveLayer(annaStage, root, &error), "couldn't save: %s", qPrintable(error));
    CHECK(read(nas.path("shots/still.usda")).contains("./still.shared/brick.png") && !resolved(annaStage, "inputs:brick").isEmpty(),
          "the saved root doesn't name the brick on the server");
    benRoom->close();
    annaRoom->close();
}
