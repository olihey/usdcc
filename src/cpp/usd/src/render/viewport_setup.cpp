#include "usdcc/usd/render/viewport_setup.h"

#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/orbit_camera.h"
#include "usdcc/usd/viewport_schema.h"

#include <pxr/base/gf/vec2i.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/relationshipSpec.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/usd/usdRender/tokens.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::render {

namespace {

constexpr const char* kPointer = "usdcc:viewportPrimPath";  // in customLayerData, by its key path

const SdfPath& setupsPath() {
    static const SdfPath path("/Render/Viewports");
    return path;
}

bool fail(std::string* error, const std::string& text) {
    if (error) *error = text;
    return false;
}

// --- Reading ------------------------------------------------------------------------

// The value authored for `name`, converted to T if it is of another type; nothing if there is
// none, it's blocked or it has no form in T.
template <typename T>
std::optional<T> authored(const UsdPrim& prim, const char* name) {
    const UsdAttribute attr = prim.GetAttribute(TfToken(name));
    VtValue value;
    if (!attr || !attr.HasAuthoredValue() || !attr.Get(&value)) return std::nullopt;
    const VtValue converted = VtValue::Cast<T>(value);
    if (!converted.IsHolding<T>()) return std::nullopt;
    return converted.UncheckedGet<T>();
}

std::optional<double> authoredNumber(const UsdPrim& prim, const char* name) {
    const std::optional<double> value = authored<double>(prim, name);
    return value && std::isfinite(*value) ? value : std::nullopt;
}

std::optional<double> authoredLength(const UsdPrim& prim, const char* name) {
    const std::optional<double> value = authoredNumber(prim, name);
    return value && *value > 0.0 ? value : std::nullopt;
}

SdfPath authoredTarget(const UsdRelationship& rel) {
    SdfPathVector targets;
    if (rel) rel.GetTargets(&targets);
    return targets.empty() ? SdfPath() : targets.front();
}

TfToken settingKey(const RenderSettingField& field) {
    return field.rendererKey.IsEmpty() ? TfToken(field.attribute) : field.rendererKey;
}

// The settings authored on the prim, in the renderer's types.
std::map<TfToken, VtValue> readSettings(const UsdPrim& prim, const std::vector<RenderSettingField>& schema) {
    ResolvedSpec spec;
    for (const RenderSettingField& field : schema) {
        if (VtValue value = fieldValue(prim, field); !value.IsEmpty()) spec.namespaced[field.attribute] = std::move(value);
    }
    return rendererValues(spec, schema);
}

bool knownBlend(const std::string& blend) { return blend == "over" || blend == "depthTested"; }

ViewportSetupOrbit readOrbit(const UsdPrim& prim) {
    ViewportSetupOrbit orbit;
    if (const auto v = authored<GfVec3d>(prim, viewportattr::orbitTarget);
        v && std::isfinite((*v)[0]) && std::isfinite((*v)[1]) && std::isfinite((*v)[2])) {
        orbit.target = *v;
    }
    orbit.distance = authoredLength(prim, viewportattr::orbitDistance).value_or(orbit.distance);
    orbit.yaw = authoredNumber(prim, viewportattr::orbitYaw).value_or(orbit.yaw);
    orbit.pitch = authoredNumber(prim, viewportattr::orbitPitch).value_or(orbit.pitch);
    orbit.roll = authoredNumber(prim, viewportattr::orbitRoll).value_or(orbit.roll);
    if (const auto v = authoredLength(prim, viewportattr::orbitFov); v && *v < 180.0) orbit.fov = v;
    if (const auto v = authored<TfToken>(prim, viewportattr::orbitView); v && usdcc::usd::cameraViewFromName(v->GetString())) {
        orbit.view = v->GetString();
    }
    orbit.orthographic = authored<bool>(prim, viewportattr::orbitOrthographic).value_or(orbit.orthographic);
    orbit.size = authoredLength(prim, viewportattr::orbitSize).value_or(orbit.size);
    return orbit;
}

std::string readResolution(const UsdPrim& base) {
    const std::optional<TfToken> kind = authored<TfToken>(base, viewportattr::resolution);
    if (kind == TfToken(usdcc::usd::kRenderSettingsResolution)) return usdcc::usd::kRenderSettingsResolution;
    if (kind != TfToken("own")) return usdcc::usd::kFillViewport;
    const std::optional<GfVec2i> size = authored<GfVec2i>(base, UsdRenderTokens->resolution.GetText());
    if (!size) return usdcc::usd::kFillViewport;
    const std::string name = usdcc::usd::resolutionName({(*size)[0], (*size)[1]});
    return usdcc::usd::parseResolution(name) ? name : usdcc::usd::kFillViewport;
}

ViewportSetupRenderer readRenderer(const UsdPrim& prim, bool base) {
    ViewportSetupRenderer result;
    result.id = prim.GetName().GetString();
    result.name = prim.GetDisplayName();
    result.enabled = authored<bool>(prim, viewportattr::enabled).value_or(true);
    result.renderer = authored<std::string>(prim, jobattr::renderer).value_or(std::string());
    if (const auto renderer = FinalRenderers::instance().find(result.renderer)) {
        result.settings = readSettings(prim, renderer->settingsSchema());
    }
    result.display = readDisplayOverrides(prim);
    if (!base) {
        RenderDisplayOverrides shadingOnly;
        shadingOnly.shading = result.display.shading;
        result.display = shadingOnly;
    }
    result.renderPass = authoredTarget(prim.GetRelationship(TfToken(viewportattr::renderPass)));
    if (const auto v = authored<int>(prim, viewportattr::renderScale); v && usdcc::usd::isRenderScale(*v)) result.renderScale = v;
    if (base) return result;
    if (const auto v = authoredNumber(prim, viewportattr::opacity)) result.opacity = std::clamp(*v, 0.0, 1.0);
    if (const auto v = authored<TfToken>(prim, viewportattr::blend); v && knownBlend(v->GetString())) result.blend = v->GetString();
    result.waitForPicture = authored<bool>(prim, viewportattr::waitForPicture).value_or(false);
    return result;
}

// The prims a setup lists that are renderers of it: RenderSettings directly inside. Invalid
// ones are left out, but for the first, whose place is the base's.
std::vector<UsdPrim> listedRenderers(const UsdPrim& setup) {
    SdfPathVector targets;
    if (const UsdRelationship rel = setup.GetRelationship(TfToken(viewportattr::layers))) rel.GetTargets(&targets);
    std::vector<UsdPrim> prims;
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const UsdPrim prim = targets[i].GetParentPath() == setup.GetPath() ? setup.GetStage()->GetPrimAtPath(targets[i]) : UsdPrim();
        const bool renderer = prim && prim.IsDefined() && prim.IsA<UsdRenderSettings>();
        if (renderer || i == 0) prims.push_back(renderer ? prim : UsdPrim());
    }
    return prims;
}

// Whether the setup at `prim` is one a later usdcc wrote, which `error` then says.
bool tooNew(const UsdPrim& prim, std::string* error) {
    const int version = authored<int>(prim, viewportattr::version).value_or(kViewportSetupVersion);
    if (version <= kViewportSetupVersion) return false;
    fail(error, prim.GetPath().GetString() + " was saved by a later usdcc (version " + std::to_string(version) +
                    " of viewport setups, this one knows " + std::to_string(kViewportSetupVersion) + ").");
    return true;
}

// --- Writing ------------------------------------------------------------------------

// Takes this layer's value away, and hides the one of a weaker layer if there is one.
void clearAttribute(const UsdPrim& prim, const TfToken& name) {
    if (!prim.HasAttribute(name)) return;
    if (!prim.GetAttribute(name).HasAuthoredValue()) return;
    UsdPrim(prim).RemoveProperty(name);
    if (const UsdAttribute left = prim.GetAttribute(name); left && left.HasAuthoredValue()) left.Block();
}

// Sets the targets, unless the edit target has just these: setting them again would be a change,
// and a step to undo.
bool setTargets(const UsdRelationship& rel, const SdfPathVector& targets) {
    if (!rel) return false;
    const SdfRelationshipSpecHandle spec = rel.GetStage()->GetEditTarget().GetRelationshipSpecForScenePath(rel.GetPath());
    if (spec && spec->GetTargetPathList().IsExplicit()) {
        const auto there = spec->GetTargetPathList().GetExplicitItems();
        if (std::equal(there.begin(), there.end(), targets.begin(), targets.end())) return true;
    }
    return rel.SetTargets(targets);
}

// Writes values to one prim in the edit target, and remembers the first it couldn't.
class PrimWriter {
public:
    explicit PrimWriter(UsdPrim prim) : m_prim(std::move(prim)) {}

    // An empty `value` clears the attribute. One that is there keeps its type.
    void set(const char* name, const SdfValueTypeName& type, const VtValue& value,
             SdfVariability variability = SdfVariabilityVarying, bool custom = true) {
        const TfToken token(name);
        if (value.IsEmpty()) return clearAttribute(m_prim, token);
        UsdAttribute attr = m_prim.GetAttribute(token);
        const bool typed = attr && attr.GetTypeName();
        if (!typed) attr = m_prim.CreateAttribute(token, type, custom, variability);
        if (!attr) return failed(name);
        const VtValue converted = VtValue::CastToTypeOf(value, attr.GetTypeName().GetDefaultValue());
        if (converted.IsEmpty() || !attr.Set(converted)) failed(name);
    }

    void setTarget(const TfToken& name, const SdfPath& path, bool custom) {
        UsdRelationship rel = m_prim.GetRelationship(name);
        if (path.IsEmpty()) {
            if (!rel || authoredTarget(rel).IsEmpty()) return;
            rel.ClearTargets(/*removeSpec=*/true);
            rel = m_prim.GetRelationship(name);
            if (rel && !authoredTarget(rel).IsEmpty()) rel.SetTargets({});
            return;
        }
        if (!rel) rel = m_prim.CreateRelationship(name, custom);
        if (!setTargets(rel, {path})) failed(name.GetText());
    }

    void setDisplayName(const std::string& name) {
        if (m_prim.GetDisplayName() == name) return;
        if (name.empty()) m_prim.ClearDisplayName();
        if (m_prim.GetDisplayName() != name && !m_prim.SetDisplayName(name)) failed("displayName");
    }

    void failed(const std::string& what) {
        if (m_problem.empty()) m_problem = what + " on " + m_prim.GetPath().GetString() + " can't be written.";
    }
    const std::string& problem() const { return m_problem; }

private:
    UsdPrim m_prim;
    std::string m_problem;
};

template <typename T>
VtValue valueOf(const std::optional<T>& value) {
    return value ? VtValue(*value) : VtValue();
}

// `value`, or empty when it's the default, which an attribute that isn't there means.
template <typename T>
VtValue unlessDefault(const T& value, const T& byDefault) {
    return value == byDefault ? VtValue() : VtValue(value);
}

// A name a prim can have, near `name`. Spaces become underscores first, which leaves letters
// that aren't ASCII as they are: they are valid, and TfMakeValidIdentifier() takes them out.
std::string primName(const std::string& name, const std::string& otherwise) {
    if (name.empty()) return otherwise;
    const std::string spaced = TfStringReplace(name, " ", "_");
    return SdfPath::IsValidIdentifier(spaced) ? spaced : TfMakeValidIdentifier(name);
}

template <typename Taken>
std::string freeName(const std::string& wanted, const Taken& taken) {
    std::string name = wanted;
    for (int i = 2; taken(name); ++i) name = wanted + std::to_string(i);
    return name;
}

// Gives every renderer an id its prim can have, its own if that is one.
void nameRenderers(const UsdStagePtr& stage, const SdfPath& setupPath, std::vector<ViewportSetupRenderer>& renderers) {
    std::set<std::string> used;
    std::vector<ViewportSetupRenderer*> unnamed;
    for (ViewportSetupRenderer& renderer : renderers) {
        bool usable = SdfPath::IsValidIdentifier(renderer.id) && !used.count(renderer.id);
        if (usable) {
            const UsdPrim there = stage->GetPrimAtPath(setupPath.AppendChild(TfToken(renderer.id)));
            usable = !there || !there.IsDefined() || there.IsA<UsdRenderSettings>();
        }
        if (usable) {
            used.insert(renderer.id);
        } else {
            unnamed.push_back(&renderer);
        }
    }
    for (ViewportSetupRenderer* renderer : unnamed) {
        std::string fallback = "Base";
        if (renderer != &renderers.front()) {
            const auto known = FinalRenderers::instance().find(renderer->renderer);
            fallback = known ? primName(known->name(), "Layer") : "Layer";
        }
        renderer->id = freeName(primName(renderer->name, fallback), [&](const std::string& name) {
            return used.count(name) || stage->GetPrimAtPath(setupPath.AppendChild(TfToken(name)));
        });
        used.insert(renderer->id);
    }
}

// Whether the prim says anything of the free camera.
bool hasOrbit(const UsdPrim& prim) {
    const auto says = [&prim](const char* name) { return prim.GetAttribute(TfToken(name)).HasAuthoredValue(); };
    return says(viewportattr::orbitTarget) || says(viewportattr::orbitDistance) || says(viewportattr::orbitYaw) ||
           says(viewportattr::orbitPitch) || says(viewportattr::orbitView) || says(viewportattr::orbitSize);
}

void writeOrbit(PrimWriter& writer, const ViewportSetupOrbit& orbit) {
    const auto set = [&writer](const char* name, const SdfValueTypeName& type, const VtValue& value) {
        writer.set(name, type, value, SdfVariabilityUniform, /*custom=*/false);
    };
    // Defaults too: a program without the schema has none.
    set(viewportattr::orbitTarget, SdfValueTypeNames->Double3, VtValue(orbit.target));
    set(viewportattr::orbitDistance, SdfValueTypeNames->Double, VtValue(orbit.distance));
    set(viewportattr::orbitYaw, SdfValueTypeNames->Double, VtValue(orbit.yaw));
    set(viewportattr::orbitPitch, SdfValueTypeNames->Double, VtValue(orbit.pitch));
    set(viewportattr::orbitRoll, SdfValueTypeNames->Double, VtValue(orbit.roll));
    set(viewportattr::orbitFov, SdfValueTypeNames->Double, valueOf(orbit.fov));
    set(viewportattr::orbitView, SdfValueTypeNames->Token, VtValue(TfToken(orbit.view)));
    set(viewportattr::orbitOrthographic, SdfValueTypeNames->Bool, VtValue(orbit.orthographic));
    set(viewportattr::orbitSize, SdfValueTypeNames->Double, VtValue(orbit.size));
}

// What only the viewport's own renderer has. On a layer, `setup` is null and it's cleared.
void writeBaseOnly(PrimWriter& writer, const ViewportSetup* setup) {
    std::optional<usdcc::usd::Resolution> size;
    TfToken kind;
    if (setup) {
        size = usdcc::usd::parseResolution(setup->resolution);
        kind = TfToken(size ? "own" : setup->resolution);
    }
    const bool fill = kind.IsEmpty() || kind == TfToken(usdcc::usd::kFillViewport);
    writer.set(viewportattr::resolution, SdfValueTypeNames->Token, fill ? VtValue() : VtValue(kind));
    writer.set(UsdRenderTokens->resolution.GetText(), SdfValueTypeNames->Int2,
               size ? VtValue(GfVec2i(size->width, size->height)) : VtValue(), SdfVariabilityUniform, /*custom=*/false);
    writer.setTarget(UsdRenderTokens->camera, setup ? setup->camera : SdfPath(), /*custom=*/false);
    writer.set(viewportattr::aov, SdfValueTypeNames->Token, setup && setup->aov ? VtValue(TfToken(*setup->aov)) : VtValue());
    writer.set(viewportattr::ambientOcclusion, SdfValueTypeNames->Bool, setup ? valueOf(setup->ambientOcclusion) : VtValue());
    writer.set(viewportattr::fxaa, SdfValueTypeNames->Bool, setup ? valueOf(setup->fxaa) : VtValue());
}

void writeRenderer(PrimWriter& writer, const UsdPrim& prim, const ViewportSetupRenderer& renderer, const ViewportSetup* baseOf) {
    writer.setDisplayName(renderer.name);
    const auto known = FinalRenderers::instance().find(renderer.renderer);
    // A viewport switches off a renderer that isn't installed. That is no reason to have it off
    // where it is.
    const bool stays = !known && !renderer.renderer.empty() && authored<std::string>(prim, jobattr::renderer) == renderer.renderer;
    if (!stays) writer.set(viewportattr::enabled, SdfValueTypeNames->Bool, unlessDefault(renderer.enabled, true));
    writer.set(jobattr::renderer, SdfValueTypeNames->String, renderer.renderer.empty() ? VtValue() : VtValue(renderer.renderer));
    if (known) {
        for (const RenderSettingField& field : known->settingsSchema()) {
            const auto set = renderer.settings.find(settingKey(field));
            if (set == renderer.settings.end() || set->second.IsEmpty()) {
                clearAttribute(prim, TfToken(field.attribute));
            } else if (!setFieldValue(prim, field, set->second)) {
                writer.failed(field.attribute);
            }
        }
    }
    RenderDisplayOverrides display = renderer.display;
    if (!baseOf) {
        display = RenderDisplayOverrides();
        display.shading = renderer.display.shading;
    }
    for (const auto& [name, value] : displayValues(display)) {
        if (value.IsEmpty()) {
            clearAttribute(prim, TfToken(name));
        } else if (!setJobOption(prim, name, value)) {
            writer.failed(name);
        }
    }
    writer.set(UsdRenderTokens->includedPurposes.GetText(), SdfValueTypeNames->TokenArray,
               display.purposes ? VtValue(VtArray<TfToken>(display.purposes->begin(), display.purposes->end())) : VtValue(),
               SdfVariabilityUniform, /*custom=*/false);
    writer.setTarget(TfToken(viewportattr::renderPass), renderer.renderPass, /*custom=*/true);
    writer.set(viewportattr::renderScale, SdfValueTypeNames->Int, valueOf(renderer.renderScale));
    // A base has none of these, also when it was a layer before.
    const ViewportSetupRenderer defaults;
    const ViewportSetupRenderer& layer = baseOf ? defaults : renderer;
    writer.set(viewportattr::opacity, SdfValueTypeNames->Double, unlessDefault(layer.opacity, defaults.opacity));
    writer.set(viewportattr::blend, SdfValueTypeNames->Token,
               layer.blend == defaults.blend ? VtValue() : VtValue(TfToken(layer.blend)));
    writer.set(viewportattr::waitForPicture, SdfValueTypeNames->Bool, unlessDefault(layer.waitForPicture, false));
    writeBaseOnly(writer, baseOf);
}

// Whether every opinion on `prim` is in `layer`, outside variants: removing it there leaves
// nothing behind.
bool onlyIn(const UsdPrim& prim, const SdfLayerHandle& layer) {
    const SdfPrimSpecHandleVector stack = prim.GetPrimStack();
    return std::all_of(stack.begin(), stack.end(), [&](const SdfPrimSpecHandle& spec) {
        return spec && spec->GetLayer() == layer && spec->GetPath() == prim.GetPath();
    });
}

// Where a stage's metadata is written: the root layer, or the session layer when that is the
// edit target (usdcc_node's overrides, which never reach the file).
SdfLayerHandle metadataLayer(const UsdStagePtr& stage) {
    const SdfLayerHandle target = stage->GetEditTarget().GetLayer();
    return target == stage->GetSessionLayer() ? target : stage->GetRootLayer();
}

// Names the final render's settings if the stage has some and doesn't say which.
void nameFinalRenderSettings(const UsdStagePtr& stage) {
    std::string named;
    if (stage->GetMetadata(UsdRenderTokens->renderSettingsPrimPath, &named) && !named.empty()) return;
    const SdfPath path = defaultRenderSettings(stage);
    const SdfLayerHandle layer = metadataLayer(stage);
    if (path.IsEmpty() || !layer->PermissionToEdit()) return;
    layer->SetField(SdfPath::AbsoluteRootPath(), UsdRenderTokens->renderSettingsPrimPath, VtValue(path.GetString()));
}

// The layers whose customLayerData names the setup at `path`: of the two that a stage's metadata
// is read from.
std::vector<SdfLayerHandle> layersNaming(const UsdStagePtr& stage, const SdfPath& path) {
    std::vector<SdfLayerHandle> layers;
    for (const SdfLayerHandle& layer : {stage->GetSessionLayer(), stage->GetRootLayer()}) {
        if (!layer) continue;
        const VtValue named = layer->GetFieldDictValueByKey(SdfPath::AbsoluteRootPath(), SdfFieldKeys->CustomLayerData, TfToken(kPointer));
        if (named.IsHolding<std::string>() && named.UncheckedGet<std::string>() == path.GetString()) layers.push_back(layer);
    }
    return layers;
}

}  // namespace

namespace {
bool canEditTarget(const UsdStagePtr& stage, std::string* error) {
    if (!stage) return fail(error, "There is no stage.");
    const SdfLayerHandle layer = stage->GetEditTarget().GetLayer();
    if (!layer || !stage->HasLocalLayer(layer)) return fail(error, "The edit target isn't one of the stage's own layers.");
    if (!layer->PermissionToEdit()) return fail(error, layer->GetDisplayName() + " can't be edited.");
    if (stage->IsLayerMuted(layer->GetIdentifier())) return fail(error, layer->GetDisplayName() + " is muted.");
    return true;
}
}  // namespace

bool canWriteViewportSetup(const UsdStagePtr& stage, const SdfPath& path, std::string* error) {
    if (stage && (!path.IsAbsolutePath() || !path.IsPrimPath())) return fail(error, path.GetString() + " can't be a prim's path.");
    if (!canEditTarget(stage, error)) return false;
    const UsdPrim there = stage->GetPrimAtPath(path);
    if (!there || !there.IsDefined()) return true;
    if (!usdcc::usd::isViewportSetup(there)) return fail(error, path.GetString() + " is a prim of another type.");
    return !tooNew(there, error);
}

std::vector<SdfPath> viewportSetups(const UsdStagePtr& stage) {
    std::vector<SdfPath> paths;
    if (!stage) return paths;
    if (const UsdPrim parent = stage->GetPrimAtPath(setupsPath())) {
        for (const UsdPrim& prim : parent.GetChildren()) {
            if (usdcc::usd::isViewportSetup(prim)) paths.push_back(prim.GetPath());
        }
    }
    const SdfPath named = stageViewportSetup(stage);
    if (!named.IsEmpty() && std::find(paths.begin(), paths.end(), named) == paths.end()) paths.push_back(named);
    return paths;
}

SdfPath stageViewportSetup(const UsdStagePtr& stage) {
    if (!stage) return {};
    VtValue value;
    if (!stage->GetMetadataByDictKey(SdfFieldKeys->CustomLayerData, TfToken(kPointer), &value)) return {};
    if (!value.IsHolding<std::string>() || !SdfPath::IsValidPathString(value.UncheckedGet<std::string>())) return {};
    const SdfPath path(value.UncheckedGet<std::string>());
    if (!path.IsAbsolutePath() || !path.IsPrimPath()) return {};
    const UsdPrim prim = stage->GetPrimAtPath(path);
    return prim && prim.IsActive() && prim.IsDefined() && usdcc::usd::isViewportSetup(prim) ? path : SdfPath();
}

bool canSetStageViewportSetup(const UsdStagePtr& stage, std::string* error) {
    if (!stage) return fail(error, "There is no stage.");
    const SdfLayerHandle layer = metadataLayer(stage);
    return layer->PermissionToEdit() || fail(error, layer->GetDisplayName() + " can't be edited.");
}

bool setStageViewportSetup(const UsdStagePtr& stage, const SdfPath& path, std::string* error) {
    if (!canSetStageViewportSetup(stage, error)) return false;
    const SdfLayerHandle layer = metadataLayer(stage);
    const TfToken key(kPointer);
    if (path.IsEmpty()) {
        layer->EraseFieldDictValueByKey(SdfPath::AbsoluteRootPath(), SdfFieldKeys->CustomLayerData, key);
    } else {
        layer->SetFieldDictValueByKey(SdfPath::AbsoluteRootPath(), SdfFieldKeys->CustomLayerData, key, VtValue(path.GetString()));
    }
    return true;
}

SdfPath newViewportSetupPath(const UsdStagePtr& stage, const std::string& name) {
    const std::string free = freeName(primName(name, "Main"), [&](const std::string& candidate) {
        return stage && stage->GetPrimAtPath(setupsPath().AppendChild(TfToken(candidate)));
    });
    return setupsPath().AppendChild(TfToken(free));
}

std::optional<ViewportSetup> readViewportSetup(const UsdStagePtr& stage, const SdfPath& path, std::string* error) {
    const UsdPrim prim = stage && path.IsAbsolutePath() && path.IsPrimPath() ? stage->GetPrimAtPath(path) : UsdPrim();
    if (!prim || !prim.IsDefined()) {
        fail(error, "The stage has no prim " + path.GetString() + ".");
        return std::nullopt;
    }
    if (!usdcc::usd::isViewportSetup(prim)) {
        fail(error, path.GetString() + " isn't a viewport's setup.");
        return std::nullopt;
    }
    if (tooNew(prim, error)) return std::nullopt;

    ViewportSetup setup;
    setup.name = prim.GetDisplayName();
    setup.orbit = readOrbit(prim);
    setup.hasOrbit = hasOrbit(prim);
    for (const UsdPrim& renderer : listedRenderers(prim)) {
        const bool base = setup.renderers.empty();
        setup.renderers.push_back(renderer ? readRenderer(renderer, base) : ViewportSetupRenderer());
        if (!base || !renderer) continue;
        setup.camera = authoredTarget(UsdRenderSettings(renderer).GetCameraRel());
        setup.resolution = readResolution(renderer);
        if (const auto v = authored<TfToken>(renderer, viewportattr::aov); v && !v->IsEmpty()) setup.aov = v->GetString();
        setup.ambientOcclusion = authored<bool>(renderer, viewportattr::ambientOcclusion);
        setup.fxaa = authored<bool>(renderer, viewportattr::fxaa);
    }
    if (setup.renderers.empty()) setup.renderers.emplace_back();
    return setup;
}

bool writeViewportSetup(const UsdStagePtr& stage, const SdfPath& path, ViewportSetup& setup, std::string* error) {
    if (setup.renderers.empty()) return fail(error, "The setup has no renderer.");
    if (!canWriteViewportSetup(stage, path, error)) return false;
    // The layer itself, not a variant in it that is being edited.
    const SdfLayerHandle layer = stage->GetEditTarget().GetLayer();
    const UsdEditContext context(stage, stage->GetEditTargetForLocalLayer(layer));
    nameFinalRenderSettings(stage);

    for (const SdfPath& parent : path.GetParentPath().GetPrefixes()) {
        const UsdPrim there = stage->GetPrimAtPath(parent);
        if (!there || !there.IsDefined()) UsdGeomScope::Define(stage, parent);
    }
    const UsdPrim prim = stage->DefinePrim(path, TfToken(usdcc::usd::kViewportPrimType));
    if (!prim) return fail(error, path.GetString() + " can't be made in " + layer->GetDisplayName() + ".");
    std::vector<UsdPrim> before = listedRenderers(prim);
    nameRenderers(stage, path, setup.renderers);

    PrimWriter writer(prim);
    writer.set(viewportattr::version, SdfValueTypeNames->Int, VtValue(kViewportSetupVersion), SdfVariabilityUniform, /*custom=*/false);
    writer.setDisplayName(setup.name);
    writeOrbit(writer, setup.orbit);
    if (!writer.problem().empty()) return fail(error, writer.problem());

    SdfPathVector targets;
    for (const ViewportSetupRenderer& renderer : setup.renderers) {
        const SdfPath child = path.AppendChild(TfToken(renderer.id));
        targets.push_back(child);
        const UsdRenderSettings settings = UsdRenderSettings::Define(stage, child);
        if (!settings) return fail(error, child.GetString() + " can't be made in " + layer->GetDisplayName() + ".");
        PrimWriter childWriter(settings.GetPrim());
        writeRenderer(childWriter, settings.GetPrim(), renderer, targets.size() == 1 ? &setup : nullptr);
        if (!childWriter.problem().empty()) return fail(error, childWriter.problem());
    }
    const TfToken layersName(viewportattr::layers);
    UsdRelationship layers = prim.GetRelationship(layersName);
    if (!layers) layers = prim.CreateRelationship(layersName, /*custom=*/false);
    if (!setTargets(layers, targets)) return fail(error, "The layers of " + path.GetString() + " can't be written.");

    // Layers that were taken away. One a weaker layer has too stays, without being listed.
    for (const UsdPrim& old : before) {
        if (!old || std::find(targets.begin(), targets.end(), old.GetPath()) != targets.end()) continue;
        if (onlyIn(old, layer)) stage->RemovePrim(old.GetPath());
    }
    return true;
}

std::vector<SdfLayerHandle> viewportSetupLayers(const UsdStagePtr& stage, const SdfPath& path, std::string* error) {
    const UsdPrim prim = stage && path.IsAbsolutePath() && path.IsPrimPath() ? stage->GetPrimAtPath(path) : UsdPrim();
    if (!prim || !usdcc::usd::isViewportSetup(prim)) {
        fail(error, path.GetString() + " isn't a viewport's setup.");
        return {};
    }
    std::vector<SdfLayerHandle> layers;
    for (const SdfPrimSpecHandle& spec : prim.GetPrimStack()) {
        const SdfLayerHandle layer = spec->GetLayer();
        if (!stage->HasLocalLayer(layer) || spec->GetPath() != path) {
            fail(error, path.GetString() + " comes from " + layer->GetDisplayName() + ", by a reference or a variant.");
            return {};
        }
        layers.push_back(layer);
    }
    for (const SdfLayerHandle& layer : layersNaming(stage, path)) {
        if (std::find(layers.begin(), layers.end(), layer) == layers.end()) layers.push_back(layer);
    }
    for (const SdfLayerHandle& layer : layers) {
        if (layer->PermissionToEdit()) continue;
        fail(error, layer->GetDisplayName() + " can't be edited.");
        return {};
    }
    return layers;
}

bool removeViewportSetup(const UsdStagePtr& stage, const SdfPath& path, std::string* error) {
    const std::vector<SdfLayerHandle> layers = viewportSetupLayers(stage, path, error);
    if (layers.empty()) return false;
    {
        const SdfChangeBlock block;
        for (const SdfLayerHandle& layer : layersNaming(stage, path)) {
            layer->EraseFieldDictValueByKey(SdfPath::AbsoluteRootPath(), SdfFieldKeys->CustomLayerData, TfToken(kPointer));
        }
        for (const SdfLayerHandle& layer : layers) {
            const SdfPrimSpecHandle spec = layer->GetPrimAtPath(path);
            if (spec) spec->GetRealNameParent()->RemoveNameChild(spec);
        }
    }
    return !stage->GetPrimAtPath(path) || fail(error, path.GetString() + " is still there: something else defines it.");
}

std::vector<TfToken> freeTextSettings(const ViewportSetupRenderer& renderer) {
    std::vector<TfToken> keys;
    const auto known = FinalRenderers::instance().find(renderer.renderer);
    if (!known) return keys;
    for (const RenderSettingField& field : known->settingsSchema()) {
        const TfToken key = settingKey(field);
        const auto set = renderer.settings.find(key);
        if (set == renderer.settings.end()) continue;
        std::string text;
        if (set->second.IsHolding<std::string>()) {
            text = set->second.UncheckedGet<std::string>();
        } else if (set->second.IsHolding<TfToken>()) {
            text = set->second.UncheckedGet<TfToken>().GetString();
        } else if (set->second.IsHolding<SdfAssetPath>()) {
            text = set->second.UncheckedGet<SdfAssetPath>().GetAssetPath();
        } else {
            continue;
        }
        const bool choice = field.type == RenderSettingField::Type::Choice &&
                            std::find(field.choices.begin(), field.choices.end(), text) != field.choices.end();
        if (!choice) keys.push_back(key);
    }
    return keys;
}

// --- The final render ---------------------------------------------------------------

std::optional<ViewportSetupRenderer> readFinalRenderer(const UsdStagePtr& stage, std::string* error) {
    const SdfPath path = stage ? defaultRenderSettings(stage) : SdfPath();
    if (path.IsEmpty()) {
        fail(error, "The stage has no final render settings.");
        return std::nullopt;
    }
    const UsdPrim prim = stage->GetPrimAtPath(path);
    ResolvedSpec spec;
    spec.options = readJobOptions(prim);
    ViewportSetupRenderer result;
    result.id = path.GetName();
    result.renderer = resolvedRendererId(spec);
    const auto known = FinalRenderers::instance().find(result.renderer);
    if (!known) {
        fail(error, result.renderer.empty() ? "There is no renderer." : result.renderer + " isn't installed.");
        return std::nullopt;
    }
    const std::vector<RenderSettingField> schema = known->settingsSchema();
    result.settings = readSettings(prim, schema);
    for (const RenderSettingField& field : schema) {
        if (VtValue value = roleValue(prim, field); !value.IsEmpty()) result.settings.emplace(settingKey(field), std::move(value));
    }
    return result;
}

bool canWriteFinalRenderer(const UsdStagePtr& stage, std::string* error) {
    if (!canEditTarget(stage, error)) return false;
    if (!defaultRenderSettings(stage).IsEmpty()) return true;
    // The new prim is named in the stage's metadata.
    const SdfLayerHandle layer = metadataLayer(stage);
    return layer->PermissionToEdit() || fail(error, layer->GetDisplayName() + " can't be edited.");
}

SdfPath writeFinalRenderer(const UsdStagePtr& stage, const std::string& renderer, const std::map<TfToken, VtValue>& settings,
                           std::string* error) {
    if (!canWriteFinalRenderer(stage, error)) return {};
    const auto known = FinalRenderers::instance().find(renderer);
    if (!known) {
        fail(error, renderer.empty() ? "There is no renderer." : renderer + " isn't installed.");
        return {};
    }
    const UsdEditContext context(stage, stage->GetEditTargetForLocalLayer(stage->GetEditTarget().GetLayer()));
    SdfPath path = defaultRenderSettings(stage);
    if (path.IsEmpty()) path = createRenderSettings(stage);
    const UsdPrim prim = path.IsEmpty() ? UsdPrim() : stage->GetPrimAtPath(path);
    if (!prim) {
        fail(error, "The final render settings can't be made.");
        return {};
    }
    const auto cannot = [&](const std::string& attribute) {
        fail(error, attribute + " on " + path.GetString() + " can't be written: a stronger layer has it, or it is of another type.");
        return SdfPath();
    };
    if (authored<std::string>(prim, jobattr::renderer) != renderer && !setJobOption(prim, jobattr::renderer, VtValue(renderer))) {
        return cannot(jobattr::renderer);
    }

    const std::vector<RenderSettingField> schema = known->settingsSchema();
    ViewportSetupRenderer there;
    there.renderer = renderer;
    there.settings = readSettings(prim, schema);
    const std::vector<TfToken> texts = freeTextSettings(there);
    // The roles that a setting written here has: another one of the same role doesn't clear them.
    std::set<std::string> written;
    for (const RenderSettingField& field : schema) {
        const auto wanted = settings.find(settingKey(field));
        if (wanted != settings.end() && !wanted->second.IsEmpty() && !field.role.empty()) written.insert(field.role);
    }
    for (const RenderSettingField& field : schema) {
        const TfToken key = settingKey(field);
        const auto wanted = settings.find(key);
        if (wanted == settings.end() || wanted->second.IsEmpty()) {
            if (std::find(texts.begin(), texts.end(), key) != texts.end()) continue;
            clearAttribute(prim, TfToken(field.attribute));
            if (!field.role.empty() && !written.count(field.role)) clearAttribute(prim, TfToken(roles::attribute(field.role)));
            continue;
        }
        // What is there already isn't set again, which would be a change to undo.
        const auto had = there.settings.find(key);
        if ((had == there.settings.end() || had->second != wanted->second) && !setFieldValue(prim, field, wanted->second)) {
            return cannot(field.attribute);
        }
        // For other renderers, as its role (docs/done/FINAL_RENDER.md §2.2).
        if (!field.role.empty() && roleValue(prim, field) != wanted->second && !setRoleValue(prim, field, wanted->second)) {
            return cannot(roles::attribute(field.role));
        }
    }

    // As the final render will read it.
    const std::optional<ViewportSetupRenderer> after = readFinalRenderer(stage, error);
    if (!after) return {};
    if (after->renderer != renderer) return cannot(jobattr::renderer);
    for (const RenderSettingField& field : schema) {
        const TfToken key = settingKey(field);
        const auto wanted = settings.find(key), is = after->settings.find(key);
        const bool same = wanted == settings.end() || wanted->second.IsEmpty()
                              ? is == after->settings.end() || written.count(field.role) ||
                                    std::find(texts.begin(), texts.end(), key) != texts.end()
                              : is != after->settings.end() && is->second == wanted->second;
        if (!same) return cannot(field.attribute);
    }
    return path;
}

}  // namespace usdcc::render
