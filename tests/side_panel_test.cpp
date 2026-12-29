// Side panels (SidePanel): collapsing to a tab at an edge and docking again, several at one
// edge, the edges they're found at however they nest, closing, the places kept for panels
// added later, and deleting one. Runs in usdcc_ui_tests (Qt's offscreen platform); the layout
// is saved in Qt's test-mode config folder, never in the user's usdcc.ini.
#include "test_harness.h"
#include "test_settings.h"

#include "usdcc/ui/log_panel.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/side_panel.h"

#include <AutoHideDockContainer.h>
#include <AutoHideTab.h>
#include <DockAreaTabBar.h>
#include <DockAreaTitleBar.h>
#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>
#include <DockWidgetTab.h>
#include <ResizeHandle.h>

#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QTableView>
#include <QTextEdit>
#include <QTimer>

#include <cstdlib>
#include <functional>

using usdcc::ui::MainWindow;
using usdcc::ui::SidePanel;

namespace {

void settle(MainWindow& window) {
    QElapsedTimer timer;
    timer.start();
    while (!window.isLayoutSettled() && timer.elapsed() < 5000) QApplication::processEvents(QEventLoop::AllEvents, 50);
    for (int i = 0; i < 3; ++i) QApplication::processEvents();
}

bool inViewMenu(MainWindow& window, const SidePanel* panel) {
    return window.sidePanelsMenu()->actions().contains(panel->toggleViewAction());
}

// Two view panels' worth of layout, side by side, and panels added like the app's.
struct Panels {
    ads::CDockWidget* left;
    ads::CDockWidget* right;
    SidePanel* notes = new SidePanel(QStringLiteral("Notes"));
    SidePanel* scripts = new SidePanel(QStringLiteral("Scripts"));
    explicit Panels(MainWindow& window)
        : left(new ads::CDockWidget(window.dockManager(), QStringLiteral("Left"))),
          right(new ads::CDockWidget(window.dockManager(), QStringLiteral("Right"))) {
        left->setWidget(new QTextEdit);
        right->setWidget(new QTextEdit);
        auto* area = window.dockManager()->addDockWidget(ads::CenterDockWidgetArea, left);
        window.dockManager()->addDockWidget(ads::RightDockWidgetArea, right, area);
        notes->setWidget(new QLabel(QStringLiteral("notes")));
        scripts->setWidget(new QTextEdit);
        window.addSidePanel(notes, Qt::BottomDockWidgetArea);
        window.addSidePanel(scripts, Qt::RightDockWidgetArea);
        window.buildViewMenu();
        window.resize(1200, 800);
    }
};

}  // namespace

USDCC_TEST(side_panel_collapse_and_dock) {
    TestSettings settings;
    {
        MainWindow window;
        Panels panels(window);
        window.restoreLayout();
        window.show();
        settle(window);
        SidePanel* log = window.logPanel();
        CHECK(panels.notes->isCollapsed() && !panels.notes->isVisible() && panels.notes->area() == Qt::BottomDockWidgetArea,
              "added before the window is up, it starts as a tab at its edge");
        CHECK(panels.notes->sideTabWidget()->isVisible(), "which shows");
        CHECK(inViewMenu(window, panels.notes) && inViewMenu(window, log), "listed in the View menu");

        panels.scripts->dockAt(Qt::RightDockWidgetArea);
        log->dockAt(Qt::BottomDockWidgetArea);
        settle(window);
        CHECK(panels.scripts->isVisible() && panels.scripts->area() == Qt::RightDockWidgetArea, "docked on the right");
        CHECK(log->isVisible() && log->area() == Qt::BottomDockWidgetArea, "and along the bottom, under it");
        CHECK(panels.scripts->area() == Qt::RightDockWidgetArea, "the right one is at the right still");
        panels.scripts->resizeToShare(0.3);
        settle(window);
        CHECK(std::abs(panels.scripts->place().value("size").toDouble() - 0.3) < 0.02, "with the share asked for: %f",
              panels.scripts->place().value("size").toDouble());

        panels.notes->dockAt(Qt::BottomDockWidgetArea);
        settle(window);
        CHECK(panels.notes->dockAreaWidget() == log->dockAreaWidget(), "a second one at an edge is a tab of the first");
        CHECK(panels.notes->isVisible() && !log->isVisible(), "in front");
        log->raise();
        settle(window);
        CHECK(log->isVisible(), "raise() brings the other's tab in front");

        log->setCollapsed(true);
        settle(window);
        CHECK(log->isCollapsed() && !log->isVisible() && panels.notes->isVisible(), "collapsing one leaves the other");
        log->reveal();
        settle(window);
        CHECK(log->isVisible() && log->isCollapsed(), "revealed, it slides out");
        panels.scripts->setCollapsed(true);
        panels.scripts->reveal();
        settle(window);
        CHECK(panels.scripts->isVisible() && !log->isVisible(), "one at a time");
        panels.scripts->dockAt(Qt::RightDockWidgetArea);
        panels.scripts->resizeToShare(0.3);
        log->setCollapsed(false);
        settle(window);
        CHECK(!log->isCollapsed() && log->area() == Qt::BottomDockWidgetArea, "and docks where it was");

        panels.notes->hide();
        settle(window);
        CHECK(panels.notes->isHidden() && panels.notes->area() == Qt::NoDockWidgetArea, "hidden");
        panels.notes->show();
        settle(window);
        CHECK(!panels.notes->isHidden() && panels.notes->isVisible() && !panels.notes->isCollapsed(), "and back where it was");

        window.dockManager()->addDockWidget(ads::LeftDockWidgetArea, panels.notes, panels.right->dockAreaWidget());
        settle(window);
        CHECK(panels.notes->area() == Qt::NoDockWidgetArea, "between the view panels it's at no edge");
        panels.notes->setCollapsed(true);
        CHECK(panels.notes->area() == Qt::BottomDockWidgetArea, "and collapses to the last one it was at");
        window.close();  // saves the layout
    }
    {
        MainWindow window;
        Panels panels(window);
        window.restoreLayout();
        window.show();
        settle(window);
        CHECK(panels.scripts->isVisible() && panels.scripts->area() == Qt::RightDockWidgetArea, "docked in the next session too");
        CHECK(window.logPanel()->area() == Qt::BottomDockWidgetArea && !window.logPanel()->isCollapsed(), "the Log as well");
        CHECK(panels.notes->isCollapsed() && panels.notes->area() == Qt::BottomDockWidgetArea, "and the collapsed one collapsed");
    }
}

USDCC_TEST(side_panel_added_later_and_removed) {
    TestSettings settings;
    {
        MainWindow window;
        Panels panels(window);
        window.restoreLayout();
        window.show();
        settle(window);
        auto* late = new SidePanel(QStringLiteral("Late"));
        late->setWidget(new QLabel(QStringLiteral("late")));
        window.addSidePanel(late, Qt::LeftDockWidgetArea);
        settle(window);
        CHECK(late->isVisible() && late->area() == Qt::LeftDockWidgetArea, "added to a window that's up, it's docked");

        late->dockAt(Qt::TopDockWidgetArea);
        QPointer<SidePanel> gone(late);
        QPointer<QAction> action(late->toggleViewAction());
        window.removeSidePanel(late);
        CHECK(!window.sidePanels().contains(late) && !window.sidePanelsMenu()->actions().contains(action.data()),
              "removed, it's off the View menu");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        settle(window);
        CHECK(!gone, "and deleted");
        CHECK(!window.dockManager()->findDockWidget(QStringLiteral("Late")), "the dock manager doesn't know it");

        auto* again = new SidePanel(QStringLiteral("Late"));
        window.addSidePanel(again, Qt::LeftDockWidgetArea);
        settle(window);
        CHECK(again->area() == Qt::TopDockWidgetArea, "another of its name goes where it was");
        delete again;
        settle(window);
        CHECK(window.sidePanels().size() == 3, "one deleted outright is gone too");
        window.close();
    }
    {
        MainWindow window;
        Panels panels(window);
        window.restoreLayout();
        window.show();
        settle(window);
        auto* late = new SidePanel(QStringLiteral("Late"));
        window.addSidePanel(late, Qt::LeftDockWidgetArea);
        settle(window);
        CHECK(late->isVisible() && late->area() == Qt::TopDockWidgetArea, "and in the next session");
        auto* twin = new SidePanel(QStringLiteral("Late"));
        window.addSidePanel(twin, Qt::LeftDockWidgetArea);
        settle(window);
        CHECK(twin->objectName() != late->objectName() &&
                  window.dockManager()->findDockWidget(QStringLiteral("Late")) == late,
              "a second of the same name gets another and replaces nothing");
    }
}

USDCC_TEST(side_panel_can_close) {
    TestSettings settings;
    struct Busy : SidePanel {
        using SidePanel::SidePanel;
        bool allow = false;
        bool canClose() override { return allow; }
    };
    MainWindow window;
    auto* busy = new Busy(QStringLiteral("Busy"));
    window.addSidePanel(busy, Qt::RightDockWidgetArea);
    window.show();
    settle(window);
    CHECK(!window.close() && window.isVisible(), "a panel can keep the window open");
    busy->allow = true;
    CHECK(window.close(), "and let it close");
}

// A slid-out panel's edge follows the mouse on the screen. In the app the panel is a native
// window, and a mouse move reported before the panel last moved comes with the place it had on
// the handle back then: taken from that, as ADS does, each such move resizes it too far and the
// panel flickers as it is dragged.
USDCC_TEST(side_panel_slid_out_resize_follows_the_mouse) {
    TestSettings settings;
    MainWindow window;
    Panels panels(window);
    window.restoreLayout();
    window.show();
    settle(window);

    // Three moves of 10 px each, all reported where the handle was before the first of them.
    const auto drag = [&](SidePanel* panel, QPointF step) {
        panel->reveal();
        settle(window);
        ads::CAutoHideDockContainer* container = panel->autoHideDockContainer();
        auto* handle = container ? container->findChild<ads::CResizeHandle*>() : nullptr;
        CHECK(handle && handle->isVisible(), "%s is slid out, with an edge to drag", qPrintable(panel->objectName()));
        if (!handle) return QSize();
        const QSize before = container->size();
        const QPointF onHandle = handle->rect().center();
        const QPointF onScreen = handle->mapToGlobal(onHandle);
        const auto send = [&](QEvent::Type type, int steps, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, onHandle + steps * step, onScreen + steps * step, button, buttons, Qt::NoModifier);
            QApplication::sendEvent(handle, &event);
        };
        send(QEvent::MouseButtonPress, 0, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 3; ++i) send(QEvent::MouseMove, i, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, 3, Qt::LeftButton, Qt::NoButton);
        return container->size() - before;
    };
    const QSize bottom = drag(panels.notes, QPointF(0, -10));
    CHECK(bottom == QSize(0, 30), "a bottom panel dragged 30 up is 30 taller: %d x %d", bottom.width(), bottom.height());
    const QSize right = drag(panels.scripts, QPointF(-10, 0));
    CHECK(right == QSize(30, 0), "a right panel dragged 30 left is 30 wider: %d x %d", right.width(), right.height());
}

// Dragging a slid-out panel by its title. In the app the panel is a native window, which gets no
// more of the mouse once it is hidden, not even the release that ends the drag: it has to stay
// shown until then. Here it isn't native and would get the release anyway, so it is the panel
// staying shown that is checked, and what each end of the drag leaves behind.
USDCC_TEST(side_panel_slid_out_drag_by_the_title) {
    TestSettings settings;
    MainWindow window;
    Panels panels(window);
    window.restoreLayout();
    window.show();
    settle(window);
    SidePanel* panel = panels.scripts;

    const auto previews = [] {
        int count = 0;
        for (const QWidget* widget : QApplication::topLevelWidgets()) {
            if (widget->inherits("ads::CFloatingDragPreview") && widget->isVisible()) ++count;
        }
        return count;
    };
    QPoint pressedAt;
    const auto send = [&](QEvent::Type type, QPoint onScreen) {
        QCursor::setPos(onScreen);
        ads::CDockAreaTitleBar* bar = panel->dockAreaWidget()->titleBar();
        const bool move = type == QEvent::MouseMove;
        const bool release = type == QEvent::MouseButtonRelease;
        QMouseEvent event(type, bar->mapFromGlobal(onScreen), onScreen, move ? Qt::NoButton : Qt::LeftButton,
                          release ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(bar, &event);
    };
    // Slides the panel out, and drags it to `to`, on the screen, with the button still down.
    const auto dragTo = [&](QPoint to) {
        panel->reveal();
        settle(window);
        QPointer<ads::CAutoHideDockContainer> container = panel->autoHideDockContainer();
        CHECK(container && container->isVisible(), "the panel is slid out");
        if (!container) return container;
        const ads::CDockAreaTitleBar* bar = panel->dockAreaWidget()->titleBar();
        pressedAt = bar->mapToGlobal(bar->rect().center());
        send(QEvent::MouseButtonPress, pressedAt);
        send(QEvent::MouseMove, pressedAt + (to - pressedAt) / 2);
        QApplication::processEvents();
        CHECK(previews() == 1, "dragging shows a preview: %d", previews());
        CHECK(container && container->isVisible(), "the panel is shown while it is dragged, for the release to reach it");
        CHECK(container && !container->geometry().intersects(container->parentWidget()->rect()), "out of sight");
        send(QEvent::MouseMove, to);
        QApplication::processEvents();
        return container;
    };
    const QPoint center = window.dockManager()->mapToGlobal(window.dockManager()->rect().center());

    // Escape.
    QPointer<ads::CAutoHideDockContainer> container = dragTo(center);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&window, &escape);
    send(QEvent::MouseMove, center + QPoint(40, 40));
    send(QEvent::MouseButtonRelease, center + QPoint(40, 40));
    settle(window);
    CHECK(previews() == 0, "Escape closes the preview");
    CHECK(panel->isCollapsed() && container && !container->isVisible(), "and the panel is a tab at the edge again");

    // Collapsed under the drag, as another panel sliding out does.
    container = dragTo(center);
    if (container) container->collapseView(true);
    settle(window);
    CHECK(previews() == 0, "collapsing it closes the preview");
    CHECK(panel->isCollapsed(), "and leaves it at the edge");

    // Sliding out again puts it back in sight.
    panel->reveal();
    settle(window);
    container = panel->autoHideDockContainer();
    CHECK(container && container->parentWidget()->rect().contains(container->geometry()), "it slides out where it was");

    // A click, or a move too short for a drag, leaves it slid out.
    pressedAt = panel->dockAreaWidget()->titleBar()->mapToGlobal(panel->dockAreaWidget()->titleBar()->rect().center());
    send(QEvent::MouseButtonPress, pressedAt);
    send(QEvent::MouseMove, pressedAt + QPoint(2, 0));
    send(QEvent::MouseButtonRelease, pressedAt + QPoint(2, 0));
    settle(window);
    CHECK(previews() == 0 && container && container->isVisible(), "a click drags nothing");

    // Dropped outside the window: it floats.
    dragTo(window.mapToGlobal(QPoint(window.width() + 60, 100)));
    send(QEvent::MouseButtonRelease, window.mapToGlobal(QPoint(window.width() + 60, 100)));
    settle(window);
    CHECK(previews() == 0, "the drop closes the preview");
    // Not isFloating(): on Linux, off X11, ADS hides floating windows as the main one loses the
    // focus, which closes the panels in them, and a closed one isn't floating.
    CHECK(panel->isInFloatingContainer(), "dropped outside the window, the panel floats: closed %d collapsed %d",
          panel->isClosed(), panel->isCollapsed());
    // ADS hides the title bar of a panel alone in its window, but not the tabs in it, for when it
    // is docked again.
    const ads::CDockAreaTitleBar* title = panel->dockAreaWidget()->titleBar();
    CHECK(title->tabBar()->isVisibleTo(title), "with its tab");
}

// Dropped on a panel, a slid-out one docks there: ADS's own drop, with its drop areas.
USDCC_TEST(side_panel_slid_out_drag_docks) {
    TestSettings settings;
    MainWindow window;
    Panels panels(window);
    window.restoreLayout();
    window.show();
    settle(window);
    SidePanel* panel = panels.scripts;
    panel->reveal();
    settle(window);
    ads::CDockAreaTitleBar* bar = panel->dockAreaWidget()->titleBar();
    const auto send = [bar](QEvent::Type type, QPoint onScreen, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QCursor::setPos(onScreen);
        QMouseEvent event(type, bar->mapFromGlobal(onScreen), onScreen, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(bar, &event);
        QApplication::processEvents();
    };
    // The middle of the drop areas' cross, which is in the middle of the panel under the mouse.
    const QPoint middle = panels.left->mapToGlobal(panels.left->rect().center());
    const ads::CDockAreaWidget* area = panels.left->dockAreaWidget();
    const QPoint onto = area->mapToGlobal(area->rect().center());
    send(QEvent::MouseButtonPress, bar->mapToGlobal(bar->rect().center()), Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, middle, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseMove, onto, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, onto, Qt::LeftButton, Qt::NoButton);
    settle(window);
    CHECK(!panel->isAutoHide() && !panel->isFloating(), "the panel is docked");
    CHECK(panel->dockAreaWidget() == panels.left->dockAreaWidget(), "as a tab of the one it was dropped on");
}

// Dropped beside a panel or at the window's edge, a slid-out one keeps the dock area it had at the
// edge, whose tab bar ADS hides there: docked, the panel has its tab again.
USDCC_TEST(side_panel_slid_out_drag_docks_with_its_tab) {
    TestSettings settings;
    MainWindow window;
    Panels panels(window);
    window.restoreLayout();
    window.show();
    settle(window);
    SidePanel* panel = panels.scripts;
    const auto dropAt = [&](const char* where, const std::function<QPoint()>& target) {
        panel->reveal();
        settle(window);
        QPointer<ads::CDockAreaTitleBar> bar = panel->dockAreaWidget()->titleBar();
        const auto send = [bar](QEvent::Type type, QPoint onScreen, Qt::MouseButton button, Qt::MouseButtons buttons) {
            if (!bar) return;
            QCursor::setPos(onScreen);
            QMouseEvent event(type, bar->mapFromGlobal(onScreen), onScreen, button, buttons, Qt::NoModifier);
            QApplication::sendEvent(bar, &event);
            QApplication::processEvents();
        };
        send(QEvent::MouseButtonPress, bar->mapToGlobal(bar->rect().center()), Qt::LeftButton, Qt::LeftButton);
        // The first move starts the drag, the second shows the drop areas.
        const QPoint middle = panels.left->mapToGlobal(panels.left->rect().center());
        send(QEvent::MouseMove, middle, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseMove, middle, Qt::NoButton, Qt::LeftButton);
        const QPoint onto = target();
        send(QEvent::MouseMove, onto, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, onto, Qt::LeftButton, Qt::NoButton);
        settle(window);
        CHECK(!panel->isAutoHide() && !panel->isFloating() && !panel->isClosed(), "%s: the panel is docked", where);
        const ads::CDockAreaWidget* area = panel->dockAreaWidget();
        CHECK(area != panels.left->dockAreaWidget() && area != panels.right->dockAreaWidget(), "%s: on its own", where);
        CHECK(area->titleBar()->isVisible(), "%s: with a title bar", where);
        CHECK(panel->tabWidget()->isVisible(), "%s: and its tab in it", where);
    };
    // The middle of the button on the right: of the cross on the panel under the mouse, or of the
    // one for the whole window, which is as wide as the dock manager.
    const auto button = [&](bool ofWindow) {
        for (const QWidget* widget : QApplication::allWidgets()) {
            if (!widget->inherits("ads::CDockOverlayCross") || !widget->isVisible()) continue;
            if ((widget->width() == window.dockManager()->width()) != ofWindow) continue;
            for (const QLabel* label : widget->findChildren<QLabel*>()) {
                if (label->property("dockWidgetArea").toInt() != ads::RightDockWidgetArea) continue;
                return label->mapToGlobal(label->rect().center());
            }
        }
        CHECK(false, "no drop area shown for the %s", ofWindow ? "window" : "panel");
        return QPoint();
    };
    dropAt("beside a panel", [&] { return button(false); });
    panel->collapseAt(Qt::RightDockWidgetArea);
    settle(window);
    CHECK(panel->isCollapsed(), "collapsed again");
    dropAt("at the window's edge", [&] { return button(true); });
}

// A menu's parent is the top-level window, never a widget in the panel: in the app a slid-out
// panel is a native child window, Qt would make that the menu's transient parent, and warn that
// it "must be a top level window".
USDCC_TEST(side_panel_slid_out_menus_belong_to_the_window) {
    TestSettings settings;
    MainWindow window;
    Panels panels(window);
    window.restoreLayout();
    window.show();
    settle(window);
    usdcc::ui::LogPanel* log = window.logPanel();
    log->reveal();
    settle(window);
    CHECK(log->isCollapsed() && log->view()->isVisible(), "the log is slid out");

    // Only a platform whose slid-out panels are native windows can warn: not the offscreen one.
    static QStringList warnings;
    warnings.clear();
    const QtMessageHandler before = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& text) {
        if (text.contains(QLatin1String("top level window"))) warnings.append(text);
    });
    const auto menuParent = [](const std::function<void()>& open) {
        QPointer<QWidget> parent;
        QTimer::singleShot(100, qApp, [&parent] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            parent = menu->parentWidget();
            menu->close();
        });
        open();
        return parent;
    };
    const QWidget* ofRow = menuParent([log] { Q_EMIT log->view()->customContextMenuRequested(QPoint(5, 5)); });
    const QWidget* ofTab = menuParent([log] {
        QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(5, 5), log->tabWidget()->mapToGlobal(QPoint(5, 5)));
        QApplication::sendEvent(log->tabWidget(), &event);
    });
    qInstallMessageHandler(before);
    CHECK(ofRow == &window, "the log's menu is the window's");
    CHECK(ofTab == &window, "the tab's menu is the window's");
    CHECK(warnings.isEmpty(), "Qt warned: %s", qPrintable(warnings.join(QLatin1Char('\n'))));
}
