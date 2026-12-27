// The MCP server AI clients see the app through (docs/in-progress/MCP.md §9), over real HTTP. The
// client is on a thread of its own, as an AI client is a process of its own, while the main
// thread turns the event loop the calls are queued to.
#include "python_test_app.h"
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/mcp/client_mark.h"
#include "usdcc/mcp/mcp_server.h"
#include "usdcc/mcp/mcp_service.h"
#include "usdcc/scripting/app_module.h"
#include "usdcc/scripting/plugin_manager.h"
#include "usdcc/scripting/plugin_manager_side_panel.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/script_runner.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTreeWidget>
#include <QUndoStack>
#include <QWidgetAction>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using usdcc::mcp::Access;
using usdcc::mcp::McpServer;
using usdcc::mcp::McpService;
using usdcc::test::pythonTestApp;

namespace {
constexpr int kTimeoutMs = 15000;
constexpr auto kVersion = "2026-07-28";

using Headers = std::vector<std::pair<QByteArray, QByteArray>>;

struct Reply {
    int status = 0;  // 0 when none came
    QByteArray head;
    QByteArray body;

    QJsonObject json() const { return QJsonDocument::fromJson(body).object(); }
    QJsonObject result() const { return json().value("result").toObject(); }
    int errorCode() const { return json().value("error").toObject().value("code").toInt(); }
    // What an editing call says of itself, after its result.
    QJsonObject report() const { return QJsonDocument::fromJson(result().value("content").toArray().last().toObject().value("text").toString().toUtf8()).object(); }
    // The first text of a tool's result.
    QString text() const { return result().value("content").toArray().first().toObject().value("text").toString(); }
    QJsonObject data() const { return QJsonDocument::fromJson(text().toUtf8()).object(); }
    bool failed() const { return result().value("isError").toBool(); }
};

// One request on a connection of its own, as the server closes it after the reply.
Reply send(quint16 port, const QByteArray& method, const QByteArray& body, const Headers& headers, const QByteArray& path = "/mcp") {
    QTcpSocket socket;
    socket.connectToHost(QStringLiteral("127.0.0.1"), port);
    if (!socket.waitForConnected(5000)) return {};
    QByteArray out = method + ' ' + path + " HTTP/1.1\r\n";
    bool host = false;
    for (const auto& [name, value] : headers) {
        host = host || name.toLower() == "host";
        out += name + ": " + value + "\r\n";
    }
    if (!host) out += "Host: 127.0.0.1:" + QByteArray::number(port) + "\r\n";
    out += "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
    socket.write(out);
    QByteArray all;
    while (socket.waitForReadyRead(kTimeoutMs)) all += socket.readAll();
    all += socket.readAll();
    const qsizetype end = all.indexOf("\r\n\r\n");
    if (end < 0) return {};
    return {all.mid(9, 3).toInt(), all.left(end), all.mid(end + 4)};
}

QByteArray text(const QJsonObject& object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }

// A request of the 2026-07-28 form, with its headers.
struct Modern {
    QJsonObject message;
    Headers headers;

    explicit Modern(const char* method, QJsonObject params = {}) {
        params["_meta"] = QJsonObject{{"io.modelcontextprotocol/protocolVersion", kVersion},
                                      {"io.modelcontextprotocol/clientInfo", QJsonObject{{"name", "test-client"}, {"title", "Test Client"}, {"version", "1"}}},
                                      {"io.modelcontextprotocol/clientCapabilities", QJsonObject{}}};
        message = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", method}, {"params", params}};
        headers = {{"Content-Type", "application/json"}, {"Accept", "application/json, text/event-stream"}, {"MCP-Protocol-Version", kVersion}, {"Mcp-Method", method}};
        if (params.contains("name")) headers.emplace_back("Mcp-Name", params.value("name").toString().toUtf8());
    }
    Reply post(quint16 port) const { return send(port, "POST", text(message), headers); }
};

Reply callTool(quint16 port, const char* name, const QJsonObject& arguments = {}) {
    return Modern("tools/call", {{"name", name}, {"arguments", arguments}}).post(port);
}

QStringList namesIn(const Reply& list) {
    QStringList names;
    for (const QJsonValue& tool : list.result().value("tools").toArray()) names << tool.toObject().value("name").toString();
    return names;
}

// `work` on a thread, the event loop here until it's done.
void talk(const std::function<void()>& work) {
    std::atomic<bool> done = false;
    std::thread thread([&] {
        work();
        done = true;
    });
    QElapsedTimer timer;
    timer.start();
    while (!done && timer.elapsed() < 60000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    CHECK(done, "the client finished in time");
    thread.join();
}

struct Bench {
    McpServer server{pythonTestApp().python, pythonTestApp().runner};
    quint16 port = 0;

    explicit Bench(Access access = Access::Read) {
        server.setAccess(access);
        QString error;
        CHECK(server.listen(0, &error), "it listens: %s", qPrintable(error));
        port = server.port();
    }
};

bool runPython(const std::string& code) { return pythonTestApp().python.runString(code); }
}  // namespace

USDCC_TEST(mcp_opens_in_both_forms) {
    const Bench bench;
    Reply discover, initialize, older, ping, initialized, namedMethod, listed, legacyListed, legacyCall;
    talk([&] {
        discover = Modern("server/discover").post(bench.port);
        const Headers plain = {{"Content-Type", "application/json"}};
        const Headers legacy = {{"Content-Type", "application/json"}, {"MCP-Protocol-Version", "2025-11-25"}};
        const auto open = [](const char* version) {
            return text({{"jsonrpc", "2.0"}, {"id", "a"}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", version}, {"capabilities", QJsonObject{}}, {"clientInfo", QJsonObject{{"name", "old"}, {"version", "1"}}}}}});
        };
        initialize = send(bench.port, "POST", open("2025-06-18"), plain);
        older = send(bench.port, "POST", open("2024-11-05"), plain);
        initialized = send(bench.port, "POST", R"({"jsonrpc":"2.0","method":"notifications/initialized"})", legacy);
        Headers named = legacy;
        named.emplace_back("Mcp-Method", "notifications/initialized");
        namedMethod = send(bench.port, "POST", R"({"jsonrpc":"2.0","method":"notifications/initialized"})", named);
        ping = send(bench.port, "POST", R"({"jsonrpc":"2.0","id":2,"method":"ping"})", legacy);
        listed = Modern("tools/list").post(bench.port);
        legacyListed = send(bench.port, "POST", R"({"jsonrpc":"2.0","id":3,"method":"tools/list"})", legacy);
        legacyCall = send(bench.port, "POST", R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"get_app_state"}})", legacy);
    });
    const QJsonObject found = discover.result();
    CHECK(discover.status == 200 && found.value("resultType") == "complete" && found.value("supportedVersions").toArray().contains(kVersion),
          "server/discover: %s", discover.body.constData());
    CHECK(found.value("capabilities").toObject().contains("tools") && found.contains("ttlMs") && found.value("cacheScope") == "private" &&
              found.value("_meta").toObject().value("io.modelcontextprotocol/serverInfo").toObject().value("name") == "usdcc" &&
              found.value("instructions").toString().contains("get_app_state"),
          "with everything it has to have");
    CHECK(initialize.status == 200 && initialize.json().value("id") == "a" && initialize.result().value("protocolVersion") == "2025-06-18" &&
              initialize.result().value("serverInfo").toObject().value("name") == "usdcc" && !initialize.head.contains("Mcp-Session-Id"),
          "initialize, in the version asked for and without a session: %s", initialize.body.constData());
    CHECK(older.result().value("protocolVersion") == "2025-11-25", "a version it doesn't have gets its newest of that form");
    CHECK(initialized.status == 202 && initialized.body.isEmpty(), "a notification is accepted, without a body: %d", initialized.status);
    CHECK(namedMethod.status == 202, "the version header says which form it is, whatever other headers there are: %d %s", namedMethod.status, namedMethod.body.constData());
    CHECK(ping.status == 200 && ping.json().value("result").isObject(), "ping");
    CHECK(namesIn(listed) == QStringList({"get_app_state", "list_prims", "get_prim", "get_layers", "get_log", "screenshot", "python_api", "validate_stage", "list_actions"}),
          "the tools that read: %s", qPrintable(namesIn(listed).join(' ')));
    CHECK(namesIn(legacyListed) == namesIn(listed) && !legacyListed.result().contains("resultType"), "the same tools in the older form");
    CHECK(legacyCall.status == 200 && !legacyCall.failed() && legacyCall.data().contains("stages"), "and calls: %s", legacyCall.body.constData());
    const QJsonObject tool = listed.result().value("tools").toArray().at(1).toObject();
    const QJsonObject schema = tool.value("inputSchema").toObject();
    CHECK(tool.value("annotations").toObject().value("readOnlyHint").toBool() && schema.value("type") == "object" &&
              schema.value("properties").toObject().value("limit").toObject().value("type") == "integer" &&
              !schema.value("properties").toObject().value("limit").toObject().value("description").toString().isEmpty() &&
              schema.value("required").toArray().isEmpty(),
          "a tool's schema comes from its signature: %s", text(tool).constData());
}

USDCC_TEST(mcp_refuses_what_the_protocol_refuses) {
    const Bench bench;
    Reply wrongVersionHeader, noVersionHeader, wrongMethod, wrongName, noName, encodedName, unsupported, noMeta, unknownMethod, modernInitialize, unknownTool, broken, batch, get, elsewhere,
        plainText, listArguments, tooLong;
    talk([&] {
        const auto with = [&](Modern request, const QByteArray& name, const QByteArray& value) {
            std::erase_if(request.headers, [&](const auto& header) { return header.first == name; });
            if (!value.isNull()) request.headers.emplace_back(name, value);
            return request.post(bench.port);
        };
        const Modern list("tools/list");
        const Modern call("tools/call", {{"name", "get_app_state"}});
        wrongVersionHeader = with(list, "MCP-Protocol-Version", "2025-11-25");
        noVersionHeader = with(list, "MCP-Protocol-Version", {});
        wrongMethod = with(list, "Mcp-Method", "tools/call");
        wrongName = with(call, "Mcp-Name", "get_prim");
        noName = with(call, "Mcp-Name", {});
        encodedName = with(call, "Mcp-Name", "=?base64?" + QByteArray("get_app_state").toBase64() + "?=");
        Modern later("tools/list");
        QJsonObject params = later.message.value("params").toObject();
        QJsonObject meta = params.value("_meta").toObject();
        meta["io.modelcontextprotocol/protocolVersion"] = "2099-01-01";
        params["_meta"] = meta;
        later.message["params"] = params;
        unsupported = with(later, "MCP-Protocol-Version", "2099-01-01");
        Modern bare("tools/list");
        bare.message["params"] = QJsonObject{};
        noMeta = bare.post(bench.port);
        unknownMethod = Modern("resources/list").post(bench.port);
        modernInitialize = Modern("initialize").post(bench.port);
        unknownTool = callTool(bench.port, "bake_bread", {{"code", "1"}});
        const Headers json = {{"Content-Type", "application/json"}};
        broken = send(bench.port, "POST", "{not json", json);
        batch = send(bench.port, "POST", R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])", json);
        get = send(bench.port, "GET", {}, {});
        elsewhere = send(bench.port, "POST", "{}", json, "/other");
        plainText = send(bench.port, "POST", text(list.message), {{"Content-Type", "text/plain"}});
        listArguments = Modern("tools/call", {{"name", "get_app_state"}, {"arguments", QJsonArray{1}}}).post(bench.port);
        tooLong = send(bench.port, "POST", {}, {{"X-Long", QByteArray(20000, 'x')}});
    });
    for (const auto& [name, reply] : {std::pair{"a version header that differs", wrongVersionHeader}, {"none", noVersionHeader}, {"another method", wrongMethod}, {"another name", wrongName}, {"no name", noName}}) {
        CHECK(reply.status == 400 && reply.errorCode() == -32020, "%s: %d %s", name, reply.status, reply.body.constData());
    }
    CHECK(encodedName.status == 200 && !encodedName.failed(), "a name in base64 is decoded: %s", encodedName.body.constData());
    CHECK(unsupported.status == 400 && unsupported.errorCode() == -32022 &&
              unsupported.json().value("error").toObject().value("data").toObject().value("supported").toArray().contains(kVersion),
          "a version from later says which there are: %s", unsupported.body.constData());
    CHECK(noMeta.status == 400 && noMeta.errorCode() == -32602, "no _meta: %d %s", noMeta.status, noMeta.body.constData());
    CHECK(unknownMethod.status == 404 && unknownMethod.errorCode() == -32601, "an unknown method: %d", unknownMethod.status);
    CHECK(modernInitialize.status == 404 && modernInitialize.errorCode() == -32601, "initialize, which 2026-07-28 doesn't have: %d", modernInitialize.status);
    CHECK(unknownTool.errorCode() == -32602, "a tool there isn't: %s", unknownTool.body.constData());
    CHECK(broken.status == 400 && broken.errorCode() == -32700, "not JSON: %d", broken.status);
    CHECK(batch.status == 400 && batch.errorCode() == -32600, "a batch: %d", batch.status);
    CHECK(get.status == 405 && get.head.contains("Allow: POST"), "GET: %d", get.status);
    CHECK(elsewhere.status == 404 && plainText.status == 415, "another path, another type: %d %d", elsewhere.status, plainText.status);
    CHECK(listArguments.errorCode() == -32602, "arguments that aren't an object: %s", listArguments.body.constData());
    CHECK(tooLong.status == 431, "headers without an end: %d", tooLong.status);
}

USDCC_TEST(mcp_keeps_web_pages_out) {
    const Bench bench;
    std::vector<std::pair<std::string, int>> origins, hosts;
    talk([&] {
        const auto statusWith = [&](const QByteArray& name, const QByteArray& value) {
            Modern request("tools/list");
            request.headers.emplace_back(name, value);
            return request.post(bench.port).status;
        };
        for (const char* origin : {"https://example.com", "null", "http://127.0.0.1.example.com", "http://example.com:47811", "http://localhost@example.com", "file://"}) {
            origins.emplace_back(origin, statusWith("Origin", origin));
        }
        for (const char* origin : {"http://localhost:6274", "http://127.0.0.1:47811", "http://[::1]:80"}) hosts.emplace_back(origin, statusWith("Origin", origin));
        // A page whose own name was pointed at 127.0.0.1 says its name here.
        for (const char* host : {"example.com", "example.com:47811", "192.168.1.4:47811", ""}) origins.emplace_back(host, statusWith("Host", host));
        for (const char* host : {"localhost:47811", "[::1]:47811", "LOCALHOST"}) hosts.emplace_back(host, statusWith("Host", host));
    });
    for (const auto& [what, status] : origins) CHECK(status == 403, "\"%s\" is refused: %d", what.c_str(), status);
    for (const auto& [what, status] : hosts) CHECK(status == 200, "\"%s\" is this machine: %d", what.c_str(), status);
}

USDCC_TEST(mcp_tools_read_a_stage) {
    const Bench bench;
    auto& app = pythonTestApp();
    const auto first = app.stages.openStage(std::string(USDCC_TEST_DATA_DIR) + "/cube_and_sphere.usda");
    const auto second = app.stages.createStage();
    CHECK(first && second, "two stages");
    if (!first || !second) return;
    app.stages.setCurrentStage(second);
    CHECK(runPython("import usdcc.usd\n"
                    "s = usdcc.usd.current_stage()\n"
                    "from pxr import Sdf, Vt\n"
                    "p = s.DefinePrim('/Lots', 'Mesh')\n"
                    "p.GetAttribute('points').Set([(i, 0, 0) for i in range(100)])\n"
                    "p.CreateAttribute('odd', Sdf.ValueTypeNames.Double).Set(float('nan'))\n"
                    "p.GetReferences().AddInternalReference('/Other')\n"
                    "s.OverridePrim('/Other')\n"
                    "for i in range(30): s.DefinePrim('/Group/P%02d' % i, 'Xform')\n"),
          "something in the second");
    const int undoSteps = app.undo.stack(second)->count();
    Reply state, prims, page, next, named, cube, lots, layers, badPath, badStage, badType, badName, missing;
    talk([&] {
        state = callTool(bench.port, "get_app_state");
        prims = callTool(bench.port, "list_prims", {{"stage", qint64(first->cacheId())}});
        page = callTool(bench.port, "list_prims", {{"root", "/Group"}, {"limit", 20}});
        next = callTool(bench.port, "list_prims", {{"root", "/Group"}, {"limit", 20}, {"offset", 20}});
        named = callTool(bench.port, "list_prims", {{"name", "p2?"}, {"type", "Xform"}});
        lots = callTool(bench.port, "get_prim", {{"path", "/Lots"}});
        layers = callTool(bench.port, "get_layers");
        badPath = callTool(bench.port, "get_prim", {{"path", "/Nothing"}});
        badStage = callTool(bench.port, "get_layers", {{"stage", 99999}});
        badType = callTool(bench.port, "list_prims", {{"limit", "many"}});
        badName = callTool(bench.port, "list_prims", {{"max", 3}});
        missing = callTool(bench.port, "get_prim");
    });
    const QJsonArray stages = state.data().value("stages").toArray();
    CHECK(stages.size() == 2 && stages.at(0).toObject().value("file").toString().endsWith("cube_and_sphere.usda") && stages.at(1).toObject().value("current").toBool() &&
              stages.at(1).toObject().value("unsaved").toBool() && state.data().value("open_dialog").isNull(),
          "the app's state: %s", qPrintable(state.text()));
    CHECK(prims.data().value("prims").toArray().size() >= 2 && prims.text().contains("Cube"), "another stage by its id: %s", qPrintable(prims.text()));
    CHECK(page.data().value("prims").toArray().size() == 20 && page.data().value("next_offset").toInt() == 20 && next.data().value("prims").toArray().size() == 10 &&
              next.data().value("next_offset").isNull(),
          "in pages: %s", qPrintable(next.text()));
    CHECK(named.data().value("prims").toArray().size() == 10, "by name and type, at any depth: %s", qPrintable(named.text()));
    const QJsonObject attributes = lots.data().value("attributes").toObject();
    CHECK(attributes.value("points").toObject().value("value").toObject().value("count").toInt() == 100 && attributes.value("odd").toObject().value("value") == "nan" &&
              lots.data().value("unauthored_attributes").toArray().contains("faceVertexCounts") &&
              lots.data().value("arcs").toArray().first().toObject().value("prim") == "/Other",
          "a prim, its long values shortened: %s", qPrintable(lots.text()));
    CHECK(layers.data().value("layers").toArray().size() == 2 && layers.data().value("layers").toArray().at(1).toObject().value("edit_target").toBool(),
          "the layer stack: %s", qPrintable(layers.text()));
    for (const auto& [what, reply, says] : {std::tuple{"no such prim", badPath, "/Nothing"}, {"no such stage", badStage, "99999"}, {"the wrong type", badType, "integer"}, {"no such parameter", badName, "offset"}, {"one missing", missing, "path"}}) {
        CHECK(reply.status == 200 && reply.failed() && reply.text().contains(says) && !reply.text().contains("Traceback"), "%s: %s", what, qPrintable(reply.text()));
    }
    CHECK(app.undo.stack(second)->count() == undoSteps, "and reading is no undo step");
    app.stages.closeStage(second);
    app.stages.closeStage(first);
}

USDCC_TEST(mcp_tools_log_and_api) {
    const Bench bench;
    USDCC_LOG_WARNING("usdcc.test", "A warning for the client");
    Reply log, after, badLevel, modules, usd, one, none;
    talk([&] {
        log = callTool(bench.port, "get_log", {{"level", "warning"}});
        after = callTool(bench.port, "get_log", {{"after", log.data().value("last")}, {"level", "warning"}});
        badLevel = callTool(bench.port, "get_log", {{"level", "loud"}});
        modules = callTool(bench.port, "python_api");
        usd = callTool(bench.port, "python_api", {{"module", "usd"}});
        one = callTool(bench.port, "python_api", {{"module", "usdcc.app"}, {"name", "Viewport"}});
        none = callTool(bench.port, "python_api", {{"module", "_plugins"}});
    });
    CHECK(log.text().contains("A warning for the client") && !log.text().contains("\"info\""), "the log from a level up: %s", qPrintable(log.text().left(400)));
    CHECK(after.data().value("records").toArray().isEmpty() && after.data().value("last") == log.data().value("last"), "nothing since: %s", qPrintable(after.text()));
    CHECK(badLevel.failed() && badLevel.text().contains("warning"), "a level there isn't: %s", qPrintable(badLevel.text()));
    CHECK(modules.text().contains("usdcc.usd") && !modules.text().contains("_plugins"), "the modules: %s", qPrintable(modules.text().left(400)));
    CHECK(usd.text().contains("def current_stage()") && usd.text().contains("The current stage, or None"), "a module's functions");
    CHECK(one.text().contains("class Viewport") && one.text().contains("def picture(") && !one.text().contains("def viewports("), "one class of it");
    CHECK(none.failed(), "a private module isn't described");
}

// Every call is a record of its own source, and the first client of a run is a toast.
USDCC_TEST(mcp_calls_are_in_the_log) {
    const Bench bench;
    talk([&] {
        callTool(bench.port, "get_layers", {{"stage", 99999}});
        callTool(bench.port, "get_app_state");
    });
    int greetings = 0;
    std::string failed, worked;
    for (const usdcc::core::LogRecord& record : usdcc::core::LogHub::instance().snapshot()) {
        if (record.toast && record.category == "usdcc.mcp") greetings = record.message.starts_with("Test Client") ? greetings + 1 : 0;
        if (record.source != "mcp") continue;
        if (record.message.starts_with("get_layers")) failed = record.message + "|" + record.details;
        if (record.message.starts_with("get_app_state")) worked = record.message;
    }
    CHECK(greetings >= 1, "a client that connects is shown");
    CHECK(failed.find("for Test Client") != std::string::npos && failed.find("failed|no open stage") != std::string::npos, "a failed call: %s", failed.c_str());
    CHECK(worked.find("for Test Client") != std::string::npos && worked.find(" ms)") != std::string::npos, "one that worked: %s", worked.c_str());
}

USDCC_TEST(mcp_screenshot_and_menu) {
    const TestSettings settings;
    auto& app = pythonTestApp();
    usdcc::ui::MainWindow window;
    usdcc::ui::ViewPanelRegistry panels;
    auto* file = new QMenu(QStringLiteral("&File"), window.mainMenuBar());
    window.mainMenuBar()->addMenu(file);
    QAction* snap = file->addAction(QStringLiteral("Snap &Now"));
    snap->setCheckable(true);
    snap->setChecked(true);
    file->addAction(QStringLiteral("Off"))->setEnabled(false);
    window.resize(1600, 900);
    window.show();
    const usdcc::scripting::AppContextScope context({&app.stages, &app.undo, &app.tools, &window, &panels});
    const Bench bench;
    Reply whole, small, noViewport, noPanel;
    talk([&] {
        whole = callTool(bench.port, "screenshot", {{"of", "window"}, {"max_side", 4096}});
        small = callTool(bench.port, "screenshot", {{"of", "window"}, {"max_side", 400}});
        noViewport = callTool(bench.port, "screenshot");
        noPanel = callTool(bench.port, "screenshot", {{"of", "panel"}, {"panel", "Nowhere"}});
    });
    const auto picture = [](const Reply& reply) {
        const QJsonObject content = reply.result().value("content").toArray().first().toObject();
        CHECK(content.value("type") == "image" && content.value("mimeType") == "image/png", "an image: %s", reply.body.left(300).constData());
        return QImage::fromData(QByteArray::fromBase64(content.value("data").toString().toLatin1()), "PNG");
    };
    const QImage full = picture(whole);
    CHECK(full.width() >= 1600 && full.height() >= 900, "a PNG of the window: %d x %d", full.width(), full.height());
    CHECK(picture(small).width() == 400, "scaled down to the longest side asked for: %d", picture(small).width());
    CHECK(noViewport.failed() && noViewport.text().contains("viewport"), "no viewport: %s", qPrintable(noViewport.text()));
    CHECK(noPanel.failed() && noPanel.text().contains("Nowhere"), "no panel: %s", qPrintable(noPanel.text()));
    CHECK(runPython("import usdcc.app\n"
                    "entries = {each['path']: each for each in usdcc.app.menu_actions()}\n"
                    "assert entries['File/Snap Now']['checked'] is True and entries['File/Snap Now']['enabled'], entries\n"
                    "assert entries['File/Off']['checked'] is None and not entries['File/Off']['enabled'], entries\n"),
          "the main menu's entries");
}

// The main menu, for what has no Python function: what there is, and a click on it (§5.4).
USDCC_TEST(mcp_menu_entries) {
    const TestSettings settings;
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    const auto has = [&](const char* path) { return bool(stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(path))); };
    usdcc::ui::MainWindow window;
    usdcc::ui::ViewPanelRegistry panels;
    int exits = 0;
    auto* file = window.mainMenuBar()->addMenu(QStringLiteral("&File"));
    QObject::connect(file->addAction(QStringLiteral("E&xit")), &QAction::triggered, &window, [&] { ++exits; });
    // Filled as it opens, as many of usdcc's are.
    auto* things = window.mainMenuBar()->addMenu(QStringLiteral("&Things"));
    int filled = 0;
    QObject::connect(things, &QMenu::aboutToShow, things, [&] {
        things->clear();
        ++filled;
        things->addAction(QStringLiteral("Add &Prim\tCtrl+P"), things, [&] { stage->usdStage()->DefinePrim(PXR_NS::SdfPath("/FromMenu")); });
        things->addAction(QStringLiteral("Not Now"))->setEnabled(false);
        things->addAction(new QWidgetAction(things));
    });
    QAction* grid = window.mainMenuBar()->addMenu(QStringLiteral("&View"))->addMenu(QStringLiteral("Show"))->addAction(QStringLiteral("Grid"));
    grid->setCheckable(true);
    const usdcc::scripting::AppContextScope context({&app.stages, &app.undo, &app.tools, &window, &panels});
    CHECK(runPython("import usdcc.app\n"
                    "def fails():\n"
                    "    raise ValueError('not today')\n"
                    "usdcc.app.add_menu_action('Things2/Fails', fails)\n"),
          "an entry of a script's");
    const Bench reading;
    const Bench bench(Access::Full);
    Reply all, some, withheld, added, ticked, off, missing, exit, undo, failing;
    talk([&] {
        all = callTool(reading.port, "list_actions");
        some = callTool(reading.port, "list_actions", {{"search", "THINGS/"}});
        withheld = callTool(reading.port, "invoke_action", {{"path", "Things/Add Prim"}});
        added = callTool(bench.port, "invoke_action", {{"path", "Things/Add Prim"}});
    });
    const auto entry = [](const Reply& reply, const char* path) {
        for (const QJsonValue& each : reply.data().value("actions").toArray()) {
            if (each.toObject().value("path") == path) return each.toObject();
        }
        return QJsonObject();
    };
    CHECK(filled > 0 && !entry(all, "Things/Add Prim").isEmpty() && !entry(all, "Things/Add Prim").contains("enabled"), "a menu filled as it opens: %s", all.body.constData());
    CHECK(entry(all, "Things/Not Now").value("enabled") == QJsonValue(false) && entry(all, "View/Show/Grid").value("checked") == QJsonValue(false), "greyed out, and ticked or not");
    CHECK(some.data().value("actions").toArray().size() == 2, "a search: %s", some.body.constData());
    CHECK(withheld.errorCode() == -32602, "Read only triggers nothing");
    CHECK(!added.failed() && added.data().value("path") == "Things/Add Prim" && has("/FromMenu") && added.report().value("undo_step") == "AI: Add Prim" &&
              app.undo.stack(stage)->undoText() == "AI: Add Prim",
          "a click, as one step: %s", added.body.constData());
    app.undo.stack(stage)->undo();
    CHECK(!has("/FromMenu"), "to undo");

    const int steps = app.undo.stack(stage)->count();
    talk([&] {
        ticked = callTool(bench.port, "invoke_action", {{"path", "View/Show/Grid"}});
        off = callTool(bench.port, "invoke_action", {{"path", "Things/Not Now"}});
        missing = callTool(bench.port, "invoke_action", {{"path", "Things/Add Prims"}});
        exit = callTool(bench.port, "invoke_action", {{"path", "File/Exit"}});
        undo = callTool(bench.port, "invoke_action", {{"path", "Edit/Undo"}});
        failing = callTool(bench.port, "invoke_action", {{"path", "Things2/Fails"}});
    });
    CHECK(grid->isChecked() && ticked.data().value("checked") == QJsonValue(true) && ticked.report().value("undo_steps").toInt() == 0, "ticked: %s", ticked.body.constData());
    CHECK(off.failed() && off.text().contains("greyed out"), "greyed out: %s", off.body.constData());
    CHECK(missing.failed() && missing.text().contains("Things/Add Prim"), "one that isn't there, and what is close: %s", missing.body.constData());
    CHECK(exit.failed() && exits == 0 && undo.failed(), "Exit isn't for a client: %s", exit.body.constData());
    CHECK(failing.report().value("output").toString().contains("not today"), "what went wrong: %s", failing.body.constData());
    CHECK(app.undo.stack(stage)->count() == steps, "none of these is a step");
    CHECK(runPython("import usdcc.app\nusdcc.app.remove_menu_action('Things2/Fails')\n"), "removed");
    app.stages.closeStage(stage);
}

// An entry with a dialog: the client hears of it at once, and can look while the user answers.
USDCC_TEST(mcp_menu_entry_with_a_dialog) {
    const TestSettings settings;
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    usdcc::ui::MainWindow window;
    usdcc::ui::ViewPanelRegistry panels;
    window.mainMenuBar()->addMenu(QStringLiteral("File"))->addAction(QStringLiteral("Name It..."), &window, [&] {
        QDialog dialog(&window);
        dialog.setObjectName(QStringLiteral("mcpName"));
        dialog.setWindowTitle(QStringLiteral("Which name?"));
        if (dialog.exec() == QDialog::Accepted) stage->usdStage()->DefinePrim(PXR_NS::SdfPath("/Named"));
    });
    QDialog open(&window);
    open.setWindowTitle(QStringLiteral("Still here"));
    window.mainMenuBar()->addMenu(QStringLiteral("View"))->addAction(QStringLiteral("Open It..."), &open, &QDialog::open);
    const usdcc::scripting::AppContextScope context({&app.stages, &app.undo, &app.tools, &window, &panels});
    const Bench bench(Access::Full);
    Reply opened, state, edit, after, shown;
    bool cursor = true;
    talk([&] {
        opened = callTool(bench.port, "invoke_action", {{"path", "File/Name It..."}});
        state = callTool(bench.port, "get_app_state");
        edit = callTool(bench.port, "run_python", {{"code", "1"}});
        QMetaObject::invokeMethod(qApp, [&] {
            cursor = QGuiApplication::overrideCursor();
            for (QWidget* widget : QApplication::topLevelWidgets()) {
                if (widget->objectName() == "mcpName") static_cast<QDialog*>(widget)->accept();
            } }, Qt::QueuedConnection);
        // Until the dialog has closed, an editing call is refused.
        for (int i = 0; i < 100; ++i) {
            after = callTool(bench.port, "run_python", {{"code", "import usdcc.usd\nbool(usdcc.usd.current_stage().GetPrimAtPath('/Named'))"}});
            if (!after.failed()) break;
            QThread::msleep(20);
        }
    });
    CHECK(!opened.failed() && opened.data().value("waits_for_the_user").toString().contains("Which name?"), "it says so at once: %s", opened.body.constData());
    CHECK(state.data().value("open_dialog") == "Which name?", "looking goes on: %s", state.body.constData());
    CHECK(edit.failed() && edit.text().contains("Which name?"), "editing waits: %s", edit.body.constData());
    CHECK(!cursor, "no busy cursor over the dialog");
    CHECK(after.data().value("value") == QJsonValue(true) && app.undo.stack(stage)->undoText() == "AI: Name It", "what it did after is the step: %s, %s", after.body.constData(),
          qPrintable(app.undo.stack(stage)->undoText()));
    talk([&] { shown = callTool(bench.port, "invoke_action", {{"path", "View/Open It..."}}); });
    CHECK(shown.data().value("waits_for_the_user").toString().contains("Still here"), "one that doesn't hold up the entry: %s", shown.body.constData());
    open.close();
    app.stages.closeStage(stage);
}

// Calls wait for each other, and one a running script's own event loop delivers is refused.
USDCC_TEST(mcp_one_call_at_a_time) {
    const Bench bench;
    auto& app = pythonTestApp();
    CHECK(runPython("import time, usdcc.mcp, builtins\n"
                    "builtins._mcp_depth = 0\n"
                    "@usdcc.mcp.tool(read_only=True)\n"
                    "def slow_look() -> str:\n"
                    "    'Looks slowly.'\n"
                    "    from PySide6.QtCore import QCoreApplication\n"
                    "    builtins._mcp_depth += 1\n"
                    "    depth = builtins._mcp_depth\n"
                    "    end = time.time() + 0.2\n"
                    "    while time.time() < end: QCoreApplication.processEvents()\n"
                    "    builtins._mcp_depth -= 1\n"
                    "    return 'depth %d' % depth\n"),
          "a tool that turns the event loop");
    std::vector<Reply> together(3);
    talk([&] {
        std::vector<std::thread> clients;
        for (Reply& reply : together) clients.emplace_back([&reply, &bench] { reply = callTool(bench.port, "slow_look"); });
        for (std::thread& client : clients) client.join();
    });
    for (const Reply& reply : together) CHECK(!reply.failed() && reply.text() == "depth 1", "one after the other: %s", reply.body.constData());

    // A script that runs: other requests are answered, and a call says it is busy.
    Reply during, listed;
    std::atomic<bool> started = false, finished = false;
    std::thread client([&] {
        while (!started) QThread::msleep(1);
        during = callTool(bench.port, "get_app_state");
        listed = Modern("tools/list").post(bench.port);
        finished = true;
    });
    started = true;
    app.runner.run("import time\nfrom PySide6.QtCore import QCoreApplication\nend = time.time() + 1.5\nwhile time.time() < end: QCoreApplication.processEvents(); time.sleep(0.01)\n", "busy");
    talk([&] { while (!finished) QThread::msleep(1); });
    client.join();
    CHECK(during.failed() && during.text().contains("busy"), "a call while a script runs: %s", during.body.constData());
    CHECK(namesIn(listed).contains("slow_look"), "while the list is answered");
    runPython("import usdcc.mcp\nusdcc.mcp.remove_tool('slow_look')\n");
}

// The reading tools work under a dialog, and say that it is there (§5.2).
USDCC_TEST(mcp_reads_while_a_dialog_is_open) {
    const Bench bench;
    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Save changes?"));
    Reply state;
    std::thread client([&] {
        state = callTool(bench.port, "get_app_state");
        QMetaObject::invokeMethod(&dialog, "accept", Qt::QueuedConnection);
    });
    dialog.exec();
    client.join();
    CHECK(!state.failed() && state.data().value("open_dialog") == "Save changes?", "under a dialog: %s", state.body.constData());
}

// A tool that would change something is neither listed nor run; what one raises is its result.
USDCC_TEST(mcp_only_reading_tools) {
    const Bench bench;
    CHECK(runPython("import usdcc.mcp, builtins\n"
                    "builtins._mcp_ran = False\n"
                    "@usdcc.mcp.tool\n"
                    "def change_it() -> None:\n"
                    "    'Changes something.'\n"
                    "    builtins._mcp_ran = True\n"
                    "@usdcc.mcp.tool(read_only=True)\n"
                    "def raise_it(number: int) -> None:\n"
                    "    'Raises.'\n"
                    "    raise ValueError('not %d' % number)\n"
                    "try:\n"
                    "    @usdcc.mcp.tool(read_only=True)\n"
                    "    def get_prim() -> None: pass\n"
                    "except ValueError: pass\n"
                    "else: raise AssertionError('one of the app\\'s own was replaced')\n"
                    "try:\n"
                    "    @usdcc.mcp.tool(read_only=True)\n"
                    "    def untyped(x): pass\n"
                    "except TypeError: pass\n"
                    "else: raise AssertionError('a parameter without a type')\n"),
          "two tools");
    Reply listed, change, raised;
    talk([&] {
        listed = Modern("tools/list").post(bench.port);
        change = callTool(bench.port, "change_it");
        raised = callTool(bench.port, "raise_it", {{"number", 3}});
    });
    CHECK(namesIn(listed).contains("raise_it") && !namesIn(listed).contains("change_it"), "listed: %s", qPrintable(namesIn(listed).join(' ')));
    CHECK(change.errorCode() == -32602 && change.body.contains("Settings > AI > Access") && runPython("import builtins\nassert not builtins._mcp_ran\n"), "it isn't run: %s", change.body.constData());
    CHECK(raised.status == 200 && raised.failed() && raised.text().contains("Traceback") && raised.text().contains("ValueError: not 3"),
          "the traceback is the result: %s", qPrintable(raised.text()));
    runPython("import usdcc.mcp\nusdcc.mcp.remove_tool('change_it')\nusdcc.mcp.remove_tool('raise_it')\n");
}

// With Full access the others are there too, and one is an undo step.
USDCC_TEST(mcp_full_access_offers_the_rest) {
    Bench bench(Access::Full);
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    CHECK(runPython("import usdcc.mcp\n"
                    "@usdcc.mcp.tool\n"
                    "def add_prim(name: str) -> str:\n"
                    "    'Adds a prim.'\n"
                    "    import usdcc.usd\n"
                    "    usdcc.usd.current_stage().DefinePrim('/' + name)\n"
                    "    return 'added'\n"),
          "a plugin's tool");
    Reply discover, listed, added, readOnly, withheld;
    talk([&] {
        discover = Modern("server/discover").post(bench.port);
        listed = Modern("tools/list").post(bench.port);
        added = callTool(bench.port, "add_prim", {{"name", "FromTool"}});
    });
    CHECK(discover.result().value("instructions").toString().contains("run_python"), "the model is told");
    const QStringList names = namesIn(listed);
    for (const char* name : {"run_python", "undo", "redo", "import_asset", "invoke_action", "add_prim"}) CHECK(names.contains(name), "%s is offered: %s", name, qPrintable(names.join(' ')));
    for (const QJsonValue& tool : listed.result().value("tools").toArray()) {
        if (tool.toObject().value("name") != "run_python") continue;
        const QJsonObject hints = tool.toObject().value("annotations").toObject();
        CHECK(!hints.value("readOnlyHint").toBool() && hints.value("destructiveHint").toBool() && hints.value("openWorldHint").toBool(), "a client can ask first");
    }
    CHECK(added.text() == "added" && added.report().value("undo_steps").toInt() == 1 && app.undo.stack(stage)->undoText() == "AI: Add prim",
          "one step, named after the tool: %s", added.body.constData());

    // Turned back while a call waits: it doesn't run.
    std::atomic<bool> asked = false;
    std::thread client([&] {
        withheld = callTool(bench.port, "run_python", {{"code", "import usdcc.usd\nusdcc.usd.current_stage().DefinePrim('/Late')"}});
        asked = true;
    });
    QThread::msleep(300);
    bench.server.setAccess(Access::Read);
    talk([&] { while (!asked) QThread::msleep(1); });
    client.join();
    talk([&] { readOnly = Modern("tools/list").post(bench.port); });
    CHECK(withheld.failed() && withheld.text().contains("Settings > AI") && !stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath("/Late")), "refused: %s", withheld.body.constData());
    CHECK(!namesIn(readOnly).contains("run_python"), "and it's gone from the list");
    runPython("import usdcc.mcp\nusdcc.mcp.remove_tool('add_prim')\n");
    app.stages.closeStage(stage);
}

// run_python: one named undo step, with what it printed, its value, or its traceback (§5.3).
USDCC_TEST(mcp_run_python_is_one_undo_step) {
    const Bench bench(Access::Full);
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    const auto has = [&](const char* path) { return bool(stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(path))); };
    const auto run = [&](const char* code, QJsonObject more = {}) {
        more["code"] = code;
        return callTool(bench.port, "run_python", more);
    };
    Reply worked, raised, syntax, nothing, lots, exits;
    talk([&] {
        worked = run("import usdcc.usd\ns = usdcc.usd.current_stage()\nfor i in range(3):\n    s.DefinePrim('/A%d' % i)\nprint('three', 'prims')\nimport usdcc.log, logging\nlogging.getLogger('test').warning('mind the gap')\n[str(p.GetPath()) for p in s.GetPseudoRoot().GetChildren()]\n",
                     {{"description", "Add  three\nprims"}});
    });
    CHECK(!worked.failed() && worked.data().value("value").toArray() == QJsonArray({"/A0", "/A1", "/A2"}), "the last expression's value: %s", worked.body.constData());
    const QString output = worked.report().value("output").toString();
    CHECK(output.startsWith("three prims\n") && output.contains("[warning]") && output.contains("mind the gap"), "what it printed and logged: %s", qPrintable(output));
    CHECK(worked.report().value("undo_steps").toInt() == 1 && app.undo.stack(stage)->undoText() == "AI: Add three prims", "one step: %s", qPrintable(app.undo.stack(stage)->undoText()));
    app.undo.stack(stage)->undo();
    CHECK(!has("/A0") && !has("/A2"), "which one Undo reverts");

    talk([&] {
        raised = run("import usdcc.usd\nusdcc.usd.current_stage().DefinePrim('/Half')\nprint('so far')\nraise ValueError('no further')\n", {{"description", "Break"}});
        syntax = run("x = (1,\n");
        nothing = run("x = 1");
        lots = run("print('x' * 100 + '\\n' * 1, end='')\nfor i in range(3000): print('line %05d and some more to fill it' % i)\n'y' * 100000");
        exits = run("import sys\nsys.exit(3)");
    });
    CHECK(raised.failed() && raised.text().contains("line 4") && raised.text().contains("raise ValueError('no further')") && raised.text().contains("ValueError: no further") &&
              !raised.text().contains("_mcp_tools"),
          "a traceback of its own lines: %s", qPrintable(raised.text()));
    CHECK(raised.report().value("output") == "so far" && raised.report().value("undo_step") == "AI: Break (failed)" && has("/Half") &&
              app.undo.stack(stage)->undoText() == "AI: Break (failed)",
          "what it did stays, as a step: %s", raised.body.constData());
    app.undo.stack(stage)->undo();
    CHECK(!has("/Half"), "to undo");
    CHECK(syntax.failed() && syntax.text().contains("SyntaxError") && !syntax.text().contains("_mcp_tools"), "a syntax error: %s", qPrintable(syntax.text()));
    CHECK(!nothing.failed() && nothing.result().value("content").toArray().size() == 1 && nothing.report().value("undo_steps").toInt() == 0 && !nothing.report().contains("undo_step"),
          "nothing changed, nothing to say: %s", nothing.body.constData());
    CHECK(lots.report().value("output").toString().size() < 45000 && lots.report().value("output").toString().contains("line 02999") && lots.data().value("value").toString().size() < 21000,
          "the end of a long output, the start of a long value: %d", int(lots.body.size()));
    CHECK(!exits.failed(), "sys.exit() ends it: %s", exits.body.constData());

    // What it is about to run is in the log, code and all.
    std::string code;
    for (const usdcc::core::LogRecord& record : usdcc::core::LogHub::instance().snapshot()) {
        if (record.source == "mcp" && record.message == "run_python for Test Client: AI: Break") code = record.details;
    }
    CHECK(code.find("raise ValueError") != std::string::npos, "the code is in the log: %s", code.c_str());
    app.stages.closeStage(stage);
}

USDCC_TEST(mcp_run_python_variables) {
    const Bench bench(Access::Full);
    Reply fresh, kept, still, apart;
    talk([&] {
        callTool(bench.port, "run_python", {{"code", "left = 1"}});
        fresh = callTool(bench.port, "run_python", {{"code", "left"}});
        callTool(bench.port, "run_python", {{"code", "stays = 41"}, {"keep_variables", true}});
        kept = callTool(bench.port, "run_python", {{"code", "stays + 1"}, {"keep_variables", true}});
        apart = callTool(bench.port, "run_python", {{"code", "stays"}});
        still = callTool(bench.port, "run_python", {{"code", "stays"}, {"keep_variables", true}});
    });
    CHECK(fresh.failed() && fresh.text().contains("NameError"), "fresh each time: %s", fresh.body.constData());
    CHECK(kept.data().value("value").toInt() == 42 && still.data().value("value").toInt() == 41, "kept when asked: %s", kept.body.constData());
    CHECK(apart.failed(), "and apart from the others");
}

USDCC_TEST(mcp_undo_and_redo) {
    const Bench bench(Access::Full);
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    const auto has = [&](const char* path) { return bool(stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(path))); };
    Reply undone, redone, all, none;
    talk([&] {
        for (const char* name : {"One", "Two"}) {
            callTool(bench.port, "run_python", {{"code", QStringLiteral("import usdcc.usd\nusdcc.usd.current_stage().DefinePrim('/%1')\nNone").arg(name)}, {"description", name}});
        }
        undone = callTool(bench.port, "undo");
    });
    CHECK(undone.data().value("done").toArray() == QJsonArray({"AI: Two"}) && undone.data().value("undo") == "AI: One" && undone.data().value("redo") == "AI: Two" && has("/One") && !has("/Two"),
          "undo says what: %s", undone.body.constData());
    CHECK(undone.result().value("content").toArray().size() == 1 && app.undo.stack(stage)->count() == 2, "and is no step itself");
    talk([&] {
        redone = callTool(bench.port, "redo");
        all = callTool(bench.port, "undo", {{"steps", 9}});
        none = callTool(bench.port, "undo");
    });
    CHECK(redone.data().value("done").toArray() == QJsonArray({"AI: Two"}), "redo: %s", redone.body.constData());
    CHECK(all.data().value("done").toArray().size() == 2 && !has("/One"), "as many as there are: %s", all.body.constData());
    CHECK(none.failed() && none.text().contains("nothing to undo"), "none left: %s", none.body.constData());
    app.stages.closeStage(stage);
}

// A dialog or a drag of the user's: nothing edits meanwhile, and reading goes on (§5.2).
USDCC_TEST(mcp_waits_for_the_user) {
    const Bench bench(Access::Full);
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    const QJsonObject code{{"code", "import usdcc.usd\nusdcc.usd.current_stage().DefinePrim('/No')\n"}};
    QDialog dialog;
    dialog.setWindowTitle(QStringLiteral("Save changes?"));
    Reply edit, undo, look, dragged, after;
    std::thread client([&] {
        edit = callTool(bench.port, "run_python", code);
        undo = callTool(bench.port, "undo");
        look = callTool(bench.port, "get_layers");
        QMetaObject::invokeMethod(&dialog, "accept", Qt::QueuedConnection);
    });
    dialog.exec();
    client.join();
    CHECK(edit.failed() && edit.text().contains("Save changes?") && undo.failed() && undo.text().contains("Save changes?"), "under a dialog: %s", edit.body.constData());
    CHECK(!look.failed(), "while reading works: %s", look.body.constData());
    app.undo.beginEdit(stage, "Drag");
    talk([&] { dragged = callTool(bench.port, "run_python", code); });
    app.undo.endEdit(stage);
    CHECK(dragged.failed() && dragged.text().contains("in the middle of an edit"), "during a drag: %s", dragged.body.constData());
    CHECK(!stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath("/No")), "none of them ran");
    talk([&] { after = callTool(bench.port, "run_python", code); });
    CHECK(!after.failed(), "and then it does: %s", after.body.constData());
    app.stages.closeStage(stage);
}

// A script that doesn't end is stopped when its time is up, and what it did is a step to undo.
USDCC_TEST(mcp_stops_at_the_timeout) {
    const Bench bench(Access::Full);
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    Reply endless, stuck, next;
    QElapsedTimer timer;
    timer.start();
    talk([&] {
        endless = callTool(bench.port, "run_python", {{"code", "import usdcc.usd\nusdcc.usd.current_stage().DefinePrim('/Loop')\nwhile True:\n    pass\n"}, {"timeout_s", 1}, {"description", "Loop"}});
    });
    CHECK(endless.failed() && endless.text().contains("KeyboardInterrupt") && endless.text().contains("timeout_s of 1") && timer.elapsed() < 10000, "stopped: %s", endless.body.constData());
    CHECK(app.undo.stack(stage)->undoText() == "AI: Loop (failed)", "a step to undo: %s", qPrintable(app.undo.stack(stage)->undoText()));
    // Inside one long call it can't be: the client is told, and it stops afterwards.
    talk([&] {
        stuck = callTool(bench.port, "run_python", {{"code", "import time, builtins\nbuiltins._mcp_past = False\ntime.sleep(6)\nfor i in range(1000): pass\nbuiltins._mcp_past = True\n"}, {"timeout_s", 1}});
        next = callTool(bench.port, "run_python", {{"code", "import builtins\nbuiltins._mcp_past"}});
    });
    CHECK(stuck.failed() && stuck.text().contains("Still running after 1 s"), "it says so: %s", stuck.body.constData());
    CHECK(next.data().value("value") == QJsonValue(false), "the next call waits for its end, and isn't stopped by it: %s", next.body.constData());
    app.stages.closeStage(stage);
}

// A script with a dialog of its own waits for the user: the client is told, and it isn't stopped.
USDCC_TEST(mcp_a_script_with_a_dialog) {
    const Bench bench(Access::Full);
    Reply asking, value;
    std::atomic<bool> told = false;
    std::thread client([&] {
        asking = callTool(bench.port, "run_python", {{"code", "import builtins\nfrom PySide6.QtWidgets import QDialog\nd = QDialog()\nd.setObjectName('mcpAsk')\nd.setWindowTitle('Which one?')\nd.exec()\nbuiltins._mcp_answered = True\n"}, {"timeout_s", 1}});
        // Past the time in which one without a dialog is stopped.
        QThread::msleep(800);
        QMetaObject::invokeMethod(qApp, [] {
            for (QWidget* widget : QApplication::topLevelWidgets()) {
                if (widget->objectName() == "mcpAsk") widget->close();
            } }, Qt::QueuedConnection);
        value = callTool(bench.port, "run_python", {{"code", "import builtins\nbuiltins._mcp_answered"}});
        told = true;
    });
    talk([&] { while (!told) QThread::msleep(1); });
    client.join();
    CHECK(asking.failed() && asking.text().contains("waits for the user") && asking.text().contains("Which one?"), "it says what for: %s", asking.body.constData());
    CHECK(value.data().value("value") == QJsonValue(true), "and goes on once it is answered: %s", value.body.constData());
}

// A client that leaves stops what it asked for.
USDCC_TEST(mcp_stops_when_the_client_leaves) {
    const Bench bench(Access::Full);
    const auto stage = pythonTestApp().stages.createStage();
    Reply after;
    QElapsedTimer timer;
    timer.start();
    talk([&] {
        const Modern request("tools/call", {{"name", "run_python"}, {"arguments", QJsonObject{{"code", "import usdcc.usd\nusdcc.usd.current_stage().DefinePrim('/Left')\nwhile True: pass\n"}, {"description", "Forever"}}}});
        QTcpSocket socket;
        socket.connectToHost(QStringLiteral("127.0.0.1"), bench.port);
        socket.waitForConnected(5000);
        const QByteArray body = text(request.message);
        QByteArray out = "POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
        for (const auto& [name, value] : request.headers) out += name + ": " + value + "\r\n";
        socket.write(out + "\r\n" + body);
        socket.waitForBytesWritten(5000);
        QThread::msleep(500);
        socket.abort();
        after = callTool(bench.port, "get_app_state");
    });
    CHECK(!after.failed() && timer.elapsed() < 20000, "the app is free again: %s", after.body.left(200).constData());
    CHECK(pythonTestApp().undo.stack(stage)->undoText() == "AI: Forever (failed)", "with a step to undo: %s", qPrintable(pythonTestApp().undo.stack(stage)->undoText()));
    pythonTestApp().stages.closeStage(stage);
}

// A call can turn off the server it came through, as a script that changes the setting does.
USDCC_TEST(mcp_a_call_that_closes_the_server) {
    Bench bench(Access::Full);
    const QJsonObject turns{{"code", "import time\nfrom PySide6.QtCore import QCoreApplication\nend = time.time() + 1\nwhile time.time() < end: QCoreApplication.processEvents()\n"}};
    Reply cut, after;
    talk([&] {
        std::thread closer([&] {
            QThread::msleep(300);
            QMetaObject::invokeMethod(qApp, [&bench] {
                bench.server.close();
                bench.server.listen(0); }, Qt::QueuedConnection);
        });
        cut = callTool(bench.port, "run_python", turns);
        closer.join();
        QThread::msleep(1200);
        after = callTool(bench.server.port(), "run_python", {{"code", "1 + 1"}});
    });
    CHECK(cut.status == 0, "no answer: %d", cut.status);
    CHECK(after.data().value("value").toInt() == 2, "one that listens again works: %s", after.body.constData());
}

// The mark in the status bar: there from a call on, for a while (§7).
USDCC_TEST(mcp_status_bar_mark) {
    Bench bench(Access::Full);
    QWidget window;
    usdcc::mcp::ClientMark mark(bench.server, &window);
    window.show();
    talk([&] { Modern("tools/list").post(bench.port); });
    CHECK(mark.isHidden(), "not for a client that only asks what there is");
    talk([&] { callTool(bench.port, "run_python", {{"code", "1"}, {"description", "Count to one"}}); });
    CHECK(!mark.isHidden() && mark.text() == "AI: Test Client" && mark.toolTip().contains("Count to one") && mark.toolTip().contains("run Python"),
          "who and what: %s, %s", qPrintable(mark.text()), qPrintable(mark.toolTip()));
    mark.setLinger(50);
    QElapsedTimer timer;
    timer.start();
    while (!mark.isHidden() && timer.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    CHECK(mark.isHidden(), "gone after a while without a call");
}

USDCC_TEST(mcp_validate_stage) {
    const Bench bench;
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    CHECK(runPython("import usdcc.usd\nfrom pxr import UsdGeom\ns = usdcc.usd.current_stage()\ns.DefinePrim('/Good', 'Xform')\n"
                    "m = UsdGeom.Mesh.Define(s, '/Bad')\nm.CreateFaceVertexCountsAttr([3])\nm.CreateFaceVertexIndicesAttr([0, 1, 9])\nm.CreatePointsAttr([(0, 0, 0)])\n"),
          "a mesh that is wrong");
    const int steps = app.undo.stack(stage)->count();
    Reply all, one, page, noProfile, noPrim;
    talk([&] {
        all = callTool(bench.port, "validate_stage");
        one = callTool(bench.port, "validate_stage", {{"prims", QJsonArray{"/Good"}}, {"severity", "error"}});
        page = callTool(bench.port, "validate_stage", {{"limit", 1}});
        noProfile = callTool(bench.port, "validate_stage", {{"profile", "Nobody's"}});
        noPrim = callTool(bench.port, "validate_stage", {{"prims", QJsonArray{"/Nowhere"}}});
    });
    const QJsonArray findings = all.data().value("findings").toArray();
    CHECK(!all.failed() && !findings.isEmpty() && findings.first().toObject().contains("rule") && !all.data().value("rules").toObject().isEmpty(), "what is wrong: %s", all.body.constData());
    CHECK(!one.failed() && one.data().value("counts").toObject().keys() == QStringList({"error"}), "of one prim, errors only: %s", one.body.constData());
    CHECK(page.data().value("findings").toArray().size() == 1 && (findings.size() < 2 || page.data().value("next_offset").toInt() == 1), "in pages: %s", page.body.constData());
    CHECK(noProfile.failed() && noProfile.text().contains("General") && noPrim.failed() && noPrim.text().contains("/Nowhere"), "what isn't there: %s", noProfile.body.constData());
    CHECK(app.undo.stack(stage)->count() == steps, "and it changes nothing");
    app.stages.closeStage(stage);
}

USDCC_TEST(mcp_import_asset) {
    const Bench bench(Access::Full);
    auto& app = pythonTestApp();
    const auto stage = app.stages.createStage();
    const QString file = QStringLiteral(USDCC_TEST_DATA_DIR "/cube_and_sphere.usda");
    Reply imported, nowhere, noParent;
    talk([&] {
        imported = callTool(bench.port, "import_asset", {{"path", file}, {"mode", "reference"}});
        nowhere = callTool(bench.port, "import_asset", {{"path", "chair.glb"}});
        noParent = callTool(bench.port, "import_asset", {{"path", file}, {"parent", "/Nowhere"}});
    });
    const std::string prim = imported.data().value("prim").toString().toStdString();
    CHECK(!imported.failed() && !prim.empty() && stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(prim)), "the new prim: %s", imported.body.constData());
    CHECK(app.undo.stack(stage)->undoText() == "AI: Import cube_and_sphere.usda" && imported.report().value("undo_steps").toInt() == 1, "one step: %s", qPrintable(app.undo.stack(stage)->undoText()));
    CHECK(nowhere.failed() && nowhere.text().contains("whole path") && noParent.failed() && noParent.text().contains("/Nowhere"), "what isn't there: %s", nowhere.body.constData());
    app.stages.closeStage(stage);
}

// A client that has gone by the time its call would run: the call is dropped.
USDCC_TEST(mcp_drops_a_call_whose_client_left) {
    const Bench bench;
    CHECK(runPython("import usdcc.mcp, builtins\nbuiltins._mcp_count = 0\n"
                    "@usdcc.mcp.tool(read_only=True)\n"
                    "def count_it() -> int:\n"
                    "    'Counts.'\n"
                    "    builtins._mcp_count += 1\n"
                    "    return builtins._mcp_count\n"),
          "a tool that counts");
    // The main thread does nothing while the client asks and leaves.
    std::thread([&] {
        const Modern request("tools/call", {{"name", "count_it"}});
        QTcpSocket socket;
        socket.connectToHost(QStringLiteral("127.0.0.1"), bench.port);
        socket.waitForConnected(5000);
        const QByteArray body = text(request.message);
        QByteArray out = "POST /mcp HTTP/1.1\r\nHost: localhost\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
        for (const auto& [name, value] : request.headers) out += name + ": " + value + "\r\n";
        socket.write(out + "\r\n" + body);
        socket.waitForBytesWritten(5000);
        QThread::msleep(200);
        socket.abort();
        QThread::msleep(200);
    }).join();
    Reply after;
    talk([&] { after = callTool(bench.port, "count_it"); });
    CHECK(after.text() == "1", "only the one still waited for ran: %s", after.body.constData());
    runPython("import usdcc.mcp\nusdcc.mcp.remove_tool('count_it')\n");
}

// Settings > AI and --mcp (§7).
USDCC_TEST(mcp_follows_the_settings) {
    const TestSettings testSettings;
    using usdcc::core::Settings;
    using usdcc::core::SettingValue;
    Settings& settings = Settings::instance();
    McpService::defineSettings();
    QTcpServer taken;
    CHECK(taken.listen(QHostAddress(QHostAddress::LocalHost)), "a port that is taken");
    settings.setValue(usdcc::mcp::kPortKey, SettingValue(int(taken.serverPort())));
    McpService service(pythonTestApp().python, pythonTestApp().runner);
    service.start();
    CHECK(!service.server().isListening(), "off until it's turned on");
    settings.setValue(usdcc::mcp::kEnabledKey, SettingValue(true));
    CHECK(service.server().isListening() && service.server().port() > taken.serverPort(), "on, at the next free port: %d", service.server().port());
    const auto* setup = settings.definition(usdcc::mcp::kClientSetupKey);
    CHECK(setup && setup->status && setup->status().text.find("is taken") != std::string::npos, "and it says so: %s", setup && setup->status ? setup->status().text.c_str() : "");
    if (setup) setup->action();
    CHECK(QApplication::clipboard()->text() == QStringLiteral("claude mcp add --transport http usdcc http://127.0.0.1:%1/mcp").arg(service.server().port()),
          "Copy Client Setup: %s", qPrintable(QApplication::clipboard()->text()));
    settings.setValue(usdcc::mcp::kEnabledKey, SettingValue(false));
    CHECK(!service.server().isListening(), "off again");
    service.stop();

    McpService forced(pythonTestApp().python, pythonTestApp().runner);
    forced.start(usdcc::mcp::CommandLineAccess::Read);
    CHECK(forced.server().isListening() && !settings.get<bool>(usdcc::mcp::kEnabledKey), "--mcp turns it on, and leaves the setting");
    forced.stop();
    CHECK(!forced.server().isListening(), "stopped");

    McpService full(pythonTestApp().python, pythonTestApp().runner);
    full.start(usdcc::mcp::CommandLineAccess::Full);
    CHECK(full.server().access() == usdcc::mcp::Access::Full && settings.get<std::string>(usdcc::mcp::kAccessKey) == usdcc::mcp::kReadOnly, "--mcp=full, and leaves the setting");
    full.stop();
    McpService chosen(pythonTestApp().python, pythonTestApp().runner);
    chosen.start(usdcc::mcp::CommandLineAccess::Read);
    CHECK(chosen.server().access() == usdcc::mcp::Access::Read, "reading unless more is asked for");
    settings.setValue(usdcc::mcp::kAccessKey, SettingValue(std::string(usdcc::mcp::kFull)));
    CHECK(chosen.server().isListening() && chosen.server().access() == usdcc::mcp::Access::Full, "the user's choice, at once, and it stays on");
    chosen.stop();
    settings.setValue(usdcc::mcp::kAccessKey, SettingValue(std::string(usdcc::mcp::kReadOnly)));
    settings.setManaged({{usdcc::mcp::kAccessKey, {SettingValue(std::string(usdcc::mcp::kReadOnly)), "Studio"}}}, {});
    McpService reading(pythonTestApp().python, pythonTestApp().runner);
    reading.start(usdcc::mcp::CommandLineAccess::Full);
    CHECK(reading.server().isListening() && reading.server().access() == usdcc::mcp::Access::Read, "a studio that lets clients only read keeps it so");
    reading.stop();

    settings.setManaged({{usdcc::mcp::kEnabledKey, {SettingValue(false), "Studio"}}}, {});
    McpService locked(pythonTestApp().python, pythonTestApp().runner);
    locked.start(usdcc::mcp::CommandLineAccess::Full);
    CHECK(!locked.server().isListening(), "not where a studio locked it off");
    locked.stop();
    settings.setManaged({}, {});

    using Asked = usdcc::mcp::CommandLineAccess;
    CHECK(usdcc::mcp::accessFromText({}) == Asked::None && usdcc::mcp::accessFromText("read") == Asked::Read && usdcc::mcp::accessFromText("full") == Asked::Full && usdcc::mcp::accessFromText("all") == Asked::Unknown,
          "what --mcp can say");
}

// A plugin's tool is offered, and goes with it.
USDCC_TEST(mcp_plugin_tools_go_on_reload) {
    const TestSettings testSettings;
    const QTemporaryDir folder;
    const auto write = [&folder](const QString& name, const QByteArray& content) {
        QDir().mkpath(QFileInfo(folder.filePath(name)).absolutePath());
        QFile file(folder.filePath(name));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) file.write(content);
    };
    const auto code = [](const QByteArray& name) {
        return "import usdcc.mcp\ndef activate(plugin):\n    @usdcc.mcp.tool(read_only=True)\n    def " + name +
               "() -> str:\n        'From a plugin.'\n        return 'hello'\n"
               "    @usdcc.mcp.tool\n    def plugin_edit() -> str:\n        'Edits.'\n        return 'edited'\n";
    };
    write("mcpplug/usdcc-plugin.json", R"({"api": 1, "id": "test.mcpplug", "name": "MCP Plug", "version": "1.0.0", "python": {"module": "mcpplug"}})");
    write("mcpplug/python/mcpplug/__init__.py", code("plugin_look"));
    usdcc::scripting::PluginManager::Options options;
    options.folders = {std::filesystem::path(folder.path().toStdString())};
    options.crashMarker = std::filesystem::path(folder.filePath("marker.txt").toStdString());
    usdcc::scripting::PluginManager plugins(options);
    auto& app = pythonTestApp();
    usdcc::ui::MainWindow window;
    usdcc::ui::ViewPanelRegistry panels;
    const usdcc::scripting::AppContextScope context({&app.stages, &app.undo, &app.tools, &window, &panels, &plugins});
    const Bench bench;
    plugins.scan();
    plugins.activate(pythonTestApp().python);
    // What the Plugins panel lists of it.
    const auto listed = [&plugins] {
        QStringList names;
        for (const auto& added : plugins.find("test.mcpplug")->contributions) names << QString::fromStdString(added.kind + ": " + added.name);
        return names;
    };
    CHECK(listed() == QStringList({"AI tool: plugin_look", "AI tool: plugin_edit (needs Full access)"}), "in the Plugins panel: %s", qPrintable(listed().join(", ")));
    usdcc::scripting::PluginManagerSidePanel panel(plugins);
    panel.refresh();
    CHECK(!panel.findChild<QTreeWidget*>()->findItems(QStringLiteral("Tools for AI clients (2)"), Qt::MatchExactly | Qt::MatchRecursive).isEmpty(), "under a title of its own");
    Reply before, called, after;
    talk([&] {
        before = Modern("tools/list").post(bench.port);
        called = callTool(bench.port, "plugin_look");
    });
    write("mcpplug/python/mcpplug/__init__.py", code("plugin_look_again"));
    const auto reloaded = plugins.reload("test.mcpplug", pythonTestApp().python);
    talk([&] { after = Modern("tools/list").post(bench.port); });
    CHECK(namesIn(before).contains("plugin_look") && called.text() == "hello", "the plugin's tool: %s", qPrintable(namesIn(before).join(' ')));
    CHECK(reloaded.ok && !namesIn(after).contains("plugin_look") && namesIn(after).contains("plugin_look_again"), "after a reload: %s %s", qPrintable(namesIn(after).join(' ')), reloaded.failure.c_str());
    plugins.deactivate(pythonTestApp().python);
    runPython("import usdcc.mcp\nusdcc.mcp.remove_tool('plugin_look_again')\nusdcc.mcp.remove_tool('plugin_edit')\n");
}
