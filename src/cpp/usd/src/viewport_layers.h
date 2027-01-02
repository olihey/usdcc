#pragma once

// The layers of a viewport (docs/in-progress/VIEWPORT_LAYERS.md): render delegates drawn over
// the viewport's own renderer, each with a ViewportHydra and a framebuffer of its own, and
// blended onto the viewport's frame. The window has one of these beside its engine and calls it
// once a frame, after the engine has drawn. A renderer whose picture is finished isn't asked for
// it again until something in it changes, so one that refines doesn't make the others draw.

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
#include <pxr/imaging/hd/command.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include <QColor>
#include <QPoint>
#include <QSize>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// What `hydra`'s renderer says about its progress, without a name.
HudProgress rendererProgress(const ViewportHydra& hydra);

// Everything a renderer's picture depends on that may differ from one frame to the next, but for
// its settings: whoever sets those calls KeptPicture::drop().
struct PictureOf {
    std::uint64_t stageSerial = 0;  // HydraViewportWindow::stageSerial()
    PXR_NS::UsdImagingGLRenderParams params;
    PXR_NS::GfMatrix4d view{1.0}, projection{1.0};
    std::optional<CameraLens> lens;
    std::optional<CameraShutter> shutter;
    PXR_NS::GlfSimpleLightVector lights;
    PXR_NS::GlfSimpleMaterial material;
    PXR_NS::GfVec4f ambient{0.0f, 0.0f, 0.0f, 1.0f};
    QSize size;
    PXR_NS::SdfPath renderPass;
    ShadingMode shading = ShadingMode::SmoothShaded;  // Hidden Line isn't in the params
    bool mirrorLinesApart = false;  // setMirrorLinesApart()'s, a layer's only
    // The viewport's own renderer only.
    std::vector<MirrorLinesLayer> mirrorLines;
    ViewportHydra::Effects effects;
    PXR_NS::SdfPathVector highlighted;
    QColor background;
    bool operator==(const PictureOf&) const = default;
};

// What a framebuffer holds of a renderer's picture, and whether that is the finished one.
class USDCC_USD_UI_API KeptPicture {
public:
    // Whether the framebuffer already has what `hydra` would draw of `wanted`.
    bool stands(const PictureOf& wanted, const ViewportHydra& hydra) const;
    // `hydra` has just drawn `of` into it.
    void drawn(PictureOf of, const ViewportHydra& hydra);
    void drop();
    // Whether the framebuffer has a picture of `wanted`, finished or not.
    bool isOf(const PictureOf& wanted) const { return m_of == wanted; }
    // Whether the frame it was drawn in was the last one. Not asked of the renderer later: a path
    // tracer may have finished since, with samples that aren't in the picture yet.
    bool finished() const { return m_finished; }

private:
    std::optional<PictureOf> m_of;
    bool m_finished = false;
};

class USDCC_USD_UI_API ViewportLayers {
public:
    // Makes a layer's engine: makeViewportHydra(), or a test's stand-in.
    using MakeEngine = std::function<std::unique_ptr<ViewportHydra>(const PXR_NS::TfToken& renderer)>;

    // How long one layer with ViewportLayer::waitForPicture can hold up a frame: the window
    // answers nothing meanwhile. A renderer that says how far it has got (rendererProgress())
    // refines: what it shows is of this frame from the start, and a path tracer may take minutes.
    // Any other shows its last picture until it has the whole of the next one, so a frame shown
    // before that has two times in it.
    static constexpr std::chrono::milliseconds kLongestWaitRefining{500};
    static constexpr std::chrono::milliseconds kLongestWaitWhole{5000};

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
        std::uint64_t stageSerial = 0;  // changes with every edit of the stage
        // The viewport's, Smooth Shaded: a layer puts its own draw mode in. The clear color is
        // the transparent one of viewportGeometryParams().
        PXR_NS::UsdImagingGLRenderParams params;
        PXR_NS::GfMatrix4d view{1.0}, projection{1.0};
        std::optional<CameraLens> lens;
        std::optional<CameraShutter> shutter;
        PXR_NS::GlfSimpleLightVector lights;
        PXR_NS::GlfSimpleMaterial material;
        PXR_NS::GfVec4f ambient{0.0f, 0.0f, 0.0f, 1.0f};
        // The viewport's selection, not drawn by a layer: a render index shared with the
        // viewport's own renderer holds it.
        PXR_NS::SdfPathVector selected;
        QSize fullSize;                  // what a layer's own render scale is a share of
        QSize size;                      // what a layer without a render scale of its own renders at
        unsigned int target = 0;         // the framebuffer blended onto, bound again afterwards
        // The part of it the layers cover, with its GL viewport left there: its size, and where
        // it is, from the bottom left as GL counts.
        QSize targetSize;
        QPoint targetOrigin;
        // Without the picture of the viewport's own renderer under them: all of them leave their
        // depth in the target, as that would, for what is drawn after the layers.
        bool alone = false;
        // The viewport's own renderer takes lines in mirrors (drawMirrorLines()), so the layers
        // leave them out of their pictures.
        bool mirrorLinesTaken = false;
    };

    // A layer that can't be drawn, and why, to show.
    struct Failure {
        std::string id;
        std::string reason;
    };

    // To be called before the viewport's own renderer draws with `params`. If those change the
    // scene itself (the complexity, say), the layers that share its render index leave it: alone
    // in it, that renderer changes it in place instead of making another one, and the layers join
    // it again when they draw.
    void sceneChanges(const PXR_NS::UsdImagingGLRenderParams& params);

    // To be called before the viewport's own renderer draws, with the frame draw() gets after it:
    // draws the layers that tell lines in mirrors from others, and gives those of each, for
    // ViewportHydra::setMirrorLines(). None, with nothing drawn, unless `frame` says that they
    // are taken. draw() only blends what this has drawn.
    std::vector<MirrorLinesLayer> drawMirrorLines(const std::vector<ViewportLayer>& layers, const Frame& frame);

    // Frees the engines of all but the enabled ones of `layers`.
    void keepOnly(const std::vector<ViewportLayer>& layers);
    // The same, and draws the enabled ones, the first at the bottom. One whose finished picture
    // still stands is only blended. A layer whose renderer isn't there, or that failed again
    // after a fresh start, is left out and named in the result: the caller switches it off.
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

    // The commands of the layer `id`'s renderer, and running one. None, and false, without an
    // engine: for a layer that is off or wasn't drawn yet.
    PXR_NS::HdCommandDescriptors rendererCommands(const std::string& id) const;
    bool runRendererCommand(const std::string& id, const PXR_NS::TfToken& name, const PXR_NS::HdCommandArgs& args);

    // Whether every layer drawn last is finished. Yes while they are halted.
    bool isConverged() const;
    // Pauses the renderers that work between frames (or stops those that can't pause), and
    // resumes them, as the window does with its own.
    void setRunning(bool running);
    // The stage goes: lets go of the scenes made for it. The renderers stay.
    void releaseStage();
    // Settings > Renderers changed: the next frame hands the renderers their values again.
    void settingsChanged();
    // Other limits than kLongestWaitRefining and kLongestWaitWhole, for tests.
    void setLongestWaits(std::chrono::milliseconds refining, std::chrono::milliseconds whole) {
        m_longestWaitRefining = refining;
        m_longestWaitWhole = whole;
    }

private:
    struct Engine;
    Engine* engineFor(const ViewportLayer& layer, std::string* problem);
    // Makes the layer's engine if need be and draws with it. Whether it did: if not, `failures` may
    // have the reason.
    bool tryRender(const ViewportLayer& layer, const Frame& frame, std::vector<Failure>& failures);
    void render(Engine& engine, const ViewportLayer& layer, const Frame& frame);
    void blend(Engine& engine, const ViewportLayer& layer, const Frame& frame);

    struct Blender;
    MakeEngine m_makeEngine;
    std::vector<std::unique_ptr<Engine>> m_engines;
    std::unique_ptr<Blender> m_blender;
    std::optional<PXR_NS::UsdImagingGLRenderParams> m_lastParams;  // the last draw()'s
    std::vector<Failure> m_failuresAhead;                          // drawMirrorLines()'s, for draw() to name
    std::chrono::milliseconds m_longestWaitRefining = kLongestWaitRefining;
    std::chrono::milliseconds m_longestWaitWhole = kLongestWaitWhole;
    bool m_running = true;
    bool m_alone = false;  // the last draw()'s Frame::alone
};

}  // namespace usdcc::usd
