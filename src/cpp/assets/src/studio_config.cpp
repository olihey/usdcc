#include "usdcc/assets/studio_config.h"

#include "usdcc/assets/http_client.h"
#include "usdcc/assets/paths.h"
#include "usdcc/assets/sources.h"
#include "usdcc/assets/uri.h"

#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/base/tf/getenv.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>

namespace usdcc::assets {

namespace {

PXR_NAMESPACE_USING_DIRECTIVE

constexpr uint64_t kMaxConfigBytes = 4 * 1024 * 1024;
constexpr int kMaxIncludeDepth = 8;
constexpr const char* kListVariable = "USDCC_STUDIO_CONFIG";
constexpr const char* kRequiredVariable = "USDCC_STUDIO_CONFIG_REQUIRED";

double now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string trimmed(const std::string& text) {
    const auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    const auto first = std::find_if_not(text.begin(), text.end(), isSpace);
    const auto last = std::find_if_not(text.rbegin(), text.rend(), isSpace).base();
    return first < last ? std::string(first, last) : std::string();
}

bool isUrl(const std::string& location) { return location.find("://") != std::string::npos; }

// "https://host:port" of a URL.
std::string originOf(const std::string& url) {
    const size_t scheme = url.find("://");
    if (scheme == std::string::npos) return std::string();
    return url.substr(0, std::min(url.find_first_of("/?#", scheme + 3), url.size()));
}

// `relative` as a URL beside `url`'s file.
std::string urlBeside(const std::string& url, const std::string& relative) {
    const std::string origin = originOf(url);
    if (!relative.empty() && relative[0] == '/') return origin + relative;
    std::string base = url.substr(0, std::min(url.find_first_of("?#"), url.size()));
    const size_t slash = base.rfind('/');
    base = slash == std::string::npos || slash < origin.size() ? origin + "/" : base.substr(0, slash + 1);
    return base + relative;
}

// A name for a config that gives none: its file's, in what isValidName() takes.
std::string nameFrom(const std::string& location) {
    std::string stem = location.substr(0, std::min(location.find_first_of("?#"), location.size()));
    const size_t slash = stem.find_last_of("/\\");
    if (slash != std::string::npos) stem = stem.substr(slash + 1);
    const size_t dot = stem.rfind('.');
    if (dot != std::string::npos && dot > 0) stem = stem.substr(0, dot);
    std::string made;
    for (const char c : stem) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) && u < 128) {
            made += static_cast<char>(std::tolower(u));
        } else if (!made.empty() && made.back() != '-') {
            made += '-';
        }
    }
    while (!made.empty() && made.back() == '-') made.pop_back();
    return made.empty() ? std::string("studio") : made;
}

const JsObject* objectAt(const JsObject& object, const char* key, std::vector<std::string>& problems) {
    const auto found = object.find(key);
    if (found == object.end()) return nullptr;
    if (!found->second.IsObject()) {
        problems.push_back(std::string("\"") + key + "\" has to be an object");
        return nullptr;
    }
    return &found->second.GetJsObject();
}

std::string textAt(const JsObject& object, const char* key, const std::string& where, std::vector<std::string>& problems) {
    const auto found = object.find(key);
    if (found == object.end()) return std::string();
    if (!found->second.IsString()) {
        problems.push_back(where + "\"" + key + "\" has to be text");
        return std::string();
    }
    return found->second.GetString();
}

std::vector<std::string> listAt(const JsObject& object, const char* key, const std::string& where,
                                std::vector<std::string>& problems) {
    std::vector<std::string> list;
    const auto found = object.find(key);
    if (found == object.end()) return list;
    if (!found->second.IsArray()) {
        problems.push_back(where + "\"" + key + "\" has to be a list");
        return list;
    }
    for (const JsValue& item : found->second.GetJsArray()) {
        if (!item.IsString() || trimmed(item.GetString()).empty()) {
            problems.push_back(where + "\"" + key + "\" has to hold text only");
            continue;
        }
        const std::string text = trimmed(item.GetString());
        if (std::find(list.begin(), list.end(), text) == list.end()) list.push_back(text);
    }
    return list;
}

// A setting's value: a bool, a number, text, or a list of text as one folder list.
std::optional<StudioValue> valueOf(const JsValue& value) {
    if (value.IsBool()) return StudioValue(value.GetBool());
    if (value.IsString()) return StudioValue(value.GetString());
    if (value.IsReal()) return StudioValue(value.GetReal());
    if (value.IsInt()) {
        const int64_t whole = value.GetInt64();
        if (whole >= std::numeric_limits<int>::min() && whole <= std::numeric_limits<int>::max()) {
            return StudioValue(static_cast<int>(whole));
        }
        return StudioValue(static_cast<double>(whole));
    }
    if (value.IsArray()) {
        std::string joined;
        for (const JsValue& item : value.GetJsArray()) {
            if (!item.IsString()) return std::nullopt;
            joined += (joined.empty() ? "" : ";") + item.GetString();
        }
        return StudioValue(joined);
    }
    return std::nullopt;
}

void readSettings(const JsObject& root, const char* key, std::vector<std::pair<std::string, StudioValue>>& into,
                  std::vector<std::string>& problems) {
    const JsObject* object = objectAt(root, key, problems);
    if (!object) return;
    for (const auto& [name, value] : *object) {
        if (name.find('/') == std::string::npos || name.front() == '/' || name.back() == '/') {
            problems.push_back(std::string("\"") + key + "\": \"" + name + "\" isn't a setting's key (\"Group/name\")");
            continue;
        }
        const std::optional<StudioValue> read = valueOf(value);
        if (!read) {
            problems.push_back(std::string("\"") + key + "\": \"" + name +
                               "\" has to be true or false, a number, text, or a list of text");
            continue;
        }
        into.emplace_back(name, *read);
    }
}

bool isHttpUrl(const std::string& text) { return text.rfind("https://", 0) == 0 || text.rfind("http://", 0) == 0; }

// A kept copy of a URL's config: the text as it was served, and when.
struct Copy {
    std::string text;
    double checked = 0;
};

std::filesystem::path copyFile(const StudioOptions& options, const std::string& url) {
    return options.copiesFolder / (stableHash(url, 16) + ".json");
}

std::optional<Copy> readCopy(const StudioOptions& options, const std::string& url) {
    if (options.copiesFolder.empty()) return std::nullopt;
    std::ifstream input(copyFile(options, url), std::ios::binary);
    if (!input) return std::nullopt;
    std::ostringstream text;
    text << input.rdbuf();
    const JsValue root = JsParseString(text.str());
    if (!root.IsObject()) return std::nullopt;
    const JsObject& object = root.GetJsObject();
    const auto of = [&object](const char* key) { return object.find(key); };
    // Not another's, should two hashes meet.
    if (of("url") == object.end() || !of("url")->second.IsString() || of("url")->second.GetString() != url) return std::nullopt;
    if (of("text") == object.end() || !of("text")->second.IsString()) return std::nullopt;
    Copy copy;
    copy.text = of("text")->second.GetString();
    if (of("checked") != object.end() && (of("checked")->second.IsReal() || of("checked")->second.IsInt())) {
        copy.checked = of("checked")->second.GetReal();
    }
    return copy;
}

void removeCopy(const StudioOptions& options, const std::string& url) {
    if (options.copiesFolder.empty()) return;
    std::error_code error;
    std::filesystem::remove(copyFile(options, url), error);
}

void writeCopy(const StudioOptions& options, const std::string& url, const Copy& copy) {
    if (options.copiesFolder.empty()) return;
    const std::filesystem::path file = copyFile(options, url);
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::filesystem::path temporary = file;
    temporary += ".saving";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        JsObject object;
        object["url"] = JsValue(url);
        object["checked"] = JsValue(copy.checked);
        object["text"] = JsValue(copy.text);
        JsWriter writer(output, JsWriter::Style::Pretty);
        JsWriteValue(&writer, JsValue(object));
        output.flush();
        if (!output) {
            output.close();
            std::filesystem::remove(temporary, error);
            return;
        }
    }
    std::filesystem::rename(temporary, file, error);
    if (error) std::filesystem::remove(temporary, error);
}

// What a URL serves, or why it couldn't be had. Redirects are followed on the same host only.
Result<std::string> fetch(const std::string& address, std::chrono::milliseconds timeout) {
    if (const std::string bad = badSourceUrl(address); !bad.empty()) return Result<std::string>::failure(Status::Error, bad);
    std::string url = address;
    HttpResponse response;
    for (int hop = 0;; ++hop) {
        HttpRequest request;
        request.url = url;
        request.headers.push_back("Accept: application/json");
        request.connectTimeout = std::min<std::chrono::milliseconds>(timeout, std::chrono::milliseconds(5000));
        request.totalTimeout = timeout;
        request.maxBytes = kMaxConfigBytes;
        Progress progress;
        Cancel cancel;
        response = httpRequest(request, progress, cancel);
        if (response.status != Status::Ok || response.code < 301 || response.code > 308 || response.code == 304) break;
        std::string to = response.header("location");
        if (!to.empty() && to[0] == '/' && to.compare(0, 2, "//") != 0) to = originOf(url) + to;
        if (hop >= 5 || originOf(to) != originOf(url)) {
            return Result<std::string>::failure(Status::Error, "it redirects to another host, or too often");
        }
        url = to;
    }
    if (response.status != Status::Ok) {
        return Result<std::string>::failure(Status::Unreachable,
                                            response.message.empty() ? std::string("it can't be reached") : response.message);
    }
    if (response.code != 200) return Result<std::string>::failure(statusOfHttpCode(response.code), "HTTP " + std::to_string(response.code));
    if (response.body.size() > kMaxConfigBytes) return Result<std::string>::failure(Status::Error, "it is too large");
    return Result<std::string>::success(response.body);
}

std::string firstLine(const std::string& text) { return text.substr(0, text.find('\n')); }

struct Loader {
    const StudioOptions& options;
    std::vector<LoadedStudioConfig> loaded;
    std::set<std::string> seen;   // locations read
    std::set<std::string> names;  // of the configs in use

    std::filesystem::path absolute(const std::filesystem::path& path, const std::filesystem::path& base) const {
        std::error_code error;
        std::filesystem::path whole = path;
        if (whole.is_relative()) {
            whole = (base.empty() ? std::filesystem::current_path(error) : base) / whole;
        }
        return whole.lexically_normal();
    }

    // The text of a URL's config, from the server or else its kept copy.
    void readUrl(LoadedStudioConfig& config) {
        const std::string& url = config.location;
        const Result<std::string> fetched = fetch(url, options.timeout);
        std::string problem = fetched.message;
        if (fetched.ok()) {
            Result<StudioConfig> parsed = StudioConfig::parse(fetched.value);
            if (parsed.ok()) {
                config.config = std::move(parsed.value);
                config.checked = now();
                // Kept only while the config says so: one that stopped saying it loses its copy.
                if (config.config.keepCopy) {
                    writeCopy(options, url, Copy{fetched.value, config.checked});
                } else {
                    removeCopy(options, url);
                }
                return;
            }
            problem = "what it serves isn't a studio config:\n" + parsed.message;
        }
        // The last good copy, if it said it may be kept and isn't too old.
        if (const std::optional<Copy> copy = readCopy(options, url)) {
            Result<StudioConfig> parsed = StudioConfig::parse(copy->text);
            const bool kept = parsed.ok() && parsed.value.keepCopy;
            const bool fresh = kept && (parsed.value.keepCopyDays <= 0 ||
                                        now() - copy->checked <= parsed.value.keepCopyDays * 86400.0);
            if (fresh) {
                config.config = std::move(parsed.value);
                config.fromCopy = true;
                config.checked = copy->checked;
                return;
            }
            removeCopy(options, url);
            if (kept) problem = firstLine(problem) + "; its copy here is too old to use";
        }
        config.problem = problem;
    }

    void readFile(LoadedStudioConfig& config) {
        const std::filesystem::path file = fromUtf8(config.location);
        config.folder = file.parent_path();
        std::ifstream input(file, std::ios::binary);
        if (!input) {
            config.problem = "it can't be read";
            return;
        }
        std::ostringstream text;
        text << input.rdbuf();
        Result<StudioConfig> parsed = StudioConfig::parse(text.str());
        if (!parsed.ok()) {
            config.problem = parsed.message;
            return;
        }
        config.config = std::move(parsed.value);
    }

    // `location` is absolute: a URL, or a file's path as UTF-8.
    void load(const std::string& location, const std::string& origin, bool required, int depth) {
        LoadedStudioConfig config;
        config.location = location;
        config.origin = origin;
        config.required = required;
        if (!seen.insert(location).second) {
            // Not required: the first reading of it stands for it.
            config.required = false;
            config.problem = "it is listed twice, or includes itself: it is read once";
            config.config.name = nameFrom(location);
            if (!isUrl(location)) config.folder = fromUtf8(location).parent_path();
            loaded.push_back(std::move(config));
            return;
        }
        if (isUrl(location)) {
            readUrl(config);
        } else {
            readFile(config);
        }
        if (config.config.name.empty()) config.config.name = nameFrom(location);
        if (config.problem.empty() && !names.insert(config.config.name).second) {
            config.problem = "another studio config is already named '" + config.config.name + "'";
        }
        const bool used = config.problem.empty();
        const std::string name = config.config.shownName();
        const std::vector<StudioInclude> includes = config.config.includes;
        const std::filesystem::path folder = config.folder;
        loaded.push_back(std::move(config));
        if (!used) return;
        for (const StudioInclude& include : includes) {
            std::string where;
            if (isUrl(include.location)) {
                where = include.location;
            } else if (folder.empty()) {
                where = urlBeside(location, include.location);
            } else {
                where = toUtf8(absolute(fromUtf8(include.location), folder));
            }
            if (depth >= kMaxIncludeDepth) {
                LoadedStudioConfig deep;
                deep.location = where;
                deep.origin = "included by " + name;
                deep.required = include.required;
                deep.config.name = nameFrom(where);
                deep.problem = "it is included too deep";
                loaded.push_back(std::move(deep));
                continue;
            }
            load(where, "included by " + name, include.required, depth + 1);
        }
    }

    void loadListed(const std::string& entry, const std::string& origin) {
        const std::string where = isUrl(entry) ? entry : toUtf8(absolute(fromUtf8(entry), options.workingFolder));
        load(where, origin, options.required, 0);
    }
};

Studio& processStudio() {
    static Studio instance;
    return instance;
}

}  // namespace

Result<StudioConfig> StudioConfig::parse(const std::string& json) {
    JsParseError error;
    const JsValue root = JsParseString(json, &error);
    if (!root.IsObject()) {
        std::string message = "it isn't a JSON object";
        if (!error.reason.empty()) {
            message = "it isn't valid JSON: " + error.reason + " (line " + std::to_string(error.line) + ")";
        }
        return Result<StudioConfig>::failure(Status::Error, message);
    }
    const JsObject& object = root.GetJsObject();
    std::vector<std::string> problems;
    StudioConfig config;

    config.name = textAt(object, "name", "", problems);
    if (!config.name.empty() && !isValidName(config.name)) {
        problems.push_back("\"name\": \"" + config.name +
                           "\" has to be lowercase letters, digits, '-', '_' and '.' (\"label\" is what people read)");
    }
    config.label = textAt(object, "label", "", problems);
    if (const auto keep = object.find("keepCopy"); keep != object.end()) {
        if (keep->second.IsBool()) {
            config.keepCopy = keep->second.GetBool();
        } else {
            problems.push_back("\"keepCopy\" has to be true or false");
        }
    }
    if (const auto days = object.find("keepCopyDays"); days != object.end()) {
        if ((days->second.IsReal() || days->second.IsInt()) && days->second.GetReal() >= 0) {
            config.keepCopyDays = days->second.GetReal();
        } else {
            problems.push_back("\"keepCopyDays\" has to be a number of days");
        }
    }
    if (const JsObject* info = objectAt(object, "info", problems)) {
        config.support = textAt(*info, "support", "\"info\": ", problems);
        config.message = textAt(*info, "message", "\"info\": ", problems);
        if (!config.support.empty() && !isHttpUrl(config.support)) {
            problems.push_back("\"info\": \"support\" has to be an http:// or https:// link");
            config.support.clear();
        }
    }
    readSettings(object, "settings", config.settings, problems);
    readSettings(object, "defaults", config.defaults, problems);
    if (const JsObject* plugins = objectAt(object, "plugins", problems)) {
        config.pluginFolders = listAt(*plugins, "folders", "\"plugins\": ", problems);
        config.requiredPlugins = listAt(*plugins, "required", "\"plugins\": ", problems);
    }
    if (const JsObject* scripts = objectAt(object, "scripts", problems)) {
        config.startupScriptFolders = listAt(*scripts, "startup", "\"scripts\": ", problems);
    }
    if (const JsObject* workspaces = objectAt(object, "workspaces", problems)) {
        config.workspaceFolders = listAt(*workspaces, "folders", "\"workspaces\": ", problems);
        config.defaultWorkspace = textAt(*workspaces, "default", "\"workspaces\": ", problems);
    }
    if (const JsObject* validation = objectAt(object, "validation", problems)) {
        config.validationFolders = listAt(*validation, "folders", "\"validation\": ", problems);
    }
    if (const JsObject* themes = objectAt(object, "themes", problems)) {
        config.themeFolders = listAt(*themes, "folders", "\"themes\": ", problems);
    }
    if (const JsObject* assets = objectAt(object, "assets", problems)) {
        config.assetsConfig = trimmed(textAt(*assets, "config", "\"assets\": ", problems));
        config.assetsEnvironment = trimmed(textAt(*assets, "environment", "\"assets\": ", problems));
    }
    if (const JsObject* env = objectAt(object, "env", problems)) {
        for (const auto& [name, value] : *env) {
            if (!value.IsString()) {
                problems.push_back("\"env\": \"" + name + "\" has to be text");
                continue;
            }
            config.env.emplace_back(name, value.GetString());
        }
    }
    if (const auto include = object.find("include"); include != object.end()) {
        if (!include->second.IsArray()) {
            problems.push_back("\"include\" has to be a list");
        } else {
            for (const JsValue& item : include->second.GetJsArray()) {
                StudioInclude entry;
                if (item.IsString()) {
                    entry.location = trimmed(item.GetString());
                } else if (item.IsObject()) {
                    const JsObject& named = item.GetJsObject();
                    const std::string path = trimmed(textAt(named, "path", "\"include\": ", problems));
                    const std::string url = trimmed(textAt(named, "url", "\"include\": ", problems));
                    entry.location = url.empty() ? path : url;
                    const auto required = named.find("required");
                    entry.required = required != named.end() && required->second.IsBool() && required->second.GetBool();
                }
                if (entry.location.empty()) {
                    problems.push_back("\"include\" has to hold paths, URLs, or { \"path\" or \"url\", \"required\" }");
                    continue;
                }
                config.includes.push_back(std::move(entry));
            }
        }
    }

    if (!problems.empty()) {
        std::string message;
        for (const std::string& problem : problems) message += (message.empty() ? "" : "\n") + problem;
        return Result<StudioConfig>::failure(Status::Error, message);
    }
    return Result<StudioConfig>::success(std::move(config));
}

std::filesystem::path machineStudioFolder() {
#if defined(_WIN32)
    return fromUtf8(TfGetenv("PROGRAMDATA", "C:/ProgramData")) / "usdcc" / "studio.d";
#elif defined(__APPLE__)
    return std::filesystem::path("/Library/Application Support/usdcc/studio.d");
#else
    return std::filesystem::path("/etc/usdcc/studio.d");
#endif
}

StudioOptions StudioOptions::fromEnvironment() {
    StudioOptions options;
    options.machineFolders.push_back(machineStudioFolder());
    options.environment = TfGetenv(kListVariable);
    const std::string required = trimmed(TfGetenv(kRequiredVariable));
    options.required = !required.empty() && required != "0";
    return options;
}

std::vector<std::string> splitStudioList(const std::string& value) {
    std::vector<std::string> list;
    size_t start = 0;
    while (start <= value.size()) {
        size_t end = value.find(';', start);
        if (end == std::string::npos) end = value.size();
        const std::string entry = trimmed(value.substr(start, end - start));
        if (!entry.empty()) list.push_back(entry);
        start = end + 1;
    }
    return list;
}

std::vector<LoadedStudioConfig> loadStudioConfigs(const StudioOptions& options) {
    Loader loader{options, {}, {}, {}};
    for (const std::filesystem::path& folder : options.machineFolders) {
        std::vector<std::filesystem::path> files;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
            if (entry.is_regular_file(error) && entry.path().extension() == ".json") files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());
        // Never required: a machine's file is there, or it wasn't put there.
        for (const std::filesystem::path& file : files) {
            loader.load(toUtf8(loader.absolute(file, {})), toUtf8(folder), false, 0);
        }
    }
    for (const std::string& entry : splitStudioList(options.environment)) loader.loadListed(entry, kListVariable);
    for (const std::string& entry : options.commandLine) {
        if (!trimmed(entry).empty()) loader.loadListed(trimmed(entry), "--studio-config");
    }
    return std::move(loader.loaded);
}

const StudioInfo* Studio::find(const std::string& nameOrLabel) const {
    for (const StudioInfo& config : configs) {
        if (config.name == nameOrLabel || (!config.label.empty() && config.label == nameOrLabel)) return &config;
    }
    return nullptr;
}

std::vector<std::string> Studio::missingRequired() const {
    std::vector<std::string> lines;
    for (const StudioInfo& config : configs) {
        if (config.required && !config.used()) lines.push_back(config.location + ": " + firstLine(config.problem));
    }
    return lines;
}

Studio Studio::merge(const std::vector<LoadedStudioConfig>& configs) {
    Studio studio;
    std::set<std::string> folderSeen;  // "<kind>|<folder>"
    std::set<std::string> pluginSeen;
    for (const LoadedStudioConfig& loaded : configs) {
        const StudioConfig& config = loaded.config;
        StudioInfo info;
        info.name = config.name;
        info.label = config.label;
        info.location = loaded.location;
        info.origin = loaded.origin;
        info.problem = loaded.problem;
        info.required = loaded.required;
        info.fromCopy = loaded.fromCopy;
        info.checked = loaded.checked;
        info.support = config.support;
        info.message = config.message;
        studio.configs.push_back(info);
        if (!loaded.problem.empty()) continue;
        const std::string shown = config.shownName();

        for (const auto& [key, value] : config.settings) {
            const auto first = studio.locked.find(key);
            if (first == studio.locked.end()) {
                studio.locked[key] = StudioSetting{value, shown};
            } else if (first->second.value != value) {
                studio.warnings.push_back(shown + " locks " + key + ", which " + first->second.config +
                                          " locks already: " + first->second.config + "'s value is used");
            }
        }
        for (const auto& [key, value] : config.defaults) studio.defaults[key] = StudioSetting{value, shown};

        const auto addFolders = [&](const char* kind, const std::vector<std::string>& from, std::vector<StudioFolder>& into) {
            for (const std::string& text : from) {
                std::filesystem::path folder = fromUtf8(text);
                if (folder.is_relative()) {
                    if (loaded.folder.empty()) {
                        studio.warnings.push_back(shown + ": the " + kind + " folder \"" + text +
                                                  "\" is left out, as a config from a URL can't name a folder beside it");
                        continue;
                    }
                    folder = loaded.folder / folder;
                }
                folder = folder.lexically_normal();
                if (!folderSeen.insert(std::string(kind) + "|" + toUtf8(folder)).second) continue;
                into.push_back(StudioFolder{folder, shown});
            }
        };
        addFolders("plugins", config.pluginFolders, studio.pluginFolders);
        addFolders("startup scripts", config.startupScriptFolders, studio.startupScriptFolders);
        addFolders("workspaces", config.workspaceFolders, studio.workspaceFolders);
        addFolders("validation", config.validationFolders, studio.validationFolders);
        addFolders("themes", config.themeFolders, studio.themeFolders);

        for (const std::string& id : config.requiredPlugins) {
            if (pluginSeen.insert(id).second) studio.requiredPlugins.push_back(StudioPlugin{id, shown});
        }
        if (!config.defaultWorkspace.empty()) studio.defaultWorkspace = StudioPlugin{config.defaultWorkspace, shown};

        if (!config.assetsConfig.empty()) {
            SourceEntry source;
            source.alias = config.name;
            source.studio = true;
            source.keepCopy = config.keepCopy;
            if (isUrl(config.assetsConfig)) {
                source.url = config.assetsConfig;
            } else if (loaded.folder.empty() && fromUtf8(config.assetsConfig).is_relative()) {
                source.url = urlBeside(loaded.location, config.assetsConfig);
            } else {
                std::filesystem::path file = fromUtf8(config.assetsConfig);
                if (file.is_relative()) file = loaded.folder / file;
                source.path = toUtf8(file.lexically_normal());
            }
            studio.assetSources.push_back(std::move(source));
        }
        if (!config.assetsEnvironment.empty()) {
            const bool qualified = config.assetsEnvironment.find('/') != std::string::npos;
            studio.assetsEnvironment = qualified || config.assetsConfig.empty()
                                           ? config.assetsEnvironment
                                           : qualifiedId(config.name, config.assetsEnvironment);
        }

        const int index = static_cast<int>(studio.configs.size()) - 1;
        for (const auto& [name, value] : config.env) {
            if (name.empty() || name.find_first_of("= \t\r\n") != std::string::npos) {
                studio.warnings.push_back(shown + ": \"" + name + "\" can't be an environment variable's name");
                continue;
            }
            if (name == kListVariable || name == kRequiredVariable) {
                studio.warnings.push_back(shown + ": " + name + " isn't set, as it is what finds the studio configs");
                continue;
            }
            studio.env.push_back(StudioVariable{name, value, shown, index});
        }
    }
    return studio;
}

const Studio& studio() { return processStudio(); }

void setStudio(Studio studio) { processStudio() = std::move(studio); }

std::string expandVariables(const std::string& value, const std::function<std::string(const std::string&)>& lookup) {
    std::string result;
    size_t at = 0;
    while (at < value.size()) {
        if (value.compare(at, 3, "$${") == 0) {
            result += "${";
            at += 3;
            continue;
        }
        if (value.compare(at, 2, "${") == 0) {
            const size_t end = value.find('}', at + 2);
            if (end != std::string::npos) {
                result += lookup(value.substr(at + 2, end - at - 2));
                at = end + 1;
                continue;
            }
        }
        result += value[at++];
    }
    return result;
}

std::vector<std::pair<std::string, std::string>> studioEnvironment(
    const Studio& studio, const std::function<std::string(const std::string&)>& lookup) {
    std::vector<std::pair<std::string, std::string>> result;
    std::map<std::string, std::string> set;  // by the configs before
    size_t at = 0;
    while (at < studio.env.size()) {
        const int config = studio.env[at].index;
        const auto before = [&set, &lookup](const std::string& name) {
            const auto found = set.find(name);
            return found != set.end() ? found->second : lookup(name);
        };
        std::vector<std::pair<std::string, std::string>> ofConfig;
        for (; at < studio.env.size() && studio.env[at].index == config; ++at) {
            ofConfig.emplace_back(studio.env[at].name, expandVariables(studio.env[at].value, before));
        }
        for (auto& [name, value] : ofConfig) {
            set[name] = value;
            result.emplace_back(name, std::move(value));
        }
    }
    return result;
}

}  // namespace usdcc::assets
