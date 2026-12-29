#pragma once

// What the steps of usdcc's startup (app_setup.h) share: the app's objects, owned here in an
// order that is also the order they are destroyed in, reversed. main() makes one and hands it
// to each step.

#if USDCC_FEATURE_PACKS
#include "usdcc/app/app_packs.h"
#endif
#if USDCC_FEATURE_UPDATES
#include "app_updates.h"
#endif

#include "usdcc/core/signal.h"
#if USDCC_FEATURE_MCP
#include "usdcc/mcp/mcp_service.h"
#endif
#include "usdcc/scripting/app_module.h"
#if USDCC_FEATURE_EDITOR_LINK
#include "usdcc/scripting/editor_link.h"
#endif
#include "usdcc/scripting/pack_store.h"
#include "usdcc/scripting/plugin_manager.h"
#include "usdcc/scripting/python_runtime.h"
#include "usdcc/scripting/script_runner.h"
#include "usdcc/scripting/session_controller.h"
#include "usdcc/scripting/validation_rule_files.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/ui/workspace_controller.h"
#include "usdcc/ui/workspace_library.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/undo_manager.h"

#include <DockWidget.h>

#include <QApplication>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

class QAction;
class QMenu;

namespace usdcc::scripting {
class PluginManagerSidePanel;
class ScriptEditorSidePanel;
}  // namespace usdcc::scripting

namespace usdcc::tools {
class ToolSet;
}

namespace usdcc::ui {
class PeersController;
}

namespace usdcc::usd {
class PlaybackController;
class StageOpener;
}  // namespace usdcc::usd

namespace usdcc::app {

class CommandLine;

// The static hooks startup installs: a std::function or a pointer that library code keeps and
// calls, and that captures the app's objects. Each is put back to empty when this goes, in the
// reverse order, before any of what they capture.
class StaticHooks {
public:
    StaticHooks() = default;
    StaticHooks(const StaticHooks&) = delete;
    StaticHooks& operator=(const StaticHooks&) = delete;
    ~StaticHooks() { clear(); }

    // set(value) now, and set({}) when cleared.
    template <typename Arg>
    void install(void (*set)(Arg), std::decay_t<Arg> value) {
        set(std::move(value));
        m_clear.emplace_back([set]() { set(std::decay_t<Arg>{}); });
    }
    // `undo` when cleared, for a hook that isn't set with a setter of its own.
    void onClear(std::function<void()> undo) { m_clear.push_back(std::move(undo)); }

    void clear() {
        while (!m_clear.empty()) {
            const std::function<void()> undo = std::move(m_clear.back());
            m_clear.pop_back();
            undo();
        }
    }

private:
    std::vector<std::function<void()>> m_clear;
};

struct AppContext {
    AppContext(QApplication& application, const CommandLine& arguments, const QString& logFile)
        : app(application), commandLine(arguments), logFilePath(logFile) {}
    AppContext(const AppContext&) = delete;
    AppContext& operator=(const AppContext&) = delete;

    QApplication& app;
    const CommandLine& commandLine;
    const QString logFilePath;

    // Made in this order (each by the step of startup that needs it first, with make()) and
    // destroyed in the reverse.
    std::unique_ptr<scripting::PackStore> packs;
    std::unique_ptr<scripting::PluginManager> plugins;
    // Before `window` (and so destroyed after it) since the viewport panels are parented
    // into `window` and hold usdcc::core::Signal connections to this (see stage_manager.h).
    // Owned here (the app's composition root) rather than by MainWindow, which stays
    // decoupled from any one specific StageManager instance.
    std::unique_ptr<usd::StageManager> stageManager;
    core::Signal<usd::StageRefPtr>::Connection recentFilesConnection;
    std::shared_ptr<usd::UndoManager> undoManager;
    // The ViewPanel types the Stages menu (and the viewport for a newly opened stage) can
    // create. Before `window` so it outlives the menu that reads it.
    ui::ViewPanelRegistry panelTypes;
    // The embedded Python (docs/done/SCRIPTING.md §3). After the stage manager and before the
    // window, so it is finalized after the panels are gone but while the stages Python may
    // still reference exist.
    std::unique_ptr<scripting::PythonRuntime> python;

    // What the window's panels and dialogs hold raw pointers to (the Script Editor its
    // runner, the Plugins panel the packs, the Validation panel's hooks the rule files, the
    // Sessions dialog the sessions): made after the window, where startup needs them, but
    // declared before it so they outlive it.
    std::unique_ptr<scripting::SessionController> sessions;
    std::unique_ptr<scripting::ScriptRunner> scriptRunner;
#if USDCC_FEATURE_PACKS
    std::unique_ptr<AppPacks> appPacks;
#endif
    std::unique_ptr<scripting::ValidationRuleFiles> ruleFiles;

    std::unique_ptr<ui::MainWindow> window;

    // The rest, destroyed before the window: what holds on to it, or to its children.
    std::shared_ptr<tools::ToolSet> toolSet;
    usd::PlaybackController* playback = nullptr;
    QAction* fitAllViewsAction = nullptr;
    std::unique_ptr<ui::WorkspaceLibrary> workspaceLibrary;
    std::unique_ptr<ui::WorkspaceController> workspaces;
    // While a session loads, a stage opened doesn't get a viewport of its own: the session
    // says which panels there are.
    bool sessionLoading = false;
    // restart(): asked for, and what to start with.
    bool restartRequested = false;
    QStringList restartArguments;
    std::unique_ptr<scripting::AppContextScope> scriptingContext;
    scripting::ScriptEditorSidePanel* scriptEditor = nullptr;
    QString startSession;
    // The stage named on the command line, while the app starts: its viewport setup waits for the
    // layout (restoreSession()).
    std::weak_ptr<usd::Stage> initialStage;
    usd::StageOpener* stageOpener = nullptr;
    core::Signal<usd::StageRefPtr>::Connection viewportOnStageOpened;
    QMenu* sendToMenu = nullptr;
    core::Signal<usd::StageRefPtr>::Connection undoOnStageClosed;
    QMenu* helpMenu = nullptr;
    QMenu* debugMenu = nullptr;
#if USDCC_FEATURE_UPDATES
    std::unique_ptr<AppUpdates> updates;
#endif
    scripting::PluginManagerSidePanel* pluginPanel = nullptr;
    ui::PeersController* peersController = nullptr;
    core::Signal<>::Connection renderersAdvertised;
    core::Signal<const std::string&>::Connection renderNodeSetting;
    core::Signal<usd::StageRefPtr>::Connection presenceOnCurrentStage;
    core::Signal<usd::StageRefPtr>::Connection titleOnCurrentStage;
    core::Signal<usd::StageRefPtr>::Connection titleOnStageOpened;
    core::Signal<usd::StageRefPtr>::Connection titleOnStageClosed;
    core::Signal<>::Connection editTargetOfCurrent;
    std::function<void()> updateEditing;
    core::Signal<usd::StageRefPtr>::Connection editingOnCurrentStage;
#if USDCC_FEATURE_EDITOR_LINK
    std::unique_ptr<scripting::EditorLink> editorLink;
#endif
#if USDCC_FEATURE_MCP
    std::unique_ptr<mcp::McpService> mcp;
#endif
    // Last, so cleared first.
    StaticHooks hooks;

    // Closes the window, asking what closing asks, and once the app has quit starts it again
    // with `arguments` (shutDown()). False when closing was cancelled.
    bool restart(const QStringList& arguments);
    // The same, back to the Last session (docs/done/SESSIONS.md §4.5).
    bool restartWithLastSession();
};

// The open stage whose root layer is the file at `path`, or null: compared as canonical paths,
// without case where the file system usually has none (Windows, macOS). A URL is never open.
usd::StageRefPtr openStageOfFile(const usd::StageManager& stages, const QString& path);

// A stage that is open already, brought forward as if it had just been opened: its viewport
// (one on screen first, else a closed one, reopened; without one, a new one) to the front and
// focused, and the stage made current.
void bringStageForward(AppContext& ctx, const usd::StageRefPtr& stage);

// Makes the object `slot` holds; returns it.
template <typename T, typename... Args>
T& make(std::unique_ptr<T>& slot, Args&&... args) {
    slot = std::make_unique<T>(std::forward<Args>(args)...);
    return *slot;
}

// The open panel of type Panel showing `stage` (the last one found), else one opened as
// `type` from the panel types. Null when there is none and none can be made.
template <typename Panel>
Panel* findOrOpenPanel(AppContext& ctx, const QString& type, const usd::StageRefPtr& stage) {
    Panel* panel = nullptr;
    for (auto* each : ctx.window->template findChildren<Panel*>()) {
        if (each->currentStage() == stage && !each->isClosed()) panel = each;
    }
    if (!panel) {
        panel = qobject_cast<Panel*>(ctx.panelTypes.open(type, stage, ctx.window->dockManager(), ctx.window.get()));
    }
    return panel;
}

// A panel's tab to the front, and the panel raised.
inline void bringForward(ads::CDockWidget* panel) {
    panel->setAsCurrentTab();
    panel->raise();
}

// findOrOpenPanel(), brought forward.
template <typename Panel>
Panel* showPanel(AppContext& ctx, const QString& type, const usd::StageRefPtr& stage) {
    Panel* panel = findOrOpenPanel<Panel>(ctx, type, stage);
    if (panel) bringForward(panel);
    return panel;
}

// A slot showing one non-modal Dialog: made by `make` the first time, and again once it has
// been closed (it deletes itself then); shown again, raised and activated each time.
template <typename Dialog, typename Make>
auto singleDialog(Make factory) {
    return [make = std::move(factory), dialog = std::make_shared<QPointer<Dialog>>()]() {
        if (!*dialog) {
            *dialog = make();
            (*dialog)->setAttribute(Qt::WA_DeleteOnClose);
        }
        (*dialog)->show();
        (*dialog)->raise();
        (*dialog)->activateWindow();
    };
}

}  // namespace usdcc::app
