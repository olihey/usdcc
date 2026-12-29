// The app's usdcc_peers against the Python package's (docs/done/PEERS.md §9, §15): the two
// implementations of one protocol, kept equal by talking to each other. The fixture starts
// the Python hub on free ports, as the HTTP tests start their server; C++ members join it,
// get a notification posted over HTTP and see a map the hub set, and one comes back after a
// cut connection. Then a Python member joins a room the app hosts. Runs in usdcc_peers_tests,
// with build/peers-venv's Python (tests/CMakeLists.txt makes it).
#include "peers_test_support.h"

#include "usdcc/peers/identity.h"
#include "usdcc/peers/relay_check.h"
#include "usdcc/peers/state.h"

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QWebSocket>
#include <QtEndian>

#include <sodium.h>

#include <algorithm>

using namespace usdcc::peers;
using namespace usdcc::peers::test;

namespace {

QProcessEnvironment pythonEnvironment() {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PYTHONPATH"), QStringLiteral(USDCC_SOURCE_DIR "/src/usdcc_peers"));
    environment.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
    return environment;
}

// The hub, started for one test and stopped at its end.
struct PythonHub {
    QTemporaryDir folder;
    QProcess process;
    QString link;
    QString fingerprint;
    int http = 0;
    QString token = QStringLiteral("hub-test-token");

    bool start() {
        QFile tokenFile(folder.filePath(QStringLiteral("hub.token")));
        if (!tokenFile.open(QIODevice::WriteOnly)) {
            return false;
        }
        tokenFile.write(token.toUtf8());
        tokenFile.close();
        process.setProcessEnvironment(pythonEnvironment());
        process.setProcessChannelMode(QProcess::SeparateChannels);
        process.start(QStringLiteral(USDCC_PEERS_PYTHON),
                      {QStringLiteral("-m"), QStringLiteral("usdcc_peers.hub"), QStringLiteral("--name"),
                       QStringLiteral("Studio"), QStringLiteral("--port"), QStringLiteral("0"), QStringLiteral("--http"),
                       QStringLiteral("0"), QStringLiteral("--address"), QStringLiteral("127.0.0.1"),
                       QStringLiteral("--token-file"), tokenFile.fileName(), QStringLiteral("--data"),
                       folder.filePath(QStringLiteral("data")), QStringLiteral("--print-links"), QStringLiteral("--stop-on-eof"),
                       QStringLiteral("--log-level"), QStringLiteral("warning")});
        if (!waitUntil([this] { return process.canReadLine() || process.state() == QProcess::NotRunning; }, 20000) ||
            !process.canReadLine()) {
            std::printf("    the hub didn't start: %s\n", process.readAllStandardError().constData());
            return false;
        }
        const QJsonObject started = QJsonDocument::fromJson(process.readLine()).object();
        link = started.value("rooms").toArray().at(0).toObject().value("link").toString();
        fingerprint = started.value("fingerprint").toString();
        http = started.value("http").toInt();
        return !link.isEmpty() && http > 0;
    }

    // POST to the hub's HTTP side; the status code, or 0 if it didn't answer.
    int post(const QString& path, const QJsonObject& body, const QString& withToken = {}) {
        QNetworkAccessManager network;
        QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1%2").arg(http).arg(path)));
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Authorization", "Bearer " + (withToken.isEmpty() ? token : withToken).toUtf8());
        QNetworkReply* reply = network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
        waitUntil([reply] { return reply->isFinished(); });
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        return status;
    }

    // Stops it as a program that runs it would: on Windows terminate() doesn't reach a
    // console program, so the hub stops when its standard input closes.
    void stop() { process.closeWriteChannel(); }

    ~PythonHub() {
        if (process.state() != QProcess::NotRunning) {
            stop();
            process.waitForFinished(5000);
        }
        if (process.state() != QProcess::NotRunning) {
            process.terminate();
            if (!process.waitForFinished(5000)) {
                process.kill();
                process.waitForFinished(2000);
            }
        }
    }
};

std::unique_ptr<Room> joinLink(const QString& text, const QString& name, const QString& viaAddress = {}) {
    const std::optional<JoinLink> link = parseJoinLink(text);
    CHECK(link.has_value(), "%s isn't a link", qPrintable(text));
    if (!link) {
        return {};
    }
    JoinOptions options;
    options.profile.name = name;
    options.secret = link->secret;
    options.expectedFingerprint = link->fingerprint;
    std::unique_ptr<Room> room(Room::join(viaAddress.isEmpty() ? link->address : viaAddress, options));
    waitUntil([&] { return room->state() != Room::State::Connecting; }, 10000);
    return room;
}

}  // namespace

USDCC_TEST(peers_python_hub_with_cpp_members) {
    PythonHub hub;
    if (!hub.start()) {
        CHECK(false, "the Python hub didn't start (is build/peers-venv there?)");
        return;
    }
    auto anna = joinLink(hub.link, "Anna");
    auto ben = joinLink(hub.link, "Ben");
    CHECK(anna && anna->state() == Room::State::Open && ben && ben->state() == Room::State::Open,
          "C++ members didn't join the Python hub");
    if (!anna || anna->state() != Room::State::Open || !ben || ben->state() != Room::State::Open) {
        return;
    }
    CHECK(anna->hostPeer().fingerprint == hub.fingerprint && anna->name() == "Studio",
          "the hub isn't the host: %s", qPrintable(anna->hostPeer().fingerprint));
    CHECK(waitUntil([&] { return anna->peers().size() == 3; }), "Anna sees %lld in the room",
          qlonglong(anna->peers().size()));

    // Chat between two C++ members, through the Python host's ordering and room key.
    Inbox benChat, annaNotify, benNotify;
    benChat.listen(ben->channel("chat"));
    annaNotify.listen(anna->channel("notify"));
    benNotify.listen(ben->channel("notify"));
    anna->channel("chat")->send("say", {{"text", "hello through Python"}});
    CHECK(waitUntil([&] { return benChat.messages.size() == 1; }), "Ben didn't hear Anna");
    if (!benChat.messages.isEmpty()) {
        const Message& said = benChat.messages.first();
        CHECK(said.from == anna->me().id && said.body.value("text") == "hello through Python" && said.seq > 0,
              "Ben heard %s from %s", qPrintable(said.body.value("text").toString()), qPrintable(said.from));
    }

    // A webhook's notification, to one person by name, and one to everyone.
    CHECK(hub.post("/notify", {{"title", "x"}}, "wrong") == 401, "the hub took a wrong token");
    CHECK(hub.post("/notify", {{"title", "Render finished"}, {"kind", "success"}, {"id", "farm/8812"}, {"to", "ben"}}) ==
              200,
          "the hub didn't take a notification");
    CHECK(hub.post("/notify", {{"title", "Lunch"}}) == 200, "the hub didn't take a notification to everyone");
    CHECK(waitUntil([&] { return benNotify.messages.size() == 2 && annaNotify.messages.size() == 1; }),
          "notifications: Ben has %lld, Anna %lld", qlonglong(benNotify.messages.size()),
          qlonglong(annaNotify.messages.size()));
    if (benNotify.messages.size() == 2) {
        const Message& first = benNotify.messages.first();
        CHECK(first.type == "notify" && first.body.value("title") == "Render finished" &&
                  first.body.value("id") == "farm/8812" && first.from == anna->hostPeer().id,
              "Ben's notification: %s", QJsonDocument(first.body).toJson(QJsonDocument::Compact).constData());
    }

    // A member may read notify but not send on it.
    anna->channel("notify")->send("notify", {{"title", "Spam"}, {"kind", "info"}});
    CHECK(waitUntil([&] { return !annaNotify.refusals.isEmpty(); }), "the hub let Anna send a notification");

    // A map the hub sets, seen by a member; and one a member sets, seen by the other.
    CHECK(hub.post("/state", {{"map", "farm.jobs"}, {"key", "8812"}, {"value", QJsonObject{{"progress", 1.0}}}}) == 200,
          "the hub didn't set a map");
    StateMap* jobs = ben->state("farm.jobs");
    anna->state("notes")->set("/World/hero", "too shiny");
    CHECK(waitUntil([&] {
              return jobs->value("8812").toObject().value("progress").toDouble() == 1.0 &&
                     ben->state("notes")->value("/World/hero") == "too shiny";
          }),
          "Ben's maps: %s", QJsonDocument(ben->state("notes")->items()).toJson(QJsonDocument::Compact).constData());

    // Through a proxy that cuts the connection: back, with what it missed.
    const std::optional<JoinLink> link = parseJoinLink(hub.link);
    Proxy proxy(quint16(link->address.section(':', -1).toUShort()));
    auto cara = joinLink(hub.link, "Cara", proxy.address());
    CHECK(cara && cara->state() == Room::State::Open, "Cara didn't join through the proxy");
    if (!cara || cara->state() != Room::State::Open) {
        return;
    }
    Inbox caraChat;
    caraChat.listen(cara->channel("chat"));
    bool caughtUp = false;
    bool resumed = false;
    QObject::connect(cara.get(), &Room::resumed, cara.get(), [&](bool c) {
        caughtUp = c;
        resumed = true;
    });
    proxy.cut();
    CHECK(waitUntil([&] { return cara->state() == Room::State::Reconnecting; }), "Cara didn't notice the cut");
    anna->channel("chat")->send("say", {{"text", "while Cara was away"}});
    waitUntil([&] { return benChat.messages.size() == 2; });
    proxy.resume();
    CHECK(waitUntil([&] { return resumed && caraChat.messages.size() == 1; }, 15000),
          "Cara: resumed %d, %lld messages", int(resumed), qlonglong(caraChat.messages.size()));
    CHECK(caughtUp, "Cara wasn't caught up");

    // The hub stopping closes the room for its members.
    QString closedReason;
    QObject::connect(anna.get(), &Room::closed, anna.get(), [&](const QString& reason) { closedReason = reason; });
    hub.stop();
    CHECK(waitUntil([&] { return !closedReason.isEmpty(); }, 10000) && closedReason == "The hub stopped",
          "Anna's room closed with \"%s\"", qPrintable(closedReason));
}

USDCC_TEST(peers_python_member_in_cpp_room) {
    HostOptions options;
    options.name = QStringLiteral("App Room");
    options.profile.name = QStringLiteral("Hosting Hilda");
    auto host = hostRoom(options);
    Inbox chat;
    chat.listen(host->channel("chat"));
    host->channel("notify")->setNamedSenders({});
    StateMap* jobs = host->state("farm.jobs");

    // A script, as a studio's tool would be: joins, chats, sets a map, tries to notify,
    // waits for the host's answer and prints what it saw.
    const QString script = QStringLiteral(R"(
import json, sys, threading, usdcc_peers
room = usdcc_peers.join(sys.argv[1], name="Render Farm", key_file=sys.argv[2], app="farm 1.0")
answers, told, refused = threading.Event(), threading.Event(), []
room.channel("chat").on_message(lambda m: m.body.get("text") == "hello Python" and answers.set())
room.channel("notify").on_refused(lambda t, r: (refused.append(r), told.set()))
room.channel("chat").send("say", {"text": "hello from Python"})
room.state("farm.jobs").set("8812", {"progress": 0.5})
room.notify("Not mine to send")
answers.wait(10)
told.wait(5)
print(json.dumps({"answered": answers.is_set(), "refused": refused, "host": room.host.name,
                  "peers": sorted(p.name for p in room.peers())}), flush=True)
room.close()
)");
    QTemporaryDir folder;
    QProcess python;
    python.setProcessEnvironment(pythonEnvironment());
    python.start(QStringLiteral(USDCC_PEERS_PYTHON),
                 {QStringLiteral("-c"), script, host->link(), folder.filePath(QStringLiteral("farm.key"))});
    CHECK(waitUntil([&] { return chat.messages.size() == 1 || python.state() == QProcess::NotRunning; }, 20000) &&
              chat.messages.size() == 1,
          "the host didn't hear Python: %s", python.readAllStandardError().constData());
    if (chat.messages.isEmpty()) {
        return;
    }
    const Message said = chat.messages.first();
    const Peer farm = host->peer(said.from);
    CHECK(said.body.value("text") == "hello from Python" && farm.name == "Render Farm" && farm.app == "farm 1.0",
          "the host heard %s from %s", qPrintable(said.body.value("text").toString()), qPrintable(farm.name));
    CHECK(waitUntil([&] { return jobs->value("8812").toObject().value("progress").toDouble() == 0.5; }),
          "Python's change to the map didn't arrive");
    host->channel("chat")->send("say", {{"text", "hello Python"}});
    // Waited for with the event loop running: the host answers from it.
    CHECK(waitUntil([&] { return python.state() == QProcess::NotRunning; }, 15000) && python.exitCode() == 0,
          "Python ended with %d: %s", python.exitCode(),
          python.readAllStandardError().constData());
    const QJsonObject saw = QJsonDocument::fromJson(python.readAllStandardOutput().trimmed()).object();
    CHECK(saw.value("answered").toBool() && saw.value("host").toString() == "Hosting Hilda" &&
              saw.value("refused").toArray().size() == 1 &&
              saw.value("peers").toArray() == QJsonArray({"Hosting Hilda", "Render Farm"}),
          "Python saw %s", QJsonDocument(saw).toJson(QJsonDocument::Compact).constData());
    CHECK(waitUntil([&] { return host->peers().size() == 1; }), "Python didn't leave");
}

namespace {

// The relay (docs/done/PEERS.md §5.4), started for one test: python -m usdcc_peers.relay.
struct PythonRelay {
    QTemporaryDir folder;
    QProcess process;
    int port = 0;
    QString token = QStringLiteral("relay-test-token");
    QByteArray log;

    bool start(int atPort = 0, bool tls = false) {
        QFile tokenFile(folder.filePath(QStringLiteral("relay.token")));
        if (!tokenFile.open(QIODevice::WriteOnly)) {
            return false;
        }
        tokenFile.write(token.toUtf8());
        tokenFile.close();
        QStringList arguments{QStringLiteral("-m"), QStringLiteral("usdcc_peers.relay"), QStringLiteral("--address"),
                              QStringLiteral("127.0.0.1"), QStringLiteral("--port"), QString::number(atPort),
                              QStringLiteral("--token-file"), tokenFile.fileName(), QStringLiteral("--print-port"),
                              QStringLiteral("--stop-on-eof")};
        if (tls) {
            arguments << QStringLiteral("--certfile") << QStringLiteral(USDCC_SOURCE_DIR "/test_data/peers/relay.pem")
                      << QStringLiteral("--keyfile") << QStringLiteral(USDCC_SOURCE_DIR "/test_data/peers/relay.key");
        }
        process.setProcessEnvironment(pythonEnvironment());
        QObject::connect(&process, &QProcess::readyReadStandardError, &process,
                         [this] { log += process.readAllStandardError(); });
        process.start(QStringLiteral(USDCC_PEERS_PYTHON), arguments);
        if (!waitUntil([this] { return process.canReadLine() || process.state() == QProcess::NotRunning; }, 20000) ||
            !process.canReadLine()) {
            std::printf("    the relay didn't start: %s\n", log.constData());
            return false;
        }
        port = QJsonDocument::fromJson(process.readLine()).object().value("port").toInt();
        return port > 0;
    }
    void stop() {
        process.closeWriteChannel();
        waitUntil([this] { return process.state() == QProcess::NotRunning; }, 10000);
    }
    ~PythonRelay() {
        if (process.state() != QProcess::NotRunning) {
            stop();
        }
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(2000);
        }
    }
};

std::unique_ptr<Room> hostThroughRelay(const QString& relay, const QString& token, QString* failure = nullptr) {
    HostOptions options;
    options.name = QStringLiteral("Far Away");
    options.profile.name = QStringLiteral("Hosting Hilda");
    options.relay = QUrl(relay);
    options.relayToken = token;
    auto host = hostRoom(options);
    if (host) {
        if (failure) {
            QObject::connect(host.get(), &Room::relayFailed, host.get(), [failure](const QString& r) { *failure = r; });
        }
        waitUntil([&] { return host->isOnRelay(); }, 15000);
    }
    return host;
}

}  // namespace

USDCC_TEST(peers_relay_with_cpp_and_python) {
    PythonRelay relay;
    if (!relay.start()) {
        CHECK(false, "the Python relay didn't start");
        return;
    }
    const QString base = QStringLiteral("ws://127.0.0.1:%1").arg(relay.port);
    // A wrong token: the relay turns the host down, and the room says so.
    {
        HostOptions options;
        options.name = QStringLiteral("Stranger");
        options.relay = QUrl(base);
        options.relayToken = QStringLiteral("wrong");
        auto stranger = hostRoom(options);
        QString failure;
        QObject::connect(stranger.get(), &Room::relayFailed, stranger.get(), [&](const QString& r) { failure = r; });
        CHECK(waitUntil([&] { return !failure.isEmpty(); }, 10000) && !stranger->isOnRelay() && stranger->link().isEmpty(),
              "a host with the wrong token got a room on the relay");
    }

    auto host = hostThroughRelay(base, relay.token);
    CHECK(host && host->isOnRelay(), "the host didn't get a room on the relay: %s", relay.log.constData());
    if (!host || !host->isOnRelay()) {
        return;
    }
    const QString link = host->link();
    const std::optional<JoinLink> parsed = parseJoinLink(link);
    CHECK(parsed && parsed->address.isEmpty() && parsed->relay.startsWith(base + "/r/") &&
              parsed->fingerprint == host->me().fingerprint && parsed->secret == host->secret(),
          "the relay link is %s", qPrintable(link));
    CHECK(makeJoinLink(*parsed) == link, "the relay link doesn't come back: %s", qPrintable(makeJoinLink(*parsed)));
    Inbox hostChat;
    hostChat.listen(host->channel("chat"));

    // Two C++ members, through the relay.
    JoinOptions options;
    options.profile.name = QStringLiteral("Anna");
    options.secret = parsed->secret;
    options.expectedFingerprint = parsed->fingerprint;
    std::unique_ptr<Room> anna(Room::join(parsed->target(), options));
    options.profile.name = QStringLiteral("Ben");
    std::unique_ptr<Room> ben(Room::join(parsed->target(), options));
    CHECK(waitUntil([&] { return anna->state() == Room::State::Open && ben->state() == Room::State::Open; }, 10000),
          "the members didn't join through the relay");
    Inbox benChat;
    benChat.listen(ben->channel("chat"));
    anna->channel("chat")->send("say", {{"text", "pineapple through the relay"}});
    CHECK(waitUntil([&] { return benChat.messages.size() == 1 && hostChat.messages.size() == 1; }),
          "Ben has %lld, the host %lld", qlonglong(benChat.messages.size()), qlonglong(hostChat.messages.size()));

    // A Python member, through the same relay.
    const QString script = QStringLiteral(R"(
import json, sys, usdcc_peers
room = usdcc_peers.join(sys.argv[1], name="Farm", key_file=sys.argv[2])
room.channel("chat").send("say", {"text": "hello via relay"})
print(json.dumps(sorted(p.name for p in room.peers())), flush=True)
room.close()
)");
    QTemporaryDir folder;
    QProcess python;
    python.setProcessEnvironment(pythonEnvironment());
    python.start(QStringLiteral(USDCC_PEERS_PYTHON), {"-c", script, link, folder.filePath("farm.key")});
    CHECK(waitUntil([&] { return python.state() == QProcess::NotRunning; }, 20000) && python.exitCode() == 0 &&
              QJsonDocument::fromJson(python.readAllStandardOutput().trimmed()).array() ==
                  QJsonArray({"Anna", "Ben", "Farm", "Hosting Hilda"}),
          "Python through the relay: %s", python.readAllStandardError().constData());
    CHECK(waitUntil([&] { return benChat.messages.size() == 2; }), "Ben didn't hear Python");

    // The relay passes on what it can't read: none of what was said is in its log, which
    // has connections and byte counts.
    CHECK(!relay.log.contains("pineapple") && !relay.log.contains("hello via relay") && relay.log.contains("joined room"),
          "the relay's log: %s", relay.log.constData());

    // The relay goes and comes back on the same port: the room gets the same id there, and
    // the members come back through it, caught up.
    bool resumed = false;
    QObject::connect(ben.get(), &Room::resumed, ben.get(), [&](bool) { resumed = true; });
    const QString roomUrl = parsed->relay;
    const int port = relay.port;
    relay.stop();
    CHECK(waitUntil([&] { return ben->state() == Room::State::Reconnecting && !host->isOnRelay(); }, 10000),
          "nobody noticed the relay going");
    PythonRelay again;
    CHECK(again.start(port), "the relay didn't start again on port %d", port);
    CHECK(waitUntil([&] { return host->isOnRelay(); }, 20000) && parseJoinLink(host->link())->relay == roomUrl,
          "the room isn't on the relay again as %s", qPrintable(roomUrl));
    CHECK(waitUntil([&] { return resumed && anna->state() == Room::State::Open; }, 30000), "the members didn't come back");
    anna->channel("chat")->send("say", {{"text", "back"}});
    CHECK(waitUntil([&] { return benChat.messages.size() == 3; }), "Ben didn't hear Anna after the relay came back");
}

// A room hosted again with the secret and the relay's room id it had (HostOptions::secret,
// relayRoom) has the link it had, as a service's room does after a restart. While another
// room has the id, the relay gives a different one.
USDCC_TEST(peers_relay_room_keeps_its_link) {
    PythonRelay relay;
    if (!relay.start()) {
        CHECK(false, "the Python relay didn't start");
        return;
    }
    HostOptions options;
    options.name = QStringLiteral("Always There");
    options.profile.name = QStringLiteral("Hosting Hilda");
    options.profile.identity = Identity::generate();
    options.relay = QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(relay.port));
    options.relayToken = relay.token;
    auto first = hostRoom(options);
    CHECK(first && first->relayRoom().isEmpty(), "a room has an id on the relay before the relay gave one");
    if (!first || !waitUntil([&] { return first->isOnRelay(); }, 15000)) {
        CHECK(false, "the host didn't get a room on the relay: %s", relay.log.constData());
        return;
    }
    const QString link = first->link();
    const std::optional<JoinLink> parsed = parseJoinLink(link);
    CHECK(parsed && !first->relayRoom().isEmpty() && parsed->relay.endsWith("/r/" + first->relayRoom()) &&
              parsed->secret == first->secret(),
          "the link %s doesn't end in the room's id %s", qPrintable(link), qPrintable(first->relayRoom()));

    options.secret = first->secret();
    options.relayRoom = first->relayRoom();
    {
        auto second = hostRoom(options);
        CHECK(second && waitUntil([&] { return second->isOnRelay(); }, 15000) && second->secret() == first->secret() &&
                  second->relayRoom() != first->relayRoom(),
              "a second room got the id the first still has");
    }
    first.reset();
    waitUntil([] { return false; }, 500);  // the relay lets the id go
    auto again = hostRoom(options);
    CHECK(again && waitUntil([&] { return again->isOnRelay(); }, 15000) && again->link() == link,
          "hosted again, the link is %s, not %s", again ? qPrintable(again->link()) : "", qPrintable(link));
    // And it is a link that works.
    JoinOptions join;
    join.profile.name = QStringLiteral("Ben");
    join.secret = parsed->secret;
    join.expectedFingerprint = parsed->fingerprint;
    std::unique_ptr<Room> ben(Room::join(parsed->target(), join));
    CHECK(waitUntil([&] { return ben->state() == Room::State::Open; }, 15000), "the link it had before doesn't let a member in");
}

USDCC_TEST(peers_relay_wss) {
    // The test CA, trusted by this process only (test_data/peers/README.md).
    QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
    const QList<QSslCertificate> ca =
        QSslCertificate::fromPath(QStringLiteral(USDCC_SOURCE_DIR "/test_data/peers/relay_ca.pem"));
    CHECK(ca.size() == 1, "no test CA");
    const QSslConfiguration before = tls;
    tls.addCaCertificates(ca);
    QSslConfiguration::setDefaultConfiguration(tls);
    struct Restore {
        QSslConfiguration configuration;
        ~Restore() { QSslConfiguration::setDefaultConfiguration(configuration); }
    } restore{before};

    PythonRelay relay;
    if (!relay.start(0, true)) {
        CHECK(false, "the relay didn't start with TLS");
        return;
    }
    QString failure;
    auto host = hostThroughRelay(QStringLiteral("wss://127.0.0.1:%1").arg(relay.port), relay.token, &failure);
    CHECK(host && host->isOnRelay(), "the host didn't get a room on the wss:// relay (TLS backend %s): %s\n%s",
          qPrintable(QSslSocket::activeBackend()), qPrintable(failure), relay.log.constData());
    if (!host || !host->isOnRelay()) {
        return;
    }
    const std::optional<JoinLink> parsed = parseJoinLink(host->link());
    CHECK(parsed && parsed->relay.startsWith("wss://"), "the link: %s", qPrintable(host->link()));
    JoinOptions options;
    options.profile.name = QStringLiteral("Anna");
    options.secret = parsed->secret;
    options.expectedFingerprint = parsed->fingerprint;
    std::unique_ptr<Room> anna(Room::join(parsed->target(), options));
    CHECK(waitUntil([&] { return anna->state() == Room::State::Open; }, 10000) && anna->peers().size() == 2,
          "Anna didn't join through wss://");
}

namespace {

// What a RelayCheck (relay_check.h) said, and what it wrote to the log while it ran.
struct Checked {
    bool finished = false;
    bool ok = false;
    QString message;
    QStringList log;  // usdcc.peers only, "I …" or "W …"

    bool logged(const QString& start, const QString& part = {}) const {
        return std::any_of(log.begin(), log.end(),
                           [&](const QString& line) { return line.startsWith(start) && line.contains(part); });
    }
};

QStringList* g_checkLog = nullptr;
QtMessageHandler g_checkPrevious = nullptr;

void keepPeersLog(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (g_checkLog && qstrcmp(context.category, "usdcc.peers") == 0) {
        g_checkLog->append((type == QtWarningMsg ? QStringLiteral("W ") : QStringLiteral("I ")) + message);
    }
    if (g_checkPrevious) {
        g_checkPrevious(type, context, message);
    }
}

Checked checkRelay(const QString& relay, const QString& token, int timeoutMs = 15000) {
    Checked result;
    g_checkLog = &result.log;
    g_checkPrevious = qInstallMessageHandler(keepPeersLog);
    {
        RelayCheck check{QUrl(relay), token};
        check.setTimeout(timeoutMs);
        QObject::connect(&check, &RelayCheck::finished, &check, [&](bool ok, const QString& message) {
            CHECK(!result.finished, "the check finished twice: %s", qPrintable(message));
            result.finished = true;
            result.ok = ok;
            result.message = message;
        });
        check.start();
        CHECK(!result.finished, "the check answered from within start()");
        waitUntil([&] { return result.finished; }, timeoutMs + 5000);
    }
    qInstallMessageHandler(g_checkPrevious);
    g_checkLog = nullptr;
    CHECK(result.finished, "the check of %s never finished", qPrintable(relay));
    return result;
}

}  // namespace

// The relay of the settings, asked when usdcc starts (docs/done/PEERS.md §14.6): the log says that
// it is there, or why a room couldn't be hosted through it.
USDCC_TEST(peers_relay_check) {
    PythonRelay relay;
    if (!relay.start()) {
        CHECK(false, "the Python relay didn't start");
        return;
    }
    const QString name = QStringLiteral("127.0.0.1:%1").arg(relay.port);
    const QString base = QStringLiteral("ws://") + name;

    // A relay that takes the token: said so, in the log too, and no room is left on it.
    Checked good = checkRelay(base, relay.token);
    CHECK(good.ok && good.message.startsWith(QStringLiteral("Connected to the relay at ") + name),
          "a relay that is there: %s", qPrintable(good.message));
    CHECK(good.logged(QStringLiteral("I Checking the relay at ") + name) &&
              good.logged(QStringLiteral("I Connected to the relay at ") + name, QStringLiteral("takes the token")),
          "the log of a relay that is there: %s", qPrintable(good.log.join(u'\n')));
    CHECK(!good.log.join(u'\n').contains(relay.token) && !good.message.contains(relay.token), "the token is in the log");
    CHECK(waitUntil([&] { return relay.log.contains("closed after"); }, 10000),
          "the check left its room on the relay: %s", relay.log.constData());

    // A trailing slash in the setting is the same relay.
    CHECK(checkRelay(base + u'/', relay.token).ok, "a relay's URL with a slash at its end");

    // A wrong token, and none: a warning that names the token.
    for (const QString& token : {QStringLiteral("wrong"), QString()}) {
        Checked refused = checkRelay(base, token);
        CHECK(!refused.ok && refused.message.contains(QStringLiteral("token")), "a wrong token: %s",
              qPrintable(refused.message));
        CHECK(refused.logged(QStringLiteral("W The relay at ") + name, QStringLiteral("token")) &&
                  !refused.logged(QStringLiteral("I Connected")),
              "the log of a wrong token: %s", qPrintable(refused.log.join(u'\n')));
    }

    // Something that isn't a relay's URL: no connection is tried.
    for (const QString& url : {QStringLiteral("http://") + name, QStringLiteral("relay.example"), QStringLiteral("wss://")}) {
        Checked bad = checkRelay(url, relay.token);
        CHECK(!bad.ok && bad.message.contains(QStringLiteral("ws://")), "%s as a relay: %s", qPrintable(url),
              qPrintable(bad.message));
    }

    // Nothing listens there.
    QTcpServer gone;
    CHECK(gone.listen(QHostAddress::LocalHost), "no port for the test");
    const int freePort = gone.serverPort();
    gone.close();
    Checked nobody = checkRelay(QStringLiteral("ws://127.0.0.1:%1").arg(freePort), relay.token);
    CHECK(!nobody.ok && nobody.message.startsWith(QStringLiteral("Couldn't reach the relay")) &&
              nobody.logged(QStringLiteral("W The relay at 127.0.0.1:%1 can't be used").arg(freePort)),
          "a relay that isn't there: %s", qPrintable(nobody.message));

    // Something takes the connection and says nothing: the check gives up.
    QTcpServer silent;
    CHECK(silent.listen(QHostAddress::LocalHost), "no port for the test");
    Checked waited = checkRelay(QStringLiteral("ws://127.0.0.1:%1").arg(silent.serverPort()), relay.token, 1000);
    CHECK(!waited.ok && waited.message.contains(QStringLiteral("didn't answer within 1 s")), "a relay that says nothing: %s",
          qPrintable(waited.message));
}

// The same of a relay with TLS: asked without it, the answer says wss://; with a certificate
// this machine doesn't trust, it says so.
USDCC_TEST(peers_relay_check_tls) {
    PythonRelay relay;
    if (!relay.start(0, true)) {
        CHECK(false, "the relay didn't start with TLS");
        return;
    }
    const QString name = QStringLiteral("127.0.0.1:%1").arg(relay.port);

    Checked plain = checkRelay(QStringLiteral("ws://") + name, relay.token);
    CHECK(!plain.ok && plain.message.contains(QStringLiteral("wss://")), "ws:// to a relay with TLS: %s",
          qPrintable(plain.message));

    Checked untrusted = checkRelay(QStringLiteral("wss://") + name, relay.token);
    CHECK(!untrusted.ok && untrusted.message.startsWith(QStringLiteral("The relay's certificate isn't trusted")),
          "wss:// to a relay whose CA isn't trusted: %s", qPrintable(untrusted.message));

    // With the test CA, trusted by this process only (test_data/peers/README.md).
    const QSslConfiguration before = QSslConfiguration::defaultConfiguration();
    QSslConfiguration tls = before;
    tls.addCaCertificates(QSslCertificate::fromPath(QStringLiteral(USDCC_SOURCE_DIR "/test_data/peers/relay_ca.pem")));
    QSslConfiguration::setDefaultConfiguration(tls);
    Checked trusted = checkRelay(QStringLiteral("wss://") + name, relay.token);
    QSslConfiguration::setDefaultConfiguration(before);
    CHECK(trusted.ok && trusted.logged(QStringLiteral("I Connected to the relay at ") + name),
          "wss:// to a relay whose CA is trusted (TLS backend %s): %s\n%s", qPrintable(QSslSocket::activeBackend()),
          qPrintable(trusted.message), relay.log.constData());
}

namespace {

// A web page's side of a room through a relay (docs/done/PEERS.md §6.1, docs/PEERS_PROTOCOL.md §3),
// as the broadcast page does it with libsodium.js: written here with libsodium, apart from the
// room's own code, so the two are checked against each other.
struct EncryptedGuest {
    QWebSocket socket;
    QByteArray eph, ephSecret, tx, rx, hostKey;
    quint64 txCount = 0, rxCount = 0;
    QHash<quint32, QByteArray> keys;
    QList<Message> messages;
    QList<QByteArray> envelopes;  // The room envelopes as they came, for comparing copies
    QString failure;
    bool closed = false;

    EncryptedGuest(const QString& origin) : socket(origin) {
        ensure();
        socket.setMaxAllowedIncomingMessageSize(64 * 1024 * 1024);
        QObject::connect(&socket, &QWebSocket::binaryMessageReceived, &socket, [this](const QByteArray& d) { onData(d); });
        QObject::connect(&socket, &QWebSocket::disconnected, &socket, [this] { closed = true; });
    }
    static void ensure() { CHECK(sodium_init() >= 0, "libsodium didn't start"); }
    static const unsigned char* u(const QByteArray& b) { return reinterpret_cast<const unsigned char*>(b.constData()); }
    static QByteArray nonce(quint64 counter) {
        QByteArray n(crypto_aead_xchacha20poly1305_ietf_NPUBBYTES, '\0');
        qToLittleEndian<quint64>(counter, n.data());
        return n;
    }
    static QString fingerprint(const QByteArray& key) {
        unsigned char hash[20];
        crypto_generichash(hash, sizeof hash, u(key), quint64(key.size()), nullptr, 0);
        static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
        QString out;
        quint32 buffer = 0;
        int bits = 0;
        for (const unsigned char byte : hash) {
            buffer = (buffer << 8) | byte;
            bits += 8;
            while (bits >= 5) {
                out += QLatin1Char(alphabet[(buffer >> (bits - 5)) & 31]);
                bits -= 5;
            }
        }
        if (bits > 0) out += QLatin1Char(alphabet[(buffer << (5 - bits)) & 31]);
        return out;
    }
    void sendPlain(const Message& message) { socket.sendBinaryMessage(encodeFrame(message)); }
    void sendSealed(const Message& message) {
        const QByteArray plain = encodeFrame(message);
        QByteArray out(1 + plain.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES, Qt::Uninitialized);
        out[0] = 1;
        unsigned long long length = 0;
        crypto_aead_xchacha20poly1305_ietf_encrypt(reinterpret_cast<unsigned char*>(out.data()) + 1, &length, u(plain),
                                                   quint64(plain.size()), nullptr, 0, nullptr, u(nonce(txCount++)), u(tx));
        socket.sendBinaryMessage(out);
    }
    static Message control(const QString& type, const QJsonObject& body) {
        Message message;
        message.channel = QStringLiteral("room");
        message.type = type;
        message.body = body;
        return message;
    }
    // hello with a key of this connection, then auth once the host proved itself.
    void join(const QUrl& url, const QString& expectedFingerprint, const QString& secret, const QString& name) {
        eph.resize(crypto_kx_PUBLICKEYBYTES);
        ephSecret.resize(crypto_kx_SECRETKEYBYTES);
        crypto_kx_keypair(reinterpret_cast<unsigned char*>(eph.data()), reinterpret_cast<unsigned char*>(ephSecret.data()));
        m_expected = expectedFingerprint;
        m_secret = secret;
        m_name = name;
        QObject::connect(&socket, &QWebSocket::connected, &socket, [this] {
            sendPlain(control("hello", {{"protocol", 1}, {"eph", QString::fromLatin1(eph.toBase64())}}));
        });
        socket.open(url);
    }
    const Message* find(const QString& channel, const QString& type) const {
        for (const Message& m : messages) {
            if (m.channel == channel && m.type == type) return &m;
        }
        return nullptr;
    }
    void onData(const QByteArray& data) {
        std::optional<QByteArray> plain;
        if (rx.isEmpty() && !data.isEmpty() && data[0] == 0) {
            plain = data;
        } else if (!data.isEmpty() && data[0] == 1 && !rx.isEmpty()) {
            QByteArray out(data.size() - 1 - crypto_aead_xchacha20poly1305_ietf_ABYTES, Qt::Uninitialized);
            unsigned long long length = 0;
            if (crypto_aead_xchacha20poly1305_ietf_decrypt(reinterpret_cast<unsigned char*>(out.data()), &length, nullptr,
                                                           u(data) + 1, quint64(data.size() - 1), nullptr, 0,
                                                           u(nonce(rxCount++)), u(rx)) == 0) {
                plain = out;
            }
        } else if (!data.isEmpty() && data[0] == 2 && !rx.isEmpty()) {
            envelopes.append(data);
            const quint32 epoch = qFromBigEndian<quint32>(data.constData() + 1);
            if (!keys.contains(epoch)) return;  // A key still on its way
            const QByteArray cipher = data.mid(93);
            const QByteArray signedPart = data.mid(1, 28) + cipher;
            if (crypto_sign_verify_detached(u(data) + 29, u(signedPart), quint64(signedPart.size()), u(hostKey)) != 0) {
                failure = QStringLiteral("a room message the host didn't sign");
                return;
            }
            QByteArray out(cipher.size() - crypto_aead_xchacha20poly1305_ietf_ABYTES, Qt::Uninitialized);
            unsigned long long length = 0;
            if (crypto_aead_xchacha20poly1305_ietf_decrypt(reinterpret_cast<unsigned char*>(out.data()), &length, nullptr,
                                                           u(cipher), quint64(cipher.size()), nullptr, 0, u(data) + 5,
                                                           u(keys.value(epoch))) == 0) {
                plain = out;
            }
        }
        if (!plain) {
            failure = QStringLiteral("a message that didn't open (%1 bytes, first %2)").arg(data.size()).arg(int(data[0]));
            return;
        }
        const std::optional<Frame> frame = decodeFrame(*plain);
        if (!frame) {
            failure = QStringLiteral("not a frame");
            return;
        }
        const Message& message = frame->message;
        messages.append(message);
        if (message.channel == u"room" && message.type == u"challenge") onChallenge(message.body);
        if (message.channel == u"room" && (message.type == u"welcome" || message.type == u"key")) {
            const QJsonObject key = message.type == u"key" ? message.body : message.body.value("roomKey").toObject();
            if (!key.isEmpty()) {
                keys.insert(quint32(key.value("epoch").toInteger()), QByteArray::fromBase64(key.value("key").toString().toLatin1()));
            }
        }
    }
    void onChallenge(const QJsonObject& body) {
        const QByteArray hostEph = QByteArray::fromBase64(body.value("eph").toString().toLatin1());
        hostKey = QByteArray::fromBase64(body.value("key").toString().toLatin1());
        const QByteArray proof = QByteArray("usdcc-peers-1 host") + hostEph + eph;
        const QByteArray sig = QByteArray::fromBase64(body.value("sig").toString().toLatin1());
        if (fingerprint(hostKey) != m_expected || hostKey.size() != crypto_sign_PUBLICKEYBYTES ||
            sig.size() != crypto_sign_BYTES ||
            crypto_sign_verify_detached(u(sig), u(proof), quint64(proof.size()), u(hostKey)) != 0) {
            failure = QStringLiteral("not the host of the link");
            socket.close();
            return;
        }
        rx.resize(crypto_kx_SESSIONKEYBYTES);
        tx.resize(crypto_kx_SESSIONKEYBYTES);
        if (crypto_kx_client_session_keys(reinterpret_cast<unsigned char*>(rx.data()), reinterpret_cast<unsigned char*>(tx.data()),
                                          u(eph), u(ephSecret), u(hostEph)) != 0) {
            failure = QStringLiteral("the host's key for this connection is no good");
            return;
        }
        sendSealed(control("auth", {{"secret", m_secret}, {"name", m_name}}));
    }

private:
    QString m_expected, m_secret, m_name;
};

}  // namespace

// Phase 4b of docs/done/VIEWPORT_BROADCAST.md: a room with guests through the relay. The relay
// serves the page the host sent it, pages connect at its /r/<id>/ws, a plain page is refused, an
// encrypted one is let in, and what goes to every guest reaches the relay once, sealed: the
// relay's log never has it.
USDCC_TEST(peers_relay_guest_pages) {
    PythonRelay relay;
    if (!relay.start()) {
        CHECK(false, "the Python relay didn't start");
        return;
    }
    QTemporaryDir pages;
    {
        QFile index(pages.filePath("index.html"));
        CHECK(index.open(QIODevice::WriteOnly) && index.write("<!doctype html>the broadcast page") > 0, "no index.html");
        QFile script(pages.filePath("app.js"));
        CHECK(script.open(QIODevice::WriteOnly) && script.write("// the page's script") > 0, "no app.js");
    }
    const QString base = QStringLiteral("ws://127.0.0.1:%1").arg(relay.port);
    const QString origin = QStringLiteral("http://127.0.0.1:%1").arg(relay.port);
    HostOptions options;
    options.name = QStringLiteral("On Air");
    options.guests = true;
    options.pageDirectory = pages.path();
    options.relay = QUrl(base);
    options.relayToken = relay.token;
    auto host = hostRoom(options);
    if (!host) return;
    Channel* view = host->channel("view", Delivery::LatestOnly);
    view->setSenders(Senders::Host);
    view->setOpenToGuests(true);
    CHECK(waitUntil([&] { return host->isOnRelay(); }, 15000), "the host didn't get a room on the relay: %s",
          relay.log.constData());
    const QUrl link = host->guestLink();
    const QUrlQuery fragment(link.fragment());
    CHECK(link.scheme() == "http" && link.port() == relay.port && link.path().startsWith("/r/") && link.path().endsWith('/') &&
              fragment.queryItemValue("s") == host->guestSecret() && fragment.queryItemValue("k") == host->me().fingerprint,
          "the guests' link through the relay is %s", qPrintable(link.toString()));

    // The page, from the relay.
    QNetworkAccessManager network;
    const auto get = [&](const QUrl& url) {
        QNetworkReply* reply = network.get(QNetworkRequest(url));
        waitUntil([reply] { return reply->isFinished(); });
        const QByteArray body = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 ? reply->readAll() : QByteArray();
        reply->deleteLater();
        return body;
    };
    QByteArray page;
    waitUntil([&] { return !(page = get(link.adjusted(QUrl::RemoveFragment))).isEmpty(); }, 5000);
    CHECK(page == "<!doctype html>the broadcast page", "the relay served %s", page.constData());
    CHECK(get(link.adjusted(QUrl::RemoveFragment).resolved(QUrl("app.js"))) == "// the page's script",
          "the relay didn't serve the page's script");

    QUrl socketUrl = link.adjusted(QUrl::RemoveFragment).resolved(QUrl("ws"));
    socketUrl.setScheme("ws");

    // A page on a plain link's terms: refused, the relay mustn't read it.
    {
        QWebSocket plain(origin);
        QStringList said;
        QObject::connect(&plain, &QWebSocket::binaryMessageReceived, &plain, [&](const QByteArray& data) {
            if (auto frame = decodeFrame(data)) said.append(frame->message.body.value("reason").toString());
        });
        QObject::connect(&plain, &QWebSocket::connected, &plain, [&] {
            plain.sendBinaryMessage(encodeFrame(EncryptedGuest::control(
                "hello", {{"protocol", 1}, {"secret", host->guestSecret()}, {"name", "Plain"}})));
        });
        plain.open(socketUrl);
        CHECK(waitUntil([&] { return !said.isEmpty(); }, 10000) && said.first().contains("encrypt"),
              "a plain page through the relay: %s", qPrintable(said.join("; ")));
    }

    // Two encrypted pages.
    EncryptedGuest anna(origin), ben(origin);
    anna.join(socketUrl, host->me().fingerprint, host->guestSecret(), "Anna");
    ben.join(socketUrl, host->me().fingerprint, host->guestSecret(), "Ben");
    CHECK(waitUntil([&] { return anna.find("room", "welcome") && ben.find("room", "welcome"); }, 10000),
          "the pages weren't let in: %s %s", qPrintable(anna.failure), qPrintable(ben.failure));
    CHECK(anna.failure.isEmpty() && ben.failure.isEmpty() && !anna.keys.isEmpty(), "%s %s", qPrintable(anna.failure),
          qPrintable(ben.failure));
    const QList<Peer> peers = host->peers();
    CHECK(std::count_if(peers.begin(), peers.end(), [](const Peer& p) { return p.kind == Peer::Kind::Guest; }) == 2,
          "the host doesn't have two guests");

    // A picture for everyone: sealed once under the guests' key, the same bytes to both.
    view->send("frame", {{"w", 4}}, QByteArray("PICTURE-BYTES-0451"));
    CHECK(waitUntil([&] { return anna.find("view", "frame") && ben.find("view", "frame"); }, 10000),
          "the pages didn't get the picture: %s %s", qPrintable(anna.failure), qPrintable(ben.failure));
    CHECK(anna.find("view", "frame")->bytes == "PICTURE-BYTES-0451", "the picture changed on the way");
    CHECK(!anna.envelopes.isEmpty() && !ben.envelopes.isEmpty() && anna.envelopes.last() == ben.envelopes.last(),
          "the guests didn't get the same sealed copy");
    // And from a page to the host.
    Inbox chat;
    host->channel("chat")->setOpenToGuests(true);
    chat.listen(host->channel("chat"));
    anna.sendSealed([] {
        Message m;
        m.channel = "chat";
        m.type = "say";
        m.body = {{"text", "PAGE-SECRET-77"}};
        return m;
    }());
    CHECK(waitUntil([&] { return !chat.messages.isEmpty(); }, 10000) &&
              chat.messages.first().body.value("text").toString() == "PAGE-SECRET-77",
          "the host didn't hear the page");

    // A page with the peers' secret but no key is only ever turned away.
    EncryptedGuest mallory(origin);
    mallory.join(socketUrl, host->me().fingerprint, host->secret(), "Mallory");
    CHECK(waitUntil([&] { return mallory.find("room", "denied") || mallory.closed; }, 10000) &&
              !mallory.find("room", "welcome"),
          "a page with the peers' secret got in");

    // Ben leaves: Anna gets a new guests' key, which Ben never sees.
    const int keysBefore = int(anna.keys.size());
    ben.socket.close();
    CHECK(waitUntil([&] { return anna.keys.size() > keysBefore; }, 10000), "no new guests' key after a guest left");
    view->send("frame", {{"w", 4}}, QByteArray("PICTURE-BYTES-0452"));
    CHECK(waitUntil([&] {
              const Message* last = nullptr;
              for (const Message& m : anna.messages) {
                  if (m.channel == u"view") last = &m;
              }
              return last && last->bytes == "PICTURE-BYTES-0452";
          },
                    10000),
          "Anna didn't get the picture under the new key: %s", qPrintable(anna.failure));

    CHECK(!relay.log.contains("PICTURE-BYTES") && !relay.log.contains("PAGE-SECRET"), "the relay's log: %s",
          relay.log.constData());
}
