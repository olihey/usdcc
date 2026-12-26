// Logging while the process ends (docs/done/LOGGING.md §2.2): background threads still post after
// main() has returned or exit() was called, the readers of NativeStreamCapture among them. A
// program of its own, as only a process that ends runs its static destructors. Exit code 0
// when every late record arrived.
#include "usdcc/core/console_log_sink.h"
#include "usdcc/core/log.h"
#include "usdcc/core/native_stream_capture.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

using usdcc::core::LogHub;
using usdcc::core::LogLevel;

namespace {
bool arrived(const std::string& message) {
    for (const auto& record : LogHub::instance().snapshot()) {
        if (record.message == message) return true;
    }
    return false;
}

bool arrivesSoon(const std::string& message) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!arrived(message)) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

// Ends the process itself, as a handler of exit() has no other say in the exit code.
void logAfterTheHub() {
    std::thread([] { LogHub::instance().log(LogLevel::Info, "usdcc", "usdcc.test", "late post"); }).join();
    std::printf("late line\n");
    const bool posted = arrived("late post");
    const bool captured = arrivesSoon("late line");
    if (!posted) usdcc::core::writeToOriginalStderr("FAILED: the post from a thread is missing\n");
    if (!captured) usdcc::core::writeToOriginalStderr("FAILED: the captured line is missing\n");
    std::_Exit(posted && captured ? 0 : 1);
}
}  // namespace

int main() {
    // Registered before the hub is made, so it runs after the destructor of a static made
    // with the hub or later.
    if (std::atexit(logAfterTheHub) != 0) return 1;
    LogHub::instance().addSink(std::make_shared<usdcc::core::ConsoleLogSink>(), false);
    // On the stack of a main() that exit() doesn't unwind, as in the app: never destroyed.
    const usdcc::core::NativeStreamCapture capture;
    if (!capture.isActive()) {
        usdcc::core::writeToOriginalStderr("FAILED: stdout isn't captured\n");
        std::_Exit(1);
    }
    std::exit(1);  // logAfterTheHub() has the say
}
