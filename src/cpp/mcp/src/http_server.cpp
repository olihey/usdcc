#include "http_server.h"

#include "usdcc/core/log.h"

#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <vector>

namespace usdcc::mcp {

namespace {
constexpr qsizetype kMaxHeadBytes = 16 * 1024;
constexpr qint64 kMaxBodyBytes = 4 * 1024 * 1024;
constexpr int kRequestTimeoutMs = 10'000;
constexpr std::size_t kMaxWaiting = 64;
constexpr int kPortsTried = 16;
const char* const kTimerName = "usdccMcpRequest";

const char* reasonOf(int status) {
    switch (status) {
        case 200: return "OK";
        case 202: return "Accepted";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 411: return "Length Required";
        case 413: return "Content Too Large";
        case 415: return "Unsupported Media Type";
        case 431: return "Request Header Fields Too Large";
        default: return "Error";
    }
}

HttpReply plain(int status, const QByteArray& text) { return {status, text + '\n', "text/plain; charset=utf-8", {}}; }

void write(QTcpSocket* socket, const HttpReply& reply) {
    QByteArray out = "HTTP/1.1 " + QByteArray::number(reply.status) + ' ' + reasonOf(reply.status) + "\r\n";
    if (!reply.body.isEmpty()) out += "Content-Type: " + reply.type + "\r\n";
    out += "Content-Length: " + QByteArray::number(reply.body.size()) + "\r\n";
    for (const auto& [name, value] : reply.headers) out += name + ": " + value + "\r\n";
    out +=
        "Cache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Connection: close\r\n\r\n";
    out += reply.body;
    socket->write(out);
    socket->disconnectFromHost();
}

bool parseHead(const QByteArray& raw, HttpRequest* request) {
    const QList<QByteArray> lines = raw.split('\n');
    const QList<QByteArray> first = lines.first().trimmed().split(' ');
    if (first.size() != 3 || first[0].isEmpty() || first[1].isEmpty() || !first[2].startsWith("HTTP/1.")) return false;
    request->method = first[0];
    request->target = first[1];
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines[i].trimmed();
        if (line.isEmpty()) continue;
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0) return false;
        const QByteArray name = line.left(colon).trimmed().toLower();
        const QByteArray value = line.mid(colon + 1).trimmed();
        // A header given twice reads as one list, which no check here takes for a single value.
        request->headers[name] = request->headers.contains(name) ? request->headers[name] + ", " + value : value;
    }
    return true;
}
}  // namespace

HttpServer::HttpServer(QObject* parent) : QObject(parent), m_server(new QTcpServer(this)) {
    connect(m_server, &QTcpServer::newConnection, this, [this]() { accept(); });
}

HttpServer::~HttpServer() { close(); }

bool HttpServer::listen(quint16 port, QString* error) {
    const int last = port == 0 ? 0 : std::min(port + kPortsTried - 1, 65535);
    for (int candidate = port; candidate <= last; ++candidate) {
        if (m_server->listen(QHostAddress(QHostAddress::LocalHost), quint16(candidate))) return true;
    }
    if (error) *error = m_server->errorString();
    return false;
}

quint16 HttpServer::port() const { return m_server->serverPort(); }

void HttpServer::close() {
    m_server->close();
    for (QTcpSocket* socket : m_server->findChildren<QTcpSocket*>()) {
        socket->flush();
        if (socket->bytesToWrite() > 0) socket->waitForBytesWritten(200);
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    m_waiting.clear();
}

void HttpServer::accept() {
    while (QTcpSocket* socket = m_server->nextPendingConnection()) {
        std::erase_if(m_waiting, [](const QPointer<QTcpSocket>& each) { return !each; });
        // Room for this one: the oldest whose request still hasn't come goes.
        while (m_waiting.size() >= kMaxWaiting) {
            const QPointer<QTcpSocket> oldest = m_waiting.front();
            m_waiting.pop_front();
            if (oldest) oldest->abort();
        }
        m_waiting.push_back(socket);
        // Room for the longest request there may be, and no more is taken from the sender.
        socket->setReadBufferSize(kMaxHeadBytes + 4 + kMaxBodyBytes);
        auto* timer = new QTimer(socket);
        timer->setObjectName(QLatin1String(kTimerName));
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, socket, [socket]() { socket->abort(); });
        timer->start(kRequestTimeoutMs);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { read(socket); });
        if (socket->bytesAvailable() > 0) read(socket);
    }
}

// The request is whole, or refused: the connection waits no longer, and nothing more is read.
void HttpServer::received(QTcpSocket* socket) {
    disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
    std::erase(m_waiting, QPointer<QTcpSocket>(socket));
    delete socket->findChild<QTimer*>(QLatin1String(kTimerName), Qt::FindDirectChildrenOnly);
}

void HttpServer::read(QTcpSocket* socket) {
    // Peeked until the whole request is there, so it is parsed from its start each time.
    const QByteArray head = socket->peek(kMaxHeadBytes + 4);
    const qsizetype end = head.indexOf("\r\n\r\n");
    const auto refuse = [&](const HttpReply& reply) {
        received(socket);
        write(socket, reply);
    };
    if (end < 0) {
        if (head.size() > kMaxHeadBytes) refuse(plain(431, "The request's headers are too long"));
        return;
    }
    HttpRequest request;
    if (!parseHead(head.left(end), &request)) {
        refuse(plain(400, "Not an HTTP request"));
        return;
    }
    if (request.has("transfer-encoding")) {
        refuse(plain(411, "A request needs a Content-Length"));
        return;
    }
    qint64 length = 0;
    if (request.has("content-length")) {
        bool ok = false;
        length = request.value("content-length").toLongLong(&ok);
        if (!ok || length < 0) {
            refuse(plain(400, "Not a Content-Length"));
            return;
        }
    }
    if (length > kMaxBodyBytes) {
        refuse(plain(413, "The request is too long"));
        return;
    }
    if (socket->bytesAvailable() < end + 4 + length) return;
    received(socket);
    socket->read(end + 4);
    request.body = socket->read(length);

    auto exchange = std::make_shared<HttpExchange>();
    exchange->socket = socket;
    connect(socket, &QTcpSocket::disconnected, this, [this, exchange]() {
        exchange->gone = true;
        // Answered, it has no socket any more.
        if (exchange->socket && onGone) onGone(exchange);
    });
    if (onRequest) {
        onRequest(request, exchange);
    } else {
        answer(exchange, plain(404, "Not found"));
    }
}

void HttpServer::answer(const HttpExchangeRef& exchange, const HttpReply& reply) {
    QTcpSocket* socket = exchange->socket;
    exchange->socket = nullptr;
    if (socket && socket->state() == QTcpSocket::ConnectedState) write(socket, reply);
}

}  // namespace usdcc::mcp
