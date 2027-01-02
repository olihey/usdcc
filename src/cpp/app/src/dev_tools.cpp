// Developer tools: Debug's entries, Set Up VS Code, developing a plugin in the app, and the
// Schema Editor's hooks.

#include "app_context.h"
#include "app_setup.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/settings.h"
#include "usdcc/scripting/editor_setup.h"
#include "usdcc/scripting/plugin_manager_side_panel.h"
#include "usdcc/scripting/python_settings.h"
#include "usdcc/scripting/script_editor_side_panel.h"
#include "usdcc/ui/toast_manager.h"
#include "usdcc/usd/log_test_messages.h"
#include "usdcc/usd/properties/data_type_gallery_dialog.h"
#include "usdcc/usd/schema_explorer_view_panel.h"
#include "usdcc/usd/schema_library_editor.h"
#include "usdcc/usd/shader_nodes_dialog.h"
#include "usdcc/usd/usda_view.h"
#include "usdcc/usd/usda_view_panel.h"

#include <DockAreaWidget.h>
#include <DockManager.h>

#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>

#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>

#include <utility>

namespace usdcc::app {

void buildDebugMenu(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::scripting::PythonRuntime& python = *ctx.python;
    usdcc::scripting::ScriptRunner& scriptRunner = *ctx.scriptRunner;
    QMenu* debugMenu = ctx.debugMenu;

    // One non-modal instance of each; the action again brings it back to front.
    QAction* dataTypesAction = debugMenu->addAction(QObject::tr("USD &Data Types..."));
    QObject::connect(dataTypesAction, &QAction::triggered, &window,
                     singleDialog<usdcc::usd::properties::DataTypeGalleryDialog>(
                         [&window]() { return new usdcc::usd::properties::DataTypeGalleryDialog(&window); }));
    // The Material Editor's catalog (docs/done/MATERIAL_EDITOR.md §3).
    QAction* shaderNodesAction = debugMenu->addAction(QObject::tr("&Shader Nodes..."));
    QObject::connect(shaderNodesAction, &QAction::triggered, &window,
                     singleDialog<usdcc::usd::ShaderNodesDialog>([&window]() { return new usdcc::usd::ShaderNodesDialog(&window); }));
    // Checks for the Log panel (docs/done/LOGGING.md §7): one message of every
    // level from every source, and a large burst.
    debugMenu->addSeparator();
    QAction* testMessagesAction = debugMenu->addAction(QObject::tr("Emit &Test Log Messages"));
    QObject::connect(testMessagesAction, &QAction::triggered, &window, []() { usdcc::usd::emitLogTestMessages(); });
    QAction* burstAction = debugMenu->addAction(QObject::tr("Emit 10 000 Log &Messages"));
    QObject::connect(burstAction, &QAction::triggered, &window, []() { usdcc::usd::emitLogBurst(10000); });
    // One toast of every kind, a long one, a sticky one and one from the log
    // (docs/done/NOTIFICATIONS.md).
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
            scriptRunner.runFile(usdcc::core::toPath(path));
        }
    });
}

void connectDevTools(AppContext& ctx) {
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::ui::ViewPanelRegistry& panelTypes = ctx.panelTypes;
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;
    usdcc::scripting::PythonRuntime& python = *ctx.python;
    usdcc::scripting::PluginManager& plugins = *ctx.plugins;
    usdcc::scripting::ScriptEditorSidePanel* scriptEditor = ctx.scriptEditor;
    usdcc::scripting::PluginManagerSidePanel* pluginPanel = ctx.pluginPanel;

    // Set Up VS Code... (docs/done/VSCODE.md §4), from the Script Editor and the Plugins panel.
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
    // Developing a plugin from inside the app (docs/done/PLUGIN_DEV.md).
    scriptEditor->setPluginHooks({[&plugins](const std::string& id) { return plugins.whyNotReloadable(id); },
                                  [&plugins, &python](const std::string& id) { return plugins.reload(id, python); }});
    QObject::connect(pluginPanel, &usdcc::scripting::PluginManagerSidePanel::editPluginRequested, scriptEditor,
                     [scriptEditor](const QString& id, const QString& name, const QString& folder, const QString& mainFile) {
                         scriptEditor->reveal();
                         scriptEditor->openPlugin(id, name, folder, mainFile);
                     });
    // The Schema Editor (docs/done/SCHEMAS.md §5): usdGenSchema with the app's own Python;
    // Restart as Restart and Load does, back to the Last session; Edit as Text in a
    // USDA panel; and the Schemas panel for Promote to Schema.
    {
        usdcc::usd::SchemaEditorHooks schemaHooks;
        if (python.isAvailable()) {
            schemaHooks.python.executable = python.executable();
            schemaHooks.python.paths = python.settings().paths;
        }
        // A deploy's OpenUSD libraries are beside the executable.
        schemaHooks.python.dllFolders = {usdcc::core::toPath(QCoreApplication::applicationDirPath())};
        schemaHooks.restart = [&ctx]() { return ctx.restartWithLastSession(); };
        // Edit as Text in a USDA panel (docs/in-progress/USDA_VIEW.md §11.3): one already on the
        // file, raised, else a new one as a tab next to the Schemas panel; editing, at the class.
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
                // Beside the Schemas panel, unless Settings names a place for new ones.
                const bool automatic =
                    usdcc::ui::ViewPanelRegistry::dockingArea(QStringLiteral("usda")) ==
                    usdcc::ui::ViewPanelRegistry::DockingArea::Automatic;
                if (area && automatic) {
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
            bringForward(panel);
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
            if (panel) bringForward(panel);
            return panel;
        };
        ctx.hooks.install(&usdcc::usd::setSchemaEditorHooks, std::move(schemaHooks));
    }
    QObject::connect(pluginPanel, &usdcc::scripting::PluginManagerSidePanel::reloadPluginRequested, scriptEditor,
                     &usdcc::scripting::ScriptEditorSidePanel::reloadPlugin);
    QObject::connect(scriptEditor, &usdcc::scripting::ScriptEditorSidePanel::pluginReloaded, pluginPanel,
                     &usdcc::scripting::PluginManagerSidePanel::refresh);
}

}  // namespace usdcc::app
