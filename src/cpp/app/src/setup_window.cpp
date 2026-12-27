// The main window and what is the window's from the start: the tools, the timeline, the
// workspaces, sessions and the Script Editor. And showing it.

#include "app_context.h"
#include "app_setup.h"

#include "usdcc/scripting/script_editor_side_panel.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/log_panel.h"
#include "usdcc/ui/workspace_applier.h"
#include "usdcc/usd/audio_playback.h"
#include "usdcc/usd/element_tools.h"
#include "usdcc/usd/playback_controller.h"
#include "usdcc/usd/timeline_bar.h"
#include "usdcc/usd/viewport_tool_bars.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QObject>
#include <QToolButton>

#include <algorithm>
#include <string>
#include <vector>

namespace usdcc::app {

void makeWindow(AppContext& ctx) {
    usd::StageManager& stageManager = *ctx.stageManager;
    ui::MainWindow& window = make(ctx.window);
    window.logPanel()->setLogFile(ctx.logFilePath);

    // The editing tools and which is active, shared by every viewport and
    // driven by the tool rail / options bar in the main window's layout (the
    // toolbars are owned by `window`).
    ctx.toolSet = std::make_shared<tools::ToolSet>();
    // Select Elements and Paint (docs/done/PRIMVAR_VIEWER.md §21, §22), after the transform tools.
    usd::addElementTools(*ctx.toolSet, usd::stageLookup(&stageManager));
    new usd::ViewportToolBars(&window, ctx.toolSet, &stageManager);
    // The timeline (docs/done/ANIMATION.md §4.2, §4.3): one transport, on the current stage,
    // in a bar under the dock area. Both are the window's.
    ctx.playback = new usd::PlaybackController(&stageManager, &window);
    ctx.playback->addActions(&window);
    // The stage's sounds, with it (docs/in-progress/AUDIO.md §5).
    auto* sounds = new usd::AudioPlayback(ctx.playback, &window);
    auto* timelineBar = new usd::TimelineBar(ctx.playback, ctx.undoManager, &window);
    timelineBar->setAudioPlayback(sounds);
    timelineBar->addActions(&window);  // Set Key, Next Key, Previous Key (docs/done/ANIMATION.md phase 2)
    window.setBottomBar(timelineBar, QObject::tr("Timeline"));
    // F: fit the active viewport to the selection, or to the whole stage.
    usd::ViewportViewPanel::addFitToViewAction(&window);
    // The active viewport's HUD on or off (no key until one is set).
    usd::ViewportViewPanel::addToggleHudAction(&window);
    // Shift+F: fit every viewport on screen (docs/done/WORKSPACES.md §3.5.7).
    ctx.fitAllViewsAction = usd::ViewportViewPanel::addFitAllViewsAction(&window);

    // Workspaces (docs/done/WORKSPACES.md): predefined layouts of the view panels, from JSON
    // files in folders; the title bar's button switches between them. The app's three
    // fixed panels are only ever closed, never deleted (sessions count on them).
    ui::WorkspaceLibrary& workspaceLibrary = make(ctx.workspaceLibrary);
    ui::WorkspaceController& workspaces = make(ctx.workspaces,
                                               ui::workspace::ApplyContext{&window, &ctx.panelTypes, &stageManager, {QStringLiteral("Viewport"), QStringLiteral("Outliner"), QStringLiteral("Attributes")}},
                                               &workspaceLibrary);
    workspaces.setFitAllViewsAction(ctx.fitAllViewsAction);
    window.addTitleBarWidget(workspaces.createButton(&window));
}

void makeSessions(AppContext& ctx) {
    usd::StageManager& stageManager = *ctx.stageManager;
    ui::MainWindow& window = *ctx.window;
    scripting::PythonRuntime& python = *ctx.python;
    scripting::PackStore& packs = *ctx.packs;
    ui::WorkspaceController& workspaces = *ctx.workspaces;

    // Scripts reach the app's stages, undo history, tools, window and view
    // panel types through these (usdcc.usd / usdcc.app / usdcc.tools,
    // docs/done/SCRIPTING.md §4, §8) until this goes out of scope, before the tool
    // set does. ScriptRunner makes each run one undo step per stage it
    // changes. Python view panel types registered in panelTypes outlive the
    // interpreter; they let go of their Python class without it.
    // Sessions (docs/done/SESSIONS.md). While one loads, a stage opened doesn't get a
    // viewport of its own (showStagesAsTheyOpen()): the session says which panels there are.
    scripting::SessionController::Context sessionContext;
    sessionContext.stageManager = &stageManager;
    sessionContext.window = &window;
    sessionContext.panelTypes = &ctx.panelTypes;
    sessionContext.plugins = ctx.plugins.get();
    sessionContext.python = &python;
    sessionContext.fixedPanels = {QStringLiteral("Viewport"), QStringLiteral("Outliner"), QStringLiteral("Attributes")};
    sessionContext.setLoading = [&ctx](bool loading) { ctx.sessionLoading = loading; };
    sessionContext.workspace = [&workspaces]() { return workspaces.currentId(); };
    sessionContext.setWorkspace = [&workspaces](const QString& id) { workspaces.setCurrentId(id); };
    sessionContext.packRemoved = [&packs](const QString& pack) {
        const std::vector<std::string> removed = packs.removed();
        return std::find(removed.begin(), removed.end(), pack.toStdString()) != removed.end();
    };
    // Restart and Load (§4.3): closes the window, asking what closing asks, and once
    // the app has quit starts it again with `arguments` (shutDown()).
    sessionContext.restart = [&ctx](const QStringList& arguments) { return ctx.restart(arguments); };
    scripting::SessionController& sessions = make(ctx.sessions, sessionContext);

    make(ctx.scriptingContext, scripting::AppContext{&stageManager, ctx.undoManager.get(), ctx.toolSet.get(), &window,
                                                     &ctx.panelTypes, ctx.plugins.get(), &sessions, &workspaces, ctx.playback});
    scripting::ScriptRunner& scriptRunner = make(ctx.scriptRunner, python, stageManager, *ctx.undoManager);
    // Docked on the right until the user moves it (a saved layout wins).
    ctx.scriptEditor = new scripting::ScriptEditorSidePanel(python, scriptRunner);
    window.addSidePanel(ctx.scriptEditor, Qt::RightDockWidgetArea);
    sessions.setScriptEditor(ctx.scriptEditor);
}

void showWindow(AppContext& ctx) {
    ctx.window->show();
#if USDCC_FEATURE_UPDATES
    // "Updated to ..." after an update, and the check a few seconds later
    // (docs/done/UPDATES.md §4).
    ctx.updates->start();
#endif
#if USDCC_FEATURE_PACKS
    // The packs the user chose that this version lacks, a few seconds later
    // (docs/in-progress/USD_PLUGINS.md §10).
    ctx.appPacks->start();
#endif
}

}  // namespace usdcc::app
