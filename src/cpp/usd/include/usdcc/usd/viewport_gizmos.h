#pragma once

// What the viewport's lights (light_gizmos.h, docs/done/VIEWPORT_LIGHTS.md) and cameras
// (camera_gizmos.h, docs/done/VIEWPORT_CAMERA.md §11) have in common: prims Hydra draws nothing
// for, drawn as world-space lines built from their attributes, which a click can hit. The
// view they're built for, one prim's lines, the click, and the cache that keeps a stage's
// descriptions between frames. No Qt in here.

#include "usdcc/core/export.h"

#include "usdcc/tools/tool.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/notice.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/tf/weakBase.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/notice.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/timeCode.h>
#include <pxr/usd/usdGeom/xformCache.h>

#include <optional>
#include <utility>
#include <vector>

namespace usdcc::usd {

// What the gizmos are seen through and drawn with.
struct GizmoView {
    PXR_NS::GfMatrix4d viewMatrix{1.0};
    PXR_NS::GfMatrix4d projMatrix{1.0};
    PXR_NS::GfVec2d viewport{1.0, 1.0};  // in pixels
    double symbolPixels = 28.0;          // across half a symbol
    PXR_NS::GfVec4f selectionColor{1.0f, 0.65f, 0.0f, 1.0f};
    PXR_NS::GfVec3f background{0.11f, 0.11f, 0.12f};  // lines too close to it are moved away
    std::vector<PXR_NS::SdfPath> selection;

    // How much of the stage's world a pixel covers at `point`. The same everywhere in an
    // orthographic view.
    USDCC_USD_UI_API double worldPerPixel(const PXR_NS::GfVec3d& point) const;
};

// One prim's lines, in world space.
struct PrimGizmo {
    PXR_NS::SdfPath path;
    bool selected = false;  // it, or a prim above it: drawn in the selection's color
    usdcc::tools::GizmoGeometry geometry;
};

// The gizmo a click at `ndc` (-1 to 1 on both axes) is on: one with a line within
// `tolerancePixels` of it, the nearest to the eye of those. `depth` is how far in front of
// the eye the line is there, along the view's axis.
struct GizmoHit {
    PXR_NS::SdfPath path;
    double depth = 0.0;
};
USDCC_USD_UI_API std::optional<GizmoHit> pickGizmo(const std::vector<PrimGizmo>& gizmos, const GizmoView& view,
                                                   const PXR_NS::GfVec2d& ndc, double tolerancePixels);

namespace gizmos {

// Whether the viewport draws `prim` at `time`: not invisible, and of one of `purposes`
// (none: default and proxy, what a viewport shows unless told otherwise).
USDCC_USD_UI_API bool isShown(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time, const PXR_NS::TfTokenVector& purposes);

// `color`, or nearer to white or black when it wouldn't show on `background`.
USDCC_USD_UI_API PXR_NS::GfVec3f readableColor(const PXR_NS::GfVec3f& color, const PXR_NS::GfVec3f& background);

// Whether `path` or a prim above it is in `selection`.
USDCC_USD_UI_API bool isSelected(const PXR_NS::SdfPath& path, const std::vector<PXR_NS::SdfPath>& selection);

// Half a metre in `stage`'s units: how far each way Fit to View frames round a prim that
// is drawn as a symbol, which has no size of its own.
USDCC_USD_UI_API double symbolExtent(const PXR_NS::UsdStageRefPtr& stage);

}  // namespace gizmos

// A stage's descriptions of one kind of prim (its lights, its cameras), kept between
// frames: a viewport redraws far more often than they change. Which prims they are is
// found again (`find`, a traversal of the stage) when the stage's prims change, and what
// they say is read again (`describe`) after any change and at another time.
template <typename Desc>
class PrimDescCache : public PXR_NS::TfWeakBase {
public:
    using Find = std::vector<PXR_NS::SdfPath> (*)(const PXR_NS::UsdStageRefPtr&);
    using Describe = std::optional<Desc> (*)(const PXR_NS::UsdPrim&, PXR_NS::UsdTimeCode, const PXR_NS::TfTokenVector&,
                                             PXR_NS::UsdGeomXformCache&);

    PrimDescCache(Find find, Describe describe) : m_find(find), m_describe(describe) {}
    ~PrimDescCache() { PXR_NS::TfNotice::Revoke(m_key); }
    PrimDescCache(const PrimDescCache&) = delete;
    PrimDescCache& operator=(const PrimDescCache&) = delete;

    const std::vector<Desc>& get(const PXR_NS::UsdStageRefPtr& stage, PXR_NS::UsdTimeCode time,
                                 const PXR_NS::TfTokenVector& purposes) {
        if (PXR_NS::UsdStageWeakPtr(stage) != m_stage) {
            PXR_NS::TfNotice::Revoke(m_key);
            m_stage = stage;
            m_pathsDirty = true;
            if (stage) {
                m_key = PXR_NS::TfNotice::Register(PXR_NS::TfCreateWeakPtr(this), &PrimDescCache::onChanged,
                                                   PXR_NS::UsdStageWeakPtr(stage));
            }
        }
        if (m_pathsDirty) {
            m_paths = stage ? m_find(stage) : std::vector<PXR_NS::SdfPath>();
            m_pathsDirty = false;
            m_dirty = true;
        }
        if (m_dirty || time != m_time || purposes != m_purposes) {
            m_descs.clear();
            if (stage) {
                PXR_NS::UsdGeomXformCache xforms(time);
                for (const PXR_NS::SdfPath& path : m_paths) {
                    if (std::optional<Desc> desc = m_describe(stage->GetPrimAtPath(path), time, purposes, xforms)) {
                        m_descs.push_back(std::move(*desc));
                    }
                }
            }
            m_time = time;
            m_purposes = purposes;
            m_dirty = false;
        }
        return m_descs;
    }

private:
    void onChanged(const PXR_NS::UsdNotice::ObjectsChanged& notice, const PXR_NS::UsdStageWeakPtr&) {
        // Prims came, went or changed what they are: which of them count is to find again.
        if (!notice.GetResyncedPaths().empty()) m_pathsDirty = true;
        m_dirty = true;
    }

    Find m_find;
    Describe m_describe;
    PXR_NS::UsdStageWeakPtr m_stage;
    PXR_NS::UsdTimeCode m_time = PXR_NS::UsdTimeCode::Default();
    PXR_NS::TfTokenVector m_purposes;
    bool m_pathsDirty = true;
    bool m_dirty = true;
    PXR_NS::TfNotice::Key m_key;
    std::vector<PXR_NS::SdfPath> m_paths;
    std::vector<Desc> m_descs;
};

}  // namespace usdcc::usd
