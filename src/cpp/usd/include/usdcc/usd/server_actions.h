#pragma once

// Commands on asset servers (docs/done/ASSET_PATH_ACTIONS.md §5.5): what a protocol's plugin adds
// to the status bar's environment menu and the Asset Servers editor's row menu, such as "Open the
// Server's Web Page" or "Manage Labels...". A registry, and the context a command runs with: an
// environment and its servers. No Qt, so that a plain Python has the same commands. Main thread
// only, as menus are.

#include "usdcc/assets/config.h"
#include "usdcc/assets/transport.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// What a server command runs with.
struct ServerActionContext {
    // Where it's run from.
    enum class Place {
        Environment,  // the status bar's environment menu: an environment and every server in it
        Server        // a row of the Asset Servers editor: that one server
    };
    Place place = Place::Environment;
    // The environment; empty for a server's row, which needs none.
    std::string environment;
    // Its servers, each once, in the order its stacks name them (by scheme, then name, top first);
    // the row's one server from the editor. Never a secret: a credential is an id.
    std::vector<usdcc::assets::Endpoint> endpoints;

    // The one with `id`, or null.
    const usdcc::assets::Endpoint* endpoint(const std::string& id) const;
    // Those of `scheme`.
    std::vector<usdcc::assets::Endpoint> endpointsOf(const std::string& scheme) const;
};

struct ServerAction {
    std::string id;     // adding one again replaces it: "com.studio.assets.labels"
    std::string label;  // "Manage Labels..."; "Tracker/Open" makes a submenu
    // The protocols it's for ("webdav", "usdcc"): in a menu when one of the context's servers is
    // one of them. Empty: always.
    std::vector<std::string> schemes;
    std::function<void(const ServerActionContext&)> run;
    // Whether it's in the menu, once a scheme matches; none: always. Must not wait for a server.
    std::function<bool(const ServerActionContext&)> applies;
};

class ServerActions {
public:
    static ServerActions& instance();
    // False for one without an id, a label or `run`.
    bool add(ServerAction action);
    bool remove(const std::string& id);
    const std::vector<ServerAction>& actions() const { return m_actions; }
    const ServerAction* find(const std::string& id) const;
    // Those for `context`, in the order added. One whose applies throws is left out.
    std::vector<const ServerAction*> applicable(const ServerActionContext& context) const;
    void clear() { m_actions.clear(); }

private:
    std::vector<ServerAction> m_actions;
};

// Runs the command `id` (found again: a plugin may have removed it since its menu was built).
// The error it threw, or why it couldn't run; nothing when it ran.
std::optional<std::string> runServerAction(const std::string& id, const ServerActionContext& context);

// The context of `environment` in `config`: its servers, and those of the environments it
// extends (docs/in-progress/ASSET_SOURCES.md §4). An environment the configuration doesn't have:
// none.
ServerActionContext environmentServerContext(const usdcc::assets::Config& config, const std::string& environment);
// The context of one server, as the editor's row has it.
ServerActionContext serverRowContext(const usdcc::assets::Endpoint& endpoint);

}  // namespace usdcc::usd
