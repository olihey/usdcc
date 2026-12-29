#include "slid_out_drag.h"

#include <AutoHideDockContainer.h>
#include <AutoHideTab.h>
#include <DockAreaTabBar.h>
#include <DockAreaTitleBar.h>
#include <DockAreaWidget.h>
#include <DockManager.h>
#include <FloatingDragPreview.h>

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalBlocker>

namespace usdcc::ui {

namespace {
ads::CFloatingDragPreview* shownPreview() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (widget->isVisible() && widget->inherits("ads::CFloatingDragPreview")) {
            return static_cast<ads::CFloatingDragPreview*>(widget);
        }
    }
    return nullptr;
}
}  // namespace

SlidOutDrag::SlidOutDrag(ads::CAutoHideDockContainer* container)
    : QObject(container), m_container(container), m_tab(container->autoHideTab()) {
    container->installEventFilter(this);
    container->dockAreaWidget()->installEventFilter(this);
    container->dockAreaWidget()->titleBar()->installEventFilter(this);
}

SlidOutDrag::~SlidOutDrag() { cancel(); }

bool SlidOutDrag::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_container) {
        // Collapsed or closed by something else: the release won't come.
        if (event->type() == QEvent::Hide) cancel();
        return false;
    }
    // Dropped beside a panel, at the window's edge or outside it, the dock area itself moves there,
    // out of the container. ADS hides the tabs of one at the edge, and doesn't show them again.
    if (event->type() == QEvent::ParentChange) {
        const auto* area = qobject_cast<ads::CDockAreaWidget*>(watched);
        if (area && !area->isAutoHide()) area->titleBar()->tabBar()->show();
        return false;
    }
    // Only the mouse's from here: the title bar also gets events as the container is destroyed,
    // which can't be asked for its dock area by then.
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseMove && type != QEvent::MouseButtonRelease) {
        return false;
    }
    // The dock area outlives the container when it is dropped, and is ADS's again.
    const ads::CDockAreaWidget* area = m_container->dockAreaWidget();
    if (!area || !area->isAutoHide() || watched != area->titleBar()) return false;
    switch (type) {
        case QEvent::MouseButtonPress: {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                m_held = true;
                m_cancelled = false;
                m_pressedAt = mouse->position().toPoint();
            }
            return false;
        }
        case QEvent::MouseMove: {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (!m_held || !(mouse->buttons() & Qt::LeftButton)) return false;
            if (m_preview) {
                m_preview->moveFloating();
            } else if (!m_cancelled && (mouse->position().toPoint() - m_pressedAt).manhattanLength() >=
                                           ads::CDockManager::startDragDistance()) {
                start();
            }
            // Never ADS's: it would start its own drag.
            return true;
        }
        case QEvent::MouseButtonRelease:
            if (static_cast<QMouseEvent*>(event)->button() != Qt::LeftButton) return false;
            m_held = false;
            if (!m_preview) return false;
            finish();
            return true;
        default:
            return false;
    }
}

void SlidOutDrag::start() {
    if (!m_tab) return;
    const auto send = [this](QEvent::Type type, QPoint moved, Qt::MouseButton button) {
        const QPoint at = m_tab->rect().center() + moved;
        QMouseEvent event(type, at, m_tab->mapToGlobal(at), button, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(m_tab, &event);
    };
    {
        // A press on the tab is also what collapses the panel.
        const QSignalBlocker blocker(m_tab);
        send(QEvent::MouseButtonPress, QPoint(), Qt::LeftButton);
    }
    send(QEvent::MouseMove, QPoint(0, ads::CDockManager::startDragDistance()), Qt::NoButton);
    m_preview = shownPreview();
    if (!m_preview) {
        // A panel that may neither float nor move.
        m_cancelled = true;
        releaseTab();
        return;
    }
    connect(m_preview, SIGNAL(draggingCanceled()), this, SLOT(dragCancelled()));
    // Out of sight, for the panels under it to be dropped on. Slid out, it watches the whole
    // app's events, and any widget's resize puts it back in place: so it stops, as it does when
    // it is collapsed. Sliding out again starts both over.
    QCoreApplication::instance()->removeEventFilter(m_container);
    m_container->move(m_container->parentWidget()->rect().bottomRight() + QPoint(1, 1));
    // Held where the title was pressed, not where the tab would have it.
    m_preview->startFloating(m_pressedAt, m_container->dockAreaWidget()->size(), ads::DraggingFloatingWidget, nullptr);
}

void SlidOutDrag::finish() {
    disconnect(m_preview, nullptr, this, nullptr);
    m_preview = nullptr;
    // As ADS has it when it drops the panel.
    m_container->collapseView(true);
    releaseTab();
}

void SlidOutDrag::releaseTab() {
    if (!m_tab) return;
    // Beside it, so that it isn't clicked.
    const QPoint at(-1, -1);
    QMouseEvent event(QEvent::MouseButtonRelease, at, m_tab->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(m_tab, &event);
}

void SlidOutDrag::dragCancelled() {
    m_preview = nullptr;
    m_cancelled = true;
    m_container->collapseView(true);
    releaseTab();
}

void SlidOutDrag::cancel() {
    if (!m_preview) return;
    m_cancelled = true;
    // Its `eventFilter()` is QObject's, public there.
    QObject* preview = m_preview;
    m_preview = nullptr;
    disconnect(preview, nullptr, this, nullptr);
    // ADS has no call for it: Escape is what cancels a drag, and hides the drop areas too.
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    preview->eventFilter(QCoreApplication::instance(), &escape);
    releaseTab();
}

}  // namespace usdcc::ui
