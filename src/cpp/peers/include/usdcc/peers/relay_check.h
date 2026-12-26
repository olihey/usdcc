#pragma once

// Whether a relay takes this program as a host (docs/done/PEERS.md §5.4). It connects as a room
// hosted through the relay does (docs/PEERS_PROTOCOL.md §11), with the token, and leaves as soon
// as the relay gave a room id: what a host needs is then known to work, the address, TLS,
// the WebSocket getting through whatever is in front of the relay, and the token.
//
// For a program to say when it starts that the relay of its settings works, or why it
// doesn't, and not only once a room is hosted through it. What it finds goes to the log
// (usdcc.peers) as well: "Connected to the relay at …", or a warning with the reason.

#include "usdcc/peers/export.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QUrl>

class QTimer;
class QWebSocket;

namespace usdcc::peers {

class USDCC_PEERS_API RelayCheck : public QObject {
    Q_OBJECT

public:
    // `relay`: its base URL (wss://relay.example or ws://host:port); `token`: what it asks
    // of a host, if anything.
    RelayCheck(const QUrl& relay, const QString& token, QObject* parent = nullptr);
    ~RelayCheck() override;

    // Once. finished() comes later, never from within start().
    void start();
    // How long the relay has to answer, 15 s unless set before start().
    void setTimeout(int milliseconds) { m_timeoutMs = milliseconds; }

Q_SIGNALS:
    // `message`: "Connected to the relay at relay.example (140 ms)", or why it can't be
    // used, as a sentence for the user.
    void finished(bool ok, const QString& message);

private:
    void finish(bool ok, const QString& message);

    QUrl m_relay;
    QString m_token;
    QString m_sslError;  // What the relay's certificate has against it, if anything
    QWebSocket* m_socket = nullptr;
    QTimer* m_timeout = nullptr;
    QElapsedTimer m_elapsed;
    int m_timeoutMs = 15000;
    bool m_opened = false;  // The WebSocket, whether or not the relay then gave a room
    bool m_done = false;
};

}  // namespace usdcc::peers
