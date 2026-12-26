#include "usdcc/assets/disk_cache.h"

#include "usdcc/assets/config.h"
#include "usdcc/assets/paths.h"
#include "usdcc/assets/uri.h"
#include "usdcc/assets/versioning.h"

#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/base/tf/getenv.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <memory>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

namespace usdcc::assets {

namespace {

namespace fs = std::filesystem;

// The folder of this layout in the cache's root. The copies of an earlier one, which
// nothing finds any more, go at the next trim.
constexpr const char* kLayout = "v2";
// Another process's lock that nothing has touched for this long was left by a crash.
constexpr auto kStaleLock = std::chrono::seconds(30);
constexpr auto kLockHeartbeat = std::chrono::seconds(5);
constexpr uint64_t kTrimEvery = 64ull * 1024 * 1024;

// Of the path, not of a query string after it: ".usd", or nothing unless it's letters
// and digits. Only for people and tools looking at the file; USD goes by the URL.
std::string extensionOf(const std::string& path) {
    const std::string plain = path.substr(0, path.find('?'));
    const size_t slash = plain.rfind('/');
    const size_t dot = plain.rfind('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot + 1 == plain.size()) return {};
    const std::string extension = plain.substr(dot);
    if (extension.size() > 16) return {};
    for (size_t i = 1; i < extension.size(); ++i) {
        if (!std::isalnum(static_cast<unsigned char>(extension[i]))) return {};
    }
    return extension;
}

// The path's part of a cache file's name: the same for every version of it, and
// different for paths that differ only in case or in a trailing dot.
std::string pathKey(const std::string& path) { return stableHash("path|" + path, 16); }

bool isInside(const fs::path& file, const fs::path& folder) {
    const fs::path relative = file.lexically_relative(folder);
    return !relative.empty() && *relative.begin() != "..";
}

fs::path recordOf(const fs::path& file) {
    fs::path record = file;
    record += ".meta";
    return record;
}

bool isVersionFile(const fs::path& file) {
    const std::string name = toUtf8(file.filename());
    if (name.find('@') == std::string::npos) return false;
    for (const char* other : {".meta", ".part", ".lock"}) {
        const std::string suffix = other;
        if (name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) return false;
    }
    return true;
}

void writeRecord(const fs::path& file, const Endpoint& endpoint, const std::string& path, const Entry& entry) {
    PXR_NAMESPACE_USING_DIRECTIVE
    JsObject record;
    record["url"] = JsValue(endpoint.url + path);
    record["path"] = JsValue(path);
    record["endpoint"] = JsValue(endpoint.id);
    record["etag"] = JsValue(entry.etag);
    record["modified"] = JsValue(entry.modified);
    record["size"] = JsValue(static_cast<uint64_t>(entry.size));
    std::ofstream output(recordOf(file), std::ios::binary | std::ios::trunc);
    output << JsWriteToString(JsValue(record));
}

// The Entry it holds, and the path on the endpoint into `path`.
std::optional<Entry> readRecord(const fs::path& file, std::string* path = nullptr) {
    PXR_NAMESPACE_USING_DIRECTIVE
    std::ifstream input(recordOf(file), std::ios::binary);
    if (!input) return std::nullopt;
    std::ostringstream text;
    text << input.rdbuf();
    const JsValue parsed = JsParseString(text.str());
    if (!parsed.IsObject()) return std::nullopt;
    const JsObject& object = parsed.GetJsObject();
    Entry entry;
    const auto etag = object.find("etag");
    if (etag != object.end() && etag->second.IsString()) entry.etag = etag->second.GetString();
    const auto modified = object.find("modified");
    if (modified != object.end() && (modified->second.IsReal() || modified->second.IsInt())) entry.modified = modified->second.GetReal();
    const auto size = object.find("size");
    if (size != object.end() && size->second.IsInt()) entry.size = size->second.GetUInt64();
    if (path) {
        const auto stored = object.find("path");
        *path = stored != object.end() && stored->second.IsString() ? stored->second.GetString() : std::string();
    }
    return entry;
}

// The record's time is the version's last use, which is what trim() goes by.
void touch(const fs::path& file) {
    std::error_code error;
    fs::last_write_time(file, fs::file_time_type::clock::now(), error);
}

fs::file_time_type lastUse(const fs::path& file) {
    std::error_code error;
    fs::file_time_type time = fs::last_write_time(recordOf(file), error);
    if (error) time = fs::last_write_time(file, error);
    return time;
}

// A folder beside the file a download goes to, held by the process downloading it:
// making a folder either works or says it's there, in one step, on every platform.
class DownloadLock {
public:
    explicit DownloadLock(const fs::path& file) : m_lock(file) { m_lock += ".lock"; }
    ~DownloadLock() { release(); }

    enum class Outcome {
        Held,
        FileThere,  // it appeared while waiting: someone else downloaded it
        Failed,     // the lock can't be made at all: `why` says why
    };

    Outcome acquire(const fs::path& file, std::error_code* why) {
        std::error_code error;
        for (;;) {
            if (fs::create_directory(m_lock, error)) break;
            // A lock that is there already is no error; anything else (a folder that can't
            // be written, a full disk, no folder at all) won't go away by trying again.
            if (error) {
                if (why) *why = error;
                return Outcome::Failed;
            }
            if (fs::is_regular_file(file, error)) return Outcome::FileThere;
            const fs::file_time_type touched = fs::last_write_time(m_lock, error);
            if (!error && fs::file_time_type::clock::now() - touched > kStaleLock) {
                fs::remove(m_lock, error);
                continue;
            }
            // Held by someone else, or gone meanwhile: try again in a moment.
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        m_held = true;
        m_heartbeat = std::thread([this]() {
            std::unique_lock<std::mutex> lock(m_mutex);
            while (!m_condition.wait_for(lock, kLockHeartbeat, [this]() { return !m_held; })) touch(m_lock);
        });
        return Outcome::Held;
    }

    void release() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_held) return;
            m_held = false;
        }
        m_condition.notify_all();
        if (m_heartbeat.joinable()) m_heartbeat.join();
        std::error_code error;
        fs::remove(m_lock, error);
    }

private:
    fs::path m_lock;
    std::mutex m_mutex;
    std::condition_variable m_condition;
    bool m_held = false;
    std::thread m_heartbeat;
};

std::unique_ptr<DiskCache>& sharedCache() {
    static std::unique_ptr<DiskCache> instance;
    return instance;
}

std::mutex& sharedMutex() {
    static std::mutex mutex;
    return mutex;
}

fs::path defaultRoot() {
    const std::string named = PXR_NS::TfGetenv("USDCC_ASSET_CACHE");
    if (!named.empty()) return fromUtf8(named);
    return userDataFolder() / "asset-cache";
}

}  // namespace

DiskCache::DiskCache(fs::path root) : m_root(std::move(root)) {}

DiskCache& DiskCache::shared() {
    std::lock_guard<std::mutex> lock(sharedMutex());
    if (!sharedCache()) sharedCache() = std::make_unique<DiskCache>(defaultRoot());
    return *sharedCache();
}

void DiskCache::setSharedRoot(const fs::path& root) {
    std::lock_guard<std::mutex> lock(sharedMutex());
    std::optional<uint64_t> limit;
    std::optional<uint64_t> configLimit;
    if (sharedCache()) {
        std::lock_guard<std::mutex> old(sharedCache()->m_mutex);
        limit = sharedCache()->m_limit;
        configLimit = sharedCache()->m_configLimit;
    }
    // Leaked on purpose when replaced: a thread may be in the old one's ensure().
    sharedCache().release();  // NOLINT(bugprone-unused-return-value): leaked on purpose, as above
    sharedCache() = std::make_unique<DiskCache>(root);
    sharedCache()->m_limit = limit;
    sharedCache()->m_configLimit = configLimit;
}

namespace {

// `path` without a pin after its name, for a scheme with revisions: a copy of test.usda@3
// keeps the extension .usda, for whatever opens the local file (docs/done/FILE_REVISIONS.md §4.2).
std::string unpinned(const Endpoint& endpoint, const std::string& path) {
    const std::shared_ptr<Versioning> versioning = versioningFor(endpoint.scheme);
    return versioning ? versioning->parse(path).base : path;
}

}  // namespace

fs::path DiskCache::fileFor(const Endpoint& endpoint, const std::string& path, const Entry& version) const {
    // "/chars/Hero.usd" -> v2/<endpoint>/3f/3f9a1c2e7b04d8aa@7c21aa04.usd: nothing of the
    // path but its extension, so no case, reserved name or length of a server's path
    // matters here. The record beside it says which path it is.
    const std::string key = pathKey(path);
    return m_root / kLayout / endpoint.cacheId() / key.substr(0, 2) /
           (key + "@" + version.versionKey() + extensionOf(unpinned(endpoint, path)));
}

void DiskCache::handedOut(const fs::path& file) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_handedOut[toUtf8(file)] = std::chrono::steady_clock::now();
}

std::optional<fs::path> DiskCache::find(const Endpoint& endpoint, const std::string& path, const Entry& version) {
    const fs::path file = fileFor(endpoint, path, version);
    std::error_code error;
    if (!fs::is_regular_file(file, error)) return std::nullopt;
    touch(recordOf(file));
    handedOut(file);
    return file;
}

std::optional<std::pair<fs::path, Entry>> DiskCache::findAny(const Endpoint& endpoint, const std::string& path) {
    // Every version's name starts and ends the same; only the key between differs.
    const fs::path pattern = fileFor(endpoint, path, Entry());
    const std::string name = toUtf8(pattern.filename());
    const std::string prefix = name.substr(0, name.find('@') + 1);
    const std::string extension = extensionOf(path);

    std::optional<std::pair<fs::path, Entry>> newest;
    fs::file_time_type newestUse{};
    std::error_code error;
    // Stepped with increment(error): a range-for's ++ throws, as when another process
    // removes a file meanwhile.
    std::error_code walking;
    for (auto it = fs::directory_iterator(pattern.parent_path(), walking); !walking && it != fs::directory_iterator();
         it.increment(walking)) {
        const fs::directory_entry& each = *it;
        const std::string other = toUtf8(each.path().filename());
        if (other.rfind(prefix, 0) != 0 || !isVersionFile(each.path())) continue;
        if (other.size() != prefix.size() + 8 + extension.size()) continue;
        std::string stored;
        const std::optional<Entry> entry = readRecord(each.path(), &stored);
        // Two paths with one hash: not this one's.
        if (!entry || stored != path) continue;
        const fs::file_time_type used = lastUse(each.path());
        if (!newest || used > newestUse) {
            newest = std::make_pair(each.path(), *entry);
            newestUse = used;
        }
    }
    if (newest) {
        touch(recordOf(newest->first));
        handedOut(newest->first);
    }
    return newest;
}

Result<fs::path> DiskCache::ensure(const Endpoint& endpoint, const std::string& path, const Entry& version,
                                   const Download& download) {
    using FileResult = Result<fs::path>;
    if (const std::optional<fs::path> cached = find(endpoint, path, version)) return FileResult::success(*cached);
    const fs::path file = fileFor(endpoint, path, version);
    const std::string key = toUtf8(file);

    std::promise<FileResult> promise;
    std::shared_future<FileResult> running;
    bool mine = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_inFlight.find(key);
        if (found != m_inFlight.end()) {
            running = found->second;
        } else {
            running = promise.get_future().share();
            m_inFlight[key] = running;
            mine = true;
        }
    }
    if (!mine) return running.get();

    FileResult result;
    uint64_t added = 0;
    try {
        std::error_code error;
        fs::create_directories(file.parent_path(), error);
        DownloadLock lock(file);
        std::error_code lockError;
        const DownloadLock::Outcome taken = lock.acquire(file, &lockError);
        if (taken == DownloadLock::Outcome::Failed) {
            result = FileResult::failure(Status::Error,
                                         "can't write in " + toUtf8(file.parent_path()) + ": " + lockError.message());
        } else if (taken == DownloadLock::Outcome::FileThere || fs::is_regular_file(file, error)) {
            // Another process, or another thread between find() and taking the slot, finished it.
            result = FileResult::success(file);
        } else {
            static std::atomic<uint64_t> counter{0};
            fs::path part = file;
            part += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 100000000) + "-" +
                    std::to_string(counter.fetch_add(1)) + ".part";
            const Result<Entry> downloaded = download(part);
            if (!downloaded.ok()) {
                fs::remove(part, error);
                result = FileResult::failure(downloaded.status, downloaded.message);
            } else {
                fs::rename(part, file, error);
                if (error) fs::remove(part, error);
                if (fs::is_regular_file(file, error)) {
                    writeRecord(file, endpoint, path, version);
                    added = fs::file_size(file, error);
                    result = FileResult::success(file);
                } else {
                    result = FileResult::failure(Status::Error, "can't write " + toUtf8(file));
                }
            }
        }
    } catch (const std::exception& failure) {
        result = FileResult::failure(Status::Error, failure.what());
    }
    bool trimNow = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (result.ok()) m_handedOut[key] = std::chrono::steady_clock::now();
        m_addedSinceTrim += added;
        if (m_addedSinceTrim >= std::min(kTrimEvery, effectiveLimit() / 8 + 1)) {
            m_addedSinceTrim = 0;
            trimNow = true;
        }
    }
    promise.set_value(result);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_inFlight.erase(key);
    }
    if (trimNow) trim();
    return result;
}

uint64_t DiskCache::effectiveLimit() const {
    if (m_limit) return *m_limit;
    if (m_configLimit) return *m_configLimit;
    return kDefaultLimit;
}

void DiskCache::limitChanged(uint64_t before) {
    // A smaller cache: the next download trims, whatever it adds.
    if (effectiveLimit() < before) m_addedSinceTrim = kTrimEvery;
}

void DiskCache::setLimit(std::optional<uint64_t> bytes) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint64_t before = effectiveLimit();
    m_limit = bytes;
    limitChanged(before);
}

void DiskCache::setConfigLimit(std::optional<uint64_t> bytes) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint64_t before = effectiveLimit();
    m_configLimit = bytes;
    limitChanged(before);
}

uint64_t DiskCache::limit() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return effectiveLimit();
}

uint64_t DiskCache::size() const {
    uint64_t total = 0;
    std::error_code error;
    std::error_code walking;  // see findAny()
    for (auto it = fs::recursive_directory_iterator(m_root, walking); !walking && it != fs::recursive_directory_iterator();
         it.increment(walking)) {
        if (it->is_regular_file(error) && isVersionFile(it->path())) total += it->file_size(error);
    }
    return total;
}

DiskCache::Cleared DiskCache::clear(std::chrono::seconds grace) {
    std::set<std::string> kept;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto now = std::chrono::steady_clock::now();
        for (const auto& [file, when] : m_handedOut) {
            if (now - when < grace) kept.insert(file);
        }
        m_addedSinceTrim = 0;
    }
    Cleared cleared;
    std::vector<fs::path> versions;
    std::vector<fs::path> records;
    std::vector<fs::path> parts;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(m_root, error); !error && it != fs::recursive_directory_iterator();
         it.increment(error)) {
        const fs::path& file = it->path();
        const std::string name = toUtf8(file.filename());
        const auto endsWith = [&name](std::string_view suffix) {
            return name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
        };
        if (it->is_directory(error)) {
            // A download's lock: its owner removes it.
            if (endsWith(".lock")) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(error)) continue;
        if (isVersionFile(file)) {
            versions.push_back(file);
        } else if (endsWith(".meta")) {
            records.push_back(file);
        } else if (endsWith(".part")) {
            parts.push_back(file);
        }
    }
    for (const fs::path& version : versions) {
        const uint64_t size = fs::file_size(version, error);
        // Open in some process: Windows refuses, and it stays with its record.
        if (kept.count(toUtf8(version)) || !fs::remove(version, error) || error) {
            ++cleared.kept;
            continue;
        }
        ++cleared.files;
        cleared.bytes += size;
    }
    // Records whose version is gone, now or before.
    for (const fs::path& record : records) {
        fs::path version = record;
        version.replace_extension();
        if (!fs::exists(version, error)) fs::remove(record, error);
    }
    // A download still running writes to its part; one untouched for a while was cut off.
    const auto stale = fs::file_time_type::clock::now() - kStaleLock;
    for (const fs::path& part : parts) {
        const fs::file_time_type written = fs::last_write_time(part, error);
        if (!error && written < stale) fs::remove(part, error);
    }
    return cleared;
}

void DiskCache::trim(std::chrono::seconds grace) {
    struct Version {
        fs::path file;
        uint64_t size;
        fs::file_time_type used;
    };
    std::vector<Version> versions;
    uint64_t total = 0;
    std::error_code error;
    const fs::path current = m_root / kLayout;
    // See findAny(). This runs on a downloading thread, inside the resolver.
    std::error_code walking;
    for (auto it = fs::recursive_directory_iterator(m_root, walking); !walking && it != fs::recursive_directory_iterator();
         it.increment(walking)) {
        const fs::directory_entry& each = *it;
        if (!each.is_regular_file(error) || !isVersionFile(each.path())) continue;
        const uint64_t size = each.file_size(error);
        // An earlier layout's copy, which nothing finds any more. Only with its record:
        // that says it's one of the cache's.
        if (!isInside(each.path(), current) && fs::exists(recordOf(each.path()), error) &&
            fs::remove(each.path(), error) && !error) {
            fs::remove(recordOf(each.path()), error);
            continue;
        }
        versions.push_back({each.path(), size, lastUse(each.path())});
        total += size;
    }
    uint64_t limit = 0;
    std::set<std::string> kept;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        limit = effectiveLimit();
        m_addedSinceTrim = 0;
        const auto now = std::chrono::steady_clock::now();
        for (auto it = m_handedOut.begin(); it != m_handedOut.end();) {
            if (now - it->second < grace) {
                kept.insert(it->first);
                ++it;
            } else {
                it = m_handedOut.erase(it);
            }
        }
    }
    if (total <= limit) return;
    std::sort(versions.begin(), versions.end(), [](const Version& a, const Version& b) { return a.used < b.used; });
    for (const Version& version : versions) {
        if (total <= limit) break;
        if (kept.count(toUtf8(version.file))) continue;
        // Another process may have it open: on Windows that refuses, and it stays.
        if (!fs::remove(version.file, error) || error) continue;
        fs::remove(recordOf(version.file), error);
        total -= std::min(total, version.size);
    }
}

}  // namespace usdcc::assets
