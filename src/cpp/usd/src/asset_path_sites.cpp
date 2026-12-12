#include "usdcc/usd/asset_path_sites.h"

#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/listOp.h>
#include <pxr/usd/sdf/payload.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/schema.h>

#include <algorithm>
#include <set>

namespace usdcc::usd {

namespace {

using Kind = AssetPathSite::Kind;

// The paths a value holds: an asset path, or the elements of an asset[] array.
void collectValue(const PXR_NS::VtValue& value, std::vector<std::string>& out) {
    if (value.IsHolding<PXR_NS::SdfAssetPath>()) {
        out.push_back(value.UncheckedGet<PXR_NS::SdfAssetPath>().GetAssetPath());
    } else if (value.IsHolding<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>()) {
        for (const PXR_NS::SdfAssetPath& path : value.UncheckedGet<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>()) {
            out.push_back(path.GetAssetPath());
        }
    }
}

// `value` with `from` written as `to`; true when anything changed.
bool rewriteValue(PXR_NS::VtValue& value, const std::string& from, const std::string& to) {
    if (value.IsHolding<PXR_NS::SdfAssetPath>()) {
        if (value.UncheckedGet<PXR_NS::SdfAssetPath>().GetAssetPath() != from) return false;
        value = PXR_NS::VtValue(PXR_NS::SdfAssetPath(to));
        return true;
    }
    if (value.IsHolding<PXR_NS::VtArray<PXR_NS::SdfAssetPath>>()) {
        PXR_NS::VtArray<PXR_NS::SdfAssetPath> array;
        value.Swap(array);
        bool changed = false;
        for (std::size_t i = 0; i < array.size(); ++i) {
            if (array.cdata()[i].GetAssetPath() != from) continue;
            array[i] = PXR_NS::SdfAssetPath(to);
            changed = true;
        }
        value.Swap(array);
        return changed;
    }
    return false;
}

// The asset paths of a list op's entries, in every part of it; internal ones (no file) left out.
template <typename Item>
std::vector<std::string> listOpPaths(const PXR_NS::SdfLayerHandle& layer, const PXR_NS::SdfPath& path,
                                     const PXR_NS::TfToken& field) {
    std::vector<std::string> out;
    const PXR_NS::VtValue value = layer->GetField(path, field);
    if (!value.IsHolding<PXR_NS::SdfListOp<Item>>()) return out;
    const PXR_NS::SdfListOp<Item>& op = value.UncheckedGet<PXR_NS::SdfListOp<Item>>();
    for (const auto& part : {op.GetExplicitItems(), op.GetPrependedItems(), op.GetAddedItems(), op.GetAppendedItems(),
                             op.GetOrderedItems(), op.GetDeletedItems()}) {
        for (const Item& item : part) {
            if (!item.GetAssetPath().empty()) out.push_back(item.GetAssetPath());
        }
    }
    return out;
}

// Each entry of the list op naming `from`, named `to`, in place: every part, its position, its
// other fields kept. True when anything changed.
template <typename Item>
bool rewriteListOp(const PXR_NS::SdfLayerHandle& layer, const PXR_NS::SdfPath& path, const PXR_NS::TfToken& field,
                   const std::string& from, const std::string& to) {
    const PXR_NS::VtValue value = layer->GetField(path, field);
    if (!value.IsHolding<PXR_NS::SdfListOp<Item>>()) return false;
    PXR_NS::SdfListOp<Item> op = value.UncheckedGet<PXR_NS::SdfListOp<Item>>();
    const bool changed = op.ModifyOperations([&](const Item& item) -> std::optional<Item> {
        if (item.GetAssetPath() != from) return item;
        Item renamed = item;
        renamed.SetAssetPath(to);
        return renamed;
    });
    if (changed) layer->SetField(path, field, PXR_NS::VtValue(op));
    return changed;
}

// The paths an attribute spec has: its default, then its time samples.
std::vector<std::string> valuePaths(const PXR_NS::SdfLayerHandle& layer, const PXR_NS::SdfPath& path) {
    std::vector<std::string> out;
    collectValue(layer->GetField(path, PXR_NS::SdfFieldKeys->Default), out);
    for (const double time : layer->ListTimeSamplesForPath(path)) {
        PXR_NS::VtValue sample;
        if (layer->QueryTimeSample(path, time, &sample)) collectValue(sample, out);
    }
    return out;
}

bool rewriteValues(const PXR_NS::SdfLayerHandle& layer, const PXR_NS::SdfPath& path, const std::string& from,
                   const std::string& to) {
    bool changed = false;
    PXR_NS::VtValue value = layer->GetField(path, PXR_NS::SdfFieldKeys->Default);
    if (rewriteValue(value, from, to)) {
        layer->SetField(path, PXR_NS::SdfFieldKeys->Default, value);
        changed = true;
    }
    for (const double time : layer->ListTimeSamplesForPath(path)) {
        PXR_NS::VtValue sample;
        if (!layer->QueryTimeSample(path, time, &sample) || !rewriteValue(sample, from, to)) continue;
        layer->SetTimeSample(path, time, sample);
        changed = true;
    }
    return changed;
}

bool rewriteSublayers(const PXR_NS::SdfLayerHandle& layer, const std::string& from, const std::string& to) {
    std::vector<std::string> paths = layer->GetSubLayerPaths();
    if (std::find(paths.begin(), paths.end(), from) == paths.end()) return false;
    // Setting the paths forgets the offsets of the entries that changed (checked on OpenUSD
    // 26.11: an offset of 10 became 0), so they're put back by position.
    const PXR_NS::SdfLayerOffsetVector offsets = layer->GetSubLayerOffsets();
    std::replace(paths.begin(), paths.end(), from, to);
    layer->SetSubLayerPaths(paths);
    for (std::size_t i = 0; i < offsets.size() && i < paths.size(); ++i) {
        if (layer->GetSubLayerOffset(int(i)) != offsets[i]) layer->SetSubLayerOffset(offsets[i], int(i));
    }
    return true;
}

// The paths written at the place `kind` and `path` name in `layer`.
std::vector<std::string> pathsAt(const PXR_NS::SdfLayerHandle& layer, Kind kind, const PXR_NS::SdfPath& path) {
    switch (kind) {
        case Kind::Sublayer:
            return layer->GetSubLayerPaths();
        case Kind::Reference:
            return listOpPaths<PXR_NS::SdfReference>(layer, path, PXR_NS::SdfFieldKeys->References);
        case Kind::Payload:
            return listOpPaths<PXR_NS::SdfPayload>(layer, path, PXR_NS::SdfFieldKeys->Payload);
        case Kind::Value:
            return valuePaths(layer, path);
    }
    return {};
}

// One site per distinct path, in the order they're first written.
void addSites(std::vector<AssetPathSite>& out, const PXR_NS::SdfLayerHandle& layer, Kind kind,
              const PXR_NS::SdfPath& path, const std::vector<std::string>& paths) {
    std::set<std::string> seen;
    for (const std::string& assetPath : paths) {
        if (assetPath.empty() || !seen.insert(assetPath).second) continue;
        out.push_back(AssetPathSite{kind, layer->GetIdentifier(), path, assetPath});
    }
}

std::string nameOf(const PXR_NS::SdfLayerHandle& layer, const std::string& identifier) {
    return layer ? layer->GetDisplayName() : identifier;
}

}  // namespace

bool AssetPathSite::operator==(const AssetPathSite& other) const {
    return kind == other.kind && layer == other.layer && path == other.path && assetPath == other.assetPath;
}

std::vector<AssetPathSite> assetPathSites(const PXR_NS::SdfLayerHandle& layer) {
    std::vector<AssetPathSite> sites;
    if (!layer) return sites;
    addSites(sites, layer, Kind::Sublayer, PXR_NS::SdfPath(), layer->GetSubLayerPaths());

    // Traverse() visits children before their parent; the specs are sorted for a stable order.
    std::vector<PXR_NS::SdfPath> specs;
    layer->Traverse(PXR_NS::SdfPath::AbsoluteRootPath(), [&specs](const PXR_NS::SdfPath& path) { specs.push_back(path); });
    std::sort(specs.begin(), specs.end());
    for (const PXR_NS::SdfPath& path : specs) {
        switch (layer->GetSpecType(path)) {
            case PXR_NS::SdfSpecTypePrim:
            case PXR_NS::SdfSpecTypeVariant:  // a variant's own prim spec: /V{v=x}
                addSites(sites, layer, Kind::Reference, path, pathsAt(layer, Kind::Reference, path));
                addSites(sites, layer, Kind::Payload, path, pathsAt(layer, Kind::Payload, path));
                break;
            case PXR_NS::SdfSpecTypeAttribute:
                addSites(sites, layer, Kind::Value, path, pathsAt(layer, Kind::Value, path));
                break;
            default:
                break;
        }
    }
    return sites;
}

std::vector<AssetPathSite> stageAssetPathSites(const PXR_NS::UsdStageRefPtr& stage) {
    std::vector<AssetPathSite> sites;
    if (!stage) return sites;
    for (const PXR_NS::SdfLayerHandle& layer : stage->GetLayerStack(/*includeSessionLayers=*/true)) {
        std::vector<AssetPathSite> more = assetPathSites(layer);
        sites.insert(sites.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
    }
    return sites;
}

bool siteWritesPath(const AssetPathSite& site) {
    const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(site.layer);
    if (!layer) return false;
    const std::vector<std::string> paths = pathsAt(layer, site.kind, site.path);
    return std::find(paths.begin(), paths.end(), site.assetPath) != paths.end();
}

std::optional<std::string> whyNotRewritable(const PXR_NS::UsdStageRefPtr& stage, const AssetPathSite& site) {
    if (!stage) return std::string("No stage.");
    const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(site.layer);
    const std::string name = nameOf(layer, site.layer);
    if (!layer) return name + " isn't open.";
    // A muted layer isn't in the layer stack either, but it is one of the stage's own.
    if (stage->IsLayerMuted(site.layer)) return name + " is muted.";
    const PXR_NS::SdfLayerHandleVector own = stage->GetLayerStack(/*includeSessionLayers=*/true);
    if (std::find(own.begin(), own.end(), layer) == own.end()) {
        // An override from this stage can't replace it: a reference written inside a
        // referenced file composes in that file's layer stack, so one written here is added
        // to it rather than taking its place (checked on OpenUSD 26.11).
        return "Written in " + name + ", which this stage references or loads, not in one of its own layers. Open " +
               name + " as a stage to change it.";
    }
    if (!layer->PermissionToEdit()) return name + " can't be edited.";
    if (!siteWritesPath(site)) return name + " no longer has " + site.assetPath + " there.";
    return std::nullopt;
}

bool rewriteAssetPath(const PXR_NS::UsdStageRefPtr& stage, const AssetPathSite& site, const std::string& newPath) {
    if (newPath.empty() || whyNotRewritable(stage, site)) return false;
    if (newPath == site.assetPath) return true;
    const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(site.layer);
    const PXR_NS::SdfChangeBlock block;
    switch (site.kind) {
        case Kind::Sublayer:
            return rewriteSublayers(layer, site.assetPath, newPath);
        case Kind::Reference:
            return rewriteListOp<PXR_NS::SdfReference>(layer, site.path, PXR_NS::SdfFieldKeys->References, site.assetPath,
                                                       newPath);
        case Kind::Payload:
            return rewriteListOp<PXR_NS::SdfPayload>(layer, site.path, PXR_NS::SdfFieldKeys->Payload, site.assetPath,
                                                     newPath);
        case Kind::Value:
            return rewriteValues(layer, site.path, site.assetPath, newPath);
    }
    return false;
}

AssetPathRewrite rewriteAssetPaths(const PXR_NS::UsdStageRefPtr& stage, const std::vector<AssetPathSite>& sites,
                                   const std::function<std::string(const std::string&)>& rewrite) {
    AssetPathRewrite result;
    const PXR_NS::SdfChangeBlock block;
    for (const AssetPathSite& site : sites) {
        const std::string newPath = rewrite ? rewrite(site.assetPath) : std::string();
        if (newPath.empty() || newPath == site.assetPath) continue;
        if (std::optional<std::string> why = whyNotRewritable(stage, site)) {
            result.refused.emplace_back(site, std::move(*why));
            continue;
        }
        if (rewriteAssetPath(stage, site, newPath)) ++result.changed;
    }
    return result;
}

std::vector<PXR_NS::SdfLayerHandle> siteLayers(const std::vector<AssetPathSite>& sites) {
    std::vector<PXR_NS::SdfLayerHandle> layers;
    std::set<std::string> seen;
    for (const AssetPathSite& site : sites) {
        if (!seen.insert(site.layer).second) continue;
        if (const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(site.layer)) layers.push_back(layer);
    }
    return layers;
}

}  // namespace usdcc::usd
