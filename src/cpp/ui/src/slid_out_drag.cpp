#include "slid_out_drag.h"

#include <AutoHideDockContainer.h>
#include <DockAreaTitleBar.h>
#include <DockAreaWidget.h>
#include <DockManager.h>
#include <DockWidget.h>
#include <FloatingDragPreview.h>

#include <QCoreApplication>
#include <QKeyEvent>
#include <QMouseEvent>

#include <utility>

namespace usdcc::ui {

SlidOutDrag::SlidOutDrag(ads::CAutoHideDockContainer* container) : QObject(container), m_container(container) {
    container->installEventFilter(this);
    container->dockAreaWidget()->titleBar()->installEventFilter(this);
}

SlidOutDrag::~SlidOutDrag() { cancel(); }

bool SlidOutDrag::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_container) {
        // Collapsed or closed by something else: the release won't come.
        if (event->type() == QEvent::Hide) cancel();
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
    ads::CDockAreaWidget* area = m_container->dockAreaWidget();
    const ads::CDockWidget::DockWidgetFeatures features = area->features();
    if (!features.testFlag(ads::CDockWidget::DockWidgetFloatable) &&
        !features.testFlag(ads::CDockWidget::DockWidgetMovable)) {
        return;
    }
    m_preview = new ads::CFloatingDragPreview(area);
    // By Escape, or by another app coming to the front.
    connect(m_preview, &ads::CFloatingDragPreview::draggingCanceled, this, [this] {
        m_preview = nullptr;
        m_cancelled = true;
        m_container->collapseView(true);
    });
    // Out of sight, for the panels under it to be dropped on. Slid out, it watches the whole
    // app's events, and any widget's resize puts it back in place: so it stops, as it does when
    // it is collapsed. Sliding out again starts both over.
    QCoreApplication::instance()->removeEventFilter(m_container);
    m_container->move(m_container->parentWidget()->rect().bottomRight() + QPoint(1, 1));
    m_preview->startFloating(m_pressedAt, area->size(), ads::DraggingFloatingWidget, nullptr);
}

void SlidOutDrag::finish() {
    ads::CFloatingDragPreview* preview = std::exchange(m_preview, nullptr);
    preview->disconnect(this);
    // As ADS has it when it drops the panel.
    m_container->collapseView(true);
    preview->finishDragging();
}

void SlidOutDrag::cancel() {
    if (!m_preview) return;
    m_cancelled = true;
    ads::CFloatingDragPreview* preview = std::exchange(m_preview, nullptr);
    preview->disconnect(this);
    // ADS has no call for it: Escape is what cancels a drag, and hides the drop areas too.
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    preview->eventFilter(QCoreApplication::instance(), &escape);
}

}  // namespace usdcc::ui
