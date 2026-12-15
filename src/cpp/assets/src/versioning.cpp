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

Result<std::vector<LabelKind>> Versioning::labels(const Endpoint&, Cancel&) {
    return LabelKinds::failure(Status::NotSupported, "this protocol has no list of labels");
}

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

KeptAnswers<std::vector<LabelKind>>& keptLabels() {
    static auto& instance = *new KeptAnswers<std::vector<LabelKind>>(std::chrono::minutes(10), std::chrono::seconds(30));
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

LabelKinds askedLabels(const Asking& at, Cancel& cancel) {
    if (isOffline()) return LabelKinds::failure(Status::Unreachable, "offline");
    if (at.endpoint.url.empty()) return at.versioning->labels(at.endpoint, cancel);
    return withMirrors(at.endpoint, [&](const Endpoint& mirror) { return at.versioning->labels(mirror, cancel); });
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
    forgetLabels();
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

std::optional<LabelKinds> knownLabels(const std::string& uri, const Context& context, const std::string& origin) {
    Result<Asking> at = asking(uri, context, origin);
    if (!at.ok()) return LabelKinds::failure(at.status, at.message);
    const std::string key = at.value.endpoint.cacheId();
    return keptLabels().known(key, [at = std::move(at.value)]() {
        Cancel cancel;
        return askedLabels(at, cancel);
    });
}

LabelKinds askLabels(const std::string& uri, const Context& context, const std::string& origin, Cancel& cancel) {
    const Result<Asking> at = asking(uri, context, origin);
    if (!at.ok()) return LabelKinds::failure(at.status, at.message);
    const LabelKinds labels = askedLabels(at.value, cancel);
    keptLabels().keep(at.value.endpoint.cacheId(), labels);
    return labels;
}

void forgetLabels() { keptLabels().forget(); }

void forgetRevisionsOf(const std::string& uri, const Context& context) {
    const Result<Asking> at = asking(uri, context, {});
    if (at.ok()) keptRevisions().forget(at.value.key);
}

namespace {

// A revision's number or a label, as the asset server takes them: 1 to 999999999, or a
// lowercase letter, then up to 63 lowercase letters, digits, '_' and '-'.
bool isPinText(const std::string& text) {
    if (text.empty()) return false;
    if (text.front() >= '1' && text.front() <= '9') {
        return text.size() <= 9 && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
    }
    if (text.front() < 'a' || text.front() > 'z' || text.size() > 64) return false;
    return std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

// Whether `name` can carry a pin: a name with an extension, "test.usda", not "v" or "a.".
bool isPinnableName(const std::string& name) {
    const size_t dot = name.rfind('.');
    return dot != std::string::npos && dot + 1 < name.size();
}

}  // namespace

Pin parseFilePin(const std::string& assetPath) {
    const size_t slash = assetPath.rfind('/');
    const size_t start = slash == std::string::npos ? 0 : slash + 1;
    const size_t at = assetPath.rfind('@');
    if (at == std::string::npos || at <= start) return {assetPath, {}};
    const std::string pin = assetPath.substr(at + 1);
    if (!isPinText(pin) || !isPinnableName(assetPath.substr(start, at - start))) return {assetPath, {}};
    return {assetPath.substr(0, at), pin};
}

std::string withFilePin(const std::string& assetPath, const std::string& pin) {
    const std::string base = parseFilePin(assetPath).base;
    const size_t slash = base.rfind('/');
    const std::string name = slash == std::string::npos ? base : base.substr(slash + 1);
    if (pin.empty() || !isPinText(pin) || !isPinnableName(name)) return base;
    return base + "@" + pin;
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
