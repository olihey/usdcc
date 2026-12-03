#include "usdcc/core/terminate_log.h"

#include "usdcc/core/log.h"

#include <atomic>
#include <cstdlib>

namespace usdcc::core {

std::string describeException(const std::exception_ptr& exception) {
    if (!exception) return {};
    try {
        std::rethrow_exception(exception);
    } catch (const std::exception& error) {
        return error.what();
    } catch (...) {
        return "an exception that isn't a std::exception";
    }
}

namespace {
std::terminate_handler s_previous = nullptr;
std::atomic<bool> s_terminating{false};

[[noreturn]] void logAndTerminate() {
    // Once: logging that throws, or a second thread ending up here, goes straight on.
    if (!s_terminating.exchange(true)) {
        try {
            const std::string why = describeException(std::current_exception());
            if (why.empty()) {
                USDCC_LOG_FATAL("usdcc.app", "The app is ending abnormally (std::terminate, with no exception)");
            } else {
                USDCC_LOG_FATAL("usdcc.app", "The app is ending: an exception nobody caught: {}", why);
            }
        } catch (...) {  // NOLINT(bugprone-empty-catch): already ending; logging is all it can try
        }
    }
    if (s_previous) s_previous();
    std::abort();
}
}  // namespace

void installTerminateLog() {
    static std::atomic<bool> installed{false};
    if (installed.exchange(true)) return;
    s_previous = std::set_terminate(logAndTerminate);
}

}  // namespace usdcc::core
