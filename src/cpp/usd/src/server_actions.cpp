#include "usdcc/usd/server_actions.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <set>
#include <utility>

namespace usdcc::usd {

const usdcc::assets::Endpoint* ServerActionContext::endpoint(const std::string& id) const {
    const auto found = std::find_if(endpoints.begin(), endpoints.end(),
                                    [&id](const usdcc::assets::Endpoint& endpoint) { return endpoint.id == id; });
    return found == endpoints.end() ? nullptr : &*found;
}

std::vector<usdcc::assets::Endpoint> ServerActionContext::endpointsOf(const std::string& scheme) const {
    std::vector<usdcc::assets::Endpoint> out;
    for (const usdcc::assets::Endpoint& endpoint : endpoints) {
        if (endpoint.scheme == scheme) out.push_back(endpoint);
    }
    return out;
}

ServerActions& ServerActions::instance() {
    static ServerActions actions;
    return actions;
}

bool ServerActions::add(ServerAction action) {
    if (action.id.empty() || action.label.empty() || !action.run) return false;
    // As a URI has them.
    for (std::string& scheme : action.schemes) {
        std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    }
    const auto found = std::find_if(m_actions.begin(), m_actions.end(),
                                    [&action](const ServerAction& existing) { return existing.id == action.id; });
    if (found != m_actions.end()) {
        *found = std::move(action);
    } else {
        m_actions.push_back(std::move(action));
    }
    return true;
}

bool ServerActions::remove(const std::string& id) {
    const auto found =
        std::find_if(m_actions.begin(), m_actions.end(), [&id](const ServerAction& action) { return action.id == id; });
    if (found == m_actions.end()) return false;
    m_actions.erase(found);
    return true;
}

const ServerAction* ServerActions::find(const std::string& id) const {
    const auto found =
        std::find_if(m_actions.begin(), m_actions.end(), [&id](const ServerAction& action) { return action.id == id; });
    return found == m_actions.end() ? nullptr : &*found;
}

std::vector<const ServerAction*> ServerActions::applicable(const ServerActionContext& context) const {
    std::vector<const ServerAction*> out;
    for (const ServerAction& action : m_actions) {
        if (!action.schemes.empty()) {
            const bool matches = std::any_of(context.endpoints.begin(), context.endpoints.end(),
                                             [&action](const usdcc::assets::Endpoint& endpoint) {
                                                 return std::find(action.schemes.begin(), action.schemes.end(),
                                                                  endpoint.scheme) != action.schemes.end();
                                             });
            if (!matches) continue;
        }
        try {
            if (action.applies && !action.applies(context)) continue;
        } catch (const std::exception&) {
            continue;
        } catch (...) {
            continue;
        }
        out.push_back(&action);
    }
    return out;
}

std::optional<std::string> runServerAction(const std::string& id, const ServerActionContext& context) {
    const ServerAction* action = ServerActions::instance().find(id);
    if (!action) return "There's no server command " + id + " any more.";
    // A copy: the command may remove itself.
    const std::function<void(const ServerActionContext&)> run = action->run;
    try {
        run(context);
    } catch (const std::exception& error) {
        return std::string(error.what());
    } catch (...) {
        return std::string("The command failed.");
    }
    return std::nullopt;
}

namespace {

void addServersOf(const usdcc::assets::Config& config, const std::string& environment,
                  std::set<std::string>& visited, std::set<std::string>& added, ServerActionContext& context) {
    if (!visited.insert(environment).second) return;
    const auto found = config.environments.find(environment);
    if (found != config.environments.end()) {
        for (const auto& [scheme, names] : found->second) {
            for (const auto& [name, servers] : names) {
                for (const std::string& id : servers) {
                    const auto endpoint = config.endpoints.find(id);
                    if (endpoint == config.endpoints.end() || !added.insert(id).second) continue;
                    context.endpoints.push_back(endpoint->second);
                }
            }
        }
    }
    const auto extended = config.extends.find(environment);
    if (extended == config.extends.end()) return;
    for (const std::string& other : extended->second) addServersOf(config, other, visited, added, context);
}

}  // namespace

ServerActionContext environmentServerContext(const usdcc::assets::Config& config, const std::string& environment) {
    ServerActionContext context;
    context.place = ServerActionContext::Place::Environment;
    context.environment = environment;
    std::set<std::string> visited;
    std::set<std::string> added;
    addServersOf(config, environment, visited, added, context);
    return context;
}

ServerActionContext serverRowContext(const usdcc::assets::Endpoint& endpoint) {
    ServerActionContext context;
    context.place = ServerActionContext::Place::Server;
    context.endpoints.push_back(endpoint);
    return context;
}

}  // namespace usdcc::usd
