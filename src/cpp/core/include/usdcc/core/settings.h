#pragma once

// The application's preferences (docs/done/SETTINGS.md): one registry of typed,
// described settings that every consumer — C++ and Python — reads and writes
// through, and that the Settings dialog builds its pages from.
//
//   auto& settings = usdcc::core::Settings::instance();
//   settings.define({.key = "Appearance/accentColor", .category = "Appearance", .group = "Theme",
//                    .label = "Accent color", .type = SettingType::Color, .defaultValue = "#3d8bfd"});
//   std::string accent = settings.get<std::string>("Appearance/accentColor");
//
// Qt-free, and the instance lives in usdcc_core's shared library so that the
// exe and the Python extension modules all see the same one (like LogHub).
// Where values are stored is a SettingsBackend; the app installs one on
// usdcc.ini (usdcc::ui::installAppSettings()), until then — and in tests —
// values only live in memory.
//
// Not thread-safe: use it from the UI thread. changed() fires synchronously.

#include "usdcc/core/export.h"
#include "usdcc/core/signal.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace usdcc::core {

enum class SettingType {
    Bool,      // bool
    Int,       // int, within [minimum, maximum] when maximum > minimum
    Float,     // double, within [minimum, maximum] when maximum > minimum
    String,    // std::string
    Choice,    // std::string, one of `choices`
    Color,     // std::string "#rrggbb" (lower case)
    Shortcut,  // std::string in QKeySequence's portable text ("W", "Ctrl+Shift+S"), "" = none
    Folder,    // std::string, a folder's path; "" = none
    // std::string, folders' paths separated by ';' ("" = none), in order; the
    // definition's fixedFolders are listed with them but aren't part of the value
    FolderList,
    // A button that runs the definition's `action`, such as Clear Cache. The default
    // value (std::string) is its text. Nothing is stored and there is nothing to reset.
    Action,
    // std::string, a mouse button with modifiers as usdcc/core/mouse_binding.h writes it
    // ("Alt+Left", "Shift+Middle"); "" = none. Stored in that form whatever was given.
    MouseBinding,
};

// "bool", "int", "float", "string", "choice", "color", "shortcut", "folder", "folders",
// "action".
USDCC_CORE_API std::string_view settingTypeName(SettingType type);
// The names above; false if `text` is none of them.
USDCC_CORE_API bool parseSettingType(std::string_view text, SettingType* type);

using SettingValue = std::variant<bool, int, double, std::string>;

struct SettingDefinition {
    // "Group/name": also where it is stored in usdcc.ini. The group is
    // usually the category ("Appearance/accentColor", "Shortcuts/tools.move").
    std::string key;
    std::string category;  // the Settings dialog page: "Appearance", "Shortcuts", "Viewport", "Python", …
    std::string group;     // a section heading on that page ("Theme", "Tools"); "" = none
    std::string label;
    std::string description;
    SettingType type = SettingType::String;
    SettingValue defaultValue;
    double minimum = 0;  // Int/Float range, used when maximum > minimum
    double maximum = 0;
    std::vector<std::string> choices;  // Choice
    // FolderList: folders shown with the value, greyed, and not part of it: ones that
    // are always used, such as the user's and the shipped plugins.
    struct FixedFolder {
        std::string label;   // "Your plugins"
        std::string folder;
        bool after = false;  // listed after the value's folders, not before
    };
    std::vector<FixedFolder> fixedFolders;
    // A change is saved at once but only used from the next start. The dialog
    // says so while the value differs from the one this session started with.
    bool appliesAtNextStart = false;
    // Kept, locked and scripted as any other, but something else edits it: no row in the
    // Settings dialog, and Reset Page to Defaults leaves it (the relays of Settings >
    // Peers, which a dialog of their own edits).
    bool hidden = false;
    // Action: what the button does, on the thread the dialog runs on.
    std::function<void()> action;
    // Action: a line the dialog shows under the button, such as what the action found
    // ("Connected to relay.example"), colored by its kind. Asked when the row is made and
    // each time Settings::statusChanged fires for the key. Unset, or an empty text: no
    // line.
    struct Status {
        enum class Kind {
            Note,
            Good,
            Problem
        };
        std::string text;
        Kind kind = Kind::Note;
        // Several answers under the one button, each colored by its own kind (a relay each
        // under Test Relays): the dialog shows them one under the other, in place of `text`.
        struct Line {
            std::string text;
            Kind kind = Kind::Note;
        };
        std::vector<Line> lines;
    };
    std::function<Status()> status;
    // Why a value that fits the type is refused all the same, for a rule the type can't
    // say ("" when it's fine): setValue() then changes nothing, and the dialog shows the
    // reason. Not asked about the default, which reset() always restores.
    std::function<std::string(const SettingValue&)> refuses;
};

// Where setting values are stored. read() returns nothing for a value that
// was never written (or was removed); Settings checks what it does return.
class SettingsBackend {
public:
    virtual ~SettingsBackend() = default;
    virtual std::optional<SettingValue> read(const SettingDefinition& definition) = 0;
    virtual void write(const SettingDefinition& definition, const SettingValue& value) = 0;
    virtual void remove(const std::string& key) = 0;
};

// Keeps values in memory: the default backend, and the one tests install.
class MemorySettingsBackend : public SettingsBackend {
public:
    // Out of line, so the vtable they set stays in usdcc_core, which hides
    // what it doesn't export (Linux/macOS; its CMakeLists.txt).
    USDCC_CORE_API MemorySettingsBackend();
    USDCC_CORE_API ~MemorySettingsBackend() override;
    USDCC_CORE_API std::optional<SettingValue> read(const SettingDefinition& definition) override;
    USDCC_CORE_API void write(const SettingDefinition& definition, const SettingValue& value) override;
    USDCC_CORE_API void remove(const std::string& key) override;

private:
    std::map<std::string, SettingValue> m_values;
};

// A value that isn't the user's or the code's: a studio config's (docs/done/STUDIO_CONFIG.md §5).
struct ManagedSetting {
    SettingValue value;
    std::string source;  // whose it is, as the dialog says it ("Studio A")
};

class Settings {
public:
    // The process-wide registry every consumer uses.
    USDCC_CORE_API static Settings& instance();

    // Separate registries are for tests; the app only uses instance().
    USDCC_CORE_API Settings();
    USDCC_CORE_API ~Settings();
    Settings(const Settings&) = delete;
    Settings& operator=(const Settings&) = delete;

    // Replaces where values are stored and reloads every defined setting
    // from it (firing changed() for each one whose value differs). Null
    // installs a fresh MemorySettingsBackend.
    USDCC_CORE_API void setBackend(std::unique_ptr<SettingsBackend> backend);

    // Adds a setting, loading its stored value (the default if there is none
    // or it doesn't fit the definition). Defining a key again replaces its
    // description and keeps the current value if it still fits. False, and
    // nothing changes, if the definition itself is invalid: an empty key or
    // category, or a default value that doesn't fit its type/range/choices.
    USDCC_CORE_API bool define(SettingDefinition definition);

    // Puts the settings of `keys` in that order, in the places they have among the others,
    // so that definitions() lists them so. A key that isn't defined is passed over, and no
    // definition moves in memory.
    USDCC_CORE_API void reorder(const std::vector<std::string>& keys);

    USDCC_CORE_API bool contains(std::string_view key) const;
    // Null for an unknown key. Valid until that key is defined again.
    USDCC_CORE_API const SettingDefinition* definition(std::string_view key) const;
    // In the order they were first defined; all of them for an empty category.
    USDCC_CORE_API std::vector<const SettingDefinition*> definitions(std::string_view category = {}) const;
    // Every category that has a setting, in the order each first appeared.
    USDCC_CORE_API std::vector<std::string> categories() const;

    // The current value; an empty string for an unknown key.
    USDCC_CORE_API SettingValue value(std::string_view key) const;
    USDCC_CORE_API bool isDefault(std::string_view key) const;
    // An appliesAtNextStart setting whose value isn't the one this session
    // started with.
    USDCC_CORE_API bool isPendingNextStart(std::string_view key) const;

    // The value as T, or `fallback` for an unknown key or another type.
    template <typename T>
    T get(std::string_view key, T fallback = T{}) const {
        if (!contains(key)) {
            return fallback;
        }
        const SettingValue current = value(key);
        if (const T* typed = std::get_if<T>(&current)) {
            return *typed;
        }
        return fallback;
    }

    // Stores and announces a new value. Accepts an int for a Float setting and
    // a whole double for an Int one; a Color is stored in lower case. False,
    // and nothing changes, for an unknown key or a value that doesn't fit
    // (wrong type, out of range, not one of the choices, not "#rrggbb", not a mouse
    // binding, or one its definition refuses).
    USDCC_CORE_API bool setValue(std::string_view key, const SettingValue& value);
    // Back to the default, and removed from the backend so a later change of
    // the default in code applies.
    USDCC_CORE_API void reset(std::string_view key);
    // Every setting of the category that isn't hidden.
    USDCC_CORE_API void resetCategory(std::string_view category);

    // Values from outside (docs/done/STUDIO_CONFIG.md §5), by key, for the settings defined now
    // and later. A `locked` one is the setting's value: setValue() and reset() change
    // nothing, and it is never written to the backend, so the user's own value is back
    // once the lock is gone. A `defaults` one replaces the definition's default, which
    // reset() and isDefault() go by. One that doesn't fit its setting is left out
    // (managedProblems()). Replaces what was given before; fires changed() for each
    // setting whose value differs, and defined() for each whose lock or default does.
    USDCC_CORE_API void setManaged(std::map<std::string, ManagedSetting> locked,
                                   std::map<std::string, ManagedSetting> defaults);
    USDCC_CORE_API bool isLocked(std::string_view key) const;
    // Whose lock it is, or whose default; empty for none.
    USDCC_CORE_API std::string lockedBy(std::string_view key) const;
    USDCC_CORE_API std::string defaultBy(std::string_view key) const;
    // A line for each managed value that isn't in use: no setting has its key (yet), or
    // the setting doesn't take the value. Not `unknownKeys`: only the second kind, for a
    // program that defines a part of the settings (the render node has none of the UI's).
    USDCC_CORE_API std::vector<std::string> managedProblems(bool unknownKeys = true) const;

    // Converts `value` to what a setting of `definition` stores, or nothing if
    // it doesn't fit (the checks setValue() makes).
    USDCC_CORE_API static std::optional<SettingValue> normalized(const SettingDefinition& definition,
                                                                 const SettingValue& value);

    // A setting's value changed (its key).
    Signal<const std::string&> changed;
    // A setting was defined (its key), e.g. by a Python plugin.
    Signal<const std::string&> defined;
    // An Action's status (SettingDefinition::status) is another now (its key). Fired by
    // whoever defined the action: statusChanged(key).
    Signal<const std::string&> statusChanged;

private:
    struct Entry {
        SettingDefinition definition;
        SettingValue value;
        SettingValue sessionValue;  // as it was when loaded
        SettingValue codeDefault;   // the definition's own default, under a managed one
        bool locked = false;
        SettingValue lockedValue;
        std::string lockedBy;
        std::string defaultBy;
    };
    // Puts the managed default and lock of `entry`'s key into it, or takes them out.
    void applyManaged(Entry& entry) const;
    Entry* find(std::string_view key);
    const Entry* find(std::string_view key) const;
    SettingValue load(const SettingDefinition& definition);

    std::unique_ptr<SettingsBackend> m_backend;
    std::vector<std::unique_ptr<Entry>> m_entries;  // definition order
    std::map<std::string, ManagedSetting> m_locked;
    std::map<std::string, ManagedSetting> m_defaults;
};

}  // namespace usdcc::core
