// The Peers side panel and its controller (docs/done/PEERS.md §10.1, §15 "UI"): two
// instances' managers in one process, on 127.0.0.1, finding each other through a shared
// folder and a fake network; rooms, people and chat as the panel shows them. Runs in
// usdcc_ui_tests.
#include "test_harness.h"
#include "test_settings.h"

#include <algorithm>

#include "usdcc/core/settings.h"
#include "usdcc/peers/channel.h"
#include "usdcc/peers/peers.h"
#include "usdcc/peers/room.h"
#include "usdcc/peers/transfer.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/peer_relays.h"
#include "usdcc/ui/peer_relays_dialog.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/peers_side_panel.h"
#include "usdcc/ui/scale_controller.h"
#include "usdcc/ui/theme.h"
#include "usdcc/ui/toast.h"
#include "usdcc/ui/toast_manager.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QLabel>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QTabBar>
#include <QTcpServer>
#include <QPointer>
#include <QToolButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBrowser>
#include <QTreeWidget>

using namespace usdcc::peers;
using usdcc::ui::PeersController;
using usdcc::ui::PeersSidePanel;

namespace {

std::unique_ptr<PeersController> makeController(const QString& name, const QString& folder, QStringList* selected = nullptr) {
    Peers::Options options;
    options.profile.name = name;
    options.profile.color = name == "Anna" ? "#e06c75" : "#61afef";
    options.roomsFolder = folder;
    options.network = std::make_unique<FakeNetworkDiscovery>(QStringLiteral("panel test"));
    options.announceLoopback = true;
    PeersController::Hooks hooks;
    hooks.selectPrim = [selected](const QString& path) {
        if (selected) {
            selected->append(path);
        }
    };
    hooks.currentStage = [name] { return name + QStringLiteral("_shot.usda"); };
    return std::make_unique<PeersController>(std::make_unique<Peers>(std::move(options)), nullptr, hooks);
}

QStringList treeTexts(QTreeWidget* tree) {
    QStringList result;
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        result.append((*it)->text(0));
    }
    return result;
}

}  // namespace

USDCC_TEST(peers_chat_html) {
    using usdcc::ui::chatHtml;
    CHECK(chatHtml("<b>hi</b>") == "&lt;b&gt;hi&lt;/b&gt;", "HTML in a message isn't escaped: %s",
          qPrintable(chatHtml("<b>hi</b>")));
    const QString linked = chatHtml("look at /World/Cube_1 and (/Set/Lamp)");
    CHECK(linked.contains("<a href=\"prim:/World/Cube_1\">/World/Cube_1</a>") &&
              linked.contains("(<a href=\"prim:/Set/Lamp\">/Set/Lamp</a>)"),
          "prim paths aren't links: %s", qPrintable(linked));
    CHECK(!chatHtml("http://example.com/a/b and 1/2").contains("<a"), "a URL or a fraction became a prim link");
}

USDCC_TEST(peers_panel_rooms_people_and_chat) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    QStringList selected;
    auto anna = makeController("Anna", folder.path());
    auto ben = makeController("Ben", folder.path(), &selected);
    PeersSidePanel annaPanel(anna.get());
    PeersSidePanel benPanel(ben.get());
    benPanel.show();
    QTreeWidget* benLooking = benPanel.findChild<QTreeWidget*>("peersRooms");
    const QString notLooking = "Not looking on the network (Settings > Peers)";
    // Showing the panel is enough: it looks, and its note goes.
    CHECK(QTest::qWaitFor([&] { return ben->peers()->isLooking() && !treeTexts(benLooking).contains(notLooking); }),
          "shown, the panel doesn't look: %s", qPrintable(treeTexts(benLooking).join(" | ")));
    ben->setPanelShown(false);
    CHECK(treeTexts(benLooking).contains(notLooking), "the panel doesn't say it isn't looking");
    ben->setPanelShown(true);  // Ben looks on the network

    QString error;
    Room* room = anna->host({"Dailies", Admission::Open, {}, false}, &error);
    CHECK(room, "Anna couldn't host: %s", qPrintable(error));
    if (!room) {
        return;
    }
    QTreeWidget* benRooms = benPanel.findChild<QTreeWidget*>("peersRooms");
    CHECK(QTest::qWaitFor([&] { return treeTexts(benRooms).contains("Dailies — Anna"); }),
          "Ben's panel doesn't list Anna's room: %s", qPrintable(treeTexts(benRooms).join(" | ")));

    // Ben double-clicks it: a public room, so he's in.
    QTreeWidgetItem* found = nullptr;
    for (QTreeWidgetItemIterator it(benRooms); *it; ++it) {
        if ((*it)->text(0) == "Dailies — Anna") {
            found = *it;
        }
    }
    if (found) {
        Q_EMIT benRooms->itemDoubleClicked(found, 0);
    }
    CHECK(QTest::qWaitFor([&] { return benPanel.currentRoom() && benPanel.currentRoom()->state() == Room::State::Open; }),
          "Ben didn't join from the panel");
    Room* benRoom = benPanel.currentRoom();
    if (!benRoom) {
        return;
    }

    // The people, with what they have open.
    QListWidget* people = annaPanel.findChild<QListWidget*>("peersPeople");
    CHECK(QTest::qWaitFor([&] {
              return people->count() == 2 && people->item(1) && people->item(1)->text().contains("Ben_shot.usda");
          }),
          "Anna's panel shows %d people", people->count());

    // Chat: what Ben types arrives at Anna's, a prim path as a link.
    QPlainTextEdit* say = benPanel.findChild<QPlainTextEdit*>("peersSay");
    say->setPlainText("Check /World/Lamp please");
    QTest::keyClick(say, Qt::Key_Return);
    QTextBrowser* annaChat = annaPanel.findChild<QTextBrowser*>("peersChat");
    CHECK(QTest::qWaitFor([&] {
              const QString text = annaChat->toPlainText();
              return text.contains("Ben") && text.contains("Check /World/Lamp please");
          }),
          "Anna's chat shows: %s", qPrintable(annaChat->toPlainText()));
    CHECK(annaChat->toHtml().contains("prim:/World/Lamp"), "the prim path isn't a link");
    QTextBrowser* benChat = benPanel.findChild<QTextBrowser*>("peersChat");
    CHECK(QTest::qWaitFor([&] { return benChat->toPlainText().contains("Check /World/Lamp please"); }),
          "Ben's own message didn't come back in the room's order");
    Q_EMIT benChat->anchorClicked(QUrl("prim:/World/Lamp"));
    CHECK(selected == QStringList{"/World/Lamp"}, "the prim link selected %s", qPrintable(selected.join(",")));
    CHECK(say->toPlainText().isEmpty(), "the message stayed after it was sent");

    // Over lines: Shift+Enter starts a new one, and the box grows; Enter sends it all.
    const int oneLine = say->height();
    QTest::keyClicks(say, "line one");
    QTest::keyClick(say, Qt::Key_Return, Qt::ShiftModifier);
    QTest::keyClicks(say, "line two");
    CHECK(say->toPlainText() == "line one\nline two", "Shift+Enter made '%s'", qPrintable(say->toPlainText()));
    CHECK(say->height() > oneLine, "the message didn't grow with its second line (%d, was %d)", say->height(), oneLine);
    QTest::keyClick(say, Qt::Key_Return);
    CHECK(QTest::qWaitFor([&] {
              const QList<PeersController::ChatLine> lines = anna->chat(room);
              return !lines.isEmpty() && lines.last().text == "line one\nline two";
          }),
          "the message over two lines didn't arrive whole");
    CHECK(annaChat->toHtml().contains("line one") && say->toPlainText().isEmpty() && say->height() == oneLine,
          "after sending, the message is '%s' and %d tall (was %d)", qPrintable(say->toPlainText()), say->height(),
          oneLine);

    // The emoji and Send buttons are square, as tall as the message's one line.
    auto* emojiButton = benPanel.findChild<QToolButton*>("peersEmoji");
    auto* sendButton = benPanel.findChild<QToolButton*>("peersSend");
    CHECK(emojiButton && sendButton && emojiButton->width() == emojiButton->height() &&
              sendButton->width() == sendButton->height() && sendButton->height() == oneLine &&
              !sendButton->icon().isNull() && sendButton->text().isEmpty(),
          "the buttons beside the message aren't square icons");

    // Anna renames the room: Ben's panel says so, and someone looking finds it by its new name.
    auto dora = makeController("Dora", folder.path());
    dora->setPanelShown(true);
    CHECK(!ben->peers()->rooms().first()->rename("Mine now"), "a member renamed the host's room");
    CHECK(!room->rename("   "), "a room was renamed to nothing");
    CHECK(room->rename("  Rushes   Wednesday "), "Anna couldn't rename the room");
    CHECK(room->name() == "Rushes Wednesday", "the new name is '%s'", qPrintable(room->name()));
    CHECK(QTest::qWaitFor([&] { return benRoom->name() == "Rushes Wednesday"; }), "Ben's room is still '%s'",
          qPrintable(benRoom->name()));
    QLabel* benTitle = benPanel.findChild<QLabel*>("peersRoomTitle");
    CHECK(benTitle && benTitle->text().contains("Rushes Wednesday"), "Ben's panel title is '%s'",
          benTitle ? qPrintable(benTitle->text()) : "");
    CHECK(QTest::qWaitFor([&] { return benChat->toPlainText().contains("The room is now called Rushes Wednesday"); }),
          "Ben's chat doesn't say the room was renamed");
    CHECK(QTest::qWaitFor([&] {
              const QList<FoundRoom> rooms = dora->peers()->foundRooms();
              return std::any_of(rooms.begin(), rooms.end(),
                                 [](const FoundRoom& f) { return f.announcement.name == "Rushes Wednesday"; });
          }),
          "Dora doesn't find the room by its new name");

    // A late joiner gets the chat so far.
    auto carl = makeController("Carl", folder.path());
    QString linkError;
    Room* byLink = carl->joinLinkOrAddress(room->link(), {}, &linkError);
    CHECK(byLink, "Carl couldn't join by link: %s", qPrintable(linkError));
    CHECK(QTest::qWaitFor([&] {
              const QList<PeersController::ChatLine> lines = carl->chat(byLink);
              return std::any_of(lines.begin(), lines.end(), [](const auto& line) { return line.text.contains("/World/Lamp"); });
          }),
          "Carl didn't get the chat so far");
    CHECK(!carl->joinLinkOrAddress("not a link", {}, &linkError) && !linkError.isEmpty(), "nonsense was joined");

    // Leaving: the room goes from Ben's list.
    benRoom->close();
    CHECK(QTest::qWaitFor([&] { return ben->peers()->rooms().isEmpty(); }), "Ben still has the room");
}

// The emoji button (docs/done/PEERS.md §10.1): it puts one where the cursor is, and remembers
// the last ones first.
USDCC_TEST(peers_panel_emoji) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    PeersSidePanel panel(anna.get());
    // Without a room, there's nothing to write in.
    CHECK(!panel.findChild<QToolButton*>("peersEmoji")->isEnabled(), "the emoji button works without a room");
    QString error;
    CHECK(anna->host({"Emoji", Admission::Invited, {}, false}, &error), "couldn't host: %s", qPrintable(error));
    CHECK(panel.findChild<QToolButton*>("peersEmoji")->isEnabled(), "the emoji button is off in a room");
    CHECK(PeersSidePanel::recentEmoji().isEmpty(), "a fresh profile has recent emoji");
    CHECK(PeersSidePanel::emojiChoices().size() >= 32 && PeersSidePanel::emojiChoices().contains(QStringLiteral("👍")),
          "the emoji on offer are missing");

    QPlainTextEdit* say = panel.findChild<QPlainTextEdit*>("peersSay");
    say->setPlainText("great work ");
    say->moveCursor(QTextCursor::End);
    panel.insertEmoji(QStringLiteral("👍"));
    say->moveCursor(QTextCursor::Start);
    panel.insertEmoji(QStringLiteral("🎉"));
    CHECK(say->toPlainText() == QStringLiteral("🎉great work 👍"), "the message is '%s'", qPrintable(say->toPlainText()));
    panel.insertEmoji(QStringLiteral("👍"));
    CHECK(PeersSidePanel::recentEmoji() == QStringList({QStringLiteral("👍"), QStringLiteral("🎉")}),
          "the recent emoji are %s", qPrintable(PeersSidePanel::recentEmoji().join(" ")));
    for (int i = 0; i < 12; ++i) {
        panel.insertEmoji(PeersSidePanel::emojiChoices().at(i));
    }
    CHECK(PeersSidePanel::recentEmoji().size() == PeersSidePanel::kRecentEmoji, "more recent emoji are kept than shown");

    // The menu: the recent ones, then all; a click puts one in and closes it.
    auto* button = panel.findChild<QToolButton*>("peersEmoji");
    QMenu* menu = button ? button->menu() : nullptr;
    CHECK(menu, "there's no emoji button with a menu");
    if (!menu) {
        return;
    }
    // Each opening fills the menu afresh, so its cells are looked up after.
    const auto cellsOf = [menu] { return menu->findChildren<QToolButton*>(); };
    Q_EMIT menu->aboutToShow();
    QList<QToolButton*> cells = cellsOf();
    CHECK(cells.size() == PeersSidePanel::kRecentEmoji + PeersSidePanel::emojiChoices().size(), "the menu has %lld cells",
          qlonglong(cells.size()));
    // With the app's theme, whose buttons have padding a cell has no room for: each
    // emoji fits, rather than showing as "…".
    {
        auto& app = *static_cast<QApplication*>(QCoreApplication::instance());
        usdcc::ui::UiScaleController scale(app, folder.filePath(QStringLiteral("ui.ini")));
        const QString before = app.styleSheet();
        usdcc::ui::theme::apply(app);
        // Open, as the user sees it: a hidden menu's cells don't take the new theme yet.
        menu->popup(QPoint(0, 0));
        CHECK(QTest::qWaitFor([menu] { return menu->isVisible(); }), "the emoji menu didn't open");
        cells = cellsOf();
        // A tool button's size hint is its text, two spaces Qt adds around it, and the
        // theme's padding and border: without the two spaces, the room the emoji needs.
        int squeezed = 0;
        QString which;
        int needed = 0;
        for (QToolButton* cell : cells) {
            const int room = cell->sizeHint().width() - 2 * cell->fontMetrics().horizontalAdvance(QLatin1Char(' '));
            if (room > cell->width()) {
                ++squeezed;
                which = cell->text();
                needed = room;
            }
        }
        CHECK(squeezed == 0, "%d emoji don't fit their cell, %s among them (%d of %d wide needed)", squeezed,
              qPrintable(which), needed, cells.value(0)->width());
        menu->hide();
        app.setStyleSheet(before);
    }
    say->clear();
    for (QToolButton* cell : cells) {
        if (cell->text() == QStringLiteral("🚀")) {
            cell->click();
            break;
        }
    }
    CHECK(say->toPlainText() == QStringLiteral("🚀") && PeersSidePanel::recentEmoji().value(0) == QStringLiteral("🚀"),
          "clicking an emoji in the menu put in '%s'", qPrintable(say->toPlainText()));
}

// The host closing its own room (a broadcast's Stop) says so where it closed it, so the
// Peers controller adds no "Left …" toast of its own; a member that was in it gets one.
USDCC_TEST(peers_host_closing_its_room_has_no_toast) {
    TestSettings settings;
    // A window each, as two instances would have: the toasts would merge in one.
    usdcc::ui::MainWindow annaWindow;
    usdcc::ui::MainWindow benWindow;
    for (usdcc::ui::MainWindow* window : {&annaWindow, &benWindow}) {
        window->resize(1000, 700);
        window->show();
    }
    QTest::qWait(50);
    QTemporaryDir folder;
    auto controllerFor = [&](const QString& name, usdcc::ui::MainWindow* window) {
        Peers::Options options;
        options.profile.name = name;
        options.roomsFolder = folder.path();
        options.network = std::make_unique<FakeNetworkDiscovery>(QStringLiteral("toast test"));
        return std::make_unique<PeersController>(std::make_unique<Peers>(std::move(options)), window,
                                                 PeersController::Hooks{});
    };
    auto anna = controllerFor(QStringLiteral("Anna"), &annaWindow);
    auto ben = controllerFor(QStringLiteral("Ben"), &benWindow);
    HostOptions host;
    host.name = QStringLiteral("Broadcast: test");
    QString error;
    Room* room = anna->peers()->host(host, &error);
    CHECK(room, "couldn't host: %s", qPrintable(error));
    if (!room) return;
    Room* joined = ben->joinLinkOrAddress(room->link(), {}, &error);
    CHECK(joined && QTest::qWaitFor([&] { return joined->state() == Room::State::Open; }, 5000), "Ben doesn't get in: %s",
          qPrintable(error));
    annaWindow.toasts()->dismissAll();
    benWindow.toasts()->dismissAll();
    QTest::qWait(50);

    // Peers deletes a room once it has closed (deleteLater), and waiting runs that: watch
    // Ben's through a QPointer, which a plain pointer would read after it was freed.
    QPointer<Room> benRoom = joined;
    room->close(QStringLiteral("The broadcast ended"));
    (void)QTest::qWaitFor([&] { return !benRoom || benRoom->state() == Room::State::Closed; }, 5000);
    QTest::qWait(100);
    auto titles = [](usdcc::ui::MainWindow& window) {
        QStringList list;
        for (usdcc::ui::ToastWidget* toast : window.toasts()->visibleToasts()) list << toast->title();
        return list;
    };
    CHECK(titles(annaWindow).isEmpty(), "the host is told it closed its own room: %s", qPrintable(titles(annaWindow).join(" | ")));
    CHECK(titles(benWindow).size() == 1 && titles(benWindow).front().startsWith(QStringLiteral("Left ")),
          "the member isn't told the room ended: %s", qPrintable(titles(benWindow).join(" | ")));
}

namespace {

// Anna hosts; Ben and Carl join by link. Waits until everyone sees everyone.
struct ThreeInARoom {
    QTemporaryDir folder;
    std::unique_ptr<PeersController> anna = makeController("Anna", folder.path());
    std::unique_ptr<PeersController> ben = makeController("Ben", folder.path());
    std::unique_ptr<PeersController> carl = makeController("Carl", folder.path());
    Room* annaRoom = nullptr;
    Room* benRoom = nullptr;
    Room* carlRoom = nullptr;

    bool start() {
        QString error;
        annaRoom = anna->host({"Review", Admission::Invited, {}, false}, &error);
        if (!annaRoom) {
            return false;
        }
        benRoom = ben->joinLinkOrAddress(annaRoom->link(), {}, &error);
        carlRoom = carl->joinLinkOrAddress(annaRoom->link(), {}, &error);
        return benRoom && carlRoom && QTest::qWaitFor([&] {
                   return benRoom->peers().size() == 3 && carlRoom->peers().size() == 3 && annaRoom->peers().size() == 3;
               });
    }
    Peer at(Room* room, Room* whose) const { return room->peer(whose->me().id); }
};

bool hasText(const QList<PeersController::ChatLine>& lines, const QString& text) {
    return std::any_of(lines.begin(), lines.end(), [&](const auto& line) { return line.text == text; });
}

}  // namespace

// Private chats (docs/done/PEERS.md §10.1): a tab each, sealed so only the two can read them.
USDCC_TEST(peers_private_chat) {
    TestSettings settings;
    PeersController::defineSettings();
    ThreeInARoom room;
    CHECK(room.start(), "the three didn't get into the room");
    if (!room.benRoom) {
        return;
    }
    PeersSidePanel benPanel(room.ben.get());
    PeersSidePanel carlPanel(room.carl.get());
    benPanel.show();
    carlPanel.show();
    benPanel.showRoom(room.benRoom);
    carlPanel.showRoom(room.carlRoom);
    auto* benTabs = benPanel.findChild<QTabBar*>("peersChatTabs");
    auto* carlTabs = carlPanel.findChild<QTabBar*>("peersChatTabs");
    CHECK(benTabs && benTabs->isHidden(), "the tabs show with no private conversation");
    CHECK(!room.ben->canMessage(room.benRoom, room.benRoom->me()), "Ben can message himself");

    // Ben opens one with Carl and writes.
    const Peer carlAtBen = room.at(room.benRoom, room.carlRoom);
    CHECK(room.ben->canMessage(room.benRoom, carlAtBen), "Ben can't message Carl");
    benPanel.openConversation(carlAtBen);
    CHECK(benTabs->isVisible() && benTabs->count() == 2 && benPanel.currentConversation() == carlAtBen.id,
          "Ben's panel didn't open Carl's tab");
    auto* benSay = benPanel.findChild<QPlainTextEdit*>("peersSay");
    benSay->setPlainText("between us");
    QTest::keyClick(benSay, Qt::Key_Return);
    CHECK(benSay->toPlainText().isEmpty() && hasText(room.ben->chat(room.benRoom, carlAtBen.id), "between us"),
          "Ben's own private message isn't in his tab");

    // Carl gets it in a tab of its own, unread; the room and Anna never see it.
    const PeerId benId = room.benRoom->me().id;
    CHECK(QTest::qWaitFor([&] { return hasText(room.carl->chat(room.carlRoom, benId), "between us"); }),
          "Carl didn't get it");
    CHECK(room.carl->unread(room.carlRoom, benId) == 1, "Carl's unread count is %d",
          room.carl->unread(room.carlRoom, benId));
    CHECK(QTest::qWaitFor([&] { return carlTabs->count() == 2 && carlTabs->tabText(1) == "Ben (1)"; }),
          "Carl's tab says '%s'", qPrintable(carlTabs->tabText(1)));
    QTest::qWait(200);
    CHECK(!hasText(room.carl->chat(room.carlRoom), "You host Review"), "the host's own notice reached a joiner");
    CHECK(!hasText(room.carl->chat(room.carlRoom), "between us") && !hasText(room.anna->chat(room.annaRoom), "between us") &&
              room.anna->conversations(room.annaRoom).isEmpty(),
          "the private message showed outside the conversation");

    // Carl reads it, and answers.
    carlPanel.showConversation(room.carlRoom, benId);
    CHECK(room.carl->unread(room.carlRoom, benId) == 0 && carlTabs->tabText(1) == "Ben", "reading it left it unread");
    QTextBrowser* carlChat = carlPanel.findChild<QTextBrowser*>("peersChat");
    CHECK(carlChat->toPlainText().contains("between us"), "Carl's chat shows: %s", qPrintable(carlChat->toPlainText()));
    CHECK(room.carl->sayTo(room.carlRoom, benId, "got it"), "Carl couldn't answer");
    CHECK(QTest::qWaitFor([&] { return hasText(room.ben->chat(room.benRoom, carlAtBen.id), "got it"); }),
          "Ben didn't get the answer");
    QTextBrowser* benChat = benPanel.findChild<QTextBrowser*>("peersChat");
    CHECK(benChat->toPlainText().contains("got it"), "Ben's open tab doesn't show the answer");

    // An image shared with one person goes in the private conversation too, not the room's.
    QImage picture(32, 16, QImage::Format_RGBA8888);
    picture.fill(Qt::blue);
    PeersController::ShareRequest request;
    request.room = room.benRoom;
    request.to = room.carlRoom->me().id;
    request.caption = "just this frame";
    request.preview = picture;
    request.previewName = "frame.jpg";
    QString why;
    CHECK(room.ben->shareImage(request, &why), "Ben couldn't share an image with Carl: %s", qPrintable(why));
    const auto hasImage = [](const QList<PeersController::ChatLine>& lines) {
        return std::any_of(lines.begin(), lines.end(),
                           [](const auto& line) { return line.image && line.text == "just this frame"; });
    };
    CHECK(hasImage(room.ben->chat(room.benRoom, carlAtBen.id)), "Ben's image to Carl isn't in their conversation");
    CHECK(QTest::qWaitFor([&] { return hasImage(room.carl->chat(room.carlRoom, benId)); }),
          "Carl didn't get the image in their conversation");
    QTest::qWait(200);
    CHECK(!hasImage(room.carl->chat(room.carlRoom)) && !hasImage(room.anna->chat(room.annaRoom)) &&
              !hasImage(room.ben->chat(room.benRoom)),
          "the image to Carl showed in the room's chat");

    // Ben leaves: Carl's tab stays, says so, and can't be written in.
    room.benRoom->close();
    CHECK(QTest::qWaitFor([&] { return hasText(room.carl->chat(room.carlRoom, benId), "Ben left the room"); }),
          "Carl's conversation doesn't say Ben left");
    CHECK(QTest::qWaitFor([&] { return !carlPanel.findChild<QPlainTextEdit*>("peersSay")->isEnabled(); }),
          "Carl can still write to Ben");
    CHECK(!room.carl->sayTo(room.carlRoom, benId, "hello?"), "a private message went to someone who left");
    // Closing the tab goes back to the room's chat.
    Q_EMIT carlTabs->tabCloseRequested(1);
    CHECK(carlPanel.currentConversation().isEmpty() && carlTabs->isHidden(), "closing the tab didn't go back to the room");
}

// Log messages shared from the Log panel (docs/done/PEERS.md §10.1): to everyone, or privately.
USDCC_TEST(peers_share_log) {
    TestSettings settings;
    PeersController::defineSettings();
    ThreeInARoom room;
    CHECK(room.start(), "the three didn't get into the room");
    if (!room.benRoom) {
        return;
    }
    PeersSidePanel benPanel(room.ben.get());
    benPanel.show();
    benPanel.showRoom(room.benRoom);
    const QDateTime when = QDateTime::currentDateTime();
    const QList<PeersController::SharedLogRecord> three{
        {when, "info", "usdcc", "usdcc.stage", "Opened shot.usda", {}},
        {when, "warning", "usd", "TF_DIAGNOSTIC_WARNING_TYPE", "Unresolved reference </Lamp>", "at layer.usda:12"},
        {when, "error", "qt", "default", "<b>not html</b>", {}}};

    // To everyone: in the room's chat, at each end, as the Log panel shows them.
    CHECK(room.anna->shareLog(room.annaRoom, {}, three), "Anna couldn't share");
    const auto lastRecords = [](const QList<PeersController::ChatLine>& lines) {
        return lines.isEmpty() ? QList<PeersController::SharedLogRecord>() : lines.last().records;
    };
    CHECK(QTest::qWaitFor([&] { return lastRecords(room.ben->chat(room.benRoom)).size() == 3; }), "Ben didn't get them");
    const auto got = lastRecords(room.ben->chat(room.benRoom));
    CHECK(got.size() == 3 && got[1].level == "warning" && got[1].details == "at layer.usda:12" &&
              got[2].text == "<b>not html</b>",
          "the records changed on the way");
    QTextBrowser* benChat = benPanel.findChild<QTextBrowser*>("peersChat");
    const QString shown = benChat->toPlainText();
    CHECK(shown.contains("shared 3 log messages") && shown.contains("WARNING") && shown.contains("Unresolved reference </Lamp>") &&
              shown.contains("<b>not html</b>") && shown.contains("at layer.usda:12"),
          "Ben's chat shows: %s", qPrintable(shown));
    CHECK(QTest::qWaitFor([&] { return lastRecords(room.carl->chat(room.carlRoom)).size() == 3; }), "Carl didn't get them");

    // Privately to Ben: only in their conversation.
    const PeerId benId = room.benRoom->me().id;
    const PeerId annaId = room.annaRoom->me().id;
    CHECK(room.anna->shareLog(room.annaRoom, benId, three.mid(1, 1)), "Anna couldn't share with Ben");
    CHECK(QTest::qWaitFor([&] { return lastRecords(room.ben->chat(room.benRoom, annaId)).size() == 1; }),
          "Ben didn't get the private share");
    CHECK(lastRecords(room.anna->chat(room.annaRoom, benId)).size() == 1, "Anna's own private share isn't shown to her");
    QTest::qWait(200);
    CHECK(room.carl->conversations(room.carlRoom).isEmpty() && lastRecords(room.carl->chat(room.carlRoom)).size() == 3,
          "Carl saw the private share");

    // The menu: each room, with everyone and each person; more than 50 says what goes.
    QList<PeersController::SharedLogRecord> many;
    for (int i = 0; i < 60; ++i) {
        many.append({when, "info", "usdcc", "test", QStringLiteral("line %1").arg(i), {}});
    }
    QMenu menu;
    room.anna->fillShareMenu(&menu, many);
    QStringList texts;
    for (QAction* action : menu.actions()) {
        texts.append(action->text());
        if (action->menu()) {
            for (QAction* inner : action->menu()->actions()) {
                texts.append("> " + inner->text());
            }
        }
    }
    CHECK(texts.contains("Shares the first 50 of 60") && texts.contains("Review") && texts.contains("> Everyone") &&
              texts.contains("> Ben (private)") && texts.contains("> Carl (private)") && !texts.contains("> Anna (private)"),
          "the menu is %s", qPrintable(texts.join(" | ")));
    CHECK(room.anna->shareLog(room.annaRoom, {}, many), "Anna couldn't share 60");
    CHECK(QTest::qWaitFor([&] { return lastRecords(room.ben->chat(room.benRoom)).size() == 50; }),
          "more than 50 went, or none");
    QTemporaryDir otherFolder;
    auto alone = makeController("Dora", otherFolder.path());
    QMenu empty;
    alone->fillShareMenu(&empty, three);
    CHECK(empty.actions().size() == 1 && !empty.actions()[0]->isEnabled(), "with no room, the menu offers something");
}

// Presence (docs/done/PEERS.md §10.1): active, away, do not disturb, and who is typing.
USDCC_TEST(peers_presence_and_typing) {
    TestSettings settings;
    PeersController::defineSettings();
    ThreeInARoom room;
    CHECK(room.start(), "the three didn't get into the room");
    if (!room.benRoom) {
        return;
    }
    PeersSidePanel annaPanel(room.anna.get());
    annaPanel.show();
    annaPanel.showRoom(room.annaRoom);
    const Peer benAtAnna = room.at(room.annaRoom, room.benRoom);
    CHECK(room.anna->statusOf(room.annaRoom, benAtAnna) == PeersController::Status::Active, "Ben doesn't start active");

    room.ben->setDoNotDisturb(true);
    CHECK(room.ben->status() == PeersController::Status::DoNotDisturb, "Ben's own status isn't do not disturb");
    CHECK(QTest::qWaitFor([&] {
              return room.anna->statusOf(room.annaRoom, benAtAnna) == PeersController::Status::DoNotDisturb;
          }),
          "Anna doesn't see Ben's do not disturb");
    QListWidget* people = annaPanel.findChild<QListWidget*>("peersPeople");
    bool tipSays = false;
    for (int i = 0; i < people->count(); ++i) {
        tipSays = tipSays || (people->item(i)->text().startsWith("Ben") &&
                              people->item(i)->toolTip().startsWith("do not disturb"));
    }
    CHECK(tipSays, "the people list doesn't say Ben doesn't want to be disturbed");
    room.ben->setDoNotDisturb(false);
    room.carl->setAway(true);
    const Peer carlAtAnna = room.at(room.annaRoom, room.carlRoom);
    CHECK(QTest::qWaitFor([&] {
              return room.anna->statusOf(room.annaRoom, carlAtAnna) == PeersController::Status::Away &&
                     room.anna->statusOf(room.annaRoom, benAtAnna) == PeersController::Status::Active;
          }),
          "Anna doesn't see Carl away and Ben back");

    // Typing in the room: Anna's panel says so, and stops saying it.
    QLabel* typing = annaPanel.findChild<QLabel*>("peersTyping");
    room.ben->typing(room.benRoom, {});
    CHECK(QTest::qWaitFor([&] { return typing->text() == QStringLiteral("Ben is typing…"); }), "Anna's panel says '%s'",
          qPrintable(typing->text()));
    room.ben->stoppedTyping(room.benRoom, {});
    CHECK(QTest::qWaitFor([&] { return typing->text().isEmpty(); }), "Ben stopped, but Anna still sees him typing");
    QTest::qWait(2100);  // "Typing" is said at most every 2 s
    room.ben->typing(room.benRoom, {});
    CHECK(QTest::qWaitFor([&] { return !typing->text().isEmpty(); }), "Ben typing again didn't show");
    CHECK(QTest::qWaitFor([&] { return typing->text().isEmpty(); }, 8000), "typing didn't clear by itself");

    // Typing privately: only the one it is for sees it.
    const PeerId carlId = room.carlRoom->me().id;
    const PeerId benId = room.benRoom->me().id;
    room.ben->typing(room.benRoom, carlId);
    CHECK(QTest::qWaitFor([&] { return room.carl->typingIn(room.carlRoom, benId).size() == 1; }),
          "Carl doesn't see Ben typing to him");
    QTest::qWait(200);
    CHECK(room.anna->typingIn(room.annaRoom, {}).isEmpty() && room.anna->typingIn(room.annaRoom, benId).isEmpty() &&
              room.carl->typingIn(room.carlRoom, {}).isEmpty(),
          "Ben's private typing showed elsewhere");
}

// Shared images (docs/done/PEERS.md §10.1): nothing comes before the receiver accepts; a declined
// one never comes; a file that isn't the image its name says is removed; an image no
// longer shared can't be fetched; "never" turns them off.
USDCC_TEST(peers_shared_images_ask_first) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    auto ben = makeController("Ben", folder.path());
    ben->clearReceivedImages();
    PeersSidePanel benPanel(ben.get());
    QString error;
    Room* room = anna->host({"Dailies", Admission::Open, {}, false}, &error);
    CHECK(room, "Anna couldn't host: %s", qPrintable(error));
    if (!room) {
        return;
    }
    Room* benRoom = ben->joinLinkOrAddress(room->link(), {}, &error);
    CHECK(benRoom, "Ben couldn't join: %s", qPrintable(error));
    if (!benRoom) {
        return;
    }
    CHECK(QTest::qWaitFor([&] { return benRoom->state() == Room::State::Open && room->peers().size() == 2; }, 10000),
          "Ben is in");
    benPanel.showRoom(benRoom);

    QTemporaryDir files;
    QImage picture(64, 32, QImage::Format_RGBA8888);
    picture.fill(Qt::red);
    const QString original = files.filePath("shot.0001.png");
    picture.save(original);
    // Each share its own picture: the same file twice is the same bundle, already here.
    int shared = 0;
    const auto share = [&](const QString& caption, QString file, const PeerId& to = {}) -> QString {
        ++shared;
        QImage own = picture;
        own.fill(QColor::fromHsv((shared * 50) % 360, 200, 200));
        if (file == original) {
            file = files.filePath(QStringLiteral("shot.%1.png").arg(shared, 4, 10, QLatin1Char('0')));
            own.save(file);
        }
        PeersController::ShareRequest request;
        request.room = room;
        request.to = to;
        request.caption = caption;
        request.preview = own;
        request.previewName = QFileInfo(file).completeBaseName() + ".jpg";
        request.original = file;
        QString why;
        CHECK(anna->shareImage(request, &why), "Anna couldn't share: %s", qPrintable(why));
        // Ben's line for it, by its caption.
        QString preview;
        (void)QTest::qWaitFor([&] {
            for (const PeersController::ChatLine& line : ben->chat(benRoom)) {
                if (line.image && line.text == caption) {
                    preview = line.image->preview;
                }
            }
            return !preview.isEmpty();
        },
                              10000);
        CHECK(!preview.isEmpty(), "Ben's chat has %s", qPrintable(caption));
        return preview;
    };
    const auto originalOf = [&](const QString& preview) {
        for (const PeersController::ChatLine& line : ben->chat(benRoom)) {
            if (line.image && line.image->preview == preview) {
                return line.image->original;
            }
        }
        return QString();
    };
    using State = PeersController::ImageFile::State;

    // Asked first: nothing comes by itself.
    const QString first = share("Look at this", original);
    if (first.isEmpty()) {
        return;
    }
    QTest::qWait(500);
    CHECK(ben->imageFile(first).state == State::Missing && ben->imageFile(originalOf(first)).state == State::Missing,
          "nothing downloaded before Accept");
    QTextBrowser* benChat = benPanel.findChild<QTextBrowser*>("peersChat");
    CHECK(benChat->toHtml().contains("accept:" + first) && benChat->toHtml().contains("decline:" + first),
          "Ben's chat asks: %s", qPrintable(benChat->toPlainText()));
    Q_EMIT benChat->anchorClicked(QUrl("accept:" + first));
    CHECK(QTest::qWaitFor([&] {
              return ben->imageFile(first).state == State::Done && ben->imageFile(originalOf(first)).state == State::Done;
          },
                          10000),
          "accepted: the preview and the original came (%d, %d)", int(ben->imageFile(first).state), int(ben->imageFile(originalOf(first)).state));
    CHECK(QImage(ben->imageFile(originalOf(first)).path).size() == QSize(64, 32), "the original as it was sent");
    CHECK(QTest::qWaitFor([&] { return benChat->toHtml().contains("open:" + originalOf(first)); }), "with Open");

    // Declined: never comes.
    const QString second = share("Another", original);
    Q_EMIT benChat->anchorClicked(QUrl("decline:" + second));
    ben->acceptImage(benRoom, second, false);  // Accept after Decline is a new answer...
    CHECK(QTest::qWaitFor([&] { return ben->imageFile(second).state == State::Done; }, 10000), "...which counts");
    CHECK(ben->imageFile(originalOf(second)).state == State::Missing, "Preview Only: the original stays where it is");

    // Not what its name says: removed when it arrives.
    const QString fake = files.filePath("evil.0001.png");
    {
        QFile file(fake);
        CHECK(file.open(QIODevice::WriteOnly), "the test's file opens");
        file.write("MZ this is not a picture");
    }
    const QString third = share("Totally a picture", fake);
    ben->acceptImage(benRoom, third, true);
    CHECK(QTest::qWaitFor([&] { return ben->imageFile(originalOf(third)).state == State::Failed; }, 10000),
          "a file that isn't an image fails");
    CHECK(ben->imageFile(originalOf(third)).error.contains("Not an image"), "saying why: %s",
          qPrintable(ben->imageFile(originalOf(third)).error));

    // No longer shared: can't be fetched.
    const QString fourth = share("Taken back", original);
    anna->stopSharing(fourth);
    ben->acceptImage(benRoom, fourth, false);
    CHECK(QTest::qWaitFor([&] { return ben->imageFile(fourth).state == State::Failed; }, 10000), "a preview taken back fails");

    // Off: nothing is asked, and nothing comes.
    usdcc::core::Settings::instance().setValue(PeersController::acceptImagesKey, std::string("never"));
    const QString fifth = share("While off", original);
    ben->acceptImage(benRoom, fifth, true);
    QTest::qWait(500);
    CHECK(ben->imageFile(fifth).state == State::Missing, "off: not downloaded");
    ben->clearReceivedImages();
}

// Notifications (docs/done/PEERS.md §10.2): a toast naming the room and the sender, the same id
// replacing the one that is up, actions from a fixed list, and a line in the room's chat.
USDCC_TEST(peers_notifications) {
    TestSettings settings;
    PeersController::defineSettings();
    usdcc::ui::MainWindow annaWindow;
    usdcc::ui::MainWindow benWindow;
    for (usdcc::ui::MainWindow* window : {&annaWindow, &benWindow}) {
        window->resize(1000, 700);
        window->show();
    }
    QTest::qWait(50);
    QTemporaryDir folder;
    QStringList selected;
    auto controllerFor = [&](const QString& name, usdcc::ui::MainWindow* window) {
        Peers::Options options;
        options.profile.name = name;
        options.roomsFolder = folder.path();
        options.network = std::make_unique<FakeNetworkDiscovery>(QStringLiteral("notify test"));
        PeersController::Hooks hooks;
        hooks.selectPrims = [&selected](const QStringList& paths) { selected += paths; };
        return std::make_unique<PeersController>(std::make_unique<Peers>(std::move(options)), window, hooks);
    };
    auto anna = controllerFor(QStringLiteral("Anna"), &annaWindow);
    auto ben = controllerFor(QStringLiteral("Ben"), &benWindow);
    QString error;
    Room* room = anna->host({"Dailies", Admission::Invited, {}, false}, &error);
    CHECK(room, "couldn't host: %s", qPrintable(error));
    if (!room) return;
    Room* joined = ben->joinLinkOrAddress(room->link(), {}, &error);
    CHECK(joined && QTest::qWaitFor([&] { return joined->peers().size() == 2; }, 5000), "Ben doesn't get in");
    if (!joined) return;
    benWindow.toasts()->dismissAll();
    QTest::qWait(50);
    auto benToasts = [&] {
        QStringList list;
        for (usdcc::ui::ToastWidget* toast : benWindow.toasts()->visibleToasts()) list << toast->title() + " | " + toast->body();
        return list;
    };

    // Parsing: only the fixed actions; anything else turns the notification down.
    CHECK(!PeersController::parseNotification({{"title", "x"}, {"actions", QJsonArray{QJsonObject{{"label", "Run"}, {"run", "rm"}}}}}),
          "an action to run something was taken");
    CHECK(!PeersController::parseNotification({{"title", "x"}, {"actions", QJsonArray{QJsonObject{{"label", "Go"}, {"open", "javascript:x"}}}}}),
          "a javascript: URL was taken");
    CHECK(!PeersController::parseNotification({{"title", ""}}) && !PeersController::parseNotification({{"title", "x"}, {"kind", "loud"}}),
          "a notification without a title, or of no kind, was taken");

    PeersController::Notification progress;
    progress.id = QStringLiteral("farm/8812");
    progress.kind = usdcc::core::ToastKind::Info;
    progress.title = QStringLiteral("Rendering shot_012");
    progress.body = QStringLiteral("10 of 240 frames");
    progress.actions = {{PeersController::NotificationAction::Kind::Select, QStringLiteral("Select"), {}, {"/World/hero"}}};
    anna->notify(room, progress, joined->me().id);
    CHECK(QTest::qWaitFor([&] { return benToasts().size() == 1; }, 5000), "Ben has no toast");
    CHECK(benToasts().value(0) == "Rendering shot_012 | 10 of 240 frames\nDailies · Anna", "Ben's toast: %s",
          qPrintable(benToasts().join(" ; ")));
    progress.body = QStringLiteral("240 of 240 frames");
    progress.kind = usdcc::core::ToastKind::Success;
    anna->notify(room, progress, joined->me().id);
    CHECK(QTest::qWaitFor([&] { return benToasts().value(0).contains("240 of 240"); }, 5000), "the toast wasn't replaced");
    QTest::qWait(400);  // The replaced one fades out
    CHECK(benToasts().size() == 1, "the same id stacked another toast: %s", qPrintable(benToasts().join(" ; ")));

    const QList<PeersController::ChatLine> kept = ben->notifications(joined);
    CHECK(kept.size() == 2 && kept.last().notification && kept.last().notification->actions.size() == 1 &&
              kept.last().from.name == "Anna",
          "Ben's room keeps %lld notifications", qlonglong(kept.size()));
    if (!kept.isEmpty() && kept.last().notification) {
        ben->runAction(kept.last().notification->actions.first());
        CHECK(selected == QStringList{"/World/hero"}, "Select selected %s", qPrintable(selected.join(", ")));
    }
    // A raw message with an action that isn't on the list: no toast, nothing kept.
    benWindow.toasts()->dismissAll();
    QTest::qWait(400);
    room->channel("notify")->send("notify", {{"title", "Run me"}, {"actions", QJsonArray{QJsonObject{{"label", "Go"}, {"run", "x"}}}}});
    QTest::qWait(300);
    CHECK(benToasts().isEmpty() && ben->notifications(joined).size() == 2, "a notification with a \"run\" action showed");
    // Muted: kept, no toast.
    ben->setMuted(joined, true);
    PeersController::Notification lunch;
    lunch.title = QStringLiteral("Lunch");
    anna->notify(room, lunch);
    CHECK(QTest::qWaitFor([&] { return ben->notifications(joined).size() == 3; }, 5000), "Ben didn't keep Lunch");
    QTest::qWait(100);
    CHECK(benToasts().isEmpty(), "a muted room showed a toast");
}

// Rooms joined at start (docs/done/PEERS.md §5.3): joined from the setting, joined again when
// lost, and not when the user left.
USDCC_TEST(peers_rooms_joined_at_start) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    auto ben = makeController("Ben", folder.path());
    QString error;
    Room* room = anna->host({"Studio", Admission::Invited, {}, false}, &error);
    CHECK(room, "couldn't host: %s", qPrintable(error));
    if (!room) return;
    // Why each of Ben's rooms closed, for when joining again fails.
    QStringList benClosed;
    QObject::connect(ben->peers(), &Peers::roomAdded, ben.get(), [&benClosed](Room* added) {
        QObject::connect(added, &Room::closed, added, [&benClosed](const QString& reason) { benClosed.append(reason); });
    });
    usdcc::core::Settings::instance().setValue(PeersController::startRoomsKey,
                                               (QStringLiteral("not-a-link ") + room->link()).toStdString());
    CHECK(ben->startLinks() == QStringList{room->link()}, "the start links are %s", qPrintable(ben->startLinks().join(" ")));
    ben->joinStartRooms();
    auto benRoom = [&]() -> Room* { return ben->chatRooms().isEmpty() ? nullptr : ben->chatRooms().first(); };
    CHECK(QTest::qWaitFor([&] { return benRoom() && benRoom()->state() == Room::State::Open; }, 5000),
          "Ben didn't join at start");
    if (!benRoom()) return;
    CHECK(ben->joinsAtStart(benRoom()), "Ben's room doesn't say it is joined at start");

    // Removed by the host: joined again after a while.
    const PeerId benId = benRoom()->me().id;
    room->remove(benId, QStringLiteral("Testing"));
    // Tried again after 5 s, and 10 s after that if the first try fails.
    CHECK(QTest::qWaitFor([&] { return benRoom() && benRoom()->state() == Room::State::Open && room->peers().size() == 2; },
                          25000),
          "Ben wasn't joined again: his room is %s, the host has %lld peers; his rooms closed with: %s",
          benRoom() ? qPrintable(QString::number(int(benRoom()->state()))) : "gone", qlonglong(room->peers().size()),
          qPrintable(benClosed.join(" ; ")));
    if (!benRoom() || benRoom()->state() != Room::State::Open) {
        return;
    }

    // Left by Ben: not joined again; and taken off the list from the room's menu.
    QPointer<Room> left = benRoom();
    ben->setJoinsAtStart(left, false);
    CHECK(ben->startLinks().isEmpty(), "the link is still listed");
    ben->setJoinsAtStart(left, true);
    CHECK(ben->startLinks() == QStringList{room->link()}, "the link wasn't added back");
    left->close();
    QTest::qWait(6500);
    CHECK(ben->chatRooms().isEmpty(), "Ben joined again after leaving");
}

// A controller destroyed while it has rooms open (as at quit): its Peers closes them, and
// what the rooms say as they close must not reach the controller, whose members are gone by
// then. A room joined at start wrote into the destroyed list of them (a use-after-free that
// only Guard Malloc or ASan shows on macOS).
USDCC_TEST(peers_controller_destroyed_with_rooms_open) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    auto ben = makeController("Ben", folder.path());
    QString error;
    Room* room = anna->host({"Studio", Admission::Invited, {}, false}, &error);
    CHECK(room, "couldn't host: %s", qPrintable(error));
    if (!room) return;
    usdcc::core::Settings::instance().setValue(PeersController::startRoomsKey, room->link().toStdString());
    ben->joinStartRooms();
    CHECK(QTest::qWaitFor([&] { return room->peers().size() == 2; }, 5000), "Ben didn't join at start");
    QPointer<Room> benRoom = ben->chatRooms().isEmpty() ? nullptr : ben->chatRooms().first();
    CHECK(benRoom, "Ben has no room");
    ben.reset();
    CHECK(!benRoom, "Ben's room outlived his controller");
    // The host's controller goes the same way, with its own room open.
    anna.reset();
}

// Send to… (docs/done/PEERS.md §10.3): the receiver is offered an item, and nothing comes before
// its yes; files nobody announced are turned down; to everyone, each gets their own.
USDCC_TEST(peers_send_to) {
    TestSettings settings;
    PeersController::defineSettings();
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    auto ben = makeController("Ben", folder.path());
    auto carl = makeController("Carl", folder.path());
    QString error;
    Room* room = anna->host({"Review", Admission::Invited, {}, false}, &error);
    CHECK(room, "couldn't host: %s", qPrintable(error));
    if (!room) return;
    Room* benRoom = ben->joinLinkOrAddress(room->link(), {}, &error);
    Room* carlRoom = carl->joinLinkOrAddress(room->link(), {}, &error);
    CHECK(QTest::qWaitFor([&] { return room->peers().size() == 3 && benRoom->peers().size() == 3; }, 5000),
          "they didn't all join");

    QList<PeersController::ReceivedItem> benOpened, carlOpened;
    QStringList benOffered;
    for (auto [controller, opened] : {std::pair{ben.get(), &benOpened}, std::pair{carl.get(), &carlOpened}}) {
        controller->registerReceiver("test-file", "Open", [opened](const PeersController::ReceivedItem& item) {
            opened->append(item);
        });
        controller->registerReceiver("camera", "Look Through", [opened](const PeersController::ReceivedItem& item) {
            opened->append(item);
        });
    }
    QObject::connect(ben.get(), &PeersController::itemOffered, ben.get(),
                     [&](const PeersController::ReceivedItem& item) { benOffered.append(item.title); });
    QStringList sent;
    QObject::connect(anna.get(), &PeersController::itemSent, anna.get(),
                     [&](const QString& title, const Peer& to, const QString& why) {
                         sent.append(to.name + ": " + title + (why.isEmpty() ? QString() : " (" + why + ")"));
                     });

    // A file, to Ben alone: offered, and nothing arrives before Accept.
    const QString outbox = PeersController::newOutboxFolder();
    QFile file(outbox + "/shot.usda");
    CHECK(file.open(QIODevice::WriteOnly) && file.write("#usda 1.0\n") > 0, "couldn't write the file");
    file.close();
    const PeersController::SendItem shot{"test-file", "shot.usda", {{"open", "shot.usda"}}, outbox, {"shot.usda"}};
    CHECK(anna->send(room, benRoom->me().id, shot, &error), "couldn't send: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return ben->pendingItems().size() == 1; }, 5000), "Ben wasn't offered it");
    QTest::qWait(300);
    CHECK(benOpened.isEmpty() && carl->pendingItems().isEmpty() && benOffered == QStringList{"shot.usda"},
          "something arrived before Accept, or Carl was offered it");
    const PeersController::ReceivedItem offer = ben->pendingItems().value(0);
    CHECK(offer.from.name == "Anna" && offer.bytes == 10 && offer.fileCount == 1, "the offer: %s, %lld bytes",
          qPrintable(offer.from.name), qlonglong(offer.bytes));
    ben->acceptItem(offer.id);
    CHECK(QTest::qWaitFor([&] { return benOpened.size() == 1; }, 5000), "it didn't arrive after Accept");
    if (!benOpened.isEmpty()) {
        QFile arrived(QDir(benOpened.first().directory).filePath("shot.usda"));
        CHECK(arrived.open(QIODevice::ReadOnly) && arrived.readAll() == "#usda 1.0\n", "the file isn't what was sent");
    }
    CHECK(QTest::qWaitFor([&] { return sent == QStringList{"Ben: shot.usda"}; }, 5000), "the sender heard %s",
          qPrintable(sent.join(" | ")));

    // To everyone, declined by Ben, taken by Carl.
    sent.clear();
    QFile second(outbox + "/other.usda");
    CHECK(second.open(QIODevice::WriteOnly) && second.write("#usda 1.0\n# other\n") > 0, "couldn't write");
    second.close();
    CHECK(anna->send(room, {}, {"test-file", "other.usda", {{"open", "other.usda"}}, outbox, {"other.usda"}}, &error),
          "couldn't send to everyone: %s", qPrintable(error));
    CHECK(QTest::qWaitFor([&] { return ben->pendingItems().size() == 1 && carl->pendingItems().size() == 1; }, 5000),
          "not everyone was offered it");
    ben->declineItem(ben->pendingItems().value(0).id);
    carl->acceptItem(carl->pendingItems().value(0).id);
    CHECK(QTest::qWaitFor([&] { return carlOpened.size() == 1 && sent.size() == 2; }, 5000), "the sender heard %s",
          qPrintable(sent.join(" | ")));
    CHECK(sent.contains("Carl: other.usda") && sent.contains("Ben: other.usda (Declined)") && benOpened.size() == 1,
          "the sender heard %s", qPrintable(sent.join(" | ")));

    // Values only (a camera): opened on Accept, with nothing to transfer.
    CHECK(anna->send(room, carlRoom->me().id, {"camera", "a viewport camera", {{"yaw", 30}}, {}, {}}, &error),
          "couldn't send a camera");
    CHECK(QTest::qWaitFor([&] { return carl->pendingItems().size() == 1; }, 5000), "Carl wasn't offered the camera");
    carl->acceptItem(carl->pendingItems().value(0).id);
    CHECK(carlOpened.size() == 2 && carlOpened.last().data.value("yaw").toInt() == 30, "the camera didn't open");

    // A kind Ben can't open is turned down: not even offered.
    CHECK(anna->send(room, benRoom->me().id, {"unknown-kind", "a mystery", {}, {}, {}}, &error), "couldn't send");
    QTest::qWait(300);
    CHECK(ben->pendingItems().isEmpty(), "Ben was offered a kind nobody here opens");

    // Files no item announced: the inbox turns them down.
    QString reason;
    QString manifestError;
    const std::optional<TransferManifest> manifest = TransferManifest::fromFiles(outbox, {"shot.usda"}, &manifestError);
    Transfer* sneaky = manifest ? Transfer::send(room, "send-files", benRoom->me().id, *manifest, {}, nullptr, &error)
                                : nullptr;
    CHECK(sneaky, "couldn't offer: %s", qPrintable(error));
    if (sneaky) {
        QObject::connect(sneaky, &Transfer::failed, sneaky, [&](const QString& r) { reason = r; });
        CHECK(QTest::qWaitFor([&] { return !reason.isEmpty(); }, 5000) && reason == "Declined",
              "unannounced files: \"%s\"", qPrintable(reason));
        delete sneaky;
    }
}

// Settings > Peers > Test Relays (docs/done/PEERS.md §14.6), with the one relay of the two settings
// there were for it: asks it, and its status says what came of it. The relay itself is
// peers_relay_check's (peers_python_test.cpp); here, what needs none.
USDCC_TEST(peers_test_relay_setting) {
    TestSettings settings;
    PeersController::defineSettings();
    auto& registry = usdcc::core::Settings::instance();
    using Kind = usdcc::core::SettingDefinition::Status::Kind;
    // Under Edit Relays..., before there is a controller: two buttons that do nothing yet.
    std::vector<std::string> keys;
    for (const auto* definition : registry.definitions("Peers")) keys.push_back(definition->key);
    const auto edit = std::find(keys.begin(), keys.end(), PeersController::editRelaysKey);
    CHECK(edit != keys.end() && edit + 1 != keys.end() && *(edit + 1) == PeersController::testRelayKey,
          "Test Relays isn't under Edit Relays...");
    CHECK(!registry.definition(PeersController::testRelayKey)->action &&
              !registry.definition(PeersController::editRelaysKey)->action,
          "the relays' buttons do something without a controller");

    QTemporaryDir folder;
    int announced = 0;
    const auto connection = registry.statusChanged.connect([&](const std::string& key) {
        if (key == PeersController::testRelayKey) ++announced;
    });
    {
        auto anna = makeController("Anna", folder.path());
        const auto* test = registry.definition(PeersController::testRelayKey);
        CHECK(test && test->action && test->status && test->status().text.empty(), "Test Relay with a controller");
        if (!test || !test->action || !test->status) return;
        const auto status = [&] { return registry.definition(PeersController::testRelayKey)->status(); };

        // No relay in the settings.
        registry.definition(PeersController::testRelayKey)->action();
        CHECK(status().kind == Kind::Problem && status().text.find("No relay") == 0 && announced == 1 &&
                  anna->relayState() == PeersController::RelayState::Failed,
              "testing no relay: \"%s\"", status().text.c_str());

        // Something that isn't a relay's URL: said once the check has run.
        registry.setValue(PeersController::relayUrlKey, std::string("http://relay.example"));
        CHECK(status().text.empty() && anna->relayState() == PeersController::RelayState::Unknown,
              "a new URL keeps the old answer: \"%s\"", status().text.c_str());
        registry.definition(PeersController::testRelayKey)->action();
        CHECK(status().kind == Kind::Note && anna->relayState() == PeersController::RelayState::Asking,
              "not asking: \"%s\"", status().text.c_str());
        CHECK(QTest::qWaitFor([&] { return anna->relayState() == PeersController::RelayState::Failed; }, 5000) &&
                  status().kind == Kind::Problem && status().text.find("ws://") != std::string::npos,
              "a URL that isn't a relay's: \"%s\"", status().text.c_str());

        // Nothing listens there.
        QTcpServer gone;
        CHECK(gone.listen(QHostAddress::LocalHost), "no port for the test");
        const int port = gone.serverPort();
        gone.close();
        registry.setValue(PeersController::relayUrlKey, "ws://127.0.0.1:" + std::to_string(port));
        registry.definition(PeersController::testRelayKey)->action();
        CHECK(QTest::qWaitFor([&] { return anna->relayState() == PeersController::RelayState::Failed; }, 10000) &&
                  status().text.find("Couldn't reach the relay") == 0,
              "a relay that isn't there: \"%s\"", status().text.c_str());

        // A second test while one runs replaces it: one answer.
        const int before = announced;
        registry.definition(PeersController::testRelayKey)->action();
        registry.definition(PeersController::testRelayKey)->action();
        CHECK(QTest::qWaitFor([&] { return anna->relayState() == PeersController::RelayState::Failed; }, 10000),
              "two tests at once never answered");
        QTest::qWait(100);
        CHECK(announced == before + 3, "two tests at once announced %d times", announced - before);

        // The relay taken out of the settings: nothing to say.
        registry.setValue(PeersController::relayUrlKey, std::string());
        CHECK(status().text.empty(), "no relay, but \"%s\"", status().text.c_str());
    }
    // The settings outlive the controller: the button does nothing then, and says nothing.
    const auto* after = registry.definition(PeersController::testRelayKey);
    CHECK(after && after->status && after->status().text.empty(), "a status without its controller");
    if (after && after->action) after->action();
}

namespace {

using usdcc::ui::PeerRelay;
using usdcc::ui::peerRelays;
using usdcc::ui::setPeerRelays;

PeerRelay relayOf(const QString& name, const QString& url, const QString& token = {}) {
    PeerRelay relay;
    relay.name = name;
    relay.url = url;
    relay.token = token;
    return relay;
}

std::string relayText(const char* key) {
    return usdcc::core::Settings::instance().get<std::string>(key);
}

// What a studio config gives is kept by the registry, which outlives a test.
struct ManagedSettings {
    ~ManagedSettings() { usdcc::core::Settings::instance().setManaged({}, {}); }
};

// A relay's host side (docs/PEERS_PROTOCOL.md §11), enough for a check and for a hosted room: it
// gives a room id, or closes when it `refuses`. What each host asked it is kept.
struct FakeRelay {
    QWebSocketServer server{QStringLiteral("relay"), QWebSocketServer::NonSecureMode};
    QStringList paths;
    QStringList tokens;  // The Authorization of each
    bool refuses = false;

    FakeRelay() {
        server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server, &QWebSocketServer::newConnection, &server, [this] {
            QWebSocket* socket = server.nextPendingConnection();
            paths.append(socket->requestUrl().path());
            tokens.append(QString::fromLatin1(socket->request().rawHeader("Authorization")));
            if (refuses) {
                socket->close(QWebSocketProtocol::CloseCodePolicyViolated, QStringLiteral("No more rooms"));
            } else {
                socket->sendTextMessage(QStringLiteral(R"({"room": "abcdef2345"})"));
            }
        });
    }
    QString url() const { return QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort()); }
};

// Runs `drive` on the modal dialog that opens next, and closes it if `drive` left it open.
void onNextDialog(std::function<void(QDialog*)> drive) {
    auto* poll = new QTimer(qApp);
    poll->setInterval(5);
    QObject::connect(poll, &QTimer::timeout, qApp, [poll, drive] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        poll->stop();
        poll->deleteLater();
        drive(dialog);
        if (dialog->isVisible()) dialog->reject();
    });
    poll->start();
}

}  // namespace

// The relays of Settings > Peers (docs/done/PEERS.md §14.6, peer_relays.h): the one of the two
// settings there were, which is the first without anything being done, and the list after it.
USDCC_TEST(peers_relays_list) {
    TestSettings settings;
    PeersController::defineSettings();
    auto& registry = usdcc::core::Settings::instance();
    QString error;
    CHECK(peerRelays().isEmpty() && !usdcc::ui::peerRelayFor({}, &error) && error.contains("no relay"),
          "relays before any is set: \"%s\"", qPrintable(error));
    for (const char* key : {PeersController::relayUrlKey, PeersController::relayTokenKey, PeersController::relayNameKey,
                            PeersController::relaysKey}) {
        CHECK(registry.definition(key) && registry.definition(key)->hidden, "%s has a row in Settings", key);
    }

    // What Peers/relays takes.
    CHECK(!registry.setValue(PeersController::relaysKey, std::string("wss://relay.example")), "a URL as the list");
    CHECK(!registry.setValue(PeersController::relaysKey, std::string(R"([{"name": "A"}])")), "a relay without a URL");
    CHECK(!registry.setValue(PeersController::relaysKey,
                             std::string(R"([{"name": "A", "url": "ws://a"}, {"name": "a", "url": "ws://b"}])")),
          "two relays of one name");
    CHECK(registry.setValue(PeersController::relaysKey,
                            std::string(R"([{"name": "Home", "url": "ws://home.example", "note": "mine"}])")) &&
              peerRelays().size() == 1 && peerRelays().first().name == "Home" && !peerRelays().first().legacy,
          "a list of one");
    CHECK(registry.setValue(PeersController::relaysKey, std::string()) && peerRelays().isEmpty(), "and none again");

    // The relay there was before there were several: the first, named after its host.
    registry.setValue(PeersController::relayUrlKey, std::string(" wss://relay.a.example:8443 "));
    registry.setValue(PeersController::relayTokenKey, std::string("token-a"));
    QList<PeerRelay> relays = peerRelays();
    CHECK(relays.size() == 1 && relays.first().legacy && relays.first().name == "relay.a.example:8443" &&
              relays.first().url == "wss://relay.a.example:8443" && relays.first().token == "token-a" &&
              relays.first().setBy.isEmpty() && relays.first().usable(),
          "the old settings' relay: %lld, \"%s\"", qlonglong(relays.size()),
          qPrintable(relays.value(0).name));
    const auto first = usdcc::ui::peerRelayFor({});
    CHECK(first && first->token == "token-a", "no name isn't the first relay");

    // Another after it: in the list, with what its entry had besides.
    registry.setValue(PeersController::relaysKey,
                      std::string(R"([{"name": "Home", "url": "ws://home.example", "note": "mine"}])"));
    relays = peerRelays();
    relays[1].token = QStringLiteral("token-home");
    relays.append(relayOf("Other", "ws://other.example"));
    CHECK(setPeerRelays(relays).isEmpty(), "storing three relays");
    relays = peerRelays();
    const std::string list = relayText(PeersController::relaysKey);
    CHECK(relays.size() == 3 && relays[1].name == "Home" && relays[1].token == "token-home" && relays[2].name == "Other" &&
              list.find("\"note\":\"mine\"") != std::string::npos && list.find("relay.a.example") == std::string::npos,
          "the list: %s", list.c_str());
    CHECK(relayText(PeersController::relayUrlKey) == " wss://relay.a.example:8443 " ||
              relayText(PeersController::relayUrlKey) == "wss://relay.a.example:8443",
          "the first relay left its settings: \"%s\"", relayText(PeersController::relayUrlKey).c_str());
    CHECK(relayText(PeersController::relayNameKey).empty(), "a name nobody gave is stored");
    const auto home = usdcc::ui::peerRelayFor(QStringLiteral(" home "));
    CHECK(home && home->url == "ws://home.example" && home->token == "token-home", "a relay by its name");
    CHECK(!usdcc::ui::peerRelayFor(QStringLiteral("Nobody"), &error) && error.contains("Nobody"),
          "a relay nobody has: \"%s\"", qPrintable(error));

    // A name for the first, and what isn't stored.
    relays[0].name = QStringLiteral("Studio A");
    CHECK(setPeerRelays(relays).isEmpty() && relayText(PeersController::relayNameKey) == "Studio A" &&
              peerRelays().first().name == "Studio A",
          "naming the first relay");
    relays[2].name = QStringLiteral("studio a");
    CHECK(setPeerRelays(relays).contains("named") && peerRelays()[2].name == "Other", "two relays of one name");
    relays[2].name = QStringLiteral("Other");
    relays[2].url.clear();
    CHECK(setPeerRelays(relays).contains("URL") && peerRelays().size() == 3, "a relay without a URL");
    relays[2].url = QStringLiteral("http://other.example");
    CHECK(setPeerRelays(relays).isEmpty() && !usdcc::ui::peerRelayFor(QStringLiteral("Other"), &error) &&
              error.contains("ws://"),
          "a relay whose URL isn't one: \"%s\"", qPrintable(error));

    // Without the first, its settings are empty and the next is the first.
    relays.removeFirst();
    CHECK(setPeerRelays(relays).isEmpty() && relayText(PeersController::relayUrlKey).empty() &&
              relayText(PeersController::relayTokenKey).empty() && relayText(PeersController::relayNameKey).empty(),
          "removing the first relay");
    relays = peerRelays();
    CHECK(relays.size() == 2 && relays.first().name == "Home" && !relays.first().legacy, "the list after it");

    // A host that is a name of the list already.
    registry.setValue(PeersController::relaysKey, std::string(R"([{"name": "relay.b.example", "url": "ws://x"}])"));
    registry.setValue(PeersController::relayUrlKey, std::string("wss://relay.b.example"));
    CHECK(peerRelays().first().name == "relay.b.example 2", "the first relay's name: \"%s\"",
          qPrintable(peerRelays().first().name));
}

// A studio config sets or locks the relay by the two settings it always had
// (docs/done/STUDIO_CONFIG.md §5): it is the first, under the studio's name, next to the user's
// own.
USDCC_TEST(peers_relays_of_a_studio) {
    TestSettings settings;
    PeersController::defineSettings();
    auto& registry = usdcc::core::Settings::instance();
    const ManagedSettings managed;
    using usdcc::core::SettingValue;
    registry.setValue(PeersController::relayTokenKey, std::string("my-token"));
    CHECK(setPeerRelays({relayOf("Home", "ws://home.example")}).isEmpty(), "the user's own relay");

    registry.setManaged({{PeersController::relayUrlKey, {SettingValue(std::string("wss://relay.studio.example")), "Studio A"}}},
                        {});
    QList<PeerRelay> relays = peerRelays();
    CHECK(relays.size() == 2 && relays[0].legacy && relays[0].name == "Studio A" && relays[0].setBy == "Studio A" &&
              relays[0].urlLocked && !relays[0].tokenLocked && relays[0].token == "my-token" && relays[1].name == "Home",
          "a studio's relay and the user's: %lld, \"%s\"", qlonglong(relays.size()), qPrintable(relays.value(0).name));
    QList<PeerRelay> edited = relays;
    edited[0].url = QStringLiteral("wss://elsewhere.example");
    CHECK(setPeerRelays(edited).contains("Studio A") && peerRelays()[0].url == "wss://relay.studio.example",
          "a locked URL was changed");
    CHECK(setPeerRelays({relays[1]}).contains("Studio A") && peerRelays().size() == 2, "a locked relay was removed");
    edited = relays;
    edited[0].token = QStringLiteral("another");
    edited.append(relayOf("Other", "ws://other.example"));
    CHECK(setPeerRelays(edited).isEmpty() && peerRelays().size() == 3 && peerRelays()[0].token == "another" &&
              relayText(PeersController::relayNameKey).empty(),
          "the token of a locked relay, and one more relay");

    // The list locked too: only the studio's.
    registry.setManaged({{PeersController::relayUrlKey, {SettingValue(std::string("wss://relay.studio.example")), "Studio A"}},
                         {PeersController::relaysKey, {SettingValue(std::string("[]")), "Studio A"}}},
                        {});
    relays = peerRelays();
    CHECK(relays.size() == 1 && usdcc::ui::peerRelaysLocked(), "a locked list has %lld relays", qlonglong(relays.size()));
    CHECK(setPeerRelays(relays).isEmpty(), "storing what is there is refused");
    relays.append(relayOf("Mine", "ws://mine.example"));
    CHECK(setPeerRelays(relays).contains("Studio A") && peerRelays().size() == 1, "a relay was added to a locked list");

    // A default: the studio's until the user has another.
    registry.setManaged({}, {{PeersController::relayUrlKey, {SettingValue(std::string("wss://relay.b.example")), "Studio B"}}});
    relays = peerRelays();
    CHECK(relays.size() == 3 && relays[0].name == "Studio B" && relays[0].setBy == "Studio B" && !relays[0].urlLocked,
          "a studio's default relay: \"%s\"", qPrintable(relays.value(0).name));
    relays[0].url = QStringLiteral("wss://mine.example");
    relays[0].name = QStringLiteral("mine.example");
    CHECK(setPeerRelays(relays).isEmpty() && peerRelays()[0].setBy.isEmpty() && peerRelays()[0].name == "mine.example" &&
              relayText(PeersController::relayNameKey).empty(),
          "the user's own in its place");
    // Removed, it stays removed: the default isn't back.
    relays = peerRelays();
    relays.removeFirst();
    CHECK(setPeerRelays(relays).isEmpty() && peerRelays().size() == 2 && !peerRelays()[0].legacy,
          "a studio's default relay can't be removed");
}

// Each relay is asked for itself, and Test Relays says what each answered.
USDCC_TEST(peers_relays_are_each_asked) {
    TestSettings settings;
    PeersController::defineSettings();
    auto& registry = usdcc::core::Settings::instance();
    using Kind = usdcc::core::SettingDefinition::Status::Kind;
    using State = PeersController::RelayState;
    FakeRelay good;
    FakeRelay full;
    full.refuses = true;
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    registry.setValue(PeersController::relayUrlKey, good.url().toStdString());
    registry.setValue(PeersController::relayTokenKey, std::string("token-good"));
    CHECK(setPeerRelays({peerRelays().first(), relayOf("Full", full.url(), "token-full")}).isEmpty(), "two relays");
    const QString goodName = peerRelays().first().name;
    const auto status = [&] { return registry.definition(PeersController::testRelayKey)->status(); };
    int announced = 0;
    QObject::connect(anna.get(), &PeersController::relayStatusChanged, anna.get(), [&] { ++announced; });
    CHECK(status().text.empty() && anna->relayState() == State::Unknown && anna->relayState("Full") == State::Unknown,
          "an answer before the question: \"%s\"", status().text.c_str());

    registry.definition(PeersController::testRelayKey)->action();
    CHECK(anna->relayState() == State::Asking && anna->relayState("full") == State::Asking && announced == 1,
          "Test Relays asks both at once (%d)", announced);
    CHECK(QTest::qWaitFor([&] { return anna->relayState() == State::Connected && anna->relayState("Full") == State::Failed; },
                          10000),
          "the relays' answers: \"%s\"", status().text.c_str());
    const QStringList lines = QString::fromStdString(status().text).split(u'\n');
    CHECK(lines.size() == 2 && lines[0].startsWith(goodName + ": Connected to the relay at 127.0.0.1") &&
              lines[1].startsWith("Full: ") && lines[1].contains("No more rooms") && status().kind == Kind::Problem,
          "what Test Relays says of two: \"%s\"", status().text.c_str());
    const auto colored = status().lines;
    CHECK(colored.size() == 2 && colored[0].kind == Kind::Good && colored[0].text == lines[0].toStdString() &&
              colored[1].kind == Kind::Problem && colored[1].text == lines[1].toStdString(),
          "each relay's line has its own color");
    CHECK(good.paths == QStringList{"/host"} && good.tokens == QStringList{"Bearer token-good"} &&
              full.tokens == QStringList{"Bearer token-full"},
          "what the relays were asked: %s, %s", qPrintable(good.paths.join(' ')), qPrintable(good.tokens.join(' ')));
    CHECK(anna->relayStatus(goodName).startsWith("Connected") && anna->relayState("Nobody") == State::Unknown,
          "a relay's answer by its name");

    // Another name keeps the answer; another token is another question, and only that
    // relay is asked again once the settings are quiet.
    QList<PeerRelay> relays = peerRelays();
    relays[0].name = QStringLiteral("Studio");
    relays[1].token = QStringLiteral("token-new");
    CHECK(setPeerRelays(relays).isEmpty() && anna->relayState("Studio") == State::Connected &&
              anna->relayState("Full") == State::Unknown && QString::fromStdString(status().text).startsWith("Studio: "),
          "after a rename and a new token: \"%s\"", status().text.c_str());
    full.refuses = false;
    anna->checkRelays(false);
    CHECK(QTest::qWaitFor([&] { return anna->relayState("Full") == State::Connected; }, 10000) &&
              status().kind == Kind::Good && good.paths.size() == 1 && full.tokens.last() == "Bearer token-new",
          "asking only the changed relay: %lld, \"%s\"", qlonglong(good.paths.size()), status().text.c_str());

    // One of them alone.
    full.refuses = true;
    anna->checkRelay("Full");
    CHECK(QTest::qWaitFor([&] { return anna->relayState("Full") == State::Failed; }, 10000) && good.paths.size() == 1,
          "asking one relay by name");

    // One relay left: what it said, without its name.
    relays = peerRelays();
    relays.removeLast();
    CHECK(setPeerRelays(relays).isEmpty() && QString::fromStdString(status().text).startsWith("Connected to the relay") &&
              status().kind == Kind::Good && status().lines.empty(),
          "what Test Relays says of one: \"%s\"", status().text.c_str());
}

// Settings > Peers > Edit Relays...: the table stores each change at once, a row once it has
// a name and a URL, and what a studio config locks can't be edited.
USDCC_TEST(peers_relays_editor) {
    TestSettings settings;
    PeersController::defineSettings();
    auto& registry = usdcc::core::Settings::instance();
    const ManagedSettings managed;
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    CHECK(registry.definition(PeersController::editRelaysKey)->action, "Edit Relays... does nothing with a controller");

    bool opened = false;
    onNextDialog([&](QDialog* dialog) {
        opened = true;
        auto* table = dialog->findChild<QTableWidget*>("peerRelaysTable");
        auto* add = dialog->findChild<QPushButton*>("peerRelaysAdd");
        auto* remove = dialog->findChild<QPushButton*>("peerRelaysRemove");
        auto* test = dialog->findChild<QPushButton*>("peerRelaysTest");
        auto* problem = dialog->findChild<QLabel*>("peerRelaysProblem");
        CHECK(table && add && remove && test && problem, "the relays' editor lacks a part");
        if (!table || !add || !remove || !test || !problem) return;
        CHECK(table->rowCount() == 0 && !remove->isEnabled() && !test->isEnabled(), "an editor of no relays");

        // A new row waits for its URL.
        add->click();
        CHECK(table->rowCount() == 1 && table->item(0, 0)->text() == "Relay" && peerRelays().isEmpty() &&
                  !problem->isHidden() && problem->text().contains("URL"),
              "a row without a URL: \"%s\"", qPrintable(problem->text()));
        table->item(0, 1)->setText(QStringLiteral(" ws://127.0.0.1:9 "));
        CHECK(peerRelays().size() == 1 && peerRelays().first().url == "ws://127.0.0.1:9" && problem->isHidden() &&
                  !peerRelays().first().legacy,
              "a row with its URL isn't stored");
        table->item(0, 0)->setText(QStringLiteral("Home"));
        table->item(0, 2)->setText(QStringLiteral("secret-token"));
        CHECK(peerRelays().first().name == "Home" && peerRelays().first().token == "secret-token", "a name and a token");
        const auto* dots = qobject_cast<QStyledItemDelegate*>(table->itemDelegateForColumn(2));
        const QString shown = dots ? dots->displayText(table->item(0, 2)->data(Qt::DisplayRole), QLocale()) : QString();
        CHECK(!shown.isEmpty() && !shown.contains("secret"), "the token is shown as \"%s\"", qPrintable(shown));

        // Two of one name: said, and nothing stored until it is another.
        add->click();
        table->item(1, 0)->setText(QStringLiteral("home"));
        table->item(1, 1)->setText(QStringLiteral("ws://other.example"));
        CHECK(peerRelays().size() == 1 && problem->text().contains("named"), "two relays named alike: \"%s\"",
              qPrintable(problem->text()));
        table->item(1, 0)->setText(QStringLiteral("Other"));
        CHECK(peerRelays().size() == 2 && peerRelays()[1].name == "Other" && problem->isHidden(), "the second relay");

        // Test asks the selected one, through the controller.
        table->selectRow(1);
        CHECK(test->isEnabled() && remove->isEnabled(), "a selected relay's buttons");
        test->click();
        CHECK(anna->relayState("Other") == PeersController::RelayState::Asking &&
                  anna->relayState("Home") == PeersController::RelayState::Unknown &&
                  table->item(1, 3)->text().contains("Asking"),
              "Test on a row: \"%s\"", qPrintable(table->item(1, 3)->text()));
        remove->click();
        CHECK(table->rowCount() == 1 && peerRelays().size() == 1 && peerRelays().first().name == "Home", "Remove");
    });
    registry.definition(PeersController::editRelaysKey)->action();
    CHECK(opened, "Edit Relays... opened nothing");

    // A studio's relay: its locked cell can't be edited, it can't be removed, and a line says
    // whose it is. With the list locked too, nothing can be added.
    using usdcc::core::SettingValue;
    registry.setManaged({{PeersController::relayUrlKey, {SettingValue(std::string("wss://relay.studio.example")), "Studio A"}},
                         {PeersController::relaysKey, {SettingValue(std::string("[]")), "Studio A"}}},
                        {});
    opened = false;
    onNextDialog([&](QDialog* dialog) {
        opened = true;
        auto* table = dialog->findChild<QTableWidget*>("peerRelaysTable");
        auto* add = dialog->findChild<QPushButton*>("peerRelaysAdd");
        auto* remove = dialog->findChild<QPushButton*>("peerRelaysRemove");
        auto* note = dialog->findChild<QLabel*>("peerRelaysNote");
        if (!table || !add || !remove || !note || table->rowCount() != 1) {
            CHECK(false, "the editor of a studio's relay");
            return;
        }
        table->selectRow(0);
        CHECK(table->item(0, 0)->text() == "Studio A" && !(table->item(0, 1)->flags() & Qt::ItemIsEditable) &&
                  (table->item(0, 2)->flags() & Qt::ItemIsEditable) && !remove->isEnabled() && !add->isEnabled() &&
                  !note->isHidden() && note->text().contains("Set by Studio A"),
              "a studio's relay in the editor: \"%s\"", qPrintable(note->text()));
        table->item(0, 2)->setText(QStringLiteral("my-token"));
        CHECK(peerRelays().first().token == "my-token", "the token of a studio's relay");
    });
    usdcc::ui::showPeerRelaysDialog(anna.get(), nullptr);
    CHECK(opened, "the editor didn't open");
}

// Host Room with relays (docs/done/PEERS.md §5.4): none, nothing; one, a check box; several, a
// choice that starts on the one used last. The room goes through the one picked, with its token.
USDCC_TEST(peers_host_room_picks_a_relay) {
    TestSettings settings;
    PeersController::defineSettings();
    FakeRelay first;
    FakeRelay second;
    QTemporaryDir folder;
    auto anna = makeController("Anna", folder.path());
    const auto parts = [](QDialog* dialog, QCheckBox** through, QComboBox** which) {
        *through = dialog->findChild<QCheckBox*>("hostRoomThroughRelay");
        *which = dialog->findChild<QComboBox*>("hostRoomRelay");
        CHECK(*through && *which, "Host Room lacks its relay row");
        return *through && *which;
    };
    const auto host = [](QDialog* dialog) { dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click(); };
    QCheckBox* through = nullptr;
    QComboBox* which = nullptr;

    onNextDialog([&](QDialog* dialog) {
        if (!parts(dialog, &through, &which)) return;
        CHECK(!through->isVisible() && !which->isVisible(), "a relay is offered without one");
    });
    CHECK(!usdcc::ui::hostRoomDialog(anna.get(), nullptr), "a room from a dialog that was closed");

    // One relay: the check box alone.
    CHECK(setPeerRelays({relayOf("First", first.url(), "token-1")}).isEmpty(), "one relay");
    onNextDialog([&](QDialog* dialog) {
        if (!parts(dialog, &through, &which)) return;
        CHECK(through->isVisible() && !which->isVisible() && through->text().contains("the relay"),
              "Host Room with one relay: \"%s\"", qPrintable(through->text()));
        through->setChecked(true);
        host(dialog);
    });
    Room* room = usdcc::ui::hostRoomDialog(anna.get(), nullptr);
    CHECK(room && room->isRelayed() && QTest::qWaitFor([&] { return room->isOnRelay(); }, 10000) &&
              first.paths == QStringList{"/host"} && first.tokens == QStringList{"Bearer token-1"},
          "a room through the one relay: %s", qPrintable(first.tokens.join(' ')));
    CHECK(room && room->link().contains(QString::number(first.server.serverPort())), "the link isn't that relay's");

    // Two: a choice, on the one used last; the room goes through the one picked.
    CHECK(setPeerRelays({relayOf("First", first.url(), "token-1"), relayOf("Second", second.url(), "token-2")}).isEmpty(),
          "two relays");
    onNextDialog([&](QDialog* dialog) {
        if (!parts(dialog, &through, &which)) return;
        CHECK(through->isVisible() && which->isVisible() && !which->isEnabled() && which->count() == 2 &&
                  which->currentText() == "First" && through->text().contains("a relay"),
              "Host Room with two relays: \"%s\", \"%s\"", qPrintable(through->text()), qPrintable(which->currentText()));
        through->setChecked(true);
        CHECK(which->isEnabled(), "the choice of relay stays off");
        which->setCurrentIndex(which->findText("Second"));
        host(dialog);
    });
    Room* other = usdcc::ui::hostRoomDialog(anna.get(), nullptr);
    CHECK(other && QTest::qWaitFor([&] { return other->isOnRelay(); }, 10000) && second.tokens == QStringList{"Bearer token-2"} &&
              first.paths.size() == 1,
          "a room through the second relay: %s", qPrintable(second.tokens.join(' ')));
    onNextDialog([&](QDialog* dialog) {
        if (!parts(dialog, &through, &which)) return;
        CHECK(which->currentText() == "Second" && !through->isChecked(), "the relay used last: \"%s\"",
              qPrintable(which->currentText()));
    });
    usdcc::ui::hostRoomDialog(anna.get(), nullptr);

    // By name, as a script hosts: no name is the first, and one nobody has is said.
    QString error;
    PeersController::HostRequest request;
    request.name = QStringLiteral("By name");
    request.onNetwork = false;
    request.throughRelay = true;
    request.relay = QStringLiteral("Nobody");
    CHECK(!anna->host(request, &error) && error.contains("Nobody"), "a relay nobody has: \"%s\"", qPrintable(error));
    request.relay.clear();
    Room* byDefault = anna->host(request, &error);
    CHECK(byDefault && QTest::qWaitFor([&] { return byDefault->isOnRelay(); }, 10000) && first.paths.size() == 2 &&
              second.paths.size() == 1,
          "no name isn't the first relay: %s", qPrintable(error));
}
