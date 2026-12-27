#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <utility>

class QTcpServer;
class QTcpSocket;

namespace usdcc::mcp {

struct HttpRequest {
    QByteArray method;
    QByteArray target;
    QHash<QByteArray, QByteArray> headers;  // lower-case names
    QByteArray body;

    bool has(const QByteArray& name) const { return headers.contains(name); }
    QByteArray value(const QByteArray& name) const { return headers.value(name); }
};

struct HttpReply {
    int status = 200;
    QByteArray body;
    QByteArray type = "application/json";
    QList<std::pair<QByteArray, QByteArray>> headers;  // besides the ones every reply has
};

// A connection whose request has come and whose answer hasn't gone yet.
struct HttpExchange {
    QPointer<QTcpSocket> socket;      // the server's thread only
    std::atomic<bool> gone = false;  // the client closed the connection: nobody waits for the answer
};
using HttpExchangeRef = std::shared_ptr<HttpExchange>;

// The HTTP side of the MCP server (docs/in-progress/MCP.md §5.1): one request a connection, read
// whole and handed over, and one reply. By hand on Qt Network (LGPL-3.0), as Qt HTTP Server is
// GPL-3.0 only (docs/RELEASE.md §6); usdcc::peers::PageServer does the same for a room's page.
//
// Everything here is on the thread the object lives on.
class HttpServer : public QObject {
public:
    explicit HttpServer(QObject* parent = nullptr);
    ~HttpServer() override;

    // Gets each request that came whole; answer() answers it, at once or later.
    std::function<void(const HttpRequest&, const HttpExchangeRef&)> onRequest;

    // Gets one whose client closed the connection before its answer.
    std::function<void(const HttpExchangeRef&)> onGone;

    // On 127.0.0.1 only. The first free port from `port` on, a few tried; 0 is any free one.
    bool listen(quint16 port, QString* error);
    quint16 port() const;

    // Writes the reply and closes the connection once it is sent. Nothing for a client that
    // has gone, or was answered already.
    static void answer(const HttpExchangeRef& exchange, const HttpReply& reply);

    // Drops every connection, after sending what was already written to it.
    void close();

private:
    void accept();
    void read(QTcpSocket* socket);
    void received(QTcpSocket* socket);

    QTcpServer* m_server = nullptr;
    std::deque<QPointer<QTcpSocket>> m_waiting;  // their request hasn't come whole, oldest first
};

}  // namespace usdcc::mcp
