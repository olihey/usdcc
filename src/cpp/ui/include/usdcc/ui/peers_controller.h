#pragma once

// Peers in the app (docs/done/PEERS.md, phase 2): the rooms this instance hosts and is in,
// chat in each, private chats between two people, who is there, what they have open and
// whether they are around, the questions to the host as toasts, and Settings > Peers.
// The Peers side panel (PeersSidePanel) shows it.

#include "usdcc/core/export.h"
#include "usdcc/core/log.h"
#include "usdcc/core/toast.h"
#include "usdcc/peers/peers.h"

#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

class QMenu;
class QTimer;
class QToolButton;

namespace usdcc::peers {
class RelayCheck;
class Transfer;
class TransferInbox;
struct TransferManifest;
}  // namespace usdcc::peers

namespace usdcc::ui {

class MainWindow;

class USDCC_UI_API PeersController : public QObject {
    Q_OBJECT

public:
    static constexpr auto nameKey = "Peers/name";
    static constexpr auto colorKey = "Peers/color";
    static constexpr auto lookOnNetworkKey = "Peers/lookOnNetwork";
    static constexpr auto portKey = "Peers/port";
    static constexpr auto askBeforeLinkJoinKey = "Peers/askBeforeLinkJoin";
    static constexpr auto chatToastsKey = "Peers/chatToasts";
    static constexpr auto acceptImagesKey = "Peers/acceptImages";
    static constexpr auto receivedImagesMaxKey = "Peers/receivedImagesMaxGB";
    static constexpr auto keepReceivedImagesKey = "Peers/keepReceivedImagesDays";
    // usdcc:// links, separated by spaces or lines: joined whenever usdcc runs, and again
    // after a lost connection (docs/done/PEERS.md §5.3).
    static constexpr auto startRoomsKey = "Peers/startRooms";
    static constexpr auto notificationToastsKey = "Peers/notificationToasts";
    // The relays for rooms with people on other networks (docs/done/PEERS.md §5.4, peer_relays.h):
    // the first one's URL, the token it asks of a host and its name, and the others as
    // JSON. Hidden settings, which Edit Relays... edits; peerRelays() reads them.
    static constexpr auto relayUrlKey = "Peers/relayUrl";
    static constexpr auto relayTokenKey = "Peers/relayToken";
    static constexpr auto relayNameKey = "Peers/relayName";
    static constexpr auto relaysKey = "Peers/relays";
    // Settings > Peers > Edit Relays...: the button that opens their editor.
    static constexpr auto editRelaysKey = "Peers/editRelays";
    // Settings > Peers > Test Relays: the button, with what each relay answered under it.
    static constexpr auto testRelayKey = "Peers/testRelay";
    // Asks every relay whether it takes this profile as a host: "Connected to the relay at
    // …", or why not, in the log (a warning then), under Test Relays and in the relays'
    // editor. When usdcc starts and on Test Relays; a while after the relays change, the
    // changed ones only (`all` false: those with no answer yet). So a wrong one shows before
    // a room is hosted through it. Nothing without a relay in the settings.
    void checkRelays(bool all = true);
    // The same of the relay of that name.
    void checkRelay(const QString& name);
    // What a relay said last, or that it is being asked; empty before. No name: the first
    // one, or what Test Relays says when there is none.
    enum class RelayState {
        Unknown,
        Asking,
        Connected,
        Failed
    };
    RelayState relayState(const QString& name = {}) const;
    QString relayStatus(const QString& name = {}) const;
    // The most a room may send this instance in one transfer, in GB (Send to…,
    // docs/done/PEERS.md §11).
    static constexpr auto inboxMaxKey = "Peers/inboxMaxGB";
    static void defineSettings();

    struct Hooks {
        // A prim path in a chat message was clicked.
        std::function<void(const QString& path)> selectPrim;
        // What `presence` says this instance has open.
        std::function<QString()> currentStage;
        // A notification's actions (docs/done/PEERS.md §10.2): select prims in the current stage,
        // open a stage by its asset path, and open a URL once the user said yes to it.
        std::function<void(const QStringList& paths)> selectPrims;
        std::function<void(const QString& assetPath)> openStage;
        std::function<bool(const QUrl& url)> confirmOpen;
    };

    // A notification on a room's `notify` channel (docs/done/PEERS.md §10.2): from a service
    // through the hub, a script, or a colleague's usdcc. It shows as a toast naming the room and
    // the sender, which the host sets and a sender can't fake, and stays in the room's chat.
    struct NotificationAction {
        enum class Kind {
            Open,
            OpenStage,
            Select,
            Copy
        };
        Kind kind = Kind::Open;
        QString label;
        QString target;      // the URL, asset path or text
        QStringList paths;   // Select's prim paths
    };
    struct Notification {
        QString id;          // the same id again replaces the toast that is up
        core::ToastKind kind = core::ToastKind::Info;
        QString title;
        QString body;
        bool sticky = false;
        QList<NotificationAction> actions;
    };
    // From a `notify` message's body; nullopt, with why in `error`, for one that isn't right.
    // Actions come from a fixed list, never one that runs anything.
    static std::optional<Notification> parseNotification(const QJsonObject& body, QString* error = nullptr);
    static QJsonObject notificationJson(const Notification& notification);
    // Sends one to everyone in the room, or to one member.
    void notify(usdcc::peers::Room* room, const Notification& notification, const usdcc::peers::PeerId& to = {});
    // Runs an action, asking before a URL opens.
    void runAction(const NotificationAction& action);

    // Send to… (docs/done/PEERS.md §10.3): something usdcc can write out, sent to everyone in a
    // room or to one person. The receiver gets a toast saying what it is and from whom, and
    // decides: nothing comes before its yes, and nothing received is run.
    struct SendItem {
        QString kind;        // "prims", "file", "stage", "session", "script", "camera", "url", or a plugin's own
        QString title;       // What the receiver sees: "3 prims from shot_010.usda"
        QJsonObject data;    // Small values that go in the message (a URL, a camera)
        QString root;        // Files under it go as one transfer; empty: none
        QStringList files;   // Relative to `root`, with '/'
    };
    struct ReceivedItem {
        QString id;
        QPointer<usdcc::peers::Room> room;
        usdcc::peers::Peer from;
        QString kind;
        QString title;
        QJsonObject data;
        QString bundleHash;  // Empty: nothing to transfer
        qint64 bytes = 0;
        int fileCount = 0;
        QString directory;   // Where the files are, once they arrived
    };
    // What this instance does with a kind it receives: `action` names the button ("Open",
    // "Import", "Paste"), and `open` runs on the user's click, once its files arrived. A kind
    // nobody registered is turned down.
    void registerReceiver(const QString& kind, const QString& action, std::function<void(const ReceivedItem&)> open);
    // To `to`, or to everyone in the room but this instance (each their own transfer). False,
    // with `error`, for a room that isn't open or nobody to send to. Files are hashed on a
    // worker first, so the item goes a moment later; files that can't be read are said by
    // itemSent() for each member, and a toast.
    bool send(usdcc::peers::Room* room, const usdcc::peers::PeerId& to, const SendItem& item, QString* error = nullptr);
    // A Send To submenu: each chat room, and in it everyone or one person. `make` makes the
    // item when one is picked; nullopt (it said why) sends nothing.
    void fillSendMenu(QMenu* menu, std::function<std::optional<SendItem>(QString* error)> make);
    // The receiver's answer to an item, by its id.
    void acceptItem(const QString& id);
    void declineItem(const QString& id);
    QList<ReceivedItem> pendingItems() const { return m_items.values(); }
    // A folder for what is about to be sent, deleted once it was (or after a day).
    static QString newOutboxFolder();

    // An image shared in the chat (docs/done/PEERS.md §10.1): a preview, and the original file when
    // the sender offers it. Each is a bundle of one file, fetched from the sender.
    struct ChatImage {
        QString preview;         // the preview's bundle hash
        QString previewName;     // its file
        qint64 previewBytes = 0;
        QString original;        // the original's bundle hash; empty: not offered
        QString originalName;
        qint64 originalBytes = 0;
        QString sharedPath;      // where the original is on a shared drive, as the sender sees it
    };

    // One log message as shared in a chat (the Log panel's Share).
    struct SharedLogRecord {
        QDateTime time;
        QString level;     // "info", "warning", ... (core::logLevelName)
        QString source;
        QString category;
        QString text;
        QString details;
    };
    // At most this many go in one message; the rest are left out, and the menu says so.
    static constexpr int kMaxSharedRecords = 50;
    static SharedLogRecord sharedRecord(const usdcc::core::LogRecord& record);

    struct ChatLine {
        usdcc::peers::Peer from;  // Invalid for what the room itself says ("Anna joined")
        QString text;
        QDateTime when;
        std::optional<ChatImage> image;
        usdcc::peers::PeerId to;  // One member's only; empty: the room's
        QList<SharedLogRecord> records;  // Log messages someone shared
        std::optional<Notification> notification;  // A notification, as it came
    };

    // A shared image's file here.
    struct ImageFile {
        enum class State {
            Missing,
            Fetching,
            Done,
            Failed
        };
        State state = State::Missing;
        QString path;  // once Done
        qint64 done = 0;
        qint64 total = 0;
        QString error;
    };

    // What Share sends (the Render Queue's Share, docs/done/PEERS.md §10.1).
    struct ShareRequest {
        usdcc::peers::Room* room = nullptr;
        usdcc::peers::PeerId to;  // empty: everyone in the room
        QString caption;
        QImage preview;           // as it should look: through the view transform
        QString previewName;      // "shot010_0012.jpg"
        QString original;         // a file offered with it; empty: the preview only
        QString sharedPath;       // shown as where the original is, for a file on a shared drive
    };

    // Whether someone is around (docs/done/PEERS.md §10.1): from `presence`.
    enum class Status {
        Active,
        Away,
        DoNotDisturb
    };

    // `window` may be null (tests): then no toasts, no status bar and no idle watch.
    PeersController(std::unique_ptr<usdcc::peers::Peers> peers, MainWindow* window, Hooks hooks,
                    QObject* parent = nullptr);
    ~PeersController() override;

    usdcc::peers::Peers* peers() const { return m_peers.get(); }
    const Hooks& hooks() const { return m_hooks; }

    struct HostRequest {
        QString name;
        usdcc::peers::Admission admission = usdcc::peers::Admission::Ask;
        QString password;
        // On every network address; off, on 127.0.0.1 only (tests: no firewall question).
        bool onNetwork = true;
        // The Peers panel hosts chat rooms; the Swarm panel render queues.
        usdcc::peers::RoomType type = usdcc::peers::RoomType::Chat;
        // Through a relay of Settings > Peers: on the loopback, members coming through it.
        bool throughRelay = false;
        // Which one, by name (peerRelays()); empty: the first.
        QString relay;
    };
    // On every network address (Windows asks whether to let it through, the first
    // time), on the port of Settings > Peers or any free one.
    usdcc::peers::Room* host(const HostRequest& request, QString* error = nullptr);
    usdcc::peers::Room* join(const usdcc::peers::FoundRoom& room, const QString& password = {});
    // A usdcc:// link, or "host:port" to ask the host.
    // `type`: the kind of room expected (a link to another kind is left with a toast).
    usdcc::peers::Room* joinLinkOrAddress(const QString& text, const QString& password, QString* error = nullptr,
                                          usdcc::peers::RoomType type = usdcc::peers::RoomType::Chat);
    // The chat rooms: what the Peers panel shows.
    QList<usdcc::peers::Room*> chatRooms() const;

    // Rooms joined at start (Settings > Peers, docs/done/PEERS.md §5.3): joined now, and joined
    // again after a lost connection, until the user leaves one. A room joined by a link can be
    // added or taken off from the Peers panel.
    QStringList startLinks() const;
    void joinStartRooms();
    // The usdcc:// link a room was joined with; empty for one joined otherwise.
    QString linkOf(usdcc::peers::Room* room) const { return m_links.value(room); }
    bool joinsAtStart(usdcc::peers::Room* room) const;
    void setJoinsAtStart(usdcc::peers::Room* room, bool on);
    // The recent notifications in a room, oldest first.
    QList<ChatLine> notifications(usdcc::peers::Room* room) const;

    // A conversation: the room's, with `with` empty, or a private one with that person.
    QList<ChatLine> chat(usdcc::peers::Room* room, const usdcc::peers::PeerId& with = {}) const;
    void say(usdcc::peers::Room* room, const QString& text);
    // Shares an image in a chat room, or with one person there: the chat line goes out at
    // once, the files when each member asks for them. False, with `error`, when it can't.
    bool shareImage(const ShareRequest& request, QString* error = nullptr);
    ImageFile imageFile(const QString& hash) const;
    // Asks the sender for a shared image's file. Only on the receiver's word: nothing is
    // fetched by itself (docs/done/PEERS.md §10.1).
    void fetchImage(usdcc::peers::Room* room, const QString& hash);
    // The receiver's answer to a shared image, by its preview's hash: the preview, and the
    // original too with `original`; or no.
    void acceptImage(usdcc::peers::Room* room, const QString& preview, bool original);
    void declineImage(const QString& preview);
    bool isAccepted(const QString& preview) const { return m_accepted.contains(preview); }
    bool isDeclined(const QString& preview) const { return m_declined.contains(preview); }
    // Whether Accept is asked at all (Settings > Peers > Accept shared images).
    static bool acceptsImages();
    // The sender's: whether an image of this instance's is still offered, and taking it back.
    bool isSharing(const QString& preview) const { return m_offers.contains(preview); }
    void stopSharing(const QString& preview);
    // Where received images are, and emptying it (Settings > Peers > Clear Received Images).
    static QString receivedImagesFolder();
    void clearReceivedImages();

    // Sealed for that person alone (Channel::sendPrivate()); shown here at once. False if
    // they can't be messaged privately.
    bool sayTo(usdcc::peers::Room* room, const usdcc::peers::PeerId& with, const QString& text);
    // Log messages, to everyone in the room or privately to one person.
    bool shareLog(usdcc::peers::Room* room, const usdcc::peers::PeerId& with, QList<SharedLogRecord> records);
    // The Log panel's Share submenu: each chat room, and in it everyone or one person.
    void fillShareMenu(QMenu* menu, const QList<SharedLogRecord>& records);

    // Private conversations in a room, the people they are with (who may have left).
    QList<usdcc::peers::Peer> conversations(usdcc::peers::Room* room) const;
    // Someone can be messaged privately: in the room, not a guest, and with a key.
    bool canMessage(usdcc::peers::Room* room, const usdcc::peers::Peer& peer) const;
    void openConversation(usdcc::peers::Room* room, const usdcc::peers::Peer& peer);
    void closeConversation(usdcc::peers::Room* room, const usdcc::peers::PeerId& with);
    int unread(usdcc::peers::Room* room, const usdcc::peers::PeerId& with) const;
    void markRead(usdcc::peers::Room* room, const usdcc::peers::PeerId& with);

    // What a peer has open, and whether they are around, from `presence`.
    QString stageOf(usdcc::peers::Room* room, const usdcc::peers::Peer& peer) const;
    Status statusOf(usdcc::peers::Room* room, const usdcc::peers::Peer& peer) const;
    Status status() const;
    // Chosen by the user: no chat toasts, and the others see it. Kept in usdcc.ini.
    bool isDoNotDisturb() const;
    void setDoNotDisturb(bool on);
    // No input for a while, or the window minimized (the idle watch says so).
    bool isAway() const { return m_away; }
    void setAway(bool away);

    // This instance is writing in a conversation: the others in it see "… is typing".
    // Called on every change; sent at most every few seconds. stoppedTyping() on sending.
    void typing(usdcc::peers::Room* room, const usdcc::peers::PeerId& with);
    void stoppedTyping(usdcc::peers::Room* room, const usdcc::peers::PeerId& with);
    // Who is writing in a conversation now, besides this instance.
    QList<usdcc::peers::Peer> typingIn(usdcc::peers::Room* room, const usdcc::peers::PeerId& with) const;

    // Muted rooms and people get no toasts (docs/done/PEERS.md §10.2).
    bool isMuted(usdcc::peers::Room* room) const;
    void setMuted(usdcc::peers::Room* room, bool muted);
    bool isMuted(const usdcc::peers::Peer& peer) const;
    void setMuted(const usdcc::peers::Peer& peer, bool muted);
    // "Always allow": never asked about again, in any room this instance hosts.
    void trust(const usdcc::peers::Peer& peer);

    // The panel shows: the network is asked for rooms only now (§5.2), and chat
    // messages don't need toasts.
    void setPanelShown(bool shown);
    // The Swarm panel looks for render queues on the network as the Peers panel does for rooms.
    void setSwarmShown(bool shown);
    // Tells every room what this instance has open now, and whether it is around.
    void updatePresence();
    // Opens the panel (from a toast or the status bar).
    std::function<void()> showPanel;
    // Opens it on a conversation (from a private message's toast).
    std::function<void(usdcc::peers::Room* room, const usdcc::peers::PeerId& with)> showConversation;

    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    void roomsChanged();
    // `with`: empty for the room's chat, else the person of a private one.
    void chatAdded(usdcc::peers::Room* room, const QString& with, const usdcc::ui::PeersController::ChatLine& line);
    void chatReset(usdcc::peers::Room* room);
    void peopleChanged(usdcc::peers::Room* room);
    // The host gave it another name (Room::renamed).
    void roomRenamed(usdcc::peers::Room* room);
    // A private conversation was opened or closed, or its unread count changed.
    void conversationsChanged(usdcc::peers::Room* room);
    void typingChanged(usdcc::peers::Room* room, const QString& with);
    // This instance's own status (do not disturb, away).
    void statusChanged();
    // A relay answered or is being asked, or the relays are others now (relayState()).
    void relayStatusChanged();
    // A shared image's file arrived, is on its way, or failed.
    void imageChanged(const QString& hash);
    // Send to…: something came (waiting for an answer), or was opened or declined.
    void itemOffered(const usdcc::ui::PeersController::ReceivedItem& item);
    void itemOpened(const usdcc::ui::PeersController::ReceivedItem& item);
    // Send to…, the sender's: how a transfer to someone ended (`error` empty: it arrived).
    void itemSent(const QString& title, const usdcc::peers::Peer& to, const QString& error);

private:
    struct Conversation {
        usdcc::peers::Peer with;
        QList<ChatLine> lines;
        int unread = 0;
    };
    struct Typist {
        usdcc::peers::Room* room;
        QString with;  // The conversation, as this instance sees it
        usdcc::peers::Peer peer;
        QDateTime until;
    };

    void adopt(usdcc::peers::Room* room);
    void addLine(usdcc::peers::Room* room, const ChatLine& line);
    void addPrivateLine(usdcc::peers::Room* room, const usdcc::peers::Peer& with, const ChatLine& line);
    Conversation* conversation(usdcc::peers::Room* room, const usdcc::peers::PeerId& with);
    void onChat(usdcc::peers::Room* room, const usdcc::peers::Message& message);
    void onTyping(usdcc::peers::Room* room, const usdcc::peers::Message& message);
    void onNotify(usdcc::peers::Room* room, const usdcc::peers::Message& message);
    void toastNotification(usdcc::peers::Room* room, const usdcc::peers::Peer& from, const Notification& notification);
    usdcc::peers::Room* joinStartLink(const QString& link);
    void openSendInbox(usdcc::peers::Room* room);
    void onItem(usdcc::peers::Room* room, const usdcc::peers::Message& message);
    void openItem(const QString& id);
    void rejoinLater(const QString& link);
    void toastChat(usdcc::peers::Room* room, const usdcc::peers::Peer& from, const QString& text, bool privately,
                   const std::optional<ChatImage>& image = std::nullopt);
    void expireTypists();
    // Asks one relay, in place of a check of it that is under way.
    void askRelay(const QString& url, const QString& token);
    // Forgets what relays that are no longer in the settings said.
    void forgetRelays();
    void announceRelayStatus();
    void askHost(usdcc::peers::JoinRequest* request, usdcc::peers::Room* room);
    void updateStatus();
    void openImageInbox(usdcc::peers::Room* room);
    void onImageLine(usdcc::peers::Room* room, const ChatLine& line);
    void onFetch(usdcc::peers::Room* room, const usdcc::peers::Message& message);
    void watchTransfer(usdcc::peers::Transfer* transfer, const QString& hash);
    QStringList storedList(const QString& key) const;
    void storeList(const QString& key, const QStringList& list) const;

    std::unique_ptr<usdcc::peers::Peers> m_peers;
    QPointer<MainWindow> m_window;
    Hooks m_hooks;
    QHash<usdcc::peers::Room*, QList<ChatLine>> m_chat;
    QHash<usdcc::peers::Room*, QList<Conversation>> m_private;
    QList<Typist> m_typists;
    QHash<QString, QDateTime> m_typingSent;  // room/with -> when this instance last said it was typing
    QTimer* m_typingTimer = nullptr;
    QTimer* m_relayCheckTimer = nullptr;  // Waits for the relays' settings to stop changing
    // What a relay said, by its URL and token, so another name keeps it and another token
    // doesn't.
    struct RelayAnswer {
        RelayState state = RelayState::Unknown;
        QString text;
        QPointer<usdcc::peers::RelayCheck> check;  // The one under way, if any
    };
    QHash<QString, RelayAnswer> m_relayAnswers;
    RelayAnswer m_noRelay;  // What Test Relays says without one
    QTimer* m_idleTimer = nullptr;
    QDateTime m_lastInput;
    bool m_away = false;
    // Shared images: what this instance offers, by bundle hash, and what it expects.
    struct Offer {
        QPointer<usdcc::peers::Room> room;
        usdcc::peers::PeerId to;  // empty: anyone in the room
        std::shared_ptr<usdcc::peers::TransferManifest> manifest;
        QString path;  // the file here
        QDateTime expires;
        QString original;  // a preview's original, taken back with it
    };
    QHash<QString, Offer> m_offers;
    struct Expected {
        QPointer<usdcc::peers::Room> room;
        usdcc::peers::PeerId from;
        QString name;
        qint64 bytes = 0;
    };
    QHash<QString, Expected> m_expected;
    QHash<QString, ImageFile> m_images;
    QHash<QString, QString> m_originals;  // a preview's original
    QSet<QString> m_accepted;  // preview hashes the receiver said yes to
    QSet<QString> m_declined;
    // Image lines a minute from each sender, so one can't flood the chat (by peer id).
    QHash<QString, QList<QDateTime>> m_imageTimes;
    QHash<QString, QDateTime> m_floodNoted;
    QHash<usdcc::peers::Room*, usdcc::peers::TransferInbox*> m_imageInboxes;
    QToolButton* m_status = nullptr;
    // Rooms joined by a usdcc:// link, and what they were joined with.
    QHash<usdcc::peers::Room*, QString> m_links;
    // Rooms joined at start, by link: the room now, and how long until the next try.
    struct StartRoom {
        QPointer<usdcc::peers::Room> room;
        int retryMs = 0;
        bool left = false;  // The user left it: not joined again until usdcc starts again
        bool pending = false;
    };
    QHash<QString, StartRoom> m_startRooms;
    // The toast of a notification that is up, by room, sender and the notification's id.
    QHash<QString, int> m_notificationToasts;
    // Send to…: what was offered to this instance, by item id; the receivers by kind; and
    // the answer an inbox waits for, by item id.
    QHash<QString, ReceivedItem> m_items;
    QHash<QString, int> m_itemToasts;
    QHash<QString, bool> m_itemAnswers;  // Answered before the files' offer came
    QHash<QString, std::function<void(bool)>> m_itemQuestions;
    struct Receiver {
        QString action;
        std::function<void(const ReceivedItem&)> open;
    };
    QHash<QString, Receiver> m_receivers;
    QHash<usdcc::peers::Room*, usdcc::peers::TransferInbox*> m_sendInboxes;
    bool m_panelShown = false;
    bool m_swarmShown = false;
};

// The Profile of this instance: the name and color from Settings > Peers, and
// "usdcc <version>". Its key comes from peersIdentity(), when first needed.
USDCC_UI_API usdcc::peers::Profile peersProfile();
// This profile's key, from the credential store, made on first use; one for this run
// only if it can't be stored.
USDCC_UI_API usdcc::peers::Identity peersIdentity();
// <AppLocalData>/peers/rooms: this machine's rooms (docs/done/PEERS.md §5.1).
USDCC_UI_API QString peersRoomsFolder();

}  // namespace usdcc::ui
