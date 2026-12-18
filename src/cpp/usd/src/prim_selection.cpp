#include "usdcc/usd/prim_selection.h"

#include <pxr/usd/kind/registry.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/boundable.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/modelAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <algorithm>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace usdcc::usd::prim_selection {

namespace {

// What the Outliner shows (usd_prim_tree_model.cpp's kChildren).
template <class Visit>
void forEachPrim(const PXR_NS::UsdStageRefPtr& stage, Visit&& visit) {
    if (!stage) return;
    const auto predicate = PXR_NS::UsdTraverseInstanceProxies(PXR_NS::UsdPrimAllPrimsPredicate);
    for (const PXR_NS::UsdPrim& prim : PXR_NS::UsdPrimRange(stage->GetPseudoRoot(), predicate)) {
        if (prim.IsPseudoRoot()) continue;
        visit(prim);
    }
}

// Whether Hydra may draw something for `prim` itself, besides its children: what keeps
// it from standing in for them in highlightCover().
bool drawsItself(const PXR_NS::UsdPrim& prim) {
    if (prim.IsPseudoRoot()) return false;
    if (prim.IsA<PXR_NS::UsdGeomBoundable>()) return true;  // a gprim, a PointInstancer, a SkelRoot
    // Cards, a box or the like in place of its children, drawn at the prim: as UsdImaging
    // decides it (UsdImagingGeomModelAPIAdapter, UsdImagingDrawModeSceneIndex), for a
    // prim with GeomModelAPI that applies a draw mode (a component does) other than
    // default, its own or the nearest ancestor's.
    if (!prim.HasAPI<PXR_NS::UsdGeomModelAPI>()) return false;
    bool apply = false;
    PXR_NS::UsdGeomModelAPI(prim).GetModelApplyDrawModeAttr().Get(&apply);
    if (!apply && !PXR_NS::UsdModelAPI(prim).IsKind(PXR_NS::KindTokens->component)) return false;
    for (PXR_NS::UsdPrim at = prim; at && !at.IsPseudoRoot(); at = at.GetParent()) {
        const PXR_NS::UsdAttribute mode = at.GetAttribute(PXR_NS::UsdGeomTokens->modelDrawMode);
        PXR_NS::TfToken value;
        if (mode && mode.HasAuthoredValue() && mode.Get(&value) && !value.IsEmpty() && value != PXR_NS::UsdGeomTokens->inherited) {
            return value != PXR_NS::UsdGeomTokens->default_;
        }
    }
    return false;
}

// Whether `prim` has exactly `count` children, those the Outliner lists.
bool hasChildCount(const PXR_NS::UsdPrim& prim, std::size_t count) {
    std::size_t children = 0;
    for ([[maybe_unused]] const PXR_NS::UsdPrim& child :
         prim.GetFilteredChildren(PXR_NS::UsdTraverseInstanceProxies(PXR_NS::UsdPrimAllPrimsPredicate))) {
        if (++children > count) return false;
    }
    return children == count;
}

// "CollectionAPI:ferns" -> "CollectionAPI".
std::string schemaName(const std::string& applied) { return applied.substr(0, applied.find(':')); }

}  // namespace

std::vector<PXR_NS::SdfPath> allPrims(const PXR_NS::UsdStageRefPtr& stage) {
    return primsWhere(stage, [](const PXR_NS::UsdPrim&) { return true; });
}

std::vector<PXR_NS::SdfPath> primsWhere(const PXR_NS::UsdStageRefPtr& stage,
                                        const std::function<bool(const PXR_NS::UsdPrim&)>& test) {
    std::vector<PXR_NS::SdfPath> paths;
    forEachPrim(stage, [&](const PXR_NS::UsdPrim& prim) {
        if (test(prim)) paths.push_back(prim.GetPath());
    });
    return paths;
}

std::vector<PXR_NS::SdfPath> inverted(const PXR_NS::UsdStageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selected) {
    const std::set<PXR_NS::SdfPath> skip(selected.begin(), selected.end());
    return primsWhere(stage, [&](const PXR_NS::UsdPrim& prim) { return !skip.count(prim.GetPath()); });
}

std::vector<PXR_NS::SdfPath> primsOfType(const PXR_NS::UsdStageRefPtr& stage, const std::string& type) {
    return primsWhere(stage, [&](const PXR_NS::UsdPrim& prim) { return prim.GetTypeName().GetString() == type; });
}

bool hasSchema(const PXR_NS::UsdPrim& prim, const std::string& schema) {
    const PXR_NS::TfTokenVector applied = prim.GetAppliedSchemas();
    return std::any_of(applied.begin(), applied.end(),
                       [&](const PXR_NS::TfToken& name) { return schemaName(name.GetString()) == schema; });
}

std::vector<PXR_NS::SdfPath> primsWithSchema(const PXR_NS::UsdStageRefPtr& stage, const std::string& schema) {
    return primsWhere(stage, [&](const PXR_NS::UsdPrim& prim) { return hasSchema(prim, schema); });
}

Counts count(const PXR_NS::UsdStageRefPtr& stage) {
    Counts counts;
    forEachPrim(stage, [&](const PXR_NS::UsdPrim& prim) {
        ++counts.types[prim.GetTypeName().GetString()];
        // A multiple-apply schema with two instances is still one prim with it.
        std::set<std::string> schemas;
        for (const PXR_NS::TfToken& applied : prim.GetAppliedSchemas()) schemas.insert(schemaName(applied.GetString()));
        for (const std::string& schema : schemas) ++counts.schemas[schema];
    });
    return counts;
}

std::vector<PXR_NS::SdfPath> highlightCover(const PXR_NS::UsdStageRefPtr& stage,
                                            const std::vector<PXR_NS::SdfPath>& selection) {
    std::vector<PXR_NS::SdfPath> cover;
    if (!stage) return cover;
    const std::unordered_set<PXR_NS::SdfPath, PXR_NS::SdfPath::Hash> selected(selection.begin(), selection.end());
    // Those under no other selected path, by depth ("/" is 0).
    std::vector<std::vector<PXR_NS::SdfPath>> levels;
    for (const PXR_NS::SdfPath& path : selected) {
        if (!path.IsAbsoluteRootOrPrimPath()) continue;
        bool under = false;
        for (PXR_NS::SdfPath up = path.GetParentPath(); !up.IsEmpty() && !under; up = up.GetParentPath()) {
            under = selected.count(up) > 0;
        }
        if (under || !stage->GetPrimAtPath(path)) continue;
        const std::size_t depth = path.GetPathElementCount();
        if (levels.size() <= depth) levels.resize(depth + 1);
        levels[depth].push_back(path);
    }
    // Deepest first: a parent standing in for its children may then stand in, with its
    // siblings, for its own parent.
    for (std::size_t depth = levels.size(); depth-- > 1;) {
        std::unordered_map<PXR_NS::SdfPath, std::size_t, PXR_NS::SdfPath::Hash> children;
        for (const PXR_NS::SdfPath& path : levels[depth]) ++children[path.GetParentPath()];
        std::unordered_set<PXR_NS::SdfPath, PXR_NS::SdfPath::Hash> parents;
        for (const auto& [parent, count] : children) {
            const PXR_NS::UsdPrim prim = stage->GetPrimAtPath(parent);
            if (prim && !drawsItself(prim) && hasChildCount(prim, count)) {
                parents.insert(parent);
                levels[depth - 1].push_back(parent);
            }
        }
        for (PXR_NS::SdfPath& path : levels[depth]) {
            if (!parents.count(path.GetParentPath())) cover.push_back(std::move(path));
        }
    }
    if (!levels.empty()) cover.insert(cover.end(), levels[0].begin(), levels[0].end());
    std::sort(cover.begin(), cover.end());
    return cover;
}

std::map<PXR_NS::SdfPath, PXR_NS::VtIntArray> subsetFaces(const PXR_NS::UsdStageRefPtr& stage,
                                                          const std::vector<PXR_NS::SdfPath>& selection,
                                                          PXR_NS::UsdTimeCode time) {
    std::map<PXR_NS::SdfPath, std::set<int>> faces;
    if (!stage) return {};
    for (const PXR_NS::SdfPath& path : selection) {
        const PXR_NS::UsdGeomSubset subset(stage->GetPrimAtPath(path));
        if (!subset || subset.GetPrim().IsInstanceProxy()) continue;
        PXR_NS::TfToken elementType;
        if (!subset.GetElementTypeAttr().Get(&elementType) || elementType != PXR_NS::UsdGeomTokens->face) continue;
        const PXR_NS::UsdGeomMesh mesh(subset.GetPrim().GetParent());
        PXR_NS::VtIntArray indices;
        if (!mesh || !subset.GetIndicesAttr().Get(&indices, time)) continue;
        std::set<int>& kept = faces[mesh.GetPath()];
        for (const int index : indices) {
            if (index >= 0) kept.insert(index);
        }
    }
    std::map<PXR_NS::SdfPath, PXR_NS::VtIntArray> result;
    for (const auto& [mesh, kept] : faces) {
        if (!kept.empty()) result[mesh] = PXR_NS::VtIntArray(kept.begin(), kept.end());
    }
    return result;
}

}  // namespace usdcc::usd::prim_selection
