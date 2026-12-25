// For studios and farm machines, with nobody there to click: install what's asked for, and
// exit without a window.

#include "app_context.h"
#include "app_setup.h"
#include "command_line.h"

#include "usdcc/core/log.h"
#include "usdcc/core/native_stream_capture.h"

#include <algorithm>
#include <string>

namespace usdcc::app {

std::optional<int> runUnattended(AppContext& ctx) {
    const CommandLine& commandLine = ctx.commandLine;
    // The plugins' Python packages (docs/done/PYTHON_PACKAGES.md).
    if (commandLine.isSet(commandLine.installPackages)) {
        const auto report = [](const std::string& line) {
            USDCC_LOG_INFO("usdcc.packages", "{}", line);
            // Not stdout, which the log captures once it has been set up.
            core::writeToOriginalStderr(line + "\n");
        };
        return ctx.plugins->installPackages(*ctx.python, report);
    }
#if USDCC_FEATURE_PACKS
    // The same for the optional packs (docs/in-progress/USD_PLUGINS.md §10): removed first, then
    // installed.
    if (commandLine.isSet(commandLine.installPacks) || commandLine.isSet(commandLine.removePacks)) {
        const auto report = [](const QString& line) {
            USDCC_LOG_INFO("usdcc.packs", "{}", line.toStdString());
            core::writeToOriginalStderr(line.toStdString() + "\n");
        };
        scripting::PythonRuntime& python = *ctx.python;
        AppPacks unattended({.store = ctx.packs.get(), .python = python.isAvailable() ? python.executable() : std::filesystem::path()});
        int code = 0;
        if (commandLine.isSet(commandLine.removePacks)) code = unattended.removeNow(commandLine.names(commandLine.removePacks), report);
        if (commandLine.isSet(commandLine.installPacks)) {
            QStringList wanted = commandLine.names(commandLine.installPacks);
            wanted.removeAll(QStringLiteral("chosen"));  // no names: the chosen ones
            code = std::max(code, unattended.installNow(wanted, report));
        }
        return code;
    }
#endif
    return std::nullopt;
}

}  // namespace usdcc::app
