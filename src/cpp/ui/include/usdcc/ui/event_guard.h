#pragma once

#include <QEvent>

#include <exception>
#include <utility>

namespace usdcc::ui {

// Logs an exception that an event handler or a slot threw, and tells the user with a toast
// (at most one every few seconds: a handler that throws on every paint would bury the
// screen). Thread-safe: an event is delivered on its receiver's thread.
void reportEventException(QEvent::Type type, const std::exception_ptr& exception);

// The last net under everything the event loop runs (docs/in-progress/STABILITY.md §2.3): delivers
// an event with `deliver` (QApplication::notify's own part) and catches what comes out of it.
//
// Qt can't carry an exception through its event loop: one that leaves a handler or a slot
// ends the app (std::terminate). Code that calls out, into Python or a plugin, catches at
// that call; this is for the call nobody thought could throw. The event counts as not
// handled, and the app goes on. What the handler was in the middle of stays half done, which
// is still better than the user's unsaved work being gone.
//
// Only the event's type is reported: the receiver may be what the handler was destroying.
//
//   bool Application::notify(QObject* receiver, QEvent* event) {
//       return deliverGuarded(event, [&]() { return QApplication::notify(receiver, event); });
//   }
template <typename Deliver>
bool deliverGuarded(QEvent* event, Deliver&& deliver) {
    const QEvent::Type type = event ? event->type() : QEvent::None;  // before: a handler may delete the event
    try {
        return std::forward<Deliver>(deliver)();
    } catch (...) {
        reportEventException(type, std::current_exception());
        return false;
    }
}

}  // namespace usdcc::ui
