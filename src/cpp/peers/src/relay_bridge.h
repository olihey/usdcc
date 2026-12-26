#pragma once

// A room hosted through a relay (docs/done/PEERS.md §5.4, docs/PEERS_PROTOCOL.md §11). The host
// connects out to the relay and gets a room id there; each member that connects to that room comes
// in over the same connection. The bridge gives each such member a WebSocket of its own to
// the room's port on the loopback, so the room takes it like any member, and passes the
// bytes both ways. The relay can't read them: they are sealed for the connection or the
// room before they leave.
//
// A message to everyone, sealed once for the room (the same bytes for each member), goes
// to the relay once with the list of members it is for, and the relay copies it: a host on
// a home connection doesn't upload it once per member. A member's own messages keep their
// order: what waits to go as one copy is sent before anything else for that member.
//
// A room that takes guests gives the bridge its page (setPageFiles()): the bridge sends
// the files to the relay each time it has the room, and the relay serves them at
// <relay>/r/<id>/. A page's WebSocket comes with its origin, which the bridge's loopback
// connection carries on, so the room knows it for a page (docs/PEERS_PROTOCOL.md §11).
//
// If the connection to the relay is lost, the members' loopback connections end (they
// reconnect through the relay and catch up, docs/PEERS_PROTOCOL.md §6), and the bridge connects
// again, asking for the same room id.

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QNetworkRequest>
#include <QObject>
#include <QSslError>
#include <QString>
#include <QUrl>

#include <functional>

class QTimer;
class QWebSocket;

namespace usdcc::peers {

class RelayBridge : public QObject {
    Q_OBJECT

public:
    // `relay`: the relay's base URL (wss://relay.example or ws://host:port); `token`: what
    // it asks of a host, if anything; `port`: the room's own, on 127.0.0.1.
    RelayBridge(const QUrl& relay, const QString& token, quint16 port, QObject* parent = nullptr);
    ~RelayBridge() override;

    void start();
    // The room id to ask the relay for, one it gave before: before start(). The relay gives
    // it again unless another room has it.
    void setRoomId(const QString& id) { m_roomId = id; }
    // The room id the relay gave, once it has (ready()); before, the one asked for.
    QString roomId() const { return m_roomId; }
    // <relay>/r/<room id>: where members connect.
    QString roomUrl() const;
    // http(s)://<relay>/r/<room id>/: where the relay serves the guests' page.
    QUrl pageUrl() const;
    // The relay's origin as a page served by it has it: "https://relay.example".
    static QString originOf(const QUrl& relay);
    // The guests' page, as (plain file name, bytes), "index.html" among them; read each
    // time the relay has the room. Unset: the relay serves no page.
    using PageFiles = QList<QPair<QString, QByteArray>>;
    void setPageFiles(std::function<PageFiles()> files) { m_pageFiles = std::move(files); }
    // The relay has the room now: given an id, and not lost since.
    bool isReady() const { return m_onRelay && !m_roomId.isEmpty(); }

    // What a host opens on a relay: <relay>/host, with the token if there is one, and the
    // room id it had before to get that one again. RelayCheck (relay_check.h) opens it too.
    static QNetworkRequest hostRequest(const QUrl& relay, const QString& token, const QString& roomId = {});
    // A relay for the log and for messages: its host, with the port if the URL has one.
    // Never the whole URL, whose path or query may be somebody's secret.
    static QString nameOf(const QUrl& relay);
    // Why a connection to the relay that never opened didn't, as a sentence for the user:
    // a wrong token and a relay with TLS asked without it are told apart from the rest.
    static QString failureText(const QWebSocket& socket, const QUrl& relay);
    // A relay whose certificate this machine doesn't trust, or one that is for another
    // name than the URL's: that one names the certificate's, which the URL has to use.
    static QString certificateText(const QList<QSslError>& errors, const QUrl& relay);

    // Bytes to and from the relay, as counted here (for the log and the tests).
    qint64 bytesSent() const { return m_bytesSent; }
    qint64 copiesSaved() const { return m_copiesSaved; }

Q_SIGNALS:
    void ready(const QString& roomId);
    // The relay can't be reached, was lost, or turned the host down (a wrong token: the
    // relay answers 401). The bridge keeps trying, waiting longer each time.
    void failed(const QString& reason, bool final);

private:
    struct Member {
        QWebSocket* socket = nullptr;
        QList<QByteArray> waiting;  // From the member, before the loopback connection is open
        bool open = false;
        bool ended = false;  // The member left the relay before the loopback connection opened
    };

    // Ends a member's loopback connection once what it sent has gone in.
    void endMember(QWebSocket* socket);

    void connectToRelay();
    void onRelayData(const QByteArray& data);
    void onRelayText(const QString& text);
    void onRelayLost();
    void openMember(quint32 id, const QString& origin);
    void sendPage();
    void closeMember(quint32 id, int code, const QString& reason);
    void fromRoom(quint32 id, const QByteArray& data);
    void flush();
    void send(const QByteArray& frame);

    QUrl m_relay;
    QString m_token;
    QString m_socketError;  // Why the last connection to the relay failed, if it said
    quint16 m_port;
    QWebSocket* m_socket = nullptr;
    QString m_roomId;  // Kept when the relay is lost, to ask for it again
    bool m_onRelay = false;
    bool m_opened = false;  // The connection to the relay, this time
    QHash<quint32, Member> m_members;
    // Room envelopes waiting to go as one copy, in the order they came: the bytes, and
    // the members they are for.
    QList<QPair<QByteArray, QList<quint32>>> m_batch;
    bool m_flushScheduled = false;
    int m_retries = 0;
    bool m_stopped = false;
    QTimer* m_retry = nullptr;
    std::function<PageFiles()> m_pageFiles;
    qint64 m_bytesSent = 0;
    qint64 m_copiesSaved = 0;
};

}  // namespace usdcc::peers
