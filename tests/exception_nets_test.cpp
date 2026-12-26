// The last nets under an exception nobody caught (docs/in-progress/STABILITY.md §2.3): what
// std::terminate logs, and the guard around the event loop's deliveries.
#include "test_harness.h"

#include "usdcc/core/log.h"
#include "usdcc/core/terminate_log.h"
#include "usdcc/ui/event_guard.h"

#include <QEvent>

#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

using usdcc::core::LogHub;
using usdcc::core::LogLevel;
using usdcc::core::LogRecord;

namespace {
struct Collect : usdcc::core::LogSink {
    std::mutex mutex;
    std::vector<LogRecord> records;
    void onRecord(const LogRecord& record) override {
        std::lock_guard lock(mutex);
        records.push_back(record);
    }
    int count(const std::string& text, LogLevel level) {
        std::lock_guard lock(mutex);
        int n = 0;
        for (const auto& record : records) n += record.level == level && record.message.find(text) != std::string::npos ? 1 : 0;
        return n;
    }
};

std::exception_ptr thrown(const std::function<void()>& thrower) {
    try {
        thrower();
    } catch (...) {
        return std::current_exception();
    }
    return nullptr;
}
}  // namespace

USDCC_TEST(describe_exception_says_what_was_thrown) {
    CHECK(usdcc::core::describeException(nullptr).empty(), "nothing for nothing thrown");
    const std::string known = usdcc::core::describeException(thrown([]() { throw std::runtime_error("the disk is full"); }));
    CHECK(known == "the disk is full", "a std::exception's what(): %s", known.c_str());
    const std::string other = usdcc::core::describeException(thrown([]() { throw 42; }));
    CHECK(other.find("isn't a std::exception") != std::string::npos, "anything else is said to be that: %s", other.c_str());
}

USDCC_TEST(event_guard_passes_a_delivery_through) {
    QEvent event(QEvent::User);
    int delivered = 0;
    CHECK(usdcc::ui::deliverGuarded(&event, [&]() { ++delivered; return true; }), "true stays true");
    CHECK(!usdcc::ui::deliverGuarded(&event, [&]() { ++delivered; return false; }), "false stays false");
    CHECK(delivered == 2, "each was delivered once (%d)", delivered);
}

USDCC_TEST(event_guard_catches_what_a_handler_throws) {
    auto sink = std::make_shared<Collect>();
    LogHub::instance().addSink(sink, false);

    QEvent press(QEvent::MouseButtonPress);
    bool reached = false;
    const bool handled = usdcc::ui::deliverGuarded(&press, [&]() -> bool {
        reached = true;
        throw std::runtime_error("the handler failed");
    });
    CHECK(reached && !handled, "the event counts as not handled");
    CHECK(sink->count("MouseButtonPress event: the handler failed", LogLevel::Error) == 1, "logged with the event's type and what()");

    // Thrown by something that isn't a std::exception, for an event type with no name, by a
    // handler that deleted its event.
    auto* custom = new QEvent(QEvent::Type(QEvent::User + 7));
    CHECK(!usdcc::ui::deliverGuarded(custom, [&]() -> bool {
        delete custom;
        throw 42;
    }),
          "caught too");
    CHECK(sink->count(std::to_string(int(QEvent::User) + 7) + " event: an exception that isn't a std::exception", LogLevel::Error) == 1,
          "logged by the type's number");

    LogHub::instance().removeSink(sink.get());
    // The first of them told the user; the second came too soon after it for another toast.
    int toasts = 0;
    {
        std::lock_guard lock(sink->mutex);
        for (const LogRecord& record : sink->records) toasts += record.message.find("Something went wrong") != std::string::npos ? 1 : 0;
    }
    CHECK(toasts == 1, "one toast for the two (%d)", toasts);
}
