// File: open, preview, create, sessions, save, close, import, Send To and Exit.

#include "app_context.h"
#include "app_setup.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/scripting/sessions_dialog.h"
#include "usdcc/ui/log_panel.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/settings.h"
#include "usdcc/usd/asset_picker.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_settings.h"
#include "usdcc/usd/close_stage_dialog.h"
#include "usdcc/usd/current_stage_ui.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/mesh_import_actions.h"
#include "usdcc/usd/open_stage_options_dialog.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/prim_tree_dialog.h"
#include "usdcc/usd/recent_files.h"
#include "usdcc/usd/save_stage_as.h"
#include "usdcc/usd/stage_names.h"
#include "usdcc/usd/stage_opener.h"
#include "usdcc/usd/stages_menu.h"
#include "usdcc/usd/usda_preview_dialog.h"
#include "usdcc/usd/usda_view_panel.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <DockManager.h>

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <QAction>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>

#include <algorithm>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

namespace usdcc::app {

void buildFileMenu(AppContext& ctx) {
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::ui::ViewPanelRegistry& panelTypes = ctx.panelTypes;
    usdcc::ui::WorkspaceLibrary& workspaceLibrary = *ctx.workspaceLibrary;
    usdcc::ui::WorkspaceController& workspaces = *ctx.workspaces;
    usdcc::scripting::SessionController& sessions = *ctx.sessions;
    const std::shared_ptr<usdcc::usd::UndoManager> undoManager = ctx.undoManager;
    usdcc::usd::StageOpener* stageOpener = ctx.stageOpener;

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
    ctx.hooks.install(&usdcc::ui::ViewPanel::setTabMenuExtension, [&window](usdcc::ui::ViewPanel* panel, QMenu* menu) {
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
    ctx.hooks.install(&usdcc::usd::UsdaViewPanel::setNewPanelHandler, [&window, &panelTypes](const usdcc::usd::StageRefPtr& stage) {
        return qobject_cast<usdcc::usd::UsdaViewPanel*>(
            panelTypes.open(QStringLiteral("usda"), stage, window.dockManager(), &window));
    });

    ctx.hooks.install(&usdcc::usd::setOpenStageHandler, [&stageManager, &window, &panelTypes, stageOpener](const QString& path) {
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
    ctx.sendToMenu = fileMenu->addMenu(QObject::tr("Send &To"));
    ctx.sendToMenu->setObjectName(QStringLiteral("sendToMenu"));
    fileMenu->addSeparator();
    QAction* exitAction = fileMenu->addAction(QObject::tr("E&xit"), &window, &QWidget::close);
    exitAction->setStatusTip(QObject::tr("Close usdcc"));
    exitAction->setMenuRole(QAction::QuitRole);
}

}  // namespace usdcc::app
