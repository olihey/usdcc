// Startup's last steps before the window shows: the plugins' code, and the panels, layout
// and session of last time.

#include "app_context.h"
#include "app_setup.h"
#include "command_line.h"

#include "usdcc/assets/activity.h"
#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/scripting/plugin_manager_side_panel.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/session_store.h"
#include "usdcc/ui/toast_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QDir>
#include <QFileInfo>
#include <QStatusBar>

namespace usdcc::app {

void activatePlugins(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::scripting::PythonRuntime& python = *ctx.python;
    usdcc::scripting::PluginManager& plugins = *ctx.plugins;
    usdcc::ui::WorkspaceLibrary& workspaceLibrary = *ctx.workspaceLibrary;
    usdcc::scripting::PluginManagerSidePanel* pluginPanel = ctx.pluginPanel;
    usdcc::ui::PeersController* peersController = ctx.peersController;

    // The plugins' code, with the menus and registries they add to in place,
    // and before the layout is restored, so their panels come back like the
    // built-in ones (docs/done/PLUGINS.md §3.3).
    plugins.setPeers(peersController);
    plugins.activate(python);
    pluginPanel->refresh();
    // What a studio config requires and isn't running (docs/done/STUDIO_CONFIG.md §7): said until
    // dismissed.
    for (const std::string& problem : plugins.requiredProblems()) {
        USDCC_LOG_TOAST_STICKY(usdcc::core::LogLevel::Error, "usdcc.plugins", "{}", problem);
    }
    // A plugin's workspaces/ folder, looked in after the settings' (docs/done/WORKSPACES.md §5).
    {
        QList<usdcc::ui::WorkspaceLibrary::Folder> folders;
        for (const usdcc::scripting::PluginInfo& plugin : plugins.plugins()) {
            if (plugin.state != usdcc::scripting::PluginState::Active) continue;
            const QString folder = QDir(usdcc::core::toQString(plugin.manifest.folder))
                                       .absoluteFilePath(QStringLiteral("workspaces"));
            if (QFileInfo(folder).isDir()) folders.append({folder, QString::fromStdString(plugin.manifest.name)});
        }
        if (!folders.isEmpty()) workspaceLibrary.setPluginFolders(folders);
    }
    if (const auto* crashed = plugins.find(plugins.crashedLastStart())) {
        window.statusBar()->showMessage(
            QObject::tr("The plugin %1 crashed the last start, so it's turned off. See View > Side Panels > Plugins.")
                .arg(QString::fromStdString(crashed->manifest.name)));
    }
    // Waits for the window to be visible. Nothing is installed without being asked.
    if (plugins.packagesPending()) {
        usdcc::core::ToastRequest request;
        request.title = QObject::tr("Python packages are needed").toStdString();
        request.body = QObject::tr("Some plugins or your own settings ask for packages that aren't installed.").toStdString();
        request.kind = usdcc::core::ToastKind::Warning;
        window.toasts()->show(request, {{QObject::tr("Install..."), [pluginPanel]() {
                                             pluginPanel->reveal();
                                             pluginPanel->installPackages();
                                         }}});
    }
}

void restoreSession(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;
    usdcc::ui::WorkspaceController& workspaces = *ctx.workspaces;
    usdcc::scripting::SessionController& sessions = *ctx.sessions;
    usdcc::ui::ViewPanelRegistry& panelTypes = ctx.panelTypes;
    const QStringList positional = ctx.commandLine.positionalArguments();

    // Every panel for this session must exist before restoring — see
    // MainWindow::restoreLayout()'s declaration for why: so the panels opened
    // from the Stages menu (or duplicated) last time are made again first,
    // showing their stage if it's open (the one from the command line).
    panelTypes.restorePanels(window.dockManager(), &window, [&stageManager](const QString& identifier) {
        for (const usdcc::usd::StageRefPtr& stage : stageManager.stages()) {
            if (stage->usdStage()->GetRootLayer()->GetIdentifier() == identifier.toStdString()) return stage;
        }
        return usdcc::usd::StageRefPtr();
    });
    // A first start has no layout saved: it gets the default workspace once the
    // window has settled (docs/done/WORKSPACES.md §6.3).
    const bool hadLayout = usdcc::ui::appSettings().contains(QStringLiteral("MainWindow/dockLayout"));
    window.restoreLayout();
    if (!hadLayout && ctx.startSession.isEmpty()) {
        QObject::connect(
            &window, &usdcc::ui::MainWindow::layoutSettled, &workspaces,
            [&workspaces]() {
                QString error;
                if (!workspaces.switchTo(QLatin1String(usdcc::ui::WorkspaceController::kDefaultId), &error)) {
                    USDCC_LOG_WARNING("usdcc.workspaces", "{}", error.toStdString());
                }
            },
            Qt::SingleShotConnection);
    }
    if (!ctx.startSession.isEmpty()) {
        usdcc::scripting::SessionController::LoadOptions options;
        options.atStart = true;
        options.interactive = false;
        options.discardUnsaved = true;
        QString error;
        if (sessions.load(ctx.startSession, options, &error) != usdcc::scripting::SessionController::LoadResult::Loaded) {
            USDCC_LOG_WARNING("usdcc.session", "Couldn't start with the session {}: {}", ctx.startSession.toStdString(),
                              error.toStdString());
        }
        // The stage named too, after the session. One the session opened already isn't
        // opened a second time: it's brought forward and made current, as Open as Stage does.
        if (!positional.isEmpty()) {
            if (const usdcc::usd::StageRefPtr open = openStageOfFile(stageManager, positional.front())) {
                bringStageForward(ctx, open);
            } else {
                usdcc::assets::allowHostOfUrl(positional.front().toStdString());
                stageManager.openStage(positional.front().toStdString());
            }
        }
    }
    // Now that the panels are those of the layout, and before the first frame, so that the setup's
    // renderer is the one it starts with.
    usdcc::usd::ViewportViewPanel::openWithStageSetup(ctx.initialStage.lock());
    // The Last session, as the window closes and while it's still on screen (§4.5).
    QObject::connect(&window, &usdcc::ui::MainWindow::closing, &window, [&sessions]() {
        QString error;
        if (!sessions.save(QLatin1String(usdcc::ui::session::kLastSessionName), sessions.takePreview(), false, &error)) {
            USDCC_LOG_WARNING("usdcc.session", "Couldn't save the Last session: {}", error.toStdString());
        }
    });
}

}  // namespace usdcc::app
