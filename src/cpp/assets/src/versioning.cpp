#include "usdcc/assets/versioning.h"

#include "kept_answers.h"
#include "usdcc/assets/activity.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/server_calls.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <utility>

namespace usdcc::assets {

Versioning::~Versioning() = default;

namespace {

struct VersioningRegistry {
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<Versioning>> versionings;
};

VersioningRegistry& versioningRegistry() {
    static auto& instance = *new VersioningRegistry;
    return instance;
}

// Never destroyed: an asking thread may still be in it as the process ends.
KeptAnswers<std::vector<Revision>>& keptRevisions() {
    static auto& instance = *new KeptAnswers<std::vector<Revision>>(std::chrono::minutes(10), std::chrono::seconds(30));
    return instance;
}

std::string schemeOf(const std::string& uri) {
    const size_t colon = uri.find("://");
    return colon == std::string::npos ? std::string() : uri.substr(0, colon);
}

// Where `uri`'s revisions are asked, and what they're kept by: the server and the file,
// whatever its pin.
struct Asking {
    std::shared_ptr<Versioning> versioning;
    Endpoint endpoint;
    std::string path;
    std::string key;
};

Result<Asking> asking(const std::string& uri, const Context& context, const std::string& origin) {
    Asking found;
    found.versioning = versioningFor(schemeOf(uri));
    if (!found.versioning) return Result<Asking>::failure(Status::NotSupported, "this protocol has no revisions");
    if (!serverOf(uri, context, origin, &found.endpoint, &found.path)) {
        // A resolver of its own (one in Python), with no server in usdcc's configuration: its
        // versioning gets the whole URI, and an endpoint with only the scheme.
        found.endpoint = Endpoint();
        found.endpoint.scheme = schemeOf(uri);
        found.path = uri;
    }
    found.key = found.endpoint.cacheId() + "\n" + found.versioning->parse(found.path).base + "\n";
    return Result<Asking>::success(std::move(found));
}

Revisions asked(const Asking& at, Cancel& cancel) {
    if (isOffline()) return Revisions::failure(Status::Unreachable, "offline");
    if (at.endpoint.url.empty()) return at.versioning->revisions(at.endpoint, at.path, cancel);
    return withMirrors(at.endpoint, [&](const Endpoint& mirror) { return at.versioning->revisions(mirror, at.path, cancel); });
}

}  // namespace

void registerVersioning(const std::string& scheme, std::shared_ptr<Versioning> versioning) {
    VersioningRegistry& all = versioningRegistry();
    {
        const std::lock_guard<std::mutex> lock(all.mutex);
        if (versioning) {
            all.versionings[scheme] = std::move(versioning);
        } else {
            all.versionings.erase(scheme);
        }
    }
    forgetRevisions();
}

std::shared_ptr<Versioning> versioningFor(const std::string& scheme) {
    if (scheme.empty()) return nullptr;
    VersioningRegistry& all = versioningRegistry();
    const std::lock_guard<std::mutex> lock(all.mutex);
    const auto found = all.versionings.find(scheme);
    return found == all.versionings.end() ? nullptr : found->second;
}

std::shared_ptr<Versioning> versioningOf(const std::string& assetPath) { return versioningFor(schemeOf(assetPath)); }

std::optional<Revisions> knownRevisions(const std::string& uri, const Context& context, const std::string& origin) {
    Result<Asking> at = asking(uri, context, origin);
    if (!at.ok()) return Revisions::failure(at.status, at.message);
    const std::string key = at.value.key;
    return keptRevisions().known(key, [at = std::move(at.value)]() {
        Cancel cancel;
        return asked(at, cancel);
    });
}

Revisions askRevisions(const std::string& uri, const Context& context, const std::string& origin, Cancel& cancel) {
    const Result<Asking> at = asking(uri, context, origin);
    if (!at.ok()) return Revisions::failure(at.status, at.message);
    const Revisions revisions = asked(at.value, cancel);
    keptRevisions().keep(at.value.key, revisions);
    return revisions;
}

void forgetRevisions() { keptRevisions().forget(); }

void forgetRevisionsOf(const std::string& uri, const Context& context) {
    const Result<Asking> at = asking(uri, context, {});
    if (at.ok()) keptRevisions().forget(at.value.key);
}

namespace {

// Where the file's folder name is in `assetPath`: [begin, end), or begin == end when there is none.
std::pair<size_t, size_t> folderOf(const std::string& assetPath) {
    const size_t file = assetPath.find_last_of('/');
    if (file == std::string::npos || file == 0) return {0, 0};
    const size_t before = assetPath.find_last_of('/', file - 1);
    const size_t begin = before == std::string::npos ? 0 : before + 1;
    // In "fake://studio/a.usda" that's the server, not a folder.
    if (begin >= 2 && assetPath.compare(begin - 2, 2, "//") == 0) return {0, 0};
    return {begin, file};
}

}  // namespace

Pin parseFolderPin(const std::string& assetPath) {
    const auto [begin, end] = folderOf(assetPath);
    const size_t at = begin == end ? std::string::npos : assetPath.rfind('@', end - 1);
    if (at == std::string::npos || at < begin) return {assetPath, {}};
    return {assetPath.substr(0, at) + assetPath.substr(end), assetPath.substr(at + 1, end - at - 1)};
}

std::string withFolderPin(const std::string& assetPath, const std::string& pin) {
    const std::string base = parseFolderPin(assetPath).base;
    const auto [begin, end] = folderOf(base);
    if (begin == end || pin.empty()) return base;
    return base.substr(0, end) + "@" + pin + base.substr(end);
}

const Revision* revisionFor(const std::vector<Revision>& revisions, const std::string& pin) {
    if (pin.empty()) return revisions.empty() ? nullptr : &revisions.front();
    for (const Revision& revision : revisions) {
        if (revision.id == pin) return &revision;
    }
    for (const Revision& revision : revisions) {
        if (std::find(revision.labels.begin(), revision.labels.end(), pin) != revision.labels.end()) return &revision;
    }
    return nullptr;
}

}  // namespace usdcc::assets
