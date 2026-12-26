#pragma once

// Shared stages in the app (docs/done/SHARED_STAGE.md): the stages shared in each chat room,
// and the ones this instance takes part in.
//
// - The room's host shares an open stage. It gets a live layer, the strongest sublayer
//   of its session layer, which is the edit target while shared (§2). A StageSync keeps
//   it equal on everyone's stage over the room's channels:
//     stage/<id>        ordered: the batches, the check, snapshots for joiners
//     stage/<id>/drag   latest only: a drag's values while it moves
//     stage/<id>/ask    direct: a member's requests to the host
//     stage/<id>/files  transfers: a large snapshot; the stage's files (§13)
// - The room's map `stages` says what is shared: a SharedStageInfo per id.
// - The stage's files (§13, stage_files.h): the host lists every layer and asset once. A
//   member asks for the list (`list` on stage/<id>/ask), checks it against its own disk,
//   and opens the stage where it has it, or takes what it lacks from the host (`need`)
//   into a copy it keeps, or a packed stage (`files`) where the files can't be sent as
//   they are. The host is asked before files go to a member it hasn't sent any yet.
// - A file referenced while sharing (§13.7): the live layer has a name in the root's
//   folder, so paths in it are relative on every machine. A file from elsewhere is
//   copied into the share's folder, <stage>.shared beside the root, and sent on.
// - A member opens a shared stage from that: the same file, a file it locates, its copy,
//   or the root layer's text for a stage that is only in memory. It gets its own live layer.
// - Ending (§9): the host merges the live layer into a layer of the stage, keeps it
//   beside the stage as <name>.live.usda, or discards it. A member who leaves, or whose
//   host stopped, keeps its copy as an ordinary session sublayer, or discards it.
// - Presence (§8): each member's selection, camera and what it drags, in the per-peer
//   state stage/<id>/presence (phase B).

#include "usdcc/core/export.h"
#include "usdcc/core/signal.h"
#include "usdcc/peers/types.h"
#include "usdcc/usd/share/layer_ops.h"
#include "usdcc/usd/share/stage_files.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/layer.h>

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace usdcc::peers {
class Room;
class Transfer;
struct Message;
}  // namespace usdcc::peers
namespace usdcc::ui {
class PeersController;
}

namespace usdcc::usd {
class StageManager;
class UndoManager;
}  // namespace usdcc::usd

namespace usdcc::usd::share {

class StageSync;

inline constexpr char kStagesMap[] = "stages";

// What the room's `stages` map says about one shared stage.
struct USDCC_USD_UI_API SharedStageInfo {
    QString id;
    QString name;              // the root layer's display name
    QString root;              // the root layer's identifier on the host
    usdcc::peers::PeerId host;
    QString hostName;
    QString assetEnvironment;  // the host's (docs/in-progress/ASSET_SOURCES.md §8); empty for none
    bool inMemory = false;     // no file: `rootText` is the root layer
    QString rootText;
    QStringList watchers;      // members who may only watch

    QJsonObject toJson() const;
    static SharedStageInfo fromJson(const QString& id, const QJsonObject& json);
};

class USDCC_USD_UI_API SharedStages : public QObject {
    Q_OBJECT

public:
    struct Hooks {
        // A question with buttons; the index of the one chosen, -1 if dismissed.
        std::function<int(const QString& title, const QString& text, const QStringList& buttons)> ask;
        // Where this machine has a file of the shared stage: the host's path is `hostPath`.
        // Empty if not given.
        std::function<QString(const QString& title, const QString& hostPath)> locate;
        // Something the user should know, with buttons that act on it.
        std::function<void(const QString& title, const QString& text,
                           const QList<std::pair<QString, std::function<void()>>>& actions)>
            notify;
        // Where the copies of others' stages and this instance's packs are kept; empty:
        // <AppLocalData>/shared.
        QString folder;
        // Whether `peer` gets a stage's files without the host being asked, and making it so
        // (the toast's Always). Without them, everyone is asked about.
        std::function<bool(const usdcc::peers::Peer& peer)> trusted;
        std::function<void(const usdcc::peers::Peer& peer)> trust;
    };

    SharedStages(usdcc::ui::PeersController* peers, StageManager& stages, UndoManager& undo, Hooks hooks,
                 QObject* parent = nullptr);
    ~SharedStages() override;

    // The app's; null without one.
    static SharedStages* instance();
    static void setInstance(SharedStages* sharedStages);
    // Settings > Peers > Shared stages (docs/done/SHARED_STAGE.md §13.5): how long a copy of
    // another's stage is kept unused, and Clear Copies, which acts on instance().
    static void defineSettings();
    static constexpr const char* kKeepCopiesKey = "Peers/sharedStageCopiesDays";
    static constexpr const char* kClearCopiesKey = "Peers/clearSharedStageCopies";

    // Where the copies of others' stages are (`from/` below it), and the packs of this
    // instance's shares.
    QString folder() const;
    // The copies a stage is open from, or on its way here from: Clear Copies keeps them.
    QStringList copiesInUse() const;

    usdcc::ui::PeersController* peers() const { return m_peers; }
    StageManager& stageManager() const { return m_stages; }

    // What `room` shares.
    QList<SharedStageInfo> shared(usdcc::peers::Room* room) const;
    std::optional<SharedStageInfo> info(usdcc::peers::Room* room, const QString& id) const;
    // Whether this instance takes part in it, and with which of its stages.
    bool isOpen(usdcc::peers::Room* room, const QString& id) const;
    StageRefPtr stageOf(usdcc::peers::Room* room, const QString& id) const;
    StageSync* syncOf(usdcc::peers::Room* room, const QString& id) const;
    // Whether `stage` is shared in any room this instance is in, and where.
    bool isShared(const StageRefPtr& stage) const;
    usdcc::peers::Room* roomOf(const StageRefPtr& stage) const;
    QString idOf(const StageRefPtr& stage) const;

    // The room's host shares `stage`. False, with why in `error`, when it can't or the
    // user cancelled (error empty then).
    bool share(usdcc::peers::Room* room, const StageRefPtr& stage, QString* error = nullptr);
    // A member opens a shared stage (§13.4). It asks the host what the stage needs and
    // checks that against this machine, so the stage opens later: isOpen() and changed()
    // say when. The user is asked when files are missing or different. False, with why,
    // when it can't even start.
    bool open(usdcc::peers::Room* room, const QString& id, QString* error = nullptr);
    // The same, without looking for the stage on this machine or asking the user: the host's
    // files, into this instance's copy (what the copy has already isn't sent again).
    bool requestFiles(usdcc::peers::Room* room, const QString& id, QString* error = nullptr);
    // Whether a stage is on its way to being open here, and what is happening ("checking
    // your files"); filesProgress() says how far a transfer is.
    bool isFetching(usdcc::peers::Room* room, const QString& id) const;
    QString status(usdcc::peers::Room* room, const QString& id) const;
    // Gives up on a stage that is on its way. What arrived of its files stays in the copy.
    void cancelOpening(usdcc::peers::Room* room, const QString& id);
    // What a stage this instance shares or has open needs: the host's list.
    std::optional<StageFileList> files(usdcc::peers::Room* room, const QString& id) const;

    enum class Ending {
        MergeIntoRoot,    // into the root layer
        MergeIntoTarget,  // into the layer that was the edit target before sharing
        Keep,             // as <name>.live.usda beside the root layer (or in memory)
        Discard,
    };
    // The host stops sharing. False, with why, if merging or keeping failed (it is still shared then).
    bool stop(usdcc::peers::Room* room, const QString& id, Ending ending, QString* error = nullptr);
    // A member stops taking part: its copy of the live layer stays in its session layer, or goes.
    void leave(usdcc::peers::Room* room, const QString& id, bool keepCopy);

    // The host's: who may edit (§6). Everyone may, until the host says otherwise.
    bool mayEdit(usdcc::peers::Room* room, const QString& id, const usdcc::peers::PeerId& peer) const;
    void setMayEdit(usdcc::peers::Room* room, const QString& id, const usdcc::peers::PeerId& peer, bool may);

Q_SIGNALS:
    // What a room shares, or this instance's part in it, changed.
    void changed(usdcc::peers::Room* room);
    // A session started or ended, on this stage.
    void sessionsChanged();
    // Who is on a shared stage, and where they look, changed.
    void presenceChanged(usdcc::peers::Room* room);
    // A stage's files on their way here (requestFiles()).
    void filesProgress(usdcc::peers::Room* room, const QString& id, qint64 done, qint64 total);

private:
    struct Session;
    struct RoomLink;
    struct Opening;
    struct FilesRequest;

    void addRoom(usdcc::peers::Room* room);
    void removeRoom(usdcc::peers::Room* room);
    Session* session(usdcc::peers::Room* room, const QString& id) const;
    Session* session(const StageRefPtr& stage) const;
    // Live layer, edit target, sync and channels for a stage now shared or opened.
    Session* start(usdcc::peers::Room* room, const SharedStageInfo& info, const StageRefPtr& stage, bool host,
                   const PXR_NS::SdfLayerHandle& keptContent = {});
    // Takes the live layer out of the stage (or leaves it, unsynced) and forgets the session.
    void end(Session* s, bool keepLiveLayer);
    void endSessionsOf(usdcc::peers::Room* room, const QString& why);
    // Ends a member's session, keeping its copy, and tells the user, who may discard it.
    void endKeepingCopy(Session* s, const QString& title, const QString& text);
    void onStagesChanged(usdcc::peers::Room* room, const QString& id, const QJsonValue& value);
    void updateSenders(Session* s);
    // Presence (§8): this instance's, sent when it changed; the others', to the hub.
    void publishPresence(Session* s);
    void updatePresence(Session* s);
    QString copyFolderFor(usdcc::peers::Room* room, const SharedStageInfo& info) const;
    // A member opening a stage (§13.4, §13.5).
    bool beginOpening(usdcc::peers::Room* room, const QString& id, bool takeFiles, QString* error);
    StageRefPtr openInMemory(const SharedStageInfo& info, QString* error);
    Opening* opening(usdcc::peers::Room* room, const QString& id) const;
    void setStatus(Opening* o, const QString& status);
    void onOpeningMessage(Opening* o, const usdcc::peers::Message& message);
    void checkOpening(Opening* o);
    void decideOpening(Opening* o);
    void getFiles(Opening* o);
    void onOpeningFiles(Opening* o, usdcc::peers::Transfer* transfer);
    // By value: the opening they may come from ends before the stage's session has them.
    void finishOpening(Opening* o, QString rootPath, FilesHere here, QString copyFolder, QString packFolder);
    void cancelOpening(Opening* o);
    void failOpening(Opening* o, const QString& why);

    // The host's side of it.
    void hashFiles(Session* s);
    void sendList(Session* s, const usdcc::peers::PeerId& to);
    void onFilesAsked(Session* s, const usdcc::peers::PeerId& from, const FilesRequest& request);
    void answerFilesAsked(usdcc::peers::Room* room, const QString& id, const usdcc::peers::PeerId& from, int answer);
    void sendFiles(Session* s, const usdcc::peers::PeerId& to, const FilesRequest& request);
    void sendPack(Session* s, const usdcc::peers::PeerId& to);
    void refuseFiles(Session* s, const usdcc::peers::PeerId& to, const QString& why);

    // Files referenced while sharing (§13.7).
    void fixAssetPaths(Session* s, const LayerOps& ops);
    // A stage on a server (§13.14): files from this disk go to its server, not to the others.
    void fixAssetPathsOnServer(Session* s, const LayerOps& ops);
    // `file` in the share's folder on the root's server; its URL, or empty (and the user told).
    QString putOnServer(Session* s, const QString& file);
    QString bringIn(Session* s, const QString& file, QStringList* added);
    void addFiles(Session* s, const QStringList& paths);
    void sendToHost(Session* s, const QStringList& paths);
    void onFilesAdded(Session* s, const usdcc::peers::Message& message);
    void onSessionFiles(Session* s, usdcc::peers::Transfer* transfer);
    void lookAgain(Session* s);
    QString relOf(const Session* s, const QString& path) const;
    QString pathOf(const Session* s, const QString& rel) const;
    bool saveFirst(const StageRefPtr& stage);
    bool merge(Session* s, const PXR_NS::SdfLayerHandle& into, QString* error);

    usdcc::ui::PeersController* m_peers = nullptr;
    StageManager& m_stages;
    UndoManager& m_undo;
    Hooks m_hooks;
    std::map<usdcc::peers::Room*, std::unique_ptr<RoomLink>> m_rooms;
    std::vector<std::unique_ptr<Session>> m_sessions;
    std::vector<PXR_NS::SdfLayerRefPtr> m_keptLayers;  // copies left in session layers
    std::vector<std::unique_ptr<Opening>> m_openings;
    std::shared_ptr<FileHashes> m_hashes;
    std::map<const Stage*, QString> m_openedPacks;  // a member's: the pack a stage was opened from
    usdcc::core::Signal<StageRefPtr>::Connection m_stageClosed;
    usdcc::core::Signal<StageRefPtr>::Connection m_stagePackClosed;
};

}  // namespace usdcc::usd::share
