#pragma once

#include <pxr/base/gf/range3d.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/timeCode.h>

#include <optional>
#include <vector>

namespace usdcc::usd {

// The world-space box around what the viewport draws of `paths`' prims (the geometry of
// `purposes`, visible prims only), at `time`; around the whole stage when `paths` is
// empty. No purposes: default and proxy, what a viewport shows unless told otherwise
// (viewportPurposes()). Prims with no bounds (a scope, a material, an invisible mesh, a
// missing path) add nothing; nullopt when none of them has any. Quick: it takes the extents
// the stage authors at their word. Qt-free.
std::optional<PXR_NS::GfRange3d> sceneBounds(const PXR_NS::UsdStagePtr& stage,
                                             const std::vector<PXR_NS::SdfPath>& paths,
                                             PXR_NS::UsdTimeCode time = PXR_NS::UsdTimeCode::Default(),
                                             const PXR_NS::TfTokenVector& purposes = {});

// As sceneBounds(), but measured: a mesh's box is the one round its points at `time`, posed by
// its skeleton if it has one, whatever extent is authored. An exporter may author one far too
// large, and a skinned mesh's is of its rest pose at best. What Fit to View frames
// (HydraViewportWindow::frameBox()). Blend shapes aren't applied. The same as sceneBounds()
// when there is too much geometry to measure at a key press.
std::optional<PXR_NS::GfRange3d> measuredBounds(const PXR_NS::UsdStagePtr& stage,
                                                const std::vector<PXR_NS::SdfPath>& paths,
                                                PXR_NS::UsdTimeCode time = PXR_NS::UsdTimeCode::Default(),
                                                const PXR_NS::TfTokenVector& purposes = {});

// The world-space box around `prim` and everything under it at `time`, whether or not it's
// visible: what the Attribute Editor shows as its bounding volume. Default, render and proxy
// geometry; a guide's own box too, but not the guides under another prim. nullopt for a prim
// with no bounds.
std::optional<PXR_NS::GfRange3d> primBounds(const PXR_NS::UsdPrim& prim, PXR_NS::UsdTimeCode time);

}  // namespace usdcc::usd
