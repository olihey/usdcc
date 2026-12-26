#include <QApplication>

#if USDCC_FEATURE_UPDATES
#include "app_updates.h"
#endif
#include "app_context.h"
#include "app_setup.h"
#include "command_line.h"
#include "file_open_events.h"
#include "usdcc/app/startup.h"

#include <memory>
#include <optional>
#include <utility>

#include "usdcc/core/console_log_sink.h"
#include "usdcc/core/file_log_sink.h"
#include "usdcc/core/log.h"
#include "usdcc/core/native_stream_capture.h"
#include "usdcc/core/terminate_log.h"
#include "usdcc/ui/event_guard.h"
#include "usdcc/ui/qt_message_bridge.h"
#include "usdcc/usd/tf_diagnostic_bridge.h"

#include <QMessageBox>
#include <QTimer>

using usdcc::app::ScopedLogSink;

namespace {
// QApplication with a net under every event it delivers (docs/in-progress/STABILITY.md §2.3): an
// exception that an event handler or a slot lets out is logged and shown as a toast, and the
// app goes on. Without it, Qt has no way to carry the exception, and the app ends.
class Application : public QApplication {
public:
    using QApplication::QApplication;
    bool notify(QObject* receiver, QEvent* event) override {
        return usdcc::ui::deliverGuarded(event, [&]() { return QApplication::notify(receiver, event); });
    }
};
}  // namespace

int main(int argc, char** argv) {
#if USDCC_FEATURE_UPDATES
    // Before anything else, as Velopack asks: it may install a downloaded update and start
    // usdcc again instead (macOS and AppImage; on Windows the launcher does it).
    usdcc::app::AppUpdates::runStartup();
#endif
    // Logging comes first, so nothing logged during start-up is lost: records
    // wait in the hub's ring buffer until the log file (below) attaches and
    // replays them. USDCC_LOG sets levels, e.g. "debug" or
    // "info,usdcc.viewport=debug,usd=warning" (docs/done/LOGGING.md §3.1).
    usdcc::app::configureLogLevels("usdcc.app");
    // Then everything that would otherwise only reach stdout/stderr: the C
    // level streams themselves (TF_DEBUG, printf from libraries), OpenUSD's
    // diagnostics and Qt's messages (docs/done/LOGGING.md §6). All three outlive
    // everything below; the capture is restored last.
    std::optional<usdcc::core::NativeStreamCapture> nativeStreams(std::in_place);
    usdcc::usd::TfDiagnosticBridge usdDiagnostics;
    usdcc::ui::QtMessageBridge qtMessages;
    // And an exception nobody caught names itself in the log before the process ends.
    usdcc::core::installTerminateLog();
    // With the bridges in, neither OpenUSD nor Qt prints anything itself any
    // more, and stdout/stderr lead into the log; this keeps it all visible in
    // a terminal and the debugger (through the original stderr).
#ifdef NDEBUG
    const bool logToConsole = !qEnvironmentVariableIsEmpty("USDCC_LOG_STDERR");
#else
    const bool logToConsole = true;
#endif
    ScopedLogSink console(logToConsole ? std::make_shared<usdcc::core::ConsoleLogSink>() : nullptr);

    // Before QApplication: the OpenGL context the viewports and Storm want.
    usdcc::app::setDefaultSurfaceFormat();

    // The viewport is a native child window (QWidget::createWindowContainer),
    // and by default Qt then makes its siblings native too — including the
    // custom title bar, which then receives the mouse itself instead of the
    // main window's hit test, so dragging it no longer moves the window.
    // QWindowKit requires this attribute, set before QApplication exists.
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);

    Application app(argc, argv);
    // At once, so that none is missed; opened once the app runs (below).
    auto* fileOpenEvents = new usdcc::app::FileOpenEvents(&app);

    // Integration tests need isolation before settings, plugins, Python and layouts load.
    const bool testProfile = usdcc::app::applyTestProfile(app, QStringLiteral("usdcc"));

    usdcc::app::CommandLine commandLine(app);
    if (commandLine.endsWithMessage()) {
        // The help and the errors are for the terminal, not the log.
        nativeStreams.reset();
        commandLine.showMessageAndExit(app);
    }

    QString logFilePath;
    const auto fileLog = usdcc::app::openLogFile("usdcc.app", "usdcc", &logFilePath);

    // The studio's configs (docs/done/STUDIO_CONFIG.md), before the settings and everything else
    // they have a say in. One that is required and can't be read keeps usdcc from starting.
    if (QString problem; !usdcc::app::loadStudio("usdcc.app", commandLine.values(commandLine.studioConfig), testProfile, &problem)) {
        USDCC_LOG_ERROR("usdcc.app", "{}", problem.toStdString());
        usdcc::core::writeToOriginalStderr(problem.toStdString() + "\n");
        QMessageBox::critical(nullptr, QStringLiteral("usdcc"), problem);
        return 1;
    }

    usdcc::app::defineAppSettings(app);

    // The app's objects, in the order they're made below and destroyed in reverse: what the
    // window's panels point at outlives the window (app_context.h).
    usdcc::app::AppContext ctx(app, commandLine, logFilePath);
    usdcc::app::loadPlugins(ctx);
    usdcc::app::makeStagesAndPython(ctx);
    if (const std::optional<int> exitCode = usdcc::app::runUnattended(ctx)) return *exitCode;

    usdcc::app::makeWindow(ctx);
    usdcc::app::makeSessions(ctx);
    usdcc::app::registerPanelTypes(ctx);
    usdcc::app::openInitialStage(ctx);
    usdcc::app::showStagesAsTheyOpen(ctx);

    usdcc::app::buildFileMenu(ctx);
    usdcc::app::buildMenus(ctx);
    usdcc::app::buildDebugMenu(ctx);
    usdcc::app::buildHelpMenu(ctx);
    usdcc::app::addPluginsPanel(ctx);
    usdcc::app::setUpPeers(ctx);
    usdcc::app::setUpRenderNetwork(ctx);
    usdcc::app::connectDevTools(ctx);

    // The plugins' code, with the menus and registries they add to in place, and before the
    // layout is restored, so their panels come back like the built-in ones.
    usdcc::app::activatePlugins(ctx);
    usdcc::app::restoreSession(ctx);
    usdcc::app::setUpStatusBar(ctx);
    usdcc::app::showWindow(ctx);
    usdcc::app::prepareScripts(ctx);

    QTimer::singleShot(0, ctx.window.get(), [fileOpenEvents]() { fileOpenEvents->open(); });

    const int result = app.exec();
    usdcc::app::shutDown(ctx, result);
    return result;
}
