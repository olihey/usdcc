#pragma once

// The steps of usdcc's startup and shutdown, in the order main() runs them. Each makes its
// part of the app into the AppContext (app_context.h), for the steps after it. The order is
// what each step's comment says it relies on: keep it.

#include <optional>

class QApplication;

namespace usdcc::app {

struct AppContext;

// Preferences (docs/done/SETTINGS.md) and every setting defined before the plugins load
// (setup_core.cpp).
void defineAppSettings(QApplication& app);

// The plugins' manifests and USD files, the packs, MDL and the renderers (setup_core.cpp).
void loadPlugins(AppContext& ctx);

// The stage manager, the undo history, and Python (setup_core.cpp).
void makeStagesAndPython(AppContext& ctx);

// --install-plugin-packages, --install-packs, --remove-packs: done, with the exit code; none
// of them asked for, nothing (unattended.cpp).
std::optional<int> runUnattended(AppContext& ctx);

// The window, the tools, the timeline and the workspaces (setup_window.cpp).
void makeWindow(AppContext& ctx);

// Sessions, the scripting context, the script runner and the Script Editor (setup_window.cpp).
void makeSessions(AppContext& ctx);

// The view panel types, and the hooks that open them (panel_types.cpp).
void registerPanelTypes(AppContext& ctx);

// The stage on the command line, and the three panels startup makes (stage_viewports.cpp).
void openInitialStage(AppContext& ctx);

// A viewport for every stage opened from here on (stage_viewports.cpp).
void showStagesAsTheyOpen(AppContext& ctx);

// File (file_menu.cpp).
void buildFileMenu(AppContext& ctx);

// Edit, View, Create, Physics, Render, Stages, and Help and Debug left empty (menus.cpp).
void buildMenus(AppContext& ctx);

// Debug's developer tools (dev_tools.cpp).
void buildDebugMenu(AppContext& ctx);

// Help, with Check for Updates (menus.cpp).
void buildHelpMenu(AppContext& ctx);

// The Plugins panel, and the packs (menus.cpp).
void addPluginsPanel(AppContext& ctx);

// Peers, Send to, and shared stages (peers_setup.cpp).
void setUpPeers(AppContext& ctx);

// The Render Queue, distributed renders and the Swarm (render_network_setup.cpp).
void setUpRenderNetwork(AppContext& ctx);

// Set Up VS Code, plugin development and the Schema Editor (dev_tools.cpp).
void connectDevTools(AppContext& ctx);

// The plugins' code (restore.cpp).
void activatePlugins(AppContext& ctx);

// The panels, the layout and the session of last time (restore.cpp).
void restoreSession(AppContext& ctx);

// The window title and the status bar (status_bar.cpp).
void setUpStatusBar(AppContext& ctx);

// On screen, and what waits for that (setup_window.cpp).
void showWindow(AppContext& ctx);

// Validation rules, the editor link, the MCP server, and the startup scripts once the layout
// has settled (scripts_setup.cpp).
void prepareScripts(AppContext& ctx);

// After the event loop: what has to happen before the objects go, and a restart
// (shutdown.cpp).
void shutDown(AppContext& ctx, int result);

}  // namespace usdcc::app
