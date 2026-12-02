#include "usdcc/ui/deferred_refresh.h"

#include <QEvent>
#include <QWidget>

#include <utility>

namespace usdcc::ui {

DeferredRefresh::DeferredRefresh(QWidget* view, std::function<void()> refresh, QObject* parent, int delayMs)
    : QObject(parent), m_view(view), m_hasView(view != nullptr), m_refresh(std::move(refresh)), m_delayMs(delayMs) {
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &DeferredRefresh::run);
    // A Show reaches the view when it's shown itself and when a hidden parent is (a tab
    // brought to the front, a dialog opened again).
    if (view) view->installEventFilter(this);
}

void DeferredRefresh::schedule() {
    m_waitingForShow = false;
    m_timer.start(m_delayMs);
}

void DeferredRefresh::runNowOrWhenShown() {
    cancel();
    run();
}

void DeferredRefresh::cancel() {
    m_timer.stop();
    m_waitingForShow = false;
}

bool DeferredRefresh::isPending() const { return m_timer.isActive() || m_waitingForShow; }

bool DeferredRefresh::eventFilter(QObject* watched, QEvent* event) {
    // In the Show itself (the view counts as visible by then), so what's shown first is
    // already up to date, not the old content for a moment.
    if (event->type() == QEvent::Show && watched == m_view && m_waitingForShow) run();
    return QObject::eventFilter(watched, event);
}

bool DeferredRefresh::canRun() const {
    if (!m_hasView) return true;
    return m_view && m_view->isVisible();
}

void DeferredRefresh::run() {
    if (!canRun()) {
        m_waitingForShow = bool(m_view);
        return;
    }
    m_waitingForShow = false;
    m_refresh();
}

}  // namespace usdcc::ui
