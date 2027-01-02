#include "viewport_frame_pass.h"

#include "fixed_data_sources.h"

#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/legacyTaskFactory.h>
#include <pxr/imaging/hd/legacyTaskSchema.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdSt/renderDelegate.h>
#include <pxr/imaging/hdx/aovInputTask.h>
#include <pxr/imaging/hdx/presentTask.h>
#include <pxr/imaging/hdx/simpleLightTask.h>
#include <pxr/imaging/hdx/tokens.h>
#include <pxr/imaging/hgi/tokens.h>

#include <algorithm>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE  // TF_VERIFY

    namespace usdcc::usd {
    namespace {

    const PXR_NS::TfToken kLightTask("usdccLightTask");
    const PXR_NS::TfToken kInputTask("usdccInputTask");
    const PXR_NS::TfToken kMirrorLinesTask("usdccMirrorLinesTask");
    const PXR_NS::TfToken kAovPictureTask("usdccAovPictureTask");

// The first of `tasks` that is a `Task`.
    template <typename Task>
    PXR_NS::SdfPathVector::iterator findTask(const PXR_NS::HdRenderIndex& index, PXR_NS::SdfPathVector& tasks) {
        return std::find_if(tasks.begin(), tasks.end(), [&index](const PXR_NS::SdfPath& path) {
            return dynamic_cast<const Task*>(index.GetTask(path).get()) != nullptr;
        });
    }

    }  // namespace

// A task's params, changed in place.
    class ViewportFramePass::Params : public PXR_NS::HdSampledDataSource {
    public:
        explicit Params(PXR_NS::VtValue value) : m_value(std::move(value)) {}

        PXR_NS::VtValue GetValue(Time) override { return m_value; }
        bool GetContributingSampleTimesForInterval(Time, Time, std::vector<Time>*) override { return false; }

    // Whether that changed them.
        bool set(PXR_NS::VtValue value) {
            if (m_value == value) return false;
            m_value = std::move(value);
            return true;
        }

    private:
        PXR_NS::VtValue m_value;
    };

    ViewportFramePass::ViewportFramePass(PXR_NS::HdRenderIndex * index, const PXR_NS::SdfPath& path,
                                         PXR_NS::SdfPathVector otherLights)
        : m_index(index),
          m_path(path),
          m_otherLights(std::move(otherLights)),
          m_isStorm(dynamic_cast<PXR_NS::HdStRenderDelegate*>(index->GetRenderDelegate()) != nullptr),
          m_ownTasks(PXR_NS::HdRetainedSceneIndex::New()),
          m_lighting(PXR_NS::GlfSimpleLightingContext::New()),
          m_selection(std::make_shared<PXR_NS::HdxSelectionTracker>()) {
        PXR_NS::HdRenderDelegate* const delegate = index->GetRenderDelegate();
        m_controller = PXR_NS::HdxTaskControllerSceneIndex::New(
            {path, [delegate](const PXR_NS::TfToken& aov) { return delegate->GetDefaultAovDescriptor(aov); }, m_isStorm,
             /*gpuEnabled=*/true});
        m_controller->SetCameraPath(m_controller->GetFreeCameraPath());
        m_controller->SetOverrideWindowPolicy(PXR_NS::CameraUtilFit);
    // The lens and the shutter first: the scene index inserted before another is the stronger one,
    // and the controller's camera has an f-stop of its own, 0, and a place.
        index->InsertSceneIndex(m_lens.sceneIndex(), path, /*needsPrefixing=*/false);
    // Their prims have `path` in front already.
        index->InsertSceneIndex(m_controller, path, /*needsPrefixing=*/false);
        index->InsertSceneIndex(m_ownTasks, path, /*needsPrefixing=*/false);
        m_engine.SetTaskContextData(PXR_NS::HdxTokens->selectionState, PXR_NS::VtValue(m_selection));
    }

    ViewportFramePass::~ViewportFramePass() {
        m_engine.ClearTaskContextData();
        m_index->RemoveSceneIndex(m_ownTasks);
        m_index->RemoveSceneIndex(m_controller);
        m_index->RemoveSceneIndex(m_lens.sceneIndex());
    }

    template <typename Task, typename TaskParams>
    PXR_NS::SdfPath ViewportFramePass::ownTask(const PXR_NS::TfToken& name, const TaskParams& params) {
        const PXR_NS::SdfPath path = m_path.AppendChild(name);
        std::shared_ptr<Params>& held = m_params[path];
        if (held) {
            if (held->set(PXR_NS::VtValue(params))) {
                m_ownTasks->DirtyPrims({{path, PXR_NS::HdLegacyTaskSchema::GetParametersLocator()}});
            }
            return path;
        }
        held = std::make_shared<Params>(PXR_NS::VtValue(params));
        using Factory = hd::FixedTypedDataSource<PXR_NS::HdLegacyTaskFactorySharedPtr>;
        m_ownTasks->AddPrims(
            {{path, PXR_NS::HdPrimTypeTokens->task,
              hd::FixedContainerDataSource::New(hd::FixedContainerDataSource::Children{
                  {PXR_NS::HdLegacyTaskSchema::GetSchemaToken(),
                   hd::FixedContainerDataSource::New(hd::FixedContainerDataSource::Children{
                       {PXR_NS::HdLegacyTaskSchemaTokens->factory, Factory::New(PXR_NS::HdMakeLegacyTaskFactory<Task>())},
                       {PXR_NS::HdLegacyTaskSchemaTokens->parameters, held}})}})}});
        return path;
    }

    void ViewportFramePass::setFrame(const Frame& frame) {
    // The size first: where the picture goes in the framebuffer is worked out from it with the
    // framing.
        m_controller->SetRenderBufferSize(frame.size);
        setOutputs(frame);
        m_controller->SetFraming(PXR_NS::CameraUtilFraming(frame.viewport));
        m_controller->SetFreeCameraMatrices(frame.view, frame.projection);
        setLens(frame);
        setLights(frame);

        m_controller->SetRenderParams(frame.params);
        m_controller->SetCollection(frame.collection);
        m_controller->SetRenderTags(frame.renderTags);
        m_controller->SetColorCorrectionParams(frame.colorCorrection);
        m_controller->SetEnableSelection(frame.highlight);
        m_controller->SetSelectionColor(frame.selectionColor);

        m_inputTask = m_mirrorTask = m_pictureTask = PXR_NS::SdfPath();
        if (!frame.colorFrom.IsEmpty()) {
            PXR_NS::HdxAovInputTaskParams input;
            input.aovBufferPath = bufferPath(frame.colorFrom);
            input.depthBufferPath = bufferPath(PXR_NS::HdAovTokens->depth);
            m_inputTask = ownTask<PXR_NS::HdxAovInputTask>(kInputTask, input);
        }
        if (frame.mirrorLines) m_mirrorTask = ownTask<MirrorLinesTask>(kMirrorLinesTask, *frame.mirrorLines);
        if (frame.picture) m_pictureTask = ownTask<AovPictureTask>(kAovPictureTask, *frame.picture);
    }

    void ViewportFramePass::setLens(const Frame& frame) {
        const auto camera = PXR_NS::HdCameraSchema::GetFromParent(m_controller->GetPrim(cameraPath()).dataSource);
        const PXR_NS::HdFloatDataSourceHandle focalLength = camera.GetFocalLength();
        m_lens.set(cameraPath(), focalLength ? focalLength->GetTypedValue(0.0f) : 0.0, frame.lens, frame.view.GetInverse(),
                   frame.shutter);
    }

    void ViewportFramePass::setOutputs(const Frame& frame) {
        PXR_NS::TfTokenVector outputs{PXR_NS::HdAovTokens->color};
        for (const PXR_NS::TfToken& aov : frame.moreAovs) {
            if (std::find(outputs.begin(), outputs.end(), aov) == outputs.end()) outputs.push_back(aov);
        }
        m_controller->SetRenderOutputs(outputs);
    // Always the color: with several outputs the controller shows none, and it finds a click in the
    // ids only while the color is shown.
        m_controller->SetViewportRenderOutput(PXR_NS::HdAovTokens->color);

        for (const PXR_NS::TfToken& aov : {PXR_NS::HdAovTokens->depth, PXR_NS::HdAovTokens->primId,
                                           PXR_NS::HdAovTokens->instanceId, PXR_NS::HdAovTokens->elementId}) {
            if (std::find(outputs.begin(), outputs.end(), aov) == outputs.end()) outputs.push_back(aov);
        }
        for (const PXR_NS::TfToken& aov : outputs) {
            if (m_controller->GetRenderOutputSettings(aov).format == PXR_NS::HdFormatInvalid) continue;  // not rendered
            PXR_NS::HdAovDescriptor settings = m_index->GetRenderDelegate()->GetDefaultAovDescriptor(aov);
            if (aov == PXR_NS::HdAovTokens->color) settings.clearValue = PXR_NS::VtValue(frame.clearColor);
        // A ray tracer writes the depth only where a ray hits.
            if (aov == PXR_NS::HdAovTokens->depth) settings.clearValue = PXR_NS::VtValue(1.0f);
            if (!frame.multisampled) settings.multiSampled = false;
            m_controller->SetRenderOutputSettings(aov, settings);
        }
    }

    void ViewportFramePass::setLights(const Frame& frame) {
        PXR_NS::GlfSimpleLightVector lights = frame.lights;
        if (!m_isStorm) {
        // Other renderers get a distant light for one at the camera. It shines along its own -Z, so
        // it is turned as the camera is.
            const PXR_NS::GfMatrix4d camera = frame.view.GetInverse();
            for (PXR_NS::GlfSimpleLight& light : lights) {
                if (!light.IsDomeLight()) light.SetTransform(camera * light.GetTransform());
            }
        }
        m_lighting->SetLights(lights);
        m_lighting->SetMaterial(frame.material);
        m_lighting->SetSceneAmbient(frame.ambient);
        m_controller->SetLightingState(m_lighting);
        if (!m_isStorm) return;

    // The controller's own light task takes every light in the render index.
        PXR_NS::HdxSimpleLightTaskParams params;
        params.cameraPath = cameraPath();
        params.lightExcludePaths = m_otherLights;
        params.material = frame.material;
        params.sceneAmbient = frame.ambient;
        m_lightTask = ownTask<PXR_NS::HdxSimpleLightTask>(kLightTask, params);
    }

    void ViewportFramePass::setSelection(const PXR_NS::HdSelectionSharedPtr& selection) { m_selection->SetSelection(selection); }

    PXR_NS::SdfPathVector ViewportFramePass::renderTasks() const {
        PXR_NS::SdfPathVector tasks = m_controller->GetRenderingTaskPaths();
        const auto replace = [&tasks](PXR_NS::SdfPathVector::iterator at, const PXR_NS::SdfPath& own) {
            if (!own.IsEmpty() && TF_VERIFY(at != tasks.end())) *at = own;
        };
        replace(findTask<PXR_NS::HdxSimpleLightTask>(*m_index, tasks), m_lightTask);
        replace(findTask<PXR_NS::HdxAovInputTask>(*m_index, tasks), m_inputTask);
        if (!m_pictureTask.IsEmpty()) tasks.insert(findTask<PXR_NS::HdxPresentTask>(*m_index, tasks), m_pictureTask);
        if (!m_mirrorTask.IsEmpty()) {
            auto before = findTask<PXR_NS::HdxColorCorrectionTask>(*m_index, tasks);
            if (before == tasks.end()) before = findTask<PXR_NS::HdxPresentTask>(*m_index, tasks);
            tasks.insert(before, m_mirrorTask);
        }
        return tasks;
    }

    void ViewportFramePass::render(std::uint32_t framebuffer) {
        m_controller->SetPresentationOutput(PXR_NS::HgiTokens->OpenGL, PXR_NS::VtValue(framebuffer));
        m_drawn = renderTasks();
        m_engine.Execute(m_index, m_drawn);
    }

    bool ViewportFramePass::isConverged() { return !m_drawn.empty() && m_engine.AreTasksConverged(m_index, m_drawn); }

    void ViewportFramePass::pick(const PXR_NS::HdxPickTaskContextParams& params) {
        m_engine.SetTaskContextData(PXR_NS::HdxPickTokens->pickParams, PXR_NS::VtValue(params));
        m_engine.Execute(m_index, m_controller->GetPickingTaskPaths());
        m_engine.RemoveTaskContextData(PXR_NS::HdxPickTokens->pickParams);
    }

    PXR_NS::HdRenderBuffer* ViewportFramePass::buffer(const PXR_NS::TfToken& aov) const {
        return static_cast<PXR_NS::HdRenderBuffer*>(m_index->GetBprim(PXR_NS::HdPrimTypeTokens->renderBuffer, bufferPath(aov)));
    }

}  // namespace usdcc::usd
