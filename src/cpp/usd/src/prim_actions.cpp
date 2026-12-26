#include "usdcc/usd/prim_actions.h"

#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/usd/applied_schemas.h"
#include "usdcc/usd/share/live_layers.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/xform_stack.h"

#include <pxr/base/tf/errorMark.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/variantSetSpec.h>
#include <pxr/usd/sdf/variantSpec.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/editTarget.h>
#include <pxr/usd/usd/inherits.h>
#include <pxr/usd/usd/namespaceEditor.h>
#include <pxr/usd/usd/payloads.h>
#include <pxr/usd/usd/references.h>
#include <pxr/usd/usd/specializes.h>
#include <pxr/usd/pcp/layerStack.h>
#include <pxr/usd/pcp/node.h>
#include <pxr/usd/pcp/primIndex.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/primCompositionQuery.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/schemaRegistry.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/stageLoadRules.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdShade/connectableAPI.h>

#include <QCoreApplication>
#include <QStringList>
#include <QUndoCommand>
#include <QUndoStack>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace usdcc::usd::prim_actions {

namespace {
USDCC_DECLARE_TR_FUNCTION("usdcc::usd::prim_actions")

using usdcc::core::qs;

// "Deactivate Chair", or "Deactivate 3 Prims".
QString describe(const QString& verb, const std::vector<PXR_NS::SdfPath>& paths) {
    if (paths.size() == 1) return QStringLiteral("%1 %2").arg(verb, qs(paths.front().GetName()));
    return tr("%1 %2 Prims").arg(verb).arg(paths.size());
}

// The prims at `paths` that can be edited.
std::vector<PXR_NS::UsdPrim> editablePrims(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths) {
    std::vector<PXR_NS::UsdPrim> prims;
    for (const PXR_NS::SdfPath& path : paths) {
        const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
        if (prim && isEditable(prim)) prims.push_back(prim);
    }
    return prims;
}

// Load and unload change the stage's load rules, not a layer: this undo step
// puts the rules back as they were.
class LoadRulesCommand : public UndoStep {
public:
    LoadRulesCommand(PXR_NS::UsdStageRefPtr stage, const QString& description,
                     std::function<void(const PXR_NS::UsdStageRefPtr&)> change)
        : UndoStep(description),
          m_stage(std::move(stage)),
          m_change(std::move(change)),
          m_before(m_stage->GetLoadRules()) {}

protected:
    void redoStep() override {
        if (m_change) {
            m_change(m_stage);  // the first time: the load or unload itself
            m_change = nullptr;
            m_after = m_stage->GetLoadRules();
        } else {
            m_stage->SetLoadRules(m_after);
        }
    }

    void undoStep() override { m_stage->SetLoadRules(m_before); }

private:
    PXR_NS::UsdStageRefPtr m_stage;
    std::function<void(const PXR_NS::UsdStageRefPtr&)> m_change;
    PXR_NS::UsdStageLoadRules m_before;
    PXR_NS::UsdStageLoadRules m_after;
};

// The entry of a list op that `matches`, in whichever part of it it is;
// false when there's none.
template <typename Proxy, typename Item, typename Matches>
bool findItem(const Proxy& list, Matches matches, Item* found) {
    auto search = [&](const auto& part) {
        for (const auto& item : part) {
            if (matches(item)) {
                *found = item;
                return true;
            }
        }
        return false;
    };
    return search(list.GetExplicitItems()) || search(list.GetPrependedItems()) || search(list.GetAddedItems()) ||
           search(list.GetAppendedItems());
}

// A reference's or payload's fields as `arc` has them.
template <typename Item>
bool sameAsset(const Item& item, const ArcInfo& arc) {
    return item.GetAssetPath() == arc.assetPath && item.GetPrimPath() == arc.primPath &&
           item.GetLayerOffset() == arc.layerOffset;
}

template <typename Item>
Item withFields(Item item, const ArcInfo& changed) {
    item.SetAssetPath(changed.assetPath);
    item.SetPrimPath(changed.primPath);
    item.SetLayerOffset(changed.layerOffset);
    return item;
}

// Replaces (`changed`) or removes (null) the entry `arc` describes in the
// edit target's prim spec.
bool editArcEntry(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                  const ArcInfo* changed) {
    const PXR_NS::SdfPrimSpecHandle spec = usdStage->GetEditTarget().GetPrimSpecForScenePath(path);
    if (!spec) return false;
    switch (arc.type) {
        case ArcInfo::Type::Reference: {
            PXR_NS::SdfReferencesProxy list = spec->GetReferenceList();
            PXR_NS::SdfReference item;
            if (!findItem(list, [&](const PXR_NS::SdfReference& r) { return sameAsset(r, arc); }, &item)) return false;
            if (!changed) return list.RemoveItemEdits(item), true;
            list.ReplaceItemEdits(item, withFields(item, *changed));
            return true;
        }
        case ArcInfo::Type::Payload: {
            PXR_NS::SdfPayloadsProxy list = spec->GetPayloadList();
            PXR_NS::SdfPayload item;
            if (!findItem(list, [&](const PXR_NS::SdfPayload& p) { return sameAsset(p, arc); }, &item)) return false;
            if (!changed) return list.RemoveItemEdits(item), true;
            list.ReplaceItemEdits(item, withFields(item, *changed));
            return true;
        }
        case ArcInfo::Type::Inherit:
        case ArcInfo::Type::Specialize: {
            PXR_NS::SdfPathEditorProxy list =
                arc.type == ArcInfo::Type::Inherit ? spec->GetInheritPathList() : spec->GetSpecializesList();
            PXR_NS::SdfPath item;
            if (!findItem(list, [&](const PXR_NS::SdfPath& p) { return p == arc.primPath; }, &item)) return false;
            if (!changed) return list.RemoveItemEdits(item), true;
            if (!changed->primPath.IsAbsolutePath() || !changed->primPath.IsPrimPath()) return false;
            list.ReplaceItemEdits(item, changed->primPath);
            return true;
        }
        case ArcInfo::Type::Variant:
            return false;
    }
    return false;
}

// The parts of a list op, in the order findItem() looks through them.
enum class ListPart {
    Explicit,
    Prepended,
    Added,
    Appended
};

template <typename Proxy>
auto partOf(const Proxy& list, ListPart part) {
    switch (part) {
        case ListPart::Explicit: return list.GetExplicitItems();
        case ListPart::Prepended: return list.GetPrependedItems();
        case ListPart::Added: return list.GetAddedItems();
        case ListPart::Appended: break;
    }
    return list.GetAppendedItems();
}

// As findItem(), saying also which part holds the entry and where in it.
template <typename Proxy, typename Item, typename Matches>
bool findItemAt(const Proxy& list, Matches matches, Item* found, ListPart* part, std::size_t* index) {
    for (const ListPart each : {ListPart::Explicit, ListPart::Prepended, ListPart::Added, ListPart::Appended}) {
        const auto items = partOf(list, each);
        for (std::size_t i = 0; i < items.size(); ++i) {
            const Item item = items[i];
            if (!matches(item)) continue;
            *found = item;
            *part = each;
            *index = i;
            return true;
        }
    }
    return false;
}

// Puts `item` into `list` where the entry it replaces was in its own list: the same part,
// the same index or the end. An explicit list takes it among its explicit items, and a list
// with entries of its own isn't made explicit for it, which would drop them.
template <typename Proxy, typename Item>
void insertAt(Proxy list, ListPart part, std::size_t index, const Item& item) {
    if (list.IsExplicit()) {
        part = ListPart::Explicit;
    } else if (part == ListPart::Explicit) {
        if (list.HasKeys()) {
            part = ListPart::Prepended;
        } else {
            list.ClearEditsAndMakeExplicit();
        }
    }
    auto items = partOf(list, part);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (Item(items[i]) == item) return;  // there already
    }
    items.Insert(static_cast<int>(std::min(index, items.size())), item);
}

// An explicit list that lost its last entry still says "none", which blocks a weaker
// layer's entries as the entry did. With no weaker layer to block it would only leave
// `references = None` in the file, so it goes. Kept for an edit target outside the stage's
// own layers, where the layers it could block aren't these.
template <typename Proxy>
void dropEmptyBlock(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPrimSpecHandle& spec, Proxy list,
                    const PXR_NS::TfToken& field) {
    if (!list.IsExplicit() || list.GetExplicitItems().size() != 0) return;
    if (!usdStage->HasLocalLayer(spec->GetLayer())) return;
    for (const PXR_NS::SdfLayerHandle& layer : usdStage->GetLayerStack(/*includeSessionLayers=*/true)) {
        if (layer != spec->GetLayer() && layer->HasField(spec->GetPath(), field)) return;
    }
    list.ClearEdits();
}

// Makes the reference `arc` describes a payload, or the payload a reference, in the edit
// target's prim spec.
bool convertArcEntry(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& path, const ArcInfo& arc) {
    const PXR_NS::SdfPrimSpecHandle spec = usdStage->GetEditTarget().GetPrimSpecForScenePath(path);
    if (!spec) return false;
    ListPart part = ListPart::Prepended;
    std::size_t index = 0;
    if (arc.type == ArcInfo::Type::Reference) {
        PXR_NS::SdfReferencesProxy from = spec->GetReferenceList();
        PXR_NS::SdfReference item;
        if (!findItemAt(from, [&](const PXR_NS::SdfReference& r) { return sameAsset(r, arc); }, &item, &part, &index)) return false;
        insertAt(spec->GetPayloadList(), part, index,
                 PXR_NS::SdfPayload(item.GetAssetPath(), item.GetPrimPath(), item.GetLayerOffset()));
        from.RemoveItemEdits(item);
        dropEmptyBlock(usdStage, spec, from, PXR_NS::SdfFieldKeys->References);
        return true;
    }
    if (arc.type == ArcInfo::Type::Payload) {
        PXR_NS::SdfPayloadsProxy from = spec->GetPayloadList();
        PXR_NS::SdfPayload item;
        if (!findItemAt(from, [&](const PXR_NS::SdfPayload& p) { return sameAsset(p, arc); }, &item, &part, &index)) return false;
        insertAt(spec->GetReferenceList(), part, index,
                 PXR_NS::SdfReference(item.GetAssetPath(), item.GetPrimPath(), item.GetLayerOffset()));
        from.RemoveItemEdits(item);
        dropEmptyBlock(usdStage, spec, from, PXR_NS::SdfFieldKeys->Payload);
        return true;
    }
    return false;
}

// A selection on the prim's plain path, in the edit target's layer, whatever the
// target maps to: under a variant target USD would write it inside the variant,
// where it can't change what's selected. Empty clears it.
bool writeSelection(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& path, const std::string& set,
                    const std::string& variant) {
    const PXR_NS::UsdEditTarget target = usdStage->GetEditTarget();
    if (target.GetMapFunction().IsIdentity()) {
        PXR_NS::UsdVariantSet variantSet = usdStage->GetPrimAtPath(path).GetVariantSet(set);
        return variant.empty() ? variantSet.ClearVariantSelection() : variantSet.SetVariantSelection(variant);
    }
    const PXR_NS::SdfPrimSpecHandle spec = PXR_NS::SdfCreatePrimInLayer(target.GetLayer(), path);
    if (!spec) return false;
    spec->SetVariantSelection(set, variant);
    return true;
}

// Every layer a namespace edit can touch: this stage's and the other open stages'.
std::vector<PXR_NS::SdfLayerHandle> layersToRecord(const StageRefPtr& stage, const std::vector<StageRefPtr>& openStages) {
    std::vector<PXR_NS::SdfLayerHandle> layers;
    std::set<std::string> seen;
    auto add = [&](const PXR_NS::UsdStageRefPtr& usdStage) {
        for (const PXR_NS::SdfLayerHandle& layer : usdStage->GetUsedLayers(/*includeClipLayers=*/false)) {
            if (seen.insert(layer->GetIdentifier()).second) layers.push_back(layer);
        }
    };
    add(stage->usdStage());
    for (const StageRefPtr& other : openStages) add(other->usdStage());
    return layers;
}

// The names in a layer's child order lists that a moved prim leaves stale, which USD
// doesn't update: a rename keeps its place, and one moved away goes.
void tidyChildOrder(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& from, const PXR_NS::SdfPath& to) {
    for (const PXR_NS::SdfLayerHandle& layer : usdStage->GetLayerStack(/*includeSessionLayers=*/true)) {
        const PXR_NS::SdfPrimSpecHandle parent = layer->GetPrimAtPath(from.GetParentPath());
        if (!parent || !layer->PermissionToEdit() || !parent->HasNameChildrenOrder()) continue;
        const auto current = parent->GetNameChildrenOrder();
        std::vector<PXR_NS::TfToken> order(current.begin(), current.end());
        const auto it = std::find(order.begin(), order.end(), from.GetNameToken());
        if (it == order.end()) continue;
        if (to.GetParentPath() == from.GetParentPath()) {
            *it = to.GetNameToken();
        } else {
            order.erase(it);
        }
        if (order.empty()) {
            layer->EraseField(parent->GetPath(), PXR_NS::SdfFieldKeys->PrimOrder);
        } else {
            parent->SetNameChildrenOrder(order);
        }
    }
}

// In the edit target: the whole list, so it's plain what it means. Works over a
// weaker layer's children or a reference's, with an `over` if need be.
bool writeChildOrder(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& parent, const std::vector<PXR_NS::TfToken>& order) {
    const PXR_NS::UsdEditTarget target = usdStage->GetEditTarget();
    // Not OverridePrim(), which authors nothing where the prim exists, in a weaker layer say.
    const PXR_NS::SdfPrimSpecHandle spec = parent.IsAbsoluteRootPath() ? target.GetLayer()->GetPseudoRoot()
                                                                       : PXR_NS::SdfCreatePrimInLayer(target.GetLayer(), target.MapToSpecPath(parent));
    if (!spec) return false;
    spec->SetNameChildrenOrder(order);
    return true;
}

std::vector<PXR_NS::TfToken> childNames(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& parent) {
    std::vector<PXR_NS::TfToken> names;
    const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(parent);
    if (!prim) return names;
    for (const PXR_NS::UsdPrim& child : prim.GetFilteredChildren(PXR_NS::UsdPrimAllPrimsPredicate)) names.push_back(child.GetName());
    return names;
}

// `before`, a parent's children, with `names` taken out and put back together ahead of the
// child that was at `row`.
std::vector<PXR_NS::TfToken> orderWith(const std::vector<PXR_NS::TfToken>& before, const std::vector<PXR_NS::TfToken>& names, int row) {
    std::vector<PXR_NS::TfToken> staying;
    std::size_t insertAt = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (std::find(names.begin(), names.end(), before[i]) != names.end()) continue;
        staying.push_back(before[i]);
        if (int(i) < row) insertAt = staying.size();
    }
    staying.insert(staying.begin() + std::ptrdiff_t(insertAt), names.begin(), names.end());
    return staying;
}

// The namespace edits, in one undo step, with whatever else goes in it, and what
// follows the prims announced now and on undo and redo. An editor holds one edit: with
// two moves declared it applies only the last, and says it applied them.
bool applyMoves(UndoManager& undo, const StageRefPtr& stage, const PrimMoves& moves, const QString& description,
                const std::vector<StageRefPtr>& openStages, const std::function<bool()>& also, QString* why) {
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    // A shared stage moves only what its live layer made (docs/done/SHARED_STAGE.md §2).
    if (QString refused; !share::movesAllowed(usdStage, moves, &refused)) {
        if (why) {
            *why = refused;
        } else {
            USDCC_LOG_TOAST(usdcc::core::LogLevel::Warning, "usdcc.share", "{}", refused.toStdString());
        }
        return false;
    }
    PrimMoves inverse;
    for (auto it = moves.rbegin(); it != moves.rend(); ++it) inverse.emplace_back(it->second, it->first);
    // The tool's target op: USD's change notice drops it when its prim goes.
    const PXR_NS::SdfPath targetPrim = stage->targetPrim();
    const PXR_NS::TfToken targetOp = stage->targetXformOp();
    const std::function<void(bool)> announce = [stage = std::weak_ptr<Stage>(stage), moves, inverse, targetPrim, targetOp](bool undone) {
        const StageRefPtr alive = stage.lock();
        if (!alive) return;
        alive->primsMoved(undone ? inverse : moves);
        if (!targetOp.IsEmpty()) alive->setTargetXformOp(undone ? targetPrim : pathAfterMoves(targetPrim, moves), targetOp);
    };
    // The selection follows the prims once they've moved: in the same step.
    const UndoManager::SelectionScope selection(undo, stage);
    const bool done = undo.applyAcrossLayers(
        stage, layersToRecord(stage, openStages), description,
        [&]() {
            // C++ gets USD's verification failures as posted errors, not exceptions.
            PXR_NS::TfErrorMark mark;
            for (const auto& [from, to] : moves) {
                PXR_NS::UsdNamespaceEditor editor(usdStage);
                for (const StageRefPtr& other : openStages) {
                    if (other != stage) editor.AddDependentStage(other->usdStage());
                }
                std::string whyNot = "USD refused it";
                if (!editor.MovePrimAtPath(from, to) || !editor.CanApplyEdits(&whyNot) || !mark.IsClean() || !editor.ApplyEdits() ||
                    !mark.IsClean()) {
                    mark.Clear();
                    if (why) *why = tr("Can't move %1: %2").arg(qs(from.GetString()), qs(whyNot));
                    return false;
                }
                tidyChildOrder(usdStage, from, to);
            }
            return !also || also();
        },
        announce);
    if (done) announce(false);
    return done;
}

// Whether a variant of an ancestor has opinions on the prim at `names`, starting from
// `specPath` at depth `depth`: the namespace editor would leave those behind. The prim's
// own variants don't count, since they move with it.
bool heldInVariant(const PXR_NS::SdfLayerHandle& layer, const PXR_NS::SdfPath& specPath,
                   const std::vector<PXR_NS::TfToken>& names, std::size_t depth, bool inVariant, PXR_NS::SdfPath* where) {
    if (depth == names.size()) return inVariant;
    const PXR_NS::SdfPrimSpecHandle spec = layer->GetPrimAtPath(specPath);
    if (!spec) return false;
    const PXR_NS::SdfPath child = specPath.AppendChild(names[depth]);
    if (layer->GetPrimAtPath(child) && heldInVariant(layer, child, names, depth + 1, inVariant, where)) return true;
    const PXR_NS::SdfVariantSetsProxy sets = spec->GetVariantSets();
    for (auto set = sets.begin(); set != sets.end(); ++set) {
        const PXR_NS::SdfVariantSetSpecHandle setSpec = (*set).second;
        for (const PXR_NS::SdfVariantSpecHandle& variant : setSpec->GetVariantList()) {
            const PXR_NS::SdfPath variantPath = specPath.AppendVariantSelection(setSpec->GetName(), variant->GetName());
            if (heldInVariant(layer, variantPath, names, depth, true, where)) {
                if (where && where->IsEmpty()) *where = variantPath;
                return true;
            }
        }
    }
    return false;
}

// Those not under another of them, in tree order. Sorted by path first, a prim's
// descendants follow it, so one pass keeps the top ones: n log n, not n² (a drag over
// the Outliner asks this on every move). Each parent's children are listed once.
std::vector<PXR_NS::SdfPath> topMost(const PXR_NS::UsdStageRefPtr& usdStage, const std::vector<PXR_NS::SdfPath>& paths) {
    std::vector<PXR_NS::SdfPath> sorted = paths;
    std::sort(sorted.begin(), sorted.end());
    std::vector<PXR_NS::SdfPath> top;
    for (const PXR_NS::SdfPath& path : sorted) {
        if (!top.empty() && path.HasPrefix(top.back())) continue;  // itself again, or under it
        top.push_back(path);
    }
    // A prim's position in the tree: its index among its siblings, at each depth.
    std::unordered_map<PXR_NS::SdfPath, std::unordered_map<PXR_NS::TfToken, int, PXR_NS::TfToken::HashFunctor>,
                       PXR_NS::SdfPath::Hash>
        rows;
    const auto rowOf = [&](const PXR_NS::SdfPath& path) {
        const PXR_NS::SdfPath parent = path.GetParentPath();
        auto it = rows.find(parent);
        if (it == rows.end()) {
            it = rows.emplace(parent, std::unordered_map<PXR_NS::TfToken, int, PXR_NS::TfToken::HashFunctor>()).first;
            int row = 0;
            for (const PXR_NS::TfToken& name : childNames(usdStage, parent)) it->second.emplace(name, row++);
        }
        const auto found = it->second.find(path.GetNameToken());
        return found == it->second.end() ? int(it->second.size()) : found->second;  // not there: after its siblings
    };
    std::vector<std::pair<std::vector<int>, PXR_NS::SdfPath>> positioned;
    positioned.reserve(top.size());
    for (const PXR_NS::SdfPath& path : top) {
        std::vector<int> position;
        for (const PXR_NS::SdfPath& prefix : path.GetPrefixes()) position.push_back(rowOf(prefix));
        positioned.emplace_back(std::move(position), path);
    }
    std::stable_sort(positioned.begin(), positioned.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    for (std::size_t i = 0; i < top.size(); ++i) top[i] = std::move(positioned[i].second);
    return top;
}

// Whether one of `paths` is under another.
bool anyNested(std::vector<PXR_NS::SdfPath> paths) {
    std::sort(paths.begin(), paths.end());  // a prim's descendants follow it
    return std::adjacent_find(paths.begin(), paths.end(), [](const PXR_NS::SdfPath& a, const PXR_NS::SdfPath& b) {
               return b.HasPrefix(a);
           }) != paths.end();
}

// Whether MakeVisible() on each of `paths` can go inside one SdfChangeBlock: one notice
// for them all. It isn't when one of them is under a hidden prim, or under another of
// them. MakeVisible() then shows the hidden ancestors, reading their visibility, and
// inside a block USD's value resolution misses an opinion in a spec the block just
// created (the prim index learns it has specs when it recomposes): a prim only a
// reference brings would still read as hidden, and its other children be hidden again.
// Those go one prim at a time, as before.
// The block itself is made where it's used, never returned: SdfChangeBlock copies its
// key, and a copy that isn't elided (MSVC's) closes the block as the temporary goes.
bool canShowInOneBlock(const PXR_NS::UsdStageRefPtr& usdStage, const std::vector<PXR_NS::SdfPath>& paths) {
    if (anyNested(paths)) return false;
    std::unordered_map<PXR_NS::SdfPath, bool, PXR_NS::SdfPath::Hash> hiddenParents;  // siblings share one
    for (const PXR_NS::SdfPath& path : paths) {
        const PXR_NS::SdfPath parent = path.GetParentPath();
        auto it = hiddenParents.find(parent);
        if (it == hiddenParents.end()) {
            const PXR_NS::UsdGeomImageable imageable(usdStage->GetPrimAtPath(parent));
            it = hiddenParents.emplace(parent, imageable && imageable.ComputeVisibility() == PXR_NS::UsdGeomTokens->invisible).first;
        }
        if (it->second) return false;
    }
    return true;
}

bool isAnimated(PXR_NS::UsdPrim prim) {
    for (; prim && !prim.IsPseudoRoot(); prim = prim.GetParent()) {
        const PXR_NS::UsdGeomXformable xformable(prim);
        if (xformable && xformable.TransformMightBeTimeVarying()) return true;
    }
    return false;
}

bool pushLoadRules(UndoManager& undo, const StageRefPtr& stage, const QString& description,
                   std::function<void(const PXR_NS::UsdStageRefPtr&)> change) {
    QUndoStack* stack = undo.stack(stage);
    if (!stack) return false;
    const UndoManager::SelectionScope selection(undo, stage);  // a selection the change drops is its step's
    stack->push(new LoadRulesCommand(stage->usdStage(), description, std::move(change)));
    return true;
}
}  // namespace

bool isEditable(const PXR_NS::UsdPrim& prim) {
    return prim && !prim.IsInstanceProxy() && editTargetReaches(prim);
}

bool canRename(const PXR_NS::UsdPrim& prim) {
    return isEditable(prim) && prim.GetStage()->GetEditTarget().GetMapFunction().IsIdentity();
}

bool setActive(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
               bool active) {
    std::vector<PXR_NS::UsdPrim> prims = editablePrims(stage, paths);
    prims.erase(std::remove_if(prims.begin(), prims.end(),
                               [active](const PXR_NS::UsdPrim& prim) { return prim.IsActive() == active; }),
                prims.end());
    if (prims.empty()) return false;
    std::vector<PXR_NS::SdfPath> changed;
    for (const PXR_NS::UsdPrim& prim : prims) changed.push_back(prim.GetPath());
    // A prim and one under it, as a selection can hold: deactivated deepest first, as a
    // prim under one just deactivated is no longer on the stage (and activated the other way).
    std::vector<PXR_NS::SdfPath> order = changed;
    std::sort(order.begin(), order.end());
    if (!active) std::reverse(order.begin(), order.end());
    return undo.apply(stage, describe(active ? tr("Activate") : tr("Deactivate"), changed), [&]() {
        bool ok = true;
        // One recomposition and one notice for them all, not one per prim. Inside the
        // block the stage isn't recomposed yet, so every prim is still where it was.
        const PXR_NS::SdfChangeBlock block;
        for (const PXR_NS::SdfPath& path : order) {
            const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
            ok = prim && prim.SetActive(active) && ok;
        }
        return ok;
    });
}

bool setVisible(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                bool visible) {
    std::vector<PXR_NS::SdfPath> imageable;
    for (const PXR_NS::UsdPrim& prim : editablePrims(stage, paths)) {
        if (PXR_NS::UsdGeomImageable(prim)) imageable.push_back(prim.GetPath());
    }
    if (imageable.empty()) return false;
    return undo.apply(stage, describe(visible ? tr("Show") : tr("Hide"), imageable), [&]() {
        // One notice for them all. MakeInvisible() reads and writes only the prim's own value.
        std::optional<PXR_NS::SdfChangeBlock> block;
        if (!visible || canShowInOneBlock(stage->usdStage(), imageable)) block.emplace();
        for (const PXR_NS::SdfPath& path : imageable) {
            const PXR_NS::UsdGeomImageable prim(stage->usdStage()->GetPrimAtPath(path));
            visible ? prim.MakeVisible() : prim.MakeInvisible();
        }
        return true;
    });
}

bool showOnly(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths) {
    std::vector<PXR_NS::SdfPath> shown;
    for (const PXR_NS::UsdPrim& prim : editablePrims(stage, paths)) {
        if (PXR_NS::UsdGeomImageable(prim)) shown.push_back(prim.GetPath());
    }
    if (shown.empty()) return false;
    // The prims to show and their ancestors stay; everything beside them goes.
    std::set<PXR_NS::SdfPath> keep;
    for (const PXR_NS::SdfPath& path : shown) {
        for (PXR_NS::SdfPath p = path; !p.IsAbsoluteRootPath() && !p.IsEmpty(); p = p.GetParentPath()) keep.insert(p);
    }
    return undo.apply(stage, describe(tr("Show Only"), shown), [&]() {
        const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
        std::optional<PXR_NS::SdfChangeBlock> block;  // one notice for them all
        if (canShowInOneBlock(usdStage, shown)) block.emplace();
        for (const PXR_NS::SdfPath& path : shown) PXR_NS::UsdGeomImageable(usdStage->GetPrimAtPath(path)).MakeVisible();
        // Hiding reads and writes only each prim's own value: always one block.
        const PXR_NS::SdfChangeBlock hiding;
        for (const PXR_NS::SdfPath& path : keep) {
            const PXR_NS::UsdPrim parent = usdStage->GetPrimAtPath(path.GetParentPath());
            if (!parent) continue;
            for (const PXR_NS::UsdPrim& sibling : parent.GetChildren()) {
                if (keep.count(sibling.GetPath()) || !isEditable(sibling)) continue;
                if (const PXR_NS::UsdGeomImageable imageable{sibling}) imageable.MakeInvisible();
            }
        }
        return true;
    });
}

bool resetVisibility(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths) {
    std::vector<PXR_NS::SdfPath> authored;
    for (const PXR_NS::UsdPrim& prim : editablePrims(stage, paths)) {
        const PXR_NS::UsdGeomImageable imageable(prim);
        if (imageable && imageable.GetVisibilityAttr().HasAuthoredValue()) authored.push_back(prim.GetPath());
    }
    if (authored.empty()) return false;
    return undo.apply(stage, describe(tr("Reset Visibility of"), authored), [&]() {
        const PXR_NS::SdfChangeBlock block;  // one notice for them all
        bool changed = false;
        for (const PXR_NS::SdfPath& path : authored) {
            changed = PXR_NS::UsdGeomImageable(stage->usdStage()->GetPrimAtPath(path)).GetVisibilityAttr().Clear() ||
                      changed;
        }
        return changed;
    });
}

bool setVariant(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                const std::string& variantSet, const std::string& variant) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim) || !prim.GetVariantSets().HasVariantSet(variantSet)) return false;
    if (stage->isEditingVariantSet(path, variantSet)) return stage->enterVariantEdit(path, variantSet, variant);
    if (prim.GetVariantSet(variantSet).GetVariantSelection() == variant) return false;
    return undo.apply(stage,
                      tr("Set %1 to %2 on %3").arg(qs(variantSet), qs(variant), qs(path.GetName())), [&]() {
                          return writeSelection(stage->usdStage(), path, variantSet, variant);
                      });
}

bool clearVariant(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                  const std::string& variantSet) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim) || !prim.GetVariantSets().HasVariantSet(variantSet)) return false;
    if (stage->isEditingVariantSet(path, variantSet)) return false;
    return undo.apply(stage, tr("Clear %1 on %2").arg(qs(variantSet), qs(path.GetName())),
                      [&]() { return writeSelection(stage->usdStage(), path, variantSet, std::string()); });
}

bool rename(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::string& name,
            const std::vector<StageRefPtr>& openStages) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!canRename(prim) || name.empty() || name == path.GetName() || !PXR_NS::SdfPath::IsValidIdentifier(name)) {
        return false;
    }
    const PXR_NS::SdfPath to = path.ReplaceName(PXR_NS::TfToken(name));
    if (stage->usdStage()->GetPrimAtPath(to)) return false;  // a sibling has it
    return applyMoves(undo, stage, {{path, to}}, tr("Rename %1 to %2").arg(qs(path.GetName()), qs(name)), openStages, {}, nullptr);
}

QString whyNotMove(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& path, const PXR_NS::SdfPath& newParent) {
    const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(path);
    const QString name = qs(path.GetString());
    if (!prim || prim.IsPseudoRoot()) return tr("Can't move %1: it doesn't exist").arg(name);
    if (prim.IsInstanceProxy()) return tr("Can't move %1: it's part of an instance").arg(name);
    if (!usdStage->GetEditTarget().GetMapFunction().IsIdentity()) return tr("Can't move a prim while editing a variant: exit first");
    if (newParent.HasPrefix(path)) return tr("Can't move %1 into itself").arg(name);
    if (const QString why = whyNotCreateUnder(usdStage->GetPrimAtPath(newParent)); !why.isEmpty()) return why;
    if (path.GetParentPath() != newParent && usdStage->GetPrimAtPath(newParent.AppendChild(path.GetNameToken()))) {
        return tr("Can't move %1: %2 already has a %3").arg(name, qs(newParent.GetString()), qs(path.GetName()));
    }
    // USD leaves a muted layer alone, so its opinion would bring the old path back.
    for (const std::string& muted : usdStage->GetMutedLayers()) {
        const PXR_NS::SdfLayerHandle layer = PXR_NS::SdfLayer::Find(muted);
        if (layer && layer->GetPrimAtPath(path)) {
            return tr("Can't move %1: the muted layer %2 has opinions on it, which would bring it back").arg(name, qs(layer->GetDisplayName()));
        }
    }
    std::vector<PXR_NS::TfToken> names;
    for (const PXR_NS::SdfPath& prefix : path.GetPrefixes()) names.push_back(prefix.GetNameToken());
    for (const PXR_NS::SdfLayerHandle& layer : usdStage->GetLayerStack(/*includeSessionLayers=*/true)) {
        if (layer->GetPrimAtPath(path) && !layer->PermissionToEdit()) {
            return tr("Can't move %1: the layer %2 can't be edited").arg(name, qs(layer->GetDisplayName()));
        }
        PXR_NS::SdfPath where;
        if (heldInVariant(layer, PXR_NS::SdfPath::AbsoluteRootPath(), names, 0, false, &where)) {
            return tr("Can't move %1: the variant %2 has opinions on it, which would stay behind").arg(name, qs(where.GetString()));
        }
    }
    return {};
}

QString whyNotDrop(const PXR_NS::UsdStageRefPtr& usdStage, const std::vector<PXR_NS::SdfPath>& paths, const PXR_NS::SdfPath& newParent) {
    if (paths.empty()) return tr("Nothing to move");
    std::set<PXR_NS::TfToken> arriving;
    for (const PXR_NS::SdfPath& path : topMost(usdStage, paths)) {
        if (path.GetParentPath() == newParent) {  // a reorder: an opinion on the parent, nothing moves
            const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(path);
            if (!prim || prim.IsInstanceProxy()) return tr("Can't reorder %1: it's part of an instance").arg(qs(path.GetString()));
            const PXR_NS::UsdPrim parent = usdStage->GetPrimAtPath(newParent);
            if (!parent || !isEditable(parent)) return tr("Can't reorder the children of %1 from here").arg(qs(newParent.GetString()));
            continue;
        }
        if (const QString why = whyNotMove(usdStage, path, newParent); !why.isEmpty()) return why;
        if (!arriving.insert(path.GetNameToken()).second) return tr("Can't move two prims called %1 to one parent").arg(qs(path.GetName()));
    }
    return {};
}

MoveNotes moveNotes(const PXR_NS::UsdStageRefPtr& usdStage, const std::vector<PXR_NS::SdfPath>& paths, const PXR_NS::SdfPath& newParent) {
    MoveNotes notes;
    const PXR_NS::SdfLayerHandle target = usdStage->GetEditTarget().GetLayer();
    for (const PXR_NS::SdfPath& path : topMost(usdStage, paths)) {
        if (path.GetParentPath() == newParent) continue;
        for (const PXR_NS::SdfLayerHandle& layer : usdStage->GetLayerStack(/*includeSessionLayers=*/false)) {
            if (layer == target || !layer->GetPrimAtPath(path)) continue;
            const std::string name = layer->GetDisplayName();
            if (std::find(notes.otherLayers.begin(), notes.otherLayers.end(), name) == notes.otherLayers.end()) notes.otherLayers.push_back(name);
        }
        for (const PXR_NS::UsdPrimCompositionQueryArc& arc : PXR_NS::UsdPrimCompositionQuery(usdStage->GetPrimAtPath(path)).GetCompositionArcs()) {
            if (arc.IsAncestral()) {
                notes.relocated.push_back(path);
                break;
            }
        }
    }
    return notes;
}

bool orderChildren(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& parent,
                   const std::vector<PXR_NS::TfToken>& names, int row) {
    if (!stage || row < 0 || names.empty()) return true;
    const std::vector<PXR_NS::TfToken> before = childNames(stage, parent);
    const std::vector<PXR_NS::TfToken> order = orderWith(before, names, row);
    return order == before || writeChildOrder(stage, parent, order);
}

QString movePrims(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                  const PXR_NS::SdfPath& newParent, const MoveOptions& options) {
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    if (const QString why = whyNotDrop(usdStage, paths, newParent); !why.isEmpty()) return why;
    const std::vector<PXR_NS::SdfPath> top = topMost(usdStage, paths);

    PrimMoves moves;
    std::vector<PXR_NS::TfToken> movedNames;  // all of them, in order, reordered ones too
    for (const PXR_NS::SdfPath& path : top) {
        movedNames.push_back(path.GetNameToken());
        if (path.GetParentPath() != newParent) moves.emplace_back(path, newParent.AppendChild(path.GetNameToken()));
    }

    // The order to write: the children staying, with these at the row asked for.
    const std::vector<PXR_NS::TfToken> before = childNames(usdStage, newParent);
    std::vector<PXR_NS::TfToken> order;
    if (options.row >= 0) order = orderWith(before, movedNames, options.row);
    const QString verb = moves.empty() ? tr("Reorder") : tr("Move");
    if (moves.empty()) {
        if (order.empty() || order == before) return {};  // it's where it was dropped
        if (!undo.apply(stage, describe(verb, top), [&]() { return writeChildOrder(usdStage, newParent, order); })) {
            return tr("Couldn't reorder the children of %1").arg(qs(newParent.GetString()));
        }
        return {};
    }

    // Before the move, the world transforms to keep.
    struct Keep {
        PXR_NS::SdfPath to;
        PXR_NS::GfMatrix4d world;
        PXR_NS::GfMatrix4d oldParent;
        bool animated = false;
    };
    // At the frame shown (docs/done/ANIMATION.md phase 2).
    const PXR_NS::UsdTimeCode time = stage->timeCode();
    std::vector<Keep> keep;
    if (options.keepWorldPosition) {
        PXR_NS::UsdGeomXformCache cache(time);
        const bool parentAnimated = isAnimated(usdStage->GetPrimAtPath(newParent));
        for (const auto& [from, to] : moves) {
            const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(from);
            const PXR_NS::UsdGeomXformable xformable(prim);
            if (!xformable || xformable.GetResetXformStack()) continue;  // no transform, or the parent's doesn't reach it
            const bool animated = parentAnimated || isAnimated(prim);
            if (animated) {
                USDCC_LOG_INFO("usdcc.stage",
                               "{} is animated, or a parent is: it keeps its place at frame {}, its animation "
                               "as it was",
                               from.GetString(), time.IsDefault() ? 0.0 : time.GetValue());
            }
            keep.push_back({to, cache.GetLocalToWorldTransform(prim), cache.GetParentToWorldTransform(prim), animated});
        }
    }

    QString why;
    const bool done = applyMoves(
        undo, stage, moves, moves.size() == 1 ? tr("Move %1 to %2").arg(qs(moves.front().first.GetName()), qs(newParent.GetString())) : describe(verb, top),
        options.openStages,
        [&]() {
            PXR_NS::UsdGeomXformCache cache(time);
            for (const Keep& kept : keep) {
                const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(kept.to);
                const PXR_NS::GfMatrix4d newParentWorld = cache.GetParentToWorldTransform(prim);
                if (PXR_NS::GfIsClose(newParentWorld, kept.oldParent, 1e-9)) continue;
                if (!kept.animated) {
                    if (!XformStack(prim).setLocalTransform(kept.world * newParentWorld.GetInverse())) return false;
                    continue;
                }
                // Animated: its ops stay as they are, and one transform op ahead of them (the
                // outermost) makes up for the new parent, as it is at this frame.
                PXR_NS::UsdGeomXformable xformable(prim);
                bool resets = false;
                std::vector<PXR_NS::UsdGeomXformOp> ops = xformable.GetOrderedXformOps(&resets);
                const PXR_NS::TfToken suffix =
                    XformStack(prim).uniqueSuffix(PXR_NS::UsdGeomXformOp::TypeTransform, PXR_NS::TfToken("reparent"));
                PXR_NS::UsdGeomXformOp offset = xformable.AddTransformOp(PXR_NS::UsdGeomXformOp::PrecisionDouble, suffix);
                if (!offset || !offset.Set(kept.oldParent * newParentWorld.GetInverse())) return false;
                ops.insert(ops.begin(), offset);
                if (!xformable.SetXformOpOrder(ops, resets)) return false;
            }
            return order.empty() || writeChildOrder(usdStage, newParent, order);
        },
        &why);
    if (!done && why.isEmpty()) why = tr("Couldn't move it");
    return done ? QString() : why;
}

namespace {
// Whether `spec` is the one the edit target holds for the prim at `path`.
bool isTargetSpec(const PXR_NS::UsdEditTarget& target, const PXR_NS::SdfPrimSpecHandle& spec, const PXR_NS::SdfPath& path) {
    return spec->GetLayer() == target.GetLayer() && spec->GetPath() == target.MapToSpecPath(path);
}

std::ptrdiff_t indexOf(const PXR_NS::SdfLayerHandleVector& layers, const PXR_NS::SdfLayerHandle& layer) {
    const auto it = std::find(layers.begin(), layers.end(), layer);
    return it == layers.end() ? -1 : it - layers.begin();
}

// The specs that keep a prim there whatever else is removed: the local layers' at its
// path, and those from arcs on its ancestors (a reference on its parent, a variant of
// its parent). An arc on the prim itself goes with the opinions authoring it, so its
// specs don't count.
std::vector<PXR_NS::SdfPrimSpecHandle> standingSpecs(const PXR_NS::UsdPrim& prim) {
    std::vector<PXR_NS::SdfPrimSpecHandle> specs;
    for (const PXR_NS::PcpNodeRef& node : prim.GetPrimIndex().GetNodeRange()) {
        if (node.IsInert() || node.IsCulled() || !node.HasSpecs()) continue;
        bool standing = node.IsRootNode();
        for (PXR_NS::PcpNodeRef up = node; !standing && up && !up.IsRootNode(); up = up.GetParentNode()) {
            standing = up.IsDueToAncestor();
        }
        if (!standing) continue;
        for (const PXR_NS::SdfLayerRefPtr& layer : node.GetLayerStack()->GetLayers()) {
            if (const PXR_NS::SdfPrimSpecHandle spec = layer->GetPrimAtPath(node.GetPath())) specs.push_back(spec);
        }
    }
    return specs;
}

bool allTargetSpecs(const PXR_NS::UsdPrim& prim) {
    const PXR_NS::UsdEditTarget target = prim.GetStage()->GetEditTarget();
    const std::vector<PXR_NS::SdfPrimSpecHandle> specs = standingSpecs(prim);
    return !specs.empty() && std::all_of(specs.begin(), specs.end(), [&](const PXR_NS::SdfPrimSpecHandle& spec) {
        return isTargetSpec(target, spec, prim.GetPath());
    });
}

DeletePlan::Prim planOne(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::UsdPrim& prim) {
    DeletePlan::Prim plan;
    plan.path = prim.GetPath();
    const PXR_NS::UsdEditTarget target = usdStage->GetEditTarget();
    const PXR_NS::SdfLayerHandleVector local = usdStage->GetLayerStack(/*includeSessionLayers=*/true);
    plan.removable = allTargetSpecs(prim);
    plan.removableEverywhere = target.GetMapFunction().IsIdentity();
    for (const PXR_NS::SdfPrimSpecHandle& spec : standingSpecs(prim)) {
        const PXR_NS::SdfLayerHandle layer = spec->GetLayer();
        if (isTargetSpec(target, spec, plan.path)) continue;
        if (spec->GetPath() != plan.path || indexOf(local, layer) < 0) {
            plan.fromArc = true;
            plan.removableEverywhere = false;
            continue;
        }
        if (!layer->PermissionToEdit()) plan.removableEverywhere = false;
        const std::string name = layer->GetDisplayName();
        if (layer != target.GetLayer() && std::find(plan.otherLayers.begin(), plan.otherLayers.end(), name) == plan.otherLayers.end()) {
            plan.otherLayers.push_back(name);
        }
    }
    // The strongest opinion on `active`: one saying true, stronger than the edit target, wins.
    const PXR_NS::SdfPrimSpecHandleVector stack = prim.GetPrimStack();
    std::ptrdiff_t targetSpec = -1;
    for (std::size_t i = 0; i < stack.size() && targetSpec < 0; ++i) {
        if (isTargetSpec(target, stack[i], plan.path)) targetSpec = std::ptrdiff_t(i);
    }
    for (std::size_t i = 0; i < stack.size(); ++i) {
        const PXR_NS::SdfPrimSpecHandle& spec = stack[i];
        if (!spec->HasActive()) continue;
        if (!spec->GetActive() || std::ptrdiff_t(i) == targetSpec) break;
        bool stronger = false;
        if (targetSpec >= 0) {
            stronger = std::ptrdiff_t(i) < targetSpec;
        } else if (target.GetMapFunction().IsIdentity() && spec->GetPath() == plan.path) {
            const std::ptrdiff_t at = indexOf(local, spec->GetLayer());
            stronger = at >= 0 && at < indexOf(local, target.GetLayer());
        }
        if (stronger) {
            plan.whyNotDeactivate = tr("%1 makes %2 active, and is stronger than the edit target")
                                        .arg(qs(spec->GetLayer()->GetDisplayName()), qs(plan.path.GetName()));
        }
        break;
    }
    return plan;
}

bool underAny(const PXR_NS::SdfPath& path, const std::vector<PXR_NS::SdfPath>& roots) {
    return std::any_of(roots.begin(), roots.end(), [&](const PXR_NS::SdfPath& root) { return path.HasPrefix(root); });
}

// Removes, in the edit target, relationship targets and connections pointing at or
// under `gone`. Returns the properties that still do. Reads the whole stage first, then
// edits what it found in one change block: editing while a UsdPrimRange walks the
// stage sent a notice per edit, each one answered by every panel mid-walk.
std::vector<PXR_NS::SdfPath> dropPointers(const PXR_NS::UsdStageRefPtr& usdStage, const std::vector<PXR_NS::SdfPath>& gone) {
    // Up a pointer's path, not across `gone`: it's checked for every pointer on the stage.
    const std::unordered_set<PXR_NS::SdfPath, PXR_NS::SdfPath::Hash> goneSet(gone.begin(), gone.end());
    const auto isGone = [&](const PXR_NS::SdfPath& path) {
        for (PXR_NS::SdfPath p = path.GetPrimPath(); !p.IsEmpty() && !p.IsAbsoluteRootPath(); p = p.GetParentPath()) {
            if (goneSet.count(p)) return true;
        }
        return false;
    };
    const auto pointsAtGone = [&](const PXR_NS::SdfPathVector& paths) { return std::any_of(paths.begin(), paths.end(), isGone); };
    struct Found {
        PXR_NS::UsdProperty property;  // a relationship or an attribute
        bool editable = false;
    };
    std::vector<Found> found;
    for (const PXR_NS::UsdPrim& prim : PXR_NS::UsdPrimRange::Stage(usdStage, PXR_NS::UsdPrimAllPrimsPredicate)) {
        const bool editable = isEditable(prim);
        for (const PXR_NS::UsdRelationship& rel : prim.GetAuthoredRelationships()) {
            PXR_NS::SdfPathVector targets;
            rel.GetTargets(&targets);
            if (pointsAtGone(targets)) found.push_back({rel, editable});
        }
        for (const PXR_NS::UsdAttribute& attr : prim.GetAuthoredAttributes()) {
            PXR_NS::SdfPathVector sources;
            attr.GetConnections(&sources);
            if (pointsAtGone(sources)) found.push_back({attr, editable});
        }
    }
    std::vector<PXR_NS::SdfPath> stuck;
    if (found.empty()) return stuck;
    {
        const PXR_NS::SdfChangeBlock block;
        for (const Found& each : found) {
            if (!each.editable) continue;
            if (const PXR_NS::UsdRelationship rel = each.property.As<PXR_NS::UsdRelationship>()) {
                PXR_NS::SdfPathVector targets;
                rel.GetTargets(&targets);
                for (const PXR_NS::SdfPath& path : targets) {
                    if (isGone(path)) rel.RemoveTarget(path);
                }
            } else if (const PXR_NS::UsdAttribute attr = each.property.As<PXR_NS::UsdAttribute>()) {
                PXR_NS::SdfPathVector sources;
                attr.GetConnections(&sources);
                for (const PXR_NS::SdfPath& path : sources) {
                    if (isGone(path)) attr.RemoveConnection(path);
                }
            }
        }
    }
    // What's left, read once the block has ended and the edits are composed.
    const PXR_NS::UsdEditTarget target = usdStage->GetEditTarget();
    std::vector<PXR_NS::UsdRelationship> emptied;
    for (const Found& each : found) {
        PXR_NS::SdfPathVector left;
        if (const PXR_NS::UsdRelationship rel = each.property.As<PXR_NS::UsdRelationship>()) {
            rel.GetTargets(&left);
            if (!pointsAtGone(left) && left.empty() && rel.GetPropertyStack().size() == 1 &&
                target.GetPropertySpecForScenePath(rel.GetPath())) {
                emptied.push_back(rel);
            }
        } else {
            each.property.As<PXR_NS::UsdAttribute>().GetConnections(&left);
        }
        if (pointsAtGone(left)) stuck.push_back(each.property.GetPath());
    }
    if (!emptied.empty()) {
        const PXR_NS::SdfChangeBlock block;
        for (const PXR_NS::UsdRelationship& rel : emptied) rel.ClearTargets(/*removeSpec=*/true);
    }
    return stuck;
}

// A removed prim's name, out of its parent's child order in `layer`.
void dropFromChildOrder(const PXR_NS::SdfLayerHandle& layer, const PXR_NS::SdfPath& parentSpecPath, const PXR_NS::TfToken& name) {
    const PXR_NS::SdfPrimSpecHandle parent = layer->GetPrimAtPath(parentSpecPath);
    if (!parent || !parent->HasNameChildrenOrder()) return;
    const auto current = parent->GetNameChildrenOrder();
    std::vector<PXR_NS::TfToken> order(current.begin(), current.end());
    const auto it = std::find(order.begin(), order.end(), name);
    if (it == order.end()) return;
    order.erase(it);
    if (order.empty()) {
        layer->EraseField(parent->GetPath(), PXR_NS::SdfFieldKeys->PrimOrder);
    } else {
        parent->SetNameChildrenOrder(order);
    }
}
}  // namespace

bool DeletePlan::allRemovable() const {
    return std::all_of(prims.begin(), prims.end(), [](const Prim& prim) { return prim.removable; });
}

bool DeletePlan::canRemoveEverywhere() const {
    return std::all_of(prims.begin(), prims.end(), [](const Prim& prim) { return prim.removable || prim.removableEverywhere; });
}

DeletePlan planDelete(const PXR_NS::UsdStageRefPtr& usdStage, const std::vector<PXR_NS::SdfPath>& paths) {
    DeletePlan plan;
    const bool targetEditable = usdStage->GetEditTarget().GetLayer()->PermissionToEdit();
    for (const PXR_NS::SdfPath& path : topMost(usdStage, paths)) {
        const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(path);
        const QString name = qs(path.GetString());
        if (!prim || prim.IsPseudoRoot()) {
            plan.skipped.emplace_back(path, tr("%1 doesn't exist").arg(name));
        } else if (prim.IsInstanceProxy()) {
            plan.skipped.emplace_back(path, tr("%1 is part of an instance").arg(name));
        } else if (!isEditable(prim)) {
            plan.skipped.emplace_back(path, tr("%1 is outside the variant being edited").arg(name));
        } else if (!targetEditable) {
            plan.skipped.emplace_back(path, tr("The edit target can't be edited"));
        } else {
            plan.prims.push_back(planOne(usdStage, prim));
        }
    }
    return plan;
}

bool deleteInEditTarget(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& path) {
    const PXR_NS::UsdPrim prim = usdStage->GetPrimAtPath(path);
    if (!prim) return true;
    if (allTargetSpecs(prim)) {
        usdStage->RemovePrim(path);
        if (!usdStage->GetPrimAtPath(path)) return true;
    }
    // Not RemovePrim first: the overrides stay for when it's activated again.
    usdStage->GetPrimAtPath(path).SetActive(false);
    const PXR_NS::UsdPrim left = usdStage->GetPrimAtPath(path);
    return !left || !left.IsActive();
}

QString deletePrims(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths, DeleteMode mode,
                    const QString& description) {
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    const DeletePlan plan = planDelete(usdStage, paths);
    std::vector<PXR_NS::SdfPath> removeHere, removeEverywhere, deactivate, all;
    QStringList refused;
    for (const auto& [path, why] : plan.skipped) refused << why;
    for (const DeletePlan::Prim& prim : plan.prims) {
        if (prim.removable) {
            removeHere.push_back(prim.path);
        } else if (mode == DeleteMode::RemoveEverywhere && prim.removableEverywhere) {
            removeEverywhere.push_back(prim.path);
        } else if (prim.whyNotDeactivate.isEmpty()) {
            deactivate.push_back(prim.path);
        } else {
            refused << prim.whyNotDeactivate;
            continue;
        }
        all.push_back(prim.path);
    }
    if (all.empty()) return refused.isEmpty() ? QString() : refused.front();

    const PXR_NS::UsdEditTarget target = usdStage->GetEditTarget();
    const PXR_NS::SdfLayerHandle root = usdStage->GetRootLayer();
    std::vector<PXR_NS::SdfLayerHandle> layers{target.GetLayer()};
    if (root != target.GetLayer() && root->PermissionToEdit()) layers.push_back(root);
    for (const PXR_NS::SdfPath& path : removeEverywhere) {
        for (const PXR_NS::SdfLayerHandle& layer : usdStage->GetLayerStack(/*includeSessionLayers=*/true)) {
            if (layer->GetPrimAtPath(path) && std::find(layers.begin(), layers.end(), layer) == layers.end()) layers.push_back(layer);
        }
    }
    std::vector<PXR_NS::SdfPath> removed = removeHere;
    removed.insert(removed.end(), removeEverywhere.begin(), removeEverywhere.end());
    const QString verb = removed.empty() ? tr("Deactivate") : tr("Delete");

    QString why;
    const bool done = undo.applyAcrossLayers(stage, layers, description.isEmpty() ? describe(verb, all) : description, [&]() {
        {
            // One recomposition and one notice for them all, not one per prim. The prims
            // are top-most, none under another, so each is still there to edit.
            const PXR_NS::SdfChangeBlock block;
            for (const PXR_NS::SdfPath& path : deactivate) usdStage->GetPrimAtPath(path).SetActive(false);
            for (const PXR_NS::SdfPath& path : removeHere) {
                usdStage->RemovePrim(path);
                dropFromChildOrder(target.GetLayer(), target.MapToSpecPath(path.GetParentPath()), path.GetNameToken());
            }
            for (const PXR_NS::SdfPath& path : removeEverywhere) {
                for (const PXR_NS::SdfLayerHandle& layer : layers) {
                    const PXR_NS::SdfPrimSpecHandle spec = layer->GetPrimAtPath(path);
                    if (spec) spec->GetRealNameParent()->RemoveNameChild(spec);
                    dropFromChildOrder(layer, path.GetParentPath(), path.GetNameToken());
                }
            }
            if (root->PermissionToEdit() && root->HasDefaultPrim() && underAny(root->GetDefaultPrimAsPath(), removed)) {
                root->ClearDefaultPrim();
            }
        }
        // Checked on the recomposed stage, once the block has ended.
        for (const PXR_NS::SdfPath& path : removed) {
            if (usdStage->GetPrimAtPath(path)) {
                why = tr("Couldn't delete %1: something still defines it").arg(qs(path.GetString()));
                return false;
            }
        }
        for (const PXR_NS::SdfPath& path : deactivate) {
            if (usdStage->GetPrimAtPath(path).IsActive()) {
                why = tr("Couldn't deactivate %1: a stronger opinion keeps it active").arg(qs(path.GetString()));
                return false;
            }
        }
        if (!removed.empty()) {
            for (const PXR_NS::SdfPath& property : dropPointers(usdStage, removed)) {
                USDCC_LOG_WARNING("usdcc.stage", "{} still points at a deleted prim: a stronger layer or an instance holds it",
                                  property.GetString());
            }
        }
        return true;
    });
    if (!done) return why.isEmpty() ? tr("Couldn't delete it") : why;
    return {};
}

QString whyNotCreateUnder(const PXR_NS::UsdPrim& parent) {
    if (!parent) return tr("Can't create here: it doesn't exist");
    const QString path = qs(parent.GetPath().GetString());
    if (parent.IsInstanceProxy()) return tr("Can't create in %1: it's part of an instance").arg(path);
    if (!editTargetReaches(parent)) return tr("Can't create in %1: the edit target doesn't reach it").arg(path);
    if (!parent.IsActive()) return tr("Can't create in %1: it's inactive").arg(path);
    if (!parent.IsLoaded()) return tr("Can't create in %1: it isn't loaded").arg(path);
    return {};
}

CreateTarget createTarget(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection) {
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    PXR_NS::UsdPrim parent = selection.size() == 1 ? usdStage->GetPrimAtPath(selection.front()) : PXR_NS::UsdPrim();
    if (const std::optional<VariantEdit>& edit = stage->variantEdit()) {
        if (!parent || !editTargetReaches(parent)) parent = usdStage->GetPrimAtPath(edit->prim);
    } else if (!parent) {
        parent = usdStage->GetPseudoRoot();
    }
    return {parent ? parent.GetPath() : PXR_NS::SdfPath(), whyNotCreateUnder(parent)};
}

PXR_NS::SdfPath createPrim(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& parent, const std::string& type) {
    const PXR_NS::UsdStageRefPtr& usdStage = stage->usdStage();
    if (!whyNotCreateUnder(usdStage->GetPrimAtPath(parent)).isEmpty()) return {};
    const PXR_NS::TfToken typeName(type);
    if (!type.empty() && !PXR_NS::UsdSchemaRegistry::GetInstance().FindConcretePrimDefinition(typeName)) return {};

    const std::string base =
        type.empty() ? std::string("Prim")
                     : PXR_NS::UsdSchemaRegistry::ParseSchemaFamilyAndVersionFromIdentifier(typeName).first.GetString();
    PXR_NS::SdfPath path = parent.AppendChild(PXR_NS::TfToken(base));
    // GetPrimAtPath finds an inactive prim too, and its name is just as taken.
    for (int i = 1; usdStage->GetPrimAtPath(path); ++i) path = parent.AppendChild(PXR_NS::TfToken(base + std::to_string(i)));

    if (!undo.apply(stage, tr("Create %1").arg(qs(base)),
                    [&]() { return static_cast<bool>(usdStage->DefinePrim(path, typeName)); })) {
        return {};
    }
    stage->primCreated(path);
    return path;
}

bool hasPayloads(const StageRefPtr& stage, const PXR_NS::SdfPath& path) {
    return !stage->usdStage()->FindLoadable(path).empty();
}

bool canLoad(const StageRefPtr& stage, const PXR_NS::SdfPath& path) {
    const PXR_NS::SdfPathSet loaded = stage->usdStage()->GetLoadSet();
    for (const PXR_NS::SdfPath& loadable : stage->usdStage()->FindLoadable(path)) {
        if (!loaded.count(loadable)) return true;
    }
    return false;
}

bool canUnload(const StageRefPtr& stage, const PXR_NS::SdfPath& path) {
    for (const PXR_NS::SdfPath& loaded : stage->usdStage()->GetLoadSet()) {
        if (loaded.HasPrefix(path)) return true;
    }
    return false;
}

bool load(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths) {
    PXR_NS::SdfPathSet targets;
    std::vector<PXR_NS::SdfPath> named;
    for (const PXR_NS::SdfPath& path : paths) {
        if (canLoad(stage, path)) {
            targets.insert(path);
            named.push_back(path);
        }
    }
    if (targets.empty()) return false;
    return pushLoadRules(undo, stage, describe(tr("Load"), named), [targets](const PXR_NS::UsdStageRefPtr& usdStage) {
        usdStage->LoadAndUnload(targets, {}, PXR_NS::UsdLoadWithDescendants);
    });
}

bool unload(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths) {
    PXR_NS::SdfPathSet targets;
    std::vector<PXR_NS::SdfPath> named;
    for (const PXR_NS::SdfPath& path : paths) {
        if (canUnload(stage, path)) {
            targets.insert(path);
            named.push_back(path);
        }
    }
    if (targets.empty()) return false;
    return pushLoadRules(undo, stage, describe(tr("Unload"), named), [targets](const PXR_NS::UsdStageRefPtr& usdStage) {
        usdStage->LoadAndUnload({}, targets);
    });
}

namespace {
// "Apply MotionAPI to Cube", or "... to 3 prims".
QString applyText(const std::string& schema, const std::vector<PXR_NS::SdfPath>& paths) {
    return paths.size() == 1 ? tr("Apply %1 to %2").arg(qs(schema), qs(paths.front().GetName()))
                             : tr("Apply %1 to %2 prims").arg(qs(schema)).arg(paths.size());
}

// Inside an undo step, once the schema is applied and the prim recomposed.
bool addSchemaAttributes(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::vector<PXR_NS::TfToken>& attributes) {
    if (attributes.empty()) return true;
    // Looked up afresh: applying the schema recomposed the prim.
    const PXR_NS::UsdPrim applied = stage->usdStage()->GetPrimAtPath(path);
    const PXR_NS::UsdPrimDefinition& definition = applied.GetPrimDefinition();
    for (const PXR_NS::TfToken& name : attributes) {
        const PXR_NS::UsdPrimDefinition::Attribute attributeDefinition = definition.GetAttributeDefinition(name);
        if (!attributeDefinition) continue;
        const PXR_NS::UsdAttribute attribute = applied.CreateAttribute(
            name, attributeDefinition.GetTypeName(), /*custom=*/false, attributeDefinition.GetVariability());
        if (!attribute) return false;
        // Still reads as the schema's fallback, until this makes it authored.
        PXR_NS::VtValue value;
        if (attribute.Get(&value) && !value.IsEmpty() && !attribute.Set(value)) return false;
    }
    return true;
}
}  // namespace

bool applySchema(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::string& schema,
                 bool addAttributes) {
    return applySchema(undo, stage, std::vector<PXR_NS::SdfPath>{path}, schema, addAttributes);
}

bool applySchema(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                 const std::string& schema, bool addAttributes) {
    if (schema.empty() || paths.empty()) return false;
    std::vector<std::vector<PXR_NS::TfToken>> attributes;
    for (const PXR_NS::SdfPath& path : paths) {
        const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
        if (!isEditable(prim)) return false;
        attributes.push_back(addAttributes ? schemaAttributesToAdd(prim, schema) : std::vector<PXR_NS::TfToken>());
    }
    return undo.apply(stage, applyText(schema, paths), [&]() {
        // Two notices for them all, not two per prim: the schemas, then (once the prims
        // have recomposed with them) their attributes.
        {
            const PXR_NS::SdfChangeBlock block;
            for (const PXR_NS::SdfPath& path : paths) {
                if (!stage->usdStage()->GetPrimAtPath(path).AddAppliedSchema(PXR_NS::TfToken(schema))) return false;
            }
        }
        const PXR_NS::SdfChangeBlock block;
        for (std::size_t i = 0; i < paths.size(); ++i) {
            if (!addSchemaAttributes(stage, paths[i], attributes[i])) return false;
        }
        return true;
    });
}

namespace {
bool setTarget(const PXR_NS::UsdPrim& prim, const PXR_NS::TfToken& name, const PXR_NS::SdfPath& target, bool replace) {
    PXR_NS::UsdRelationship rel = prim.GetRelationship(name);
    if (!rel) rel = prim.CreateRelationship(name, /*custom=*/false);
    if (!rel) return false;
    return replace ? rel.SetTargets({target}) : rel.AddTarget(target);
}
}  // namespace

bool applySchemaWithTarget(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                           const std::string& schema, const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target) {
    return applySchemaWithTarget(undo, stage, std::vector<PXR_NS::SdfPath>{path}, schema, relationship, target);
}

bool applySchemaWithTarget(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                           const std::string& schema, const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target) {
    if (schema.empty() || target.IsEmpty() || paths.empty()) return false;
    for (const PXR_NS::SdfPath& path : paths) {
        if (!isEditable(stage->usdStage()->GetPrimAtPath(path))) return false;
    }
    return undo.apply(stage, applyText(schema, paths), [&]() {
        // One notice for them all. setTarget() makes the relationship when the prim
        // doesn't have it yet, as it won't until the block ends and the prim recomposes.
        const PXR_NS::SdfChangeBlock block;
        for (const PXR_NS::SdfPath& path : paths) {
            if (!stage->usdStage()->GetPrimAtPath(path).AddAppliedSchema(PXR_NS::TfToken(schema))) return false;
            if (!setTarget(stage->usdStage()->GetPrimAtPath(path), relationship, target, /*replace=*/true)) return false;
        }
        return true;
    });
}

bool addRelationshipTarget(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                           const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target, bool replace) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim) || target.IsEmpty()) return false;
    return undo.apply(stage, tr("Set %1 on %2").arg(qs(relationship.GetString()), qs(path.GetName())),
                      [&]() { return setTarget(prim, relationship, target, replace); });
}

bool removeRelationshipTarget(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                              const PXR_NS::TfToken& relationship, const PXR_NS::SdfPath& target) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim)) return false;
    const PXR_NS::UsdRelationship rel = prim.GetRelationship(relationship);
    if (!rel) return false;
    return undo.apply(stage, tr("Remove a target of %1 on %2").arg(qs(relationship.GetString()), qs(path.GetName())), [&]() {
        if (!rel.RemoveTarget(target)) return false;
        PXR_NS::SdfPathVector left;
        rel.GetTargets(&left);
        if (left.empty() && rel.GetPropertyStack().size() == 1 &&
            stage->usdStage()->GetEditTarget().GetPropertySpecForScenePath(rel.GetPath())) {
            rel.ClearTargets(/*removeSpec=*/true);
        }
        return true;
    });
}

bool setRelationshipTargets(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                            const PXR_NS::TfToken& relationship, const PXR_NS::SdfPathVector& targets, bool add) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim) || targets.empty()) return false;
    PXR_NS::SdfPathVector current;
    if (const PXR_NS::UsdRelationship existing = prim.GetRelationship(relationship)) existing.GetTargets(&current);
    PXR_NS::SdfPathVector wanted = add ? current : PXR_NS::SdfPathVector();
    for (const PXR_NS::SdfPath& target : targets) {
        if (std::find(wanted.begin(), wanted.end(), target) == wanted.end()) wanted.push_back(target);
    }
    if (wanted == current) return false;
    const QString name = qs(relationship.GetString());
    return undo.apply(stage, (add ? tr("Add Targets to %1 on %2") : tr("Set Targets of %1 on %2")).arg(name, qs(path.GetName())), [&]() {
        PXR_NS::UsdRelationship rel = prim.GetRelationship(relationship);
        if (!rel) rel = prim.CreateRelationship(relationship, /*custom=*/false);
        return rel && rel.SetTargets(wanted);
    });
}

std::optional<anim::PastedAnimation> pasteAnimation(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& attribute,
                                                    const anim::CopiedAnimation& copied, anim::PasteWay way, std::size_t choice,
                                                    const ValueLimits& limits, QString* why) {
    const auto refuse = [why](const QString& reason) {
        if (why) *why = reason;
        return std::optional<anim::PastedAnimation>();
    };
    const PXR_NS::UsdStageRefPtr usd = stage->usdStage();
    const PXR_NS::UsdAttribute target = usd->GetAttributeAtPath(attribute);
    if (!target) return refuse(tr("There is no such attribute"));
    if (!isEditable(target.GetPrim())) return refuse(tr("This prim can't be edited"));
    const bool replace = way == anim::PasteWay::Replace || way == anim::PasteWay::ReplaceFromCurrentFrame;
    const QString description =
        (replace ? tr("Replace Animation of %1") : tr("Merge Animation into %1")).arg(qs(target.GetName().GetString()));
    std::optional<anim::PastedAnimation> pasted;
    std::string reason;
    // The keys go to the edit target, a wider range to the root layer: one step for both.
    const bool done = undo.applyAcrossLayers(stage, {usd->GetEditTarget().GetLayer(), usd->GetRootLayer()}, description, [&]() {
        pasted = anim::pasteAnimation(copied, target, way, stage->time(), choice, limits, &reason);
        if (!pasted) return false;
        anim::growTimeRange(usd, pasted->first, pasted->last);
        return true;
    });
    if (!done || !pasted) return refuse(reason.empty() ? tr("USD refused it") : qs(reason));
    // What no layer holds: the range the app plays, when it has one of its own.
    if (stage->hasPlaybackRange() || !hasAuthoredTimeRange(usd)) {
        const TimeRange range = stage->playbackRange();
        const TimeRange wider = united(range, TimeRange{pasted->first, pasted->last});
        if (!(wider == range)) stage->setPlaybackRange(wider);
    }
    const double here = usd->GetTimeCodesPerSecond();
    if (copied.timeCodesPerSecond > 0.0 && copied.timeCodesPerSecond != here) {
        USDCC_LOG_INFO("usdcc.anim", "{}: keys pasted at the time codes they were copied at, from a stage of {} time codes a second into one of {}",
                       attribute.GetString(), copied.timeCodesPerSecond, here);
    }
    return pasted;
}

bool connectSource(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& receiver,
                   const PXR_NS::SdfPath& source) {
    const PXR_NS::UsdAttribute attribute = stage->usdStage()->GetAttributeAtPath(receiver);
    if (!attribute || !isEditable(attribute.GetPrim()) || !stage->usdStage()->GetAttributeAtPath(source)) return false;
    return undo.apply(stage, tr("Connect %1").arg(qs(attribute.GetName().GetString())), [&]() {
        return PXR_NS::UsdShadeConnectableAPI::ConnectToSource(
            attribute, PXR_NS::UsdShadeConnectionSourceInfo(stage->usdStage(), source));
    });
}

bool disconnectSource(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& receiver) {
    const PXR_NS::UsdAttribute attribute = stage->usdStage()->GetAttributeAtPath(receiver);
    if (!attribute || !isEditable(attribute.GetPrim()) || !attribute.HasAuthoredConnections()) return false;
    return undo.apply(stage, tr("Disconnect %1").arg(qs(attribute.GetName().GetString())), [&]() {
        PXR_NS::UsdShadeConnectableAPI::ClearSources(attribute);
        PXR_NS::SdfPathVector left;
        attribute.GetConnections(&left);
        // Still connected from a weaker layer: say "none" here instead.
        return left.empty() || PXR_NS::UsdShadeConnectableAPI::DisconnectSource(attribute);
    });
}

bool removeSchema(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::string& schema,
                  bool cleanUp) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim)) return false;
    const std::vector<AppliedSchema> schemas = appliedSchemas(prim);
    const auto it = std::find_if(schemas.begin(), schemas.end(), [&](const AppliedSchema& s) { return s.name == schema; });
    if (it == schemas.end() || it->state == AppliedSchema::State::BuiltIn) return false;
    // Before it goes: afterwards the prim no longer says what it defined.
    const PXR_NS::TfTokenVector orphans = cleanUp ? orphanedProperties(prim, schema).inEditTarget : PXR_NS::TfTokenVector();
    return undo.apply(stage, tr("Remove %1 from %2").arg(qs(schema), qs(path.GetName())), [&]() {
        const PXR_NS::UsdPrim p = stage->usdStage()->GetPrimAtPath(path);
        if (!p.RemoveAppliedSchema(PXR_NS::TfToken(schema))) return false;
        for (const PXR_NS::TfToken& name : orphans) {
            // Looked up afresh: removing the schema recomposed the prim.
            if (!stage->usdStage()->GetPrimAtPath(path).RemoveProperty(name)) return false;
        }
        return true;
    });
}

bool addArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, ArcInfo::Type type,
            const std::string& assetPath, const PXR_NS::SdfPath& target) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim) || type == ArcInfo::Type::Variant) return false;
    const bool asset = type == ArcInfo::Type::Reference || type == ArcInfo::Type::Payload;
    if (asset ? assetPath.empty() && target.IsEmpty() : !target.IsAbsolutePath() || !target.IsPrimPath()) return false;
    const QString description =
        tr("Add %1 to %2").arg(tr(arcTypeName(type)), qs(path.GetName()));
    return undo.apply(stage, description, [&]() {
        const PXR_NS::UsdPrim p = stage->usdStage()->GetPrimAtPath(path);
        switch (type) {
            case ArcInfo::Type::Reference: return p.GetReferences().AddReference(PXR_NS::SdfReference(assetPath, target));
            case ArcInfo::Type::Payload: return p.GetPayloads().AddPayload(PXR_NS::SdfPayload(assetPath, target));
            case ArcInfo::Type::Inherit: return p.GetInherits().AddInherit(target);
            case ArcInfo::Type::Specialize: return p.GetSpecializes().AddSpecialize(target);
            case ArcInfo::Type::Variant: return false;
        }
        return false;
    });
}

bool changeArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
               const ArcInfo& changed) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim) || !arc.editable) return false;
    const bool same = changed.assetPath == arc.assetPath && changed.primPath == arc.primPath &&
                      changed.layerOffset == arc.layerOffset;
    if (same) return false;
    return undo.apply(stage, tr("Change %1 on %2").arg(tr(arcTypeName(arc.type)), qs(path.GetName())),
                      [&]() { return editArcEntry(stage->usdStage(), path, arc, &changed); });
}

bool removeArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc) {
    const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(path);
    if (!isEditable(prim) || !arc.editable) return false;
    return undo.apply(stage, tr("Remove %1 from %2").arg(tr(arcTypeName(arc.type)), qs(path.GetName())),
                      [&]() { return editArcEntry(stage->usdStage(), path, arc, nullptr); });
}

bool pointArcInside(const PXR_NS::UsdStageRefPtr& usdStage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                    const PXR_NS::SdfPath& target) {
    if (arc.type != ArcInfo::Type::Reference && arc.type != ArcInfo::Type::Payload) return false;
    ArcInfo inside = arc;
    inside.assetPath.clear();
    inside.primPath = target;
    return editArcEntry(usdStage, path, arc, &inside);
}

QString whyNotConvertArc(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc) {
    if (arc.type != ArcInfo::Type::Reference && arc.type != ArcInfo::Type::Payload) {
        return tr("Only a reference or a payload can be converted");
    }
    if (arc.nested) return tr("It comes from inside another arc");
    if (!arc.editable) return tr("It's written in another layer: %1").arg(qs(arc.layerName));
    if (!stage || !isEditable(stage->usdStage()->GetPrimAtPath(path))) return tr("The prim can't be edited here");
    return {};
}

std::vector<std::string> arcCustomDataKeys(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc) {
    std::vector<std::string> keys;
    if (!stage || arc.type != ArcInfo::Type::Reference) return keys;
    const PXR_NS::SdfPrimSpecHandle spec = stage->usdStage()->GetEditTarget().GetPrimSpecForScenePath(path);
    if (!spec) return keys;
    PXR_NS::SdfReference item;
    if (!findItem(spec->GetReferenceList(), [&](const PXR_NS::SdfReference& r) { return sameAsset(r, arc); }, &item)) return keys;
    for (const auto& entry : item.GetCustomData()) keys.push_back(entry.first);
    return keys;  // a VtDictionary is sorted by key
}

namespace {
// Converts `arcs` as one undo step named `description`, and loads the payloads that makes.
// The load is in the stage's rules and not in a layer, so the step sets the rules as they
// were when undone, and as they became when redone.
int convertEntries(UndoManager& undo, const StageRefPtr& stage, const std::vector<PrimArc>& arcs, const QString& description) {
    const PXR_NS::UsdStageRefPtr usdStage = stage->usdStage();
    struct Rules {
        PXR_NS::UsdStageLoadRules before;
        PXR_NS::UsdStageLoadRules after;
        bool changed = false;
    };
    const auto rules = std::make_shared<Rules>();
    rules->before = usdStage->GetLoadRules();
    int converted = 0;
    const bool ok = undo.applyAcrossLayers(
        stage, {usdStage->GetEditTarget().GetLayer()}, description,
        [&]() {
            PXR_NS::UsdStageLoadRules loaded = rules->before;
            for (const PrimArc& each : arcs) {
                if (!convertArcEntry(usdStage, each.prim, each.arc)) continue;
                ++converted;
                if (each.arc.type == ArcInfo::Type::Reference && !loaded.IsLoaded(each.prim)) {
                    loaded.LoadWithDescendants(each.prim);
                    rules->changed = true;
                }
            }
            if (rules->changed) {
                loaded.Minimize();
                usdStage->SetLoadRules(loaded);
            }
            rules->after = usdStage->GetLoadRules();
            return converted > 0;
        },
        [usdStage, rules](bool undone) {
            if (rules->changed) usdStage->SetLoadRules(undone ? rules->before : rules->after);
        });
    return ok ? converted : 0;
}
}  // namespace

bool convertArc(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc) {
    if (!whyNotConvertArc(stage, path, arc).isEmpty()) return false;
    const bool toPayload = arc.type == ArcInfo::Type::Reference;
    const QString description = (toPayload ? tr("Change Reference to Payload on %1") : tr("Change Payload to Reference on %1"))
                                    .arg(qs(path.GetName()));
    return convertEntries(undo, stage, {PrimArc{path, arc}}, description) == 1;
}

std::vector<PrimArc> arcsOfKind(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths, ArcInfo::Type from) {
    std::vector<PrimArc> arcs;
    if (!stage) return arcs;
    for (const PXR_NS::SdfPath& path : paths) {
        for (ArcInfo& arc : compositionArcs(stage->usdStage()->GetPrimAtPath(path))) {
            if (arc.type == from) arcs.push_back({path, std::move(arc)});
        }
    }
    return arcs;
}

ArcConversion convertArcs(UndoManager& undo, const StageRefPtr& stage, const std::vector<PrimArc>& arcs) {
    ArcConversion result;
    if (!stage || arcs.empty()) return result;
    const ArcInfo::Type from = arcs.front().arc.type;
    std::vector<PrimArc> convertible;
    for (const PrimArc& each : arcs) {
        if (each.arc.type != from) continue;
        if (!whyNotConvertArc(stage, each.prim, each.arc).isEmpty()) {
            ++result.otherLayers;
        } else if (!arcCustomDataKeys(stage, each.prim, each.arc).empty()) {
            ++result.customData;
        } else {
            convertible.push_back(each);
        }
    }
    if (convertible.empty()) return result;
    const QString description =
        from == ArcInfo::Type::Reference ? tr("Convert References to Payloads") : tr("Convert Payloads to References");
    result.converted = convertEntries(undo, stage, convertible, description);
    if (result.converted > 0) {
        std::set<PXR_NS::SdfPath> prims;
        for (const PrimArc& each : convertible) prims.insert(each.prim);
        result.prims = static_cast<int>(prims.size());
    }
    return result;
}

QString ArcConversion::summary(ArcInfo::Type from) const {
    const bool references = from == ArcInfo::Type::Reference;
    QStringList lines;
    if (converted > 0) {
        const QString what = references ? (converted == 1 ? tr("1 reference") : tr("%1 references").arg(converted))
                                        : (converted == 1 ? tr("1 payload") : tr("%1 payloads").arg(converted));
        lines << tr("Converted %1 on %2").arg(what, prims == 1 ? tr("1 prim") : tr("%1 prims").arg(prims));
    } else {
        lines << (references ? tr("No reference was converted") : tr("No payload was converted"));
    }
    if (customData > 0) lines << tr("%1 kept as a reference: a payload can't carry its custom data").arg(customData);
    if (otherLayers > 0) lines << tr("%1 left alone: written in another layer, or inside another arc").arg(otherLayers);
    return lines.join(QLatin1Char('\n'));
}

std::vector<std::pair<QString, QString>> info(const PXR_NS::UsdPrim& prim) {
    std::vector<std::pair<QString, QString>> rows;
    if (!prim) return rows;
    rows.emplace_back(tr("Path"), qs(prim.GetPath().GetString()));
    rows.emplace_back(tr("Type"), prim.GetTypeName().IsEmpty() ? tr("(none)") : qs(prim.GetTypeName().GetString()));
    QStringList schemas;
    for (const PXR_NS::TfToken& schema : prim.GetAppliedSchemas()) schemas << qs(schema.GetString());
    if (!schemas.isEmpty()) rows.emplace_back(tr("Applied schemas"), schemas.join(QStringLiteral(", ")));

    const PXR_NS::SdfSpecifier specifier = prim.GetSpecifier();
    rows.emplace_back(tr("Specifier"), specifier == PXR_NS::SdfSpecifierDef     ? QStringLiteral("def")
                                       : specifier == PXR_NS::SdfSpecifierClass ? QStringLiteral("class")
                                                                                : QStringLiteral("over"));
    PXR_NS::TfToken kind;
    if (PXR_NS::UsdModelAPI(prim).GetKind(&kind) && !kind.IsEmpty()) rows.emplace_back(tr("Kind"), qs(kind.GetString()));

    QStringList state;
    state << (prim.IsActive() ? tr("active") : tr("inactive"));
    if (!prim.IsDefined()) state << tr("undefined");
    if (prim.IsAbstract()) state << tr("abstract");
    if (!prim.GetStage()->FindLoadable(prim.GetPath()).empty()) state << (prim.IsLoaded() ? tr("loaded") : tr("unloaded"));
    if (const PXR_NS::UsdGeomImageable imageable{prim}) {
        state << (imageable.ComputeVisibility() == PXR_NS::UsdGeomTokens->invisible ? tr("invisible") : tr("visible"));
    }
    if (prim.IsInstance()) state << tr("instance of %1").arg(qs(prim.GetPrototype().GetPath().GetString()));
    if (prim.IsInstanceProxy()) state << tr("instance proxy");
    if (prim.IsInPrototype()) state << tr("in a prototype");
    rows.emplace_back(tr("State"), state.join(QStringLiteral(", ")));

    int references = 0, payloads = 0, inherits = 0, specializes = 0;
    for (const PXR_NS::UsdPrimCompositionQueryArc& arc : PXR_NS::UsdPrimCompositionQuery(prim).GetCompositionArcs()) {
        switch (arc.GetArcType()) {
            case PXR_NS::PcpArcTypeReference: ++references; break;
            case PXR_NS::PcpArcTypePayload: ++payloads; break;
            case PXR_NS::PcpArcTypeInherit: ++inherits; break;
            case PXR_NS::PcpArcTypeSpecialize: ++specializes; break;
            default: break;
        }
    }
    rows.emplace_back(tr("Composition"), tr("%1 references, %2 payloads, %3 inherits, %4 specializes")
                                             .arg(references)
                                             .arg(payloads)
                                             .arg(inherits)
                                             .arg(specializes));
    QStringList variants;
    const PXR_NS::UsdVariantSets sets = prim.GetVariantSets();
    for (const std::string& name : sets.GetNames()) {
        const std::string selection = sets.GetVariantSelection(name);
        variants << QStringLiteral("%1 = %2").arg(qs(name), selection.empty() ? tr("(none)") : qs(selection));
    }
    if (!variants.isEmpty()) rows.emplace_back(tr("Variants"), variants.join(QStringLiteral(", ")));

    QStringList layers;
    for (const PXR_NS::SdfPrimSpecHandle& spec : prim.GetPrimStack()) {
        const QString layer = qs(spec->GetLayer()->GetIdentifier());
        if (!layers.contains(layer)) layers << layer;
    }
    rows.emplace_back(tr("Defined in"), layers.join(QLatin1Char('\n')));

    const auto children = prim.GetFilteredChildren(PXR_NS::UsdTraverseInstanceProxies(PXR_NS::UsdPrimAllPrimsPredicate));
    rows.emplace_back(tr("Children"), QString::number(std::distance(children.begin(), children.end())));
    return rows;
}

QString infoText(const PXR_NS::UsdPrim& prim) {
    QStringList lines;
    for (const auto& [label, value] : info(prim)) {
        lines << QStringLiteral("%1: %2").arg(label, QString(value).replace(QLatin1Char('\n'), QStringLiteral("\n    ")));
    }
    return lines.join(QLatin1Char('\n'));
}

}  // namespace usdcc::usd::prim_actions
