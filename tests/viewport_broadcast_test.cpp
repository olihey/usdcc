// Viewport broadcast (docs/done/VIEWPORT_BROADCAST.md §10): the broadcast's room on 127.0.0.1
// with a fake picture, a raw WebSocket as the watcher's page, and the viewport menu entry
// a plugin adds. Runs in usdcc_ui_tests.
#include "test_harness.h"

#include "broadcast.h"
#include "broadcast_panel.h"
#include "video_encoder.h"
#include "test_settings.h"
#include "peers_test_support.h"

#include "usdcc/core/log.h"
#include "usdcc/peers/peers.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QAction>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QImageWriter>
#include <QComboBox>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QLayout>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QLinearGradient>
#include <QPainter>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtEndian>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

using usdcc::broadcast::Broadcast;
using usdcc::broadcast::BroadcastPanel;
using usdcc::peers::Message;
using usdcc::peers::Peers;
using usdcc::peers::test::RawMember;
using usdcc::peers::test::waitUntil;
using usdcc::ui::PeersController;

namespace {

// A picture with detail in it, so that JPEG's quality shows in its size; changed by the test.
class FakeSource : public usdcc::broadcast::FrameSource {
public:
    QImage grab() override {
        ++grabs;
        return image;
    }
    QString title() const override { return QStringLiteral("Viewport 1 · fake.usda"); }
    void draw(const QColor& color) {
        QPainter painter(&image);
        QLinearGradient gradient(0, 0, image.width(), image.height());
        gradient.setColorAt(0, color.darker(160));
        gradient.setColorAt(1, color.lighter(140));
        painter.fillRect(image.rect(), gradient);
        painter.setPen(Qt::white);
        for (int y = 0; y < image.height(); y += 24) {
            for (int x = 0; x < image.width(); x += 24) painter.drawLine(x, y, x + 12, y + 7);
        }
    }
    void paint(const QColor& color) {
        draw(color);
        Q_EMIT frameChanged();
    }

    QImage image{QSize(640, 360), QImage::Format_RGB32};
    int grabs = 0;
};

struct Fixture {
    QTemporaryDir page;
    Peers peers{Peers::Options{}};
    FakeSource source;
    Broadcast* broadcast = nullptr;
    QString error;
    bool stopped = false;
    QString stoppedReason;

    explicit Fixture(int stillAfterMs = 100, const std::function<void(Broadcast::Options&)>& adjust = {}) {
        QFile index(page.filePath(QStringLiteral("index.html")));
        CHECK(index.open(QIODevice::WriteOnly), "can't write the test page");
        index.write("<!doctype html><title>broadcast test page</title>");
        index.close();
        source.draw(Qt::darkCyan);

        Broadcast::Options options;
        options.name = QStringLiteral("Broadcast: test");
        options.address = QHostAddress(QHostAddress::LocalHost);
        options.port = 0;
        options.pageDirectory = page.path();
        options.stillAfterMs = stillAfterMs;
        if (adjust) adjust(options);
        broadcast = Broadcast::start(&peers, &source, options, &error);
        CHECK(broadcast, "the broadcast didn't start: %s", qPrintable(error));
        if (broadcast) {
            QObject::connect(broadcast, &Broadcast::stopped, broadcast, [this](const QString& reason) {
                stopped = true;
                stoppedReason = reason;
            });
        }
    }
    ~Fixture() { delete broadcast; }

    QString secret() const { return broadcast->room()->guestSecret(); }
};

QList<Message> pictures(const RawMember& watcher) {
    QList<Message> result;
    for (const Message& message : watcher.frames) {
        if (message.channel == QLatin1String(Broadcast::kViewChannel) && !message.bytes.isEmpty()) result.append(message);
    }
    return result;
}

}  // namespace

USDCC_TEST(broadcast_watcher_gets_the_picture) {
    CHECK(QImageWriter::supportedImageFormats().contains("jpeg"),
          "Qt has no JPEG writer here: imageformats/qjpeg.dll isn't found (QT_PLUGIN_PATH)");
    Fixture fixture;
    if (!fixture.broadcast) return;
    CHECK(fixture.source.grabs == 0, "the picture is grabbed with nobody watching (%d)", fixture.source.grabs);
    CHECK(fixture.broadcast->link().scheme() == QLatin1String("http") &&
              fixture.broadcast->link().fragment().contains(fixture.secret()),
          "the link isn't the guests' web link: %s", qPrintable(fixture.broadcast->link().toString()));

    RawMember watcher;
    CHECK(watcher.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna")) &&
              watcher.find("room", "welcome"),
          "a watcher with the link isn't let in");
    const Message* welcome = watcher.find("room", "welcome");
    QStringList channels;
    for (const QJsonValue& value : welcome ? welcome->body.value("channels").toArray() : QJsonArray()) {
        channels.append(value.toObject().value("name").toString());
    }
    CHECK(channels.contains(QLatin1String(Broadcast::kViewChannel)) && channels.contains(QStringLiteral("chat")),
          "the watcher doesn't reach the picture and the chat: %s", qPrintable(channels.join(", ")));
    CHECK(waitUntil([&] { return !pictures(watcher).isEmpty(); }), "no picture arrives");
    CHECK(fixture.broadcast->watchers().size() == 1 && fixture.broadcast->watchers().front().name == "Anna",
          "the broadcast doesn't list its watcher");

    const QList<Message> got = pictures(watcher);
    if (got.isEmpty()) return;
    const QImage decoded = QImage::fromData(got.front().bytes, "JPEG");
    CHECK(decoded.size() == QSize(640, 360), "the picture isn't a 640x360 JPEG (%dx%d)", decoded.width(), decoded.height());
    CHECK(got.front().body.value("w").toInt() == 640 && got.front().body.value("title").toString() == "Viewport 1 · fake.usda",
          "the picture's body doesn't give its size and title");
    // A point between the lines, in the gradient.
    const QColor got_ = decoded.pixelColor(318, 190), want = fixture.source.image.pixelColor(318, 190);
    CHECK(std::abs(got_.red() - want.red()) < 20 && std::abs(got_.green() - want.green()) < 20 &&
              std::abs(got_.blue() - want.blue()) < 20,
          "the picture isn't the source's (%s, not %s)", qPrintable(got_.name()), qPrintable(want.name()));
}

USDCC_TEST(broadcast_still_picture_sends_nothing) {
    Fixture fixture(/*stillAfterMs=*/80);
    if (!fixture.broadcast) return;
    RawMember watcher;
    watcher.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna"));
    // A quick picture, then the same one sharper once it stopped changing.
    CHECK(waitUntil([&] { return pictures(watcher).size() >= 2; }), "no sharp picture follows a still one (%d)",
          int(pictures(watcher).size()));
    const QList<Message> first = pictures(watcher);
    if (first.size() >= 2) {
        CHECK(first[1].bytes.size() > first[0].bytes.size(), "the still picture isn't the sharper one (%d, %d bytes)",
              int(first[0].bytes.size()), int(first[1].bytes.size()));
    }

    // Told of a new frame that looks the same: nothing goes out.
    const int before = int(pictures(watcher).size());
    Q_EMIT fixture.source.frameChanged();
    QTest::qWait(400);
    CHECK(int(pictures(watcher).size()) == before, "an unchanged picture was sent again (%d, then %d)", before,
          int(pictures(watcher).size()));
    CHECK(fixture.broadcast->stats().unchanged >= 1, "the unchanged picture wasn't noticed");

    // A real change goes out.
    fixture.source.paint(Qt::darkRed);
    CHECK(waitUntil([&] { return int(pictures(watcher).size()) > before; }), "a changed picture isn't sent");
}

USDCC_TEST(broadcast_first_watcher_of_a_still_picture_gets_it_sharp) {
    Fixture fixture(/*stillAfterMs=*/80);
    if (!fixture.broadcast) return;
    // The picture has been still for a while when the first watcher comes.
    QTest::qWait(300);
    RawMember watcher;
    watcher.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna"));
    CHECK(waitUntil([&] { return pictures(watcher).size() >= 2; }), "no sharp picture follows the first one (%d)",
          int(pictures(watcher).size()));
    const QList<Message> got = pictures(watcher);
    if (got.size() >= 2) {
        CHECK(got[1].bytes.size() > got[0].bytes.size(), "the second picture isn't the sharper one (%d, %d bytes)",
              int(got[0].bytes.size()), int(got[1].bytes.size()));
    }
}

USDCC_TEST(broadcast_newcomer_sees_the_picture_at_once) {
    Fixture fixture;
    if (!fixture.broadcast) return;
    RawMember anna;
    anna.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna"));
    waitUntil([&] { return pictures(anna).size() >= 2; });  // The quick one and the sharp one
    const int grabs = fixture.source.grabs;

    RawMember ben;
    ben.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Ben"));
    CHECK(waitUntil([&] { return !pictures(ben).isEmpty(); }, 1000), "a newcomer waits for the next change");
    CHECK(!pictures(ben).isEmpty() && pictures(ben).front().type == QLatin1String("snapshot"),
          "the newcomer's first picture isn't the snapshot");
    CHECK(fixture.source.grabs == grabs, "a newcomer made it grab again (%d, then %d)", grabs, fixture.source.grabs);
    CHECK(fixture.broadcast->watchers().size() == 2, "two watchers aren't listed");
}

USDCC_TEST(broadcast_serves_the_page_and_refuses_a_wrong_link) {
    Fixture fixture;
    if (!fixture.broadcast) return;
    QNetworkAccessManager network;
    std::unique_ptr<QNetworkReply> reply(
        network.get(QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(fixture.broadcast->room()->port())))));
    waitUntil([&] { return reply->isFinished(); });
    CHECK(reply->readAll().contains("broadcast test page"), "the room doesn't serve the plugin's page");

    RawMember stranger;
    stranger.hello(*fixture.broadcast->room(), QStringLiteral("not-the-secret"), QStringLiteral("Stranger"));
    CHECK(stranger.find("room", "denied") && !stranger.find("room", "welcome"), "a wrong secret is let in");
    CHECK(fixture.broadcast->watchers().isEmpty(), "the stranger is listed");

    // The peers' secret doesn't make a page more than a watcher, and the host's channels rule.
    RawMember page(QStringLiteral("http://127.0.0.1:%1").arg(fixture.broadcast->room()->port()));
    page.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Page"));
    page.sendText(QLatin1String(Broadcast::kViewChannel), QStringLiteral("frame"), {{"w", 1}});
    CHECK(waitUntil([&] { return page.find("room", "refused") != nullptr; }), "a watcher may send pictures");
}

USDCC_TEST(broadcast_stop_closes_the_port) {
    Fixture fixture;
    if (!fixture.broadcast) return;
    const quint16 port = fixture.broadcast->room()->port();
    RawMember watcher;
    watcher.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna"));

    fixture.broadcast->stop(QStringLiteral("Back in five"));
    CHECK(waitUntil([&] { return fixture.stopped; }), "stopped() isn't told");
    CHECK(waitUntil([&] { return watcher.find("room", "closed") != nullptr || watcher.disconnected; }),
          "the watcher isn't told");
    const Message* closed = watcher.find("room", "closed");
    CHECK(closed && closed->body.value("reason").toString() == "Back in five", "the watcher isn't told why");
    CHECK(!fixture.broadcast->isLive(), "it still says it's live");

    QTcpSocket probe;
    probe.connectToHost(QHostAddress::LocalHost, port);
    CHECK(!probe.waitForConnected(1000), "the port is still open after Stop");
}

USDCC_TEST(broadcast_ends_with_its_source) {
    Fixture fixture;
    if (!fixture.broadcast) return;
    Q_EMIT fixture.source.gone(QStringLiteral("The viewport closed"));
    CHECK(waitUntil([&] { return fixture.stopped; }) && fixture.stoppedReason == "The viewport closed",
          "the broadcast doesn't end with its viewport (%s)", qPrintable(fixture.stoppedReason));
}

namespace {
// populateOptionsMenu() is protected: reached through a subclass.
class MenuViewport : public usdcc::usd::ViewportViewPanel {
public:
    using ViewportViewPanel::ViewportViewPanel;
    void fillOptions(QMenu* menu) { populateOptionsMenu(menu); }
    void fillTab(QMenu* menu) { populateContextMenu(menu); }
};

QAction* findAction(QMenu* menu, const QString& objectName) {
    for (QAction* action : menu->actions()) {
        if (action->objectName() == objectName) return action;
        if (action->menu()) {
            if (QAction* found = findAction(action->menu(), objectName)) return found;
        }
    }
    return nullptr;
}
}  // namespace

USDCC_TEST(viewport_menu_entries_from_a_plugin) {
    using usdcc::usd::ViewportMenuEntries;
    using usdcc::usd::ViewportMenuEntry;
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto undo = std::make_shared<usdcc::usd::UndoManager>();
    MenuViewport viewport(&stages, stages.createStage(), toolSet, undo);

    usdcc::usd::ViewportViewPanel* ran = nullptr;
    bool live = false;
    ViewportMenuEntry entry;
    entry.id = "test.broadcast";
    entry.label = "Broadcast";
    entry.run = [&](usdcc::usd::ViewportViewPanel* panel) {
        ran = panel;
        live = !live;
    };
    entry.checked = [&](usdcc::usd::ViewportViewPanel*) { return live; };
    ViewportMenuEntries::instance().add(entry);
    ViewportMenuEntry hidden;
    hidden.id = "test.hidden";
    hidden.label = "Tools/Hidden";
    hidden.run = [](usdcc::usd::ViewportViewPanel*) {};
    hidden.applies = [](usdcc::usd::ViewportViewPanel*) { return false; };
    ViewportMenuEntries::instance().add(hidden);
    ViewportMenuEntry greyed;
    greyed.id = "test.stop";
    greyed.label = "Broadcast/Stop Broadcast";
    greyed.run = [](usdcc::usd::ViewportViewPanel*) {};
    greyed.enabled = [&](usdcc::usd::ViewportViewPanel*) { return live; };
    ViewportMenuEntries::instance().add(greyed);

    QMenu options;
    viewport.fillOptions(&options);
    QAction* action = findAction(&options, "viewportMenuEntry_test.broadcast");
    CHECK(action && action->isCheckable() && !action->isChecked(), "the entry isn't in the options menu, unchecked");
    CHECK(!findAction(&options, "viewportMenuEntry_test.hidden"), "an entry that doesn't apply is shown");
    QAction* stop = findAction(&options, "viewportMenuEntry_test.stop");
    CHECK(stop && !stop->isEnabled(), "an entry that isn't enabled isn't shown greyed out");
    CHECK(stop && stop->parent() != &options, "\"Broadcast/Stop Broadcast\" isn't in a submenu");
    if (action) action->trigger();
    CHECK(ran == &viewport && live, "triggering it doesn't run it for this viewport");

    QMenu tab;
    viewport.fillTab(&tab);
    QAction* again = findAction(&tab, "viewportMenuEntry_test.broadcast");
    CHECK(again && again->isChecked(), "the tab menu doesn't have it, checked now");
    QAction* stopNow = findAction(&tab, "viewportMenuEntry_test.stop");
    CHECK(stopNow && stopNow->isEnabled(), "enabled() true doesn't enable it");

    ViewportMenuEntries::instance().remove("test.broadcast");
    ViewportMenuEntries::instance().remove("test.hidden");
    ViewportMenuEntries::instance().remove("test.stop");
    QMenu after;
    viewport.fillOptions(&after);
    CHECK(!findAction(&after, "viewportMenuEntry_test.broadcast"), "a removed entry stays");
}

USDCC_TEST(viewport_border) {
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto undo = std::make_shared<usdcc::usd::UndoManager>();
    usdcc::usd::ViewportViewPanel viewport(&stages, stages.createStage(), toolSet, undo);
    // The 3D view's container, and the frame around it whose margin is the border.
    QWidget* container = nullptr;
    for (QWidget* child : viewport.findChildren<QWidget*>()) {
        if (qstrcmp(child->metaObject()->className(), "QWindowContainer") == 0) container = child;
    }
    QWidget* frame = container ? container->parentWidget() : nullptr;
    CHECK(frame && frame->layout(), "no frame around the 3D view");
    if (!frame || !frame->layout()) return;
    CHECK(!viewport.borderColor().isValid() && frame->layout()->contentsMargins() == QMargins(),
          "a viewport starts with a border");

    viewport.setBorderColor(QColor(229, 83, 75));
    CHECK(viewport.borderColor() == QColor(229, 83, 75), "the border colour isn't kept");
    CHECK(frame->layout()->contentsMargins() == QMargins(3, 3, 3, 3), "the view doesn't make room for a 3-pixel border");

    viewport.setBorderColor({});
    CHECK(!viewport.borderColor().isValid() && frame->layout()->contentsMargins() == QMargins(),
          "the view doesn't get its room back without the border");
}

USDCC_TEST(viewport_close_guards) {
    using usdcc::usd::ViewportViewPanel;
    usdcc::usd::StageManager stages;
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    auto undo = std::make_shared<usdcc::usd::UndoManager>();
    ViewportViewPanel viewport(&stages, stages.createStage(), toolSet, undo);
    CHECK(viewport.features().testFlag(ads::CDockWidget::CustomCloseHandling),
          "closing a viewport doesn't come to it first (CustomCloseHandling)");
    CHECK(viewport.canClose(), "a viewport with no guards can't close");

    ViewportViewPanel* asked = nullptr;
    bool allow = false;
    const int guard = ViewportViewPanel::addCloseGuard([&](ViewportViewPanel* panel) {
        asked = panel;
        return allow;
    });
    CHECK(!viewport.canClose() && asked == &viewport, "a guard saying no doesn't keep it open, or isn't asked about it");
    asked = nullptr;
    viewport.requestCloseDockWidget();  // The tab's close button
    CHECK(asked == &viewport && !viewport.isClosed(), "the close button doesn't ask, or closes anyway");
    allow = true;
    CHECK(viewport.canClose(), "a guard saying yes keeps it open");

    ViewportViewPanel::removeCloseGuard(guard);
    allow = false;
    asked = nullptr;
    CHECK(viewport.canClose() && !asked, "a removed guard is still asked");
}

// Phase 2 (docs/done/VIEWPORT_BROADCAST.md §2.1): the Broadcast panel lists the watchers, has the
// broadcast's chat both ways, removes a watcher, and says when the broadcast ended.
USDCC_TEST(broadcast_panel_watchers_and_chat) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir rooms, page;
    QFile index(page.filePath(QStringLiteral("index.html")));
    CHECK(index.open(QIODevice::WriteOnly), "can't write the test page");
    index.write("<!doctype html><title>broadcast test page</title>");
    index.close();
    Peers::Options peersOptions;
    peersOptions.profile.name = QStringLiteral("Host");
    peersOptions.roomsFolder = rooms.path();
    PeersController controller(std::make_unique<Peers>(std::move(peersOptions)), nullptr, {});
    FakeSource source;
    source.draw(Qt::darkCyan);
    Broadcast::Options options;
    options.name = QStringLiteral("Broadcast: panel test");
    options.address = QHostAddress(QHostAddress::LocalHost);
    options.port = 0;
    options.pageDirectory = page.path();
    QString error;
    std::unique_ptr<Broadcast> broadcast(Broadcast::start(controller.peers(), &source, options, &error));
    CHECK(broadcast, "the broadcast didn't start: %s", qPrintable(error));
    if (!broadcast) return;

    BroadcastPanel panel(&controller);
    auto* status = panel.findChild<QLabel*>("broadcastStatus");
    CHECK(status && status->text().startsWith("Not broadcasting"), "with no broadcast, the panel doesn't say how to start");
    panel.setBroadcast(broadcast.get());
    auto* link = panel.findChild<QLineEdit*>("broadcastLink");
    auto* watchers = panel.findChild<QListWidget*>("broadcastWatchers");
    auto* chat = panel.findChild<QPlainTextEdit*>("broadcastChat");
    auto* stop = panel.findChild<QPushButton*>("broadcastStop");
    CHECK(link && link->text() == broadcast->link().toString(), "the panel doesn't show the link");
    CHECK(status->text().contains("Nobody is watching"), "the status isn't the broadcast's: %s", qPrintable(status->text()));

    RawMember anna;
    CHECK(anna.hello(*broadcast->room(), broadcast->room()->guestSecret(), QStringLiteral("Anna")), "Anna isn't let in");
    CHECK(waitUntil([&] { return watchers->count() == 1 && watchers->item(0)->text() == "Anna"; }),
          "the panel doesn't list the watcher");
    CHECK(status->text().contains("1 watcher"), "the status doesn't count the watcher: %s", qPrintable(status->text()));

    anna.sendText(QStringLiteral("chat"), QStringLiteral("say"), {{"text", "Can you orbit left?"}});
    CHECK(waitUntil([&] { return chat->toPlainText().contains("Anna: Can you orbit left?"); }),
          "the watcher's chat isn't in the panel: %s", qPrintable(chat->toPlainText()));
    CHECK(panel.say(QStringLiteral("Sure")), "the panel can't send");
    CHECK(waitUntil([&] {
              for (const Message& message : anna.frames) {
                  if (message.channel == "chat" && message.type == "say" && message.body.value("text").toString() == "Sure") return true;
              }
              return false;
          }),
          "the host's line from the panel doesn't reach the watcher");

    watchers->setCurrentRow(0);
    CHECK(panel.removeSelectedWatcher(), "Remove does nothing");
    CHECK(waitUntil([&] { return anna.find("room", "removed") != nullptr || anna.disconnected; }), "the watcher isn't removed");
    CHECK(waitUntil([&] { return watchers->count() == 0; }), "the removed watcher is still listed");

    bool stopAsked = false;
    QObject::connect(&panel, &BroadcastPanel::stopRequested, [&] { stopAsked = true; });
    stop->click();
    CHECK(stopAsked, "Stop doesn't ask to stop");
    broadcast->stop(QStringLiteral("Stopped by the host"));
    CHECK(waitUntil([&] { return !panel.broadcast(); }), "the panel keeps an ended broadcast");
    CHECK(status->text().contains("ended") && link->text().isEmpty() && !stop->isEnabled(),
          "the panel doesn't say the broadcast ended: %s", qPrintable(status->text()));
}

namespace {

// A picture that records the moves it was asked to do.
class NavigableSource : public FakeSource {
public:
    bool canNavigate() const override { return true; }
    bool navigate(const QString& move, double x, double y) override {
        if (busy) return false;
        moves.append(QStringLiteral("%1 %2 %3").arg(move).arg(x).arg(y));
        return true;
    }
    QStringList moves;
    bool busy = false;
};

const Message* lastOf(const RawMember& member, const QString& channel, const QString& type) {
    const Message* found = nullptr;
    for (const Message& message : member.frames) {
        if (message.channel == channel && message.type == type) found = &message;
    }
    return found;
}

}  // namespace

// Phase 3 (docs/done/VIEWPORT_BROADCAST.md §6): a watcher asks, the host allows or denies, only the
// navigator's moves reach the picture, the host's own hand wins, and Take back ends it.
USDCC_TEST(broadcast_navigating) {
    QTemporaryDir page;
    QFile index(page.filePath(QStringLiteral("index.html")));
    CHECK(index.open(QIODevice::WriteOnly), "can't write the test page");
    index.write("<!doctype html><title>broadcast test page</title>");
    index.close();
    Peers peers{Peers::Options{}};
    NavigableSource source;
    source.draw(Qt::darkCyan);
    Broadcast::Options options;
    options.name = QStringLiteral("Broadcast: navigate");
    options.address = QHostAddress(QHostAddress::LocalHost);
    options.port = 0;
    options.pageDirectory = page.path();
    QString error;
    std::unique_ptr<Broadcast> broadcast(Broadcast::start(&peers, &source, options, &error));
    CHECK(broadcast, "the broadcast didn't start: %s", qPrintable(error));
    if (!broadcast) return;
    const QString nav = QLatin1String(Broadcast::kNavChannel);
    const QString secret = broadcast->room()->guestSecret();

    RawMember anna, ben;
    CHECK(anna.hello(*broadcast->room(), secret, QStringLiteral("Anna")) &&
              ben.hello(*broadcast->room(), secret, QStringLiteral("Ben")),
          "the watchers aren't let in");
    const Message* welcome = anna.find("room", "welcome");
    bool navOpen = false;
    for (const QJsonValue& value : welcome ? welcome->body.value("channels").toArray() : QJsonArray()) {
        navOpen = navOpen || value.toObject().value("name").toString() == nav;
    }
    CHECK(navOpen, "the watcher doesn't reach the nav channel");
    CHECK(waitUntil([&] { return broadcast->watchers().size() == 2; }), "both aren't watching");
    QString annaId;
    for (const usdcc::peers::Peer& watcher : broadcast->watchers()) {
        if (watcher.name == "Anna") annaId = watcher.id;
    }

    anna.sendText(nav, QStringLiteral("orbit"), {{"x", 0.1}, {"y", 0.0}});
    CHECK(waitUntil([&] { return broadcast->stats().movesRefused == 1; }), "a move before being allowed isn't refused");
    CHECK(source.moves.isEmpty(), "a move before being allowed reached the picture");

    QStringList asked;
    QObject::connect(broadcast.get(), &Broadcast::navigateAsked, [&](const usdcc::peers::Peer& who) { asked.append(who.name); });
    anna.sendText(nav, QStringLiteral("ask"));
    CHECK(waitUntil([&] { return asked == QStringList{"Anna"}; }), "the host isn't asked");
    CHECK(broadcast->asking() == QStringList{annaId}, "Anna isn't listed as asking");
    broadcast->denyNavigating(annaId);
    CHECK(waitUntil([&] { return lastOf(anna, nav, "denied") != nullptr; }), "Anna isn't told no");
    CHECK(broadcast->asking().isEmpty() && broadcast->navigator().isEmpty(), "a denied ask stays");

    anna.sendText(nav, QStringLiteral("ask"));
    CHECK(waitUntil([&] { return broadcast->asking().size() == 1; }), "Anna can't ask again");
    CHECK(broadcast->allowNavigating(annaId) && broadcast->navigator() == annaId, "allowing doesn't make Anna the navigator");
    CHECK(waitUntil([&] {
              const Message* told = lastOf(ben, nav, "navigator");
              return told && told->body.value("id").toString() == annaId && told->body.value("name").toString() == "Anna";
          }),
          "the other watchers aren't told who navigates");
    anna.sendText(nav, QStringLiteral("orbit"), {{"x", 0.1}, {"y", -0.2}});
    anna.sendText(nav, QStringLiteral("zoom"), {{"steps", 2}});
    anna.sendText(nav, QStringLiteral("fit"));
    CHECK(waitUntil([&] { return source.moves.size() == 3; }), "the navigator's moves don't reach the picture: %s",
          qPrintable(source.moves.join(", ")));
    CHECK(source.moves == QStringList({"orbit 0.1 -0.2", "zoom 2 0", "fit 0 0"}), "the moves aren't as sent: %s",
          qPrintable(source.moves.join(", ")));

    const int refused = broadcast->stats().movesRefused;
    ben.sendText(nav, QStringLiteral("pan"), {{"x", 0.1}, {"y", 0.1}});
    anna.sendText(nav, QStringLiteral("orbit"), {{"x", 5.0}, {"y", 0.0}});
    source.busy = true;  // the host's hand on the camera
    anna.sendText(nav, QStringLiteral("orbit"), {{"x", 0.1}, {"y", 0.0}});
    CHECK(waitUntil([&] { return broadcast->stats().movesRefused == refused + 3; }),
          "another watcher's move, one too big, or one while the host navigates isn't refused (%d)",
          broadcast->stats().movesRefused - refused);
    CHECK(source.moves.size() == 3, "a refused move reached the picture");
    source.busy = false;

    broadcast->takeBack();
    CHECK(broadcast->navigator().isEmpty(), "Take back leaves a navigator");
    CHECK(waitUntil([&] {
              const Message* told = lastOf(anna, nav, "navigator");
              return told && told->body.value("id").toString().isEmpty();
          }),
          "Anna isn't told the host took it back");
    anna.sendText(nav, QStringLiteral("orbit"), {{"x", 0.1}, {"y", 0.0}});
    CHECK(waitUntil([&] { return broadcast->stats().movesRefused == refused + 4; }), "a move after Take back isn't refused");

    // A closed list: anything else removes the page.
    ben.sendText(nav, QStringLiteral("select"), {{"path", "/World"}});
    CHECK(waitUntil([&] { return broadcast->watchers().size() == 1; }), "a page that sends something else stays");
}

// Phase 4a (docs/done/VIEWPORT_BROADCAST.md §5): with a public address (the user's own tunnel), the
// link is the tunnel's, with the secret, and the tunnel's pages may connect; others may not.
USDCC_TEST(broadcast_public_address) {
    QTemporaryDir page;
    QFile index(page.filePath(QStringLiteral("index.html")));
    CHECK(index.open(QIODevice::WriteOnly), "can't write the test page");
    index.write("<!doctype html><title>broadcast test page</title>");
    index.close();
    Peers peers{Peers::Options{}};
    FakeSource source;
    source.draw(Qt::darkCyan);
    Broadcast::Options options;
    options.name = QStringLiteral("Broadcast: tunnel");
    options.address = QHostAddress(QHostAddress::LocalHost);
    options.port = 0;
    options.pageDirectory = page.path();
    options.publicAddress = QUrl(QStringLiteral("https://watch.example.com/studio"));
    QString error;
    std::unique_ptr<Broadcast> broadcast(Broadcast::start(&peers, &source, options, &error));
    CHECK(broadcast, "the broadcast didn't start: %s", qPrintable(error));
    if (!broadcast) return;
    const QString secret = broadcast->room()->guestSecret();

    CHECK(broadcast->link().toString() == QStringLiteral("https://watch.example.com/studio/#s=") + secret,
          "the link isn't the tunnel's: %s", qPrintable(broadcast->link().toString(QUrl::RemoveFragment)));
    CHECK(broadcast->localLink().scheme() == "http" && broadcast->localLink().host() == "127.0.0.1" &&
              broadcast->localLink().fragment() == QStringLiteral("s=") + secret,
          "the local link isn't this machine's: %s", qPrintable(broadcast->localLink().toString(QUrl::RemoveFragment)));

    RawMember throughTunnel(QStringLiteral("https://watch.example.com"));
    CHECK(throughTunnel.hello(*broadcast->room(), secret, QStringLiteral("Remote")) &&
              throughTunnel.find("room", "welcome"),
          "a page from the tunnel's origin can't connect");
    RawMember elsewhere(QStringLiteral("https://evil.example.net"));
    elsewhere.hello(*broadcast->room(), secret, QStringLiteral("Elsewhere"));
    CHECK(!elsewhere.find("room", "welcome"), "a page from another origin connected");

    // Without one, the link is this machine's, as before.
    Fixture plain;
    if (plain.broadcast) {
        CHECK(plain.broadcast->link() == plain.broadcast->localLink(), "without a public address the link changed");
    }
}

// Phase 4b (docs/done/VIEWPORT_BROADCAST.md §11.8): through the relay, the link is the relay's page
// once the relay has the room, with the host's fingerprint for the page to check; the page
// goes to the relay; and nobody watches on this machine's own port in plain.
USDCC_TEST(broadcast_through_relay) {
    QTemporaryDir page;
    QFile index(page.filePath(QStringLiteral("index.html")));
    CHECK(index.open(QIODevice::WriteOnly), "can't write the test page");
    index.write("<!doctype html><title>broadcast test page</title>");
    index.close();
    // The relay's host side (docs/PEERS_PROTOCOL.md §11), enough for this: a room id, and the
    // page files the host sends.
    QWebSocketServer relay(QStringLiteral("relay"), QWebSocketServer::NonSecureMode);
    CHECK(relay.listen(QHostAddress::LocalHost, 0), "the fake relay can't listen");
    QStringList files;
    QPointer<QWebSocket> hostSocket;
    QObject::connect(&relay, &QWebSocketServer::newConnection, &relay, [&] {
        hostSocket = relay.nextPendingConnection();
        QObject::connect(hostSocket, &QWebSocket::binaryMessageReceived, hostSocket, [&](const QByteArray& data) {
            if (data.size() > 3 && data[0] == 5) {
                const int length = qFromBigEndian<quint16>(data.constData() + 1);
                files.append(QString::fromUtf8(data.mid(3, length)));
            }
        });
        hostSocket->sendTextMessage(QStringLiteral(R"({"room": "abcdef2345"})"));
    });

    Peers peers{Peers::Options{}};
    FakeSource source;
    source.draw(Qt::darkCyan);
    Broadcast::Options options;
    options.name = QStringLiteral("Broadcast: relay");
    options.address = QHostAddress(QHostAddress::LocalHost);
    options.port = 0;
    options.pageDirectory = page.path();
    options.publicAddress = QUrl(QStringLiteral("https://watch.example.com/"));  // The relay wins
    options.relay = QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(relay.serverPort()));
    QString error;
    std::unique_ptr<Broadcast> broadcast(Broadcast::start(&peers, &source, options, &error));
    CHECK(broadcast, "the broadcast didn't start: %s", qPrintable(error));
    if (!broadcast) return;
    int linkChanges = 0;
    QObject::connect(broadcast.get(), &Broadcast::linkChanged, broadcast.get(), [&] { ++linkChanges; });
    CHECK(broadcast->isRelayed() && broadcast->localLink().isEmpty(), "a relayed broadcast has a local link");
    CHECK(waitUntil([&] { return linkChanges > 0; }, 10000), "no link once the relay had the room");
    const QUrl link = broadcast->link();
    const QUrlQuery fragment(link.fragment());
    CHECK(link.adjusted(QUrl::RemoveFragment).toString() ==
                  QStringLiteral("http://127.0.0.1:%1/r/abcdef2345/").arg(relay.serverPort()) &&
              fragment.queryItemValue(QStringLiteral("s")) == broadcast->room()->guestSecret() &&
              fragment.queryItemValue(QStringLiteral("k")) == broadcast->room()->me().fingerprint,
          "the link through the relay is %s", qPrintable(link.toString()));
    CHECK(waitUntil([&] { return files.contains(QStringLiteral("index.html")); }), "the relay didn't get the page: %s",
          qPrintable(files.join(", ")));

    // A plain page on the room's own port (the loopback) isn't let in.
    RawMember local(QStringLiteral("http://127.0.0.1:%1").arg(relay.serverPort()));
    local.hello(*broadcast->room(), broadcast->room()->guestSecret(), QStringLiteral("Local"));
    const Message* denied = local.find("room", "denied");
    CHECK(denied && denied->body.value("reason").toString().contains("encrypt") && !local.find("room", "welcome"),
          "a plain page joined a relayed broadcast");
}

// Phase 5 (docs/done/VIEWPORT_BROADCAST.md §8): a source that can't be navigated (a Render View)
// gets no nav channel, so the page offers nothing; and the panel starts a broadcast of any source.
USDCC_TEST(broadcast_sources) {
    Fixture fixture;  // FakeSource: can't be navigated
    if (!fixture.broadcast) return;
    RawMember watcher;
    CHECK(watcher.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna")), "the watcher isn't let in");
    const Message* welcome = watcher.find("room", "welcome");
    bool navOpen = false;
    for (const QJsonValue& value : welcome ? welcome->body.value("channels").toArray() : QJsonArray()) {
        navOpen = navOpen || value.toObject().value("name").toString() == QLatin1String(Broadcast::kNavChannel);
    }
    CHECK(welcome && !navOpen, "a source that can't be navigated offers the nav channel");
    QString annaId;
    CHECK(waitUntil([&] { return !fixture.broadcast->watchers().isEmpty(); }), "the watcher isn't listed");
    if (!fixture.broadcast->watchers().isEmpty()) annaId = fixture.broadcast->watchers().front().id;
    CHECK(!fixture.broadcast->allowNavigating(annaId), "a watcher was allowed to navigate what can't be");

    TestSettings settings;
    BroadcastPanel panel(nullptr);
    QWidget viewport, renderView;
    panel.setSourceLister([&] {
        return QList<BroadcastPanel::Source>{{QStringLiteral("Viewport 1"), &viewport},
                                             {QStringLiteral("V-Ray Render"), &renderView}};
    });
    auto* sources = panel.findChild<QComboBox*>("broadcastSource");
    auto* start = panel.findChild<QPushButton*>("broadcastStart");
    CHECK(sources && sources->count() == 2 && sources->itemText(1) == "V-Ray Render", "the panel doesn't list the sources");
    CHECK(start && start->isEnabled(), "Start is off with sources to choose from");
    QWidget* asked = nullptr;
    QObject::connect(&panel, &BroadcastPanel::startRequested, [&](QWidget* chosen) { asked = chosen; });
    sources->setCurrentIndex(1);
    start->click();
    CHECK(asked == &renderView, "Start doesn't ask for the source chosen");
    panel.setBroadcast(fixture.broadcast);
    CHECK(!sources->isEnabled() && !start->isEnabled(), "a source can be chosen while live");
}

// H.264 (docs/done/VIEWPORT_BROADCAST.md §11.9): the system's encoder gives Annex B, a key frame
// first with its parameter sets and the codec string the page configures its decoder with, then
// differences; a key frame when asked, and when the size changes.
USDCC_TEST(broadcast_video_encoder) {
    using usdcc::broadcast::VideoEncoder;
    if (!VideoEncoder::isAvailable()) {
        std::printf("    no H.264 encoder on this platform: nothing to test\n");
        return;
    }
    // The GPU's where there is one (else the processor's), then the processor's alone.
    for (const bool hardware : {true, false}) {
        QString why;
        std::unique_ptr<VideoEncoder> encoder = VideoEncoder::create({.hardware = hardware}, &why);
        CHECK(encoder, "the encoder (hardware %d) didn't start: %s", int(hardware), qPrintable(why));
        if (!encoder) continue;
        std::printf("    %s\n", qPrintable(encoder->name()));
        FakeSource source;
        const auto picture = [&](int i, QSize size = {640, 360}) {
            source.image = QImage(size, QImage::Format_ARGB32);
            source.draw(QColor::fromHsv((i * 37) % 360, 200, 200));
            return VideoEncoder::fit(source.image, 1920, false);
        };
        QList<VideoEncoder::Frame> frames;
        for (int i = 0; i < 12; ++i) {
            // The software encoders may hold a frame or two back: those come out with later ones.
            std::optional<VideoEncoder::Frame> frame = encoder->encode(picture(i), i * 33'333, i == 8);
            CHECK(frame.has_value(), "frame %d didn't encode", i);
            if (frame && !frame->annexB.isEmpty()) frames.append(*frame);
        }
        CHECK(frames.size() >= 8, "only %lld frames came out", qlonglong(frames.size()));
        if (frames.isEmpty()) continue;
        const VideoEncoder::Frame& first = frames.first();
        CHECK(first.key && first.annexB.startsWith(QByteArray("\x00\x00\x00\x01", 4)) &&
                  first.codec.startsWith("avc1.") && first.codec.size() == 11 && first.size == QSize(640, 360),
              "the first frame: key %d, codec %s, %lld bytes", int(first.key), qPrintable(first.codec),
              qlonglong(first.annexB.size()));
        int keys = 0;
        for (const VideoEncoder::Frame& frame : frames) keys += frame.key ? 1 : 0;
        CHECK(keys >= 2 && keys < frames.size(), "%d key frames of %lld: differences and the asked-for key frame expected",
              keys, qlonglong(frames.size()));
        std::optional<VideoEncoder::Frame> bigger = encoder->encode(picture(20, QSize(800, 450)), 20 * 33'333, false);
        for (int i = 21; bigger && bigger->annexB.isEmpty() && i < 25; ++i) {
            bigger = encoder->encode(picture(i, QSize(800, 450)), i * 33'333, false);
        }
        CHECK(bigger && bigger->key && bigger->size == QSize(800, 450), "a new size didn't start with a key frame");
    }
    CHECK(VideoEncoder::fit(QImage(641, 361, QImage::Format_RGB32), 1920, false).size() == QSize(640, 360),
          "odd sizes aren't made even");
    CHECK(VideoEncoder::codecOf(QByteArray("\x00\x00\x00\x01\x67\x42\xe0\x1f", 8)) == "avc1.42E01F",
          "the codec string of an SPS");
}

namespace {

QList<Message> videoFrames(const RawMember& watcher) {
    QList<Message> result;
    for (const Message& message : watcher.frames) {
        if (message.channel == QLatin1String(Broadcast::kVideoChannel) && message.type == QLatin1String("frame")) {
            result.append(message);
        }
    }
    return result;
}

}  // namespace

// H.264 (docs/done/VIEWPORT_BROADCAST.md §11.9): a page that asks gets a key frame first and then
// differences, and no more JPEG; another page stays on JPEG; asking for a key frame gets
// one; stop goes back to JPEG.
USDCC_TEST(broadcast_video) {
    using usdcc::broadcast::VideoEncoder;
    if (!VideoEncoder::isAvailable()) {
        std::printf("    no H.264 encoder on this platform: nothing to test\n");
        return;
    }
    Fixture fixture(60);
    if (!fixture.broadcast) return;
    RawMember anna, ben;
    CHECK(anna.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna")) &&
              ben.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Ben")),
          "the watchers aren't let in");
    bool offered = false;
    if (const Message* welcome = anna.find("room", "welcome")) {
        for (const QJsonValue& value : welcome->body.value("channels").toArray()) {
            offered = offered || value.toObject().value("name").toString() == QLatin1String(Broadcast::kVideoChannel);
        }
    }
    CHECK(offered, "the video channel isn't offered where there is an encoder");
    CHECK(waitUntil([&] { return !pictures(anna).isEmpty() && !pictures(ben).isEmpty(); }), "no first pictures");

    anna.sendText(QString::fromLatin1(Broadcast::kVideoChannel), QStringLiteral("want"));
    CHECK(waitUntil([&] { return !videoFrames(anna).isEmpty(); }, 10000), "no video after asking: %s",
          qPrintable(fixture.broadcast->stats().videoEncoder));
    const QList<Message> first = videoFrames(anna);
    if (first.isEmpty()) return;
    CHECK(first.front().body.value("key").toBool() && first.front().body.value("codec").toString().startsWith("avc1.") &&
              first.front().body.value("w").toInt() == 640 && first.front().bytes.startsWith(QByteArray("\0\0\0\1", 4)),
          "the first video frame isn't a key frame with its codec: %s",
          qPrintable(QJsonDocument(first.front().body).toJson(QJsonDocument::Compact)));
    CHECK(fixture.broadcast->videoWatchers() == QStringList{anna.find("room", "welcome")->body.value("id").toString()},
          "Anna isn't on video");

    // The picture changes: differences for Anna, JPEG for Ben only.
    const qsizetype annaJpeg = pictures(anna).size(), benJpeg = pictures(ben).size();
    for (int i = 0; i < 4; ++i) {
        fixture.source.paint(QColor::fromHsv(i * 60, 200, 200));
        QTest::qWait(40);
    }
    CHECK(waitUntil([&] { return videoFrames(anna).size() >= 3 && pictures(ben).size() > benJpeg; }, 10000),
          "%lld video frames for Anna, %lld pictures for Ben", qlonglong(videoFrames(anna).size()),
          qlonglong(pictures(ben).size()));
    CHECK(pictures(anna).size() == annaJpeg, "Anna still gets JPEG on video");
    CHECK(videoFrames(ben).isEmpty(), "Ben gets video he didn't ask for");
    bool delta = false;
    for (const Message& frame : videoFrames(anna)) delta = delta || !frame.body.value("key").toBool();
    CHECK(delta, "only key frames: no differences");

    // A decoder that failed asks again: a key frame comes, even of a still picture.
    const qsizetype before = videoFrames(anna).size();
    QTest::qWait(200);  // Still now
    anna.sendText(QString::fromLatin1(Broadcast::kVideoChannel), QStringLiteral("key"));
    CHECK(waitUntil([&] {
              const QList<Message> frames = videoFrames(anna);
              for (qsizetype i = before; i < frames.size(); ++i) {
                  if (frames[i].body.value("key").toBool()) return true;
              }
              return false;
          },
                    5000),
          "no key frame after asking for one");

    // Back to JPEG.
    anna.sendText(QString::fromLatin1(Broadcast::kVideoChannel), QStringLiteral("stop"));
    CHECK(waitUntil([&] { return pictures(anna).size() > annaJpeg; }, 5000) && fixture.broadcast->videoWatchers().isEmpty(),
          "no JPEG after stopping video");
    const auto stats = fixture.broadcast->stats();
    CHECK(stats.videoSent >= 3 && stats.keyFrames >= 2 && !stats.videoEncoder.isEmpty(), "stats: %d sent, %d key frames",
          stats.videoSent, stats.keyFrames);
}

namespace {

// An encoder that throws, as a system encoder's wrapper might on a driver fault.
class ThrowingEncoder : public usdcc::broadcast::VideoEncoder {
public:
    explicit ThrowingEncoder(std::atomic<int>* calls) : m_calls(calls) {}
    QString name() const override { return QStringLiteral("Throwing"); }
    std::optional<Frame> encode(const QImage&, qint64, bool) override {
        ++*m_calls;
        throw std::runtime_error("the encoder fell over");
    }

private:
    std::atomic<int>* m_calls;
};

// What reaches the log while it is alive.
struct LogCapture : usdcc::core::LogSink {
    std::mutex mutex;
    std::vector<usdcc::core::LogRecord> records;
    void onRecord(const usdcc::core::LogRecord& record) override {
        const std::lock_guard lock(mutex);
        records.push_back(record);
    }
    bool has(const std::string& text) {
        const std::lock_guard lock(mutex);
        for (const auto& record : records) {
            if (record.level == usdcc::core::LogLevel::Error && record.message.find(text) != std::string::npos) return true;
        }
        return false;
    }
};

}  // namespace

// An exception while encoding (core::runOnWorker): logged, not the end of the app; video
// stops, back to JPEG, and the next picture still goes to everyone. On every platform: the
// encoder is the test's own.
USDCC_TEST(broadcast_encoder_that_throws) {
    auto log = std::make_shared<LogCapture>();
    usdcc::core::LogHub::instance().addSink(log, false);
    std::atomic<int> calls = 0;
    {
        Fixture fixture(60, [&calls](Broadcast::Options& options) {
            options.videoEncoder = [&calls](QString*) { return std::make_unique<ThrowingEncoder>(&calls); };
        });
        if (fixture.broadcast) {
            RawMember anna, ben;
            CHECK(anna.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Anna")) &&
                      ben.hello(*fixture.broadcast->room(), fixture.secret(), QStringLiteral("Ben")),
                  "the watchers aren't let in");
            CHECK(waitUntil([&] { return !pictures(anna).isEmpty() && !pictures(ben).isEmpty(); }), "no first pictures");

            anna.sendText(QString::fromLatin1(Broadcast::kVideoChannel), QStringLiteral("want"));
            CHECK(waitUntil([&] { return anna.find(QString::fromLatin1(Broadcast::kVideoChannel), "unavailable"); }, 5000),
                  "Anna isn't told video stopped (the encoder ran %d times)", calls.load());
            CHECK(calls >= 1, "the encoder never ran");
            CHECK(log->has("Encoding a picture failed: the encoder fell over"), "the exception isn't logged");
            CHECK(fixture.broadcast->videoWatchers().isEmpty(), "Anna is still on video");

            // The next picture: JPEG for both, so encoding goes on after the exception.
            const qsizetype annaBefore = pictures(anna).size(), benBefore = pictures(ben).size();
            const int sentBefore = fixture.broadcast->stats().sent;
            const int callsAtStop = calls;
            fixture.source.paint(Qt::darkMagenta);
            CHECK(waitUntil([&] { return pictures(anna).size() > annaBefore && pictures(ben).size() > benBefore; }, 5000),
                  "no picture after the exception (Anna %lld, Ben %lld)", qlonglong(pictures(anna).size()),
                  qlonglong(pictures(ben).size()));
            CHECK(fixture.broadcast->stats().sent > sentBefore, "nothing encoded after the exception");
            CHECK(calls == callsAtStop, "the failed encoder is used again (%d calls, then %d)", callsAtStop, calls.load());
        }
    }
    usdcc::core::LogHub::instance().removeSink(log.get());
}
