// What runs Python once the app is up: the validation rules in Python files, the editor link,
// the MCP server, and the startup scripts and --script files.

#include "app_context.h"
#include "app_setup.h"
#include "command_line.h"
#include "usdcc/app/startup.h"

#include "usdcc/assets/studio_config.h"
#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/settings.h"
#include "usdcc/scripting/script_editor_side_panel.h"
#include "usdcc/scripting/startup_scripts.h"
#if USDCC_FEATURE_MCP
#include "usdcc/mcp/client_mark.h"
#include "usdcc/ui/settings_dialog.h"
#endif
#include "usdcc/usd/outliner_view_panel.h"
#include "usdcc/usd/usda_view.h"
#include "usdcc/usd/validation_view_panel.h"

#include <QDesktopServices>
#include <QInputDialog>
#include <QMessageBox>
#include <QStatusBar>
#include <QUrl>

#include <filesystem>
#include <utility>
#include <vector>

namespace usdcc::app {

void prepareScripts(AppContext& ctx) {
    const CommandLine& commandLine = ctx.commandLine;
    usdcc::ui::MainWindow& window = *ctx.window;
    usdcc::usd::StageManager& stageManager = *ctx.stageManager;
    usdcc::scripting::PythonRuntime& python = *ctx.python;
    usdcc::scripting::ScriptRunner& scriptRunner = *ctx.scriptRunner;
    usdcc::scripting::ScriptEditorSidePanel* scriptEditor = ctx.scriptEditor;
#if USDCC_FEATURE_EDITOR_LINK
    usdcc::scripting::PluginManager& plugins = *ctx.plugins;
#endif

    // Once the window is up and its layout settled (so panels the scripts add
    // stay docked, see MainWindow::layoutSettled()), with the initial stage
    // open if there is one: the startup scripts, then each --script, each as
    // one undo step like Debug > Run Python File. Their output goes to the log.
    const QStringList scripts = commandLine.values(commandLine.script);
    const bool runStartup = !commandLine.isSet(commandLine.noStartupScripts);
    // Validation rules in Python files (docs/done/VALIDATION.md §5.2), before the scripts,
    // which may run them. --no-plugins leaves them out too: they're the user's code just the same.
    usdcc::scripting::ValidationRuleFiles& ruleFiles =
        make(ctx.ruleFiles, python, usdcc::scripting::ValidationRuleFiles::defaultFolders());
    const bool loadRules = !commandLine.isSet(commandLine.noPlugins);
    {
        usdcc::usd::ValidationViewPanel::Hooks hooks;
        hooks.show = [&ctx](const usdcc::usd::StageRefPtr& stage) {
            return showPanel<usdcc::usd::ValidationViewPanel>(ctx, QStringLiteral("validation"), stage);
        };
        hooks.showOutliner = [&ctx, &stageManager](const usdcc::usd::StageRefPtr& stage) {
            auto* panel = showPanel<usdcc::usd::OutlinerViewPanel>(ctx, QStringLiteral("outliner"), stage);
            if (!panel) return;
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
                    edit(usdcc::core::toQString(file));
                }
            };
        }
        hooks.openFolder = []() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(
                usdcc::core::toQString(usdcc::scripting::ValidationRuleFiles::userFolder())));
        };
        ctx.hooks.install(&usdcc::usd::ValidationViewPanel::setHooks, std::move(hooks));
    }
#if USDCC_FEATURE_EDITOR_LINK
    // Before the scripts, so an editor can connect while one is running.
    usdcc::scripting::EditorLink& editorLink = make(ctx.editorLink, python, scriptRunner, plugins, stageManager);
    if (!commandLine.isSet(commandLine.noEditorLink) && usdcc::core::Settings::instance().get<bool>(usdcc::scripting::kEditorLinkKey, true)) {
        QObject::connect(&window, &usdcc::ui::MainWindow::layoutSettled, &window, [&editorLink]() {
            QString error;
            if (editorLink.listen(usdcc::scripting::EditorLink::defaultName(), &error)) {
                USDCC_LOG_INFO("usdcc.editor", "Editors can connect at {}", editorLink.address().toStdString());
            } else {
                USDCC_LOG_WARNING("usdcc.editor", "Editors can't connect: {}", error.toStdString());
            } }, Qt::SingleShotConnection);
    }
#endif
#if USDCC_FEATURE_MCP
    // AI clients (docs/in-progress/MCP.md §7), before the scripts too. What the command line
    // can't mean leaves the server as the settings have it.
    usdcc::mcp::McpService& mcp = make(ctx.mcp, python, scriptRunner);
    const usdcc::mcp::CommandLineAccess access = usdcc::mcp::accessFromText(commandLine.mcpAccess());
    if (access == usdcc::mcp::CommandLineAccess::Unknown) {
        USDCC_LOG_ERROR("usdcc.mcp", "--mcp={} isn't there: it is --mcp or --mcp=read, or --mcp=full", commandLine.mcpAccess().toStdString());
    }
    QObject::connect(&window, &usdcc::ui::MainWindow::layoutSettled, &window, [&mcp, access]() { mcp.start(access); }, Qt::SingleShotConnection);
    auto* mark = new usdcc::mcp::ClientMark(mcp.server(), &window);
    QObject::connect(mark, &QToolButton::clicked, &window, [&window]() { usdcc::ui::SettingsDialog::showDialog(&window)->showCategory(QStringLiteral("AI")); });
    window.statusBar()->addPermanentWidget(mark);
    mark->hide();  // which the status bar has shown
#endif
    QObject::connect(&window, &usdcc::ui::MainWindow::layoutSettled, &window, [&python, &scriptRunner, &ruleFiles, loadRules, scripts, runStartup]() {
        if (loadRules) ruleFiles.sync();
        // The studio's first (docs/done/STUDIO_CONFIG.md §7), then the user's own.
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
            scriptRunner.runFile(usdcc::core::toPath(script));
        } }, Qt::SingleShotConnection);

    // A crashed instance's USDA conversions left their temporary files
    // (docs/done/PANEL_BUSY.md §5.3).
    usdcc::usd::UsdaView::removeLeftoverConversions();
}

}  // namespace usdcc::app
