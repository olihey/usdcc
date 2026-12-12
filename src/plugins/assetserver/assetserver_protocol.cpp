// The resolver and transport for usdcc:// (docs/ASSET_SERVER.md §10): a library on a
// usdcc asset server (src/usdcc_assetserver). A named protocol: usdcc://<name>/<path>,
// where an endpoint is one library, its URL the library's own on the server:
//
//     https://assets.studio.local:8443/api/v1/libraries/show
//
// The server never passes a file. It answers a file with a URL of its S3 store, signed
// for that one file and good for minutes, so a download is two requests: one to the
// server with the login, one to the store with none.
#include "usdcc/assets/caching_resolver.h"
#include "usdcc/assets/credentials.h"
#include "usdcc/assets/http_client.h"
#include "usdcc/assets/transport.h"
#include "usdcc/assets/uri.h"

#include <pxr/pxr.h>
#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>
#include <pxr/usd/ar/defineResolver.h>

#include <cctype>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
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

bool startsWith(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }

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
        if (const Status status = statusOf(response, Refusal()); status != Status::Ok) {
            return Result<Entry>::failure(status, saidBy(endpoint, response, Refusal()));
        }
        Entry entry;
        entry.name = nameOf(path);
        entry.isFolder = response.header("x-usdcc-kind") == "folder";
        if (entry.isFolder) return Result<Entry>::success(std::move(entry));
        if (const std::optional<uint64_t> bytes = parseByteCount(response.header("x-usdcc-size"))) entry.size = *bytes;
        // As the store's header has it, quotes and all: the cache compares ETags as text.
        entry.etag = response.header("etag");
        entry.modified = parseHttpDate(response.header("last-modified"));
        return Result<Entry>::success(std::move(entry));
    }

    bool canList() const override { return true; }

    // For resolving: the whole folder in one answer when it's small. The server refuses a
    // folder with more entries than it lists at once ("too_many"), and resolving then asks
    // about each file it needs by itself: one request, not a hundred pages for one file
    // (docs/ASSET_SERVER_IMPLEMENTATION.md §3.5).
    Result<std::vector<Entry>> list(const Endpoint& endpoint, const std::string& folder, Cancel& cancel) override {
        using Listed = Result<std::vector<Entry>>;
        Result<EntryPage> page = tree(endpoint, folder, "?whole=1", cancel);
        if (!page.ok()) return Listed::failure(page.status, page.message);
        return Listed::success(std::move(page.value.entries));
    }

    // For browsing: a page, from where the one before ended.
    Result<EntryPage> listPage(const Endpoint& endpoint, const std::string& folder, const std::string& from,
                               Cancel& cancel) override {
        return tree(endpoint, folder, from.empty() ? std::string() : "?after=" + percentEncodeStrict(from, false), cancel);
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

private:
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
            } else if (!credentialFor(endpoint.credential)) {
                said += " (nothing is saved under credential '" + endpoint.credential + "': Edit > Asset Servers > Logins takes the token)";
            }
        }
        return said;
    }

    Result<EntryPage> tree(const Endpoint& endpoint, const std::string& folder, const std::string& query, Cancel& cancel) {
        using Page = Result<EntryPage>;
        Progress quiet;
        HttpRequest request = requestFor(endpoint, "/tree", folder);
        request.url += query;
        const HttpResponse response = httpRequest(request, quiet, cancel);
        const Refusal refusal = refusalOf(response);
        if (const Status status = statusOf(response, refusal); status != Status::Ok) {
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
        const bool plain = startsWith(url, "http://");
        if (!plain && !startsWith(url, "https://")) {
            return Url::failure(Status::Error, "the server answered with no URL of its store's");
        }
        if (plain && startsWith(endpoint.url, "https://")) {
            return Url::failure(Status::Error, "the server is asked over https and signs URLs for its store over plain http (" + originOf(url) +
                                                   "), which usdcc doesn't follow: the server's --store-public-url has to be an https address");
        }
        return Url::success(url);
    }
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
    RegisterTransport() { registerTransport("usdcc", std::make_shared<AssetServerTransport>()); }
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
