#pragma once

// Work off the UI thread, its answer back on it: the one way usdcc does this
// (docs/CODE_ASSESSMENT.md §2.2), in place of detached threads, nested event loops, and
// the same QThreadPool + QPointer + generation code written again at each site.
//
// Header-only and Qt Core only, like qt_text.h: usdcc_core itself doesn't link Qt.

#include "usdcc/core/guarded.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QThreadPool>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>

namespace usdcc::core {

// "Only the latest answer counts": each request takes a ticket, and asking again (or
// drop()) makes the earlier ones stale. runOnWorker() skips a stale ticket's `done`;
// long work can look at isCurrent() itself and stop early. Tickets are safe to read on
// any thread, and outlive the Latest that gave them.
class Latest {
public:
    class Ticket {
    public:
        // One no Latest gave: always current.
        Ticket() = default;
        bool isCurrent() const { return !m_counter || m_counter->load() == m_value; }

    private:
        friend class Latest;
        Ticket(std::shared_ptr<std::atomic<std::uint64_t>> counter, std::uint64_t value)
            : m_counter(std::move(counter)), m_value(value) {}
        std::shared_ptr<std::atomic<std::uint64_t>> m_counter;
        std::uint64_t m_value = 0;
    };

    Ticket next() { return Ticket(m_counter, ++*m_counter); }
    // No answer asked for so far is wanted any more.
    void drop() { ++*m_counter; }

private:
    std::shared_ptr<std::atomic<std::uint64_t>> m_counter = std::make_shared<std::atomic<std::uint64_t>>(0);
};

// What runOnWorker() is running, for the log and for when its answer counts.
struct WorkerJob {
    // The log category and the words for a failure: "<what> failed: <exception>".
    std::string category;
    std::string what;
    // The answer is dropped once this is stale (Latest).
    Latest::Ticket ticket = {};
    // Work that can block, or run for minutes, with nothing to stop it (a folder on an
    // offline share, a mesh import): a thread of its own, left behind at quit. Otherwise
    // the global QThreadPool, whose threads the app waits for when it quits
    // (QCoreApplication's destructor), and which a few such jobs would fill.
    bool ownThread = false;
};

// Runs `work()` off the UI thread, inside guarded(): an exception it throws is logged as
// the job failing. Then, on the UI thread (qApp's), `done` gets what it returned as a
// std::optional, empty if it threw; for work returning void, a bool, false if it threw.
// `done` is skipped if `context` has gone by then or the job's ticket is stale, so it
// may use `context` freely. `work` must not: it runs on another thread, maybe after
// `context` has gone. Give it copies of what it needs.
//
//   core::runOnWorker(this, {.category = "usdcc.assets", .what = "Testing the server", .ticket = m_tests.next()},
//                     [endpoint] { return assets::testEndpoint(endpoint); },
//                     [this](std::optional<assets::EndpointTest> test) { showTest(test); });
template <typename Work, typename Done>
void runOnWorker(QObject* context, WorkerJob job, Work work, Done done) {
    using Result = std::invoke_result_t<Work&>;
    const bool ownThread = job.ownThread;
    // Shared, so that neither has to be copyable for QThreadPool or invokeMethod.
    auto task = std::make_shared<Work>(std::move(work));
    auto finish = std::make_shared<Done>(std::move(done));
    auto run = [guard = QPointer<QObject>(context), job = std::move(job), task, finish]() {
        if constexpr (std::is_void_v<Result>) {
            const bool ok = guarded(job.category, job.what, [&] { (*task)(); });
            if (!QCoreApplication::instance()) return;  // quitting
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [guard, ticket = job.ticket, finish, ok]() {
                    if (guard && ticket.isCurrent()) (*finish)(ok);
                },
                Qt::QueuedConnection);
        } else {
            auto result = std::make_shared<std::optional<Result>>();
            guarded(job.category, job.what, [&] { result->emplace((*task)()); });
            if (!QCoreApplication::instance()) return;  // quitting
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [guard, ticket = job.ticket, finish, result]() {
                    if (guard && ticket.isCurrent()) (*finish)(std::move(*result));
                },
                Qt::QueuedConnection);
        }
    };
    if (ownThread) {
        std::thread(std::move(run)).detach();
    } else {
        QThreadPool::globalInstance()->start(std::move(run));
    }
}

}  // namespace usdcc::core
