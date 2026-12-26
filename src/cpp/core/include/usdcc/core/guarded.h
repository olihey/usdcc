#pragma once

#include "usdcc/core/log.h"

#include <exception>
#include <string_view>

namespace usdcc::core {

// Runs `work` where an exception has nowhere to go: on a worker thread, out of which one
// ends the app (std::terminate), unlike one in a slot on the UI thread, which the app's
// event guard catches (docs/in-progress/STABILITY.md §2.3). One that escapes `work` is logged as an
// Error under `category`, saying it was `what`, and guarded() returns false; true when
// `work` returned. The caller still has to say it's done (a queued call back, a flag), so
// put that after the guarded() call, not inside `work`.
//
//   QThreadPool::globalInstance()->start([self] {
//       Result result;
//       core::guarded("usdcc.assets", "Refreshing the sources", [&] { result = refresh(); });
//       QMetaObject::invokeMethod(qApp, [self, result] { ... }, Qt::QueuedConnection);
//   });
template <typename Work>
bool guarded(std::string_view category, std::string_view what, Work&& work) {
    try {
        work();
        return true;
    } catch (const std::exception& error) {
        USDCC_LOG_ERROR(category, "{} failed: {}", what, error.what());
    } catch (...) {
        USDCC_LOG_ERROR(category, "{} failed", what);
    }
    return false;
}

}  // namespace usdcc::core
