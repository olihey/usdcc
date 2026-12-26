#include "usdcc/usd/prim_copy.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/usd/mesh_import.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/xform_stack.h"

#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/ts/spline.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/pcp/cache.h>
#include <pxr/usd/pcp/layerStack.h>
#include <pxr/usd/pcp/layerStackIdentifier.h>
#include <pxr/usd/pcp/mapFunction.h>
#include <pxr/usd/pcp/node.h>
#include <pxr/usd/pcp/primIndex.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerUtils.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/relationshipSpec.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/flattenUtils.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/stagePopulationMask.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdUtils/dependencies.h>

#include <QCoreApplication>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd::prim_copy {

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::prim_copy")

using usdcc::core::qs;

// The name of the root prims a copy passes through on its way: no stage has prims of
// this name, so a path under one is known to be inside the copy, whatever the paths of
// the source or the target are.
constexpr const char* kPassing = "__usdcc_copy_";
// The key of a snapshot's customLayerData that holds what Snapshot says of it.
constexpr const char* kInfoKey = "usdcc:copy";

SdfPath passingPath(size_t index) {
    return SdfPath::AbsoluteRootPath().AppendChild(TfToken(kPassing + std::to_string(index)));
}

// The root prim a path is under: /World for /World/Chair.size.
SdfPath topPrim(const SdfPath& path) {
    SdfPath prim = path.GetPrimPath();
    while (prim.GetPathElementCount() > 1) prim = prim.GetParentPath();
    return prim;
}

bool isPassing(const SdfPath& path) { return TfStringStartsWith(topPrim(path).GetName(), kPassing); }

SdfLayerRefPtr scratchLayer() { return SdfLayer::CreateAnonymous("copy.usda"); }

// `wanted`, or the next free name after it: Chair, Chair1, Chair2.
TfToken freeName(const std::string& wanted, const std::function<bool(const std::string&)>& taken) {
    if (!taken(wanted)) return TfToken(wanted);
    std::string base = wanted;
    while (!base.empty() && std::isdigit(static_cast<unsigned char>(base.back()))) base.pop_back();
    if (base.empty()) base = wanted + "_";
    for (int i = 1;; ++i) {
        const std::string name = base + std::to_string(i);
        if (!taken(name)) return TfToken(name);
    }
}

// --- The paths a spec holds ------------------------------------------------------------------

// What a path is used for where it is written.
enum class PathUse {
    Arc,         // an inherit, a specialize, an internal reference or payload
    Binding,     // a target of material:binding
    Target,      // another relationship's target
    Connection,  // an attribute's connection
};
// Given a path, returns the one to write in its place, or nothing to remove it.
using PathVisitor = std::function<std::optional<SdfPath>(PathUse, const SdfPath&)>;

// Calls `visit` for every prim and property path written at or under `roots` in `layer`, in
// variants too, and writes what it returns.
void visitPaths(const SdfLayerHandle& layer, const std::vector<SdfPath>& roots, const PathVisitor& visit) {
    // Collected first: changing a target list adds and removes specs under it.
    std::vector<SdfPath> specs;
    for (const SdfPath& root : roots) {
        if (layer->HasSpec(root)) layer->Traverse(root, [&specs](const SdfPath& path) { specs.push_back(path); });
    }
    const auto mapped = [&visit](PathUse use) {
        return [&visit, use](const SdfPath& path) { return visit(use, path); };
    };
    SdfChangeBlock block;
    for (const SdfPath& path : specs) {
        switch (layer->GetSpecType(path)) {
            case SdfSpecTypePrim:
            case SdfSpecTypeVariant: {
                const SdfPrimSpecHandle prim = layer->GetPrimAtPath(path);
                if (!prim) break;
                if (prim->HasInfo(SdfFieldKeys->InheritPaths)) prim->GetInheritPathList().ModifyItemEdits(mapped(PathUse::Arc));
                if (prim->HasInfo(SdfFieldKeys->Specializes)) prim->GetSpecializesList().ModifyItemEdits(mapped(PathUse::Arc));
                if (prim->HasInfo(SdfFieldKeys->References)) {
                    prim->GetReferenceList().ModifyItemEdits([&visit](const SdfReference& item) -> std::optional<SdfReference> {
                        if (!item.GetAssetPath().empty() || item.GetPrimPath().IsEmpty()) return item;
                        const std::optional<SdfPath> to = visit(PathUse::Arc, item.GetPrimPath());
                        if (!to) return std::nullopt;
                        SdfReference changed = item;
                        changed.SetPrimPath(*to);
                        return changed;
                    });
                }
                if (prim->HasInfo(SdfFieldKeys->Payload)) {
                    prim->GetPayloadList().ModifyItemEdits([&visit](const SdfPayload& item) -> std::optional<SdfPayload> {
                        if (!item.GetAssetPath().empty() || item.GetPrimPath().IsEmpty()) return item;
                        const std::optional<SdfPath> to = visit(PathUse::Arc, item.GetPrimPath());
                        if (!to) return std::nullopt;
                        SdfPayload changed = item;
                        changed.SetPrimPath(*to);
                        return changed;
                    });
                }
                break;
            }
            case SdfSpecTypeRelationship: {
                const SdfRelationshipSpecHandle relationship = layer->GetRelationshipAtPath(path);
                if (!relationship || !relationship->HasInfo(SdfFieldKeys->TargetPaths)) break;
                const bool binding = TfStringStartsWith(path.GetName(), "material:binding");
                relationship->GetTargetPathList().ModifyItemEdits(mapped(binding ? PathUse::Binding : PathUse::Target));
                break;
            }
            case SdfSpecTypeAttribute: {
                const SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(path);
                if (!attribute || !attribute->HasInfo(SdfFieldKeys->ConnectionPaths)) break;
                attribute->GetConnectionPathList().ModifyItemEdits(mapped(PathUse::Connection));
                break;
            }
            default:
                break;
        }
    }
}

// --- Asset paths -----------------------------------------------------------------------------

// Every asset path of `layer` anchored to `anchor`, the layer it was written in:
// "./tex/base.png" becomes the file it means there.
void anchorAssetPaths(const SdfLayerHandle& layer, const SdfLayerHandle& anchor) {
    if (!anchor || anchor->IsAnonymous()) return;
    UsdUtilsModifyAssetPaths(layer, [&anchor](const std::string& path) {
        if (path.empty()) return path;
        const std::string anchored = SdfComputeAssetPathRelativeToLayer(anchor, path);
        return anchored.empty() ? path : anchored;
    });
}

// How `layer` should name the absolute `path`: relative to it where both are local files.
std::string assetPathIn(const SdfLayerHandle& layer, const std::string& path) {
    if (path.empty() || path.find("://") != std::string::npos || ArIsPackageRelativePath(path)) return path;
    if (!std::filesystem::path(path).is_absolute()) return path;
    return mesh_import::assetPathFor(layer, path);
}

// Whether the resolver context that is bound finds the layer `file` names.
bool findsLayer(const std::string& file) {
    // An expression is the target's to evaluate.
    if (file.empty() || file.front() == '`') return true;
    return SdfLayer::Find(file) || !ArGetResolver().Resolve(file).empty();
}

// The files the references and payloads at or under `roots` name.
std::set<std::string> arcFiles(const SdfLayerHandle& layer, const std::vector<SdfPath>& roots) {
    std::set<std::string> files;
    for (const SdfPath& root : roots) {
        if (!layer->HasSpec(root)) continue;
        layer->Traverse(root, [&](const SdfPath& path) {
            const SdfSpecType type = layer->GetSpecType(path);
            if (type != SdfSpecTypePrim && type != SdfSpecTypeVariant) return;
            SdfReferenceListOp references;
            if (layer->HasField(path, SdfFieldKeys->References, &references)) {
                std::vector<SdfReference> items;
                references.ApplyOperations(&items);
                for (const SdfReference& item : items) {
                    if (!item.GetAssetPath().empty()) files.insert(item.GetAssetPath());
                }
            }
            SdfPayloadListOp payloads;
            if (layer->HasField(path, SdfFieldKeys->Payload, &payloads)) {
                std::vector<SdfPayload> items;
                payloads.ApplyOperations(&items);
                for (const SdfPayload& item : items) {
                    if (!item.GetAssetPath().empty()) files.insert(item.GetAssetPath());
                }
            }
        });
    }
    return files;
}

// --- Time ------------------------------------------------------------------------------------

// Every time at or under `roots` taken from the source's time codes to the layer's: scaled by
// `rate`, the target's frame rate over the source's, then through `toLayer`, from the stage's
// time to the layer's. Time samples and splines move with both. A reference or payload keeps
// its scale, as USD itself evens out the frame rates of two layers, and has its offset moved.
void retime(const SdfLayerHandle& layer, const std::vector<SdfPath>& roots, double rate, const SdfLayerOffset& toLayer) {
    std::vector<SdfPath> specs;
    for (const SdfPath& root : roots) {
        if (layer->HasSpec(root)) layer->Traverse(root, [&specs](const SdfPath& path) { specs.push_back(path); });
    }
    const SdfLayerOffset all = toLayer * SdfLayerOffset(0.0, rate);
    const auto scaled = [&](const SdfLayerOffset& offset) {
        return toLayer * SdfLayerOffset(offset.GetOffset() * rate, offset.GetScale());
    };
    SdfChangeBlock block;
    for (const SdfPath& path : specs) {
        const SdfSpecType type = layer->GetSpecType(path);
        if (type == SdfSpecTypeAttribute) {
            SdfTimeSampleMap samples;
            if (layer->HasField(path, SdfFieldKeys->TimeSamples, &samples) && !samples.empty()) {
                SdfTimeSampleMap moved;
                for (const auto& [time, value] : samples) moved[all * time] = value;
                layer->SetField(path, SdfFieldKeys->TimeSamples, VtValue(moved));
            }
            const SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(path);
            if (attribute && attribute->HasSpline()) attribute->SetSpline(attribute->GetSpline().GetTimeScaled(all.GetScale(), all.GetOffset()));
        } else if (type == SdfSpecTypePrim || type == SdfSpecTypeVariant) {
            const SdfPrimSpecHandle prim = layer->GetPrimAtPath(path);
            if (!prim) continue;
            if (prim->HasInfo(SdfFieldKeys->References)) {
                prim->GetReferenceList().ModifyItemEdits([&scaled](const SdfReference& item) -> std::optional<SdfReference> {
                    SdfReference changed = item;
                    changed.SetLayerOffset(scaled(item.GetLayerOffset()));
                    return changed;
                });
            }
            if (prim->HasInfo(SdfFieldKeys->Payload)) {
                prim->GetPayloadList().ModifyItemEdits([&scaled](const SdfPayload& item) -> std::optional<SdfPayload> {
                    SdfPayload changed = item;
                    changed.SetLayerOffset(scaled(item.GetLayerOffset()));
                    return changed;
                });
            }
        }
    }
}

// --- As authored -----------------------------------------------------------------------------

// One place a prim is written: a layer of one of the layer stacks that make it.
struct Site {
    SdfLayerHandle layer;
    SdfPath path;           // the prim's path there, with the variants it is in
    PcpMapFunction toRoot;  // from that layer stack's paths to the stage's
    SdfLayerOffset offset;  // from that layer's time to the stage's
};

// Whether every arc between the prim's own site and `node` is written above the prim: then
// `node` holds what the prim gets from where it is, which a copy must take along. An arc
// written on the prim itself stays an arc of the copy, and what it brings stays behind it.
bool reachedFromAbove(PcpNodeRef node) {
    for (PcpNodeRef parent = node.GetParentNode(); parent; node = parent, parent = node.GetParentNode()) {
        if (node.GetDepthBelowIntroduction() < 1) return false;
    }
    return true;
}

// The sites `prim`'s copy is merged from, strongest first: its own layers, without the
// session's, and those of the arcs above it.
std::vector<Site> authoredSites(const UsdPrim& prim) {
    const PcpPrimIndex expanded = prim.IsInstanceProxy() ? prim.ComputeExpandedPrimIndex() : PcpPrimIndex();
    const PcpPrimIndex& index = prim.IsInstanceProxy() ? expanded : prim.GetPrimIndex();
    std::vector<Site> sites;
    if (!index.IsValid()) return sites;
    const SdfLayerHandleVector session = index.GetRootNode().GetLayerStack()->GetSessionLayers();
    for (const PcpNodeRef& node : index.GetNodeRange()) {
        if (!node.CanContributeSpecs() || !node.HasSpecs() || !reachedFromAbove(node)) continue;
        const PcpLayerStackRefPtr& stack = node.GetLayerStack();
        const SdfLayerRefPtrVector& layers = stack->GetLayers();
        for (size_t i = 0; i < layers.size(); ++i) {
            const SdfLayerHandle layer(layers[i]);
            if (std::find(session.begin(), session.end(), layer) != session.end()) continue;
            if (!layers[i]->HasSpec(node.GetPath())) continue;
            SdfLayerOffset offset = node.GetMapToRoot().GetTimeOffset();
            if (const SdfLayerOffset* own = stack->GetLayerOffsetForLayer(i)) offset = offset * *own;
            sites.push_back({layer, node.GetPath(), node.GetMapToRoot().Evaluate(), offset});
        }
    }
    return sites;
}

// Writes the prim at `path`, as the stage's layers have it, to `to` in `scratch`. Paths
// into the prim are under `to` afterwards, the others are the stage's.
bool extractAuthored(const UsdStageRefPtr& stage, const SdfPath& path, const SdfLayerHandle& scratch, const SdfPath& to,
                     QString* why) {
    const UsdPrim prim = stage->GetPrimAtPath(path);
    const std::vector<Site> sites = prim ? authoredSites(prim) : std::vector<Site>();
    if (sites.empty()) {
        *why = tr("%1 is written only in the session layer").arg(qs(path.GetString()));
        return false;
    }
    // Each site in a layer of its own, its asset paths and prim paths made the stage's.
    std::vector<SdfLayerRefPtr> parts;
    bool offsets = false;
    for (const Site& site : sites) {
        const SdfLayerRefPtr part = scratchLayer();
        if (!SdfCopySpec(site.layer, site.path, part, to)) {
            *why = tr("Couldn't read %1 in %2").arg(qs(path.GetString()), qs(site.layer->GetDisplayName()));
            return false;
        }
        anchorAssetPaths(part, site.layer);
        visitPaths(part, {to}, [&](PathUse, const SdfPath& written) -> std::optional<SdfPath> {
            if (written.HasPrefix(to)) return written;
            const SdfPath mapped = site.toRoot.MapSourceToTarget(written);
            // A path the arc doesn't bring into the stage composes to nothing.
            if (mapped.IsEmpty()) return std::nullopt;
            return mapped;
        });
        parts.push_back(part);
        offsets = offsets || !site.offset.IsIdentity();
    }
    if (parts.size() == 1 && !offsets) return SdfCopySpec(parts.front(), to, scratch, to);

    // Several: sublayers of one layer, which USD's own flattening merges, with the offsets.
    const SdfLayerRefPtr merge = scratchLayer();
    std::vector<std::string> identifiers;
    for (const SdfLayerRefPtr& part : parts) identifiers.push_back(part->GetIdentifier());
    merge->SetSubLayerPaths(identifiers);
    for (size_t i = 0; i < sites.size(); ++i) {
        if (!sites[i].offset.IsIdentity()) merge->SetSubLayerOffset(sites[i].offset, static_cast<int>(i));
    }
    const PcpLayerStackIdentifier identifier(merge);
    PcpCache cache(identifier, std::string(), /*usd=*/true);
    PcpErrorVector errors;
    const PcpLayerStackRefPtr stack = cache.ComputeLayerStack(identifier, &errors);
    const SdfLayerRefPtr merged =
        stack ? UsdFlattenLayerStack(stack, [](const SdfLayerHandle&, const std::string& asset) { return asset; })
              : SdfLayerRefPtr();
    if (!merged || !SdfCopySpec(merged, to, scratch, to)) {
        *why = tr("Couldn't merge the layers of %1").arg(qs(path.GetString()));
        return false;
    }
    return true;
}

// --- The snapshot's own data -----------------------------------------------------------------

VtStringArray strings(const std::vector<SdfPath>& paths) {
    VtStringArray array;
    for (const SdfPath& path : paths) array.push_back(path.GetString());
    return array;
}

std::vector<SdfPath> pathsOf(const VtDictionary& info, const char* key) {
    std::vector<SdfPath> paths;
    const VtValue* value = info.GetValueAtPath(key);
    if (!value || !value->IsHolding<VtStringArray>()) return paths;
    for (const std::string& text : value->UncheckedGet<VtStringArray>()) {
        if (SdfPath::IsValidPathString(text)) paths.emplace_back(text);
    }
    return paths;
}

void writeInfo(const Snapshot& snapshot) {
    VtDictionary info;
    info["form"] = VtValue(std::string(snapshot.form == Form::Flattened ? "flattened" : "authored"));
    info["source"] = VtValue(snapshot.source);
    info["roots"] = VtValue(strings(snapshot.roots));
    info["sourcePaths"] = VtValue(strings(snapshot.sourcePaths));
    info["parentToWorld"] = VtValue(VtArray<GfMatrix4d>(snapshot.parentToWorld.begin(), snapshot.parentToWorld.end()));
    VtBoolArray animated;
    for (const bool each : snapshot.parentAnimated) animated.push_back(each);
    info["parentAnimated"] = VtValue(animated);
    info["companions"] = VtValue(strings(snapshot.companions));
    info["companionSources"] = VtValue(strings(snapshot.companionSources));
    info["materials"] = VtValue(strings(snapshot.materials));
    info["materialSources"] = VtValue(strings(snapshot.materialSources));
    info["outside"] = VtValue(strings(snapshot.outside));
    info["missingFiles"] = VtValue(VtStringArray(snapshot.missingFiles.begin(), snapshot.missingFiles.end()));
    VtDictionary data = snapshot.layer->GetCustomLayerData();
    data[kInfoKey] = VtValue(info);
    snapshot.layer->SetCustomLayerData(data);
    const SdfPrimSpecHandle root = snapshot.layer->GetPseudoRoot();
    root->SetInfo(UsdGeomTokens->upAxis, VtValue(snapshot.upAxis));
    root->SetInfo(UsdGeomTokens->metersPerUnit, VtValue(snapshot.metersPerUnit));
    snapshot.layer->SetTimeCodesPerSecond(snapshot.timeCodesPerSecond);
}

// What `layer` says of itself as a snapshot. A layer that says nothing is one whose root
// prims are the prims: USDA text from anywhere.
Snapshot readInfo(const SdfLayerRefPtr& layer) {
    Snapshot snapshot;
    snapshot.layer = layer;
    const SdfPrimSpecHandle root = layer->GetPseudoRoot();
    VtValue value = root->GetInfo(UsdGeomTokens->upAxis);
    snapshot.upAxis = value.IsHolding<TfToken>() ? value.UncheckedGet<TfToken>() : UsdGeomGetFallbackUpAxis();
    value = root->GetInfo(UsdGeomTokens->metersPerUnit);
    if (value.IsHolding<double>() && value.UncheckedGet<double>() > 0) snapshot.metersPerUnit = value.UncheckedGet<double>();
    if (layer->HasTimeCodesPerSecond()) snapshot.timeCodesPerSecond = layer->GetTimeCodesPerSecond();

    const VtDictionary data = layer->GetCustomLayerData();
    // Looked up as one key: GetValueAtPath() would take its colon for a step into a dictionary.
    const auto held = data.find(kInfoKey);
    if (held == data.end() || !held->second.IsHolding<VtDictionary>()) {
        for (const SdfPrimSpecHandle& prim : layer->GetRootPrims()) {
            snapshot.roots.push_back(prim->GetPath());
            snapshot.sourcePaths.push_back(prim->GetPath());
        }
        snapshot.parentToWorld.assign(snapshot.roots.size(), GfMatrix4d(1.0));
        snapshot.parentAnimated.assign(snapshot.roots.size(), false);
        return snapshot;
    }
    const VtDictionary& info = held->second.UncheckedGet<VtDictionary>();
    if (const VtValue* form = info.GetValueAtPath("form"); form && form->IsHolding<std::string>()) {
        snapshot.form = form->UncheckedGet<std::string>() == "flattened" ? Form::Flattened : Form::Authored;
    }
    if (const VtValue* source = info.GetValueAtPath("source"); source && source->IsHolding<std::string>()) {
        snapshot.source = source->UncheckedGet<std::string>();
    }
    snapshot.roots = pathsOf(info, "roots");
    snapshot.sourcePaths = pathsOf(info, "sourcePaths");
    snapshot.companions = pathsOf(info, "companions");
    snapshot.companionSources = pathsOf(info, "companionSources");
    snapshot.materials = pathsOf(info, "materials");
    snapshot.materialSources = pathsOf(info, "materialSources");
    snapshot.outside = pathsOf(info, "outside");
    if (const VtValue* missing = info.GetValueAtPath("missingFiles"); missing && missing->IsHolding<VtStringArray>()) {
        const VtStringArray& array = missing->UncheckedGet<VtStringArray>();
        snapshot.missingFiles.assign(array.begin(), array.end());
    }
    if (const VtValue* matrices = info.GetValueAtPath("parentToWorld"); matrices && matrices->IsHolding<VtArray<GfMatrix4d>>()) {
        const VtArray<GfMatrix4d>& array = matrices->UncheckedGet<VtArray<GfMatrix4d>>();
        snapshot.parentToWorld.assign(array.begin(), array.end());
    }
    if (const VtValue* animated = info.GetValueAtPath("parentAnimated"); animated && animated->IsHolding<VtBoolArray>()) {
        for (const bool each : animated->UncheckedGet<VtBoolArray>()) snapshot.parentAnimated.push_back(each);
    }
    // Text can be edited: the lists must still fit each other and the layer.
    snapshot.sourcePaths.resize(snapshot.roots.size());
    snapshot.parentToWorld.resize(snapshot.roots.size(), GfMatrix4d(1.0));
    snapshot.parentAnimated.resize(snapshot.roots.size(), false);
    snapshot.companionSources.resize(snapshot.companions.size());
    snapshot.materialSources.resize(snapshot.materials.size());
    for (const std::vector<SdfPath>* list : {&snapshot.roots, &snapshot.companions, &snapshot.materials}) {
        for (const SdfPath& path : *list) {
            if (!layer->GetPrimAtPath(path)) snapshot.error = tr("The copied text has no prim %1").arg(qs(path.GetString()));
        }
    }
    return snapshot;
}

// Whether the transform of `prim`, or of a prim above it, changes over time.
bool animatedFrom(UsdPrim prim) {
    for (; prim && !prim.IsPseudoRoot(); prim = prim.GetParent()) {
        const UsdGeomXformable xformable(prim);
        if (xformable && xformable.TransformMightBeTimeVarying()) return true;
    }
    return false;
}

}  // namespace

// --- The snapshot ----------------------------------------------------------------------------

Snapshot copySnapshot(const StageRefPtr& stage, const std::vector<SdfPath>& paths, Form form) {
    Snapshot snapshot;
    snapshot.form = form;
    if (!stage) {
        snapshot.error = tr("There's no stage to copy from");
        return snapshot;
    }
    const UsdStageRefPtr& usdStage = stage->usdStage();
    // The topmost of `paths`: one under another comes with it.
    std::vector<SdfPath> wanted;
    for (const SdfPath& path : paths) {
        if (!path.IsAbsoluteRootOrPrimPath() || path.IsAbsoluteRootPath() || !usdStage->GetPrimAtPath(path)) continue;
        const bool under = std::any_of(paths.begin(), paths.end(),
                                       [&path](const SdfPath& other) { return other != path && path.HasPrefix(other); });
        if (!under && std::find(wanted.begin(), wanted.end(), path) == wanted.end()) wanted.push_back(path);
    }
    if (wanted.empty()) {
        snapshot.error = tr("None of those prims is in the stage");
        return snapshot;
    }
    const ArResolverContextBinder binder(usdStage->GetPathResolverContext());

    // Flattened: from a stage of the same layers without the session layer, with only
    // these prims on it.
    SdfLayerRefPtr flat;
    if (form == Form::Flattened) {
        UsdStagePopulationMask mask;
        for (const SdfPath& path : wanted) {
            mask.Add(path);
            // With what the prims are bound to: a material is copied with them.
            for (const UsdPrim& prim : UsdPrimRange(usdStage->GetPrimAtPath(path), UsdTraverseInstanceProxies())) {
                for (const UsdRelationship& relationship : prim.GetRelationships()) {
                    if (!TfStringStartsWith(relationship.GetName().GetString(), "material:binding")) continue;
                    SdfPathVector targets;
                    relationship.GetForwardedTargets(&targets);
                    for (const SdfPath& target : targets) mask.Add(target.GetPrimPath());
                }
            }
        }
        const UsdStageRefPtr masked = UsdStage::OpenMasked(usdStage->GetRootLayer(), SdfLayerHandle(),
                                                           usdStage->GetPathResolverContext(), mask, UsdStage::LoadNone);
        if (masked) {
            masked->MuteAndUnmuteLayers(usdStage->GetMutedLayers(), {});
            masked->SetLoadRules(usdStage->GetLoadRules());
            flat = masked->Flatten(/*addSourceFileComment=*/false);
        }
        if (!flat) {
            snapshot.error = tr("Couldn't flatten the prims");
            return snapshot;
        }
    }

    // Everything that comes: the prims asked for, then what they turn out to need.
    enum class Kind {
        Root,
        Companion,
        Material
    };
    struct Entry {
        SdfPath source;
        SdfPath passing;
        Kind kind = Kind::Root;
        SdfPath placed;
    };
    std::vector<Entry> entries;
    for (const SdfPath& path : wanted) entries.push_back({path, passingPath(entries.size()), Kind::Root, {}});
    // Counted on its own: an entry that couldn't be read leaves the list, and its number unused.
    size_t nextPassing = entries.size();
    const auto covering = [&entries](const SdfPath& path) -> const Entry* {
        const Entry* found = nullptr;
        for (const Entry& entry : entries) {
            if (!path.HasPrefix(entry.source)) continue;
            if (!found || entry.source.GetPathElementCount() > found->source.GetPathElementCount()) found = &entry;
        }
        return found;
    };
    const auto existsInSource = [&](const SdfPath& path) {
        return flat ? flat->HasSpec(path) : static_cast<bool>(usdStage->GetPrimAtPath(path));
    };

    const SdfLayerRefPtr scratch = scratchLayer();
    for (size_t i = 0; i < entries.size(); ++i) {
        const SdfPath source = entries[i].source;
        const SdfPath passing = entries[i].passing;
        QString why;
        const bool extracted = flat ? flat->HasSpec(source) && SdfCopySpec(flat, source, scratch, passing)
                                    : extractAuthored(usdStage, source, scratch, passing, &why);
        if (!extracted) {
            if (entries[i].kind == Kind::Root) {
                snapshot.error = why.isEmpty() ? tr("Couldn't copy %1").arg(qs(source.GetString())) : why;
                return snapshot;
            }
            // Something it only points at: the path stays as it is, an outside one.
            entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(i--));
            continue;
        }
        // What this one points at that isn't coming yet.
        std::vector<Entry> more;
        visitPaths(scratch, {passing}, [&](PathUse use, const SdfPath& written) -> std::optional<SdfPath> {
            const SdfPath prim = written.GetPrimPath();
            if (isPassing(written) || covering(prim)) return written;
            const bool listed =
                std::any_of(more.begin(), more.end(), [&prim](const Entry& entry) { return prim.HasPrefix(entry.source); });
            if (listed || prim.IsAbsoluteRootPath()) return written;
            if (use == PathUse::Arc && existsInSource(prim)) {
                more.push_back({prim, {}, Kind::Companion, {}});
            } else if (use == PathUse::Binding && usdStage->GetPrimAtPath(prim).IsA<UsdShadeMaterial>() &&
                       existsInSource(prim)) {
                more.push_back({prim, {}, Kind::Material, {}});
            }
            return written;
        });
        for (Entry entry : more) {
            entry.passing = passingPath(nextPassing++);
            entries.push_back(entry);
        }
    }

    // Paths from one of them into another follow it; the rest point outside the copy.
    std::vector<SdfPath> passing;
    for (const Entry& entry : entries) passing.push_back(entry.passing);
    std::set<SdfPath> outside;
    visitPaths(scratch, passing, [&](PathUse, const SdfPath& written) -> std::optional<SdfPath> {
        if (isPassing(written)) return written;
        if (const Entry* entry = covering(written.GetPrimPath())) return written.ReplacePrefix(entry->source, entry->passing);
        outside.insert(written.GetPrimPath());
        return written;
    });

    // Each under its own name at the root. A name an outside path starts with is left
    // free, so that a path in the snapshot is inside the copy exactly when it starts with
    // one of these names.
    std::set<std::string> taken;
    for (const SdfPath& path : outside) taken.insert(topPrim(path).GetName());
    snapshot.layer = SdfLayer::CreateAnonymous("prims.usda");
    std::map<SdfPath, SdfPath> placedOf;
    for (Entry& entry : entries) {
        const TfToken name = freeName(entry.source.GetName(), [&taken](const std::string& each) { return taken.count(each) > 0; });
        taken.insert(name.GetString());
        entry.placed = SdfPath::AbsoluteRootPath().AppendChild(name);
        placedOf[entry.passing] = entry.placed;
        if (!SdfCopySpec(scratch, entry.passing, snapshot.layer, entry.placed)) {
            snapshot.error = tr("Couldn't copy %1").arg(qs(entry.source.GetString()));
            return snapshot;
        }
    }
    std::vector<SdfPath> placedPaths;
    for (const Entry& entry : entries) placedPaths.push_back(entry.placed);
    visitPaths(snapshot.layer, placedPaths, [&](PathUse, const SdfPath& written) -> std::optional<SdfPath> {
        if (!isPassing(written)) return written;
        const auto found = placedOf.find(topPrim(written));
        if (found == placedOf.end()) return std::nullopt;
        return written.ReplacePrefix(found->first, found->second);
    });

    UsdGeomXformCache transforms(stage->timeCode());
    for (const Entry& entry : entries) {
        if (entry.kind == Kind::Companion) {
            snapshot.companions.push_back(entry.placed);
            snapshot.companionSources.push_back(entry.source);
        } else if (entry.kind == Kind::Material) {
            snapshot.materials.push_back(entry.placed);
            snapshot.materialSources.push_back(entry.source);
        } else {
            const UsdPrim prim = usdStage->GetPrimAtPath(entry.source);
            snapshot.roots.push_back(entry.placed);
            snapshot.sourcePaths.push_back(entry.source);
            snapshot.parentToWorld.push_back(transforms.GetParentToWorldTransform(prim));
            snapshot.parentAnimated.push_back(animatedFrom(prim.GetParent()));
        }
    }
    snapshot.outside.assign(outside.begin(), outside.end());
    for (const std::string& file : arcFiles(snapshot.layer, placedPaths)) {
        if (!findsLayer(file)) snapshot.missingFiles.push_back(file);
    }
    snapshot.source = usdStage->GetRootLayer()->GetIdentifier();
    snapshot.upAxis = UsdGeomGetStageUpAxis(usdStage);
    snapshot.metersPerUnit = UsdGeomGetStageMetersPerUnit(usdStage);
    snapshot.timeCodesPerSecond = usdStage->GetTimeCodesPerSecond();
    writeInfo(snapshot);
    return snapshot;
}

std::string snapshotText(const Snapshot& snapshot) {
    std::string text;
    if (snapshot.layer) snapshot.layer->ExportToString(&text);
    return text;
}

Snapshot snapshotFromText(const std::string& text) {
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous("pasted.usda");
    if (!layer->ImportFromString(text)) {
        Snapshot snapshot;
        snapshot.error = tr("That isn't USDA text");
        return snapshot;
    }
    Snapshot snapshot = readInfo(layer);
    if (snapshot.error.isEmpty() && snapshot.roots.empty()) snapshot.error = tr("The text defines no prims");
    return snapshot;
}

// --- The copy --------------------------------------------------------------------------------

Copied copyPrims(UndoManager& undo, const StageRefPtr& stage, const Snapshot& snapshot, const SdfPath& parent,
                 const Options& options) {
    Copied result;
    if (!stage) {
        result.error = tr("There's no stage to copy into");
        return result;
    }
    // A snapshot put together by hand must fit itself as one that was taken does.
    const size_t count = snapshot.roots.size();
    const bool whole = snapshot.sourcePaths.size() == count && snapshot.parentToWorld.size() == count &&
                       snapshot.parentAnimated.size() == count && snapshot.companionSources.size() == snapshot.companions.size() &&
                       snapshot.materialSources.size() == snapshot.materials.size();
    if (!snapshot.ok() || count == 0 || !whole) {
        result.error = snapshot.error.isEmpty() ? tr("Nothing was copied") : snapshot.error;
        return result;
    }
    const UsdStageRefPtr& usdStage = stage->usdStage();
    if (const QString why = prim_actions::whyNotCreateUnder(usdStage->GetPrimAtPath(parent)); !why.isEmpty()) {
        result.error = why;
        return result;
    }

    // What is copied: the prims, what their arcs need, and the materials if asked.
    struct Item {
        SdfPath from;     // in the snapshot
        SdfPath passing;
        SdfPath to;       // in the stage
        bool root = false;
    };
    std::vector<Item> items;
    std::set<std::string> names;
    // Under the name it had in the source, `was`, not the one the snapshot had to give it.
    const auto add = [&](const SdfPath& from, const SdfPath& was, bool root) {
        const std::string wanted = was.IsEmpty() ? from.GetName() : was.GetName();
        const TfToken name = freeName(wanted, [&](const std::string& each) {
            return names.count(each) > 0 || usdStage->GetPrimAtPath(parent.AppendChild(TfToken(each)));
        });
        names.insert(name.GetString());
        items.push_back({from, passingPath(items.size()), parent.AppendChild(name), root});
    };
    for (size_t i = 0; i < snapshot.roots.size(); ++i) add(snapshot.roots[i], snapshot.sourcePaths[i], true);
    // What isn't copied, and the path that stands for it. Back in the stage it was taken
    // from, a class, an internal reference's target and a material are still where they
    // were: the copy uses those, as a duplicate would.
    struct Left {
        SdfPath from;  // in the snapshot
        SdfPath to;    // in the source
        bool there = false;
    };
    std::vector<Left> left;
    const bool home = !snapshot.source.empty() && usdStage->GetRootLayer()->GetIdentifier() == snapshot.source;
    const auto there = [&](const SdfPath& source) { return home && !source.IsEmpty() && usdStage->GetPrimAtPath(source); };
    for (size_t i = 0; i < snapshot.companions.size(); ++i) {
        if (there(snapshot.companionSources[i])) {
            left.push_back({snapshot.companions[i], snapshot.companionSources[i], true});
        } else {
            add(snapshot.companions[i], snapshot.companionSources[i], false);
        }
    }
    for (size_t i = 0; i < snapshot.materials.size(); ++i) {
        const bool stays = there(snapshot.materialSources[i]);
        if (stays || !options.copyMaterials) {
            if (!snapshot.materialSources[i].IsEmpty()) left.push_back({snapshot.materials[i], snapshot.materialSources[i], stays});
        } else {
            add(snapshot.materials[i], snapshot.materialSources[i], false);
        }
    }

    // Through the passing names, where a path into the copy can't be taken for one of the
    // stage's, then to the paths they get.
    const SdfLayerRefPtr first = scratchLayer();
    std::vector<SdfPath> passing;
    for (const Item& item : items) {
        if (!SdfCopySpec(snapshot.layer, item.from, first, item.passing)) {
            result.error = tr("Couldn't read %1 from what was copied").arg(qs(item.from.GetString()));
            return result;
        }
        passing.push_back(item.passing);
    }
    std::set<SdfPath> kept;
    visitPaths(first, passing, [&](PathUse, const SdfPath& written) -> std::optional<SdfPath> {
        if (isPassing(written)) return written;
        for (const Item& item : items) {
            if (written.HasPrefix(item.from)) return written.ReplacePrefix(item.from, item.passing);
        }
        // Outside the copy: what was left behind is where it was in the source.
        SdfPath outside = written;
        for (const Left& each : left) {
            if (!written.HasPrefix(each.from)) continue;
            outside = written.ReplacePrefix(each.from, each.to);
            if (each.there) return outside;
        }
        if (options.outside == Outside::Clear) return std::nullopt;
        kept.insert(outside.GetPrimPath());
        return outside;
    });

    const SdfLayerRefPtr second = scratchLayer();
    std::vector<SdfPath> made;
    std::map<SdfPath, SdfPath> toOf;
    for (const Item& item : items) {
        if (!parent.IsAbsoluteRootPath()) SdfCreatePrimInLayer(second, parent);
        if (!SdfCopySpec(first, item.passing, second, item.to)) {
            result.error = tr("Couldn't copy %1").arg(qs(item.from.GetString()));
            return result;
        }
        made.push_back(item.to);
        toOf[item.passing] = item.to;
    }
    visitPaths(second, made, [&](PathUse, const SdfPath& written) -> std::optional<SdfPath> {
        if (!isPassing(written)) return written;
        const auto found = toOf.find(topPrim(written));
        if (found == toOf.end()) return std::nullopt;
        return written.ReplacePrefix(found->first, found->second);
    });

    const UsdEditTarget target = usdStage->GetEditTarget();
    const SdfLayerHandle layer = target.GetLayer();
    {
        const ArResolverContextBinder binder(usdStage->GetPathResolverContext());
        if (options.checkArcs) {
            for (const std::string& file : arcFiles(second, made)) {
                const bool missed =
                    std::find(snapshot.missingFiles.begin(), snapshot.missingFiles.end(), file) != snapshot.missingFiles.end();
                if (missed || findsLayer(file)) continue;
                result.error = tr("This stage can't find %1, which the copy references. Copy it flattened instead.").arg(qs(file));
                return result;
            }
        }
        UsdUtilsModifyAssetPaths(second, [&layer](const std::string& path) { return assetPathIn(layer, path); });
    }
    const double frames = usdStage->GetTimeCodesPerSecond();
    const double rate = snapshot.timeCodesPerSecond > 0 && frames > 0 ? frames / snapshot.timeCodesPerSecond : 1.0;
    const SdfLayerOffset toLayer = target.GetMapFunction().GetTimeOffset().GetInverse();
    if (std::abs(rate - 1.0) > 1e-9 || !toLayer.IsIdentity()) retime(second, made, rate, toLayer);

    const GfMatrix4d units = options.fixUnits
                                 ? mesh_import::correction(snapshot.upAxis, snapshot.metersPerUnit, UsdGeomGetStageUpAxis(usdStage),
                                                           UsdGeomGetStageMetersPerUnit(usdStage))
                                 : GfMatrix4d(1.0);
    const UsdTimeCode time = stage->timeCode();
    const bool parentAnimated = animatedFrom(usdStage->GetPrimAtPath(parent));

    QString description = options.description;
    if (description.isEmpty()) {
        description = count == 1 ? tr("Paste %1").arg(qs(items.front().to.GetName())) : tr("Paste %1 Prims").arg(count);
    }
    std::vector<QString> notes;
    const bool done = undo.apply(stage, description, [&]() {
        for (const Item& item : items) {
            const SdfPath spec = target.MapToSpecPath(item.to);
            const SdfPath above = spec.GetParentPath();
            if (spec.IsEmpty() || (!above.IsAbsoluteRootPath() && !SdfCreatePrimInLayer(layer, above)) ||
                !SdfCopySpec(second, item.to, layer, spec)) {
                return false;
            }
        }
        // Where each lands (docs/in-progress/CROSS_STAGE.md §8.1): one matrix after its own
        // transform.
        bool haveOrigin = false;
        GfVec3d origin(0.0);
        UsdGeomXformCache transforms(time);
        for (size_t i = 0; i < items.size(); ++i) {
            if (!items[i].root) continue;
            const UsdPrim prim = usdStage->GetPrimAtPath(items[i].to);
            const UsdGeomXformable xformable(prim);
            GfMatrix4d local(1.0);
            bool resets = false;
            if (xformable) xformable.GetLocalTransformation(&local, &resets, time);
            if (resets) continue;  // its parents don't reach it
            GfMatrix4d after = units;
            if (options.place == Place::World) {
                after = snapshot.parentToWorld[i] * units * transforms.GetParentToWorldTransform(prim).GetInverse();
            } else if (options.place == Place::Origin) {
                // The first one's place is the origin; the others keep their places from it.
                if (!haveOrigin && xformable) {
                    origin = local.ExtractTranslation();
                    haveOrigin = true;
                }
                GfMatrix4d back(1.0);
                back.SetTranslate(-origin);
                after = back * units;
            }
            if (GfIsClose(after, GfMatrix4d(1.0), 1e-9)) continue;
            if (!xformable) {
                notes.push_back(tr("%1 has no transform of its own, so it couldn't be placed").arg(qs(items[i].to.GetString())));
                continue;
            }
            const bool animated = xformable.TransformMightBeTimeVarying() ||
                                  (options.place == Place::World && (snapshot.parentAnimated[i] || parentAnimated));
            if (!animated) {
                if (!XformStack(prim).setLocalTransform(local * after)) return false;
                continue;
            }
            // Animated: its ops stay, and one op ahead of them holds the matrix, as it is
            // at the frame shown.
            bool resetsStack = false;
            std::vector<UsdGeomXformOp> ops = xformable.GetOrderedXformOps(&resetsStack);
            const TfToken suffix = XformStack(prim).uniqueSuffix(UsdGeomXformOp::TypeTransform, TfToken("placement"));
            UsdGeomXformOp op = xformable.AddTransformOp(UsdGeomXformOp::PrecisionDouble, suffix);
            if (!op || !op.Set(after)) return false;
            ops.insert(ops.begin(), op);
            if (!xformable.SetXformOpOrder(ops, resetsStack)) return false;
            notes.push_back(tr("%1 is animated, or a parent is: it is placed for frame %2")
                                .arg(qs(items[i].to.GetString()))
                                .arg(time.IsDefault() ? 0.0 : time.GetValue()));
        }
        return true;
    });
    if (!done) {
        result.error = tr("The edit target couldn't take the prims");
        return result;
    }
    for (const QString& note : notes) USDCC_LOG_INFO("usdcc.stage", "{}", note.toStdString());
    result.notes = notes;
    for (const Item& item : items) {
        (item.root ? result.prims : result.companions).push_back(item.to);
        if (item.root) stage->primCreated(item.to);
    }
    result.outside.assign(kept.begin(), kept.end());
    return result;
}

}  // namespace usdcc::usd::prim_copy
