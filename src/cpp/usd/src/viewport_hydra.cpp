#include "viewport_hydra.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/hvt_resources.h"

#include <hvt/engine/framePass.h>
#include <hvt/engine/renderBufferManager.h>
#include <hvt/engine/renderIndexProxy.h>
#include <hvt/engine/taskManager.h>
#include <hvt/engine/viewportEngine.h>

#include <pxr/base/gf/frustum.h>
#include <pxr/imaging/hd/driver.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/colorCorrectionTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/task.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usdImaging/usdImaging/selectionSceneIndex.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>
#include <pxr/usdImaging/usdImagingGL/engine.h>

#include <QOpenGLContext>
#include <QOpenGLFunctions>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace usdcc::usd {

namespace {

// UsdImagingGLEngine, as the viewport has always used it: every call passed on.
class EngineHydra final : public ViewportHydra {
public:
    explicit EngineHydra(const PXR_NS::TfToken& pluginId) {
        PXR_NS::UsdImagingGLEngine::Parameters parameters;
        parameters.rendererPluginId = pluginId;
        m_engine = std::make_unique<PXR_NS::UsdImagingGLEngine>(parameters);
    }

    PXR_NS::TfToken rendererId() const override { return m_engine->GetCurrentRendererId(); }
    bool setRenderer(const PXR_NS::TfToken& pluginId) override { return m_engine->SetRendererPlugin(pluginId); }

    PXR_NS::VtValue rendererSetting(const PXR_NS::TfToken& key) const override { return m_engine->GetRendererSetting(key); }
    void setRendererSetting(const PXR_NS::TfToken& key, const PXR_NS::VtValue& value) override {
        m_engine->SetRendererSetting(key, value);
    }
    PXR_NS::HdCommandDescriptors rendererCommands() const override { return m_engine->GetRendererCommandDescriptors(); }
    bool runRendererCommand(const PXR_NS::TfToken& name) override { return m_engine->InvokeRendererCommand(name); }
    bool isPauseSupported() const override { return m_engine->IsPauseRendererSupported(); }
    bool isStopSupported() const override { return m_engine->IsStopRendererSupported(); }
    bool pauseRenderer() override { return m_engine->PauseRenderer(); }
    bool resumeRenderer() override { return m_engine->ResumeRenderer(); }
    bool stopRenderer() override { return m_engine->StopRenderer(); }
    bool restartRenderer() override { return m_engine->RestartRenderer(); }
    PXR_NS::VtDictionary renderStats() const override { return m_engine->GetRenderStats(); }
    bool isConverged() const override { return m_engine->IsConverged(); }

    void requestColorAov() override { m_engine->SetRendererAov(PXR_NS::HdAovTokens->color); }
    PXR_NS::HdFormat colorBufferFormat() const override {
        const PXR_NS::HdRenderBuffer* buffer = m_engine->GetAovRenderBuffer(PXR_NS::HdAovTokens->color);
        return buffer ? buffer->GetFormat() : PXR_NS::HdFormatInvalid;
    }

    void setRenderBufferSize(const PXR_NS::GfVec2i& size) override { m_engine->SetRenderBufferSize(size); }
    void setRenderViewport(const PXR_NS::GfVec4d& viewport) override { m_engine->SetRenderViewport(viewport); }
    void setCameraState(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection) override {
        m_engine->SetCameraState(view, projection);
    }
    void setLightingState(const PXR_NS::GlfSimpleLightVector& lights, const PXR_NS::GlfSimpleMaterial& material,
                          const PXR_NS::GfVec4f& sceneAmbient) override {
        m_engine->SetLightingState(lights, material, sceneAmbient);
    }

    void render(const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) override {
        m_engine->Render(root, params);
    }

    void setSelectionColor(const PXR_NS::GfVec4f& color) override { m_engine->SetSelectionColor(color); }
    void setSelected(const PXR_NS::SdfPathVector& paths) override { m_engine->SetSelected(paths); }

    std::optional<Hit> pick(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection,
                            const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) override {
        PXR_NS::UsdImagingGLEngine::PickParams pickParams;
        pickParams.resolveMode = PXR_NS::HdxPickResolveModeTokens->resolveNearestToCamera;
        PXR_NS::UsdImagingGLEngine::IntersectionResultVector results;
        if (!m_engine->TestIntersection(pickParams, view, projection, root, params, &results) || results.empty()) {
            return std::nullopt;
        }
        return Hit{results.front().hitPrimPath, results.front().hitPoint};
    }

private:
    std::unique_ptr<PXR_NS::UsdImagingGLEngine> m_engine;
};

// UsdImagingGLEngine's own translation of its render params into Hydra's: the repr, the
// render tags and the render task's params; and its default renderer. Static and protected,
// so reached through a class derived from it, never made. HVT's frame pass takes the same
// Hydra params, so the two draw a frame from the same params alike.
class EngineParams : public PXR_NS::UsdImagingGLEngine {
public:
    using PXR_NS::UsdImagingGLEngine::_ComputeRenderTags;
    using PXR_NS::UsdImagingGLEngine::_GetDefaultRendererPluginId;
    using PXR_NS::UsdImagingGLEngine::_MakeHydraUsdImagingGLRenderParams;
    using PXR_NS::UsdImagingGLEngine::_UpdateHydraCollection;
};

const PXR_NS::TfToken kColorCorrectionTask("colorCorrectionTask");

// HVT's shaders found before its first task asks: the tasks keep the paths they first get.
void useHvtResourcesOnce() {
    static const bool found = [] {
        const bool ok = useHvtResources();
        if (!ok) USDCC_LOG_WARNING("usdcc.viewport", "HVT's shaders weren't found: its tasks may fail");
        return ok;
    }();
    (void)found;
}

// HVT: a render index of our own, the stage's scene indices in it, and a frame pass over it
// that presents into the framebuffer bound at render().
//
// Done (phase 1 step 2): drawing as the engine's params say, camera, lights, background,
// colour correction (sRGB and OCIO), renderer switching, settings, commands, pause, stats,
// selection and picking by prim. To do in the next steps (docs/HYDRA_VIEWPORT_TOOLBOX.md §6):
// complexity (the engine's refine level), dome lights, instance picking, Color By's filter
// (it is in the render index only if the renderer was made inside a PrimvarColorClaim, as
// the window does), Hidden Line's depth, and the images matching the engine's.
class HvtHydra final : public ViewportHydra {
public:
    explicit HvtHydra(const PXR_NS::TfToken& pluginId) {
        useHvtResourcesOnce();
        m_hgi = PXR_NS::Hgi::CreatePlatformDefaultHgi();
        m_driver = std::make_unique<PXR_NS::HdDriver>(
            PXR_NS::HdDriver{PXR_NS::HgiTokens->renderDriver, PXR_NS::VtValue(m_hgi.get())});
        if (!makeRenderer(pluginId)) {
            const PXR_NS::TfToken fallback = EngineParams::_GetDefaultRendererPluginId();  // as the engine falls back
            if (fallback != pluginId) makeRenderer(fallback);
        }
    }

    ~HvtHydra() override { release(); }

    PXR_NS::TfToken rendererId() const override { return m_rendererId; }

    bool setRenderer(const PXR_NS::TfToken& pluginId) override {
        if (pluginId == m_rendererId && delegate()) return true;
        const PXR_NS::TfToken previous = m_rendererId;
        if (makeRenderer(pluginId)) return true;
        makeRenderer(previous);  // the one it had, as the engine keeps it
        return false;
    }

    PXR_NS::VtValue rendererSetting(const PXR_NS::TfToken& key) const override {
        PXR_NS::HdRenderDelegate* d = delegate();
        return d ? d->GetRenderSetting(key) : PXR_NS::VtValue();
    }
    void setRendererSetting(const PXR_NS::TfToken& key, const PXR_NS::VtValue& value) override {
        if (PXR_NS::HdRenderDelegate* d = delegate()) d->SetRenderSetting(key, value);
    }
    PXR_NS::HdCommandDescriptors rendererCommands() const override {
        PXR_NS::HdRenderDelegate* d = delegate();
        return d ? d->GetCommandDescriptors() : PXR_NS::HdCommandDescriptors{};
    }
    bool runRendererCommand(const PXR_NS::TfToken& name) override {
        PXR_NS::HdRenderDelegate* d = delegate();
        return d && d->InvokeCommand(name);
    }
    bool isPauseSupported() const override { return delegate() && delegate()->IsPauseSupported(); }
    bool isStopSupported() const override { return delegate() && delegate()->IsStopSupported(); }
    bool pauseRenderer() override { return delegate() && delegate()->Pause(); }
    bool resumeRenderer() override { return delegate() && delegate()->Resume(); }
    bool stopRenderer() override { return delegate() && delegate()->Stop(); }
    bool restartRenderer() override { return delegate() && delegate()->Restart(); }
    PXR_NS::VtDictionary renderStats() const override {
        PXR_NS::HdRenderDelegate* d = delegate();
        return d ? d->GetRenderStats() : PXR_NS::VtDictionary{};
    }

    // FramePass::IsConverged() without the disabled tasks. A Storm pass's colorize-selection
    // task is never enabled (HVT uses it for other delegates only), never runs, and never says
    // it has converged: asked too, a Storm viewport would draw for ever.
    bool isConverged() const override {
        if (!m_framePass) return true;
        const hvt::TaskManagerPtr& manager = m_framePass->GetTaskManager();
        PXR_NS::SdfPathVector enabled;
        manager->GetTaskPaths(hvt::TaskFlagsBits::kExecutableBit, true, enabled);
        for (const PXR_NS::SdfPath& path : enabled) {
            const auto task = std::dynamic_pointer_cast<PXR_NS::HdxTask>(manager->GetTask(path));
            if (task && !task->IsConverged()) return false;
        }
        return true;
    }

    // A frame pass renders to AOVs, the colour one included, whatever the delegate.
    void requestColorAov() override {}
    PXR_NS::HdFormat colorBufferFormat() const override {
        const PXR_NS::HdRenderBuffer* buffer = m_framePass ? m_framePass->GetRenderBuffer(PXR_NS::HdAovTokens->color) : nullptr;
        return buffer ? buffer->GetFormat() : PXR_NS::HdFormatInvalid;
    }

    void setRenderBufferSize(const PXR_NS::GfVec2i& size) override { m_bufferSize = size; }
    void setRenderViewport(const PXR_NS::GfVec4d& viewport) override { m_viewport = viewport; }
    void setCameraState(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection) override {
        m_view = view;
        m_projection = projection;
    }
    void setLightingState(const PXR_NS::GlfSimpleLightVector& lights, const PXR_NS::GlfSimpleMaterial& material,
                          const PXR_NS::GfVec4f& sceneAmbient) override {
        m_lights = lights;
        m_material = material;
        m_ambient = sceneAmbient;
    }

    void render(const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) override {
        if (!preparePass(root, params)) return;
        // Presented into the framebuffer bound now: ours, cleared to the background.
        GLint framebuffer = 0;
        if (QOpenGLContext* context = QOpenGLContext::currentContext()) {
            context->functions()->glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &framebuffer);
        }
        m_framePass->GetRenderBufferManager()->SetPresentationOutput(PXR_NS::HgiTokens->OpenGL,
                                                                     PXR_NS::VtValue(static_cast<uint32_t>(framebuffer)));
        m_framePass->Render();
    }

    void setSelectionColor(const PXR_NS::GfVec4f& color) override { m_selectionColor = color; }
    void setSelected(const PXR_NS::SdfPathVector& paths) override {
        m_selected = paths;
        applySelection();
    }

    std::optional<Hit> pick(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection,
                            const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) override {
        if (!preparePass(root, params)) return std::nullopt;
        PXR_NS::HdxPickTaskContextParams pickParams = m_framePass->GetDefaultPickParams();
        pickParams.viewMatrix = view;
        pickParams.projectionMatrix = projection;
        pickParams.collection = m_framePass->params().collection;
        pickParams.pickTarget = PXR_NS::HdxPickTokens->pickPrimsAndInstances;
        pickParams.resolveMode = PXR_NS::HdxPickTokens->resolveNearestToCamera;
        PXR_NS::HdxPickHitVector hits;
        pickParams.outHits = &hits;
        m_framePass->Pick(pickParams);
        if (hits.empty()) return std::nullopt;
        // The scene index is at the render index's root: its paths are the stage's.
        return Hit{hits.front().objectId, hits.front().worldSpaceHitPoint};
    }

private:
    PXR_NS::HdRenderDelegate* delegate() const {
        return m_renderIndex && m_renderIndex->RenderIndex() ? m_renderIndex->RenderIndex()->GetRenderDelegate() : nullptr;
    }

    // The frame pass and the scene indices go first: the pass uses the render index, which
    // holds the scene index.
    void releaseScene() {
        m_framePass.reset();
        if (m_renderIndex && m_renderIndex->RenderIndex() && m_sceneIndex) {
            m_renderIndex->RenderIndex()->RemoveSceneIndex(m_sceneIndex);
        }
        m_sceneIndex = nullptr;
        m_stageSceneIndex = nullptr;
        m_selectionSceneIndex = nullptr;
    }

    void release() {
        releaseScene();
        m_renderIndex.reset();
    }

    // A render index with `pluginId`'s delegate; the scene and the pass follow at the next
    // render(). False, with none, if the delegate can't be made.
    bool makeRenderer(const PXR_NS::TfToken& pluginId) {
        release();
        m_rendererId = PXR_NS::TfToken();
        if (pluginId.IsEmpty()) return false;
        hvt::RendererDescriptor descriptor;
        descriptor.hgiDriver = m_driver.get();
        descriptor.rendererName = pluginId.GetString();
        hvt::ViewportEngine::CreateRenderer(m_renderIndex, descriptor);
        if (!m_renderIndex || !m_renderIndex->RenderIndex()) {
            m_renderIndex.reset();
            return false;
        }
        m_rendererId = pluginId;
        return true;
    }

    // The stage's scene indices and the frame pass, made at the first frame (as the engine
    // populates at its first Render()), then the params for this frame.
    bool preparePass(const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) {
        if (!m_renderIndex || !m_renderIndex->RenderIndex() || !root) return false;
        PXR_NS::HdRenderIndex* renderIndex = m_renderIndex->RenderIndex();
        if (!m_framePass) {
            hvt::USDSceneIndexDescriptor sceneDescriptor;
            sceneDescriptor.stage = root.GetStage();
            sceneDescriptor.renderIndex = renderIndex;
            hvt::ViewportEngine::CreateUSDSceneIndex(m_sceneIndex, m_stageSceneIndex, m_selectionSceneIndex,
                                                     sceneDescriptor);
            hvt::FramePassDescriptor passDescriptor;
            passDescriptor.renderIndex = renderIndex;
            passDescriptor.uid = PXR_NS::SdfPath("/usdccViewport");
            m_framePass = hvt::ViewportEngine::CreateFramePass(passDescriptor);
            if (!m_framePass) return false;
            applySelection();
        }
        hvt::ViewportEngine::UpdateUSDSceneIndex(m_stageSceneIndex, params.frame);

        hvt::FramePassParams& pass = m_framePass->params();
        const int width = std::max(1, m_bufferSize[0]);
        const int height = std::max(1, m_bufferSize[1]);
        pass.renderBufferSize = PXR_NS::GfVec2i(width, height);
        const bool viewportSet = m_viewport[2] > 0.0 && m_viewport[3] > 0.0;
        pass.viewInfo.framing = viewportSet ? hvt::ViewParams::GetDefaultFraming(
                                                  static_cast<int>(m_viewport[0]), static_cast<int>(m_viewport[1]),
                                                  static_cast<int>(m_viewport[2]), static_cast<int>(m_viewport[3]))
                                            : hvt::ViewParams::GetDefaultFraming(width, height);
        pass.viewInfo.viewMatrix = m_view;
        pass.viewInfo.projectionMatrix = m_projection;
        pass.viewInfo.cameraPosition = m_view.GetInverse().ExtractTranslation();
        pass.viewInfo.lights = m_lights;
        pass.viewInfo.material = m_material;
        pass.viewInfo.ambient = m_ambient;

        // What and how it draws, as the engine would make it of the same params.
        pass.renderParams = EngineParams::_MakeHydraUsdImagingGLRenderParams(params);
        PXR_NS::HdRprimCollection collection = pass.collection;
        EngineParams::_UpdateHydraCollection(&collection, {root.GetPath()}, params);
        pass.collection = collection;
        pass.renderTags.clear();
        EngineParams::_ComputeRenderTags(params, &pass.renderTags);

        // Cleared as the engine clears its AOVs, then composited over what the framebuffer
        // holds. The depth too: a ray tracer writes it only where a ray hits.
        pass.clearBackgroundColor = true;
        pass.backgroundColor = params.clearColor;
        pass.clearBackgroundDepth = true;
        pass.backgroundDepth = 1.0f;

        pass.enableSelection = params.highlight;
        pass.selectionColor = m_selectionColor;
        applyColorCorrection(params);
        return true;
    }

    // The mode in the pass's params; OCIO's display, view and colour space in the task's,
    // which HVT leaves empty (OCIO's defaults) and keeps as they are set.
    void applyColorCorrection(const PXR_NS::UsdImagingGLRenderParams& params) {
        m_framePass->params().colorspace = params.colorCorrectionMode;
        const hvt::TaskManagerPtr& manager = m_framePass->GetTaskManager();
        const PXR_NS::SdfPath& task = manager->GetTaskPath(kColorCorrectionTask);
        if (task.IsEmpty()) return;
        const PXR_NS::VtValue value = manager->GetTaskValue(task, PXR_NS::HdTokens->params);
        if (!value.IsHolding<PXR_NS::HdxColorCorrectionTaskParams>()) return;
        PXR_NS::HdxColorCorrectionTaskParams taskParams = value.UncheckedGet<PXR_NS::HdxColorCorrectionTaskParams>();
        if (taskParams.displayOCIO == params.ocioDisplay.GetString() && taskParams.viewOCIO == params.ocioView.GetString() &&
            taskParams.colorspaceOCIO == params.ocioColorSpace.GetString() &&
            taskParams.looksOCIO == params.ocioLook.GetString() && taskParams.lut3dSizeOCIO == params.lut3dSizeOCIO) {
            return;
        }
        taskParams.displayOCIO = params.ocioDisplay.GetString();
        taskParams.viewOCIO = params.ocioView.GetString();
        taskParams.colorspaceOCIO = params.ocioColorSpace.GetString();
        taskParams.looksOCIO = params.ocioLook.GetString();
        taskParams.lut3dSizeOCIO = params.lut3dSizeOCIO;
        manager->SetTaskValue(task, PXR_NS::HdTokens->params, PXR_NS::VtValue(taskParams));
    }

    // Through UsdImaging's selection scene index, as the engine does with scene indices.
    void applySelection() {
        if (!m_selectionSceneIndex) return;
        m_selectionSceneIndex->ClearSelection();
        for (const PXR_NS::SdfPath& path : m_selected) m_selectionSceneIndex->AddSelection(path);
    }

    PXR_NS::HgiUniquePtr m_hgi;
    std::unique_ptr<PXR_NS::HdDriver> m_driver;
    hvt::RenderIndexProxyPtr m_renderIndex;
    PXR_NS::TfToken m_rendererId;
    PXR_NS::HdSceneIndexBaseRefPtr m_sceneIndex;
    PXR_NS::UsdImagingStageSceneIndexRefPtr m_stageSceneIndex;
    PXR_NS::UsdImagingSelectionSceneIndexRefPtr m_selectionSceneIndex;
    hvt::FramePassPtr m_framePass;

    PXR_NS::GfVec2i m_bufferSize{0, 0};
    PXR_NS::GfVec4d m_viewport{0.0, 0.0, 0.0, 0.0};
    PXR_NS::GfMatrix4d m_view{1.0};
    PXR_NS::GfMatrix4d m_projection{1.0};
    PXR_NS::GlfSimpleLightVector m_lights;
    PXR_NS::GlfSimpleMaterial m_material;
    PXR_NS::GfVec4f m_ambient{0.0f, 0.0f, 0.0f, 1.0f};
    PXR_NS::GfVec4f m_selectionColor{1.0f, 1.0f, 0.0f, 1.0f};
    PXR_NS::SdfPathVector m_selected;
};

}  // namespace

bool viewportUsesHvt() {
    static const bool uses = [] {
        const char* value = std::getenv("USDCC_VIEWPORT_HVT");
        const bool on = value && std::strcmp(value, "1") == 0;
        if (on) USDCC_LOG_INFO("usdcc.viewport", "Viewports use the Hydra Viewport Toolbox (USDCC_VIEWPORT_HVT)");
        return on;
    }();
    return uses;
}

std::unique_ptr<ViewportHydra> makeViewportHydra(const PXR_NS::TfToken& pluginId) {
    if (viewportUsesHvt()) return std::make_unique<HvtHydra>(pluginId);
    return std::make_unique<EngineHydra>(pluginId);
}

PXR_NS::TfTokenVector viewportRendererPlugins() { return PXR_NS::UsdImagingGLEngine::GetRendererPlugins(); }

std::string viewportRendererDisplayName(const PXR_NS::TfToken& pluginId) {
    return PXR_NS::UsdImagingGLEngine::GetRendererDisplayName(pluginId);
}

}  // namespace usdcc::usd
