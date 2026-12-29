#pragma once

// A Hydra render delegate's own settings (docs/done/VIEWPORT_DISPLAY.md §7): what it lists
// (HdRenderDelegate::GetRenderSettingDescriptors()), their app-wide defaults in
// Settings > Renderers, and the values a viewport hands its engine.

#include "usdcc/core/settings.h"

#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
class HdRenderDelegate;
PXR_NAMESPACE_CLOSE_SCOPE

namespace usdcc::usd {

// One setting of a render delegate.
struct RendererSettingInfo {
    PXR_NS::TfToken key;           // what the delegate takes it by: "ambientOcclusionSamples"
    std::string label;             // what it calls it: "Max Bounces"
    core::SettingType type = core::SettingType::String;  // Bool, Int, Float, String or Choice
    PXR_NS::VtValue defaultValue;  // in the delegate's own type (int, float, TfToken, ...)
    // From the delegate's hints (renderer_hints.h); a delegate without hints has none of it.
    std::string group;  // "Light Paths:Max Bounces"; empty: no group
    std::string help;
    bool hasRange = false;
    double minimum = 0.0;
    double maximum = 0.0;
    std::vector<std::string> choices;  // Choice: what it can be
    // An option of the renderer that its delegate takes without listing it, from the schema
    // the hints name: "ri:hider:minsamples". The delegate is handed one only once it isn't
    // at its default, as it never asked for it, and a stage has it as the attribute of that
    // name.
    bool option = false;
    // Not for a user to set here, as its hints say: it has no row where settings are shown. It
    // keeps its value, and a script or a stage can set it.
    bool hidden = false;
};

// A group of a delegate's settings, as its hints name it.
struct RendererSettingGroup {
    std::string name;      // "Light Paths:Max Bounces": inside "Light Paths"
    bool expanded = true;  // false: shown folded until the user opens it
};

// What the values a viewport hands its engine are: by setting key.
using RendererSettingValues = std::map<PXR_NS::TfToken, PXR_NS::VtValue>;

// The settings `pluginId` ("HdEmbreeRendererPlugin") lists, in its order, or with hints
// (renderer_hints.h) group by group. Read from a delegate made for the purpose (no GPU or
// GL context needed) and kept for later calls, and for later runs with
// setRendererSettingsFile().
// Leaves out the settings of another type than a bool, a number or a string, and those
// the app sets itself (isAppOwnedRendererSetting()), and those usdcc has no use for
// (isUnusedRendererSetting()). Empty for an unknown plugin or one
// whose delegate can't be made.
const std::vector<RendererSettingInfo>& rendererSettings(const PXR_NS::TfToken& pluginId);
// The groups those settings are in, in the order they are shown, each after the group it
// is inside. Empty for a delegate without hints.
const std::vector<RendererSettingGroup>& rendererSettingGroups(const PXR_NS::TfToken& pluginId);
// Whether `pluginId`'s hints put its settings in groups, whatever is shown: what the
// switch below is for.
bool hasRendererSettingGroups(const PXR_NS::TfToken& pluginId);
// The default of `key` where it is an option of `pluginId` (RendererSettingInfo::option),
// whatever the switch below says; nothing for another setting. A delegate has no default for
// an option, so this is what it goes back to and what it isn't handed.
std::optional<PXR_NS::VtValue> rendererOptionDefault(const PXR_NS::TfToken& pluginId, const PXR_NS::TfToken& key);

// Settings > Renderers' "Group settings" (docs/done/RENDERER_HINTS.md §4): on, a delegate with
// hints has its settings as the hints lay them out. Off, rendererSettings() gives every
// delegate's as it lists them, without the hints' labels, help and ranges, with the options
// of the hints' schema after them, and rendererSettingGroups() nothing. A change also puts
// the settings already defined in Settings > Renderers under their headings of that layout,
// in its order.
inline constexpr const char* kRendererSettingsGroupedKey = "USD/groupRendererSettings";
// Defines it in `settings`: at the top of the Renderers page when that is before the page's
// other settings (defineUsdEnvironmentSettings()). rendererSettingsGrouped() does it too.
void defineRendererSettingsGrouping(usdcc::core::Settings& settings);
bool rendererSettingsGrouped();
void setRendererSettingsGrouped(bool grouped);

// Forgets the lists this process has read, so that the next call lays them out again:
// after the hints changed. Ends the lists rendererSettings() returned, leaves the file of
// setRendererSettingsFile() as it is, and puts the settings already defined in
// Settings > Renderers under the headings the lists have then.
void forgetRendererSettingLists();

// The AOVs `pluginId` renders, from the same delegate: as UsdImagingGLEngine::GetRendererAovs()
// lists them (color, then primId, depth, normal, Neye and primvars:st where the delegate has a
// format for them). Storm: color, primId, depth, Neye. Empty for a delegate without render buffers.
const std::vector<PXR_NS::TfToken>& rendererAovs(const PXR_NS::TfToken& pluginId);
// Those and the ones only final renders are for, where it has them: cameraDepth, albedo and
// the Cryptomatte layers.
const std::vector<PXR_NS::TfToken>& rendererFinalAovs(const PXR_NS::TfToken& pluginId);
// rendererAovs()' list, asked of a delegate there is already.
std::vector<PXR_NS::TfToken> delegateAovs(const PXR_NS::HdRenderDelegate& delegate);

// The file a delegate's settings and AOVs are kept in between runs (§7), so that listing
// them makes no delegate, which takes loading the renderer: most of a second for some. A
// list is used while this usdcc, the plugin's library and the renderers noted are what it
// was read under; otherwise the delegate is asked and the list replaced. That a delegate
// couldn't be made (RenderMan without a licence) is kept the same way: asking for its
// list tries again, and defineRendererSettings() for all of them passes it over. Nothing
// is kept while `file` is empty, as it is until this is called. Also forgets what this
// process has read and defined, which ends the lists rendererSettings() and
// rendererAovs() returned: called at start-up, and by tests.
void setRendererSettingsFile(const std::string& file);

// Notes a renderer a pack found, as the line the log has for it ("Arnold 7.5.4.2 from
// ..."): its delegates list what that renderer has, so a kept list is used only by a run
// that noted the same lines.
void noteRendererRuntime(const std::string& line);

// Settings the viewport sets from its own options, never shown as the delegate's:
// domeLightCameraVisibility (the Display options' dome light textures).
bool isAppOwnedRendererSetting(const PXR_NS::TfToken& key);

// A delegate's settings for what a usdcc install doesn't have: MoonRay's remote Arras hosts
// (docs/done/MOONRAY.md §7.8). Left at the delegate's default.
bool isUnusedRendererSetting(const PXR_NS::TfToken& pluginId, const PXR_NS::TfToken& key);

// The Settings key of a delegate's setting: "Renderers/<pluginId>/<key>".
std::string rendererSettingKey(const PXR_NS::TfToken& pluginId, const PXR_NS::TfToken& key);
// Whether `settingsKey` is one of those (Settings::changed's key).
bool isRendererSettingKey(const std::string& settingsKey);
// The heading a delegate's settings of `group` have in Settings > Renderers: "Cycles" for
// no group, "Cycles / Light Paths / Max Bounces" for "Light Paths:Max Bounces".
std::string rendererSettingsGroupTitle(const std::string& renderer, const std::string& group);

// Settings > Renderers: a group per render delegate, a setting each of its settings,
// defaulting to the delegate's own default. Defined when needed, not at start: listing a
// delegate's settings makes one, which for some (Gatling, loading its MDL runtime) takes
// most of a second. One delegate's: by rendererSettingDefaults(), so a viewport using it
// starts from the saved values. All of them: before the Settings dialog opens (main.cpp).
// Each is defined once; calling again does nothing. All of them leaves out a delegate
// that an earlier run couldn't make (setRendererSettingsFile()), which costs as much as
// making one: it is defined once something uses it.
void defineRendererSettings(const PXR_NS::TfToken& pluginId);
void defineRendererSettings();

// What a viewport of `pluginId` uses without overrides: each setting's Settings value,
// as the delegate's type. Defines the delegate's settings first.
RendererSettingValues rendererSettingDefaults(const PXR_NS::TfToken& pluginId);
// Those with `overrides` in place of the defaults. One the delegate doesn't have (here) isn't
// among them.
RendererSettingValues rendererSettingValuesWith(const PXR_NS::TfToken& pluginId, const RendererSettingValues& overrides);

// The type a delegate's `value` is set as: Bool, Int, Float or String. Nothing for one a
// setting can't hold.
std::optional<core::SettingType> rendererSettingType(const PXR_NS::VtValue& value);

// Between a delegate's value and a Settings value. toSettingValue() is nothing for
// a value of another type; toRendererValue() makes `value` the type of `like` (the
// delegate's default), or nothing if it can't be.
std::optional<core::SettingValue> toSettingValue(const PXR_NS::VtValue& value);
std::optional<PXR_NS::VtValue> toRendererValue(const core::SettingValue& value, const PXR_NS::VtValue& like);

}  // namespace usdcc::usd
