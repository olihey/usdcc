#include <QInputDialog>
#include <QApplication>

#if USDCC_FEATURE_PACKS
#include "app_packs.h"
#endif
#if USDCC_FEATURE_UPDATES
#include "app_updates.h"
#endif
#include "file_open_events.h"
#include "peers_send.h"
#include "startup.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <tuple>

#include "usdcc/ui/about_dialog.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/current_stage_tracker.h"
#include "usdcc/ui/log_panel.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/navigation.h"
#include "usdcc/ui/peer_rooms_debug_dialog.h"
#include "usdcc/ui/peers_controller.h"
#include "usdcc/ui/peers_side_panel.h"
#include "usdcc/ui/event_guard.h"
#include "usdcc/ui/qt_message_bridge.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/settings_dialog.h"
#include "usdcc/ui/theme.h"
#include "usdcc/ui/toast_manager.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/ui/workspace_applier.h"
#include "usdcc/ui/workspace_controller.h"
#include "usdcc/ui/workspace_library.h"

#include <DockAreaWidget.h>
#include <DockManager.h>

#include <QAction>
#include <QDesktopServices>
#include <QCommandLineParser>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QPushButton>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QStatusBar>
#include <QToolButton>
#include <QUrl>
#include <QSurfaceFormat>

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include "usdcc/core/console_log_sink.h"
#include "usdcc/core/file_log_sink.h"
#include "usdcc/core/log.h"
#include "usdcc/core/native_stream_capture.h"
#include "usdcc/core/terminate_log.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/version.h"
#include "usdcc/scripting/app_module.h"
#if USDCC_FEATURE_EDITOR_LINK
#include "usdcc/scripting/editor_link.h"
#endif
#include "usdcc/scripting/editor_setup.h"
#include "usdcc/scripting/pack_store.h"
#include "usdcc/scripting/plugin_manager.h"
#include "usdcc/scripting/plugin_manager_side_panel.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/python_settings.h"
#include "usdcc/scripting/script_runner.h"
#include "usdcc/scripting/script_editor_side_panel.h"
#include "usdcc/scripting/session_controller.h"
#include "usdcc/scripting/sessions_dialog.h"
#include "usdcc/scripting/startup_scripts.h"
#include "usdcc/scripting/validation_rule_files.h"
#include "usdcc/usd/attributes_view_panel.h"
#include "usdcc/usd/open_stage_options_dialog.h"
#include "usdcc/usd/asset_servers_editor.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/mdl_settings.h"
#include "usdcc/usd/mesh_import_actions.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/asset_environment.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_source_refresh.h"
#include "usdcc/assets/sources.h"
#include "usdcc/assets/studio_config.h"
#include "usdcc/assets/activity.h"
#include "usdcc/usd/close_stage_dialog.h"
#include "usdcc/usd/create_menu.h"
#include "usdcc/usd/physics_menu.h"
#include "usdcc/usd/current_stage_ui.h"
#include "usdcc/usd/dependencies_view_panel.h"
#include "usdcc/usd/curve_editor_view_panel.h"
#include "usdcc/usd/dope_sheet_view_panel.h"
#include "usdcc/usd/validation_view_panel.h"
#include "usdcc/usd/primvars_view_panel.h"
#include "usdcc/usd/property_sheet.h"
#include "usdcc/usd/schema_explorer_view_panel.h"
#include "usdcc/usd/schema_libraries.h"
#include "usdcc/usd/schema_library_editor.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/layer_editor_view_panel.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/recent_files.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/render/render_menu.h"
#include "usdcc/usd/render/render_network.h"
#include "usdcc/usd/render/render_queue.h"
#include "usdcc/usd/share/shared_stages.h"
#include "usdcc/usd/share/shared_stages_section.h"
#include "usdcc/usd/render/render_queue_panel.h"
#include "usdcc/usd/render/render_scheduler.h"
#include "usdcc/usd/render/render_settings_view_panel.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/render/swarm_panel.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/selection_menu.h"
#include "usdcc/usd/usda_preview_dialog.h"
#include "usdcc/usd/usda_view.h"
#include "usdcc/usd/usda_view_panel.h"

#include <cstdlib>
#include "usdcc/usd/variant_editor_dialog.h"
#include "usdcc/usd/log_test_messages.h"
#include "usdcc/usd/material_editor_view_panel.h"
#include "usdcc/usd/shader_nodes_dialog.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/usd_environment.h"
#include "usdcc/usd/usd_runtime_dialog.h"
#include "usdcc/usd/shading_preview_widget.h"
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/properties/data_type_gallery_dialog.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/stage_names.h"
#include "usdcc/usd/stage_opener.h"
#include "usdcc/usd/stages_menu.h"
#include "usdcc/usd/view_panels_menu.h"
#include "usdcc/usd/playback_controller.h"
#include "usdcc/usd/tf_diagnostic_bridge.h"
#include "usdcc/usd/timeline_bar.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_tool_bars.h"
#include "usdcc/usd/viewport_view_panel.h"

// MaterialX's version, for Help > About, when OpenUSD was built with it: its
// generated header is self-contained, so nothing else of MaterialX is needed.
#if __has_include(<MaterialXCore/Generated.h>)
#include <MaterialXCore/Generated.h>
#define USDCC_MATERIALX_STR2(x) #x
#define USDCC_MATERIALX_STR(x) USDCC_MATERIALX_STR2(x)
#define USDCC_MATERIALX_VERSION                                                                    \
    USDCC_MATERIALX_STR(MATERIALX_MAJOR_VERSION) "." USDCC_MATERIALX_STR(MATERIALX_MINOR_VERSION) "." \
        USDCC_MATERIALX_STR(MATERIALX_BUILD_VERSION)
#endif

using usdcc::app::ScopedLogSink;

namespace {
// QApplication with a net under every event it delivers (docs/STABILITY.md §2.3): an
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
    // "info,usdcc.viewport=debug,usd=warning" (docs/LOGGING.md §3.1).
    usdcc::app::configureLogLevels("usdcc.app");
    // Then everything that would otherwise only reach stdout/stderr: the C
    // level streams themselves (TF_DEBUG, printf from libraries), OpenUSD's
    // diagnostics and Qt's messages (docs/LOGGING.md §6). All three outlive
    // everything below; the capture is restored last.
    usdcc::core::NativeStreamCapture nativeStreams;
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

    // usdcc [--script file.py]... [--no-startup-scripts] [--no-plugins] [--open-session name]
    // [--plugin-path folder]... [stage] (docs/SCRIPTING.md §6, docs/PLUGINS.md §2). Qt's own options (-platform, ...) are already
    // gone from the arguments here.
    QCommandLineParser commandLine;
    commandLine.setApplicationDescription(QObject::tr("usdcc, a USD editor"));
    commandLine.addHelpOption();
    const QCommandLineOption scriptOption(
        QStringLiteral("script"), QObject::tr("Run <file> once the window is up, after the startup scripts. Repeatable."),
        QObject::tr("file"));
    const QCommandLineOption noStartupScriptsOption(QStringLiteral("no-startup-scripts"),
                                                    QObject::tr("Don't run the scripts in the startup folder."));
    const QCommandLineOption noPluginsOption(QStringLiteral("no-plugins"),
                                             QObject::tr("Don't load any plugins, to start clean when one breaks the app."));
    const QCommandLineOption pluginPathOption(
        QStringLiteral("plugin-path"), QObject::tr("Also look for plugins in the folders inside <folder>. Repeatable."),
        QObject::tr("folder"));
    commandLine.addOption(scriptOption);
    commandLine.addOption(noStartupScriptsOption);
    commandLine.addOption(noPluginsOption);
    commandLine.addOption(pluginPathOption);
    const QCommandLineOption studioConfigOption(
        QStringLiteral("studio-config"),
        QObject::tr("Also use the studio config at <file>, a path or an https:// URL (docs/STUDIO_CONFIG.md). Repeatable."),
        QObject::tr("file"));
    commandLine.addOption(studioConfigOption);
    const QCommandLineOption sessionOption(
        QStringLiteral("open-session"),
        QObject::tr("Start with a session: its name, or a session file's path (docs/SESSIONS.md)."),
        QObject::tr("name"));
    commandLine.addOption(sessionOption);
    const QCommandLineOption installPackagesOption(
        QStringLiteral("install-plugin-packages"),
        QObject::tr("Install the Python packages the plugins ask for, and exit. Exit code: 0 done, 2 some left out, 1 failed."));
    commandLine.addOption(installPackagesOption);
#if USDCC_FEATURE_PACKS
    // For farm machines too (docs/USD_PLUGINS.md §10): a render node loads the packs the app installed.
    const QCommandLineOption installPacksOption(
        QStringLiteral("install-packs"),
        QObject::tr("Install optional packs for this version of usdcc, and exit: their names, separated by commas, or "
                    "\"chosen\" for those chosen in View > Side Panels > Plugins. Exit code: 0 done, 2 some aren't offered, 1 failed."),
        QObject::tr("names"));
    const QCommandLineOption removePacksOption(
        QStringLiteral("remove-packs"),
        QObject::tr("Remove optional packs, and exit: their names, separated by commas."), QObject::tr("names"));
    commandLine.addOption(installPacksOption);
    commandLine.addOption(removePacksOption);
#endif
#if USDCC_FEATURE_EDITOR_LINK
    const QCommandLineOption noEditorLinkOption(QStringLiteral("no-editor-link"),
                                                QObject::tr("Don't let editors connect this time (docs/VSCODE.md)."));
    commandLine.addOption(noEditorLinkOption);
#endif
    commandLine.addPositionalArgument(QStringLiteral("stage"), QObject::tr("A USD file to open."),
                                      QStringLiteral("[stage]"));
    // Shows a message box and exits for --help and unknown options.
    commandLine.process(app);

    QString logFilePath;
    const auto fileLog = usdcc::app::openLogFile("usdcc.app", "usdcc", &logFilePath);

    // The studio's configs (docs/STUDIO_CONFIG.md), before the settings and everything else
    // they have a say in. One that is required and can't be read keeps usdcc from starting.
    if (QString problem; !usdcc::app::loadStudio("usdcc.app", commandLine.values(studioConfigOption), testProfile, &problem)) {
        USDCC_LOG_ERROR("usdcc.app", "{}", problem.toStdString());
        usdcc::core::writeToOriginalStderr(problem.toStdString() + "\n");
        QMessageBox::critical(nullptr, QStringLiteral("usdcc"), problem);
        return 1;
    }

    // Preferences (docs/SETTINGS.md) from usdcc.ini, USD's environment, the OCIO config, and
    // the Python and plugins settings (shared with usdcc_node, startup.h).
    usdcc::app::installSettings();
    usdcc::ui::theme::apply(app);
    usdcc::scripting::SessionController::defineSettings();
#if USDCC_FEATURE_UPDATES
    // Settings > Updates (docs/UPDATES.md §4).
    usdcc::app::AppUpdates::defineSettings();
#endif
#if USDCC_FEATURE_PACKS
    // Settings > Updates > Packs (docs/USD_PLUGINS.md §10).
    usdcc::app::AppPacks::defineSettings();
#endif
    // Settings > Viewport's grid and background, there before any viewport opens.
    usdcc::usd::defineViewportDisplaySettings();
    usdcc::usd::defineMaterialPreviewSettings();
    // Settings > Navigation: the mouse scheme every view goes by (docs/NAVIGATION.md).
    usdcc::ui::defineNavigationSettings();

    // Reads the plugins' manifests and registers their USD files, running none
    // of their code. Before anything can make a stage: USD's schema registry
    // doesn't take in a plugin's schemas once it exists (docs/PLUGINS.md §3.1).
    // The packs usdcc downloaded (docs/USD_PLUGINS.md §10) are plugins too, made loadable
    // first; `packs` holds them in use for as long as the app runs.
    usdcc::scripting::PackStore packs(usdcc::scripting::PackStore::defaultOptions());
    bool loadPlugins = !commandLine.isSet(noPluginsOption);
#if USDCC_FEATURE_PACKS
    // --install-packs and --remove-packs load none: a pack this process had loaded couldn't
    // be removed by it.
    if (commandLine.isSet(installPacksOption) || commandLine.isSet(removePacksOption)) loadPlugins = false;
#endif
    usdcc::scripting::PluginManager plugins(usdcc::app::pluginOptions(commandLine.values(pluginPathOption), loadPlugins, packs));
    plugins.scan();
    // The schema libraries in the plugins' USD folders, and Settings > Assets.
    usdcc::app::configurePluginUsd(plugins);
    // Settings > Materials > MDL, and the MDL modules in its folders for the Material Editor
    // (docs/MATERIAL_EDITOR.md §3.5). After the scan, as Sdr is created by the first use.
    usdcc::usd::defineMdlSettings();
    // Settings > Viewport > Renderer: its choices are the render delegates, the packs' too.
    usdcc::usd::defineViewportRendererSetting();
    // Settings > Renderers: each render delegate's own settings, all of them listed only
    // when the dialog opens, as some take a while (a viewport defines its renderer's itself).
    // Final renders (docs/FINAL_RENDER.md): Settings > Final Render, and every Hydra render
    // delegate as a renderer (Arnold's too, set up above). Plugins add theirs when they start.
    usdcc::app::registerRenderers();
    usdcc::ui::SettingsDialog::setBeforeShow([]() {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        usdcc::usd::defineRendererSettings();
        QApplication::restoreOverrideCursor();
    });

    // Declared before `window` (and so destroyed after it, per C++'s
    // reverse-construction-order rule) since the viewport panel created
    // below is parented into `window` and holds usdcc::core::Signal
    // connections to this (see stage_manager.h). Owned here (the app's
    // composition root) rather than by MainWindow, which stays decoupled
    // from any one specific StageManager instance.
    usdcc::usd::StageManager stageManager;
    // File > Open Recent lists what's opened from here on, however it's opened,
    // the stage on the command line included.
    usdcc::usd::defineRecentFilesSetting(&app);
    const auto recentFilesConnection = usdcc::usd::rememberOpenedStages(stageManager);
    auto undoManager = std::make_shared<usdcc::usd::UndoManager>();
    undoManager->trackSelection(stageManager);  // selecting is undone and redone too
    // The ViewPanel types the Stages menu (and the viewport for a newly opened
    // stage) can create; filled in below, once the tool set exists. Declared
    // before `window` so it outlives the menu that reads it.
    usdcc::ui::ViewPanelRegistry panelTypes;

    // The embedded Python (docs/SCRIPTING.md §3). Declared after the stage
    // manager and before the window, so it is finalized after the panels are
    // gone but while the stages Python may still reference exist. If it
    // can't start, it says why in the log and the app runs without scripting.
    usdcc::scripting::PythonRuntime python;

    // For studios and farm machines, with nobody there to click (docs/PYTHON_PACKAGES.md).
    if (commandLine.isSet(installPackagesOption)) {
        const auto report = [](const std::string& line) {
            USDCC_LOG_INFO("usdcc.packages", "{}", line);
            // Not stdout, which the log captures once it has been set up.
            usdcc::core::writeToOriginalStderr(line + "\n");
        };
        return plugins.installPackages(python, report);
    }
#if USDCC_FEATURE_PACKS
    // The same for the optional packs (docs/USD_PLUGINS.md §10): removed first, then installed.
    if (commandLine.isSet(installPacksOption) || commandLine.isSet(removePacksOption)) {
        const auto report = [](const QString& line) {
            USDCC_LOG_INFO("usdcc.packs", "{}", line.toStdString());
            usdcc::core::writeToOriginalStderr(line.toStdString() + "\n");
        };
        const auto names = [&commandLine](const QCommandLineOption& option) {
            QStringList list;
            for (const QString& value : commandLine.values(option)) {
                for (const QString& name : value.split(QLatin1Char(','), Qt::SkipEmptyParts)) list << name.trimmed();
            }
            return list;
        };
        usdcc::app::AppPacks unattended({.store = &packs, .python = python.isAvailable() ? python.executable() : std::filesystem::path()});
        int code = 0;
        if (commandLine.isSet(removePacksOption)) code = unattended.removeNow(names(removePacksOption), report);
        if (commandLine.isSet(installPacksOption)) {
            QStringList wanted = names(installPacksOption);
            wanted.removeAll(QStringLiteral("chosen"));  // no names: the chosen ones
            code = std::max(code, unattended.installNow(wanted, report));
        }
        return code;
    }
#endif

    usdcc::ui::MainWindow window;
    window.logPanel()->setLogFile(logFilePath);

    // The editing tools and which is active, shared by every viewport and
    // driven by the tool rail / options bar in the main window's layout (the
    // toolbars are owned by `window`).
    auto toolSet = std::make_shared<usdcc::tools::ToolSet>();
    new usdcc::usd::ViewportToolBars(&window, toolSet, &stageManager);
    // The timeline (docs/ANIMATION.md §4.2, §4.3): one transport, on the current stage,
    // in a bar under the dock area. Both are the window's.
    auto* playback = new usdcc::usd::PlaybackController(&stageManager, &window);
    playback->addActions(&window);
    auto* timelineBar = new usdcc::usd::TimelineBar(playback, undoManager, &window);
    timelineBar->addActions(&window);  // Set Key, Next Key, Previous Key (docs/ANIMATION.md phase 2)
    window.setBottomBar(timelineBar, QObject::tr("Timeline"));
    // F: fit the active viewport to the selection, or to the whole stage.
    usdcc::usd::ViewportViewPanel::addFitToViewAction(&window);
    // The active viewport's HUD on or off (no key until one is set).
    usdcc::usd::ViewportViewPanel::addToggleHudAction(&window);
    // Shift+F: fit every viewport on screen (docs/WORKSPACES.md §3.5.7).
    QAction* fitAllViewsAction = usdcc::usd::ViewportViewPanel::addFitAllViewsAction(&window);

    // Workspaces (docs/WORKSPACES.md): predefined layouts of the view panels, from JSON
    // files in folders; the title bar's button switches between them. The app's three
    // fixed panels are only ever closed, never deleted (sessions count on them).
    usdcc::ui::WorkspaceLibrary workspaceLibrary;
    usdcc::ui::WorkspaceController workspaces(
        {&window, &panelTypes, &stageManager,
         {QStringLiteral("Viewport"), QStringLiteral("Outliner"), QStringLiteral("Attributes")}},
        &workspaceLibrary);
    workspaces.setFitAllViewsAction(fitAllViewsAction);
    window.addTitleBarWidget(workspaces.createButton(&window));

    // Scripts reach the app's stages, undo history, tools, window and view
    // panel types through these (usdcc.usd / usdcc.app / usdcc.tools,
    // docs/SCRIPTING.md §4, §8) until this goes out of scope, before the tool
    // set does. ScriptRunner makes each run one undo step per stage it
    // changes. Python view panel types registered in panelTypes outlive the
    // interpreter; they let go of their Python class without it.
    // Sessions (docs/SESSIONS.md). While one loads, a stage opened doesn't get a
    // viewport of its own (below): the session says which panels there are.
    bool sessionLoading = false;
    bool restartRequested = false;
    QStringList restartArguments;
    usdcc::scripting::SessionController::Context sessionContext;
    sessionContext.stageManager = &stageManager;
    sessionContext.window = &window;
    sessionContext.panelTypes = &panelTypes;
    sessionContext.plugins = &plugins;
    sessionContext.python = &python;
    sessionContext.fixedPanels = {QStringLiteral("Viewport"), QStringLiteral("Outliner"), QStringLiteral("Attributes")};
    sessionContext.setLoading = [&sessionLoading](bool loading) { sessionLoading = loading; };
    sessionContext.workspace = [&workspaces]() { return workspaces.currentId(); };
    sessionContext.setWorkspace = [&workspaces](const QString& id) { workspaces.setCurrentId(id); };
    sessionContext.packRemoved = [&packs](const QString& pack) {
        const std::vector<std::string> removed = packs.removed();
        return std::find(removed.begin(), removed.end(), pack.toStdString()) != removed.end();
    };
    // Restart and Load (§4.3): closes the window, asking what closing asks, and once
    // the app has quit starts it again with `arguments` (end of main()).
    sessionContext.restart = [&window, &restartRequested, &restartArguments](const QStringList& arguments) {
        restartRequested = true;
        restartArguments = arguments;
        window.close();
        if (window.isVisible()) restartRequested = false;
        return restartRequested;
    };
    usdcc::scripting::SessionController sessions(sessionContext);

    const usdcc::scripting::AppContextScope scriptingContext(
        {&stageManager, undoManager.get(), toolSet.get(), &window, &panelTypes, &plugins, &sessions, &workspaces, playback});
    usdcc::scripting::ScriptRunner scriptRunner(python, stageManager, *undoManager);
    // Docked on the right until the user moves it (a saved layout wins).
    auto* scriptEditor = new usdcc::scripting::ScriptEditorSidePanel(python, scriptRunner);
    window.addSidePanel(scriptEditor, Qt::RightDockWidgetArea);
    sessions.setScriptEditor(scriptEditor);

    // Panels created on demand get a "<type> - <stage>" title and a unique
    // objectName (see ViewPanelRegistry::open()); the three startup panels
    // below keep their plain names, which saved layouts refer to. Viewports
    // drop the stage from their title and are just "Viewport".
    panelTypes.add(QStringLiteral("viewport"), QObject::tr("Viewport"),
                   [&stageManager, toolSet, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& /*title*/,
                                                          QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::ViewportViewPanel(&stageManager, stage, toolSet, undoManager,
                                                                QObject::tr("Viewport"), parent);
                   });
    panelTypes.add(QStringLiteral("outliner"), QObject::tr("Outliner"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::OutlinerViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("attributes"), QObject::tr("Attributes"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::AttributesViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("layers"), QObject::tr("Layers"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::LayerEditorViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("usda"), QObject::tr("USDA"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                   QWidget* parent) -> usdcc::ui::ViewPanel* {
                       auto* panel = new usdcc::usd::UsdaViewPanel(&stageManager, stage, title, parent);
                       panel->setUndoManager(undoManager);  // Edit's Apply is one undo step
                       return panel;
                   });
    panelTypes.add(QStringLiteral("materialEditor"), QObject::tr("Material Editor"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::MaterialEditorViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("renderSettings"), QObject::tr("Render Settings"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::render::RenderSettingsViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    panelTypes.add(QStringLiteral("dependencies"), QObject::tr("Dependencies"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::DependenciesViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    // The keys of animated prims, to move, scale, copy and delete (docs/ANIMATION.md phase 3).
    panelTypes.add(QStringLiteral("dopeSheet"), QObject::tr("Dope Sheet"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::DopeSheetViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    // Animated values as curves, with splines to shape them (docs/ANIMATION.md phase 4).
    panelTypes.add(QStringLiteral("curveEditor"), QObject::tr("Curve Editor"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::CurveEditorViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    // Validation profiles (docs/VALIDATION.md §6), before a panel shows them.
    {
        std::vector<std::filesystem::path> folders = usdcc::scripting::ValidationRuleFiles::defaultFolders();
        const std::filesystem::path user = folders.front();
        folders.erase(folders.begin());
        for (const usdcc::scripting::PluginInfo& plugin : plugins.plugins()) {
            folders.push_back(plugin.manifest.folder / "validation");
        }
        usdcc::usd::validation::ProfileLibrary::instance().setFolders(user, std::move(folders));
    }
    // What OpenUSD's validators say about the stage (docs/VALIDATION.md).
    panelTypes.add(QStringLiteral("validation"), QObject::tr("Validation"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::ValidationViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    const auto showValidation = [&window, &panelTypes](const usdcc::usd::StageRefPtr& stage) {
        usdcc::usd::ValidationViewPanel* panel = nullptr;
        for (auto* each : window.findChildren<usdcc::usd::ValidationViewPanel*>()) {
            if (each->currentStage() == stage && !each->isClosed()) panel = each;
        }
        if (!panel) {
            panel = qobject_cast<usdcc::usd::ValidationViewPanel*>(
                panelTypes.open(QStringLiteral("validation"), stage, window.dockManager(), &window));
        }
        if (panel) {
            panel->setAsCurrentTab();
            panel->raise();
        }
        return panel;
    };
    usdcc::usd::PrimMenuEntries::instance().add({"usdcc.validate", QObject::tr("Validate"),
                                                 [showValidation](const usdcc::usd::PrimMenuContext& context) {
                                                     if (auto* panel = showValidation(context.stage)) panel->run(context.paths);
                                                 },
                                                 nullptr});
    // A prim's primvars, and views of the one picked (docs/PRIMVAR_VIEWER.md §8).
    panelTypes.add(QStringLiteral("primvars"), QObject::tr("Primvars"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::PrimvarsViewPanel(&stageManager, stage, undoManager, title, parent);
                   });
    {
        // Each view as a panel of its own, the built-in ones and those plugins add, now or later.
        auto viewPanelTypes = std::make_shared<std::set<QString>>();
        const auto syncViewPanels = [&panelTypes, &stageManager, viewPanelTypes, undoManager]() {
            std::set<QString> now;
            for (const usdcc::usd::PrimvarViewType& type : usdcc::usd::PrimvarViews::instance().types()) {
                const QString id = usdcc::usd::PrimvarViews::panelTypeId(type.id);
                now.insert(id);
                const QString viewId = type.id;
                panelTypes.add(id, QObject::tr("Primvar %1").arg(type.label),
                               [&stageManager, viewId, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                                    QWidget* parent) -> usdcc::ui::ViewPanel* {
                                   return new usdcc::usd::PrimvarViewPanel(&stageManager, stage, viewId, title, parent, undoManager);
                               });
            }
            for (const QString& id : *viewPanelTypes) {
                if (!now.count(id)) panelTypes.remove(id);
            }
            *viewPanelTypes = std::move(now);
        };
        syncViewPanels();
        QObject::connect(&usdcc::usd::PrimvarViews::instance(), &usdcc::usd::PrimvarViews::changed, &window, syncViewPanels);
        usdcc::usd::PrimvarsViewPanel::Hooks primvarHooks;
        primvarHooks.openView = [&window, &panelTypes](const QString& viewId, const usdcc::usd::StageRefPtr& stage) {
            panelTypes.open(usdcc::usd::PrimvarViews::panelTypeId(viewId), stage, window.dockManager(), &window);
        };
        // Every viewport on the stage, each keeping its own colorizer and lighting for the same primvar.
        primvarHooks.colorViewports = [&window](const usdcc::usd::StageRefPtr& stage, const std::string& primvar) {
            for (auto* viewport : window.findChildren<usdcc::usd::ViewportViewPanel*>()) {
                if (viewport->currentStage() != stage || viewport->isClosed()) continue;
                usdcc::usd::PrimvarColoring coloring = viewport->primvarColoring();
                if (coloring.primvar != primvar) coloring = usdcc::usd::PrimvarColoring{{}, {}, {}, -1, coloring.lit};
                coloring.primvar = primvar;
                viewport->setPrimvarColoring(coloring);
            }
        };
        usdcc::usd::PrimvarsViewPanel::setHooks(std::move(primvarHooks));
        usdcc::usd::PropertySheet::setShowPrimvars([&window, &panelTypes](const usdcc::usd::StageRefPtr& stage, const std::string& primvar) {
            if (!stage) return;
            usdcc::usd::PrimvarsViewPanel* panel = nullptr;
            for (auto* each : window.findChildren<usdcc::usd::PrimvarsViewPanel*>()) {
                if (each->currentStage() == stage && !each->isClosed()) panel = each;
            }
            if (!panel) {
                panel = qobject_cast<usdcc::usd::PrimvarsViewPanel*>(
                    panelTypes.open(QStringLiteral("primvars"), stage, window.dockManager(), &window));
            }
            if (!primvar.empty()) stage->setPrimvarFocus(primvar);
            if (panel) {
                panel->setAsCurrentTab();
                panel->raise();
            }
        });
    }
    // The schemas USD has registered (docs/SCHEMAS.md §4).
    panelTypes.add(QStringLiteral("schemas"), QObject::tr("Schemas"),
                   [&stageManager, undoManager](const usdcc::usd::StageRefPtr& stage, const QString& title,
                                                 QWidget* parent) -> usdcc::ui::ViewPanel* {
                       return new usdcc::usd::SchemaExplorerViewPanel(&stageManager, stage, undoManager, title, parent);
                   });

    // The stage passed on the command line, if any. Without one (or if it
    // failed to open) the app starts with no stage: the panels below are
    // empty, with their Stage dropdowns disabled, until one is opened.
    const QStringList positional = commandLine.positionalArguments();
    // A session to start with (docs/SESSIONS.md §4.5): --open-session, or the Last session
    // when Settings > Files > Sessions > On start says so. A stage named too opens after it.
    QString startSession = commandLine.value(sessionOption);
    if (startSession.isEmpty() && usdcc::scripting::SessionController::loadsLastSessionAtStart() &&
        usdcc::ui::SessionStore().contains(QLatin1String(usdcc::ui::session::kLastSessionName))) {
        startSession = QLatin1String(usdcc::ui::session::kLastSessionName);
    }
    // Configurations from a URL are fetched in the background (docs/ASSET_SOURCES.md §7).
    usdcc::assets::setFetchSourcesAtLoad(false);
    // Before the stage named on the command line opens: a server its environment doesn't
    // have, which another has, is offered (docs/ASSET_SOURCES.md §4), and the environment
    // remembered for its folder is used. Per folder in this profile's data.
    usdcc::usd::installAssetEnvironmentOffer(&window, &stageManager);
    usdcc::usd::setAssetFolderFile(QDir(usdcc::ui::userDataFolder())
                                       .filePath(QStringLiteral("asset-folders.json"))
                                       .toStdString());
    usdcc::usd::StageRefPtr initialStage;
    if (!positional.isEmpty() && startSession.isEmpty()) {
        // A URL given on the command line: its host may be contacted, for this session.
        usdcc::assets::allowHostOfUrl(positional.front().toStdString());
        initialStage = stageManager.openStage(positional.front().toStdString());
    }
    if (positional.size() > 1) {
        USDCC_LOG_WARNING("usdcc.app", "Only one stage can be opened from the command line; ignored {}",
                          positional.mid(1).join(QStringLiteral(", ")).toStdString());
    }

    // The center dock area is established here (rather than by MainWindow)
    // since it's the first USD-dependent panel — see MainWindow's comment on
    // why it no longer seeds a stand-in there itself.
    auto* viewport =
        new usdcc::usd::ViewportViewPanel(&stageManager, initialStage, toolSet, undoManager, "Viewport", &window);
    auto* centerArea = window.dockManager()->addDockWidget(ads::CenterDockWidgetArea, viewport);

    auto* outliner = new usdcc::usd::OutlinerViewPanel(&stageManager, initialStage, undoManager, "Outliner", &window);
    window.dockManager()->addDockWidgetTabToArea(outliner, centerArea);

    auto* attributes = new usdcc::usd::AttributesViewPanel(&stageManager, initialStage, undoManager, "Attributes", &window);
    window.dockManager()->addDockWidgetTabToArea(attributes, centerArea);

    // Their types, so their duplicates are made again after a restart too
    // (ViewPanelRegistry::savePanels()).
    viewport->setProperty(usdcc::ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("viewport"));
    outliner->setProperty(usdcc::ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("outliner"));
    attributes->setProperty(usdcc::ui::ViewPanelRegistry::kTypeProperty, QStringLiteral("attributes"));

    // Every stage opened from here on (e.g. via File > Open Stage below) is
    // shown in one viewport, which is brought to the front: a viewport with no
    // stage if there is one (one on screen first, else a closed one, which is
    // reopened), otherwise a new viewport (ViewPanelRegistry::open()).
    // Viewports leave this choice to this handler (see
    // ViewportViewPanel::adoptsOpenedStage()); other empty panels switch to the
    // stage themselves. Safe from double-handling initialStage: its
    // stageOpened already fired synchronously above, before this connection
    // existed. Kept alive for the whole app lifetime by living in main()'s
    // own scope.
    //
    // The panels are looked up at call time through the dock manager — which
    // also knows floating panels and no longer lists one File > Close Stage is
    // deleting — rather than captured here: restoreLayout() below can rebuild
    // the dock area tree, and panels come and go.
    //
    // That viewport is focused and the stage made current (docs/
    // CURRENT_STAGE.md), as the stage just opened is the one being looked at:
    // bringing a tab to the front doesn't move ADS's focus, so the panel
    // focused before would otherwise keep its stage current.
    // Opens off the UI thread behind a progress dialog (the stage named on the
    // command line, above, deliberately just blocks instead: there is no window
    // yet). Owned by `window`. Made before the handler below, which asks it how a
    // stage is being opened (Open Stage with Options, docs/WORKSPACES.md §8).
    auto* stageOpener = new usdcc::usd::StageOpener(&stageManager, &window);
    auto viewportOnStageOpened = stageManager.stageOpened.connect(
        [&window, &panelTypes, &stageManager, &sessionLoading, stageOpener](const usdcc::usd::StageRefPtr& stage) {
            // While Save Stage As puts the new file in the old stage's panels, the stage
            // it opens gets no viewport of its own.
            if (sessionLoading || usdcc::usd::isSwitchingStage()) return;
            // Open Stage with Options, Make current off: its viewport goes behind, and
            // the current stage stays (docs/WORKSPACES.md §8.2).
            const usdcc::usd::StageOpener::Options* opening = stageOpener->adopting();
            const bool behind = opening && opening->makeCurrent == usdcc::usd::StageOpener::Options::MakeCurrent::No;
            auto focus = [&](usdcc::ui::ViewPanel* panel) {
                if (behind) return;
                if (panel) window.dockManager()->setDockWidgetFocused(panel);
                stageManager.setCurrentStage(stage);
            };
            usdcc::usd::ViewportViewPanel* empty = nullptr;
            for (ads::CDockWidget* dockWidget : window.dockManager()->dockWidgetsMap()) {
                auto* existing = qobject_cast<usdcc::usd::ViewportViewPanel*>(dockWidget);
                // One following the current stage isn't free: it shows whatever's current.
                if (!existing || existing->followsCurrentStage()) {
                    continue;
                }
                if (!existing->currentStage() && (!empty || (empty->isClosed() && !existing->isClosed()))) {
                    empty = existing;
                }
            }

            if (empty) {
                if (empty->isClosed()) {
                    empty->toggleView(true);
                }
                empty->setStage(stage);
                if (!behind) empty->setAsCurrentTab();
                focus(empty);
                return;
            }

            // Every viewport follows the current stage (Appearance > Follow Current Stage):
            // one on screen shows the stage once it's current, and a new one would only
            // show the same. Made current behind the others, it waits in the Stages menu.
            if (usdcc::ui::ViewPanelRegistry::followsCurrentStageByDefault(QStringLiteral("viewport"))) {
                usdcc::ui::ViewPanel* following = nullptr;
                for (ads::CDockWidget* dockWidget : window.dockManager()->dockWidgetsMap()) {
                    auto* existing = qobject_cast<usdcc::usd::ViewportViewPanel*>(dockWidget);
                    if (existing && !existing->isClosed() && existing->followsCurrentStage()) {
                        following = existing;
                        break;
                    }
                }
                if (following) {
                    if (!behind) following->setAsCurrentTab();
                    focus(following);
                    return;
                }
            }

            // A new viewport, as a tab of the workspace's viewport area (§7.3); without
            // one, beside any viewport.
            ads::CDockManager* docks = window.dockManager();
            usdcc::ui::ViewPanel* made = nullptr;
            if (ads::CDockAreaWidget* area = usdcc::ui::workspace::viewportArea(docks)) {
                ads::CDockWidget* front = area->currentDockWidget();
                made = panelTypes.create(QStringLiteral("viewport"), stage, docks, &window);
                if (made) {
                    docks->addDockWidgetTabToArea(made, area);
                    if (behind && front) {
                        front->setAsCurrentTab();
                    } else {
                        made->setAsCurrentTab();
                    }
                }
            } else {
                made = panelTypes.open(QStringLiteral("viewport"), stage, docks, &window);
            }
            focus(made);
        });

    QMenu* fileMenu = window.mainMenuBar()->addMenu(QObject::tr("&File"));
    QAction* openStageAction = fileMenu->addAction(QObject::tr("&Open Stage..."));
    QObject::connect(stageOpener, &usdcc::usd::StageOpener::busyChanged, openStageAction,
                     [openStageAction](bool busy) { openStageAction->setEnabled(!busy); });
    QObject::connect(stageOpener, &usdcc::usd::StageOpener::showLogRequested, window.logPanel(),
                     &usdcc::ui::LogPanel::showLatest);
    // The asset picker (docs/ASSET_PICKER.md): a stage on disk or on a server.
    const auto pickStage = [&window](const QString& title) {
        usdcc::usd::AssetPickerOptions options;
        options.title = title;
        // Every format a plugin reads (docs/MESH_IMPORT.md §9): a .glb opens as a stage too.
        options.filters = usdcc::usd::mesh_import::fileFilters();
        options.context = usdcc::usd::stageResolverContext(std::string());
        return usdcc::usd::pickAsset(&window, options);
    };
    QObject::connect(openStageAction, &QAction::triggered, &window, [stageOpener, pickStage]() {
        const QString path = pickStage(QObject::tr("Open USD Stage"));
        if (!path.isEmpty()) {
            stageOpener->open(path);
        }
    });
    // File > Open Stage with Options...: the file, then how to open it (docs/WORKSPACES.md §8).
    QAction* openWithOptionsAction = fileMenu->addAction(QObject::tr("Open Stage with O&ptions..."));
    openWithOptionsAction->setObjectName(QStringLiteral("openStageWithOptions"));
    openWithOptionsAction->setStatusTip(
        QObject::tr("Open a stage, choosing whether it becomes current, a workspace, and whether its payloads load"));
    QObject::connect(stageOpener, &usdcc::usd::StageOpener::busyChanged, openWithOptionsAction,
                     [openWithOptionsAction](bool busy) { openWithOptionsAction->setEnabled(!busy); });
    QObject::connect(openWithOptionsAction, &QAction::triggered, &window, [stageOpener, &window, &workspaceLibrary, pickStage]() {
        const QString path = pickStage(QObject::tr("Open USD Stage"));
        if (path.isEmpty()) return;
        usdcc::usd::OpenStageOptionsDialog dialog(path, &workspaceLibrary, &window);
        if (dialog.exec() == QDialog::Accepted) stageOpener->open(path, dialog.options());
    });
    // File > Open Stage from URL...: a stage on a server (docs/REMOTE_ASSETS.md §10).
    QAction* openUrlAction = fileMenu->addAction(QObject::tr("Open Stage from &URL..."));
    openUrlAction->setObjectName(QStringLiteral("openStageFromUrl"));
    openUrlAction->setStatusTip(QObject::tr("Open a stage on a server: a webdav://, http:// or https:// path"));
    QObject::connect(stageOpener, &usdcc::usd::StageOpener::busyChanged, openUrlAction,
                     [openUrlAction](bool busy) { openUrlAction->setEnabled(!busy); });
    QObject::connect(openUrlAction, &QAction::triggered, &window, [stageOpener, &window]() {
        const QString url = usdcc::usd::askForAssetUrl(&window);
        if (!url.isEmpty()) stageOpener->open(url);
    });
    // Both keys are settings (Shortcuts > File).
    for (const auto& [key, label, fallback, action] :
         {std::tuple{"Shortcuts/file.openStage", "Open stage", "Ctrl+O", openStageAction},
          std::tuple{"Shortcuts/file.openStageWithOptions", "Open stage with options", "Ctrl+Shift+O", openWithOptionsAction}}) {
        usdcc::core::Settings::instance().define({.key = key,
                                                  .category = "Shortcuts",
                                                  .group = "File",
                                                  .label = label,
                                                  .type = usdcc::core::SettingType::Shortcut,
                                                  .defaultValue = std::string(fallback)});
        usdcc::ui::bindShortcut(action, key);
    }
    // After a stage opened with options: Make current, the workspace, and a word when
    // the file was open already, so its payloads stayed as they were.
    QObject::connect(stageOpener, &usdcc::usd::StageOpener::opened, &window,
                     [&stageManager, &window, &workspaces](const usdcc::usd::StageRefPtr& stage,
                                                            const usdcc::usd::StageOpener::Options& options, bool wasOpen) {
                         if (!stage) return;
                         if (wasOpen && !options.loadPayloads) {
                             USDCC_LOG_TOAST(usdcc::core::LogLevel::Info, "usdcc.stage",
                                             "{} was open already; its payloads are as they were.",
                                             QFileInfo(QString::fromStdString(stage->usdStage()->GetRootLayer()->GetIdentifier()))
                                                 .fileName()
                                                 .toStdString());
                         }
                         if (!options.workspace.isEmpty()) {
                             QString error;
                             if (!workspaces.switchTo(options.workspace, &error)) {
                                 USDCC_LOG_WARNING("usdcc.workspaces", "{}", error.toStdString());
                             }
                         }
                         if (options.makeCurrent == usdcc::usd::StageOpener::Options::MakeCurrent::Everywhere) {
                             usdcc::usd::makeCurrentEverywhere(&stageManager, window.dockManager(), stage);
                             for (ads::CDockWidget* dock : window.dockManager()->dockWidgetsMap()) {
                                 auto* viewportPanel = qobject_cast<usdcc::usd::ViewportViewPanel*>(dock);
                                 if (viewportPanel && viewportPanel->currentStage() == stage && !viewportPanel->isClosed()) {
                                     viewportPanel->setAsCurrentTab();
                                     window.dockManager()->setDockWidgetFocused(viewportPanel);
                                     break;
                                 }
                             }
                         }
                     });

    // File > Open Recent: build from history without probing file availability.
    // Through the handler Open as Stage uses, so a file that's open comes forward.
    QMenu* recentMenu = fileMenu->addMenu(QObject::tr("Open &Recent"));
    QObject::connect(fileMenu, &QMenu::aboutToShow, recentMenu, [recentMenu]() {
        recentMenu->menuAction()->setEnabled(!usdcc::usd::recentFiles().isEmpty());
    });
    QObject::connect(recentMenu, &QMenu::aboutToShow, recentMenu, [recentMenu]() {
        usdcc::usd::populateRecentFilesMenu(recentMenu, [](const QString& path) { usdcc::usd::openStageFile(path); });
    });

    // File > Sessions > the newest five, then Manage... (docs/SESSIONS.md §6).
    // Manage... lives on the window too, so Ctrl+Alt+S works with the menu shut;
    // the window owns it, so the menu's clear() below leaves it alone.
    QAction* manageSessionsAction = new QAction(QObject::tr("&Manage..."), &window);
    manageSessionsAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S));
    manageSessionsAction->setStatusTip(QObject::tr("Save the app as a session, or load one"));
    window.addAction(manageSessionsAction);
    QObject::connect(manageSessionsAction, &QAction::triggered, &window,
                     [&sessions, &window]() { usdcc::scripting::SessionsDialog::showDialog(&sessions, &window); });
    QMenu* openSessionMenu = fileMenu->addMenu(QObject::tr("Sess&ions"));
    openSessionMenu->setObjectName(QStringLiteral("sessionsMenu"));
    QObject::connect(openSessionMenu, &QMenu::aboutToShow, &window,
                     [openSessionMenu, manageSessionsAction, &sessions, &window]() {
        openSessionMenu->clear();
        const QList<usdcc::ui::SessionInfo> list = sessions.store().list();
        for (int i = 0; i < std::min<int>(5, list.size()); ++i) {
            const QString name = list[i].name;
            QAction* action = openSessionMenu->addAction(name);
            action->setEnabled(list[i].problem.isEmpty());
            // Queued: the questions a load may ask don't run inside the menu.
            QObject::connect(action, &QAction::triggered, &window, [name, &sessions, &window]() {
                QMetaObject::invokeMethod(
                    &window,
                    [name, &sessions, &window]() {
                        usdcc::scripting::SessionController::LoadOptions options;
                        options.source = name;
                        sessions.startLoad(name, options,
                                           [&window](usdcc::scripting::SessionController::LoadResult result, const QString& error) {
                                               if (result == usdcc::scripting::SessionController::LoadResult::Failed) {
                                                   QMessageBox::warning(&window, QObject::tr("Load Session"), error);
                                               }
                                           });
                    },
                    Qt::QueuedConnection);
            });
        }
        if (list.isEmpty()) openSessionMenu->addAction(QObject::tr("No sessions yet"))->setEnabled(false);
        openSessionMenu->addSeparator();
        openSessionMenu->addAction(manageSessionsAction);
    });
    fileMenu->addSeparator();

    // Saving a stage is per stage: File > Save Stage / Save Stage As (below), Stages > a stage
    // > Save Stage / Save Stage As..., and a panel tab's Save Stage for the stage it shows
    // (docs/LAYER_EDITOR.md §5).
    usdcc::ui::ViewPanel::setTabMenuExtension([&window](usdcc::ui::ViewPanel* panel, QMenu* menu) {
        const usdcc::usd::StageRefPtr stage = panel->currentStage();
        menu->addSeparator();
        QAction* save = menu->addAction(QObject::tr("Save Stage"));
        save->setObjectName(QStringLiteral("tabSaveStage"));
        save->setEnabled(usdcc::usd::stageHasUnsavedLayers(stage));
        QObject::connect(save, &QAction::triggered, &window, [stage, &window]() {
            QMetaObject::invokeMethod(
                &window, [stage, &window]() { usdcc::usd::saveStageInteractively(stage, &window); }, Qt::QueuedConnection);
        });
    });
    // Closing the window asks about unsaved layers of every open stage.
    window.addCloseCheck([&stageManager, &window]() {
        return usdcc::usd::confirmUnsavedLayers(&stageManager, stageManager.stages(), &window);
    });

    // File > Preview, first in the menu: looks at a file without opening it as a
    // stage of the app.
    QMenu* previewMenu = new QMenu(QObject::tr("&Preview"), fileMenu);
    fileMenu->insertMenu(openStageAction, previewMenu);
    fileMenu->insertSeparator(openStageAction);

    // File > Create Stage: a new stage, which like an opened one gets a viewport and
    // becomes current. One as a file is written at once, and goes in Open Recent.
    QMenu* createStageMenu = new QMenu(QObject::tr("Create S&tage"), fileMenu);
    fileMenu->insertMenu(openStageAction, createStageMenu);
    createStageMenu->addAction(QObject::tr("In &Memory"), &window, [&stageManager]() { stageManager.createStage(); });
    createStageMenu->addAction(QObject::tr("As &File..."), &window, [&stageManager, &window]() {
        // Its own question before replacing a file, which USD then would without asking.
        QString path = QFileDialog::getSaveFileName(
            &window, QObject::tr("Create Stage"), QString(),
            QObject::tr("USD Text (*.usda);;USD Binary (*.usdc);;USD (*.usd)"));
        if (path.isEmpty()) return;
        // USD needs an extension to know the format.
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".usda");
        std::string error;
        if (!stageManager.createStageFile(path.toStdString(), &error)) {
            QMessageBox::warning(&window, QObject::tr("Create Stage"),
                                 QObject::tr("Could not create %1.\n\n%2").arg(QDir::toNativeSeparators(path), QString::fromStdString(error)));
        }
    });

    // File > Preview > Show USDA...: as text (docs/USDA_VIEW.md §10).
    QAction* showUsdaAction = previewMenu->addAction(QObject::tr("Show &USDA..."));
    QObject::connect(showUsdaAction, &QAction::triggered, &window, [&window, pickStage]() {
        const QString path = pickStage(QObject::tr("Show USDA"));
        if (!path.isEmpty()) usdcc::usd::showUsdaPreview(path, &window);
    });
    // File > Preview > Show Prims...: as a tree of its prims (docs/SHOW_PRIMS.md).
    QAction* showPrimsAction = previewMenu->addAction(QObject::tr("Show &Prims..."));
    QObject::connect(showPrimsAction, &QAction::triggered, &window, [&window, pickStage]() {
        const QString path = pickStage(QObject::tr("Show Prims"));
        if (!path.isEmpty()) usdcc::usd::showPrimTree(path, &window);
    });

    // Outliner > Composition > an arc > Open as Stage: a file already open as
    // a stage has its viewport brought forward (and becomes current) rather
    // than being opened a second time, as File > Open Stage would.
    // USDA view > a link > Open in New Panel: a USDA panel from the registry,
    // docked next to the one the link was in.
    usdcc::usd::UsdaViewPanel::setNewPanelHandler([&window, &panelTypes](const usdcc::usd::StageRefPtr& stage) {
        return qobject_cast<usdcc::usd::UsdaViewPanel*>(
            panelTypes.open(QStringLiteral("usda"), stage, window.dockManager(), &window));
    });

    usdcc::usd::setOpenStageHandler([&stageManager, &window, &panelTypes, stageOpener](const QString& path) {
        const QString wanted = QFileInfo(path).canonicalFilePath();
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)  // case-insensitive file systems, by default
        constexpr Qt::CaseSensitivity kPathCase = Qt::CaseInsensitive;
#else
        constexpr Qt::CaseSensitivity kPathCase = Qt::CaseSensitive;
#endif
        for (const usdcc::usd::StageRefPtr& stage : stageManager.stages()) {
            const QString open =
                QFileInfo(QString::fromStdString(stage->usdStage()->GetRootLayer()->GetRealPath())).canonicalFilePath();
            if (open.isEmpty() || open.compare(wanted, kPathCase) != 0) continue;
            usdcc::ui::ViewPanel* shown = nullptr;
            for (ads::CDockWidget* dockWidget : window.dockManager()->dockWidgetsMap()) {
                auto* viewportPanel = qobject_cast<usdcc::usd::ViewportViewPanel*>(dockWidget);
                if (!viewportPanel || viewportPanel->currentStage() != stage) continue;
                shown = viewportPanel;
                if (!viewportPanel->isClosed()) break;  // one on screen first
            }
            if (shown) {
                if (shown->isClosed()) shown->toggleView(true);
                shown->setAsCurrentTab();
            } else {
                shown = panelTypes.open(QStringLiteral("viewport"), stage, window.dockManager(), &window);
            }
            if (shown) window.dockManager()->setDockWidgetFocused(shown);
            stageManager.setCurrentStage(stage);
            return;
        }
        stageOpener->open(path);
    });

    // File > Save Stage and Save Stage As..., above Close Stage. With one stage open each is
    // a plain action for it; with more, a submenu of the open stages, as Close Stage's, since
    // the current stage isn't always the one you mean. Queued: a message box or file dialog
    // doesn't run inside the menu, and the stage is held by value until it does.
    const auto saveStage = [&window](const usdcc::usd::StageRefPtr& stage) {
        QMetaObject::invokeMethod(
            &window, [stage, &window]() { usdcc::usd::saveStageInteractively(stage, &window); }, Qt::QueuedConnection);
    };
    const auto saveStageAs = [&stageManager, &window](const usdcc::usd::StageRefPtr& stage) {
        QMetaObject::invokeMethod(
            &window, [&stageManager, stage, &window]() { usdcc::usd::saveStageAsInteractively(stageManager, stage, &window); },
            Qt::QueuedConnection);
    };
    QAction* saveStageAction = fileMenu->addAction(QObject::tr("&Save Stage"));
    saveStageAction->setObjectName(QStringLiteral("fileSaveStage"));
    saveStageAction->setStatusTip(QObject::tr("Save every layer of the stage that has unsaved changes"));
    QMenu* saveStageMenu = fileMenu->addMenu(QObject::tr("&Save Stage"));
    saveStageMenu->setObjectName(QStringLiteral("fileSaveStageMenu"));
    saveStageMenu->setToolTipsVisible(true);
    QAction* saveStageAsAction = fileMenu->addAction(QObject::tr("Save Stage &As..."));
    saveStageAsAction->setObjectName(QStringLiteral("fileSaveStageAs"));
    saveStageAsAction->setStatusTip(QObject::tr("Save the stage to another file, and go on in that file"));
    QMenu* saveStageAsMenu = fileMenu->addMenu(QObject::tr("Save Stage &As"));
    saveStageAsMenu->setObjectName(QStringLiteral("fileSaveStageAsMenu"));
    saveStageAsMenu->setToolTipsVisible(true);
    // The only stage is looked up when the action runs, not when the menu opened.
    QObject::connect(saveStageAction, &QAction::triggered, &window, [&stageManager, saveStage]() {
        if (stageManager.stages().size() == 1) saveStage(stageManager.stages().front());
    });
    QObject::connect(saveStageAsAction, &QAction::triggered, &window, [&stageManager, saveStageAs]() {
        if (stageManager.stages().size() == 1) saveStageAs(stageManager.stages().front());
    });
    // The Save Stage key (Ctrl+S, a setting): the only stage, or a question which one. The
    // window owns it, so it works with the menu shut; the Layers panel and the Script Editor
    // keep Ctrl+S while focus is in them (bindSaveStageShortcut()).
    QAction* saveStageKeyAction = new QAction(QObject::tr("Save Stage"), &window);
    saveStageKeyAction->setObjectName(QStringLiteral("saveStageShortcut"));
    window.addAction(saveStageKeyAction);
    usdcc::usd::bindSaveStageShortcut(saveStageKeyAction);
    QObject::connect(saveStageKeyAction, &QAction::triggered, &window,
                     [&stageManager, &window]() { usdcc::usd::saveStageFromShortcut(stageManager, &window); });
    QObject::connect(fileMenu, &QMenu::aboutToShow, &window,
                     [&stageManager, saveStageAction, saveStageMenu, saveStageAsAction, saveStageAsMenu]() {
        const auto& stages = stageManager.stages();
        const bool several = stages.size() > 1;
        bool anyUnsaved = false;
        for (const usdcc::usd::StageRefPtr& stage : stages) anyUnsaved = anyUnsaved || usdcc::usd::stageHasUnsavedLayers(stage);
        // No stage open: the plain actions, greyed. The plain Save Stage shows the key the
        // window's action has, as text only: a second action with it would be ambiguous.
        // So does the submenu with several stages, where the key asks which one to save.
        const QKeySequence key = usdcc::ui::settingShortcut(usdcc::usd::kSaveStageShortcutKey);
        const QString saveLabel = key.isEmpty() ? QObject::tr("&Save Stage")
                                                : QObject::tr("&Save Stage") + QLatin1Char('\t') +
                                                      key.toString(QKeySequence::NativeText);
        saveStageAction->setText(saveLabel);
        saveStageMenu->menuAction()->setText(saveLabel);
        saveStageAction->setVisible(!several);
        saveStageAction->setEnabled(stages.size() == 1 && anyUnsaved);
        saveStageAsAction->setVisible(!several);
        saveStageAsAction->setEnabled(stages.size() == 1);
        saveStageMenu->menuAction()->setVisible(several);
        saveStageMenu->menuAction()->setEnabled(anyUnsaved);
        saveStageAsMenu->menuAction()->setVisible(several);
    });
    // One entry per open stage, built when the submenu opens.
    const auto fillStageMenu = [&stageManager](QMenu* menu, bool onlyUnsaved,
                                               std::function<void(const usdcc::usd::StageRefPtr&)> run) {
        menu->clear();
        const auto& stages = stageManager.stages();
        const std::vector<std::string> names = usdcc::usd::shortStageNames(stages);
        for (std::size_t i = 0; i < stages.size(); ++i) {
            const usdcc::usd::StageRefPtr stage = stages[i];
            QAction* action = menu->addAction(QString::fromStdString(names[i]));
            action->setToolTip(QString::fromStdString(stage->usdStage()->GetRootLayer()->GetIdentifier()));
            if (onlyUnsaved) action->setEnabled(usdcc::usd::stageHasUnsavedLayers(stage));
            QObject::connect(action, &QAction::triggered, menu, [run, stage]() { run(stage); });
        }
    };
    QObject::connect(saveStageMenu, &QMenu::aboutToShow, &window,
                     [fillStageMenu, saveStageMenu, saveStage]() { fillStageMenu(saveStageMenu, true, saveStage); });
    QObject::connect(saveStageAsMenu, &QMenu::aboutToShow, &window,
                     [fillStageMenu, saveStageAsMenu, saveStageAs]() { fillStageMenu(saveStageAsMenu, false, saveStageAs); });

    // File > Close Stage, as Save Stage above: a plain action with one stage open, else a
    // submenu of the open stages.
    const auto closeStage = [&stageManager, &window](const usdcc::usd::StageRefPtr& stage) {
        QMetaObject::invokeMethod(
            &window, [&stageManager, &window, stage]() { usdcc::usd::closeStageInteractively(&stageManager, stage, &window); },
            Qt::QueuedConnection);
    };
    QAction* closeStageAction = fileMenu->addAction(QObject::tr("&Close Stage"));
    closeStageAction->setObjectName(QStringLiteral("fileCloseStage"));
    closeStageAction->setStatusTip(QObject::tr("Close the stage, with every panel showing it"));
    QMenu* closeStageMenu = fileMenu->addMenu(QObject::tr("&Close Stage"));
    closeStageMenu->setObjectName(QStringLiteral("fileCloseStageMenu"));
    closeStageMenu->setToolTipsVisible(true);
    QObject::connect(closeStageAction, &QAction::triggered, &window, [&stageManager, closeStage]() {
        if (stageManager.stages().size() == 1) closeStage(stageManager.stages().front());
    });
    QObject::connect(fileMenu, &QMenu::aboutToShow, &window, [&stageManager, closeStageAction, closeStageMenu]() {
        const std::size_t count = stageManager.stages().size();
        closeStageAction->setVisible(count <= 1);
        closeStageAction->setEnabled(count == 1);
        closeStageMenu->menuAction()->setVisible(count > 1);
    });
    // With more than one stage, Close All under the stages, past a separator: one
    // question about unsaved layers and one about the panels, whose only stage to
    // switch them to is "No stage".
    QObject::connect(closeStageMenu, &QMenu::aboutToShow, &window,
                     [&stageManager, &window, fillStageMenu, closeStageMenu, closeStage]() {
        fillStageMenu(closeStageMenu, false, closeStage);
        if (stageManager.stages().size() < 2) return;
        closeStageMenu->addSeparator();
        QAction* closeAll = closeStageMenu->addAction(QObject::tr("Close &All"));
        closeAll->setObjectName(QStringLiteral("fileCloseAllStages"));
        closeAll->setToolTip(QObject::tr("Close every open stage, with every panel showing them"));
        QObject::connect(closeAll, &QAction::triggered, closeStageMenu, [&stageManager, &window]() {
            QMetaObject::invokeMethod(
                &window,
                [&stageManager, &window]() {
                    usdcc::usd::closeStagesInteractively(&stageManager, stageManager.stages(), &window);
                },
                Qt::QueuedConnection);
        });
    });
    // File > Import... (docs/MESH_IMPORT.md §9): glTF, OBJ and the rest, into the current stage.
    fileMenu->addSeparator();
    QAction* importAction = fileMenu->addAction(QObject::tr("&Import..."));
    importAction->setObjectName(QStringLiteral("fileImport"));
    importAction->setStatusTip(QObject::tr("Bring a glTF, OBJ, PLY, STL or USD file into the current stage"));
    QObject::connect(importAction, &QAction::triggered, &window, [&stageManager, undoManager, &window]() {
        usdcc::usd::mesh_import::importInteractively(stageManager, *undoManager, &window);
    });
    QObject::connect(fileMenu, &QMenu::aboutToShow, &window,
                     [&stageManager, importAction]() { importAction->setEnabled(stageManager.currentStage() != nullptr); });
    // File > Exit, last: closing the window, which asks about unsaved layers.
    fileMenu->addSeparator();
    // Send to… (docs/PEERS.md §10.3), filled once the Peers controller is there.
    QMenu* sendToMenu = fileMenu->addMenu(QObject::tr("Send &To"));
    sendToMenu->setObjectName(QStringLiteral("sendToMenu"));
    fileMenu->addSeparator();
    QAction* exitAction = fileMenu->addAction(QObject::tr("E&xit"), &window, &QWidget::close);
    exitAction->setStatusTip(QObject::tr("Close usdcc"));
    exitAction->setMenuRole(QAction::QuitRole);

    // A closed stage's undo history goes with it (it also holds the stage).
    auto undoOnStageClosed = stageManager.stageClosed.connect(
        [undoManager](const usdcc::usd::StageRefPtr& stage) { undoManager->removeStage(stage); });

    // Undo and Redo act on the current stage: the stage of the view panel
    // last focused (CurrentStageTracker below, docs/CURRENT_STAGE.md). They
    // name the step and grey out when there is none.
    QMenu* editMenu = window.mainMenuBar()->addMenu(QObject::tr("&Edit"));
    auto* undoGroup = new usdcc::usd::CurrentStageUndoGroup(*undoManager, stageManager, &window);
    QAction* undoAction = undoGroup->createUndoAction(&window, QObject::tr("&Undo"));
    undoAction->setShortcut(QKeySequence::Undo);
    editMenu->addAction(undoAction);
    QAction* redoAction = undoGroup->createRedoAction(&window, QObject::tr("&Redo"));
    redoAction->setShortcut(QKeySequence::Redo);
    editMenu->addAction(redoAction);
    editMenu->addSeparator();
    // Edit > Selection: None, All, Invert, By Type, By Schema, By Name (docs/SELECTION_MENU.md).
    editMenu->addMenu(new usdcc::usd::SelectionMenu(&stageManager, &window));
    editMenu->addSeparator();
    // The servers, environments, web hosts and logins of the asset configuration (docs/REMOTE_ASSETS.md §10.1).
    usdcc::usd::AssetServersDialog::setStageManager(&stageManager);
    editMenu->addAction(QObject::tr("Asset Ser&vers..."), &window,
                        [&window]() { usdcc::usd::showAssetServersEditor(&window); });
    QAction* settingsAction = editMenu->addAction(QObject::tr("&Settings..."), &window,
                                                  [&window]() { usdcc::ui::SettingsDialog::showDialog(&window); });
    settingsAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    settingsAction->setMenuRole(QAction::PreferencesRole);

    // The menu bar runs File, Edit, View, Create, (plugin menus such as Mesh),
    // Physics, Stages, Help, Debug: QMenuBar orders entries by insertion, and
    // addMainMenuAction puts a plugin's new menu in after Create.
    window.buildViewMenu();
    // View > Workspace, first: the title bar button's menu (docs/WORKSPACES.md §6.2).
    if (QMenu* viewMenu = window.viewMenu()) {
        QAction* first = viewMenu->actions().value(0);
        QMenu* workspaceMenu = workspaces.createMenu(QObject::tr("&Workspace"), viewMenu);
        viewMenu->insertMenu(first, workspaceMenu);
        viewMenu->insertSeparator(first);
    }
    // View > View Panels, under Side Panels: as Stages > a stage > Views, for the current stage.
    window.insertViewMenuEntry(
        new usdcc::usd::ViewPanelsMenu(&stageManager, &panelTypes, window.dockManager(), &window, window.viewMenu()));
    // And in a panel tab's menu, under Close.
    usdcc::ui::ViewPanel::setTabWorkspaceMenu(
        [&workspaces](QWidget* parent) { return workspaces.createMenu(QObject::tr("&Workspace"), parent); });

    // Create > a prim of any type, in the current stage (docs/CREATE_MENU.md).
    window.mainMenuBar()->addMenu(new usdcc::usd::PrimCreateMenu(&stageManager, undoManager, &window));
    // Physics > rigid bodies, colliders, a ground and a scene; Simulate (docs/PHYSICS.md §5.4).
    window.mainMenuBar()->addMenu(new usdcc::usd::PhysicsMenu(&stageManager, undoManager, playback, &window));

    // Render > Render Frame, Render Animation, Render Settings, Render Queue (docs/FINAL_RENDER.md §5).
    window.mainMenuBar()->addMenu(
        usdcc::render::createRenderMenu(&stageManager, &panelTypes, window.dockManager(), &window));

    // Stages > <stage> > Workspace, a new panel of each type, or Close Stage.
    auto* stagesMenu = new usdcc::usd::StagesMenu(&stageManager, &panelTypes, window.dockManager(), &window);
    stagesMenu->setWorkspaces(&workspaces);
    window.mainMenuBar()->addMenu(stagesMenu);

    // Help before Debug; filled below.
    QMenu* helpMenu = window.mainMenuBar()->addMenu(QObject::tr("&Help"));

    // Developer tools, last; always shown until a setting can hide it (M10).
    QMenu* debugMenu = window.mainMenuBar()->addMenu(QObject::tr("&Debug"));
    QAction* dataTypesAction = debugMenu->addAction(QObject::tr("USD &Data Types..."));
    QObject::connect(dataTypesAction, &QAction::triggered, &window, [&window]() {
        // One non-modal instance; reopening the action brings it back to front.
        static QPointer<usdcc::usd::properties::DataTypeGalleryDialog> dialog;
        if (!dialog) {
            dialog = new usdcc::usd::properties::DataTypeGalleryDialog(&window);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
        }
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    });
    // The Material Editor's catalog (docs/MATERIAL_EDITOR.md §3).
    QAction* shaderNodesAction = debugMenu->addAction(QObject::tr("&Shader Nodes..."));
    QObject::connect(shaderNodesAction, &QAction::triggered, &window, [&window]() {
        static QPointer<usdcc::usd::ShaderNodesDialog> dialog;
        if (!dialog) {
            dialog = new usdcc::usd::ShaderNodesDialog(&window);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
        }
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    });
    // Checks for the Log panel (docs/LOGGING.md §7): one message of every
    // level from every source, and a large burst.
    debugMenu->addSeparator();
    QAction* testMessagesAction = debugMenu->addAction(QObject::tr("Emit &Test Log Messages"));
    QObject::connect(testMessagesAction, &QAction::triggered, &window, []() { usdcc::usd::emitLogTestMessages(); });
    QAction* burstAction = debugMenu->addAction(QObject::tr("Emit 10 000 Log &Messages"));
    QObject::connect(burstAction, &QAction::triggered, &window, []() { usdcc::usd::emitLogBurst(10000); });
    // One toast of every kind, a long one, a sticky one and one from the log
    // (docs/NOTIFICATIONS.md).
    QAction* testToastsAction = debugMenu->addAction(QObject::tr("Show Test T&oasts"));
    QObject::connect(testToastsAction, &QAction::triggered, &window, [&window]() {
        using usdcc::core::ToastKind;
        using usdcc::core::ToastRequest;
        usdcc::ui::ToastManager* toasts = window.toasts();
        toasts->show({.kind = ToastKind::Info, .title = "Stage opened", .body = "cube_and_sphere.usda"});
        toasts->show({.kind = ToastKind::Success, .title = "Saved", .body = "cube_and_sphere.usda\n3 prims, 2 layers"});
        toasts->show({.kind = ToastKind::Warning,
                      .title = "Unresolved asset paths",
                      .body = "Two references point at files that don't exist:\n"
                              "  ./props/chair.usda\n"
                              "  ./props/table_with_a_rather_long_file_name_that_wraps.usda\n"
                              "The prims that use them stay empty until the files are there."});
        toasts->show({.kind = ToastKind::Error,
                      .title = "Export failed (stays until dismissed)",
                      .body = "Could not write C:/out/scene.usda:\nPermission denied",
                      .durationMs = ToastRequest::kSticky});
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, "usdcc.test", "A warning logged as a toast, from {}", "C++");
    });
    // Runs a file without opening it in the Script Editor panel.
    debugMenu->addSeparator();
    QAction* runPythonAction = debugMenu->addAction(QObject::tr("Run &Python File..."));
    runPythonAction->setEnabled(python.isAvailable());
    runPythonAction->setStatusTip(python.isAvailable()
                                      ? QObject::tr("Run a Python script in the app (Python %1)")
                                            .arg(QString::fromStdString(python.version()))
                                      : QString::fromStdString(python.unavailableReason()));
    QObject::connect(runPythonAction, &QAction::triggered, &window, [&scriptRunner, &window]() {
        const QString path = QFileDialog::getOpenFileName(&window, QObject::tr("Run Python File"), QString(),
                                                            QObject::tr("Python Files (*.py)"));
        if (!path.isEmpty()) {
            scriptRunner.runFile(std::filesystem::path(path.toStdU16String()));
        }
    });

    // Help > docs/USD_RUNTIME.md §1.
    QAction* usdRuntimeAction = helpMenu->addAction(QObject::tr("&USD Runtime..."));
    usdRuntimeAction->setStatusTip(QObject::tr("The OpenUSD usdcc runs with: its plugins, file formats, render delegates, "
                                               "environment and debug flags"));
    QObject::connect(usdRuntimeAction, &QAction::triggered, &window,
                     [&window]() { usdcc::usd::UsdRuntimeDialog::showDialog(&window); });
    helpMenu->addSeparator();
#if USDCC_FEATURE_UPDATES
    // Help > Check for Updates (docs/UPDATES.md §4): an installed usdcc updates itself from the
    // GitHub releases; any other copy is pointed to them. Closing for Restart Now asks what
    // File > Exit asks. Not in a build without the Updates feature (docs/BUILD_OPTIONS.md).
    usdcc::app::AppUpdates updates(&window, [&window]() {
        window.close();
        return !window.isVisible();
    });
    QAction* checkForUpdatesAction = helpMenu->addAction(QString());
    checkForUpdatesAction->setObjectName(QStringLiteral("checkForUpdatesAction"));
    updates.setMenuAction(checkForUpdatesAction);
#endif
    QAction* projectHomeAction = helpMenu->addAction(QObject::tr("&Project Home"));
    projectHomeAction->setStatusTip(QObject::tr("Open usdcc's GitHub page in your browser"));
    QObject::connect(projectHomeAction, &QAction::triggered, &window, []() {
        QDesktopServices::openUrl(QUrl(QString::fromLatin1(usdcc::ui::AboutDialog::kRepositoryUrl)));
    });
    QAction* aboutAction = helpMenu->addAction(QObject::tr("&About usdcc"));
    aboutAction->setMenuRole(QAction::AboutRole);
    QObject::connect(aboutAction, &QAction::triggered, &window, [&window, &python]() {
        usdcc::ui::AboutDialog::Info info = usdcc::ui::AboutDialog::currentBuild();
        info.components.prepend({QStringLiteral("OpenUSD"), QStringLiteral("%1.%2.%3")
                                                                 .arg(PXR_MAJOR_VERSION)
                                                                 .arg(PXR_MINOR_VERSION)
                                                                 .arg(PXR_PATCH_VERSION)});
#ifdef USDCC_MATERIALX_VERSION
        info.components.insert(1, {QStringLiteral("MaterialX"), QStringLiteral(USDCC_MATERIALX_VERSION)});
#endif
        if (python.isAvailable()) {
            info.components.append({QStringLiteral("Python"), QString::fromStdString(python.version())});
            // Without raising (evaluate() logs that) when PySide6 isn't there.
            const auto pyside = python.evaluate(
                "getattr(__import__('importlib.util').util.find_spec('PySide6') and __import__('PySide6'), "
                "'__version__', '')");
            if (pyside && !pyside->empty()) {
                info.components.append({QStringLiteral("PySide6"), QString::fromStdString(*pyside)});
            }
        }
        info.components.append({QStringLiteral("Compiler"), QStringLiteral(USDCC_COMPILER)});
        usdcc::ui::AboutDialog dialog(info, &window);
        dialog.exec();
    });

    // In the View menu, and off until the user opens it (a saved layout wins).
    auto* pluginPanel = new usdcc::scripting::PluginManagerSidePanel(plugins);
    window.addSidePanel(pluginPanel, Qt::RightDockWidgetArea);
    pluginPanel->hide();
#if USDCC_FEATURE_PACKS
    // The packs usdcc can download, under the plugins and managed there alone (docs/USD_PLUGINS.md
    // §10): a pack is plugins of any kind. Restart Now closes the window as File > Exit does and
    // comes back with the last session, as a restart for a schema does.
    usdcc::app::AppPacks appPacks({.store = &packs,
                                   .python = python.isAvailable() ? python.executable() : std::filesystem::path(),
                                   .toasts = window.toasts(),
                                   .restart = [&window, &restartRequested, &restartArguments]() {
                                       restartRequested = true;
                                       restartArguments = {QStringLiteral("--open-session"),
                                                           QLatin1String(usdcc::ui::session::kLastSessionName)};
                                       window.close();
                                       if (window.isVisible()) restartRequested = false;
                                       return restartRequested;
                                   }});
    pluginPanel->setPackCatalog(&appPacks);
#if USDCC_FEATURE_UPDATES
    // An update of usdcc takes the chosen packs along, fetched for the new version first.
    updates.setPacks(&appPacks);
#endif
#endif

    // Peers (docs/PEERS.md): rooms with other usdcc instances, found on this machine and
    // network, with the people in them and their chat. Nothing opens a port or goes on
    // the network until a room is hosted or joined, or the panel looks for rooms (§12).
    usdcc::peers::Peers::Options peersOptions = usdcc::app::peersOptions();
    usdcc::ui::PeersController::Hooks peersHooks;
    // A prim path in a chat message selects that prim, if the current stage has it.
    peersHooks.selectPrim = [&stageManager, &window](const QString& path) {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        const std::string text = path.toStdString();
        if (stage && PXR_NS::SdfPath::IsValidPathString(text) &&
            stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(text))) {
            stageManager.setSelectedPaths(stage, {PXR_NS::SdfPath(text)});
        } else {
            window.statusBar()->showMessage(QObject::tr("The current stage has no prim %1").arg(path), 5000);
        }
    };
    // A notification's actions (PEERS.md §10.2), each only on a click.
    peersHooks.selectPrims = [&stageManager, &window](const QStringList& paths) {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        std::vector<PXR_NS::SdfPath> found;
        for (const QString& path : paths) {
            const std::string text = path.toStdString();
            if (stage && PXR_NS::SdfPath::IsValidPathString(text) &&
                stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(text))) {
                found.emplace_back(text);
            }
        }
        if (found.empty()) {
            window.statusBar()->showMessage(QObject::tr("The current stage has none of those prims"), 5000);
        } else {
            stageManager.setSelectedPaths(stage, found);
        }
    };
    peersHooks.openStage = [](const QString& assetPath) { usdcc::usd::openStageFile(assetPath); };
    peersHooks.confirmOpen = [&window](const QUrl& url) {
        // Shown before it opens: a notification could name anything.
        return QMessageBox::question(&window, QObject::tr("Open"),
                                     QObject::tr("A notification wants to open:\n\n%1\n\nOpen it?")
                                         .arg(url.toDisplayString()),
                                     QMessageBox::Open | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Open;
    };
    peersHooks.currentStage = [&stageManager]() {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        return stage ? QString::fromStdString(stage->usdStage()->GetRootLayer()->GetDisplayName()) : QString();
    };
    auto* peersController = new usdcc::ui::PeersController(
        std::make_unique<usdcc::peers::Peers>(std::move(peersOptions)), &window, std::move(peersHooks), &window);
    usdcc::scripting::setPeersController(peersController);  // usdcc.peers (docs/PEERS.md §8.2)
    usdcc::app::setUpSendTo({peersController, &window, &stageManager, undoManager.get(), &sessions, scriptEditor},
                            sendToMenu);
    auto* peersPanel = new usdcc::ui::PeersSidePanel(peersController);
    window.addSidePanel(peersPanel, Qt::RightDockWidgetArea);
    peersPanel->hide();
    peersController->showPanel = [peersPanel]() {
        peersPanel->reveal();
    };
    peersController->showConversation = [peersController, peersPanel](usdcc::peers::Room* room, const QString& with) {
        peersController->showPanel();
        peersPanel->showConversation(room, with);
    };
    // The Log panel's Share: to a room, or privately to someone in it.
    window.logPanel()->setShareMenu(
        [peersController](QMenu* menu, const QList<usdcc::core::LogRecord>& records) {
            QList<usdcc::ui::PeersController::SharedLogRecord> shared;
            for (const usdcc::core::LogRecord& record : records) {
                shared.append(usdcc::ui::PeersController::sharedRecord(record));
            }
            peersController->fillShareMenu(menu, shared);
        });
    // Shared stages (docs/SHARED_STAGE.md): a section of the Peers panel's room view.
    usdcc::usd::share::SharedStages::Hooks shareHooks;
    shareHooks.ask = [&window](const QString& title, const QString& text, const QStringList& buttons) {
        QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, &window);
        QList<QAbstractButton*> added;
        for (int i = 0; i < buttons.size(); ++i) {
            added << box.addButton(buttons[i], i == 0 ? QMessageBox::AcceptRole
                                                      : (i == buttons.size() - 1 ? QMessageBox::RejectRole
                                                                                  : QMessageBox::ActionRole));
        }
        box.exec();
        return int(added.indexOf(box.clickedButton()));
    };
    shareHooks.locate = [&window](const QString& title, const QString&) {
        return QFileDialog::getOpenFileName(&window, title, QString(),
                                            QObject::tr("USD files (*.usd *.usda *.usdc *.usdz);;All files (*)"));
    };
    shareHooks.notify = [&window](const QString& title, const QString& text,
                                  const QList<std::pair<QString, std::function<void()>>>& actions) {
        usdcc::core::ToastRequest request = usdcc::core::ToastRequest::sticky();
        request.title = title.toStdString();
        request.body = text.toStdString();
        QList<usdcc::ui::ToastAction> toastActions;
        for (const auto& [label, run] : actions) toastActions.append({label, run});
        if (window.toasts()) window.toasts()->show(request, toastActions);
    };
    // Who gets a shared stage's files without the host being asked (docs/SHARED_STAGE.md §13.8):
    // the peers trusted to send render jobs (Settings > Final Render), one list for both.
    const auto trustedPeers = []() {
        const QString text = QString::fromStdString(usdcc::core::Settings::instance().get<std::string>("FinalRender/trusted"));
        return text.split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
    };
    shareHooks.trusted = [trustedPeers](const usdcc::peers::Peer& peer) {
        return !peer.fingerprint.isEmpty() && trustedPeers().contains(peer.fingerprint, Qt::CaseInsensitive);
    };
    shareHooks.trust = [trustedPeers](const usdcc::peers::Peer& peer) {
        QStringList trusted = trustedPeers();
        if (peer.fingerprint.isEmpty() || trusted.contains(peer.fingerprint, Qt::CaseInsensitive)) return;
        trusted.append(peer.fingerprint);
        usdcc::core::Settings::instance().setValue("FinalRender/trusted", trusted.join(QLatin1Char(' ')).toStdString());
    };
    auto* sharedStages =
        new usdcc::usd::share::SharedStages(peersController, stageManager, *undoManager, std::move(shareHooks), &window);
    usdcc::usd::share::SharedStages::setInstance(sharedStages);
    usdcc::usd::share::SharedStages::defineSettings();
    // Reopening a shared stage would end the share.
    usdcc::usd::setReopenGuard([](const usdcc::usd::StageRefPtr& stage) {
        const auto* shared = usdcc::usd::share::SharedStages::instance();
        return shared && shared->isShared(stage)
                   ? QObject::tr("Shared with others: it can't change environment until that ends.")
                   : QString();
    });
    auto* sharedStagesSection = new usdcc::usd::share::SharedStagesSection(sharedStages);
    peersPanel->addRoomSection(sharedStagesSection);
    QObject::connect(peersPanel, &usdcc::ui::PeersSidePanel::roomShown, sharedStagesSection,
                     &usdcc::usd::share::SharedStagesSection::setRoom);
    sharedStagesSection->setRoom(peersPanel->currentRoom());
    // Every room, whatever its type, with its raw data.
    debugMenu->addSeparator();
    QAction* peerRoomsAction = debugMenu->addAction(QObject::tr("Peer &Rooms..."));
    QObject::connect(peerRoomsAction, &QAction::triggered, &window, [&window, peersController]() {
        static QPointer<usdcc::ui::PeerRoomsDebugDialog> dialog;
        if (!dialog) {
            dialog = new usdcc::ui::PeerRoomsDebugDialog(peersController->peers(), &window);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
        }
        dialog->show();
        dialog->raise();
        dialog->activateWindow();
    });
    // The Render Queue (docs/FINAL_RENDER.md §5.2): off until a render is queued or the user
    // opens it. Rendering stops when the app quits.
    auto* renderQueuePanel = new usdcc::render::RenderQueueSidePanel(&usdcc::render::RenderScheduler::instance());
    // A frame's Share sends it to a chat room (docs/PEERS.md §10.1).
    renderQueuePanel->setPeers(peersController);
    window.addSidePanel(renderQueuePanel, Qt::RightDockWidgetArea);
    renderQueuePanel->hide();
    usdcc::render::setShowRenderQueue([renderQueuePanel]() {
        renderQueuePanel->reveal();
    });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, []() {
        auto& scheduler = usdcc::render::RenderScheduler::instance();
        for (const usdcc::render::RenderJobPtr& job : scheduler.jobs()) scheduler.cancel(job->id);
    });

    // Distributed final renders (docs/FINAL_RENDER.md §7): in every room, this instance says
    // what it renders; render nodes there become workers of the render queue, and with Render
    // for peers on, it renders theirs.
    const auto trustedFingerprints = []() {
        const QString text = QString::fromStdString(usdcc::core::Settings::instance().get<std::string>("FinalRender/trusted"));
        return text.split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts);
    };
    usdcc::render::RenderNetworkOptions renderNetworkOptions;
    renderNetworkOptions.folder = QDir(usdcc::ui::userDataFolder()).filePath(QStringLiteral("render-network"));
    renderNetworkOptions.isNode = []() { return usdcc::core::Settings::instance().get<bool>("FinalRender/node"); };
    renderNetworkOptions.trusted = [trustedFingerprints](const usdcc::peers::Peer& peer) {
        return !peer.fingerprint.isEmpty() && trustedFingerprints().contains(peer.fingerprint, Qt::CaseInsensitive);
    };
    renderNetworkOptions.ask = [&window, trustedFingerprints](const usdcc::peers::Peer& from, const QString& what,
                                                             std::function<void(bool)> answer) {
        if (!usdcc::core::Settings::instance().get<bool>("FinalRender/askUntrusted", true)) {
            answer(false);
            return;
        }
        auto answered = std::make_shared<bool>(false);
        const auto once = [answered, answer](bool take) {
            if (*answered) return;
            *answered = true;
            answer(take);
        };
        usdcc::core::ToastRequest request = usdcc::core::ToastRequest::sticky();
        request.title = QObject::tr("Render for %1?").arg(from.name).toStdString();
        request.body = what.toStdString();
        QList<usdcc::ui::ToastAction> actions;
        actions.append({QObject::tr("Render"), [once]() { once(true); }});
        actions.append({QObject::tr("Always for %1").arg(from.name), [once, from, trustedFingerprints]() {
                            QStringList trusted = trustedFingerprints();
                            if (!from.fingerprint.isEmpty() && !trusted.contains(from.fingerprint)) trusted.append(from.fingerprint);
                            usdcc::core::Settings::instance().setValue("FinalRender/trusted", trusted.join(QLatin1Char(' ')).toStdString());
                            once(true);
                        }});
        actions.append({QObject::tr("Decline"), [once]() { once(false); }});
        window.toasts()->show(request, actions);
    };
    auto* renderNetwork = new usdcc::render::RenderNetwork(std::move(renderNetworkOptions), &window);
    usdcc::render::RenderNetwork::setInstance(renderNetwork);
    // Render queue servers in those rooms (docs/RENDER_NODE.md §4.4): Render on > Queue sends
    // jobs to them, and the Render Queue panel lists theirs.
    usdcc::render::RenderQueueClient::Options renderQueueOptions;
    renderQueueOptions.folder = QDir(usdcc::ui::userDataFolder()).filePath(QStringLiteral("render-queue"));
    auto* renderQueues = new usdcc::render::RenderQueueClient(std::move(renderQueueOptions), &window);
    usdcc::render::RenderQueueClient::setInstance(renderQueues);
    renderQueuePanel->setQueueClient(renderQueues);
    // Only render_queue rooms (addRoom() ignores the others).
    for (usdcc::peers::Room* room : peersController->peers()->rooms(usdcc::peers::RoomType::RenderQueue)) {
        renderNetwork->addRoom(room);
        renderQueues->addRoom(room);
    }
    QObject::connect(peersController->peers(), &usdcc::peers::Peers::roomAdded, renderNetwork,
                     [renderNetwork, renderQueues](usdcc::peers::Room* room) {
                         renderNetwork->addRoom(room);
                         if (room->type() == usdcc::peers::RoomType::RenderQueue) renderQueues->addRoom(room);
                     });
    // Where this instance's jobs go: app state, kept between runs.
    {
        QSettings settings = usdcc::ui::appSettings();
        usdcc::render::PeerDispatch dispatch;
        const QString distribute = settings.value(QStringLiteral("FinalRender/distribute"), QStringLiteral("local")).toString();
        if (distribute == u"local" || distribute == u"both" || distribute == u"peers" || distribute == u"queue") {
            dispatch.distribute = distribute.toStdString();
        }
        dispatch.queue = settings.value(QStringLiteral("FinalRender/queue")).toString().toStdString();
        const QString delivery = settings.value(QStringLiteral("FinalRender/delivery"), QStringLiteral("packaged")).toString();
        if (delivery == u"packaged" || delivery == u"shared") dispatch.delivery = delivery.toStdString();
        for (const QString& key : settings.value(QStringLiteral("FinalRender/rooms")).toStringList()) {
            dispatch.rooms.push_back(key.toStdString());
        }
        renderNetwork->setDispatch(dispatch);
    }
    QObject::connect(renderNetwork, &usdcc::render::RenderNetwork::dispatchChanged, renderNetwork, [renderNetwork]() {
        const usdcc::render::PeerDispatch dispatch = renderNetwork->dispatch();
        QSettings settings = usdcc::ui::appSettings();
        settings.setValue(QStringLiteral("FinalRender/distribute"), QString::fromStdString(dispatch.distribute));
        settings.setValue(QStringLiteral("FinalRender/delivery"), QString::fromStdString(dispatch.delivery));
        settings.setValue(QStringLiteral("FinalRender/queue"), QString::fromStdString(dispatch.queue));
        QStringList rooms;
        for (const std::string& key : dispatch.rooms) rooms.append(QString::fromStdString(key));
        settings.setValue(QStringLiteral("FinalRender/rooms"), rooms);
    });
    QObject::connect(peersController->peers(), &usdcc::peers::Peers::roomRemoved, renderNetwork,
                     [renderNetwork, renderQueues](usdcc::peers::Room* room) {
                         renderNetwork->removeRoom(room);
                         renderQueues->removeRoom(room);
                     });
    // Render > Swarm: the render queue rooms and who is in them.
    auto* swarmPanel = new usdcc::render::SwarmSidePanel(renderNetwork, peersController);
    window.addSidePanel(swarmPanel, Qt::RightDockWidgetArea);
    swarmPanel->hide();
    usdcc::render::setShowSwarm([swarmPanel]() {
        swarmPanel->reveal();
    });
    auto renderersAdvertised = usdcc::render::FinalRenderers::instance().changed.connect([renderNetwork]() { renderNetwork->advertise(); });
    auto renderNodeSetting = usdcc::core::Settings::instance().changed.connect([renderNetwork](const std::string& key) {
        if (key == "FinalRender/node") renderNetwork->advertise();
    });

    // `presence` says which stage each peer has open.
    auto presenceOnCurrentStage = stageManager.currentStageChanged.connect(
        [peersController](const usdcc::usd::StageRefPtr&) { peersController->updatePresence(); });

    // Set Up VS Code... (docs/VSCODE.md §4), from the Script Editor and the Plugins panel.
    const auto setUpVsCode = [&window, &python, &plugins](const QString& folder) {
        namespace setup = usdcc::scripting::editor_setup;
        QString error;
        const int port = usdcc::core::Settings::instance().get<int>(usdcc::scripting::kDebugPortKey, 5678);
        if (!setup::updateTypes(python, &error) ||
            !setup::setUpFolder(folder, setup::paths(python, plugins), setup::interpreter(python), port, &error)) {
            QMessageBox::warning(&window, QObject::tr("Set Up VS Code"), error);
            return;
        }
        QMessageBox box(QMessageBox::Information, QObject::tr("Set Up VS Code"),
                        QObject::tr("%1 is set up: VS Code completes usdcc, pxr and PySide6 there, and can attach its debugger.")
                            .arg(QDir::toNativeSeparators(folder)),
                        QMessageBox::Close, &window);
        QPushButton* open = setup::findVsCode().isEmpty() ? nullptr : box.addButton(QObject::tr("Open in VS Code"), QMessageBox::AcceptRole);
        // The extension, to run and debug from there, when it isn't there already.
        const bool offer = !setup::findVsCode().isEmpty() && !setup::extensionFile().isEmpty() && !setup::isExtensionInstalled();
        QPushButton* install = offer ? box.addButton(QObject::tr("Install Extension"), QMessageBox::AcceptRole) : nullptr;
        box.exec();
        if (open && box.clickedButton() == open) setup::openInVsCode(folder);
        if (install && box.clickedButton() == install) {
            window.statusBar()->showMessage(QObject::tr("Installing the VS Code extension..."));
            setup::installExtension(&window, [&window](bool ok, const QString& said) {
                window.statusBar()->clearMessage();
                usdcc::core::ToastRequest request;
                request.title = (ok ? QObject::tr("The VS Code extension is installed") : QObject::tr("The VS Code extension couldn't be installed")).toStdString();
                request.body = (ok ? QObject::tr("Reload VS Code's windows to use it.") : said.right(300)).toStdString();
                request.kind = ok ? usdcc::core::ToastKind::Success : usdcc::core::ToastKind::Error;
                window.toasts()->show(request);
                if (ok) {
                    USDCC_LOG_INFO("usdcc.editor", "Installed the VS Code extension");
                } else {
                    USDCC_LOG_WARNING("usdcc.editor", "VS Code couldn't install the extension: {}", said.toStdString());
                }
            });
        }
    };
    QObject::connect(scriptEditor, &usdcc::scripting::ScriptEditorSidePanel::setUpVsCodeRequested, &window, setUpVsCode);
    QObject::connect(pluginPanel, &usdcc::scripting::PluginManagerSidePanel::setUpVsCodeRequested, &window, setUpVsCode);
    // Those set up before: up to date with this usdcc, once it's up.
    QTimer::singleShot(3000, &window, [&python]() { usdcc::scripting::editor_setup::refreshTypes(python); });
    // Developing a plugin from inside the app (docs/PLUGIN_DEV.md).
    scriptEditor->setPluginHooks({[&plugins](const std::string& id) { return plugins.whyNotReloadable(id); },
                                  [&plugins, &python](const std::string& id) { return plugins.reload(id, python); }});
    QObject::connect(pluginPanel, &usdcc::scripting::PluginManagerSidePanel::editPluginRequested, scriptEditor,
                     [scriptEditor](const QString& id, const QString& name, const QString& folder, const QString& mainFile) {
                         scriptEditor->reveal();
                         scriptEditor->openPlugin(id, name, folder, mainFile);
                     });
    // The Schema Editor (docs/SCHEMAS.md §5): usdGenSchema with the app's own Python;
    // Restart as Restart and Load does, back to the Last session; Edit as Text in a
    // USDA panel; and the Schemas panel for Promote to Schema.
    {
        usdcc::usd::SchemaEditorHooks schemaHooks;
        if (python.isAvailable()) {
            schemaHooks.python.executable = python.executable();
            schemaHooks.python.paths = python.settings().paths;
        }
        // A deploy's OpenUSD libraries are beside the executable.
        schemaHooks.python.dllFolders = {std::filesystem::path(QCoreApplication::applicationDirPath().toStdU16String())};
        schemaHooks.restart = [&window, &restartRequested, &restartArguments]() {
            restartRequested = true;
            restartArguments = {QStringLiteral("--open-session"), QLatin1String(usdcc::ui::session::kLastSessionName)};
            window.close();
            if (window.isVisible()) restartRequested = false;
            return restartRequested;
        };
        // Edit as Text in a USDA panel (docs/USDA_VIEW.md §11.3): one already on the file,
        // raised, else a new one as a tab next to the Schemas panel; editing, at the class.
        schemaHooks.editText = [&window, &panelTypes, &stageManager, scriptEditor](const QString& path,
                                                                                   const QString& className) {
            const QString wanted = QFileInfo(path).canonicalFilePath();
            usdcc::usd::UsdaViewPanel* panel = nullptr;
            for (usdcc::usd::UsdaViewPanel* open : window.findChildren<usdcc::usd::UsdaViewPanel*>()) {
                if (open->source().kind != usdcc::usd::UsdaViewPanel::Source::Kind::File) continue;
                if (QFileInfo(QString::fromStdString(open->source().identifier)).canonicalFilePath() != wanted) continue;
                panel = open;
                if (!open->isClosed()) break;  // one on screen first
            }
            if (!panel) {
                ads::CDockManager* docks = window.dockManager();
                const QList<usdcc::usd::SchemaExplorerViewPanel*> schemas =
                    window.findChildren<usdcc::usd::SchemaExplorerViewPanel*>();
                ads::CDockAreaWidget* area = nullptr;
                for (usdcc::usd::SchemaExplorerViewPanel* schema : schemas) {
                    if (!schema->isClosed() && schema->dockAreaWidget()) area = schema->dockAreaWidget();
                }
                usdcc::ui::ViewPanel* made = nullptr;
                if (area) {
                    made = panelTypes.create(QStringLiteral("usda"), stageManager.currentStage(), docks, &window);
                    if (made) docks->addDockWidgetTabToArea(made, area);
                } else {
                    made = panelTypes.open(QStringLiteral("usda"), stageManager.currentStage(), docks, &window);
                }
                panel = qobject_cast<usdcc::usd::UsdaViewPanel*>(made);
                if (!panel) {  // no USDA panel type: the Script Editor, as before
                    scriptEditor->reveal();
                    scriptEditor->openFile(path);
                    return;
                }
                usdcc::usd::UsdaViewPanel::Source source;
                source.kind = usdcc::usd::UsdaViewPanel::Source::Kind::File;
                source.identifier = path.toStdString();
                panel->setSource(source);
            }
            if (panel->isClosed()) panel->toggleView(true);
            panel->setAsCurrentTab();
            panel->raise();
            const PXR_NS::SdfPath at = className.isEmpty() || !PXR_NS::SdfPath::IsValidIdentifier(className.toStdString())
                                           ? PXR_NS::SdfPath()
                                           : PXR_NS::SdfPath::AbsoluteRootPath().AppendChild(PXR_NS::TfToken(className.toStdString()));
            panel->view()->startEditingAt(at);
        };
        schemaHooks.showSchemasPanel = [&window, &panelTypes, &stageManager]() -> usdcc::usd::SchemaExplorerViewPanel* {
            const QList<usdcc::usd::SchemaExplorerViewPanel*> open = window.findChildren<usdcc::usd::SchemaExplorerViewPanel*>();
            usdcc::usd::SchemaExplorerViewPanel* panel = open.isEmpty() ? nullptr : open.front();
            if (!panel) {
                panel = qobject_cast<usdcc::usd::SchemaExplorerViewPanel*>(
                    panelTypes.open(QStringLiteral("schemas"), stageManager.currentStage(), window.dockManager(), &window));
            }
            if (panel) {
                panel->setAsCurrentTab();
                panel->raise();
            }
            return panel;
        };
        usdcc::usd::setSchemaEditorHooks(std::move(schemaHooks));
    }
    QObject::connect(pluginPanel, &usdcc::scripting::PluginManagerSidePanel::reloadPluginRequested, scriptEditor,
                     &usdcc::scripting::ScriptEditorSidePanel::reloadPlugin);
    QObject::connect(scriptEditor, &usdcc::scripting::ScriptEditorSidePanel::pluginReloaded, pluginPanel,
                     &usdcc::scripting::PluginManagerSidePanel::refresh);

    // The plugins' code, with the menus and registries they add to in place,
    // and before the layout is restored, so their panels come back like the
    // built-in ones (docs/PLUGINS.md §3.3).
    plugins.setPeers(peersController);
    plugins.activate(python);
    pluginPanel->refresh();
    // What a studio config requires and isn't running (docs/STUDIO_CONFIG.md §7): said until dismissed.
    for (const std::string& problem : plugins.requiredProblems()) {
        USDCC_LOG_TOAST_STICKY(usdcc::core::LogLevel::Error, "usdcc.plugins", "{}", problem);
    }
    // A plugin's workspaces/ folder, looked in after the settings' (docs/WORKSPACES.md §5).
    {
        QList<usdcc::ui::WorkspaceLibrary::Folder> folders;
        for (const usdcc::scripting::PluginInfo& plugin : plugins.plugins()) {
            if (plugin.state != usdcc::scripting::PluginState::Active) continue;
            const QString folder = QDir(QString::fromStdU16String(plugin.manifest.folder.u16string()))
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
    // window has settled (docs/WORKSPACES.md §6.3).
    const bool hadLayout = usdcc::ui::appSettings().contains(QStringLiteral("MainWindow/dockLayout"));
    window.restoreLayout();
    if (!hadLayout && startSession.isEmpty()) {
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
    if (!startSession.isEmpty()) {
        usdcc::scripting::SessionController::LoadOptions options;
        options.atStart = true;
        options.interactive = false;
        options.discardUnsaved = true;
        QString error;
        if (sessions.load(startSession, options, &error) != usdcc::scripting::SessionController::LoadResult::Loaded) {
            USDCC_LOG_WARNING("usdcc.session", "Couldn't start with the session {}: {}", startSession.toStdString(),
                              error.toStdString());
        }
        if (!positional.isEmpty()) {
            usdcc::assets::allowHostOfUrl(positional.front().toStdString());
            stageManager.openStage(positional.front().toStdString());
        }
    }
    // The Last session, as the window closes and while it's still on screen (§4.5).
    QObject::connect(&window, &usdcc::ui::MainWindow::closing, &window, [&sessions]() {
        QString error;
        if (!sessions.save(QLatin1String(usdcc::ui::session::kLastSessionName), sessions.takePreview(), false, &error)) {
            USDCC_LOG_WARNING("usdcc.session", "Couldn't save the Last session: {}", error.toStdString());
        }
    });

    // The current stage follows the focused view panel, and the title says
    // which it is.
    new usdcc::ui::CurrentStageTracker(window.dockManager(), &stageManager, &window);
    auto updateTitle = [&window, &stageManager](const usdcc::usd::StageRefPtr&) {
        window.setWindowTitle(usdcc::usd::windowTitle(stageManager));
    };
    // Opening or closing another stage can change how the current one is
    // named (shortStageNames()).
    auto titleOnCurrentStage = stageManager.currentStageChanged.connect(updateTitle);
    auto titleOnStageOpened = stageManager.stageOpened.connect(updateTitle);
    auto titleOnStageClosed = stageManager.stageClosed.connect(updateTitle);
    updateTitle(nullptr);

    // The status bar says which layer of the current stage edits go to
    // (docs/LAYER_EDITOR.md §3), following both the current stage and its
    // edit target.
    auto* editingLabel = new QLabel(&window);
    window.statusBar()->addPermanentWidget(editingLabel);
    // And which asset environment it's in (docs/ASSET_SOURCES.md §9).
    window.statusBar()->addPermanentWidget(new usdcc::usd::AssetEnvironmentButton(&stageManager, &window));
    usdcc::core::Signal<>::Connection editTargetOfCurrent;
    std::function<void()> updateEditing = [editingLabel, &stageManager]() {
        const usdcc::usd::StageRefPtr stage = stageManager.currentStage();
        const PXR_NS::SdfLayerHandle layer = stage ? stage->editTargetLayer() : PXR_NS::SdfLayerHandle();
        const QString variant = stage ? usdcc::usd::variantEditText(*stage) : QString();
        const QString layerName = layer ? QString::fromStdString(layer->GetDisplayName()) : QString();
        editingLabel->setText(!layer              ? QString()
                              : variant.isEmpty() ? QObject::tr("Editing: %1").arg(layerName)
                                                  : QObject::tr("%1, in %2").arg(variant, layerName));
        editingLabel->setToolTip(layer ? QString::fromStdString(layer->GetIdentifier()) : QString());
    };
    auto editingOnCurrentStage = stageManager.currentStageChanged.connect(
        [&editTargetOfCurrent, &updateEditing](const usdcc::usd::StageRefPtr& stage) {
            editTargetOfCurrent = stage ? stage->editTargetChanged.connect([&updateEditing]() { updateEditing(); })
                                        : usdcc::core::Signal<>::Connection();
            updateEditing();
        });
    updateEditing();

    // Downloads in the status bar, and a note when a stage asks for a host that isn't allowed.
    usdcc::usd::installAssetActivity(&window);
    (new usdcc::usd::AssetSourceRefresher(&window))->start();
    window.show();
#if USDCC_FEATURE_UPDATES
    // "Updated to ..." after an update, and the check a few seconds later (docs/UPDATES.md §4).
    updates.start();
#endif
#if USDCC_FEATURE_PACKS
    // The packs the user chose that this version lacks, a few seconds later (docs/USD_PLUGINS.md §10).
    appPacks.start();
#endif

    // Once the window is up and its layout settled (so panels the scripts add
    // stay docked, see MainWindow::layoutSettled()), with the initial stage
    // open if there is one: the startup scripts, then each --script, each as
    // one undo step like Debug > Run Python File. Their output goes to the log.
    const QStringList scripts = commandLine.values(scriptOption);
    const bool runStartup = !commandLine.isSet(noStartupScriptsOption);
    // Validation rules in Python files (docs/VALIDATION.md §5.2), before the scripts, which may
    // run them. --no-plugins leaves them out too: they're the user's code just the same.
    usdcc::scripting::ValidationRuleFiles ruleFiles(python, usdcc::scripting::ValidationRuleFiles::defaultFolders());
    const bool loadRules = !commandLine.isSet(noPluginsOption);
    {
        usdcc::usd::ValidationViewPanel::Hooks hooks;
        hooks.show = showValidation;
        hooks.showOutliner = [&window, &panelTypes, &stageManager](const usdcc::usd::StageRefPtr& stage) {
            usdcc::usd::OutlinerViewPanel* panel = nullptr;
            for (auto* each : window.findChildren<usdcc::usd::OutlinerViewPanel*>()) {
                if (each->currentStage() == stage && !each->isClosed()) panel = each;
            }
            if (!panel) {
                panel = qobject_cast<usdcc::usd::OutlinerViewPanel*>(
                    panelTypes.open(QStringLiteral("outliner"), stage, window.dockManager(), &window));
            }
            if (!panel) return;
            panel->setAsCurrentTab();
            panel->raise();
            panel->expandToSelection(stageManager.selectedPaths(stage));
        };
        if (python.isAvailable()) {
            hooks.editRule = [scriptEditor](const QString& file) {
                scriptEditor->reveal();
                scriptEditor->openFile(file);
            };
        }
        if (loadRules && python.isAvailable()) {
            hooks.newRule = [&ruleFiles, edit = hooks.editRule](QWidget* parent) {
                const QString name = QInputDialog::getText(parent, QObject::tr("New Rule"), QObject::tr("Name:"));
                if (name.trimmed().isEmpty()) return;
                QString error;
                const std::filesystem::path file = ruleFiles.create(name, &error);
                if (file.empty()) {
                    QMessageBox::warning(parent, QObject::tr("New Rule"), error);
                } else {
                    edit(QString::fromStdU16String(file.generic_u16string()));
                }
            };
        }
        hooks.openFolder = []() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(
                QString::fromStdU16String(usdcc::scripting::ValidationRuleFiles::userFolder().generic_u16string())));
        };
        usdcc::usd::ValidationViewPanel::setHooks(std::move(hooks));
    }
#if USDCC_FEATURE_EDITOR_LINK
    // Before the scripts, so an editor can connect while one is running.
    usdcc::scripting::EditorLink editorLink(python, scriptRunner, plugins, stageManager);
    if (!commandLine.isSet(noEditorLinkOption) && usdcc::core::Settings::instance().get<bool>(usdcc::scripting::kEditorLinkKey, true)) {
        QObject::connect(&window, &usdcc::ui::MainWindow::layoutSettled, &window, [&editorLink]() {
            QString error;
            if (editorLink.listen(usdcc::scripting::EditorLink::defaultName(), &error)) {
                USDCC_LOG_INFO("usdcc.editor", "Editors can connect at {}", editorLink.address().toStdString());
            } else {
                USDCC_LOG_WARNING("usdcc.editor", "Editors can't connect: {}", error.toStdString());
            }
        }, Qt::SingleShotConnection);
    }
#endif
    QObject::connect(&window, &usdcc::ui::MainWindow::layoutSettled, &window, [&python, &scriptRunner, &ruleFiles, loadRules, scripts, runStartup]() {
        if (loadRules) ruleFiles.sync();
        // The studio's first (docs/STUDIO_CONFIG.md §7), then the user's own.
        std::vector<std::filesystem::path> studioScripts;
        for (const usdcc::assets::StudioFolder& folder : usdcc::assets::studio().startupScriptFolders) {
            studioScripts.push_back(folder.folder);
        }
        usdcc::scripting::runStudioStartupScripts(python, studioScripts, runStartup);
        usdcc::scripting::runStartupScripts(python, usdcc::scripting::userScriptsFolder(), runStartup);
        // Every setting is defined by now, the plugins' and the startup scripts' too.
        usdcc::app::logStudioSettingProblems("usdcc.app");
        for (const QString& script : scripts) {
            if (!python.isAvailable()) {
                USDCC_LOG_ERROR("usdcc.python", "Can't run {}: {}", script.toStdString(), python.unavailableReason());
                continue;
            }
            scriptRunner.runFile(std::filesystem::path(script.toStdU16String()));
        }
    }, Qt::SingleShotConnection);

    // A crashed instance's USDA conversions left their temporary files (docs/PANEL_BUSY.md §5.3).
    usdcc::usd::UsdaView::removeLeftoverConversions();

    QTimer::singleShot(0, &window, [fileOpenEvents]() { fileOpenEvents->open(); });

    const int result = app.exec();
#if USDCC_FEATURE_EDITOR_LINK
    editorLink.close();  // before what it works on goes
#endif
    // A USDA conversion still running (docs/PANEL_BUSY.md §5.3): USD can't stop it, and a thread
    // inside USD as the process ends can crash it. Up to 10 s, then out without static
    // destructors.
    if (usdcc::usd::UsdaView::runningConversions() > 0) {
        USDCC_LOG_INFO("usdcc.app", "Finishing a USDA conversion...");
        if (!usdcc::usd::UsdaView::waitForConversions(10000)) {
            USDCC_LOG_WARNING("usdcc.app", "A USDA conversion is still running: quitting without waiting for it");
            usdcc::core::LogHub::instance().flush();  // quick_exit runs no destructor, the file sink's neither
            std::quick_exit(result);
        }
    }
    usdcc::usd::setOpenStageHandler({});  // it holds main()'s objects
    usdcc::usd::UsdaViewPanel::setNewPanelHandler({});
    // The window is closed (and its layout saved) but its panels still exist.
    panelTypes.savePanels(window.dockManager());
    plugins.deactivate(python);
    // A call that was queued (a plugin's QTimer.singleShot(0, ...), a queued signal) and that
    // no event loop will get to now holds a Python callable, which PySide lets go of through
    // Python. Left queued, ~QApplication would do that after Python has ended, and crash: what
    // usdcc_node had (src/cpp/node/main.cpp).
    QCoreApplication::removePostedEvents(nullptr, QEvent::MetaCall);
    if (restartRequested) {
        // The same app, with what it was started with that still applies.
        QStringList arguments = restartArguments;
        for (const QString& folder : commandLine.values(pluginPathOption)) arguments << QStringLiteral("--plugin-path") << folder;
        if (commandLine.isSet(noStartupScriptsOption)) arguments << QStringLiteral("--no-startup-scripts");
#if USDCC_FEATURE_EDITOR_LINK
        if (commandLine.isSet(noEditorLinkOption)) arguments << QStringLiteral("--no-editor-link");
#endif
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
    updates.applyIfRequested();
#endif
    return result;
}
