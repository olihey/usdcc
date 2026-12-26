// usdcc::core::Settings (docs/done/SETTINGS.md): defining settings, typed and
// checked values, defaults and reset, change notifications, loading from a
// backend (including values that no longer fit) and the category order the
// Settings dialog lists. Each test uses its own registry, not the app's.
#include "test_harness.h"

#include "usdcc/core/settings.h"

#include <memory>
#include <string>
#include <vector>

using usdcc::core::MemorySettingsBackend;
using usdcc::core::SettingDefinition;
using usdcc::core::Settings;
using usdcc::core::SettingType;
using usdcc::core::SettingValue;

namespace {

SettingDefinition color(const std::string& key, const std::string& category = "Appearance") {
    return {.key = key, .category = category, .label = "Accent", .type = SettingType::Color, .defaultValue = std::string("#3d8bfd")};
}

SettingDefinition percent(const std::string& key) {
    return {.key = key, .category = "Appearance", .group = "Interface", .type = SettingType::Int, .defaultValue = 100, .minimum = 80, .maximum = 200};
}

}  // namespace

USDCC_TEST(settings_values) {
    Settings settings;
    CHECK(settings.define(color("Appearance/accent")), "a color setting is defined");
    CHECK(settings.get<std::string>("Appearance/accent") == "#3d8bfd", "starts at its default");
    CHECK(settings.isDefault("Appearance/accent"), "and is the default");

    std::vector<std::string> changes;
    auto connection = settings.changed.connect([&changes](const std::string& key) { changes.push_back(key); });

    CHECK(settings.setValue("Appearance/accent", std::string("#E5484D")), "a valid color is accepted");
    CHECK(settings.get<std::string>("Appearance/accent") == "#e5484d", "colors are stored in lower case");
    CHECK(!settings.isDefault("Appearance/accent"), "no longer the default");
    CHECK(changes.size() == 1 && changes[0] == "Appearance/accent", "changed() fired once (%zu)", changes.size());
    CHECK(settings.setValue("Appearance/accent", std::string("#e5484d")), "setting the same value succeeds");
    CHECK(changes.size() == 1, "but announces nothing (%zu)", changes.size());

    for (const SettingValue& bad : {SettingValue(std::string("red")), SettingValue(std::string("#12345")),
                                    SettingValue(std::string("#gggggg")), SettingValue(42), SettingValue(true)}) {
        CHECK(!settings.setValue("Appearance/accent", bad), "an invalid color is rejected");
    }
    CHECK(settings.get<std::string>("Appearance/accent") == "#e5484d", "rejected values change nothing");
    CHECK(!settings.setValue("Appearance/unknown", std::string("#000000")), "an unknown key is rejected");

    settings.define(percent("Appearance/scale"));
    CHECK(settings.setValue("Appearance/scale", 150), "an int in range is accepted");
    CHECK(settings.setValue("Appearance/scale", 120.0), "a whole double is accepted for an int");
    CHECK(settings.get<int>("Appearance/scale") == 120, "and stored as an int (got %d)", settings.get<int>("Appearance/scale"));
    CHECK(!settings.setValue("Appearance/scale", 250), "out of range is rejected");
    CHECK(!settings.setValue("Appearance/scale", 120.5), "a fractional double is rejected for an int");
    CHECK(settings.get<int>("Appearance/scale") == 120, "rejected values change nothing");

    settings.define({.key = "Viewport/fov", .category = "Viewport", .type = SettingType::Float, .defaultValue = 50.0});
    CHECK(settings.setValue("Viewport/fov", 35), "an int is accepted for a float");
    CHECK(settings.get<double>("Viewport/fov") == 35.0, "and stored as a double");

    settings.define({.key = "Viewport/mode", .category = "Viewport", .type = SettingType::Choice, .defaultValue = std::string("Lit"), .choices = {"Lit", "Wireframe"}});
    CHECK(settings.setValue("Viewport/mode", std::string("Wireframe")), "one of the choices is accepted");
    CHECK(!settings.setValue("Viewport/mode", std::string("Unlit")), "anything else is rejected");

    settings.define({.key = "Viewport/grid", .category = "Viewport", .type = SettingType::Bool, .defaultValue = true});
    CHECK(!settings.setValue("Viewport/grid", 1), "an int is not a bool");
    CHECK(settings.setValue("Viewport/grid", false) && !settings.get<bool>("Viewport/grid", true), "a bool is");

    changes.clear();
    settings.reset("Appearance/accent");
    CHECK(settings.isDefault("Appearance/accent") && changes.size() == 1, "reset() restores the default and announces it");
    settings.resetCategory("Viewport");
    CHECK(settings.isDefault("Viewport/fov") && settings.isDefault("Viewport/mode") && settings.isDefault("Viewport/grid"),
          "resetCategory() resets the whole category");
    CHECK(!settings.isDefault("Appearance/scale"), "and only that category");

    CHECK(settings.get<int>("Appearance/accent", -1) == -1, "get<T>() of another type gives the fallback");
    CHECK(settings.get<std::string>("Nothing/here", "x") == "x", "get<T>() of an unknown key gives the fallback");
}

USDCC_TEST(settings_reorder) {
    Settings settings;
    for (const char* key : {"A/one", "B/x", "A/two", "A/three", "B/y"}) {
        settings.define({.key = key, .category = "A", .type = SettingType::Int, .defaultValue = 1});
    }
    settings.setValue("A/three", 3);
    const usdcc::core::SettingDefinition* three = settings.definition("A/three");
    int signals = 0;
    auto defined = settings.defined.connect([&signals](const std::string&) { ++signals; });
    auto changed = settings.changed.connect([&signals](const std::string&) { ++signals; });
    const auto order = [&settings]() {
        std::string keys;
        for (const usdcc::core::SettingDefinition* definition : settings.definitions()) keys += definition->key + " ";
        return keys;
    };
    settings.reorder({"A/three", "A/none", "A/one", "A/three", "A/two"});
    CHECK(order() == "A/three B/x A/one A/two B/y ", "the keys named are in that order, in the places they had: %s", order().c_str());
    CHECK(settings.get<int>("A/three") == 3 && settings.definition("A/three") == three && signals == 0,
          "with their values and definitions, and nothing is announced");
    settings.reorder({});
    settings.reorder({"B/y"});
    CHECK(order() == "A/three B/x A/one A/two B/y ", "none and one change nothing: %s", order().c_str());
}

USDCC_TEST(settings_definitions) {
    Settings settings;
    CHECK(!settings.define({.key = "", .category = "A", .type = SettingType::Bool, .defaultValue = false}),
          "a definition without a key is refused");
    CHECK(!settings.define({.key = "A/b", .category = "", .type = SettingType::Bool, .defaultValue = false}),
          "a definition without a category is refused");
    CHECK(!settings.define({.key = "A/b", .category = "A", .type = SettingType::Int, .defaultValue = 500, .minimum = 0, .maximum = 10}),
          "a default out of its own range is refused");
    CHECK(!settings.define({.key = "A/b", .category = "A", .type = SettingType::Choice, .defaultValue = std::string("x"), .choices = {"y"}}),
          "a default that isn't one of its choices is refused");
    CHECK(!settings.contains("A/b"), "nothing was defined");

    int defined = 0;
    auto connection = settings.defined.connect([&defined](const std::string&) { ++defined; });
    settings.define(color("Shortcuts/x", "Shortcuts"));
    settings.define(percent("Appearance/scale"));
    settings.define(color("Appearance/accent"));
    CHECK(defined == 3, "defined() fired for each (%d)", defined);
    const std::vector<std::string> categories = settings.categories();
    CHECK(categories == std::vector<std::string>({"Shortcuts", "Appearance"}), "categories in first-defined order");
    CHECK(settings.definitions("Appearance").size() == 2 && settings.definitions().size() == 3,
          "definitions() per category and in all");
    CHECK(settings.definitions("Appearance")[0]->key == "Appearance/scale", "in definition order");

    settings.setValue("Appearance/scale", 150);
    SettingDefinition redefined = percent("Appearance/scale");
    redefined.label = "UI scale";
    CHECK(settings.define(redefined), "a key can be defined again");
    CHECK(settings.definition("Appearance/scale")->label == "UI scale", "which replaces its description");
    CHECK(settings.get<int>("Appearance/scale") == 150, "and keeps a value that still fits");
    CHECK(settings.definitions().size() == 3, "without adding a setting");
    redefined.maximum = 120;
    settings.define(redefined);
    CHECK(settings.get<int>("Appearance/scale") == 100, "a value that no longer fits falls back to the default");

    SettingType type{};
    CHECK(usdcc::core::parseSettingType("shortcut", &type) && type == SettingType::Shortcut, "type names parse");
    CHECK(!usdcc::core::parseSettingType("colour", &type), "unknown type names don't");
    CHECK(usdcc::core::settingTypeName(SettingType::Color) == "color", "and print");
    CHECK(usdcc::core::parseSettingType("folder", &type) && type == SettingType::Folder, "folder too");
    CHECK(usdcc::core::parseSettingType("folders", &type) && type == SettingType::FolderList &&
              usdcc::core::settingTypeName(SettingType::FolderList) == "folders",
          "and a list of folders");
}

// A mouse binding (usdcc/core/mouse_binding.h), and a definition's own rule.
USDCC_TEST(settings_mouse_binding_and_refuses) {
    Settings settings;
    SettingType type{};
    CHECK(usdcc::core::parseSettingType("mouse", &type) && type == SettingType::MouseBinding &&
              usdcc::core::settingTypeName(SettingType::MouseBinding) == "mouse",
          "the type has a name");
    CHECK(!settings.define({.key = "A/bad", .category = "A", .type = SettingType::MouseBinding, .defaultValue = std::string("Alt")}),
          "a default that's no binding is refused");
    int refusals = 0;
    CHECK(settings.define({.key = "A/drag",
                           .category = "A",
                           .type = SettingType::MouseBinding,
                           .defaultValue = std::string("middle"),
                           .refuses =
                               [&refusals](const usdcc::core::SettingValue& value) {
                                   ++refusals;
                                   return std::get<std::string>(value) == "Left" ? std::string("Not the left button.") : std::string();
                               }}),
          "a mouse binding");
    CHECK(settings.get<std::string>("A/drag") == "Middle", "the default is stored as a binding is written");
    CHECK(settings.setValue("A/drag", std::string("shift + ALT+right")) && settings.get<std::string>("A/drag") == "Shift+Alt+Right",
          "so is a value");
    CHECK(!settings.setValue("A/drag", std::string("Alt+Wheel")) && !settings.setValue("A/drag", 3),
          "what's no binding is refused");
    int changes = 0;
    auto connection = settings.changed.connect([&changes](const std::string&) { ++changes; });
    CHECK(!settings.setValue("A/drag", std::string("Left")) && settings.get<std::string>("A/drag") == "Shift+Alt+Right" && changes == 0,
          "and what the definition refuses, with nothing changed");
    CHECK(settings.setValue("A/drag", std::string("")) && settings.get<std::string>("A/drag").empty() && changes == 1,
          "nothing is a binding to nothing");
    refusals = 0;
    CHECK(settings.setValue("A/drag", std::string("Middle")) && refusals == 0, "the default isn't asked about");

    // A stored value the definition refuses is the default.
    auto backend = std::make_unique<usdcc::core::MemorySettingsBackend>();
    backend->write(*settings.definition("A/drag"), std::string("Left"));
    settings.setBackend(std::move(backend));
    CHECK(settings.get<std::string>("A/drag") == "Middle", "a stored value that is refused falls back to the default");
}

USDCC_TEST(settings_folder_list) {
    Settings settings;
    CHECK(settings.define({.key = "A/folders", .category = "A", .type = SettingType::FolderList, .defaultValue = std::string(), .fixedFolders = {{.label = "Always", .folder = "C:/always"}}}),
          "a folder list setting, with a fixed folder");
    CHECK(settings.get<std::string>("A/folders").empty(), "the fixed folder isn't part of its value");
    CHECK(settings.setValue("A/folders", std::string("C:/a;D:/b c")) && settings.get<std::string>("A/folders") == "C:/a;D:/b c",
          "it holds folders separated by ';'");
    CHECK(!settings.setValue("A/folders", 1), "and only text");
}

USDCC_TEST(settings_action) {
    Settings settings;
    int runs = 0;
    CHECK(settings.define({.key = "A/clear", .category = "A", .type = SettingType::Action, .defaultValue = std::string("Clear Cache"), .action = [&runs]() { ++runs; }}),
          "an action: a button");
    CHECK(settings.get<std::string>("A/clear") == "Clear Cache", "its value is the button's text");
    CHECK(!settings.setValue("A/clear", std::string("Other")) && settings.get<std::string>("A/clear") == "Clear Cache",
          "which can't be set");
    CHECK(settings.isDefault("A/clear"), "so there's nothing to reset");
    settings.definition("A/clear")->action();
    CHECK(runs == 1, "it runs what it was given");
    SettingType type{};
    CHECK(usdcc::core::parseSettingType("action", &type) && type == SettingType::Action &&
              usdcc::core::settingTypeName(SettingType::Action) == "action",
          "its type name");
}

USDCC_TEST(settings_folder_and_next_start) {
    Settings settings;
    CHECK(settings.define({.key = "A/folder", .category = "A", .type = SettingType::Folder, .defaultValue = std::string("C:/x")}),
          "a folder setting");
    CHECK(settings.setValue("A/folder", std::string("C:/y")) && settings.get<std::string>("A/folder") == "C:/y", "holds a path");
    CHECK(!settings.setValue("A/folder", 3), "and only text");
    CHECK(!settings.isPendingNextStart("A/folder"), "without the flag, a change is never pending");

    settings.define({.key = "A/later", .category = "A", .type = SettingType::Bool, .defaultValue = false, .appliesAtNextStart = true});
    CHECK(!settings.isPendingNextStart("A/later"), "nothing is pending to begin with");
    settings.setValue("A/later", true);
    CHECK(settings.isPendingNextStart("A/later"), "a change is");
    settings.setValue("A/later", false);
    CHECK(!settings.isPendingNextStart("A/later"), "and isn't once it's back");
    CHECK(!settings.isPendingNextStart("A/none"), "an unknown key isn't");
}

USDCC_TEST(settings_backend) {
    auto backend = std::make_unique<MemorySettingsBackend>();
    MemorySettingsBackend* stored = backend.get();
    SettingDefinition accent = color("Appearance/accent");
    SettingDefinition scale = percent("Appearance/scale");
    stored->write(accent, std::string("#00FF00"));
    stored->write(scale, std::string("not a number"));

    Settings settings;
    settings.setBackend(std::move(backend));
    settings.define(accent);
    settings.define(scale);
    CHECK(settings.get<std::string>("Appearance/accent") == "#00ff00", "a stored value loads when defined");
    CHECK(settings.get<int>("Appearance/scale") == 100, "a stored value that doesn't fit falls back to the default");

    settings.setValue("Appearance/scale", 130);
    CHECK(std::get<int>(*stored->read(scale)) == 130, "changes are written through");
    settings.reset("Appearance/accent");
    CHECK(!stored->read(accent).has_value(), "reset() removes the stored value");

    std::vector<std::string> changes;
    auto connection = settings.changed.connect([&changes](const std::string& key) { changes.push_back(key); });
    settings.setBackend(nullptr);
    CHECK(settings.get<int>("Appearance/scale") == 100, "a new (empty) backend reloads every setting");
    CHECK(changes == std::vector<std::string>({"Appearance/scale"}), "announcing only those that changed");
}

// A studio config's values (docs/done/STUDIO_CONFIG.md §5): locks the user can't change, and
// defaults in place of the code's.
USDCC_TEST(settings_managed_lock) {
    Settings settings;
    auto backend = std::make_unique<MemorySettingsBackend>();
    backend->write(color("Appearance/accent"), SettingValue(std::string("#111111")));
    MemorySettingsBackend* stored = backend.get();
    settings.setBackend(std::move(backend));
    settings.define(color("Appearance/accent"));
    CHECK(settings.get<std::string>("Appearance/accent") == "#111111", "the user's own value to begin with");

    std::vector<std::string> changes;
    auto connection = settings.changed.connect([&changes](const std::string& key) { changes.push_back(key); });
    settings.setManaged({{"Appearance/accent", {SettingValue(std::string("#E5484D")), "Studio A"}},
                         {"Appearance/scale", {SettingValue(150), "Studio A"}}},
                        {});
    CHECK(settings.get<std::string>("Appearance/accent") == "#e5484d", "the lock's value, as the setting stores it");
    CHECK(changes == std::vector<std::string>({"Appearance/accent"}), "announced once");
    CHECK(settings.isLocked("Appearance/accent") && settings.lockedBy("Appearance/accent") == "Studio A", "and whose it is");
    CHECK(!settings.setValue("Appearance/accent", std::string("#222222")), "a change is refused");
    CHECK(settings.setValue("Appearance/accent", std::string("#e5484d")), "but not setting what it is already");
    settings.reset("Appearance/accent");
    settings.resetCategory("Appearance");
    CHECK(settings.get<std::string>("Appearance/accent") == "#e5484d", "reset leaves it");
    const auto kept = stored->read(color("Appearance/accent"));
    CHECK(kept && std::get<std::string>(*kept) == "#111111", "the user's value stays stored, untouched");

    // A setting defined after the lock was given starts locked.
    settings.define(percent("Appearance/scale"));
    CHECK(settings.get<int>("Appearance/scale") == 150 && settings.isLocked("Appearance/scale"), "one defined later too");
    CHECK(!settings.isPendingNextStart("Appearance/scale"), "nothing of it waits for a next start");

    settings.setManaged({}, {});
    CHECK(settings.get<std::string>("Appearance/accent") == "#111111" && !settings.isLocked("Appearance/accent"),
          "without the lock the user's value is back");
    CHECK(settings.get<int>("Appearance/scale") == 100, "or the default");
    CHECK(settings.setValue("Appearance/accent", std::string("#222222")), "and it can be changed again");
}

USDCC_TEST(settings_managed_default) {
    Settings settings;
    settings.setManaged({}, {{"Appearance/scale", {SettingValue(125), "Studio A"}}});
    settings.define(percent("Appearance/scale"));
    CHECK(settings.get<int>("Appearance/scale") == 125 && settings.isDefault("Appearance/scale"), "it starts at the studio's default");
    CHECK(settings.defaultBy("Appearance/scale") == "Studio A" && !settings.isLocked("Appearance/scale"), "which isn't a lock");
    CHECK(settings.setValue("Appearance/scale", 90) && !settings.isDefault("Appearance/scale"), "the user changes it");
    settings.reset("Appearance/scale");
    CHECK(settings.get<int>("Appearance/scale") == 125, "and reset goes back to the studio's");

    // Defined again (a plugin reloading): still the studio's default.
    settings.define(percent("Appearance/scale"));
    CHECK(std::get<int>(settings.definition("Appearance/scale")->defaultValue) == 125, "a definition given again keeps it");

    // A lock beats a default.
    settings.setManaged({{"Appearance/scale", {SettingValue(180), "Facility"}}},
                        {{"Appearance/scale", {SettingValue(125), "Studio A"}}});
    CHECK(settings.get<int>("Appearance/scale") == 180 && settings.lockedBy("Appearance/scale") == "Facility", "a lock wins");

    settings.setManaged({}, {});
    CHECK(std::get<int>(settings.definition("Appearance/scale")->defaultValue) == 100 && settings.defaultBy("Appearance/scale").empty(),
          "and the code's default is back without them");
}

USDCC_TEST(settings_managed_values_that_dont_fit) {
    Settings settings;
    settings.define(percent("Appearance/scale"));
    settings.define(color("Appearance/accent"));
    settings.setManaged({{"Appearance/scale", {SettingValue(500), "Studio A"}},      // out of range
                         {"Appearance/accent", {SettingValue(true), "Studio A"}},    // the wrong type
                         {"Appearance/missing", {SettingValue(1), "Studio A"}}},     // no such setting
                        {{"Appearance/scale", {SettingValue(std::string("big")), "Studio B"}}});
    CHECK(!settings.isLocked("Appearance/scale") && settings.get<int>("Appearance/scale") == 100, "out of range: not locked");
    CHECK(!settings.isLocked("Appearance/accent"), "the wrong type neither");
    CHECK(settings.setValue("Appearance/scale", 120), "and the user keeps the setting");
    const std::vector<std::string> problems = settings.managedProblems();
    CHECK(problems.size() == 4, "each is said: %d", int(problems.size()));
    bool missing = false;
    for (const std::string& line : problems) missing = missing || line.find("no setting Appearance/missing") != std::string::npos;
    CHECK(missing, "a key no setting has, too");
}

// A hidden setting (docs/done/SETTINGS.md §2): a setting in every way but the dialog's, whose Reset
// Page to Defaults leaves it.
USDCC_TEST(settings_hidden) {
    Settings settings;
    CHECK(settings.define({.key = "Peers/list", .category = "Peers", .type = SettingType::String, .defaultValue = std::string(), .hidden = true}),
          "a hidden setting isn't defined");
    settings.define({.key = "Peers/name", .category = "Peers", .type = SettingType::String, .defaultValue = std::string("usdcc")});
    CHECK(settings.definitions("Peers").size() == 2 && settings.definition("Peers/list")->hidden &&
              !settings.definition("Peers/name")->hidden,
          "the registry lists it as any other");
    std::vector<std::string> changes;
    auto connection = settings.changed.connect([&changes](const std::string& key) { changes.push_back(key); });
    CHECK(settings.setValue("Peers/list", std::string("[1]")) && settings.setValue("Peers/name", std::string("Anna")) &&
              changes == std::vector<std::string>({"Peers/list", "Peers/name"}),
          "it is set and announced");
    settings.resetCategory("Peers");
    CHECK(settings.get<std::string>("Peers/name") == "usdcc" && settings.get<std::string>("Peers/list") == "[1]",
          "a page's reset leaves it (\"%s\")", settings.get<std::string>("Peers/list").c_str());
    settings.setManaged({{"Peers/list", {SettingValue(std::string("[]")), "Studio A"}}}, {});
    CHECK(settings.isLocked("Peers/list") && settings.get<std::string>("Peers/list") == "[]" &&
              !settings.setValue("Peers/list", std::string("[2]")),
          "a studio config locks it");
    settings.setManaged({}, {});
    settings.reset("Peers/list");
    CHECK(settings.get<std::string>("Peers/list").empty(), "its own reset is one");
}
