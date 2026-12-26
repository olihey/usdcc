#include "usdcc/usd/variant_flatten.h"

#include "usdcc/core/qt_text.h"

#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/listOp.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stagePopulationMask.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdUtils/dependencies.h>

#include <QObject>

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd::variant_flatten {

namespace {

using usdcc::core::qs;
using PathSet = std::unordered_set<SdfPath, SdfPath::Hash>;

// The prims UsdStage::Flatten() writes for the prototypes of instances.
const char* const kPrototypePrefix = "Flattened_Prototype_";

// A field that lists a spec's children, which SdfCopySpec() copies by its own rules.
bool isChildrenField(const TfToken& field) {
    return field == SdfChildrenKeys->PrimChildren || field == SdfChildrenKeys->PropertyChildren ||
           field == SdfChildrenKeys->VariantSetChildren || field == SdfChildrenKeys->VariantChildren ||
           field == SdfChildrenKeys->ConnectionChildren || field == SdfChildrenKeys->RelationshipTargetChildren ||
           field == SdfChildrenKeys->MapperChildren || field == SdfChildrenKeys->MapperArgChildren ||
           field == SdfChildrenKeys->ExpressionChildren;
}

// What makes a property spec one: it can't be written without them.
bool isPropertyKind(const TfToken& field) {
    return field == SdfFieldKeys->TypeName || field == SdfFieldKeys->Variability || field == SdfFieldKeys->Custom;
}

bool hasVariants(const UsdPrim& prim) {
    for (const std::string& name : prim.GetVariantSets().GetNames()) {
        if (!prim.GetVariantSet(name).GetVariantNames().empty()) return true;
    }
    return false;
}

// The prims below `root` that have variant sets, none of them below another. What is
// inside an instance isn't looked at.
std::vector<SdfPath> variantPrimsBelow(const UsdPrim& root) {
    std::vector<SdfPath> paths;
    if (!root) return paths;
    UsdPrimRange range(root, UsdPrimAllPrimsPredicate);
    for (auto it = range.begin(); it != range.end(); ++it) {
        if (*it == root || !hasVariants(*it)) continue;
        paths.push_back(it->GetPath());
        it.PruneChildren();
    }
    return paths;
}

// The same prim composed once per variant of a set, each in a layer of its own: what is
// the same in all of them, and what isn't.
struct Shared {
    const std::vector<SdfLayerRefPtr>& layers;
    SdfPath root;
    std::unordered_map<SdfPath, bool, SdfPath::Hash> everywhere;

    bool sameField(const SdfPath& path, const TfToken& field) const {
        const VtValue first = layers.front()->GetField(path, field);
        for (size_t i = 1; i < layers.size(); ++i) {
            if (layers[i]->GetField(path, field) != first) return false;
        }
        return true;
    }

    // Whether the spec at `path` is one that the prim itself can hold: there in every
    // variant, as the same kind of thing.
    bool inAll(const SdfPath& path) {
        if (path == root) return true;
        if (const auto known = everywhere.find(path); known != everywhere.end()) return known->second;
        bool yes = inAll(path.GetParentPath());
        const SdfSpecType type = layers.front()->GetSpecType(path);
        yes = yes && type != SdfSpecTypeUnknown;
        for (size_t i = 1; yes && i < layers.size(); ++i) yes = layers[i]->GetSpecType(path) == type;
        if (yes && (type == SdfSpecTypeAttribute || type == SdfSpecTypeRelationship)) {
            yes = sameField(path, SdfFieldKeys->TypeName) && sameField(path, SdfFieldKeys->Variability) &&
                  sameField(path, SdfFieldKeys->Custom);
        }
        everywhere[path] = yes;
        return yes;
    }

    // Whether every variant says the same in `field`. An attribute's default and its time
    // samples are one value: a default in the prim would hide a variant's samples.
    bool same(const SdfPath& path, const TfToken& field) const {
        if (field == SdfFieldKeys->Default || field == SdfFieldKeys->TimeSamples || field == SdfFieldKeys->Spline) {
            return sameField(path, SdfFieldKeys->Default) && sameField(path, SdfFieldKeys->TimeSamples) &&
                   sameField(path, SdfFieldKeys->Spline);
        }
        return sameField(path, field);
    }

    bool common(const SdfPath& path, const TfToken& field) { return inAll(path) && same(path, field); }

    // The variant selections written at `path` that every variant has.
    SdfVariantSelectionMap commonSelections(const SdfPath& path) {
        SdfVariantSelectionMap both;
        if (!inAll(path) || !layers.front()->HasField(path, SdfFieldKeys->VariantSelection, &both)) return {};
        for (size_t i = 1; i < layers.size() && !both.empty(); ++i) {
            SdfVariantSelectionMap other;
            layers[i]->HasField(path, SdfFieldKeys->VariantSelection, &other);
            for (auto it = both.begin(); it != both.end();) {
                const auto found = other.find(it->first);
                it = found != other.end() && found->second == it->second ? std::next(it) : both.erase(it);
            }
        }
        return both;
    }

    // Those `layer` has at `path` beyond them.
    SdfVariantSelectionMap ownSelections(const SdfLayerHandle& layer, const SdfPath& path) {
        SdfVariantSelectionMap own;
        layer->HasField(path, SdfFieldKeys->VariantSelection, &own);
        for (const auto& [set, variant] : commonSelections(path)) own.erase(set);
        return own;
    }

    // Whether a property's targets or connections are the same in every variant: its
    // target specs go where its list does.
    bool commonTargets(const SdfPath& property) {
        return common(property, SdfFieldKeys->TargetPaths) && common(property, SdfFieldKeys->ConnectionPaths);
    }

    // The children of the prim at `path` as `layer` has them in every variant of the sets
    // inside it: the order written for them, or the children it holds.
    static std::vector<TfToken> childrenOf(const SdfLayerRefPtr& layer, const SdfPath& path) {
        std::vector<TfToken> names;
        if (!layer->HasField(path, SdfFieldKeys->PrimOrder, &names)) layer->HasField(path, SdfChildrenKeys->PrimChildren, &names);
        return names;
    }

    // The order of the children of each prim whose children differ between the variants,
    // or one of whose children a variant holds (`held`): an order that is right for every
    // variant. A variant's children are composed before those the prim itself holds, so
    // without it they come first.
    std::map<SdfPath, std::vector<TfToken>> childOrders(const PathSet& held) {
        std::map<SdfPath, std::vector<TfToken>> orders;
        std::vector<SdfPath> prims;
        layers.front()->Traverse(root, [&](const SdfPath& path) {
            if (path.IsPrimOrPrimVariantSelectionPath() && layers.front()->GetSpecType(path) != SdfSpecTypeVariantSet) prims.push_back(path);
        });
        for (const SdfPath& path : prims) {
            if (!inAll(path)) continue;
            std::vector<TfToken> merged = childrenOf(layers.front(), path);
            // An order written for the sets inside holds for this one too, and a variant
            // that holds a child of the prim needs one.
            bool differs = held.count(path) > 0 || layers.front()->HasField(path, SdfFieldKeys->PrimOrder);
            for (size_t i = 1; i < layers.size(); ++i) {
                const std::vector<TfToken> names = childrenOf(layers[i], path);
                differs = differs || layers[i]->HasField(path, SdfFieldKeys->PrimOrder);
                if (names == merged) continue;
                differs = true;
                // Each name the others don't have goes behind the one it follows here.
                auto after = merged.begin();
                for (const TfToken& name : names) {
                    const auto found = std::find(merged.begin(), merged.end(), name);
                    after = found != merged.end() ? found + 1 : merged.insert(after, name) + 1;
                }
            }
            if (differs && merged.size() > 1) orders[path] = merged;
        }
        return orders;
    }

    // The specs of `layer` that say something its variant alone says, and everything
    // above them up to the root.
    PathSet changedIn(const SdfLayerRefPtr& layer) {
        PathSet changed;
        layer->Traverse(root, [&](const SdfPath& path) {
            bool own = !inAll(path);
            if (!own) {
                for (const TfToken& field : layer->ListFields(path)) {
                    if (isChildrenField(field) || field == SdfFieldKeys->PrimOrder) continue;
                    if (field == SdfFieldKeys->VariantSelection ? ownSelections(layer, path).empty() : same(path, field)) continue;
                    own = true;
                    break;
                }
            }
            if (!own) return;
            for (SdfPath up = path; changed.insert(up).second && up != root; up = up.GetParentPath()) {
            }
        });
        return changed;
    }
};

// For SdfCopySpec(): the children of `parent` listed in `field` that `keep` takes, by the
// path of each. False when none is left.
bool keptChildren(const TfToken& field, const SdfLayerHandle& layer, const SdfPath& parent,
                  const std::function<bool(const SdfPath&)>& keep, std::optional<VtValue>* source, std::optional<VtValue>* target) {
    const VtValue value = layer->GetField(parent, field);
    if (value.IsHolding<std::vector<TfToken>>()) {
        std::vector<TfToken> kept;
        for (const TfToken& name : value.UncheckedGet<std::vector<TfToken>>()) {
            SdfPath child;
            if (field == SdfChildrenKeys->PrimChildren) {
                child = parent.AppendChild(name);
            } else if (field == SdfChildrenKeys->PropertyChildren) {
                child = parent.AppendProperty(name);
            } else if (field == SdfChildrenKeys->VariantSetChildren) {
                child = parent.AppendVariantSelection(name.GetString(), std::string());
            } else if (field == SdfChildrenKeys->VariantChildren) {
                child = parent.GetParentPath().AppendVariantSelection(parent.GetVariantSelection().first, name.GetString());
            } else {
                kept.push_back(name);
                continue;
            }
            if (keep(child)) kept.push_back(name);
        }
        if (kept.empty()) return false;
        *source = VtValue(kept);
        *target = VtValue(kept);
        return true;
    }
    if (value.IsHolding<std::vector<SdfPath>>()) {
        std::vector<SdfPath> kept;
        for (const SdfPath& path : value.UncheckedGet<std::vector<SdfPath>>()) {
            if (keep(parent.AppendTarget(path))) kept.push_back(path);
        }
        if (kept.empty()) return false;
        *source = VtValue(kept);
        *target = VtValue(kept);
        return true;
    }
    return true;
}

// Every prim and variant that holds variant sets names them: a set that isn't named
// isn't composed. In the order the prim had them where it is known.
void nameVariantSets(const SdfLayerRefPtr& layer, const std::map<SdfPath, std::vector<std::string>>& order) {
    std::vector<SdfPath> owners;
    layer->Traverse(SdfPath::AbsoluteRootPath(), [&](const SdfPath& path) {
        if (layer->HasField(path, SdfChildrenKeys->VariantSetChildren)) owners.push_back(path);
    });
    for (const SdfPath& path : owners) {
        std::vector<std::string> held;
        for (const TfToken& name : layer->GetFieldAs<std::vector<TfToken>>(path, SdfChildrenKeys->VariantSetChildren)) {
            held.push_back(name.GetString());
        }
        std::vector<std::string> names;
        if (const auto known = order.find(path); known != order.end()) {
            for (const std::string& name : known->second) {
                if (std::find(held.begin(), held.end(), name) != held.end()) names.push_back(name);
            }
        }
        for (const std::string& name : held) {
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
        SdfStringListOp op;
        op.SetPrependedItems(names);
        layer->SetField(path, SdfFieldKeys->VariantSetNames, VtValue(op));
    }
}

// The prototypes that the specs at and below `root` reference.
void prototypesUsedBelow(const SdfLayerRefPtr& layer, const SdfPath& root, std::set<TfToken>* used) {
    layer->Traverse(root, [&](const SdfPath& path) {
        SdfReferenceListOp op;
        if (!layer->HasField(path, SdfFieldKeys->References, &op)) return;
        std::vector<SdfReference> items;
        op.ApplyOperations(&items);
        for (const SdfReference& item : items) {
            const SdfPath target = item.GetPrimPath();
            if (!item.GetAssetPath().empty() || !target.IsRootPrimPath()) continue;
            if (TfStringStartsWith(target.GetName(), kPrototypePrefix)) used->insert(target.GetNameToken());
        }
    });
}

// Removes the prototypes that no instance references any more: those of the instances
// that became plain prims.
void dropUnusedPrototypes(const SdfLayerRefPtr& layer) {
    std::vector<SdfPrimSpecHandle> prototypes;
    std::set<TfToken> used;
    for (const SdfPrimSpecHandle& prim : layer->GetRootPrims()) {
        if (TfStringStartsWith(prim->GetName(), kPrototypePrefix)) {
            prototypes.push_back(prim);
        } else {
            prototypesUsedBelow(layer, prim->GetPath(), &used);
        }
    }
    // A prototype can hold instances of another.
    std::set<TfToken> looked;
    for (bool more = true; more;) {
        more = false;
        for (const SdfPrimSpecHandle& prototype : prototypes) {
            if (!used.count(prototype->GetNameToken()) || !looked.insert(prototype->GetNameToken()).second) continue;
            prototypesUsedBelow(layer, prototype->GetPath(), &used);
            more = true;
        }
    }
    for (const SdfPrimSpecHandle& prototype : prototypes) {
        if (!used.count(prototype->GetNameToken())) layer->GetPseudoRoot()->RemoveNameChild(prototype);
    }
}

struct Run {
    UsdStageRefPtr source;
    Options options;
    Flattened* out = nullptr;
    int total = 0;
    PathSet plain;
    std::map<SdfPath, std::vector<std::string>> order;
    std::set<std::pair<SdfPath, std::string>> kept;
    std::set<std::pair<SdfPath, std::string>> baked;
    std::set<std::pair<SdfPath, std::string>> unselected;

    void count() const {
        out->variantSets = int(kept.size());
        out->plainInstances = int(plain.size());
        out->bakedSets = int(baked.size());
        out->unselectedSets = int(unselected.size());
    }

    SdfLayerRefPtr fail(const QString& why) {
        if (out->error.isEmpty()) out->error = why;
        return nullptr;
    }

    // A stage of the source's layers that holds `mask` alone, with a session layer of its
    // own that starts as `baseSession`: what is selected in it changes nothing else.
    UsdStageRefPtr open(const SdfPath& mask, const SdfLayerHandle& baseSession, SdfLayerRefPtr* session) const {
        *session = SdfLayer::CreateAnonymous("flatten-session.usda");
        if (baseSession) (*session)->TransferContent(baseSession);
        const UsdStageRefPtr stage = UsdStage::OpenMasked(source->GetRootLayer(), *session, source->GetPathResolverContext(),
                                                          UsdStagePopulationMask({mask}), UsdStage::LoadAll);
        if (!stage) return nullptr;
        stage->SetLoadRules(source->GetLoadRules());
        const std::vector<std::string>& muted = source->GetMutedLayers();
        if (!muted.empty()) stage->MuteAndUnmuteLayers(muted, {});
        return stage;
    }

    // Makes every instance at and below `root` a plain prim, those inside them too: a
    // flattened instance references a prototype beside the prim, which doesn't come along.
    void makePlain(const UsdStageRefPtr& stage, const SdfLayerRefPtr& session, const SdfPath& root) {
        for (;;) {
            std::vector<SdfPath> instances;
            const UsdPrim prim = stage->GetPrimAtPath(root);
            if (!prim) return;
            for (const UsdPrim& each : UsdPrimRange(prim, UsdPrimAllPrimsPredicate)) {
                if (each.IsInstance()) instances.push_back(each.GetPath());
            }
            if (instances.empty()) return;
            const SdfChangeBlock block;
            for (const SdfPath& path : instances) {
                if (const SdfPrimSpecHandle spec = SdfCreatePrimInLayer(session, path)) spec->SetInstanceable(false);
                plain.insert(path);
            }
        }
    }

    static void select(const SdfLayerRefPtr& session, const SdfPath& path, const std::string& set, const std::string& variant) {
        const SdfPrimSpecHandle spec = SdfCreatePrimInLayer(session, path);
        if (!spec) return;
        if (variant.empty()) {
            spec->BlockVariantSelection(set);
        } else {
            spec->SetVariantSelection(set, variant);
        }
    }

    // The prim at `path` with its variant sets and those below it kept, composed on a
    // stage of its own.
    SdfLayerRefPtr expandPrim(const SdfPath& path, const SdfLayerHandle& baseSession) {
        SdfLayerRefPtr session;
        const UsdStageRefPtr stage = open(path, baseSession, &session);
        if (!stage || !stage->GetPrimAtPath(path)) return fail(QObject::tr("%1 couldn't be composed on its own").arg(qs(path.GetString())));
        return expandIn(stage, session, path, {});
    }

    // The prim at `path` as `stage` has it now, its sets in `fixed` at their selection and
    // every other one kept.
    SdfLayerRefPtr expandIn(const UsdStageRefPtr& stage, const SdfLayerRefPtr& session, const SdfPath& path, std::set<std::string> fixed) {
        const UsdPrim prim = stage->GetPrimAtPath(path);
        if (!prim) return fail(QObject::tr("%1 isn't there in one of its variants").arg(qs(path.GetString())));
        std::string set;
        std::vector<std::string> names;
        if (options.keepVariants) {
            const std::vector<std::string> all = prim.GetVariantSets().GetNames();
            if (!order.count(path)) order[path] = all;
            for (const std::string& name : all) {
                if (fixed.count(name)) continue;
                names = prim.GetVariantSet(name).GetVariantNames();
                if (names.empty()) continue;
                if (total + int(names.size()) > options.maxCompositions) {
                    baked.insert({path, name});
                    continue;
                }
                set = name;
                break;
            }
        }
        if (set.empty()) {
            makePlain(stage, session, path);
            const SdfLayerRefPtr flat = stage->Flatten(/*addSourceFileComment=*/false);
            if (!flat || !flat->HasSpec(path)) return fail(QObject::tr("%1 couldn't be flattened").arg(qs(path.GetString())));
            if (!options.keepVariants) return flat;
            for (const SdfPath& below : variantPrimsBelow(stage->GetPrimAtPath(path))) {
                const SdfLayerRefPtr inner = expandPrim(below, session);
                if (!inner) return nullptr;
                if (!SdfCopySpec(inner, below, flat, below)) return fail(QObject::tr("%1 couldn't be written").arg(qs(below.GetString())));
            }
            return flat;
        }

        // Once per variant, and once with none where none is selected: the prim itself
        // then holds nothing that isn't there with none.
        const std::string selection = prim.GetVariantSet(set).GetVariantSelection();
        std::vector<std::string> candidates = names;
        if (std::find(names.begin(), names.end(), selection) == names.end()) {
            candidates.emplace_back();
            unselected.insert({path, set});
        }
        total += int(candidates.size());
        fixed.insert(set);
        std::vector<std::pair<std::string, SdfLayerRefPtr>> variants;
        for (const std::string& variant : candidates) {
            if (options.progress && !options.progress(out->compositions, total)) {
                out->cancelled = true;
                return nullptr;
            }
            select(session, path, set, variant);
            const SdfLayerRefPtr layer = expandIn(stage, session, path, fixed);
            if (!layer) return nullptr;
            ++out->compositions;
            variants.emplace_back(variant, layer);
        }
        // Back to what it was, now said in the session layer: nothing that follows moves it.
        select(session, path, set, selection);
        kept.insert({path, set});
        return split(path, set, selection, variants);
    }

    // `variants` of the set `set` of the prim at `root` as one prim: what they share in
    // the prim, what each has of its own in its variant.
    SdfLayerRefPtr split(const SdfPath& root, const std::string& set, const std::string& selection,
                         const std::vector<std::pair<std::string, SdfLayerRefPtr>>& variants) {
        std::vector<SdfLayerRefPtr> layers;
        for (const auto& [name, layer] : variants) layers.push_back(layer);
        Shared shared{layers, root, {}};
        const SdfLayerRefPtr result = SdfLayer::CreateAnonymous("flattened.usda");
        if (!root.IsRootPrimPath()) SdfCreatePrimInLayer(result, root.GetParentPath());

        const auto commonValue = [&shared](SdfSpecType, const TfToken& field, const SdfLayerHandle&, const SdfPath& path, bool inSource,
                                           const SdfLayerHandle&, const SdfPath&, bool, std::optional<VtValue>* value) {
            if (!inSource || field == SdfFieldKeys->PrimOrder) return false;
            if (field != SdfFieldKeys->VariantSelection) return shared.common(path, field);
            const SdfVariantSelectionMap selections = shared.commonSelections(path);
            if (selections.empty()) return false;
            *value = VtValue(selections);
            return true;
        };
        const auto commonChildren = [&shared](const TfToken& field, const SdfLayerHandle& layer, const SdfPath& path, bool inSource,
                                              const SdfLayerHandle&, const SdfPath&, bool, std::optional<VtValue>* sourceNames,
                                              std::optional<VtValue>* targetNames) {
            if (!inSource) return false;
            return keptChildren(
                field, layer, path,
                [&shared](const SdfPath& child) { return child.IsTargetPath() ? shared.commonTargets(child.GetParentPath()) : shared.inAll(child); },
                sourceNames, targetNames);
        };
        if (!SdfCopySpec(layers.front(), root, result, root, commonValue, commonChildren)) {
            return fail(QObject::tr("%1 couldn't be written").arg(qs(root.GetString())));
        }

        PathSet held;
        for (const auto& [name, layer] : variants) {
            if (name.empty()) continue;
            const PathSet changed = shared.changedIn(layer);
            for (const SdfPath& path : changed) {
                if (path != root && path.IsPrimPath()) held.insert(path.GetParentPath());
            }
            const SdfPath variant = root.AppendVariantSelection(set, name);
            if (!SdfCreatePrimInLayer(result, variant)) return fail(QObject::tr("The variant %1 couldn't be written").arg(qs(name)));
            if (changed.empty()) continue;
            const auto ownValue = [&shared](SdfSpecType type, const TfToken& field, const SdfLayerHandle& from, const SdfPath& path,
                                            bool inSource, const SdfLayerHandle&, const SdfPath&, bool, std::optional<VtValue>* value) {
                if (!inSource || field == SdfFieldKeys->PrimOrder) return false;
                if (field == SdfFieldKeys->VariantSelection) {
                    const SdfVariantSelectionMap selections = shared.ownSelections(from, path);
                    if (selections.empty()) return false;
                    *value = VtValue(selections);
                    return true;
                }
                if (!shared.common(path, field)) return true;
                return (type == SdfSpecTypeAttribute || type == SdfSpecTypeRelationship) && isPropertyKind(field);
            };
            const auto ownChildren = [&shared, &changed](const TfToken& field, const SdfLayerHandle& from, const SdfPath& path, bool inSource,
                                                         const SdfLayerHandle&, const SdfPath&, bool, std::optional<VtValue>* sourceNames,
                                                         std::optional<VtValue>* targetNames) {
                if (!inSource) return false;
                return keptChildren(
                    field, from, path,
                    [&shared, &changed](const SdfPath& child) {
                        return child.IsTargetPath() ? !shared.commonTargets(child.GetParentPath()) : changed.count(child) > 0;
                    },
                    sourceNames, targetNames);
            };
            if (!SdfCopySpec(layer, root, result, variant, ownValue, ownChildren)) {
                return fail(QObject::tr("The variant %1 couldn't be written").arg(qs(name)));
            }
        }
        for (const auto& [path, names] : shared.childOrders(held)) result->SetField(path, SdfFieldKeys->PrimOrder, VtValue(names));
        if (!selection.empty()) {
            if (const SdfPrimSpecHandle prim = result->GetPrimAtPath(root)) prim->SetVariantSelection(set, selection);
        }
        return result;
    }
};

}  // namespace

Flattened flattenStage(const UsdStageRefPtr& stage, const Options& options) {
    Flattened out;
    if (!stage) {
        out.error = QObject::tr("There is no stage");
        return out;
    }
    Run run{stage, options, &out, 0, {}, {}, {}, {}, {}};
    const SdfLayerRefPtr flat = stage->Flatten(/*addSourceFileComment=*/false);
    if (!flat) {
        out.error = QObject::tr("The stage couldn't be flattened");
        return out;
    }
    if (options.keepVariants) {
        for (const SdfPath& path : variantPrimsBelow(stage->GetPseudoRoot())) {
            const SdfLayerRefPtr prim = run.expandPrim(path, stage->GetSessionLayer());
            if (!prim) return out;
            if (!SdfCopySpec(prim, path, flat, path)) {
                out.error = QObject::tr("%1 couldn't be written").arg(qs(path.GetString()));
                return out;
            }
        }
        dropUnusedPrototypes(flat);
        nameVariantSets(flat, run.order);
    }
    run.count();
    out.layer = flat;
    return out;
}

Flattened flattenPrim(const UsdStageRefPtr& stage, const SdfPath& path, const Options& options) {
    Flattened out;
    if (!stage || !stage->GetPrimAtPath(path)) {
        out.error = QObject::tr("There is no prim at %1").arg(qs(path.GetString()));
        return out;
    }
    Run run{stage, options, &out, 0, {}, {}, {}, {}, {}};
    const SdfLayerRefPtr prim = run.expandPrim(path, stage->GetSessionLayer());
    if (!prim) return out;
    nameVariantSets(prim, run.order);
    run.count();
    out.layer = prim;
    return out;
}

void writeAssetPathsFor(const SdfLayerRefPtr& layer, const QString& folder) {
    if (!layer || folder.isEmpty()) return;
    namespace fs = std::filesystem;
    const fs::path base = fs::path(folder.toStdString()).lexically_normal();
    UsdUtilsModifyAssetPaths(layer, [&base](const std::string& path) -> std::string {
        if (path.empty()) return path;
        std::string file;
        SdfLayer::FileFormatArguments arguments;
        SdfLayer::SplitIdentifier(path, &file, &arguments);
        // A server's file has no place beside the folder.
        if (file.find("://") != std::string::npos || !fs::path(file).is_absolute()) return path;
        const fs::path relative = fs::path(file).lexically_normal().lexically_relative(base);
        if (relative.empty() || relative.is_absolute()) return path;
        std::string text = relative.generic_string();
        if (!TfStringStartsWith(text, "..")) text = "./" + text;
        return arguments.empty() ? text : SdfLayer::CreateIdentifier(text, arguments);
    });
}

}  // namespace usdcc::usd::variant_flatten
