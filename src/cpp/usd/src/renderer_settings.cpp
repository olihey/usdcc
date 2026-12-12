#include "usdcc/usd/renderer_settings.h"

#include "usdcc/core/log.h"
#include "usdcc/usd/exclusive_renderers.h"

#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/rendererPlugin.h>
#include <pxr/imaging/hd/rendererPluginHandle.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/types.h>
#include <pxr/usd/sdf/assetPath.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {
constexpr auto kCategory = "Renderers";
constexpr auto kKeyPrefix = "Renderers/";

std::optional<core::SettingType> settingType(const VtValue& value) {
    if (value.IsHolding<bool>()) return core::SettingType::Bool;
    if (value.IsHolding<int>() || value.IsHolding<unsigned int>()) return core::SettingType::Int;
    if (value.IsHolding<float>() || value.IsHolding<double>()) return core::SettingType::Float;
    if (value.IsHolding<std::string>() || value.IsHolding<TfToken>() || value.IsHolding<SdfAssetPath>()) {
        return core::SettingType::String;
    }
    return std::nullopt;
}

// What a delegate made for the purpose says about itself: its settings and its AOVs.
struct DelegateInfo {
    std::vector<RendererSettingInfo> settings;
    std::vector<TfToken> aovs;
};

DelegateInfo readDelegate(const TfToken& pluginId) {
    DelegateInfo info;
    std::vector<RendererSettingInfo>& settings = info.settings;
    // From the plugin itself, as renderDelegateShading() does: the registry's own
    // CreateRenderDelegate() first asks whether the plugin can render here, which takes
    // a GPU, and a list doesn't.
    HdRendererPluginHandle plugin = HdRendererPluginRegistry::GetInstance().GetOrCreateRendererPlugin(pluginId);
    if (!plugin) return info;
    const auto started = std::chrono::steady_clock::now();
    HdRenderDelegate* delegate = plugin->CreateRenderDelegate();
    if (!delegate) return info;
    // The AOVs as UsdImagingGLEngine::GetRendererAovs() has them, which is what a final
    // render keeps: color, and those of its candidates the delegate has a format for.
    // Only a delegate with render buffers has any.
    const TfTokenVector bprims = delegate->GetSupportedBprimTypes();
    if (std::find(bprims.begin(), bprims.end(), HdPrimTypeTokens->renderBuffer) != bprims.end()) {
        info.aovs.push_back(HdAovTokens->color);
        for (const TfToken& aov : {HdAovTokens->primId, HdAovTokens->depth, HdAovTokens->normal, HdAovTokens->Neye,
                                   HdAovTokensMakePrimvar(TfToken("st"))}) {
            if (delegate->GetDefaultAovDescriptor(aov).format != HdFormatInvalid) info.aovs.push_back(aov);
        }
    }
    for (const HdRenderSettingDescriptor& descriptor : delegate->GetRenderSettingDescriptors()) {
        if (isAppOwnedRendererSetting(descriptor.key) || isUnusedRendererSetting(pluginId, descriptor.key)) continue;
        const std::optional<core::SettingType> type = settingType(descriptor.defaultValue);
        if (!type) {
            USDCC_LOG_DEBUG("usdcc.viewport", "Renderer setting {} of {} is a {}: not shown", descriptor.key.GetString(),
                            pluginId.GetString(), descriptor.defaultValue.GetTypeName());
            continue;
        }
        settings.push_back({descriptor.key, descriptor.name.empty() ? descriptor.key.GetString() : descriptor.name, *type,
                            descriptor.defaultValue});
    }
    plugin->DeleteRenderDelegate(delegate);
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    USDCC_LOG_DEBUG("usdcc.viewport", "Read {} settings and {} AOVs of {} in {} ms", settings.size(), info.aovs.size(),
                    pluginId.GetString(), took.count());
    return info;
}

std::map<TfToken, DelegateInfo>& delegateInfoCache() {
    static std::map<TfToken, DelegateInfo> cache;
    return cache;
}

// Whether what a delegate says about itself can't be read now: not read yet, and one of its
// renderer is in use, which a delegate made to ask would end (exclusive_renderers.h).
bool unreadable(const TfToken& pluginId) {
    return !delegateInfoCache().contains(pluginId) && exclusiveRendererInUse(pluginId);
}

const DelegateInfo& delegateInfo(const TfToken& pluginId) {
    std::map<TfToken, DelegateInfo>& cache = delegateInfoCache();
    auto found = cache.find(pluginId);
    if (found != cache.end()) return found->second;
    if (unreadable(pluginId)) {
        // Nothing, and not kept: read once the one in use is gone.
        USDCC_LOG_DEBUG("usdcc.viewport", "Settings and AOVs of {} not read: one of its renderer is in use",
                        pluginId.GetString());
        static const DelegateInfo none;
        return none;
    }
    return cache.emplace(pluginId, readDelegate(pluginId)).first->second;
}
}  // namespace

bool isAppOwnedRendererSetting(const TfToken& key) { return key == HdRenderSettingsTokens->domeLightCameraVisibility; }

bool isUnusedRendererSetting(const TfToken& pluginId, const TfToken& key) {
    // The pack has no Arras coordinator for remote hosts, only the local session.
    static const std::set<std::pair<std::string, std::string>> unused = {
        {"HdMoonrayRendererPlugin", "useRemoteHosts"},
        {"HdMoonrayRendererPlugin", "remoteHosts"},
        {"HdMoonrayRendererPlugin", "maxConnectRetries"},
    };
    return unused.count({pluginId.GetString(), key.GetString()}) > 0;
}

const std::vector<RendererSettingInfo>& rendererSettings(const TfToken& pluginId) { return delegateInfo(pluginId).settings; }

const std::vector<TfToken>& rendererAovs(const TfToken& pluginId) { return delegateInfo(pluginId).aovs; }

std::string rendererSettingKey(const TfToken& pluginId, const TfToken& key) {
    return kKeyPrefix + pluginId.GetString() + "/" + key.GetString();
}

bool isRendererSettingKey(const std::string& settingsKey) { return settingsKey.starts_with(kKeyPrefix); }

void defineRendererSettings(const TfToken& pluginId) {
    core::Settings& registry = core::Settings::instance();
    // Settings::instance() lasts as long as the process, and so do its definitions.
    static std::set<TfToken> defined;
    // Defined later, when they can be read.
    if (pluginId.IsEmpty() || unreadable(pluginId) || !defined.insert(pluginId).second) return;
    HfPluginDesc plugin;
    if (!HdRendererPluginRegistry::GetInstance().GetPluginDesc(pluginId, &plugin)) return;
    for (const RendererSettingInfo& setting : rendererSettings(pluginId)) {
        const std::optional<core::SettingValue> defaultValue = toSettingValue(setting.defaultValue);
        if (!defaultValue) continue;
        registry.define({
            .key = rendererSettingKey(pluginId, setting.key),
            .category = kCategory,
            .group = plugin.displayName,
            .label = setting.label,
            .description = "The " + plugin.displayName + " render delegate's \"" + setting.key.GetString() +
                           "\". A viewport can override it (Renderer > Renderer Settings...).",
            .type = setting.type,
            .defaultValue = *defaultValue,
        });
    }
}

void defineRendererSettings() {
    HfPluginDescVector plugins;
    HdRendererPluginRegistry::GetInstance().GetPluginDescs(&plugins);
    for (const HfPluginDesc& plugin : plugins) defineRendererSettings(TfToken(plugin.id));
}

RendererSettingValues rendererSettingDefaults(const TfToken& pluginId) {
    defineRendererSettings(pluginId);
    const core::Settings& registry = core::Settings::instance();
    RendererSettingValues values;
    for (const RendererSettingInfo& setting : rendererSettings(pluginId)) {
        const std::string key = rendererSettingKey(pluginId, setting.key);
        std::optional<VtValue> value;
        if (registry.contains(key)) value = toRendererValue(registry.value(key), setting.defaultValue);
        values[setting.key] = value ? *value : setting.defaultValue;
    }
    return values;
}

std::optional<core::SettingValue> toSettingValue(const VtValue& value) {
    if (value.IsHolding<bool>()) return value.UncheckedGet<bool>();
    if (value.IsHolding<int>()) return value.UncheckedGet<int>();
    if (value.IsHolding<unsigned int>()) {
        const unsigned int number = value.UncheckedGet<unsigned int>();
        if (number > static_cast<unsigned int>(std::numeric_limits<int>::max())) return std::nullopt;
        return static_cast<int>(number);
    }
    if (value.IsHolding<float>()) return static_cast<double>(value.UncheckedGet<float>());
    if (value.IsHolding<double>()) return value.UncheckedGet<double>();
    if (value.IsHolding<std::string>()) return value.UncheckedGet<std::string>();
    if (value.IsHolding<TfToken>()) return value.UncheckedGet<TfToken>().GetString();
    if (value.IsHolding<SdfAssetPath>()) return value.UncheckedGet<SdfAssetPath>().GetAssetPath();
    return std::nullopt;
}

std::optional<VtValue> toRendererValue(const core::SettingValue& value, const VtValue& like) {
    // A whole number, from an int or a double without a fraction.
    const auto whole = [&value]() -> std::optional<long long> {
        if (const int* number = std::get_if<int>(&value)) return *number;
        if (const double* number = std::get_if<double>(&value); number && std::isfinite(*number) && std::trunc(*number) == *number) {
            return static_cast<long long>(*number);
        }
        return std::nullopt;
    };
    const auto real = [&value]() -> std::optional<double> {
        if (const double* number = std::get_if<double>(&value)) return *number;
        if (const int* number = std::get_if<int>(&value)) return *number;
        return std::nullopt;
    };
    const std::string* text = std::get_if<std::string>(&value);
    if (like.IsHolding<bool>()) {
        if (const bool* on = std::get_if<bool>(&value)) return VtValue(*on);
        return std::nullopt;
    }
    if (like.IsHolding<int>()) {
        const std::optional<long long> number = whole();
        if (!number || *number < std::numeric_limits<int>::min() || *number > std::numeric_limits<int>::max()) return std::nullopt;
        return VtValue(static_cast<int>(*number));
    }
    if (like.IsHolding<unsigned int>()) {
        const std::optional<long long> number = whole();
        if (!number || *number < 0 || *number > std::numeric_limits<unsigned int>::max()) return std::nullopt;
        return VtValue(static_cast<unsigned int>(*number));
    }
    if (like.IsHolding<float>()) {
        if (const std::optional<double> number = real()) return VtValue(static_cast<float>(*number));
        return std::nullopt;
    }
    if (like.IsHolding<double>()) {
        if (const std::optional<double> number = real()) return VtValue(*number);
        return std::nullopt;
    }
    if (!text) return std::nullopt;
    if (like.IsHolding<std::string>()) return VtValue(*text);
    if (like.IsHolding<TfToken>()) return VtValue(TfToken(*text));
    if (like.IsHolding<SdfAssetPath>()) return VtValue(SdfAssetPath(*text));
    return std::nullopt;
}

}  // namespace usdcc::usd
