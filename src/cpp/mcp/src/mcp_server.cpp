#include "usdcc/mcp/mcp_server.h"

#include "http_server.h"
#include "protocol.h"
#include "python_tools.h"

#include "usdcc/core/log.h"
#include "usdcc/scripting/app_module.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/run_capture.h"
#include "usdcc/scripting/script_runner.h"
#include "usdcc/scripting/user_dialog.h"
#include "usdcc/usd/main_menu_actions.h"

#include <QAction>
#include <QCursor>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <string>
#include <utility>

namespace usdcc::mcp {

namespace {
using core::LogLevel;

// Calls that wait for the main thread; more are refused.
constexpr int kMaxCalls = 32;
// `timeout_s` of a tool that has one.
constexpr auto kTimeoutKey = "timeout_s";
constexpr int kDefaultTimeoutS = 60;
constexpr int kMaxTimeoutS = 3600;
// In a tool's result: the main menu entry to trigger (usdcc.mcp._MenuAction).
constexpr auto kMenuActionKey = "menuAction";
// After a call's time is up: how long the main thread has to say that a dialog is what it waits
// for, and then how long the call has to stop.
constexpr int kDialogMs = 300;
constexpr int kStopMs = 3000;
// How often to look whether a menu entry has opened a dialog.
constexpr int kLookMs = 100;
// How much of what a call printed goes with its result: the end of it.
constexpr std::size_t kMaxOutput = 40'000;

QString busyText() { return QStringLiteral("usdcc is busy running a script. Try again when it has finished."); }

QString whoOf(const QString& client) { return client.isEmpty() ? QStringLiteral("An AI client") : client; }

void logAs(std::string message, std::string details) {
    core::LogRecord record;
    record.source = "mcp";
    record.category = "usdcc.mcp";
    record.message = std::move(message);
    record.details = std::move(details);
    core::LogHub::instance().post(std::move(record));
}

// A call as a record of its own source, so the Log panel can show only these.
void logCall(const protocol::Call& call, const QString& client, const QJsonObject& result, qint64 ms) {
    std::string message = QStringLiteral("%1 for %2 (%3 ms)").arg(call.tool, whoOf(client)).arg(ms).toStdString();
    std::string details;
    if (result.value("isError").toBool()) {
        message += ", failed";
        details = result.value("content").toArray().first().toObject().value("text").toString().toStdString();
    }
    logAs(std::move(message), std::move(details));
}

// What an editing call is about to run, written before it does: it is there after a crash too.
void logStart(const protocol::Call& call, const QString& client, const QString& step) {
    const QJsonValue code = call.arguments.value("code");
    logAs(QStringLiteral("%1 for %2: %3").arg(call.tool, whoOf(client), step).toStdString(),
          code.isString() ? code.toString().toStdString() : QJsonDocument(call.arguments).toJson(QJsonDocument::Compact).toStdString());
}

bool onlyReads(const QJsonValue& tool) { return tool.toObject().value("annotations").toObject().value("readOnlyHint").toBool(); }

// What a call printed and logged, as text: a line each, and what isn't from print() with its
// level and category.
class Output {
public:
    void add(const core::LogRecord& record) {
        if (record.category != "python.stdout" && record.category != "python.stderr") {
            m_text += '[';
            m_text += core::logLevelName(record.level);
            m_text += "] " + record.category + ": ";
        }
        m_text += record.message + '\n';
        if (!record.details.empty()) m_text += record.details + '\n';
        // Rarely, as each time moves the rest.
        if (m_text.size() > 2 * kMaxOutput) shorten();
    }
    QString text() {
        if (m_text.size() > kMaxOutput) shorten();
        const QString text = QString::fromStdString(m_text).trimmed();
        return m_shortened ? QStringLiteral("... (only the end)\n") + text : text;
    }

private:
    // To whole lines, where there are any.
    void shorten() {
        const std::size_t from = m_text.size() - kMaxOutput;
        const std::size_t line = m_text.find('\n', from);
        m_text.erase(0, line == std::string::npos || line + 1 == m_text.size() ? from : line + 1);
        m_shortened = true;
    }

    std::string m_text;
    bool m_shortened = false;
};

// A tool's result: `object`, as text.
QJsonObject asText(const QJsonObject& object) {
    const QString text = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
    return {{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}}, {"isError", false}};
}

// `result` of a menu entry, with the dialog it has opened, if any.
QJsonObject withDialog(QJsonObject result, const QString& dialog) {
    if (dialog.isEmpty()) return result;
    result["waits_for_the_user"] = dialog;
    result["note"] = "Only the user can go on there. screenshot shows it, unless it is one of the system's own; get_log says how it ended.";
    return result;
}

// The user sees that the app is at work.
struct BusyCursor {
    BusyCursor() { QGuiApplication::setOverrideCursor(Qt::WaitCursor); }
    ~BusyCursor() { QGuiApplication::restoreOverrideCursor(); }
    BusyCursor(const BusyCursor&) = delete;
    BusyCursor& operator=(const BusyCursor&) = delete;
};
}  // namespace

struct McpServer::Impl {
    McpServer& owner;
    scripting::PythonRuntime& python;
    scripting::ScriptRunner& runner;
    PythonTools tools;
    LastCall last;

    // Posting to it runs on the main thread; what's posted is dropped once it's gone.
    std::unique_ptr<QObject> main = std::make_unique<QObject>();
    // Lives on the server's thread, as everything it is given to do.
    HttpServer* http = nullptr;
    QThread thread;
    quint16 port = 0;
    int opened = 0;  // counts close(): a call can close the server it came through

    std::atomic<Access> access = Access::Read;
    // Every tool as tools/list has them, so it's answered whatever the main thread is doing.
    std::mutex listMutex;
    QJsonArray list;

    // The server's thread only.
    bool greeted = false;

    struct Waiting {
        HttpExchangeRef exchange;
        protocol::Call call;
        QString client;
    };
    std::atomic<int> waiting = 0;       // calls queued or running
    std::atomic<bool> calling = false;  // one is running: what Python runs is its own
    std::deque<Waiting> calls;          // the main thread only

    // The call the main thread runs, so that only this one is stopped, not a script after it.
    std::mutex runningMutex;
    HttpExchangeRef running;

    Impl(McpServer& server, scripting::PythonRuntime& runtime, scripting::ScriptRunner& scripts)
        : owner(server), python(runtime), runner(scripts), tools(runtime) {}

    // --- Any thread ------------------------------------------------------------------

    protocol::Offer offer() {
        protocol::Offer offered;
        offered.full = access == Access::Full;
        const std::lock_guard lock(listMutex);
        for (const QJsonValue& tool : list) {
            if (offered.full || onlyReads(tool)) {
                offered.tools.append(tool);
            } else {
                offered.withheld << tool.toObject().value("name").toString();
            }
        }
        return offered;
    }

    QJsonObject described(const QString& name) {
        const std::lock_guard lock(listMutex);
        for (const QJsonValue& tool : list) {
            if (tool.toObject().value("name").toString() == name) return tool.toObject();
        }
        return {};
    }

    void setRunning(const HttpExchangeRef& exchange) {
        const std::lock_guard lock(runningMutex);
        running = exchange;
    }

    // --- Main thread -----------------------------------------------------------------

    void runNext() {
        // Inside a call that turns the event loop itself: its own runNext() goes on after it.
        if (calling || calls.empty()) return;
        const Waiting next = std::move(calls.front());
        calls.pop_front();
        const int from = opened;
        if (next.exchange->gone) {
            --waiting;
        } else if (python.isRunning()) {
            // Delivered by a script's event loop, in the middle of whatever it does.
            finish(next, protocol::failure(busyText()), 0);
        } else {
            const QJsonObject tool = described(next.call.tool);
            const QString step = tools.step(next.call.tool, next.call.arguments, access == Access::Full);
            QString refusal = onlyReads(tool) ? QString() : whyNotNow(next.call.tool);
            QElapsedTimer timer;
            timer.start();
            QJsonObject result;
            if (refusal.isEmpty()) {
                calling = true;
                startTimeout(next, tool);
                result = step.isEmpty() ? run(next, access == Access::Full) : runAsStep(next, step);
                calling = false;
                const QJsonObject entry = result.take(kMenuActionKey).toObject();
                const QString said = (entry.isEmpty() ? step : entry.value("step").toString()).section(QStringLiteral("AI: "), 1);
                last = {next.client, said.isEmpty() ? next.call.tool : said, {}};
                last.since.start();
                if (!entry.isEmpty()) result = trigger(next, entry.value("path").toString(), entry.value("step").toString());
            } else {
                result = protocol::failure(refusal);
            }
            if (from == opened) finish(next, result, timer.elapsed());
            owner.called();
        }
        // Through the event loop, so the app stays usable between two calls.
        if (!calls.empty()) QMetaObject::invokeMethod(main.get(), [this]() { runNext(); }, Qt::QueuedConnection);
    }

    // Why a tool that isn't only reading can't run now; empty when it can.
    QString whyNotNow(const QString& tool) const {
        // It was Full when the call came.
        if (access != Access::Full) return protocol::withheldText(tool);
        if (const QString dialog = scripting::openDialogText(); !dialog.isEmpty()) {
            return dialog + QStringLiteral(" Only the reading tools and screenshot work until the user has closed it.");
        }
        if (runner.isMidEdit()) return QStringLiteral("The user is in the middle of an edit, such as a drag. Try again in a moment.");
        return {};
    }

    // The tool itself. The app counts as running Python meanwhile, and the call can be stopped
    // as a script can.
    QJsonObject run(const Waiting& next, bool full) {
        const scripting::PythonRuntime::Stoppable stoppable(python);
        setRunning(next.exchange);
        // One that left before that has asked nobody to stop.
        const QJsonObject result = next.exchange->gone ? protocol::failure(QStringLiteral("The client has gone")) : tools.call(next.call.tool, next.call.arguments, full);
        setRunning(nullptr);
        return result;
    }

    QJsonObject runAsStep(const Waiting& next, const QString& step) {
        const BusyCursor busy;
        return asStep(next, step, [&]() { return run(next, true); });
    }

    // A main menu entry, triggered as a click does, which the tool invoke_action has asked for. No
    // Python runs around it and no call is under way, so when it opens a dialog, the client is
    // told at once, and its reading calls go on while the user answers.
    QJsonObject trigger(const Waiting& next, const QString& path, const QString& step) {
        const int from = opened;
        QTimer look;
        QObject::connect(&look, &QTimer::timeout, main.get(), [this, &look, &next, path, from]() {
            const QString dialog = scripting::openDialogText();
            if (dialog.isEmpty() || from != opened) return;
            look.stop();
            reply(next, asText(withDialog({{"path", path}}, dialog)));
            owner.called();
        });
        look.start(kLookMs);
        // Those that came behind it: the dialog's event loop runs them.
        if (!calls.empty()) QMetaObject::invokeMethod(main.get(), [this]() { runNext(); }, Qt::QueuedConnection);
        return asStep(next, step, [&path]() {
            const scripting::AppContext* app = scripting::currentAppContext();
            if (!app || !app->mainWindow) return protocol::failure(QStringLiteral("usdcc has no menu here"));
            for (const usd::MainMenuEntry& entry : usd::mainMenuEntries(*app->mainWindow)) {
                if (entry.path != path || !entry.action->isEnabled()) continue;
                const QPointer<QAction> action = entry.action;
                action->trigger();
                QJsonObject done{{"path", path}};
                if (action && action->isCheckable()) done["checked"] = action->isChecked();
                // One that is open still, as it came up without waiting for its answer.
                return asText(withDialog(done, scripting::openDialogText()));
            }
            return protocol::failure(QStringLiteral("The menu has no %1 any more").arg(path));
        });
    }

    // Runs `work` as one undo step. Its result ends with a report: what it printed, and the undo
    // steps there are now.
    QJsonObject asStep(const Waiting& next, const QString& step, const std::function<QJsonObject()>& work) {
        logStart(next.call, next.client, step);
        Output output;
        QJsonObject result;
        bool ok = false;
        {
            const scripting::RunCapture capture([&output](const core::LogRecord& record) { output.add(record); });
            try {
                ok = runner.runAsOneStep(step, [&]() {
                    result = work();
                    return !result.value("isError").toBool();
                });
            } catch (const std::exception& problem) {
                result = protocol::failure(QString::fromUtf8(problem.what()));
            }
        }
        QJsonObject report{{"undo_steps", runner.lastUndoSteps()}};
        if (runner.lastUndoSteps() > 0) report["undo_step"] = ok ? step : QStringLiteral("%1 (failed)").arg(step);
        if (const QString text = output.text(); !text.isEmpty()) report["output"] = text;
        QJsonArray content = result.value("content").toArray();
        content.append(QJsonObject{{"type", "text"}, {"text", QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact))}});
        result["content"] = content;
        return result;
    }

    // Counts down for a tool with a `timeout_s`, on the server's thread, as this one is at work.
    void startTimeout(const Waiting& call, const QJsonObject& tool) {
        const QJsonObject parameter = tool.value("inputSchema").toObject().value("properties").toObject().value(kTimeoutKey).toObject();
        if (parameter.isEmpty()) return;
        const int asked = call.call.arguments.value(kTimeoutKey).toInt(parameter.value("default").toInt(kDefaultTimeoutS));
        const int seconds = std::clamp(asked, 1, kMaxTimeoutS);
        QMetaObject::invokeMethod(
            http, [this, call, seconds]() { QTimer::singleShot(seconds * 1000, http, [this, call, seconds]() { timeIsUp(call, seconds); }); },
            Qt::QueuedConnection);
    }

    void finish(const Waiting& done, const QJsonObject& result, qint64 ms) {
        --waiting;
        logCall(done.call, done.client, result, ms);
        reply(done, result);
    }

    // The reply is made here: a picture's is a few megabytes, and the other thread answers.
    // Nothing for one that was answered already.
    void reply(const Waiting& to, const QJsonObject& result) {
        QMetaObject::invokeMethod(
            http, [exchange = to.exchange, reply = protocol::resultOf(to.call, result)]() { HttpServer::answer(exchange, reply); },
            Qt::QueuedConnection);
    }

    // --- The server's thread ---------------------------------------------------------

    // Asks the call to stop: a KeyboardInterrupt in it, between two Python instructions.
    void stop(const HttpExchangeRef& exchange) {
        const std::lock_guard lock(runningMutex);
        if (running == exchange) python.stop();
    }

    void timeIsUp(const Waiting& call, int seconds) {
        if (!call.exchange->socket) return;  // answered, or its client has gone
        // Delivered only if the call turns the event loop, as a dialog of its own does.
        QMetaObject::invokeMethod(
            main.get(), [this, call, seconds]() {
                const QString dialog = scripting::openDialogText();
                if (dialog.isEmpty()) return;
                reply(call, protocol::failure(QStringLiteral("Still running after %1 s, and it waits for the user. %2 It goes on when that is closed; get_log says how it ended.").arg(seconds).arg(dialog)));
            },
            Qt::QueuedConnection);
        QTimer::singleShot(kDialogMs, http, [this, call, seconds]() {
            if (!call.exchange->socket) return;
            stop(call.exchange);
            QTimer::singleShot(kStopMs, http, [call, seconds]() {
                const QString text = QStringLiteral(
                                         "Still running after %1 s, inside one long operation. It is stopped as soon as that ends; until then other calls "
                                         "wait. get_log says how it ended.")
                                         .arg(seconds);
                HttpServer::answer(call.exchange, protocol::resultOf(call.call, protocol::failure(text)));
            });
        });
    }

    void request(const HttpRequest& request, const HttpExchangeRef& exchange) {
        const protocol::Offer offered = offer();
        const protocol::Answer answer = protocol::answer(request, offered);
        if (answer.reply.status == 403) {
            USDCC_LOG_WARNING("usdcc.mcp", "Refused a request that isn't from a program on this machine (Origin \"{}\", Host \"{}\")",
                              request.value("origin").left(200).toStdString(), request.value("host").left(200).toStdString());
        }
        if ((answer.opening || answer.call) && !greeted) {
            greeted = true;
            USDCC_LOG_TOAST_AS(LogLevel::Info, "usdcc.mcp", (core::ToastRequest{.title = "AI client connected"}), "{} can {} (Settings > AI)",
                               whoOf(answer.client).toStdString(), offered.full ? "change the open stages and run Python" : "read the open stages");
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

McpServer::McpServer(scripting::PythonRuntime& python, scripting::ScriptRunner& runner) : m_impl(std::make_unique<Impl>(*this, python, runner)) {}

McpServer::~McpServer() { close(); }

bool McpServer::isListening() const { return m_impl->port != 0; }
quint16 McpServer::port() const { return m_impl->port; }
QString McpServer::url() const {
    return isListening() ? QStringLiteral("http://127.0.0.1:%1%2").arg(m_impl->port).arg(QLatin1String(protocol::kPath)) : QString();
}

void McpServer::setAccess(Access access) { m_impl->access = access; }
Access McpServer::access() const { return m_impl->access; }
const McpServer::LastCall& McpServer::lastCall() const { return m_impl->last; }

bool McpServer::listen(quint16 port, QString* error) {
    if (isListening()) return true;
    Impl* impl = m_impl.get();
    const auto listed = [impl](const QJsonArray& tools) {
        const std::lock_guard lock(impl->listMutex);
        impl->list = tools;
    };
    if (!impl->tools.start(listed, error)) return false;

    impl->http = new HttpServer;
    impl->http->onRequest = [impl](const HttpRequest& request, const HttpExchangeRef& exchange) { impl->request(request, exchange); };
    impl->http->onGone = [impl](const HttpExchangeRef& exchange) { impl->stop(exchange); };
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
    ++impl->opened;
    impl->greeted = false;
}

}  // namespace usdcc::mcp
