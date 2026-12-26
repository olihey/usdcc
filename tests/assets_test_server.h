#pragma once

// A small HTTP server inside the test program, for the protocols of remote assets
// (docs/in-progress/REMOTE_ASSETS.md §14): it listens on 127.0.0.1 at a free port and hands each
// request to a function. serveFolder() is that function for a folder on disk, as a
// web server (GET, HEAD) and as a WebDAV server (PROPFIND), with switches for what
// real servers do differently or wrong.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace usdcc::test {

struct ServerRequest {
    std::string method;
    std::string target;                          // as sent: "/chars/hero.usda?v=2"
    std::map<std::string, std::string> headers;  // names in lowercase
    std::string body;
};

struct ServerResponse {
    int code = 200;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};

class TestServer {
public:
    using Handler = std::function<ServerResponse(const ServerRequest&)>;

    explicit TestServer(Handler handler);
    ~TestServer();
    TestServer(const TestServer&) = delete;
    TestServer& operator=(const TestServer&) = delete;

    int port() const { return m_port; }
    // "http://127.0.0.1:<port>"
    std::string url() const;
    // "127.0.0.1"
    static std::string host() { return "127.0.0.1"; }

    // Every request so far.
    std::vector<ServerRequest> requests() const;
    int count(const std::string& method) const;
    void forgetRequests();

private:
    void acceptLoop();
    void serve(std::intptr_t connection);

    Handler m_handler;
    std::intptr_t m_listener = -1;
    int m_port = 0;
    std::atomic<bool> m_stopping{false};
    std::thread m_thread;
    mutable std::mutex m_mutex;
    std::vector<ServerRequest> m_requests;
    std::vector<std::thread> m_connections;
};

struct FolderServer {
    std::filesystem::path root;
    std::atomic<bool> etags{true};        // off: Last-Modified only, as Python's http.server
    std::atomic<bool> refuseHead{false};  // 405 on HEAD
    std::atomic<bool> down{false};        // 503 on everything
    std::atomic<int> delayMs{0};
    std::atomic<bool> allowWrite{true};   // off: 403 on PUT and MKCOL
    std::atomic<bool> etagOnPut{true};    // off: a PUT's reply has no ETag, as some servers'
    std::string basicAuth;                         // "user:password"; empty for none
    std::map<std::string, std::string> redirects;  // target -> where to
};

// The reply of a web and WebDAV server over `folder.root`.
ServerResponse serveFolder(const FolderServer& folder, const ServerRequest& request);

// An S3 server over a folder, the bucket in the path: /<bucket>/<key>
// (docs/done/S3_RESOLVER.md §10). The folder's files are the bucket's keys. A request is
// checked as S3 would, short of the signature itself: an Authorization header for the
// access key and the server's region, x-amz-content-sha256, and the key escaped as the
// signature needs it (every byte but A-Z a-z 0-9 - . _ ~ and '/').
struct S3Server {
    std::filesystem::path root;
    std::string bucket = "assets";
    std::string region = "eu-central-1";
    std::string accessKey;                  // the one a request must be signed with; empty: unsigned ones too
    std::atomic<int> pageSize{1000};        // keys and folders a page of ListObjectsV2
    std::atomic<bool> missingIs403{false};  // a missing key's answer without s3:ListBucket
    std::atomic<bool> refuseList{false};    // 403 on ListObjectsV2
    std::atomic<int> wrongRegion{0};        // requests refused for being signed for another region
    std::atomic<bool> allowWrite{true};     // off: AccessDenied on PUT
    mutable std::mutex mutex;
    std::vector<std::string> sessionTokens;  // the x-amz-security-token of each request that had one
};

ServerResponse serveS3(S3Server& server, const ServerRequest& request);

// A usdcc asset server over a folder (docs/in-progress/ASSET_SERVER.md, src/usdcc_assetserver): the
// folder is one library. It's two servers, as the real thing is: the API, which wants a
// token and answers a file with a URL of the store's, and the store, which serves that
// URL and wants no login. `storeUrl` is where the API's URLs point: the store's TestServer.
//
// A save is POST /uploads to the API, which signs a URL for that content (its SHA-256),
// that condition (If-Match, If-None-Match) and that user, and a PUT of the bytes to the
// store with the headers the API answered. The store refuses a PUT whose headers aren't
// the ones signed (403), whose condition doesn't hold (412), and whose body isn't that
// content (400).
struct AssetServerFake {
    std::filesystem::path root;
    std::string library = "show";
    std::string token = "uas_test-token";  // the bearer token the API wants
    std::string user = "anna";             // whose it is: an upload's x-amz-meta-by
    std::string storeUrl;
    std::atomic<int> folderLimit{1000};    // the most entries of a folder in one answer
    std::atomic<bool> down{false};         // 503 on everything, from both
    std::atomic<int> runOut{0};            // the next so many URLs have run out when the store gets them
    std::atomic<int> withLogin{0};         // requests the store refused for carrying an Authorization header
    std::atomic<int> unsignedRequests{0};  // and for having no signature, or a wrong one
    std::atomic<bool> mayWrite{true};      // off: the token may only read, and /uploads is refused
    std::atomic<bool> hasUploads{true};    // off: a server from before it took saves
    // More libraries in what GET /api/v1 lists, each with the token's rights in it as JSON
    // ("\"read\", \"write\""), and the address the server gives as its own in their URLs
    // (its --public-url; empty: the one it was asked at). Set before it's asked.
    std::map<std::string, std::string> alsoListed;
    std::string publicUrl;
    // The index a moment behind the store, as the real server's is until the store's event
    // comes: while this is set, /tree and HEAD answer a file the store took as it was
    // before, and don't know one that's new. heard() is the events arriving.
    std::atomic<bool> indexBehind{false};
    void heard();

    struct Before {
        bool there = false;
        std::string etag;
        uint64_t size = 0;
    };
    std::mutex mutex;
    std::map<std::string, Before> before;  // by path in the library: what the index still has

    // Revisions (docs/done/FILE_REVISIONS.md §3): POST /revisions/<file> copies the file to
    // `<file>@<n>` unless it's what its last revision was, and a label's `<file>@<label>` is a
    // copy of the revision it's on, so a pinned path reads through /files as any other. Files
    // with a pin in their name aren't listed. POST /revisions/<folder> publishes each file in it.
    std::atomic<bool> mayLabel{true};  // off: the token hasn't the right "labels"
    struct Published {
        int number = 0;
        std::string by, note;
    };
    std::map<std::string, std::vector<Published>> published;  // by file, the oldest first
    // Labels (docs/done/REVISION_LABELS.md §3): only those of the library's list go on a revision,
    // a unique one on one revision of a file at a time, and `<file>@<label>` is a copy of the
    // newest revision with it. GET and PUT /labels are the list, /tree gives each file's labels
    // and takes ?label=.
    struct Kind {
        std::string name, description;
        bool unique = false;
        std::string needs = "labels";  // "write", "labels" or "admin"
        std::string color;
        bool retired = false;
    };
    std::vector<Kind> kinds{{"approved", "", true}};  // the list, in its order
    int listVersion = 1;                              // its ETag is "list-<n>"
    std::atomic<bool> isAdmin{false};                 // on: the token has "admin", which writes the list
    std::atomic<bool> hasLabelList{true};             // off: a server from before a library had a list
    std::map<std::string, std::map<std::string, std::set<int>>> labels;  // by file: label, its revisions
    // The label `label` on the revision `number` of `file`, as PUT /labels does it, whatever the
    // token may do: for a test to set up with.
    void label(const std::string& file, const std::string& label, int number);
};

// The API's answer: /api/v1 (what the user may do), and /api/v1/libraries/<library>/tree,
// /files, /uploads, /revisions and /labels.
ServerResponse serveAssetServerApi(AssetServerFake& server, const ServerRequest& request);
// The store's: /<library>/<key>?…&X-Amz-Signature=<what the API signed>.
ServerResponse serveAssetServerStore(AssetServerFake& server, const ServerRequest& request);

// A port nothing listens on, for "connection refused".
int unusedPort();

}  // namespace usdcc::test
