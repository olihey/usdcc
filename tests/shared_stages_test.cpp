// Shared stages in the app (docs/SHARED_STAGE.md): several instances' controllers in one
// process, in a real room on 127.0.0.1. Anna shares a stage, Ben opens it where he has
// it, edits go both ways, a prim from the file below can't be renamed, Ben may only
// watch, and Anna stops sharing with a merge. Carl has none of its files and takes them
// from Anna (§13): as they are, into a copy he keeps, and packed where they can't be;
// and files referenced while sharing reach everyone. Runs in usdcc_ui_tests.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/settings.h"

#include "usdcc/peers/channel.h"
#include "usdcc/peers/peers.h"
#include "usdcc/peers/room.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/share/live_layers.h"
#include "usdcc/usd/share/presence.h"
#include "usdcc/usd/share/shared_stages.h"
#include "usdcc/usd/share/stage_files.h"
#include "usdcc/usd/share/stage_sync.h"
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
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

using namespace PXR_NS;
using namespace usdcc::peers;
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
    QStringList notices;
    QString answer = QStringLiteral("Send");  // the button of a notice this instance presses
    QList<qint64> transfers;                  // the size of each transfer that came

    explicit Instance(const QString& name, const QString& folder) {
        Peers::Options options;
        options.profile.name = name;
        options.profile.color = QStringLiteral("#61afef");
        options.roomsFolder = folder;
        options.network = std::make_unique<FakeNetworkDiscovery>(QStringLiteral("shared stage test"));
        peers = std::make_unique<PeersController>(std::make_unique<Peers>(std::move(options)), nullptr,
                                                  PeersController::Hooks{});
        SharedStages::Hooks hooks;
        hooks.ask = [](const QString&, const QString&, const QStringList&) { return 0; };
        hooks.notify = [this](const QString& title, const QString&, const auto& actions) {
            notices << title;
            for (const auto& [label, run] : actions) {
                if (label == answer) return run();
            }
        };
        hooks.folder = QDir(folder).filePath(QStringLiteral("shared-") + name);
        shared = std::make_unique<SharedStages>(peers.get(), stages, undo, std::move(hooks));
        QObject::connect(shared.get(), &SharedStages::filesProgress, shared.get(),
                         [this](Room*, const QString&, qint64 done, qint64 total) {
                             if (done == total) transfers << total;
                         });
    }
    ~Instance() {
        shared.reset();
        for (const StageRefPtr& stage : std::vector<StageRefPtr>(stages.stages())) stages.closeStage(stage);
    }
};

bool write(const QString& path, const QByteArray& content) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// A path as OpenUSD gives it, with `/` as the paths here have: on Windows it comes with `\`.
QString usdPath(const std::string& path) { return QDir::fromNativeSeparators(QString::fromStdString(path)); }

// What an asset-valued attribute resolves to; empty when it finds no file.
QString resolved(const StageRefPtr& stage, const char* prim, const char* attribute) {
    SdfAssetPath value;
    stage->usdStage()->GetPrimAtPath(SdfPath(prim)).GetAttribute(TfToken(attribute)).Get(&value);
    return usdPath(value.GetResolvedPath());
}

}  // namespace

USDCC_TEST(shared_stage_two_instances) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    QTemporaryDir filesDir;
    // What makes a stage awkward to send: a file beside the root, one reached by ../, a
    // texture, and a texture that isn't there.
    const QDir files(QFileInfo(filesDir.path()).canonicalFilePath());
    const QString path = files.filePath(QStringLiteral("proj/shots/shot.usda"));
    CHECK(write(path, "#usda 1.0\n(\n    subLayers = [@./sub.usda@]\n)\n"
                      "def Xform \"World\"\n{\n    def Cube \"FromFile\"\n    {\n    }\n"
                      "    def \"Chair\" (\n        references = @../assets/chair.usda@</Chair>\n    )\n    {\n    }\n"
                      "    def Shader \"Tex\"\n    {\n        asset inputs:file = @./tex/wood.png@\n"
                      "        asset inputs:gone = @./tex/gone.png@\n    }\n}\n") &&
              write(files.filePath(QStringLiteral("proj/shots/sub.usda")), "#usda 1.0\ndef Scope \"Sub\"\n{\n}\n") &&
              write(files.filePath(QStringLiteral("proj/assets/chair.usda")),
                    "#usda 1.0\ndef Xform \"Chair\"\n{\n    def Cube \"Seat\"\n    {\n    }\n}\n") &&
              write(files.filePath(QStringLiteral("proj/shots/tex/wood.png")), QByteArray(3000, 'w')) &&
              write(files.filePath(QStringLiteral("elsewhere/brick.png")), QByteArray(1200, 'b')) &&
              write(files.filePath(QStringLiteral("carls/table.usda")),
                    "#usda 1.0\ndef Xform \"Table\"\n{\n    def Cube \"Top\"\n    {\n    }\n"
                    "    def Shader \"S\"\n    {\n        asset inputs:file = @./table_tex.png@\n    }\n}\n") &&
              write(files.filePath(QStringLiteral("carls/table_tex.png")), QByteArray(700, 't')),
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
    CHECK(benRoom, "couldn't join: %s", qPrintable(error));
    if (!benRoom) return;
    CHECK(QTest::qWaitFor([&] { return benRoom->state() == Room::State::Open; }), "Ben didn't get in");

    // Anna shares her stage.
    const StageRefPtr annaStage = anna.stages.openStage(path.toStdString());
    CHECK(anna.shared->share(annaRoom, annaStage, &error), "couldn't share: %s", qPrintable(error));
    CHECK(annaStage->editTargetLayer() == usdcc::usd::share::liveLayerOf(annaStage->usdStage()),
          "the live layer is Anna's edit target");
    // And stays it: another edit target is put back. Comparing the two once recursed until
    // the stack overflowed (OpenUSD's TfRefPtr == TfWeakPtr under C++20).
    annaStage->setEditTargetLayer(annaStage->usdStage()->GetRootLayer());
    CHECK(annaStage->editTargetLayer() == usdcc::usd::share::liveLayerOf(annaStage->usdStage()),
          "the live layer isn't Anna's edit target again");
    CHECK(QTest::qWaitFor([&] { return ben.shared->shared(benRoom).size() == 1; }), "Ben doesn't see the share");
    if (ben.shared->shared(benRoom).isEmpty()) return;
    const SharedStageInfo info = ben.shared->shared(benRoom).first();
    CHECK(info.name == QStringLiteral("shot.usda"), "the share says %s", qPrintable(info.name));
    // The list (§13.3): every file with its path from the base, and what isn't there.
    CHECK(QTest::qWaitFor([&] { return anna.shared->files(annaRoom, info.id).has_value(); }), "Anna's files weren't hashed");
    const StageFileList listed = anna.shared->files(annaRoom, info.id).value_or(StageFileList());
    CHECK(listed.base == files.filePath(QStringLiteral("proj")) && listed.root == QStringLiteral("shots/shot.usda") &&
              listed.fileCount() == 4 && listed.whyPacked.isEmpty(),
          "the list has %d files under %s, root %s (%s)", listed.fileCount(), qPrintable(listed.base),
          qPrintable(listed.root), qPrintable(listed.whyPacked));
    CHECK(listed.find(QStringLiteral("assets/chair.usda")) && listed.find(QStringLiteral("shots/tex/wood.png")) &&
              !listed.find(QStringLiteral("shots/tex/wood.png"))->sha256.isEmpty(),
          "the list lacks the reference or the texture");
    CHECK(listed.missing().size() == 1 && listed.outsideRootFolder().size() == 1, "%d missing, %d outside the root's folder",
          int(listed.missing().size()), int(listed.outsideRootFolder().size()));

    // Anna edits before Ben opens it; Ben gets it in the snapshot.
    annaStage->usdStage()->DefinePrim(SdfPath("/World/Early"), TfToken("Sphere"));
    QTest::qWait(50);
    // Ben has the stage where Anna has it: nothing is asked, and nothing sent.
    CHECK(ben.shared->open(benRoom, info.id, &error), "Ben couldn't open it: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return ben.shared->isOpen(benRoom, info.id); }), "Ben's stage didn't open (%s)",
          qPrintable(ben.shared->status(benRoom, info.id)));
    const StageRefPtr benStage = ben.shared->stageOf(benRoom, info.id);
    if (!benStage) return;
    CHECK(usdPath(benStage->usdStage()->GetRootLayer()->GetRealPath()) == path && ben.transfers.isEmpty() &&
              anna.notices.isEmpty(),
          "Ben didn't open his own file");
    CHECK(QTest::qWaitFor([&] { return bool(benStage->usdStage()->GetPrimAtPath(SdfPath("/World/Early"))); }),
          "Ben doesn't have Anna's early edit");

    // Edits both ways.
    annaStage->usdStage()->DefinePrim(SdfPath("/World/FromAnna"), TfToken("Cone"));
    benStage->usdStage()->GetPrimAtPath(SdfPath("/World/FromFile")).CreateAttribute(TfToken("size"),
                                                                                   SdfValueTypeNames->Double).Set(3.0);
    CHECK(QTest::qWaitFor([&] {
              return benStage->usdStage()->GetPrimAtPath(SdfPath("/World/FromAnna")) &&
                     annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/FromFile")).GetAttribute(TfToken("size")).HasAuthoredValue();
          }),
          "the edits didn't cross");
    std::string annaLive, benLive;
    CHECK(QTest::qWaitFor([&] {
              usdcc::usd::share::liveLayerOf(annaStage->usdStage())->ExportToString(&annaLive);
              usdcc::usd::share::liveLayerOf(benStage->usdStage())->ExportToString(&benLive);
              return annaLive == benLive;
          }),
          "the live layers differ:\n%s\nvs\n%s", annaLive.c_str(), benLive.c_str());
    CHECK(QFile(path).size() > 0 && !SdfLayer::Find(path.toStdString())->IsDirty(), "the file below changed");

    // Presence (§8): Ben sees what Anna selects and where she looks, and can follow her.
    {
        using usdcc::usd::share::PeerView;
        using usdcc::usd::share::PresenceHub;
        PresenceHub& hub = PresenceHub::instance();
        anna.stages.setSelectedPaths(annaStage, {SdfPath("/World/FromFile")});
        PeerView view;
        view.cameraToWorld.SetTranslate(GfVec3d(1, 2, 30));
        view.distance = 30;
        hub.reportView(get_pointer(annaStage->usdStage()), view);
        annaStage->setTime(12);
        const UsdStage* benUsd = get_pointer(benStage->usdStage());
        CHECK(QTest::qWaitFor([&] { return !hub.colorsSelecting(benUsd, SdfPath("/World/FromFile")).empty(); }),
              "Ben doesn't see Anna's selection");
        CHECK(QTest::qWaitFor([&] { return !hub.peers(benUsd).empty() && hub.peers(benUsd).front().view == view; }),
              "Ben doesn't see where Anna looks");
        hub.follow(benUsd, annaRoom->me().id);
        CHECK(hub.followedView(benUsd) == view, "Ben doesn't follow Anna's view");
        CHECK(QTest::qWaitFor([&] { return benStage->time() == 12; }), "Ben's frame isn't Anna's (%g)",
              benStage->time());
        CHECK(!usdcc::usd::share::buildPresenceOverlay(benStage->usdStage(), hub.peers(benUsd), UsdTimeCode(12))
                   .lines.empty(),
              "the viewport would draw nothing for Anna");
        hub.stopFollowing(benUsd);
    }

    // §13.5: Carl takes the stage's files from Anna, as they are, into a copy of his own.
    Instance carl(QStringLiteral("Carl"), folder.path());
    Room* carlRoom = carl.peers->joinLinkOrAddress(annaRoom->link(), {}, &error);
    CHECK(carlRoom && QTest::qWaitFor([&] { return carlRoom->state() == Room::State::Open; }), "Carl didn't get in");
    if (!carlRoom) return;
    CHECK(QTest::qWaitFor([&] { return carl.shared->shared(carlRoom).size() == 1; }), "Carl doesn't see the share");
    CHECK(carl.shared->requestFiles(carlRoom, info.id, &error), "Carl couldn't ask: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return carl.shared->isOpen(carlRoom, info.id); }, 20000),
          "Carl's stage didn't open from the files (%s)", qPrintable(carl.shared->status(carlRoom, info.id)));
    const StageRefPtr carlStage = carl.shared->stageOf(carlRoom, info.id);
    if (!carlStage) return;
    const QString carlRoot = usdPath(carlStage->usdStage()->GetRootLayer()->GetRealPath());
    const QString carlFolder = QDir(folder.path()).filePath(QStringLiteral("shared-Carl"));
    CHECK(carlRoot != path && carlRoot.startsWith(carlFolder) && carlRoot.endsWith(QStringLiteral("/files/shots/shot.usda")),
          "Carl's root is %s", qPrintable(carlRoot));
    CHECK(anna.notices.size() == 1, "Anna was asked %d times about her files", int(anna.notices.size()));
    CHECK(carl.transfers.size() == 1 && carl.transfers.first() == listed.fileBytes(), "Carl got %d transfers, %lld bytes of %lld",
          int(carl.transfers.size()), carl.transfers.isEmpty() ? 0LL : static_cast<long long>(carl.transfers.first()),
          static_cast<long long>(listed.fileBytes()));
    CHECK(carlStage->usdStage()->GetPrimAtPath(SdfPath("/Sub")), "the sublayer didn't come with it");
    CHECK(carlStage->usdStage()->GetPrimAtPath(SdfPath("/World/Chair/Seat")), "the layer reached by ../ didn't come with it");
    CHECK(resolved(carlStage, "/World/Tex", "inputs:file").startsWith(carlFolder), "Carl's texture is %s",
          qPrintable(resolved(carlStage, "/World/Tex", "inputs:file")));
    CHECK(QTest::qWaitFor([&] { return bool(carlStage->usdStage()->GetPrimAtPath(SdfPath("/World/FromAnna"))); }),
          "Carl doesn't have the shared edits");
    // The layers arrived as they are: a relative path in them wasn't rewritten.
    {
        QFile rootFile(carlRoot), annaFile(path);
        CHECK(rootFile.open(QIODevice::ReadOnly) && annaFile.open(QIODevice::ReadOnly) && rootFile.readAll() == annaFile.readAll(),
              "Carl's root layer isn't Anna's file");
    }
    // A path that isn't in the list is refused, and nothing comes.
    {
        QString refused;
        Channel* answers = carlRoom->channel(QStringLiteral("stage/") + info.id, Delivery::Ordered);
        const QMetaObject::Connection heard = QObject::connect(answers, &Channel::received, answers, [&](const Message& m) {
            if (m.type == QLatin1String("files-failed")) refused = m.body.value(QLatin1String("error")).toString();
        });
        carlRoom->channel(QStringLiteral("stage/") + info.id + QStringLiteral("/ask"), Delivery::Direct)
            ->send(QStringLiteral("need"), {{QStringLiteral("paths"), QJsonArray{QStringLiteral("../elsewhere/brick.png")}}});
        CHECK(QTest::qWaitFor([&] { return !refused.isEmpty(); }), "a file outside the list wasn't refused");
        QObject::disconnect(heard);
        CHECK(carl.transfers.size() == 1, "something was sent for it");
    }

    // §13.7: a file from elsewhere, referenced while sharing. Anna's goes into the share's
    // folder beside her stage, its path is written from the root's folder, and Carl gets it.
    const SdfLayerHandle annaLiveLayer = usdcc::usd::share::liveLayerOf(annaStage->usdStage());
    CHECK(!annaLiveLayer->IsAnonymous() && usdcc::usd::share::isSharedEditsLayer(annaLiveLayer) &&
              usdcc::usd::layer_actions::unsavedLayers(annaStage).empty(),
          "the live layer has no name, or Save would write it");
    annaStage->usdStage()
        ->GetPrimAtPath(SdfPath("/World/Tex"))
        .CreateAttribute(TfToken("inputs:brick"), SdfValueTypeNames->Asset)
        .Set(SdfAssetPath(files.filePath(QStringLiteral("elsewhere/brick.png")).toStdString()));
    const auto authored = [](const StageRefPtr& stage, const char* attribute) {
        SdfAssetPath value;
        stage->usdStage()->GetPrimAtPath(SdfPath("/World/Tex")).GetAttribute(TfToken(attribute)).Get(&value);
        return QString::fromStdString(value.GetAssetPath());
    };
    CHECK(QTest::qWaitFor([&] { return authored(annaStage, "inputs:brick") == QStringLiteral("./shot.shared/brick.png"); }),
          "Anna's path is %s", qPrintable(authored(annaStage, "inputs:brick")));
    CHECK(QFileInfo(files.filePath(QStringLiteral("proj/shots/shot.shared/brick.png"))).size() == 1200,
          "the file isn't in the share's folder");
    CHECK(QTest::qWaitFor([&] {
              return authored(carlStage, "inputs:brick") == QStringLiteral("./shot.shared/brick.png") &&
                     resolved(carlStage, "/World/Tex", "inputs:brick").startsWith(carlFolder);
          }),
          "Carl's brick is %s, resolved %s", qPrintable(authored(carlStage, "inputs:brick")),
          qPrintable(resolved(carlStage, "/World/Tex", "inputs:brick")));
    CHECK(!resolved(benStage, "/World/Tex", "inputs:brick").isEmpty(), "Ben doesn't find the brick");
    CHECK(anna.notices.size() == 1, "Anna was asked again about files for someone who had some");

    // Carl brings a layer that uses a texture: both go to Anna, and from her to everyone.
    carlStage->usdStage()
        ->DefinePrim(SdfPath("/World/Table"))
        .GetReferences()
        .AddReference(files.filePath(QStringLiteral("carls/table.usda")).toStdString(), SdfPath("/Table"));
    CHECK(QTest::qWaitFor([&] { return bool(annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/Table/Top"))); }, 10000),
          "Anna doesn't have what Carl referenced");
    CHECK(QFileInfo(files.filePath(QStringLiteral("proj/shots/shot.shared/table/table_tex.png"))).size() == 700,
          "the texture of Carl's layer isn't in Anna's share's folder");
    CHECK(carlStage->usdStage()->GetPrimAtPath(SdfPath("/World/Table/Top")), "Carl doesn't have his own table");
    CHECK(QTest::qWaitFor([&] { return bool(benStage->usdStage()->GetPrimAtPath(SdfPath("/World/Table/Top"))); }),
          "Ben doesn't have the table");
    CHECK(carl.undo.stack(carlStage)->count() <= 2, "bringing a file in left %d steps on Carl's undo stack",
          carl.undo.stack(carlStage)->count());
    CHECK(QTest::qWaitFor([&] {
              const auto annaFiles = anna.shared->files(annaRoom, info.id);
              return annaFiles && annaFiles->find(QStringLiteral("shots/shot.shared/table/table.usda")) &&
                     annaFiles->find(QStringLiteral("shots/shot.shared/brick.png"));
          }),
          "the list doesn't have the files that were brought in");

    // A prim from the file can't be renamed while shared; one made in the live layer can.
    CHECK(!usdcc::usd::prim_actions::rename(ben.undo, benStage, SdfPath("/World/FromFile"), "Renamed", ben.stages.stages()),
          "a prim from the file was renamed");
    CHECK(usdcc::usd::prim_actions::rename(ben.undo, benStage, SdfPath("/World/FromAnna"), "Cone2", ben.stages.stages()),
          "a prim made in the live layer wasn't renamed");
    CHECK(QTest::qWaitFor([&] { return bool(annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/Cone2"))); }),
          "Anna doesn't see the rename");

    // Ben may only watch: his edit is taken back.
    anna.shared->setMayEdit(annaRoom, info.id, benRoom->me().id, false);
    CHECK(QTest::qWaitFor([&] { return !ben.shared->mayEdit(benRoom, info.id, benRoom->me().id); }),
          "Ben doesn't hear he may only watch");
    benStage->usdStage()->DefinePrim(SdfPath("/World/Sneaky"));
    CHECK(QTest::qWaitFor([&] { return !benStage->usdStage()->GetPrimAtPath(SdfPath("/World/Sneaky")); }),
          "Ben's edit stayed");
    CHECK(!annaStage->usdStage()->GetPrimAtPath(SdfPath("/World/Sneaky")), "Anna got the watcher's edit");

    // Anna stops sharing and merges: the edits are in her root layer, unsaved; Ben keeps a copy.
    CHECK(anna.shared->stop(annaRoom, info.id, SharedStages::Ending::MergeIntoRoot, &error), "couldn't stop: %s",
          qPrintable(error));
    const SdfLayerHandle root = annaStage->usdStage()->GetRootLayer();
    CHECK(root->GetPrimAtPath(SdfPath("/World/Cone2")) && root->IsDirty(), "the merge isn't in the root layer");
    CHECK(annaStage->editTargetLayer() == root, "Anna's edit target is back");
    CHECK(!usdcc::usd::share::liveLayerOf(annaStage->usdStage()), "Anna's stage is still shared");
    CHECK(QTest::qWaitFor([&] { return !ben.shared->isOpen(benRoom, info.id); }), "Ben's session didn't end");
    CHECK(benStage->usdStage()->GetPrimAtPath(SdfPath("/World/Cone2")), "Ben lost his copy");
    CHECK(!ben.notices.isEmpty(), "Ben wasn't told");
    // The merged stage alone, as a machine that was never in the room opens it: what was
    // brought in is found from the root's folder.
    {
        const QString merged = files.filePath(QStringLiteral("proj/shots/merged.usda"));
        CHECK(root->Export(merged.toStdString()), "couldn't write the merged stage");
        const UsdStageRefPtr alone = UsdStage::Open(merged.toStdString());
        SdfAssetPath brick;
        if (alone) alone->GetPrimAtPath(SdfPath("/World/Tex")).GetAttribute(TfToken("inputs:brick")).Get(&brick);
        CHECK(alone && alone->GetPrimAtPath(SdfPath("/World/Table/Top")) && !brick.GetResolvedPath().empty(),
              "the merged stage doesn't find what was brought in (%s)", brick.GetAssetPath().c_str());
    }
    anna.undo.stack(annaStage)->undo();
    CHECK(!root->GetPrimAtPath(SdfPath("/World/Cone2")), "the merge can't be undone");

    // Shared again after a file changed: Carl's copy has the rest, and only what changed comes.
    CHECK(QTest::qWaitFor([&] { return !carl.shared->isOpen(carlRoom, info.id); }), "Carl's session didn't end");
    CHECK(write(files.filePath(QStringLiteral("proj/shots/tex/wood.png")), QByteArray(4500, 'W')), "can't change the texture");
    CHECK(anna.shared->share(annaRoom, annaStage, &error), "couldn't share again: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return carl.shared->shared(carlRoom).size() == 1; }), "Carl doesn't see the second share");
    if (carl.shared->shared(carlRoom).isEmpty()) return;
    const QString second = carl.shared->shared(carlRoom).first().id;
    const int before = int(carl.transfers.size());
    CHECK(carl.shared->requestFiles(carlRoom, second, &error), "Carl couldn't ask again: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return carl.shared->isOpen(carlRoom, second); }, 20000), "Carl's stage didn't open again (%s)",
          qPrintable(carl.shared->status(carlRoom, second)));
    // (And the root layer, which sharing again saved after the merge was undone.)
    CHECK(carl.transfers.size() == before + 1 && carl.transfers.last() == 4500 + QFileInfo(path).size(),
          "the second time %d transfers came, the last of %lld bytes", int(carl.transfers.size()) - before,
          carl.transfers.isEmpty() ? 0LL : static_cast<long long>(carl.transfers.last()));
    CHECK(QFileInfo(resolved(carl.shared->stageOf(carlRoom, second), "/World/Tex", "inputs:file")).size() == 4500,
          "Carl's texture isn't the new one");

    // Settings > Peers > Clear Copies: the copy Carl's stage is open from stays; one that
    // isn't in use goes, and what it took is what is freed.
    {
        using namespace usdcc::usd::share;
        const QStringList inUse = carl.shared->copiesInUse();
        CHECK(inUse.size() == 1 && carlRoot.startsWith(inUse.first() + QStringLiteral("/files/")),
              "Carl's copies in use are %s", qPrintable(inUse.join(QStringLiteral(", "))));
        const QString stale = carl.shared->folder() + QStringLiteral("/from/0123456789abcdef");
        CHECK(write(stale + QStringLiteral("/files/old.usda"), QByteArray(5000, 'o')), "can't write a stale copy");
        const CopiesSize copiesBefore = sizeOfCopies(carl.shared->folder());
        CHECK(copiesBefore.copies == 2 && copiesBefore.bytes >= 5000, "%d copies, %lld bytes", copiesBefore.copies, static_cast<long long>(copiesBefore.bytes));
        const ClearedCopies cleared = clearCopies(carl.shared->folder(), inUse);
        CHECK(cleared.copies == 1 && cleared.kept == 1 && cleared.bytes == 5000 && !QFileInfo::exists(stale) &&
                  QFileInfo::exists(carlRoot),
              "cleared %d copies (%lld bytes), kept %d", cleared.copies, static_cast<long long>(cleared.bytes), cleared.kept);
    }

    // §13.8: Anna declines, and Dora is told; nothing is sent.
    {
        Instance dora(QStringLiteral("Dora"), folder.path());
        Room* doraRoom = dora.peers->joinLinkOrAddress(annaRoom->link(), {}, &error);
        CHECK(doraRoom && QTest::qWaitFor([&] { return doraRoom->state() == Room::State::Open; }), "Dora didn't get in");
        if (doraRoom) {
            CHECK(QTest::qWaitFor([&] { return dora.shared->shared(doraRoom).size() == 1; }), "Dora doesn't see the share");
            anna.answer = QStringLiteral("Decline");
            CHECK(dora.shared->requestFiles(doraRoom, second, &error), "Dora couldn't ask: %s", qPrintable(error));
            CHECK(QTest::qWaitFor([&] { return !dora.notices.isEmpty(); }), "Dora wasn't told that Anna declined");
            CHECK(!dora.shared->isOpen(doraRoom, second) && !dora.shared->isFetching(doraRoom, second) && dora.transfers.isEmpty(),
                  "Dora got the stage all the same");
            doraRoom->close();
            QTest::qWait(100);
        }
    }
    carlRoom->close();
    benRoom->close();
    annaRoom->close();
}

// §13.6: a layer names a file by its full path, which no folder on another machine answers
// to. The stage comes packed, and is laid out anew.
USDCC_TEST(shared_stage_packed) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    QTemporaryDir filesDir;
    const QDir files(QFileInfo(filesDir.path()).canonicalFilePath());
    const QString path = files.filePath(QStringLiteral("proj/shot.usda"));
    const QString other = files.filePath(QStringLiteral("library/lamp.usda"));
    CHECK(write(other, "#usda 1.0\ndef Xform \"Lamp\"\n{\n    def Sphere \"Bulb\"\n    {\n    }\n}\n") &&
              write(path, QByteArray("#usda 1.0\ndef Xform \"World\"\n{\n    def \"Lamp\" (\n        references = @") +
                              other.toUtf8() + "@</Lamp>\n    )\n    {\n    }\n"
                              "    def Shader \"Tex\"\n    {\n        asset inputs:gone = @./gone.png@\n    }\n}\n"),
          "can't write the stage's files");

    Instance anna(QStringLiteral("Anna"), folder.path());
    Instance carl(QStringLiteral("Carl"), folder.path());
    QString error;
    PeersController::HostRequest request;
    request.name = QStringLiteral("Shot");
    request.admission = Admission::Invited;
    request.onNetwork = false;
    Room* annaRoom = anna.peers->host(request, &error);
    CHECK(annaRoom, "couldn't host: %s", qPrintable(error));
    if (!annaRoom) return;
    Room* carlRoom = carl.peers->joinLinkOrAddress(annaRoom->link(), {}, &error);
    CHECK(carlRoom && QTest::qWaitFor([&] { return carlRoom->state() == Room::State::Open; }), "Carl didn't get in");
    if (!carlRoom) return;

    const StageRefPtr annaStage = anna.stages.openStage(path.toStdString());
    CHECK(anna.shared->share(annaRoom, annaStage, &error), "couldn't share: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return carl.shared->shared(carlRoom).size() == 1; }), "Carl doesn't see the share");
    if (carl.shared->shared(carlRoom).isEmpty()) return;
    const QString id = carl.shared->shared(carlRoom).first().id;
    CHECK(QTest::qWaitFor([&] { return anna.shared->files(annaRoom, id).has_value(); }), "Anna's files weren't hashed");
    CHECK(!anna.shared->files(annaRoom, id).value_or(StageFileList()).whyPacked.isEmpty(), "a full path didn't call for a pack");

    CHECK(carl.shared->requestFiles(carlRoom, id, &error), "Carl couldn't ask: %s", qPrintable(error));
    // A texture that isn't on Anna's disk costs that texture, not the pack.
    CHECK(QTest::qWaitFor([&] { return carl.shared->isOpen(carlRoom, id); }, 20000), "Carl's stage didn't open from the pack (%s)",
          qPrintable(carl.shared->status(carlRoom, id)));
    const StageRefPtr carlStage = carl.shared->stageOf(carlRoom, id);
    if (!carlStage) return;
    const QString carlRoot = usdPath(carlStage->usdStage()->GetRootLayer()->GetRealPath());
    CHECK(carlRoot.startsWith(QDir(folder.path()).filePath(QStringLiteral("shared-Carl"))), "Carl's root is %s", qPrintable(carlRoot));
    CHECK(carlStage->usdStage()->GetPrimAtPath(SdfPath("/World/Lamp/Bulb")), "the layer named by its full path didn't come");
    // The pack is Anna's for this share only, and Carl's while his stage is open.
    const QString annaPack = QDir(folder.path()).filePath(QStringLiteral("shared-Anna/packed/") + id);
    CHECK(QFileInfo::exists(annaPack), "Anna has no pack");
    CHECK(anna.shared->stop(annaRoom, id, SharedStages::Ending::Discard, &error), "couldn't stop: %s", qPrintable(error));
    CHECK(!QFileInfo::exists(annaPack), "Anna's pack outlived the share");
    CHECK(QTest::qWaitFor([&] { return !carl.shared->isOpen(carlRoom, id); }), "Carl's session didn't end");
    carl.stages.closeStage(carlStage);
    CHECK(!QFileInfo::exists(carlRoot), "Carl's pack outlived his stage");
    carlRoom->close();
    annaRoom->close();
}

// Settings > Peers > Shared stages: the two settings, on the Peers page.
USDCC_TEST(shared_stage_copies_settings) {
    TestSettings settings;
    SharedStages::defineSettings();
    auto& all = usdcc::core::Settings::instance();
    const usdcc::core::SettingDefinition* keep = all.definition(SharedStages::kKeepCopiesKey);
    const usdcc::core::SettingDefinition* clear = all.definition(SharedStages::kClearCopiesKey);
    CHECK(keep && keep->category == "Peers" && keep->group == "Shared stages" && all.get<int>(SharedStages::kKeepCopiesKey) == 30,
          "the days to keep a copy aren't on the Peers page");
    CHECK(clear && clear->type == usdcc::core::SettingType::Action && clear->action, "Clear Copies isn't a button");
    // Without an instance there is nothing to clear, and the button does nothing.
    if (clear && clear->action) clear->action();
}

// §13.4, §13.5 without a room: what of a list is on a machine, and what its copy takes from
// there and from the host.
USDCC_TEST(shared_stage_files_check_and_copy) {
    using namespace usdcc::usd::share;
    QTemporaryDir filesDir;
    const QDir files(QFileInfo(filesDir.path()).canonicalFilePath());
    // The host's stage, and the same on "this machine" in another folder: one texture
    // missing, one of another size, one layer of the same size and other content.
    const QByteArray rootText = "#usda 1.0\n(\n    subLayers = [@./sub.usda@]\n)\ndef Shader \"T\"\n{\n"
                                "    asset inputs:a = @./a.png@\n    asset inputs:b = @./b.png@\n    asset inputs:c = @../c.png@\n}\n";
    CHECK(write(files.filePath(QStringLiteral("host/shots/shot.usda")), rootText) &&
              write(files.filePath(QStringLiteral("host/shots/sub.usda")), "#usda 1.0\ndef Scope \"A\"\n{\n}\n") &&
              write(files.filePath(QStringLiteral("host/shots/a.png")), QByteArray(100, 'a')) &&
              write(files.filePath(QStringLiteral("host/shots/b.png")), QByteArray(200, 'b')) &&
              write(files.filePath(QStringLiteral("host/c.png")), QByteArray(300, 'c')) &&
              write(files.filePath(QStringLiteral("mine/shots/shot.usda")), rootText) &&
              write(files.filePath(QStringLiteral("mine/shots/sub.usda")), "#usda 1.0\ndef Scope \"B\"\n{\n}\n") &&
              write(files.filePath(QStringLiteral("mine/shots/b.png")), QByteArray(250, 'b')) &&
              write(files.filePath(QStringLiteral("mine/c.png")), QByteArray(300, 'c')),
          "can't write the files");
    const UsdStageRefPtr stage = UsdStage::Open(files.filePath(QStringLiteral("host/shots/shot.usda")).toStdString());
    CHECK(stage, "the host's stage doesn't open");
    if (!stage) return;
    FileHashes hashes(files.filePath(QStringLiteral("hashes.json")));
    StageFileList list = listStageFiles(stage);
    hashStageFiles(list, hashes);
    CHECK(list.base == files.filePath(QStringLiteral("host")) && list.fileCount() == 5 && list.whyPacked.isEmpty() &&
              list.shareFolder() == QStringLiteral("shots/shot.shared"),
          "%d files under %s (%s)", list.fileCount(), qPrintable(list.base), qPrintable(list.whyPacked));
    QString error;
    const std::optional<StageFileList> sent = StageFileList::fromBytes(list.toBytes(), &error);
    CHECK(sent && sent->fileCount() == 5 && sent->root == list.root, "the list doesn't survive being sent: %s", qPrintable(error));

    const FilesHere here = FilesHere::fromRoot(list, files.filePath(QStringLiteral("mine/shots/shot.usda")));
    CHECK(here.base == files.filePath(QStringLiteral("mine")), "the base here is %s", qPrintable(here.base));
    const StageFileCheck check = checkStageFiles(list, here, hashes, here.root.toStdString(), {});
    CHECK(check.missing == QStringList{QStringLiteral("shots/a.png")} && check.different.size() == 2 &&
              check.different.contains(QStringLiteral("shots/b.png")) && check.different.contains(QStringLiteral("shots/sub.usda")) &&
              check.bytes == 100 + 200 + list.find(QStringLiteral("shots/sub.usda"))->size,
          "missing %s, different %s, %lld bytes", qPrintable(check.missing.join(' ')), qPrintable(check.different.join(' ')),
          static_cast<long long>(check.bytes));

    // The copy takes what is here as the host has it, and names the rest.
    const QString copy = files.filePath(QStringLiteral("copy"));
    QStringList need = prepareCopy(list, copy, here, check);
    need.sort();
    CHECK(need == QStringList({QStringLiteral("shots/a.png"), QStringLiteral("shots/b.png"), QStringLiteral("shots/sub.usda")}),
          "the copy needs %s", qPrintable(need.join(' ')));
    CHECK(QFileInfo(copy + QStringLiteral("/files/c.png")).size() == 300 && QFileInfo::exists(copy + QStringLiteral("/files/shots/shot.usda")),
          "what was here isn't in the copy");
    {
        // Linked from this machine's own files, the copy frees only its index when it goes:
        // on a volume that has hard links, which a temporary folder's has.
        const QDir root(files.path());
        QDir().mkpath(root.filePath(QStringLiteral("from")));
        CHECK(QDir().rename(copy, root.filePath(QStringLiteral("from/linked"))), "can't move the copy");
        const CopiesSize linked = sizeOfCopies(root.path());
        const qint64 index = QFileInfo(root.filePath(QStringLiteral("from/linked/index.json"))).size();
        CHECK(linked.copies == 1 && index > 0 && linked.bytes == index, "a copy of links frees %lld bytes, its index %lld",
              static_cast<long long>(linked.bytes), static_cast<long long>(index));
        CHECK(QDir().rename(root.filePath(QStringLiteral("from/linked")), copy), "can't move the copy back");
    }
    // What came from the host is placed and recorded; then nothing is needed, until a file changes.
    QList<std::pair<QString, QString>> placed;
    for (const QString& rel : need) {
        CHECK(QFile::copy(list.base + QLatin1Char('/') + rel, files.filePath(QStringLiteral("arrived"))) &&
                  placeFile(files.filePath(QStringLiteral("arrived")), copy + QStringLiteral("/files/") + rel),
              "couldn't place %s", qPrintable(rel));
        placed.append({rel, list.find(rel)->sha256});
    }
    recordInCopy(copy, placed);
    CHECK(prepareCopy(list, copy, FilesHere(), StageFileCheck()).isEmpty(), "a full copy still needs files");
    CHECK(write(files.filePath(QStringLiteral("host/shots/a.png")), QByteArray(150, 'A')), "can't change a file");
    hashStageFiles(list, hashes);
    CHECK(prepareCopy(list, copy, FilesHere(), StageFileCheck()) == QStringList{QStringLiteral("shots/a.png")},
          "a changed file isn't the one that is needed");

    // A file named by its full path can't be laid out under a base.
    CHECK(write(files.filePath(QStringLiteral("host/abs.usda")),
                QByteArray("#usda 1.0\ndef \"P\" (\n    references = @") + files.filePath(QStringLiteral("host/shots/sub.usda")).toUtf8() +
                    "@</A>\n)\n{\n}\n"),
          "can't write the stage");
    const UsdStageRefPtr absolute = UsdStage::Open(files.filePath(QStringLiteral("host/abs.usda")).toStdString());
    CHECK(absolute && !listStageFiles(absolute).whyPacked.isEmpty(), "a full path didn't call for a pack");
}
