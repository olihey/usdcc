#include "usdcc/usd/asset_path_actions.h"

#include "usdcc/assets/context.h"
#include "usdcc/assets/server_calls.h"
#include "usdcc/assets/versioning.h"
#include "usdcc/core/log.h"

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/propertySpec.h>

#include <algorithm>
#include <cctype>
#include <exception>

namespace usdcc::usd {

namespace {

using Kind = AssetPathSite::Kind;

void replaceAll(std::string& text, const std::string& from, const std::string& to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
}

// The scheme of the file `context` names: the resolved path's, else the written one's, as a
// relative path ("tex/a.png") on a server has none of its own.
std::string schemeOf(const std::string& resolvedPath, const std::string& assetPath) {
    const std::string scheme = assetPathScheme(resolvedPath);
    return scheme.empty() ? assetPathScheme(assetPath) : scheme;
}

void finish(AssetPathContext& context) { context.scheme = schemeOf(context.resolvedPath, context.assetPath); }

}  // namespace

std::string AssetPathContext::name() const {
    std::string path = resolvedPath.empty() ? assetPath : resolvedPath;
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

AssetPathRewrite AssetPathContext::rewrite(const std::string& what,
                                           const std::function<std::string(const std::string&)>& rewrite) const {
    if (rewriter) return rewriter(what, rewrite);
    if (!stage) return {};
    return rewriteAssetPaths(stage, sites, rewrite);
}

AssetPathRewrite AssetPathContext::replacePath(const std::string& what, const std::string& newPath) const {
    return rewrite(what, [&newPath](const std::string&) { return newPath; });
}

std::optional<std::string> AssetPathContext::whyNotRewritable() const {
    if (!stage || sites.empty()) return std::string("Not written in this stage.");
    std::optional<std::string> first;
    for (const AssetPathSite& site : sites) {
        std::optional<std::string> why = usdcc::usd::whyNotRewritable(stage, site);
        if (!why) return std::nullopt;
        if (!first) first = std::move(why);
    }
    return first;
}

std::string AssetPathContext::serverPath() const {
    if (!assetPathScheme(resolvedPath).empty()) return resolvedPath;
    return assetPathScheme(assetPath).empty() ? std::string() : assetPath;
}

namespace {

usdcc::assets::Context assetsContextOf(const std::string& environment) {
    return usdcc::assets::Context(*usdcc::assets::defaultConfig(), environment);
}

}  // namespace

bool AssetPathContext::can(const std::string& right) const {
    const std::string path = serverPath();
    if (path.empty()) return true;
    usdcc::assets::Endpoint endpoint;
    if (!usdcc::assets::rightsEndpoint(path, assetsContextOf(environment), origin, &endpoint)) return true;
    const auto rights = usdcc::assets::knownRights(endpoint);
    if (!rights) throw AskingServer();
    return !rights->ok() || rights->value.count(right) > 0;
}

void AssetPathContext::forget() const {
    const std::string path = serverPath();
    if (!path.empty()) usdcc::assets::forgetUris({path}, assetsContextOf(environment));
}

std::shared_ptr<usdcc::assets::Versioning> AssetPathContext::versioning() const {
    const std::string path = serverPath();
    if (path.empty()) return nullptr;
    std::shared_ptr<usdcc::assets::Versioning> found = usdcc::assets::versioningOf(path);
    if (!found) return nullptr;
    // Relative: offered revisions only when it names a pinned item itself.
    if (assetPathScheme(assetPath).empty() && found->parse(assetPath).pin.empty()) return nullptr;
    return found;
}

std::optional<std::string> AssetPathContext::pin() const {
    const std::shared_ptr<usdcc::assets::Versioning> found = versioning();
    if (!found) return std::nullopt;
    return found->parse(assetPath).pin;
}

std::string AssetPathContext::withPin(const std::string& newPin) const {
    const std::shared_ptr<usdcc::assets::Versioning> found = versioning();
    return found ? found->withPin(assetPath, newPin) : assetPath;
}

std::vector<usdcc::assets::Revision> AssetPathContext::revisions() const {
    if (!versioning()) throw std::runtime_error("This path has no revisions.");
    const auto known = usdcc::assets::knownRevisions(serverPath(), assetsContextOf(environment), origin);
    if (!known) throw AskingServer();
    if (!known->ok()) throw std::runtime_error(known->message.empty() ? "The server didn't list them." : known->message);
    return known->value;
}

std::optional<usdcc::assets::Revision> AssetPathContext::revision() const {
    const std::vector<usdcc::assets::Revision> all = revisions();
    const usdcc::assets::Revision* found = usdcc::assets::revisionFor(all, pin().value_or(""));
    if (!found) return std::nullopt;
    return *found;
}

std::vector<usdcc::assets::LabelKind> AssetPathContext::labelKinds() const {
    const std::string path = serverPath();
    if (path.empty()) throw std::runtime_error("A file on this computer has no labels.");
    const auto known = usdcc::assets::knownLabels(path, assetsContextOf(environment), origin);
    if (!known) throw AskingServer();
    if (!known->ok()) throw std::runtime_error(known->message.empty() ? "The server didn't list its labels." : known->message);
    return known->value;
}

std::string AssetPathContext::serverId() const {
    const std::string path = serverPath();
    usdcc::assets::Endpoint endpoint;
    if (path.empty() || !usdcc::assets::rightsEndpoint(path, assetsContextOf(environment), origin, &endpoint)) return {};
    return endpoint.cacheId();
}

bool AssetPathContext::offers(const std::string& operation) const {
    const std::string path = serverPath();
    if (path.empty()) return false;
    const std::vector<std::string> operations = usdcc::assets::operationsOf(path);
    return std::find(operations.begin(), operations.end(), operation) != operations.end();
}

usdcc::assets::Result<std::string> AssetPathContext::call(const std::string& operation, const std::string& json,
                                                          usdcc::assets::Cancel& cancel) const {
    const std::string path = serverPath();
    if (path.empty()) return usdcc::assets::Result<std::string>::failure(usdcc::assets::Status::Error, "a file on this computer has no server");
    return usdcc::assets::callUri(path, assetsContextOf(environment), operation, json, cancel);
}

AssetPathActions& AssetPathActions::instance() {
    static AssetPathActions actions;
    return actions;
}

namespace {

bool addTo(std::vector<AssetPathAction>& actions, AssetPathAction action) {
    if (action.id.empty() || action.label.empty() || !action.run) return false;
    for (std::string& scheme : action.schemes) {
        std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    }
    for (AssetPathAction& existing : actions) {
        if (existing.id == action.id) {
            existing = std::move(action);  // keeps its place
            return true;
        }
    }
    actions.push_back(std::move(action));
    return true;
}

bool removeFrom(std::vector<AssetPathAction>& actions, const std::string& id) {
    const auto it = std::find_if(actions.begin(), actions.end(), [&id](const AssetPathAction& a) { return a.id == id; });
    if (it == actions.end()) return false;
    actions.erase(it);
    return true;
}

void applicableOf(const std::vector<AssetPathAction>& actions, const AssetPathContext& context, bool builtIn,
                  std::vector<ApplicableAssetPathAction>& result) {
    for (const AssetPathAction& action : actions) {
        if (!action.schemes.empty() &&
            std::find(action.schemes.begin(), action.schemes.end(), context.scheme) == action.schemes.end()) {
            continue;
        }
        try {
            try {
                if (action.applies && !action.applies(context)) continue;
                result.push_back({action.id, action.label, action.disabled ? action.disabled(context) : std::nullopt,
                                  false, builtIn});
            } catch (const AskingServer& asking) {
                // Greyed until the server says (§6.2); the menu updates then.
                result.push_back({action.id, action.label, std::string(asking.what()), true, builtIn});
            }
        } catch (const std::exception& e) {
            // A plugin's mistake hides its own command, not the menu.
            USDCC_LOG_WARNING("usdcc.assets", "Command {} failed while its menu was built: {}", action.id, e.what());
        } catch (...) {
            USDCC_LOG_WARNING("usdcc.assets", "Command {} failed while its menu was built", action.id);
        }
    }
}

}  // namespace

bool AssetPathActions::add(AssetPathAction action) {
    for (const AssetPathAction& builtIn : m_builtIns) {
        if (builtIn.id == action.id) return false;
    }
    return addTo(m_actions, std::move(action));
}

bool AssetPathActions::addBuiltIn(AssetPathAction action) { return addTo(m_builtIns, std::move(action)); }

bool AssetPathActions::remove(const std::string& id) { return removeFrom(m_actions, id) || removeFrom(m_builtIns, id); }

const AssetPathAction* AssetPathActions::find(const std::string& id) const {
    for (const std::vector<AssetPathAction>* actions : {&m_builtIns, &m_actions}) {
        for (const AssetPathAction& action : *actions) {
            if (action.id == id) return &action;
        }
    }
    return nullptr;
}

std::vector<ApplicableAssetPathAction> AssetPathActions::applicable(const AssetPathContext& context) const {
    std::vector<ApplicableAssetPathAction> result;
    applicableOf(m_builtIns, context, true, result);
    // An in-memory layer is no file a resolver knows.
    const std::string& path = context.resolvedPath.empty() ? context.assetPath : context.resolvedPath;
    if (!PXR_NS::SdfLayer::IsAnonymousLayerIdentifier(path)) applicableOf(m_actions, context, false, result);
    return result;
}

std::vector<ApplicableAssetPathAction> AssetPathActions::applicable(const std::vector<AssetPathContext>& contexts) const {
    if (contexts.size() == 1) return applicable(contexts.front());
    std::vector<std::vector<ApplicableAssetPathAction>> each;
    for (const AssetPathContext& context : contexts) each.push_back(applicable(context));
    std::vector<ApplicableAssetPathAction> result;
    if (each.empty()) return result;
    for (ApplicableAssetPathAction action : each.front()) {
        action.disabled.reset();
        action.asking = false;
        bool everywhere = true;
        for (std::size_t i = 0; i < each.size() && everywhere; ++i) {
            const auto it = std::find_if(each[i].begin(), each[i].end(),
                                         [&action](const ApplicableAssetPathAction& a) { return a.id == action.id; });
            if (it == each[i].end()) {
                everywhere = false;
            } else if (it->disabled && !action.disabled) {
                action.disabled = contexts[i].name() + ": " + it->disabled.value_or("");  // the first file that can't
            }
            if (everywhere && it->asking) action.asking = true;
        }
        if (everywhere) result.push_back(std::move(action));
    }
    return result;
}

std::string confirmationText(const AssetPathAction& action, const AssetPathContext& context) {
    std::string text = action.confirm;
    replaceAll(text, "{name}", context.name());
    replaceAll(text, "{path}", context.assetPath);
    return text;
}

std::string confirmationText(const AssetPathAction& action, const std::vector<AssetPathContext>& contexts) {
    if (contexts.size() == 1) return confirmationText(action, contexts.front());
    const auto list = [&contexts](const std::function<std::string(const AssetPathContext&)>& of) {
        std::string text;
        const std::size_t shown = std::min<std::size_t>(contexts.size(), 3);
        for (std::size_t i = 0; i < shown; ++i) {
            if (i > 0) text += (i + 1 == shown && contexts.size() == shown) ? " and " : ", ";
            text += of(contexts[i]);
        }
        if (contexts.size() > shown) text += " and " + std::to_string(contexts.size() - shown) + " more";
        return text;
    };
    std::string text = action.confirm;
    replaceAll(text, "{name}", list([](const AssetPathContext& c) { return c.name(); }));
    replaceAll(text, "{path}", list([](const AssetPathContext& c) { return c.assetPath; }));
    return text;
}

std::optional<std::string> runAssetPathAction(const std::string& id, const std::vector<AssetPathContext>& contexts) {
    if (contexts.size() == 1) return runAssetPathAction(id, contexts.front());
    const AssetPathAction* action = AssetPathActions::instance().find(id);
    if (!action) return std::string("That command isn't there any more.");
    // Copies: running it may remove or replace it (a plugin reloading).
    const std::function<void(const std::vector<AssetPathContext>&)> runMany = action->runMany;
    const std::function<void(const AssetPathContext&)> run = action->run;
    try {
        if (runMany) {
            runMany(contexts);
        } else {
            for (const AssetPathContext& context : contexts) run(context);
        }
    } catch (const std::exception& error) {
        return std::string(error.what());
    } catch (...) {
        return std::string("It failed.");
    }
    return std::nullopt;
}

std::optional<std::string> runAssetPathAction(const std::string& id, const AssetPathContext& context) {
    const AssetPathAction* action = AssetPathActions::instance().find(id);
    if (!action) return std::string("That command isn't there any more.");
    // A copy: running it may remove or replace it (a plugin reloading).
    const std::function<void(const AssetPathContext&)> run = action->run;
    try {
        run(context);
    } catch (const std::exception& error) {
        return std::string(error.what());
    } catch (...) {
        return std::string("It failed.");
    }
    return std::nullopt;
}

std::string assetPathScheme(const std::string& path) {
    const std::size_t colon = path.find("://");
    // At least two characters: "C://x" is a drive, not a scheme.
    if (colon == std::string::npos || colon < 2 || !std::isalpha(static_cast<unsigned char>(path[0]))) return {};
    std::string scheme = path.substr(0, colon);
    for (char& c : scheme) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (!std::isalnum(u) && c != '+' && c != '-' && c != '.') return {};
        c = char(std::tolower(u));
    }
    return scheme == "file" ? std::string() : scheme;
}

AssetPathContext arcPathContext(const PXR_NS::UsdStageRefPtr& stage, const ArcInfo& arc) {
    AssetPathContext context;
    context.place = AssetPathContext::Place::Arc;
    context.stage = stage;
    context.assetPath = arc.assetPath;
    context.resolvedPath = arc.resolvedPath;
    context.origin = arc.origin;
    const bool file = !arc.assetPath.empty();
    if (file) {
        context.state = arc.missing     ? AssetPathContext::State::Missing
                        : arc.resolving ? AssetPathContext::State::Resolving
                                        : AssetPathContext::State::Found;
    }
    if (file && (arc.type == ArcInfo::Type::Reference || arc.type == ArcInfo::Type::Payload)) {
        context.sites.push_back(AssetPathSite{arc.type == ArcInfo::Type::Payload ? Kind::Payload : Kind::Reference,
                                              arc.layerIdentifier, arc.specPath, arc.assetPath});
    }
    finish(context);
    return context;
}

AssetPathContext attributePathContext(const PXR_NS::UsdAttribute& attribute, PXR_NS::UsdTimeCode time) {
    AssetPathContext context;
    context.place = AssetPathContext::Place::AssetField;
    if (!attribute) return context;
    context.stage = attribute.GetStage();
    PXR_NS::SdfAssetPath value;
    if (!attribute.Get(&value, time) || value.GetAssetPath().empty()) return context;
    context.assetPath = value.GetAssetPath();
    context.resolvedPath = value.GetResolvedPath();
    // Not found, or a server that hasn't answered: the value doesn't tell them apart.
    if (!context.resolvedPath.empty()) context.state = AssetPathContext::State::Found;
    // The strongest spec that writes it: what the field shows, and what's rewritten. It may be
    // inside a referenced file, whose site is then refused with that reason.
    for (const PXR_NS::SdfPropertySpecHandle& spec : attribute.GetPropertyStack(time)) {
        const AssetPathSite site{Kind::Value, spec->GetLayer()->GetIdentifier(), spec->GetPath(), context.assetPath};
        if (siteWritesPath(site)) {
            context.sites.push_back(site);
            break;
        }
    }
    finish(context);
    return context;
}

AssetPathContext layerPathContext(const PXR_NS::UsdStageRefPtr& stage, const std::string& identifier,
                                  const std::string& parent, const std::string& authoredPath) {
    AssetPathContext context;
    context.place = AssetPathContext::Place::Layer;
    context.stage = stage;
    // An identifier is logical, also for a server's layer (docs/in-progress/REMOTE_ASSETS.md §3).
    context.resolvedPath = identifier;
    context.assetPath = authoredPath.empty() ? identifier : authoredPath;
    if (!parent.empty() && !authoredPath.empty()) {
        context.sites.push_back(AssetPathSite{Kind::Sublayer, parent, PXR_NS::SdfPath(), authoredPath});
    }
    finish(context);
    return context;
}

AssetPathContext filePathContext(
    const PXR_NS::UsdStageRefPtr& stage, const std::string& assetPath, const std::string& resolvedPath,
    const std::vector<std::string>& layers,
    const std::function<bool(const PXR_NS::SdfLayerHandle& layer, const AssetPathSite& site)>& names) {
    AssetPathContext context;
    context.place = AssetPathContext::Place::Dependency;
    context.stage = stage;
    context.assetPath = assetPath;
    context.resolvedPath = resolvedPath;
    for (const std::string& identifier : layers) {
        const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(identifier);
        if (!layer) continue;
        for (AssetPathSite& site : assetPathSites(layer)) {
            if (!names || names(layer, site)) context.sites.push_back(std::move(site));
        }
    }
    finish(context);
    return context;
}

AssetPathContext pickedPathContext(const std::string& path) {
    AssetPathContext context;
    context.place = AssetPathContext::Place::Picker;
    context.assetPath = path;
    context.resolvedPath = path;
    finish(context);
    return context;
}

}  // namespace usdcc::usd
