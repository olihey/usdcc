#include "usdcc/usd/renderer_hints.h"

#include "usdcc/core/log.h"
#include "usdcc/core/utf8_path.h"

#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/primDefinition.h>
#include <pxr/usd/usd/schemaRegistry.h>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace {
// What a spin box takes when a setting has no bound on one side (render_settings_form.cpp).
constexpr double kUnbounded = 1e9;

const JsValue* member(const JsObject& object, const char* key) {
    const auto found = object.find(key);
    return found == object.end() ? nullptr : &found->second;
}

std::optional<double> numberIn(const JsObject& object, const char* key) {
    const JsValue* value = member(object, key);
    if (!value) return std::nullopt;
    if (value->IsReal()) return value->GetReal();
    if (value->IsInt()) return value->IsUInt64() ? static_cast<double>(value->GetUInt64()) : static_cast<double>(value->GetInt64());
    return std::nullopt;
}

std::string textIn(const JsObject& object, const char* key) {
    const JsValue* value = member(object, key);
    return value && value->IsString() ? value->GetString() : std::string();
}

bool hasWildcard(const std::string& pattern) { return pattern.find_first_of("*?") != std::string::npos; }

// The texts of a list, into `texts`. False for a member that isn't one, or is empty.
bool textsIn(const JsValue& list, std::vector<std::string>* texts) {
    for (const JsValue& each : list.GetJsArray()) {
        if (!each.IsString() || each.GetString().empty()) return false;
        texts->push_back(each.GetString());
    }
    return true;
}

// The group a group is inside of, however deep: "Render" for "Render:Limits".
std::string outermost(const std::string& group) { return group.substr(0, group.find(':')); }

// Where a setting goes: the group, and which of the group's keys named it.
struct Place {
    std::size_t group;
    std::size_t key;
};

// Nothing for a key no group names.
std::optional<Place> placeOf(const RendererHints& hints, const std::string& key) {
    for (const bool exact : {true, false}) {
        for (std::size_t g = 0; g < hints.groups.size(); ++g) {
            const std::vector<std::string>& keys = hints.groups[g].keys;
            for (std::size_t k = 0; k < keys.size(); ++k) {
                if (exact ? keys[k] == key : (hasWildcard(keys[k]) && rendererHintMatches(keys[k], key))) return Place{g, k};
            }
        }
    }
    return std::nullopt;
}

// What is said of a setting or an argument, into `setting`. Why it can't be read, naming it as
// `what`; empty when it can.
std::string readSetting(const JsObject& from, const std::string& what, RendererHints::Setting* setting) {
    setting->label = textIn(from, "label");
    setting->help = textIn(from, "help");
    setting->minimum = numberIn(from, "min");
    setting->maximum = numberIn(from, "max");
    if (setting->minimum && setting->maximum && *setting->minimum > *setting->maximum) {
        return "The \"min\" of its " + what + " is above its \"max\".";
    }
    if (const JsValue* choices = member(from, "choices")) {
        if (!choices->IsArray() || !textsIn(*choices, &setting->choices)) {
            return "The \"choices\" of its " + what + " isn't a list of texts.";
        }
    }
    if (const JsValue* hidden = member(from, "hidden")) {
        if (!hidden->IsBool()) return "The \"hidden\" of its " + what + " isn't true or false.";
        setting->hidden = hidden->GetBool();
    }
    return {};
}

// A type this version doesn't know is any text.
RendererPathKind pathKindOf(const std::string& type) {
    if (type == "openFile") return RendererPathKind::OpenFile;
    if (type == "saveFile") return RendererPathKind::SaveFile;
    if (type == "folder") return RendererPathKind::Folder;
    return RendererPathKind::None;
}

// The same for a command, with its arguments.
std::string readCommand(const JsObject& from, const std::string& name, RendererHints::Command* command) {
    command->label = textIn(from, "label");
    command->help = textIn(from, "help");
    const JsValue* args = member(from, "args");
    if (!args) return {};
    if (!args->IsObject()) return "The \"args\" of its command \"" + name + "\" isn't an object.";
    for (const auto& [key, each] : args->GetJsObject()) {
        const std::string what = "argument \"" + key + "\" of \"" + name + "\"";
        if (!each.IsObject()) return "Its " + what + " isn't an object.";
        const JsObject& own = each.GetJsObject();
        RendererHints::Argument argument;
        if (std::string problem = readSetting(own, what, &argument); !problem.empty()) return problem;
        argument.path = pathKindOf(textIn(own, "type"));
        if (const JsValue* filters = member(own, "filters")) {
            if (!filters->IsArray() || !textsIn(*filters, &argument.filters)) {
                return "The \"filters\" of its " + what + " isn't a list of texts.";
            }
        }
        if (const JsValue* required = member(own, "required")) {
            if (!required->IsBool()) return "The \"required\" of its " + what + " isn't true or false.";
            argument.required = required->GetBool();
        }
        command->args.emplace(key, std::move(argument));
    }
    return {};
}

// What `hint` says of `setting`, as far as it fits what the delegate says of it.
void applyHint(const RendererHints::Setting& hint, RendererSettingInfo& setting) {
    if (!hint.label.empty()) setting.label = hint.label;
    if (!hint.help.empty()) setting.help = hint.help;
    setting.hidden = hint.hidden;
    // A range the delegate's own default is outside of isn't the delegate's range.
    const VtValue asDouble = VtValue::Cast<double>(setting.defaultValue);
    const double minimum = hint.minimum.value_or(-kUnbounded);
    const double maximum = hint.maximum.value_or(kUnbounded);
    const bool number = setting.type == core::SettingType::Int || setting.type == core::SettingType::Float;
    if (number && (hint.minimum || hint.maximum) && asDouble.IsHolding<double>() &&
        asDouble.UncheckedGet<double>() >= minimum && asDouble.UncheckedGet<double>() <= maximum) {
        setting.hasRange = true;
        setting.minimum = minimum;
        setting.maximum = maximum;
    }
    // Choices the delegate's own default isn't one of aren't all it takes.
    const VtValue& fallback = setting.defaultValue;
    const std::string text = fallback.IsHolding<TfToken>()       ? fallback.UncheckedGet<TfToken>().GetString()
                             : fallback.IsHolding<std::string>() ? fallback.UncheckedGet<std::string>()
                                                                 : std::string();
    if (setting.type == core::SettingType::String && (fallback.IsHolding<TfToken>() || fallback.IsHolding<std::string>()) &&
        std::find(hint.choices.begin(), hint.choices.end(), text) != hint.choices.end()) {
        setting.type = core::SettingType::Choice;
        setting.choices = hint.choices;
    }
}

std::map<std::string, RendererHints>& registry() {
    static std::map<std::string, RendererHints> hints;
    return hints;
}
}  // namespace

bool rendererHintMatches(const std::string& pattern, const std::string& key) {
    // The usual two-pointer match: at a mismatch, the last `*` takes one character more.
    std::size_t p = 0;
    std::size_t k = 0;
    std::size_t star = std::string::npos;
    std::size_t resume = 0;
    while (k < key.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == key[k])) {
            ++p;
            ++k;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = k;
        } else if (star != std::string::npos) {
            p = star + 1;
            k = ++resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

std::optional<RendererHints> parseRendererHints(const std::string& json, std::string* problem) {
    const auto fail = [problem](std::string reason) -> std::optional<RendererHints> {
        if (problem) *problem = std::move(reason);
        return std::nullopt;
    };
    if (json.empty()) return fail("It is empty.");  // JsParseString() would call that a coding error
    JsParseError error;
    const JsValue root = JsParseString(json, &error);
    if (!root.IsObject()) {
        return fail(error.reason.empty() ? "It isn't a JSON object."
                                         : "It isn't valid JSON: " + error.reason + " (line " + std::to_string(error.line) + ").");
    }
    const JsObject& object = root.GetJsObject();
    RendererHints hints;
    if (const JsValue* renderer = member(object, "renderer")) {
        if (renderer->IsString() && !renderer->GetString().empty()) {
            hints.renderers.push_back(renderer->GetString());
        } else if (renderer->IsArray() && !textsIn(*renderer, &hints.renderers)) {
            return fail("Its \"renderer\" has a member that isn't text.");
        }
    }
    if (hints.renderers.empty()) return fail("It has no \"renderer\".");
    hints.renderer = hints.renderers.front();

    if (const JsValue* schema = member(object, "schema")) {
        if (schema->IsString()) {
            hints.schema = schema->GetString();
        } else if (schema->IsObject()) {
            hints.schema = textIn(schema->GetJsObject(), "name");
            if (const JsValue* except = member(schema->GetJsObject(), "except")) {
                if (!except->IsArray() || !textsIn(*except, &hints.schemaExcept)) {
                    return fail("The \"except\" of its \"schema\" isn't a list of texts.");
                }
            }
        } else {
            return fail("Its \"schema\" isn't a name or an object.");
        }
        if (hints.schema.empty()) return fail("Its \"schema\" has no name.");
    }

    if (const JsValue* groups = member(object, "groups")) {
        if (!groups->IsArray()) return fail("Its \"groups\" isn't a list.");
        std::set<std::string> names;
        for (const JsValue& each : groups->GetJsArray()) {
            if (!each.IsObject()) return fail("One of its groups isn't an object.");
            const JsObject& from = each.GetJsObject();
            RendererHints::Group group;
            group.name = textIn(from, "name");
            if (group.name.empty()) return fail("One of its groups has no \"name\".");
            if (!names.insert(group.name).second) return fail("It has the group \"" + group.name + "\" twice.");
            if (const JsValue* keys = member(from, "keys")) {
                if (!keys->IsArray()) return fail("The \"keys\" of its group \"" + group.name + "\" isn't a list.");
                for (const JsValue& key : keys->GetJsArray()) {
                    if (!key.IsString() || key.GetString().empty()) {
                        return fail("The group \"" + group.name + "\" has a key that isn't text.");
                    }
                    group.keys.push_back(key.GetString());
                }
            }
            if (const JsValue* expanded = member(from, "expanded")) {
                if (!expanded->IsBool()) return fail("The \"expanded\" of its group \"" + group.name + "\" isn't true or false.");
                group.expanded = expanded->GetBool();
            }
            hints.groups.push_back(std::move(group));
        }
    }

    if (const JsValue* settings = member(object, "settings")) {
        if (!settings->IsObject()) return fail("Its \"settings\" isn't an object.");
        for (const auto& [key, each] : settings->GetJsObject()) {
            if (!each.IsObject()) return fail("Its setting \"" + key + "\" isn't an object.");
            RendererHints::Setting setting;
            std::string reason = readSetting(each.GetJsObject(), "setting \"" + key + "\"", &setting);
            if (!reason.empty()) return fail(std::move(reason));
            hints.settings.emplace(key, std::move(setting));
        }
    }

    if (const JsValue* commands = member(object, "commands")) {
        if (!commands->IsObject()) return fail("Its \"commands\" isn't an object.");
        for (const auto& [name, each] : commands->GetJsObject()) {
            if (!each.IsObject()) return fail("Its command \"" + name + "\" isn't an object.");
            RendererHints::Command command;
            std::string reason = readCommand(each.GetJsObject(), name, &command);
            if (!reason.empty()) return fail(std::move(reason));
            hints.commands.emplace(name, std::move(command));
        }
    }
    return hints;
}

std::vector<RendererSettingInfo> rendererSchemaOptions(const RendererHints& hints) {
    std::vector<RendererSettingInfo> options;
    if (hints.schema.empty()) return options;
    const UsdPrimDefinition* definition = UsdSchemaRegistry::GetInstance().FindAppliedAPIPrimDefinition(TfToken(hints.schema));
    if (!definition) {
        USDCC_LOG_DEBUG("usdcc.viewport", "No options for {}: OpenUSD has no applied API schema {}", hints.renderer, hints.schema);
        return options;
    }
    for (const TfToken& name : definition->GetPropertyNames()) {
        const UsdPrimDefinition::Attribute attribute = definition->GetAttributeDefinition(name);
        if (!attribute) continue;
        if (std::any_of(hints.schemaExcept.begin(), hints.schemaExcept.end(),
                        [&name](const std::string& pattern) { return rendererHintMatches(pattern, name.GetString()); })) {
            continue;
        }
        RendererSettingInfo option;
        if (!attribute.GetFallbackValue(&option.defaultValue)) continue;
        const VtValue& fallback = option.defaultValue;
        if (fallback.IsHolding<bool>()) {
            option.type = core::SettingType::Bool;
        } else if (fallback.IsHolding<int>()) {
            option.type = core::SettingType::Int;
        } else if (fallback.IsHolding<float>() || fallback.IsHolding<double>()) {
            option.type = core::SettingType::Float;
        } else if (fallback.IsHolding<std::string>() || fallback.IsHolding<TfToken>() || fallback.IsHolding<SdfAssetPath>()) {
            option.type = core::SettingType::String;
        } else {
            continue;  // a pair, a color, a list: nothing a setting can be
        }
        option.key = name;
        option.option = true;
        std::string text;
        if (attribute.GetMetadata(SdfFieldKeys->DisplayName, &text)) option.label = TfStringTrim(text);
        if (option.label.empty()) option.label = name.GetString();
        if (attribute.GetMetadata(SdfFieldKeys->DisplayGroup, &text)) option.group = TfStringTrim(text);
        option.help = attribute.GetDocumentation();
        // One of a few: a list to pick from, while the default is one of them.
        VtTokenArray allowed;
        if (fallback.IsHolding<TfToken>() && attribute.GetMetadata(SdfFieldKeys->AllowedTokens, &allowed) &&
            std::find(allowed.begin(), allowed.end(), fallback.UncheckedGet<TfToken>()) != allowed.end()) {
            option.type = core::SettingType::Choice;
            for (const TfToken& token : allowed) option.choices.push_back(token.GetString());
        }
        options.push_back(std::move(option));
    }
    return options;
}

std::vector<RendererSettingInfo> applyRendererHints(const RendererHints& hints, std::vector<RendererSettingInfo> listed,
                                                    std::vector<RendererSettingGroup>* groups) {
    // Each setting with where it goes: a group of the hints, the group it came with, or
    // neither. The key of the last two is set once every setting has been looked at.
    constexpr std::size_t kLast = std::numeric_limits<std::size_t>::max();
    struct Placed {
        std::optional<Place> place;
        std::string own;  // the group it came with, when the hints don't have that group
        RendererSettingInfo setting;
    };
    std::vector<Placed> placed;
    placed.reserve(listed.size());
    std::vector<bool> used(hints.groups.size(), false);
    std::vector<std::string> own;  // those groups, as they come
    bool anyOther = false;
    for (RendererSettingInfo& setting : listed) {
        const std::string& key = setting.key.GetString();
        std::optional<Place> place = placeOf(hints, key);
        std::string kept;
        if (place) {
            setting.group = hints.groups[place->group].name;
        } else if (!setting.group.empty()) {
            // In a group the hints have too: there, after the settings its keys name.
            const auto named = std::find_if(hints.groups.begin(), hints.groups.end(),
                                            [&setting](const RendererHints::Group& group) { return group.name == setting.group; });
            if (named != hints.groups.end()) {
                place = Place{static_cast<std::size_t>(named - hints.groups.begin()), kLast};
            } else {
                kept = setting.group;
                if (std::find(own.begin(), own.end(), kept) == own.end()) own.push_back(kept);
            }
        } else {
            setting.group = kOtherRendererSettings;
        }
        if (const auto found = hints.settings.find(key); found != hints.settings.end()) {
            applyHint(found->second, setting);
        }
        // A group shows for what is shown in it.
        if (place && !setting.hidden) used[place->group] = true;
        if (!place && kept.empty() && !setting.hidden) anyOther = true;
        placed.push_back({place, std::move(kept), std::move(setting)});
    }
    // The groups settings came with: those inside one group together, where the first is.
    std::vector<std::string> outer;
    for (const std::string& name : own) {
        if (std::find(outer.begin(), outer.end(), outermost(name)) == outer.end()) outer.push_back(outermost(name));
    }
    const auto indexIn = [](const std::vector<std::string>& names, const std::string& name) {
        return static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin());
    };
    std::stable_sort(own.begin(), own.end(), [&](const std::string& a, const std::string& b) {
        return indexIn(outer, outermost(a)) < indexIn(outer, outermost(b));
    });
    // After the hints' groups, and a setting in no group after those.
    for (Placed& each : placed) {
        if (!each.place) each.place = Place{hints.groups.size() + (each.own.empty() ? own.size() : indexIn(own, each.own)), 0};
    }
    std::stable_sort(placed.begin(), placed.end(), [](const Placed& a, const Placed& b) {
        return a.place->group != b.place->group ? a.place->group < b.place->group : a.place->key < b.place->key;
    });

    if (groups) {
        groups->clear();
        std::set<std::string> added;
        // A group's own "expanded", for a group that is only there as another's parent too. A
        // group inside no other always starts open: the first look shows what there is.
        const auto expandedOf = [&hints](const std::string& name) {
            if (name.find(':') == std::string::npos) return true;
            for (const RendererHints::Group& group : hints.groups) {
                if (group.name == name) return group.expanded;
            }
            return true;
        };
        const auto add = [&](const std::string& name) {
            for (std::size_t colon = name.find(':'); colon != std::string::npos; colon = name.find(':', colon + 1)) {
                const std::string parent = name.substr(0, colon);
                if (added.insert(parent).second) groups->push_back({parent, expandedOf(parent)});
            }
            if (added.insert(name).second) groups->push_back({name, expandedOf(name)});
        };
        for (std::size_t g = 0; g < hints.groups.size(); ++g) {
            if (used[g]) add(hints.groups[g].name);
        }
        for (const std::string& name : own) add(name);
        if (anyOther) add(kOtherRendererSettings);
    }

    std::vector<RendererSettingInfo> result;
    result.reserve(placed.size());
    for (Placed& each : placed) result.push_back(std::move(each.setting));
    return result;
}

RendererHintsDrift rendererHintsDrift(const RendererHints& hints, const std::vector<std::string>& keys) {
    RendererHintsDrift drift;
    for (const std::string& key : keys) {
        if (!placeOf(hints, key)) drift.ungrouped.push_back(key);
    }
    const auto names = [&keys](const std::string& pattern) {
        return std::any_of(keys.begin(), keys.end(), [&pattern](const std::string& key) { return rendererHintMatches(pattern, key); });
    };
    for (const RendererHints::Group& group : hints.groups) {
        for (const std::string& pattern : group.keys) {
            if (!names(pattern)) drift.unused.push_back(group.name + ": " + pattern);
        }
    }
    for (const auto& [key, setting] : hints.settings) {
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) drift.unused.push_back("settings: " + key);
    }
    return drift;
}

bool addRendererHintsFile(const std::string& file) {
    std::ifstream input(core::utf8Path(file), std::ios::binary);
    if (!input) {
        USDCC_LOG_WARNING("usdcc.viewport", "Renderer hints {} can't be read", file);
        return false;
    }
    std::ostringstream text;
    text << input.rdbuf();
    std::string problem;
    std::optional<RendererHints> hints = parseRendererHints(text.str(), &problem);
    if (!hints) {
        USDCC_LOG_WARNING("usdcc.viewport", "{} isn't a renderer hints file: {}", file, problem);
        return false;
    }
    bool added = false;
    for (const std::string& renderer : hints->renderers) {
        if (registry().contains(renderer)) {
            USDCC_LOG_WARNING("usdcc.viewport", "Renderer hints {} not used for {}: it has hints already", file, renderer);
            continue;
        }
        USDCC_LOG_DEBUG("usdcc.viewport", "Renderer hints of {} from {}: {} groups{}", renderer, file, hints->groups.size(),
                        hints->schema.empty() ? std::string() : ", and the options of " + hints->schema);
        RendererHints own = *hints;
        own.renderer = renderer;
        registry().emplace(renderer, std::move(own));
        added = true;
    }
    if (added) forgetRendererSettingLists();
    return added;
}

void clearRendererHints() {
    registry().clear();
    forgetRendererSettingLists();
}

const RendererHints* rendererHints(const TfToken& pluginId) {
    const auto found = registry().find(pluginId.GetString());
    return found == registry().end() ? nullptr : &found->second;
}

std::vector<RendererCommand> applyRendererCommandHints(const RendererHints* hints, const HdCommandDescriptors& listed) {
    std::vector<RendererCommand> commands;
    commands.reserve(listed.size());
    for (const HdCommandDescriptor& descriptor : listed) {
        const RendererHints::Command* hint = nullptr;
        if (hints) {
            const auto found = hints->commands.find(descriptor.commandName.GetString());
            if (found != hints->commands.end()) hint = &found->second;
        }
        RendererCommand command;
        command.name = descriptor.commandName;
        command.label = hint && !hint->label.empty()            ? hint->label
                        : descriptor.commandDescription.empty() ? descriptor.commandName.GetString()
                                                                : descriptor.commandDescription;
        if (hint) command.help = hint->help;
        for (const HdCommandArgDescriptor& arg : descriptor.commandArgs) {
            const std::optional<core::SettingType> type = rendererSettingType(arg.defaultValue);
            if (!type) continue;
            RendererCommandArgument argument;
            argument.key = arg.argName;
            argument.label = arg.argName.GetString();
            argument.type = *type;
            argument.defaultValue = arg.defaultValue;
            if (hint) {
                if (const auto found = hint->args.find(arg.argName.GetString()); found != hint->args.end()) {
                    applyHint(found->second, argument);
                    if (argument.type == core::SettingType::String) {
                        argument.path = found->second.path;
                        argument.filters = found->second.filters;
                        argument.required = found->second.required;
                    }
                }
            }
            command.args.push_back(std::move(argument));
        }
        commands.push_back(std::move(command));
    }
    return commands;
}

}  // namespace usdcc::usd
