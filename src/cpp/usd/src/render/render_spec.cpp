#include "usdcc/usd/render/render_spec.h"

#include "usdcc/core/settings.h"
#include "usdcc/usd/viewport_schema.h"

#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdRender/product.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/usd/usdRender/spec.h>
#include <pxr/usd/usdRender/tokens.h>
#include <pxr/usd/usdRender/var.h>

#include <QDir>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <optional>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::render {

namespace {

constexpr const char* kCategory = "Final Render";

template <typename T>
std::optional<T> authored(const UsdPrim& prim, const char* name) {
    const UsdAttribute attr = prim.GetAttribute(TfToken(name));
    T value{};
    if (attr && attr.HasAuthoredValue() && attr.Get(&value)) return value;
    return std::nullopt;
}

RenderAov colorAov() { return {"color", "color", SdfValueTypeNames->Color4f.GetAsToken()}; }

}  // namespace

void defineFinalRenderSettings() {
    using usdcc::core::SettingDefinition;
    using usdcc::core::SettingType;
    auto& settings = usdcc::core::Settings::instance();
    if (settings.contains("FinalRender/renderer")) return;
    const auto define = [&settings](SettingDefinition d) {
        d.category = kCategory;
        settings.define(std::move(d));
    };
    {
        SettingDefinition d;
        d.key = "FinalRender/renderer";
        d.group = "Defaults";
        d.label = "Renderer";
        d.description =
            "The renderer's id when a RenderSettings prim names none: a Hydra plugin "
            "(HdStormRendererPlugin, HdEmbreeRendererPlugin, ...) or a plugin renderer's id.";
        d.type = SettingType::String;
        d.defaultValue = std::string("HdStormRendererPlugin");
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/outputFolder";
        d.group = "Defaults";
        d.label = "Output folder";
        d.description =
            "Where images go when the RenderSettings prim names no output, and what a relative "
            "output is relative to. Empty: Pictures/usdcc renders.";
        d.type = SettingType::Folder;
        d.defaultValue = std::string();
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/jobFolders";
        d.group = "Defaults";
        d.label = "A folder for each job";
        d.description =
            "Each job's images go in a folder of their own under the output folder, "
            "<stage>_<settings>_<date>-<time>. Off: all in the output folder. An absolute output "
            "isn't changed; <job> in an output names the folder.";
        d.type = SettingType::Bool;
        d.defaultValue = true;
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/imageViewer";
        d.group = "Defaults";
        d.label = "Image viewer";
        d.description =
            "The Render Queue's Open in Viewer: a program and its arguments, {file} for the frame's file "
            "and {sequence} for its frames with #### for the number (DJV, mrViewer, RV, Nuke...). "
            "Empty: no Open in Viewer. A path with spaces goes in quotes.";
        d.type = SettingType::String;
        d.defaultValue = std::string();
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/format";
        d.group = "Defaults";
        d.label = "Format";
        d.description =
            "OpenEXR keeps the linear values and every AOV as a layer; PNG has the color through the "
            "view transform.";
        d.type = SettingType::Choice;
        d.choices = {"exr", "png"};
        d.defaultValue = std::string("exr");
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/width";
        d.group = "Defaults";
        d.label = "Width";
        d.description = "The image's width when the RenderSettings prim and its product don't say.";
        d.type = SettingType::Int;
        d.defaultValue = 1920;
        d.minimum = 16;
        d.maximum = 16384;
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/height";
        d.group = "Defaults";
        d.label = "Height";
        d.description = "The image's height when the RenderSettings prim and its product don't say.";
        d.type = SettingType::Int;
        d.defaultValue = 1080;
        d.minimum = 16;
        d.maximum = 16384;
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/timeLimit";
        d.group = "Defaults";
        d.label = "Time limit (s)";
        d.description =
            "How long a frame or tile may refine before it's taken as done. 0: until the renderer "
            "says it's done.";
        d.type = SettingType::Int;
        d.defaultValue = 0;
        d.minimum = 0;
        d.maximum = 86400;
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/node";
        d.group = "Peers";
        d.label = "Render for peers";
        d.description =
            "Whether this instance takes jobs in a render queue room it joins: peers there may send it "
            "frames and tiles of their final renders (docs/done/FINAL_RENDER.md section 7). Each room has its "
            "own switch in the Swarm panel. Trusted peers' jobs start at once; others ask first.";
        d.type = SettingType::Bool;
        d.defaultValue = false;
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/trusted";
        d.group = "Peers";
        d.label = "Trusted peers";
        d.description =
            "The fingerprints of peers whose jobs this instance renders without asking, separated by "
            "spaces or commas. The Peers panel shows a peer's fingerprint.";
        d.type = SettingType::String;
        d.defaultValue = std::string();
        define(d);
    }
    {
        SettingDefinition d;
        d.key = "FinalRender/askUntrusted";
        d.group = "Peers";
        d.label = "Ask about other peers' jobs";
        d.description = "A job from a peer that isn't trusted asks with a notification. Off: such jobs are declined.";
        d.type = SettingType::Bool;
        d.defaultValue = true;
        define(d);
    }
}

std::string defaultOutputFolder() {
    const std::string set = usdcc::core::Settings::instance().get<std::string>("FinalRender/outputFolder");
    if (!set.empty()) return set;
    QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (pictures.isEmpty()) pictures = QDir::homePath();
    return QDir(pictures).filePath(QStringLiteral("usdcc renders")).toStdString();
}

std::vector<SdfPath> renderSettingsPrims(const UsdStagePtr& stage) {
    std::vector<SdfPath> result;
    if (!stage) return result;
    std::string named;
    if (stage->GetMetadata(UsdRenderTokens->renderSettingsPrimPath, &named) && SdfPath::IsValidPathString(named)) {
        const SdfPath path(named);
        if (UsdRenderSettings(stage->GetPrimAtPath(path))) result.push_back(path);
    }
    for (const UsdPrim& prim : stage->Traverse()) {
        if (!prim.IsA<UsdRenderSettings>() || usdcc::usd::isInViewportSetup(prim)) continue;
        if (std::find(result.begin(), result.end(), prim.GetPath()) == result.end()) result.push_back(prim.GetPath());
    }
    return result;
}

SdfPath defaultRenderSettings(const UsdStagePtr& stage) {
    const std::vector<SdfPath> prims = renderSettingsPrims(stage);
    return prims.empty() ? SdfPath() : prims.front();
}

JobOptions readJobOptions(const UsdPrim& settings) {
    JobOptions options;
    const auto& app = usdcc::core::Settings::instance();
    options.format = app.get<std::string>("FinalRender/format", "exr");
    options.timeLimit = app.get<int>("FinalRender/timeLimit", 0);
    if (!settings) return options;
    if (auto v = authored<std::string>(settings, jobattr::renderer)) options.renderer = *v;
    options.frameStart = authored<double>(settings, jobattr::frameStart);
    options.frameEnd = authored<double>(settings, jobattr::frameEnd);
    if (auto v = authored<double>(settings, jobattr::frameStep); v && *v > 0) options.frameStep = *v;
    if (auto v = authored<std::string>(settings, jobattr::output)) options.output = *v;
    if (auto v = authored<TfToken>(settings, jobattr::format); v && (*v == "exr" || *v == "png")) options.format = *v;
    if (auto v = authored<GfVec2i>(settings, jobattr::tiles)) {
        options.tilesX = std::clamp((*v)[0], 1, 64);
        options.tilesY = std::clamp((*v)[1], 1, 64);
    }
    if (auto v = authored<double>(settings, jobattr::timeLimit); v && *v >= 0) options.timeLimit = *v;
    return options;
}

ResolvedSpec resolveRenderSpec(const UsdStagePtr& stage, const SdfPath& settingsPath, const FinalRenderer* renderer) {
    ResolvedSpec spec;
    const auto& app = usdcc::core::Settings::instance();
    spec.resolution = GfVec2i(app.get<int>("FinalRender/width", 1920), app.get<int>("FinalRender/height", 1080));
    const UsdRenderSettings settings(stage && !settingsPath.IsEmpty() ? stage->GetPrimAtPath(settingsPath) : UsdPrim());
    spec.options = readJobOptions(settings.GetPrim());
    if (!settings) {
        spec.products.push_back({SdfPath(), "Main", std::string(), {colorAov()}});
        return spec;
    }
    spec.settings = settingsPath;

    TfTokenVector namespaces;
    if (renderer) {
        for (const std::string& ns : renderer->namespaces()) namespaces.emplace_back(ns);
    }
    // An empty list would mean every custom attribute.
    if (namespaces.empty()) namespaces.emplace_back("__usdcc_none__");
    const UsdRenderSpec computed = UsdRenderComputeSpec(settings, namespaces);

    for (const auto& [key, value] : computed.namespacedSettings) spec.namespaced[key] = value;
    for (const std::string& role : roles::all()) {
        const UsdAttribute attr = settings.GetPrim().GetAttribute(TfToken(roles::attribute(role)));
        VtValue value;
        if (attr && attr.HasAuthoredValue() && attr.Get(&value)) spec.roles[role] = value;
    }
    for (const TfToken& purpose : computed.includedPurposes) spec.includedPurposes.push_back(purpose);
    spec.displayOverrides = readDisplayOverrides(settings.GetPrim());

    const bool settingsResolution = settings.GetResolutionAttr().HasAuthoredValue();
    GfVec2i settingsRes(0);
    if (settingsResolution) settings.GetResolutionAttr().Get(&settingsRes);
    if (settingsResolution && settingsRes[0] > 0 && settingsRes[1] > 0) spec.resolution = settingsRes;
    float aspect = 1.0f;
    if (settings.GetPixelAspectRatioAttr().Get(&aspect) && aspect > 0) spec.pixelAspect = aspect;
    SdfPathVector cameras;
    settings.GetCameraRel().GetForwardedTargets(&cameras);
    if (!cameras.empty()) spec.camera = cameras.front();

    for (size_t i = 0; i < computed.products.size(); ++i) {
        const UsdRenderSpec::Product& product = computed.products[i];
        ProductSpec out;
        out.path = product.renderProductPath;
        out.name = product.renderProductPath.GetName();
        const UsdRenderProduct productPrim(stage->GetPrimAtPath(product.renderProductPath));
        TfToken productName;
        if (productPrim && productPrim.GetProductNameAttr().HasAuthoredValue() &&
            productPrim.GetProductNameAttr().Get(&productName)) {
            out.productName = productName.GetString();
        }
        for (size_t index : product.renderVarIndices) {
            if (index >= computed.renderVars.size()) continue;
            const UsdRenderSpec::RenderVar& var = computed.renderVars[index];
            RenderAov aov;
            aov.name = var.renderVarPath.GetName();
            aov.sourceName = var.sourceName.empty() ? aov.name : var.sourceName;
            aov.dataType = var.dataType;
            // Hydra's names for what UsdRender says with a type.
            const auto prefixed = [&aov](const char* prefix) {
                if (aov.sourceName.rfind(prefix, 0) != 0) aov.sourceName = prefix + aov.sourceName;
            };
            if (var.sourceType == UsdRenderTokens->lpe) prefixed("lpe:");
            if (var.sourceType == UsdRenderTokens->primvar) prefixed("primvars:");
            if (!aov.sourceName.empty() && cryptomatteLayer(aov.sourceName) == aov.sourceName) {
                // Its ranks, under the names Cryptomatte's readers look for.
                for (const char* rank : {"00", "01", "02"}) {
                    const std::string name = aov.sourceName + rank;
                    out.aovs.push_back({name, name, SdfValueTypeNames->Color4f.GetAsToken()});
                }
                continue;
            }
            out.aovs.push_back(aov);
        }
        if (out.aovs.empty()) out.aovs.push_back(colorAov());
        // The first product decides the image: its own resolution and camera, where it has them.
        if (i == 0) {
            const bool productResolution = productPrim && productPrim.GetResolutionAttr().HasAuthoredValue();
            if ((productResolution || settingsResolution) && product.resolution[0] > 0 && product.resolution[1] > 0) {
                spec.resolution = product.resolution;
            }
            if (product.pixelAspectRatio > 0) spec.pixelAspect = product.pixelAspectRatio;
            if (!product.cameraPath.IsEmpty()) spec.camera = product.cameraPath;
            for (const auto& [key, value] : product.namespacedSettings) spec.namespaced[key] = value;
        }
        spec.products.push_back(std::move(out));
    }
    if (spec.products.empty()) spec.products.push_back({SdfPath(), "Main", std::string(), {colorAov()}});
    spec.resolution[0] = std::clamp(spec.resolution[0], 1, 16384);
    spec.resolution[1] = std::clamp(spec.resolution[1], 1, 16384);
    return spec;
}

std::string cryptomatteLayer(const std::string& aovName) {
    for (const char* layer : {"cryptoObject", "cryptoMaterial", "cryptoAsset"}) {
        const std::string name(layer);
        if (aovName.rfind(name, 0) != 0) continue;
        const std::string rank = aovName.substr(name.size());
        if (rank.empty() || (rank.size() == 2 && rank[0] == '0' && rank[1] >= '0' && rank[1] <= '9')) return name;
    }
    return {};
}

std::string resolvedRendererId(const ResolvedSpec& spec) {
    const FinalRenderers& renderers = FinalRenderers::instance();
    if (!spec.options.renderer.empty()) return spec.options.renderer;
    const std::string preset = usdcc::core::Settings::instance().get<std::string>("FinalRender/renderer");
    if (!preset.empty() && renderers.find(preset)) return preset;
    for (const auto& renderer : renderers.all()) {
        if (renderer->setupProblem().empty()) return renderer->id();
    }
    return renderers.all().empty() ? std::string() : renderers.all().front()->id();
}

namespace {
// `value` as the type of `like`, or empty.
VtValue castLike(const VtValue& value, const VtValue& like) {
    if (value.IsEmpty() || like.IsEmpty()) return value;
    if (value.GetType() == like.GetType()) return value;
    if (like.IsHolding<TfToken>() && value.IsHolding<std::string>()) return VtValue(TfToken(value.UncheckedGet<std::string>()));
    if (like.IsHolding<std::string>() && value.IsHolding<TfToken>()) return VtValue(value.UncheckedGet<TfToken>().GetString());
    return VtValue::CastToTypeOf(value, like);
}
}  // namespace

std::map<TfToken, VtValue> rendererValues(const ResolvedSpec& spec, const std::vector<RenderSettingField>& schema) {
    std::map<TfToken, VtValue> result;
    for (const RenderSettingField& field : schema) {
        const auto found = spec.namespaced.find(field.attribute);
        VtValue value;
        if (found != spec.namespaced.end()) {
            value = castLike(found->second, field.defaultValue);
        } else if (!field.role.empty()) {
            const auto role = spec.roles.find(field.role);
            if (role != spec.roles.end()) value = fromRoleUnits(role->second, field);
        }
        if (!value.IsEmpty()) result[field.rendererKey.IsEmpty() ? TfToken(field.attribute) : field.rendererKey] = value;
    }
    return result;
}

SdfValueTypeName fieldValueType(const RenderSettingField& field) {
    using Type = RenderSettingField::Type;
    switch (field.type) {
        case Type::Bool: return SdfValueTypeNames->Bool;
        case Type::Int: return SdfValueTypeNames->Int;
        case Type::Float: return SdfValueTypeNames->Float;
        case Type::String: return SdfValueTypeNames->String;
        case Type::Choice: return SdfValueTypeNames->Token;
        case Type::Color: return SdfValueTypeNames->Color3f;
    }
    return SdfValueTypeNames->String;
}

bool setFieldValue(const UsdPrim& settings, const RenderSettingField& field, const VtValue& value) {
    if (!settings) return false;
    const TfToken name(field.attribute);
    if (value.IsEmpty()) {
        if (settings.GetAttribute(name)) UsdPrim(settings).RemoveProperty(name);
        return true;
    }
    // An attribute authored already keeps its type (a double where the field has a float).
    UsdAttribute attr = settings.GetAttribute(name);
    const SdfValueTypeName type = attr ? attr.GetTypeName() : fieldValueType(field);
    const VtValue converted = castLike(value, type.GetDefaultValue());
    if (converted.IsEmpty()) return false;
    if (!attr) attr = settings.CreateAttribute(name, type, /*custom=*/true);
    return attr && attr.Set(converted);
}

VtValue fieldValue(const UsdPrim& settings, const RenderSettingField& field) {
    if (!settings) return {};
    const UsdAttribute attr = settings.GetAttribute(TfToken(field.attribute));
    VtValue value;
    if (!attr || !attr.HasAuthoredValue() || !attr.Get(&value)) return {};
    return value;
}

namespace {
double roleScale(const RenderSettingField& field) { return field.roleScale > 0.0 ? field.roleScale : 1.0; }

std::optional<double> asNumber(const VtValue& value) {
    if (value.IsHolding<bool>() || value.IsHolding<std::string>() || value.IsHolding<TfToken>()) return std::nullopt;
    const VtValue cast = VtValue::Cast<double>(value);
    if (!cast.IsHolding<double>()) return std::nullopt;
    return cast.UncheckedGet<double>();
}

SdfValueTypeName roleValueType(const std::string& role) {
    if (role == roles::samples || role == roles::maxBounces) return SdfValueTypeNames->Int;
    if (role == roles::noiseThreshold) return SdfValueTypeNames->Float;
    return SdfValueTypeNames->Double;
}

// `number` as a value of `type`'s kind: an int rounded, a float, a double.
VtValue numberAs(double number, const VtValue& like) {
    if (like.IsHolding<int>()) return VtValue(static_cast<int>(std::lround(number)));
    if (like.IsHolding<float>()) return VtValue(static_cast<float>(number));
    if (like.IsHolding<double>()) return VtValue(number);
    return castLike(VtValue(number), like);
}
}  // namespace

VtValue fromRoleUnits(const VtValue& value, const RenderSettingField& field) {
    const std::optional<double> number = asNumber(value);
    if (!number) return {};
    return numberAs(*number / roleScale(field), field.defaultValue);
}

VtValue roleValue(const UsdPrim& settings, const RenderSettingField& field) {
    if (!settings || field.role.empty()) return {};
    const UsdAttribute attr = settings.GetAttribute(TfToken(roles::attribute(field.role)));
    VtValue value;
    if (!attr || !attr.HasAuthoredValue() || !attr.Get(&value)) return {};
    return fromRoleUnits(value, field);
}

VtValue fieldOrRoleValue(const UsdPrim& settings, const RenderSettingField& field) {
    VtValue value = fieldValue(settings, field);
    return value.IsEmpty() ? roleValue(settings, field) : value;
}

bool setRoleValue(const UsdPrim& settings, const RenderSettingField& field, const VtValue& value) {
    if (field.role.empty()) return true;
    if (!settings) return false;
    const TfToken name(roles::attribute(field.role));
    if (value.IsEmpty()) {
        if (settings.GetAttribute(name)) UsdPrim(settings).RemoveProperty(name);
        return true;
    }
    const std::optional<double> number = asNumber(value);
    if (!number) return false;
    UsdAttribute attr = settings.GetAttribute(name);
    const SdfValueTypeName type = attr ? attr.GetTypeName() : roleValueType(field.role);
    const VtValue converted = numberAs(*number * roleScale(field), type.GetDefaultValue());
    if (converted.IsEmpty()) return false;
    if (!attr) attr = settings.CreateAttribute(name, type, /*custom=*/true);
    return attr && attr.Set(converted);
}

bool setJobOption(const UsdPrim& settings, const char* attribute, const VtValue& value) {
    if (!settings) return false;
    const TfToken name(attribute);
    if (value.IsEmpty()) {
        if (settings.GetAttribute(name)) UsdPrim(settings).RemoveProperty(name);
        return true;
    }
    SdfValueTypeName type;
    VtValue converted = value;
    const std::string key(attribute);
    if (key == jobattr::renderer || key == jobattr::output) {
        type = SdfValueTypeNames->String;
    } else if (key == jobattr::format || key == displayattr::shading || key == displayattr::complexity) {
        type = SdfValueTypeNames->Token;
    } else if (key == displayattr::colorView) {
        type = SdfValueTypeNames->String;
    } else if (key.rfind("usdcc:render:display:", 0) == 0) {
        type = SdfValueTypeNames->Bool;
    } else if (key == jobattr::tiles) {
        type = SdfValueTypeNames->Int2;
    } else {
        type = SdfValueTypeNames->Double;
    }
    UsdAttribute attr = settings.GetAttribute(name);
    if (attr) type = attr.GetTypeName();
    converted = castLike(value, type.GetDefaultValue());
    if (converted.IsEmpty()) return false;
    if (!attr) attr = settings.CreateAttribute(name, type, /*custom=*/true);
    return attr && attr.Set(converted);
}

namespace {

// RenderDisplay's on/off options: its JSON name, the field, the override, the attribute.
struct DisplaySwitch {
    const char* name;
    bool RenderDisplay::* field;
    std::optional<bool> RenderDisplayOverrides::* override;
    const char* attribute;
};
constexpr DisplaySwitch kDisplaySwitches[] = {
    {"sceneMaterials", &RenderDisplay::sceneMaterials, &RenderDisplayOverrides::sceneMaterials, displayattr::sceneMaterials},
    {"cullBackfaces", &RenderDisplay::cullBackfaces, &RenderDisplayOverrides::cullBackfaces, displayattr::cullBackfaces},
    {"sceneLights", &RenderDisplay::sceneLights, &RenderDisplayOverrides::sceneLights, displayattr::sceneLights},
    {"cameraLight", &RenderDisplay::cameraLight, &RenderDisplayOverrides::cameraLight, displayattr::cameraLight},
    {"domeLight", &RenderDisplay::domeLight, &RenderDisplayOverrides::domeLight, displayattr::domeLight},
    {"domeLightTextures", &RenderDisplay::domeLightTextures, &RenderDisplayOverrides::domeLightTextures,
     displayattr::domeLightTextures},
};

bool knownShading(const std::string& s) {
    return s == "smooth" || s == "flat" || s == "wireframeOnShaded" || s == "wireframe" || s == "hiddenLine";
}
bool knownComplexity(const std::string& s) { return s == "low" || s == "medium" || s == "high" || s == "veryHigh"; }

}  // namespace

RenderDisplay RenderDisplayOverrides::applyTo(RenderDisplay base) const {
    if (shading) base.shading = *shading;
    if (complexity) base.complexity = *complexity;
    for (const DisplaySwitch& s : kDisplaySwitches) {
        if (const auto& value = this->*s.override) base.*s.field = *value;
    }
    if (colorView) base.colorView = *colorView;
    if (purposes) {
        const auto has = [this](const TfToken& p) { return std::find(purposes->begin(), purposes->end(), p) != purposes->end(); };
        base.showGuides = has(UsdGeomTokens->guide);
        base.showProxy = has(UsdGeomTokens->proxy);
        base.showRender = has(UsdGeomTokens->render);
    }
    return base;
}

RenderDisplayOverrides readDisplayOverrides(const UsdPrim& settings) {
    RenderDisplayOverrides o;
    if (!settings) return o;
    if (auto v = authored<TfToken>(settings, displayattr::shading); v && knownShading(v->GetString())) o.shading = v->GetString();
    if (auto v = authored<TfToken>(settings, displayattr::complexity); v && knownComplexity(v->GetString())) {
        o.complexity = v->GetString();
    }
    for (const DisplaySwitch& s : kDisplaySwitches) o.*s.override = authored<bool>(settings, s.attribute);
    o.colorView = authored<std::string>(settings, displayattr::colorView);
    const UsdRenderSettings prim(settings);
    VtArray<TfToken> purposes;
    if (prim && prim.GetIncludedPurposesAttr().HasAuthoredValue() && prim.GetIncludedPurposesAttr().Get(&purposes)) {
        o.purposes = std::vector<TfToken>(purposes.begin(), purposes.end());
    }
    return o;
}

std::vector<std::pair<const char*, VtValue>> displayValues(const RenderDisplayOverrides& display) {
    const auto text = [](const std::optional<std::string>& value) { return value ? VtValue(*value) : VtValue(); };
    std::vector<std::pair<const char*, VtValue>> values{{displayattr::shading, text(display.shading)},
                                                        {displayattr::complexity, text(display.complexity)}};
    for (const DisplaySwitch& s : kDisplaySwitches) {
        const std::optional<bool>& on = display.*s.override;
        values.emplace_back(s.attribute, on ? VtValue(*on) : VtValue());
    }
    values.emplace_back(displayattr::colorView, text(display.colorView));
    return values;
}

std::vector<TfToken> displayPurposes(const RenderDisplay& display) {
    std::vector<TfToken> purposes{UsdGeomTokens->default_};
    if (display.showGuides) purposes.push_back(UsdGeomTokens->guide);
    if (display.showProxy) purposes.push_back(UsdGeomTokens->proxy);
    if (display.showRender) purposes.push_back(UsdGeomTokens->render);
    return purposes;
}

QJsonObject displayToJson(const RenderDisplay& display) {
    const RenderDisplay defaults;
    QJsonObject json;
    if (display.shading != defaults.shading) json["shading"] = QString::fromStdString(display.shading);
    if (display.complexity != defaults.complexity) json["complexity"] = QString::fromStdString(display.complexity);
    for (const DisplaySwitch& s : kDisplaySwitches) {
        if (display.*s.field != defaults.*s.field) json[QLatin1String(s.name)] = display.*s.field;
    }
    if (display.showGuides != defaults.showGuides) json["showGuides"] = display.showGuides;
    if (display.showProxy != defaults.showProxy) json["showProxy"] = display.showProxy;
    if (display.showRender != defaults.showRender) json["showRender"] = display.showRender;
    if (!display.colorView.empty()) json["colorView"] = QString::fromStdString(display.colorView);
    return json;
}

RenderDisplay displayFromJson(const QJsonObject& json) {
    RenderDisplay display;
    const std::string shading = json["shading"].toString().toStdString();
    if (knownShading(shading)) display.shading = shading;
    const std::string complexity = json["complexity"].toString().toStdString();
    if (knownComplexity(complexity)) display.complexity = complexity;
    for (const DisplaySwitch& s : kDisplaySwitches) display.*s.field = json[QLatin1String(s.name)].toBool(display.*s.field);
    display.showGuides = json["showGuides"].toBool(display.showGuides);
    display.showProxy = json["showProxy"].toBool(display.showProxy);
    display.showRender = json["showRender"].toBool(display.showRender);
    display.colorView = json["colorView"].toString().toStdString();
    return display;
}

SdfPath createRenderSettings(const UsdStagePtr& stage) {
    if (!stage) return {};
    const SdfPath root("/Render");
    if (!stage->GetPrimAtPath(root)) UsdGeomScope::Define(stage, root);
    SdfPath path = root.AppendChild(TfToken("Settings"));
    for (int i = 2; stage->GetPrimAtPath(path); ++i) path = root.AppendChild(TfToken("Settings" + std::to_string(i)));
    UsdRenderSettings settings = UsdRenderSettings::Define(stage, path);
    if (!settings) return {};

    const SdfPath products = root.AppendChild(TfToken("Products"));
    if (!stage->GetPrimAtPath(products)) UsdGeomScope::Define(stage, products);
    SdfPath productPath = products.AppendChild(TfToken("Main"));
    for (int i = 2; stage->GetPrimAtPath(productPath); ++i) {
        productPath = products.AppendChild(TfToken("Main" + std::to_string(i)));
    }
    UsdRenderProduct product = UsdRenderProduct::Define(stage, productPath);
    UsdRenderVar color = UsdRenderVar::Define(stage, productPath.AppendChild(TfToken("color")));
    color.CreateSourceNameAttr().Set(std::string("color"));
    color.CreateDataTypeAttr().Set(SdfValueTypeNames->Color4f.GetAsToken());
    product.CreateOrderedVarsRel().SetTargets({color.GetPath()});
    settings.CreateProductsRel().SetTargets({product.GetPath()});

    const auto& app = usdcc::core::Settings::instance();
    settings.CreateResolutionAttr().Set(GfVec2i(app.get<int>("FinalRender/width", 1920), app.get<int>("FinalRender/height", 1080)));
    for (const UsdPrim& prim : stage->Traverse()) {
        if (prim.IsA<UsdGeomCamera>()) {
            settings.CreateCameraRel().SetTargets({prim.GetPath()});
            break;
        }
    }
    std::string named;
    if (!stage->GetMetadata(UsdRenderTokens->renderSettingsPrimPath, &named) || named.empty() ||
        !SdfPath::IsValidPathString(named) || !UsdRenderSettings(stage->GetPrimAtPath(SdfPath(named)))) {
        // Stage metadata is read from the session layer, then the root layer: the session
        // layer's when it's the edit target (usdcc_node's overrides, which never reach the file).
        const SdfLayerHandle target = stage->GetEditTarget().GetLayer();
        const SdfLayerHandle layer = target == stage->GetSessionLayer() ? target : stage->GetRootLayer();
        layer->SetField(SdfPath::AbsoluteRootPath(), UsdRenderTokens->renderSettingsPrimPath, VtValue(path.GetString()));
    }
    return path;
}

}  // namespace usdcc::render
