// usdcc::core::runOnWorker() and Latest: work off the UI thread, its answer back on it,
// only while the context lives and the ticket is current (docs/CODE_ASSESSMENT.md §2.2).
#include "test_harness.h"

#include "usdcc/core/worker.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>

using usdcc::core::Latest;
using usdcc::core::runOnWorker;

namespace {
bool waitFor(const std::function<bool()>& done, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return done();
}

// Lets the pool finish and the queued answers arrive.
void settle() {
    for (int i = 0; i < 20; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(5);
    }
}
}  // namespace

USDCC_TEST(worker_answers_on_the_ui_thread) {
    QObject context;
    QThread* worked = nullptr;
    QThread* answered = nullptr;
    std::optional<int> got;
    runOnWorker(
        &context, {.category = "usdcc.test", .what = "Adding"},
        [&worked] {
            worked = QThread::currentThread();
            return 42;
        },
        [&](std::optional<int> value) {
            answered = QThread::currentThread();
            got = value;
        });
    CHECK(waitFor([&] { return got.has_value(); }) && *got == 42, "the answer arrives");
    CHECK(worked && worked != QCoreApplication::instance()->thread(), "worked elsewhere");
    CHECK(answered == QCoreApplication::instance()->thread(), "answered on the UI thread");

    bool threw = false, answeredThrow = false;
    runOnWorker(
        &context, {.category = "usdcc.test", .what = "Failing on purpose"},
        []() -> int { throw std::runtime_error("expected by the test"); },
        [&](std::optional<int> value) {
            answeredThrow = true;
            threw = !value;
        });
    CHECK(waitFor([&] { return answeredThrow; }) && threw, "an exception: logged, and an empty answer");

    std::optional<bool> ok;
    runOnWorker(&context, {.category = "usdcc.test", .what = "Nothing", .ownThread = true}, [] {}, [&](bool result) { ok = result; });
    CHECK(waitFor([&] { return ok.has_value(); }) && *ok, "void work on a thread of its own: true");
}

USDCC_TEST(worker_skips_a_gone_context_or_a_stale_ticket) {
    int answers = 0;
    {
        auto context = std::make_unique<QObject>();
        runOnWorker(
            context.get(), {.category = "usdcc.test", .what = "Slow"},
            [] {
                QThread::msleep(50);
                return 1;
            },
            [&](std::optional<int>) { ++answers; });
    }
    QThreadPool::globalInstance()->waitForDone();
    settle();
    CHECK(answers == 0, "the context went: no answer");

    QObject context;
    Latest latest;
    std::optional<int> last;
    for (int i = 1; i <= 3; ++i) {
        runOnWorker(
            &context, {.category = "usdcc.test", .what = "Asking", .ticket = latest.next()},
            [i] {
                QThread::msleep(10);
                return i;
            },
            [&](std::optional<int> value) {
                ++answers;
                last = value;
            });
    }
    QThreadPool::globalInstance()->waitForDone();
    settle();
    CHECK(answers == 1 && last == 3, "asked three times: only the last answer");

    const Latest::Ticket ticket = latest.next();
    CHECK(ticket.isCurrent(), "a new ticket is current");
    latest.drop();
    CHECK(!ticket.isCurrent() && Latest::Ticket().isCurrent(), "dropped: stale; one no Latest gave never is");
}
