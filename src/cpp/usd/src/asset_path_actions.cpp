#include "usdcc/usd/asset_path_actions.h"

#include <pxr/usd/ar/resolverContextBinder.h>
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

AssetPathActions& AssetPathActions::instance() {
    static AssetPathActions actions;
    return actions;
}

bool AssetPathActions::add(AssetPathAction action) {
    if (action.id.empty() || action.label.empty() || !action.run) return false;
    for (std::string& scheme : action.schemes) {
        std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    }
    for (AssetPathAction& existing : m_actions) {
        if (existing.id == action.id) {
            existing = std::move(action);  // keeps its place
            return true;
        }
    }
    m_actions.push_back(std::move(action));
    return true;
}

bool AssetPathActions::remove(const std::string& id) {
    const auto it = std::find_if(m_actions.begin(), m_actions.end(), [&id](const AssetPathAction& a) { return a.id == id; });
    if (it == m_actions.end()) return false;
    m_actions.erase(it);
    return true;
}

const AssetPathAction* AssetPathActions::find(const std::string& id) const {
    for (const AssetPathAction& action : m_actions) {
        if (action.id == id) return &action;
    }
    return nullptr;
}

std::vector<ApplicableAssetPathAction> AssetPathActions::applicable(const AssetPathContext& context) const {
    std::vector<ApplicableAssetPathAction> result;
    for (const AssetPathAction& action : m_actions) {
        if (!action.schemes.empty() &&
            std::find(action.schemes.begin(), action.schemes.end(), context.scheme) == action.schemes.end()) {
            continue;
        }
        try {
            if (action.applies && !action.applies(context)) continue;
            result.push_back({action.id, action.label, action.disabled ? action.disabled(context) : std::nullopt});
        } catch (...) {
            // A plugin's mistake hides its own command, not the menu.
        }
    }
    return result;
}

std::string confirmationText(const AssetPathAction& action, const AssetPathContext& context) {
    std::string text = action.confirm;
    replaceAll(text, "{name}", context.name());
    replaceAll(text, "{path}", context.assetPath);
    return text;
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

AssetPathContext layerPathContext(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfLayerHandle& layer,
                                  const PXR_NS::SdfLayerHandle& parent) {
    AssetPathContext context;
    context.place = AssetPathContext::Place::Layer;
    context.stage = stage;
    if (!layer) return context;
    // An identifier is logical, also for a server's layer (docs/REMOTE_ASSETS.md §3).
    context.resolvedPath = layer->GetIdentifier();
    if (parent && stage) {
        const PXR_NS::ArResolverContextBinder binder(stage->GetPathResolverContext());
        for (const std::string& path : parent->GetSubLayerPaths()) {
            if (PXR_NS::SdfLayer::FindRelativeToLayer(parent, path) != layer) continue;
            if (context.assetPath.empty()) context.assetPath = path;
            context.sites.push_back(AssetPathSite{Kind::Sublayer, parent->GetIdentifier(), PXR_NS::SdfPath(), path});
        }
    }
    if (context.assetPath.empty()) context.assetPath = layer->GetIdentifier();
    finish(context);
    return context;
}

AssetPathContext filePathContext(
    const PXR_NS::UsdStageRefPtr& stage, const std::string& assetPath, const std::string& resolvedPath,
    const std::vector<std::string>& layers,
    const std::function<bool(const PXR_NS::SdfLayerHandle& layer, const std::string& assetPath)>& names) {
    AssetPathContext context;
    context.place = AssetPathContext::Place::Dependency;
    context.stage = stage;
    context.assetPath = assetPath;
    context.resolvedPath = resolvedPath;
    for (const std::string& identifier : layers) {
        const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(identifier);
        if (!layer) continue;
        for (AssetPathSite& site : assetPathSites(layer)) {
            if (!names || names(layer, site.assetPath)) context.sites.push_back(std::move(site));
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
