#pragma once

// What a viewport asks of Hydra (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, route B): the calls
// HydraViewportWindow made on UsdImagingGLEngine, now answered by Autodesk's Hydra Viewport
// Toolbox (HVT), a frame pass over a render index of our own. An interface, so the window's
// header and everything that includes it stay free of HVT, which usdcc_usd_ui links
// privately.
//
// Made, used and freed with the viewport's GL context current. One per viewport, and one for
// each layer over it (viewport_layers.h); a new stage
// keeps it (the scene is made anew for the stage at the next frame) and its render delegate.
//
// Phase 5: viewports on Storm that draw the same stage with the same scene options
// (complexity, culling, scene lights and materials, no Color By) draw from one render index,
// each through a frame pass of its own, so the stage is loaded once. Any other viewport has a
// render index of its own. The delegate, its settings and the selection are then the shared
// index's.

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/base/vt/value.h>
#include <pxr/imaging/glf/simpleLight.h>
#include <pxr/imaging/glf/simpleMaterial.h>
#include <pxr/imaging/hd/command.h>
#include <pxr/imaging/hd/types.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include "mirror_lines.h"
#include "primvar_color_filter.h"
#include "selected_pixels.h"
#include "usdcc/usd/camera_framing.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

class ViewportHydra {
public:
    // What a click hit: the prim (its stage path) and the point on it, in world space.
    struct Hit {
        PXR_NS::SdfPath prim;
        PXR_NS::GfVec3d point{0.0};
    };

    virtual ~ViewportHydra() = default;

    // The render delegate's plugin id, and a switch to another one (false if it couldn't).
    virtual PXR_NS::TfToken rendererId() const = 0;
    virtual bool setRenderer(const PXR_NS::TfToken& pluginId) = 0;

    // The delegate's settings, commands and pause, passed on as UsdImagingGLEngine did.
    virtual PXR_NS::VtValue rendererSetting(const PXR_NS::TfToken& key) const = 0;
    virtual void setRendererSetting(const PXR_NS::TfToken& key, const PXR_NS::VtValue& value) = 0;
    virtual PXR_NS::HdCommandDescriptors rendererCommands() const = 0;
    virtual bool runRendererCommand(const PXR_NS::TfToken& name, const PXR_NS::HdCommandArgs& args) = 0;
    virtual bool isPauseSupported() const = 0;
    virtual bool isStopSupported() const = 0;
    virtual bool pauseRenderer() = 0;
    virtual bool resumeRenderer() = 0;
    virtual bool stopRenderer() = 0;
    virtual bool restartRenderer() = 0;
    virtual PXR_NS::VtDictionary renderStats() const = 0;
    // Whether the last frame is the finished one (a progressive renderer's last pass).
    virtual bool isConverged() const = 0;

    // Storm renders to the framebuffer unless asked for the color AOV, which Hydra's color
    // correction needs (docs/done/COLOR_MANAGEMENT.md §4). Asked again after a renderer switch.
    virtual void requestColorAov() = 0;
    // The color AOV's format, HdFormatInvalid until there is one.
    virtual PXR_NS::HdFormat colorBufferFormat() const = 0;

    // The AOVs the renderer has (delegateAovs()), and the one the next frames show: color at
    // first. The caller asks only for one it has. Another than color is shown as data: as
    // aovPicture() makes it, without the view transform, the effects or the outline.
    virtual std::vector<PXR_NS::TfToken> aovs() const = 0;
    virtual void setAov(const PXR_NS::TfToken& aov) = 0;

    // Lines in mirrors (docs/in-progress/VIEWPORT_LAYERS.md §3.1). For a renderer of lines: whether
    // it tells those in mirrors from the others, and whether the next frames leave them out of the
    // color, for mirrorLines() to have. Off at first.
    virtual bool tellsMirrorLines() const = 0;
    virtual void setMirrorLinesApart(bool apart) = 0;
    // Those of the last frame, null if no mirror of the scene shows any. The same object as long as
    // they are the same.
    virtual std::shared_ptr<const MirrorLines> mirrorLines() const = 0;
    // For the renderer under the lines: whether it can tell the light that came by a mirror, and
    // the lines to take out of that light in the next frames. None at first.
    virtual bool takesMirrorLines() const = 0;
    virtual void setMirrorLines(std::vector<MirrorLinesLayer> layers) = 0;

    // The next frame's size, camera and lights.
    virtual void setRenderBufferSize(const PXR_NS::GfVec2i& size) = 0;
    virtual void setRenderViewport(const PXR_NS::GfVec4d& viewport) = 0;
    virtual void setCameraState(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection) = 0;
    // The lens of that camera, none for a pinhole: for renderers with depth of field (Storm
    // has none). A pick goes through the pinhole.
    virtual void setCameraLens(const std::optional<CameraLens>& lens) = 0;
    // Its shutter, none for no motion blur: for renderers that have it (Storm doesn't).
    virtual void setCameraShutter(const std::optional<CameraShutter>& shutter) = 0;
    virtual void setLightingState(const PXR_NS::GlfSimpleLightVector& lights, const PXR_NS::GlfSimpleMaterial& material,
                                  const PXR_NS::GfVec4f& sceneAmbient) = 0;

    // Effects on the next frames (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 2): ambient
    // occlusion, before the view transform, and FXAA, after it. Both off at first.
    struct Effects {
        bool ambientOcclusion = false;
        bool fxaa = false;
        bool operator==(const Effects&) const = default;
    };
    virtual void setEffects(const Effects& effects) = 0;

    // Lets go of the scene made for the last stage drawn, which holds that stage: the window
    // calls it when its stage changes, or a stage closed would stay in memory until the next
    // frame with a stage. The next render() makes the scene again. The renderer stays.
    virtual void releaseStage() = 0;

    // Leaves a scene that others draw from too, so that they can change it in place. The next
    // render() joins it again if it still suits, or makes one.
    virtual void leaveSharedScene() = 0;

    // The selection's outline drawn in the frame by HVT's OutlineManager (phase 3): after the
    // view transform, in `color` as it is shown, about `width` device pixels wide. Off at
    // first. Storm only: drawsOutline() says whether the renderer has it.
    // Phase 4: `lead`, a selected path (or none), recoloured in `leadColor`; `hover`, the path a
    // click would select under the resting cursor (or none), outlined faintly, or brighter when
    // `hoverSelected` (it is, or is under, a selected path). Both are stage paths, as the
    // selection's are.
    struct Outline {
        bool enabled = false;
        PXR_NS::GfVec4f color{1.0f, 0.65f, 0.0f, 1.0f};
        double width = 2.0;
        PXR_NS::GfVec4f leadColor{1.0f, 0.83f, 0.5f, 1.0f};
        PXR_NS::SdfPath lead;
        PXR_NS::SdfPath hover;
        bool hoverSelected = false;
        bool operator==(const Outline&) const = default;
    };
    virtual bool drawsOutline() const = 0;
    virtual void setOutline(const Outline& outline) = 0;

    // Draws `root`'s stage below `root`, composited into the framebuffer bound now (color and
    // depth, over what it holds). May throw, as Hydra may.
    virtual void render(const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) = 0;

    // Color By (docs/done/PRIMVAR_VIEWER.md §5.2): the primvar shown as color, or none. A viewport
    // with one draws from a render index of its own (its filter is in the scene).
    virtual void setPrimvarColoring(std::shared_ptr<const PrimvarColorSceneIndex::State> state) = 0;

    // The RenderPass prim the scene is drawn as (docs/in-progress/RENDER_PASSES.md §6), or empty
    // for the full scene. Viewports that show different passes don't share a render index.
    virtual void setRenderPass(const PXR_NS::SdfPath& pass) = 0;

    // What's selected, and the color Hydra draws it in when params.highlight asks for it.
    virtual void setSelectionColor(const PXR_NS::GfVec4f& color) = 0;
    virtual void setSelected(const PXR_NS::SdfPathVector& paths) = 0;
    // Which pixels of the last frame show something selected, by the renderer's ids, for the
    // selection's lines (docs/done/VIEWPORT_SELECTION.md §3). Null where none does, for a
    // renderer without ids, and for Storm, whose surfaces are the ones the lines are drawn
    // from. The same object as long as they are the same.
    virtual std::shared_ptr<const SelectedPixels> selectedPixels() = 0;

    // The prim nearest the camera inside the frustum `view` and `projection` make (a narrow one
    // around the cursor), drawn as `params` draws. May throw.
    virtual std::optional<Hit> pick(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection,
                                    const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) = 0;
};

// A new one with the renderer `pluginId`, else Hydra's default if that isn't available (the
// caller checks rendererId()). Needs the viewport's GL context current, and its contexts share
// with the other viewports' (one Hgi draws for all of them). `holder` is what the message of a
// refused claim calls it (exclusive_renderers.h).
std::unique_ptr<ViewportHydra> makeViewportHydra(const PXR_NS::TfToken& pluginId,
                                                 const std::string& holder = "another viewport");

// How a renderer that works between frames was halted while nobody sees it, to resume it the
// same way: paused, or stopped where it can't pause. None: it runs, or has nothing to halt
// (Storm).
enum class RendererHalt {
    None,
    Paused,
    Stopped
};
RendererHalt haltRenderer(ViewportHydra& hydra);
// Whether it goes on.
bool resumeRenderer(ViewportHydra& hydra, RendererHalt halt);

// Hidden Line's first pass (usdview's Hidden Surface Wireframe): the surfaces of what
// `params` draws, for their depth only, into the framebuffer bound now. The caller then binds
// it again, clears its color, and renders the edges, which Hydra's composite depth-tests against
// that depth: those behind a surface are left out. Without effects or an outline, which the
// caller sets for the edges; the camera is `view` and `projection` afterwards.
void renderHiddenLineSurfaces(ViewportHydra& hydra, const PXR_NS::UsdPrim& root,
                              const PXR_NS::UsdImagingGLRenderParams& params, const PXR_NS::GfMatrix4d& view,
                              const PXR_NS::GfMatrix4d& projection);

// Whether a color AOV of `format` holds display colors, as an 8-bit one does: a view transform
// would apply to them twice (docs/done/COLOR_MANAGEMENT.md §4).
bool isDisplayReferred(PXR_NS::HdFormat format);

// The render delegates there are, and a name to show for one.
PXR_NS::TfTokenVector viewportRendererPlugins();
std::string viewportRendererDisplayName(const PXR_NS::TfToken& pluginId);

}  // namespace usdcc::usd
