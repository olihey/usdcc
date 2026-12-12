#include "usdcc/assets/server_calls.h"

#include "usdcc/assets/activity.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/no_wait.h"

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace usdcc::assets {

namespace {

using Clock = std::chrono::steady_clock;
using Rights = Result<std::set<std::string>>;

constexpr std::chrono::minutes kKeepRights{10};
constexpr std::chrono::seconds kAskAgainAfterFailing{30};

struct Kept {
    Rights rights;
    Clock::time_point when;
};

struct RightsState {
    std::mutex mutex;
    std::map<std::string, Kept> known;  // by Endpoint::cacheId(): its URL and login
    std::set<std::string> asking;
};

// Never destroyed: an asking thread may still be in it as the process ends.
RightsState& rightsState() {
    static RightsState& instance = *new RightsState;
    return instance;
}

bool fresh(const Kept& kept) {
    const auto age = Clock::now() - kept.when;
    return kept.rights.ok() || kept.rights.status == Status::NotSupported ? age < kKeepRights : age < kAskAgainAfterFailing;
}

Rights asked(const Endpoint& endpoint, Cancel& cancel) {
    if (isOffline()) return Rights::failure(Status::Unreachable, "offline");
    const std::shared_ptr<Transport> transport = transportFor(endpoint.scheme);
    if (!transport) return Rights::failure(Status::Error, "no protocol plugin is loaded for " + endpoint.scheme + "://");
    return withMirrors(endpoint, [&](const Endpoint& at) { return transport->rights(at, cancel); });
}

void keep(const Endpoint& endpoint, const Rights& rights) {
    RightsState& all = rightsState();
    const std::lock_guard<std::mutex> lock(all.mutex);
    all.known[endpoint.cacheId()] = {rights, Clock::now()};
}

}  // namespace

Result<std::string> callUri(const std::string& uri, const Context& context, const std::string& operation,
                            const std::string& json, Cancel& cancel) {
    using Called = Result<std::string>;
    Stack stack;
    std::string path;
    const Result<bool> located = locateUri(uri, context, &stack, &path);
    if (!located.ok()) {
        // Not "missing": no server was asked.
        return Called::failure(located.status == Status::Missing ? Status::Error : located.status, located.message);
    }
    if (stack.endpoints.empty()) return Called::failure(Status::Error, "no server for " + uri);
    const std::shared_ptr<Transport> transport = transportFor(stack.scheme);
    if (!transport) return Called::failure(Status::Error, "no protocol plugin is loaded for " + stack.scheme + "://");
    if (isOffline()) return Called::failure(Status::Unreachable, "offline");
    Endpoint endpoint = stack.endpoints.front();
    if (stack.endpoints.size() > 1) {
        const Found found = findInStack(stack, path, nullptr);
        if (found.status == Status::Ok) {
            endpoint = found.endpoint;
        } else if (found.status != Status::Missing) {
            return Called::failure(found.status, found.message);
        }
    }
    return withMirrors(endpoint, [&](const Endpoint& at) { return transport->call(at, path, operation, json, cancel); });
}

std::vector<std::string> operationsOf(const std::string& uri) {
    const size_t colon = uri.find("://");
    if (colon == std::string::npos) return {};
    const std::shared_ptr<Transport> transport = transportFor(uri.substr(0, colon));
    return transport ? transport->operations() : std::vector<std::string>();
}

std::optional<Rights> knownRights(const Endpoint& endpoint) {
    RightsState& all = rightsState();
    const std::string key = endpoint.cacheId();
    std::optional<Rights> before;
    {
        const std::lock_guard<std::mutex> lock(all.mutex);
        const auto kept = all.known.find(key);
        if (kept != all.known.end()) {
            if (fresh(kept->second)) return kept->second.rights;
            before = kept->second.rights;  // shown while it's asked again
        }
        if (!all.asking.insert(key).second) return before;
    }
    std::thread([endpoint, key]() {
        Cancel cancel;
        const Rights rights = asked(endpoint, cancel);
        keep(endpoint, rights);
        {
            RightsState& state = rightsState();
            const std::lock_guard<std::mutex> lock(state.mutex);
            state.asking.erase(key);
        }
        tellAnswerListener();
    }).detach();
    return before;
}

Rights askRights(const Endpoint& endpoint, Cancel& cancel) {
    const Rights rights = asked(endpoint, cancel);
    if (rights.status != Status::Cancelled) keep(endpoint, rights);
    return rights;
}

bool rightsEndpoint(const std::string& uri, const Context& context, const std::string& origin, Endpoint* endpoint) {
    Stack stack;
    std::string path;
    if (!locateUri(uri, context, &stack, &path).ok() || stack.endpoints.empty()) return false;
    *endpoint = stack.endpoints.front();
    for (const Endpoint& each : stack.endpoints) {
        if (!origin.empty() && each.id == origin) *endpoint = each;
    }
    return true;
}

void forgetRights() {
    RightsState& all = rightsState();
    const std::lock_guard<std::mutex> lock(all.mutex);
    all.known.clear();
}

void forgetUris(const std::vector<std::string>& uris, const Context& context) {
    bool any = false;
    for (const std::string& uri : uris) {
        Stack stack;
        std::string path;
        if (!locateUri(uri, context, &stack, &path).ok()) continue;
        sharedLookups().forget(stack, path);
        staleAnswer(stack, path);
        any = true;
    }
    if (any) tellAnswerListener();
}

}  // namespace usdcc::assets
