// The menus after File (Edit, View, Create, Physics, Render, Stages, Help; Debug's entries
// are in dev_tools.cpp), and the Plugins panel.

#include "app_context.h"
#include "app_setup.h"

#include "usdcc/scripting/plugin_manager_side_panel.h"
#include "usdcc/ui/about_dialog.h"
#include "usdcc/ui/settings_dialog.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/asset_servers_editor.h"
#include "usdcc/usd/create_menu.h"
#include "usdcc/usd/current_stage_ui.h"
#include "usdcc/usd/physics_menu.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/prim_drop.h"
#include "usdcc/usd/render/render_menu.h"
#include "usdcc/usd/selection_menu.h"
#include "usdcc/usd/stages_menu.h"
#include "usdcc/usd/usd_runtime_dialog.h"
#include "usdcc/usd/view_panels_menu.h"

#include <pxr/pxr.h>

#include <QAction>
#include <QDesktopServices>
#include <QMenu>
#include <QMenuBar>
#include <QUrl>

#include <filesystem>

// MaterialX's version, for Help > About, when OpenUSD was built with it: its
// generated header is self-contained, so nothing else of MaterialX is needed.
#if __has_include(<MaterialXCore/Generated.h>)
#include <MaterialXCore/Generated.h>
#define USDCC_MATERIALX_STR2(x) #x
#define USDCC_MATERIALX_STR(x) USDCC_MATERIALX_STR2(x)
#define USDCC_MATERIALX_VERSION                  \
    USDCC_MATERIALX_STR(MATERIALX_MAJOR_VERSION) \
    "." USDCC_MATERIALX_STR(MATERIALX_MINOR_VERSION) "." USDCC_MATERIALX_STR(MATERIALX_BUILD_VERSION)
#endif

namespace usdcc::app {

void buildMenus(AppContext& ctx) {
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::ui::ViewPanelRegistry& panelTypes = ctx.panelTypes;
    usdcc::ui::WorkspaceController& workspaces = *ctx.workspaces;
    const std::shared_ptr<usdcc::usd::UndoManager> undoManager = ctx.undoManager;
    usdcc::usd::PlaybackController* playback = ctx.playback;

    // A closed stage's undo history goes with it (it also holds the stage).
    ctx.undoOnStageClosed = stageManager.stageClosed.connect(
        [undoManager](const usdcc::usd::StageRefPtr& stage) { undoManager->removeStage(stage); });

    // Undo and Redo act on the current stage: the stage of the view panel
    // last focused (CurrentStageTracker below, docs/done/CURRENT_STAGE.md). They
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
    // Cut, Copy, Paste and Duplicate, on the current stage's selection
    // (docs/in-progress/COPY_AND_FLATTEN.md §4).
    usdcc::usd::prim_clipboard::addMenuEntries(
        editMenu, undoManager.get(), &stageManager, [&stageManager]() { return stageManager.currentStage(); }, &window,
        usdcc::usd::prim_clipboard::Where::MenuBar);
    // Paste Special: flattened, as a reference, as a payload (docs/in-progress/CROSS_STAGE.md
    // §6.1).
    usdcc::usd::prim_drop::addPasteSpecialMenu(
        editMenu, undoManager.get(), &stageManager, [&stageManager]() { return stageManager.currentStage(); }, &window);
    editMenu->addSeparator();
    // Edit > Selection: None, All, Invert, By Type, By Schema, By Name
    // (docs/done/SELECTION_MENU.md).
    editMenu->addMenu(new usdcc::usd::SelectionMenu(&stageManager, &window));
    editMenu->addSeparator();
    // The servers, environments, web hosts and logins of the asset configuration
    // (docs/in-progress/REMOTE_ASSETS.md §10.1).
    ctx.hooks.install(&usdcc::usd::AssetServersDialog::setStageManager, &stageManager);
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
    // View > Workspace, first: the title bar button's menu (docs/done/WORKSPACES.md §6.2).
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
    ctx.hooks.install(
        &usdcc::ui::ViewPanel::setTabWorkspaceMenu,
        [&workspaces](QWidget* parent) { return workspaces.createMenu(QObject::tr("&Workspace"), parent); });

    // Create > a prim of any type, in the current stage (docs/done/CREATE_MENU.md).
    window.mainMenuBar()->addMenu(new usdcc::usd::PrimCreateMenu(&stageManager, undoManager, &window));
    // Physics > rigid bodies, colliders, a ground and a scene; Simulate
    // (docs/done/PHYSICS.md §5.4).
    window.mainMenuBar()->addMenu(new usdcc::usd::PhysicsMenu(&stageManager, undoManager, playback, &window));

    // Render > Render Frame, Render Animation, Render Settings, Render Queue
    // (docs/done/FINAL_RENDER.md §5).
    window.mainMenuBar()->addMenu(
        usdcc::render::createRenderMenu(&stageManager, &panelTypes, window.dockManager(), &window));

    // Stages > <stage> > Workspace, a new panel of each type, or Close Stage.
    auto* stagesMenu = new usdcc::usd::StagesMenu(&stageManager, &panelTypes, window.dockManager(), &window);
    stagesMenu->setWorkspaces(&workspaces);
    window.mainMenuBar()->addMenu(stagesMenu);

    // Help before Debug; filled by buildHelpMenu().
    ctx.helpMenu = window.mainMenuBar()->addMenu(QObject::tr("&Help"));

    // Developer tools, last; always shown until a setting can hide it (M10). Filled by
    // buildDebugMenu().
    ctx.debugMenu = window.mainMenuBar()->addMenu(QObject::tr("&Debug"));
}

void buildHelpMenu(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::scripting::PythonRuntime& python = *ctx.python;
    QMenu* helpMenu = ctx.helpMenu;

    // Help > docs/done/USD_RUNTIME.md §1.
    QAction* usdRuntimeAction = helpMenu->addAction(QObject::tr("&USD Runtime..."));
    usdRuntimeAction->setStatusTip(QObject::tr(
        "The OpenUSD usdcc runs with: its plugins, file formats, render delegates, "
        "environment and debug flags"));
    QObject::connect(usdRuntimeAction, &QAction::triggered, &window,
                     [&window]() { usdcc::usd::UsdRuntimeDialog::showDialog(&window); });
    helpMenu->addSeparator();
#if USDCC_FEATURE_UPDATES
    // Help > Check for Updates (docs/done/UPDATES.md §4): an installed usdcc updates itself from
    // the GitHub releases; any other copy is pointed to them. Closing for Restart Now asks what
    // File > Exit asks. Not in a build without the Updates feature
    // (docs/in-progress/BUILD_OPTIONS.md).
    usdcc::app::AppUpdates& updates = make(ctx.updates, &window, [&window]() {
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
}

void addPluginsPanel(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::scripting::PluginManager& plugins = *ctx.plugins;
    [[maybe_unused]] usdcc::scripting::PythonRuntime& python = *ctx.python;  // for the packs

    // In the View menu, and off until the user opens it (a saved layout wins).
    auto* pluginPanel = ctx.pluginPanel = new usdcc::scripting::PluginManagerSidePanel(plugins);
    window.addSidePanel(pluginPanel, Qt::RightDockWidgetArea);
    pluginPanel->hide();
#if USDCC_FEATURE_PACKS
    // The packs usdcc can download, under the plugins and managed there alone
    // (docs/in-progress/USD_PLUGINS.md §10): a pack is plugins of any kind. Restart Now closes the
    // window as File > Exit does and comes back with the last session, as a restart for a schema
    // does.
    usdcc::app::AppPacks& appPacks =
        make(ctx.appPacks, usdcc::app::AppPacks::Options{.store = ctx.packs.get(),
                                                         .python = python.isAvailable() ? python.executable() : std::filesystem::path(),
                                                         .toasts = window.toasts(),
                                                         .restart = [&ctx]() { return ctx.restartWithLastSession(); }});
    pluginPanel->setPackCatalog(&appPacks);
#if USDCC_FEATURE_UPDATES
    // An update of usdcc takes the chosen packs along, fetched for the new version first.
    ctx.updates->setPacks(&appPacks);
#endif
#endif
}

}  // namespace usdcc::app
