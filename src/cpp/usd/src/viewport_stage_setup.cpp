// A viewport's setup in its stage (docs/done/VIEWPORT_IN_STAGE.md §4): what the viewport
// shows as a render::ViewportSetup and back, and the options menu's Stage Setup.
#include "usdcc/usd/viewport_view_panel.h"

#include "usdcc/core/log.h"
#include "usdcc/core/settings.h"
#include "usdcc/core/toast.h"
#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/layer_actions.h"
#include "usdcc/usd/orbit_camera.h"
#include "usdcc/usd/render/hydra_final_renderer.h"
#include "usdcc/usd/render/render_pass.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/render/viewport_setup.h"
#include "usdcc/usd/renderer_settings.h"
#include "usdcc/usd/share/live_layers.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_display.h"
#include "usdcc/usd/viewport_schema.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <utility>

namespace usdcc::usd {

namespace {

using usdcc::render::RenderDisplayOverrides;
using usdcc::render::ViewportSetup;
using usdcc::render::ViewportSetupOrbit;
using usdcc::render::ViewportSetupRenderer;

QString qs(const std::string& text) { return QString::fromStdString(text); }

// For a menu: a "&" would underline the letter after it.
QString menuText(const std::string& text) { return qs(text).replace(QLatin1Char('&'), QStringLiteral("&&")); }

void warn(const std::string& title, const std::string& text) {
    const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Warning, .title = title};
    USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Warning, "usdcc.viewport", toast, "{}", text);
}

// The stages without a setup whose user, asked at a save, didn't want one.
std::vector<std::weak_ptr<Stage>>& stagesWithoutSetup() {
    static std::vector<std::weak_ptr<Stage>> stages;
    return stages;
}

bool near(double a, double b) { return std::abs(a - b) <= 1e-6 * std::max({1.0, std::abs(a), std::abs(b)}); }

// `other` without a field of view has the viewer's own.
bool sameView(const ViewportSetupOrbit& orbit, const ViewportSetupOrbit& other) {
    const double fov = HydraViewportWindow::verticalFieldOfView();
    return near(orbit.target[0], other.target[0]) && near(orbit.target[1], other.target[1]) && near(orbit.target[2], other.target[2]) &&
           near(orbit.distance, other.distance) && near(orbit.yaw, other.yaw) && near(orbit.pitch, other.pitch) &&
           near(orbit.roll, other.roll) && near(orbit.fov.value_or(fov), other.fov.value_or(fov)) && orbit.view == other.view &&
           orbit.orthographic == other.orthographic && near(orbit.size, other.size);
}

// Whether `layer` is written when its stage is saved, or with it to a new file.
bool isSavedWith(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfLayerHandle& layer, bool toNewFile) {
    if (toNewFile && layer == stage->GetRootLayer()) return true;
    return layer && !layer->IsAnonymous() && !layer->GetRealPath().empty() && !share::isSharedEditsLayer(layer);
}

// The stages opened whose setup waits for a viewport to show them.
std::vector<std::weak_ptr<Stage>>& stagesToSetUp() {
    static std::vector<std::weak_ptr<Stage>> stages;
    return stages;
}

// What the user calls the setup at `path`.
std::string setupTitle(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& path) {
    const PXR_NS::UsdPrim prim = stage->GetPrimAtPath(path);
    const std::string name = prim ? prim.GetDisplayName() : std::string();
    return name.empty() ? path.GetName() : name;
}

// Those of `values` that aren't `renderer`'s own defaults (§3.3).
RendererSettingValues changedSettings(const PXR_NS::TfToken& renderer, const RendererSettingValues& values) {
    RendererSettingValues changed;
    for (const RendererSettingInfo& info : rendererSettings(renderer)) {
        const auto value = values.find(info.key);
        if (value != values.end() && value->second != info.defaultValue) changed[info.key] = value->second;
    }
    return changed;
}

std::vector<PXR_NS::TfToken> shownPurposes(const HydraViewportWindow::DisplayOptions& shown) {
    std::vector<PXR_NS::TfToken> purposes{PXR_NS::TfToken("default")};
    if (shown.showRender) purposes.emplace_back("render");
    if (shown.showProxy) purposes.emplace_back("proxy");
    if (shown.showGuides) purposes.emplace_back("guide");
    return purposes;
}

// The display options a setup has, as shown, whether they are the viewport's own or Settings'.
RenderDisplayOverrides displayOf(const HydraViewportWindow::DisplayOptions& shown) {
    RenderDisplayOverrides display;
    display.shading = shadingModeName(shown.shading);
    display.complexity = complexityName(shown.complexity);
    display.sceneMaterials = shown.sceneMaterials;
    display.cullBackfaces = shown.cullBackfaces;
    display.sceneLights = shown.sceneLights;
    display.cameraLight = shown.cameraLight;
    display.domeLight = shown.domeLight;
    display.domeLightTextures = shown.domeLightTextures;
    if (!shown.colorView.empty()) display.colorView = shown.colorView;
    display.purposes = shownPurposes(shown);
    return display;
}

// `overrides` with the setup's display options. One the setup doesn't have follows Settings, and
// one that is no part of a setup stays as it is.
ViewportDisplayOverrides overridesWith(ViewportDisplayOverrides overrides, const ViewportSetup& setup) {
    const ViewportSetupRenderer& base = setup.renderers.front();
    const RenderDisplayOverrides& display = base.display;
    overrides.shading = display.shading ? shadingModeFromName(qs(*display.shading)) : std::nullopt;
    overrides.complexity = display.complexity ? complexityFromName(qs(*display.complexity)) : std::nullopt;
    overrides.sceneMaterials = display.sceneMaterials;
    overrides.cullBackfaces = display.cullBackfaces;
    overrides.sceneLights = display.sceneLights;
    overrides.cameraLight = display.cameraLight;
    overrides.domeLight = display.domeLight;
    overrides.domeLightTextures = display.domeLightTextures;
    overrides.colorView = display.colorView && !display.colorView->empty() ? display.colorView : std::nullopt;
    const auto shows = [&display](const char* purpose) -> std::optional<bool> {
        if (!display.purposes) return std::nullopt;
        return std::find(display.purposes->begin(), display.purposes->end(), purpose) != display.purposes->end();
    };
    overrides.showRender = shows("render");
    overrides.showProxy = shows("proxy");
    overrides.showGuides = shows("guide");
    overrides.resolution = setup.resolution;
    overrides.renderScale = base.renderScale;
    overrides.aov = setup.aov && *setup.aov != "color" ? setup.aov : std::nullopt;
    overrides.ambientOcclusion = setup.ambientOcclusion;
    overrides.fxaa = setup.fxaa;
    return overrides;
}

// Whether the setup names a camera the stage has.
bool hasSetupCamera(const PXR_NS::UsdStagePtr& usd, const ViewportSetup& setup) {
    const PXR_NS::UsdPrim prim = setup.camera.IsEmpty() ? PXR_NS::UsdPrim() : usd->GetPrimAtPath(setup.camera);
    return prim && prim.IsActive() && prim.IsA<PXR_NS::UsdGeomCamera>();
}

}  // namespace

bool ViewportViewPanel::hasLeftCameraOf(const ViewportSetup& setup) const {
    const StageRefPtr stage = currentStage();
    return stage && hasSetupCamera(stage->usdStage(), setup) && currentView().detachedFrom == setup.camera;
}

ViewportSetup ViewportViewPanel::stageSetup() const {
    ViewportSetup setup;
    const View view = currentView();
    const HydraViewportWindow::CameraState& camera = view.camera;
    setup.orbit.target = camera.target;
    setup.orbit.distance = camera.distance;
    setup.orbit.yaw = camera.yaw;
    setup.orbit.pitch = camera.pitch;
    setup.orbit.roll = camera.roll;
    if (view.fov != HydraViewportWindow::verticalFieldOfView()) setup.orbit.fov = view.fov;
    setup.orbit.view = cameraViewName(camera.view);
    setup.orbit.orthographic = camera.orthographic;
    setup.orbit.size = camera.orthoSize;
    setup.camera = view.stageCamera;

    const HydraViewportWindow::DisplayOptions shown = displayOptions();
    setup.resolution = shown.resolution;
    if (shown.aov != "color") setup.aov = shown.aov;
    setup.ambientOcclusion = shown.ambientOcclusion;
    setup.fxaa = shown.fxaa;

    ViewportSetupRenderer base;
    const PXR_NS::TfToken& renderer = view.renderer;
    base.enabled = m_viewport->isBaseShown();
    base.renderer = renderer.GetString();
    if (!renderer.IsEmpty()) base.settings = changedSettings(renderer, rendererSettingValues(renderer));
    base.display = displayOf(shown);
    base.renderPass = renderPass();
    base.renderScale = shown.renderScale;
    setup.renderers.push_back(std::move(base));

    for (const ViewportLayer& layer : m_viewport->layers()) {
        ViewportSetupRenderer over;
        const auto prim = m_stageSetup.layerPrims.find(layer.id);
        over.id = prim != m_stageSetup.layerPrims.end() ? prim->second : layer.id;
        over.name = layer.name;
        over.enabled = layer.enabled;
        over.renderer = layer.renderer.GetString();
        over.settings = changedSettings(layer.renderer, rendererSettingValuesWith(layer.renderer, layer.settings));
        over.display.shading = shadingModeName(layer.shading);
        over.renderPass = layer.renderPass;
        over.renderScale = layer.renderScale;
        over.opacity = layer.opacity;
        over.blend = layerBlendName(layer.blend);
        over.waitForPicture = layer.waitForPicture;
        setup.renderers.push_back(std::move(over));
    }
    return setup;
}

PXR_NS::SdfPath ViewportViewPanel::stageSetupPath(const std::string& name) const {
    const StageRefPtr stage = currentStage();
    if (!stage) return {};
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    if (!name.empty()) {
        const std::vector<PXR_NS::SdfPath> setups = usdcc::render::viewportSetups(usd);
        const auto named = [&](const auto& nameOf) {
            return std::find_if(setups.begin(), setups.end(), [&](const PXR_NS::SdfPath& path) { return nameOf(path) == name; });
        };
        for (const auto& found : {named([](const PXR_NS::SdfPath& path) { return path.GetString(); }),
                                  named([&usd](const PXR_NS::SdfPath& path) { return setupTitle(usd, path); }),
                                  named([](const PXR_NS::SdfPath& path) { return path.GetName(); })}) {
            if (found != setups.end()) return *found;
        }
        return usdcc::render::newViewportSetupPath(usd, name);
    }
    if (!m_stageSetup.path.IsEmpty()) {
        // An undo may have taken it away: it is made again.
        const PXR_NS::UsdPrim prim = usd->GetPrimAtPath(m_stageSetup.path);
        if (!prim || !prim.IsDefined() || isViewportSetup(prim)) return m_stageSetup.path;
    }
    const PXR_NS::SdfPath opensWith = usdcc::render::stageViewportSetup(usd);
    return opensWith.IsEmpty() ? usdcc::render::newViewportSetupPath(usd, "Main") : opensWith;
}

bool ViewportViewPanel::editStageSetups(const QString& description, const std::vector<PXR_NS::SdfLayerHandle>& layers,
                                        const std::function<bool()>& edit) {
    const bool done = m_undoManager ? m_undoManager->applyAcrossLayers(currentStage(), layers, description, edit) : edit();
    if (done) notifyOptionsChanged();
    return done;
}

PXR_NS::SdfPath ViewportViewPanel::saveStageSetup(const std::string& name, std::optional<bool> openWith, std::string* error) {
    const StageRefPtr stage = currentStage();
    if (!stage) {
        if (error) *error = "The viewport shows no stage.";
        return {};
    }
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    const PXR_NS::SdfPath path = stageSetupPath(name);
    ViewportSetup setup = stageSetup();
    ViewportSetupRenderer& base = setup.renderers.front();
    const std::optional<ViewportSetup> before = usdcc::render::readViewportSetup(usd, path, nullptr);
    if (before) {
        // Looking around doesn't take the setup's camera away (§4.1).
        if (hasLeftCameraOf(*before)) setup.camera = before->camera;
        // The names a viewport doesn't have.
        setup.name = before->name;
        base.id = before->renderers.front().id;
        base.name = before->renderers.front().name;
        // In a setup this viewport has nothing to do with yet, a layer takes the prim of one with
        // the same renderer, so that saving doesn't rename it.
        const std::size_t matched = path == m_stageSetup.path ? 0 : setup.renderers.size();
        std::set<std::string> used;
        for (const ViewportSetupRenderer& renderer : setup.renderers) used.insert(renderer.id);
        for (std::size_t i = 1; i < matched; ++i) {
            ViewportSetupRenderer& layer = setup.renderers[i];
            if (PXR_NS::SdfPath::IsValidIdentifier(layer.id)) continue;
            const auto same = std::find_if(before->renderers.begin() + 1, before->renderers.end(), [&](const ViewportSetupRenderer& old) {
                return old.renderer == layer.renderer && !used.count(old.id);
            });
            if (same == before->renderers.end()) continue;
            layer.id = same->id;
            used.insert(layer.id);
        }
    } else if (!name.empty() && name != path.GetName()) {
        setup.name = name;
    }
    if (path == m_stageSetup.path) {
        // The base's renderer isn't installed, or not the one to start with, and the viewport
        // shows another for it.
        if (!m_stageSetup.missingBase.empty() && m_viewport->currentRendererPlugin() == m_stageSetup.standIn) {
            const PXR_NS::TfToken own(m_stageSetup.missingBase);
            base.renderer = m_stageSetup.missingBase;
            base.settings = changedSettings(own, rendererSettingValues(own));
        } else if (const PXR_NS::TfToken own = rendererToSave(PXR_NS::TfToken(base.renderer)); own != base.renderer) {
            // The one a session asked for.
            base.renderer = own.GetString();
            base.settings = changedSettings(own, rendererSettingValues(own));
        }
        // What the load left out stays in the setup, for the next one to ask about.
        for (ViewportSetupRenderer& renderer : setup.renderers) {
            const auto keys = m_stageSetup.leftOut.find(renderer.id);
            if (!before || keys == m_stageSetup.leftOut.end()) continue;
            const auto had = std::find_if(before->renderers.begin(), before->renderers.end(), [&renderer](const ViewportSetupRenderer& old) {
                return old.id == renderer.id && old.renderer == renderer.renderer;
            });
            if (had == before->renderers.end()) continue;
            for (const std::string& key : keys->second) {
                if (const auto value = had->settings.find(PXR_NS::TfToken(key)); value != had->settings.end()) renderer.settings.insert(*value);
            }
        }
    }

    const PXR_NS::SdfPath opensWith = usdcc::render::stageViewportSetup(usd);
    // The stage's first setup is the one it opens with.
    const bool first = !openWith && name.empty() && !before && opensWith.IsEmpty() && usdcc::render::canSetStageViewportSetup(usd, nullptr);
    std::string problem;
    const auto edit = [&]() {
        if (!usdcc::render::writeViewportSetup(usd, path, setup, &problem)) return false;
        if (openWith.value_or(first) && opensWith != path) return usdcc::render::setStageViewportSetup(usd, path, &problem);
        if (openWith == false && opensWith == path) return usdcc::render::setStageViewportSetup(usd, {}, &problem);
        return true;
    };
    if (!editStageSetups(tr("Save Viewport Setup %1").arg(qs(path.GetName())), {usd->GetEditTarget().GetLayer(), usd->GetRootLayer()}, edit)) {
        if (error) *error = problem.empty() ? "The setup couldn't be written." : problem;
        return {};
    }
    if (m_stageSetup.path != path) {
        m_stageSetup.missingBase.clear();
        m_stageSetup.leftOut.clear();
    }
    m_stageSetup.path = path;
    m_stageSetup.layerPrims.clear();
    for (std::size_t i = 1; i < setup.renderers.size(); ++i) {
        m_stageSetup.layerPrims[m_viewport->layers()[i - 1].id] = setup.renderers[i].id;
    }
    checkStageSetup();
    return path;
}

std::vector<ViewportViewPanel::StageSetupText> ViewportViewPanel::newTexts(const ViewportSetup& setup) const {
    std::vector<StageSetupText> texts;
    for (std::size_t i = 0; i < setup.renderers.size(); ++i) {
        const ViewportSetupRenderer& renderer = setup.renderers[i];
        const std::vector<PXR_NS::TfToken> keys = usdcc::render::freeTextSettings(renderer);
        if (keys.empty()) continue;
        const PXR_NS::TfToken plugin(renderer.renderer);
        std::vector<RendererSettingValues> had{rendererSettingValues(plugin)};
        for (const ViewportLayer& layer : m_viewport->layers()) {
            if (layer.renderer == plugin) had.push_back(rendererSettingValuesWith(plugin, layer.settings));
        }
        const auto known = usdcc::render::FinalRenderers::instance().find(renderer.renderer);
        for (const usdcc::render::RenderSettingField& field : known->settingsSchema()) {
            const PXR_NS::TfToken key = field.rendererKey.IsEmpty() ? PXR_NS::TfToken(field.attribute) : field.rendererKey;
            if (std::find(keys.begin(), keys.end(), key) == keys.end()) continue;
            const PXR_NS::VtValue& value = renderer.settings.at(key);
            const bool same = std::any_of(had.begin(), had.end(), [&](const RendererSettingValues& values) {
                const auto found = values.find(key);
                return found != values.end() && found->second == value;
            });
            if (same) continue;
            const std::optional<usdcc::core::SettingValue> text = toSettingValue(value);
            const std::string* string = text ? std::get_if<std::string>(&*text) : nullptr;
            texts.push_back({i, key, field.attribute, string ? *string : std::string()});
        }
    }
    return texts;
}

bool ViewportViewPanel::loadStageSetup(const PXR_NS::SdfPath& path, bool freeText, std::vector<std::string>* leftOut, std::string* error) {
    return applyStageSetup(path, {.freeText = freeText}, leftOut, error);
}

bool ViewportViewPanel::applyStageSetup(const PXR_NS::SdfPath& path, const StageSetupLoad& load, std::vector<std::string>* leftOut,
                                        std::string* error) {
    if (leftOut) leftOut->clear();
    const StageRefPtr stage = currentStage();
    if (!stage) {
        if (error) *error = "The viewport shows no stage.";
        return false;
    }
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    std::optional<ViewportSetup> setup = usdcc::render::readViewportSetup(usd, path, error);
    if (!setup) return false;
    StageSetupLink link;
    link.path = path;
    if (!load.freeText) {
        for (const StageSetupText& text : newTexts(*setup)) {
            link.leftOut[setup->renderers[text.renderer].id].push_back(text.key.GetString());
            setup->renderers[text.renderer].settings.erase(text.key);
            if (leftOut) leftOut->push_back(text.attribute);
        }
    }

    std::vector<std::string> missing;  // what the setup names and isn't there, a sentence each
    const std::vector<PXR_NS::SdfPath> passes = usdcc::render::renderPassPrims(usd);
    const auto passOf = [&](const ViewportSetupRenderer& renderer) {
        if (renderer.renderPass.IsEmpty() || std::find(passes.begin(), passes.end(), renderer.renderPass) != passes.end()) {
            return renderer.renderPass;
        }
        missing.push_back("The stage has no render pass " + renderer.renderPass.GetString() + ".");
        return PXR_NS::SdfPath();
    };

    std::vector<ViewportLayer> layers;
    std::set<std::string> ids;
    for (std::size_t i = 1; i < setup->renderers.size(); ++i) {
        const ViewportSetupRenderer& from = setup->renderers[i];
        if (from.renderer.empty()) continue;
        ViewportLayer layer;
        // The layer that was saved there keeps its id, and with it its renderer's picture.
        layer.id = from.id;
        if (m_stageSetup.path == path) {
            for (const auto& [id, prim] : m_stageSetup.layerPrims) {
                if (prim == from.id) layer.id = id;
            }
        }
        for (int number = 1; !ids.insert(layer.id).second; ++number) layer.id = std::to_string(number);
        layer.name = from.name;
        layer.renderer = PXR_NS::TfToken(from.renderer);
        layer.enabled = from.enabled;
        if (from.enabled && !hasRenderer(from.renderer)) {
            layer.enabled = false;
            missing.push_back(from.renderer + " isn't installed: its layer is off.");
        }
        layer.settings = from.settings;
        if (from.display.shading) layer.shading = shadingModeFromName(qs(*from.display.shading)).value_or(ShadingMode::SmoothShaded);
        layer.renderPass = passOf(from);
        layer.blend = layerBlendFromName(qs(from.blend)).value_or(LayerBlend::Over);
        layer.opacity = from.opacity;
        layer.renderScale = from.renderScale;
        layer.waitForPicture = from.waitForPicture;
        link.layerPrims[layer.id] = from.id;
        layers.push_back(std::move(layer));
    }

    const ViewportSetupRenderer& base = setup->renderers.front();
    setDisplayOverrides(overridesWith(m_displayOverrides, *setup));
    // The settings first: the renderer starts with them.
    if (!base.renderer.empty() && hasRenderer(base.renderer)) {
        const PXR_NS::TfToken plugin(base.renderer);
        RendererOverrides overrides = m_rendererOverrides;
        overrides[plugin] = base.settings;
        setRendererOverrides(overrides);
        const PXR_NS::TfToken shown = currentView().renderer;
        if (load.keepRenderer) {
            if (shown != plugin) {
                link.missingBase = base.renderer;
                link.standIn = shown;
            }
        } else if (shown != plugin) {
            setRenderer(plugin);
        } else {
            m_missingRenderer.reset();
        }
    } else if (!base.renderer.empty()) {
        link.missingBase = base.renderer;
        link.standIn = currentView().renderer;
        missing.push_back(base.renderer + " isn't installed: the viewport keeps the renderer it has.");
    }
    m_viewport->setLayers(layers);
    m_viewport->setBaseShown(base.enabled);
    setRenderPass(passOf(base));

    if (!load.keepCamera) {
        // A setup from elsewhere may name a camera alone, or none: the view stays.
        if (setup->hasOrbit) {
            m_pendingFit.clear();
            HydraViewportWindow::CameraState camera;
            camera.target = setup->orbit.target;
            camera.distance = setup->orbit.distance;
            camera.yaw = setup->orbit.yaw;
            camera.pitch = setup->orbit.pitch;
            camera.roll = setup->orbit.roll;
            camera.view = cameraViewFromName(setup->orbit.view).value_or(CameraView::Persp);
            camera.orthographic = setup->orbit.orthographic;
            camera.orthoSize = setup->orbit.size;
            m_viewport->setCameraState(camera);
            m_viewport->setFieldOfView(setup->orbit.fov.value_or(HydraViewportWindow::verticalFieldOfView()));
            if (m_startView) *m_startView = {m_startView->renderer, camera, m_viewport->fieldOfView(), {}, {}};
        }
        if (!setup->camera.IsEmpty()) {
            m_pendingFit.clear();
            if (!lookThrough(setup->camera)) {
                missing.push_back("The stage has no camera " + setup->camera.GetString() + ".");
            }
        }
    }

    m_stageSetup = std::move(link);
    checkStageSetup();
    notifyOptionsChanged();
    if (!missing.empty()) {
        std::string all;
        for (const std::string& sentence : missing) all += (all.empty() ? "" : "\n") + sentence;
        warn(setupTitle(usd, path) + ": not all of it is here", all);
    }
    return true;
}

bool ViewportViewPanel::deleteStageSetup(const PXR_NS::SdfPath& path, std::string* error) {
    const StageRefPtr stage = currentStage();
    if (!stage) return false;
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    const std::vector<PXR_NS::SdfLayerHandle> layers = usdcc::render::viewportSetupLayers(usd, path, error);
    if (layers.empty()) return false;
    const auto edit = [&]() { return usdcc::render::removeViewportSetup(usd, path, error); };
    if (!editStageSetups(tr("Delete Viewport Setup %1").arg(qs(path.GetName())), layers, edit)) return false;
    // Saving one of them again goes to the setup the stage has, not back to this one.
    for (ViewportViewPanel* viewport : openViewports()) {
        if (viewport->currentStage() == stage && viewport->m_stageSetup.path == path) {
            viewport->m_stageSetup = {};
            viewport->checkStageSetup();
        }
    }
    return true;
}

bool ViewportViewPanel::setStageOpensWith(const PXR_NS::SdfPath& path, std::string* error) {
    const StageRefPtr stage = currentStage();
    if (!stage) return false;
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    const QString description = path.IsEmpty() ? tr("Open Stage Without a Viewport Setup")
                                               : tr("Open Stage With Viewport Setup %1").arg(qs(path.GetName()));
    return editStageSetups(description, {usd->GetEditTarget().GetLayer(), usd->GetRootLayer()},
                           [&]() { return usdcc::render::setStageViewportSetup(usd, path, error); });
}

QJsonObject ViewportViewPanel::stageSetupToJson() const {
    QJsonObject json;
    if (m_stageSetup.path.IsEmpty()) return json;
    json.insert(QStringLiteral("path"), qs(m_stageSetup.path.GetString()));
    QJsonObject layers;
    for (const auto& [id, prim] : m_stageSetup.layerPrims) layers.insert(qs(id), qs(prim));
    if (!layers.isEmpty()) json.insert(QStringLiteral("layers"), layers);
    if (!m_stageSetup.missingBase.empty()) {
        json.insert(QStringLiteral("missingBase"), qs(m_stageSetup.missingBase));
        json.insert(QStringLiteral("standIn"), qs(m_stageSetup.standIn.GetString()));
    }
    QJsonObject leftOut;
    for (const auto& [prim, keys] : m_stageSetup.leftOut) {
        QStringList names;
        for (const std::string& key : keys) names << qs(key);
        leftOut.insert(qs(prim), QJsonArray::fromStringList(names));
    }
    if (!leftOut.isEmpty()) json.insert(QStringLiteral("leftOut"), leftOut);
    return json;
}

void ViewportViewPanel::stageSetupFromJson(const QJsonObject& json) {
    m_stageSetup = {};
    checkStageSetupSoon();
    const std::string path = json.value(QStringLiteral("path")).toString().toStdString();
    if (!PXR_NS::SdfPath::IsValidPathString(path)) return;
    m_stageSetup.path = PXR_NS::SdfPath(path);
    const QJsonObject layers = json.value(QStringLiteral("layers")).toObject();
    for (auto layer = layers.begin(); layer != layers.end(); ++layer) {
        const std::string id = layer.key().toStdString();
        if (m_viewport->layer(id)) m_stageSetup.layerPrims[id] = layer.value().toString().toStdString();
    }
    m_stageSetup.missingBase = json.value(QStringLiteral("missingBase")).toString().toStdString();
    m_stageSetup.standIn = PXR_NS::TfToken(json.value(QStringLiteral("standIn")).toString().toStdString());
    const QJsonObject leftOut = json.value(QStringLiteral("leftOut")).toObject();
    for (auto prim = leftOut.begin(); prim != leftOut.end(); ++prim) {
        for (const QJsonValue& key : prim.value().toArray()) {
            m_stageSetup.leftOut[prim.key().toStdString()].push_back(key.toString().toStdString());
        }
    }
}

void ViewportViewPanel::forgetRemovedLayers() {
    std::erase_if(m_stageSetup.layerPrims, [this](const auto& entry) { return !m_viewport->layer(entry.first); });
}

void ViewportViewPanel::nameStandIn() {
    // Loaded before the first frame, when the viewport had no renderer to name.
    if (!m_stageSetup.missingBase.empty() && m_stageSetup.standIn.IsEmpty()) m_stageSetup.standIn = m_viewport->currentRendererPlugin();
}

// --- What has changed (§4.1) ---

bool ViewportViewPanel::hasRenderer(const std::string& renderer) const {
    const std::vector<PXR_NS::TfToken> plugins = m_viewport->rendererPlugins();
    // Before the first frame the viewport has no list.
    if (plugins.empty()) return usdcc::render::FinalRenderers::instance().find(renderer) != nullptr;
    return std::find(plugins.begin(), plugins.end(), renderer) != plugins.end();
}

bool ViewportViewPanel::stageSetupChanged() const {
    const StageRefPtr stage = currentStage();
    if (!stage || m_stageSetup.path.IsEmpty() || m_startView) return false;
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    const std::optional<ViewportSetup> saved = usdcc::render::readViewportSetup(usd, m_stageSetup.path, nullptr);
    if (!saved) return false;
    const ViewportSetup shown = stageSetup();

    // Through a stage camera the free one isn't seen, and moves along with it. Looking around from
    // there leaves the camera, but picks no other view for the setup.
    if (hasSetupCamera(usd, *saved)) {
        if (shown.camera != saved->camera && !hasLeftCameraOf(*saved)) return true;
    } else if (saved->hasOrbit && (!shown.camera.IsEmpty() || !sameView(shown.orbit, saved->orbit))) {
        return true;
    }

    // What the setup doesn't say follows Settings, as after a load.
    const HydraViewportWindow::DisplayOptions options = displayOptions();
    const HydraViewportWindow::DisplayOptions wanted = overridesWith(m_displayOverrides, *saved).applyTo(defaultViewportDisplay());
    if (!(displayOf(options) == displayOf(wanted)) || options.resolution != wanted.resolution || options.renderScale != wanted.renderScale ||
        options.aov != wanted.aov || options.ambientOcclusion != wanted.ambientOcclusion || options.fxaa != wanted.fxaa) {
        return true;
    }

    const std::vector<PXR_NS::SdfPath> passes = usdcc::render::renderPassPrims(usd);
    const auto samePass = [&passes](const ViewportSetupRenderer& now, const ViewportSetupRenderer& then) {
        const bool there = std::find(passes.begin(), passes.end(), then.renderPass) != passes.end();
        return now.renderPass == (there ? then.renderPass : PXR_NS::SdfPath());
    };
    const auto savedSettings = [this](const ViewportSetupRenderer& then) {
        RendererSettingValues values = then.settings;
        if (const auto keys = m_stageSetup.leftOut.find(then.id); keys != m_stageSetup.leftOut.end()) {
            for (const std::string& key : keys->second) values.erase(PXR_NS::TfToken(key));
        }
        const PXR_NS::TfToken renderer(then.renderer);
        return changedSettings(renderer, rendererSettingValuesWith(renderer, values));
    };

    const ViewportSetupRenderer& base = shown.renderers.front();
    const ViewportSetupRenderer& savedBase = saved->renderers.front();
    if (base.enabled != savedBase.enabled || !samePass(base, savedBase)) return true;
    // One that stands in for the setup's own, or for the same one of a session, is no change. Nor
    // is one that isn't known before the first frame.
    const std::string own = rendererToSave(PXR_NS::TfToken(base.renderer)).GetString();
    const bool standsIn = (!m_stageSetup.missingBase.empty() &&
                           (m_stageSetup.standIn.IsEmpty() || base.renderer == m_stageSetup.standIn.GetString())) ||
                          (own != base.renderer && own == savedBase.renderer);
    if (!base.renderer.empty() && !savedBase.renderer.empty() && !standsIn &&
        (base.renderer != savedBase.renderer || base.settings != savedSettings(savedBase))) {
        return true;
    }

    std::vector<const ViewportSetupRenderer*> layers;
    for (std::size_t i = 1; i < saved->renderers.size(); ++i) {
        if (!saved->renderers[i].renderer.empty()) layers.push_back(&saved->renderers[i]);
    }
    if (layers.size() + 1 != shown.renderers.size()) return true;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const ViewportSetupRenderer& now = shown.renderers[i + 1];
        const ViewportSetupRenderer& then = *layers[i];
        const std::string shading = then.display.shading.value_or(shadingModeName(ShadingMode::SmoothShaded));
        if (now.id != then.id || now.name != then.name || now.renderer != then.renderer ||
            now.enabled != (then.enabled && hasRenderer(then.renderer)) || now.display.shading != shading || !samePass(now, then) ||
            now.renderScale != then.renderScale || !near(now.opacity, then.opacity) || now.blend != then.blend ||
            now.waitForPicture != then.waitForPicture || now.settings != savedSettings(then)) {
            return true;
        }
    }
    return false;
}

void ViewportViewPanel::checkStageSetupSoon() {
    // Not started again by each step of a drag, which would put it off to the drag's end.
    if (m_stageSetupTimer && !m_stageSetupTimer->isActive()) m_stageSetupTimer->start();
}

void ViewportViewPanel::checkStageSetup() {
    m_viewport->setHudChangedSetup(stageSetupChanged() ? qs(setupTitle(currentStage()->usdStage(), m_stageSetup.path)) : QString());
}

void ViewportViewPanel::revertStageSetup() {
    const StageRefPtr stage = currentStage();
    const PXR_NS::SdfPath path = m_stageSetup.path;
    if (!stage || path.IsEmpty()) return;
    std::string error;
    const std::optional<ViewportSetup> setup = usdcc::render::readViewportSetup(stage->usdStage(), path, &error);
    if (!setup) {
        warn("Can't load the viewport's setup", error);
        return;
    }
    std::vector<StageSetupText> texts = newTexts(*setup);
    std::erase_if(texts, [&](const StageSetupText& text) {
        const auto keys = m_stageSetup.leftOut.find(setup->renderers[text.renderer].id);
        return keys != m_stageSetup.leftOut.end() && std::find(keys->second.begin(), keys->second.end(), text.key.GetString()) != keys->second.end();
    });
    if (texts.empty()) {
        if (!loadStageSetup(path, false, nullptr, &error)) warn("Can't load the viewport's setup", error);
        return;
    }
    loadStageSetupFromMenu(path);
}

// --- Saving with the stage (§4.2) ---

std::vector<std::pair<ViewportViewPanel*, PXR_NS::SdfPath>> ViewportViewPanel::setupsToSave(const StageRefPtr& stage, bool toNewFile) {
    std::vector<std::pair<ViewportViewPanel*, PXR_NS::SdfPath>> found;
    const usdcc::core::Settings& settings = usdcc::core::Settings::instance();
    const std::string choice =
        settings.contains(kViewportStageSetupOnSaveKey) ? settings.get<std::string>(kViewportStageSetupOnSaveKey) : kStageSetupOnSaveNever;
    if (!stage || choice == kStageSetupOnSaveNever) return found;
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    if (!isSavedWith(usd, usd->GetRootLayer(), toNewFile)) return found;
    ViewportViewPanel* last = lastUsedOn(stage);
    if (!last) return found;

    // Two viewports can have the same setup: the one used last has its say.
    std::vector<ViewportViewPanel*> viewports{last};
    for (ViewportViewPanel* viewport : openViewports()) {
        if (viewport != last && !viewport->isClosed() && viewport->currentStage() == stage) viewports.push_back(viewport);
    }
    std::set<PXR_NS::SdfPath> seen;
    for (ViewportViewPanel* viewport : viewports) {
        const PXR_NS::SdfPath& path = viewport->m_stageSetup.path;
        if (!path.IsEmpty() && seen.insert(path).second && viewport->stageSetupChanged()) found.emplace_back(viewport, path);
    }
    // A viewport that doesn't use the stage's setups leaves them alone. Without any, the stage gets
    // its first.
    if (last->m_startView || !usdcc::render::viewportSetups(usd).empty()) return found;
    if (choice == kStageSetupOnSaveAsk) {
        const auto same = [&stage](const std::weak_ptr<Stage>& other) { return other.lock() == stage; };
        const bool refused = std::any_of(stagesWithoutSetup().begin(), stagesWithoutSetup().end(), same);
        // Not worth a question by itself, where nothing else is to be saved.
        if (refused || (!toNewFile && layer_actions::unsavedLayers(stage).empty())) return found;
    }
    found.emplace_back(last, last->stageSetupPath());
    return found;
}

bool ViewportViewPanel::hasSetupsToSave(const StageRefPtr& stage) { return !setupsToSave(stage, false).empty(); }

bool ViewportViewPanel::saveSetupsWithStage(const StageRefPtr& stage, QWidget* parent, bool toNewFile) {
    const auto setups = setupsToSave(stage, toNewFile);
    if (setups.empty()) return true;
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    const bool asks = usdcc::core::Settings::instance().get<std::string>(kViewportStageSetupOnSaveKey) == kStageSetupOnSaveAsk;
    std::string whyNot;
    const PXR_NS::SdfLayerHandle layer = usd->GetEditTarget().GetLayer();
    if (!isSavedWith(usd, layer, toNewFile)) {
        whyNot = "The edit target, " + (layer ? layer->GetDisplayName() : std::string("no layer")) + ", isn't saved with the stage.";
    } else {
        for (const auto& [viewport, path] : setups) {
            if (!usdcc::render::canWriteViewportSetup(usd, path, &whyNot)) break;
        }
    }
    if (!whyNot.empty()) {
        // The stage's own changes are saved all the same.
        if (!asks) warn("The viewport's setup isn't saved with the stage", whyNot);
        return true;
    }
    if (asks) {
        const bool first = usdcc::render::viewportSetups(usd).empty();
        QStringList names;
        for (const auto& [viewport, path] : setups) names << qs(setupTitle(usd, path));
        const QString file = qs(usd->GetRootLayer()->GetDisplayName());
        QMessageBox ask(QMessageBox::Question, tr("Save Viewport Setup"),
                        first ? tr("Save the viewport's setup in %1 too?").arg(file)
                              : tr("The viewport has changed from its setup %1. Save that in %2 too?")
                                    .arg(names.join(QStringLiteral(", ")), file),
                        QMessageBox::Cancel, parent);
        ask.setObjectName(QStringLiteral("stageSetupSaveAsk"));
        ask.setTextFormat(Qt::PlainText);
        ask.setInformativeText(
            tr("It is the camera, the renderer, the layers and their settings. Settings > Viewport > Save the viewport setup with "
               "the stage can do it always, or never."));
        QPushButton* save = ask.addButton(tr("Save It Too"), QMessageBox::AcceptRole);
        save->setObjectName(QStringLiteral("stageSetupSaveToo"));
        QPushButton* without = ask.addButton(tr("Save Without It"), QMessageBox::DestructiveRole);
        without->setObjectName(QStringLiteral("stageSetupSaveWithout"));
        ask.setDefaultButton(save);
        std::vector<QPointer<ViewportViewPanel>> alive;
        for (const auto& [viewport, path] : setups) alive.emplace_back(viewport);
        ask.exec();
        if (ask.clickedButton() == without) {
            if (first) {
                std::erase_if(stagesWithoutSetup(), [](const std::weak_ptr<Stage>& other) { return other.expired(); });
                stagesWithoutSetup().push_back(stage);
            }
            return true;
        }
        if (ask.clickedButton() != save) return false;
        const auto gone = [&stage](const QPointer<ViewportViewPanel>& viewport) { return !viewport || viewport->currentStage() != stage; };
        if (std::any_of(alive.begin(), alive.end(), gone)) return false;
    }
    for (const auto& [viewport, path] : setups) {
        std::string error;
        if (viewport->saveStageSetup({}, std::nullopt, &error).IsEmpty()) {
            warn("Can't save the viewport's setup", error);
        } else {
            USDCC_LOG_INFO("usdcc.viewport", "Saved the viewport's setup {} with the stage", path.GetString());
        }
    }
    return true;
}

// --- Opening (§5) ---

void ViewportViewPanel::openWithStageSetup(const StageRefPtr& stage) {
    if (!stage) return;
    std::vector<std::weak_ptr<Stage>>& waiting = stagesToSetUp();
    std::erase_if(waiting, [&stage](const std::weak_ptr<Stage>& other) { return other.expired() || other.lock() == stage; });
    waiting.push_back(stage);
    if (ViewportViewPanel* viewport = lastUsedOn(stage)) viewport->setUpAsStageOpens();
}

void ViewportViewPanel::setUpAsStageOpens() {
    const StageRefPtr stage = currentStage();
    if (!stage || isClosed()) return;
    if (!std::erase_if(stagesToSetUp(), [&stage](const std::weak_ptr<Stage>& other) { return other.lock() == stage; })) return;
    const PXR_NS::SdfPath path = usdcc::render::stageViewportSetup(stage->usdStage());
    if (path.IsEmpty()) return;
    const usdcc::core::Settings& settings = usdcc::core::Settings::instance();
    const std::string choice = settings.contains(kViewportStageSetupKey) ? settings.get<std::string>(kViewportStageSetupKey) : kStageSetupApply;
    if (choice == kStageSetupIgnore) return;
    if (choice != kStageSetupAsk) {
        applyOpeningSetup(path);
        return;
    }
    const auto ask = [this, path, opened = std::weak_ptr<Stage>(stage)]() {
        if (currentStage() && currentStage() == opened.lock()) askForOpeningSetup(path);
    };
    // Once the stage is drawn: until then a dialog of its own may say that it is being opened.
    if (m_viewport->hasRenderedFirstFrame()) {
        QTimer::singleShot(0, this, ask);
    } else {
        connect(m_viewport, &HydraViewportWindow::firstFrameRendered, this, ask,
                static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
    }
}

void ViewportViewPanel::askForOpeningSetup(const PXR_NS::SdfPath& path) {
    const StageRefPtr stage = currentStage();
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    auto* box = new QMessageBox(QMessageBox::Question, tr("Viewport Setup"),
                                tr("%1 has a viewport setup, %2. Use it?")
                                    .arg(qs(usd->GetRootLayer()->GetDisplayName()), qs(setupTitle(usd, path))),
                                QMessageBox::NoButton, this);
    box->setObjectName(QStringLiteral("stageSetupAsk"));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::PlainText);
    box->setInformativeText(tr(
        "It changes this viewport's camera, renderer, layers and their settings. "
        "Later it can be loaded from the viewport's options menu, Stage Setup."));
    QPushButton* use = box->addButton(tr("Use It"), QMessageBox::AcceptRole);
    use->setObjectName(QStringLiteral("stageSetupUse"));
    QPushButton* leave = box->addButton(tr("Don't Use It"), QMessageBox::RejectRole);
    leave->setObjectName(QStringLiteral("stageSetupLeave"));
    box->setDefaultButton(use);
    box->setEscapeButton(leave);
    connect(use, &QPushButton::clicked, this, [this, path, opened = std::weak_ptr<Stage>(stage)]() {
        if (currentStage() && currentStage() == opened.lock()) applyOpeningSetup(path);
    });
    box->open();
}

void ViewportViewPanel::applyOpeningSetup(const PXR_NS::SdfPath& path) {
    StageSetupLoad load;
    load.keepCamera = !m_cameraSpec.isEmpty();
    load.keepRenderer = !environmentViewportRenderer().IsEmpty();
    std::vector<std::string> leftOut;
    std::string error;
    if (!applyStageSetup(path, load, &leftOut, &error)) {
        warn("Can't use the stage's viewport setup", error);
        return;
    }
    const std::string title = setupTitle(currentStage()->usdStage(), path);
    USDCC_LOG_INFO("usdcc.viewport", "The viewport is set up as {} says", path.GetString());
    if (leftOut.empty()) return;
    warn(leftOut.size() == 1 ? "A renderer setting was left out" : std::to_string(leftOut.size()) + " renderer settings were left out",
         "They can name files to write or code to load. Stage Setup > " + title + " > Load in the viewport's options menu shows them.");
}

// --- The final render (§6) ---

PXR_NS::SdfPath ViewportViewPanel::useForFinalRender(std::string* error) {
    const StageRefPtr stage = currentStage();
    if (!stage) {
        if (error) *error = "The viewport shows no stage.";
        return {};
    }
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    const PXR_NS::TfToken renderer = m_viewport->currentRendererPlugin();
    const auto own = m_rendererOverrides.find(renderer);
    const RendererSettingValues settings = own == m_rendererOverrides.end() ? RendererSettingValues() : own->second;
    PXR_NS::SdfPath path;
    std::string problem;
    const auto edit = [&]() {
        path = usdcc::render::writeFinalRenderer(usd, renderer.GetString(), settings, &problem);
        return !path.IsEmpty();
    };
    if (editStageSetups(tr("Use Viewport Renderer for Final Render"), {usd->GetEditTarget().GetLayer(), usd->GetRootLayer()}, edit)) return path;
    if (error) *error = problem.empty() ? "The final render settings couldn't be written." : problem;
    return {};
}

bool ViewportViewPanel::canTakeFromFinalRender(std::string* error) const { return finalRenderSetup(error).has_value(); }

std::optional<ViewportSetup> ViewportViewPanel::finalRenderSetup(std::string* error) const {
    const StageRefPtr stage = currentStage();
    if (!stage) {
        if (error) *error = "The viewport shows no stage.";
        return std::nullopt;
    }
    const std::optional<ViewportSetupRenderer> final = usdcc::render::readFinalRenderer(stage->usdStage(), error);
    if (!final) return std::nullopt;
    const auto known = usdcc::render::FinalRenderers::instance().find(final->renderer);
    if (!std::dynamic_pointer_cast<const usdcc::render::HydraFinalRenderer>(known)) {
        if (error) *error = known->name() + " doesn't draw in a viewport.";
        return std::nullopt;
    }
    ViewportSetup setup;
    setup.renderers.push_back(*final);
    return setup;
}

bool ViewportViewPanel::takeFromFinalRender(bool freeText, std::vector<std::string>* leftOut, std::string* error) {
    if (leftOut) leftOut->clear();
    std::optional<ViewportSetup> setup = finalRenderSetup(error);
    if (!setup) return false;
    ViewportSetupRenderer& final = setup->renderers.front();
    if (!freeText) {
        for (const StageSetupText& text : newTexts(*setup)) {
            final.settings.erase(text.key);
            if (leftOut) leftOut->push_back(text.attribute);
        }
    }
    const PXR_NS::TfToken plugin(final.renderer);
    // The settings first: the renderer starts with them.
    RendererOverrides overrides = m_rendererOverrides;
    overrides[plugin] = final.settings;
    setRendererOverrides(overrides);
    if (m_viewport->currentRendererPlugin() != plugin) setRenderer(plugin);
    // Picked by the user, also where it stood in for the setup's own or a session's.
    m_missingRenderer.reset();
    m_stageSetup.missingBase.clear();
    m_stageSetup.standIn = {};
    notifyOptionsChanged();
    return true;
}

// --- The menu ---

void ViewportViewPanel::saveStageSetupFromMenu(const std::string& name, std::optional<bool> openWith) {
    std::string error;
    const PXR_NS::SdfPath path = saveStageSetup(name, openWith, &error);
    if (path.IsEmpty()) {
        warn("Can't save the viewport's setup", error);
        return;
    }
    const PXR_NS::UsdStagePtr usd = currentStage()->usdStage();
    const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Success, .title = "Viewport setup saved"};
    USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Info, "usdcc.viewport", toast, "{} in {}. Save the stage to keep it.",
                       setupTitle(usd, path), usd->GetEditTarget().GetLayer()->GetDisplayName());
}

void ViewportViewPanel::saveStageSetupAs() {
    const StageRefPtr stage = currentStage();
    if (!stage) return;
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("stageSetupDialog"));
    dialog.setWindowTitle(tr("Save Viewport Setup"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* form = new QFormLayout();
    layout->addLayout(form);
    auto* name = new QLineEdit(qs(usdcc::render::newViewportSetupPath(usd, "Main").GetName()), &dialog);
    name->setObjectName(QStringLiteral("stageSetupName"));
    name->selectAll();
    form->addRow(tr("Name:"), name);
    auto* openWith = new QCheckBox(tr("Open the stage with it"), &dialog);
    openWith->setObjectName(QStringLiteral("stageSetupOpenWith"));
    const PXR_NS::SdfPath opensWith = usdcc::render::stageViewportSetup(usd);
    std::string whyNot;
    const bool canName = usdcc::render::canSetStageViewportSetup(usd, &whyNot);
    openWith->setChecked(canName && opensWith.IsEmpty());
    openWith->setEnabled(canName);
    openWith->setToolTip(canName ? QString() : qs(whyNot));
    form->addRow(QString(), openWith);
    auto* where = new QLabel(&dialog);
    where->setObjectName(QStringLiteral("stageSetupWhere"));
    where->setWordWrap(true);
    layout->addWidget(where);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    const auto typed = [name]() { return name->text().trimmed().toStdString(); };
    bool wasThere = false;
    const auto refresh = [&]() {
        const bool any = !typed().empty();
        const PXR_NS::SdfPath path = any ? stageSetupPath(typed()) : PXR_NS::SdfPath();
        std::string error;
        const bool can = any && usdcc::render::canWriteViewportSetup(usd, path, &error);
        buttons->button(QDialogButtonBox::Save)->setEnabled(can);
        const bool there = any && isViewportSetup(usd->GetPrimAtPath(path));
        where->setText(!any    ? QString()
                       : !can  ? qs(error)
                       : there ? tr("Replaces the setup %1.").arg(qs(path.GetString()))
                               : qs(path.GetString()));
        // For another setup the tick starts as that one has it, and then is the user's.
        if (there != wasThere && canName) openWith->setChecked(there ? path == opensWith : opensWith.IsEmpty());
        wasThere = there;
    };
    connect(name, &QLineEdit::textChanged, &dialog, refresh);
    refresh();
    const QPointer<ViewportViewPanel> self(this);
    if (dialog.exec() != QDialog::Accepted || !self || currentStage() != stage) return;
    saveStageSetupFromMenu(typed(), canName ? std::optional<bool>(openWith->isChecked()) : std::nullopt);
}

void ViewportViewPanel::loadStageSetupFromMenu(const PXR_NS::SdfPath& path) {
    const StageRefPtr stage = currentStage();
    if (!stage) return;
    std::string error;
    const std::optional<ViewportSetup> setup = usdcc::render::readViewportSetup(stage->usdStage(), path, &error);
    if (!setup) {
        warn("Can't load the viewport's setup", error);
        return;
    }
    const std::optional<bool> freeText = askForTexts(tr("Load Viewport Setup"), newTexts(*setup));
    if (freeText && !loadStageSetup(path, *freeText, nullptr, &error)) warn("Can't load the viewport's setup", error);
}

std::optional<bool> ViewportViewPanel::askForTexts(const QString& title, const std::vector<StageSetupText>& texts) {
    if (texts.empty()) return false;
    const StageRefPtr stage = currentStage();
    QStringList lines;
    for (const StageSetupText& text : texts) lines << qs(text.attribute) + QStringLiteral(" = ") + qs(text.value).left(200);
    QMessageBox ask(QMessageBox::Warning, title,
                    tr("%n renderer setting(s) can name files to write or code to load. Load them too?", nullptr,
                       static_cast<int>(texts.size())),
                    QMessageBox::Cancel, this);
    ask.setObjectName(QStringLiteral("stageSetupTexts"));
    ask.setTextFormat(Qt::PlainText);
    ask.setInformativeText(lines.join(QLatin1Char('\n')));
    QPushButton* without = ask.addButton(tr("Load Without Them"), QMessageBox::AcceptRole);
    without->setObjectName(QStringLiteral("stageSetupWithoutTexts"));
    QPushButton* all = ask.addButton(tr("Load All"), QMessageBox::DestructiveRole);
    all->setObjectName(QStringLiteral("stageSetupWithTexts"));
    ask.setDefaultButton(without);
    const QPointer<ViewportViewPanel> self(this);
    ask.exec();
    if (!self || currentStage() != stage || (ask.clickedButton() != without && ask.clickedButton() != all)) return std::nullopt;
    return ask.clickedButton() == all;
}

void ViewportViewPanel::useForFinalRenderFromMenu() {
    std::string error;
    const PXR_NS::SdfPath path = useForFinalRender(&error);
    if (path.IsEmpty()) {
        warn("Can't set the final render", error);
        return;
    }
    const std::optional<ViewportSetupRenderer> final = usdcc::render::readFinalRenderer(currentStage()->usdStage(), nullptr);
    if (!final) return;
    const auto known = usdcc::render::FinalRenderers::instance().find(final->renderer);
    const usdcc::core::ToastRequest toast{.kind = usdcc::core::ToastKind::Success, .title = "Final render set"};
    USDCC_LOG_TOAST_AS(usdcc::core::LogLevel::Info, "usdcc.viewport", toast, "{} with {} of its settings, on {}. Save the stage to keep it.",
                       known->name(), final->settings.size(), path.GetString());
}

void ViewportViewPanel::takeFromFinalRenderFromMenu() {
    std::string error;
    const std::optional<ViewportSetup> setup = finalRenderSetup(&error);
    if (!setup) {
        warn("Can't take the final render's renderer", error);
        return;
    }
    const std::optional<bool> freeText = askForTexts(tr("Take from Final Render"), newTexts(*setup));
    if (freeText && !takeFromFinalRender(*freeText, nullptr, &error)) warn("Can't take the final render's renderer", error);
}

void ViewportViewPanel::addFinalRenderEntries(QMenu* menu) {
    const PXR_NS::UsdStagePtr usd = currentStage()->usdStage();
    const PXR_NS::SdfPath path = usdcc::render::defaultRenderSettings(usd);
    const QString prim = qs(path.GetString());
    std::string whyNot;
    const auto renderer = usdcc::render::FinalRenderers::instance().find(m_viewport->currentRendererPlugin().GetString());
    const bool canUse = renderer && usdcc::render::canWriteFinalRenderer(usd, &whyNot);
    menu->addSeparator();
    QAction* use = menu->addAction(tr("Use for Final Render"), this, [this]() { useForFinalRenderFromMenu(); });
    use->setObjectName(QStringLiteral("finalRenderUse"));
    use->setEnabled(canUse);
    use->setToolTip(!renderer        ? tr("The viewport has no renderer yet")
                    : !canUse        ? qs(whyNot)
                    : path.IsEmpty() ? tr("Makes final render settings with %1 and the settings set here").arg(qs(renderer->name()))
                                     : tr("%1 gets %2 with the settings set here. Its other %2 settings go back to their defaults")
                                           .arg(prim, qs(renderer->name())));
    whyNot.clear();
    const bool canTake = canTakeFromFinalRender(&whyNot);
    QAction* take = menu->addAction(tr("Take from Final Render"), this, [this]() { takeFromFinalRenderFromMenu(); });
    take->setObjectName(QStringLiteral("finalRenderTake"));
    take->setEnabled(canTake);
    take->setToolTip(canTake ? tr("This viewport gets the renderer of %1 and its settings").arg(prim) : qs(whyNot));
}

void ViewportViewPanel::addStageSetupEntries(QMenu* menu) {
    menu->setToolTipsVisible(true);
    const StageRefPtr stage = currentStage();
    menu->setEnabled(bool(stage));
    if (!stage) return;
    const PXR_NS::UsdStagePtr usd = stage->usdStage();
    std::string whyNot;
    const PXR_NS::SdfPath path = stageSetupPath();
    const bool can = usdcc::render::canWriteViewportSetup(usd, path, &whyNot);
    QAction* save = menu->addAction(tr("Save to Stage"), this, [this]() { saveStageSetupFromMenu({}, std::nullopt); });
    save->setObjectName(QStringLiteral("stageSetupSave"));
    save->setEnabled(can);
    save->setToolTip(can ? tr("The camera, the renderer, the layers and their settings, as %1 in %2")
                               .arg(qs(path.GetString()), qs(usd->GetEditTarget().GetLayer()->GetDisplayName()))
                         : qs(whyNot));
    // Also the way back to the setup's camera, which is no change to have left.
    const std::optional<ViewportSetup> used =
        m_stageSetup.path.IsEmpty() ? std::nullopt : usdcc::render::readViewportSetup(usd, m_stageSetup.path, nullptr);
    const bool changed = stageSetupChanged() || (used && hasLeftCameraOf(*used));
    QAction* revert = menu->addAction(tr("Revert to Saved"), this, [this]() { revertStageSetup(); });
    revert->setObjectName(QStringLiteral("stageSetupRevert"));
    revert->setEnabled(changed);
    revert->setToolTip(changed ? tr("Set this viewport up as %1 is again").arg(qs(path.GetString()))
                               : tr("The viewport has no changes to a setup in the stage"));
    // Another name helps where that one can't be written, but not where the layer can't be.
    whyNot.clear();
    const bool canSaveAs = usdcc::render::canWriteViewportSetup(usd, usdcc::render::newViewportSetupPath(usd, "Main"), &whyNot);
    QAction* saveAs = menu->addAction(tr("Save to Stage As..."), this, [this]() { saveStageSetupAs(); });
    saveAs->setObjectName(QStringLiteral("stageSetupSaveAs"));
    saveAs->setEnabled(canSaveAs);
    saveAs->setToolTip(qs(whyNot));

    addFinalRenderEntries(menu);

    const std::vector<PXR_NS::SdfPath> setups = usdcc::render::viewportSetups(usd);
    if (setups.empty()) return;
    menu->addSeparator();
    const PXR_NS::SdfPath opensWith = usdcc::render::stageViewportSetup(usd);
    for (const PXR_NS::SdfPath& setup : setups) {
        const bool opens = setup == opensWith;
        const QString title = menuText(setupTitle(usd, setup));
        QMenu* entry = menu->addMenu(opens ? tr("%1 (opens with the stage)").arg(title) : title);
        entry->setObjectName(QStringLiteral("stageSetup:") + qs(setup.GetString()));
        entry->setToolTipsVisible(true);
        QAction* load = entry->addAction(tr("Load"), this, [this, setup]() { loadStageSetupFromMenu(setup); });
        load->setObjectName(QStringLiteral("stageSetupLoad"));
        load->setToolTip(tr("Set this viewport up as %1 is").arg(qs(setup.GetString())));
        QAction* openWith = entry->addAction(tr("Open Stage With This"));
        openWith->setObjectName(QStringLiteral("stageSetupOpenWith"));
        openWith->setCheckable(true);
        openWith->setChecked(opens);
        whyNot.clear();
        openWith->setEnabled(usdcc::render::canSetStageViewportSetup(usd, &whyNot));
        openWith->setToolTip(qs(whyNot));
        connect(openWith, &QAction::triggered, this, [this, setup](bool on) {
            std::string error;
            if (!setStageOpensWith(on ? setup : PXR_NS::SdfPath(), &error)) warn("Can't change what the stage opens with", error);
        });
        entry->addSeparator();
        whyNot.clear();
        const bool canDelete = !usdcc::render::viewportSetupLayers(usd, setup, &whyNot).empty();
        QAction* remove = entry->addAction(tr("Delete"), this, [this, setup]() {
            std::string error;
            if (!deleteStageSetup(setup, &error)) warn("Can't delete the setup", error);
        });
        remove->setObjectName(QStringLiteral("stageSetupDelete"));
        remove->setEnabled(canDelete);
        remove->setToolTip(qs(whyNot));
    }
}

}  // namespace usdcc::usd
