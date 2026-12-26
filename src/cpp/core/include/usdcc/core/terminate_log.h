#pragma once

#include "usdcc/core/export.h"

#include <exception>
#include <string>

namespace usdcc::core {

// What an exception says, for the log: its what(), or that it isn't a std::exception.
// Empty for a null pointer (nothing was thrown).
USDCC_CORE_API std::string describeException(const std::exception_ptr& exception);

// Makes std::terminate say why in the log before the process ends
// (docs/in-progress/STABILITY.md §2.3).
//
// std::terminate is where an exception nobody caught ends up: thrown on a thread of its
// own, out of a noexcept function or a destructor, or past main(). By default the process
// just aborts, and the log's last line is whatever happened to come before. With this, a
// Fatal record names the exception first, and a Fatal record makes the hub flush every
// sink, so the log file has it. Then the handler there was before runs (abort, which is
// what a crash dump is taken from).
//
// Call it once the log is set up. Calling it again does nothing.
USDCC_CORE_API void installTerminateLog();

}  // namespace usdcc::core
