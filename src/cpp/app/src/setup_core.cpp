// What startup makes before the window: the settings, the plugins, the stages and Python.

#include "app_context.h"
#include "app_setup.h"
#include "command_line.h"
#include "usdcc/app/startup.h"

#if USDCC_FEATURE_MCP
#include "usdcc/mcp/mcp_service.h"
#endif
#include "usdcc/scripting/session_controller.h"
#include "usdcc/ui/navigation.h"
#include "usdcc/ui/settings.h"
#include "usdcc/ui/settings_dialog.h"
#include "usdcc/ui/theme.h"
#include "usdcc/usd/audio_playback.h"
#include "usdcc/usd/mdl_settings.h"
#include "usdcc/usd/recent_files.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/shading_preview_widget.h"
#include "usdcc/usd/viewport_display.h"

#include <QApplication>
#include <QDir>

namespace usdcc::app {

void defineAppSettings(QApplication& app) {
    // Preferences (docs/done/SETTINGS.md) from usdcc.ini, USD's environment, the OCIO config, and
    // the Python and plugins settings (shared with usdcc_node, startup.h).
    installSettings();
    ui::theme::apply(app);
    scripting::SessionController::defineSettings();
#if USDCC_FEATURE_UPDATES
    // Settings > Updates (docs/done/UPDATES.md §4).
    AppUpdates::defineSettings();
#endif
#if USDCC_FEATURE_PACKS
    // Settings > Updates > Packs (docs/in-progress/USD_PLUGINS.md §10).
    AppPacks::defineSettings();
#endif
    // Settings > Viewport's grid and background, there before any viewport opens.
    usd::defineViewportDisplaySettings();
    usd::defineMaterialPreviewSettings();
    // Settings > Navigation: the mouse scheme every view goes by (docs/done/NAVIGATION.md).
    ui::defineNavigationSettings();
#if USDCC_FEATURE_MCP
    // Settings > AI (docs/in-progress/MCP.md §7).
    mcp::McpService::defineSettings();
#endif
}

void loadPlugins(AppContext& ctx) {
    const CommandLine& commandLine = ctx.commandLine;
    // Reads the plugins' manifests and registers their USD files, running none
    // of their code. Before anything can make a stage: USD's schema registry
    // doesn't take in a plugin's schemas once it exists (docs/done/PLUGINS.md §3.1).
    // The packs usdcc downloaded (docs/in-progress/USD_PLUGINS.md §10) are plugins too, made
    // loadable first; `packs` holds them in use for as long as the app runs.
    make(ctx.packs, scripting::PackStore::defaultOptions());
    bool load = !commandLine.isSet(commandLine.noPlugins);
#if USDCC_FEATURE_PACKS
    // --install-packs and --remove-packs load none: a pack this process had loaded couldn't
    // be removed by it.
    if (commandLine.isSet(commandLine.installPacks) || commandLine.isSet(commandLine.removePacks)) load = false;
#endif
    make(ctx.plugins, pluginOptions(commandLine.values(commandLine.pluginPath), load, *ctx.packs));
    ctx.plugins->scan();
    // The schema libraries in the plugins' USD folders, and Settings > Assets.
    configurePluginUsd(*ctx.plugins);
    // Settings > Materials > MDL, and the MDL modules in its folders for the Material Editor
    // (docs/done/MATERIAL_EDITOR.md §3.5). After the scan, as Sdr is created by the first use.
    usd::defineMdlSettings();
    // What each render delegate lists, kept from run to run (docs/done/VIEWPORT_DISPLAY.md §7):
    // before the first thing that asks one.
    usd::setRendererSettingsFile(QDir(ui::userCacheFolder()).filePath(QStringLiteral("renderer-settings.json")).toStdString());
    // Settings > Viewport > Renderer: its choices are the render delegates, the packs' too.
    usd::defineViewportRendererSetting();
    // Settings > Renderers: each render delegate's own settings, all of them listed only
    // when the dialog opens, as some take a while (a viewport defines its renderer's itself).
    // Final renders (docs/done/FINAL_RENDER.md): Settings > Final Render, and every Hydra render
    // delegate as a renderer (Arnold's too, set up above). Plugins add theirs when they start.
    registerRenderers();
    ctx.hooks.install(&ui::SettingsDialog::setBeforeShow, []() {
        // Settings > Audio > Output device: what is plugged in now.
        usd::findAudioOutputs();
        QApplication::setOverrideCursor(Qt::WaitCursor);
        usd::defineRendererSettings();
        QApplication::restoreOverrideCursor();
    });
}

void makeStagesAndPython(AppContext& ctx) {
    make(ctx.stageManager);
    // File > Open Recent lists what's opened from here on, however it's opened,
    // the stage on the command line included.
    usd::defineRecentFilesSetting(&ctx.app);
    ctx.recentFilesConnection = usd::rememberOpenedStages(*ctx.stageManager);
    ctx.undoManager = std::make_shared<usd::UndoManager>();
    ctx.undoManager->trackSelection(*ctx.stageManager);  // selecting is undone and redone too
    // If Python can't start, it says why in the log and the app runs without scripting.
    make(ctx.python);
}

}  // namespace usdcc::app
