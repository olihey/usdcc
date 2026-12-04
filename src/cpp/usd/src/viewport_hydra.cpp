#include "viewport_hydra.h"

#include "fixed_data_sources.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/hvt_resources.h"

#include <hvt/engine/framePass.h>
#include <hvt/engine/renderBufferManager.h>
#include <hvt/engine/renderIndexProxy.h>
#include <hvt/engine/taskCreationHelpers.h>
#include <hvt/engine/taskManager.h>
#include <hvt/engine/taskUtils.h>
#include <hvt/engine/viewportEngine.h>
#include <hvt/tasks/fxaaTask.h>
#include <hvt/tasks/outline/outlineManager.h>
#include <hvt/tasks/outline/outlineTarget.h>
#include <hvt/tasks/ssaoTask.h>

#include <pxr/base/gf/frustum.h>
#include <pxr/base/tf/diagnosticMgr.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/imaging/hd/driver.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/instanceIndicesSchema.h>
#include <pxr/imaging/hd/selection.h>
#include <pxr/imaging/hd/selectionSchema.h>
#include <pxr/imaging/hd/selectionsSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/selectionSceneIndexObserver.h>
#include <pxr/imaging/hdsi/domeLightCameraVisibilitySceneIndex.h>
#include <pxr/imaging/hdsi/legacyDisplayStyleOverrideSceneIndex.h>
#include <pxr/imaging/hdsi/primTypeAndPathPruningSceneIndex.h>
#include <pxr/imaging/hdsi/sceneMaterialPruningSceneIndex.h>
#include <pxr/imaging/hdx/colorCorrectionTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/task.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usdImaging/usdImaging/sceneIndices.h>
#include <pxr/usdImaging/usdImaging/selectionSceneIndex.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>
#include <pxr/usdImaging/usdImagingGL/engine.h>

#include <QOpenGLContext>
#include <QOpenGLFunctions>

#include <algorithm>
#include <cstdint>

namespace usdcc::usd {

namespace {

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

// Ambient occlusion's look: how dark, how far it looks for occluders (a share of the frame's
// width) and with how many samples (docs/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 2).
constexpr float kAoAmount = 1.0f;
constexpr float kAoScreenRadius = 0.05f;
constexpr int kAoSamples = 16;

// The outline's line width, in device pixels, to HVT's: its mask finds an edge within one
// pixel (3x3) or two (5x5) of a pixel, on both sides of it, and the blur softens and widens
// it a little more. Nothing wider: HVT has no larger kernel (its docs/outline.md,
// "Limitations").
hvt::Outline::OutlineStyle outlineStyle(const ViewportHydra::Outline& outline) {
    hvt::Outline::OutlineStyle style;
    style.selectedColor = outline.color;
    style.enableDefaultOutlines = false;
    style.maskVisualizationMode = outline.width > 2.5 ? hvt::Outline::VisualizationMode::VISUALIZE_MASK_5x5
                                                      : hvt::Outline::VisualizationMode::VISUALIZE_MASK_3x3;
    style.blurMode = outline.width > 1.5 ? hvt::Outline::BlurMode::Blur3x3 : hvt::Outline::BlurMode::None;
    return style;
}

// The engine's complexity to refine level (UsdImagingGLEngine's _GetRefineLevel, private):
// 1.0 to 2.0 in steps of 0.1 to 0 to 8.
int refineLevel(float complexity) {
    const float c = std::min(complexity + 0.01f, 2.0f);  // as the engine: 1.3 > 1.3f
    static constexpr float kLevelStarts[] = {1.1f, 1.2f, 1.3f, 1.4f, 1.5f, 1.6f, 1.7f, 1.8f};
    int level = 0;
    for (const float start : kLevelStarts) {
        if (c >= start) ++level;
    }
    return level;
}

// The engine's cull style to Hydra's token (its _CullStyleEnumToToken, private).
PXR_NS::TfToken cullStyleToken(PXR_NS::UsdImagingGLCullStyle style) {
    using PXR_NS::UsdImagingGLCullStyle;
    switch (style) {
    case UsdImagingGLCullStyle::CULL_STYLE_NOTHING: return PXR_NS::HdCullStyleTokens->nothing;
    case UsdImagingGLCullStyle::CULL_STYLE_BACK: return PXR_NS::HdCullStyleTokens->back;
    case UsdImagingGLCullStyle::CULL_STYLE_FRONT: return PXR_NS::HdCullStyleTokens->front;
    case UsdImagingGLCullStyle::CULL_STYLE_BACK_UNLESS_DOUBLE_SIDED:
        return PXR_NS::HdCullStyleTokens->backUnlessDoubleSided;
    default: return PXR_NS::TfToken();
    }
}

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
// It does what UsdImagingGLEngine did for the viewport (docs/HYDRA_VIEWPORT_TOOLBOX.md §6,
// phase 1): drawing as the engine's params say, with the engine's scene index chain
// (complexity, culling, scene lights and materials, dome light visibility), camera, lights,
// background, colour correction (sRGB and OCIO), renderer switching, settings, commands,
// pause, stats, selection and picking, instances included. Color By's filter is in its render
// index as it was in the engine's: the window makes it inside a PrimvarColorClaim. Before the
// engine went, Storm's frames matched the engine's byte for byte in every shading mode,
// display option and view transform (tools/hvt_frames).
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

    void setEffects(const Effects& effects) override { m_effects = effects; }

    void releaseStage() override { releaseScene(); }

    bool drawsOutline() const override { return m_isStorm && delegate(); }
    void setOutline(const Outline& outline) override { m_outlineWanted = outline; }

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
        // A hit names the render index's prim, which for an instance is a prototype's copy.
        // Its prim origin leads back to the stage's path, the instance proxy's for a native
        // instance, as the engine resolves hits (TestIntersection).
        const PXR_NS::HdxPrimOriginInfo origin = PXR_NS::HdxPrimOriginInfo::FromPickHit(
            m_renderIndex->RenderIndex()->GetTerminalSceneIndex(), hits.front());
        return Hit{origin.GetFullPath(), hits.front().worldSpaceHitPoint};
    }

private:
    PXR_NS::HdRenderDelegate* delegate() const {
        return m_renderIndex && m_renderIndex->RenderIndex() ? m_renderIndex->RenderIndex()->GetRenderDelegate() : nullptr;
    }

    // The frame pass and the scene indices go first: the pass uses the render index, which
    // holds the scene index.
    void releaseScene() {
        m_outline.reset();  // before its frame pass, which it points to
        m_outlineSelection.reset();
        m_outlineInputs.reset();
        m_framePass.reset();
        m_aoTask = PXR_NS::SdfPath();
        m_fxaaTask = PXR_NS::SdfPath();
        if (m_renderIndex && m_renderIndex->RenderIndex() && m_sceneIndex) {
            m_renderIndex->RenderIndex()->RemoveSceneIndex(m_sceneIndex);
        }
        m_sceneIndex = nullptr;
        m_stageSceneIndex = nullptr;
        m_selectionSceneIndex = nullptr;
        m_sceneStage = nullptr;
        m_lightPruning = nullptr;
        m_displayStyle = nullptr;
        m_domeVisibility = nullptr;
        m_materialPruning = nullptr;
    }

    // The stage's scene indices as UsdImagingGLEngine chains them (26.08, engine.cpp), not
    // HVT's CreateUSDSceneIndex, which has no display style and shows unloaded prims as
    // boxes: UsdImaging's chain with scene lights prunable after the stage, then the display
    // style (complexity, culling), then what the engine adds as app scene indices: the dome
    // light's camera visibility and the scene materials' pruning. Left out: the engine's
    // prefix-path pruning (no excluded paths), root overrides (no root transform), legacy
    // render settings and scene globals (no render settings prim, the camera is the window's).
    void createScene(const PXR_NS::UsdStageRefPtr& stage, PXR_NS::HdRenderIndex* renderIndex) {
        PXR_NS::UsdImagingCreateSceneIndicesInfo info;
        info.stage = stage;
        info.overridesSceneIndexCallback = [this](const PXR_NS::HdSceneIndexBaseRefPtr& input) {
            // fixed_data_sources.h: OpenUSD's retained ones don't compile as C++20 with GCC.
            static const PXR_NS::HdContainerDataSourceHandle lightTypes = hd::FixedContainerDataSource::New(
                hd::FixedContainerDataSource::Children{
                    {PXR_NS::HdsiPrimTypeAndPathPruningSceneIndexTokens->primTypes,
                     hd::FixedTypedDataSource<PXR_NS::TfTokenVector>::New(PXR_NS::HdLightPrimTypeTokens())}});
            m_lightPruning = PXR_NS::HdsiPrimTypeAndPathPruningSceneIndex::New(input, lightTypes);
            m_sceneLights = true;  // an empty predicate prunes nothing
            return PXR_NS::HdSceneIndexBaseRefPtr(m_lightPruning);
        };
        const PXR_NS::UsdImagingSceneIndices indices = PXR_NS::UsdImagingCreateSceneIndices(info);
        m_stageSceneIndex = indices.stageSceneIndex;
        m_selectionSceneIndex = indices.selectionSceneIndex;

        m_displayStyle = PXR_NS::HdsiLegacyDisplayStyleOverrideSceneIndex::New(indices.finalSceneIndex);
        m_domeVisibility = PXR_NS::HdsiDomeLightCameraVisibilitySceneIndex::New(m_displayStyle);
        m_domeCameraVisible = true;
        m_materialPruning = PXR_NS::HdsiSceneMaterialPruningSceneIndex::New(m_domeVisibility);
        m_sceneIndex = m_materialPruning;
        renderIndex->InsertSceneIndex(m_sceneIndex, PXR_NS::SdfPath::AbsoluteRootPath());
    }

    // HVT's default tasks (ViewportEngine::CreateFramePass), and for Storm the engine's skydome
    // task, which HVT can make but leaves out: it draws a dome light's texture behind the
    // geometry. Before the first render task, as the engine's task controller orders it.
    hvt::FramePassPtr createFramePass(PXR_NS::HdRenderIndex* renderIndex) {
        hvt::FramePassDescriptor descriptor;
        descriptor.renderIndex = renderIndex;
        descriptor.uid = PXR_NS::SdfPath("/usdccViewport");
        auto pass = std::make_unique<hvt::FramePass>(descriptor.uid.GetText());
        pass->Initialize(descriptor);
        const auto [taskIds, renderTaskIds] = pass->CreatePresetTasks(hvt::FramePass::PresetTaskLists::Default);
        m_isStorm = hvt::IsStormRenderDelegate(renderIndex);
        if (m_isStorm && !renderTaskIds.empty()) {
            hvt::FramePass* const passPtr = pass.get();
            hvt::CreateSkyDomeTask(
                pass->GetTaskManager(), pass->GetRenderBufferManager(),
                [passPtr]() -> const hvt::BasicLayerParams* { return &passPtr->params(); }, renderTaskIds.front(),
                hvt::TaskManager::InsertionOrder::insertBefore);
        }
        addEffectTasks(*pass);
        if (m_isStorm) {
            // After the view transform and FXAA, just before the present: the outline is in the
            // selection colour as shown, as SelectionOverlay draws it, and keeps its own edges.
            const PXR_NS::SdfPath present =
                pass->GetTaskManager()->GetTaskPath(PXR_NS::HdxPrimitiveTokens->presentTask);
            m_outline = std::make_unique<hvt::Outline::OutlineManager>();
            m_outline->Install(*pass, present, hvt::TaskManager::InsertionOrder::insertBefore);
        }
        return pass;
    }

    // The outline setOutline() asks for, with the selection's prims and instances as the
    // render index has them. Cheap when nothing changed: the manager compares.
    void applyOutline() {
        if (!m_outline) return;
        m_outline->SetStyle(outlineStyle(m_outlineWanted));
        if (!m_outlineWanted.enabled) {
            m_outline->SetInputs({});  // its tasks then skip their work
            return;
        }
        m_outline->SetInputs(outlineInputs());
    }

    // The selection as outline inputs, worked out again when the selection or the prims change.
    // UsdImaging's selection scene index puts a `selections` data source on the render index's
    // prims for each selected path: on the prim itself, or, for a native instance or a prim in
    // one, on the prototype's prims with the instancers and instances it selects. A selection
    // with instances becomes a target restricted to them, so one instance is outlined, not every
    // instance of its prototype (VIEWPORT_SELECTION.md §7). Its instance indices are the
    // instancer-wide ones OutlineTarget asks for.
    const hvt::Outline::OutlineInputs& outlineInputs() {
        PXR_NS::HdSceneIndexBaseRefPtr terminal = m_renderIndex->RenderIndex()->GetTerminalSceneIndex();
        if (!m_outlineSelection) {
            // Made on first use: it walks the scene once to find what is selected.
            m_outlineSelection = std::make_unique<PXR_NS::HdxSelectionSceneIndexObserver>();
            m_outlineSelection->SetSceneIndex(terminal);
        }
        const int version = m_outlineSelection->GetVersion();
        if (m_outlineInputs && m_outlineInputsVersion == version) return *m_outlineInputs;
        m_outlineInputs = hvt::Outline::OutlineInputs{};
        m_outlineInputsVersion = version;
        const PXR_NS::HdSelectionSharedPtr selection = m_outlineSelection->GetSelection();
        if (!selection) return *m_outlineInputs;
        for (const PXR_NS::SdfPath& path : selection->GetAllSelectedPrimPaths()) {
            const PXR_NS::HdSelectionsSchema selections =
                PXR_NS::HdSelectionsSchema::GetFromParent(terminal->GetPrim(path).dataSource);
            for (size_t i = 0; i < selections.GetNumElements(); ++i) {
                const PXR_NS::HdSelectionSchema entry = selections.GetElement(i);
                const PXR_NS::HdBoolDataSourceHandle fully = entry.GetFullySelected();
                if (!fully || !fully->GetTypedValue(0.0f)) continue;
                const PXR_NS::HdInstanceIndicesVectorSchema nested = entry.GetNestedInstanceIndices();
                if (nested.GetNumElements() == 0) {
                    m_outlineInputs->selectedPaths.push_back(path);
                    continue;
                }
                hvt::Outline::OutlineTarget target{path, {}};
                for (size_t level = 0; level < nested.GetNumElements(); ++level) {
                    const PXR_NS::HdInstanceIndicesSchema indices = nested.GetElement(level);
                    const PXR_NS::HdPathDataSourceHandle instancer = indices.GetInstancer();
                    const PXR_NS::HdIntArrayDataSourceHandle kept = indices.GetInstanceIndices();
                    if (!instancer || !kept) continue;
                    target.instanceLevels.push_back({instancer->GetTypedValue(0.0f), kept->GetTypedValue(0.0f)});
                }
                m_outlineInputs->selectedTargets.push_back(std::move(target));
            }
        }
        return *m_outlineInputs;
    }

    // HVT's ambient occlusion before the colour correction, on the frame's linear colour, as
    // its how-to 05 adds it, and FXAA just before the present, on the display's colour, as
    // how-to 06. Both disabled until setEffects() asks for them (applyEffects()).
    void addEffectTasks(hvt::FramePass& pass) {
        hvt::FramePass* const passPtr = &pass;
        const hvt::TaskManagerPtr& manager = pass.GetTaskManager();
        const PXR_NS::SdfPath present = manager->GetTaskPath(PXR_NS::HdxPrimitiveTokens->presentTask);
        PXR_NS::SdfPath beforeAo = manager->GetTaskPath(kColorCorrectionTask);
        if (beforeAo.IsEmpty()) beforeAo = present;
        if (beforeAo.IsEmpty()) return;  // no present task: nothing to put them before

        auto commitAo = [passPtr](hvt::TaskManager::GetTaskValueFn const& getValue,
                                  hvt::TaskManager::SetTaskValueFn const& setValue) {
            hvt::SSAOTaskParams params = getValue(PXR_NS::HdTokens->params).Get<hvt::SSAOTaskParams>();
            const PXR_NS::HdxRenderTaskParams& render = passPtr->params().renderParams;
            params.view.cameraID = render.camera;
            params.view.framing = render.framing;
            params.view.overrideWindowPolicy = render.overrideWindowPolicy;
            params.ao.isEnabled = true;
            params.ao.amount = kAoAmount;
            // A share of the frame's width, not scene units: the same look whatever the
            // stage's scale and however far the camera is.
            params.ao.isScreenSampleRadius = true;
            params.ao.sampleRadius = kAoScreenRadius;
            params.ao.sampleCount = kAoSamples;
            setValue(PXR_NS::HdTokens->params, PXR_NS::VtValue(params));
        };
        m_aoTask = manager->AddTask<hvt::SSAOTask>(hvt::SSAOTask::GetToken(), hvt::SSAOTaskParams(), commitAo, beforeAo,
                                                   hvt::TaskManager::InsertionOrder::insertBefore);

        auto commitFxaa = [passPtr](hvt::TaskManager::GetTaskValueFn const& getValue,
                                    hvt::TaskManager::SetTaskValueFn const& setValue) {
            const PXR_NS::GfRect2i& window = passPtr->params().renderParams.framing.dataWindow;
            hvt::FXAATaskParams params = getValue(PXR_NS::HdTokens->params).Get<hvt::FXAATaskParams>();
            params.pixelToUV = PXR_NS::GfVec2f(1.0f / std::max(1, window.GetWidth()), 1.0f / std::max(1, window.GetHeight()));
            setValue(PXR_NS::HdTokens->params, PXR_NS::VtValue(params));
        };
        if (!present.IsEmpty()) {
            m_fxaaTask = manager->AddTask<hvt::FXAATask>(hvt::FXAATask::GetToken(), hvt::FXAATaskParams(), commitFxaa,
                                                         present, hvt::TaskManager::InsertionOrder::insertBefore);
        }
        if (!m_aoTask.IsEmpty()) manager->EnableTask(m_aoTask, m_effects.ambientOcclusion);
        if (!m_fxaaTask.IsEmpty()) manager->EnableTask(m_fxaaTask, m_effects.fxaa);
        m_aoEnabled = m_effects.ambientOcclusion;
        m_fxaaEnabled = m_effects.fxaa;
    }

    // The effects setEffects() asks for, on the tasks, when they changed.
    void applyEffects() {
        if (!m_framePass) return;
        const hvt::TaskManagerPtr& manager = m_framePass->GetTaskManager();
        if (!m_aoTask.IsEmpty() && m_aoEnabled != m_effects.ambientOcclusion) {
            manager->EnableTask(m_aoTask, m_effects.ambientOcclusion);
            m_aoEnabled = m_effects.ambientOcclusion;
        }
        if (!m_fxaaTask.IsEmpty() && m_fxaaEnabled != m_effects.fxaa) {
            manager->EnableTask(m_fxaaTask, m_effects.fxaa);
            m_fxaaEnabled = m_effects.fxaa;
        }
    }

    // What the engine sets on its scene indices before a frame: the refine level, cull style,
    // scene materials and lights, and the dome light's camera visibility from the delegate's
    // render setting (Storm reads the setting, other delegates the scene index).
    void applySceneParams(const PXR_NS::UsdImagingGLRenderParams& params) {
        if (m_displayStyle) {
            m_displayStyle->SetRefineLevelFallback(refineLevel(params.complexity));
            m_displayStyle->SetCullStyleFallback(cullStyleToken(params.cullStyle));
        }
        if (m_materialPruning) m_materialPruning->SetEnabled(!params.enableSceneMaterials);
        if (m_lightPruning && m_sceneLights != params.enableSceneLights) {
            m_lightPruning->SetPathPredicate(params.enableSceneLights
                                                 ? PXR_NS::HdsiPrimTypeAndPathPruningSceneIndex::PathPredicate()
                                                 : [](const PXR_NS::SdfPath&) { return true; });
            m_sceneLights = params.enableSceneLights;
        }
        if (m_domeVisibility) {
            const bool visible = rendererSetting(PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility)
                                     .GetWithDefault<bool>(true);
            if (visible != m_domeCameraVisible) {
                m_domeVisibility->SetDomeLightCameraVisibility(visible);
                m_domeCameraVisible = visible;
            }
        }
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
        {
            // Once any UsdImagingGLEngine exists in the process (the selection overlay's, the
            // final renderer's), the scene index plugin it registers runs for every new render
            // index, this one too, finds no engine of its own for it and posts a coding error
            // ("Did not find appSceneIndices instance"). It adds nothing here: that one is
            // dropped, any other error is reported as usual when the mark goes.
            PXR_NS::TfErrorMark mark;
            hvt::ViewportEngine::CreateRenderer(m_renderIndex, descriptor);
            PXR_NS::TfDiagnosticMgr& diagnostics = PXR_NS::TfDiagnosticMgr::GetInstance();
            for (auto error = mark.GetBegin(); error != diagnostics.GetErrorEnd();) {
                error = error->GetCommentary().find("appSceneIndices") != std::string::npos
                            ? diagnostics.EraseError(error)
                            : std::next(error);
            }
        }
        if (!m_renderIndex || !m_renderIndex->RenderIndex()) {
            m_renderIndex.reset();
            return false;
        }
        m_rendererId = pluginId;
        m_isStorm = hvt::IsStormRenderDelegate(m_renderIndex->RenderIndex());  // drawsOutline() before a frame
        return true;
    }

    // The stage's scene indices and the frame pass, made at the first frame of a stage, then
    // the params for this frame. Another stage than the last frame's (the window's setStage())
    // gets a scene of its own; the render delegate stays, with what it has loaded. A weak
    // pointer, so a stage freed and another made at its address isn't taken for it.
    bool preparePass(const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) {
        if (!m_renderIndex || !m_renderIndex->RenderIndex() || !root) return false;
        PXR_NS::HdRenderIndex* renderIndex = m_renderIndex->RenderIndex();
        const PXR_NS::UsdStageRefPtr stage = root.GetStage();
        if (m_framePass && get_pointer(m_sceneStage) != get_pointer(stage)) releaseScene();
        if (!m_framePass) {
            createScene(stage, renderIndex);
            m_sceneStage = stage;
            m_framePass = createFramePass(renderIndex);
            applySelection();
        }
        applySceneParams(params);
        applyEffects();
        applyOutline();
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
        if (!m_isStorm) {
            // For a renderer other than Storm, HVT makes the built-in lights distant lights and
            // moves them with the camera: their transform is the camera's times theirs. The
            // engine's are the light's own transform (UsdImagingGL's task controller), so the
            // camera's is taken out first: the view matrix is its inverse.
            for (PXR_NS::GlfSimpleLight& light : pass.viewInfo.lights) {
                if (!light.IsDomeLight()) light.SetTransform(m_view * light.GetTransform());
            }
        }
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
    PXR_NS::UsdStagePtr m_sceneStage;  // the stage the scene indices show
    PXR_NS::HdsiPrimTypeAndPathPruningSceneIndexRefPtr m_lightPruning;
    PXR_NS::HdsiLegacyDisplayStyleOverrideSceneIndexRefPtr m_displayStyle;
    PXR_NS::HdsiDomeLightCameraVisibilitySceneIndexRefPtr m_domeVisibility;
    PXR_NS::HdsiSceneMaterialPruningSceneIndexRefPtr m_materialPruning;
    bool m_sceneLights = true;
    bool m_domeCameraVisible = true;
    bool m_isStorm = true;
    hvt::FramePassPtr m_framePass;
    Effects m_effects;
    PXR_NS::SdfPath m_aoTask;    // in m_framePass; empty without one
    PXR_NS::SdfPath m_fxaaTask;
    bool m_aoEnabled = false;    // what the tasks are set to
    bool m_fxaaEnabled = false;
    // HVT's outline (phase 3): in m_framePass on Storm; destroyed before it.
    std::unique_ptr<hvt::Outline::OutlineManager> m_outline;
    Outline m_outlineWanted;
    std::unique_ptr<PXR_NS::HdxSelectionSceneIndexObserver> m_outlineSelection;  // once the outline is on
    std::optional<hvt::Outline::OutlineInputs> m_outlineInputs;  // and the observer's version they are for
    int m_outlineInputsVersion = 0;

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

std::unique_ptr<ViewportHydra> makeViewportHydra(const PXR_NS::TfToken& pluginId) {
    return std::make_unique<HvtHydra>(pluginId);
}

PXR_NS::TfTokenVector viewportRendererPlugins() { return PXR_NS::UsdImagingGLEngine::GetRendererPlugins(); }

std::string viewportRendererDisplayName(const PXR_NS::TfToken& pluginId) {
    return PXR_NS::UsdImagingGLEngine::GetRendererDisplayName(pluginId);
}

}  // namespace usdcc::usd
