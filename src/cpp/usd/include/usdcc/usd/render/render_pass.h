#pragma once

// A stage's RenderPass prims (docs/in-progress/RENDER_PASSES.md): which objects a render has, and
// the RenderSettings and renderer it renders with. Read for final renders and the viewport, and
// edited by the Render Settings panel's Pass tab. The renderer applies a pass itself, as far
// as it supports it: nothing here changes a stage but the functions that edit a pass.

#include "usdcc/core/export.h"

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::render {

// What a render needs of a pass, besides the prim itself.
struct USDCC_RENDER_API RenderPassInfo {
    PXR_NS::SdfPath path;
    std::string name;
    PXR_NS::SdfPath settings;  // its renderSource, a RenderSettings prim; empty: none authored
    // Its hydra:rendererName as a FinalRenderer id: usdrecord takes the plugin's id or its
    // display name there. As authored when no renderer has it; empty: none authored.
    std::string renderer;
};

// The stage's RenderPass prims, in the order they appear.
USDCC_RENDER_API std::vector<PXR_NS::SdfPath> renderPassPrims(const PXR_NS::UsdStagePtr& stage);

// Those of them to render, for all passes at once: not the ones another program renders.
USDCC_RENDER_API std::vector<PXR_NS::SdfPath> passesToRender(const PXR_NS::UsdStagePtr& stage);

// The pass at `path`, or nothing with `error` saying why it can't be rendered: it isn't there
// or isn't a RenderPass, its renderSource isn't a RenderSettings of the stage, or another
// program renders it (it has a fileName).
USDCC_RENDER_API std::optional<RenderPassInfo> readRenderPass(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path,
                                                              std::string* error);

// Whether the pass at `pass` prunes the prim at `path`, by its own path or an ancestor's.
USDCC_RENDER_API bool passPrunes(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& pass, const PXR_NS::SdfPath& path);

// The stage's lights that are in the render of the pass at `pass` (empty: no pass), neither
// pruned nor left out of its renderVisibility, or with `leftOut` the others. Lights inside
// native instances aren't counted.
USDCC_RENDER_API std::vector<PXR_NS::SdfPath> passLights(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& pass,
                                                         bool leftOut = false);

// --- The Pass tab's lists -----------------------------------------------------------

// Which objects a pass renders: its renderVisibility as the panel offers it.
enum class PassObjects {
    Everything,
    Except,  // all but the list (excludes)
    Only     // the list alone (includeRoot off, includes)
};

enum class PassList {
    Objects,           // renderVisibility's, by PassObjects
    Removed,           // prune's includes
    HiddenFromCamera,  // cameraVisibility's excludes
    Holdout            // matte's includes
};

// One of a pass's collections, as a list of paths where it is one.
struct USDCC_RENDER_API PassListState {
    enum class Form {
        Paths,
        Expression,  // a membershipExpression
        Custom       // something the lists can't show: both includes and excludes, say
    } form = Form::Paths;
    std::vector<PXR_NS::SdfPath> paths;
    std::string expression;

    bool operator==(const PassListState&) const = default;
};

USDCC_RENDER_API PassObjects passObjects(const PXR_NS::UsdPrim& pass);
USDCC_RENDER_API PassListState passList(const PXR_NS::UsdPrim& pass, PassList list);

// The edits below go to the stage's edit target, and return false when `pass` isn't a RenderPass.

// Changes which objects render. The paths listed stay, so that Except turns into Only with
// the same objects; Everything clears them.
USDCC_RENDER_API bool setPassObjects(const PXR_NS::UsdPrim& pass, PassObjects objects);
// Makes `list` these paths, whatever it was. For Objects with Everything it means Except.
USDCC_RENDER_API bool setPassPaths(const PXR_NS::UsdPrim& pass, PassList list, const std::vector<PXR_NS::SdfPath>& paths);
// Makes `list` an expression; an empty one clears it. False too for one that doesn't parse, and
// for HiddenFromCamera, whose collection is what the camera does see. For Objects it means Only.
USDCC_RENDER_API bool setPassExpression(const PXR_NS::UsdPrim& pass, PassList list, const std::string& expression);
// The pass's renderSource and hydra:rendererName as they are, without readRenderPass()'s checks.
USDCC_RENDER_API PXR_NS::SdfPath passSettings(const PXR_NS::UsdPrim& pass);
USDCC_RENDER_API std::string passRenderer(const PXR_NS::UsdPrim& pass);
// An empty path clears it: the stage's default settings.
USDCC_RENDER_API bool setPassSettings(const PXR_NS::UsdPrim& pass, const PXR_NS::SdfPath& settings);
// An empty renderer clears it: the settings' renderer.
USDCC_RENDER_API bool setPassRenderer(const PXR_NS::UsdPrim& pass, const std::string& renderer);

// The topmost prims USD says are in `list`, for Objects those that render. At most `limit`.
USDCC_RENDER_API std::vector<PXR_NS::SdfPath> passMembers(const PXR_NS::UsdPrim& pass, PassList list, std::size_t limit);
// How many prims there are at and under `path`, into instances, counted up to `limit`.
USDCC_RENDER_API std::size_t countPrims(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path, std::size_t limit);

// Defines a RenderPass at /Render/<name> (or a free name beside it) that renders everything
// with `settings` (empty: none authored). In the stage's edit target.
USDCC_RENDER_API PXR_NS::SdfPath createRenderPass(const PXR_NS::UsdStagePtr& stage, const std::string& name,
                                                  const PXR_NS::SdfPath& settings);
// A copy of the pass beside it, under a free name.
USDCC_RENDER_API PXR_NS::SdfPath duplicateRenderPass(const PXR_NS::UsdPrim& pass);
// A copy of a RenderSettings prim beside it, with copies of its products and their RenderVars, so
// that an edit of one doesn't reach the other.
USDCC_RENDER_API PXR_NS::SdfPath duplicateRenderSettings(const PXR_NS::UsdPrim& settings);

}  // namespace usdcc::render
