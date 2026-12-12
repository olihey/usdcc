#include "usdcc/assets/server_calls.h"

#include "kept_answers.h"
#include "usdcc/assets/activity.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/no_wait.h"
#include "usdcc/assets/versioning.h"

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace usdcc::assets {

namespace {

using Rights = Result<std::set<std::string>>;

// Never destroyed: an asking thread may still be in it as the process ends.
KeptAnswers<std::set<std::string>>& keptRights() {
    static auto& instance = *new KeptAnswers<std::set<std::string>>(std::chrono::minutes(10), std::chrono::seconds(30));
    return instance;
}

Rights asked(const Endpoint& endpoint, Cancel& cancel) {
    if (isOffline()) return Rights::failure(Status::Unreachable, "offline");
    const std::shared_ptr<Transport> transport = transportFor(endpoint.scheme);
    if (!transport) return Rights::failure(Status::Error, "no protocol plugin is loaded for " + endpoint.scheme + "://");
    return withMirrors(endpoint, [&](const Endpoint& at) { return transport->rights(at, cancel); });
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
    return keptRights().known(endpoint.cacheId(), [endpoint]() {
        Cancel cancel;
        return asked(endpoint, cancel);
    });
}

Rights askRights(const Endpoint& endpoint, Cancel& cancel) {
    const Rights rights = asked(endpoint, cancel);
    keptRights().keep(endpoint.cacheId(), rights);
    return rights;
}

bool serverOf(const std::string& uri, const Context& context, const std::string& origin, Endpoint* endpoint,
              std::string* path) {
    Stack stack;
    std::string located;
    if (!locateUri(uri, context, &stack, &located).ok() || stack.endpoints.empty()) return false;
    *endpoint = stack.endpoints.front();
    for (const Endpoint& each : stack.endpoints) {
        if (!origin.empty() && each.id == origin) *endpoint = each;
    }
    if (path) *path = located;
    return true;
}

bool rightsEndpoint(const std::string& uri, const Context& context, const std::string& origin, Endpoint* endpoint) {
    return serverOf(uri, context, origin, endpoint, nullptr);
}

void forgetRights() { keptRights().forget(); }

void forgetUris(const std::vector<std::string>& uris, const Context& context) {
    bool any = false;
    for (const std::string& uri : uris) {
        Stack stack;
        std::string path;
        if (!locateUri(uri, context, &stack, &path).ok()) continue;
        sharedLookups().forget(stack, path);
        staleAnswer(stack, path);
        forgetRevisionsOf(uri, context);
        any = true;
    }
    if (any) tellAnswerListener();
}

}  // namespace usdcc::assets
