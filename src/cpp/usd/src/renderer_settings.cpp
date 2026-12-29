#include "usdcc/usd/renderer_settings.h"

#include "usdcc/core/log.h"
#include "usdcc/core/utf8_path.h"
#include "usdcc/core/version.h"
#include "usdcc/usd/exclusive_renderers.h"
#include "usdcc/usd/renderer_hints.h"

#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/type.h>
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
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {
constexpr auto kCategory = "Renderers";
constexpr auto kKeyPrefix = "Renderers/";

// What a delegate made for the purpose says about itself: its settings and its AOVs.
struct DelegateInfo {
    std::vector<RendererSettingInfo> settings;
    std::vector<RendererSettingGroup> groups;  // of a delegate with hints, once laid out
    bool hinted = false;                       // laid out by hints: `listed` is what it was before
    std::vector<RendererSettingInfo> listed;
    std::vector<TfToken> aovs;
    std::vector<TfToken> finalAovs;  // those and more (rendererFinalAovs())
};

// Nothing for an unknown plugin, or one whose delegate can't be made.
std::optional<DelegateInfo> readDelegate(const TfToken& pluginId) {
    DelegateInfo info;
    std::vector<RendererSettingInfo>& settings = info.settings;
    // From the plugin itself, as renderDelegateShading() does: the registry's own
    // CreateRenderDelegate() first asks whether the plugin can render here, which takes
    // a GPU, and a list doesn't.
    HdRendererPluginHandle plugin = HdRendererPluginRegistry::GetInstance().GetOrCreateRendererPlugin(pluginId);
    if (!plugin) return std::nullopt;
    const auto started = std::chrono::steady_clock::now();
    HdRenderDelegate* delegate = plugin->CreateRenderDelegate();
    if (!delegate) return std::nullopt;
    info.aovs = delegateAovs(*delegate);
    info.finalAovs = info.aovs;
    if (!info.aovs.empty()) {
        // A Cryptomatte layer is asked for by its first rank (docs/done/FINAL_RENDER.md §4.3).
        for (const auto& [name, probe] : {std::pair("cameraDepth", "cameraDepth"), std::pair("albedo", "albedo"),
                                          std::pair("cryptoObject", "cryptoObject00"),
                                          std::pair("cryptoMaterial", "cryptoMaterial00"),
                                          std::pair("cryptoAsset", "cryptoAsset00")}) {
            if (delegate->GetDefaultAovDescriptor(TfToken(probe)).format != HdFormatInvalid) info.finalAovs.emplace_back(name);
        }
    }
    for (const HdRenderSettingDescriptor& descriptor : delegate->GetRenderSettingDescriptors()) {
        if (isAppOwnedRendererSetting(descriptor.key) || isUnusedRendererSetting(pluginId, descriptor.key)) continue;
        const std::optional<core::SettingType> type = rendererSettingType(descriptor.defaultValue);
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

// What rendererSettings() hands out: a delegate's list as its hints lay it out. What is
// kept between runs is the list as the delegate gave it, so hints can change without it.
std::map<TfToken, DelegateInfo>& delegateInfoCache() {
    static std::map<TfToken, DelegateInfo> cache;
    return cache;
}

DelegateInfo laidOut(const TfToken& pluginId, DelegateInfo info) {
    if (const RendererHints* hints = rendererHints(pluginId)) {
        info.hinted = true;
        // The options of the hints' schema, for a delegate that listed something: one that
        // couldn't be made has nothing to set them on. Not those it lists itself.
        if (!info.settings.empty()) {
            for (RendererSettingInfo& option : rendererSchemaOptions(*hints)) {
                const bool listed = std::any_of(info.settings.begin(), info.settings.end(),
                                                [&option](const RendererSettingInfo& setting) { return setting.key == option.key; });
                if (!listed) info.settings.push_back(std::move(option));
            }
        }
        // Without the hints: the same list, in no group.
        info.listed = info.settings;
        for (RendererSettingInfo& setting : info.listed) setting.group.clear();
        info.settings = applyRendererHints(*hints, std::move(info.settings), &info.groups);
    }
    return info;
}

// Puts the settings defined in Settings > Renderers under the headings, and in the order,
// that rendererSettings() has them in now.
void regroupDefinedSettings();

// --- What earlier runs read (docs/done/VIEWPORT_DISPLAY.md §7) -----------------------

constexpr int kStoreFormat = 2;

// What a delegate listed, and what it was read under (stampOf()).
struct StoredInfo {
    std::string stamp;
    bool failed = false;  // the delegate couldn't be made, and listed nothing
    DelegateInfo info;
};

struct Store {
    std::string file;  // nothing is kept between runs while it's empty
    bool loaded = false;
    std::map<std::string, StoredInfo> renderers;  // by plugin id
    std::set<std::string> runtimes;               // noteRendererRuntime()'s lines
};

Store& store() {
    static Store instance;
    return instance;
}

// What a stored list of `pluginId` holds for: this usdcc, the plugin's library as it is on
// disk, and the renderers the packs found. Empty for a plugin without a library to tell by,
// whose list is never stored.
std::string stampOf(const TfToken& pluginId) {
    const TfType type = PlugRegistry::FindDerivedTypeByName<HdRendererPlugin>(pluginId.GetString());
    if (type.IsUnknown()) return {};
    const PlugPluginPtr plugin = PlugRegistry::GetInstance().GetPluginForType(type);
    if (!plugin) return {};
    const std::filesystem::path library = core::utf8Path(plugin->GetPath());
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(library, error);
    if (error) return {};
    const std::filesystem::file_time_type changed = std::filesystem::last_write_time(library, error);
    if (error) return {};
    // The clock's own count is wider than a long long where the clock counts in a 128-bit number.
    const long long written = std::chrono::duration_cast<std::chrono::microseconds>(changed.time_since_epoch()).count();
    std::string stamp = std::string("usdcc ") + core::version() + " | " + plugin->GetPath() + " | " + std::to_string(size) +
                        " bytes | " + std::to_string(written);
    for (const std::string& runtime : store().runtimes) stamp += " | " + runtime;
    return stamp;
}

// A default with the delegate's type beside it, as JSON has one kind of number. False for
// what JSON can't hold: a number that isn't finite.
bool writeDefault(const VtValue& value, JsObject* setting) {
    JsObject& out = *setting;
    const auto put = [&out](const char* type, JsValue stored) {
        out["type"] = JsValue(type);
        out["default"] = std::move(stored);
        return true;
    };
    if (value.IsHolding<bool>()) return put("bool", JsValue(value.UncheckedGet<bool>()));
    if (value.IsHolding<int>()) return put("int", JsValue(value.UncheckedGet<int>()));
    if (value.IsHolding<unsigned int>()) return put("uint", JsValue(std::uint64_t{value.UncheckedGet<unsigned int>()}));
    if (value.IsHolding<float>()) {
        const float number = value.UncheckedGet<float>();
        return std::isfinite(number) && put("float", JsValue(double{number}));
    }
    if (value.IsHolding<double>()) {
        const double number = value.UncheckedGet<double>();
        return std::isfinite(number) && put("double", JsValue(number));
    }
    if (value.IsHolding<std::string>()) return put("string", JsValue(value.UncheckedGet<std::string>()));
    if (value.IsHolding<TfToken>()) return put("token", JsValue(value.UncheckedGet<TfToken>().GetString()));
    if (value.IsHolding<SdfAssetPath>()) {
        const SdfAssetPath& asset = value.UncheckedGet<SdfAssetPath>();
        if (!asset.GetResolvedPath().empty()) out["resolved"] = JsValue(asset.GetResolvedPath());
        return put("asset", JsValue(asset.GetAssetPath()));
    }
    return false;
}

const JsValue* member(const JsObject& object, const char* key) {
    const auto found = object.find(key);
    return found == object.end() ? nullptr : &found->second;
}

std::optional<std::string> stringIn(const JsObject& object, const char* key) {
    const JsValue* value = member(object, key);
    if (!value || !value->IsString()) return std::nullopt;
    return value->GetString();
}

// The default writeDefault() wrote; nothing if the two don't fit.
std::optional<VtValue> readDefault(const JsObject& setting) {
    const std::optional<std::string> type = stringIn(setting, "type");
    const JsValue* stored = member(setting, "default");
    if (!type || !stored) return std::nullopt;
    if (*type == "bool") return stored->IsBool() ? std::optional(VtValue(stored->GetBool())) : std::nullopt;
    if (*type == "int" || *type == "uint") {
        if (!stored->IsInt()) return std::nullopt;
        // Either way round: which of the two a small number is held as is the parser's choice.
        if (stored->IsUInt64() && stored->GetUInt64() > std::uint64_t{std::numeric_limits<unsigned int>::max()}) return std::nullopt;
        const std::int64_t number = stored->IsUInt64() ? static_cast<std::int64_t>(stored->GetUInt64()) : stored->GetInt64();
        if (*type == "uint") {
            if (number < 0 || number > std::int64_t{std::numeric_limits<unsigned int>::max()}) return std::nullopt;
            return VtValue(static_cast<unsigned int>(number));
        }
        if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) return std::nullopt;
        return VtValue(static_cast<int>(number));
    }
    if (*type == "float" || *type == "double") {
        // A whole number comes back as an int.
        double number = 0.0;
        if (stored->IsReal()) {
            number = stored->GetReal();
        } else if (stored->IsInt()) {
            number = stored->IsUInt64() ? static_cast<double>(stored->GetUInt64()) : static_cast<double>(stored->GetInt64());
        } else {
            return std::nullopt;
        }
        return *type == "float" ? VtValue(static_cast<float>(number)) : VtValue(number);
    }
    if (!stored->IsString()) return std::nullopt;
    if (*type == "string") return VtValue(stored->GetString());
    if (*type == "token") return VtValue(TfToken(stored->GetString()));
    if (*type == "asset") {
        const std::optional<std::string> resolved = stringIn(setting, "resolved");
        return VtValue(resolved ? SdfAssetPath(stored->GetString(), *resolved) : SdfAssetPath(stored->GetString()));
    }
    return std::nullopt;
}

// Nothing if one of its defaults can't be written.
std::optional<JsObject> toJson(const StoredInfo& stored) {
    if (stored.failed) return JsObject{{"stamp", JsValue(stored.stamp)}, {"failed", JsValue(true)}};
    JsArray settings;
    for (const RendererSettingInfo& setting : stored.info.settings) {
        JsObject object;
        object["key"] = JsValue(setting.key.GetString());
        object["label"] = JsValue(setting.label);
        if (!writeDefault(setting.defaultValue, &object)) return std::nullopt;
        settings.emplace_back(std::move(object));
    }
    JsArray aovs;
    for (const TfToken& aov : stored.info.aovs) aovs.emplace_back(aov.GetString());
    JsArray finalAovs;
    for (const TfToken& aov : stored.info.finalAovs) finalAovs.emplace_back(aov.GetString());
    JsObject object;
    object["stamp"] = JsValue(stored.stamp);
    object["settings"] = JsValue(std::move(settings));
    object["aovs"] = JsValue(std::move(aovs));
    object["finalAovs"] = JsValue(std::move(finalAovs));
    return object;
}

// Nothing if any of it isn't what toJson() writes: a list is whole or not used.
std::optional<StoredInfo> fromJson(const JsValue& value) {
    if (!value.IsObject()) return std::nullopt;
    const JsObject& object = value.GetJsObject();
    const std::optional<std::string> stamp = stringIn(object, "stamp");
    if (!stamp || stamp->empty()) return std::nullopt;
    StoredInfo stored;
    stored.stamp = *stamp;
    if (const JsValue* failed = member(object, "failed")) {
        if (!failed->IsBool() || !failed->GetBool()) return std::nullopt;
        stored.failed = true;
        return stored;
    }
    const JsValue* settings = member(object, "settings");
    const JsValue* aovs = member(object, "aovs");
    const JsValue* finalAovs = member(object, "finalAovs");
    if (!settings || !settings->IsArray() || !aovs || !aovs->IsArray() || !finalAovs || !finalAovs->IsArray()) {
        return std::nullopt;
    }
    for (const JsValue& each : settings->GetJsArray()) {
        if (!each.IsObject()) return std::nullopt;
        const JsObject& setting = each.GetJsObject();
        const std::optional<std::string> key = stringIn(setting, "key");
        const std::optional<std::string> label = stringIn(setting, "label");
        const std::optional<VtValue> defaultValue = readDefault(setting);
        if (!key || key->empty() || !label || !defaultValue) return std::nullopt;
        const std::optional<core::SettingType> type = rendererSettingType(*defaultValue);
        if (!type) return std::nullopt;
        stored.info.settings.push_back({TfToken(*key), *label, *type, *defaultValue});
    }
    for (const auto& [from, to] : {std::pair(aovs, &stored.info.aovs), std::pair(finalAovs, &stored.info.finalAovs)}) {
        for (const JsValue& aov : from->GetJsArray()) {
            if (!aov.IsString() || aov.GetString().empty()) return std::nullopt;
            to->emplace_back(aov.GetString());
        }
    }
    return stored;
}

void loadStore(Store& all) {
    if (all.loaded) return;
    all.loaded = true;
    if (all.file.empty()) return;
    std::ifstream input(core::utf8Path(all.file), std::ios::binary);
    if (!input) return;
    std::ostringstream text;
    text << input.rdbuf();
    if (text.str().empty()) return;  // JsParseString() would call that a coding error
    JsParseError problem;
    const JsValue root = JsParseString(text.str(), &problem);
    const JsValue* format = root.IsObject() ? member(root.GetJsObject(), "format") : nullptr;
    const JsValue* renderers = root.IsObject() ? member(root.GetJsObject(), "renderers") : nullptr;
    if (!format || !format->IsInt() || format->GetInt() != kStoreFormat || !renderers || !renderers->IsObject()) {
        USDCC_LOG_DEBUG("usdcc.viewport", "{} isn't a list of renderer settings this usdcc reads: not used", all.file);
        return;
    }
    for (const auto& [pluginId, value] : renderers->GetJsObject()) {
        if (std::optional<StoredInfo> stored = fromJson(value)) all.renderers.emplace(pluginId, std::move(*stored));
    }
}

// Through a file beside it, so that another usdcc never reads half of one.
void saveStore(const Store& all) {
    JsObject renderers;
    for (const auto& [pluginId, stored] : all.renderers) {
        if (std::optional<JsObject> object = toJson(stored)) renderers[pluginId] = JsValue(std::move(*object));
    }
    JsObject root;
    root["format"] = JsValue(kStoreFormat);
    root["renderers"] = JsValue(std::move(renderers));
    const std::filesystem::path file = core::utf8Path(all.file);
    std::filesystem::path partial = file;
    partial += ".part";
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    {
        std::ofstream output(partial, std::ios::binary | std::ios::trunc);
        JsWriter writer(output, JsWriter::Style::Pretty);
        JsWriteValue(&writer, JsValue(std::move(root)));
        output.flush();
        if (!output) error = std::make_error_code(std::errc::io_error);
    }
    if (!error) std::filesystem::rename(partial, file, error);
    if (error) {
        USDCC_LOG_DEBUG("usdcc.viewport", "Renderer settings not kept in {}: {}", all.file, error.message());
        std::filesystem::remove(partial, error);
    }
}

// What is kept of `pluginId`, if it still holds. Null if nothing is, or it doesn't.
const StoredInfo* storedInfo(const TfToken& pluginId) {
    Store& all = store();
    if (all.file.empty()) return nullptr;
    loadStore(all);
    const auto found = all.renderers.find(pluginId.GetString());
    if (found == all.renderers.end() || found->second.stamp != stampOf(pluginId)) return nullptr;
    return &found->second;
}

// Whether an earlier run couldn't make `pluginId`'s delegate, with nothing different since.
bool failedBefore(const TfToken& pluginId) {
    const StoredInfo* stored = storedInfo(pluginId);
    return stored && stored->failed;
}

// Keeps what `pluginId`'s delegate listed, or with null that it couldn't be made.
void keepInfo(const TfToken& pluginId, const DelegateInfo* info) {
    Store& all = store();
    if (all.file.empty()) return;
    std::string stamp = stampOf(pluginId);
    if (stamp.empty()) return;
    loadStore(all);
    all.renderers[pluginId.GetString()] = {std::move(stamp), !info, info ? *info : DelegateInfo()};
    saveStore(all);
}

// What is known of `pluginId` without making a delegate: read by this process, or by an
// earlier run. Null if neither.
const DelegateInfo* knownInfo(const TfToken& pluginId) {
    std::map<TfToken, DelegateInfo>& cache = delegateInfoCache();
    if (const auto found = cache.find(pluginId); found != cache.end()) return &found->second;
    // Not a delegate that couldn't be made: asking for its list tries again.
    const StoredInfo* stored = storedInfo(pluginId);
    if (!stored || stored->failed) return nullptr;
    USDCC_LOG_DEBUG("usdcc.viewport", "{} settings and {} AOVs of {} from {}", stored->info.settings.size(),
                    stored->info.aovs.size(), pluginId.GetString(), store().file);
    return &cache.emplace(pluginId, laidOut(pluginId, stored->info)).first->second;
}

// The delegates whose settings are defined. Settings::instance() lasts as long as the
// process, and so do its definitions.
std::set<TfToken>& definedRenderers() {
    static std::set<TfToken> defined;
    return defined;
}

// Whether what a delegate says about itself can't be had now: not known, and one of its
// renderer is in use, which a delegate made to ask would end (exclusive_renderers.h).
bool unreadable(const TfToken& pluginId) { return !knownInfo(pluginId) && exclusiveRendererInUse(pluginId); }

const DelegateInfo& delegateInfo(const TfToken& pluginId) {
    if (const DelegateInfo* known = knownInfo(pluginId)) return *known;
    if (exclusiveRendererInUse(pluginId)) {
        // Nothing, and not kept: read once the one in use is gone.
        USDCC_LOG_DEBUG("usdcc.viewport", "Settings and AOVs of {} not read: one of its renderer is in use",
                        pluginId.GetString());
        static const DelegateInfo none;
        return none;
    }
    std::optional<DelegateInfo> read = readDelegate(pluginId);
    keepInfo(pluginId, read ? &*read : nullptr);
    return delegateInfoCache().emplace(pluginId, read ? laidOut(pluginId, std::move(*read)) : DelegateInfo()).first->second;
}
}  // namespace

void setRendererSettingsFile(const std::string& file) {
    Store& all = store();
    all.file = file;
    all.loaded = false;
    all.renderers.clear();
    delegateInfoCache().clear();
    definedRenderers().clear();
}

void noteRendererRuntime(const std::string& line) {
    if (!line.empty()) store().runtimes.insert(line);
}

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

const std::vector<RendererSettingInfo>& rendererSettings(const TfToken& pluginId) {
    const DelegateInfo& info = delegateInfo(pluginId);
    return info.hinted && !rendererSettingsGrouped() ? info.listed : info.settings;
}

const std::vector<RendererSettingGroup>& rendererSettingGroups(const TfToken& pluginId) {
    static const std::vector<RendererSettingGroup> none;
    return rendererSettingsGrouped() ? delegateInfo(pluginId).groups : none;
}

bool hasRendererSettingGroups(const TfToken& pluginId) { return !delegateInfo(pluginId).groups.empty(); }

std::optional<VtValue> rendererOptionDefault(const TfToken& pluginId, const TfToken& key) {
    // What is known without making a delegate: a delegate being handed its settings has
    // been asked for them.
    const DelegateInfo* known = knownInfo(pluginId);
    if (!known) return std::nullopt;
    for (const RendererSettingInfo& setting : known->settings) {
        if (setting.option && setting.key == key) return setting.defaultValue;
    }
    return std::nullopt;
}

void forgetRendererSettingLists() {
    delegateInfoCache().clear();
    regroupDefinedSettings();
}

const std::vector<TfToken>& rendererAovs(const TfToken& pluginId) { return delegateInfo(pluginId).aovs; }

const std::vector<TfToken>& rendererFinalAovs(const TfToken& pluginId) { return delegateInfo(pluginId).finalAovs; }

std::vector<TfToken> delegateAovs(const HdRenderDelegate& delegate) {
    // As UsdImagingGLEngine::GetRendererAovs() has them: color, and those of its candidates the
    // delegate has a format for. Only a delegate with render buffers has any.
    std::vector<TfToken> aovs;
    const TfTokenVector bprims = delegate.GetSupportedBprimTypes();
    if (std::find(bprims.begin(), bprims.end(), HdPrimTypeTokens->renderBuffer) == bprims.end()) return aovs;
    aovs.push_back(HdAovTokens->color);
    for (const TfToken& aov : {HdAovTokens->primId, HdAovTokens->depth, HdAovTokens->normal, HdAovTokens->Neye,
                               HdAovTokensMakePrimvar(TfToken("st"))}) {
        if (delegate.GetDefaultAovDescriptor(aov).format != HdFormatInvalid) aovs.push_back(aov);
    }
    return aovs;
}

std::string rendererSettingKey(const TfToken& pluginId, const TfToken& key) {
    return kKeyPrefix + pluginId.GetString() + "/" + key.GetString();
}

bool isRendererSettingKey(const std::string& settingsKey) { return settingsKey.starts_with(kKeyPrefix); }

std::string rendererSettingsGroupTitle(const std::string& renderer, const std::string& group) {
    std::string title = renderer;
    std::size_t from = 0;
    while (!group.empty() && from <= group.size()) {
        const std::size_t colon = std::min(group.find(':', from), group.size());
        title += " / " + group.substr(from, colon - from);
        from = colon + 1;
    }
    return title;
}

namespace {
// What Settings > Renderers has for `setting` of the delegate called `renderer`; nothing
// for a default it can't hold.
std::optional<core::SettingDefinition> settingDefinition(const TfToken& pluginId, const std::string& renderer,
                                                         const RendererSettingInfo& setting) {
    const std::optional<core::SettingValue> defaultValue = toSettingValue(setting.defaultValue);
    if (!defaultValue) return std::nullopt;
    return core::SettingDefinition{
        .key = rendererSettingKey(pluginId, setting.key),
        .category = kCategory,
        .group = rendererSettingsGroupTitle(renderer, setting.group),
        .label = setting.label,
        .description = (setting.help.empty() ? std::string() : setting.help + "\n") + "The " + renderer +
                       " render delegate's \"" + setting.key.GetString() +
                       "\". A viewport can override it (the Viewport Renderer panel).",
        .type = setting.type,
        .defaultValue = *defaultValue,
        .minimum = setting.hasRange ? setting.minimum : 0.0,
        .maximum = setting.hasRange ? setting.maximum : 0.0,
        .choices = setting.choices,
        .hidden = setting.hidden,
    };
}

void regroupDefinedSettings() {
    core::Settings& registry = core::Settings::instance();
    for (const TfToken& pluginId : definedRenderers()) {
        HfPluginDesc plugin;
        if (unreadable(pluginId) || !HdRendererPluginRegistry::GetInstance().GetPluginDesc(pluginId, &plugin)) continue;
        std::vector<std::string> keys;
        std::vector<core::SettingDefinition> changed;
        for (const RendererSettingInfo& setting : rendererSettings(pluginId)) {
            std::optional<core::SettingDefinition> wanted = settingDefinition(pluginId, plugin.displayName, setting);
            if (!wanted) continue;
            keys.push_back(wanted->key);
            const core::SettingDefinition* defined = registry.definition(wanted->key);
            if (!defined || defined->group != wanted->group || defined->label != wanted->label ||
                defined->description != wanted->description || defined->hidden != wanted->hidden) {
                changed.push_back(std::move(*wanted));
            }
        }
        // The order first, which says nothing: defining says that the page changed.
        registry.reorder(keys);
        for (core::SettingDefinition& definition : changed) registry.define(std::move(definition));
    }
}
}  // namespace

void defineRendererSettingsGrouping(core::Settings& settings) {
    settings.define({
        .key = kRendererSettingsGroupedKey,
        .category = kCategory,
        .label = "Group settings",
        .description = "Shows a renderer's settings in groups where usdcc knows them, as the renderer's own "
                       "interface has them (Cycles: Blender's Render properties). Off: every renderer's settings as "
                       "it lists them. For this page, the Viewport Renderer panel and the Render Settings panel's "
                       "Renderer tab, which have the same switch.",
        .type = core::SettingType::Bool,
        .defaultValue = true,
    });
    if (&settings != &core::Settings::instance()) return;
    static const core::Signal<const std::string&>::Connection connection = settings.changed.connect([](const std::string& key) {
        if (key == kRendererSettingsGroupedKey) regroupDefinedSettings();
    });
}

bool rendererSettingsGrouped() {
    // Read where it is kept, not from a copy a listener keeps: whoever else listens for the
    // change may be told before that listener, and asks here.
    static const bool defined = (defineRendererSettingsGrouping(core::Settings::instance()), true);
    (void)defined;
    return core::Settings::instance().get<bool>(kRendererSettingsGroupedKey, true);
}

void setRendererSettingsGrouped(bool grouped) {
    rendererSettingsGrouped();  // defined
    core::Settings::instance().setValue(kRendererSettingsGroupedKey, grouped);
}

void defineRendererSettings(const TfToken& pluginId) {
    core::Settings& registry = core::Settings::instance();
    // Defined later, when they can be read.
    if (pluginId.IsEmpty() || unreadable(pluginId) || !definedRenderers().insert(pluginId).second) return;
    HfPluginDesc plugin;
    if (!HdRendererPluginRegistry::GetInstance().GetPluginDesc(pluginId, &plugin)) return;
    for (const RendererSettingInfo& setting : rendererSettings(pluginId)) {
        if (std::optional<core::SettingDefinition> definition = settingDefinition(pluginId, plugin.displayName, setting)) {
            registry.define(std::move(*definition));
        }
    }
}

void defineRendererSettings() {
    HfPluginDescVector plugins;
    HdRendererPluginRegistry::GetInstance().GetPluginDescs(&plugins);
    for (const HfPluginDesc& plugin : plugins) {
        const TfToken pluginId(plugin.id);
        // Not asked again for a list nobody waits for: what uses the renderer asks.
        if (failedBefore(pluginId)) {
            USDCC_LOG_DEBUG("usdcc.viewport", "Settings of {} not read: its delegate couldn't be made before ({})",
                            pluginId.GetString(), store().file);
            continue;
        }
        defineRendererSettings(pluginId);
    }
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

RendererSettingValues rendererSettingValuesWith(const TfToken& pluginId, const RendererSettingValues& overrides) {
    RendererSettingValues values = rendererSettingDefaults(pluginId);
    for (const auto& [key, value] : overrides) {
        if (const auto found = values.find(key); found != values.end()) found->second = value;
    }
    return values;
}

std::optional<core::SettingType> rendererSettingType(const VtValue& value) {
    if (value.IsHolding<bool>()) return core::SettingType::Bool;
    if (value.IsHolding<int>() || value.IsHolding<unsigned int>()) return core::SettingType::Int;
    if (value.IsHolding<float>() || value.IsHolding<double>()) return core::SettingType::Float;
    if (value.IsHolding<std::string>() || value.IsHolding<TfToken>() || value.IsHolding<SdfAssetPath>()) {
        return core::SettingType::String;
    }
    return std::nullopt;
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
