#include "usdcc/core/settings.h"

#include "usdcc/core/mouse_binding.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <utility>

namespace usdcc::core {

namespace {

constexpr std::array<std::pair<SettingType, std::string_view>, 11> kTypeNames = {{
    {SettingType::Bool, "bool"},
    {SettingType::Int, "int"},
    {SettingType::Float, "float"},
    {SettingType::String, "string"},
    {SettingType::Choice, "choice"},
    {SettingType::Color, "color"},
    {SettingType::Shortcut, "shortcut"},
    {SettingType::Folder, "folder"},
    {SettingType::FolderList, "folders"},
    {SettingType::Action, "action"},
    {SettingType::MouseBinding, "mouse"},
}};

bool hasRange(const SettingDefinition& definition) { return definition.maximum > definition.minimum; }

bool inRange(const SettingDefinition& definition, double value) {
    return !hasRange(definition) || (value >= definition.minimum && value <= definition.maximum);
}

// "#rrggbb" in lower case, or nothing.
std::optional<std::string> normalizedColor(const std::string& text) {
    if (text.size() != 7 || text[0] != '#') {
        return std::nullopt;
    }
    std::string result = "#";
    for (std::size_t i = 1; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (!std::isxdigit(c)) {
            return std::nullopt;
        }
        result += static_cast<char>(std::tolower(c));
    }
    return result;
}

}  // namespace

std::string_view settingTypeName(SettingType type) {
    for (const auto& [candidate, name] : kTypeNames) {
        if (candidate == type) {
            return name;
        }
    }
    return "string";
}

bool parseSettingType(std::string_view text, SettingType* type) {
    for (const auto& [candidate, name] : kTypeNames) {
        if (name == text) {
            *type = candidate;
            return true;
        }
    }
    return false;
}

MemorySettingsBackend::MemorySettingsBackend() = default;
MemorySettingsBackend::~MemorySettingsBackend() = default;

std::optional<SettingValue> MemorySettingsBackend::read(const SettingDefinition& definition) {
    const auto it = m_values.find(definition.key);
    if (it == m_values.end()) {
        return std::nullopt;
    }
    return it->second;
}

void MemorySettingsBackend::write(const SettingDefinition& definition, const SettingValue& value) {
    m_values[definition.key] = value;
}

void MemorySettingsBackend::remove(const std::string& key) { m_values.erase(key); }

Settings& Settings::instance() {
    static Settings settings;
    return settings;
}

Settings::Settings() : m_backend(std::make_unique<MemorySettingsBackend>()) {}

Settings::~Settings() = default;

std::optional<SettingValue> Settings::normalized(const SettingDefinition& definition, const SettingValue& value) {
    switch (definition.type) {
        case SettingType::Bool:
            if (const bool* b = std::get_if<bool>(&value)) {
                return *b;
            }
            return std::nullopt;
        case SettingType::Int: {
            double number = 0;
            if (const int* i = std::get_if<int>(&value)) {
                number = *i;
            } else if (const double* d = std::get_if<double>(&value)) {
                if (!std::isfinite(*d) || std::trunc(*d) != *d || *d < std::numeric_limits<int>::min() ||
                    *d > std::numeric_limits<int>::max()) {
                    return std::nullopt;
                }
                number = *d;
            } else {
                return std::nullopt;
            }
            if (!inRange(definition, number)) {
                return std::nullopt;
            }
            return static_cast<int>(number);
        }
        case SettingType::Float: {
            double number = 0;
            if (const double* d = std::get_if<double>(&value)) {
                number = *d;
            } else if (const int* i = std::get_if<int>(&value)) {
                number = *i;
            } else {
                return std::nullopt;
            }
            if (!std::isfinite(number) || !inRange(definition, number)) {
                return std::nullopt;
            }
            return number;
        }
        case SettingType::String:
        case SettingType::Shortcut:
        case SettingType::Folder:
        case SettingType::FolderList:
        case SettingType::Action:
            if (const std::string* s = std::get_if<std::string>(&value)) {
                return *s;
            }
            return std::nullopt;
        case SettingType::Choice:
            if (const std::string* s = std::get_if<std::string>(&value)) {
                if (std::find(definition.choices.begin(), definition.choices.end(), *s) != definition.choices.end()) {
                    return *s;
                }
            }
            return std::nullopt;
        case SettingType::Color:
            if (const std::string* s = std::get_if<std::string>(&value)) {
                if (auto color = normalizedColor(*s)) {
                    return std::move(*color);
                }
            }
            return std::nullopt;
        case SettingType::MouseBinding:
            if (const std::string* s = std::get_if<std::string>(&value)) {
                if (const auto binding = parseMouseBinding(*s)) {
                    return mouseBindingText(*binding);
                }
            }
            return std::nullopt;
    }
    return std::nullopt;
}

Settings::Entry* Settings::find(std::string_view key) {
    for (auto& entry : m_entries) {
        if (entry->definition.key == key) {
            return entry.get();
        }
    }
    return nullptr;
}

const Settings::Entry* Settings::find(std::string_view key) const {
    return const_cast<Settings*>(this)->find(key);
}

SettingValue Settings::load(const SettingDefinition& definition) {
    if (definition.type == SettingType::Action) return definition.defaultValue;
    if (auto stored = m_backend->read(definition)) {
        if (auto value = normalized(definition, *stored)) {
            if (!definition.refuses || definition.refuses(*value).empty()) {
                return std::move(*value);
            }
        }
    }
    return definition.defaultValue;
}

namespace {

// A managed value as its setting stores it, or nothing when the setting doesn't take it.
std::optional<SettingValue> managedValue(const SettingDefinition& definition, const SettingValue& value) {
    if (definition.type == SettingType::Action) return std::nullopt;
    auto fitted = Settings::normalized(definition, value);
    if (fitted && definition.refuses && !definition.refuses(*fitted).empty()) fitted.reset();
    return fitted;
}

std::string valueText(const SettingValue& value) {
    if (const bool* b = std::get_if<bool>(&value)) return *b ? "true" : "false";
    if (const int* i = std::get_if<int>(&value)) return std::to_string(*i);
    if (const double* d = std::get_if<double>(&value)) return std::to_string(*d);
    return "\"" + std::get<std::string>(value) + "\"";
}

}  // namespace

void Settings::applyManaged(Entry& entry) const {
    entry.definition.defaultValue = entry.codeDefault;
    entry.defaultBy.clear();
    entry.locked = false;
    entry.lockedBy.clear();
    if (const auto given = m_defaults.find(entry.definition.key); given != m_defaults.end()) {
        if (auto value = managedValue(entry.definition, given->second.value)) {
            entry.definition.defaultValue = std::move(*value);
            entry.defaultBy = given->second.source;
        }
    }
    if (const auto given = m_locked.find(entry.definition.key); given != m_locked.end()) {
        if (auto value = managedValue(entry.definition, given->second.value)) {
            entry.locked = true;
            entry.lockedValue = std::move(*value);
            entry.lockedBy = given->second.source;
        }
    }
}

void Settings::setManaged(std::map<std::string, ManagedSetting> locked, std::map<std::string, ManagedSetting> defaults) {
    m_locked = std::move(locked);
    m_defaults = std::move(defaults);
    std::vector<std::string> changedKeys;
    std::vector<std::string> definedKeys;
    for (auto& entry : m_entries) {
        const bool wasLocked = entry->locked;
        const std::string wasLockedBy = entry->lockedBy;
        const SettingValue wasDefault = entry->definition.defaultValue;
        applyManaged(*entry);
        if (wasLocked != entry->locked || wasLockedBy != entry->lockedBy || wasDefault != entry->definition.defaultValue) {
            definedKeys.push_back(entry->definition.key);
        }
        SettingValue value = entry->locked ? entry->lockedValue : load(entry->definition);
        // Not the user's change: nothing of it waits for the next start.
        entry->sessionValue = value;
        if (value != entry->value) {
            entry->value = std::move(value);
            changedKeys.push_back(entry->definition.key);
        }
    }
    for (const auto& key : changedKeys) changed(key);
    for (const auto& key : definedKeys) defined(key);
}

bool Settings::isLocked(std::string_view key) const {
    const Entry* entry = find(key);
    return entry && entry->locked;
}

std::string Settings::lockedBy(std::string_view key) const {
    const Entry* entry = find(key);
    return entry && entry->locked ? entry->lockedBy : std::string();
}

std::string Settings::defaultBy(std::string_view key) const {
    const Entry* entry = find(key);
    return entry ? entry->defaultBy : std::string();
}

std::vector<std::string> Settings::managedProblems(bool unknownKeys) const {
    std::vector<std::string> problems;
    const auto check = [this, &problems, unknownKeys](const std::map<std::string, ManagedSetting>& given, const char* what) {
        for (const auto& [key, managed] : given) {
            const Entry* entry = find(key);
            if (!entry) {
                if (!unknownKeys) continue;
                problems.push_back(managed.source + ": there is no setting " + key + " for the " + what + " it gives");
            } else if (!managedValue(entry->definition, managed.value)) {
                problems.push_back(managed.source + ": " + key + " (type " +
                                   std::string(settingTypeName(entry->definition.type)) + ") doesn't take the " + what + " " +
                                   valueText(managed.value));
            }
        }
    };
    check(m_locked, "locked value");
    check(m_defaults, "default");
    return problems;
}

void Settings::setBackend(std::unique_ptr<SettingsBackend> backend) {
    m_backend = backend ? std::move(backend) : std::make_unique<MemorySettingsBackend>();
    std::vector<std::string> changedKeys;
    for (auto& entry : m_entries) {
        SettingValue value = entry->locked ? entry->lockedValue : load(entry->definition);
        entry->sessionValue = value;
        if (value != entry->value) {
            entry->value = std::move(value);
            changedKeys.push_back(entry->definition.key);
        }
    }
    for (const auto& key : changedKeys) {
        changed(key);
    }
}

bool Settings::define(SettingDefinition definition) {
    if (definition.key.empty() || definition.category.empty()) {
        return false;
    }
    auto defaultValue = normalized(definition, definition.defaultValue);
    if (!defaultValue) {
        return false;
    }
    definition.defaultValue = std::move(*defaultValue);
    const std::string key = definition.key;

    if (Entry* entry = find(key)) {
        auto kept = normalized(definition, entry->value);
        if (kept && definition.refuses && *kept != definition.defaultValue && !definition.refuses(*kept).empty()) {
            kept.reset();
        }
        entry->codeDefault = definition.defaultValue;
        entry->definition = std::move(definition);
        applyManaged(*entry);
        if (entry->locked) {
            const bool differs = entry->value != entry->lockedValue;
            entry->value = entry->lockedValue;
            if (differs) changed(key);
        } else if (kept) {
            entry->value = std::move(*kept);
        } else {
            entry->value = load(entry->definition);
            changed(key);
        }
    } else {
        auto added = std::make_unique<Entry>();
        added->codeDefault = definition.defaultValue;
        added->definition = std::move(definition);
        applyManaged(*added);
        added->value = added->locked ? added->lockedValue : load(added->definition);
        added->sessionValue = added->value;
        m_entries.push_back(std::move(added));
    }
    defined(key);
    return true;
}

void Settings::reorder(const std::vector<std::string>& keys) {
    std::vector<std::size_t> places;
    for (std::size_t place = 0; place < m_entries.size(); ++place) {
        if (std::find(keys.begin(), keys.end(), m_entries[place]->definition.key) != keys.end()) places.push_back(place);
    }
    // Taken out in the order asked for: a key named twice finds its entry gone.
    std::vector<std::unique_ptr<Entry>> ordered;
    for (const std::string& key : keys) {
        for (const std::size_t place : places) {
            if (!m_entries[place] || m_entries[place]->definition.key != key) continue;
            ordered.push_back(std::move(m_entries[place]));
            break;
        }
    }
    for (std::size_t i = 0; i < places.size(); ++i) m_entries[places[i]] = std::move(ordered[i]);
}

bool Settings::contains(std::string_view key) const { return find(key) != nullptr; }

const SettingDefinition* Settings::definition(std::string_view key) const {
    const Entry* entry = find(key);
    return entry ? &entry->definition : nullptr;
}

std::vector<const SettingDefinition*> Settings::definitions(std::string_view category) const {
    std::vector<const SettingDefinition*> result;
    for (const auto& entry : m_entries) {
        if (category.empty() || entry->definition.category == category) {
            result.push_back(&entry->definition);
        }
    }
    return result;
}

std::vector<std::string> Settings::categories() const {
    std::vector<std::string> result;
    for (const auto& entry : m_entries) {
        if (std::find(result.begin(), result.end(), entry->definition.category) == result.end()) {
            result.push_back(entry->definition.category);
        }
    }
    return result;
}

SettingValue Settings::value(std::string_view key) const {
    const Entry* entry = find(key);
    return entry ? entry->value : SettingValue(std::string());
}

bool Settings::isDefault(std::string_view key) const {
    const Entry* entry = find(key);
    return !entry || entry->value == entry->definition.defaultValue;
}

bool Settings::isPendingNextStart(std::string_view key) const {
    const Entry* entry = find(key);
    return entry && entry->definition.appliesAtNextStart && entry->value != entry->sessionValue;
}

bool Settings::setValue(std::string_view key, const SettingValue& value) {
    Entry* entry = find(key);
    if (!entry) {
        return false;
    }
    if (entry->definition.type == SettingType::Action) {
        return false;
    }
    auto checked = normalized(entry->definition, value);
    if (!checked) {
        return false;
    }
    if (*checked == entry->value) {
        return true;
    }
    // A studio config's value (setManaged()) isn't the user's to change.
    if (entry->locked) {
        return false;
    }
    // The default is always allowed: reset() restores it without asking.
    if (entry->definition.refuses && *checked != entry->definition.defaultValue &&
        !entry->definition.refuses(*checked).empty()) {
        return false;
    }
    entry->value = std::move(*checked);
    m_backend->write(entry->definition, entry->value);
    const std::string changedKey = entry->definition.key;
    changed(changedKey);
    return true;
}

void Settings::reset(std::string_view key) {
    Entry* entry = find(key);
    if (!entry || entry->locked) {
        return;
    }
    m_backend->remove(entry->definition.key);
    if (entry->value != entry->definition.defaultValue) {
        entry->value = entry->definition.defaultValue;
        const std::string changedKey = entry->definition.key;
        changed(changedKey);
    }
}

void Settings::resetCategory(std::string_view category) {
    for (const SettingDefinition* definition : definitions(category)) {
        if (!definition->hidden) {
            reset(definition->key);
        }
    }
}

}  // namespace usdcc::core
