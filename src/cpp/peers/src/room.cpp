#include "usdcc/peers/room.h"

#include "usdcc/peers/channel.h"
#include "usdcc/peers/state.h"

#include "log.h"
#include "page_server.h"
#include "relay_bridge.h"
#include "room_private.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QWebSocket>
#include <QtEndian>

#include <algorithm>

namespace usdcc::peers {

namespace {

constexpr qint64 kHandshakeFrameBytes = 64 * 1024;
constexpr qint64 kSealedOverhead = 17;  // A sealed message is a frame and 17 bytes more
constexpr int kNameLength = 64;
constexpr int kCloseGraceMs = 2000;
const QByteArray kHostProof = "usdcc-peers-1 host";
const QByteArray kPeerProof = "usdcc-peers-1 peer";

QString randomSecret() {
    return QString::fromLatin1(
        randomBytes(16).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString b64(const QByteArray& data) {
    return QString::fromLatin1(data.toBase64());
}

QByteArray unb64(const QJsonValue& value) {
    return QByteArray::fromBase64(value.toString().toLatin1());
}

// Compared without stopping at the first difference, so the time taken doesn't tell
// how much of a guess was right.
bool sameSecret(const QString& given, const QString& secret) {
    const QByteArray a = given.toUtf8();
    const QByteArray b = secret.toUtf8();
    if (b.isEmpty() || a.size() != b.size()) {
        return false;
    }
    unsigned char difference = 0;
    for (qsizetype i = 0; i < a.size(); ++i) {
        difference |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return difference == 0;
}

Message control(const QString& type, const QJsonObject& body) {
    Message message;
    message.channel = QLatin1String(kRoomChannel);
    message.type = type;
    message.body = body;
    return message;
}

QString latestKey(const Message& message) {
    return message.channel + u'\n' + message.type + u'\n' + message.from + u'\n' + message.to;
}

QString cleanName(const QString& name, const QString& fallback) {
    QString result = name.simplified().left(kNameLength);
    return result.isEmpty() ? fallback : result;
}

QString cleanColor(const QString& color) {
    static const QRegularExpression pattern(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    return pattern.match(color).hasMatch() ? color.toLower() : QString();
}

qint64 jsonSize(const QJsonValue& value) {
    return QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).size();
}

qint64 qtLimit(const Limits& limits) {
    return std::max<qint64>(16 * 1024 * 1024, 2 * limits.maxFrameBytes);
}

// What Qt buffers of one incoming message. Once welcomed, Qt's limit only guards memory,
// well above ours; the limits of docs/done/PEERS.md §7.4 are checked on whole messages in
// onMemberData(). When Qt's trips, it closes, and accept() cuts the connection then.
void setSocketLimit(QWebSocket* socket, qint64 bytes) {
    socket->setMaxAllowedIncomingFrameSize(quint64(bytes));
    socket->setMaxAllowedIncomingMessageSize(quint64(bytes));
}

QString firstNetworkAddress() {
    for (const QHostAddress& candidate : QNetworkInterface::allAddresses()) {
        if (!candidate.isLoopback() && candidate.protocol() == QAbstractSocket::IPv4Protocol &&
            !candidate.isLinkLocal()) {
            return candidate.toString();
        }
    }
    return QStringLiteral("127.0.0.1");
}

}  // namespace

QJsonObject peerJson(const Peer& peer) {
    QJsonObject result{{QStringLiteral("id"), peer.id},
                       {QStringLiteral("name"), peer.name},
                       {QStringLiteral("kind"), kindName(peer.kind)}};
    if (!peer.fingerprint.isEmpty()) {
        result.insert(QStringLiteral("fingerprint"), peer.fingerprint);
        result.insert(QStringLiteral("instance"), peer.instance);
    }
    if (!peer.publicKey.isEmpty()) {
        result.insert(QStringLiteral("key"), QString::fromLatin1(peer.publicKey.toBase64()));
    }
    if (!peer.color.isEmpty()) {
        result.insert(QStringLiteral("color"), peer.color);
    }
    if (!peer.app.isEmpty()) {
        result.insert(QStringLiteral("app"), peer.app);
    }
    return result;
}

Peer peerFromJson(const QJsonObject& object) {
    Peer peer;
    peer.id = object.value(QLatin1String("id")).toString();
    peer.name = object.value(QLatin1String("name")).toString();
    const QString kind = object.value(QLatin1String("kind")).toString();
    peer.kind = kind == u"host" ? Peer::Kind::Host : kind == u"guest" ? Peer::Kind::Guest
                                                                      : Peer::Kind::Peer;
    peer.fingerprint = object.value(QLatin1String("fingerprint")).toString();
    // One fingerprintOf() makes (lowercase base32), or none: it names folders.
    if (!std::all_of(peer.fingerprint.cbegin(), peer.fingerprint.cend(), [](QChar c) {
            return (c >= u'a' && c <= u'z') || (c >= u'2' && c <= u'7');
        })) {
        peer.fingerprint.clear();
    }
    peer.instance = object.value(QLatin1String("instance")).toString();
    peer.color = object.value(QLatin1String("color")).toString();
    peer.app = object.value(QLatin1String("app")).toString();
    // Only a key the fingerprint is of: the host can't hand out a key of its own under
    // someone's name without changing the fingerprint everyone sees.
    const QByteArray key = QByteArray::fromBase64(object.value(QLatin1String("key")).toString().toLatin1());
    if (!key.isEmpty() && !peer.fingerprint.isEmpty() && fingerprintOf(key) == peer.fingerprint) {
        peer.publicKey = key;
    }
    return peer;
}

QString deliveryName(Delivery delivery) {
    switch (delivery) {
        case Delivery::Ordered:
            return QStringLiteral("ordered");
        case Delivery::LatestOnly:
            return QStringLiteral("latest");
        case Delivery::Direct:
            return QStringLiteral("direct");
    }
    return {};
}

QString makeJoinLink(const JoinLink& link) {
    QUrlQuery fragment;
    fragment.addQueryItem(QStringLiteral("k"), link.fingerprint);
    fragment.addQueryItem(QStringLiteral("s"), link.secret);
    if (!link.relay.isEmpty()) {
        return QStringLiteral("usdcc://join?relay=") +
               QString::fromLatin1(QUrl::toPercentEncoding(link.relay, ":/")) + u'#' +
               fragment.toString(QUrl::FullyEncoded);
    }
    return QStringLiteral("usdcc://join/") + link.address + u'#' + fragment.toString(QUrl::FullyEncoded);
}

std::optional<JoinLink> parseJoinLink(const QString& text) {
    const QString trimmed = text.trimmed();
    const qsizetype hash = trimmed.indexOf(u'#');
    // A room on a relay: usdcc://join?relay=wss://relay.example/r/<room>#k=…&s=…
    const QString relayPrefix = QStringLiteral("usdcc://join?");
    if (trimmed.startsWith(relayPrefix, Qt::CaseInsensitive)) {
        JoinLink link;
        const QUrlQuery query(trimmed.mid(relayPrefix.size(), hash < 0 ? -1 : hash - relayPrefix.size()));
        link.relay = query.queryItemValue(QStringLiteral("relay"), QUrl::FullyDecoded);
        if (hash >= 0) {
            const QUrlQuery fragment(trimmed.mid(hash + 1));
            link.fingerprint = fragment.queryItemValue(QStringLiteral("k"), QUrl::FullyDecoded);
            link.secret = fragment.queryItemValue(QStringLiteral("s"), QUrl::FullyDecoded);
        }
        const QUrl url(link.relay);
        if (!url.isValid() || (url.scheme() != u"ws" && url.scheme() != u"wss") || url.host().isEmpty()) {
            return std::nullopt;
        }
        return link;
    }
    const QString prefix = QStringLiteral("usdcc://join/");
    if (!trimmed.startsWith(prefix, Qt::CaseInsensitive)) {
        return std::nullopt;
    }
    JoinLink link;
    link.address = trimmed.mid(prefix.size(), hash < 0 ? -1 : hash - prefix.size());
    if (link.address.endsWith(u'/')) {
        link.address.chop(1);
    }
    if (hash >= 0) {
        const QUrlQuery fragment(trimmed.mid(hash + 1));
        link.fingerprint = fragment.queryItemValue(QStringLiteral("k"), QUrl::FullyDecoded);
        link.secret = fragment.queryItemValue(QStringLiteral("s"), QUrl::FullyDecoded);
    }
    const qsizetype colon = link.address.lastIndexOf(u':');
    bool portOk = false;
    if (colon > 0) {
        link.address.mid(colon + 1).toUShort(&portOk);
    }
    if (!portOk) {
        return std::nullopt;
    }
    return link;
}

// --- JoinRequest -----------------------------------------------------------------

JoinRequest::JoinRequest(Room* room, const Peer& peer) : QObject(room), m_room(room), m_peer(peer) {}

void JoinRequest::allow() {
    if (!m_settled) {
        m_room->d->settle(this, true, {});
    }
}

void JoinRequest::deny(const QString& reason) {
    if (!m_settled) {
        m_room->d->settle(this, false, reason);
    }
}

// --- Room ------------------------------------------------------------------------

Room::Room(QObject* parent) : QObject(parent), d(std::make_unique<Impl>(this)) {}

Room::~Room() {
    d->shutdown();
    // Before d goes: their destructors look for their room's lists.
    const QList<Channel*> channels = d->channels.values();
    d->channels.clear();
    qDeleteAll(channels);
}

namespace {

Profile completed(Profile profile, const QString& fallbackName) {
    if (!profile.identity.isValid()) {
        profile.identity = Identity::generate();
    }
    if (profile.instance.isEmpty()) {
        profile.instance = randomId(6);
    }
    profile.name = cleanName(profile.name, fallbackName);
    profile.color = cleanColor(profile.color);
    return profile;
}

Peer peerOf(const Profile& profile, Peer::Kind kind) {
    const QString fingerprint = profile.identity.fingerprint();
    return {fingerprint + u'-' + profile.instance,
            profile.name,
            kind,
            fingerprint,
            profile.instance,
            profile.color,
            profile.app,
            profile.identity.publicKey()};
}

}  // namespace

Room* Room::host(const HostOptions& options, QObject* parent, QString* error) {
    auto* room = new Room(parent);
    Impl& d = *room->d;
    d.isHost = true;
    d.options = options;
    d.name = options.name;
    d.type = options.type;
    d.profile = completed(options.profile, QStringLiteral("Host"));
    d.secret = options.secret.isEmpty() ? randomSecret() : options.secret;
    d.guestSecret = options.guests ? randomSecret() : QString();
    d.me = peerOf(d.profile, Peer::Kind::Host);
    d.host = d.me;
    d.roomEpoch = 1;
    d.roomKey = randomBytes(32);
    d.guestEpoch = 1;
    d.guestKey = randomBytes(32);
    for (const QString& fingerprint : options.trustedFingerprints) {
        d.admitted.insert(fingerprint);
    }
    if (options.relay.isValid()) {
        // Members come through the relay, to this port on the loopback (relay_bridge.h).
        d.options.address = QHostAddress(QHostAddress::LocalHost);
    }
    if (!d.listen(error)) {
        delete room;
        return nullptr;
    }
    if (options.relay.isValid()) {
        d.relay = new RelayBridge(options.relay, options.relayToken, d.tcp->serverPort(), room);
        d.relay->setRoomId(options.relayRoom);
        if (options.guests && !options.pageDirectory.isEmpty()) {
            // The relay serves the guests' page (docs/done/PEERS.md §6.1). Only a feature's own
            // page: through a relay a page has to encrypt, and the built-in one doesn't.
            const QString folder = options.pageDirectory;
            d.relay->setPageFiles([folder] {
                RelayBridge::PageFiles files;
                static const QRegularExpression plainName(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*$"));
                const QFileInfoList entries = QDir(folder).entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
                for (const QFileInfo& entry : entries) {
                    QFile file(entry.filePath());
                    if (plainName.match(entry.fileName()).hasMatch() && file.open(QIODevice::ReadOnly)) {
                        files.append({entry.fileName(), file.readAll()});
                    }
                }
                return files;
            });
        }
        QObject::connect(d.relay, &RelayBridge::ready, room, [room] { Q_EMIT room->relayReady(); });
        QObject::connect(d.relay, &RelayBridge::failed, room,
                         [room](const QString& reason, bool) { Q_EMIT room->relayFailed(reason); });
        d.relay->start();
    }
    d.state = State::Open;
    d.pingTimer = new QTimer(room);
    d.pingTimer->setInterval(std::max(100, std::min({options.limits.pingIntervalMs, options.limits.helloTimeoutMs,
                                                     options.limits.reconnectGraceMs})));
    QObject::connect(d.pingTimer, &QTimer::timeout, room, [&d] { d.hostTick(); });
    d.pingTimer->start();
    qCInfo(lcPeers).noquote() << "Hosting" << roomTypeName(d.type) << "room" << d.name << "on" << options.address.toString() << "port"
                              << d.tcp->serverPort() << "admission" << admissionName(options.admission)
                              << (options.guests ? "with guests" : "without guests");
    return room;
}

Room* Room::join(const QString& address, const JoinOptions& options, QObject* parent) {
    auto* room = new Room(parent);
    Impl& d = *room->d;
    d.joinOptions = options;
    d.type = options.type;
    d.hostAddress = address;
    d.profile = completed(options.profile, QStringLiteral("Peer"));
    d.socket = new QWebSocket(options.origin, QWebSocketProtocol::VersionLatest, room);
    d.queue = std::make_unique<SendQueue>(d.socket);
    d.queue->setOpen(false);
    d.queue->setSealer([&d](const QByteArray& plain) { return d.tx.seal(plain); });
    QWebSocket* socket = d.socket;
    QObject::connect(socket, &QWebSocket::connected, room, [&d] {
        d.heard.start();
        d.kx = kxKeyPair();
        d.challenged = false;
        d.socket->sendBinaryMessage(encodeFrame(control(
            QStringLiteral("hello"), {{QStringLiteral("protocol"), kProtocolVersion}, {QStringLiteral("eph"), b64(d.kx.publicKey)}})));
    });
    QObject::connect(socket, &QWebSocket::binaryMessageReceived, room,
                     [&d](const QByteArray& data) { d.onHostData(data, false); });
    QObject::connect(socket, &QWebSocket::textMessageReceived, room,
                     [&d](const QString& text) { d.onHostData(text.toUtf8(), true); });
    QObject::connect(socket, &QWebSocket::bytesWritten, room, [&d] { d.queue->pump(); });
    QObject::connect(socket, &QWebSocket::pong, room, [&d] { d.heard.restart(); });
    QObject::connect(socket, &QWebSocket::disconnected, room, [&d] { d.onDisconnected(); });
    QObject::connect(socket, &QWebSocket::errorOccurred, room, [&d](QAbstractSocket::SocketError) {
        // Before the first welcome, nothing else will end it: a refused connection
        // emits no disconnected().
        if (d.state == State::Connecting && !d.everOpen) {
            if (d.endReason.isEmpty()) {
                d.endReason = QStringLiteral("Couldn't reach the room: %1").arg(d.socket->errorString());
            }
            d.finish(d.endReason);
        } else if (d.state == State::Reconnecting) {
            d.onDisconnected();  // A refused retry emits no disconnected() either
        }
    });
    d.pingTimer = new QTimer(room);
    d.pingTimer->setInterval(std::max(100, options.pingIntervalMs));
    QObject::connect(d.pingTimer, &QTimer::timeout, room, [&d] { d.joinerTick(); });
    d.pingTimer->start();
    // From the event loop: a connection refused at once would otherwise close the
    // room before the caller could connect to closed().
    QTimer::singleShot(0, room, [&d] { d.connectToHost(); });
    return room;
}

Room::State Room::state() const {
    return d->state;
}

bool Room::isHost() const {
    return d->isHost;
}

QString Room::name() const {
    return d->name;
}

RoomType Room::type() const {
    return d->type;
}

QStringList Room::channelNames() const {
    return d->channels.keys();
}

QStringList Room::stateNames() const {
    return d->maps.keys();
}

QStringList Room::peerStateNames() const {
    return d->peerStates.keys();
}

Peer Room::me() const {
    return d->me;
}

Peer Room::hostPeer() const {
    return d->host;
}

QList<Peer> Room::peers() const {
    if (!d->isHost) {
        return d->joinedPeers;
    }
    QList<Peer> result{d->me};
    for (const Member* member : d->welcomedMembers(true)) {
        result.append(member->peer);
    }
    return result;
}

Peer Room::peer(const PeerId& id) const {
    for (const Peer& peer : peers()) {
        if (peer.id == id) {
            return peer;
        }
    }
    return {};
}

QString Room::address() const {
    if (d->isHost) {
        return QStringLiteral("127.0.0.1:%1").arg(port());
    }
    return d->hostAddress;
}

Channel* Room::channel(const QString& name, Delivery delivery) {
    if (Channel* existing = d->channels.value(name)) {
        if (existing->delivery() != delivery) {
            qCWarning(lcPeers).noquote() << "Channel" << name << "is already open with another delivery";
        }
        return existing;
    }
    if (!isValidChannelName(name)) {
        qCWarning(lcPeers).noquote() << "Not a channel name:" << name;
        return nullptr;
    }
    auto* channel = new Channel(this, name, delivery);
    d->channels.insert(name, channel);
    return channel;
}

Channel* Room::findChannel(const QString& name) const {
    return d->channels.value(name);
}

StateMap* Room::state(const QString& name) {
    if (StateMap* existing = d->maps.value(name)) {
        return existing;
    }
    if (!isValidChannelName(name)) {
        return nullptr;
    }
    auto* map = new StateMap(this, name);
    d->maps.insert(name, map);
    return map;
}

PeerState* Room::peerState(const QString& name) {
    if (PeerState* existing = d->peerStates.value(name)) {
        return existing;
    }
    if (!isValidChannelName(name)) {
        return nullptr;
    }
    auto* state = new PeerState(this, name);
    d->peerStates.insert(name, state);
    return state;
}

bool Room::rename(const QString& name) {
    const QString cleaned = name.simplified().left(kNameLength);
    if (!d->isHost || cleaned.isEmpty() || d->state == State::Closed) {
        return false;
    }
    if (cleaned == d->name) {
        return true;
    }
    qCInfo(lcPeers).noquote() << "Renaming room" << d->name << "to" << cleaned;
    d->name = cleaned;
    d->broadcast(control(QStringLiteral("renamed"), {{QStringLiteral("name"), cleaned}}), true, {}, nullptr, {});
    Q_EMIT renamed(cleaned);
    return true;
}

void Room::close(const QString& reason) {
    if (d->state == State::Closed) {
        return;
    }
    const QString why = reason.isEmpty() ? (d->isHost ? QStringLiteral("The host closed the room")
                                                      : QStringLiteral("Left the room"))
                                         : reason;
    if (d->isHost) {
        qCInfo(lcPeers).noquote() << "Closing room" << d->name << "-" << why;
        d->closing = true;  // Members hear "closed", not each other leave
        std::vector<Member*> all;
        for (const auto& member : d->members) {
            all.push_back(member.get());
        }
        for (Member* member : all) {
            if (member->phase == Member::Phase::Welcomed && !member->away) {
                d->dropMember(member, why, Impl::Drop::Close, QStringLiteral("closed"));
            } else {
                d->dropMember(member, why, Impl::Drop::Abort, {});
            }
        }
    } else if (d->socket) {
        d->ended = true;
        if (d->state == State::Open) {
            d->queue->push(encodeFrame(control(QStringLiteral("leave"), {{QStringLiteral("reason"), why}})), {}, true);
        }
        QObject::disconnect(d->socket, nullptr, this, nullptr);
        d->socket->close(QWebSocketProtocol::CloseCodeNormal, why);
    }
    d->finish(why);
}

quint16 Room::port() const {
    return d->tcp ? d->tcp->serverPort() : 0;
}

Admission Room::admission() const {
    return d->options.admission;
}

bool Room::hasPassword() const {
    return !d->options.password.isEmpty();
}

QString Room::secret() const {
    return d->secret;
}

QString Room::guestSecret() const {
    return d->guestSecret;
}

namespace {

QString linkHost(const QHostAddress& listening, const QString& address) {
    if (!address.isEmpty()) {
        return address;
    }
    if (listening.isLoopback()) {
        return QStringLiteral("127.0.0.1");
    }
    if (listening == QHostAddress::Any || listening == QHostAddress::AnyIPv4 || listening == QHostAddress::AnyIPv6) {
        return firstNetworkAddress();
    }
    return listening.toString();
}

}  // namespace

bool Room::isRelayed() const {
    return d->relay != nullptr;
}

bool Room::isOnRelay() const {
    return d->relay && d->relay->isReady();
}

QString Room::relayRoom() const {
    return isOnRelay() ? d->relay->roomId() : QString();
}

QString Room::link(const QString& address) const {
    if (!d->isHost) {
        return {};
    }
    if (d->relay) {
        if (!d->relay->isReady()) {
            return {};
        }
        JoinLink link;
        link.relay = d->relay->roomUrl();
        link.fingerprint = d->me.fingerprint;
        link.secret = d->secret;
        return makeJoinLink(link);
    }
    return makeJoinLink({linkHost(d->options.address, address) + u':' + QString::number(port()), d->me.fingerprint,
                         d->secret});
}

QUrl Room::guestLink(const QString& address) const {
    if (!d->isHost || d->guestSecret.isEmpty()) {
        return {};
    }
    if (d->relay) {
        // The relay's page, once it has the room; `k` makes the page check that it reached
        // this host, and encrypt (docs/done/PEERS.md §6.1).
        if (!d->relay->isReady() || d->options.pageDirectory.isEmpty()) {
            return {};
        }
        QUrl url = d->relay->pageUrl();
        url.setFragment(QStringLiteral("s=") + d->guestSecret + QStringLiteral("&k=") + d->me.fingerprint);
        return url;
    }
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(linkHost(d->options.address, address));
    url.setPort(port());
    url.setPath(QStringLiteral("/"));
    url.setFragment(QStringLiteral("s=") + d->guestSecret);
    return url;
}

void Room::remove(const PeerId& id, const QString& reason) {
    if (!d->isHost) {
        return;
    }
    if (Member* member = d->welcomedMember(id)) {
        const QString why = reason.isEmpty() ? QStringLiteral("Removed by the host") : reason;
        qCInfo(lcPeers).noquote() << "Removing" << member->peer.name << member->peer.id << "-" << why;
        if (member->away) {
            d->leave(member, why);
        } else {
            d->dropMember(member, why, Impl::Drop::Close, QStringLiteral("removed"));
        }
    }
}

void Room::trust(const QString& fingerprint) {
    d->admitted.insert(fingerprint);
}

qint64 Room::queuedBytes(const PeerId& id) const {
    if (!d->isHost) {
        return d->queue ? d->queue->queuedBytes() : 0;  // Everything goes through the host
    }
    const Member* member = d->welcomedMember(id);
    return member && member->queue ? member->queue->queuedBytes() : 0;
}

// --- The host: connections and the handshake -------------------------------------

bool Room::Impl::listen(QString* error) {
    tcp = new QTcpServer(q);
    if (!tcp->listen(options.address, options.port)) {
        if (error) {
            *error = QStringLiteral("Couldn't listen on %1 port %2: %3")
                         .arg(options.address.toString())
                         .arg(options.port)
                         .arg(tcp->errorString());
        }
        return false;
    }
    http = new PageServer(q);
    http->guests = options.guests;
    http->page = options.page;
    http->pageDirectory = options.pageDirectory;
    http->allowedOrigins = options.allowedOrigins;
    http->maxPendingRequests = options.limits.maxPendingRequests;
    if (options.relay.isValid() && options.guests) {
        // Pages the relay serves come through the bridge with the relay's origin.
        const QString origin = RelayBridge::originOf(options.relay);
        if (!http->allowedOrigins.contains(origin, Qt::CaseInsensitive)) {
            http->allowedOrigins.append(origin);
        }
    }
    http->onWebSocket = [this](QWebSocket* memberSocket) { accept(memberSocket); };
    http->bind(tcp);
    return true;
}

void Room::Impl::accept(QWebSocket* memberSocket) {
    memberSocket->setParent(q);
    if (state != State::Open) {
        memberSocket->abort();
        memberSocket->deleteLater();
        return;
    }
    // Connections not yet welcomed are capped (Limits::maxPendingMembers): for one more, the
    // oldest still proving itself goes. If every one of them waits for the host's answer, the
    // new one is turned away instead, so someone being asked about isn't dropped.
    int pending = 0;
    Member* oldest = nullptr;
    for (const auto& existing : members) {
        if (existing->gone || existing->phase == Member::Phase::Welcomed) {
            continue;
        }
        ++pending;
        if (!oldest && existing->phase != Member::Phase::Asking) {
            oldest = existing.get();
        }
    }
    if (pending >= std::max(1, options.limits.maxPendingMembers)) {
        if (!pendingWarned.isValid() || pendingWarned.elapsed() > 5000) {
            pendingWarned.start();
            qCWarning(lcPeers).noquote() << "Room" << name << "has" << pending
                                         << "connections still joining; turning one away";
        }
        if (oldest) {
            dropMember(oldest, QStringLiteral("Too many connections still joining"), Drop::Abort, {});
        } else {
            memberSocket->abort();
            memberSocket->deleteLater();
            return;
        }
    }
    auto member = std::make_unique<Member>();
    Member* raw = member.get();
    member->socket = memberSocket;
    member->queue = std::make_unique<SendQueue>(memberSocket);
    member->queue->setSealer([raw](const QByteArray& plain) { return raw->tx.seal(plain); });
    member->browser = !memberSocket->origin().isEmpty();
    member->tokens = options.limits.messageBurst;
    member->refill.start();
    member->heard.start();
    // Until it is welcomed, Qt takes no message larger than a handshake's, so a connection
    // that hasn't proved anything can't make it buffer more (welcome() raises it).
    setSocketLimit(memberSocket, kHandshakeFrameBytes + kSealedOverhead);
    bySocket.insert(memberSocket, raw);
    members.push_back(std::move(member));

    QObject::connect(memberSocket, &QWebSocket::binaryMessageReceived, q,
                     [this, memberSocket](const QByteArray& data) { onMemberData(memberSocket, data, false); });
    QObject::connect(memberSocket, &QWebSocket::textMessageReceived, q,
                     [this, memberSocket](const QString& text) { onMemberData(memberSocket, text.toUtf8(), true); });
    QObject::connect(memberSocket, &QWebSocket::bytesWritten, q, [this, memberSocket] {
        if (Member* socketMember = bySocket.value(memberSocket); socketMember && socketMember->queue) {
            socketMember->queue->pump();
        }
    });
    QObject::connect(memberSocket, &QWebSocket::pong, q, [this, memberSocket] {
        if (Member* socketMember = bySocket.value(memberSocket)) {
            socketMember->heard.restart();
        }
    });
    QObject::connect(memberSocket, &QWebSocket::disconnected, q, [this, memberSocket] { onMemberDisconnected(memberSocket); });
    // Qt closing by itself (the member closed, or broke the protocol: a message over Qt's
    // limit) cuts the connection at once. Qt would otherwise read the rest of an oversized
    // frame as more frames, and close again for each with a timer of its own: a megabyte of
    // them stalls the host. (Closes of the room's own come after dropMember() disconnected
    // this.) The close frame is already sent when aboutToClose() comes. Once: abort() closes
    // the TCP socket, whose own aboutToClose() the QWebSocket passes on.
    QObject::connect(
        memberSocket, &QWebSocket::aboutToClose, q, [memberSocket] { memberSocket->abort(); }, Qt::SingleShotConnection);
}

void Room::Impl::onMemberData(QWebSocket* memberSocket, const QByteArray& data, bool text) {
    Member* member = bySocket.value(memberSocket);
    if (!member || member->gone) {
        return;
    }
    member->heard.restart();

    // The rate limit (docs/done/PEERS.md §7.4): a bucket that fills at the allowed rate.
    const Limits& limits = options.limits;
    member->tokens = std::min<double>(limits.messageBurst,
                                      member->tokens + member->refill.restart() * limits.messagesPerSecond / 1000.0);
    if (member->tokens < 1) {
        // Told, so that it doesn't come straight back.
        dropMember(member, QStringLiteral("Sent too many messages"), Drop::Close, QStringLiteral("removed"));
        return;
    }
    member->tokens -= 1;

    const qint64 limit = member->phase == Member::Phase::Welcomed ? options.limits.maxFrameBytes : kHandshakeFrameBytes;
    if (data.size() > limit + kSealedOverhead) {
        dropMember(member, QStringLiteral("Sent a message over the size limit"), Drop::Close, QStringLiteral("removed"));
        return;
    }

    QString error;
    std::optional<Frame> frame;
    if (member->encrypted) {
        // After the handshake, only what the connection's key sealed.
        std::optional<QByteArray> plain = text ? std::nullopt : member->rx.open(data);
        if (!plain) {
            dropMember(member,
                       QStringLiteral("Sent something that isn't sealed for this connection (%1 bytes)").arg(data.size()),
                       Drop::Abort, {});
            return;
        }
        frame = decodeFrame(*plain, &error);
    } else {
        frame = text ? decodeTextFrame(QString::fromUtf8(data), &error) : decodeFrame(data, &error);
    }
    if (!frame) {
        dropMember(member, QStringLiteral("Sent something that isn't a frame: %1").arg(error), Drop::Close,
                   QStringLiteral("removed"));
        return;
    }
    const Message& message = frame->message;
    const bool control = message.channel == QLatin1String(kRoomChannel);
    switch (member->phase) {
        case Member::Phase::Hello:
            if (control && message.type == u"hello") {
                onHello(member, message);
            } else {
                deny(member, QStringLiteral("The first message has to be hello"));
            }
            return;
        case Member::Phase::Auth:
            if (control && message.type == u"auth") {
                onAuth(member, message);
            } else {
                deny(member, QStringLiteral("Expected auth"));
            }
            return;
        case Member::Phase::Asking:
            return;  // Waiting for the host's answer
        case Member::Phase::Welcomed:
            break;
    }
    if (control) {
        onMemberControl(member, message);
        return;
    }
    route(message, frame->latest, member);
}

void Room::Impl::onMemberDisconnected(QWebSocket* memberSocket) {
    Member* member = bySocket.value(memberSocket);
    if (!member || member->gone) {
        return;
    }
    if (member->phase != Member::Phase::Welcomed) {
        dropMember(member, QStringLiteral("Went away while joining"), Drop::Abort, {});
        return;
    }
    if (!member->leaveReason.isEmpty()) {
        dropMember(member, member->leaveReason, Drop::Abort, {});
        return;
    }
    if (memberSocket->closeCode() == QWebSocketProtocol::CloseCodeTooMuchData) {
        dropMember(member, QStringLiteral("Sent a message over the size limit"), Drop::Abort, {});
        return;
    }
    // A peer may come back (docs/done/PEERS.md §7.4); a guest can't resume.
    if (member->peer.kind == Peer::Kind::Peer && options.limits.reconnectGraceMs > 0) {
        goAway(member);
    } else {
        dropMember(member, QStringLiteral("The connection was lost"), Drop::Abort, {});
    }
}

void Room::Impl::onHello(Member* member, const Message& message) {
    const int protocol = message.body.value(QLatin1String("protocol")).toInt(0);
    if (protocol != kProtocolVersion) {
        deny(member, QStringLiteral("This room speaks protocol %1, and this member protocol %2")
                         .arg(kProtocolVersion)
                         .arg(protocol));
        return;
    }
    const QByteArray eph = unb64(message.body.value(QLatin1String("eph")));
    if (eph.isEmpty()) {
        // A page on a plain link (docs/done/PEERS.md §6.1): unencrypted, and only ever a guest. Not
        // through a relay, which mustn't read what it forwards: there a page encrypts.
        if (relay) {
            deny(member, QStringLiteral("Through a relay, a page has to encrypt"));
            return;
        }
        if (!options.guests || !sameSecret(message.body.value(QLatin1String("secret")).toString(), guestSecret)) {
            deny(member, QStringLiteral("Wrong secret: the link isn't this room's"));
            return;
        }
        member->auth = message.body;
        admit(member, Peer::Kind::Guest);
        return;
    }
    // The handshake: our half for this connection, signed with the room's identity.
    const KxKeys keys = kxKeyPair();
    QByteArray receive, send;
    if (!kxSessionKeys(true, keys, eph, &receive, &send)) {
        deny(member, QStringLiteral("The handshake's key is no good"));
        return;
    }
    member->memberEph = eph;
    member->hostEph = keys.publicKey;
    const QByteArray proof = kHostProof + keys.publicKey + eph;
    sendTo(member, control(QStringLiteral("challenge"),
                           {{QStringLiteral("protocol"), kProtocolVersion},
                            {QStringLiteral("eph"), b64(keys.publicKey)},
                            {QStringLiteral("key"), b64(profile.identity.publicKey())},
                            {QStringLiteral("sig"), b64(profile.identity.sign(proof))}}));
    member->tx = Sealer(send);
    member->rx = Sealer(receive);
    member->encrypted = true;
    member->phase = Member::Phase::Auth;
}

void Room::Impl::onAuth(Member* member, const Message& message) {
    const QJsonObject& body = message.body;
    const QByteArray key = unb64(body.value(QLatin1String("key")));
    const QByteArray signature = unb64(body.value(QLatin1String("sig")));
    if (key.isEmpty() && signature.isEmpty()) {
        // An encrypted guest (docs/PEERS_PROTOCOL.md §3): a page that checked the host's key, with
        // no key of its own. Only the guests' secret lets it in.
        if (!options.guests || !sameSecret(body.value(QLatin1String("secret")).toString(), guestSecret)) {
            deny(member, QStringLiteral("Wrong secret: the link isn't this room's"));
            return;
        }
        member->auth = body;
        admit(member, Peer::Kind::Guest);
        return;
    }
    if (!Identity::verify(key, kPeerProof + member->memberEph + member->hostEph, signature)) {
        deny(member, QStringLiteral("The member's key didn't sign the handshake"));
        return;
    }
    member->auth = body;
    const QString fingerprint = fingerprintOf(key);
    QString instance = body.value(QLatin1String("instance")).toString().left(32);
    if (instance.isEmpty()) {
        instance = randomId(6);
    }
    member->peer = {fingerprint + u'-' + instance,
                    cleanName(body.value(QLatin1String("name")).toString(), QStringLiteral("Peer")),
                    Peer::Kind::Peer,
                    fingerprint,
                    instance,
                    cleanColor(body.value(QLatin1String("color")).toString()),
                    body.value(QLatin1String("app")).toString().left(64),
                    key};

    // The same peer back after a lost connection (docs/done/PEERS.md §7.4): its key proves it.
    if (Member* previous = welcomedMember(member->peer.id); previous && previous != member &&
                                                            previous->peer.kind == Peer::Kind::Peer) {
        const qint64 resumeSeq = body.value(QLatin1String("resume")).toObject().value(QLatin1String("seq")).toInteger(-1);
        member->peer = previous->peer;
        member->phase = Member::Phase::Welcomed;
        member->roomKey = true;
        // The old connection goes quietly: nobody hears it leave.
        previous->gone = true;
        if (previous->socket) {
            QObject::disconnect(previous->socket, nullptr, q, nullptr);
            bySocket.remove(previous->socket);
            previous->socket->abort();
            previous->socket->deleteLater();
            previous->socket = nullptr;
            rotateRoomKey();  // It had the key until now
        }
        const auto found = std::find_if(members.begin(), members.end(),
                                        [previous](const auto& m) { return m.get() == previous; });
        if (found != members.end()) {
            dead.push_back(std::move(*found));
            members.erase(found);
            QTimer::singleShot(0, q, [this] { dead.clear(); });
        }
        qCInfo(lcPeers).noquote() << member->peer.name << member->peer.id << "is back in room" << name;
        welcome(member, true, resumeSeq);
        return;
    }

    // The host's user decides; unanswered, it's a no.
    const auto ask = [this, member] {
        // One question at a time from one key: a newer one takes the place of the older (a
        // connection that broke while waiting), so one key can't fill the places of those still
        // joining (Limits::maxPendingMembers) with questions.
        QList<Member*> earlier;
        for (const auto& other : members) {
            if (other.get() != member && !other->gone && other->phase == Member::Phase::Asking &&
                other->peer.fingerprint == member->peer.fingerprint) {
                earlier.append(other.get());
            }
        }
        for (Member* other : std::as_const(earlier)) {
            dropMember(other, QStringLiteral("Asked again on another connection"), Drop::Abort, {});
        }
        member->phase = Member::Phase::Asking;
        auto* request = new JoinRequest(q, member->peer);
        member->request = request;
        qCInfo(lcPeers).noquote() << member->peer.name << "asks to join room" << name;
        QPointer<JoinRequest> guard = request;
        QTimer::singleShot(options.limits.joinRequestTimeoutMs, q, [guard] {
            if (guard) {
                guard->deny(QStringLiteral("The host didn't answer"));
            }
        });
        Q_EMIT q->joinRequested(request);
    };
    const QString given = body.value(QLatin1String("secret")).toString();
    if (!given.isEmpty()) {
        if (!member->browser && sameSecret(given, secret)) {
            if (options.askBeforeLinkJoin && !admitted.contains(fingerprint)) {
                ask();
                return;
            }
            admit(member, Peer::Kind::Peer);
        } else if (options.guests && sameSecret(given, guestSecret)) {
            admit(member, Peer::Kind::Guest);
        } else {
            deny(member, QStringLiteral("Wrong secret: the link isn't this room's"));
        }
        return;
    }
    // Found on this machine or the network, without the secret.
    if (member->browser || options.admission == Admission::Invited) {
        deny(member, QStringLiteral("This room takes only those invited with its link"));
        return;
    }
    if (!options.password.isEmpty() &&
        !sameSecret(body.value(QLatin1String("password")).toString(), options.password)) {
        deny(member, QStringLiteral("Wrong password"));
        return;
    }
    if (options.admission == Admission::Open || admitted.contains(fingerprint)) {
        admit(member, Peer::Kind::Peer);
        return;
    }
    ask();
}

void Room::Impl::settle(JoinRequest* request, bool allow, const QString& reason) {
    request->m_settled = true;
    Member* asking = nullptr;
    for (const auto& member : members) {
        if (member->request == request && !member->gone) {
            asking = member.get();
        }
    }
    request->deleteLater();
    if (!asking || asking->phase != Member::Phase::Asking) {
        return;
    }
    if (allow) {
        admit(asking, Peer::Kind::Peer);
    } else {
        deny(asking, reason.isEmpty() ? QStringLiteral("The host said no") : reason);
    }
}

void Room::Impl::admit(Member* member, Peer::Kind kind) {
    const QList<Member*> present = welcomedMembers(true);
    if (present.size() >= options.limits.maxMembers) {
        deny(member, QStringLiteral("The room is full"));
        return;
    }
    if (kind == Peer::Kind::Guest &&
        std::count_if(present.begin(), present.end(),
                      [](const Member* m) { return m->peer.kind == Peer::Kind::Guest; }) >= options.limits.maxGuests) {
        deny(member, QStringLiteral("The room has as many guests as it takes"));
        return;
    }
    if (kind == Peer::Kind::Guest) {
        // A guest is known only while it is connected (docs/done/PEERS.md §6.1).
        const QString given = member->auth.value(QLatin1String("name")).toString();
        member->peer = Peer{guestId(), cleanName(given, QStringLiteral("Guest")), Peer::Kind::Guest};
        member->guestKey = member->encrypted;
    } else {
        admitted.insert(member->peer.fingerprint);
        member->roomKey = member->encrypted;
    }
    member->peer.kind = kind;
    member->phase = Member::Phase::Welcomed;
    qCInfo(lcPeers).noquote() << kindName(kind) << member->peer.name << member->peer.id << "joined room" << name;
    welcome(member, false, -1);
    broadcast(control(QStringLiteral("joined"), peerJson(member->peer)), true, {}, member, {});
    const Peer peer = member->peer;
    Q_EMIT q->peerJoined(peer);
}

void Room::Impl::welcome(Member* member, bool resumed, qint64 resumeSeq) {
    const bool guest = member->peer.kind == Peer::Kind::Guest;
    if (member->socket) {
        setSocketLimit(member->socket, qtLimit(options.limits));  // In the room: messages up to maxFrameBytes
    }
    // A peer back in time gets what it missed; one back too late gets it all afresh.
    const bool caughtUp = resumed && resumeSeq >= 0 &&
                          (resumeSeq == seq || (!history.empty() && history.front().seq <= resumeSeq + 1));
    QJsonArray peerList;
    for (const Peer& peer : q->peers()) {
        peerList.append(peerJson(peer));
    }
    QJsonArray channelList;
    for (const Channel* channel : std::as_const(channels)) {
        if (!guest || channel->isOpenToGuests()) {
            channelList.append(QJsonObject{{QStringLiteral("name"), channel->name()},
                                           {QStringLiteral("delivery"), deliveryName(channel->delivery())}});
        }
    }
    QJsonObject body{{QStringLiteral("protocol"), kProtocolVersion},
                     {QStringLiteral("id"), member->peer.id},
                     {QStringLiteral("name"), name},
                     {QStringLiteral("host"), me.id},
                     {QStringLiteral("seq"), seq},
                     {QStringLiteral("peers"), peerList},
                     {QStringLiteral("channels"), channelList},
                     {QStringLiteral("admission"), admissionName(options.admission)},
                     {QStringLiteral("type"), roomTypeName(type)}};
    if (resumed) {
        body.insert(QStringLiteral("resumed"), true);
        body.insert(QStringLiteral("caughtUp"), caughtUp);
    }
    if (member->roomKey) {
        body.insert(QStringLiteral("roomKey"),
                    QJsonObject{{QStringLiteral("epoch"), qint64(roomEpoch)}, {QStringLiteral("key"), b64(roomKey)}});
    } else if (member->guestKey) {
        // To the guest it is the room key: what comes to every guest is sealed under it.
        body.insert(QStringLiteral("roomKey"),
                    QJsonObject{{QStringLiteral("epoch"), qint64(guestEpoch)}, {QStringLiteral("key"), b64(guestKey)}});
    }
    sendTo(member, control(QStringLiteral("welcome"), body));
    if (caughtUp) {
        for (const HistoryEntry& entry : history) {
            if (entry.seq > resumeSeq) {
                enqueue(member, entry.frame, {}, member->encrypted);
            }
        }
        // Per-peer state isn't ordered, so it isn't in the history.
        for (PeerState* peerState : std::as_const(peerStates)) {
            if (!guest || peerState->isOpenToGuests()) {
                QJsonObject values;
                for (auto it = peerState->m_values.cbegin(); it != peerState->m_values.cend(); ++it) {
                    values.insert(it.key(), it.value());
                }
                sendTo(member, control(QStringLiteral("peers.state"),
                                       {{QStringLiteral("map"), peerState->name()}, {QStringLiteral("values"), values}}));
            }
        }
    } else {
        sendSnapshots(member);
    }
    dropSlowMembers();
}

void Room::Impl::sendSnapshots(Member* member) {
    const bool guest = member->peer.kind == Peer::Kind::Guest;
    if (!guest) {
        for (StateMap* map : std::as_const(maps)) {
            sendTo(member, control(QStringLiteral("state"),
                                   {{QStringLiteral("map"), map->name()}, {QStringLiteral("items"), map->items()}}));
        }
    }
    for (PeerState* peerState : std::as_const(peerStates)) {
        if (!guest || peerState->isOpenToGuests()) {
            QJsonObject values;
            for (auto it = peerState->m_values.cbegin(); it != peerState->m_values.cend(); ++it) {
                values.insert(it.key(), it.value());
            }
            sendTo(member, control(QStringLiteral("peers.state"),
                                   {{QStringLiteral("map"), peerState->name()}, {QStringLiteral("values"), values}}));
        }
    }
    for (Channel* channel : std::as_const(channels)) {
        if (channel->m_snapshot && (!guest || channel->isOpenToGuests())) {
            const Channel::Snapshot snapshot = channel->m_snapshot();
            Message message;
            message.channel = channel->name();
            message.type = QStringLiteral("snapshot");
            message.from = me.id;
            message.to = member->peer.id;
            message.body = snapshot.body;
            message.bytes = snapshot.bytes;
            sendTo(member, message);
        }
    }
}

void Room::Impl::deny(Member* member, const QString& reason) {
    qCInfo(lcPeers).noquote() << "Refused a member:" << reason;
    dropMember(member, reason, Drop::Close, QStringLiteral("denied"));
}

// --- The host: messages ----------------------------------------------------------

void Room::Impl::onMemberControl(Member* member, const Message& message) {
    const QJsonObject& body = message.body;
    if (message.type == u"leave") {
        member->leaveReason = body.value(QLatin1String("reason")).toString().left(200);
        if (member->leaveReason.isEmpty()) {
            member->leaveReason = QStringLiteral("Left");
        }
        dropMember(member, member->leaveReason, Drop::Close, {});
        return;
    }
    if (member->peer.kind == Peer::Kind::Guest) {
        return;  // Guests have no shared state to write
    }
    const QString mapName = body.value(QLatin1String("map")).toString();
    if (message.type == u"set" || message.type == u"remove") {
        const QString key = body.value(QLatin1String("key")).toString();
        QString why;
        StateMap* map = memberMap(member, mapName, &why);
        const auto refuse = [&](const QString& reason) {
            sendTo(member, control(QStringLiteral("refused"), {{QStringLiteral("channel"), QLatin1String(kRoomChannel)},
                                                               {QStringLiteral("type"), message.type},
                                                               {QStringLiteral("map"), mapName},
                                                               {QStringLiteral("key"), key},
                                                               {QStringLiteral("reason"), reason}}));
        };
        if (!map) {
            refuse(why);
            return;
        }
        if (!map->maySend(member->peer)) {
            refuse(QStringLiteral("Not allowed to change this map"));
            return;
        }
        const QJsonValue value = message.type == u"set" ? body.value(QLatin1String("value")) : QJsonValue();
        if (message.type == u"set" && value.isUndefined()) {
            refuse(QStringLiteral("No value"));
            return;
        }
        if (message.type == u"set") {
            const qint64 size = jsonSize(value);
            const qint64 before = map->contains(key) ? jsonSize(map->value(key)) + key.size() : 0;
            if (size > StateMap::kMaxValueBytes) {
                refuse(QStringLiteral("The value is over 256 KB"));
                return;
            }
            if (mapBytes.value(mapName) - before + size + key.size() > StateMap::kMaxMapBytes) {
                refuse(QStringLiteral("The map would be over 16 MB"));
                return;
            }
            qint64 all = 0;
            for (const qint64 bytes : std::as_const(mapBytes)) {
                all += bytes;
            }
            if (all - before + size + key.size() > options.limits.maxStateBytes) {
                refuse(QStringLiteral("The room's maps would be over %1 KB").arg(options.limits.maxStateBytes / 1024));
                return;
            }
        }
        setState(map, key, value, member->peer, member);
        return;
    }
    if (message.type == u"peer.set") {
        const auto refuse = [&](const QString& reason) {
            qCInfo(lcPeers).noquote() << "Refused" << member->peer.name << "a per-peer value in" << mapName << ":"
                                      << reason;
            sendTo(member, control(QStringLiteral("refused"), {{QStringLiteral("channel"), QLatin1String(kRoomChannel)},
                                                               {QStringLiteral("type"), message.type},
                                                               {QStringLiteral("peerMap"), mapName},
                                                               {QStringLiteral("reason"), reason}}));
        };
        QJsonValue value = body.value(QLatin1String("value"));
        // A value (null or none: removed) of at most maxPeerStateValueBytes, and at most
        // maxPeerStateBytes of this member's in every per-peer map together.
        const qint64 size = value.isUndefined() || value.isNull() ? 0 : jsonSize(value);
        if (size > options.limits.maxPeerStateValueBytes) {
            refuse(QStringLiteral("The value is over %1 KB").arg(options.limits.maxPeerStateValueBytes / 1024));
            return;
        }
        QString why;
        PeerState* peerState = memberPeerState(member, mapName, &why);
        if (!peerState) {
            refuse(why);
            return;
        }
        const PeerId& id = member->peer.id;
        const qint64 before = peerState->m_values.contains(id) ? jsonSize(peerState->m_values.value(id)) : 0;
        const qint64 total = peerStateBytes.value(id) - before + size;
        if (total > options.limits.maxPeerStateBytes) {
            refuse(QStringLiteral("This member's per-peer values would be over %1 KB")
                       .arg(options.limits.maxPeerStateBytes / 1024));
            return;
        }
        peerStateBytes.insert(id, total);
        setPeerState(peerState, member->peer, value, member);
    }
}

bool Room::Impl::mayOpenForMember(Member* member, const QString& mapName, QString* why) {
    if (!isValidChannelName(mapName)) {
        *why = QStringLiteral("Not a map's name");
        return false;
    }
    // Members may open maps (a plugin on every peer opens its own), but only so many: each
    // one is kept for the room's life, by the host and every member.
    const Limits& limits = options.limits;
    if (maps.size() + peerStates.size() >= limits.maxStateMaps) {
        *why = QStringLiteral("The room has %1 maps, its limit").arg(limits.maxStateMaps);
        return false;
    }
    const QString who = member->peer.fingerprint.isEmpty() ? member->peer.id : member->peer.fingerprint;
    if (mapsOpenedBy.value(who) >= limits.maxStateMapsPerMember) {
        *why = QStringLiteral("This member opened %1 maps, its limit").arg(limits.maxStateMapsPerMember);
        return false;
    }
    mapsOpenedBy[who] += 1;
    qCInfo(lcPeers).noquote() << member->peer.name << "opened map" << mapName << "in room" << this->name;
    return true;
}

StateMap* Room::Impl::memberMap(Member* member, const QString& mapName, QString* why) {
    if (StateMap* existing = maps.value(mapName)) {
        return existing;
    }
    return mayOpenForMember(member, mapName, why) ? q->state(mapName) : nullptr;
}

PeerState* Room::Impl::memberPeerState(Member* member, const QString& mapName, QString* why) {
    if (PeerState* existing = peerStates.value(mapName)) {
        return existing;
    }
    return mayOpenForMember(member, mapName, why) ? q->peerState(mapName) : nullptr;
}

void Room::Impl::setState(StateMap* map, const QString& key, const QJsonValue& value, const Peer& by,
                          Member* sender) {
    Q_UNUSED(sender);
    const qint64 before = map->contains(key) ? jsonSize(map->value(key)) + key.size() : 0;
    const qint64 after = value.isUndefined() || value.isNull() ? 0 : jsonSize(value) + key.size();
    mapBytes[map->name()] += after - before;
    QJsonObject body{{QStringLiteral("map"), map->name()}, {QStringLiteral("key"), key}, {QStringLiteral("by"), by.id}};
    if (!value.isUndefined()) {
        body.insert(QStringLiteral("value"), value);
    }
    Message message = control(QStringLiteral("changed"), body);
    message.from = me.id;
    // Guests don't see maps.
    broadcast(message, true, {}, nullptr, [](const Member* m) { return m->peer.kind != Peer::Kind::Guest; });
    map->apply(key, value, by, false);
}

void Room::Impl::setPeerState(PeerState* peerState, const Peer& peer, const QJsonValue& value, const Member* sender) {
    peerState->apply(peer, value);
    if (welcomedMembers().size() > options.limits.maxPeerStateMembers) {
        return;  // Members times members: too much for a large room (docs/done/PEERS.md §7.5)
    }
    QJsonObject body{{QStringLiteral("map"), peerState->name()}, {QStringLiteral("peer"), peer.id}};
    if (!value.isUndefined() && !value.isNull()) {
        body.insert(QStringLiteral("value"), value);
    }
    Message message = control(QStringLiteral("peer.changed"), body);
    message.from = me.id;
    const bool open = peerState->isOpenToGuests();
    broadcast(message, false, QStringLiteral("peer.changed\n") + peerState->name() + u'\n' + peer.id, sender,
              [open](const Member* m) { return m->peer.kind != Peer::Kind::Guest || open; });
}

void Room::Impl::forgetPeerState(const PeerId& id) {
    peerStateBytes.remove(id);
    for (PeerState* peerState : std::as_const(peerStates)) {
        if (peerState->m_values.contains(id)) {
            Peer peer = q->peer(id);
            if (!peer.isValid()) {
                peer.id = id;
            }
            peerState->apply(peer, QJsonValue());
        }
    }
}

void Room::Impl::route(Message message, bool latest, Member* sender) {
    const Peer from = sender ? sender->peer : me;
    message.from = from.id;
    message.seq = 0;
    Channel* channel = channels.value(message.channel);
    const auto refuse = [&](const QString& reason) {
        if (sender) {
            sendTo(sender, control(QStringLiteral("refused"), {{QStringLiteral("channel"), message.channel},
                                                               {QStringLiteral("type"), message.type},
                                                               {QStringLiteral("reason"), reason}}));
            dropSlowMembers();
        } else if (channel) {
            Q_EMIT channel->refused(message.type, reason);
        }
    };
    if (!isValidChannelName(message.channel)) {
        refuse(QStringLiteral("Not a channel name"));
        return;
    }
    if (from.kind == Peer::Kind::Guest && !(channel && channel->isOpenToGuests())) {
        refuse(QStringLiteral("This channel isn't open to guests"));
        return;
    }
    if (channel && !channel->maySend(from)) {
        refuse(QStringLiteral("Not allowed to send on this channel"));
        return;
    }
    const Delivery delivery = channel ? channel->delivery() : latest ? Delivery::LatestOnly
                                                                     : Delivery::Ordered;
    if (message.to.isEmpty() && delivery == Delivery::Direct) {
        message.to = me.id;
    }
    const auto reaches = [channel](const Member* member) {
        return member->peer.kind != Peer::Kind::Guest || (channel && channel->isOpenToGuests());
    };

    if (!message.to.isEmpty()) {
        if (message.to == me.id) {
            if (channel) {
                deliver(channel, message);
            }
            return;
        }
        Member* target = welcomedMember(message.to);
        if (!target) {
            refuse(QStringLiteral("Nobody in the room has this id"));
            return;
        }
        if (!reaches(target)) {
            refuse(QStringLiteral("This channel isn't open to guests"));
            return;
        }
        sendTo(target, message, delivery == Delivery::LatestOnly ? latestKey(message) : QString());
        dropSlowMembers();
        return;
    }

    if (delivery == Delivery::LatestOnly) {
        broadcast(message, false, latestKey(message), sender, reaches);
        if (sender && channel) {
            Q_EMIT channel->received(message);
        }
        return;
    }
    // Ordered: numbered here, which is what makes it one order for everyone, the
    // sender included.
    message.seq = seq + 1;
    broadcast(message, true, {}, nullptr, reaches);
    if (channel) {
        Q_EMIT channel->received(message);
    }
}

void Room::Impl::broadcast(Message message, bool ordered, const QString& latestKey, const Member* except,
                           const std::function<bool(const Member*)>& reaches) {
    if (ordered) {
        message.seq = ++seq;
    }
    const QByteArray plain = encodeFrame(message);
    if (ordered) {
        history.push_back({message.seq, plain});
        historyBytes += plain.size();
        while (!history.empty() && (int(history.size()) > options.limits.historyMessages ||
                                    historyBytes > options.limits.historyBytes)) {
            historyBytes -= history.front().frame.size();
            history.pop_front();
        }
    }
    QByteArray envelope;       // Under the room key, once for everyone who has it
    QByteArray guestEnvelope;  // Under the guests' key, once for every encrypted guest
    for (Member* member : welcomedMembers()) {
        if (member == except || (reaches && !reaches(member))) {
            continue;
        }
        if (member->roomKey) {
            if (envelope.isEmpty()) {
                envelope = sealForRoom(roomKey, roomEpoch, plain, profile.identity);
            }
            enqueue(member, envelope, latestKey, false);
        } else if (member->guestKey) {
            if (guestEnvelope.isEmpty()) {
                guestEnvelope = sealForRoom(guestKey, guestEpoch, plain, profile.identity);
            }
            enqueue(member, guestEnvelope, latestKey, false);
        } else {
            enqueue(member, plain, latestKey, member->encrypted);
        }
    }
    dropSlowMembers();
}

void Room::Impl::sendTo(Member* member, const Message& message, const QString& latestKey) {
    enqueue(member, encodeFrame(message), latestKey, member->encrypted);
}

void Room::Impl::enqueue(Member* member, const QByteArray& data, const QString& latestKey, bool seal) {
    if (member->gone || member->away || !member->queue) {
        return;
    }
    member->queue->push(data, latestKey, seal);
    if (member->queue->queuedBytes() > options.limits.maxQueuedBytes &&
        std::find(slow.begin(), slow.end(), member) == slow.end()) {
        slow.push_back(member);
    }
}

void Room::Impl::dropSlowMembers() {
    while (!slow.empty()) {
        Member* member = slow.back();
        slow.pop_back();
        if (!member->gone && !member->away) {
            qCInfo(lcPeers).noquote() << member->peer.name << member->peer.id << "fell behind by"
                                      << member->queue->queuedBytes() << "bytes";
            dropMember(member, QStringLiteral("Too slow: fell too far behind"), Drop::Abort, {});
        }
    }
}

// --- The host: members leaving ---------------------------------------------------

void Room::Impl::dropMember(Member* member, const QString& reason, Drop how, const QString& tellType) {
    if (member->gone) {
        return;
    }
    QWebSocket* memberSocket = member->socket;
    if (memberSocket) {
        QObject::disconnect(memberSocket, nullptr, q, nullptr);
        bySocket.remove(memberSocket);
        if (member->queue) {
            member->queue->clear();
        }
        if (!tellType.isEmpty() && memberSocket->isValid()) {
            Message tell = control(tellType, {{QStringLiteral("reason"), reason},
                                              {QStringLiteral("protocol"), kProtocolVersion}});
            const QByteArray plain = encodeFrame(tell);
            memberSocket->sendBinaryMessage(member->encrypted ? member->tx.seal(plain) : plain);
        }
        if (how == Drop::Abort || !memberSocket->isValid()) {
            memberSocket->abort();
            memberSocket->deleteLater();
        } else {
            QObject::connect(memberSocket, &QWebSocket::disconnected, memberSocket, &QObject::deleteLater);
            const bool turnedAway = tellType == u"denied" || tellType == u"removed";
            memberSocket->close(turnedAway ? QWebSocketProtocol::CloseCodePolicyViolated : QWebSocketProtocol::CloseCodeNormal,
                                reason.left(120));
            // A member that doesn't answer the close is cut off.
            QTimer::singleShot(kCloseGraceMs, memberSocket, [memberSocket] {
                memberSocket->abort();
                memberSocket->deleteLater();
            });
        }
        member->socket = nullptr;
    }
    if (member->request) {
        JoinRequest* request = member->request;
        request->m_settled = true;
        Q_EMIT request->cancelled();
        request->deleteLater();
    }
    if (member->phase == Member::Phase::Welcomed) {
        leave(member, reason);
    } else {
        member->gone = true;
        const auto found =
            std::find_if(members.begin(), members.end(), [member](const auto& m) { return m.get() == member; });
        if (found != members.end()) {
            dead.push_back(std::move(*found));
            members.erase(found);
            QTimer::singleShot(0, q, [this] { dead.clear(); });
        }
    }
}

void Room::Impl::goAway(Member* member) {
    qCInfo(lcPeers).noquote() << member->peer.name << member->peer.id << "lost its connection; waiting for it";
    if (member->socket) {
        QObject::disconnect(member->socket, nullptr, q, nullptr);
        bySocket.remove(member->socket);
        member->socket->deleteLater();
        member->socket = nullptr;
    }
    member->queue.reset();
    member->away = true;
    member->awaySince.start();
    if (member->roomKey) {
        rotateRoomKey();
    }
}

// Out of the room for good: everyone hears it, and its key no longer opens anything new.
void Room::Impl::leave(Member* member, const QString& reason) {
    if (member->gone) {
        return;
    }
    member->gone = true;
    const bool hadKey = member->roomKey && !member->away;
    const bool hadGuestKey = member->guestKey;
    const Peer peer = member->peer;
    const auto found = std::find_if(members.begin(), members.end(), [member](const auto& m) { return m.get() == member; });
    if (found != members.end()) {
        dead.push_back(std::move(*found));
        members.erase(found);
        QTimer::singleShot(0, q, [this] { dead.clear(); });
    }
    if (closing) {
        return;
    }
    if (hadKey) {
        rotateRoomKey();
    }
    if (hadGuestKey) {
        rotateGuestKey();
    }
    broadcast(control(QStringLiteral("left"), {{QStringLiteral("id"), peer.id}, {QStringLiteral("reason"), reason}}),
              true, {}, nullptr, {});
    forgetPeerState(peer.id);
    Q_EMIT q->peerLeft(peer, reason);
}

// A new room key for those still connected (docs/done/PEERS.md §6): whoever left can't read
// what follows. Each gets it on its own connection, before anything under it.
void Room::Impl::rotateRoomKey() {
    if (closing) {
        return;
    }
    ++roomEpoch;
    roomKey = randomBytes(32);
    const Message message = control(QStringLiteral("key"), {{QStringLiteral("epoch"), qint64(roomEpoch)},
                                                            {QStringLiteral("key"), b64(roomKey)}});
    for (Member* member : welcomedMembers()) {
        if (member->roomKey) {
            sendTo(member, message);
        }
    }
}

// The same for the guests' key, when an encrypted guest left.
void Room::Impl::rotateGuestKey() {
    if (closing) {
        return;
    }
    ++guestEpoch;
    guestKey = randomBytes(32);
    const Message message = control(QStringLiteral("key"), {{QStringLiteral("epoch"), qint64(guestEpoch)},
                                                            {QStringLiteral("key"), b64(guestKey)}});
    for (Member* member : welcomedMembers()) {
        if (member->guestKey) {
            sendTo(member, message);
        }
    }
}

Member* Room::Impl::welcomedMember(const PeerId& id) const {
    for (const auto& member : members) {
        if (member->phase == Member::Phase::Welcomed && !member->gone && member->peer.id == id) {
            return member.get();
        }
    }
    return nullptr;
}

QList<Member*> Room::Impl::welcomedMembers(bool withAway) const {
    QList<Member*> result;
    for (const auto& member : members) {
        if (member->phase == Member::Phase::Welcomed && !member->gone && (withAway || !member->away)) {
            result.append(member.get());
        }
    }
    return result;
}

QString Room::Impl::guestId() const {
    for (;;) {
        const QString id = QStringLiteral("guest-") + randomId(8);
        if (!welcomedMember(id)) {
            return id;
        }
    }
}

void Room::Impl::hostTick() {
    const Limits& limits = options.limits;
    QList<Member*> all;
    for (const auto& member : members) {
        all.append(member.get());
    }
    for (Member* member : all) {
        if (member->gone) {
            continue;
        }
        if (member->away) {
            if (member->awaySince.elapsed() > limits.reconnectGraceMs) {
                leave(member, QStringLiteral("The connection was lost"));
            }
        } else if (member->phase == Member::Phase::Hello || member->phase == Member::Phase::Auth) {
            if (member->heard.elapsed() > limits.helloTimeoutMs) {
                deny(member, QStringLiteral("Didn't finish the handshake"));
            }
        } else if (member->phase == Member::Phase::Asking) {
            continue;
        } else if (member->heard.elapsed() > limits.silenceTimeoutMs) {
            dropMember(member, QStringLiteral("Silent for too long"), Drop::Abort, {});
        } else if (member->socket && member->socket->isValid()) {
            member->socket->ping();
        }
    }
}

// --- A member that joined --------------------------------------------------------

void Room::Impl::connectToHost() {
    if (state == State::Closed) {
        return;
    }
    challenged = false;
    tx = Sealer();
    rx = Sealer();
    // A room on a relay is joined at its URL there; any other at its address's /ws.
    socket->open(hostAddress.startsWith(QStringLiteral("ws://"), Qt::CaseInsensitive) ||
                         hostAddress.startsWith(QStringLiteral("wss://"), Qt::CaseInsensitive)
                     ? QUrl(hostAddress)
                     : QUrl(QStringLiteral("ws://") + hostAddress + QStringLiteral("/ws")));
}

void Room::Impl::onHostData(const QByteArray& data, bool text) {
    heard.restart();
    std::optional<QByteArray> plain;
    if (!challenged) {
        plain = data;
    } else if (!text && !data.isEmpty() && data[0] == kSealedMarker) {
        plain = rx.open(data);
    } else if (!text && data.size() > 5 && data[0] == kRoomMarker) {
        // A latest-only message may overtake the new key it was sealed under, by taking
        // the place of an older one that waited ahead of it: then it is skipped.
        if (!roomKeys.contains(qFromBigEndian<quint32>(data.constData() + 1))) {
            return;
        }
        plain = openFromRoom(roomKeys, hostKey, data);
    }
    if (!plain) {
        qCWarning(lcPeers) << "The host sent something this member can't open";
        endReason = QStringLiteral("The host sent something that couldn't be opened");
        socket->abort();
        return;
    }
    QString error;
    std::optional<Frame> frame = text ? decodeTextFrame(QString::fromUtf8(*plain), &error) : decodeFrame(*plain, &error);
    if (!frame) {
        qCWarning(lcPeers).noquote() << "The host sent something that isn't a frame:" << error;
        return;
    }
    if (!challenged) {
        const Message& message = frame->message;
        if (message.channel == QLatin1String(kRoomChannel) && message.type == u"challenge") {
            onChallenge(message);
        } else if (message.channel == QLatin1String(kRoomChannel) && message.type == u"denied") {
            onHostFrame(message);
        }
        return;
    }
    onHostFrame(frame->message);
}

void Room::Impl::onChallenge(const Message& message) {
    const QJsonObject& body = message.body;
    const QByteArray eph = unb64(body.value(QLatin1String("eph")));
    const QByteArray key = unb64(body.value(QLatin1String("key")));
    const QByteArray signature = unb64(body.value(QLatin1String("sig")));
    const auto fail = [this](const QString& reason) {
        ended = true;
        endReason = reason;
        socket->abort();
        finish(reason);
    };
    if (body.value(QLatin1String("protocol")).toInt() != kProtocolVersion) {
        fail(QStringLiteral("The host speaks protocol %1, and this member protocol %2")
                 .arg(body.value(QLatin1String("protocol")).toInt())
                 .arg(kProtocolVersion));
        return;
    }
    if (!Identity::verify(key, kHostProof + eph + kx.publicKey, signature)) {
        fail(QStringLiteral("The host's key didn't sign the handshake"));
        return;
    }
    const QString fingerprint = fingerprintOf(key);
    if (!joinOptions.expectedFingerprint.isEmpty() && fingerprint != joinOptions.expectedFingerprint) {
        fail(QStringLiteral("Wrong key: the host isn't the one the link names"));
        return;
    }
    if (!hostKey.isEmpty() && key != hostKey) {
        fail(QStringLiteral("Wrong key: another program answers at the host's address"));
        return;
    }
    QByteArray receive, send;
    if (!kxSessionKeys(false, kx, eph, &receive, &send)) {
        fail(QStringLiteral("The host's handshake key is no good"));
        return;
    }
    hostKey = key;
    rx = Sealer(receive);
    tx = Sealer(send);
    challenged = true;
    QJsonObject auth{{QStringLiteral("key"), b64(profile.identity.publicKey())},
                     {QStringLiteral("sig"), b64(profile.identity.sign(kPeerProof + kx.publicKey + eph))},
                     {QStringLiteral("instance"), profile.instance},
                     {QStringLiteral("name"), profile.name},
                     {QStringLiteral("color"), profile.color},
                     {QStringLiteral("app"), profile.app}};
    if (!joinOptions.secret.isEmpty()) {
        auth.insert(QStringLiteral("secret"), joinOptions.secret);
    }
    if (!joinOptions.password.isEmpty()) {
        auth.insert(QStringLiteral("password"), joinOptions.password);
    }
    if (everOpen) {
        auth.insert(QStringLiteral("resume"), QJsonObject{{QStringLiteral("id"), me.id}, {QStringLiteral("seq"), lastSeq}});
    }
    socket->sendBinaryMessage(tx.seal(encodeFrame(control(QStringLiteral("auth"), auth))));
}

// A host names the maps it has; this side opens the ones it hasn't yet, so that one opened
// here later has its values. Only so many: its host's messages are input too.
StateMap* Room::Impl::hostMap(const QString& mapName) {
    if (StateMap* existing = maps.value(mapName)) {
        return existing;
    }
    if (maps.size() + peerStates.size() >= Limits().maxStateMaps) {
        qCDebug(lcPeers).noquote() << "Not keeping map" << mapName << ": the room has" << Limits().maxStateMaps;
        return nullptr;
    }
    return q->state(mapName);
}

PeerState* Room::Impl::hostPeerState(const QString& mapName) {
    if (PeerState* existing = peerStates.value(mapName)) {
        return existing;
    }
    if (maps.size() + peerStates.size() >= Limits().maxStateMaps) {
        qCDebug(lcPeers).noquote() << "Not keeping per-peer map" << mapName << ": the room has" << Limits().maxStateMaps;
        return nullptr;
    }
    return q->peerState(mapName);
}

void Room::Impl::onWelcome(const QJsonObject& body) {
    const QJsonValue typeValue = body.value(QLatin1String("type"));
    if (typeValue.isString() && roomTypeFromName(typeValue.toString()) != type) {
        const QString wanted = roomTypeName(type);
        const QString is = roomTypeName(roomTypeFromName(typeValue.toString()));
        q->close(QStringLiteral("That is a %1 room, not a %2 room").arg(is, wanted));
        return;
    }
    name = body.value(QLatin1String("name")).toString();
    const PeerId id = body.value(QLatin1String("id")).toString();
    const PeerId hostId = body.value(QLatin1String("host")).toString();
    const QJsonObject keyObject = body.value(QLatin1String("roomKey")).toObject();
    if (!keyObject.isEmpty()) {
        roomKeys.insert(quint32(keyObject.value(QLatin1String("epoch")).toInteger()),
                        unb64(keyObject.value(QLatin1String("key"))));
    }
    const bool resumed = body.value(QLatin1String("resumed")).toBool();
    const bool caughtUp = body.value(QLatin1String("caughtUp")).toBool();
    QList<Peer> peers;
    for (const QJsonValue& value : body.value(QLatin1String("peers")).toArray()) {
        const Peer peer = peerFromJson(value.toObject());
        peers.append(peer);
        if (peer.id == id) {
            me = peer;
        }
        if (peer.id == hostId) {
            host = peer;
        }
    }
    // The host's fingerprint and key are the ones it proved in the handshake, not what its
    // welcome claims: the host's fingerprint names this room's folders here.
    if (!hostKey.isEmpty()) {
        const QString proved = fingerprintOf(hostKey);
        for (Peer& peer : peers) {
            if (peer.id != hostId) continue;
            if (peer.fingerprint != proved) {
                qCWarning(lcPeers) << "The host's welcome names another fingerprint than its key's; its key's is used";
            }
            peer.fingerprint = proved;
            peer.publicKey = hostKey;
            host = peer;
            if (me.id == peer.id) me = peer;
        }
    }
    const QList<Peer> before = joinedPeers;
    joinedPeers = peers;
    if (!caughtUp) {
        // What follows (maps, snapshots, the ordered messages) starts at the host's seq.
        lastSeq = body.value(QLatin1String("seq")).toInteger();
        for (StateMap* map : std::as_const(maps)) {
            map->replace({});
        }
    }
    const bool wasOpen = everOpen;
    everOpen = true;
    retries = 0;
    queue->setOpen(true);
    setRoomState(State::Open);
    if (!wasOpen) {
        Q_EMIT q->opened();
        return;
    }
    // Back: who came and went meanwhile.
    for (const Peer& peer : before) {
        if (std::none_of(peers.begin(), peers.end(), [&](const Peer& p) { return p.id == peer.id; })) {
            Q_EMIT q->peerLeft(peer, QStringLiteral("Left while this member was away"));
        }
    }
    for (const Peer& peer : peers) {
        if (std::none_of(before.begin(), before.end(), [&](const Peer& p) { return p.id == peer.id; })) {
            Q_EMIT q->peerJoined(peer);
        }
    }
    Q_UNUSED(resumed);
    Q_EMIT q->resumed(caughtUp);
}

void Room::Impl::onHostFrame(const Message& message) {
    if (message.seq > 0) {
        if (message.seq <= lastSeq) {
            return;  // Already had it, before a reconnect
        }
        lastSeq = message.seq;
    }
    if (message.channel == QLatin1String(kRoomChannel)) {
        const QJsonObject& body = message.body;
        const QString reason = body.value(QLatin1String("reason")).toString();
        const QString messageType = message.type;
        if (messageType == u"welcome") {
            onWelcome(body);
        } else if (messageType == u"joined") {
            const Peer peer = peerFromJson(body);
            if (peer.isValid() && peer.id != me.id &&
                std::none_of(joinedPeers.begin(), joinedPeers.end(), [&](const Peer& p) { return p.id == peer.id; })) {
                joinedPeers.append(peer);
                Q_EMIT q->peerJoined(peer);
            }
        } else if (messageType == u"renamed") {
            const QString renamedTo = body.value(QLatin1String("name")).toString().simplified().left(kNameLength);
            if (!renamedTo.isEmpty() && renamedTo != name) {
                name = renamedTo;
                Q_EMIT q->renamed(name);
            }
        } else if (messageType == u"left") {
            removePeerLocally(body.value(QLatin1String("id")).toString(), reason);
        } else if (messageType == u"denied" || messageType == u"removed" || messageType == u"closed") {
            ended = true;
            endReason = reason.isEmpty() ? QStringLiteral("The host ended the connection") : reason;
            finish(endReason);
        } else if (messageType == u"refused") {
            const QString map = body.value(QLatin1String("map")).toString();
            if (!map.isEmpty()) {
                if (StateMap* stateMap = maps.value(map)) {
                    stateMap->refuse(body.value(QLatin1String("key")).toString(), reason);
                }
            } else if (Channel* channel = channels.value(body.value(QLatin1String("channel")).toString())) {
                Q_EMIT channel->refused(body.value(QLatin1String("type")).toString(), reason);
            }
        } else if (messageType == u"key") {
            roomKeys.insert(quint32(body.value(QLatin1String("epoch")).toInteger()), unb64(body.value(QLatin1String("key"))));
            // The one before stays for what was sealed before the change; older ones go.
            const quint32 newest = quint32(body.value(QLatin1String("epoch")).toInteger());
            for (auto it = roomKeys.begin(); it != roomKeys.end();) {
                it = it.key() + 1 < newest ? roomKeys.erase(it) : std::next(it);
            }
        } else if (messageType == u"state") {
            if (StateMap* map = hostMap(body.value(QLatin1String("map")).toString())) {
                map->replace(body.value(QLatin1String("items")).toObject());
            }
        } else if (messageType == u"changed") {
            if (StateMap* map = hostMap(body.value(QLatin1String("map")).toString())) {
                const PeerId by = body.value(QLatin1String("by")).toString();
                Peer peer = q->peer(by);
                if (!peer.isValid()) {
                    peer.id = by;
                }
                map->apply(body.value(QLatin1String("key")).toString(), body.value(QLatin1String("value")), peer,
                           by == me.id);
            }
        } else if (messageType == u"peers.state") {
            if (PeerState* peerState = hostPeerState(body.value(QLatin1String("map")).toString())) {
                const QJsonObject values = body.value(QLatin1String("values")).toObject();
                for (const PeerId& id : peerState->m_values.keys()) {
                    if (!values.contains(id) && id != me.id) {
                        Peer peer = q->peer(id);
                        peer.id = id;
                        peerState->apply(peer, QJsonValue());
                    }
                }
                for (auto it = values.begin(); it != values.end(); ++it) {
                    if (it.key() != me.id) {
                        Peer peer = q->peer(it.key());
                        peer.id = it.key();
                        peerState->apply(peer, it.value());
                    }
                }
            }
        } else if (messageType == u"peer.changed") {
            if (PeerState* peerState = hostPeerState(body.value(QLatin1String("map")).toString())) {
                const PeerId id = body.value(QLatin1String("peer")).toString();
                Peer peer = q->peer(id);
                peer.id = id;
                peerState->apply(peer, body.value(QLatin1String("value")));
            }
        }
        return;
    }
    if (state != State::Open) {
        return;
    }
    if (Channel* channel = channels.value(message.channel)) {
        deliver(channel, message);
    }
}

namespace {

constexpr int kOpenedIdsKept = 4096;
const QString kSealedType = QStringLiteral("sealed");

}  // namespace

void Room::Impl::deliver(Channel* channel, Message message) {
    if (message.type != kSealedType || message.to != me.id) {
        Q_EMIT channel->received(message);
        return;
    }
    // Opened with the sender's key: the host names the sender and never takes that from
    // anyone, and the box only opens if that key's owner sealed it.
    const Peer from = q->peer(message.from);
    const QByteArray box = QByteArray::fromBase64(message.body.value(QLatin1String("box")).toString().toLatin1());
    const std::optional<QByteArray> plain = openFromPeer(profile.identity, from.publicKey, box);
    if (!plain) {
        qCWarning(lcPeers).noquote() << "A private message on" << channel->name() << "from" << message.from
                                     << "didn't open; dropped";
        return;
    }
    const QJsonObject inner = QJsonDocument::fromJson(*plain).object();
    const QString id = inner.value(QLatin1String("id")).toString();
    if (inner.value(QLatin1String("channel")).toString() != channel->name() ||
        inner.value(QLatin1String("to")).toString() != me.id || id.isEmpty() || openedIds.contains(id)) {
        qCWarning(lcPeers).noquote() << "A private message on" << channel->name() << "was for elsewhere or "
                                     << "came twice; dropped";
        return;
    }
    openedIds.insert(id);
    openedOrder.push_back(id);
    while (int(openedOrder.size()) > kOpenedIdsKept) {
        openedIds.remove(openedOrder.front());
        openedOrder.pop_front();
    }
    message.type = inner.value(QLatin1String("type")).toString();
    message.body = inner.value(QLatin1String("body")).toObject();
    message.sealed = true;
    Q_EMIT channel->received(message);
}

bool Room::Impl::sendPrivate(Channel* channel, const QString& messageType, const QJsonObject& body, const PeerId& to) {
    const Peer target = q->peer(to);
    if (!target.isValid() || target.publicKey.isEmpty() || target.id == me.id) {
        return false;
    }
    // Where it is for is sealed in too, so the host can't hand it on elsewhere.
    const QJsonObject inner{{QStringLiteral("id"), randomId(16)},
                            {QStringLiteral("channel"), channel->name()},
                            {QStringLiteral("to"), to},
                            {QStringLiteral("type"), messageType},
                            {QStringLiteral("body"), body}};
    const QByteArray box =
        sealForPeer(profile.identity, target.publicKey, QJsonDocument(inner).toJson(QJsonDocument::Compact));
    if (box.isEmpty()) {
        return false;
    }
    send(channel, kSealedType, {{QStringLiteral("box"), QString::fromLatin1(box.toBase64())}}, {}, to);
    return true;
}

void Room::Impl::removePeerLocally(const PeerId& id, const QString& reason) {
    for (qsizetype i = 0; i < joinedPeers.size(); ++i) {
        if (joinedPeers[i].id == id) {
            const Peer peer = joinedPeers.takeAt(i);
            for (PeerState* peerState : std::as_const(peerStates)) {
                if (peerState->m_values.contains(id)) {
                    peerState->apply(peer, QJsonValue());
                }
            }
            Q_EMIT q->peerLeft(peer, reason);
            return;
        }
    }
}

void Room::Impl::onDisconnected() {
    if (state == State::Closed) {
        return;
    }
    if (ended || !everOpen || joinOptions.reconnectForMs <= 0) {
        finish(endReason.isEmpty() ? QStringLiteral("The connection to the host was lost") : endReason);
        return;
    }
    // Lost the host: try again for a while (docs/done/PEERS.md §7.4).
    if (state != State::Reconnecting) {
        lostSince.start();
        queue->setOpen(false);
        setRoomState(State::Reconnecting);
        qCInfo(lcPeers).noquote() << "Lost the host of room" << name << "; reconnecting";
    }
    if (lostSince.elapsed() > joinOptions.reconnectForMs) {
        finish(QStringLiteral("Lost the connection to the host"));
        return;
    }
    if (retryScheduled) {
        return;
    }
    retryScheduled = true;
    const int delay = std::min(8000, 250 << std::min(retries, 5));
    ++retries;
    QTimer::singleShot(delay, q, [this] {
        retryScheduled = false;
        connectToHost();
    });
}

void Room::Impl::joinerTick() {
    if (state == State::Closed || !socket || !socket->isValid()) {
        return;
    }
    if (heard.isValid() && heard.elapsed() > joinOptions.silenceTimeoutMs) {
        qCInfo(lcPeers) << "The host went silent";
        socket->abort();
        return;
    }
    socket->ping();
}

// --- Both ------------------------------------------------------------------------

void Room::Impl::send(Channel* channel, const QString& messageType, const QJsonObject& body, const QByteArray& bytes,
                      const PeerId& to) {
    if (state == State::Closed) {
        qCWarning(lcPeers).noquote() << "Sent on" << channel->name() << "after the room closed";
        return;
    }
    Message message;
    message.channel = channel->name();
    message.type = messageType;
    message.body = body;
    message.bytes = bytes;
    message.to = to;
    const bool latest = channel->delivery() == Delivery::LatestOnly;
    if (isHost) {
        route(message, latest, nullptr);
        return;
    }
    if (message.to.isEmpty() && channel->delivery() == Delivery::Direct && host.isValid()) {
        message.to = host.id;  // Before the welcome, the host's own Direct channel decides
    }
    queue->push(encodeFrame(message, latest), latest ? latestKey(message) : QString(), true);
}

void Room::Impl::sendToMany(Channel* channel, const QString& messageType, const QJsonObject& body, const QByteArray& bytes,
                            const QList<PeerId>& to) {
    if (!isHost || state == State::Closed || to.isEmpty()) {
        return;
    }
    Message message;
    message.channel = channel->name();
    message.type = messageType;
    message.body = body;
    message.bytes = bytes;
    message.from = me.id;
    const bool latest = channel->delivery() == Delivery::LatestOnly;
    const QSet<PeerId> chosen(to.begin(), to.end());
    broadcast(message, false, latest ? latestKey(message) : QString(), nullptr, [channel, &chosen](const Member* member) {
        return chosen.contains(member->peer.id) &&
               (member->peer.kind != Peer::Kind::Guest || channel->isOpenToGuests());
    });
}

void Room::Impl::sendState(StateMap* map, const QString& key, const QJsonValue& value) {
    if (state == State::Closed) {
        return;
    }
    if (isHost) {
        setState(map, key, value, me, nullptr);
        return;
    }
    QJsonObject body{{QStringLiteral("map"), map->name()}, {QStringLiteral("key"), key}};
    if (!value.isUndefined()) {
        body.insert(QStringLiteral("value"), value);
    }
    queue->push(encodeFrame(control(value.isUndefined() ? QStringLiteral("remove") : QStringLiteral("set"), body)), {},
                true);
}

void Room::Impl::sendPeerState(PeerState* peerState, const QJsonValue& value) {
    if (state == State::Closed) {
        return;
    }
    if (isHost) {
        setPeerState(peerState, me, value, nullptr);
        return;
    }
    peerState->apply(me, value);
    QJsonObject body{{QStringLiteral("map"), peerState->name()}};
    if (!value.isUndefined() && !value.isNull()) {
        body.insert(QStringLiteral("value"), value);
    }
    queue->push(encodeFrame(control(QStringLiteral("peer.set"), body)),
                QStringLiteral("peer.set\n") + peerState->name(), true);
}

void Room::Impl::setRoomState(State next) {
    if (state == next) {
        return;
    }
    state = next;
    Q_EMIT q->stateChanged(next);
}

void Room::Impl::finish(const QString& reason) {
    if (state == State::Closed) {
        return;
    }
    if (pingTimer) {
        pingTimer->stop();
    }
    if (isHost && tcp) {
        tcp->close();
    }
    if (queue) {
        queue->clear();
    }
    setRoomState(State::Closed);
    Q_EMIT q->closed(reason);
}

void Room::Impl::shutdown() {
    // Quietly: the room is being destroyed, so no signals.
    if (pingTimer) {
        pingTimer->stop();
    }
    for (const auto& member : members) {
        if (member->socket) {
            QObject::disconnect(member->socket, nullptr, q, nullptr);
            member->socket->abort();
        }
    }
    members.clear();
    bySocket.clear();
    dead.clear();
    if (socket) {
        QObject::disconnect(socket, nullptr, q, nullptr);
        socket->abort();
    }
    if (tcp) {
        tcp->close();
    }
    state = State::Closed;
}

}  // namespace usdcc::peers
