#include "usdcc/ui/event_guard.h"

#include "usdcc/core/log.h"
#include "usdcc/core/terminate_log.h"

#include <QMetaEnum>

#include <atomic>
#include <chrono>
#include <string>

namespace usdcc::ui {

namespace {
// "MouseButtonPress" for QEvent::MouseButtonPress; the number for a type Qt has no name for
// (a registered custom event).
std::string typeName(QEvent::Type type) {
    const char* name = QMetaEnum::fromType<QEvent::Type>().valueToKey(type);
    return name ? std::string(name) : std::to_string(int(type));
}

constexpr std::chrono::seconds kToastEvery{10};
}  // namespace

void reportEventException(QEvent::Type type, const std::exception_ptr& exception) {
    const std::string why = usdcc::core::describeException(exception);
    const std::string event = typeName(type);

    // Milliseconds since the first report, +1 so that 0 means "never".
    static const auto start = std::chrono::steady_clock::now();
    static std::atomic<long long> lastToast{0};
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() + 1;
    long long last = lastToast.load();
    const bool due = last == 0 || now - last >= std::chrono::duration_cast<std::chrono::milliseconds>(kToastEvery).count();
    if (due && lastToast.compare_exchange_strong(last, now)) {
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.app",
                        "Something went wrong ({}). What you were doing may not have finished; save your work under a new name.", why);
    }
    USDCC_LOG_ERROR("usdcc.app", "An exception was thrown while handling a {} event: {}", event, why);
}

}  // namespace usdcc::ui
