#include "usdcc/usd/share/shared_stages.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/toast.h"
#include "usdcc/core/worker.h"
#include "usdcc/assets/caching_resolver.h"
#include "usdcc/peers/channel.h"
#include "usdcc/peers/peers.h"
#include "usdcc/peers/room.h"
#include "usdcc/peers/state.h"
#include "usdcc/peers/transfer.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/properties/property_editor.h"
#include "usdcc/usd/share/live_layers.h"
#include "usdcc/usd/share/presence.h"
#include "usdcc/usd/share/stage_sync.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/ar/notice.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/ar/writableAsset.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/listOp.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdUtils/dependencies.h>
#include <pxr/usd/usdUtils/stitch.h>

#include <QApplication>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QSet>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <set>

using namespace PXR_NS;
using usdcc::peers::Channel;
using usdcc::peers::Delivery;
using usdcc::peers::Message;
using usdcc::peers::Peer;
using usdcc::peers::PeerId;
using usdcc::peers::Room;
using usdcc::peers::RoomType;
using usdcc::peers::StateMap;
using usdcc::peers::Transfer;
using usdcc::peers::TransferInbox;
using usdcc::peers::TransferManifest;

namespace usdcc::usd::share {

namespace {

constexpr auto kLog = "usdcc.share";
constexpr int kListAnswerMs = 15000;  // a host answers `list` at once, if only to say it is hashing
SharedStages* s_instance = nullptr;

using usdcc::core::qs;

QString channelName(const QString& id, const char* suffix = "") {
    return QStringLiteral("stage/") + id + QLatin1String(suffix);
}

// The first `limit` of `lines`, one a line.
QString firstFew(const QStringList& lines, int limit) {
    QStringList shown = lines.mid(0, limit);
    if (lines.size() > limit) shown << QStringLiteral("…");
    return shown.join(QLatin1Char('\n'));
}

// `path` below `folder`, with `/`; empty when it isn't.
QString below(const QString& folder, const QString& path) {
    if (folder.isEmpty() || !path.startsWith(folder + QLatin1Char('/'))) return {};
    return path.mid(folder.size() + 1);
}

// Every asset path a value holds: an asset or an array of them, a list of references
// or payloads, a sublayer list, and what a dictionary or a set of time samples holds.
void collectAssetPaths(const VtValue& value, const TfToken& field, std::set<std::string>& paths) {
    if (value.IsHolding<SdfAssetPath>()) {
        paths.insert(value.UncheckedGet<SdfAssetPath>().GetAssetPath());
    } else if (value.IsHolding<VtArray<SdfAssetPath>>()) {
        for (const SdfAssetPath& path : value.UncheckedGet<VtArray<SdfAssetPath>>()) paths.insert(path.GetAssetPath());
    } else if (value.IsHolding<SdfReferenceListOp>()) {
        const SdfReferenceListOp& op = value.UncheckedGet<SdfReferenceListOp>();
        for (const auto* items : {&op.GetExplicitItems(), &op.GetAddedItems(), &op.GetPrependedItems(),
                                  &op.GetAppendedItems(), &op.GetDeletedItems(), &op.GetOrderedItems()}) {
            for (const SdfReference& reference : *items) paths.insert(reference.GetAssetPath());
        }
    } else if (value.IsHolding<SdfPayloadListOp>()) {
        const SdfPayloadListOp& op = value.UncheckedGet<SdfPayloadListOp>();
        for (const auto* items : {&op.GetExplicitItems(), &op.GetAddedItems(), &op.GetPrependedItems(),
                                  &op.GetAppendedItems(), &op.GetDeletedItems(), &op.GetOrderedItems()}) {
            for (const SdfPayload& payload : *items) paths.insert(payload.GetAssetPath());
        }
    } else if (value.IsHolding<std::vector<std::string>>() && field == SdfFieldKeys->SubLayers) {
        for (const std::string& path : value.UncheckedGet<std::vector<std::string>>()) paths.insert(path);
    } else if (value.IsHolding<VtDictionary>()) {
        for (const auto& [key, held] : value.UncheckedGet<VtDictionary>()) collectAssetPaths(held, field, paths);
    } else if (value.IsHolding<SdfTimeSampleMap>()) {
        for (const auto& [time, held] : value.UncheckedGet<SdfTimeSampleMap>()) collectAssetPaths(held, field, paths);
    }
}

// A URL's folder and its file's name without the extension:
// webdav://nas1/shots/still.usd -> webdav://nas1/shots, still.
QString urlFolder(const QString& url) {
    const int slash = int(url.lastIndexOf(QLatin1Char('/')));
    return slash < 0 ? QString() : url.left(slash);
}
QString urlBaseName(const QString& url) { return QFileInfo(url.mid(url.lastIndexOf(QLatin1Char('/')) + 1)).completeBaseName(); }

// Where Keep writes a share's edits (§9): <root's name>.live.usda beside the root, on disk
// or on the root's server. Empty for a root only in memory.
std::string keptEditsPath(const SdfLayerHandle& root) {
    if (!root || root->IsAnonymous()) return {};
    if (isLocalAssetPath(root->GetIdentifier())) {
        const QFileInfo rootFile(qs(root->GetRealPath()));
        return rootFile.dir().filePath(rootFile.completeBaseName() + QStringLiteral(".live.usda")).toStdString();
    }
    const QString url = qs(displayAssetPath(root->GetIdentifier()));
    return (urlFolder(url) + QLatin1Char('/') + urlBaseName(url) + QStringLiteral(".live.usda")).toStdString();
}

// Whether `path` (a file's, or a URL under the bound context) is there.
bool assetExists(const std::string& path) {
    if (isLocalAssetPath(path)) return QFileInfo::exists(qs(path));
    TfErrorMark mark;
    const bool there = !ArGetResolver().Resolve(path).empty();
    mark.Clear();  // not there is an answer, not an error
    return there;
}

// What OpenUSD reported since `mark`, for a message; `fallback` when it said nothing.
QString errorsSince(TfErrorMark& mark, const QString& fallback) {
    QStringList why;
    for (auto it = mark.GetBegin(); it != mark.GetEnd(); ++it) why << qs(it->GetCommentary());
    mark.Clear();
    return why.isEmpty() ? fallback : why.join(QStringLiteral("; "));
}

// `file` written to `url` on its server, through the bound context: to the first server of
// its stack that isn't read-only (docs/REMOTE_ASSETS.md §6).
bool writeToServer(const QString& file, const std::string& url, QString* error) {
    TfErrorMark mark;
    ArResolver& resolver = ArGetResolver();
    const ArResolvedPath target = resolver.ResolveForNewAsset(url);
    std::string whyNot;
    if (target.empty() || !resolver.CanWriteAssetToPath(target, &whyNot)) {
        if (error) *error = whyNot.empty() ? errorsSince(mark, QStringLiteral("it can't be written there")) : qs(whyNot);
        return false;
    }
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly)) {
        if (error) *error = in.errorString();
        return false;
    }
    const std::shared_ptr<ArWritableAsset> asset = resolver.OpenAssetForWrite(target, ArResolver::WriteMode::Replace);
    if (!asset) {
        if (error) *error = errorsSince(mark, QStringLiteral("it can't be written there"));
        return false;
    }
    size_t offset = 0;
    while (!in.atEnd()) {
        const QByteArray chunk = in.read(4 << 20);
        if (chunk.isEmpty() || asset->Write(chunk.constData(), size_t(chunk.size()), offset) != size_t(chunk.size())) {
            if (error) *error = errorsSince(mark, QStringLiteral("writing it failed"));
            return false;
        }
        offset += size_t(chunk.size());
    }
    if (!asset->Close()) {
        if (error) *error = errorsSince(mark, QStringLiteral("the server didn't take it"));
        return false;
    }
    mark.Clear();
    return true;
}

// Whether a layer file uses other files, and so has to travel with them.
bool usesOtherFiles(const QString& file) {
    if (!UsdStage::IsSupportedFile(file.toStdString()) ||
        QFileInfo(file).suffix().compare(QLatin1String("usdz"), Qt::CaseInsensitive) == 0) {
        return false;
    }
    std::vector<SdfLayerRefPtr> layers;
    std::vector<std::string> assets, unresolved;
    UsdUtilsComputeAllDependencies(SdfAssetPath(file.toStdString()), &layers, &assets, &unresolved);
    return layers.size() > 1 || !assets.empty();
}

// The host's asset environment, when it's known here; empty (the default) otherwise
// (docs/ASSET_SOURCES.md §8).
std::string environmentFor(const SharedStageInfo& info) {
    const std::string environment = info.assetEnvironment.toStdString();
    return hasAssetEnvironment(environment) ? environment : std::string();
}

// Says so when the stage here isn't in the host's environment. Nothing to say to someone
// without any: their paths on named servers don't resolve, which the Log says.
void warnOtherEnvironment(const SharedStageInfo& info, const StageRefPtr& stage) {
    const std::string mine = stageAssetEnvironment(stage->usdStage());
    if (info.assetEnvironment.isEmpty() || info.assetEnvironment.toStdString() == mine || assetEnvironments().empty()) return;
    USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog,
                    "{} has {} in the asset environment {}, and you have it in {}: files on servers may differ.",
                    info.hostName.toStdString(), info.name.toStdString(), info.assetEnvironment.toStdString(),
                    mine.empty() ? std::string("none") : mine);
}

int subLayerIndex(const SdfLayerHandle& parent, const SdfLayerHandle& layer) {
    const std::vector<std::string> paths = parent->GetSubLayerPaths();
    for (size_t i = 0; i < paths.size(); ++i) {
        if (paths[i] == layer->GetIdentifier()) return int(i);
    }
    return -1;
}

}  // namespace

// ---------------------------------------------------------------------------------
// SharedStageInfo

QJsonObject SharedStageInfo::toJson() const {
    QJsonObject json{{QStringLiteral("name"), name},
                     {QStringLiteral("root"), root},
                     {QStringLiteral("host"), host},
                     {QStringLiteral("hostName"), hostName},
                     {QStringLiteral("watchers"), QJsonArray::fromStringList(watchers)}};
    if (!assetEnvironment.isEmpty()) json.insert(QStringLiteral("assetEnvironment"), assetEnvironment);
    if (inMemory) {
        json.insert(QStringLiteral("inMemory"), true);
        json.insert(QStringLiteral("rootText"), rootText);
    }
    return json;
}

SharedStageInfo SharedStageInfo::fromJson(const QString& id, const QJsonObject& json) {
    SharedStageInfo info;
    info.id = id;
    info.name = json.value(QLatin1String("name")).toString();
    info.root = json.value(QLatin1String("root")).toString();
    info.host = json.value(QLatin1String("host")).toString();
    info.hostName = json.value(QLatin1String("hostName")).toString();
    info.assetEnvironment = json.value(QLatin1String("assetEnvironment")).toString();
    info.inMemory = json.value(QLatin1String("inMemory")).toBool();
    info.rootText = json.value(QLatin1String("rootText")).toString();
    for (const QJsonValue& value : json.value(QLatin1String("watchers")).toArray()) info.watchers << value.toString();
    return info;
}

// ---------------------------------------------------------------------------------
// Sessions and rooms

struct SharedStages::Session {
    QPointer<Room> room;
    SharedStageInfo info;
    StageRefPtr stage;
    SdfLayerRefPtr live;
    bool host = false;
    SdfLayerHandle targetBefore;
    std::unique_ptr<StageSync> sync;
    QPointer<Channel> channel;  // stage/<id>: ordered
    QPointer<Channel> drag;     // stage/<id>/drag: latest only
    QPointer<Channel> ask;      // stage/<id>/ask: a member's questions to the host
    std::unique_ptr<TransferInbox> inbox;
    QPointer<usdcc::peers::PeerState> presence;  // stage/<id>/presence
    QTimer* publish = nullptr;
    QJsonObject lastPresence;
    std::vector<QMetaObject::Connection> connections;
    usdcc::core::Signal<>::Connection editTarget;
    bool fixingTarget = false;

    // The stage's files (§13).
    StageFileList files;             // what the stage needs: the host's list
    FilesHere here;                  // where the list's files are on this machine; invalid for a pack
    QString rootFolder;              // the root layer's folder here; empty when it isn't a file on disk
    // The root layer's folder on its server (webdav://nas1/shots), where the live layer is
    // named; empty when the root isn't on a server.
    QString serverFolder;
    QString copyFolder;              // a member's: its copy, when the stage is open from it
    // The host's.
    bool filesReady = false;         // the list has its hashes
    QList<PeerId> listAskers;        // waiting for that
    QSet<PeerId> allowed;            // who may have the files
    QHash<PeerId, FilesRequest> requests;  // waiting for the user's answer
    QString packFolder;              // the stage, packed, once someone needed that
    std::optional<TransferManifest> pack;
    bool packing = false;
    QList<PeerId> packAskers;
    // Files referenced while sharing (§13.7).
    bool fixingPaths = false;
    QHash<QString, QString> brought;  // a file from elsewhere -> its copy in the share's folder
    QSet<QString> announced;          // files this peer added to the list, or sent to the host
    QStringList addedHere;            // the host's: what came into the share's folder in this share
    bool shareFolderWasThere = false;
    QSet<QString> asked;              // a member's: files asked of the host, not here yet
    QHash<QString, QString> uploaded;  // a stage on a server: a file from this disk -> its URL there
};

struct SharedStages::FilesRequest {
    QStringList need;  // `rel`s
    bool all = false;  // every file of the list
    bool pack = false; // the stage, packed
};

struct SharedStages::Opening {
    QPointer<Room> room;
    SharedStageInfo info;
    std::unique_ptr<TransferInbox> inbox;
    std::vector<QMetaObject::Connection> connections;
    QString status;
    bool takeFiles = false;          // requestFiles(): the host's files, whatever is here
    bool answered = false;           // the host said something about its list
    std::vector<QByteArray> listParts;
    std::optional<StageFileList> list;
    FilesHere here;                  // where the stage is on this machine, once known
    bool checked = false;
    StageFileCheck check;
    QString copyFolder;
    bool waitingForPack = false;
};

struct SharedStages::RoomLink {
    QPointer<Room> room;
    QPointer<StateMap> stages;
    std::vector<QMetaObject::Connection> connections;
};

SharedStages::SharedStages(usdcc::ui::PeersController* peers, StageManager& stages, UndoManager& undo, Hooks hooks,
                           QObject* parent)
    : QObject(parent), m_peers(peers), m_stages(stages), m_undo(undo), m_hooks(std::move(hooks)) {
    m_hashes = std::make_shared<FileHashes>(QDir(folder()).filePath(QStringLiteral("hashes.json")));
    // What an earlier run left: packs are made anew for each share, and a copy nobody
    // opened for a month goes (§13.5).
    QDir(QDir(folder()).filePath(QStringLiteral("packed"))).removeRecursively();
    trimCopies(folder(), usdcc::core::Settings::instance().get<int>(kKeepCopiesKey, 30));
    if (peers) {
        for (Room* room : peers->peers()->rooms(RoomType::Chat)) addRoom(room);
        connect(peers->peers(), &usdcc::peers::Peers::roomAdded, this, [this](Room* room) {
            if (room->type() == RoomType::Chat) addRoom(room);
        });
        connect(peers->peers(), &usdcc::peers::Peers::roomRemoved, this, &SharedStages::removeRoom);
    }
    // Following someone takes their frame at once, not at their next change.
    connect(&PresenceHub::instance(), &PresenceHub::followChanged, this, [this](const UsdStage* stage) {
        for (const auto& s : m_sessions) {
            if (get_pointer(s->stage->usdStage()) == stage) updatePresence(s.get());
        }
    });
    m_stageClosed = m_stages.stageClosed.connect([this](const StageRefPtr& stage) {
        Session* s = session(stage);
        if (!s) return;
        if (s->host && s->room) {
            // Closing the stage ends the share; what was done in it is kept if it can be.
            const bool canKeep = !s->stage->usdStage()->GetRootLayer()->IsAnonymous();
            stop(s->room, s->info.id, canKeep ? Ending::Keep : Ending::Discard);
        } else {
            end(s, false);
        }
    });
    // A pack is only good while the stage opened from it is open.
    m_stagePackClosed = m_stages.stageClosed.connect([this](const StageRefPtr& stage) {
        const auto pack = m_openedPacks.find(stage.get());
        if (pack == m_openedPacks.end()) return;
        QDir(pack->second).removeRecursively();
        m_openedPacks.erase(pack);
    });
}

SharedStages::~SharedStages() {
    while (!m_sessions.empty()) end(m_sessions.back().get(), true);
    if (s_instance == this) s_instance = nullptr;
}

SharedStages* SharedStages::instance() { return s_instance; }

namespace {

// Settings > Peers > Clear Copies: asks with what they take, then clears them away from the UI.
void clearCopiesAsked() {
    SharedStages* shared = SharedStages::instance();
    if (!shared) return;
    QWidget* parent = QApplication::activeWindow();
    const QString folder = shared->folder();
    const CopiesSize size = sizeOfCopies(folder);
    if (size.copies == 0) {
        QMessageBox::information(parent, SharedStages::tr("Clear Copies"),
                                 SharedStages::tr("You keep no copies of others' shared stages."));
        return;
    }
    const QString question =
        SharedStages::tr(
            "Remove the copies of %n stage(s) others shared with you, from %2? It frees %1.\n\n"
            "A copy a stage is open from stays. The next time such a stage is shared, all of its "
            "files are sent again.",
            nullptr, size.copies)
            .arg(usdcc::core::byteSizeText(size.bytes), QDir::toNativeSeparators(QDir(folder).filePath(QStringLiteral("from"))));
    if (QMessageBox::question(parent, SharedStages::tr("Clear Copies"), question, QMessageBox::Yes | QMessageBox::Cancel,
                              QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }
    const QStringList inUse = shared->copiesInUse();
    usdcc::core::runOnWorker(
        qApp, {.category = kLog, .what = "Clearing the copies of shared stages"},
        [folder, inUse]() { return clearCopies(folder, inUse); },
        [](const std::optional<ClearedCopies>& result) {
            if (!result) return;  // the log says why
            const ClearedCopies& cleared = *result;
            const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Success, .title = "Copies cleared"};
            QString message = SharedStages::tr("Removed %n copy(ies) (%1).", nullptr, cleared.copies).arg(usdcc::core::byteSizeText(cleared.bytes));
            if (cleared.kept) {
                message += QLatin1Char(' ') + SharedStages::tr("%n in use stay(s).", nullptr, cleared.kept);
            }
            USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Info, kLog, toast, "{}", message.toStdString());
        });
}

}  // namespace

void SharedStages::defineSettings() {
    auto& settings = usdcc::core::Settings::instance();
    using usdcc::core::SettingType;
    settings.define({.key = kKeepCopiesKey,
                     .category = "Peers",
                     .group = "Shared stages",
                     .label = "Keep unused copies for (days)",
                     .description = "When you take the files of a stage someone shares, they are kept, so that the "
                                    "next time it is shared only what changed is sent. A copy not opened for this "
                                    "long is removed when usdcc starts.",
                     .type = SettingType::Int,
                     .defaultValue = 30,
                     .minimum = 1,
                     .maximum = 3650});
    settings.define({.key = kClearCopiesKey,
                     .category = "Peers",
                     .group = "Shared stages",
                     .label = "Copies of others' stages",
                     .description = "Removes them all, but none a stage is open from. Asks first, and says how much "
                                    "they take.",
                     .type = SettingType::Action,
                     .defaultValue = std::string("Clear Copies…"),
                     .action = clearCopiesAsked});
}

QStringList SharedStages::copiesInUse() const {
    QStringList inUse;
    for (const auto& s : m_sessions) {
        if (!s->copyFolder.isEmpty()) inUse << s->copyFolder;
    }
    for (const auto& [stage, pack] : m_openedPacks) inUse << pack;  // under its copy's incoming/
    for (const auto& o : m_openings) inUse << o->copyFolder;
    return inUse;
}
void SharedStages::setInstance(SharedStages* sharedStages) { s_instance = sharedStages; }

void SharedStages::addRoom(Room* room) {
    if (!room || m_rooms.count(room)) return;
    auto link = std::make_unique<RoomLink>();
    link->room = room;
    link->stages = room->state(QLatin1String(kStagesMap));
    if (link->stages) {
        // The host decides what is shared: only it writes the map.
        link->stages->setSenders(usdcc::peers::Senders::Host);
        link->connections.push_back(connect(link->stages, &StateMap::changed, this,
                                            [this, room](const QString& key, const QJsonValue& value, const Peer&) {
                                                onStagesChanged(room, key, value);
                                            }));
    }
    link->connections.push_back(connect(room, &Room::peerLeft, this, [this, room](const Peer& peer, const QString&) {
        std::vector<Session*> hostGone;
        for (const auto& s : m_sessions) {
            if (s->room != room) continue;
            if (s->sync) s->sync->peerLeft(peer.id);
            if (!s->host && peer.id == s->info.host) hostGone.push_back(s.get());
        }
        for (Session* s : hostGone) {
            endKeepingCopy(s, tr("%1 is no longer shared").arg(s->info.name),
                           tr("%1 left the room. Your copy of the shared edits stays in the stage's session layer.")
                               .arg(peer.name));
        }
        // And a stage on its way here has nobody to come from.
        std::vector<Opening*> waiting;
        for (const auto& o : m_openings) {
            if (o->room == room && o->info.host == peer.id) waiting.push_back(o.get());
        }
        for (Opening* o : waiting) failOpening(o, tr("%1 left the room").arg(peer.name));
    }));
    link->connections.push_back(connect(room, &Room::peerJoined, this, [this, room](const Peer&) {
        for (const auto& s : m_sessions) {
            if (s->room == room && s->host) updateSenders(s.get());
        }
    }));
    link->connections.push_back(connect(room, &Room::closed, this, [this, room](const QString& reason) {
        endSessionsOf(room, reason);
        removeRoom(room);
    }));
    m_rooms[room] = std::move(link);
    Q_EMIT changed(room);
}

void SharedStages::removeRoom(Room* room) {
    const auto it = m_rooms.find(room);
    if (it == m_rooms.end()) return;
    endSessionsOf(room, tr("The room closed"));
    for (auto o = m_openings.begin(); o != m_openings.end();) {
        if ((*o)->room == room || !(*o)->room) {
            for (const QMetaObject::Connection& c : (*o)->connections) disconnect(c);
            o = m_openings.erase(o);
        } else {
            ++o;
        }
    }
    for (const QMetaObject::Connection& c : it->second->connections) disconnect(c);
    m_rooms.erase(it);
    Q_EMIT changed(room);
}

void SharedStages::endSessionsOf(Room* room, const QString& why) {
    std::vector<Session*> ending;
    for (const auto& s : m_sessions) {
        if (s->room == room || !s->room) ending.push_back(s.get());
    }
    for (Session* s : ending) {
        if (s->host) {
            end(s, false);
        } else {
            endKeepingCopy(s, tr("%1 is no longer shared").arg(s->info.name),
                           tr("%1. Your copy of the shared edits stays in the stage's session layer.").arg(why));
        }
    }
}

QList<SharedStageInfo> SharedStages::shared(Room* room) const {
    QList<SharedStageInfo> list;
    const auto it = m_rooms.find(room);
    if (it == m_rooms.end() || !it->second->stages) return list;
    const QJsonObject items = it->second->stages->items();
    for (auto item = items.begin(); item != items.end(); ++item) {
        list.append(SharedStageInfo::fromJson(item.key(), item.value().toObject()));
    }
    std::sort(list.begin(), list.end(), [](const SharedStageInfo& a, const SharedStageInfo& b) { return a.name < b.name; });
    return list;
}

std::optional<SharedStageInfo> SharedStages::info(Room* room, const QString& id) const {
    const auto it = m_rooms.find(room);
    if (it == m_rooms.end() || !it->second->stages || !it->second->stages->contains(id)) return std::nullopt;
    return SharedStageInfo::fromJson(id, it->second->stages->value(id).toObject());
}

SharedStages::Session* SharedStages::session(Room* room, const QString& id) const {
    for (const auto& s : m_sessions) {
        if (s->room == room && s->info.id == id) return s.get();
    }
    return nullptr;
}

SharedStages::Session* SharedStages::session(const StageRefPtr& stage) const {
    for (const auto& s : m_sessions) {
        if (s->stage == stage) return s.get();
    }
    return nullptr;
}

bool SharedStages::isOpen(Room* room, const QString& id) const { return session(room, id) != nullptr; }

StageRefPtr SharedStages::stageOf(Room* room, const QString& id) const {
    const Session* s = session(room, id);
    return s ? s->stage : StageRefPtr();
}

StageSync* SharedStages::syncOf(Room* room, const QString& id) const {
    const Session* s = session(room, id);
    return s ? s->sync.get() : nullptr;
}

bool SharedStages::isShared(const StageRefPtr& stage) const { return session(stage) != nullptr; }

Room* SharedStages::roomOf(const StageRefPtr& stage) const {
    const Session* s = session(stage);
    return s ? s->room.data() : nullptr;
}

QString SharedStages::idOf(const StageRefPtr& stage) const {
    const Session* s = session(stage);
    return s ? s->info.id : QString();
}

// ---------------------------------------------------------------------------------
// Sharing and opening

bool SharedStages::saveFirst(const StageRefPtr& stage) {
    std::vector<SdfLayerHandle> dirty;
    for (const SdfLayerHandle& layer : stage->usdStage()->GetUsedLayers(false)) {
        if (layer && !layer->IsAnonymous() && layer->IsDirty()) dirty.push_back(layer);
    }
    if (dirty.empty()) return true;
    QStringList names;
    for (const SdfLayerHandle& layer : dirty) names << qs(layer->GetDisplayName());
    const int answer =
        m_hooks.ask ? m_hooks.ask(tr("Share Stage"),
                                  tr("These layers have unsaved changes, which the others wouldn't have:\n\n%1\n\n"
                                     "Save them before sharing?")
                                      .arg(names.join(QLatin1Char('\n'))),
                                  {tr("Save and Share"), tr("Cancel")})
                    : 0;
    if (answer != 0) return false;
    for (const SdfLayerHandle& layer : dirty) {
        if (!layer->Save()) {
            USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, kLog, "Couldn't save {}", layer->GetDisplayName());
            return false;
        }
    }
    return true;
}

bool SharedStages::share(Room* room, const StageRefPtr& stage, QString* error) {
    const auto fail = [error](const QString& why) {
        if (error) *error = why;
        return false;
    };
    if (!room || !stage) return fail(tr("Nothing to share"));
    if (!room->isHost()) return fail(tr("Only the room's host can share a stage"));
    if (!m_rooms.count(room) || !m_rooms[room]->stages) return fail(tr("This room can't share stages"));
    if (isShared(stage)) return fail(tr("This stage is shared already"));
    if (!saveFirst(stage)) return fail({});

    const UsdStageRefPtr& usdStage = stage->usdStage();
    const SdfLayerHandle root = usdStage->GetRootLayer();
    SharedStageInfo info;
    info.id = QUuid::createUuid().toString(QUuid::Id128).left(12);
    info.name = qs(root->GetDisplayName());
    info.root = qs(root->GetIdentifier());
    info.host = room->me().id;
    info.hostName = room->me().name;
    info.assetEnvironment = qs(stageAssetEnvironment(usdStage));
    info.inMemory = root->IsAnonymous();
    if (info.inMemory) {
        std::string text;
        root->ExportToString(&text);
        info.rootText = qs(text);
        info.name = tr("Untitled stage");
    }
    if (QJsonDocument(info.toJson()).toJson(QJsonDocument::Compact).size() > StateMap::kMaxValueBytes) {
        return fail(tr("The stage is too large to share from memory: save it to a file first"));
    }
    // What it needs (§13.3), and with that what sharing it lets the others have (§13.8).
    StageFileList files;
    if (!info.inMemory) {
        files = listStageFiles(usdStage);
        const QStringList outside = files.outsideRootFolder();
        const QStringList missing = files.missing();
        USDCC_LOG_INFO(kLog, "{} uses {} files ({}){}", info.name.toStdString(), files.fileCount(),
                       usdcc::core::byteSizeText(files.fileBytes()).toStdString(),
                       files.whyPacked.isEmpty() ? std::string() : ", sent packed: " + files.whyPacked.toStdString());
        QStringList local;
        for (const StageFile& file : files.localFiles) local << file.path;
        if ((!outside.isEmpty() || !missing.isEmpty() || !local.isEmpty()) && m_hooks.ask) {
            QString text = files.root.isEmpty()
                               ? tr("%1 is on a server: everyone in the room opens it from there.").arg(info.name)
                               : tr("%1 uses %n file(s) (%2). Someone in the room who lacks them can ask you for them.",
                                    nullptr, files.fileCount())
                                     .arg(info.name, usdcc::core::byteSizeText(files.fileBytes()));
            if (!outside.isEmpty()) text += tr("\n\nOutside its folder:\n%1").arg(firstFew(outside, 8));
            if (!local.isEmpty()) {
                text += tr("\n\nIt names %n file(s) on this disk by their full paths. The others see them only if they "
                           "have them at the same paths:\n%1",
                           nullptr, int(local.size()))
                            .arg(firstFew(local, 8));
            }
            if (!missing.isEmpty()) text += tr("\n\nNot found here, and left out:\n%1").arg(firstFew(missing, 8));
            if (m_hooks.ask(tr("Share Stage"), text, {tr("Share"), tr("Cancel")}) != 0) return fail({});
        }
    }

    // Edits kept from an earlier share of this stage (§9), beside it on disk or on its server.
    SdfLayerRefPtr kept;
    const std::string keptPath = keptEditsPath(root);
    bool keptThere = false;
    if (!keptPath.empty()) {
        const ArResolverContextBinder binder(usdStage->GetPathResolverContext());
        keptThere = assetExists(keptPath);
    }
    if (keptThere && m_hooks.ask &&
        m_hooks.ask(tr("Share Stage"),
                    tr("The edits of an earlier share of %1 were kept in %2. Start from them?")
                        .arg(info.name, QFileInfo(qs(keptPath)).fileName()),
                    {tr("Start from Them"), tr("Start Afresh")}) == 0) {
        const ArResolverContextBinder binder(usdStage->GetPathResolverContext());
        kept = SdfLayer::FindOrOpen(keptPath);
        if (!kept) USDCC_LOG_WARNING(kLog, "Couldn't open the kept edits {}", keptPath);
    }

    Session* s = start(room, info, stage, true, kept);
    if (!s) return fail(tr("Couldn't make the stage's live layer"));
    s->files = files;
    s->here.base = files.base;
    s->shareFolderWasThere = !files.root.isEmpty() && QFileInfo::exists(pathOf(s, files.shareFolder()));
    if (files.fileCount() > 0 || !files.localFiles.isEmpty()) {
        hashFiles(s);
    } else {
        s->filesReady = true;
    }
    m_rooms[room]->stages->set(info.id, info.toJson());
    USDCC_LOG_INFO(kLog, "Sharing {} in {}", info.name.toStdString(), room->name().toStdString());
    Q_EMIT changed(room);
    return true;
}

QString SharedStages::folder() const {
    return m_hooks.folder.isEmpty()
               ? QDir(usdcc::ui::userDataFolder()).filePath(QStringLiteral("shared"))  // not the install folder (Windows)
               : m_hooks.folder;
}

QString SharedStages::copyFolderFor(Room* room, const SharedStageInfo& info) const {
    // By what outlasts the room and the share: who the host is, and where its stage is.
    const Peer host = room ? room->peer(info.host) : Peer();
    const QString who = host.fingerprint.isEmpty() ? info.host : host.fingerprint;
    const QByteArray key =
        QCryptographicHash::hash((who + QLatin1Char('\n') + info.root).toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QDir(folder()).filePath(QStringLiteral("from/") + QString::fromLatin1(key));
}

SharedStages::Opening* SharedStages::opening(Room* room, const QString& id) const {
    for (const auto& o : m_openings) {
        if (o->room == room && o->info.id == id) return o.get();
    }
    return nullptr;
}

bool SharedStages::isFetching(Room* room, const QString& id) const { return opening(room, id) != nullptr; }

QString SharedStages::status(Room* room, const QString& id) const {
    const Opening* o = opening(room, id);
    return o ? o->status : QString();
}

std::optional<StageFileList> SharedStages::files(Room* room, const QString& id) const {
    const Session* s = session(room, id);
    if (!s || (s->host && !s->filesReady)) return std::nullopt;
    return s->files;
}

void SharedStages::setStatus(Opening* o, const QString& status) {
    o->status = status;
    if (o->room) Q_EMIT changed(o->room);
}

StageRefPtr SharedStages::openInMemory(const SharedStageInfo& info, QString* error) {
    const std::string environment = environmentFor(info);
    StageRefPtr stage =
        m_stages.adoptStage(UsdStage::CreateInMemory("tmp.usda", stageResolverContext(std::string(), environment)));
    if (stage && !stage->usdStage()->GetRootLayer()->ImportFromString(info.rootText.toStdString())) {
        m_stages.closeStage(stage);
        if (error) *error = tr("Couldn't read the shared stage's root layer");
        return {};
    }
    return stage;
}

bool SharedStages::open(Room* room, const QString& id, QString* error) { return beginOpening(room, id, false, error); }

bool SharedStages::requestFiles(Room* room, const QString& id, QString* error) {
    return beginOpening(room, id, true, error);
}

bool SharedStages::beginOpening(Room* room, const QString& id, bool takeFiles, QString* error) {
    if (session(room, id) || opening(room, id)) return true;
    const std::optional<SharedStageInfo> found = info(room, id);
    if (!found) {
        if (error) *error = tr("That stage is no longer shared");
        return false;
    }
    if (found->host == room->me().id) {
        if (error) *error = tr("You share it");
        return false;
    }
    if (found->inMemory) {
        // No files: the root layer's text is all there is of it (§3).
        StageRefPtr stage = openInMemory(*found, error);
        if (!stage) return false;
        if (!start(room, *found, stage, false)) {
            if (error) *error = tr("Couldn't make the stage's live layer");
            return false;
        }
        m_stages.setCurrentStage(stage);
        Q_EMIT changed(room);
        return true;
    }

    // What the stage needs is the host's to say (§13.3); the rest follows its answer.
    auto o = std::make_unique<Opening>();
    o->room = room;
    o->info = *found;
    o->takeFiles = takeFiles;
    o->copyFolder = copyFolderFor(room, *found);
    usdcc::peers::TransferInboxOptions options;
    options.directory = QDir(o->copyFolder).filePath(QStringLiteral("incoming"));
    const PeerId hostId = found->host;
    options.accept = [hostId](const Peer& from, const TransferManifest&) { return from.id == hostId; };
    o->inbox = std::make_unique<TransferInbox>(room, channelName(id, "/files"), options);
    Opening* raw = o.get();
    o->connections.push_back(connect(o->inbox.get(), &TransferInbox::started, this, [this, raw](Transfer* t) {
        setStatus(raw, tr("getting its files…"));
        connect(t, &Transfer::progress, this, [this, raw](qint64 done, qint64 total) {
            if (raw->room) Q_EMIT filesProgress(raw->room, raw->info.id, done, total);
        });
    }));
    o->connections.push_back(connect(o->inbox.get(), &TransferInbox::received, this,
                                     [this, raw](Transfer* t) { onOpeningFiles(raw, t); }));
    Channel* channel = room->channel(channelName(id), Delivery::Ordered);
    o->connections.push_back(
        connect(channel, &Channel::received, this, [this, raw](const Message& m) { onOpeningMessage(raw, m); }));
    m_openings.push_back(std::move(o));
    setStatus(raw, tr("asking %1 what it needs…").arg(found->hostName));
    room->channel(channelName(id, "/ask"), Delivery::Direct)->send(QStringLiteral("list"));
    // A host that says nothing at all doesn't know the question: a usdcc from before §13.
    const QPointer<Room> asked = room;
    QTimer::singleShot(kListAnswerMs, this, [this, asked, id] {
        Opening* foundOpening = opening(asked, id);
        if (foundOpening && !foundOpening->answered) {
            failOpening(foundOpening, tr("%1 didn't say what the stage needs. Its usdcc may be older than this one.").arg(foundOpening->info.hostName));
        }
    });
    return true;
}

void SharedStages::cancelOpening(Room* room, const QString& id) {
    if (Opening* o = opening(room, id)) cancelOpening(o);
}

void SharedStages::cancelOpening(Opening* o) {
    const auto it = std::find_if(m_openings.begin(), m_openings.end(), [o](const auto& p) { return p.get() == o; });
    if (it == m_openings.end()) return;
    Room* room = o->room;
    for (const QMetaObject::Connection& c : o->connections) disconnect(c);
    m_openings.erase(it);
    if (room) Q_EMIT changed(room);
}

void SharedStages::failOpening(Opening* o, const QString& why) {
    const QString name = o->info.name;
    USDCC_LOG_WARNING(kLog, "Couldn't open {}: {}", name.toStdString(), why.toStdString());
    cancelOpening(o);
    if (m_hooks.notify) m_hooks.notify(tr("Couldn't open %1").arg(name), why, {});
}

void SharedStages::onOpeningMessage(Opening* o, const Message& m) {
    if (m.from != o->info.host || m.to.isEmpty()) return;  // the host's answers to this member
    if (m.type == QLatin1String("files-failed")) {
        failOpening(o, m.body.value(QLatin1String("error")).toString());
        return;
    }
    if (m.type == QLatin1String("files-preparing")) {
        o->answered = true;
        setStatus(o, tr("%1 is preparing its files…").arg(o->info.hostName));
        return;
    }
    if (m.type != QLatin1String("files-list") || o->list) return;
    o->answered = true;
    const int part = m.body.value(QLatin1String("part")).toInt();
    const int parts = m.body.value(QLatin1String("parts")).toInt(1);
    if (part != int(o->listParts.size())) {
        failOpening(o, tr("The list of its files arrived out of order"));
        return;
    }
    o->listParts.push_back(m.bytes);
    if (part + 1 < parts) return;
    QByteArray bytes;
    for (const QByteArray& chunk : o->listParts) bytes += chunk;
    o->listParts.clear();
    QString error;
    o->list = StageFileList::fromBytes(bytes, &error);
    if (!o->list) {
        failOpening(o, error);
        return;
    }
    // requestFiles(): the host's files, whatever is on this machine.
    if (o->takeFiles && !o->list->root.isEmpty()) return getFiles(o);
    // Is the stage on this machine, where the host has it?
    SdfLayerRefPtr root;
    {
        const ArResolverContextBinder binder(stageResolverContext(o->info.root.toStdString(), environmentFor(o->info)));
        root = SdfLayer::FindOrOpen(o->info.root.toStdString());
    }
    if (o->list->root.isEmpty()) {
        // On a server: there is nothing to send, only to resolve.
        if (!root) {
            failOpening(o, tr("%1 doesn't open on this machine").arg(o->info.root));
            return;
        }
        checkOpening(o);
    } else if (root && !root->GetRealPath().empty()) {
        o->here = FilesHere::fromRoot(*o->list, qs(root->GetRealPath()));
        checkOpening(o);
    } else {
        decideOpening(o);
    }
}

void SharedStages::checkOpening(Opening* o) {
    setStatus(o, tr("checking your files…"));
    const QPointer<Room> room = o->room;
    const QString id = o->info.id;
    const StageFileList list = *o->list;  // NOLINT(bugprone-unchecked-optional-access): an opening's steps come after its list
    const FilesHere here = o->here;
    const std::shared_ptr<FileHashes> hashes = m_hashes;
    const std::string environment = environmentFor(o->info);
    const std::string rootIdentifier =
        (list.root.isEmpty() ? o->info.root : here.path(list, list.root)).toStdString();
    usdcc::core::runOnWorker(
        this, {.category = kLog, .what = "Checking a shared stage's files"},
        [list, here, hashes, rootIdentifier, environment] {
            return checkStageFiles(list, here, *hashes, rootIdentifier, environment);
        },
        [this, room, id](std::optional<StageFileCheck> check) {
            Opening* foundOpening = opening(room, id);
            if (!foundOpening || !foundOpening->list) return;
            if (!check) return failOpening(foundOpening, tr("Its files couldn't be checked (the log says why)."));
            foundOpening->check = std::move(*check);
            foundOpening->checked = true;
            if (!foundOpening->check.ok()) return decideOpening(foundOpening);
            const StageFileList& fileList = *foundOpening->list;
            finishOpening(foundOpening,
                          fileList.root.isEmpty() ? foundOpening->info.root : foundOpening->here.path(fileList, fileList.root),
                          foundOpening->here, {}, {});
        });
}

void SharedStages::decideOpening(Opening* o) {
    const StageFileList& list = *o->list;  // NOLINT(bugprone-unchecked-optional-access): an opening's steps come after its list
    const bool rootHere = list.root.isEmpty() || o->here.isValid();
    const bool lacksFiles = !rootHere || !o->check.missing.isEmpty() || !o->check.different.isEmpty();
    // The host sends what it has under the stage's folder. A stage on a server has none:
    // what this machine lacks of it is on the host's disk, named by its full path.
    const bool hostCanSend = lacksFiles && !list.root.isEmpty();

    enum Choice {
        Get,
        OpenAnyway,
        Locate,
        Cancel
    };
    QList<Choice> choices;
    QStringList buttons;
    QString text;
    const QString host = o->info.hostName;
    if (!rootHere) {
        text = tr("%1 shares %2, which is at\n%3\non the host's machine but not here.\n\n"
                  "It uses %n file(s) (%4). %1 can send them, or you can locate the stage on this machine.",
                  nullptr,
                  list.fileCount())
                   .arg(host, o->info.name, o->info.root, usdcc::core::byteSizeText(list.fileBytes()));
        choices = {Get, Locate, Cancel};
        buttons = {tr("Get Them from %1").arg(host), tr("Locate…"), tr("Cancel")};
    } else {
        QStringList what;
        if (!o->check.missing.isEmpty()) what << tr("%n file(s) aren't here", nullptr, int(o->check.missing.size()));
        if (!o->check.different.isEmpty()) what << tr("%n are different", nullptr, int(o->check.different.size()));
        if (!o->check.problems.isEmpty()) what << tr("%n on a server can't be reached", nullptr, int(o->check.problems.size()));
        const qsizetype local = o->check.localMissing.size() + o->check.localDifferent.size();
        if (local > 0) what << tr("%n named by a full path on the host's disk aren't the same here", nullptr, int(local));
        QStringList lines;
        for (const QString& rel : o->check.missing) lines << tr("%1 isn't here").arg(rel);
        for (const QString& rel : o->check.different) lines << tr("%1 is different").arg(rel);
        for (const QString& path : o->check.localMissing) lines << tr("%1 isn't here").arg(path);
        for (const QString& path : o->check.localDifferent) lines << tr("%1 is different").arg(path);
        lines << o->check.problems;
        text = tr("Your files of %1 aren't all the host's: %2%3.\n\n%4\n\nWithout them, what you see may differ from "
                  "what the others see, though the shared edits stay the same.")
                   .arg(o->info.name, what.join(tr(", ")),
                        o->check.bytes > 0 ? tr(" (%1)").arg(usdcc::core::byteSizeText(o->check.bytes)) : QString(),
                        firstFew(lines, 12));
        if (hostCanSend) {
            choices << Get;
            buttons << tr("Get Them from %1").arg(host);
        }
        choices << OpenAnyway << Cancel;
        buttons << tr("Open Anyway") << tr("Cancel");
    }
    // The question and the file dialog run an event loop of their own, in which the share
    // can end and this opening with it: it is looked up again after each.
    const QPointer<Room> room = o->room;
    const QString id = o->info.id;
    const QString hostRoot = o->info.root;
    const auto still = [this, room, id, o] { return room && opening(room, id) == o; };
    // Asked about with nobody to ask: the files where they are missing, as it is otherwise.
    const int answer = m_hooks.ask ? m_hooks.ask(tr("Open Shared Stage"), text, buttons) : 0;
    if (!still()) return;
    switch (answer >= 0 && answer < choices.size() ? choices[answer] : Cancel) {
        case Get: getFiles(o); break;
        case OpenAnyway:
            finishOpening(o, list.root.isEmpty() ? o->info.root : o->here.path(list, list.root), o->here, {}, {});
            break;
        case Locate: {
            const QString path =
                m_hooks.locate ? m_hooks.locate(tr("Locate %1").arg(QFileInfo(hostRoot).fileName()), hostRoot) : QString();
            if (!still()) return;
            if (path.isEmpty()) return cancelOpening(o);
            if (!SdfLayer::FindOrOpen(path.toStdString())) return failOpening(o, tr("Couldn't open %1").arg(path));
            o->here = FilesHere::fromRoot(list, path);
            checkOpening(o);
            break;
        }
        case Cancel: cancelOpening(o); break;
    }
}

void SharedStages::getFiles(Opening* o) {
    const StageFileList& list = *o->list;  // NOLINT(bugprone-unchecked-optional-access): an opening's steps come after its list
    Channel* ask = o->room ? o->room->channel(channelName(o->info.id, "/ask"), Delivery::Direct) : nullptr;
    if (!ask) return cancelOpening(o);
    if (!list.whyPacked.isEmpty()) {
        // They can't be laid out here as the host has them (§13.6): the stage, packed.
        USDCC_LOG_INFO(kLog, "{} comes packed: {}", o->info.name.toStdString(), list.whyPacked.toStdString());
        o->waitingForPack = true;
        setStatus(o, tr("waiting for %1…").arg(o->info.hostName));
        ask->send(QStringLiteral("files"));
        return;
    }
    // What the copy has already, and what is on this machine as the host has it, isn't sent.
    setStatus(o, tr("looking at what is here…"));
    const QPointer<Room> room = o->room;
    const QString id = o->info.id;
    const QString copyFolder = o->copyFolder;
    const FilesHere here = o->here;
    const StageFileCheck check = o->check;
    const bool checked = o->checked;
    usdcc::core::runOnWorker(
        this, {.category = kLog, .what = "Preparing a shared stage's copy"},
        [list, copyFolder, here, check, checked] {
            // Unchecked files here aren't known to be the host's.
            return prepareCopy(list, copyFolder, checked ? here : FilesHere(), check);
        },
        [this, room, id](std::optional<QStringList> needed) {
            Opening* foundOpening = opening(room, id);
            if (!foundOpening || !foundOpening->room) return;
            if (!needed) return failOpening(foundOpening, tr("Its copy couldn't be prepared (the log says why)."));
            const QStringList need = std::move(*needed);
            if (need.isEmpty()) {
                FilesHere copy;
                copy.base = QDir(foundOpening->copyFolder).filePath(QStringLiteral("files"));
                return finishOpening(foundOpening, copy.path(*foundOpening->list, foundOpening->list->root), copy, foundOpening->copyFolder, {});
            }
            QJsonObject body;
            if (need.size() == foundOpening->list->fileCount()) {
                body.insert(QStringLiteral("all"), true);
            } else {
                body.insert(QStringLiteral("paths"), QJsonArray::fromStringList(need));
            }
            setStatus(foundOpening, tr("waiting for %1…").arg(foundOpening->info.hostName));
            foundOpening->room->channel(channelName(id, "/ask"), Delivery::Direct)->send(QStringLiteral("need"), body);
        });
}

void SharedStages::onOpeningFiles(Opening* o, Transfer* transfer) {
    if (!o->list) return;
    const QString bundle = transfer->directory();
    if (o->waitingForPack) {
        // The root, under its own name; a snapshot's bundle is no stage.
        const QString rootPath = QDir(bundle).filePath(QFileInfo(o->info.root).fileName());
        if (!QFileInfo::exists(rootPath)) return;
        finishOpening(o, rootPath, {}, {}, bundle);
        return;
    }
    QList<std::pair<QString, QString>> placed;
    const QDir files(QDir(o->copyFolder).filePath(QStringLiteral("files")));
    for (const usdcc::peers::TransferFile& file : transfer->manifest().files) {
        if (!o->list->find(file.path)) continue;
        if (placeFile(QDir(bundle).filePath(file.path), files.filePath(file.path))) placed.append({file.path, file.sha256});
    }
    if (placed.isEmpty()) return;
    recordInCopy(o->copyFolder, placed);
    QDir(bundle).removeRecursively();
    FilesHere copy;
    copy.base = files.absolutePath();
    const QString rootPath = copy.path(*o->list, o->list->root);
    if (!QFileInfo::exists(rootPath)) return failOpening(o, tr("Its root layer didn't arrive"));
    finishOpening(o, rootPath, copy, o->copyFolder, {});
}

void SharedStages::finishOpening(Opening* o, QString rootPath, FilesHere here, QString copyFolder, QString packFolder) {
    // Everything of the opening that is needed below is a copy by now: start() ends it.
    Room* room = o->room;
    const SharedStageInfo info = o->info;
    const StageFileList list = *o->list;  // NOLINT(bugprone-unchecked-optional-access): an opening's steps come after its list
    if (!room) return cancelOpening(o);
    // The one that is open here already, or a new one.
    StageRefPtr stage;
    const QString clean = QDir::cleanPath(rootPath);
    for (const StageRefPtr& open : m_stages.stages()) {
        const SdfLayerHandle root = open->usdStage()->GetRootLayer();
        if (root->GetIdentifier() == rootPath.toStdString() || QDir::cleanPath(qs(root->GetRealPath())) == clean) stage = open;
    }
    if (!stage) {
        stage = m_stages.adoptStage(
            StageManager::loadUsdStage(rootPath.toStdString(), nullptr, UsdStage::LoadAll, environmentFor(info)));
    }
    if (!stage) return failOpening(o, tr("Couldn't open %1").arg(rootPath));
    if (isShared(stage)) return failOpening(o, tr("That stage takes part in another share already"));
    Session* s = start(room, info, stage, false);  // takes the opening's inbox, and ends it
    if (!s) {
        if (Opening* still = opening(room, info.id)) failOpening(still, tr("Couldn't make the stage's live layer"));
        return;
    }
    s->files = list;
    s->here = here;
    s->copyFolder = copyFolder;
    if (!packFolder.isEmpty()) m_openedPacks[stage.get()] = packFolder;
    m_stages.setCurrentStage(stage);
    warnOtherEnvironment(info, stage);
    Q_EMIT changed(room);
}

SharedStages::Session* SharedStages::start(Room* room, const SharedStageInfo& info, const StageRefPtr& stage, bool host,
                                           const SdfLayerHandle& keptContent) {
    const UsdStageRefPtr& usdStage = stage->usdStage();
    auto s = std::make_unique<Session>();
    s->room = room;
    s->info = info;
    s->stage = stage;
    s->host = host;
    // The live layer has a name in the root layer's folder (§13.7), so that a relative path
    // in it finds the same file on every machine. It is never written: Save passes it by
    // (isSharedEditsLayer()). Each peer's has its own name: only its content is shared.
    const SdfLayerHandle rootLayer = usdStage->GetRootLayer();
    const QFileInfo rootFile(qs(rootLayer->GetRealPath()));
    if (!rootLayer->IsAnonymous() && isLocalAssetPath(rootLayer->GetIdentifier()) && rootFile.isFile() &&
        !rootLayer->GetFileFormat()->IsPackage() && !ArIsPackageRelativePath(rootLayer->GetIdentifier())) {
        s->rootFolder = rootFile.absolutePath();
        const QByteArray me = QCryptographicHash::hash(room->me().id.toUtf8(), QCryptographicHash::Sha1).toHex().left(6);
        const std::string name = QStringLiteral("%1/%2.shared-%3-%4.usda")
                                     .arg(s->rootFolder, QFileInfo(info.root).completeBaseName(), info.id, QString::fromLatin1(me))
                                     .toStdString();
        if (!SdfLayer::Find(name)) s->live = SdfLayer::New(SdfFileFormat::FindByExtension("usda"), name);
    } else if (!rootLayer->IsAnonymous() && !rootLayer->GetFileFormat()->IsPackage() &&
               !ArIsPackageRelativePath(rootLayer->GetIdentifier())) {
        // On a server, beside the root there (§13.14): a relative path in it then finds the
        // same file on every machine, as the root's own do. Nothing is written there.
        const QString url = qs(displayAssetPath(rootLayer->GetIdentifier()));
        const QByteArray me = QCryptographicHash::hash(room->me().id.toUtf8(), QCryptographicHash::Sha1).toHex().left(6);
        const std::string name = QStringLiteral("%1/%2.shared-%3-%4.usda")
                                     .arg(urlFolder(url), urlBaseName(url), info.id, QString::fromLatin1(me))
                                     .toStdString();
        const ArResolverContextBinder binder(usdStage->GetPathResolverContext());
        TfErrorMark mark;
        if (!urlFolder(url).isEmpty() && !SdfLayer::Find(name)) s->live = SdfLayer::New(SdfFileFormat::FindByExtension("usda"), name);
        if (s->live) {
            s->serverFolder = urlFolder(url);
            mark.Clear();
        } else {
            USDCC_LOG_WARNING(kLog,
                              "The live layer of {} can't have a name beside it, so paths written while sharing aren't "
                              "anchored there: {}",
                              info.name.toStdString(), errorsSince(mark, QStringLiteral("no reason given")).toStdString());
        }
    }
    if (!s->live) s->live = SdfLayer::CreateAnonymous("shared_" + info.id.toStdString() + ".usda");
    if (keptContent) s->live->TransferContent(keptContent);
    s->targetBefore = stage->editTargetLayer();

    // The strongest sublayer of the session layer, and the edit target (§2).
    const SdfLayerHandle session = usdStage->GetSessionLayer();
    session->InsertSubLayerPath(s->live->GetIdentifier(), 0);
    if (!stage->setEditTargetLayer(s->live)) {
        session->RemoveSubLayerPath(subLayerIndex(session, s->live));
        return nullptr;
    }
    registerLiveLayer(usdStage, s->live);
    Session* raw = s.get();
    s->editTarget = stage->editTargetChanged.connect([raw] {
        if (raw->fixingTarget) return;
        // A handle with a handle: OpenUSD's SdfLayerHandle == SdfLayerRefPtr calls itself under
        // C++20's reversed operators, until the stack overflows (MSVC's C4717).
        if (raw->stage->editTargetLayer() == SdfLayerHandle(raw->live)) return;
        raw->fixingTarget = true;
        raw->stage->setEditTargetLayer(raw->live);
        raw->fixingTarget = false;
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, kLog,
                        "While {} is shared, edits go to its live layer, the one everyone shares",
                        raw->info.name.toStdString());
    });

    s->channel = room->channel(channelName(info.id), Delivery::Ordered);
    s->drag = room->channel(channelName(info.id, "/drag"), Delivery::LatestOnly);
    s->ask = room->channel(channelName(info.id, "/ask"), Delivery::Direct);
    const QString filesChannel = channelName(info.id, "/files");

    StageSyncOptions options;
    options.live = s->live;
    options.me = room->me().id;
    options.host = host;
    QPointer<Channel> channel = s->channel, drag = s->drag, ask = s->ask;
    QPointer<Room> roomPtr = room;
    options.sendOrdered = [channel](const QString& type, const QJsonObject& body, const QByteArray& bytes) {
        if (channel) channel->send(type, body, bytes);
    };
    options.sendLatest = [drag](const QString& type, const QJsonObject& body, const QByteArray& bytes) {
        if (drag) drag->send(type, body, bytes);
    };
    options.sendDirect = [channel, ask, host](const PeerId& to, const QString& type, const QJsonObject& body,
                                              const QByteArray& bytes) {
        // The host answers on the stage's own channel; a member asks on its own, which
        // a member that may only watch can still send on.
        if (host) {
            if (channel) channel->send(type, body, bytes, to);
        } else if (ask) {
            ask->send(type, body, bytes);
        }
    };
    options.sendFile = [roomPtr, filesChannel, raw](const PeerId& to, const QString& path, const QString& id) {
        if (!roomPtr || !raw->sync) return;
        const QFileInfo file(path);
        QString error;
        std::optional<TransferManifest> manifest =
            TransferManifest::fromFiles(file.absolutePath(), {file.fileName()}, &error);
        if (manifest) {
            // Named by the snapshot's id, which is how the joiner knows it.
            manifest->files[0].path = id + QStringLiteral(".usdc");
            Transfer::send(roomPtr, filesChannel, to, *manifest, {}, raw->sync.get(), &error);
        }
        if (!error.isEmpty()) USDCC_LOG_WARNING(kLog, "Couldn't send the snapshot: {}", error.toStdString());
    };
    options.editing = [this, stage] { return m_undo.isEditing(stage); };
    options.aboutToSend = [this, raw](const LayerOps& ops) { fixAssetPaths(raw, ops); };
    s->sync = std::make_unique<StageSync>(options);
    StageSync* sync = s->sync.get();

    s->connections.push_back(connect(s->channel, &Channel::received, sync, &StageSync::receive));
    s->connections.push_back(connect(s->drag, &Channel::received, sync, &StageSync::receive));
    s->connections.push_back(connect(s->ask, &Channel::received, sync, [this, raw, sync, host](const Message& m) {
        if (!host) return;
        if (m.type == QLatin1String("list")) {
            sendList(raw, m.from);
        } else if (m.type == QLatin1String("need") || m.type == QLatin1String("files")) {
            FilesRequest request;
            request.pack = m.type == QLatin1String("files");
            request.all = m.body.value(QLatin1String("all")).toBool();
            for (const QJsonValue& path : m.body.value(QLatin1String("paths")).toArray()) request.need << path.toString();
            onFilesAsked(raw, m.from, request);
        } else {
            sync->receive(m);
        }
    }));
    s->connections.push_back(connect(s->channel, &Channel::received, this, [this, raw](const Message& m) {
        if (m.type == QLatin1String("files-added")) onFilesAdded(raw, m);
    }));
    s->connections.push_back(connect(s->channel, &Channel::refused, sync, &StageSync::refused));
    s->connections.push_back(connect(s->drag, &Channel::refused, sync, &StageSync::refused));
    s->connections.push_back(connect(sync, &StageSync::editsRefused, this, [raw](const QString& reason) {
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog, "Your edit to {} was taken back: {}",
                        raw->info.name.toStdString(), reason.toStdString());
    }));
    s->connections.push_back(connect(sync, &StageSync::failed, this, [raw](const QString& why) {
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog, "{}: {}", raw->info.name.toStdString(), why.toStdString());
    }));
    if (host) {
        s->channel->setSnapshotProvider([sync] {
            Channel::Snapshot snapshot;
            snapshot.body = sync->snapshotBody(&snapshot.bytes);
            return snapshot;
        });
        updateSenders(raw);
        // What a member brings while sharing (§13.7): from those who may edit, and only
        // into the share's folder.
        usdcc::peers::TransferInboxOptions inboxOptions;
        inboxOptions.directory = QDir(folder()).filePath(QStringLiteral("incoming/") + info.id);
        inboxOptions.accept = [raw](const Peer& from, const TransferManifest& manifest) {
            const QString share = raw->files.shareFolder();
            if (share.isEmpty() || raw->info.watchers.contains(from.id)) return false;
            return std::all_of(manifest.files.begin(), manifest.files.end(), [&share](const usdcc::peers::TransferFile& f) {
                return f.path.startsWith(share + QLatin1Char('/'));
            });
        };
        s->inbox = std::make_unique<TransferInbox>(room, filesChannel, inboxOptions);
    } else {
        // The inbox the stage's files came through, if they did: one per channel.
        const auto opening = std::find_if(m_openings.begin(), m_openings.end(), [&](const auto& o) {
            return o->room == room && o->info.id == info.id;
        });
        if (opening != m_openings.end()) {
            for (const QMetaObject::Connection& c : (*opening)->connections) disconnect(c);
            s->inbox = std::move((*opening)->inbox);
            m_openings.erase(opening);
        } else {
            usdcc::peers::TransferInboxOptions inboxOptions;
            inboxOptions.directory = QDir(copyFolderFor(room, info)).filePath(QStringLiteral("incoming"));
            const PeerId hostId = info.host;
            inboxOptions.accept = [hostId](const Peer& from, const TransferManifest&) { return from.id == hostId; };
            s->inbox = std::make_unique<TransferInbox>(room, filesChannel, inboxOptions);
        }
    }
    s->connections.push_back(connect(s->inbox.get(), &TransferInbox::received, this, [this, raw, sync](Transfer* transfer) {
        bool snapshot = false;
        for (const usdcc::peers::TransferFile& file : transfer->manifest().files) {
            if (file.path.endsWith(QLatin1String(".usdc")) && file.path.startsWith(QLatin1String("snapshot-"))) {
                sync->fileArrived(file.path.chopped(5), QDir(transfer->directory()).filePath(file.path));
                snapshot = true;
            }
        }
        if (!snapshot) onSessionFiles(raw, transfer);
    }));
    // Presence: a few times a second at most, and only what changed.
    s->presence = room->peerState(channelName(info.id, "/presence"));
    if (s->presence) {
        s->connections.push_back(connect(s->presence, &usdcc::peers::PeerState::changed, this,
                                         [this, raw](const Peer&, const QJsonValue&) { updatePresence(raw); }));
    }
    s->publish = new QTimer(sync);
    s->publish->setInterval(150);
    connect(s->publish, &QTimer::timeout, this, [this, raw] { publishPresence(raw); });
    s->publish->start();
    m_sessions.push_back(std::move(s));
    updatePresence(raw);
    if (!host) sync->requestSnapshot();
    Q_EMIT sessionsChanged();
    return raw;
}

void SharedStages::updateSenders(Session* s) {
    if (!s->host || !s->room || !s->channel) return;
    if (s->info.watchers.isEmpty()) {
        s->channel->setSenders(usdcc::peers::Senders::Everyone);
        s->drag->setSenders(usdcc::peers::Senders::Everyone);
        return;
    }
    QList<PeerId> editors;
    for (const Peer& peer : s->room->peers()) {
        if (!s->info.watchers.contains(peer.id)) editors << peer.id;
    }
    s->channel->setNamedSenders(editors);
    s->drag->setNamedSenders(editors);
}

void SharedStages::end(Session* s, bool keepLiveLayer) {
    const auto it = std::find_if(m_sessions.begin(), m_sessions.end(), [s](const auto& p) { return p.get() == s; });
    if (it == m_sessions.end()) return;
    std::unique_ptr<Session> owned = std::move(*it);
    m_sessions.erase(it);
    Room* room = owned->room;
    for (const QMetaObject::Connection& c : owned->connections) disconnect(c);
    owned->editTarget.disconnect();
    if (owned->channel && owned->host) owned->channel->setSnapshotProvider({});
    if (owned->presence) owned->presence->set(QJsonValue());
    PresenceHub::instance().clear(get_pointer(owned->stage->usdStage()));
    owned->inbox.reset();
    owned->sync.reset();
    if (owned->host) {
        // The pack and what members sent are this share's only, however it ends (§13.6).
        if (!owned->packFolder.isEmpty()) QDir(owned->packFolder).removeRecursively();
        QDir(QDir(folder()).filePath(QStringLiteral("incoming/") + owned->info.id)).removeRecursively();
    }
    const UsdStageRefPtr& usdStage = owned->stage->usdStage();
    unregisterLiveLayer(usdStage);
    if (!keepLiveLayer) {
        const SdfLayerHandle session = usdStage->GetSessionLayer();
        const int index = subLayerIndex(session, owned->live);
        if (index >= 0) session->RemoveSubLayerPath(index);
    } else {
        // An ordinary session sublayer from now on, which the stage holds on to.
        m_keptLayers.push_back(owned->live);
    }
    const SdfLayerHandle back = owned->targetBefore ? owned->targetBefore : usdStage->GetRootLayer();
    if (!owned->stage->setEditTargetLayer(back)) owned->stage->setEditTargetLayer(usdStage->GetRootLayer());
    Q_EMIT sessionsChanged();
    if (room) Q_EMIT changed(room);
}

void SharedStages::endKeepingCopy(Session* s, const QString& title, const QString& text) {
    const StageRefPtr stage = s->stage;
    const SdfLayerRefPtr live = s->live;
    end(s, true);
    if (!m_hooks.notify) return;
    QPointer<SharedStages> self = this;
    m_hooks.notify(title, text,
                   {{tr("Discard Copy"), [self, stage, live] {
                         if (!self) return;
                         const SdfLayerHandle session = stage->usdStage()->GetSessionLayer();
                         const int index = subLayerIndex(session, live);
                         if (index >= 0) session->RemoveSubLayerPath(index);
                         auto& kept = self->m_keptLayers;
                         kept.erase(std::remove(kept.begin(), kept.end(), live), kept.end());
                     }}});
}

void SharedStages::onStagesChanged(Room* room, const QString& id, const QJsonValue& value) {
    if (!value.isObject()) {
        if (Opening* o = opening(room, id)) failOpening(o, tr("It is no longer shared"));
    }
    Session* s = session(room, id);
    if (s && !s->host) {
        if (value.isUndefined()) {
            endKeepingCopy(s, tr("%1 is no longer shared").arg(s->info.name),
                           tr("The host stopped sharing it. Your copy of the shared edits stays in the stage's "
                              "session layer."));
        } else {
            s->info = SharedStageInfo::fromJson(id, value.toObject());
        }
    }
    Q_EMIT changed(room);
}

// ---------------------------------------------------------------------------------
// Ending

bool SharedStages::merge(Session* s, const SdfLayerHandle& into, QString* error) {
    if (!into) {
        if (error) *error = tr("There is no layer to merge into");
        return false;
    }
    const SdfLayerRefPtr live = s->live;
    return m_undo.apply(s->stage, into, tr("Merge Shared Edits"), [&] {
        // The live layer's opinions win over the target's own, as they did on the stage.
        SdfLayerRefPtr merged = SdfLayer::CreateAnonymous("merged.usda");
        merged->TransferContent(live);
        // The live layer's relative paths are from the root layer's folder (§13.7): in a
        // layer of another folder they are written from that one.
        const QString from = s->rootFolder;
        const QString to = properties::layerFolder(into);
        if (!live->IsAnonymous() && !from.isEmpty() && !to.isEmpty() && QDir(from) != QDir(to)) {
            UsdUtilsModifyAssetPaths(merged, [&from, &to](const std::string& path) {
                if (path.empty() || path[0] != '.' || !isLocalAssetPath(path)) return path;
                std::string file;
                SdfLayer::FileFormatArguments arguments;
                if (!SdfLayer::SplitIdentifier(path, &file, &arguments)) return path;
                const QString moved = properties::assetPathForFile(QDir(from).filePath(qs(file)), to);
                return arguments.empty() ? moved.toStdString() : SdfLayer::CreateIdentifier(moved.toStdString(), arguments);
            });
        }
        UsdUtilsStitchLayers(merged, into);
        into->TransferContent(merged);
        return true;
    });
}

bool SharedStages::stop(Room* room, const QString& id, Ending ending, QString* error) {
    Session* s = session(room, id);
    if (!s || !s->host) {
        if (error) *error = tr("You don't share that stage");
        return false;
    }
    s->sync->flush();
    const UsdStageRefPtr& usdStage = s->stage->usdStage();
    const SdfLayerHandle root = usdStage->GetRootLayer();
    switch (ending) {
        case Ending::MergeIntoRoot:
            if (!merge(s, root, error)) return false;
            break;
        case Ending::MergeIntoTarget:
            if (!merge(s, s->targetBefore ? s->targetBefore : root, error)) return false;
            break;
        case Ending::Keep: {
            const std::string path = keptEditsPath(root);
            if (path.empty()) {
                if (error) *error = tr("The stage isn't saved, so there is nowhere to keep its shared edits beside it");
                return false;
            }
            // On a server: to the first of its servers that isn't read-only, as a save goes.
            const ArResolverContextBinder binder(usdStage->GetPathResolverContext());
            TfErrorMark mark;
            if (!s->live->Export(path)) {
                if (error) *error = tr("Couldn't write %1: %2").arg(qs(path), errorsSince(mark, tr("no reason given")));
                return false;
            }
            // Open from an earlier share: what was just written.
            if (const SdfLayerHandle open = SdfLayer::Find(path)) open->Reload(/*force=*/true);
            USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, kLog, "The shared edits of {} are kept in {}",
                            s->info.name.toStdString(), path);
            break;
        }
        case Ending::Discard: break;
    }
    if (ending == Ending::Discard) {
        // With the edits go the files they brought into the share's folder (§13.7).
        for (const QString& path : std::as_const(s->addedHere)) QFile::remove(path);
        const QString share = pathOf(s, s->files.shareFolder());
        if (!share.isEmpty() && !s->shareFolderWasThere && !s->addedHere.isEmpty()) QDir(share).removeRecursively();
    }
    if (m_rooms.count(room) && m_rooms[room]->stages) m_rooms[room]->stages->remove(id);
    end(s, false);
    return true;
}

void SharedStages::leave(Room* room, const QString& id, bool keepCopy) {
    Session* s = session(room, id);
    if (!s || s->host) return;
    end(s, keepCopy);
}

void SharedStages::publishPresence(Session* s) {
    if (!s->presence || !s->room || s->room->state() != Room::State::Open) return;
    const UsdStage* usdStage = get_pointer(s->stage->usdStage());
    QJsonArray selection;
    const std::vector<SdfPath>& paths = s->stage->selectedPaths();
    for (size_t i = 0; i < paths.size() && i < 200; ++i) selection.append(qs(paths[i].GetString()));
    QJsonObject json{{QStringLiteral("selection"), selection}, {QStringLiteral("time"), s->stage->time()}};
    if (const std::optional<PeerView> view = PresenceHub::instance().localView(usdStage)) {
        json.insert(QStringLiteral("view"), view->toJson());
    }
    if (m_undo.isEditing(s->stage) && !paths.empty()) json.insert(QStringLiteral("dragging"), qs(paths.front().GetString()));
    if (json == s->lastPresence) return;
    s->lastPresence = json;
    s->presence->set(json);
}

void SharedStages::updatePresence(Session* s) {
    if (!s->presence || !s->room) return;
    const UsdStage* usdStage = get_pointer(s->stage->usdStage());
    std::vector<PeerPresence> peers;
    const QHash<PeerId, QJsonValue> values = s->presence->values();
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (it.key() == s->room->me().id || !it.value().isObject()) continue;
        const Peer peer = s->room->peer(it.key());
        if (!peer.isValid()) continue;
        const QJsonObject json = it.value().toObject();
        PeerPresence presence;
        presence.id = peer.id;
        presence.name = peer.name;
        presence.color = QColor(peer.color);
        for (const QJsonValue& path : json.value(QLatin1String("selection")).toArray()) {
            const std::string text = path.toString().toStdString();
            if (SdfPath::IsValidPathString(text)) presence.selection.emplace_back(text);
        }
        presence.view = PeerView::fromJson(json.value(QLatin1String("view")).toObject());
        if (json.contains(QLatin1String("time"))) presence.time = json.value(QLatin1String("time")).toDouble();
        const std::string dragging = json.value(QLatin1String("dragging")).toString().toStdString();
        if (SdfPath::IsValidPathString(dragging)) presence.dragging = SdfPath(dragging);
        peers.push_back(std::move(presence));
    }
    std::sort(peers.begin(), peers.end(), [](const PeerPresence& a, const PeerPresence& b) { return a.name < b.name; });
    PresenceHub& hub = PresenceHub::instance();
    // Follow takes the peer's frame too.
    const PeerId followed = hub.following(usdStage);
    for (const PeerPresence& peer : peers) {
        if (peer.id == followed && peer.time && *peer.time != s->stage->time()) s->stage->setTime(*peer.time);
    }
    if (!followed.isEmpty() &&
        std::none_of(peers.begin(), peers.end(), [&](const PeerPresence& p) { return p.id == followed; })) {
        hub.stopFollowing(usdStage);  // gone
    }
    hub.setPeers(usdStage, std::move(peers));
    if (s->room) Q_EMIT presenceChanged(s->room);
}

// ---------------------------------------------------------------------------------
// The stage's files: the host's side (§13.3, §13.5, §13.6, §13.8)

void SharedStages::hashFiles(Session* s) {
    const QPointer<Room> room = s->room;
    const QString id = s->info.id;
    StageFileList list = s->files;
    const std::shared_ptr<FileHashes> hashes = m_hashes;
    usdcc::core::runOnWorker(
        this, {.category = kLog, .what = "Hashing a shared stage's files"},
        [list, hashes]() mutable {
            hashStageFiles(list, *hashes);
            return list;
        },
        [this, room, id](std::optional<StageFileList> hashed) {
            Session* foundSession = session(room, id);
            if (!foundSession) return;
            if (!hashed) {
                const QList<PeerId> askers = std::move(foundSession->listAskers);
                foundSession->listAskers.clear();
                for (const PeerId& to : askers) refuseFiles(foundSession, to, tr("Its files couldn't be listed"));
                return;
            }
            StageFileList fileList = std::move(*hashed);
            // What was added to the list meanwhile stays in it.
            for (const StageFile& file : foundSession->files.files) {
                if (file.isFile() && !fileList.find(file.rel)) fileList.files.append(file);
            }
            foundSession->files = std::move(fileList);
            foundSession->filesReady = true;
            const QList<PeerId> askers = std::move(foundSession->listAskers);
            foundSession->listAskers.clear();
            for (const PeerId& to : askers) sendList(foundSession, to);
        });
}

void SharedStages::refuseFiles(Session* s, const PeerId& to, const QString& why) {
    USDCC_LOG_WARNING(kLog, "Couldn't send {}'s files: {}", s->info.name.toStdString(), why.toStdString());
    if (s->channel) s->channel->send(QStringLiteral("files-failed"), {{QStringLiteral("error"), why}}, {}, to);
}

void SharedStages::sendList(Session* s, const PeerId& to) {
    if (!s->channel) return;
    if (!s->filesReady) {
        // Still being hashed: the member hears that, and waits.
        if (!s->listAskers.contains(to)) s->listAskers << to;
        s->channel->send(QStringLiteral("files-preparing"), {}, {}, to);
        return;
    }
    // In parts: a large stage's list is more than a message holds.
    constexpr qsizetype kPart = 512 * 1024;
    const QByteArray bytes = s->files.toBytes();
    const int parts = std::max(1, int((bytes.size() + kPart - 1) / kPart));
    for (int part = 0; part < parts; ++part) {
        s->channel->send(QStringLiteral("files-list"), {{QStringLiteral("part"), part}, {QStringLiteral("parts"), parts}},
                         bytes.mid(part * kPart, kPart), to);
    }
}

void SharedStages::onFilesAsked(Session* s, const PeerId& from, const FilesRequest& request) {
    if (!s->room) return;
    if (s->info.inMemory || s->files.root.isEmpty()) return refuseFiles(s, from, tr("The stage isn't saved to a file"));
    const Peer peer = s->room->peer(from);
    // Someone who had files of this share before, someone trusted, or nobody to ask (§13.8).
    if (s->allowed.contains(from) || (m_hooks.trusted && m_hooks.trusted(peer)) || !m_hooks.notify) {
        s->allowed.insert(from);
        return sendFiles(s, from, request);
    }
    const bool asking = s->requests.contains(from);
    s->requests[from] = request;
    if (asking) return;  // the question is on screen already
    qint64 bytes = 0;
    int count = 0;
    for (const StageFile& file : s->files.files) {
        if (!file.isFile() || (!request.all && !request.pack && !request.need.contains(file.rel))) continue;
        bytes += std::max<qint64>(file.size, 0);
        ++count;
    }
    const QPointer<SharedStages> self = this;
    const QPointer<Room> room = s->room;
    const QString id = s->info.id;
    const auto answer = [self, room, id, from](int which) {
        return [self, room, id, from, which] {
            if (self) self->answerFilesAsked(room, id, from, which);
        };
    };
    m_hooks.notify(tr("%1 asks for the files of %2").arg(peer.name, s->info.name),
                   tr("%n file(s), %1, from your disk. They stay on %2's machine afterwards.", nullptr, count)
                       .arg(usdcc::core::byteSizeText(bytes), peer.name),
                   {{tr("Send"), answer(0)}, {tr("Always for %1").arg(peer.name), answer(1)}, {tr("Decline"), answer(2)}});
}

void SharedStages::answerFilesAsked(Room* room, const QString& id, const PeerId& from, int answer) {
    Session* s = session(room, id);
    if (!s || !s->host || !s->requests.contains(from)) return;
    const FilesRequest request = s->requests.take(from);
    if (answer == 2) {
        return refuseFiles(s, from, tr("%1 declined to send the files").arg(room->me().name));
    }
    if (answer == 1 && m_hooks.trust) m_hooks.trust(room->peer(from));
    s->allowed.insert(from);
    sendFiles(s, from, request);
}

void SharedStages::sendFiles(Session* s, const PeerId& to, const FilesRequest& request) {
    if (request.pack) return sendPack(s, to);
    if (!s->filesReady) return refuseFiles(s, to, tr("The list of the stage's files isn't ready"));
    // The files as they are, from where they are (§13.5). Only what the list names.
    QList<StageFile> wanted;
    if (request.all) {
        for (const StageFile& file : s->files.files) {
            if (file.isFile()) wanted.append(file);
        }
    } else {
        for (const QString& rel : request.need) {
            const StageFile* file = s->files.find(rel);
            if (!file) return refuseFiles(s, to, tr("%1 isn't one of the stage's files").arg(rel));
            wanted.append(*file);
        }
    }
    if (wanted.isEmpty()) return;
    const QPointer<Room> room = s->room;
    const QString id = s->info.id;
    const std::shared_ptr<FileHashes> hashes = m_hashes;
    usdcc::core::runOnWorker(
        this, {.category = kLog, .what = "Hashing the files asked for"},
        [wanted, hashes]() mutable {
            // As they are now: one that changed since it was listed is hashed again.
            for (StageFile& file : wanted) {
                const QFileInfo info(file.path);
                file.size = info.isFile() ? info.size() : -1;
                file.sha256 = file.size < 0 ? QString() : hashes->sha256(file.path);
            }
            hashes->save();
            return wanted;
        },
        [this, room, id, to](std::optional<QList<StageFile>> hashed) {
            Session* foundSession = session(room, id);
            if (!foundSession || !foundSession->room) return;
            if (!hashed) return refuseFiles(foundSession, to, tr("The files couldn't be read"));
            const QList<StageFile> wantedFiles = std::move(*hashed);
            TransferManifest manifest;
            for (const StageFile& file : wantedFiles) {
                if (file.sha256.isEmpty()) {
                    USDCC_LOG_WARNING(kLog, "{} is gone, and isn't sent", file.path.toStdString());
                    continue;
                }
                foundSession->files.add(file);
                usdcc::peers::TransferFile sent;
                sent.path = file.rel;
                sent.size = file.size;
                sent.sha256 = file.sha256;
                sent.source = file.path;
                manifest.files.append(sent);
            }
            if (manifest.files.isEmpty()) return refuseFiles(foundSession, to, tr("The files aren't there any more"));
            QString error;
            if (!Transfer::send(foundSession->room, channelName(id, "/files"), to, manifest, {}, foundSession->sync.get(), &error)) {
                return refuseFiles(foundSession, to, error);
            }
            USDCC_LOG_INFO(kLog, "Sending {} of {}'s files ({}) to {}", manifest.files.size(), foundSession->info.name.toStdString(),
                           usdcc::core::byteSizeText(manifest.totalBytes()).toStdString(), foundSession->room->peer(to).name.toStdString());
        });
}

void SharedStages::sendPack(Session* s, const PeerId& to) {
    const auto send = [this](Session* sendSession, const PeerId& recipient) {
        QString error;
        if (!Transfer::send(sendSession->room, channelName(sendSession->info.id, "/files"), recipient, *sendSession->pack, {}, sendSession->sync.get(), &error)) {
            return refuseFiles(sendSession, recipient, error);
        }
        USDCC_LOG_INFO(kLog, "Sending {}, packed ({}), to {}", sendSession->info.name.toStdString(),
                       usdcc::core::byteSizeText(sendSession->pack->totalBytes()).toStdString(), sendSession->room->peer(recipient).name.toStdString());
    };
    if (s->pack && QDir(s->packFolder).exists()) return send(s, to);
    if (!s->packAskers.contains(to)) s->packAskers << to;
    if (s->packing) return;
    // Packed once per share (§13.6): every layer and asset the root needs, with paths
    // relative to it, under the stage's own resolver context, and not on this thread.
    s->packing = true;
    struct Packed {
        std::optional<TransferManifest> manifest;
        QString error;
    };
    const QPointer<Room> room = s->room;
    const QString id = s->info.id;
    const QString folder = QDir(this->folder()).filePath(QStringLiteral("packed/") + id);
    const std::string root = s->info.root.toStdString();
    const ArResolverContext context = s->stage->usdStage()->GetPathResolverContext();
    s->packFolder = folder;
    usdcc::core::runOnWorker(
        this, {.category = kLog, .what = "Packing a shared stage"},
        [folder, root, context] {
            Packed packed;
            if (packStage(root, folder, context, &packed.error)) {
                packed.manifest = TransferManifest::fromDirectory(folder, &packed.error);
            }
            return packed;
        },
        [this, room, id, folder, send](std::optional<Packed> result) {
            Packed packed = result ? std::move(*result) : Packed{{}, tr("Packing failed (the log says why)")};
            Session* foundSession = session(room, id);
            if (!foundSession) {
                QDir(folder).removeRecursively();  // the share ended meanwhile
                return;
            }
            foundSession->packing = false;
            foundSession->pack = std::move(packed.manifest);
            const QList<PeerId> askers = std::move(foundSession->packAskers);
            foundSession->packAskers.clear();
            for (const PeerId& asker : askers) {
                if (foundSession->pack) {
                    send(foundSession, asker);
                } else {
                    refuseFiles(foundSession, asker, packed.error);
                }
            }
        });
}

// ---------------------------------------------------------------------------------
// Files referenced while sharing (§13.7)

QString SharedStages::pathOf(const Session* s, const QString& rel) const {
    if (rel.isEmpty() || s->files.root.isEmpty()) return {};
    // The share's folder is beside the root layer wherever that is: in a pack too.
    const QString share = s->files.shareFolder();
    if (!s->rootFolder.isEmpty() && (rel == share || rel.startsWith(share + QLatin1Char('/')))) {
        return s->rootFolder + QLatin1Char('/') + QFileInfo(share).fileName() + rel.mid(share.size());
    }
    return s->here.isValid() ? s->here.path(s->files, rel) : QString();
}

QString SharedStages::relOf(const Session* s, const QString& path) const {
    if (s->files.root.isEmpty()) return {};
    const QString share = s->files.shareFolder();
    if (!s->rootFolder.isEmpty()) {
        const QString inShare = below(s->rootFolder + QLatin1Char('/') + QFileInfo(share).fileName(), path);
        if (!inShare.isEmpty()) return share + QLatin1Char('/') + inShare;
    }
    if (!s->here.isValid()) return {};
    return s->here.base == QLatin1String("/") ? path.mid(1) : below(s->here.base, path);
}

void SharedStages::fixAssetPaths(Session* s, const LayerOps& ops) {
    if (!s->serverFolder.isEmpty()) return fixAssetPathsOnServer(s, ops);
    const SdfLayerHandle live = s->live;
    if (s->fixingPaths || !live || live->IsAnonymous() || s->rootFolder.isEmpty() || s->files.root.isEmpty()) return;
    std::set<std::string> authored;
    for (const LayerOp& op : ops) {
        if (op.hasValue()) collectAssetPaths(op.value, op.field, authored);
    }
    if (authored.empty()) return;

    const UsdStageRefPtr& usdStage = s->stage->usdStage();
    const ArResolverContextBinder binder(usdStage->GetPathResolverContext());
    const QString share = s->files.shareFolder();
    std::map<std::string, std::string> changes;
    QStringList added;  // files the others don't know of yet
    for (const std::string& path : authored) {
        if (path.empty() || !isLocalAssetPath(path) || ArIsPackageRelativePath(path)) continue;
        std::string filePart;
        SdfLayer::FileFormatArguments arguments;
        if (!SdfLayer::SplitIdentifier(path, &filePart, &arguments) || filePart.empty()) continue;
        const std::string resolved = ArGetResolver().Resolve(SdfComputeAssetPathRelativeToLayer(live, filePart));
        if (resolved.empty() || !isLocalAssetPath(resolved)) continue;
        const QString file = QDir::cleanPath(qs(resolved));
        if (!QFileInfo(file).isFile()) continue;

        QString target = file;
        const QString rel = relOf(s, file);
        if (!s->files.find(rel)) {
            // The host's own files it adds to the list where they are; anything else, and
            // whatever a member brings, goes through the share's folder.
            const bool inShare = !rel.isEmpty() && rel.startsWith(share + QLatin1Char('/'));
            if (s->host ? rel.isEmpty() : !inShare) {
                target = bringIn(s, file, &added);
                if (target.isEmpty()) continue;
            } else if (!s->announced.contains(file)) {
                added << file;
            }
        }
        // As every machine reads it: relative to the root layer's folder, where the live layer is.
        const QString relative = properties::assetPathForFile(target, s->rootFolder);
        if (QDir::isAbsolutePath(relative)) continue;  // on another drive: it stays as it is
        const std::string fixed =
            arguments.empty() ? relative.toStdString() : SdfLayer::CreateIdentifier(relative.toStdString(), arguments);
        if (fixed != path) changes[path] = fixed;
    }
    if (!changes.empty()) {
        // An edit like any other: it is recorded, and goes out in the batch being sent.
        s->fixingPaths = true;
        UsdUtilsModifyAssetPaths(live, [&changes](const std::string& path) {
            const auto it = changes.find(path);
            return it == changes.end() ? path : it->second;
        });
        s->fixingPaths = false;
    }
    if (added.isEmpty()) return;
    for (const QString& path : added) s->announced.insert(path);
    if (s->host) {
        addFiles(s, added);
    } else {
        sendToHost(s, added);
    }
}

void SharedStages::fixAssetPathsOnServer(Session* s, const LayerOps& ops) {
    // A stage on a server (§13.14): a file from this disk goes to the share's folder on the
    // server, and the path in the batch names it there, relative to the live layer.
    const SdfLayerHandle live = s->live;
    if (s->fixingPaths || !live || live->IsAnonymous() || !s->room) return;
    if (!s->host && s->info.watchers.contains(s->room->me().id)) return;  // its edits are refused anyway
    std::set<std::string> authored;
    for (const LayerOp& op : ops) {
        if (op.hasValue()) collectAssetPaths(op.value, op.field, authored);
    }
    if (authored.empty()) return;

    QSet<QString> named;  // the stage's own files on this disk: as they are
    for (const StageFile& file : s->files.localFiles) named.insert(QDir::cleanPath(file.path));
    const ArResolverContextBinder binder(s->stage->usdStage()->GetPathResolverContext());
    std::map<std::string, std::string> changes;
    for (const std::string& path : authored) {
        if (path.empty() || !isLocalAssetPath(path) || ArIsPackageRelativePath(path)) continue;
        std::string filePart;
        SdfLayer::FileFormatArguments arguments;
        if (!SdfLayer::SplitIdentifier(path, &filePart, &arguments) || filePart.empty()) continue;
        // A relative path is anchored on the server already, where every peer finds it.
        const std::string anchored = SdfComputeAssetPathRelativeToLayer(live, filePart);
        if (!isLocalAssetPath(anchored)) continue;
        const std::string resolved = ArGetResolver().Resolve(anchored);
        if (resolved.empty() || !isLocalAssetPath(resolved)) continue;
        const QString file = QDir::cleanPath(qs(resolved));
        if (!QFileInfo(file).isFile() || named.contains(file)) continue;
        const QString url = putOnServer(s, file);
        if (url.isEmpty()) continue;
        const std::string relative = "./" + url.mid(s->serverFolder.size() + 1).toStdString();
        const std::string fixed = arguments.empty() ? relative : SdfLayer::CreateIdentifier(relative, arguments);
        if (fixed != path) changes[path] = fixed;
    }
    if (changes.empty()) return;
    // An edit like any other: it is recorded, and goes out in the batch being sent.
    s->fixingPaths = true;
    UsdUtilsModifyAssetPaths(live, [&changes](const std::string& path) {
        const auto it = changes.find(path);
        return it == changes.end() ? path : it->second;
    });
    s->fixingPaths = false;
}

QString SharedStages::putOnServer(Session* s, const QString& file) {
    const auto before = s->uploaded.constFind(file);
    if (before != s->uploaded.constEnd()) return *before;
    const QFileInfo source(file);
    const QString share =
        s->serverFolder + QLatin1Char('/') + urlBaseName(qs(displayAssetPath(s->stage->usdStage()->GetRootLayer()->GetIdentifier()))) +
        QStringLiteral(".shared");
    const auto fail = [&source, s](const QString& why) {
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog, "Couldn't put {} on {}'s server, so the others won't see it: {}",
                        source.fileName().toStdString(), s->info.name.toStdString(), why.toStdString());
        return QString();
    };
    // The bound context's servers, as fixAssetPathsOnServer() binds them.
    QList<std::pair<QString, std::string>> uploads;  // a file here -> its URL
    QString url;
    QString staging;
    if (usesOtherFiles(file)) {
        // A layer comes with what it uses, in a folder of its own.
        QString name = source.completeBaseName();
        for (int n = 2; assetExists((share + QLatin1Char('/') + name + QLatin1Char('/') + source.fileName()).toStdString()); ++n) {
            name = QStringLiteral("%1-%2").arg(source.completeBaseName()).arg(n);
        }
        staging = QDir(folder()).filePath(QStringLiteral("uploading/") + QUuid::createUuid().toString(QUuid::Id128).left(12));
        QString error;
        if (!packStage(file.toStdString(), staging, s->stage->usdStage()->GetPathResolverContext(), &error)) {
            QDir(staging).removeRecursively();
            return fail(error);
        }
        QDirIterator it(staging, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString packed = QDir::cleanPath(it.next());
            uploads.append({packed, (share + QLatin1Char('/') + name + QLatin1Char('/') + below(QDir::cleanPath(staging), packed)).toStdString()});
        }
        url = share + QLatin1Char('/') + name + QLatin1Char('/') + source.fileName();
    } else {
        // The same file there already is used again; another of its name gets a new one.
        const auto same = [this, &file, &source](const std::string& there) {
            const ArResolvedPath resolved = ArGetResolver().Resolve(there);
            const std::optional<std::filesystem::path> copy = resolved.empty() ? std::nullopt : usdcc::assets::localFile(resolved);
            if (!copy) return false;
            const QString path = QString::fromStdWString(copy->wstring());
            return QFileInfo(path).size() == source.size() && m_hashes->sha256(path) == m_hashes->sha256(file);
        };
        url = share + QLatin1Char('/') + source.fileName();
        bool there = assetExists(url.toStdString());
        for (int n = 2; there && !same(url.toStdString()); ++n) {
            url = QStringLiteral("%1/%2-%3.%4").arg(share, source.completeBaseName()).arg(n).arg(source.suffix());
            there = assetExists(url.toStdString());
        }
        if (!there) uploads.append({file, url.toStdString()});
    }
    for (const auto& [from, to] : uploads) {
        QString error;
        if (!writeToServer(from, to, &error)) {
            if (!staging.isEmpty()) QDir(staging).removeRecursively();
            return fail(error);
        }
    }
    if (!staging.isEmpty()) QDir(staging).removeRecursively();
    s->uploaded.insert(file, url);
    USDCC_LOG_INFO(kLog, "{} is on the shared stage's server now, as {}", file.toStdString(), url.toStdString());
    return url;
}

QString SharedStages::bringIn(Session* s, const QString& file, QStringList* added) {
    const auto before = s->brought.constFind(file);
    if (before != s->brought.constEnd() && QFileInfo::exists(*before)) return *before;
    const QDir share(pathOf(s, s->files.shareFolder()));
    const QFileInfo source(file);
    // A layer comes with what it uses, in a folder of its own.
    QString target;
    if (usesOtherFiles(file)) {
        QString folder = share.filePath(source.completeBaseName());
        for (int n = 2; QFileInfo::exists(folder); ++n) {
            folder = share.filePath(QStringLiteral("%1-%2").arg(source.completeBaseName()).arg(n));
        }
        QString error;
        if (!packStage(file.toStdString(), folder, s->stage->usdStage()->GetPathResolverContext(), &error)) {
            USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog, "Couldn't bring {} into the shared stage: {}",
                            source.fileName().toStdString(), error.toStdString());
            return {};
        }
        target = QDir(folder).filePath(source.fileName());
        QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) *added << QDir::cleanPath(it.next());
    } else {
        // The same file there already is used again; another of its name gets a new one.
        target = share.filePath(source.fileName());
        const auto same = [this, &file, &source](const QString& other) {
            return QFileInfo(other).size() == source.size() && m_hashes->sha256(other) == m_hashes->sha256(file);
        };
        for (int n = 2; QFileInfo::exists(target) && !same(target); ++n) {
            target = share.filePath(QStringLiteral("%1-%2.%3").arg(source.completeBaseName()).arg(n).arg(source.suffix()));
        }
        if (!QFileInfo::exists(target)) {
            QDir().mkpath(share.absolutePath());
            if (!QFile::copy(file, target)) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog, "Couldn't copy {} into the shared stage's folder",
                                source.fileName().toStdString());
                return {};
            }
        }
        *added << QDir::cleanPath(target);
    }
    target = QDir::cleanPath(target);
    s->brought.insert(file, target);
    if (s->host) s->addedHere << *added;
    USDCC_LOG_INFO(kLog, "{} is in the shared stage's folder now, as {}", file.toStdString(), target.toStdString());
    return target;
}

void SharedStages::addFiles(Session* s, const QStringList& paths) {
    // The host's: into the list, with their hashes, and everyone is told.
    QList<StageFile> files;
    for (const QString& path : paths) {
        StageFile file;
        file.kind = UsdStage::IsSupportedFile(path.toStdString()) ? StageFile::Kind::Layer : StageFile::Kind::Asset;
        file.path = path;
        file.rel = relOf(s, path);
        if (file.rel.isEmpty() || !usdcc::peers::isSafeTransferPath(file.rel)) {
            USDCC_LOG_WARNING(kLog, "{} can't be sent to the others as it is named", path.toStdString());
            continue;
        }
        files.append(file);
    }
    if (files.isEmpty()) return;
    const QPointer<Room> room = s->room;
    const QString id = s->info.id;
    const std::shared_ptr<FileHashes> hashes = m_hashes;
    usdcc::core::runOnWorker(
        this, {.category = kLog, .what = "Hashing the files added"},
        [files, hashes]() mutable {
            for (StageFile& file : files) {
                file.size = QFileInfo(file.path).size();
                file.sha256 = hashes->sha256(file.path);
            }
            hashes->save();
            return files;
        },
        [this, room, id](std::optional<QList<StageFile>> hashed) {
            Session* foundSession = session(room, id);
            if (!foundSession || !foundSession->channel || !hashed) return;
            const QList<StageFile> fileList = std::move(*hashed);
            QJsonArray array;
            for (const StageFile& file : fileList) {
                if (file.sha256.isEmpty()) continue;
                foundSession->files.add(file);
                array.append(file.toJson());
                if (array.size() == 200) {
                    foundSession->channel->send(QStringLiteral("files-added"), {{QStringLiteral("files"), array}});
                    array = QJsonArray();
                }
            }
            if (!array.isEmpty()) foundSession->channel->send(QStringLiteral("files-added"), {{QStringLiteral("files"), array}});
            lookAgain(foundSession);
        });
}

void SharedStages::sendToHost(Session* s, const QStringList& paths) {
    // A member's: the host keeps the files, and tells the others (§13.7).
    QList<usdcc::peers::TransferFile> files;
    for (const QString& path : paths) {
        usdcc::peers::TransferFile file;
        file.path = relOf(s, path);
        file.source = path;
        if (!file.path.isEmpty()) files.append(file);
    }
    if (files.isEmpty()) return;
    const QPointer<Room> room = s->room;
    const QString id = s->info.id;
    const std::shared_ptr<FileHashes> hashes = m_hashes;
    usdcc::core::runOnWorker(
        this, {.category = kLog, .what = "Hashing the files to send"},
        [files, hashes]() mutable {
            for (usdcc::peers::TransferFile& file : files) {
                file.size = QFileInfo(file.source).size();
                file.sha256 = hashes->sha256(file.source);
            }
            return files;
        },
        [this, room, id](std::optional<QList<usdcc::peers::TransferFile>> hashed) {
            Session* foundSession = session(room, id);
            if (!foundSession || !foundSession->room || !hashed) return;
            const QList<usdcc::peers::TransferFile> transferFiles = std::move(*hashed);
            TransferManifest manifest;
            manifest.files = transferFiles;
            QString error;
            if (!Transfer::send(foundSession->room, channelName(id, "/files"), foundSession->info.host, manifest, {}, foundSession->sync.get(), &error)) {
                USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog, "Couldn't send {} to {}: {}",
                                QFileInfo(transferFiles.first().source).fileName().toStdString(), foundSession->info.hostName.toStdString(),
                                error.toStdString());
            }
        });
}

void SharedStages::onFilesAdded(Session* s, const Message& message) {
    // Only the host's word changes the list.
    if (s->host || message.from != s->info.host) return;
    QStringList need;
    QStringList nowhere;
    bool found = false;
    for (const QJsonValue& value : message.body.value(QLatin1String("files")).toArray()) {
        const StageFile file = StageFile::fromJson(value.toObject());
        if (!file.isFile() || !usdcc::peers::isSafeTransferPath(file.rel)) continue;
        s->files.add(file);
        const QString here = pathOf(s, file.rel);
        const QFileInfo info(here);
        if (!here.isEmpty() && info.isFile() && info.size() == file.size) {
            // This member's own, or one it has (on a drive it shares with the host): a
            // reference to it may have looked before the file was there.
            if (!s->announced.contains(here)) found = true;
            continue;
        }
        // Into this member's copy, or the share's folder; never among its own files.
        const bool inShare = file.rel.startsWith(s->files.shareFolder() + QLatin1Char('/'));
        if (here.isEmpty() || (s->copyFolder.isEmpty() && !inShare)) {
            nowhere << file.path;
        } else if (!s->asked.contains(file.rel)) {
            s->asked.insert(file.rel);
            need << file.rel;
        }
    }
    if (!nowhere.isEmpty()) {
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, kLog, "{} now uses files that aren't on this machine: {}",
                        s->info.name.toStdString(), firstFew(nowhere, 3).replace(QLatin1Char('\n'), QLatin1String(", ")).toStdString());
    }
    if (!need.isEmpty() && s->ask) {
        s->ask->send(QStringLiteral("need"), {{QStringLiteral("paths"), QJsonArray::fromStringList(need)}});
    }
    if (found) lookAgain(s);
}

void SharedStages::onSessionFiles(Session* s, Transfer* transfer) {
    const QString bundle = transfer->directory();
    const QString share = s->files.shareFolder();
    QList<std::pair<QString, QString>> intoCopy;
    QStringList arrived;
    for (const usdcc::peers::TransferFile& file : transfer->manifest().files) {
        if (file.path.startsWith(QLatin1String("snapshot-"))) return;  // the sync's own
        const QString from = QDir(bundle).filePath(file.path);
        const QString to = pathOf(s, file.path);
        if (to.isEmpty()) continue;
        if (s->host) {
            // A member's file: only into the share's folder, and never over another file.
            if (share.isEmpty() || !file.path.startsWith(share + QLatin1Char('/'))) continue;
            if (QFileInfo::exists(to)) {
                if (m_hashes->sha256(to) != file.sha256) {
                    USDCC_LOG_WARNING(kLog, "{} sent {}, but another file of that name is here", s->room->peer(transfer->peer()).name.toStdString(), file.path.toStdString());
                    continue;
                }
            } else if (!placeFile(from, to)) {
                continue;
            }
            s->addedHere << to;
            arrived << to;
        } else {
            // Only what this member asked the host for: nothing else is written here.
            if (!s->asked.contains(file.path) || !s->files.find(file.path) || !placeFile(from, to)) continue;
            if (!s->copyFolder.isEmpty() && below(QDir(s->copyFolder).filePath(QStringLiteral("files")), to) == file.path) {
                intoCopy.append({file.path, file.sha256});
            }
            s->asked.remove(file.path);
            arrived << to;
        }
    }
    QDir(bundle).removeRecursively();
    if (!intoCopy.isEmpty()) recordInCopy(s->copyFolder, intoCopy);
    if (arrived.isEmpty()) return;
    if (s->host) {
        for (const QString& path : arrived) s->announced.insert(path);
        addFiles(s, arrived);  // which looks again
    } else {
        lookAgain(s);
    }
}

void SharedStages::lookAgain(Session* s) {
    // A reference that found nothing a moment ago may find its file now. OpenUSD tries a
    // missing layer again only when the stage is reloaded, which also rereads a file that
    // changed on disk and takes an unsaved layer back to its file: so not with one of those.
    const UsdStageRefPtr& usdStage = s->stage->usdStage();
    bool unsaved = false;
    for (const SdfLayerHandle& layer : usdStage->GetUsedLayers()) {
        if (layer && !layer->IsAnonymous() && layer->IsDirty() && !isSharedEditsLayer(layer)) unsaved = true;
    }
    if (unsaved) {
        USDCC_LOG_INFO(kLog, "{} has unsaved layers: files that arrived show once it is reopened",
                       s->info.name.toStdString());
    } else {
        usdStage->Reload();
    }
    // And an asset path's value (a texture) is resolved anew by whoever draws it.
    const ArResolverContext context = usdStage->GetPathResolverContext();
    ArNotice::ResolverChanged([context](const ArResolverContext& other) { return other == context; }).Send();
}

bool SharedStages::mayEdit(Room* room, const QString& id, const PeerId& peer) const {
    const std::optional<SharedStageInfo> found = info(room, id);
    return !found || !found->watchers.contains(peer);
}

void SharedStages::setMayEdit(Room* room, const QString& id, const PeerId& peer, bool may) {
    Session* s = session(room, id);
    if (!s || !s->host || peer == s->info.host) return;
    s->info.watchers.removeAll(peer);
    if (!may) s->info.watchers << peer;
    updateSenders(s);
    if (m_rooms.count(room) && m_rooms[room]->stages) m_rooms[room]->stages->set(id, s->info.toJson());
    Q_EMIT changed(room);
}

}  // namespace usdcc::usd::share
