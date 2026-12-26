#pragma once

// What a protocol implements (docs/in-progress/REMOTE_ASSETS.md §6): four calls, from which
// CachingResolver makes a whole ArResolver. Only stat() and fetch() are required.
// Every call may come from any thread.

#include "usdcc/assets/result.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace usdcc::assets {

// One real server location (§4).
struct Endpoint {
    std::string id;                    // its key in the configuration: "prod"
    std::string scheme;                // "webdav"
    std::string url;                   // https://dav.studio.local/assets
    std::vector<std::string> mirrors;  // other URLs with the same content
    std::string credential;            // a credential id, never a secret; empty for anonymous
    bool readOnly = false;
    bool optional = false;             // a stack carries on when this one is unreachable
    // The configuration's other keys, as text, for the protocol: S3's "region" and
    // "bucketInHost" (docs/done/S3_RESOLVER.md §6). Not part of the cache id.
    std::map<std::string, std::string> options;

    // Names its folder in the disk cache. From the scheme, URL and credential id,
    // so it's the same in every process.
    std::string cacheId() const;
};

struct Entry {
    std::string name;
    bool isFolder = false;
    uint64_t size = 0;
    double modified = 0;  // seconds since the epoch; 0 when the server doesn't say
    std::string etag;     // or the nearest thing the server has; may be empty
    // The labels on a file's revisions, each with the id of the revision a path pinned to it
    // reads (docs/done/REVISION_LABELS.md §4.1), by name: whoever shows them orders them as the
    // server's list does. Empty for a protocol without labels, and for a file with none.
    std::vector<std::pair<std::string, std::string>> labels;

    // Tells two versions of one file apart: from the ETag, or else the time and size.
    std::string versionKey() const;
};

class Cancel {
public:
    void cancel() { m_cancelled.store(true); }
    bool cancelled() const { return m_cancelled.load(); }

private:
    std::atomic<bool> m_cancelled{false};
};

class Progress {
public:
    virtual ~Progress() = default;
    // `total` is 0 when the server didn't say.
    virtual void advanced(uint64_t /*done*/, uint64_t /*total*/) {}
};

// A page of a folder's entries, and where the next one starts: empty when that was the last.
// A byte count as a server writes it (Content-Length, a listing's size): digits only.
// Nothing when it isn't one, or is too large for uint64_t; std::stoull would throw.
std::optional<uint64_t> parseByteCount(std::string_view text);

struct EntryPage {
    std::vector<Entry> entries;
    std::string next;
};

// One option of a protocol's servers, as the Asset Servers editor shows it
// (docs/done/ASSET_PATH_ACTIONS.md §8): a field under the URL for the key in Endpoint::options.
// A key with no field is kept as it is, in the editor's list of other options.
struct OptionField {
    enum class Type {
        Text,
        Number,  // digits, with a '.' and a '-' where they belong
        Choice,  // one of `choices`, or none
        Flag     // "true" or "false"
    };
    std::string key;    // "region"
    std::string label;  // "Region"
    Type type = Type::Text;
    // What the protocol does without the option: shown, and never written. A flag's is "true"
    // or "false" (empty: "false").
    std::string defaultValue;
    std::string tip;                   // a line for the field's tooltip
    std::vector<std::string> choices;  // a Choice's values
};

class Transport {
public:
    virtual ~Transport();

    // The options its servers take, in the order the editor shows them; none unless overridden.
    virtual std::vector<OptionField> optionFields() const { return {}; }
    // What a URL of one of its servers looks like, a line for the editor: "s3://<bucket>/<prefix>
    // for AWS". Empty unless overridden.
    virtual std::string urlHint() const { return {}; }

    // `path` starts with '/' and is relative to the endpoint's URL.
    virtual Result<Entry> stat(const Endpoint& endpoint, const std::string& path, Cancel& cancel) = 0;

    // The files and folders directly in `folder`, for resolving: one answer for every file in
    // it. "Not supported" unless overridden; resolving then asks stat() for each file.
    virtual Result<std::vector<Entry>> list(const Endpoint& endpoint, const std::string& folder, Cancel& cancel);
    // One page of them, for browsing, from where `from` says (empty: the start): a folder too
    // big to list at once shows its first page while the rest waits. Unless overridden, the
    // whole of list() as one page. S3's are pages of ListObjectsV2 (docs/done/S3_RESOLVER.md §5).
    virtual Result<EntryPage> listPage(const Endpoint& endpoint, const std::string& folder, const std::string& from,
                                       Cancel& cancel);
    // A page as listPage()'s, of the files with the label `label` on a revision; the folders
    // are all there, to go on from. Unless overridden, listPage()'s page without the files
    // that have no such label in Entry::labels.
    virtual Result<EntryPage> listLabelled(const Endpoint& endpoint, const std::string& folder, const std::string& label,
                                           const std::string& from, Cancel& cancel);
    // Whether listPage() lists: what makes a protocol's folders browsable in the asset picker.
    virtual bool canList() const { return false; }

    // Writes the file to `into`. With `knownEtag`, NotModified is a result and nothing is written.
    virtual Result<Entry> fetch(const Endpoint& endpoint, const std::string& path, const std::filesystem::path& into,
                                const std::string& knownEtag, Progress& progress, Cancel& cancel) = 0;

    // Writes `from` to `path` (phase 6), making the folders it's in where the protocol has
    // folders, and returns the new version. Only if the file is the version `knownEtag`
    // names (If-Match); an empty `knownEtag` means "only if it doesn't exist yet"
    // (If-None-Match: *), and "*" "whichever version is there". A file that isn't is a
    // Conflict. "Not supported" unless overridden.
    virtual Result<Entry> put(const Endpoint& endpoint, const std::string& path, const std::filesystem::path& from,
                              const std::string& knownEtag, Progress& progress, Cancel& cancel);
    // Whether put() writes: an endpoint of a protocol that can't is read-only, whatever it says.
    virtual bool canPut() const { return false; }

    // A named operation of the server's own, JSON in and out
    // (docs/done/ASSET_PATH_ACTIONS.md §6.1): "put_label" on "/Props/Crate/Crate.usd" with
    // {"label": "approved", "revision": 12}. With the endpoint's login, which stays here: a script
    // gets the answer, never the token. "Not supported" for an operation the protocol doesn't have,
    // and unless overridden.
    virtual Result<std::string> call(const Endpoint& endpoint, const std::string& path, const std::string& operation,
                                     const std::string& json, Cancel& cancel);
    // The operations call() has, for a script to ask; none unless overridden.
    virtual std::vector<std::string> operations() const { return {}; }
    // What the user may do on `endpoint`, as the server says ("read", "write", "move_labels",
    // §6.2): asked of the server, so it waits; server_calls.h keeps the answer. "Not supported"
    // for a protocol whose servers don't say, and unless overridden.
    virtual Result<std::set<std::string>> rights(const Endpoint& endpoint, Cancel& cancel);

    // The endpoints of a server that holds several (an asset server's libraries): those it
    // lets `server`'s login use, each with the id the server names it by and its URL, and
    // `server`'s scheme and credential. `server`'s URL is the server's own address, or one of
    // its endpoints'. Asked of the server, so it waits: for the editor's Add from Server.
    // "Not supported" unless overridden.
    virtual Result<std::vector<Endpoint>> endpointsOf(const Endpoint& server, Cancel& cancel);
    // Whether endpointsOf() answers: what puts a protocol in Add from Server.
    virtual bool hasEndpoints() const { return false; }
    // What such a server's address looks like, for the field it's typed in:
    // "http://assets.studio.local:8443". Empty unless overridden.
    virtual std::string serverHint() const { return {}; }
};

// One transport per scheme, for the whole process. A protocol's library registers its
// own when it loads; registering a scheme again replaces the transport.
void registerTransport(const std::string& scheme, std::shared_ptr<Transport> transport);
std::shared_ptr<Transport> transportFor(const std::string& scheme);
// The schemes a transport is registered for, sorted.
std::vector<std::string> transportSchemes();

// For a protocol that takes a server's address in place of a name
// (webdav://192.168.1.5:5000/a.usd, docs/done/WEBDAV_RESOLVER.md §2.1): the single
// endpoint an address means, the path on it, and the URI normalized. False when
// `uri` isn't an address of this protocol. Registered with the transport.
using AddressParser =
    std::function<bool(const std::string& uri, Endpoint* endpoint, std::string* path, std::string* normalized)>;
void registerAddressParser(const std::string& scheme, AddressParser parser);
AddressParser addressParserFor(const std::string& scheme);

// Loads the plugin of every resolver whose plugInfo.json entry says
// "usdccAssetsProtocol": true, so that its transport is registered before anything
// was resolved (USD loads a resolver's library only when it first needs it).
void loadProtocolPlugins();

}  // namespace usdcc::assets
