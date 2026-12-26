#pragma once

// How a render delegate's settings are laid out (docs/done/RENDERER_HINTS.md): the groups they
// are shown in, and a label, a help text and a range for those that need one. Hydra's
// descriptors have none of it, so it comes from a JSON file that a plugin names in its
// manifest. rendererSettings() applies it to what the delegate lists. The file can also
// name a schema with the renderer's options, which then join that list.

#include "usdcc/usd/renderer_settings.h"

#include <pxr/base/tf/token.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// A hints file, as written.
struct RendererHints {
    // The render delegate it is for: "HdCyclesPlugin". The first of `renderers`.
    std::string renderer;
    // Every delegate it is for: one file lays out RenderMan's four.
    std::vector<std::string> renderers;

    // An applied API schema whose attributes are options of the renderer, which the delegate
    // takes as settings of the attributes' names without listing them: RenderMan's
    // "PxrOptionsAPI". Empty: none.
    std::string schema;
    // The attributes of it that aren't shown, as a group's keys are written: those the
    // delegate lists under another name.
    std::vector<std::string> schemaExcept;

    struct Group {
        // "Light Paths:Max Bounces": a group inside another is named after it, with a colon.
        std::string name;
        // The settings in it, by key: "cycles:samples", or with `*` and `?` for any run of
        // characters and any one ("cycles:integrator:max_*_bounce").
        std::vector<std::string> keys;
        // False: shown folded until the user opens it. Only for a group inside another: one
        // inside no other always starts open.
        bool expanded = true;
    };
    std::vector<Group> groups;  // in the order they are shown

    struct Setting {
        std::string label;  // empty: the delegate's
        std::string help;
        std::optional<double> minimum;
        std::optional<double> maximum;
        // What a text can be: shown as a list to pick from. Empty: any text.
        std::vector<std::string> choices;
    };
    std::map<std::string, Setting> settings;  // by key
};

// The group of the settings no group of a hints file names.
inline constexpr const char* kOtherRendererSettings = "Other";

// Whether `key` is what `pattern` names: the same text, or one that fits its `*` and `?`.
bool rendererHintMatches(const std::string& pattern, const std::string& key);

// Reads a hints file's text. Nothing, with the reason in `problem`, for text that isn't a
// hints file: not JSON, no "renderer", a group without a name or with a name twice.
std::optional<RendererHints> parseRendererHints(const std::string& json, std::string* problem = nullptr);

// The options of `hints`' schema, in the schema's order: an attribute each that has a
// default of a type a setting can have, with its display name as the label, its display
// group as the group, its documentation as the help and its allowed tokens as the choices.
// Without those of `schemaExcept`. Empty without a schema, or with one OpenUSD doesn't know.
std::vector<RendererSettingInfo> rendererSchemaOptions(const RendererHints& hints);

// `listed` as `hints` lays it out: each setting with its group, label, help, range and
// choices, ordered by group, and in a group by which of its keys named the setting, then as
// listed. An exact key comes before a pattern, and among patterns the first group wins.
// A setting no group names stays in the group it comes with (a schema's option), after the
// hints' groups and in the order they come, the groups inside one group together. One that
// comes with none goes last, in kOtherRendererSettings. `groups`, when given,
// gets the groups that have a setting, with the groups they are inside before them.
std::vector<RendererSettingInfo> applyRendererHints(const RendererHints& hints, std::vector<RendererSettingInfo> listed,
                                                    std::vector<RendererSettingGroup>* groups = nullptr);

// What applyRendererHints() couldn't place or use, for a check of a hints file against
// the keys a delegate lists (docs/done/RENDERER_HINTS.md §5).
struct RendererHintsDrift {
    std::vector<std::string> ungrouped;  // keys no group names
    std::vector<std::string> unused;     // group keys and "settings" keys that name no key
};
RendererHintsDrift rendererHintsDrift(const RendererHints& hints, const std::vector<std::string>& keys);

// Adds the hints of `file`, for each renderer it names. False, with the reason logged, for
// a file that can't be read or isn't one, and when every renderer it names has hints
// already: the first file wins. Called
// before anything asks for a delegate's settings, as it ends the lists rendererSettings()
// returned.
bool addRendererHintsFile(const std::string& file);
// Forgets every file added. For tests.
void clearRendererHints();
// The hints of `pluginId`, or null.
const RendererHints* rendererHints(const PXR_NS::TfToken& pluginId);

}  // namespace usdcc::usd
