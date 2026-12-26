// usdcc_peers, phase 1b (docs/done/PEERS.md §14): identities, the encrypted handshake and
// the room key, reconnecting, shared state, and who may join. A member that should be
// watched or cut off joins through a small TCP proxy in the test, which keeps every
// byte that passes and can drop the connection. Runs in usdcc_peers_tests.
#include "peers_test_support.h"

#include "usdcc/peers/identity.h"
#include "usdcc/peers/state.h"

#include <QJsonArray>
#include <QPointer>
#include <QRandomGenerator>

#include <vector>

using namespace usdcc::peers;
using namespace usdcc::peers::test;

namespace {

// Joins without the secret, as a member that found the room does.
std::unique_ptr<Room> joinFound(Room& host, const QString& name, QString* closedReason, const QString& password = {},
                                const Identity& identity = {}) {
    JoinOptions options;
    options.profile.name = name;
    options.profile.identity = identity;
    options.password = password;
    options.expectedFingerprint = host.me().fingerprint;
    std::unique_ptr<Room> room(Room::join(address(host), options));
    QObject::connect(room.get(), &Room::closed, room.get(), [closedReason](const QString& r) { *closedReason = r; });
    return room;
}

}  // namespace

USDCC_TEST(peers_identity_and_links) {
    const Identity a = Identity::generate();
    const Identity b = Identity::generate();
    CHECK(a.isValid() && b.isValid() && a.fingerprint() != b.fingerprint(), "two identities are one");
    CHECK(a.fingerprint().size() == 32, "a fingerprint is %lld characters", qlonglong(a.fingerprint().size()));
    const QByteArray signature = a.sign("hello");
    CHECK(Identity::verify(a.publicKey(), "hello", signature), "a signature doesn't verify");
    CHECK(!Identity::verify(b.publicKey(), "hello", signature) && !Identity::verify(a.publicKey(), "hellO", signature),
          "a signature verifies for the wrong key or message");
    const Identity again = Identity::fromSecretKey(a.secretKey());
    CHECK(again.isValid() && again.fingerprint() == a.fingerprint(), "a stored key doesn't come back");
    QByteArray broken = a.secretKey();
    broken[40] = char(broken[40] ^ 1);
    CHECK(!Identity::fromSecretKey(broken).isValid() && !Identity::fromSecretKey("short").isValid(),
          "a damaged key is taken");

    const QString link = makeJoinLink({"192.168.1.20:47800", a.fingerprint(), "s3cr+t/="});
    const std::optional<JoinLink> parsed = parseJoinLink(link);
    CHECK(parsed && parsed->address == "192.168.1.20:47800" && parsed->fingerprint == a.fingerprint() &&
              parsed->secret == "s3cr+t/=",
          "%s didn't come back", qPrintable(link));
    CHECK(!parseJoinLink("http://example.com") && !parseJoinLink("usdcc://join/nohost#k=a"),
          "something else is a link");
}

USDCC_TEST(peers_nothing_readable_on_the_wire) {
    HostOptions options;
    options.profile.name = "Hosting Hilda";
    auto host = hostRoom(options);
    host->channel("chat");
    host->channel("view", Delivery::LatestOnly);
    StateMap* hostNotes = host->state("notes");
    Proxy proxy(host->port());
    auto anna = joinThrough(proxy.address(), "Anna Proxyname", host->secret());
    CHECK(anna->state() == Room::State::Open, "Anna didn't join through the proxy");
    Inbox annaChat, annaView;
    annaChat.listen(anna->channel("chat"));
    annaView.listen(anna->channel("view", Delivery::LatestOnly));
    Inbox hostChat;
    hostChat.listen(host->findChannel("chat"));

    anna->channel("chat")->send("say", {{"text", "the pineapple plan"}});
    host->channel("chat")->send("say", {{"text", "mango reply"}});
    host->findChannel("view")->send("frame", {}, QByteArray("PICTUREBYTES"));
    hostNotes->set("shot_12", "approved-by-hilda");
    StateMap* annaNotes = anna->state("notes");
    CHECK(waitUntil([&] {
              return hostChat.messages.size() == 2 && annaChat.messages.size() == 2 && annaView.messages.size() == 1 &&
                     annaNotes->value("shot_12") == QJsonValue("approved-by-hilda");
          }),
          "the messages didn't arrive");
    CHECK(proxy.captured.contains("challenge") && proxy.captured.size() > 1000, "the proxy saw nothing");
    for (const QByteArray& readable : {QByteArray("pineapple"), QByteArray("mango"), QByteArray("Proxyname"),
                                       QByteArray("Hilda"), QByteArray("PICTUREBYTES"), QByteArray("approved"),
                                       QByteArray("\"chat\""), QByteArray("\"view\""), host->secret().toUtf8()}) {
        CHECK(!proxy.captured.contains(readable), "'%s' is readable on the wire", readable.constData());
    }
    CHECK(anna->hostPeer().fingerprint == host->me().fingerprint && anna->hostPeer().name == "Hosting Hilda",
          "Anna doesn't know who the host is");
}

USDCC_TEST(peers_wrong_key_is_refused) {
    auto host = hostRoom();
    JoinOptions options;
    options.secret = host->secret();
    options.expectedFingerprint = Identity::generate().fingerprint();  // Not the host's
    QString reason;
    std::unique_ptr<Room> room(Room::join(address(*host), options));
    QObject::connect(room.get(), &Room::closed, room.get(), [&](const QString& r) { reason = r; });
    CHECK(waitUntil([&] { return room->state() == Room::State::Closed; }), "joined a host with another key");
    CHECK(reason.contains("Wrong key"), "refused, but for: %s", qPrintable(reason));
    CHECK(host->peers().size() == 1, "the host let it in anyway");

    // The right key goes in.
    options.expectedFingerprint = host->me().fingerprint;
    std::unique_ptr<Room> right(Room::join(address(*host), options));
    CHECK(waitUntil([&] { return right->state() == Room::State::Open; }), "the right key was refused");
}

USDCC_TEST(peers_reconnect_catches_up) {
    auto host = hostRoom();
    Channel* chat = host->channel("chat");
    Proxy proxy(host->port());
    auto anna = joinThrough(proxy.address(), "Anna", host->secret());
    auto ben = joinRoom(*host, "Ben");
    Inbox annaChat, benChat;
    annaChat.listen(anna->channel("chat"));
    benChat.listen(ben->channel("chat"));
    bool resumed = false;
    bool caughtUp = false;
    QObject::connect(anna.get(), &Room::resumed, anna.get(), [&](bool c) {
        resumed = true;
        caughtUp = c;
    });
    int hostHeardLeaving = 0;
    QObject::connect(host.get(), &Room::peerLeft, host.get(), [&] { ++hostHeardLeaving; });

    chat->send("say", {{"n", 1}});
    CHECK(waitUntil([&] { return annaChat.messages.size() == 1; }), "the first message didn't arrive");
    const PeerId annaId = anna->me().id;

    proxy.cut();
    CHECK(waitUntil([&] { return anna->state() == Room::State::Reconnecting; }), "Anna doesn't know she lost the host");
    for (int n = 2; n <= 4; ++n) {
        chat->send("say", {{"n", n}});
    }
    CHECK(waitUntil([&] { return benChat.messages.size() == 4; }), "Ben didn't get the messages");
    CHECK(host->peer(annaId).isValid() && hostHeardLeaving == 0, "Anna was taken out of the room while away");

    proxy.resume();
    CHECK(waitUntil([&] { return resumed; }, 10000), "Anna didn't come back");
    CHECK(caughtUp, "Anna came back too late to catch up");
    CHECK(waitUntil([&] { return annaChat.messages.size() == 4; }), "Anna has %lld messages", qlonglong(annaChat.messages.size()));
    bool inOrder = true;
    for (qsizetype i = 0; i < annaChat.messages.size(); ++i) {
        inOrder = inOrder && annaChat.messages[i].body.value("n").toInt() == i + 1;
    }
    CHECK(inOrder, "Anna's messages came out of order or twice");
    CHECK(anna->me().id == annaId && anna->state() == Room::State::Open, "Anna came back as someone else");

    // Her side of the new connection works too.
    Inbox hostChat;
    hostChat.listen(chat);
    anna->channel("chat")->send("say", {{"n", 5}});
    CHECK(waitUntil([&] { return hostChat.messages.size() == 1 && benChat.messages.size() == 5; }),
          "Anna's message after coming back didn't arrive");
    CHECK(hostHeardLeaving == 0, "the host heard Anna leave");
}

USDCC_TEST(peers_away_too_long_leaves) {
    HostOptions options;
    options.limits.reconnectGraceMs = 300;
    options.limits.pingIntervalMs = 100;
    auto host = hostRoom(options);
    Proxy proxy(host->port());
    auto anna = joinThrough(proxy.address(), "Anna", host->secret());
    QString left;
    QObject::connect(host.get(), &Room::peerLeft, host.get(), [&](const Peer&, const QString& reason) { left = reason; });
    proxy.cut();
    CHECK(waitUntil([&] { return !left.isEmpty(); }, 3000), "a member away too long stays");
    // Back later, it joins again: afresh.
    bool resumed = false;
    bool caughtUp = true;
    QObject::connect(anna.get(), &Room::resumed, anna.get(), [&](bool c) {
        resumed = true;
        caughtUp = c;
    });
    proxy.resume();
    CHECK(waitUntil([&] { return resumed; }, 10000) && !caughtUp, "Anna didn't join again afresh");
}

USDCC_TEST(peers_shared_state) {
    auto host = hostRoom();
    StateMap* hostMap = host->state("com.example.notes");
    auto a = joinRoom(*host, "A");
    auto b = joinRoom(*host, "B");
    StateMap* aMap = a->state("com.example.notes");
    StateMap* bMap = b->state("com.example.notes");

    // Both set one key at once: they end equal, the host's last wins.
    aMap->set("shot", "from A");
    bMap->set("shot", "from B");
    CHECK(aMap->value("shot") == QJsonValue("from A") && bMap->value("shot") == QJsonValue("from B"),
          "a change doesn't apply here at once");
    CHECK(waitUntil([&] {
              return hostMap->contains("shot") && aMap->value("shot") == hostMap->value("shot") &&
                     bMap->value("shot") == hostMap->value("shot");
          }),
          "the map didn't end equal: host %s, A %s, B %s", qPrintable(hostMap->value("shot").toString()),
          qPrintable(aMap->value("shot").toString()), qPrintable(bMap->value("shot").toString()));

    // Random changes from three sides, some at the same time.
    QRandomGenerator random(12);
    StateMap* maps[] = {hostMap, aMap, bMap};
    for (int i = 0; i < 300; ++i) {
        StateMap* map = maps[random.bounded(3)];
        const QString key = QStringLiteral("k%1").arg(random.bounded(5));
        if (random.bounded(4) == 0) {
            map->remove(key);
        } else {
            map->set(key, QJsonObject{{"i", i}});
        }
        if (random.bounded(10) == 0) {
            QCoreApplication::processEvents();
        }
    }
    QTest::qWait(300);
    CHECK(waitUntil([&] { return aMap->items() == hostMap->items() && bMap->items() == hostMap->items(); }),
          "the maps differ after random changes");

    // A late joiner has the map.
    auto c = joinRoom(*host, "C");
    CHECK(waitUntil([&] { return c->state("com.example.notes")->items() == hostMap->items(); }),
          "the late joiner doesn't have the map");

    // The host may say who writes.
    QStringList refused;
    QObject::connect(aMap, &StateMap::refused, aMap, [&](const QString& key, const QString&) { refused.append(key); });
    hostMap->setSenders(Senders::Host);
    aMap->set("locked", 1);
    CHECK(waitUntil([&] { return !refused.isEmpty(); }), "a change the host doesn't allow went through");
    CHECK(!aMap->contains("locked") && !hostMap->contains("locked"), "the refused change stayed");
    hostMap->setSenders(Senders::Everyone);
    aMap->set("big", QString(300 * 1024, 'x'));
    CHECK(waitUntil([&] { return refused.contains("big"); }), "a value over 256 KB was taken");

    // Who changed what, as the others hear it.
    QString by;
    QObject::connect(bMap, &StateMap::changed, bMap, [&](const QString& key, const QJsonValue&, const Peer& peer) {
        if (key == "who") {
            by = peer.name;
        }
    });
    aMap->set("who", true);
    CHECK(waitUntil([&] { return by == "A"; }), "B heard the change came from '%s'", qPrintable(by));
}

USDCC_TEST(peers_peer_state_and_snapshots) {
    auto host = hostRoom();
    Channel* chat = host->channel("chat");
    QJsonArray history;
    chat->setSnapshotProvider([&history] { return Channel::Snapshot{{{"history", history}}, {}}; });
    QObject::connect(chat, &Channel::received, chat, [&history](const Message& m) { history.append(m.body); });
    auto a = joinRoom(*host, "A");
    auto b = joinRoom(*host, "B");
    PeerState* aPresence = a->peerState("presence");
    PeerState* bPresence = b->peerState("presence");
    aPresence->set(QJsonObject{{"stage", "shot_12.usda"}});
    CHECK(aPresence->value(a->me().id) == QJsonValue(QJsonObject{{"stage", "shot_12.usda"}}), "one's own presence isn't set at once");
    CHECK(waitUntil([&] { return bPresence->value(a->me().id).toObject().value("stage") == "shot_12.usda"; }),
          "B doesn't see A's presence");
    CHECK(waitUntil([&] { return host->peerState("presence")->value(a->me().id).isObject(); }),
          "the host doesn't see A's presence");
    a->channel("chat")->send("say", {{"text", "first"}});
    a->channel("chat")->send("say", {{"text", "second"}});
    CHECK(waitUntil([&] { return history.size() == 2; }), "the host's chat didn't get them");

    // A late joiner gets the presence there is, and the chat's history as its snapshot.
    auto c = joinRoom(*host, "C");
    Inbox cChat;
    cChat.listen(c->channel("chat"));
    PeerState* cPresence = c->peerState("presence");
    CHECK(waitUntil([&] { return cPresence->value(a->me().id).isObject(); }), "the late joiner doesn't see A's presence");
    // The snapshot comes with the welcome: a member that opens the channel before then gets it.
    JoinOptions dOptions;
    dOptions.profile.name = "D";
    dOptions.secret = host->secret();
    std::unique_ptr<Room> d(Room::join(address(*host), dOptions));
    Inbox dChat;
    dChat.listen(d->channel("chat"));
    CHECK(waitUntil([&] { return !dChat.messages.isEmpty(); }), "no snapshot on the chat channel");
    if (!dChat.messages.isEmpty()) {
        const Message& first = dChat.messages.first();
        CHECK(first.type == "snapshot" && first.body.value("history").toArray().size() == 2 && first.seq == 0,
              "the snapshot is a %s with %lld lines", qPrintable(first.type),
              qlonglong(first.body.value("history").toArray().size()));
    }

    // Gone with the peer.
    bool cleared = false;
    QObject::connect(bPresence, &PeerState::changed, bPresence, [&](const Peer& peer, const QJsonValue& value) {
        if (peer.name == "A" && value.isUndefined()) {
            cleared = true;
        }
    });
    a->close();
    CHECK(waitUntil([&] { return cleared && bPresence->value(a->me().id).isUndefined(); }), "A's presence outlived A");
}

USDCC_TEST(peers_admission) {
    // Ask: the host decides.
    {
        HostOptions options;
        options.admission = Admission::Ask;
        auto host = hostRoom(options);
        QList<JoinRequest*> requests;
        QObject::connect(host.get(), &Room::joinRequested, host.get(), [&](JoinRequest* r) { requests.append(r); });
        QString annaReason, benReason;
        auto anna = joinFound(*host, "Anna", &annaReason);
        CHECK(waitUntil([&] { return requests.size() == 1; }), "the host wasn't asked");
        CHECK(anna->state() == Room::State::Connecting && requests.value(0)->peer().name == "Anna",
              "Anna is in before the host answered");
        requests.takeFirst()->allow();
        CHECK(waitUntil([&] { return anna->state() == Room::State::Open; }), "allowed, but Anna isn't in");

        const Identity benKey = Identity::generate();
        auto ben = joinFound(*host, "Ben", &benReason, {}, benKey);
        CHECK(waitUntil([&] { return requests.size() == 1; }), "the host wasn't asked about Ben");
        requests.takeFirst()->deny();
        CHECK(waitUntil([&] { return ben->state() == Room::State::Closed; }) && benReason.contains("said no"),
              "denied, but Ben: %s", qPrintable(benReason));

        // Always allow Ben: not asked again.
        host->trust(benKey.fingerprint());
        auto benAgain = joinFound(*host, "Ben", &benReason, {}, benKey);
        CHECK(waitUntil([&] { return benAgain->state() == Room::State::Open; }) && requests.isEmpty(),
              "a trusted peer was asked about, or kept out");

        // The secret goes in without asking.
        auto carl = joinRoom(*host, "Carl");
        CHECK(carl->state() == Room::State::Open && requests.isEmpty(), "a member with the link was asked about");

        // Gone while asking: the request is cancelled.
        QString danReason;
        auto dan = joinFound(*host, "Dan", &danReason);
        CHECK(waitUntil([&] { return requests.size() == 1; }), "the host wasn't asked about Dan");
        bool cancelled = false;
        QObject::connect(requests.first(), &JoinRequest::cancelled, host.get(), [&] { cancelled = true; });
        dan.reset();
        CHECK(waitUntil([&] { return cancelled; }), "the request outlived Dan");
    }
    // Open: a public room, anyone who finds it.
    {
        HostOptions options;
        options.admission = Admission::Open;
        auto host = hostRoom(options);
        int asked = 0;
        QObject::connect(host.get(), &Room::joinRequested, host.get(), [&] { ++asked; });
        QString reason;
        auto anna = joinFound(*host, "Anna", &reason);
        CHECK(waitUntil([&] { return anna->state() == Room::State::Open; }) && asked == 0,
              "a public room kept Anna out or asked: %s", qPrintable(reason));
    }
    // Invited: only with the link.
    {
        auto host = hostRoom();
        QString reason;
        auto anna = joinFound(*host, "Anna", &reason);
        CHECK(waitUntil([&] { return anna->state() == Room::State::Closed; }) && reason.contains("invited"),
              "an invited room let in someone without the link: %s", qPrintable(reason));
    }
    // A password, for those without the link.
    {
        HostOptions options;
        options.admission = Admission::Open;
        options.password = "swordfish";
        auto host = hostRoom(options);
        QString wrong, right;
        auto anna = joinFound(*host, "Anna", &wrong, "tuna");
        CHECK(waitUntil([&] { return anna->state() == Room::State::Closed; }) && wrong.contains("password"),
              "a wrong password went in: %s", qPrintable(wrong));
        auto ben = joinFound(*host, "Ben", &right, "swordfish");
        CHECK(waitUntil([&] { return ben->state() == Room::State::Open; }), "the right password was refused: %s",
              qPrintable(right));
    }
}

USDCC_TEST(peers_room_key_changes_when_someone_leaves) {
    auto host = hostRoom();
    Channel* chat = host->channel("chat");
    auto a = joinRoom(*host, "A");
    auto b = joinRoom(*host, "B");
    Inbox aChat;
    aChat.listen(a->channel("chat"));
    chat->send("say", {{"n", 1}});
    CHECK(waitUntil([&] { return aChat.messages.size() == 1; }), "the first message didn't arrive");
    host->remove(b->me().id);
    CHECK(waitUntil([&] { return b->state() == Room::State::Closed; }), "B is still in");
    // A can still read what comes under the new key.
    chat->send("say", {{"n", 2}});
    chat->send("say", {{"n", 3}});
    CHECK(waitUntil([&] { return aChat.messages.size() == 3; }), "A can't read the room after the key changed");
}

// Sealed messages between two people (docs/done/PEERS.md §6.2): only the one it is for opens it;
// the host passes it on, and no one else in the room gets it.
USDCC_TEST(peers_private_messages) {
    auto host = hostRoom();
    auto ben = joinRoom(*host, "Ben");
    auto carl = joinRoom(*host, "Carl");
    auto dan = joinRoom(*host, "Dan");
    CHECK(waitUntil([&] { return ben->peers().size() == 4 && carl->peers().size() == 4; }), "not everyone is in");

    // Everyone has the others' keys, each the one its fingerprint is of.
    const Peer carlAtBen = ben->peer(carl->me().id);
    CHECK(!carlAtBen.publicKey.isEmpty() && fingerprintOf(carlAtBen.publicKey) == carlAtBen.fingerprint,
          "Ben doesn't have Carl's key");
    CHECK(!ben->peer(host->me().id).publicKey.isEmpty(), "Ben doesn't have the host's key");

    Inbox atHost, atCarl, atDan, atBen;
    atHost.listen(host->channel("chat"));
    atCarl.listen(carl->channel("chat"));
    atDan.listen(dan->channel("chat"));
    atBen.listen(ben->channel("chat"));
    Channel* benChat = ben->channel("chat");

    CHECK(benChat->sendPrivate("say", {{"text", "just us"}}, carl->me().id), "Ben couldn't send privately");
    CHECK(waitUntil([&] { return !atCarl.messages.isEmpty(); }), "Carl didn't get it");
    const Message got = atCarl.messages.value(0);
    CHECK(got.sealed && got.type == "say" && got.body.value("text").toString() == "just us" &&
              got.from == ben->me().id && got.seq == 0,
          "Carl got type '%s', sealed %d, from %s", qPrintable(got.type), int(got.sealed), qPrintable(got.from));
    QTest::qWait(200);
    CHECK(atHost.messages.isEmpty() && atDan.messages.isEmpty() && atBen.messages.isEmpty(),
          "someone besides Carl got it: host %lld, Dan %lld, Ben %lld", qlonglong(atHost.messages.size()),
          qlonglong(atDan.messages.size()), qlonglong(atBen.messages.size()));

    // The host sends and gets them too.
    CHECK(host->channel("chat")->sendPrivate("say", {{"text", "from the host"}}, ben->me().id), "the host couldn't");
    CHECK(waitUntil([&] { return !atBen.messages.isEmpty() && atBen.messages.last().sealed; }), "Ben didn't get the host's");
    CHECK(benChat->sendPrivate("say", {{"text", "to the host"}}, host->me().id), "Ben couldn't send to the host");
    CHECK(waitUntil([&] { return !atHost.messages.isEmpty(); }) && atHost.messages.last().sealed &&
              atHost.messages.last().body.value("text").toString() == "to the host",
          "the host didn't get Ben's");

    // A box that wasn't sealed for Carl by Ben's key is dropped; a plain direct message
    // still arrives, but not as sealed.
    const qsizetype before = atCarl.messages.size();
    benChat->send("sealed", {{"box", QString::fromLatin1(QByteArray(80, 'x').toBase64())}}, {}, carl->me().id);
    benChat->send("say", {{"text", "plain"}}, {}, carl->me().id);
    CHECK(waitUntil([&] { return atCarl.messages.size() > before; }), "the plain direct message didn't arrive");
    QTest::qWait(200);
    CHECK(atCarl.messages.size() == before + 1 && !atCarl.messages.last().sealed &&
              atCarl.messages.last().body.value("text").toString() == "plain",
          "a forged box was taken, or the plain one came as sealed");

    // No one to seal it for.
    CHECK(!benChat->sendPrivate("say", {{"text", "?"}}, "nobody"), "sent privately to nobody");
    CHECK(!benChat->sendPrivate("say", {{"text", "?"}}, ben->me().id), "sent privately to itself");
}

// Channel::sendToMany(): the host's message to some members only, as one to everyone goes
// (sealed once for the room), and not to the others; guests only on a channel open to them.
USDCC_TEST(peers_send_to_many) {
    HostOptions options;
    options.guests = true;
    auto host = hostRoom(options);
    if (!host) return;
    Channel* stream = host->channel("stream", Delivery::Direct);
    stream->setOpenToGuests(true);
    auto anna = joinRoom(*host, "Anna");
    auto ben = joinRoom(*host, "Ben");
    auto cara = joinRoom(*host, "Cara");
    CHECK(anna && ben && cara && anna->state() == Room::State::Open && ben->state() == Room::State::Open &&
              cara->state() == Room::State::Open,
          "the members didn't join");
    if (!anna || !ben || !cara) return;
    RawMember guest;
    CHECK(guest.hello(*host, host->guestSecret(), "Gus") && guest.find("room", "welcome"), "the guest isn't let in");
    Inbox annaIn, benIn, caraIn;
    annaIn.listen(anna->channel("stream", Delivery::Direct));
    benIn.listen(ben->channel("stream", Delivery::Direct));
    caraIn.listen(cara->channel("stream", Delivery::Direct));
    const QString guestId = guest.find("room", "welcome")->body.value("id").toString();
    stream->sendToMany("frame", {{"n", 1}}, QByteArray("bytes"), {anna->me().id, cara->me().id, guestId, "nobody-here"});
    CHECK(waitUntil([&] {
              return annaIn.messages.size() == 1 && caraIn.messages.size() == 1 &&
                     std::any_of(guest.frames.begin(), guest.frames.end(), [](const Message& m) { return m.channel == u"stream"; });
          }),
          "the chosen didn't get it");
    QTest::qWait(200);
    CHECK(benIn.messages.isEmpty(), "Ben got what wasn't for him");
    CHECK(annaIn.messages.value(0).bytes == "bytes" && annaIn.messages.value(0).from == host->me().id,
          "it changed on the way");
}

// What connections not yet in the room may make the host hold (docs/done/PEERS.md §7.4): how many
// (Limits::maxPendingMembers, maxPendingRequests), and how large a message Qt buffers
// before the handshake. Each one over its limit goes; the room still takes members.
USDCC_TEST(peers_pending_connections_limited) {
    // Connections that never say hello: the oldest goes for a newer one.
    {
        HostOptions options;
        options.limits.maxPendingMembers = 3;
        auto host = hostRoom(options);
        std::vector<std::unique_ptr<RawMember>> quiet;
        for (int i = 0; i < 4; ++i) {
            quiet.push_back(std::make_unique<RawMember>());
            quiet.back()->open(*host);
            CHECK(waitUntil([&] { return quiet.back()->connected; }), "quiet connection %d wasn't taken", i);
        }
        CHECK(waitUntil([&] { return quiet[0]->disconnected; }), "a fourth connection still joining didn't drop the oldest");
        QTest::qWait(100);
        CHECK(!quiet[1]->disconnected && !quiet[2]->disconnected && !quiet[3]->disconnected,
              "more than the oldest was dropped");
        auto a = joinRoom(*host, "A");
        CHECK(a->state() == Room::State::Open, "a member couldn't join past the quiet connections");
        CHECK(waitUntil([&] { return quiet[1]->disconnected; }), "the member didn't take the oldest one's place");
    }
    // All waiting for the host's answer: a new connection is turned away, not one being asked about.
    {
        HostOptions options;
        options.admission = Admission::Ask;
        options.limits.maxPendingMembers = 2;
        auto host = hostRoom(options);
        QList<QPointer<JoinRequest>> requests;
        QObject::connect(host.get(), &Room::joinRequested, host.get(), [&](JoinRequest* r) { requests.append(r); });
        QString annaReason, benReason;
        auto anna = joinFound(*host, "Anna", &annaReason);
        auto ben = joinFound(*host, "Ben", &benReason);
        CHECK(waitUntil([&] { return requests.size() == 2; }), "the host wasn't asked about both");
        RawMember late;
        late.open(*host);
        CHECK(waitUntil([&] { return late.disconnected; }), "a third connection was taken while two wait to be let in");
        CHECK(requests[0] && requests[1] && anna->state() == Room::State::Connecting &&
                  ben->state() == Room::State::Connecting,
              "someone being asked about was dropped");
        for (const QPointer<JoinRequest>& request : std::as_const(requests)) {
            request->allow();
        }
        CHECK(waitUntil([&] { return anna->state() == Room::State::Open && ben->state() == Room::State::Open; }),
              "allowed, but not in: %s / %s", qPrintable(annaReason), qPrintable(benReason));
    }
    // One question at a time from one key: asking again replaces the older question.
    {
        HostOptions options;
        options.admission = Admission::Ask;
        auto host = hostRoom(options);
        QList<QPointer<JoinRequest>> requests;
        QObject::connect(host.get(), &Room::joinRequested, host.get(), [&](JoinRequest* r) { requests.append(r); });
        const Identity key = Identity::generate();
        QString firstReason, secondReason;
        auto first = joinFound(*host, "Dora", &firstReason, {}, key);
        CHECK(waitUntil([&] { return requests.size() == 1; }), "the host wasn't asked about Dora");
        bool cancelled = false;
        QObject::connect(requests[0], &JoinRequest::cancelled, host.get(), [&] { cancelled = true; });
        auto second = joinFound(*host, "Dora", &secondReason, {}, key);
        CHECK(waitUntil([&] { return requests.size() == 2 && cancelled; }), "the older question stayed open");
        CHECK(waitUntil([&] { return first->state() == Room::State::Closed; }), "the older connection stayed");
        requests[1]->allow();
        CHECK(waitUntil([&] { return second->state() == Room::State::Open; }), "Dora's new question didn't let her in: %s",
              qPrintable(secondReason));
    }
    // HTTP connections whose request never comes: the oldest goes for a newer one.
    {
        HostOptions options;
        options.limits.maxPendingRequests = 3;
        auto host = hostRoom(options);
        std::vector<std::unique_ptr<QTcpSocket>> silent;
        for (int i = 0; i < 4; ++i) {
            silent.push_back(std::make_unique<QTcpSocket>());
            silent.back()->connectToHost(QHostAddress::LocalHost, host->port());
            CHECK(waitUntil([&] { return silent.back()->state() == QAbstractSocket::ConnectedState; }),
                  "silent connection %d wasn't taken", i);
            QTest::qWait(20);
        }
        CHECK(waitUntil([&] { return silent[0]->state() == QAbstractSocket::UnconnectedState; }),
              "a fourth connection without a request didn't drop the oldest");
        CHECK(silent[1]->state() == QAbstractSocket::ConnectedState && silent[3]->state() == QAbstractSocket::ConnectedState,
              "more than the oldest was dropped");
        auto a = joinRoom(*host, "A");
        CHECK(a->state() == Room::State::Open, "a member couldn't join past the silent connections");
    }
    // Before the welcome, Qt takes no message larger than a handshake's (64 KB); after it,
    // up to maxFrameBytes.
    {
        auto host = hostRoom();
        RawMember big;
        big.open(*host);
        CHECK(waitUntil([&] { return big.connected; }), "the connection wasn't taken");
        big.socket.sendBinaryMessage(QByteArray(1024 * 1024, 'x'));
        CHECK(waitUntil([&] { return big.disconnected; }), "a 1 MB message before hello was taken");
        // Cut by Qt's limit (1009, or a reset that overtook it), not taken whole and then
        // refused by the room (`removed`, 1008), as before.
        CHECK(!big.find("room", "removed") && big.socket.closeCode() != QWebSocketProtocol::CloseCodePolicyViolated,
              "the whole message was read before it was refused (closed with %d)", int(big.socket.closeCode()));
        auto a = joinRoom(*host, "A");
        auto b = joinRoom(*host, "B");
        Inbox files;
        files.listen(b->channel("files"));
        a->channel("files")->send("big", {}, QByteArray(1024 * 1024, 'z'));
        CHECK(waitUntil([&] { return !files.messages.isEmpty(); }), "a 1 MB message after the welcome didn't arrive");
        CHECK(files.messages.value(0).bytes.size() == 1024 * 1024, "it arrived as %lld bytes",
              qlonglong(files.messages.value(0).bytes.size()));
    }
}

// What members may make the host hold in shared state (docs/done/PEERS.md §7.2): maps they open,
// the bytes of all maps, and per-peer values. Over a limit, the change is refused and the
// rest of the room goes on.
USDCC_TEST(peers_state_limits) {
    {
        HostOptions options;
        options.limits.maxStateMaps = 5;
        options.limits.maxStateMapsPerMember = 3;
        options.limits.maxStateBytes = 100 * 1024;
        auto host = hostRoom(options);
        host->state("own");  // The host's own: counts toward the room's maps, never refused
        auto a = joinRoom(*host, "A");
        auto b = joinRoom(*host, "B");
        QStringList refused;
        const auto watch = [&refused](StateMap* map) {
            QObject::connect(map, &StateMap::refused, map, [&refused, map](const QString& key, const QString& reason) {
                refused.append(map->name() + "/" + key + ": " + reason);
            });
            return map;
        };

        // A opens maps by writing to them: the fourth is one too many for one member.
        for (int i = 1; i <= 4; ++i) {
            watch(a->state(QStringLiteral("a%1").arg(i)))->set("k", i);
        }
        CHECK(waitUntil([&] { return refused.size() == 1; }), "%lld refusals for A's four maps", qlonglong(refused.size()));
        CHECK(refused.value(0).startsWith("a4/k") && refused.value(0).contains("opened 3 maps"), "refused: %s",
              qPrintable(refused.join("; ")));
        CHECK(host->stateNames().contains("a3") && !host->stateNames().contains("a4"), "the host has %s",
              qPrintable(host->stateNames().join(", ")));

        // The room's limit, five with the host's own: B's second map is refused.
        refused.clear();
        watch(b->state("b1"))->set("k", 1);
        watch(b->state("b2"))->set("k", 2);
        CHECK(waitUntil([&] { return refused.size() == 1; }), "%lld refusals for B's maps", qlonglong(refused.size()));
        CHECK(refused.value(0).startsWith("b2/k") && refused.value(0).contains("has 5 maps"), "refused: %s",
              qPrintable(refused.join("; ")));
        CHECK(!host->stateNames().contains("b2"), "the room has more maps than its limit");

        // The maps there are still work for everyone.
        b->state("a1")->set("from", "B");
        CHECK(waitUntil([&] { return a->state("a1")->value("from") == QJsonValue("B"); }), "A doesn't see B's change");

        // Every map's values together: at most 100 KB.
        refused.clear();
        a->state("a1")->set("big", QString(60 * 1024, 'x'));
        CHECK(waitUntil([&] { return host->state("a1")->contains("big"); }), "60 KB under the room's 100 KB was refused");
        b->state("b1")->set("big", QString(60 * 1024, 'y'));
        CHECK(waitUntil([&] { return refused.size() == 1; }) && refused.value(0).contains("100 KB"),
              "the room's maps went over 100 KB: %s", qPrintable(refused.join("; ")));
        CHECK(!host->state("b1")->contains("big"), "the refused value is on the host");
        b->state("b1")->set("small", 1);
        CHECK(waitUntil([&] { return a->state("b1")->value("small") == QJsonValue(1); }), "a small value after it was lost");
    }
    // Per-peer values: one of at most 1 KB, and 2,500 bytes of one member's in all maps.
    {
        HostOptions options;
        options.limits.maxPeerStateValueBytes = 1024;
        options.limits.maxPeerStateBytes = 2500;
        auto host = hostRoom(options);
        auto a = joinRoom(*host, "A");
        auto b = joinRoom(*host, "B");
        const PeerId aId = a->me().id;
        a->peerState("big")->set(QString(2000, 'x'));
        a->peerState("p1")->set(QString(900, 'a'));
        a->peerState("p2")->set(QString(900, 'b'));
        a->peerState("p3")->set(QString(900, 'c'));
        CHECK(waitUntil([&] { return b->peerState("p2")->value(aId).isString(); }), "B doesn't see A's values");
        QTest::qWait(200);
        CHECK(host->peerState("big")->value(aId).isUndefined() && b->peerState("big")->value(aId).isUndefined(),
              "a per-peer value over 1 KB was taken");
        CHECK(host->peerState("p1")->value(aId).isString() && host->peerState("p3")->value(aId).isUndefined(),
              "the member's values went over 2,500 bytes");
        // A smaller value makes room.
        a->peerState("p1")->set(QString(100, 'a'));
        a->peerState("p3")->set(QString(900, 'c'));
        CHECK(waitUntil([&] { return b->peerState("p3")->value(aId).isString(); }), "room made, but p3 wasn't taken");
        // Another member's are its own.
        b->peerState("p1")->set(QString(900, 'z'));
        CHECK(waitUntil([&] { return a->peerState("p1")->value(b->me().id).isString(); }), "A doesn't see B's value");
    }
    // A joiner keeps no more than the default number of maps its host names.
    {
        auto host = hostRoom();
        const int count = Limits().maxStateMaps + 20;
        for (int i = 0; i < count; ++i) {
            host->state(QStringLiteral("m%1").arg(i, 3, 10, QLatin1Char('0')))->set("k", i);
        }
        auto a = joinRoom(*host, "A");
        Inbox chat;
        chat.listen(a->channel("chat"));
        host->channel("chat")->send("say", {{"text", "still here"}});
        CHECK(waitUntil([&] { return !chat.messages.isEmpty(); }), "the room stopped after its maps");
        CHECK(a->stateNames().size() == Limits().maxStateMaps, "A keeps %lld of the host's %d maps",
              qlonglong(a->stateNames().size()), count);
        CHECK(a->state("m000")->value("k") == QJsonValue(0), "a kept map has lost its values");
    }
}
