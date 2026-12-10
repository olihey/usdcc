#include "usdcc/peers/relay_check.h"

#include "log.h"
#include "relay_bridge.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSslError>
#include <QTimer>
#include <QWebSocket>

namespace usdcc::peers {

RelayCheck::RelayCheck(const QUrl& relay, const QString& token, QObject* parent)
    : QObject(parent), m_relay(relay), m_token(token) {
    m_timeout = new QTimer(this);
    m_timeout->setSingleShot(true);
    connect(m_timeout, &QTimer::timeout, this, [this] {
        finish(false, tr("The relay didn't answer within %1 s").arg(qRound(m_timeoutMs / 1000.0)));
    });
}

RelayCheck::~RelayCheck() {
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
    }
}

void RelayCheck::start() {
    if (m_socket || m_done) {
        return;
    }
    if (!m_relay.isValid() || m_relay.host().isEmpty() || (m_relay.scheme() != u"wss" && m_relay.scheme() != u"ws")) {
        QTimer::singleShot(0, this, [this] { finish(false, tr("The relay's URL isn't a ws:// or wss:// URL")); });
        return;
    }
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    connect(m_socket, &QWebSocket::sslErrors, this, [this](const QList<QSslError>& errors) {
        m_sslError = RelayBridge::certificateText(errors, m_relay);
    });
    connect(m_socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (m_socket && m_socket->state() != QAbstractSocket::ConnectedState) {
            finish(false, m_sslError.isEmpty() ? RelayBridge::failureText(*m_socket, m_relay) : m_sslError);
        }
    });
    // The relay's first message to a host is the room's id: it took the host.
    connect(m_socket, &QWebSocket::textMessageReceived, this, [this](const QString& text) {
        if (!QJsonDocument::fromJson(text.toUtf8()).object().value(QStringLiteral("room")).toString().isEmpty()) {
            finish(true, tr("Connected to the relay at %1 (%2 ms)").arg(RelayBridge::nameOf(m_relay)).arg(m_elapsed.elapsed()));
        }
    });
    connect(m_socket, &QWebSocket::connected, this, [this] { m_opened = true; });
    connect(m_socket, &QWebSocket::disconnected, this, [this] {
        // A connection that never opened ends before its error is told (errorOccurred),
        // but the socket has it by now.
        const QString reason = m_socket->closeReason();
        finish(false, !reason.isEmpty()       ? reason
                      : !m_sslError.isEmpty() ? m_sslError
                      : !m_opened && m_socket->error() != QAbstractSocket::UnknownSocketError
                          ? RelayBridge::failureText(*m_socket, m_relay)
                          : tr("The relay closed the connection without giving a room"));
    });
    qCInfo(lcPeers).noquote() << "Checking the relay at" << RelayBridge::nameOf(m_relay);
    m_elapsed.start();
    m_timeout->start(m_timeoutMs);
    m_socket->open(RelayBridge::hostRequest(m_relay, m_token));
}

void RelayCheck::finish(bool ok, const QString& message) {
    if (m_done) {
        return;
    }
    m_done = true;
    m_timeout->stop();
    if (m_socket) {
        // The room the relay made for this goes with the connection.
        m_socket->disconnect(this);
        if (ok) {
            m_socket->close(QWebSocketProtocol::CloseCodeNormal, QStringLiteral("Only checking"));
        } else {
            m_socket->abort();
        }
        m_socket->deleteLater();
        m_socket = nullptr;
    }
    if (ok) {
        qCInfo(lcPeers).noquote() << message + (m_token.isEmpty() ? QStringLiteral(": rooms can be hosted through it")
                                                                  : QStringLiteral(": it takes the token, rooms can "
                                                                                   "be hosted through it"));
    } else {
        qCWarning(lcPeers).noquote() << "The relay at" << RelayBridge::nameOf(m_relay) << "can't be used:" << message;
    }
    Q_EMIT finished(ok, message);
}

}  // namespace usdcc::peers
