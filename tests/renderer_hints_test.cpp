// Renderer hints (docs/done/RENDERER_HINTS.md): what a key pattern names, reading a hints
// file, laying out a delegate's settings by it, the options of a schema it names, what a
// file and a list of keys don't agree on, and the hints the packs ship against the keys
// they were made for.
#include "test_harness.h"

#include "usdcc/usd/renderer_hints.h"

#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

using usdcc::core::SettingType;
using usdcc::usd::applyRendererHints;
using usdcc::usd::parseRendererHints;
using usdcc::usd::rendererHintMatches;
using usdcc::usd::RendererHints;
using usdcc::usd::RendererSettingGroup;
using usdcc::usd::RendererSettingInfo;

namespace {

std::string joined(const std::vector<std::string>& texts) {
    std::string all;
    for (const std::string& text : texts) all += (all.empty() ? "" : ", ") + text;
    return all;
}

std::string keysOf(const std::vector<RendererSettingInfo>& settings) {
    std::vector<std::string> keys;
    for (const RendererSettingInfo& setting : settings) keys.push_back(setting.key.GetString());
    return joined(keys);
}

std::string namesOf(const std::vector<RendererSettingGroup>& groups) {
    std::vector<std::string> names;
    for (const RendererSettingGroup& group : groups) names.push_back(group.name + (group.expanded ? "" : " (folded)"));
    return joined(names);
}

const RendererSettingInfo* find(const std::vector<RendererSettingInfo>& settings, const char* key) {
    for (const RendererSettingInfo& setting : settings) {
        if (setting.key == key) return &setting;
    }
    return nullptr;
}

std::string readFile(const std::string& file) {
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

// A delegate's list: samples, three bounces, a seed, a name and a switch.
std::vector<RendererSettingInfo> listed() {
    return {
        {TfToken("r:seed"), "Seed", SettingType::Int, VtValue(0)},
        {TfToken("r:max_diffuse_bounce"), "Max Diffuse Bounce", SettingType::Int, VtValue(4)},
        {TfToken("r:max_bounce"), "Max Bounce", SettingType::Int, VtValue(12)},
        {TfToken("r:samples"), "Samples", SettingType::Int, VtValue(64)},
        {TfToken("r:max_glossy_bounce"), "Max Glossy Bounce", SettingType::Int, VtValue(4)},
        {TfToken("r:name"), "Name", SettingType::String, VtValue(std::string("a"))},
        {TfToken("r:fast"), "Fast", SettingType::Bool, VtValue(false)},
    };
}

const char* const kHints = R"({
  "renderer": "HdTestPlugin",
  "source": "by hand",
  "groups": [
    {"name": "Sampling", "keys": ["r:samples", "r:seed"]},
    {"name": "Light Paths:Max Bounces", "keys": ["r:max_bounce", "r:max_*_bounce"], "expanded": false},
    {"name": "Unused", "keys": ["r:nothing"]},
    {"name": "Everything", "keys": ["r:max_*", "r:fast"]}
  ],
  "settings": {
    "r:max_bounce": {"label": "Total", "help": "The most bounces of any kind.", "min": 0, "max": 1024},
    "r:samples": {"min": 1},
    "r:seed": {"min": 10, "max": 20},
    "r:name": {"min": 0, "max": 1, "help": "What it is called."}
  }
})";

}  // namespace

USDCC_TEST(renderer_hints_patterns) {
    CHECK(rendererHintMatches("cycles:samples", "cycles:samples"), "the same text");
    CHECK(!rendererHintMatches("cycles:samples", "cycles:samples2") && !rendererHintMatches("cycles:samples2", "cycles:samples"),
          "not a longer or a shorter one");
    CHECK(rendererHintMatches("a:max_*_bounce", "a:max_diffuse_bounce") && !rendererHintMatches("a:max_*_bounce", "a:max_bounce"),
          "* is any run of characters between what is around it");
    CHECK(rendererHintMatches("*denois*", "a:use_denoise") && rendererHintMatches("*", "") && rendererHintMatches("a*", "a"),
          "* is also no characters");
    CHECK(rendererHintMatches("a:m??_bounce", "a:max_bounce") && rendererHintMatches("a:m??_bounce", "a:min_bounce") &&
              !rendererHintMatches("a:m??_bounce", "a:m_bounce"),
          "? is one character");
    CHECK(rendererHintMatches("*a*b", "xaxbxab") && !rendererHintMatches("*a*b", "xaxbxa"), "a * takes more when the rest doesn't fit");
}

USDCC_TEST(renderer_hints_file) {
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(kHints, &problem);
    CHECK(hints.has_value(), "a hints file is read (%s)", problem.c_str());
    if (!hints) return;
    CHECK(hints->renderer == "HdTestPlugin" && hints->groups.size() == 4, "its renderer and its %zu groups", hints->groups.size());
    CHECK(hints->groups[1].name == "Light Paths:Max Bounces" && hints->groups[1].keys.size() == 2 && !hints->groups[1].expanded &&
              hints->groups[0].expanded,
          "a group's name, keys and whether it starts open");
    const auto total = hints->settings.find("r:max_bounce");
    CHECK(total != hints->settings.end() && total->second.label == "Total" && total->second.minimum == 0.0 &&
              total->second.maximum == 1024.0 && !total->second.help.empty(),
          "a setting's label, help and range");
    CHECK(hints->settings.at("r:samples").minimum == 1.0 && !hints->settings.at("r:samples").maximum, "a range with one end");

    const auto refused = [](const char* json, const char* why) {
        std::string reason;
        CHECK(!parseRendererHints(json, &reason) && !reason.empty(), "%s isn't a hints file (%s)", why, reason.c_str());
    };
    refused("", "empty text");
    refused("[1, 2", "broken JSON");
    refused("[]", "a list");
    refused(R"({"groups": []})", "one without a renderer");
    refused(R"({"renderer": "R", "groups": {}})", "groups that aren't a list");
    refused(R"({"renderer": "R", "groups": [{"keys": ["a"]}]})", "a group without a name");
    refused(R"({"renderer": "R", "groups": [{"name": "A"}, {"name": "A"}]})", "a group twice");
    refused(R"({"renderer": "R", "groups": [{"name": "A", "keys": [1]}]})", "a key that isn't text");
    refused(R"({"renderer": "R", "groups": [{"name": "A", "expanded": "no"}]})", "an expanded that isn't true or false");
    refused(R"({"renderer": "R", "settings": {"a": {"min": 2, "max": 1}}})", "a range the wrong way round");
    refused(R"({"renderer": "R", "settings": {"a": {"hidden": 1}}})", "a hidden that isn't true or false");
    refused(R"({"renderer": "R", "commands": []})", "commands that aren't an object");
    refused(R"({"renderer": "R", "commands": {"c": {"args": []}}})", "arguments that aren't an object");
    refused(R"({"renderer": "R", "commands": {"c": {"args": {"a": {"filters": "*.svg"}}}}})", "filters that aren't a list");
    refused(R"({"renderer": "R", "commands": {"c": {"args": {"a": {"required": "yes"}}}}})", "a required that isn't true or false");
    CHECK(parseRendererHints(R"({"renderer": "R"})").has_value(), "one with only a renderer is: it lays nothing out");
}

USDCC_TEST(renderer_hints_layout) {
    const std::optional<RendererHints> hints = parseRendererHints(kHints);
    if (!hints) return;
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(*hints, listed(), &groups);
    // The group's order, in a group the order of its keys, under one pattern the delegate's
    // order, and what nothing names last, in the delegate's order.
    CHECK(keysOf(laid) == "r:samples, r:seed, r:max_bounce, r:max_diffuse_bounce, r:max_glossy_bounce, r:fast, r:name",
          "laid out group by group: %s", keysOf(laid).c_str());
    CHECK(namesOf(groups) == "Sampling, Light Paths, Light Paths:Max Bounces (folded), Everything, Other",
          "the groups with a setting, a group's parent before it: %s", namesOf(groups).c_str());
    const RendererSettingInfo* total = find(laid, "r:max_bounce");
    const RendererSettingInfo* diffuse = find(laid, "r:max_diffuse_bounce");
    const RendererSettingInfo* name = find(laid, "r:name");
    const RendererSettingInfo* fast = find(laid, "r:fast");
    if (!total || !diffuse || !name || !fast) return;
    CHECK(total->group == "Light Paths:Max Bounces" && diffuse->group == "Light Paths:Max Bounces",
          "an exact key and a pattern of one group (%s, %s)", total->group.c_str(), diffuse->group.c_str());
    CHECK(fast->group == "Everything", "a later group's key that no earlier group names (%s)", fast->group.c_str());
    CHECK(name->group == usdcc::usd::kOtherRendererSettings, "a setting no group names is in Other (%s)", name->group.c_str());
    CHECK(total->label == "Total" && total->help == "The most bounces of any kind." && diffuse->label == "Max Diffuse Bounce" &&
              diffuse->help.empty(),
          "a label and help from the hints, the delegate's label without");
    CHECK(total->hasRange && total->minimum == 0.0 && total->maximum == 1024.0, "a range");
    const RendererSettingInfo* samples = find(laid, "r:samples");
    CHECK(samples && samples->hasRange && samples->minimum == 1.0 && samples->maximum > 1e8, "a range with one end is open at the other");
    const RendererSettingInfo* seed = find(laid, "r:seed");
    CHECK(seed && !seed->hasRange, "a range the delegate's default is outside of isn't used");
    CHECK(!name->hasRange && name->help == "What it is called.", "no range for text, and its help all the same");

    // A group inside another that holds only groups says whether it starts open. A group
    // inside no other starts open whatever it says.
    std::optional<RendererHints> nested = parseRendererHints(R"({"renderer": "R", "groups": [
        {"name": "Debug", "keys": ["r:seed"], "expanded": false},
        {"name": "Light Paths", "keys": [], "expanded": false},
        {"name": "Light Paths:Bounces", "keys": [], "expanded": false},
        {"name": "Light Paths:Bounces:Max", "keys": ["r:max_bounce"]}]})");
    if (!nested) return;
    applyRendererHints(*nested,
                       {{TfToken("r:max_bounce"), "Max Bounce", SettingType::Int, VtValue(12)},
                        {TfToken("r:seed"), "Seed", SettingType::Int, VtValue(0)}},
                       &groups);
    CHECK(namesOf(groups) == "Debug, Light Paths, Light Paths:Bounces (folded), Light Paths:Bounces:Max",
          "folded: only a group inside another, also one that holds only groups: %s", namesOf(groups).c_str());

    const usdcc::usd::RendererHintsDrift drift =
        usdcc::usd::rendererHintsDrift(*hints, {"r:samples", "r:max_bounce", "r:max_glossy_bounce", "r:name", "r:new"});
    CHECK(joined(drift.ungrouped) == "r:name, r:new", "the keys no group names: %s", joined(drift.ungrouped).c_str());
    CHECK(joined(drift.unused) == "Sampling: r:seed, Unused: r:nothing, Everything: r:fast, settings: r:seed",
          "the keys of the hints that name nothing: %s", joined(drift.unused).c_str());
}

// The hints of the Cycles pack against the keys they were written for: both are written
// by tools/cycles_renderer_hints.py, and a hand edit of one shows here.
// A setting the hints hide keeps its place in the list, for its value, but shows no group.
USDCC_TEST(renderer_hints_hidden) {
    const std::optional<RendererHints> hints = parseRendererHints(R"({"renderer": "R",
        "groups": [{"name": "Names", "keys": ["r:name"]}, {"name": "Rest", "keys": ["r:*"]}],
        "settings": {"r:name": {"hidden": true}}})");
    CHECK(hints.has_value(), "it is read");
    if (!hints) return;
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(*hints, listed(), &groups);
    const RendererSettingInfo* name = find(laid, "r:name");
    const RendererSettingInfo* seed = find(laid, "r:seed");
    CHECK(name && name->hidden && seed && !seed->hidden && laid.size() == listed().size(), "hidden, and still listed");
    CHECK(namesOf(groups) == "Rest", "a group with nothing else isn't there: %s", namesOf(groups).c_str());
}

// A delegate's commands, with what the hints say of them and their arguments.
USDCC_TEST(renderer_hints_commands) {
    std::string problem;
    // Its own delimiter, as a filter ends in )".
    const char* const json = R"json({"renderer": "R", "commands": {
        "write": {"label": "Write It", "help": "Writes.", "args": {
            "file": {"label": "File", "type": "saveFile", "filters": ["SVG Files (*.svg)"], "required": true},
            "mode": {"choices": ["fast", "good"]},
            "size": {"min": 1, "max": 8, "type": "openFile"},
            "gone": {"label": "Not there"}}},
        "missing": {"label": "Not there"}}})json";
    const std::optional<RendererHints> hints = parseRendererHints(json, &problem);
    CHECK(hints.has_value(), "it is read (%s)", problem.c_str());
    if (!hints) return;
    const HdCommandDescriptors given{
        HdCommandDescriptor(TfToken("reload"), "Reload"),
        HdCommandDescriptor(TfToken("bare")),
        HdCommandDescriptor(TfToken("write"), "Write",
                            {HdCommandArgDescriptor(TfToken("size"), VtValue(2)),
                             HdCommandArgDescriptor(TfToken("file"), VtValue(std::string())),
                             HdCommandArgDescriptor(TfToken("matrix"), VtValue(std::vector<int>{1})),
                             HdCommandArgDescriptor(TfToken("mode"), VtValue(TfToken("good")))}),
    };
    using usdcc::usd::RendererCommand;
    using usdcc::usd::RendererPathKind;
    const std::vector<RendererCommand> commands = usdcc::usd::applyRendererCommandHints(&*hints, given);
    CHECK(commands.size() == 3 && commands[0].label == "Reload" && commands[0].args.empty() && commands[1].label == "bare",
          "in the delegate's order, by its description, or its name without one");
    if (commands.size() != 3) return;
    const RendererCommand& write = commands[2];
    CHECK(write.label == "Write It" && write.help == "Writes." && write.args.size() == 3, "the hints' label; %zu arguments of a type that can be set",
          write.args.size());
    if (write.args.size() != 3) return;
    CHECK(write.args[0].key == "size" && write.args[0].hasRange && write.args[0].maximum == 8.0 && write.args[0].path == RendererPathKind::None,
          "a range, and no file for a number");
    CHECK(write.args[1].key == "file" && write.args[1].label == "File" && write.args[1].path == RendererPathKind::SaveFile &&
              write.args[1].filters == std::vector<std::string>{"SVG Files (*.svg)"} && write.args[1].required,
          "a file to write");
    CHECK(write.args[2].type == SettingType::Choice && write.args[2].choices.size() == 2 && !write.args[2].required, "a choice");
    const std::vector<RendererCommand> plain = usdcc::usd::applyRendererCommandHints(nullptr, given);
    CHECK(plain.size() == 3 && plain[2].label == "Write" && plain[2].args.size() == 3 && plain[2].args[1].label == "file" &&
              plain[2].args[1].path == RendererPathKind::None,
          "without hints, what the delegate says");
}

USDCC_TEST(renderer_hints_of_cycles) {
    const std::string hintsFile = std::string(USDCC_TEST_DATA_DIR) + "/../deps/usd-plugins/hints/HdCyclesPlugin.json";
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(readFile(hintsFile), &problem);
    CHECK(hints.has_value(), "%s is a hints file (%s)", hintsFile.c_str(), problem.c_str());
    if (!hints) return;
    CHECK(hints->renderer == "HdCyclesPlugin", "for hdCycles (%s)", hints->renderer.c_str());

    const JsValue root = JsParseString(readFile(std::string(USDCC_TEST_DATA_DIR) + "/cycles/renderer_setting_keys.json"));
    std::vector<std::string> keys;
    if (root.IsObject() && root.GetJsObject().count("keys") && root.GetJsObject().at("keys").IsArray()) {
        for (const JsValue& key : root.GetJsObject().at("keys").GetJsArray()) keys.push_back(key.GetString());
    }
    CHECK(keys.size() > 50, "the keys the hints were written for (%zu)", keys.size());
    const usdcc::usd::RendererHintsDrift drift = usdcc::usd::rendererHintsDrift(*hints, keys);
    CHECK(drift.ungrouped.empty(), "every setting is in a group; not: %s", joined(drift.ungrouped).c_str());
    CHECK(drift.unused.empty(), "every key of the hints is a setting; not: %s", joined(drift.unused).c_str());

    std::vector<RendererSettingInfo> settings;
    for (const std::string& key : keys) settings.push_back({TfToken(key), key, SettingType::Int, VtValue(0)});
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(*hints, settings, &groups);
    CHECK(!laid.empty() && laid.front().key == "cycles:samples" && laid.front().group == "Sampling",
          "the sample count comes first, in Sampling (%s)", laid.empty() ? "" : laid.front().key.GetText());
    const RendererSettingInfo* diffuse = find(laid, "cycles:integrator:max_diffuse_bounce");
    CHECK(diffuse && diffuse->group == "Light Paths:Max Bounces" && !diffuse->help.empty(),
          "a bounce count is where Blender has it, with Blender's description");
    bool topOpen = !groups.empty();
    bool advancedFolded = false;
    for (const RendererSettingGroup& group : groups) {
        if (group.name.find(':') == std::string::npos) topOpen = topOpen && group.expanded;
        advancedFolded = advancedFolded || (group.name == "Sampling:Advanced" && !group.expanded);
    }
    CHECK(topOpen && advancedFolded && groups.front().name == "Sampling",
          "the groups inside no other start open, and Sampling's Advanced folded, as in Blender: %s", namesOf(groups).c_str());
}

// The hints of the Arnold pack, written by hand, against the keys hdArnold lists in usdcc
// (tools/renderer_setting_keys.py writes them): a setting left out or a key that names
// nothing shows here.
USDCC_TEST(renderer_hints_of_arnold) {
    const std::string hintsFile = std::string(USDCC_TEST_DATA_DIR) + "/../deps/usd-plugins/hints/HdArnoldRendererPlugin.json";
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(readFile(hintsFile), &problem);
    CHECK(hints.has_value(), "%s is a hints file (%s)", hintsFile.c_str(), problem.c_str());
    if (!hints) return;
    CHECK(hints->renderer == "HdArnoldRendererPlugin", "for hdArnold (%s)", hints->renderer.c_str());

    const JsValue root = JsParseString(readFile(std::string(USDCC_TEST_DATA_DIR) + "/arnold/renderer_setting_keys.json"));
    std::vector<std::string> keys;
    if (root.IsObject() && root.GetJsObject().count("keys") && root.GetJsObject().at("keys").IsArray()) {
        for (const JsValue& key : root.GetJsObject().at("keys").GetJsArray()) keys.push_back(key.GetString());
    }
    CHECK(keys.size() > 40, "the keys the hints were written for (%zu)", keys.size());
    const usdcc::usd::RendererHintsDrift drift = usdcc::usd::rendererHintsDrift(*hints, keys);
    CHECK(drift.ungrouped.empty(), "every setting is in a group; not: %s", joined(drift.ungrouped).c_str());
    CHECK(drift.unused.empty(), "every key of the hints is a setting; not: %s", joined(drift.unused).c_str());

    // With hdArnold's defaults for the two the checks below look at.
    std::vector<RendererSettingInfo> settings;
    for (const std::string& key : keys) {
        settings.push_back({TfToken(key), key, SettingType::Int, VtValue(key == "threads" ? -1 : key == "log:verbosity" ? 2
                                                                                                                        : 0)});
    }
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(*hints, settings, &groups);
    CHECK(!laid.empty() && laid.front().key == "AA_samples" && laid.front().group == "Sampling" && !laid.front().hasRange,
          "the camera samples come first, in Sampling, with no range: they go below zero (%s)",
          laid.empty() ? "" : laid.front().key.GetText());
    const RendererSettingInfo* verbosity = find(laid, "log:verbosity");
    CHECK(verbosity && verbosity->group == "Diagnostics" && verbosity->hasRange && verbosity->minimum == 0.0 && verbosity->maximum == 5.0,
          "the log's verbosity is from 0 to 5");
    const RendererSettingInfo* ignored = find(laid, "ignore_textures");
    const RendererSettingInfo* threads = find(laid, "threads");
    CHECK(ignored && ignored->group == "Diagnostics:Ignore" && threads && threads->group == "System" && !threads->hasRange,
          "what a render leaves out is in Diagnostics, and the threads, which go below zero, in System");
    bool ignoreFolded = false;
    for (const RendererSettingGroup& group : groups) ignoreFolded = ignoreFolded || (group.name == "Diagnostics:Ignore" && !group.expanded);
    CHECK(ignoreFolded, "the long list of what to leave out starts folded: %s", namesOf(groups).c_str());
}

// A hints file that names a schema: the schema's attributes are options of the renderer,
// shown after what the delegate lists, in the groups the schema gives them.
USDCC_TEST(renderer_hints_schema) {
    std::string problem;
    const std::optional<RendererHints> named = parseRendererHints(R"({"renderer": ["A", "B"], "schema": "ShapingAPI"})", &problem);
    CHECK(named && named->renderer == "A" && named->renderers == (std::vector<std::string>{"A", "B"}) && named->schema == "ShapingAPI" &&
              named->schemaExcept.empty(),
          "one file for two renderers, with a schema by name (%s)", problem.c_str());
    const std::optional<RendererHints> excepted =
        parseRendererHints(R"({"renderer": "A", "schema": {"name": "ShapingAPI", "except": ["inputs:shaping:ies:*"]}})", &problem);
    CHECK(excepted && excepted->renderers == (std::vector<std::string>{"A"}) && excepted->schema == "ShapingAPI" &&
              excepted->schemaExcept == (std::vector<std::string>{"inputs:shaping:ies:*"}),
          "a schema with the attributes it leaves out (%s)", problem.c_str());
    for (const char* broken : {R"({"renderer": []})", R"({"renderer": ["A", 2]})", R"({"renderer": "A", "schema": 3})",
                               R"({"renderer": "A", "schema": {"except": []}})",
                               R"({"renderer": "A", "schema": {"name": "S", "except": "x"}})"}) {
        CHECK(!parseRendererHints(broken, &problem) && !problem.empty(), "not a hints file: %s", broken);
    }
    if (!named || !excepted) return;

    // UsdLux's ShapingAPI: three numbers, a color, a number, a file without a default and a switch.
    const std::vector<RendererSettingInfo> options = usdcc::usd::rendererSchemaOptions(*named);
    std::vector<std::string> keys;
    for (const RendererSettingInfo& option : options) keys.push_back(option.key.GetString());
    CHECK(joined(keys) ==
              "inputs:shaping:cone:angle, inputs:shaping:cone:softness, inputs:shaping:focus, "
              "inputs:shaping:ies:angleScale, inputs:shaping:ies:normalize",
          "the attributes with a default a setting can have, in the schema's order: %s", joined(keys).c_str());
    const RendererSettingInfo* angle = find(options, "inputs:shaping:cone:angle");
    CHECK(angle && angle->option && angle->label == "Cone Angle" && angle->group == "Shaping" && angle->type == SettingType::Float &&
              angle->defaultValue == VtValue(90.0f) && !angle->help.empty() && !angle->hasRange,
          "an option has the schema's display name, group, documentation and default");
    const RendererSettingInfo* normalize = find(options, "inputs:shaping:ies:normalize");
    CHECK(normalize && normalize->type == SettingType::Bool && normalize->defaultValue == VtValue(false), "a switch is one too");
    CHECK(usdcc::usd::rendererSchemaOptions(*excepted).size() == 3, "without those the hints leave out");
    RendererHints unknown = *named;
    unknown.schema = "NoSuchAPI";
    CHECK(usdcc::usd::rendererSchemaOptions(unknown).empty() && usdcc::usd::rendererSchemaOptions((RendererHints())).empty(),
          "nothing for a schema OpenUSD doesn't know, or for none");

    // UsdGeom's GeomModelAPI: a token with its allowed values is a choice.
    RendererHints model;
    model.schema = "GeomModelAPI";
    const std::vector<RendererSettingInfo> modelOptions = usdcc::usd::rendererSchemaOptions(model);
    const RendererSettingInfo* drawMode = find(modelOptions, "model:drawMode");
    CHECK(drawMode && drawMode->type == SettingType::Choice && drawMode->defaultValue == VtValue(TfToken("inherited")) &&
              std::find(drawMode->choices.begin(), drawMode->choices.end(), "cards") != drawMode->choices.end(),
          "a token with allowed values is a choice of them");

    // Laid out: the hints' groups first, an option in a group the hints have too after the
    // settings that group names, the groups options come with after those, the groups inside
    // one group together, and a setting in no group last.
    const std::optional<RendererHints> hints = parseRendererHints(R"({"renderer": "R", "groups": [
        {"name": "Sampling", "keys": ["samples"]},
        {"name": "Render:Baking", "expanded": false}],
        "settings": {"ri:a": {"label": "A"}}})");
    if (!hints) return;
    const auto option = [](const char* key, const char* group, const char* help) {
        RendererSettingInfo info{TfToken(key), key, SettingType::Int, VtValue(0)};
        info.group = group;
        info.help = help;
        info.option = true;
        return info;
    };
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(
        *hints,
        {{TfToken("plain"), "Plain", SettingType::Int, VtValue(0)}, {TfToken("samples"), "Samples", SettingType::Int, VtValue(0)}, option("ri:a", "Sampling", "From the schema."), option("ri:limit", "Render:Limits", ""), option("ri:stat", "Statistics", ""), option("ri:bake", "Render:Baking", ""), option("ri:deep", "Render:Deep", "")},
        &groups);
    std::vector<std::string> order;
    for (const RendererSettingInfo& setting : laid) order.push_back(setting.key.GetString() + " in " + setting.group);
    CHECK(joined(order) ==
              "samples in Sampling, ri:a in Sampling, ri:bake in Render:Baking, ri:limit in Render:Limits, "
              "ri:deep in Render:Deep, ri:stat in Statistics, plain in Other",
          "where each goes: %s", joined(order).c_str());
    CHECK(namesOf(groups) == "Sampling, Render, Render:Baking (folded), Render:Limits, Render:Deep, Statistics, Other",
          "the groups, a schema's folded where the hints say so: %s", namesOf(groups).c_str());
    const RendererSettingInfo* relabelled = find(laid, "ri:a");
    CHECK(relabelled && relabelled->label == "A" && relabelled->help == "From the schema." && relabelled->option,
          "the hints' label on an option, which keeps the schema's help");
}

// The hints of the RenderMan pack: one file for hdPrman's four delegates, with the options
// of RenderMan's own schema. The schema is in the pack, so what is checked here is the file.
USDCC_TEST(renderer_hints_of_renderman) {
    const std::string hintsFile = std::string(USDCC_TEST_DATA_DIR) + "/../deps/usd-plugins/hints/HdPrmanLoaderRendererPlugin.json";
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(readFile(hintsFile), &problem);
    CHECK(hints.has_value(), "%s is a hints file (%s)", hintsFile.c_str(), problem.c_str());
    if (!hints) return;
    CHECK(hints->renderers.size() == 4 && hints->renderer == "HdPrmanLoaderRendererPlugin" && hints->schema == "PxrOptionsAPI",
          "for RIS and the three XPU delegates, with PxrOptionsAPI's options (%zu, %s)", hints->renderers.size(), hints->schema.c_str());
    CHECK(joined(hints->schemaExcept) == "ri:hider:maxsamples, ri:Ri:PixelVariance",
          "without the two options hdPrman lists as its own settings: %s", joined(hints->schemaExcept).c_str());

    // What hdPrman lists, and an option of each kind of group: one the hints place, one
    // they only fold, one they don't know.
    const auto option = [](const char* key, const char* group) {
        RendererSettingInfo info{TfToken(key), key, SettingType::Int, VtValue(0)};
        info.group = group;
        info.option = true;
        return info;
    };
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(
        *hints,
        {{TfToken("convergedSamplesPerPixel"), "Max Samples", SettingType::Int, VtValue(0)},
         {TfToken("convergedVariance"), "Variance Threshold", SettingType::Float, VtValue(0.001f)},
         {TfToken("disableMotionBlur"), "Disable Motion Blur", SettingType::Bool, VtValue(false)},
         option("ri:hider:minsamples", "Sampling"),
         option("ri:hider:bakemode", "Render:Baking"),
         option("ri:limits:threads", "Render:Limits"),
         option("ri:new:thing", "New")},
        &groups);
    CHECK(laid.size() == 7 && laid[0].key == "convergedSamplesPerPixel" && laid[3].key == "ri:hider:minsamples" &&
              laid[3].group == "Sampling" && !laid[0].help.empty() && laid.back().group == "New",
          "hdPrman's own settings lead Sampling, the schema's follow, and a group the hints don't know comes last");
    CHECK(namesOf(groups) == "Sampling, Render, Render:Limits, Render:Baking (folded), New", "the groups: %s", namesOf(groups).c_str());
}

// A text setting with choices is a list to pick from, while the delegate's default is one
// of them.
USDCC_TEST(renderer_hints_choices) {
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(R"({"renderer": "R", "settings": {
        "r:mode": {"label": "Mode", "choices": ["auto", "on", "off"]},
        "r:token": {"choices": ["a", "b"]},
        "r:other": {"choices": ["x", "y"]},
        "r:count": {"choices": ["1", "2"]}}})",
                                                                  &problem);
    CHECK(hints.has_value(), "choices in a hints file (%s)", problem.c_str());
    CHECK(!parseRendererHints(R"({"renderer": "R", "settings": {"k": {"choices": "auto"}}})", &problem) &&
              !parseRendererHints(R"({"renderer": "R", "settings": {"k": {"choices": ["a", 1]}}})", &problem),
          "choices that aren't a list of texts are refused");
    if (!hints) return;
    const std::vector<RendererSettingInfo> laid =
        applyRendererHints(*hints, {{TfToken("r:mode"), "Mode (auto, on, off)", SettingType::String, VtValue(std::string("auto"))},
                                    {TfToken("r:token"), "Token", SettingType::String, VtValue(TfToken("b"))},
                                    {TfToken("r:other"), "Other", SettingType::String, VtValue(std::string("z"))},
                                    {TfToken("r:count"), "Count", SettingType::Int, VtValue(1)}});
    const RendererSettingInfo* mode = find(laid, "r:mode");
    const RendererSettingInfo* token = find(laid, "r:token");
    const RendererSettingInfo* other = find(laid, "r:other");
    const RendererSettingInfo* count = find(laid, "r:count");
    CHECK(mode && mode->type == SettingType::Choice && mode->choices == (std::vector<std::string>{"auto", "on", "off"}) &&
              mode->label == "Mode",
          "a text is a choice of what the hints list");
    CHECK(token && token->type == SettingType::Choice && token->choices.size() == 2, "a token too");
    CHECK(other && other->type == SettingType::String && other->choices.empty(), "not one whose default isn't among them");
    CHECK(count && count->type == SettingType::Int && count->choices.empty(), "nor a number");
}

// The hints of the PrismRT pack, written from the labels hdPrism gives its settings,
// against the keys it lists in usdcc.
USDCC_TEST(renderer_hints_of_prismrt) {
    const std::string hintsFile = std::string(USDCC_TEST_DATA_DIR) + "/../deps/usd-plugins/hints/HdPrismRendererPlugin.json";
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(readFile(hintsFile), &problem);
    CHECK(hints.has_value(), "%s is a hints file (%s)", hintsFile.c_str(), problem.c_str());
    if (!hints) return;
    CHECK(hints->renderer == "HdPrismRendererPlugin", "for hdPrism (%s)", hints->renderer.c_str());

    const JsValue root = JsParseString(readFile(std::string(USDCC_TEST_DATA_DIR) + "/prismrt/renderer_setting_keys.json"));
    std::vector<std::string> keys;
    if (root.IsObject() && root.GetJsObject().count("keys") && root.GetJsObject().at("keys").IsArray()) {
        for (const JsValue& key : root.GetJsObject().at("keys").GetJsArray()) keys.push_back(key.GetString());
    }
    CHECK(keys.size() > 70, "the keys the hints were written for (%zu)", keys.size());
    const usdcc::usd::RendererHintsDrift drift = usdcc::usd::rendererHintsDrift(*hints, keys);
    CHECK(drift.ungrouped.empty(), "every setting is in a group; not: %s", joined(drift.ungrouped).c_str());
    CHECK(drift.unused.empty(), "every key of the hints is a setting; not: %s", joined(drift.unused).c_str());

    // As texts with hdPrism's default for the one the checks below look at.
    std::vector<RendererSettingInfo> settings;
    for (const std::string& key : keys) {
        settings.push_back({TfToken(key), key, SettingType::String, VtValue(std::string(key == "prism:device:type" ? "auto" : ""))});
    }
    settings.push_back({TfToken("prism:geometry:later"), "Geometry: Later", SettingType::Int, VtValue(0)});
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(*hints, settings, &groups);
    const RendererSettingInfo* device = find(laid, "prism:device:type");
    CHECK(device && device->group == "Device" && device->label == "Device" && device->type == SettingType::Choice &&
              std::find(device->choices.begin(), device->choices.end(), "metal") != device->choices.end(),
          "the device is a choice, without the list in its label");
    const RendererSettingInfo* samples = find(laid, "prism:sampling:samples");
    CHECK(!laid.empty() && laid.front().key == "prism:sampling:samples" && samples && samples->label == "Samples" && !samples->help.empty(),
          "the samples come first, with what the label had in brackets as the description");
    const RendererSettingInfo* cache = find(laid, "prism:device:cacheBudgetGB");
    const RendererSettingInfo* later = find(laid, "prism:geometry:later");
    CHECK(cache && cache->group == "Device:Caches" && later && later->group == "Geometry",
          "the caches are a group inside Device, and a setting a later PrismRT adds is in its key's group");
    bool topOpen = !groups.empty();
    bool cachesFolded = false;
    for (const RendererSettingGroup& group : groups) {
        if (group.name.find(':') == std::string::npos) topOpen = topOpen && group.expanded;
        cachesFolded = cachesFolded || (group.name == "Device:Caches" && !group.expanded);
    }
    CHECK(topOpen && cachesFolded && groups.front().name == "Sampling", "the caches start folded: %s", namesOf(groups).c_str());
}

// The hints of the MoonRay pack, written by hand: one file for hdMoonray's two delegates,
// against the keys the Arras one lists in usdcc. The in-process one lists fewer of the same.
USDCC_TEST(renderer_hints_of_moonray) {
    const std::string hintsFile = std::string(USDCC_TEST_DATA_DIR) + "/../deps/usd-plugins/hints/HdMoonrayRendererPlugin.json";
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(readFile(hintsFile), &problem);
    CHECK(hints.has_value(), "%s is a hints file (%s)", hintsFile.c_str(), problem.c_str());
    if (!hints) return;
    CHECK(joined(hints->renderers) == "HdMoonrayRendererPlugin, HdMoonrayRendererDebugPlugin", "for both delegates: %s",
          joined(hints->renderers).c_str());

    const JsValue root = JsParseString(readFile(std::string(USDCC_TEST_DATA_DIR) + "/moonray/renderer_setting_keys.json"));
    std::vector<std::string> keys;
    if (root.IsObject() && root.GetJsObject().count("keys") && root.GetJsObject().at("keys").IsArray()) {
        for (const JsValue& key : root.GetJsObject().at("keys").GetJsArray()) keys.push_back(key.GetString());
    }
    CHECK(keys.size() > 25, "the keys the hints were written for (%zu)", keys.size());
    const usdcc::usd::RendererHintsDrift drift = usdcc::usd::rendererHintsDrift(*hints, keys);
    CHECK(drift.ungrouped.empty(), "every setting is in a group; not: %s", joined(drift.ungrouped).c_str());
    CHECK(drift.unused.empty(), "every key of the hints is a setting; not: %s", joined(drift.unused).c_str());

    // With hdMoonray's defaults for those the checks below look at, and a scene variable
    // a later patch could add.
    std::vector<RendererSettingInfo> settings;
    for (const std::string& key : keys) {
        VtValue value(0);
        if (key == "executionMode") value = VtValue(std::string("auto"));
        if (key == "moonray:sceneVariable:sampling_mode") value = VtValue(std::string("uniform"));
        if (key == "logLevel") value = VtValue(1);
        settings.push_back({TfToken(key), key, value.IsHolding<std::string>() ? SettingType::String : SettingType::Int, value});
    }
    settings.push_back({TfToken("moonray:sceneVariable:later"), "Later", SettingType::Int, VtValue(0)});
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(*hints, settings, &groups);
    const RendererSettingInfo* mode = find(laid, "moonray:sceneVariable:sampling_mode");
    CHECK(!laid.empty() && mode == &laid.front() && mode->group == "Sampling" && mode->type == SettingType::Choice &&
              mode->choices == (std::vector<std::string>{"uniform", "adaptive"}),
          "the sampling mode comes first, a choice of MoonRay's two");
    const RendererSettingInfo* execution = find(laid, "executionMode");
    const RendererSettingInfo* level = find(laid, "logLevel");
    CHECK(execution && execution->group == "System" && execution->type == SettingType::Choice && execution->choices.size() == 4 && level &&
              level->group == "Diagnostics" && level->hasRange && level->minimum == 1.0 && level->maximum == 5.0,
          "the execution mode is a choice, and the log level from 1 to 5");
    const RendererSettingInfo* pruned = find(laid, "pruneVolume");
    const RendererSettingInfo* later = find(laid, "moonray:sceneVariable:later");
    CHECK(pruned && pruned->group == "Scene:Prune" && pruned->label == "Volumes" && later && later->group == "Scene Variables",
          "what is pruned is a group inside Scene, and a scene variable the hints don't know has a group of its own");
    bool pruneFolded = false;
    for (const RendererSettingGroup& group : groups) pruneFolded = pruneFolded || (group.name == "Scene:Prune" && !group.expanded);
    CHECK(pruneFolded && namesOf(groups).find("Sampling, Sampling:Adaptive, Ray Depth, Denoise, Scene, Scene:Prune (folded)") == 0,
          "the groups: %s", namesOf(groups).c_str());
}

// The hints of the Gatling pack, written by hand, against the keys hdGatling's source
// declares: no delegate listed them, since Gatling doesn't run where the hints were written.
USDCC_TEST(renderer_hints_of_gatling) {
    const std::string hintsFile = std::string(USDCC_TEST_DATA_DIR) + "/../deps/usd-plugins/hints/HdGatlingRendererPlugin.json";
    std::string problem;
    const std::optional<RendererHints> hints = parseRendererHints(readFile(hintsFile), &problem);
    CHECK(hints.has_value(), "%s is a hints file (%s)", hintsFile.c_str(), problem.c_str());
    if (!hints) return;
    CHECK(hints->renderer == "HdGatlingRendererPlugin", "for hdGatling (%s)", hints->renderer.c_str());

    const JsValue root = JsParseString(readFile(std::string(USDCC_TEST_DATA_DIR) + "/gatling/renderer_setting_keys.json"));
    std::vector<std::string> keys;
    if (root.IsObject() && root.GetJsObject().count("keys") && root.GetJsObject().at("keys").IsArray()) {
        for (const JsValue& key : root.GetJsObject().at("keys").GetJsArray()) keys.push_back(key.GetString());
    }
    CHECK(keys.size() > 12, "the keys the hints were written for (%zu)", keys.size());
    const usdcc::usd::RendererHintsDrift drift = usdcc::usd::rendererHintsDrift(*hints, keys);
    CHECK(drift.ungrouped.empty(), "every setting is in a group; not: %s", joined(drift.ungrouped).c_str());
    CHECK(drift.unused.empty(), "every key of the hints is a setting; not: %s", joined(drift.unused).c_str());

    // With hdGatling's one sample for a pixel, and the setting only a debug build of it lists.
    std::vector<RendererSettingInfo> settings;
    for (const std::string& key : keys) settings.push_back({TfToken(key), key, SettingType::Int, VtValue(key == "spp" ? 1 : 0)});
    settings.push_back({TfToken("progressive-accumulation"), "Progressive accumulation", SettingType::Bool, VtValue(true)});
    std::vector<RendererSettingGroup> groups;
    const std::vector<RendererSettingInfo> laid = applyRendererHints(*hints, settings, &groups);
    const RendererSettingInfo* samples = find(laid, "spp");
    const RendererSettingInfo* roulette = find(laid, "rr-inv-min-term-prob");
    const RendererSettingInfo* debug = find(laid, "progressive-accumulation");
    CHECK(!laid.empty() && samples == &laid.front() && samples->group == "Sampling" && samples->hasRange && samples->minimum == 1.0,
          "the samples come first, one at least");
    CHECK(roulette && roulette->group == "Bounces" && debug && debug->group == usdcc::usd::kOtherRendererSettings,
          "the roulette is with the bounces, and what the hints leave out is in Other");
    CHECK(namesOf(groups) == "Sampling, Bounces, Volumes, Camera, Scene, Materials, Other", "the groups: %s", namesOf(groups).c_str());
}
