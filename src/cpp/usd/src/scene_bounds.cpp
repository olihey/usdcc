#include "usdcc/usd/scene_bounds.h"

#include <pxr/base/gf/bbox3d.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/primFlags.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/bboxCache.h>
#include <pxr/usd/usdGeom/boundable.h>
#include <pxr/usd/usdGeom/imageable.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/modelAPI.h>
#include <pxr/usd/usdGeom/pointBased.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformCache.h>
#include <pxr/usd/usdSkel/binding.h>
#include <pxr/usd/usdSkel/cache.h>
#include <pxr/usd/usdSkel/root.h>
#include <pxr/usd/usdSkel/skeleton.h>
#include <pxr/usd/usdSkel/skeletonQuery.h>
#include <pxr/usd/usdSkel/skinningQuery.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <utility>

namespace usdcc::usd {

namespace {
// What measuredBounds() reads at most: beyond either, a key press would be felt to wait.
constexpr std::size_t kMaxMeasuredPrims = 50'000;
constexpr std::size_t kMaxMeasuredPoints = 10'000'000;

bool isFinite(const PXR_NS::GfVec3d& v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

bool isUsable(const PXR_NS::GfRange3d& range) {
    return !range.IsEmpty() && isFinite(range.GetMin()) && isFinite(range.GetMax());
}

PXR_NS::TfTokenVector drawnPurposes(const PXR_NS::TfTokenVector& purposes) {
    // The purposes the viewport draws (by default UsdImagingGLRenderParams shows proxies,
    // not render or guide geometry).
    return purposes.empty() ? PXR_NS::TfTokenVector{PXR_NS::UsdGeomTokens->default_, PXR_NS::UsdGeomTokens->proxy} : purposes;
}

// Poses the points of skinned prims at one time, reading each skeleton root once.
class Skinning {
public:
    Skinning(PXR_NS::UsdTimeCode time, PXR_NS::Usd_PrimFlagsPredicate predicate) : m_time(time), m_predicate(predicate) {}

    // Moves `points` of `prim` to where its skeleton puts them, in the space of the prim this
    // returns (the skeleton). An invalid prim, and the points as they were, if it isn't skinned.
    PXR_NS::UsdPrim pose(const PXR_NS::UsdPrim& prim, PXR_NS::VtVec3fArray& points) {
        const PXR_NS::UsdSkelRoot root = PXR_NS::UsdSkelRoot::Find(prim);
        if (!root) return {};
        if (m_roots.insert(root.GetPath()).second) read(root);
        const auto found = m_skeletons.find(prim.GetPath());
        if (found == m_skeletons.end()) return {};
        const PXR_NS::UsdSkelSkinningQuery skinning = m_cache.GetSkinningQuery(prim);
        PXR_NS::VtMatrix4dArray joints;
        PXR_NS::VtVec3fArray posed = points;
        if (!skinning || !skinning.HasJointInfluences() ||
            !m_cache.GetSkelQuery(found->second).ComputeSkinningTransforms(&joints, m_time) ||
            !skinning.ComputeSkinnedPoints(joints, &posed, m_time)) {
            return {};
        }
        points = std::move(posed);
        return found->second.GetPrim();
    }

private:
    void read(const PXR_NS::UsdSkelRoot& root) {
        std::vector<PXR_NS::UsdSkelBinding> bindings;
        if (!m_cache.Populate(root, m_predicate) || !m_cache.ComputeSkelBindings(root, &bindings, m_predicate)) return;
        for (const PXR_NS::UsdSkelBinding& binding : bindings) {
            for (const PXR_NS::UsdSkelSkinningQuery& target : binding.GetSkinningTargets()) {
                m_skeletons.insert_or_assign(target.GetPrim().GetPath(), binding.GetSkeleton());
            }
        }
    }

    PXR_NS::UsdTimeCode m_time;
    PXR_NS::Usd_PrimFlagsPredicate m_predicate;
    PXR_NS::UsdSkelCache m_cache;
    std::set<PXR_NS::SdfPath> m_roots;
    std::map<PXR_NS::SdfPath, PXR_NS::UsdSkelSkeleton> m_skeletons;  // by the prim it moves
};

// Whether the bounding box cache knows best what stands for `prim` and all under it: an
// unloaded payload (its extents hint), a model drawn as a box or cards, a point instancer, and
// geometry that isn't a mesh, whose size isn't only its points.
bool isMeasuredWhole(const PXR_NS::UsdPrim& prim) {
    if (!prim.IsLoaded()) return true;
    if (prim.HasAPI<PXR_NS::UsdGeomModelAPI>()) {
        const PXR_NS::TfToken mode = PXR_NS::UsdGeomModelAPI(prim).ComputeModelDrawMode();
        if (!mode.IsEmpty() && mode != PXR_NS::UsdGeomTokens->default_) return true;
    }
    return prim.IsA<PXR_NS::UsdGeomBoundable>() && !prim.IsA<PXR_NS::UsdSkelRoot>();
}
}  // namespace

std::optional<PXR_NS::GfRange3d> sceneBounds(const PXR_NS::UsdStagePtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                                             PXR_NS::UsdTimeCode time, const PXR_NS::TfTokenVector& purposes) {
    if (!stage) return std::nullopt;
    // Invisible prims have no bounds in the cache.
    PXR_NS::UsdGeomBBoxCache cache(time, drawnPurposes(purposes), /*useExtentsHint=*/true);

    std::vector<PXR_NS::UsdPrim> prims;
    if (paths.empty()) {
        prims.push_back(stage->GetPseudoRoot());
    } else {
        for (const PXR_NS::SdfPath& path : paths) {
            if (const PXR_NS::UsdPrim prim = stage->GetPrimAtPath(path.GetPrimPath())) prims.push_back(prim);
        }
    }

    PXR_NS::GfRange3d bounds;  // empty
    for (const PXR_NS::UsdPrim& prim : prims) {
        // The cache leaves out invisible descendants, not an invisible prim asked for itself.
        if (const PXR_NS::UsdGeomImageable imageable{prim};
            imageable && imageable.ComputeVisibility(time) == PXR_NS::UsdGeomTokens->invisible) {
            continue;
        }
        const PXR_NS::GfRange3d range = cache.ComputeWorldBound(prim).ComputeAlignedRange();
        if (!isUsable(range)) continue;
        bounds.UnionWith(range);
    }
    if (bounds.IsEmpty()) return std::nullopt;
    return bounds;
}

std::optional<PXR_NS::GfRange3d> measuredBounds(const PXR_NS::UsdStagePtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                                                PXR_NS::UsdTimeCode time, const PXR_NS::TfTokenVector& purposes) {
    if (!stage) return std::nullopt;
    const PXR_NS::TfTokenVector drawn = drawnPurposes(purposes);
    const PXR_NS::Usd_PrimFlagsPredicate predicate = PXR_NS::UsdTraverseInstanceProxies(
        PXR_NS::UsdPrimIsActive && PXR_NS::UsdPrimIsDefined && !PXR_NS::UsdPrimIsAbstract);
    PXR_NS::UsdGeomBBoxCache cache(time, drawn, /*useExtentsHint=*/true);
    PXR_NS::UsdGeomXformCache xforms(time);
    Skinning skinning(time, predicate);

    PXR_NS::SdfPathVector roots;
    if (paths.empty()) roots.push_back(PXR_NS::SdfPath::AbsoluteRootPath());
    for (const PXR_NS::SdfPath& path : paths) roots.push_back(path.GetPrimPath());
    PXR_NS::SdfPath::RemoveDescendentPaths(&roots);

    PXR_NS::GfRange3d bounds;  // empty
    std::size_t primCount = 0;
    std::size_t pointCount = 0;
    for (const PXR_NS::SdfPath& path : roots) {
        const PXR_NS::UsdPrim root = stage->GetPrimAtPath(path);
        if (!root) continue;
        if (const PXR_NS::UsdGeomImageable imageable{root};
            imageable && imageable.ComputeVisibility(time) == PXR_NS::UsdGeomTokens->invisible) {
            continue;
        }
        const PXR_NS::UsdPrimRange range(root, predicate);
        for (auto it = range.begin(); it != range.end(); ++it) {
            if (++primCount > kMaxMeasuredPrims) return sceneBounds(stage, paths, time, purposes);
            const PXR_NS::UsdPrim& prim = *it;
            const PXR_NS::UsdGeomImageable imageable(prim);
            PXR_NS::TfToken visibility;
            if (imageable && imageable.GetVisibilityAttr().Get(&visibility, time) &&
                visibility == PXR_NS::UsdGeomTokens->invisible) {
                it.PruneChildren();
                continue;
            }

            PXR_NS::VtVec3fArray points;
            PXR_NS::GfRange3d box;
            if (const PXR_NS::UsdGeomMesh mesh{prim}; mesh && mesh.GetPointsAttr().Get(&points, time) && !points.empty()) {
                if (std::ranges::find(drawn, imageable.ComputePurpose()) == drawn.end()) continue;
                pointCount += points.size();
                if (pointCount > kMaxMeasuredPoints) return sceneBounds(stage, paths, time, purposes);
                const PXR_NS::UsdPrim skeleton = skinning.pose(prim, points);
                PXR_NS::VtVec3fArray extent;
                if (!PXR_NS::UsdGeomPointBased::ComputeExtent(points, &extent) || extent.size() != 2) continue;
                const PXR_NS::GfRange3d local{PXR_NS::GfVec3d(extent[0]), PXR_NS::GfVec3d(extent[1])};
                const PXR_NS::GfMatrix4d toWorld = xforms.GetLocalToWorldTransform(skeleton ? skeleton : prim);
                box = PXR_NS::GfBBox3d(local, toWorld).ComputeAlignedRange();
            } else if (!prim.IsPseudoRoot() && isMeasuredWhole(prim)) {
                box = cache.ComputeWorldBound(prim).ComputeAlignedRange();
                it.PruneChildren();
            }
            if (isUsable(box)) bounds.UnionWith(box);
        }
    }
    // A selected prim the walk leaves out, such as a class, may still have a box.
    if (bounds.IsEmpty()) return sceneBounds(stage, paths, time, purposes);
    return bounds;
}

std::optional<PXR_NS::GfRange3d> primBounds(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time) {
    if (!prim || !prim.IsActive()) return std::nullopt;
    PXR_NS::TfTokenVector purposes{PXR_NS::UsdGeomTokens->default_, PXR_NS::UsdGeomTokens->render,
                                   PXR_NS::UsdGeomTokens->proxy};
    if (const PXR_NS::UsdGeomImageable imageable{prim};
        imageable && imageable.ComputePurpose() == PXR_NS::UsdGeomTokens->guide) {
        purposes.push_back(PXR_NS::UsdGeomTokens->guide);
    }
    PXR_NS::UsdGeomBBoxCache cache(time, purposes, /*useExtentsHint=*/true, /*ignoreVisibility=*/true);
    const PXR_NS::GfRange3d range = cache.ComputeWorldBound(prim).ComputeAlignedRange();
    if (!isUsable(range)) return std::nullopt;
    return range;
}

}  // namespace usdcc::usd
