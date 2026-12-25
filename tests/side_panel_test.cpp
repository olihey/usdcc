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
#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>
#include <DockWidgetTab.h>
#include <ResizeHandle.h>

#include <QApplication>
#include <QContextMenuEvent>
#include <QElapsedTimer>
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
