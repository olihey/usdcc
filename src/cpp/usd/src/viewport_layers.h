#pragma once

// The layers of a viewport (docs/in-progress/VIEWPORT_LAYERS.md): render delegates drawn over
// the viewport's own renderer, each with a ViewportHydra and a framebuffer of its own, and
// blended onto the viewport's frame. The window has one of these beside its engine and calls it
// once a frame, after the engine has drawn.

#include "usdcc/core/export.h"

#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/viewport_hud.h"
#include "viewport_hydra.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/token.h>
#include <pxr/imaging/glf/simpleLight.h>
#include <pxr/imaging/glf/simpleMaterial.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include <QSize>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// What `hydra`'s renderer says about its progress, without a name.
HudProgress rendererProgress(const ViewportHydra& hydra);

class USDCC_USD_UI_API ViewportLayers {
public:
    // Makes a layer's engine: makeViewportHydra(), or a test's stand-in.
    using MakeEngine = std::function<std::unique_ptr<ViewportHydra>(const PXR_NS::TfToken& renderer)>;

    // Needs the viewport's GL context current in keepOnly(), draw(), releaseStage() and the
    // destructor: the engines and the framebuffers are made and freed there. Without any context
    // (tests) the engines are driven all the same, and nothing is blended.
    explicit ViewportLayers(MakeEngine makeEngine = {});
    ~ViewportLayers();
    ViewportLayers(const ViewportLayers&) = delete;
    ViewportLayers& operator=(const ViewportLayers&) = delete;

    // What the viewport and all its layers have in common.
    struct Frame {
        PXR_NS::UsdStageRefPtr stage;
        // The viewport's, Smooth Shaded: a layer puts its own draw mode in. The clear color is
        // the transparent one of viewportGeometryParams().
        PXR_NS::UsdImagingGLRenderParams params;
        PXR_NS::GfMatrix4d view{1.0}, projection{1.0};
        std::optional<CameraLens> lens;
        PXR_NS::GlfSimpleLightVector lights;
        PXR_NS::GlfSimpleMaterial material;
        PXR_NS::GfVec4f ambient{0.0f, 0.0f, 0.0f, 1.0f};
        // The viewport's selection, not drawn by a layer: a render index shared with the
        // viewport's own renderer holds it.
        PXR_NS::SdfPathVector selected;
        QSize size;                      // what a layer renders at (the render scale's)
        unsigned int target = 0;         // the framebuffer blended onto, bound again afterwards
        QSize targetSize;
    };

    // A layer that can't be drawn, and why, to show.
    struct Failure {
        std::string id;
        std::string reason;
    };

    // Frees the engines of all but the enabled ones of `layers`.
    void keepOnly(const std::vector<ViewportLayer>& layers);
    // The same, and draws the enabled ones, the first at the bottom. A layer whose renderer isn't
    // there, or that failed again after a fresh start, is left out and named in the result: the
    // caller switches it off.
    std::vector<Failure> draw(const std::vector<ViewportLayer>& layers, const Frame& frame);

    // What the viewport's own renderer has under the cursor, and as which pass it draws.
    struct Under {
        std::optional<ViewportHydra::Hit> hit;
        PXR_NS::SdfPath renderPass;
    };
    // The prim nearest the camera inside the frustum `view` and `projection` make, among `under`
    // and what the last draw() drew of `layers`. Where two are as near, it's `under`'s, then the
    // one on top. A layer in the same pass has the same prims, and is asked only where `under`
    // has none. `params` are the viewport's, Smooth Shaded. A layer that fails in it is left
    // out, and started afresh.
    std::optional<ViewportHydra::Hit> pick(const std::vector<ViewportLayer>& layers, const Under& under,
                                           const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection,
                                           const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::UsdImagingGLRenderParams& params);

    // How far the layer `id` has got, without its name. Nothing once it has converged, or if it
    // wasn't drawn.
    std::optional<HudProgress> progress(const std::string& id) const;

    // Whether every layer drawn last is finished. Yes while they are halted.
    bool isConverged() const;
    // Pauses the renderers that work between frames (or stops those that can't pause), and
    // resumes them, as the window does with its own.
    void setRunning(bool running);
    // The stage goes: lets go of the scenes made for it. The renderers stay.
    void releaseStage();
    // Settings > Renderers changed: the next frame hands the renderers their values again.
    void settingsChanged();

private:
    struct Engine;
    Engine* engineFor(const ViewportLayer& layer, std::string* problem);
    void render(Engine& engine, const ViewportLayer& layer, const Frame& frame);
    void blend(Engine& engine, const ViewportLayer& layer, const Frame& frame);

    struct Blender;
    MakeEngine m_makeEngine;
    std::vector<std::unique_ptr<Engine>> m_engines;
    std::unique_ptr<Blender> m_blender;
    bool m_running = true;
};

}  // namespace usdcc::usd
