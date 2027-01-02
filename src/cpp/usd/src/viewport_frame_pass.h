#pragma once

// One viewport's frames from a render index: its camera, lights, render buffers and tasks, as
// OpenUSD's HdxTaskControllerSceneIndex makes them for UsdImagingGLEngine too. Several can draw
// from one render index (docs/done/VIEWPORT_HYDRA.md). Beside the controller's tasks it has those
// usdcc needs: a light task that leaves out the other passes' lights, the picture of an AOV, and
// lines in mirrors. Private to the viewport.

#include "aov_picture_task.h"
#include "camera_lens_overlay.h"
#include "mirror_lines_task.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/imaging/glf/simpleLight.h>
#include <pxr/imaging/glf/simpleLightingContext.h>
#include <pxr/imaging/glf/simpleMaterial.h>
#include <pxr/imaging/hd/engine.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/rprimCollection.h>
#include <pxr/imaging/hd/selection.h>
#include <pxr/imaging/hdx/colorCorrectionTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/renderSetupTask.h>
#include <pxr/imaging/hdx/selectionTracker.h>
#include <pxr/imaging/hdx/taskControllerSceneIndex.h>
#include <pxr/usd/sdf/path.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>

namespace usdcc::usd {

class ViewportFramePass {
public:
    // What the next frames are drawn with.
    struct Frame {
        PXR_NS::GfVec2i size{1, 1};
        PXR_NS::GfRect2i viewport;  // the part of `size` the camera's picture is in
        PXR_NS::GfMatrix4d view{1.0};
        PXR_NS::GfMatrix4d projection{1.0};
        std::optional<CameraLens> lens;        // a pinhole without one
        std::optional<CameraShutter> shutter;  // no motion blur without one

        PXR_NS::GlfSimpleLightVector lights;
        PXR_NS::GlfSimpleMaterial material;
        PXR_NS::GfVec4f ambient{0.0f};

        PXR_NS::HdxRenderTaskParams params;
        PXR_NS::HdRprimCollection collection;
        PXR_NS::TfTokenVector renderTags;
        PXR_NS::HdxColorCorrectionTaskParams colorCorrection;
        PXR_NS::GfVec4f clearColor{0.0f};
        bool highlight = false;  // the selection, in `selectionColor`
        PXR_NS::GfVec4f selectionColor{1.0f};

        // Rendered beside the color, the depth and, except on Storm, the ids.
        PXR_NS::TfTokenVector moreAovs;
        bool multisampled = true;
        // The one of `moreAovs` shown as the color, through the view transform. Empty for the color
        // itself.
        PXR_NS::TfToken colorFrom;
        std::optional<MirrorLinesTaskParams> mirrorLines;  // taken out before the view transform
        std::optional<AovPictureTaskParams> picture;       // shown in the color's place after it
    };

    // Puts its prims into `index` at `path`, and leaves the lights at and under `otherLights` out.
    // It goes before `index` does.
    ViewportFramePass(PXR_NS::HdRenderIndex* index, const PXR_NS::SdfPath& path, PXR_NS::SdfPathVector otherLights);
    ~ViewportFramePass();
    ViewportFramePass(const ViewportFramePass&) = delete;
    ViewportFramePass& operator=(const ViewportFramePass&) = delete;

    void setFrame(const Frame& frame);
    // Faces to highlight besides the scene's own selection.
    void setSelection(const PXR_NS::HdSelectionSharedPtr& selection);

    // Draws a frame over what the GL framebuffer `framebuffer` holds.
    void render(std::uint32_t framebuffer);
    // Whether the last frame is the finished one. False before the first.
    bool isConverged();

    // `params` with the hits in its `outHits`. On Storm it draws what it looks in, other renderers
    // are looked up in the ids of their last frame.
    void pick(const PXR_NS::HdxPickTaskContextParams& params);

    PXR_NS::SdfPath cameraPath() const { return m_controller->GetFreeCameraPath(); }
    PXR_NS::SdfPath bufferPath(const PXR_NS::TfToken& aov) const { return m_controller->GetRenderBufferPath(aov); }
    // Null for an AOV that isn't rendered.
    PXR_NS::HdRenderBuffer* buffer(const PXR_NS::TfToken& aov) const;

private:
    class Params;

    template <typename Task, typename TaskParams>
    PXR_NS::SdfPath ownTask(const PXR_NS::TfToken& name, const TaskParams& params);
    void setOutputs(const Frame& frame);
    void setLens(const Frame& frame);
    void setLights(const Frame& frame);
    PXR_NS::SdfPathVector renderTasks() const;

    PXR_NS::HdRenderIndex* m_index;
    PXR_NS::SdfPath m_path;
    PXR_NS::SdfPathVector m_otherLights;
    bool m_isStorm;
    CameraLensOverlay m_lens;
    PXR_NS::HdxTaskControllerSceneIndexRefPtr m_controller;
    PXR_NS::HdRetainedSceneIndexRefPtr m_ownTasks;
    std::map<PXR_NS::SdfPath, std::shared_ptr<Params>> m_params;  // those of the tasks in m_ownTasks
    // The tasks of m_ownTasks the frame runs, empty for none: in the place of the controller's own
    // light and input tasks, and added to its list.
    PXR_NS::SdfPath m_lightTask;
    PXR_NS::SdfPath m_inputTask;
    PXR_NS::SdfPath m_mirrorTask;
    PXR_NS::SdfPath m_pictureTask;
    PXR_NS::SdfPathVector m_drawn;  // the tasks of the last frame
    PXR_NS::GlfSimpleLightingContextRefPtr m_lighting;
    PXR_NS::HdxSelectionTrackerSharedPtr m_selection;
    PXR_NS::HdEngine m_engine;
};

}  // namespace usdcc::usd
