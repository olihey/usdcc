#include "usdcc/mcp/mcp_server.h"

#include "http_server.h"
#include "protocol.h"
#include "python_tools.h"

#include "usdcc/core/log.h"
#include "usdcc/scripting/python_runtime.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QMetaObject>
#include <QObject>
#include <QThread>

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <utility>

namespace usdcc::mcp {

namespace {
using core::LogLevel;

// Calls that wait for the main thread; more are refused.
constexpr int kMaxCalls = 32;

QString busyText() { return QStringLiteral("usdcc is busy running a script. Try again when it has finished."); }

QString whoOf(const QString& client) { return client.isEmpty() ? QStringLiteral("An AI client") : client; }

// A call as a record of its own source, so the Log panel can show only these.
void logCall(const protocol::Call& call, const QString& client, const QJsonObject& result, qint64 ms) {
    core::LogRecord record;
    record.source = "mcp";
    record.category = "usdcc.mcp";
    record.message = QStringLiteral("%1 for %2 (%3 ms)").arg(call.tool, whoOf(client)).arg(ms).toStdString();
    if (result.value("isError").toBool()) {
        record.message += ", failed";
        record.details = result.value("content").toArray().first().toObject().value("text").toString().toStdString();
    }
    core::LogHub::instance().post(std::move(record));
}

// Those a client may call: the ones that only read.
QJsonArray readingTools(const QJsonArray& tools) {
    QJsonArray reading;
    for (const QJsonValue& tool : tools) {
        if (tool.toObject().value("annotations").toObject().value("readOnlyHint").toBool()) reading.append(tool);
    }
    return reading;
}
}  // namespace

struct McpServer::Impl {
    scripting::PythonRuntime& python;
    PythonTools tools;

    // Posting to it runs on the main thread; what's posted is dropped once it's gone.
    std::unique_ptr<QObject> main = std::make_unique<QObject>();
    // Lives on the server's thread, as everything it is given to do.
    HttpServer* http = nullptr;
    QThread thread;
    quint16 port = 0;

    // As tools/list has them, so it's answered whatever the main thread is doing.
    std::mutex listMutex;
    QJsonArray list;

    // The server's thread only.
    bool greeted = false;

    struct Waiting {
        HttpExchangeRef exchange;
        protocol::Call call;
        QString client;
    };
    std::atomic<int> waiting = 0;   // calls queued or running
    std::atomic<bool> calling = false;  // one is running: what Python runs is its own
    std::deque<Waiting> calls;  // the main thread only

    explicit Impl(scripting::PythonRuntime& runtime) : python(runtime), tools(runtime) {}

    // --- Main thread -----------------------------------------------------------------

    void runNext() {
        // Inside a call that turns the event loop itself: its own runNext() goes on after it.
        if (calling || calls.empty()) return;
        const Waiting next = std::move(calls.front());
        calls.pop_front();
        if (next.exchange->gone) {
            --waiting;
        } else if (python.isRunning()) {
            // Delivered by a script's event loop, in the middle of whatever it does.
            finish(next, protocol::failure(busyText()), 0);
        } else {
            QElapsedTimer timer;
            timer.start();
            calling = true;
            const QJsonObject result = tools.call(next.call.tool, next.call.arguments);
            calling = false;
            finish(next, result, timer.elapsed());
        }
        // Through the event loop, so the app stays usable between two calls.
        if (!calls.empty()) QMetaObject::invokeMethod(main.get(), [this]() { runNext(); }, Qt::QueuedConnection);
    }

    void finish(const Waiting& done, const QJsonObject& result, qint64 ms) {
        if (!http) return;  // closed while the call ran, by an event loop it turned
        --waiting;
        logCall(done.call, done.client, result, ms);
        // The reply is made here: a picture's is a few megabytes, and the other thread answers.
        QMetaObject::invokeMethod(
            http, [exchange = done.exchange, reply = protocol::resultOf(done.call, result)]() { HttpServer::answer(exchange, reply); },
            Qt::QueuedConnection);
    }

    // --- The server's thread ---------------------------------------------------------

    void request(const HttpRequest& request, const HttpExchangeRef& exchange) {
        QJsonArray offered;
        {
            const std::lock_guard lock(listMutex);
            offered = list;
        }
        const protocol::Answer answer = protocol::answer(request, offered);
        if (answer.reply.status == 403) {
            USDCC_LOG_WARNING("usdcc.mcp", "Refused a request that isn't from a program on this machine (Origin \"{}\", Host \"{}\")",
                              request.value("origin").left(200).toStdString(), request.value("host").left(200).toStdString());
        }
        if ((answer.opening || answer.call) && !greeted) {
            greeted = true;
            USDCC_LOG_TOAST_AS(LogLevel::Info, "usdcc.mcp", (core::ToastRequest{.title = "AI client connected"}),
                               "{} can read the open stages (Settings > AI)", whoOf(answer.client).toStdString());
        }
        if (!answer.call) {
            HttpServer::answer(exchange, answer.reply);
            return;
        }
        const protocol::Call& call = *answer.call;
        // A script that is running may take long. One started later is met on the main thread.
        if ((python.isRunning() && !calling) || waiting >= kMaxCalls) {
            HttpServer::answer(exchange, protocol::resultOf(call, protocol::failure(busyText())));
            return;
        }
        ++waiting;
        QMetaObject::invokeMethod(
            main.get(), [this, next = Waiting{exchange, call, answer.client}]() {
                calls.push_back(next);
                runNext(); },
            Qt::QueuedConnection);
    }
};

McpServer::McpServer(scripting::PythonRuntime& python) : m_impl(std::make_unique<Impl>(python)) {}

McpServer::~McpServer() { close(); }

bool McpServer::isListening() const { return m_impl->port != 0; }
quint16 McpServer::port() const { return m_impl->port; }
QString McpServer::url() const {
    return isListening() ? QStringLiteral("http://127.0.0.1:%1%2").arg(m_impl->port).arg(QLatin1String(protocol::kPath)) : QString();
}

bool McpServer::listen(quint16 port, QString* error) {
    if (isListening()) return true;
    Impl* impl = m_impl.get();
    const auto listed = [impl](const QJsonArray& tools) {
        const std::lock_guard lock(impl->listMutex);
        impl->list = readingTools(tools);
    };
    if (!impl->tools.start(listed, error)) return false;

    impl->http = new HttpServer;
    impl->http->onRequest = [impl](const HttpRequest& request, const HttpExchangeRef& exchange) { impl->request(request, exchange); };
    impl->http->moveToThread(&impl->thread);
    impl->thread.setObjectName(QStringLiteral("usdcc-mcp"));
    impl->thread.start();
    QString failure;
    QMetaObject::invokeMethod(
        impl->http, [impl, port, &failure]() {
            core::setThreadName("mcp");
            if (impl->http->listen(port, &failure)) impl->port = impl->http->port(); },
        Qt::BlockingQueuedConnection);
    if (isListening()) return true;
    if (error) *error = failure;
    close();
    return false;
}

void McpServer::close() {
    Impl* impl = m_impl.get();
    if (!impl->http) return;
    impl->tools.stop();
    // Deleted on its own thread, after every answer sent so far.
    QMetaObject::invokeMethod(impl->http, [http = impl->http]() { delete http; }, Qt::BlockingQueuedConnection);
    impl->http = nullptr;
    impl->thread.quit();
    impl->thread.wait();
    impl->port = 0;
    // What was still queued for the main thread is dropped with the old one.
    impl->main = std::make_unique<QObject>();
    impl->calls.clear();
    impl->waiting = 0;
    impl->greeted = false;
}

}  // namespace usdcc::mcp
