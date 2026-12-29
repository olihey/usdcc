#pragma once

// How a render delegate's settings are laid out (docs/done/RENDERER_HINTS.md): the groups they
// are shown in, and a label, a help text and a range for those that need one. Hydra's
// descriptors have none of it, so it comes from a JSON file that a plugin names in its
// manifest. rendererSettings() applies it to what the delegate lists. The file can also
// name a schema with the renderer's options, which then join that list, and say how the
// arguments of the delegate's commands are asked for.

#include "usdcc/usd/renderer_settings.h"

#include <pxr/base/tf/token.h>
#include <pxr/imaging/hd/command.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// What a text names on disk, and so how it is picked.
enum class RendererPathKind {
    None,      // any text
    OpenFile,  // a file there is
    SaveFile,  // a file to write
    Folder,
};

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
        // Not shown (RendererSettingInfo::hidden).
        bool hidden = false;
    };
    std::map<std::string, Setting> settings;  // by key

    // What is said of a command's argument: what is said of a setting, and more.
    struct Argument : Setting {
        RendererPathKind path = RendererPathKind::None;
        // The files offered: "SVG Files (*.svg)". The first one's extension is added to a name
        // to save to that has none.
        std::vector<std::string> filters;
        // The command can't run while it is empty.
        bool required = false;
    };
    struct Command {
        std::string label;  // empty: the delegate's description
        std::string help;
        std::map<std::string, Argument> args;  // by name
    };
    std::map<std::string, Command> commands;  // by name
};

// An argument of a delegate's command: its name as the key, and its default.
struct RendererCommandArgument : RendererSettingInfo {
    RendererPathKind path = RendererPathKind::None;
    std::vector<std::string> filters;
    bool required = false;
};

// A command of a delegate.
struct RendererCommand {
    PXR_NS::TfToken name;  // what the delegate takes it by: "writeSvg"
    std::string label;     // "Write SVG"
    std::string help;
    // Those of a type a setting can have, in the delegate's order. Any other is left to the
    // delegate's default.
    std::vector<RendererCommandArgument> args;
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

// The commands a delegate lists, in its order, with what `hints` (null: none) say of them. A
// command or an argument the hints name that the delegate doesn't list is ignored.
std::vector<RendererCommand> applyRendererCommandHints(const RendererHints* hints, const PXR_NS::HdCommandDescriptors& listed);

}  // namespace usdcc::usd
