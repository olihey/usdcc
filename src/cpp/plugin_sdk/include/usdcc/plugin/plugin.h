#pragma once

// What a C++ plugin includes (docs/PLUGIN_SDK.md). A plugin defines:
//
//     USDCC_PLUGIN_EXPORT void usdcc_plugin_activate(usdcc::plugin::Host& host) { ... }
//     USDCC_PLUGIN_EXPORT void usdcc_plugin_deactivate(usdcc::plugin::Host& host) { ... }  // optional, at quit
//
// A plugin shares the app's own classes and singletons, so it can use anything in
// their headers directly. Host is the convenient way to add things: these calls
// also tell the Plugin Manager what the plugin added. An exception thrown from
// activate marks the plugin failed; what it registered by then stays until the
// next start, as a plugin's library is never unloaded.

#include "usdcc/core/log.h"
#include "usdcc/tools/tool_set.h"
#include "usdcc/ui/main_window.h"
#include "usdcc/ui/side_panel.h"
#include "usdcc/ui/view_panel_registry.h"
#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/main_menu_actions.h"
#include "usdcc/usd/physics_backend.h"
#include "usdcc/usd/prim_context_menu.h"
#include "usdcc/usd/primvar_colors.h"
#include "usdcc/usd/primvar_commands.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/primvar_views.h"
#include "usdcc/usd/primvar_visualizers.h"
#include "usdcc/usd/render/final_renderer.h"
#include "usdcc/usd/viewport_overlays.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#define USDCC_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define USDCC_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace usdcc::usd {
class StageManager;
class UndoManager;
}  // namespace usdcc::usd
namespace usdcc::ui {
class PeersController;
}  // namespace usdcc::ui

namespace usdcc::plugin {

// The Host below, as a number: raised with every change to Host, its members, their types or
// their order, and to the arguments of its functions (docs/PLUGIN_SDK.md §3). A plugin says
// which Host it was built for (USDCC_PLUGIN_HOST_INFO), and the app refuses one built for
// another before calling it, as it would read the app's Host with the wrong layout. The size
// is compared too, which catches a change made without raising this.
inline constexpr int kHostVersion = 1;

// Lives until the app quits. Null pointers mean the app has none here; the add
// functions needing one throw.
struct Host {
    // From the manifest.
    std::string id;
    std::string name;
    std::string version;
    std::filesystem::path folder;

    usdcc::usd::StageManager* stageManager = nullptr;
    usdcc::usd::UndoManager* undoManager = nullptr;
    usdcc::tools::ToolSet* toolSet = nullptr;
    usdcc::ui::MainWindow* mainWindow = nullptr;
    usdcc::ui::ViewPanelRegistry* viewPanels = nullptr;
    // Rooms with other instances and web pages (docs/done/PEERS.md): host or join through it,
    // and a hosted room shows in the Peers panel with its people and chat.
    usdcc::ui::PeersController* peers = nullptr;

    // Tells the Plugin Manager the plugin added something.
    std::function<void(const std::string& kind, const std::string& name)> note;

    void addViewPanel(const QString& panelId, const QString& displayName, usdcc::ui::ViewPanelRegistry::Factory create) {
        require(viewPanels, "view panel types").add(panelId, displayName, std::move(create));
        noted("View panel", displayName.toStdString());
    }

    // Takes ownership. A stable object name is its identity in the saved layout.
    void addSidePanel(usdcc::ui::SidePanel* panel, Qt::DockWidgetArea area) {
        require(mainWindow, "main window").addSidePanel(panel, area);
        noted("Side panel", panel->windowTitle().toStdString());
    }

    // `icon` is the path of an image file; empty, the rail shows the label's first letter.
    void addTool(const std::string& toolId, const std::string& label, const std::string& icon,
                 std::unique_ptr<usdcc::tools::Tool> tool) {
        if (!require(toolSet, "tool set").addTool(toolId, label, icon, std::move(tool))) {
            throw std::invalid_argument("can't add the tool '" + toolId + "'");
        }
        noted("Tool", label);
    }

    // `run` is one undo step, however many stages it edits. An exception is logged.
    void addMenuAction(const QString& path, std::function<void()> run, const QString& shortcut = {},
                       const QString& tip = {}) {
        const std::string label = path.section(QLatin1Char('/'), -1).toStdString();
        auto action = [this, label, run = std::move(run)]() { asOneStep(label, run); };
        if (!usdcc::usd::addMainMenuAction(require(mainWindow, "main window"), path, std::move(action), shortcut, tip)) {
            throw std::invalid_argument("a menu action's path is 'Menu/Action', not '" + path.toStdString() + "'");
        }
        noted("Menu action", path.toStdString());
    }

    // An entry at the end of the Outliner's prim menu ("Group/Action" makes a
    // submenu). `run` is one undo step. `applies` may be empty.
    void addPrimMenuAction(const QString& label, std::function<void(const usdcc::usd::PrimMenuContext&)> run,
                           std::function<bool(const usdcc::usd::PrimMenuContext&)> applies = {}) {
        usdcc::usd::PrimMenuEntry entry;
        entry.id = id + "." + label.toStdString();
        entry.label = label;
        const std::string step = label.section(QLatin1Char('/'), -1).toStdString();
        entry.run = [this, step, run = std::move(run)](const usdcc::usd::PrimMenuContext& context) {
            asOneStep(step, [&run, &context]() { run(context); });
        };
        entry.applies = std::move(applies);
        usdcc::usd::PrimMenuEntries::instance().add(std::move(entry));
        noted("Prim menu action", label.toStdString());
    }

    // An entry at the end of every viewport's options menu and tab menu ("Group/Action"
    // makes a submenu). `run` is one undo step. `checked` makes it checkable, checked when
    // it says so; `applies` leaves it out when false; `enabled` greys it out when false.
    // All three may be empty.
    void addViewportMenuAction(const QString& label, std::function<void(usdcc::usd::ViewportViewPanel*)> run,
                               std::function<bool(usdcc::usd::ViewportViewPanel*)> checked = {},
                               std::function<bool(usdcc::usd::ViewportViewPanel*)> applies = {},
                               std::function<bool(usdcc::usd::ViewportViewPanel*)> enabled = {}) {
        usdcc::usd::ViewportMenuEntry entry;
        entry.id = id + "." + label.toStdString();
        entry.label = label;
        const std::string step = label.section(QLatin1Char('/'), -1).toStdString();
        entry.run = [this, step, run = std::move(run)](usdcc::usd::ViewportViewPanel* viewport) {
            asOneStep(step, [&run, viewport]() { run(viewport); });
        };
        entry.checked = std::move(checked);
        entry.applies = std::move(applies);
        entry.enabled = std::move(enabled);
        usdcc::usd::ViewportMenuEntries::instance().add(std::move(entry));
        noted("Viewport menu action", label.toStdString());
    }

    // A physics solver (docs/done/PHYSICS.md §5.2). The first one added is the one simulations
    // use. Remove it in usdcc_plugin_deactivate().
    void addPhysicsBackend(std::shared_ptr<usdcc::usd::physics::PhysicsBackend> backend) {
        if (!backend) throw std::invalid_argument("no physics backend");
        const std::string added = backend->name();
        usdcc::usd::physics::PhysicsBackends::instance().add(std::move(backend));
        noted("Physics backend", added);
    }

    // A final-frame renderer (docs/done/FINAL_RENDER.md §3): Render Settings offers it, and the
    // render queue renders with it. One with the id of another replaces it. Remove it in
    // usdcc_plugin_deactivate() with usdcc::render::FinalRenderers::instance().remove(id).
    void addFinalRenderer(std::shared_ptr<usdcc::render::FinalRenderer> renderer) {
        if (!renderer) throw std::invalid_argument("no final renderer");
        const std::string added = renderer->name();
        usdcc::render::FinalRenderers::instance().add(std::move(renderer));
        noted("Final renderer", added);
    }

    // A view of primvars (docs/done/PRIMVAR_VIEWER.md §9.2): a tab of the Primvars panel, and a
    // panel type of its own, "primvarView.<id>". One with the id of another replaces it. Remove it
    // in usdcc_plugin_deactivate() with usdcc::usd::PrimvarViews::instance().remove(id).
    void addPrimvarView(usdcc::usd::PrimvarViewType type) {
        if (type.id.isEmpty() || !type.create) throw std::invalid_argument("a primvar view has an id and makes its widget");
        const std::string added = type.label.toStdString();
        usdcc::usd::PrimvarViews::instance().add(std::move(type));
        noted("Primvar view", added);
    }

    // An entry in the Primvars panel's menus (docs/done/PRIMVAR_VIEWER.md §19): a row's, where the
    // context has its primvar, and the panel's own options menu, where it has none. "Group/Action"
    // makes a submenu. `run` is one undo step; it can edit with usdcc/usd/primvar_edit.h. Remove it
    // in usdcc_plugin_deactivate() with usdcc::usd::PrimvarCommands::instance().remove(<plugin id>.<label>).
    void addPrimvarMenuAction(const QString& label, std::function<void(const usdcc::usd::PrimvarCommandContext&)> run,
                              std::function<bool(const usdcc::usd::PrimvarCommandContext&)> applies = {}) {
        usdcc::usd::PrimvarCommand command;
        command.id = id + "." + label.toStdString();
        command.label = label;
        const std::string step = label.section(QLatin1Char('/'), -1).remove(QStringLiteral("...")).toStdString();
        // One step on the panel's stage, which needn't be the current one.
        command.run = [this, step, run = std::move(run)](const usdcc::usd::PrimvarCommandContext& context) {
            const auto body = [&]() {
                try {
                    run(context);
                    return true;
                } catch (const std::exception& error) {
                    log(usdcc::core::LogLevel::Error, step + " failed: " + error.what());
                } catch (...) {
                    log(usdcc::core::LogLevel::Error, step + " failed");
                }
                return false;
            };
            if (context.undo && context.stage) {
                context.undo->apply(context.stage, QString::fromStdString(step), body);
            } else {
                body();
            }
        };
        command.applies = std::move(applies);
        usdcc::usd::PrimvarCommands::instance().add(std::move(command));
        noted("Primvar menu action", label.toStdString());
    }

    // A command in the menus of asset paths (docs/done/ASSET_PATH_ACTIONS.md §5): the asset
    // field's, the Layer Editor's, Dependencies', the composition arcs' and the Open dialog's, for
    // the paths of its `schemes` ("" for local files; none: every path). Its id is made
    // "<plugin id>.<its id>", or "<plugin id>.<label>" without one. `run` gets the path's
    // context; a change through its replacePath() or rewrite() is one undo step, and an
    // exception is shown to the user. Remove it in usdcc_plugin_deactivate() with
    // usdcc::usd::AssetPathActions::instance().remove(<that id>).
    void addAssetPathAction(usdcc::usd::AssetPathAction action) {
        action.id = id + "." + (action.id.empty() ? action.label : action.id);
        const std::string label = action.label;
        if (!usdcc::usd::AssetPathActions::instance().add(std::move(action))) {
            throw std::invalid_argument("an asset path command has a label and something to run");
        }
        noted("Asset path action", label);
    }

    // A way of showing a primvar's values as colors in Color By (docs/done/PRIMVAR_VIEWER.md §17):
    // its `colors` is called on Hydra's threads while it syncs, so it must only read. One with the
    // id of another replaces it. Remove it in usdcc_plugin_deactivate() with
    // usdcc::usd::PrimvarColorizers::instance().remove(id).
    void addPrimvarColorizer(usdcc::usd::PrimvarColorizer colorizer) {
        if (colorizer.id.empty() || !colorizer.colors) throw std::invalid_argument("a colorizer has an id and makes colours");
        const std::string added = colorizer.label.empty() ? colorizer.id : colorizer.label;
        usdcc::usd::PrimvarColorizers::instance().add(std::move(colorizer));
        noted("Primvar colorizer", added);
    }

    // Lines and triangles every viewport draws over its render, on unless a viewport's
    // Overlays menu turns it off (docs/done/PRIMVAR_VIEWER.md §9.2 point 7). `build` runs for each
    // frame. One with the id of another replaces it. Remove it in usdcc_plugin_deactivate() with
    // usdcc::usd::ViewportOverlays::instance().remove(id).
    void addViewportOverlay(usdcc::usd::ViewportOverlay overlay) {
        if (overlay.id.empty() || !overlay.build) throw std::invalid_argument("a viewport overlay has an id and builds its lines");
        const std::string added = overlay.label.toStdString();
        usdcc::usd::ViewportOverlays::instance().add(std::move(overlay));
        noted("Viewport overlay", added);
    }

    // A way viewports draw a primvar or schema attribute of some prim types, in their Visualize
    // menu (docs/done/PRIMVAR_VISUALIZERS.md §3): curves' normals as lines. `build` runs on a
    // worker. One with the id of another replaces it. Remove it in usdcc_plugin_deactivate() with
    // usdcc::usd::PrimvarVisualizers::instance().remove(id).
    void addPrimvarVisualizer(usdcc::usd::PrimvarVisualizer visualizer) {
        if (visualizer.id.empty() || !visualizer.build) throw std::invalid_argument("a primvar visualizer has an id and builds its lines");
        const std::string added = visualizer.label.empty() ? visualizer.id : visualizer.label;
        usdcc::usd::PrimvarVisualizers::instance().add(std::move(visualizer));
        noted("Primvar visualizer", added);
    }

    // A key of the plugin's own in usdcc::ui::appSettings().
    QString settingKey(const QString& key) const {
        return QStringLiteral("PluginSettings/%1/%2").arg(QString::fromStdString(id), key);
    }

    // A record with the source plugin:<id> in the Log panel.
    void log(usdcc::core::LogLevel level, const std::string& message) const {
        usdcc::core::LogRecord record;
        record.level = level;
        record.source = "plugin:" + id;
        record.category = "plugin." + id;
        record.message = message;
        usdcc::core::LogHub::instance().post(std::move(record));
    }

private:
    template <typename T>
    static T& require(T* object, const char* what) {
        if (!object) throw std::runtime_error(std::string("the app has no ") + what + " here");
        return *object;
    }

    void noted(const std::string& kind, const std::string& added) const {
        if (note) note(kind, added);
    }

    void asOneStep(const std::string& label, const std::function<void()>& run) const {
        usdcc::usd::runAsOneUndoStep(undoManager, stageManager, label, [&]() {
            try {
                run();
                return true;
            } catch (const std::exception& error) {
                log(usdcc::core::LogLevel::Error, label + " failed: " + error.what());
            } catch (...) {
                log(usdcc::core::LogLevel::Error, label + " failed");
            }
            return false;
        });
    }
};

using ActivateFunction = void (*)(Host&);
using DeactivateFunction = void (*)(Host&);
using HostVersionFunction = int (*)();
using HostSizeFunction = std::size_t (*)();

}  // namespace usdcc::plugin

// Which Host the plugin was built for, as the app asks before it calls usdcc_plugin_activate().
// usdcc_add_plugin() puts this in a source file of its own for every plugin; a plugin built
// some other way writes it once, in one of its source files.
#define USDCC_PLUGIN_HOST_INFO()                                                                \
    USDCC_PLUGIN_EXPORT int usdcc_plugin_host_version() { return usdcc::plugin::kHostVersion; } \
    USDCC_PLUGIN_EXPORT std::size_t usdcc_plugin_host_size() { return sizeof(usdcc::plugin::Host); }
