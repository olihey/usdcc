#pragma once

// What a thumbnail of a USD file shows, and from where (docs/in-progress/ASSET_BROWSER.md §4.2): a
// model through the file's own camera or one fixed view of its bounds, a material on a shape, both
// under one HDRI. usdcc/usd/render/thumbnail_renderer.h draws it. Qt-free.

#include "usdcc/usd/private_stage.h"
#include "usdcc/usd/shading_preview.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/range3d.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/timeCode.h>

#include <memory>
#include <string>

namespace usdcc::usd {

// Where a square picture is taken from.
struct ThumbnailView {
    PXR_NS::GfMatrix4d view{1.0};
    PXR_NS::GfMatrix4d projection{1.0};
};
// All of `bounds` from the front, the right and above, as large as it fits.
ThumbnailView thumbnailViewOf(const PXR_NS::GfRange3d& bounds, bool zUp);

struct ThumbnailScene {
    PXR_NS::UsdStageRefPtr stage;  // null when there is nothing to show
    std::string why;               // then: the reason
    ThumbnailView view;
    PXR_NS::UsdTimeCode time;
    bool proxies = false;      // there is nothing but proxies: they are drawn
    PXR_NS::SdfPath camera;    // the file's, if it is seen through one
    PXR_NS::SdfPath material;  // the material, if that is what is shown
    // Keeps a material's stage.
    std::unique_ptr<ShadingPreviewStage> onShape;
};

// `file` is lit in its session layer. A file is a material's when its default prim is one, or when
// it has nothing else to show. `shape`: the layer a material is shown on, its default prim, by its
// path or identifier. `hdri` lights both, in place of the file's own lights.
ThumbnailScene makeThumbnailScene(const PrivateStage& file, const std::string& shape, const std::string& hdri);

}  // namespace usdcc::usd
