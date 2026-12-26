// usdcc.peers (docs/done/PEERS.md §8.2): a script in the app hosts a room, and a member in C++
// (another usdcc, as far as the room can tell) joins it. Messages, maps, per-peer state and
// notifications both ways; a connection that is disconnected hears nothing more; and a
// closed room's calls raise. Runs in usdcc_python_tests.
#include "python_test_app.h"
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/peers/channel.h"
#include "usdcc/peers/peers.h"
#include "usdcc/peers/room.h"
#include "usdcc/peers/state.h"
#include "usdcc/peers/transfer.h"
#include "usdcc/scripting/app_module.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/ui/peer_relays.h"
#include "usdcc/ui/peers_controller.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

using namespace usdcc::peers;
using usdcc::test::pythonTestApp;
using usdcc::ui::PeersController;

namespace {

std::unique_ptr<PeersController> controllerFor(const QString& name, const QString& folder) {
    Peers::Options options;
    options.profile.name = name;
    options.roomsFolder = folder;
    return std::make_unique<PeersController>(std::make_unique<Peers>(std::move(options)), nullptr,
                                             PeersController::Hooks{});
}

// In one namespace for the whole test: each call sees what the ones before made.
bool python(const std::string& code) {
    return pythonTestApp().python.runString(code, "<peers test>", usdcc::scripting::PythonRuntime::Namespace::Session);
}

// How long a wait for a message or a change gives it: ctest -j runs other test programs beside this
// one, and on a CI runner with four cores a message can take several seconds then.
constexpr int kPatience = 15000;

// Waits, with the event loop running, until the Python expression is true.
bool pythonUntil(const std::string& expression, int milliseconds = kPatience) {
    return QTest::qWaitFor([&] { return python("assert " + expression + "\n"); }, milliseconds);
}

}  // namespace

USDCC_TEST(python_peers_rooms_from_a_script) {
    auto& app = pythonTestApp();
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    auto anna = controllerFor(QStringLiteral("Anna"), folder.path());
    auto ben = controllerFor(QStringLiteral("Ben"), folder.path());
    const usdcc::scripting::AppContextScope scope({&app.stages, &app.undo, &app.tools});
    usdcc::scripting::setPeersController(anna.get());

    CHECK(python("import usdcc.peers as peers\n"
                 "joined_events = []\n"
                 "peers.connect('room_joined', lambda room: joined_events.append(room.name))\n"
                 "room = peers.host('Notes', admission='invited', on_network=False)\n"
                 "assert room.is_host and room.link.startswith('usdcc://join/'), room.link\n"
                 "assert peers.me()['name'] == 'Anna', peers.me()\n"
                 "heard, notes, presence, came = [], [], [], []\n"
                 "chat = room.channel('notes.ping')\n"
                 "listening = chat.on_message(lambda m: heard.append((m.sender.name, m.type, m.body, m.data)))\n"
                 "room.state('notes.items').on_change(lambda key, value, by: notes.append((key, value, by.name)))\n"
                 "room.peer_state('notes.where').on_change(lambda peer, value: presence.append((peer.name, value)))\n"
                 "room.on('peer_joined', lambda peer: came.append(peer.name))\n"),
          "a script couldn't host a room");
    Room* annaRoom = anna->peers()->rooms().value(0);
    CHECK(annaRoom && pythonUntil("joined_events == ['Notes']"), "room_joined didn't come");
    if (!annaRoom) return;

    Room* benRoom = ben->joinLinkOrAddress(annaRoom->link(), {}, nullptr);
    CHECK(benRoom && QTest::qWaitFor([&] { return benRoom->state() == Room::State::Open; }, kPatience), "Ben didn't join");
    if (!benRoom) return;
    CHECK(pythonUntil("came == ['Ben'] and [p.name for p in room.peers()] == ['Anna', 'Ben']"),
          "the script doesn't see Ben");

    // Ben, in C++, to the script. Ben listens first: his own message comes back to him, and may
    // do so while the checks below wait for the script.
    QList<Message> benMessages;
    QObject context;
    QObject::connect(benRoom->channel("notes.ping"), &Channel::received, &context,
                     [&](const Message& m) { benMessages.append(m); });
    benRoom->channel("notes.ping")->send("added", {{"text", "New note on /World/hero"}}, QByteArray("\x01\x02", 2));
    benRoom->state("notes.items")->set("/World/hero", QJsonObject{{"text", "too shiny"}});
    benRoom->peerState("notes.where")->set("/World/hero");
    CHECK(pythonUntil("heard == [('Ben', 'added', {'text': 'New note on /World/hero'}, b'\\x01\\x02')]"),
          "the script didn't hear Ben");
    CHECK(pythonUntil("notes == [('/World/hero', {'text': 'too shiny'}, 'Ben')]"), "the script's map didn't change");
    CHECK(pythonUntil("presence == [('Ben', '/World/hero')]"), "the script didn't see Ben's per-peer state");
    CHECK(python("assert room.state('notes.items').get('/World/hero') == {'text': 'too shiny'}\n"
                 "assert room.peer_state('notes.where').values() == {room.find('ben')[0].id: '/World/hero'}\n"),
          "reading the maps from the script");

    // The script to Ben: a message, a map, a private message and a notification.
    CHECK(python("chat.send('reply', {'n': 1})\n"
                 "room.state('notes.items').set('/World/lamp', [1, 'two', None])\n"
                 "room.state('notes.items').remove('/World/hero')\n"
                 "assert chat.send_private('secret', {'x': 1}, room.find('Ben')[0])\n"
                 "room.notify('Note added', 'On /World/lamp', kind='success', to='ben', id='notes/1',\n"
                 "            actions=[{'label': 'Select', 'select': ['/World/lamp']}])\n"),
          "the script couldn't send");
    CHECK(QTest::qWaitFor([&] { return benMessages.size() >= 3; }, kPatience), "Ben has %lld messages",
          qlonglong(benMessages.size()));
    if (benMessages.size() >= 3) {
        // Ordered messages come back to their sender too: Ben's own "added" first.
        const Message& reply = benMessages[1];
        const Message& secret = benMessages[2];
        CHECK(reply.type == "reply" && reply.body.value("n").toInt() == 1 && reply.from == annaRoom->me().id,
              "Ben's reply: %s", qPrintable(reply.type));
        CHECK(secret.type == "secret" && secret.sealed, "the private message wasn't sealed");
    }
    StateMap* items = benRoom->state("notes.items");
    CHECK(QTest::qWaitFor([&] { return !items->contains("/World/hero") && items->value("/World/lamp").isArray(); }),
          "Ben's map: %s", QJsonDocument(items->items()).toJson(QJsonDocument::Compact).constData());
    CHECK(QTest::qWaitFor([&] { return ben->notifications(benRoom).size() == 1; }), "Ben has no notification");
    if (!ben->notifications(benRoom).isEmpty()) {
        const PeersController::Notification n = *ben->notifications(benRoom).first().notification;
        CHECK(n.title == "Note added" && n.id == "notes/1" && n.actions.size() == 1 &&
                  n.actions.first().paths == QStringList{"/World/lamp"},
              "Ben's notification: %s", qPrintable(n.title));
    }
    CHECK(!python("room.notify('x', actions=[{'label': 'Run', 'run': 'rm -rf /'}])\n"),
          "a notification with an action not on the list was sent");
    CHECK(!python("room.notify('x', to='nobody')\n"), "a notification to nobody didn't raise");

    // Files (docs/done/PEERS.md §7.3), on a plugin's own channel: from the script to Ben, and back.
    QTemporaryDir files;
    {
        QFile out(files.filePath("notes.json"));
        CHECK(out.open(QIODevice::WriteOnly) && out.write("{\"n\": 1}") > 0, "couldn't write");
    }
    TransferInbox::Options inboxOptions;
    inboxOptions.directory = files.filePath("ben-inbox");
    auto* benInbox = new TransferInbox(benRoom, "notes.files", inboxOptions, benRoom);
    QStringList benGot;  // Where each bundle is: the inbox deletes a transfer once it ended
    QObject::connect(benInbox, &TransferInbox::received, &context, [&](Transfer* t) { benGot.append(t->directory()); });
    CHECK(python("got_files = []\n"
                 "taking = room.on_file('notes.files', lambda folder, names, sender: got_files.append((names, sender.name,"
                 " open(folder + '/' + names[0]).read())), accept=lambda sender, names, size: size < 1000)\n"
                 "assert room.send_file('notes.files', r'" +
                 files.filePath("notes.json").toStdString() + "', to='" +
                 benRoom->me().id.toStdString() + "') == 1\n"),
          "the script couldn't send a file");
    CHECK(QTest::qWaitFor([&] { return benGot.size() == 1; }, kPatience), "Ben didn't get the script's file");
    if (!benGot.isEmpty()) {
        QFile in(QDir(benGot.first()).filePath("notes.json"));
        CHECK(in.open(QIODevice::ReadOnly) && in.readAll() == "{\"n\": 1}", "the file isn't what was sent");
    }
    QString manifestError;
    const auto manifest = TransferManifest::fromFiles(files.path(), {"notes.json"}, &manifestError);
    CHECK(manifest && Transfer::send(benRoom, "notes.files", annaRoom->me().id, *manifest, {}, benRoom),
          "Ben couldn't send back: %s", qPrintable(manifestError));
    CHECK(pythonUntil("got_files == [(['notes.json'], 'Ben', '{\"n\": 1}')]"), "the script didn't get Ben's file");

    // Disconnected: nothing more arrives on it.
    python("listening.disconnect()\n");
    benRoom->channel("notes.ping")->send("after", {});
    QTest::qWait(300);
    CHECK(python("assert 'after' not in [h[1] for h in heard], heard\n"), "a disconnected callback still ran");

    // Closed: the room goes, and its calls raise.
    CHECK(python("left = []\npeers.connect('room_left', lambda r: left.append(r))\nroom.close()\n"), "close()");
    CHECK(pythonUntil("len(left) == 1 and peers.rooms() == []"), "room_left didn't come");
    CHECK(!python("room.channel('notes.ping').send('x')\n"), "a closed room's send didn't raise");
    usdcc::scripting::setPeersController(nullptr);
    CHECK(!python("peers.rooms()\n"), "usdcc.peers without the app didn't raise");
}

namespace {

// Where a relay would be, as far as what a host first asks of it (its request, as text).
struct RelayDoor {
    QTcpServer server;
    QByteArray asked;

    RelayDoor() {
        server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            QTcpSocket* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] { asked += socket->readAll(); });
        });
    }
    usdcc::ui::PeerRelay named(const QString& name, const QString& token) const {
        usdcc::ui::PeerRelay relay;
        relay.name = name;
        relay.url = QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort());
        relay.token = token;
        return relay;
    }
    bool askedWith(const QByteArray& token) const {
        return asked.startsWith("GET /host ") && asked.contains("Bearer " + token + "\r\n");
    }
};

}  // namespace

// usdcc.peers with several relays (docs/done/PEERS.md §8.2): relays() lists them without their
// tokens, and host(through_relay=) takes the first or one by its name.
USDCC_TEST(python_peers_host_through_a_named_relay) {
    auto& app = pythonTestApp();
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    auto anna = controllerFor(QStringLiteral("Anna"), folder.path());
    const usdcc::scripting::AppContextScope scope({&app.stages, &app.undo, &app.tools});
    usdcc::scripting::setPeersController(anna.get());
    RelayDoor a;
    RelayDoor b;
    CHECK(usdcc::ui::setPeerRelays({a.named("Studio A", "token-a"), b.named("Studio B", "token-b")}).isEmpty(),
          "two relays in the settings");

    CHECK(python("import usdcc.peers as peers\n"
                 "relays = peers.relays()\n"
                 "assert [r['name'] for r in relays] == ['Studio A', 'Studio B'], relays\n"
                 "assert all(r['url'].startswith('ws://127.0.0.1:') for r in relays), relays\n"
                 "assert all(sorted(r) == ['message', 'name', 'state', 'url'] for r in relays), relays\n"
                 "assert 'token-' not in repr(relays), relays\n"
                 "assert [r['state'] for r in relays] == ['unknown', 'unknown'], relays\n"),
          "relays() from a script");

    CHECK(python("far = peers.host('Far', through_relay='studio b', on_network=False)\n"
                 "assert far.is_host and far.link == '', far.link\n"),
          "a script couldn't host through a relay by its name");
    CHECK(QTest::qWaitFor([&] { return b.askedWith("token-b"); }, kPatience) && a.asked.isEmpty(),
          "the room didn't go to the relay named: \"%s\", \"%s\"", a.asked.constData(), b.asked.constData());

    CHECK(python("try:\n"
                 "    peers.host('Lost', through_relay='Nobody', on_network=False)\n"
                 "    raise AssertionError('hosted through a relay nobody has')\n"
                 "except RuntimeError as error:\n"
                 "    assert 'Nobody' in str(error), error\n"),
          "a relay nobody has didn't raise");

    CHECK(python("near = peers.host('Near', through_relay=True, on_network=False)\n"), "through_relay=True");
    CHECK(QTest::qWaitFor([&] { return a.askedWith("token-a"); }, kPatience), "True isn't the first relay: \"%s\"",
          a.asked.constData());
    CHECK(python("plain = peers.host('Here', on_network=False)\n"
                 "assert plain.link.startswith('usdcc://join/'), plain.link\n"
                 "for room in (far, near, plain):\n"
                 "    room.close()\n"),
          "a room without a relay");
    usdcc::scripting::setPeersController(nullptr);
}
