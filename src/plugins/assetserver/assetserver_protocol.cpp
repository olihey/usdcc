// The resolver and transport for usdcc:// (docs/ASSET_SERVER.md §10): a library on a
// usdcc asset server (src/usdcc_assetserver). A named protocol: usdcc://<name>/<path>,
// where an endpoint is one library, its URL the library's own on the server:
//
//     https://assets.studio.local:8443/api/v1/libraries/show
//
// The server never passes a file. It answers a file with a URL of its S3 store, signed
// for that one file and good for minutes, so a download is two requests: one to the
// server with the login, one to the store with none. A save is the same the other way:
// the server is told the file's hash and what the save is based on, and signs a URL the
// store takes only that content through, and only if the file is still that version.
//
// An item (a folder) has revisions when someone publishes it, and a path pins one on the
// item's folder: usdcc://show/Props/Crate@12/Crate.usd, or @approved for a label
// (docs/ASSET_SERVER.md §6). The server reads a pinned path as any other; usdcc keeps the pin in
// the path, and the Versioning here is what its revision menus are made from
// (docs/ASSET_PATH_ACTIONS.md §4).
#include "usdcc/assets/caching_resolver.h"
#include "usdcc/assets/credentials.h"
#include "usdcc/assets/hash.h"
#include "usdcc/assets/http_client.h"
#include "usdcc/assets/transport.h"
#include "usdcc/assets/uri.h"
#include "usdcc/assets/versioning.h"

#include <pxr/pxr.h>
#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/usd/ar/defineResolver.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace {

using namespace usdcc::assets;
PXR_NAMESPACE_USING_DIRECTIVE

// What the server says when it refuses: {"code": "too_many", "message": "<a sentence>"}.
struct Refusal {
    std::string code;
    std::string message;
};

std::string textOf(const JsObject& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->second.IsString() ? found->second.GetString() : std::string();
}

Refusal refusalOf(const HttpResponse& response) {
    Refusal refusal;
    if (response.body.empty() || response.body.front() != '{') return refusal;
    const JsValue root = JsParseString(response.body);
    if (!root.IsObject()) return refusal;
    refusal.code = textOf(root.GetJsObject(), "code");
    refusal.message = textOf(root.GetJsObject(), "message");
    return refusal;
}

// "http://host:9000" of "http://host:9000/show/a.usd?X-Amz-…": never the rest, which is a
// login for some minutes.
std::string originOf(const std::string& url) {
    const size_t start = url.find("://");
    if (start == std::string::npos) return std::string();
    return url.substr(0, url.find_first_of("/?#", start + 3));
}

bool startsWith(const std::string& text, const std::string& prefix) { return text.rfind(prefix, 0) == 0; }

// What's wrong with an endpoint's URL that isn't a library's, as a sentence; empty for one
// that is. A library is at <server>/api/v1/libraries/<name>, and the server's own address,
// or <server>/<name>, is what's typed first: the server's router then answers every call
// with a 404, which would read as a folder that isn't there.
std::string whyNotALibrary(const std::string& url) {
    static const std::string kLibraries = "/libraries/";
    std::string plain = url.substr(0, url.find_first_of("?#"));
    while (!plain.empty() && plain.back() == '/') plain.pop_back();
    const size_t libraries = plain.rfind(kLibraries);
    if (libraries != std::string::npos && plain.find('/', libraries + kLibraries.size()) == std::string::npos) return std::string();

    // The library's name, when the URL has one folder that isn't part of the API's own path.
    const std::string origin = originOf(plain);
    std::vector<std::string> folders;
    for (size_t start = origin.size(); start < plain.size();) {
        const size_t end = std::min(plain.find('/', start + 1), plain.size());
        const std::string folder = plain.substr(start + 1, end - start - 1);
        if (folder != "api" && folder != "v1" && folder != "libraries") folders.push_back(folder);
        start = end;
    }
    std::string why = plain + " isn't a library's URL, which ends in /api/v1/libraries/<name>";
    if (!origin.empty() && folders.size() == 1) why += ": is it " + origin + "/api/v1/libraries/" + folders.front() + "?";
    // The other way to it, for someone who has the server's address and not a library's.
    return why + " (Edit > Asset Servers > Add from Server takes a server's address, and adds its libraries)";
}

// Where a server's API may be, from what was typed as its address, the likeliest first: a
// library's URL names it, and so does one that ends in /api/v1. Otherwise under the address
// as it is (a server behind a proxy's folder), then at the address's host: someone who
// typed <server>/<library> meant that server. None for what isn't an http(s) address.
std::vector<std::string> apisOf(const std::string& url) {
    static const std::string kApi = "/api/v1";
    std::string plain = url.substr(0, url.find_first_of("?#"));
    while (!plain.empty() && plain.back() == '/') plain.pop_back();
    if (!startsWith(plain, "http://") && !startsWith(plain, "https://")) return {};
    const std::string origin = originOf(plain);
    if (const size_t libraries = plain.rfind("/libraries"); libraries != std::string::npos && libraries >= origin.size()) {
        const size_t after = libraries + std::string("/libraries").size();
        if (after == plain.size() || plain[after] == '/') return {plain.substr(0, libraries)};
    }
    if (plain.size() >= origin.size() + kApi.size() && plain.compare(plain.size() - kApi.size(), kApi.size(), kApi) == 0) return {plain};
    std::vector<std::string> apis{plain + kApi};
    if (plain != origin) apis.push_back(origin + kApi);
    return apis;
}

// A pin as the server takes one: a revision's number, or a label.
bool isPin(const std::string& pin) {
    if (pin.empty()) return false;
    if (pin.front() >= '1' && pin.front() <= '9') {
        return pin.size() <= 9 && std::all_of(pin.begin(), pin.end(), [](char c) { return c >= '0' && c <= '9'; });
    }
    if (pin.front() < 'a' || pin.front() > 'z' || pin.size() > 64) return false;
    return std::all_of(pin.begin(), pin.end(),
                       [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
}

// Where a path's folders start: after usdcc://<server>/, or at once in a relative path.
size_t foldersStart(const std::string& assetPath) {
    const size_t scheme = assetPath.find("://");
    if (scheme == std::string::npos) return 0;
    const size_t host = assetPath.find('/', scheme + 3);
    return host == std::string::npos ? assetPath.size() : host + 1;
}

// The pinned folder of a path, as the server finds it (split_pin() in revisions.py): the first
// name `<item>@<pin>`, never the file's own (`wood@2.png` is a file).
struct PinAt {
    size_t at = std::string::npos;  // of the '@'
    size_t end = 0;                 // of the pin
};

PinAt pinIn(const std::string& assetPath) {
    for (size_t begin = foldersStart(assetPath); begin < assetPath.size();) {
        size_t end = assetPath.find('/', begin);
        const bool last = end == std::string::npos;
        if (last) end = assetPath.size();
        const size_t at = assetPath.rfind('@', end - 1);
        if (at != std::string::npos && at > begin) {
            const std::string pin = assetPath.substr(at + 1, end - at - 1);
            if (isPin(pin) && !(last && pin.find('.') != std::string::npos)) return {at, end};
        }
        if (last) break;
        begin = end + 1;
    }
    return {};
}

// "<Code>BadDigest</Code>" of an S3 error's body: what the store calls its refusal.
std::string s3CodeOf(const std::string& body) {
    const size_t start = body.find("<Code>");
    const size_t end = body.find("</Code>");
    if (start == std::string::npos || end == std::string::npos || end < start + 6 || end - start > 80) return std::string();
    return body.substr(start + 6, end - start - 6);
}

// What this process saved to a server, for as long as the server may not know of it.
//
// The server lists a library from its index, and the index learns of a save from the
// store, a moment after the store took it (docs/ASSET_SERVER.md §5.2). Until then its
// listing has the file as it was before, or not at all, and a stage saved and opened
// again would open the version before. The store's own answer to the upload is the truth,
// so what the server says of a file saved here is corrected with it:
//
//   - the ETag it had before, or no file where a new one was saved: the server hasn't
//     heard, and the answer is what was saved;
//   - the ETag that was saved: it has, and the save is forgotten;
//   - anything else: someone saved after, and theirs is the answer.
//
// And not for longer than a minute: a store's event that never comes is repaired by the
// server's own scan, and isn't something to cover up for ever.
class Saved {
public:
    void saved(const Endpoint& endpoint, const std::string& path, const std::string& knownEtag, const Entry& entry) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const Clock::time_point now = Clock::now();
        for (auto each = m_files.begin(); each != m_files.end();) each = now - each->second.when > kBehind ? m_files.erase(each) : std::next(each);
        One one;
        one.entry = entry;
        one.when = now;
        if (knownEtag.empty()) {
            one.wasMissing = true;
        } else if (knownEtag == "*") {
            one.wasAnything = true;
        } else {
            one.before.push_back(knownEtag);
        }
        const std::string key = keyOf(endpoint, path);
        const auto last = m_files.find(key);
        if (last != m_files.end() && last->second.entry.etag == knownEtag) {
            // Saved over this process's last save: what was there before that one is before this one too.
            one.wasMissing = one.wasMissing || last->second.wasMissing;
            one.wasAnything = one.wasAnything || last->second.wasAnything;
            one.before.insert(one.before.end(), last->second.before.begin(), last->second.before.end());
        }
        m_files[key] = std::move(one);
    }

    // The server's word about one file, asked for by itself: whether it has it (`found`),
    // and as what (`entry`). Whether there is one, with `entry` what was saved where the
    // server hasn't heard.
    bool file(const Endpoint& endpoint, const std::string& path, bool found, Entry* entry) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const auto at = m_files.find(keyOf(endpoint, path));
        if (at == m_files.end()) return found;
        // The version that was saved says nothing about the index: the server asks its store
        // about a file its index doesn't know, and that is the store's answer. Only a listing
        // with it in says the index has heard.
        if (found && entry->etag == at->second.entry.etag) return true;
        const Entry mine = at->second.entry;
        if (!behind(at, found, found ? entry->etag : std::string())) return found;
        *entry = mine;
        return true;
    }

    // Whether a file saved here is in `folder` or below it: the folder is there then,
    // whatever the server says.
    bool hasBelow(const Endpoint& endpoint, const std::string& folder) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const std::string prefix = keyOf(endpoint, folder) + "/";
        const auto at = m_files.lower_bound(prefix);
        return at != m_files.end() && startsWith(at->first, prefix) && Clock::now() - at->second.when <= kBehind;
    }

    // A page of `folder` as the server listed it. A file it lists is corrected on any page.
    // What it doesn't list is added only to a listing that is whole in one page: on one of
    // several there's no telling which page a name belongs to, and a new file shows up in
    // a folder that big when the server has heard of it.
    void page(const Endpoint& endpoint, const std::string& folder, bool whole, EntryPage* listing) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const std::string prefix = keyOf(endpoint, folder) + "/";
        for (auto at = m_files.lower_bound(prefix); at != m_files.end() && startsWith(at->first, prefix);) {
            const auto next = std::next(at);
            const std::string below = at->first.substr(prefix.size());
            const size_t slash = below.find('/');
            const std::string name = below.substr(0, slash);
            const bool isFolder = slash != std::string::npos;
            const auto listed = std::find_if(listing->entries.begin(), listing->entries.end(),
                                             [&](const Entry& entry) { return entry.name == name && entry.isFolder == isFolder; });
            const bool found = listed != listing->entries.end();
            Entry mine = at->second.entry;
            if (isFolder) {
                // Saved into a folder below this one: that folder is there.
                mine = Entry();
                mine.name = name;
                mine.isFolder = true;
                if (!found && whole && Clock::now() - at->second.when <= kBehind) add(listing, std::move(mine));
            } else if (found || whole) {
                if (behind(at, found, found ? listed->etag : std::string())) {
                    if (found) {
                        *listed = std::move(mine);
                    } else {
                        add(listing, std::move(mine));
                    }
                }
            }
            at = next;
        }
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::seconds kBehind{60};

    struct One {
        Entry entry;
        std::vector<std::string> before;  // the ETags it had before
        bool wasMissing = false;          // it was saved as a new file
        bool wasAnything = false;         // or over whatever was there
        Clock::time_point when;
    };
    using Files = std::map<std::string, One>;

    // A path as the server has it, under the library's URL: no escapes, no slash at the end.
    static std::string keyOf(const Endpoint& endpoint, const std::string& path) {
        std::string plain = percentDecode(path);
        while (!plain.empty() && plain.back() == '/') plain.pop_back();
        return endpoint.url + "\n" + plain;
    }

    // Whether the server's word about the file is from before it was saved. When it isn't,
    // the save is forgotten: the server knows better from here on.
    bool behind(Files::iterator at, bool found, const std::string& etag) {
        const One& one = at->second;
        bool is = false;
        if (Clock::now() - one.when > kBehind) {
            is = false;
        } else if (!found) {
            is = one.wasMissing || one.wasAnything;
        } else if (etag != one.entry.etag) {
            is = one.wasAnything || std::find(one.before.begin(), one.before.end(), etag) != one.before.end();
        }
        if (!is) m_files.erase(at);
        return is;
    }

    // By name, as the server lists.
    static void add(EntryPage* listing, Entry entry) {
        const auto after =
            std::find_if(listing->entries.begin(), listing->entries.end(), [&](const Entry& each) { return each.name > entry.name; });
        listing->entries.insert(after, std::move(entry));
    }

    std::mutex m_mutex;
    Files m_files;
};

class AssetServerTransport final : public Transport {
public:
    Result<Entry> stat(const Endpoint& endpoint, const std::string& path, Cancel& cancel) override {
        Progress quiet;
        HttpRequest request = requestFor(endpoint, "/files", path);
        request.method = "HEAD";
        const HttpResponse response = httpRequest(request, quiet, cancel);
        // A HEAD has no body, so no sentence of the server's and no code of its own. Its one
        // 400 for a path is "no library can hold a file of that name".
        if (response.status == Status::Ok && response.code == 400) return Result<Entry>::failure(Status::Missing);
        Entry entry;
        entry.name = nameOf(path);
        if (const Status status = statusOf(response, Refusal()); status != Status::Ok) {
            // Unless it was saved here a moment ago, and the server hasn't heard.
            if (status == Status::Missing && m_saved.file(endpoint, path, false, &entry)) return Result<Entry>::success(std::move(entry));
            if (status == Status::Missing && m_saved.hasBelow(endpoint, path)) {
                entry.isFolder = true;
                return Result<Entry>::success(std::move(entry));
            }
            return Result<Entry>::failure(status, saidBy(endpoint, response, Refusal()));
        }
        entry.isFolder = response.header("x-usdcc-kind") == "folder";
        if (entry.isFolder) return Result<Entry>::success(std::move(entry));
        if (const std::optional<uint64_t> bytes = parseByteCount(response.header("x-usdcc-size"))) entry.size = *bytes;
        // As the store's header has it, quotes and all: the cache compares ETags as text.
        entry.etag = response.header("etag");
        entry.modified = parseHttpDate(response.header("last-modified"));
        m_saved.file(endpoint, path, true, &entry);
        return Result<Entry>::success(std::move(entry));
    }

    bool canList() const override { return true; }

    // For resolving: the whole folder in one answer when it's small. The server refuses a
    // folder with more entries than it lists at once ("too_many"), and resolving then asks
    // about each file it needs by itself: one request, not a hundred pages for one file
    // (docs/ASSET_SERVER_IMPLEMENTATION.md §3.5).
    Result<std::vector<Entry>> list(const Endpoint& endpoint, const std::string& folder, Cancel& cancel) override {
        using Listed = Result<std::vector<Entry>>;
        Result<EntryPage> page = tree(endpoint, folder, "?whole=1", true, cancel);
        if (!page.ok()) return Listed::failure(page.status, page.message);
        return Listed::success(std::move(page.value.entries));
    }

    // For browsing: a page, from where the one before ended.
    Result<EntryPage> listPage(const Endpoint& endpoint, const std::string& folder, const std::string& from,
                               Cancel& cancel) override {
        return tree(endpoint, folder, from.empty() ? std::string() : "?after=" + percentEncodeStrict(from, false), from.empty(), cancel);
    }

    Result<Entry> fetch(const Endpoint& endpoint, const std::string& path, const std::filesystem::path& into,
                        const std::string& knownEtag, Progress& progress, Cancel& cancel) override {
        // Twice at most: a URL is good for minutes, and one that ran out on the way to the
        // store is refused there with a 403. The server is asked for another, once.
        for (int attempt = 0;; ++attempt) {
            const Result<std::string> url = signedUrl(endpoint, path, cancel);
            if (!url.ok()) return Result<Entry>::failure(url.status, url.message);

            // To the store, with no login in any setup: no credential is named, so none is
            // sent, whichever host the URL has. The URL is the login.
            HttpRequest request;
            request.url = url.value;
            request.into = into;
            if (!knownEtag.empty()) request.headers.push_back("If-None-Match: " + knownEtag);
            const HttpResponse response = httpRequest(request, progress, cancel);
            const std::string store = "the store at " + originOf(url.value);
            if (response.status == Status::Cancelled) return Result<Entry>::failure(response.status, response.message);
            if (response.status != Status::Ok) {
                return Result<Entry>::failure(response.status, store + " didn't answer: " + response.message);
            }
            if (response.code == 403 && attempt == 0) continue;
            const Status status = statusOfHttpCode(response.code);
            if (status == Status::NotModified) return Result<Entry>::failure(status);
            if (response.code == 403) {
                return Result<Entry>::failure(Status::NotAllowed, store + " refused the URL the server signed for it, twice (HTTP 403)");
            }
            if (status != Status::Ok) {
                return Result<Entry>::failure(status, store + " answered HTTP " + std::to_string(response.code));
            }
            Entry entry;
            entry.name = nameOf(path);
            entry.etag = response.header("etag");
            entry.modified = parseHttpDate(response.header("last-modified"));
            if (const std::optional<uint64_t> bytes = parseByteCount(response.header("content-length"))) entry.size = *bytes;
            return Result<Entry>::success(std::move(entry));
        }
    }

    bool canPut() const override { return true; }

    // A save (docs/ASSET_SERVER.md §5.2): the file is hashed, the server is told the hash
    // and what the save is based on and answers with a URL of the store's and the headers
    // that go with it, and the file goes to the store with those and no login. The store
    // decides: it takes the file only if it's still the version `knownEtag` names, and
    // only if its content is what was promised.
    Result<Entry> put(const Endpoint& endpoint, const std::string& path, const std::filesystem::path& from,
                      const std::string& knownEtag, Progress& progress, Cancel& cancel) override {
        using Put = Result<Entry>;
        std::error_code error;
        const uintmax_t size = std::filesystem::file_size(from, error);
        if (error) return Put::failure(Status::Error, "the file to save can't be read on this machine");
        // One more read of the file (docs/ASSET_SERVER.md §16 #9).
        const Result<std::string> hash = sha256HexOfFile(from, cancel);
        if (!hash.ok()) return Put::failure(hash.status, hash.message);

        JsObject file;
        file["path"] = JsValue(percentDecode(path).substr(1));
        file["size"] = JsValue(static_cast<uint64_t>(size));
        file["sha256"] = JsValue(hash.value);
        // "Only if it isn't there yet", "whichever version is there", or the version it must still be.
        file["base"] = JsValue(knownEtag.empty() ? std::string("none") : knownEtag == "*" ? std::string("any")
                                                                                          : knownEtag);
        JsObject asked;
        asked["files"] = JsValue(JsArray{JsValue(file)});
        const std::string body = JsWriteToString(JsValue(asked));

        Entry entry;
        entry.name = nameOf(path);
        entry.size = static_cast<uint64_t>(size);
        // Twice at most, as a download: a URL that ran out on the way is asked for again, once.
        for (int attempt = 0;; ++attempt) {
            const Result<Upload> upload = signedUpload(endpoint, body, cancel);
            if (!upload.ok()) return Put::failure(upload.status, upload.message);
            if (upload.value.exists) {
                // The store has that content at that path already, and nothing is sent.
                entry.etag = upload.value.etag;
                return Put::success(std::move(entry));
            }
            HttpRequest request;
            request.method = "PUT";
            request.url = upload.value.url;
            request.uploadFrom = from;
            // Every one, as answered: they're part of what was signed.
            request.headers = upload.value.headers;
            const HttpResponse response = httpRequest(request, progress, cancel);
            const std::string store = "the store at " + originOf(upload.value.url);
            if (response.status == Status::Cancelled) return Put::failure(response.status, response.message);
            if (response.status != Status::Ok) return Put::failure(response.status, store + " didn't answer: " + response.message);
            if (response.code == 403 && attempt == 0) continue;
            const std::string code = s3CodeOf(response.body);
            const std::string answered = "HTTP " + std::to_string(response.code) + (code.empty() ? "" : ", " + code);
            const Status status = statusOfHttpCode(response.code);
            if (status == Status::Conflict) return Put::failure(status, store + " answered " + answered);
            if (response.code == 403) {
                return Put::failure(Status::NotAllowed, store + " refused the URL the server signed for the upload, twice (" + answered + ")");
            }
            if (status != Status::Ok) return Put::failure(status, store + " refused the upload (" + answered + ")");
            // The new version is the store's own answer, unchanged. The server learns of it a
            // moment later, and until it has, this is what the file is.
            entry.etag = response.header("etag");
            entry.modified = parseHttpDate(response.header("last-modified"));
            if (entry.modified == 0) entry.modified = parseHttpDate(response.header("date"));
            if (!entry.etag.empty()) m_saved.saved(endpoint, path, knownEtag, entry);
            return Put::success(std::move(entry));
        }
    }

    // The server's own operations (docs/ASSET_PATH_ACTIONS.md §6.1), on the item a path is in:
    //
    //   history       the item's revisions and labels, as GET revisions/<path> answers
    //   publish       {"note": "…"}: its files as they are now become its next revision
    //   move_label    {"label": "approved", "revision": 12}: the label put on that revision
    //   remove_label  {"label": "approved"}
    //
    // The item is the server's to say: the one the path's pin names, the folder above it that
    // has revisions, or else the folder it's in.
    Result<std::string> call(const Endpoint& endpoint, const std::string& path, const std::string& operation,
                             const std::string& json, Cancel& cancel) override {
        using Called = Result<std::string>;
        const JsValue asked = json.empty() ? JsValue(JsObject()) : JsParseString(json);
        if (!asked.IsObject()) return Called::failure(Status::Error, "what's sent with '" + operation + "' isn't a JSON object");
        const JsObject& with = asked.GetJsObject();
        if (operation == "history") return send(endpoint, "GET", "/revisions" + libraryPath(path), std::string(), cancel);
        if (operation != "publish" && operation != "move_label" && operation != "remove_label") {
            return Called::failure(Status::NotSupported, "the asset server has no operation '" + operation + "'");
        }
        const Result<std::string> item = itemOf(endpoint, path, cancel);
        if (!item.ok()) return Called::failure(item.status, item.message);
        if (item.value.empty()) {
            return Called::failure(Status::Error, "a file directly in the library is in no item: put it in a folder of its own to publish it");
        }
        const std::string at = "/" + percentEncodeStrict(item.value, true);
        if (operation == "publish") {
            JsObject body;
            body["note"] = JsValue(textOf(with, "note"));
            return send(endpoint, "POST", "/revisions" + at, JsWriteToString(JsValue(body)), cancel);
        }
        const std::string label = textOf(with, "label");
        if (!isPin(label) || (label.front() >= '0' && label.front() <= '9')) {
            return Called::failure(Status::Error, "'" + label + "' can't be a label: lowercase letters, digits, '-' and '_', beginning with a letter");
        }
        const std::string labelled = "/labels/" + label + at;
        if (operation == "remove_label") return send(endpoint, "DELETE", labelled, std::string(), cancel);
        const auto revision = with.find("revision");
        int64_t number = 0;
        if (revision != with.end() && revision->second.IsInt()) {
            number = revision->second.GetInt64();
        } else if (revision != with.end() && revision->second.IsString() && isPin(revision->second.GetString()) &&
                   std::isdigit(static_cast<unsigned char>(revision->second.GetString().front()))) {
            number = std::stoll(revision->second.GetString());
        }
        if (number < 1) return Called::failure(Status::Error, "move_label needs the revision to put the label on");
        JsObject body;
        body["revision"] = JsValue(number);
        return send(endpoint, "PUT", labelled, JsWriteToString(JsValue(body)), cancel);
    }

    std::vector<std::string> operations() const override { return {"history", "move_label", "publish", "remove_label"}; }

    // The user's rights in the endpoint's library, as GET /api/v1 lists them: "read",
    // "write", "labels", "meta"; "admin" is all of them.
    Result<std::set<std::string>> rights(const Endpoint& endpoint, Cancel& cancel) override {
        using Rights = Result<std::set<std::string>>;
        const size_t libraries = endpoint.url.rfind("/libraries/");
        if (libraries == std::string::npos) return Rights::failure(Status::NotSupported);
        Progress quiet;
        HttpRequest request;
        request.url = endpoint.url.substr(0, libraries);
        request.credential = endpoint.credential;
        request.credentialOverHttp = true;
        const HttpResponse response = httpRequest(request, quiet, cancel);
        const Refusal refusal = refusalOf(response);
        if (const Status status = statusOf(response, refusal); status != Status::Ok) {
            return Rights::failure(status, saidBy(endpoint, response, refusal));
        }
        const JsValue root = JsParseString(response.body);
        const JsObject* info = root.IsObject() ? &root.GetJsObject() : nullptr;
        const auto listed = info ? info->find("libraries") : JsObject::const_iterator();
        if (!info || listed == info->end() || !listed->second.IsArray()) {
            return Rights::failure(Status::NotSupported, "the server doesn't say what its users may do");
        }
        std::set<std::string> rights;
        for (const JsValue& library : listed->second.GetJsArray()) {
            if (!library.IsObject() || textOf(library.GetJsObject(), "url") != endpoint.url) continue;
            const auto may = library.GetJsObject().find("rights");
            if (may == library.GetJsObject().end() || !may->second.IsArray()) continue;
            for (const JsValue& right : may->second.GetJsArray()) {
                if (right.IsString()) rights.insert(right.GetString());
            }
        }
        if (rights.count("admin")) rights.insert({"read", "write", "meta", "labels"});
        return Rights::success(std::move(rights));
    }

    bool hasEndpoints() const override { return true; }
    std::string serverHint() const override { return "http://assets.studio.local:8443"; }

    // The server's libraries, as GET /api/v1 lists them for the login: those it may read.
    Result<std::vector<Endpoint>> endpointsOf(const Endpoint& server, Cancel& cancel) override {
        using Found = Result<std::vector<Endpoint>>;
        const std::vector<std::string> apis = apisOf(server.url);
        if (apis.empty()) {
            return Found::failure(Status::Error, "'" + server.url + "' isn't a server's address: one is as " + serverHint());
        }
        std::string asked;
        for (const std::string& api : apis) {
            asked += (asked.empty() ? "" : " or ") + api;
            Progress quiet;
            HttpRequest request;
            request.url = api;
            request.credential = server.credential;
            request.credentialOverHttp = true;
            const HttpResponse response = httpRequest(request, quiet, cancel);
            const Refusal refusal = refusalOf(response);
            const Status status = statusOf(response, refusal);
            // Nothing there: the server's router, or another server. The next place is asked.
            if (status == Status::Missing) continue;
            if (status != Status::Ok) return Found::failure(status, saidBy(server, response, refusal));
            const JsValue root = JsParseString(response.body);
            const JsObject* info = root.IsObject() ? &root.GetJsObject() : nullptr;
            const auto listed = info ? info->find("libraries") : JsObject::const_iterator();
            // Something else answered there, such as a web server's page.
            if (!info || listed == info->end() || !listed->second.IsArray()) continue;

            std::vector<Endpoint> libraries;
            for (const JsValue& value : listed->second.GetJsArray()) {
                if (!value.IsObject()) continue;
                const JsObject& library = value.GetJsObject();
                const std::string name = textOf(library, "name");
                if (name.empty()) continue;
                // One the login may do something in, but not read, is no server to add. A
                // server that doesn't say is taken at its word that it's the login's.
                if (const auto may = library.find("rights"); may != library.end() && may->second.IsArray()) {
                    const JsArray& rights = may->second.GetJsArray();
                    const bool reads = std::any_of(rights.begin(), rights.end(), [](const JsValue& right) {
                        return right.IsString() && (right.GetString() == "read" || right.GetString() == "admin");
                    });
                    if (!reads) continue;
                }
                Endpoint endpoint;
                endpoint.id = name;
                endpoint.scheme = server.scheme;
                endpoint.credential = server.credential;
                // The server's own URL of it, which rights() looks it up by, as long as that's
                // on the server that was asked: the login goes with every call to it.
                const std::string ours = api + "/libraries/" + percentEncodeStrict(name, false);
                const std::string theirs = textOf(library, "url");
                endpoint.url = originOf(theirs) == originOf(api) && whyNotALibrary(theirs).empty() ? theirs : ours;
                libraries.push_back(std::move(endpoint));
            }
            return Found::success(std::move(libraries));
        }
        return Found::failure(Status::Missing, "no asset server answers at " + asked + ": is '" + server.url + "' the server's address?");
    }

    // The item `path` is in, with no slashes around it, and what the server said of it.
    Result<std::string> itemOf(const Endpoint& endpoint, const std::string& path, Cancel& cancel, std::string* history = nullptr) {
        using Item = Result<std::string>;
        const Result<std::string> answer = send(endpoint, "GET", "/revisions" + libraryPath(path), std::string(), cancel);
        if (!answer.ok()) return Item::failure(answer.status, answer.message);
        const JsValue root = JsParseString(answer.value);
        if (!root.IsObject() || root.GetJsObject().find("item") == root.GetJsObject().end()) {
            return Item::failure(Status::Error, "its answer isn't an asset server's: is " + endpoint.url + " a library's URL?");
        }
        if (history) *history = answer.value;
        return Item::success(textOf(root.GetJsObject(), "item"));
    }

private:
    // `path` as the server's calls take it: escaped strictly, from the '/' it starts with.
    static std::string libraryPath(const std::string& path) {
        std::string plain = percentDecode(path);
        if (plain.empty() || plain.front() != '/') plain.insert(plain.begin(), '/');
        return percentEncodeStrict(plain, true);
    }

    // A call of the server's, with the login: its answer's body, or why it failed in the
    // server's own sentence. `call` is under the library's URL, escaped already.
    Result<std::string> send(const Endpoint& endpoint, const char* method, const std::string& call, const std::string& body,
                             Cancel& cancel) {
        using Sent = Result<std::string>;
        Progress quiet;
        HttpRequest request;
        request.method = method;
        request.url = endpoint.url + call;
        request.credential = endpoint.credential;
        request.credentialOverHttp = true;
        if (!body.empty()) {
            request.headers.push_back("Content-Type: application/json");
            request.body = body;
        }
        const HttpResponse response = httpRequest(request, quiet, cancel);
        const Refusal refusal = refusalOf(response);
        if (response.status != Status::Ok) return Sent::failure(response.status, response.message);
        if (response.code < 200 || response.code > 299) {
            // No such call: a server from before it had revisions.
            if ((response.code == 404 || response.code == 405) && refusal.code.empty()) {
                return Sent::failure(Status::NotSupported, "the server has no revisions (HTTP " + std::to_string(response.code) +
                                                               " for " + request.url + "): is it older than this usdcc?");
            }
            Status status = statusOfHttpCode(response.code);
            if (status == Status::Ok || status == Status::NotModified) status = Status::Error;
            // Refusals that say what's wrong with what was asked, not that it's missing.
            if (refusal.code == "not_found" || refusal.code == "no_revision" || refusal.code == "not_a_folder") status = Status::Missing;
            return Sent::failure(status, saidBy(endpoint, response, refusal));
        }
        return Sent::success(response.body.empty() ? std::string("{}") : response.body);
    }

    // The server's answer to one file of POST /uploads.
    struct Upload {
        bool exists = false;
        std::string etag;                  // of the file that's there already
        std::string url;                   // or where the file goes,
        std::vector<std::string> headers;  // with these: "if-none-match: *"
    };

    static std::string nameOf(const std::string& path) { return percentDecode(path.substr(path.rfind('/') + 1)); }

    // `call` is "/tree" or "/files"; `path` starts with '/', so the library's own folder is
    // "/tree/". Escaped strictly: a name may hold '?', '#' or '+', and what's escaped
    // already in a path means the character.
    static HttpRequest requestFor(const Endpoint& endpoint, const char* call, const std::string& path) {
        HttpRequest request;
        request.url = endpoint.url + call + percentEncodeStrict(percentDecode(path), true);
        request.credential = endpoint.credential;
        // Allowed, with a warning in the log, as for WebDAV: a server on the studio's own
        // network, or on this machine, may have no certificate.
        request.credentialOverHttp = true;
        return request;
    }

    // What an answer of the server's means. Its own codes first: they say more than the status.
    static Status statusOf(const HttpResponse& response, const Refusal& refusal) {
        if (response.status != Status::Ok) return response.status;
        // A folder too big to list at once isn't a failure: the caller asks another way.
        if (refusal.code == "too_many") return Status::NotSupported;
        // A file asked for as a folder, a folder as a file, and a path no library can hold
        // (a name with a backslash): there's no such thing there.
        if (refusal.code == "not_a_folder" || refusal.code == "not_a_file" || refusal.code == "bad_path") return Status::Missing;
        const Status status = statusOfHttpCode(response.code);
        // A 3xx where an answer was expected isn't this server answering.
        if (status == Status::Ok && (response.code < 200 || response.code > 299)) return Status::Error;
        return status;
    }

    // The failure as a sentence: the server's own when it sent one, and what's missing
    // here when it's the login.
    static std::string saidBy(const Endpoint& endpoint, const HttpResponse& response, const Refusal& refusal) {
        if (response.status != Status::Ok) return response.message;
        std::string said = refusal.message.empty() ? "HTTP " + std::to_string(response.code) : refusal.message;
        if (response.code == 401) {
            if (endpoint.credential.empty()) {
                said += " (the server has no credential in Edit > Asset Servers: every asset server needs a login)";
            } else if (const std::optional<Credential> login = credentialFor(endpoint.credential); !login) {
                said += " (nothing is saved under credential '" + endpoint.credential + "': Edit > Asset Servers > Logins takes the token)";
            } else if (login->token.empty()) {
                // Sent as a user and password, which the server doesn't read.
                said += " (the login saved as '" + endpoint.credential +
                        "' is a user and password, and an asset server takes a token: Edit > Asset Servers > Logins saves one, as Token)";
            }
        }
        return said;
    }

    // `fromStart`: the listing's first page, which is the whole of it when no other follows.
    Result<EntryPage> tree(const Endpoint& endpoint, const std::string& folder, const std::string& query, bool fromStart,
                           Cancel& cancel) {
        using Page = Result<EntryPage>;
        Progress quiet;
        HttpRequest request = requestFor(endpoint, "/tree", folder);
        request.url += query;
        const HttpResponse response = httpRequest(request, quiet, cancel);
        const Refusal refusal = refusalOf(response);
        if (const Status status = statusOf(response, refusal); status != Status::Ok) {
            // A folder the server hasn't heard of, that a file was saved into here a moment ago.
            if (status == Status::Missing && fromStart && m_saved.hasBelow(endpoint, folder)) {
                EntryPage saved;
                m_saved.page(endpoint, folder, true, &saved);
                return Page::success(std::move(saved));
            }
            // Not this server's sentence about a folder: its router's 404, or another server's.
            if (response.code == 404 && (refusal.code.empty() || refusal.message == "Not Found")) {
                if (const std::string why = whyNotALibrary(endpoint.url); !why.empty()) return Page::failure(Status::Error, why);
            }
            return Page::failure(status, saidBy(endpoint, response, refusal));
        }
        const JsValue root = JsParseString(response.body);
        const JsObject* answer = root.IsObject() ? &root.GetJsObject() : nullptr;
        const auto entries = answer ? answer->find("entries") : JsObject::const_iterator();
        if (!answer || entries == answer->end() || !entries->second.IsArray()) {
            return Page::failure(Status::Error, "its answer isn't an asset server's listing: is " + endpoint.url + " a library's URL?");
        }
        EntryPage page;
        for (const JsValue& value : entries->second.GetJsArray()) {
            if (!value.IsObject()) continue;
            const JsObject& listed = value.GetJsObject();
            Entry entry;
            entry.name = textOf(listed, "name");
            if (entry.name.empty()) continue;
            const auto isFolder = listed.find("folder");
            entry.isFolder = isFolder != listed.end() && isFolder->second.IsBool() && isFolder->second.GetBool();
            const auto size = listed.find("size");
            if (size != listed.end() && size->second.IsUInt64()) {
                entry.size = size->second.GetUInt64();
            } else if (size != listed.end() && size->second.IsInt() && size->second.GetInt64() > 0) {
                entry.size = static_cast<uint64_t>(size->second.GetInt64());
            }
            entry.etag = textOf(listed, "etag");
            entry.modified = parseIsoDate(textOf(listed, "time"));
            page.entries.push_back(std::move(entry));
        }
        page.next = textOf(*answer, "next");
        m_saved.page(endpoint, folder, fromStart && page.next.empty(), &page);
        return Page::success(std::move(page));
    }

    // The URL of the store's the server signs for one file: asked with the login, and the
    // redirect not followed. libcurl's own following would send the login on to the store
    // when both are behind one host name, and the store refuses a signed URL that comes
    // with one.
    Result<std::string> signedUrl(const Endpoint& endpoint, const std::string& path, Cancel& cancel) {
        using Url = Result<std::string>;
        Progress quiet;
        const HttpRequest request = requestFor(endpoint, "/files", path);
        const HttpResponse response = httpRequest(request, quiet, cancel);
        const Refusal refusal = refusalOf(response);
        if (response.status != Status::Ok || response.code < 300 || response.code > 399) {
            const Status status = statusOf(response, refusal);
            // A 200 here is some other server's page, not a file's.
            if (status == Status::Ok) {
                return Url::failure(Status::Error, "its answer isn't an asset server's: is " + endpoint.url + " a library's URL?");
            }
            return Url::failure(status, saidBy(endpoint, response, refusal));
        }
        const std::string url = response.header("location");
        if (const std::string why = whyNotTheStores(endpoint, url); !why.empty()) return Url::failure(Status::Error, why);
        return Url::success(url);
    }

    // What's wrong with a URL the server answered as its store's; empty when nothing is.
    static std::string whyNotTheStores(const Endpoint& endpoint, const std::string& url) {
        const bool plain = startsWith(url, "http://");
        if (!plain && !startsWith(url, "https://")) return "the server answered with no URL of its store's";
        if (plain && startsWith(endpoint.url, "https://")) {
            return "the server is asked over https and signs URLs for its store over plain http (" + originOf(url) +
                   "), which usdcc doesn't follow: the server's --store-public-url has to be an https address";
        }
        return std::string();
    }

    // Where one file goes and with which headers: POST /uploads, with the login.
    Result<Upload> signedUpload(const Endpoint& endpoint, const std::string& body, Cancel& cancel) {
        using Signed = Result<Upload>;
        Progress quiet;
        HttpRequest request;
        request.method = "POST";
        request.url = endpoint.url + "/uploads";
        request.credential = endpoint.credential;
        request.credentialOverHttp = true;
        request.headers.push_back("Content-Type: application/json");
        request.body = body;
        const HttpResponse response = httpRequest(request, quiet, cancel);
        const Refusal refusal = refusalOf(response);
        if (response.status != Status::Ok) return Signed::failure(response.status, response.message);
        if (response.code < 200 || response.code > 299) {
            // What can't be saved there, in the server's own sentence: a path in a folder
            // of the server's own, a file where a folder is, a file too large for one upload.
            static const char* const kNotSavable[] = {"bad_path", "not_a_file", "not_a_folder", "too_large", "too_many", "bad_request"};
            for (const char* code : kNotSavable) {
                if (refusal.code == code) return Signed::failure(Status::Error, refusal.message);
            }
            // No such call: a server from before it took saves, or not a library's URL.
            if ((response.code == 404 && refusal.code != "no_library") || response.code == 405) {
                return Signed::failure(Status::NotSupported, "it doesn't take saves (HTTP " + std::to_string(response.code) + " for " + request.url +
                                                                 "): is the server older than this usdcc, or the URL not a library's?");
            }
            const Status status = statusOf(response, refusal);
            return Signed::failure(status == Status::Ok ? Status::Error : status, saidBy(endpoint, response, refusal));
        }
        const std::string notOurs = "its answer isn't an asset server's: is " + endpoint.url + " a library's URL?";
        const JsValue root = JsParseString(response.body);
        if (!root.IsObject()) return Signed::failure(Status::Error, notOurs);
        const auto files = root.GetJsObject().find("files");
        if (files == root.GetJsObject().end() || !files->second.IsArray() || files->second.GetJsArray().size() != 1 ||
            !files->second.GetJsArray().front().IsObject()) {
            return Signed::failure(Status::Error, notOurs);
        }
        const JsObject& file = files->second.GetJsArray().front().GetJsObject();
        Upload upload;
        const auto exists = file.find("exists");
        if (exists != file.end() && exists->second.IsBool() && exists->second.GetBool()) {
            upload.exists = true;
            upload.etag = textOf(file, "etag");
            return Signed::success(std::move(upload));
        }
        upload.url = textOf(file, "url");
        if (const std::string why = whyNotTheStores(endpoint, upload.url); !why.empty()) return Signed::failure(Status::Error, why);
        const auto headers = file.find("headers");
        if (headers != file.end() && headers->second.IsObject()) {
            for (const auto& [name, value] : headers->second.GetJsObject()) {
                if (value.IsString()) upload.headers.push_back(name + ": " + value.GetString());
            }
        }
        return Signed::success(std::move(upload));
    }

    Saved m_saved;
};

// Revisions as usdcc's menus show them (docs/ASSET_PATH_ACTIONS.md §4): the pin on the item's
// folder. Which folder is the item is the server's to say; the answer to revisions() is kept,
// so that a path picked from its list is pinned where the server reads it. A path not asked
// about is pinned on the folder it's in, as most items have their files.
class AssetServerVersioning final : public Versioning {
public:
    explicit AssetServerVersioning(std::shared_ptr<AssetServerTransport> transport) : m_transport(std::move(transport)) {}

    Pin parse(const std::string& assetPath) const override {
        const PinAt pin = pinIn(assetPath);
        if (pin.at == std::string::npos) return {assetPath, {}};
        return {assetPath.substr(0, pin.at) + assetPath.substr(pin.end), assetPath.substr(pin.at + 1, pin.end - pin.at - 1)};
    }

    std::string withPin(const std::string& assetPath, const std::string& pin) const override {
        const PinAt pinned = pinIn(assetPath);
        if (pinned.at != std::string::npos) {
            // Where it's pinned already, the item is.
            return assetPath.substr(0, pinned.at) + (pin.empty() ? std::string() : "@" + pin) + assetPath.substr(pinned.end);
        }
        if (pin.empty()) return assetPath;
        const size_t start = foldersStart(assetPath);
        const std::string inLibrary = assetPath.substr(start);
        const std::string item = knownItem(percentDecode(inLibrary));
        if (!item.empty() && startsWith(inLibrary, item + "/")) {
            const size_t end = start + item.size();
            return assetPath.substr(0, end) + "@" + pin + assetPath.substr(end);
        }
        return withFolderPin(assetPath, pin);
    }

    Result<std::vector<Revision>> revisions(const Endpoint& endpoint, const std::string& path, Cancel& cancel) override {
        using Listed = Result<std::vector<Revision>>;
        std::string answer;
        const Result<std::string> item = m_transport->itemOf(endpoint, path, cancel, &answer);
        if (!item.ok()) {
            // A file in no folder the server knows yet: nothing published.
            if (item.status == Status::Missing) return Listed::success({});
            return Listed::failure(item.status, item.message);
        }
        std::string file = percentDecode(path);
        while (!file.empty() && file.front() == '/') file.erase(file.begin());
        learn(parse(file).base, item.value);

        const JsValue root = JsParseString(answer);
        const auto listed = root.GetJsObject().find("revisions");
        std::vector<Revision> revisions;
        if (listed == root.GetJsObject().end() || !listed->second.IsArray()) return Listed::success(std::move(revisions));
        for (const JsValue& value : listed->second.GetJsArray()) {
            if (!value.IsObject()) continue;
            const JsObject& one = value.GetJsObject();
            const auto number = one.find("revision");
            if (number == one.end() || !number->second.IsInt()) continue;
            Revision revision;
            revision.id = std::to_string(number->second.GetInt64());
            revision.time = parseIsoDate(textOf(one, "time"));
            revision.by = textOf(one, "by");
            revision.note = textOf(one, "note");
            const auto labels = one.find("labels");
            if (labels != one.end() && labels->second.IsArray()) {
                for (const JsValue& label : labels->second.GetJsArray()) {
                    if (label.IsString()) revision.labels.push_back(label.GetString());
                }
            }
            revisions.push_back(std::move(revision));
        }
        return Listed::success(std::move(revisions));
    }

private:
    // The item the file `file` (in its library, no slash before it, no pin) was said to be in.
    // Library paths only: the same path on two servers is taken to be the same item, which a
    // studio's copies of a library are.
    void learn(const std::string& file, const std::string& item) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_items.size() > 10000) m_items.clear();
        m_items[file] = item;
        if (!item.empty()) m_known.insert(item);
    }

    std::string knownItem(std::string file) const {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (const auto said = m_items.find(file); said != m_items.end()) return said->second;
        // A file not asked about, in an item that is known: the nearest folder that's one.
        while (true) {
            const size_t slash = file.rfind('/');
            if (slash == std::string::npos) return std::string();
            file.resize(slash);
            if (m_known.count(file)) return file;
        }
    }

    std::shared_ptr<AssetServerTransport> m_transport;
    mutable std::mutex m_mutex;
    std::map<std::string, std::string> m_items;
    std::set<std::string> m_known;
};

// usdcc://join/… and usdcc://join?… are Peers' invite links (docs/PEERS.md §5.3), under the same
// scheme: no library is named "join" (the server's `setup` refuses it), and no server is asked.
bool isInviteLink(const std::string& assetPath) {
    static const std::string kJoin = "usdcc://join";
    if (assetPath.size() < kJoin.size()) return false;
    for (size_t i = 0; i < kJoin.size(); ++i) {
        if (static_cast<char>(std::tolower(static_cast<unsigned char>(assetPath[i]))) != kJoin[i]) return false;
    }
    if (assetPath.size() == kJoin.size()) return true;
    const char next = assetPath[kJoin.size()];
    return next == '/' || next == '?' || next == '#';
}

// When the library loads.
const struct RegisterTransport {
    RegisterTransport() {
        auto transport = std::make_shared<AssetServerTransport>();
        registerTransport("usdcc", transport);
        registerVersioning("usdcc", std::make_shared<AssetServerVersioning>(transport));
    }
} kRegisterTransport;

}  // namespace

PXR_NAMESPACE_OPEN_SCOPE

// Named servers only, with no address form: every asset server needs a login, and an
// address in a path has nowhere to name one.
class UsdccAssetServerResolver final : public usdcc::assets::CachingResolver {
public:
    UsdccAssetServerResolver() : CachingResolver("usdcc") {}

protected:
    bool _Locate(const std::string& assetPath, Location* location, std::string* why) const override {
        if (isInviteLink(assetPath)) {
            *why = "that's an invite link of Peers, not a file: Join… in the Peers panel takes it";
            return false;
        }
        return CachingResolver::_Locate(assetPath, location, why);
    }
};

AR_DEFINE_RESOLVER(UsdccAssetServerResolver, ArResolver);

PXR_NAMESPACE_CLOSE_SCOPE
