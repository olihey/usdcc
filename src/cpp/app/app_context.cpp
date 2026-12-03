#include "app_context.h"

#include "usdcc/ui/session_store.h"

namespace usdcc::app {

bool AppContext::restart(const QStringList& arguments) {
    restartRequested = true;
    restartArguments = arguments;
    window->close();
    if (window->isVisible()) restartRequested = false;
    return restartRequested;
}

bool AppContext::restartWithLastSession() {
    return restart({QStringLiteral("--open-session"), QLatin1String(ui::session::kLastSessionName)});
}

}  // namespace usdcc::app
