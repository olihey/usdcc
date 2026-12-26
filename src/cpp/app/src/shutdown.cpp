// After the event loop has ended: what has to happen while the app's objects are all still
// there, and a restart. The objects themselves go with the AppContext, after this.

#include "app_context.h"
#include "app_setup.h"
#include "command_line.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/usda_view.h"
#include "usdcc/usd/usda_view_panel.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>

#include <cstdlib>

namespace usdcc::app {

void shutDown(AppContext& ctx, int result) {
#if USDCC_FEATURE_EDITOR_LINK
    ctx.editorLink->close();  // before what it works on goes
#endif
#if USDCC_FEATURE_MCP
    ctx.mcp->stop();  // likewise
#endif
    // A USDA conversion still running (docs/done/PANEL_BUSY.md §5.3): USD can't stop it, and a
    // thread inside USD as the process ends can crash it. Up to 10 s, then out without static
    // destructors.
    if (usdcc::usd::UsdaView::runningConversions() > 0) {
        USDCC_LOG_INFO("usdcc.app", "Finishing a USDA conversion...");
        if (!usdcc::usd::UsdaView::waitForConversions(10000)) {
            USDCC_LOG_WARNING("usdcc.app", "A USDA conversion is still running: quitting without waiting for it");
            usdcc::core::LogHub::instance().flush();  // quick_exit runs no destructor, the file sink's neither
            std::quick_exit(result);
        }
    }
    usdcc::usd::setOpenStageHandler({});  // it holds the app's objects (the rest: ctx.hooks)
    usdcc::usd::UsdaViewPanel::setNewPanelHandler({});
    // The window is closed (and its layout saved) but its panels still exist.
    ctx.panelTypes.savePanels(ctx.window->dockManager());
    ctx.plugins->deactivate(*ctx.python);
    // A call that was queued (a plugin's QTimer.singleShot(0, ...), a queued signal) and that
    // no event loop will get to now holds a Python callable, which PySide lets go of through
    // Python. Left queued, ~QApplication would do that after Python has ended, and crash: what
    // usdcc_node had (src/cpp/node/src/main.cpp).
    QCoreApplication::removePostedEvents(nullptr, QEvent::MetaCall);
    if (ctx.restartRequested) {
        // The same app, with what it was started with that still applies.
        const QStringList arguments = ctx.restartArguments + ctx.commandLine.restartArguments();
        USDCC_LOG_INFO("usdcc.app", "Restarting: {}", arguments.join(QLatin1Char(' ')).toStdString());
        // An AppImage is mounted only while it runs: the new one is started from its file.
        QString program = QCoreApplication::applicationFilePath();
        const QString appDir = qEnvironmentVariable("APPDIR");
        const QString appImage = qEnvironmentVariable("APPIMAGE");
        if (!appDir.isEmpty() && program.startsWith(appDir + QLatin1Char('/')) && QFileInfo::exists(appImage)) program = appImage;
        if (!QProcess::startDetached(program, arguments)) {
            USDCC_LOG_ERROR("usdcc.app", "Couldn't start the app again");
        }
    }
#if USDCC_FEATURE_UPDATES
    // Restart Now on a downloaded update: Velopack's updater takes over once this process ends.
    ctx.updates->applyIfRequested();
#endif
}

}  // namespace usdcc::app
