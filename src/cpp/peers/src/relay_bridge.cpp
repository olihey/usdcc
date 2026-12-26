#include "relay_bridge.h"

#include "crypto.h"
#include "log.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QSslCertificate>
#include <QSslError>
#include <QTimer>
#include <QUrlQuery>
#include <QWebSocket>
#include <QtEndian>

#include <algorithm>

namespace usdcc::peers {

namespace {

constexpr char kData = 1;
constexpr char kDataMany = 2;
constexpr char kOpened = 3;
constexpr char kClosed = 4;
constexpr char kPageFile = 5;
constexpr qsizetype kMaxPageFrame = 8 * 1024 * 1024;  // The relay's limit for one message
constexpr int kMaxCopies = 65535;  // Members in one data-to-several frame (a u16)

QByteArray u32(quint32 value) {
    QByteArray bytes(4, Qt::Uninitialized);
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray u16(quint16 value) {
    QByteArray bytes(2, Qt::Uninitialized);
    qToBigEndian(value, bytes.data());
    return bytes;
}

}  // namespace

RelayBridge::RelayBridge(const QUrl& relay, const QString& token, quint16 port, QObject* parent)
    : QObject(parent), m_relay(relay), m_token(token), m_port(port) {
    m_retry = new QTimer(this);
    m_retry->setSingleShot(true);
    connect(m_retry, &QTimer::timeout, this, &RelayBridge::connectToRelay);
}

RelayBridge::~RelayBridge() {
    m_stopped = true;
    for (Member& member : m_members) {
        if (member.socket) {
            member.socket->disconnect(this);
            member.socket->abort();
            member.socket->deleteLater();
        }
    }
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->close(QWebSocketProtocol::CloseCodeNormal, QStringLiteral("The room closed"));
        m_socket->deleteLater();
    }
}

void RelayBridge::start() {
    connectToRelay();
}

QString RelayBridge::roomUrl() const {
    QUrl url = m_relay;
    QString path = url.path();
    if (path.endsWith(u'/')) {
        path.chop(1);
    }
    url.setPath(path + QStringLiteral("/r/") + m_roomId);
    url.setQuery(QString());
    return url.toString();
}

QUrl RelayBridge::pageUrl() const {
    if (m_roomId.isEmpty()) {
        return {};
    }
    QUrl url = m_relay;
    url.setScheme(url.scheme() == u"wss" ? QStringLiteral("https") : QStringLiteral("http"));
    QString path = url.path();
    if (path.endsWith(u'/')) {
        path.chop(1);
    }
    url.setPath(path + QStringLiteral("/r/") + m_roomId + u'/');
    url.setQuery(QString());
    url.setFragment(QString());
    return url;
}

QString RelayBridge::originOf(const QUrl& relay) {
    QUrl url = relay.adjusted(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::RemoveUserInfo);
    const bool secure = url.scheme() == u"wss" || url.scheme() == u"https";
    url.setScheme(secure ? QStringLiteral("https") : QStringLiteral("http"));
    if (url.port() == (secure ? 443 : 80)) {
        url.setPort(-1);
    }
    return url.toString().toLower();
}

void RelayBridge::connectToRelay() {
    if (m_stopped) {
        return;
    }
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->deleteLater();
    }
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    m_socket->setMaxAllowedIncomingMessageSize(64 * 1024 * 1024);
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &RelayBridge::onRelayData);
    connect(m_socket, &QWebSocket::textMessageReceived, this, &RelayBridge::onRelayText);
    connect(m_socket, &QWebSocket::disconnected, this, &RelayBridge::onRelayLost);
    m_socketError.clear();
    m_opened = false;
    connect(m_socket, &QWebSocket::connected, this, [this] { m_opened = true; });
    connect(m_socket, &QWebSocket::sslErrors, this, [this](const QList<QSslError>& errors) {
        // Say why, instead of only "lost the relay", so whoever set it up can tell
        // (docs/done/PEERS.md §14.6).
        m_socketError = certificateText(errors, m_relay);
    });
    connect(m_socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (m_socket && m_socket->state() != QAbstractSocket::ConnectedState) {
            if (m_socketError.isEmpty()) {
                m_socketError = failureText(*m_socket, m_relay);
            }
            onRelayLost();
        }
    });
    qCInfo(lcPeers).noquote() << "Connecting to the relay at" << nameOf(m_relay);
    // The same room as before, so members' links still work.
    m_socket->open(hostRequest(m_relay, m_token, m_roomId));
}

QNetworkRequest RelayBridge::hostRequest(const QUrl& relay, const QString& token, const QString& roomId) {
    QUrl url = relay;
    QString path = url.path();
    if (path.endsWith(u'/')) {
        path.chop(1);
    }
    url.setPath(path + QStringLiteral("/host"));
    if (!roomId.isEmpty()) {
        url.setQuery(QStringLiteral("room=") + roomId);
    }
    QNetworkRequest request(url);
    if (!token.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    }
    return request;
}

QString RelayBridge::nameOf(const QUrl& relay) {
    return relay.port() > 0 ? QStringLiteral("%1:%2").arg(relay.host()).arg(relay.port()) : relay.host();
}

QString RelayBridge::failureText(const QWebSocket& socket, const QUrl& relay) {
    const QString text = socket.errorString();
    // The relay answers a host whose token it doesn't take with 401, which Qt has no code
    // for: it says so in words only ("Unsupported WWW-Authenticate challenges", or the
    // status).
    if (text.contains(u"WWW-Authenticate", Qt::CaseInsensitive) || text.contains(u"authentication", Qt::CaseInsensitive) ||
        text.contains(u"401")) {
        return tr("The relay's token is missing or wrong");
    }
    if (text.contains(u"404")) {
        return tr("There is no relay at this URL (it answers 404)");
    }
    // A relay with TLS ends a connection that starts without it, and says nothing.
    if (socket.error() == QAbstractSocket::RemoteHostClosedError && relay.scheme() == u"ws") {
        return tr("The relay closed the connection without answering. If it has TLS, its URL starts with wss://");
    }
    return tr("Couldn't reach the relay: %1").arg(text);
}

QString RelayBridge::certificateText(const QList<QSslError>& errors, const QUrl& relay) {
    QStringList texts;
    QStringList names;  // The certificate's own, when it is for another name than the URL's
    bool otherName = false;
    for (const QSslError& error : errors) {
        if (error.error() == QSslError::HostNameMismatch) {
            otherName = true;
            names = error.certificate().subjectAlternativeNames().values(QSsl::DnsEntry);
            if (names.isEmpty()) {
                names = error.certificate().subjectInfo(QSslCertificate::CommonName);
            }
        } else {
            texts.append(error.errorString());
        }
    }
    // A good certificate asked for by another of the machine's names: not a matter of
    // trust, and the URL is what to change.
    if (otherName && texts.isEmpty() && !names.isEmpty()) {
        return tr("The relay's certificate is for %1, not for %2: the relay's URL has to use the certificate's name")
            .arg(names.join(QStringLiteral(", ")), relay.host());
    }
    if (otherName) {
        texts.append(tr("it is for another name than %1").arg(relay.host()));
    }
    return tr("The relay's certificate isn't trusted: %1").arg(texts.join(QStringLiteral("; ")));
}

void RelayBridge::onRelayText(const QString& text) {
    const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
    const QString room = message.value(QStringLiteral("room")).toString();
    if (room.isEmpty()) {
        return;
    }
    const bool first = m_roomId.isEmpty();
    if (!first && room != m_roomId) {
        // Someone else took the id meanwhile: the old links lead nowhere now.
        qCWarning(lcPeers).noquote() << "The relay gave this room another id; links made before don't work";
    }
    m_roomId = room;
    m_onRelay = true;
    m_retries = 0;
    qCInfo(lcPeers).noquote() << "Connected to the relay at" << nameOf(m_relay) << "- it has this room as" << room;
    sendPage();
    Q_EMIT ready(room);
}

// [5][u16 name length][name][bytes] for each file (docs/PEERS_PROTOCOL.md §11).
void RelayBridge::sendPage() {
    if (!m_pageFiles) {
        return;
    }
    for (const auto& [name, bytes] : m_pageFiles()) {
        const QByteArray encoded = name.toUtf8();
        if (encoded.isEmpty() || encoded.size() > 255 || 3 + encoded.size() + bytes.size() > kMaxPageFrame) {
            qCWarning(lcPeers).noquote() << "The page's file" << name << "is too big for the relay";
            continue;
        }
        send(QByteArray(1, kPageFile) + u16(quint16(encoded.size())) + encoded + bytes);
    }
}

void RelayBridge::onRelayLost() {
    if (m_stopped || !m_socket) {
        return;
    }
    m_onRelay = false;
    const int code = m_socket->closeCode();
    const QString reason = m_socket->closeReason();
    if (m_socketError.isEmpty() && !m_opened && m_socket->error() != QAbstractSocket::UnknownSocketError) {
        // A connection that never opened ends before its error is told (errorOccurred),
        // but the socket has it by now: nothing listens there, the name isn't known.
        m_socketError = failureText(*m_socket, m_relay);
    }
    m_socket->disconnect(this);
    m_socket->deleteLater();
    m_socket = nullptr;
    // The members reconnect through the relay once it has the room again.
    for (auto it = m_members.begin(); it != m_members.end(); ++it) {
        if (it->socket) {
            it->socket->disconnect(this);
            it->socket->abort();
            it->socket->deleteLater();
        }
    }
    m_members.clear();
    m_batch.clear();
    const int delay = std::min(30000, 500 << std::min(m_retries, 6));
    ++m_retries;
    const QString why = code == QWebSocketProtocol::CloseCodePolicyViolated && !reason.isEmpty() ? reason
                        : !m_socketError.isEmpty()                                               ? m_socketError
                                                                                                 : tr("Lost the connection to the relay");
    qCWarning(lcPeers).noquote() << "The relay at" << nameOf(m_relay) << "-" << why << "- trying again in" << delay << "ms";
    Q_EMIT failed(why, false);
    m_retry->start(delay);
}

void RelayBridge::onRelayData(const QByteArray& data) {
    if (data.isEmpty()) {
        return;
    }
    const char kind = data[0];
    if (data.size() < 5) {
        return;
    }
    const quint32 id = qFromBigEndian<quint32>(data.constData() + 1);
    if (kind == kOpened) {
        // A page's origin follows the member's number (docs/PEERS_PROTOCOL.md §11).
        openMember(id, QString::fromUtf8(data.mid(5)));
    } else if (kind == kData) {
        auto found = m_members.find(id);
        if (found == m_members.end()) {
            return;
        }
        const QByteArray payload = data.mid(5);
        if (found->open) {
            found->socket->sendBinaryMessage(payload);
        } else {
            found->waiting.append(payload);
        }
    } else if (kind == kClosed) {
        auto found = m_members.find(id);
        if (found == m_members.end()) {
            return;
        }
        if (!found->open) {
            // What it sent still waits for the connection: it goes in first.
            found->ended = true;
            return;
        }
        QWebSocket* socket = found->socket;
        m_members.erase(found);
        endMember(socket);
    }
}

void RelayBridge::openMember(quint32 id, const QString& origin) {
    // A page's origin goes on with it: the room takes it for a page, at most a guest.
    auto* socket = new QWebSocket(origin, QWebSocketProtocol::VersionLatest, this);
    socket->setMaxAllowedIncomingMessageSize(64 * 1024 * 1024);
    m_members.insert(id, {socket, {}, false});
    connect(socket, &QWebSocket::connected, this, [this, id] {
        auto found = m_members.find(id);
        if (found == m_members.end()) {
            return;
        }
        found->open = true;
        for (const QByteArray& waiting : std::as_const(found->waiting)) {
            found->socket->sendBinaryMessage(waiting);
        }
        found->waiting.clear();
        if (found->ended) {
            QWebSocket* endedSocket = found->socket;
            m_members.erase(found);
            endMember(endedSocket);
        }
    });
    connect(socket, &QWebSocket::binaryMessageReceived, this, [this, id](const QByteArray& data) { fromRoom(id, data); });
    connect(socket, &QWebSocket::disconnected, this, [this, id, socket] {
        if (!m_members.contains(id)) {
            return;
        }
        m_members.remove(id);
        flush();  // What was meant for it before it ended goes first
        const QByteArray reason = socket->closeReason().toUtf8().left(120);
        send(QByteArray(1, kClosed) + u32(id) + u16(quint16(socket->closeCode())) + reason);
        socket->deleteLater();
    });
    socket->open(QUrl(QStringLiteral("ws://127.0.0.1:%1/ws").arg(m_port)));
}

void RelayBridge::endMember(QWebSocket* socket) {
    if (!socket) {
        return;
    }
    socket->disconnect(this);
    // As the member's own connection would end: the room keeps a peer that lost it for a
    // while, waiting for it to come back (docs/PEERS_PROTOCOL.md §6). close(), not abort():
    // what the member sent last (a message, its leave) is still being written, and the
    // close frame goes after it.
    connect(socket, &QWebSocket::disconnected, socket, &QObject::deleteLater);
    socket->close(QWebSocketProtocol::CloseCodeGoingAway);
    QTimer::singleShot(5000, socket, [socket] { socket->abort(); });
}

void RelayBridge::fromRoom(quint32 id, const QByteArray& data) {
    if (!data.isEmpty() && data[0] == kRoomMarker) {
        // Sealed for the room: the same bytes go to everyone it is for. Gathered, and
        // sent once with the list.
        for (auto& entry : m_batch) {
            if (entry.first == data && !entry.second.contains(id) && entry.second.size() < kMaxCopies) {
                entry.second.append(id);
                return;
            }
        }
        m_batch.append({data, {id}});
        if (!m_flushScheduled) {
            m_flushScheduled = true;
            QTimer::singleShot(1, this, &RelayBridge::flush);
        }
        return;
    }
    // Anything else is this member's alone; what waits for it goes first.
    flush();
    send(QByteArray(1, kData) + u32(id) + data);
}

void RelayBridge::flush() {
    m_flushScheduled = false;
    const auto batch = std::exchange(m_batch, {});
    for (const auto& [bytes, members] : batch) {
        if (members.size() == 1) {
            send(QByteArray(1, kData) + u32(members.first()) + bytes);
            continue;
        }
        QByteArray frame(1, kDataMany);
        frame += u16(quint16(members.size()));
        for (const quint32 member : members) {
            frame += u32(member);
        }
        frame += bytes;
        m_copiesSaved += qint64(members.size() - 1) * bytes.size();
        send(frame);
    }
}

void RelayBridge::send(const QByteArray& frame) {
    if (m_socket && m_socket->isValid()) {
        m_bytesSent += frame.size();
        m_socket->sendBinaryMessage(frame);
    }
}

}  // namespace usdcc::peers
