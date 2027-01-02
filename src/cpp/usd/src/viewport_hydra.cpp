#include "viewport_hydra.h"

#include "aov_picture_task.h"
#include "camera_lens_overlay.h"
#include "fixed_data_sources.h"
#include "material_primvars_filter.h"
#include "mirror_lines_task.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/exclusive_renderers.h"
#include "usdcc/usd/hvt_resources.h"
#include "usdcc/usd/prim_selection.h"
#include "usdcc/usd/renderer_settings.h"
#include "viewport_gl_arena.h"

#include <hvt/engine/framePass.h>
#include <hvt/engine/lightingSettingsProvider.h>
#include <hvt/engine/renderBufferManager.h>
#include <hvt/engine/renderIndexProxy.h>
#include <hvt/engine/taskCreationHelpers.h>
#include <hvt/engine/taskManager.h>
#include <hvt/engine/taskUtils.h>
#include <hvt/engine/viewportEngine.h>
#include <hvt/tasks/aovInputTask.h>
#include <hvt/tasks/fxaaTask.h>
#include <hvt/tasks/outline/outlineManager.h>
#include <hvt/tasks/outline/outlineTarget.h>
#include <hvt/tasks/ssaoTask.h>

#include <pxr/base/gf/frustum.h>
#include <pxr/base/tf/diagnosticMgr.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/imaging/hd/cameraSchema.h>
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
#include <pxr/imaging/hdx/selectionTracker.h>
#include <pxr/imaging/hdsi/domeLightCameraVisibilitySceneIndex.h>
#include <pxr/imaging/hdsi/legacyDisplayStyleOverrideSceneIndex.h>
#include <pxr/imaging/hdsi/primTypeAndPathPruningSceneIndex.h>
#include <pxr/imaging/hdsi/sceneGlobalsSceneIndex.h>
#include <pxr/imaging/hdsi/sceneMaterialPruningSceneIndex.h>
#include <pxr/imaging/hdSt/resourceRegistry.h>
#include <pxr/imaging/hdSt/subtextureIdentifier.h>
#include <pxr/imaging/hdSt/textureIdentifier.h>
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
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

namespace {

// Hidden Line's depth pass is drawn this much farther, in NDC depth (-1 to 1), so the wires in
// front of a surface win over it.
constexpr double kHiddenLineDepthBias = 0.0005;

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
const PXR_NS::TfToken kAovInputTask("aovInputTask");
const PXR_NS::TfToken kAovPictureTask("usdccAovPictureTask");
const PXR_NS::TfToken kMirrorLinesTask("usdccMirrorLinesTask");

// The colors a renderer of lines has beside `color` if it tells lines in mirrors from the others,
// as usdcc NPR does: those alone, and all others.
const PXR_NS::TfToken kReflectedLines("npr:reflection");
const PXR_NS::TfToken kDirectLines("npr:direct");

// How a renderer hands over the light that came by a mirror. An expression for light paths means
// something else in each: what is a mirror to the lines is glossy to usdcc Render, for one.
struct ReflectedLight {
    PXR_NS::TfToken renderer;
    PXR_NS::TfToken aov;
    // The setting that says this AOV can wait while something moves, so that the renderer keeps its
    // quick frames. It has no alpha in those.
    PXR_NS::TfToken canWait;
};
const std::vector<ReflectedLight>& reflectedLights() {
    static const std::vector<ReflectedLight> lights{
        {PXR_NS::TfToken("HdUcrRendererPlugin"), PXR_NS::TfToken("lpe:C<R[SG]>.*[LO]"),
         PXR_NS::TfToken("ucr:interactiveLightPaths")},
    };
    return lights;
}

// Ambient occlusion's look: how dark, how far it looks for occluders (a share of the frame's
// width) and with how many samples (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 2).
constexpr float kAoAmount = 1.0f;
constexpr float kAoScreenRadius = 0.05f;
constexpr int kAoSamples = 16;

// The outline's line width, in device pixels, to HVT's: its mask finds an edge within one
// pixel (3x3) or two (5x5) of a pixel, on both sides of it, and the blur softens and widens
// it a little more. Nothing wider: HVT has no larger kernel (its docs/outline.md,
// "Limitations").
// Phase 4's colors: the lead in its own; a hovered prim that is selected (or the lead) in its
// color halfway to white, one that isn't in the selection color at half strength.
PXR_NS::GfVec4f halfwayToWhite(const PXR_NS::GfVec4f& color) {
    return PXR_NS::GfVec4f(0.5f * (1.0f + color[0]), 0.5f * (1.0f + color[1]), 0.5f * (1.0f + color[2]), color[3]);
}

hvt::Outline::OutlineStyle outlineStyle(const ViewportHydra::Outline& outline) {
    hvt::Outline::OutlineStyle style;
    style.selectedColor = outline.color;
    style.selectionLeadColor = outline.leadColor;
    style.selectedHoverColor = halfwayToWhite(outline.color);
    style.selectionLeadHoverColor = halfwayToWhite(outline.leadColor);
    style.unselectedHoverColor = PXR_NS::GfVec4f(outline.color[0], outline.color[1], outline.color[2], 0.5f);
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

// The GPU the viewports draw with (phase 5): one Hgi, as a render index's delegate and every
// frame pass on it must draw with the same one. Made with the first viewport and freed with the
// last, each time with that viewport's context current; its contexts share with the others'
// (hydra_viewport_window.cpp), and each viewport has an arena of its own on GL (GlArena).
struct Gpu {
    PXR_NS::HgiUniquePtr hgi;
    std::unique_ptr<PXR_NS::HdDriver> driver;  // goes first
};

std::shared_ptr<Gpu> sharedGpu() {
    static std::weak_ptr<Gpu> current;
    if (std::shared_ptr<Gpu> gpu = current.lock()) return gpu;
    auto gpu = std::make_shared<Gpu>();
    gpu->hgi = PXR_NS::Hgi::CreatePlatformDefaultHgi();
    gpu->driver = std::make_unique<PXR_NS::HdDriver>(
        PXR_NS::HdDriver{PXR_NS::HgiTokens->renderDriver, PXR_NS::VtValue(gpu->hgi.get())});
    current = gpu;
    return gpu;
}

// The arena of the GL context current now: one for everything that draws in it through `hgi` (a
// viewport's renderer and its layers), freed with the last of them.
std::shared_ptr<GlArena> contextArena(PXR_NS::Hgi* hgi) {
    static std::map<const QOpenGLContext*, std::weak_ptr<GlArena>> arenas;
    std::erase_if(arenas, [](const auto& entry) { return entry.second.expired(); });
    std::weak_ptr<GlArena>& current = arenas[QOpenGLContext::currentContext()];
    if (std::shared_ptr<GlArena> arena = current.lock()) return arena;
    auto arena = std::make_shared<GlArena>(hgi);
    current = arena;
    return arena;
}

// Frees what Storm no longer uses. Everything of Storm's that draws through one Hgi (viewports,
// their layers) has one registry, so it outlives a viewport or a layer that goes, and nothing
// collects what that one had: the scene's buffers wait for the next edit that asks for it, the
// render targets for ever. Those are textures without a handle, and Storm looks for unused
// textures only after a handle went, so one is made and dropped here.
void collectStormGarbage(const PXR_NS::HdResourceRegistrySharedPtr& resources) {
    const auto registry = std::dynamic_pointer_cast<PXR_NS::HdStResourceRegistry>(resources);
    if (!registry) return;
    const PXR_NS::HdStTextureIdentifier nothing(PXR_NS::TfToken("usdcc:nothing"),
                                                std::make_unique<PXR_NS::HdStDynamicUvSubtextureIdentifier>());
    registry->AllocateTextureHandle(nothing, PXR_NS::HdStTextureType::Uv, PXR_NS::HdSamplerParameters(), 0,
                                    PXR_NS::HdStShaderCodePtr());
    registry->GarbageCollect();
}

// What a stage's scene is made with besides the stage, and may differ from viewport to viewport:
// the engine's display style (complexity, culling), scene materials and lights, the render pass,
// Color By, and the delegate's settings the viewport set (its renderer setting overrides, and the
// dome light's camera visibility, a display option delegates read as a setting). The delegate is
// the render index's, so viewports whose settings differ can't share one either. On Storm the
// dome light's visibility isn't among them: only its sky task reads it, each time it draws
// (applyDomeVisibility()).
struct SceneOptions {
    int refineLevel = 0;
    PXR_NS::TfToken cullStyle;
    bool sceneMaterials = true;
    bool sceneLights = true;
    PXR_NS::SdfPath renderPass;  // empty: the full scene
    std::shared_ptr<const PrimvarColorSceneIndex::State> colorBy;
    std::map<PXR_NS::TfToken, PXR_NS::VtValue> settings;  // only those not at the delegate's default

    // The same scene for two viewports. Color By's state changes in place (a new range, say),
    // so only whether there is one counts.
    bool sameScene(const SceneOptions& other) const {
        return refineLevel == other.refineLevel && cullStyle == other.cullStyle &&
               sceneMaterials == other.sceneMaterials && sceneLights == other.sceneLights && renderPass == other.renderPass &&
               static_cast<bool>(colorBy) == static_cast<bool>(other.colorBy) && settings == other.settings;
    }
};

const PXR_NS::TfToken kNextPass("next");
const PXR_NS::TfToken kPass("view");

// A render index with its delegate and, from a viewport's first frame of a stage, that stage's
// scene, with the selection (the stage's, so the same in every viewport). Held by the viewports
// that draw from it (phase 5), each through a frame pass of its own; freed with the last, with
// its context current. Main thread only.
class SharedScene {
public:
    // A new one with `pluginId`'s delegate and no scene yet; null if the delegate can't be made.
    static std::shared_ptr<SharedScene> make(const std::shared_ptr<Gpu>& gpu, const PXR_NS::TfToken& pluginId,
                                             const std::string& holder) {
        if (pluginId.IsEmpty()) return nullptr;
        // RenderMan's, say, of which another viewport or a final render may have the one there
        // can be (exclusive_renderers.h).
        ExclusiveRendererClaim claim(pluginId, holder);
        if (!claim.granted()) {
            USDCC_LOG_WARNING("usdcc.viewport", "{}", claim.refusal());
            return nullptr;
        }
        auto scene = std::shared_ptr<SharedScene>(new SharedScene(gpu));
        scene->m_claim = std::move(claim);
        hvt::RendererDescriptor descriptor;
        descriptor.hgiDriver = gpu->driver.get();
        descriptor.rendererName = pluginId.GetString();
        {
            // Once any UsdImagingGLEngine exists in the process (the selection overlay's, the
            // final renderer's), the scene index plugin it registers runs for every new render
            // index, this one too, finds no engine of its own for it and posts a coding error
            // ("Did not find appSceneIndices instance"). It adds nothing here: that one is
            // dropped, any other error is reported as usual when the mark goes.
            PXR_NS::TfErrorMark mark;
            hvt::ViewportEngine::CreateRenderer(scene->m_renderIndex, descriptor);
            PXR_NS::TfDiagnosticMgr& diagnostics = PXR_NS::TfDiagnosticMgr::GetInstance();
            for (auto error = mark.GetBegin(); error != diagnostics.GetErrorEnd();) {
                error = error->GetCommentary().find("appSceneIndices") != std::string::npos
                            ? diagnostics.EraseError(error)
                            : std::next(error);
            }
        }
        if (!scene->renderIndex()) return nullptr;
        scene->m_rendererId = pluginId;
        scene->m_isStorm = hvt::IsStormRenderDelegate(scene->renderIndex());
        all().push_back(scene);
        return scene;
    }

    // One that viewports share (on Storm, without Color By), showing `stage` with `options`;
    // null if there is none.
    static std::shared_ptr<SharedScene> find(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::TfToken& rendererId,
                                             const SceneOptions& options) {
        std::vector<std::weak_ptr<SharedScene>>& scenes = all();
        std::erase_if(scenes, [](const std::weak_ptr<SharedScene>& scene) { return scene.expired(); });
        for (const std::weak_ptr<SharedScene>& weak : scenes) {
            std::shared_ptr<SharedScene> scene = weak.lock();
            if (scene && scene->shareable() && scene->m_rendererId == rendererId && scene->shows(stage) &&
                scene->m_options.sameScene(options)) {
                return scene;
            }
        }
        return nullptr;
    }

    ~SharedScene() {
        releaseScene();
        const PXR_NS::HdResourceRegistrySharedPtr resources = delegate() ? delegate()->GetResourceRegistry() : nullptr;
        m_renderIndex.reset();  // before the Hgi it draws with
        collectStormGarbage(resources);
    }
    SharedScene(const SharedScene&) = delete;
    SharedScene& operator=(const SharedScene&) = delete;

    PXR_NS::HdRenderIndex* renderIndex() const { return m_renderIndex ? m_renderIndex->RenderIndex() : nullptr; }
    PXR_NS::HdRenderDelegate* delegate() const {
        PXR_NS::HdRenderIndex* index = renderIndex();
        return index ? index->GetRenderDelegate() : nullptr;
    }
    const PXR_NS::TfToken& rendererId() const { return m_rendererId; }
    bool isStorm() const { return m_isStorm; }
    bool hasScene() const { return static_cast<bool>(m_sceneIndex); }
    // A weak pointer, so a stage freed and another made at its address isn't taken for it.
    bool shows(const PXR_NS::UsdStageRefPtr& stage) const {
        return m_sceneIndex && get_pointer(m_stage) && get_pointer(m_stage) == get_pointer(stage);
    }
    const SceneOptions& options() const { return m_options; }
    // Other viewports may join it. Not with Color By: its state is one viewport's.
    bool shareable() const { return m_isStorm && m_sceneIndex && !m_options.colorBy; }
    // The frame passes drawing from it now.
    int viewers() const { return static_cast<int>(m_passes.size()); }

    // The stage's scene indices as UsdImagingGLEngine chains them (26.08, engine.cpp), not
    // HVT's CreateUSDSceneIndex, which has no display style and shows unloaded prims as
    // boxes: UsdImaging's chain with scene lights prunable after the stage, then the display
    // style (complexity, culling), then what the engine adds as app scene indices: the dome
    // light's camera visibility, the scene materials' pruning and the scene globals, which name
    // the render pass (a delegate's own scene indices apply it, Storm's say), and on Storm, after
    // the pruning, what it misses of changed materials (material_primvars_filter.h); last Color
    // By's filter, before a delegate's own scene indices, which may turn implicit surfaces into
    // meshes and must see its colors. Left out: the engine's prefix-path pruning (no excluded
    // paths), root overrides (no root transform) and legacy render settings (no render settings
    // prim, the camera is the window's).
    void createScene(const PXR_NS::UsdStageRefPtr& stage, const SceneOptions& options,
                     const PXR_NS::SdfPathVector& selected) {
        releaseScene();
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
        PXR_NS::HdSceneIndexBaseRefPtr materials = m_materialPruning;
        if (m_isStorm) materials = MaterialPrimvarsSceneIndex::New(materials);
        m_sceneGlobals = PXR_NS::HdsiSceneGlobalsSceneIndex::New(materials);
        m_colorByFilter = PrimvarColorSceneIndex::New(m_sceneGlobals);
        m_sceneIndex = m_colorByFilter;
        m_stage = stage;
        m_options = options;
        applyOptions(options);
        m_selected = selected;
        restoreSelection();
        renderIndex()->InsertSceneIndex(m_sceneIndex, PXR_NS::SdfPath::AbsoluteRootPath());
    }

    // Only once no frame pass draws from it: they use the scene's prims.
    void releaseScene() {
        if (renderIndex() && m_sceneIndex) renderIndex()->RemoveSceneIndex(m_sceneIndex);
        m_sceneIndex = nullptr;
        m_stageSceneIndex = nullptr;
        m_selectionSceneIndex = nullptr;
        m_stage = nullptr;
        m_lightPruning = nullptr;
        m_displayStyle = nullptr;
        m_domeVisibility = nullptr;
        m_materialPruning = nullptr;
        m_sceneGlobals = nullptr;
        m_colorByFilter = nullptr;
        m_options = SceneOptions{};
    }

    // What the engine sets on its scene indices before a frame: the refine level, cull style,
    // scene materials and lights, the render pass, the dome light's camera visibility from the
    // delegate's render setting (Storm reads the setting, other delegates the scene index); and
    // Color By's state. Each only when it changed.
    void applyOptions(const SceneOptions& options) {
        if (!m_sceneIndex) return;
        m_displayStyle->SetRefineLevelFallback(options.refineLevel);
        m_displayStyle->SetCullStyleFallback(options.cullStyle);
        m_materialPruning->SetEnabled(!options.sceneMaterials);
        if (m_lightPruning && m_sceneLights != options.sceneLights) {
            m_lightPruning->SetPathPredicate(options.sceneLights
                                                 ? PXR_NS::HdsiPrimTypeAndPathPruningSceneIndex::PathPredicate()
                                                 : [](const PXR_NS::SdfPath&) { return true; });
            m_sceneLights = options.sceneLights;
        }
        m_sceneGlobals->SetActiveRenderPassPrimPath(options.renderPass);
        if (m_colorByFilter->state() != options.colorBy) m_colorByFilter->setState(options.colorBy);
        applySettings(options.settings);
        m_options = options;
        if (m_isStorm) return;  // doesn't read it from the scene
        const PXR_NS::HdRenderDelegate* d = delegate();
        const bool visible = d ? d->GetRenderSetting(PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility)
                                     .GetWithDefault<bool>(true)
                               : true;
        if (visible != m_domeCameraVisible) {
            m_domeVisibility->SetDomeLightCameraVisibility(visible);
            m_domeCameraVisible = visible;
        }
    }

    // The settings a viewport set on the delegate, and those it no longer sets back to their
    // defaults. Only those that changed: a setting restarts a progressive render.
    void applySettings(const std::map<PXR_NS::TfToken, PXR_NS::VtValue>& settings) {
        PXR_NS::HdRenderDelegate* d = delegate();
        if (!d || settings == m_appliedSettings) return;
        for (const auto& [key, value] : m_appliedSettings) {
            if (!settings.contains(key)) d->SetRenderSetting(key, settingDefault(key));
        }
        for (const auto& [key, value] : settings) {
            if (d->GetRenderSetting(key) != value) d->SetRenderSetting(key, value);
        }
        m_appliedSettings = settings;
    }
    PXR_NS::VtValue settingDefault(const PXR_NS::TfToken& key) const {
        if (const PXR_NS::HdRenderDelegate* d = delegate()) {
            for (const PXR_NS::HdRenderSettingDescriptor& setting : d->GetRenderSettingDescriptors()) {
                if (setting.key == key) return setting.defaultValue;
            }
        }
        // An option the delegate takes without listing it (RendererSettingInfo::option).
        if (const std::optional<PXR_NS::VtValue> option = rendererOptionDefault(m_rendererId, key)) return *option;
        return PXR_NS::VtValue();
    }

    void setTime(PXR_NS::UsdTimeCode time) {
        if (m_stageSceneIndex) hvt::ViewportEngine::UpdateUSDSceneIndex(m_stageSceneIndex, time);
    }

    // Through UsdImaging's selection scene index, as the engine does with scene indices.
    void setSelected(const PXR_NS::SdfPathVector& paths) {
        m_selected = paths;
        restoreSelection();
    }
    // Only `path` for a moment (to see what selecting it marks), until restoreSelection().
    void selectOnly(const PXR_NS::SdfPath& path) {
        if (!m_selectionSceneIndex) return;
        m_selectionSceneIndex->ClearSelection();
        m_selectionSceneIndex->AddSelection(path);
    }
    void restoreSelection() {
        if (!m_selectionSceneIndex) return;
        m_selectionSceneIndex->ClearSelection();
        for (const PXR_NS::SdfPath& path : m_selected) m_selectionSceneIndex->AddSelection(path);
    }

    // A frame pass's uid in this render index, and the light paths it must leave out. HVT puts
    // a pass's built-in lights (the viewport's) under its uid, and a light task takes every
    // light in the render index (HdxSimpleLightTask): without these a viewport would be lit by
    // the others' lights too. A pass's excluded paths are given once, when it's made, so the
    // uids nest: the n-th pass is /usdccViewport{/next × n}/view, and leaves out the passes
    // before it that still draw and {/next × n+1}, where every later one goes.
    PXR_NS::SdfPath addPass(PXR_NS::SdfPathVector* excludedLights) {
        PXR_NS::SdfPath prefix("/usdccViewport");
        for (int i = 0; i < m_passesMade; ++i) prefix = prefix.AppendChild(kNextPass);
        ++m_passesMade;
        const PXR_NS::SdfPath uid = prefix.AppendChild(kPass);
        *excludedLights = m_passes;
        excludedLights->push_back(prefix.AppendChild(kNextPass));
        m_passes.push_back(uid);
        return uid;
    }
    void removePass(const PXR_NS::SdfPath& uid) { std::erase(m_passes, uid); }

private:
    explicit SharedScene(std::shared_ptr<Gpu> gpu) : m_gpu(std::move(gpu)) {}

    // Every one there is, to find a shared one in: weak, so they go with their last viewport.
    static std::vector<std::weak_ptr<SharedScene>>& all() {
        static std::vector<std::weak_ptr<SharedScene>> scenes;
        return scenes;
    }

    ExclusiveRendererClaim m_claim;  // outlives the render index, and with it the delegate
    std::shared_ptr<Gpu> m_gpu;      // outlives the render index
    hvt::RenderIndexProxyPtr m_renderIndex;
    PXR_NS::TfToken m_rendererId;
    bool m_isStorm = true;

    PXR_NS::HdSceneIndexBaseRefPtr m_sceneIndex;
    PXR_NS::UsdImagingStageSceneIndexRefPtr m_stageSceneIndex;
    PXR_NS::UsdImagingSelectionSceneIndexRefPtr m_selectionSceneIndex;
    PXR_NS::UsdStagePtr m_stage;  // the stage the scene indices show
    PXR_NS::HdsiPrimTypeAndPathPruningSceneIndexRefPtr m_lightPruning;
    PXR_NS::HdsiLegacyDisplayStyleOverrideSceneIndexRefPtr m_displayStyle;
    PXR_NS::HdsiDomeLightCameraVisibilitySceneIndexRefPtr m_domeVisibility;
    PXR_NS::HdsiSceneMaterialPruningSceneIndexRefPtr m_materialPruning;
    PXR_NS::HdsiSceneGlobalsSceneIndexRefPtr m_sceneGlobals;
    PrimvarColorSceneIndex::RefPtr m_colorByFilter;
    SceneOptions m_options;
    bool m_sceneLights = true;
    bool m_domeCameraVisible = true;
    PXR_NS::SdfPathVector m_selected;
    std::map<PXR_NS::TfToken, PXR_NS::VtValue> m_appliedSettings;  // by applySettings()

    int m_passesMade = 0;
    PXR_NS::SdfPathVector m_passes;  // the uids of the passes drawing from it now
};

// HVT: a frame pass of the viewport's own over a render index with the stage's scene indices in
// it, shared with other viewports where it can be (SharedScene, phase 5), that presents into the
// framebuffer bound at render().
//
// It does what UsdImagingGLEngine did for the viewport
// (docs/in-progress/HYDRA_VIEWPORT_TOOLBOX.md §6, phase 1): drawing as the engine's params say,
// with the engine's scene index chain (complexity, culling, scene lights and materials, dome light
// visibility), camera, lights, background, color correction (sRGB and OCIO), renderer switching,
// settings, commands, pause, stats, selection and picking, instances included. Color By's filter is
// in its scene (SharedScene), so a viewport with Color By has a render index of its own. Before the
// engine went, Storm's frames matched the engine's byte for byte in every shading mode,
// display option and view transform (tools/hvt_frames).
class HvtHydra final : public ViewportHydra {
public:
    HvtHydra(const PXR_NS::TfToken& pluginId, std::string holder) : m_holder(std::move(holder)) {
        useHvtResourcesOnce();
        m_gpu = sharedGpu();
        m_arena = contextArena(m_gpu->hgi.get());
        if (!makeRenderer(pluginId)) {
            const PXR_NS::TfToken fallback = EngineParams::_GetDefaultRendererPluginId();  // as the engine falls back
            if (fallback != pluginId) makeRenderer(fallback);
        }
    }

    ~HvtHydra() override {
        releasePass();
        m_scene.reset();  // freed here if no other viewport draws from it
        m_arena.reset();  // with the context still current
    }

    PXR_NS::TfToken rendererId() const override { return m_scene ? m_scene->rendererId() : PXR_NS::TfToken(); }

    bool setRenderer(const PXR_NS::TfToken& pluginId) override {
        if (pluginId == rendererId() && delegate()) return true;
        const PXR_NS::TfToken previous = rendererId();
        if (makeRenderer(pluginId)) return true;
        makeRenderer(previous);  // the one it had, as the engine keeps it
        return false;
    }

    // This viewport's: kept here and set on the delegate when it draws (SceneOptions), so a
    // viewport sharing the render index doesn't get them, and leaves it at its next frame.
    PXR_NS::VtValue rendererSetting(const PXR_NS::TfToken& key) const override {
        if (const auto found = m_settings.find(key); found != m_settings.end()) return found->second;
        if (m_scene) return m_scene->settingDefault(key);
        return PXR_NS::VtValue();
    }
    void setRendererSetting(const PXR_NS::TfToken& key, const PXR_NS::VtValue& value) override {
        if (!m_scene) return;
        if (value == m_scene->settingDefault(key)) {
            m_settings.erase(key);
        } else {
            m_settings[key] = value;
        }
        // Its own render index (or none drawn yet): at once, as UsdImagingGLEngine did.
        if (m_scene.use_count() == 1 && !m_scene->hasScene()) {
            if (PXR_NS::HdRenderDelegate* d = delegate()) d->SetRenderSetting(key, value);
        }
    }
    PXR_NS::HdCommandDescriptors rendererCommands() const override {
        PXR_NS::HdRenderDelegate* d = delegate();
        return d ? d->GetCommandDescriptors() : PXR_NS::HdCommandDescriptors{};
    }
    bool runRendererCommand(const PXR_NS::TfToken& name, const PXR_NS::HdCommandArgs& args) override {
        PXR_NS::HdRenderDelegate* d = delegate();
        return d && d->InvokeCommand(name, args);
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

    // A frame pass renders to AOVs, the color one included, whatever the delegate.
    void requestColorAov() override {}
    PXR_NS::HdFormat colorBufferFormat() const override {
        const PXR_NS::HdRenderBuffer* buffer = m_framePass ? m_framePass->GetRenderBuffer(PXR_NS::HdAovTokens->color) : nullptr;
        return buffer ? buffer->GetFormat() : PXR_NS::HdFormatInvalid;
    }

    std::vector<PXR_NS::TfToken> aovs() const override {
        const PXR_NS::HdRenderDelegate* d = delegate();
        return d ? delegateAovs(*d) : std::vector<PXR_NS::TfToken>{};
    }
    void setAov(const PXR_NS::TfToken& aov) override { m_aov = aov; }

    bool tellsMirrorLines() const override { return hasAov(kReflectedLines) && hasAov(kDirectLines); }
    void setMirrorLinesApart(bool apart) override {
        m_mirrorsApart = apart;
        if (!apart) m_mirrorLines.reset();
    }
    std::shared_ptr<const MirrorLines> mirrorLines() const override { return m_mirrorLines; }
    bool takesMirrorLines() const override {
        const ReflectedLight* const light = reflectedLight();
        return light && hasAov(light->aov);
    }
    void setMirrorLines(std::vector<MirrorLinesLayer> layers) override { m_linesToTake = std::move(layers); }

    void setRenderBufferSize(const PXR_NS::GfVec2i& size) override { m_bufferSize = size; }
    void setRenderViewport(const PXR_NS::GfVec4d& viewport) override { m_viewport = viewport; }
    void setCameraState(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection) override {
        m_view = view;
        m_projection = projection;
    }
    void setCameraLens(const std::optional<CameraLens>& lens) override { m_lens = lens; }
    void setCameraShutter(const std::optional<CameraShutter>& shutter) override { m_shutter = shutter; }
    void setLightingState(const PXR_NS::GlfSimpleLightVector& lights, const PXR_NS::GlfSimpleMaterial& material,
                          const PXR_NS::GfVec4f& sceneAmbient) override {
        m_lights = lights;
        m_material = material;
        m_ambient = sceneAmbient;
    }

    void setEffects(const Effects& effects) override { m_effects = effects; }

    void releaseStage() override {
        releasePass();
        if (!m_scene) return;
        // Its own: the scene goes, the delegate stays. Shared: the others keep it.
        if (m_scene.use_count() == 1) {
            m_scene->releaseScene();
        } else {
            leaveScene();
        }
    }

    void leaveSharedScene() override {
        if (!m_scene || m_scene.use_count() == 1) return;
        releasePass();
        leaveScene();
    }

    bool drawsOutline() const override { return m_scene && m_scene->isStorm() && delegate(); }
    void setOutline(const Outline& outline) override { m_outlineWanted = outline; }

    void setPrimvarColoring(std::shared_ptr<const PrimvarColorSceneIndex::State> state) override {
        m_colorBy = std::move(state);
    }

    void setRenderPass(const PXR_NS::SdfPath& pass) override { m_renderPass = pass; }

    void render(const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) override {
        const GlArena::Use arena(m_arena.get());
        if (!preparePass(root, params)) return;
        // Presented into the framebuffer bound now: ours, cleared to the background.
        GLint framebuffer = 0;
        if (QOpenGLContext* context = QOpenGLContext::currentContext()) {
            context->functions()->glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &framebuffer);
        }
        m_framePass->GetRenderBufferManager()->SetPresentationOutput(PXR_NS::HgiTokens->OpenGL,
                                                                     PXR_NS::VtValue(static_cast<uint32_t>(framebuffer)));
        const PXR_NS::HdTaskSharedPtrVector tasks = m_framePass->GetRenderTasks();
        if (!showsColor()) dropNeyeInput();
        if (drawsMirrorsApart()) showDirectLines();
        applyLens();
        m_framePass->Render(tasks);
        ++m_framesDrawn;
        if (drawsMirrorsApart()) readMirrorLines();
    }

    void setSelectionColor(const PXR_NS::GfVec4f& color) override { m_selectionColor = color; }
    void setSelected(const PXR_NS::SdfPathVector& paths) override {
        m_selected = paths;
        if (m_scene) m_scene->setSelected(paths);
        m_subsetFacesWanted = true;
        // The prims may have changed since the lead and hover were worked out (a selection
        // follows namespace edits): work them out again.
        m_leadTargets = {};
        m_hoverTargets = {};
    }

    std::optional<Hit> pick(const PXR_NS::GfMatrix4d& view, const PXR_NS::GfMatrix4d& projection,
                            const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) override {
        const GlArena::Use arena(m_arena.get());
        if (!preparePass(root, params)) return std::nullopt;
        // Through this pass's own pick task, with the pick region's matrices: another viewport
        // drawn last on the same render index doesn't change it.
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
        const PXR_NS::HdxPrimOriginInfo origin =
            PXR_NS::HdxPrimOriginInfo::FromPickHit(m_scene->renderIndex()->GetTerminalSceneIndex(), hits.front());
        return Hit{origin.GetFullPath(), hits.front().worldSpaceHitPoint};
    }

    std::shared_ptr<const SelectedPixels> selectedPixels() override {
        PXR_NS::HdRenderIndex* const index = m_scene ? m_scene->renderIndex() : nullptr;
        if (!m_framePass || !index || m_scene->isStorm()) return nullptr;
        PXR_NS::HdRenderBuffer* const prims = m_framePass->GetRenderBuffer(PXR_NS::HdAovTokens->primId);
        if (!prims || prims->GetFormat() != PXR_NS::HdFormatInt32) return nullptr;
        // The scene's selection and the subsets' faces, as Hydra lays them out for its own
        // highlight (Solid), which reads the same ids.
        if (!m_shownSelection || m_shownIndex != index) {
            m_shownSelection = std::make_unique<PXR_NS::HdxSelectionTracker>();
            m_shownSelection->SetSelection(subsetSelection());
            m_shownIndex = index;
            m_shownFor.reset();
        }
        // The tracker's version counts the scene's selection only once it has been asked for.
        const auto now = [this] { return std::pair(m_shownSelection->GetVersion(), m_framesDrawn); };
        if (m_shownFor && *m_shownFor == now()) return m_shown;
        PXR_NS::VtIntArray offsets;
        const bool any = m_shownSelection->GetSelectionOffsetBuffer(index, true, false, &offsets);
        m_shownFor = now();
        m_shown.reset();
        if (!any) return nullptr;

        const GlArena::Use arena(m_arena.get());
        // One id a pixel, as the prim ids are, or left out.
        const auto sameSize = [&](const PXR_NS::TfToken& aov) -> PXR_NS::HdRenderBuffer* {
            PXR_NS::HdRenderBuffer* const buffer = m_framePass->GetRenderBuffer(aov);
            const bool fits = buffer && buffer->GetFormat() == PXR_NS::HdFormatInt32 &&
                              buffer->GetWidth() == prims->GetWidth() && buffer->GetHeight() == prims->GetHeight();
            return fits ? buffer : nullptr;
        };
        PXR_NS::HdRenderBuffer* const instances = sameSize(PXR_NS::HdAovTokens->instanceId);
        PXR_NS::HdRenderBuffer* const elements = sameSize(PXR_NS::HdAovTokens->elementId);
        const auto ids = [](PXR_NS::HdRenderBuffer* buffer) -> const std::int32_t* {
            if (!buffer) return nullptr;
            buffer->Resolve();
            return static_cast<const std::int32_t*>(buffer->Map());
        };
        SelectedPixels pixels = selectedPixelsOf(offsets, ids(prims), ids(instances), ids(elements), prims->GetWidth(),
                                                 prims->GetHeight());
        for (PXR_NS::HdRenderBuffer* buffer : {prims, instances, elements}) {
            if (buffer) buffer->Unmap();
        }
        if (!pixels.shown.empty()) m_shown = std::make_shared<const SelectedPixels>(std::move(pixels));
        return m_shown;
    }

private:
    PXR_NS::HdRenderDelegate* delegate() const { return m_scene ? m_scene->delegate() : nullptr; }

    bool showsColor() const { return m_aov == PXR_NS::HdAovTokens->color; }

    bool hasAov(const PXR_NS::TfToken& aov) const {
        const PXR_NS::HdRenderDelegate* d = delegate();
        return d && d->GetDefaultAovDescriptor(aov).format != PXR_NS::HdFormatInvalid;
    }
    // This renderer's, or null.
    const ReflectedLight* reflectedLight() const {
        const PXR_NS::TfToken renderer = rendererId();
        for (const ReflectedLight& light : reflectedLights()) {
            if (light.renderer == renderer) return &light;
        }
        return nullptr;
    }
    bool drawsMirrorsApart() const { return m_mirrorsApart && showsColor() && tellsMirrorLines(); }
    bool takesLinesNow() const { return !m_linesToTake.empty() && showsColor() && takesMirrorLines(); }

    // The frame pass and what is in it go before the render index they draw from.
    void releasePass() {
        if (m_lensOverlay) {
            if (m_scene && m_scene->renderIndex()) m_scene->renderIndex()->RemoveSceneIndex(m_lensOverlay->sceneIndex());
            m_lensOverlay.reset();
        }
        m_outline.reset();  // before its frame pass, which it points to
        m_outlineSelection.reset();
        m_outlineInputs.reset();
        m_shownSelection.reset();  // it holds the scene
        m_shownFor.reset();
        m_shown.reset();
        m_leadTargets = {};
        m_hoverTargets = {};
        if (m_framePass) {
            const GlArena::Use arena(m_arena.get());
            m_framePass.reset();
            if (delegate()) collectStormGarbage(delegate()->GetResourceRegistry());
        }
        m_aoTask = PXR_NS::SdfPath();
        m_fxaaTask = PXR_NS::SdfPath();
        m_aovTask = PXR_NS::SdfPath();
        m_mirrorTask = PXR_NS::SdfPath();
        if (m_scene && !m_passUid.IsEmpty()) m_scene->removePass(m_passUid);
        m_passUid = PXR_NS::SdfPath();
    }

    // Gives the frame pass's camera, which its render tasks have put in the render index, the
    // lens setCameraLens() asks for and setCameraShutter()'s shutter.
    void applyLens() {
        PXR_NS::HdRenderIndex* const index = m_scene->renderIndex();
        const PXR_NS::SdfPath& camera = m_framePass->params().renderParams.camera;
        const PXR_NS::HdSceneIndexBaseRefPtr terminal = index->GetTerminalSceneIndex();
        const PXR_NS::HdFloatDataSourceHandle focalLength =
            terminal ? PXR_NS::HdCameraSchema::GetFromParent(terminal->GetPrim(camera).dataSource).GetFocalLength() : nullptr;
        m_lensOverlay->set(camera, focalLength ? focalLength->GetTypedValue(0.0f) : 0.0, m_lens, m_view.GetInverse(), m_shutter);
    }

    // A render index of its own, with the same renderer, in place of a shared one (null if the
    // delegate can't be made).
    void leaveScene() {
        // Its settings follow at its next frame (SharedScene::applyOptions()).
        m_scene = SharedScene::make(m_gpu, m_scene->rendererId(), m_holder);
    }

    // A render index with `pluginId`'s delegate; the scene and the pass follow at the next
    // render(). False, with none, if the delegate can't be made.
    bool makeRenderer(const PXR_NS::TfToken& pluginId) {
        releasePass();
        m_scene.reset();
        m_settings.clear();  // another delegate starts from its defaults
        m_scene = SharedScene::make(m_gpu, pluginId, m_holder);
        return m_scene != nullptr;
    }

    SceneOptions sceneOptions(const PXR_NS::UsdImagingGLRenderParams& params) const {
        SceneOptions options;
        options.refineLevel = refineLevel(params.complexity);
        options.cullStyle = cullStyleToken(params.cullStyle);
        options.sceneMaterials = params.enableSceneMaterials;
        options.sceneLights = params.enableSceneLights;
        options.renderPass = m_renderPass;
        options.colorBy = m_colorBy;
        options.settings = m_settings;
        if (m_scene->isStorm()) options.settings.erase(PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility);
        // With lines in mirrors or without: a change would start the picture again. Not where that
        // light itself is what is shown.
        if (const ReflectedLight* const light = reflectedLight()) {
            options.settings[light->canWait] = PXR_NS::VtValue(showsColor());
        }
        return options;
    }

    // Storm's sky is this pass's, whatever the others in the render index have: one of them may
    // show the dome light's map and another not (a viewport and its layer).
    void applyDomeVisibility() {
        if (!m_scene->isStorm()) return;
        const PXR_NS::TfToken& key = PXR_NS::HdRenderSettingsTokens->domeLightCameraVisibility;
        const PXR_NS::VtValue wanted = rendererSetting(key);
        if (delegate()->GetRenderSetting(key) != wanted) delegate()->SetRenderSetting(key, wanted);
    }

    // The scene this frame draws from (phase 5): another viewport's that shows the stage with
    // the same options, on Storm without Color By; else its own, made for the stage, or changed
    // in place for new options; or, if other viewports draw from the one it has, a new one.
    void useScene(const PXR_NS::UsdStageRefPtr& stage, const SceneOptions& options) {
        if (m_scene->shows(stage) && m_scene->options().sameScene(options)) return;
        if (m_scene->isStorm() && !options.colorBy) {
            std::shared_ptr<SharedScene> shared = SharedScene::find(stage, m_scene->rendererId(), options);
            if (shared && shared != m_scene) {
                releasePass();
                m_scene = std::move(shared);  // the one it had goes if it was its alone
                USDCC_LOG_INFO("usdcc.viewport", "The viewport draws from a render index shared with {} other(s)",
                               m_scene->viewers());
                return;
            }
        }
        if (m_scene.use_count() > 1) {
            releasePass();
            leaveScene();
            if (!m_scene) return;
            USDCC_LOG_INFO("usdcc.viewport", "The viewport leaves a shared render index for one of its own");
        }
        if (!m_scene->shows(stage)) {
            releasePass();
            m_scene->createScene(stage, options, m_selected);
        }
        // Else the options change in place (preparePass()).
    }

    // HVT's default tasks (ViewportEngine::CreateFramePass), and for Storm the engine's skydome
    // task, which HVT can make but leaves out: it draws a dome light's texture behind the
    // geometry. Before the first render task, as the engine's task controller orders it. A uid
    // of its own in the render index, and the other passes' lights left out (SharedScene::addPass).
    hvt::FramePassPtr createFramePass() {
        hvt::FramePassDescriptor descriptor;
        descriptor.renderIndex = m_scene->renderIndex();
        descriptor.uid = m_scene->addPass(&descriptor.excludedLightPaths);
        m_passUid = descriptor.uid;
        auto pass = std::make_unique<hvt::FramePass>(descriptor.uid.GetText());
        pass->Initialize(descriptor);
        const auto [taskIds, renderTaskIds] = pass->CreatePresetTasks(hvt::FramePass::PresetTaskLists::Default);
        if (m_scene->isStorm() && !renderTaskIds.empty()) {
            hvt::FramePass* const passPtr = pass.get();
            hvt::CreateSkyDomeTask(
                pass->GetTaskManager(), pass->GetRenderBufferManager(),
                [passPtr]() -> const hvt::BasicLayerParams* { return &passPtr->params(); }, renderTaskIds.front(),
                hvt::TaskManager::InsertionOrder::insertBefore);
        }
        addEffectTasks(*pass);
        if (m_scene->isStorm()) {
            // After the view transform and FXAA, just before the present: the outline is in the
            // selection color as shown, as SelectionOverlay draws it, and keeps its own edges.
            const PXR_NS::SdfPath present =
                pass->GetTaskManager()->GetTaskPath(PXR_NS::HdxPrimitiveTokens->presentTask);
            m_outline = std::make_unique<hvt::Outline::OutlineManager>();
            m_outline->Install(*pass, present, hvt::TaskManager::InsertionOrder::insertBefore);
        }
        return pass;
    }

    // The outline setOutline() asks for, with the selection's prims and instances as the
    // render index has them, and the lead's and the hover's (phase 4). Cheap when nothing
    // changed: the manager compares.
    void applyOutline() {
        if (!m_outline) return;
        m_outline->SetStyle(outlineStyle(m_outlineWanted));
        if (!m_outlineWanted.enabled || !showsColor()) {
            m_outline->SetInputs({});  // its tasks then skip their work
            return;
        }
        // The lead's and the hover's first: working them out goes through the selection scene
        // index, and puts the selection back after.
        hvt::Outline::OutlineInputs inputs;
        inputs.leadTargets = targetsFor(m_outlineWanted.lead, m_leadTargets);
        inputs.hoverTargets = targetsFor(m_outlineWanted.hover, m_hoverTargets);
        inputs.isHoverSelected = m_outlineWanted.hoverSelected;
        const hvt::Outline::OutlineInputs& selected = outlineInputs();
        inputs.selectedPaths = selected.selectedPaths;
        inputs.selectedTargets = selected.selectedTargets;
        m_outline->SetInputs(std::move(inputs));
    }

    // UsdImaging's selection scene index puts a `selections` data source on the render index's
    // prims for each selected path: on the prim itself, or, for a native instance or a prim in
    // one, on the prototype's prims with the instancers and instances it selects. Read back as
    // outline targets: a prim selected whole without instance levels; an instance restricted
    // to the instances it selects, so one instance is outlined, not every instance of its
    // prototype (docs/done/VIEWPORT_SELECTION.md §7). Its instance indices are the instancer-wide
    // ones OutlineTarget asks for. The observer is made on first use: it walks the scene once to
    // find what is selected.
    hvt::Outline::OutlineTargets markedTargets() {
        PXR_NS::HdSceneIndexBaseRefPtr terminal = m_scene->renderIndex()->GetTerminalSceneIndex();
        if (!m_outlineSelection) {
            m_outlineSelection = std::make_unique<PXR_NS::HdxSelectionSceneIndexObserver>();
            m_outlineSelection->SetSceneIndex(terminal);
        }
        hvt::Outline::OutlineTargets targets;
        const PXR_NS::HdSelectionSharedPtr selection = m_outlineSelection->GetSelection();
        if (!selection) return targets;
        for (const PXR_NS::SdfPath& path : selection->GetAllSelectedPrimPaths()) {
            const PXR_NS::HdSelectionsSchema selections =
                PXR_NS::HdSelectionsSchema::GetFromParent(terminal->GetPrim(path).dataSource);
            for (size_t i = 0; i < selections.GetNumElements(); ++i) {
                const PXR_NS::HdSelectionSchema entry = selections.GetElement(i);
                const PXR_NS::HdBoolDataSourceHandle fully = entry.GetFullySelected();
                if (!fully || !fully->GetTypedValue(0.0f)) continue;
                hvt::Outline::OutlineTarget target{path, {}};
                const PXR_NS::HdInstanceIndicesVectorSchema nested = entry.GetNestedInstanceIndices();
                for (size_t level = 0; level < nested.GetNumElements(); ++level) {
                    const PXR_NS::HdInstanceIndicesSchema indices = nested.GetElement(level);
                    const PXR_NS::HdPathDataSourceHandle instancer = indices.GetInstancer();
                    const PXR_NS::HdIntArrayDataSourceHandle kept = indices.GetInstanceIndices();
                    if (!instancer || !kept) continue;
                    target.instanceLevels.push_back({instancer->GetTypedValue(0.0f), kept->GetTypedValue(0.0f)});
                }
                targets.push_back(std::move(target));
            }
        }
        return targets;
    }

    // The selection as outline inputs, worked out again only when the observer's version
    // changes: a prim selected whole into `selectedPaths`, an instance into `selectedTargets`.
    const hvt::Outline::OutlineInputs& outlineInputs() {
        if (!m_outlineSelection) markedTargets();  // makes the observer
        const int version = m_outlineSelection->GetVersion();
        if (m_outlineInputs && m_outlineInputsVersion == version) return *m_outlineInputs;
        m_outlineInputs = hvt::Outline::OutlineInputs{};
        m_outlineInputsVersion = version;
        for (hvt::Outline::OutlineTarget& target : markedTargets()) {
            if (target.instanceLevels.empty()) {
                m_outlineInputs->selectedPaths.push_back(target.path);
            } else {
                m_outlineInputs->selectedTargets.push_back(std::move(target));
            }
        }
        return *m_outlineInputs;
    }

    // The lead's or the hover's targets: what the selection scene index marks for that path
    // alone, as a click on it would select it. Worked out by selecting only it for a moment,
    // then putting the selection back, so an instance is the same instances as when selected.
    // Kept until the path changes or the selection does (setSelected()).
    struct PathTargets {
        PXR_NS::SdfPath path;
        hvt::Outline::OutlineTargets targets;
        bool known = false;
    };
    const hvt::Outline::OutlineTargets& targetsFor(const PXR_NS::SdfPath& path, PathTargets& cache) {
        if (cache.known && cache.path == path) return cache.targets;
        cache = PathTargets{path, {}, true};
        if (path.IsEmpty() || !m_scene || !m_scene->hasScene()) return cache.targets;
        m_scene->selectOnly(path);
        cache.targets = markedTargets();
        m_scene->restoreSelection();
        return cache.targets;
    }

    // HVT's ambient occlusion before the color correction, on the frame's linear color, as
    // its how-to 05 adds it, and FXAA just before the present, on the display's color, as
    // how-to 06. Both disabled until setEffects() asks for them (applyEffects()).
    void addEffectTasks(hvt::FramePass& pass) {
        hvt::FramePass* const passPtr = &pass;
        const hvt::TaskManagerPtr& manager = pass.GetTaskManager();
        const PXR_NS::SdfPath present = manager->GetTaskPath(PXR_NS::HdxPrimitiveTokens->presentTask);
        PXR_NS::SdfPath beforeAo = manager->GetTaskPath(kColorCorrectionTask);
        if (beforeAo.IsEmpty()) beforeAo = present;
        if (beforeAo.IsEmpty()) return;  // no present task: nothing to put them before

        // Before both, on the renderer's own color.
        auto commitMirrorLines = [this, passPtr](hvt::TaskManager::GetTaskValueFn const&,
                                                 hvt::TaskManager::SetTaskValueFn const& setValue) {
            const auto pathOf = [passPtr](const PXR_NS::TfToken& aov) {
                const PXR_NS::HdRenderBuffer* buffer = passPtr->GetRenderBuffer(aov);
                return buffer ? buffer->GetId() : PXR_NS::SdfPath();
            };
            MirrorLinesTaskParams params;
            if (takesLinesNow()) params = {pathOf(PXR_NS::HdAovTokens->color), pathOf(reflectedLight()->aov), m_linesToTake};
            setValue(PXR_NS::HdTokens->params, PXR_NS::VtValue(params));
        };
        m_mirrorTask = manager->AddTask<MirrorLinesTask>(kMirrorLinesTask, MirrorLinesTaskParams(), commitMirrorLines,
                                                         beforeAo, hvt::TaskManager::InsertionOrder::insertBefore);
        manager->EnableTask(m_mirrorTask, false);  // until applyAov()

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
        if (!present.IsEmpty()) {
            auto commitAov = [this, passPtr](hvt::TaskManager::GetTaskValueFn const&,
                                             hvt::TaskManager::SetTaskValueFn const& setValue) {
                const auto pathOf = [passPtr](const PXR_NS::TfToken& aov) {
                    const PXR_NS::HdRenderBuffer* buffer = passPtr->GetRenderBuffer(aov);
                    return buffer ? buffer->GetId() : PXR_NS::SdfPath();
                };
                AovPictureTaskParams params{m_aov, pathOf(m_aov), {}};
                // Embree writes an id for a miss but no depth or normal: those keep what its
                // coarse preview, or the last camera, left there.
                if (rendererId() == "HdEmbreeRendererPlugin") params.primIds = pathOf(PXR_NS::HdAovTokens->primId);
                setValue(PXR_NS::HdTokens->params, PXR_NS::VtValue(params));
            };
            m_aovTask = manager->AddTask<AovPictureTask>(kAovPictureTask, AovPictureTaskParams(), commitAov, present,
                                                         hvt::TaskManager::InsertionOrder::insertBefore);
            manager->EnableTask(m_aovTask, !showsColor());
        }
        const Effects effects = shownEffects();
        if (!m_aoTask.IsEmpty()) manager->EnableTask(m_aoTask, effects.ambientOcclusion);
        if (!m_fxaaTask.IsEmpty()) manager->EnableTask(m_fxaaTask, effects.fxaa);
        m_aoEnabled = effects.ambientOcclusion;
        m_fxaaEnabled = effects.fxaa;
    }

    // The AOV shown is rendered beside the color and the depth, and AovPictureTask puts its
    // picture in the color's place before the present. HVT's own way (`visualizeAOV`) isn't
    // used: it presents no depth, so the grid would show through the scene, leaves a renderer
    // other than Storm without the ids a click is looked up in, and gets the pictures of some
    // formats wrong (docs/done/VIEWPORT_DISPLAY.md §8).
    void applyAov(hvt::FramePassParams& pass) {
        pass.renderOutputs.clear();  // HVT's defaults
        // One sample a pixel: an average of two ids, depths or normals is neither, and Metal
        // leaves garbage for ids.
        pass.enableMultisampling = showsColor();
        if (!m_aovTask.IsEmpty()) m_framePass->GetTaskManager()->EnableTask(m_aovTask, !showsColor());
        if (!m_mirrorTask.IsEmpty()) m_framePass->GetTaskManager()->EnableTask(m_mirrorTask, takesLinesNow());
        PXR_NS::TfTokenVector more;
        if (!showsColor()) more.push_back(m_aov);
        if (takesLinesNow()) more.push_back(reflectedLight()->aov);
        if (drawsMirrorsApart()) more.insert(more.end(), {kReflectedLines, kDirectLines});
        PXR_NS::TfTokenVector outputs = m_framePass->GetDefaultAOVs();
        std::erase_if(more, [&](const PXR_NS::TfToken& aov) {
            return std::find(outputs.begin(), outputs.end(), aov) != outputs.end();
        });
        if (more.empty()) return;
        outputs.insert(outputs.end(), more.begin(), more.end());
        pass.renderOutputs = std::move(outputs);
    }

    // The lines that aren't in mirrors in the color's place: they go through the view transform and
    // into the framebuffer as it does. After GetRenderTasks(), which sets the task's params each
    // frame.
    void showDirectLines() {
        PXR_NS::HdRenderBuffer* const direct = m_framePass->GetRenderBuffer(kDirectLines);
        const hvt::TaskManagerPtr& manager = m_framePass->GetTaskManager();
        const PXR_NS::SdfPath task = manager->GetTaskPath(kAovInputTask);
        if (!direct || task.IsEmpty()) return;
        const PXR_NS::VtValue value = manager->GetTaskValue(task, PXR_NS::HdTokens->params);
        if (!value.IsHolding<hvt::AovInputTaskParams>()) return;
        hvt::AovInputTaskParams params = value.UncheckedGet<hvt::AovInputTaskParams>();
        params.aovBuffer = direct;
        params.aovBufferPath = direct->GetId();
        manager->SetTaskValue(task, PXR_NS::HdTokens->params, PXR_NS::VtValue(params));
    }

    void readMirrorLines() {
        // usdcc NPR counts the mirrors that show lines. Without any, the renderer underneath
        // needn't work out their light.
        const PXR_NS::VtDictionary stats = renderStats();
        const auto mirrors = stats.find("mirrors");
        PXR_NS::HdRenderBuffer* const buffer = m_framePass->GetRenderBuffer(kReflectedLines);
        if (!buffer || (mirrors != stats.end() && mirrors->second == PXR_NS::VtValue(0))) {
            m_mirrorLines.reset();
            return;
        }
        buffer->Resolve();
        MirrorLines lines = mirrorLinesOf(buffer->GetFormat(), buffer->Map(), buffer->GetWidth(), buffer->GetHeight());
        buffer->Unmap();
        if (!m_mirrorLines || *m_mirrorLines != lines) m_mirrorLines = std::make_shared<const MirrorLines>(std::move(lines));
    }

    // HVT uploads the `Neye` buffer, when it's rendered, for the ambient occlusion, which is off
    // here. Metal has no texture format for a three component one, and says so as an error.
    // After GetRenderTasks(), which sets the task's params each frame.
    void dropNeyeInput() {
        const hvt::TaskManagerPtr& manager = m_framePass->GetTaskManager();
        const PXR_NS::SdfPath task = manager->GetTaskPath(kAovInputTask);
        if (task.IsEmpty()) return;
        const PXR_NS::VtValue value = manager->GetTaskValue(task, PXR_NS::HdTokens->params);
        if (!value.IsHolding<hvt::AovInputTaskParams>()) return;
        hvt::AovInputTaskParams params = value.UncheckedGet<hvt::AovInputTaskParams>();
        if (!params.neyeBuffer) return;
        params.neyeBufferPath = PXR_NS::SdfPath();
        params.neyeBuffer = nullptr;
        manager->SetTaskValue(task, PXR_NS::HdTokens->params, PXR_NS::VtValue(params));
    }

    // What setEffects() asks for while the color shows: the effects work on a picture, and
    // would change another AOV's data.
    Effects shownEffects() const { return showsColor() ? m_effects : Effects{}; }

    // shownEffects() on the tasks, when they changed.
    void applyEffects() {
        if (!m_framePass) return;
        const hvt::TaskManagerPtr& manager = m_framePass->GetTaskManager();
        const Effects effects = shownEffects();
        if (!m_aoTask.IsEmpty() && m_aoEnabled != effects.ambientOcclusion) {
            manager->EnableTask(m_aoTask, effects.ambientOcclusion);
            m_aoEnabled = effects.ambientOcclusion;
        }
        if (!m_fxaaTask.IsEmpty() && m_fxaaEnabled != effects.fxaa) {
            manager->EnableTask(m_fxaaTask, effects.fxaa);
            m_fxaaEnabled = effects.fxaa;
        }
    }

    // The faces of the selected GeomSubsets (prim_selection::subsetFaces()) as the frame pass's
    // own selection, which Storm highlights together with the scene's. Worked out again when the
    // selection, the time or the frame pass changes, and given to the pass only when they differ.
    void applySubsetSelection(const PXR_NS::UsdStageRefPtr& stage, PXR_NS::UsdTimeCode time) {
        if (!m_subsetFacesWanted && m_subsetFacesPass == m_framePass.get() && m_subsetFacesTime == time) return;
        if (m_subsetFacesPass != m_framePass.get()) m_subsetFaces.clear();
        m_subsetFacesWanted = false;
        m_subsetFacesPass = m_framePass.get();
        m_subsetFacesTime = time;
        std::map<PXR_NS::SdfPath, PXR_NS::VtIntArray> faces = prim_selection::subsetFaces(stage, m_selected, time);
        if (faces == m_subsetFaces) return;
        m_subsetFaces = std::move(faces);
        const PXR_NS::HdSelectionSharedPtr selection = subsetSelection();
        m_framePass->SetSelection(selection);
        if (m_shownSelection) m_shownSelection->SetSelection(selection);
    }

    // m_subsetFaces as a selection of Hydra's.
    PXR_NS::HdSelectionSharedPtr subsetSelection() const {
        auto selection = std::make_shared<PXR_NS::HdSelection>();
        for (const auto& [mesh, indices] : m_subsetFaces) {
            selection->AddElements(PXR_NS::HdSelection::HighlightModeSelect, mesh, indices);
        }
        return selection;
    }

    // The stage's scene and the frame pass, made at the first frame of a stage (or joined:
    // useScene()), then the params for this frame. Another stage than the last frame's (the
    // window's setStage()) gets a scene of its own; the render delegate stays, with what it has
    // loaded.
    bool preparePass(const PXR_NS::UsdPrim& root, const PXR_NS::UsdImagingGLRenderParams& params) {
        if (!m_scene || !m_scene->renderIndex() || !root) return false;
        const SceneOptions options = sceneOptions(params);
        useScene(root.GetStage(), options);
        if (!m_scene || !m_scene->hasScene()) return false;
        if (!m_framePass) {
            // Before the pass puts its camera there (CameraLensOverlay::sceneIndex()).
            m_lensOverlay = std::make_unique<CameraLensOverlay>();
            m_scene->renderIndex()->InsertSceneIndex(m_lensOverlay->sceneIndex(), PXR_NS::SdfPath::AbsoluteRootPath());
            m_framePass = createFramePass();
        }
        m_scene->applyOptions(options);
        applyDomeVisibility();
        applyEffects();
        applyOutline();
        m_scene->setTime(params.frame);
        applySubsetSelection(root.GetStage(), params.frame);

        hvt::FramePassParams& pass = m_framePass->params();
        applyAov(pass);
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
        // For a renderer other than Storm, HVT makes the built-in lights distant lights that
        // move with the camera: their transform is the camera's times theirs. The camera light
        // has none of its own, so it shines where the camera looks, as a camera light should.
        // (Taking the camera's out first, as UsdImagingGL's lights are, left it pointing down
        // the world's -Z whatever the camera did.)
        pass.viewInfo.lights = m_lights;
        pass.viewInfo.material = m_material;
        pass.viewInfo.ambient = m_ambient;
        // HVT takes the material and the ambient over only along with lights. Without any, Storm
        // would shade a stage's own lights with those of the last frame that had some.
        if (const auto lighting = m_framePass->GetLightingAccessor().lock()) {
            const PXR_NS::GlfSimpleLightingContextRefPtr& context = lighting->GetLightingContext();
            context->SetMaterial(m_material);
            context->SetSceneAmbient(m_ambient);
        }

        // What and how it draws, as the engine would make it of the same params. Those have no
        // camera and no framing: the frame pass puts its own in when it draws, and they stay
        // for a pick, which doesn't draw. A renderer other than Storm is picked in the ids of
        // its last frame (HdxPickFromRenderBufferTask), found through that camera: without it
        // nothing is hit.
        const PXR_NS::SdfPath drawnCamera = pass.renderParams.camera;
        const PXR_NS::CameraUtilFraming drawnFraming = pass.renderParams.framing;
        pass.renderParams = EngineParams::_MakeHydraUsdImagingGLRenderParams(params);
        pass.renderParams.camera = drawnCamera;
        pass.renderParams.framing = drawnFraming;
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

    // The mode in the pass's params; OCIO's display, view and color space in the task's,
    // which HVT leaves empty (OCIO's defaults) and keeps as they are set.
    void applyColorCorrection(const PXR_NS::UsdImagingGLRenderParams& params) {
        m_framePass->params().colorspace =
            showsColor() ? params.colorCorrectionMode : PXR_NS::HdxColorCorrectionTokens->disabled;
        if (!showsColor()) return;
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

    std::string m_holder;  // makeViewportHydra()'s
    std::shared_ptr<Gpu> m_gpu;
    std::shared_ptr<GlArena> m_arena;      // the viewport's context's, on GL
    std::shared_ptr<SharedScene> m_scene;  // null if no delegate could be made
    PXR_NS::SdfPath m_passUid;             // m_framePass's in it
    hvt::FramePassPtr m_framePass;
    std::shared_ptr<const PrimvarColorSceneIndex::State> m_colorBy;
    PXR_NS::SdfPath m_renderPass;
    std::map<PXR_NS::TfToken, PXR_NS::VtValue> m_settings;  // set on the delegate, not at their defaults
    Effects m_effects;
    PXR_NS::TfToken m_aov = PXR_NS::HdAovTokens->color;  // the one shown
    PXR_NS::SdfPath m_aoTask;    // in m_framePass; empty without one
    PXR_NS::SdfPath m_fxaaTask;
    PXR_NS::SdfPath m_aovTask;
    PXR_NS::SdfPath m_mirrorTask;
    bool m_mirrorsApart = false;                         // setMirrorLinesApart()
    std::shared_ptr<const MirrorLines> m_mirrorLines;    // of the last frame
    std::vector<MirrorLinesLayer> m_linesToTake;         // setMirrorLines()
    bool m_aoEnabled = false;    // what the tasks are set to
    bool m_fxaaEnabled = false;
    // HVT's outline (phase 3): in m_framePass on Storm; destroyed before it.
    std::unique_ptr<hvt::Outline::OutlineManager> m_outline;
    Outline m_outlineWanted;
    std::unique_ptr<PXR_NS::HdxSelectionSceneIndexObserver> m_outlineSelection;  // once the outline is on
    std::optional<hvt::Outline::OutlineInputs> m_outlineInputs;  // and the observer's version they are for
    int m_outlineInputsVersion = 0;
    PathTargets m_leadTargets;   // phase 4
    PathTargets m_hoverTargets;

    PXR_NS::GfVec2i m_bufferSize{0, 0};
    PXR_NS::GfVec4d m_viewport{0.0, 0.0, 0.0, 0.0};
    PXR_NS::GfMatrix4d m_view{1.0};
    PXR_NS::GfMatrix4d m_projection{1.0};
    std::optional<CameraLens> m_lens;
    std::optional<CameraShutter> m_shutter;
    std::unique_ptr<CameraLensOverlay> m_lensOverlay;  // in m_scene's render index, as long as m_framePass
    PXR_NS::GlfSimpleLightVector m_lights;
    PXR_NS::GlfSimpleMaterial m_material;
    PXR_NS::GfVec4f m_ambient{0.0f, 0.0f, 0.0f, 1.0f};
    PXR_NS::GfVec4f m_selectionColor{1.0f, 1.0f, 0.0f, 1.0f};
    PXR_NS::SdfPathVector m_selected;  // as setSelected() gave it, for a scene made by this one
    // applySubsetSelection()'s faces, and the selection, time and frame pass they are for.
    std::map<PXR_NS::SdfPath, PXR_NS::VtIntArray> m_subsetFaces;
    bool m_subsetFacesWanted = true;
    const hvt::FramePass* m_subsetFacesPass = nullptr;
    PXR_NS::UsdTimeCode m_subsetFacesTime;
    // selectedPixels(): Hydra's selection in the render index the ids are of, and the pixels
    // with the selection's version and the frame they are for.
    std::unique_ptr<PXR_NS::HdxSelectionTracker> m_shownSelection;
    const PXR_NS::HdRenderIndex* m_shownIndex = nullptr;
    std::optional<std::pair<int, std::uint64_t>> m_shownFor;
    std::shared_ptr<const SelectedPixels> m_shown;
    std::uint64_t m_framesDrawn = 0;  // by render()
};

}  // namespace

std::unique_ptr<ViewportHydra> makeViewportHydra(const PXR_NS::TfToken& pluginId, const std::string& holder) {
    return std::make_unique<HvtHydra>(pluginId, holder);
}

RendererHalt haltRenderer(ViewportHydra& hydra) {
    if (hydra.isPauseSupported() && hydra.pauseRenderer()) return RendererHalt::Paused;
    if (hydra.isStopSupported() && hydra.stopRenderer()) return RendererHalt::Stopped;
    return RendererHalt::None;
}

bool resumeRenderer(ViewportHydra& hydra, RendererHalt halt) {
    if (halt == RendererHalt::None) return true;
    return halt == RendererHalt::Paused ? hydra.resumeRenderer() : hydra.restartRenderer();
}

void renderHiddenLineSurfaces(ViewportHydra& hydra, const PXR_NS::UsdPrim& root,
                              const PXR_NS::UsdImagingGLRenderParams& params, const PXR_NS::GfMatrix4d& view,
                              const PXR_NS::GfMatrix4d& projection) {
    PXR_NS::UsdImagingGLRenderParams surfaces = params;
    surfaces.drawMode = PXR_NS::UsdImagingGLDrawMode::DRAW_GEOM_ONLY;
    surfaces.highlight = false;
    // The surfaces' depth is pushed back a little, or a wire and its own surface tie and the
    // wire comes out dashed. usdview's glPolygonOffset() doesn't reach Hydra's own pipeline; a
    // projection that adds to every depth does (NDC z + bias).
    PXR_NS::GfMatrix4d pushedBack = projection;
    for (int row = 0; row < 4; ++row) pushedBack[row][2] += kHiddenLineDepthBias * pushedBack[row][3];
    hydra.setCameraState(view, pushedBack);
    hydra.setEffects({});  // their color is cleared away
    hydra.setOutline({});
    hydra.render(root, surfaces);
    hydra.setCameraState(view, projection);
}

bool isDisplayReferred(PXR_NS::HdFormat format) {
    const PXR_NS::HdFormat component = PXR_NS::HdGetComponentFormat(format);
    return component == PXR_NS::HdFormatUNorm8 || component == PXR_NS::HdFormatSNorm8;
}

PXR_NS::TfTokenVector viewportRendererPlugins() { return PXR_NS::UsdImagingGLEngine::GetRendererPlugins(); }

std::string viewportRendererDisplayName(const PXR_NS::TfToken& pluginId) {
    return PXR_NS::UsdImagingGLEngine::GetRendererDisplayName(pluginId);
}

}  // namespace usdcc::usd
