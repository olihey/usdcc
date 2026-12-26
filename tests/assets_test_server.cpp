#include "assets_test_server.h"

#include "usdcc/assets/hash.h"
#include "usdcc/assets/http_client.h"
#include "usdcc/assets/paths.h"
#include "usdcc/assets/uri.h"

#include <pxr/pxr.h>
#include <pxr/base/js/json.h>
#include <pxr/base/js/value.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
using SocketLength = int;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
using SocketLength = socklen_t;
#endif

namespace usdcc::test {

namespace {

namespace fs = std::filesystem;

void closeSocket(SocketHandle handle) {
#if defined(_WIN32)
    closesocket(handle);
#else
    ::close(handle);
#endif
}

void startSockets() {
#if defined(_WIN32)
    static const bool started = []() {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)started;
#endif
}

SocketHandle listenOnFreePort(int* port) {
    startSockets();
    const SocketHandle listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        // Every test using the server would fail later, on a port nothing listens on.
        std::fprintf(stderr, "TestServer: no free port on 127.0.0.1\n");
        std::abort();
    }
    SocketLength length = sizeof(address);
    getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
    *port = ntohs(address.sin_port);
    listen(listener, 64);
    return listener;
}

void sendAll(SocketHandle connection, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
#if defined(_WIN32)
        const int flags = 0;
#else
        // Not a SIGPIPE when the client has gone: that would end the whole test program.
        const int flags = MSG_NOSIGNAL;
#endif
        const int count = static_cast<int>(send(connection, data.data() + sent, static_cast<int>(data.size() - sent), flags));
        if (count <= 0) return;
        sent += static_cast<size_t>(count);
    }
}

const char* reasonOf(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 206: return "Partial Content";
        case 207: return "Multi-Status";
        case 302: return "Found";
        case 307: return "Temporary Redirect";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 401: return "Unauthorized";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 412: return "Precondition Failed";
        case 503: return "Service Unavailable";
        default: return "Status";
    }
}

std::string base64(const std::string& text) {
    static const char* kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < text.size(); i += 3) {
        const unsigned a = static_cast<unsigned char>(text[i]);
        const unsigned b = i + 1 < text.size() ? static_cast<unsigned char>(text[i + 1]) : 0;
        const unsigned c = i + 2 < text.size() ? static_cast<unsigned char>(text[i + 2]) : 0;
        out += kAlphabet[a >> 2];
        out += kAlphabet[((a & 3) << 4) | (b >> 4)];
        out += i + 1 < text.size() ? kAlphabet[((b & 15) << 2) | (c >> 6)] : '=';
        out += i + 2 < text.size() ? kAlphabet[c & 63] : '=';
    }
    return out;
}

std::string readFile(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

std::string headerOf(const ServerRequest& request, const char* name) {
    const auto found = request.headers.find(name);
    return found == request.headers.end() ? std::string() : found->second;
}

// One time for every file: what tells versions apart is the ETag, or without one, the size.
const double kModified = 1700000000.0;

std::string etagOf(const fs::path& file) { return "\"" + usdcc::assets::stableHash(readFile(file), 16) + "\""; }

// Whether a write's If-Match and If-None-Match hold for `file` (RFC 9110 §13.1). With
// `etags` off, If-Match can only be "*".
bool conditionsHold(const ServerRequest& request, const fs::path& file, bool etags) {
    std::error_code error;
    const bool exists = fs::is_regular_file(file, error);
    const std::string match = headerOf(request, "if-match");
    const std::string noneMatch = headerOf(request, "if-none-match");
    if (noneMatch == "*" && exists) return false;
    if (!match.empty()) {
        if (!exists) return false;
        // Strong comparison: a weak ETag never matches.
        if (match != "*" && (!etags || match.rfind("W/", 0) == 0 || match != etagOf(file))) return false;
    }
    return true;
}

void writeBody(const fs::path& file, const std::string& body) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << body;
}

std::string propfindEntry(const FolderServer& folder, const fs::path& file, const std::string& href) {
    std::error_code error;
    const bool isFolder = fs::is_directory(file, error);
    std::string xml = "<D:response><D:href>" + usdcc::assets::percentEncodePath(href) + (isFolder && href.back() != '/' ? "/" : "") +
                      "</D:href><D:propstat><D:prop><D:resourcetype>" + (isFolder ? "<D:collection/>" : "") + "</D:resourcetype>";
    if (!isFolder) {
        if (folder.etags) xml += "<D:getetag>" + etagOf(file) + "</D:getetag>";
        xml += "<D:getcontentlength>" + std::to_string(fs::file_size(file, error)) + "</D:getcontentlength>";
    }
    xml += "<D:getlastmodified>" + usdcc::assets::formatHttpDate(kModified) + "</D:getlastmodified>";
    xml += "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>";
    // As Apache does for what it doesn't have: a second propstat, to be ignored.
    xml += "<D:propstat><D:prop><D:quota/></D:prop><D:status>HTTP/1.1 404 Not Found</D:status></D:propstat></D:response>";
    return xml;
}

}  // namespace

TestServer::TestServer(Handler handler) : m_handler(std::move(handler)) {
    m_listener = static_cast<std::intptr_t>(listenOnFreePort(&m_port));
    m_thread = std::thread([this]() { acceptLoop(); });
}

TestServer::~TestServer() {
    m_stopping = true;
#if !defined(_WIN32)
    // Closing alone doesn't wake a thread in accept() there.
    shutdown(static_cast<SocketHandle>(m_listener), SHUT_RDWR);
#endif
    closeSocket(static_cast<SocketHandle>(m_listener));
    if (m_thread.joinable()) m_thread.join();
    std::vector<std::thread> connections;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        connections.swap(m_connections);
    }
    for (std::thread& connection : connections) connection.join();
}

std::string TestServer::url() const { return "http://127.0.0.1:" + std::to_string(m_port); }

std::vector<ServerRequest> TestServer::requests() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_requests;
}

int TestServer::count(const std::string& method) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    int count = 0;
    for (const ServerRequest& request : m_requests) count += request.method == method ? 1 : 0;
    return count;
}

void TestServer::forgetRequests() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_requests.clear();
}

void TestServer::acceptLoop() {
    while (!m_stopping) {
        const SocketHandle connection = accept(static_cast<SocketHandle>(m_listener), nullptr, nullptr);
        if (m_stopping) {
#if defined(_WIN32)
            if (connection != INVALID_SOCKET) closeSocket(connection);
#else
            if (connection >= 0) closeSocket(connection);
#endif
            return;
        }
#if defined(_WIN32)
        if (connection == INVALID_SOCKET) return;
#else
        if (connection < 0) return;
#endif
        std::lock_guard<std::mutex> lock(m_mutex);
        m_connections.emplace_back([this, connection]() { serve(static_cast<std::intptr_t>(connection)); });
    }
}

// One request per connection: the reply says "Connection: close".
void TestServer::serve(std::intptr_t handle) {
    const SocketHandle connection = static_cast<SocketHandle>(handle);
    std::string data;
    char buffer[8192];
    size_t headerEnd = std::string::npos;
    while ((headerEnd = data.find("\r\n\r\n")) == std::string::npos) {
        const int count = static_cast<int>(recv(connection, buffer, sizeof(buffer), 0));
        if (count <= 0) {
            closeSocket(connection);
            return;
        }
        data.append(buffer, static_cast<size_t>(count));
        // A TLS hello (a handshake record, 0x16): as plain web servers do, a 400 in plain
        // text at once, not a wait for headers that never come.
        if (static_cast<unsigned char>(data[0]) == 0x16) {
            sendAll(connection, "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
            closeSocket(connection);
            return;
        }
    }
    ServerRequest request;
    std::istringstream head(data.substr(0, headerEnd));
    std::string line;
    std::getline(head, line);
    std::istringstream first(line);
    first >> request.method >> request.target;
    while (std::getline(head, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = line.substr(0, colon);
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        size_t start = colon + 1;
        while (start < line.size() && line[start] == ' ') ++start;
        request.headers[name] = line.substr(start);
    }
    size_t length = 0;
    const auto contentLength = request.headers.find("content-length");
    if (contentLength != request.headers.end()) length = static_cast<size_t>(std::stoul(contentLength->second));
    request.body = data.substr(headerEnd + 4);
    while (request.body.size() < length) {
        const int count = static_cast<int>(recv(connection, buffer, sizeof(buffer), 0));
        if (count <= 0) break;
        request.body.append(buffer, static_cast<size_t>(count));
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_requests.push_back(request);
    }

    const ServerResponse response = m_handler(request);
    std::string reply = "HTTP/1.1 " + std::to_string(response.code) + " " + reasonOf(response.code) + "\r\n";
    bool hasLength = false;
    for (const auto& [name, value] : response.headers) {
        reply += name + ": " + value + "\r\n";
        hasLength = hasLength || name == "Content-Length";
    }
    if (!hasLength) reply += "Content-Length: " + std::to_string(response.body.size()) + "\r\n";
    reply += "Connection: close\r\n\r\n";
    if (request.method != "HEAD") reply += response.body;
    sendAll(connection, reply);
#if defined(_WIN32)
    shutdown(connection, SD_SEND);
#else
    shutdown(connection, SHUT_WR);
#endif
    // Until the client has read it all and closed.
    while (recv(connection, buffer, sizeof(buffer), 0) > 0) {
    }
    closeSocket(connection);
}

ServerResponse serveFolder(const FolderServer& folder, const ServerRequest& request) {
    ServerResponse response;
    if (folder.delayMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(folder.delayMs.load()));
    if (folder.down) {
        response.code = 503;
        return response;
    }
    if (!folder.basicAuth.empty() && headerOf(request, "authorization") != "Basic " + base64(folder.basicAuth)) {
        response.code = 401;
        response.headers.push_back({"WWW-Authenticate", "Basic realm=\"test\""});
        return response;
    }
    const auto redirect = folder.redirects.find(request.target);
    if (redirect != folder.redirects.end()) {
        response.code = 302;
        response.headers.push_back({"Location", redirect->second});
        return response;
    }

    const std::string path = usdcc::assets::percentDecode(request.target.substr(0, request.target.find('?')));
    const fs::path file = folder.root / usdcc::assets::fromUtf8(path.substr(1));
    std::error_code error;
    if (request.method == "PROPFIND") {
        if (!fs::exists(file, error)) {
            response.code = 404;
            return response;
        }
        std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\">";
        xml += propfindEntry(folder, file, path);
        if (headerOf(request, "depth") == "1" && fs::is_directory(file, error)) {
            const std::string base = path.back() == '/' ? path : path + "/";
            for (const fs::directory_entry& each : fs::directory_iterator(file, error)) {
                xml += propfindEntry(folder, each.path(), base + usdcc::assets::toUtf8(each.path().filename()));
            }
        }
        xml += "</D:multistatus>";
        response.code = 207;
        response.headers.push_back({"Content-Type", "application/xml; charset=utf-8"});
        response.body = std::move(xml);
        return response;
    }
    if (request.method == "MKCOL" || request.method == "PUT") {
        if (!folder.allowWrite) {
            response.code = 403;
            return response;
        }
        // As WebDAV says: the folder it goes in has to be there.
        std::string trimmed = path;
        while (trimmed.size() > 1 && trimmed.back() == '/') trimmed.pop_back();
        const fs::path target = folder.root / usdcc::assets::fromUtf8(trimmed.substr(1));
        if (!fs::is_directory(target.parent_path(), error)) {
            response.code = 409;
            return response;
        }
        if (request.method == "MKCOL") {
            response.code = fs::exists(target, error) ? 405 : (fs::create_directory(target, error) ? 201 : 500);
            return response;
        }
        if (fs::is_directory(target, error)) {
            response.code = 405;
            return response;
        }
        if (!conditionsHold(request, target, folder.etags)) {
            response.code = 412;
            return response;
        }
        const bool existed = fs::exists(target, error);
        writeBody(target, request.body);
        response.code = existed ? 204 : 201;
        if (folder.etags && folder.etagOnPut) response.headers.push_back({"ETag", etagOf(target)});
        return response;
    }
    if (request.method != "GET" && request.method != "HEAD") {
        response.code = 405;
        return response;
    }
    if (request.method == "HEAD" && folder.refuseHead) {
        response.code = 405;
        return response;
    }
    if (!fs::is_regular_file(file, error)) {
        response.code = 404;
        return response;
    }
    const std::string modified = usdcc::assets::formatHttpDate(kModified);
    response.headers.push_back({"Last-Modified", modified});
    std::string etag;
    if (folder.etags) {
        etag = etagOf(file);
        response.headers.push_back({"ETag", etag});
    }
    if ((!etag.empty() && headerOf(request, "if-none-match") == etag) ||
        (etag.empty() && headerOf(request, "if-modified-since") == modified)) {
        response.code = 304;
        return response;
    }
    response.body = readFile(file);
    if (headerOf(request, "range") == "bytes=0-0") {
        response.code = 206;
        response.headers.push_back({"Content-Range", "bytes 0-0/" + std::to_string(response.body.size())});
        response.body = response.body.substr(0, 1);
    }
    return response;
}

namespace {

std::string xmlEscaped(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

std::string isoDate(double seconds) {
    const time_t time = static_cast<time_t>(seconds);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &time);
#else
    gmtime_r(&time, &utc);
#endif
    char text[64];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%S.000Z", &utc);
    return text;
}

ServerResponse s3Error(int code, const std::string& s3Code, const std::string& message, const std::string& extra = {}) {
    ServerResponse response;
    response.code = code;
    response.headers.push_back({"Content-Type", "application/xml"});
    response.body = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Error><Code>" + s3Code + "</Code><Message>" +
                    xmlEscaped(message) + "</Message>" + extra + "</Error>";
    return response;
}

std::map<std::string, std::string> queryOf(const std::string& target) {
    std::map<std::string, std::string> query;
    const size_t mark = target.find('?');
    if (mark == std::string::npos) return query;
    std::istringstream parts(target.substr(mark + 1));
    std::string part;
    while (std::getline(parts, part, '&')) {
        const size_t equals = part.find('=');
        query[usdcc::assets::percentDecode(part.substr(0, equals))] =
            equals == std::string::npos ? std::string() : usdcc::assets::percentDecode(part.substr(equals + 1));
    }
    return query;
}

}  // namespace

ServerResponse serveS3(S3Server& server, const ServerRequest& request) {
    // Signed: "AWS4-HMAC-SHA256 Credential=<key>/<date>/<region>/s3/aws4_request, SignedHeaders=..., Signature=...".
    const std::string authorization = headerOf(request, "authorization");
    if (!authorization.empty()) {
        const size_t start = authorization.find("Credential=");
        std::vector<std::string> scope;
        if (start != std::string::npos) {
            std::istringstream parts(authorization.substr(start + 11, authorization.find(',', start) - start - 11));
            std::string part;
            while (std::getline(parts, part, '/')) scope.push_back(part);
        }
        if (authorization.rfind("AWS4-HMAC-SHA256 ", 0) != 0 || scope.size() != 5 || scope[3] != "s3") {
            return s3Error(400, "AuthorizationHeaderMalformed", "not a SigV4 signature for s3");
        }
        if (!server.accessKey.empty() && scope[0] != server.accessKey) {
            return s3Error(403, "InvalidAccessKeyId", "The AWS Access Key Id you provided does not exist in our records.");
        }
        if (scope[2] != server.region) {
            ++server.wrongRegion;
            return s3Error(400, "AuthorizationHeaderMalformed",
                           "The authorization header is malformed; the region '" + scope[2] + "' is wrong; expecting '" +
                               server.region + "'",
                           "<Region>" + server.region + "</Region>");
        }
        if (headerOf(request, "x-amz-content-sha256").empty()) {
            return s3Error(400, "InvalidRequest", "Missing required header for this request: x-amz-content-sha256");
        }
        const std::string token = headerOf(request, "x-amz-security-token");
        if (!token.empty()) {
            std::lock_guard<std::mutex> lock(server.mutex);
            server.sessionTokens.push_back(token);
        }
    } else if (!server.accessKey.empty()) {
        return s3Error(403, "AccessDenied", "Access Denied");
    }

    const std::string rawPath = request.target.substr(0, request.target.find('?'));
    const std::string path = usdcc::assets::percentDecode(rawPath);
    if (path == "/" && request.method == "GET") {
        // ListBuckets: the one bucket it has.
        ServerResponse response;
        response.headers.push_back({"Content-Type", "application/xml"});
        response.body =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><ListAllMyBucketsResult><Owner><ID>test</ID></Owner>"
            "<Buckets><Bucket><Name>" +
            server.bucket + "</Name><CreationDate>" + isoDate(kModified) +
            "</CreationDate></Bucket></Buckets></ListAllMyBucketsResult>";
        return response;
    }
    const std::string bucketPrefix = "/" + server.bucket;
    if (path != bucketPrefix && path.rfind(bucketPrefix + "/", 0) != 0) {
        return s3Error(404, "NoSuchBucket", "The specified bucket does not exist");
    }
    const std::string key = path.size() > bucketPrefix.size() + 1 ? path.substr(bucketPrefix.size() + 1) : std::string();
    // S3 makes the signature of the key escaped strictly: escaped otherwise, it doesn't match.
    if (!authorization.empty() && rawPath != bucketPrefix + (key.empty() ? std::string(path.size() > bucketPrefix.size() ? "/" : "")
                                                                         : "/" + usdcc::assets::percentEncodeStrict(key, true))) {
        return s3Error(403, "SignatureDoesNotMatch", "The request signature we calculated does not match the signature you provided.");
    }
    const std::map<std::string, std::string> query = queryOf(request.target);
    std::error_code error;

    if (key.empty() && query.count("list-type") && query.at("list-type") == "2") {
        if (server.refuseList) return s3Error(403, "AccessDenied", "Access Denied");
        const std::string prefix = query.count("prefix") ? query.at("prefix") : std::string();
        const std::string delimiter = query.count("delimiter") ? query.at("delimiter") : std::string();
        const std::string after = query.count("continuation-token") ? query.at("continuation-token") : std::string();
        int maxKeys = server.pageSize;
        if (query.count("max-keys")) maxKeys = std::min(maxKeys, std::stoi(query.at("max-keys")));
        // Every key and folder under the prefix, in order, as S3 lists them.
        std::map<std::string, fs::path> items;  // key, or folder ending in the delimiter -> file
        for (const fs::directory_entry& each : fs::recursive_directory_iterator(server.root, error)) {
            if (!each.is_regular_file(error)) continue;
            std::string full = usdcc::assets::toUtf8(each.path().lexically_relative(server.root));
            std::replace(full.begin(), full.end(), '\\', '/');
            if (full.rfind(prefix, 0) != 0) continue;
            const size_t cut = delimiter.empty() ? std::string::npos : full.find(delimiter, prefix.size());
            if (cut == std::string::npos) {
                items[full] = each.path();
            } else {
                items[full.substr(0, cut + delimiter.size())] = fs::path();
            }
        }
        std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><ListBucketResult xmlns=\"http://s3.amazonaws.com/doc/2006-03-01/\">";
        xml += "<Name>" + server.bucket + "</Name><Prefix>" + xmlEscaped(prefix) + "</Prefix>";
        int count = 0;
        std::string last;
        bool truncated = false;
        std::string contents;
        for (auto it = after.empty() ? items.begin() : items.upper_bound(after); it != items.end(); ++it) {
            if (count == maxKeys) {
                truncated = true;
                break;
            }
            ++count;
            last = it->first;
            if (it->second.empty()) {
                contents += "<CommonPrefixes><Prefix>" + xmlEscaped(it->first) + "</Prefix></CommonPrefixes>";
            } else {
                contents += "<Contents><Key>" + xmlEscaped(it->first) + "</Key><LastModified>" + isoDate(kModified) +
                            "</LastModified><ETag>" + xmlEscaped(etagOf(it->second)) + "</ETag><Size>" +
                            std::to_string(fs::file_size(it->second, error)) + "</Size><StorageClass>STANDARD</StorageClass></Contents>";
            }
        }
        xml += "<KeyCount>" + std::to_string(count) + "</KeyCount><MaxKeys>" + std::to_string(maxKeys) +
               "</MaxKeys><IsTruncated>" + (truncated ? "true" : "false") + "</IsTruncated>";
        if (truncated) xml += "<NextContinuationToken>" + xmlEscaped(last) + "</NextContinuationToken>";
        xml += contents + "</ListBucketResult>";
        ServerResponse response;
        response.headers.push_back({"Content-Type", "application/xml"});
        response.body = std::move(xml);
        return response;
    }
    if (request.method == "PUT") {
        if (!server.allowWrite) return s3Error(403, "AccessDenied", "Access Denied");
        if (key.empty() || key.back() == '/') return s3Error(400, "InvalidRequest", "a PUT names a key");
        // A streamed body is sent unsigned; it still says so.
        if (!authorization.empty() && headerOf(request, "x-amz-content-sha256") != "UNSIGNED-PAYLOAD") {
            return s3Error(400, "XAmzContentSHA256Mismatch", "The provided 'x-amz-content-sha256' header does not match what was computed.");
        }
        const fs::path target = server.root / usdcc::assets::fromUtf8(key);
        if (!conditionsHold(request, target, true)) {
            return s3Error(412, "PreconditionFailed", "At least one of the pre-conditions you specified did not hold",
                           "<Condition>" + std::string(headerOf(request, "if-match").empty() ? "If-None-Match" : "If-Match") +
                               "</Condition>");
        }
        // S3 has no folders; the files of this one are in them.
        fs::create_directories(target.parent_path(), error);
        writeBody(target, request.body);
        ServerResponse response;
        response.headers.push_back({"ETag", etagOf(target)});
        return response;
    }
    if (request.method != "GET" && request.method != "HEAD") return s3Error(405, "MethodNotAllowed", "not here");
    const fs::path file = server.root / usdcc::assets::fromUtf8(key);
    if (key.empty() || !fs::is_regular_file(file, error)) {
        if (server.missingIs403) return s3Error(403, "AccessDenied", "Access Denied");
        return s3Error(404, "NoSuchKey", "The specified key does not exist.");
    }
    ServerResponse response;
    const std::string etag = etagOf(file);
    response.headers.push_back({"ETag", etag});
    response.headers.push_back({"Last-Modified", usdcc::assets::formatHttpDate(kModified)});
    if (headerOf(request, "if-none-match") == etag) {
        response.code = 304;
        return response;
    }
    response.body = readFile(file);
    return response;
}

namespace {

std::string jsonText(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

ServerResponse refusal(int code, const char* name, const std::string& message) {
    ServerResponse response;
    response.code = code;
    response.headers.push_back({"Content-Type", "application/json"});
    response.body = std::string("{\"code\": \"") + name + "\", \"message\": " + jsonText(message) + "}";
    return response;
}

// What the fake's API signs a key with, and its store checks: nothing of SigV4 but that
// the store takes only what the API made.
std::string signatureOf(const AssetServerFake& server, const std::string& key) {
    return usdcc::assets::stableHash(server.token + "|" + key, 32);
}

// And an upload to it: with the headers that must come with it, as they must be.
std::string uploadSignatureOf(const AssetServerFake& server, const std::string& key, const std::string& checksum,
                              const std::string& condition, const std::string& by) {
    return usdcc::assets::stableHash(server.token + "|PUT|" + key + "|" + checksum + "|" + condition + "|" + by, 32);
}

// A SHA-256 as S3's x-amz-checksum-sha256 has it: its 32 bytes in base64.
std::string checksumOf(const std::string& hex) {
    static const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string bytes;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) bytes += static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16));
    std::string out;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const unsigned a = static_cast<unsigned char>(bytes[i]);
        const unsigned b = i + 1 < bytes.size() ? static_cast<unsigned char>(bytes[i + 1]) : 0;
        const unsigned c = i + 2 < bytes.size() ? static_cast<unsigned char>(bytes[i + 2]) : 0;
        out += kBase64[a >> 2];
        out += kBase64[((a & 3) << 4) | (b >> 4)];
        out += i + 1 < bytes.size() ? kBase64[((b & 15) << 2) | (c >> 6)] : '=';
        out += i + 2 < bytes.size() ? kBase64[c & 63] : '=';
    }
    return out;
}

bool isHex64(const std::string& text) {
    return text.size() == 64 && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

// A file as the API's index has it: as it is, or, with the index behind, as it was before
// the store took a newer one. False when the index doesn't know it.
bool indexed(AssetServerFake& server, const std::string& path, const fs::path& file, uint64_t* size, std::string* etag) {
    {
        const std::lock_guard<std::mutex> lock(server.mutex);
        const auto was = server.before.find(path);
        if (was != server.before.end()) {
            *size = was->second.size;
            *etag = was->second.etag;
            return was->second.there;
        }
    }
    std::error_code error;
    *size = fs::file_size(file, error);
    *etag = etagOf(file);
    return true;
}

// And a folder: the index has one for as long as it has a file in it or below.
bool indexedFolder(AssetServerFake& server, const std::string& path, const fs::path& folder) {
    {
        const std::lock_guard<std::mutex> lock(server.mutex);
        if (server.before.empty()) return true;
    }
    std::error_code error;
    for (const fs::directory_entry& each : fs::recursive_directory_iterator(folder, error)) {
        if (!each.is_regular_file(error)) continue;
        const std::string below = usdcc::assets::toUtf8(fs::relative(each.path(), folder, error).generic_string());
        uint64_t size = 0;
        std::string etag;
        if (indexed(server, path.empty() ? below : path + "/" + below, each.path(), &size, &etag)) return true;
    }
    return false;
}

// POST /uploads: for each file, where it goes and with which headers, or that it's there.
ServerResponse signUploads(AssetServerFake& server, const ServerRequest& request) {
    PXR_NAMESPACE_USING_DIRECTIVE
    if (!server.hasUploads) return refusal(404, "not_found", "Not found");
    if (request.method != "POST") return refusal(405, "not_this_way", "POST");
    if (!server.mayWrite) {
        return refusal(403, "not_allowed", "'" + server.user + "' may not write to the library '" + server.library + "'");
    }
    const JsValue root = JsParseString(request.body);
    const JsObject* asked = root.IsObject() ? &root.GetJsObject() : nullptr;
    const auto files = asked ? asked->find("files") : JsObject::const_iterator();
    if (!asked || files == asked->end() || !files->second.IsArray() || files->second.GetJsArray().empty()) {
        return refusal(400, "bad_request", "'files': a list of the files to save");
    }
    const auto text = [](const JsObject& object, const char* key) {
        const auto found = object.find(key);
        return found != object.end() && found->second.IsString() ? found->second.GetString() : std::string();
    };
    std::string json = "{\"files\": [";
    for (const JsValue& value : files->second.GetJsArray()) {
        if (!value.IsObject()) return refusal(400, "bad_request", "'files': each one an object");
        const JsObject& file = value.GetJsObject();
        const std::string path = text(file, "path");
        const std::string sha256 = text(file, "sha256");
        const std::string base = file.count("base") ? text(file, "base") : std::string("any");
        // A folder whose name begins with a dot is the server's own.
        bool hidden = false;
        for (size_t start = 0, slash = path.find('/'); slash != std::string::npos; start = slash + 1, slash = path.find('/', start)) {
            hidden = hidden || path[start] == '.';
        }
        if (path.empty() || path.front() == '/' || path.back() == '/' || path.find('\\') != std::string::npos || hidden) {
            return refusal(400, "bad_path", "'" + path + "' can't be saved to in a library");
        }
        if (!isHex64(sha256) || base.empty()) return refusal(400, "bad_request", "'sha256': 64 hex digits, and 'base': an ETag, none or any");
        const fs::path target = server.root / usdcc::assets::fromUtf8(path);
        std::error_code error;
        if (fs::is_directory(target, error)) return refusal(400, "not_a_file", "'" + path + "' is a folder");
        if (json.back() != '[') json += ", ";
        json += "{\"path\": " + jsonText(path);
        if (base != "none" && fs::is_regular_file(target, error) && usdcc::assets::sha256Hex(readFile(target)) == sha256) {
            json += ", \"exists\": true, \"etag\": " + jsonText(etagOf(target)) + "}";
            continue;
        }
        const std::string key = server.library + "/" + path;
        const std::string checksum = checksumOf(sha256);
        std::string condition;
        std::string signedHeaders = "host";
        std::string headers = "\"x-amz-checksum-sha256\": " + jsonText(checksum);
        if (base == "none") {
            condition = "if-none-match: *";
            signedHeaders += ";if-none-match";
            headers += ", \"if-none-match\": \"*\"";
        } else if (base != "any") {
            condition = "if-match: " + base;
            signedHeaders += ";if-match";
            headers += ", \"if-match\": " + jsonText(base);
        }
        headers += ", \"x-amz-meta-by\": " + jsonText(server.user);
        std::string signature = uploadSignatureOf(server, key, checksum, condition, server.user);
        if (server.runOut > 0) {
            --server.runOut;
            signature = "run-out";
        }
        json += ", \"url\": " +
                jsonText(server.storeUrl + "/" + usdcc::assets::percentEncodeStrict(key, true) +
                         "?X-Amz-Algorithm=AWS4-HMAC-SHA256&X-Amz-Expires=300&X-Amz-SignedHeaders=" +
                         usdcc::assets::percentEncodeStrict(signedHeaders + ";x-amz-checksum-sha256;x-amz-meta-by", false) + "&X-Amz-Signature=" +
                         signature) +
                ", \"headers\": {" + headers + "}}";
    }
    ServerResponse response;
    response.headers.push_back({"Content-Type", "application/json"});
    response.body = json + "], \"expires\": 300}";
    return response;
}

// A pin as the server takes one: a number, or a label.
bool isPinText(const std::string& pin) {
    if (pin.empty() || pin.size() > 64) return false;
    if (std::isdigit(static_cast<unsigned char>(pin.front()))) {
        return pin.front() != '0' && pin.size() <= 9 &&
               std::all_of(pin.begin(), pin.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
    }
    return std::islower(static_cast<unsigned char>(pin.front())) &&
           std::all_of(pin.begin(), pin.end(), [](char c) { return std::islower(static_cast<unsigned char>(c)) || std::isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '_'; });
}

// A file's name that pins a revision, as the server's split_pin() reads one: "Crate.usd@12",
// "Crate.usd@approved". A name before the '@' without an extension is no pin.
bool isPinnedName(const std::string& name) {
    const size_t at = name.rfind('@');
    if (at == std::string::npos || at == 0 || !isPinText(name.substr(at + 1))) return false;
    const size_t dot = name.rfind('.', at - 1);
    return dot != std::string::npos && dot + 1 < at;
}

std::string fileText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

ServerResponse jsonAnswer(std::string body, int code = 200) {
    ServerResponse response;
    response.code = code;
    response.headers.push_back({"Content-Type", "application/json"});
    response.body = std::move(body);
    return response;
}

// The labels of a file in the order of the library's list, then those it hasn't by name.
std::vector<std::string> labelOrder(const AssetServerFake& server, const std::map<std::string, std::set<int>>& labels) {
    std::vector<std::string> order;
    for (const AssetServerFake::Kind& kind : server.kinds) {
        if (labels.count(kind.name) && !labels.at(kind.name).empty()) order.push_back(kind.name);
    }
    for (const auto& [name, revisions] : labels) {
        if (!revisions.empty() && std::find(order.begin(), order.end(), name) == order.end()) order.push_back(name);
    }
    return order;
}

const AssetServerFake::Kind* kindOf(const AssetServerFake& server, const std::string& name) {
    for (const AssetServerFake::Kind& kind : server.kinds) {
        if (kind.name == name) return &kind;
    }
    return nullptr;
}

bool hasRight(const AssetServerFake& server, const std::string& right) {
    if (server.isAdmin) return true;
    return right == "write" ? server.mayWrite.load() : right == "labels" ? server.mayLabel.load()
                                                                         : false;
}

std::string kindJson(const AssetServerFake::Kind& kind) {
    std::string json = "{\"name\": " + jsonText(kind.name) + ", \"description\": " + jsonText(kind.description) +
                       ", \"unique\": " + (kind.unique ? "true" : "false") + ", \"needs\": " + jsonText(kind.needs);
    if (!kind.color.empty()) json += ", \"color\": " + jsonText(kind.color);
    return json + ", \"retired\": " + (kind.retired ? "true" : "false") + "}";
}

// {"approved": 7, "review": 9}: each label of the file with the newest revision that has it.
std::string labelsJson(const AssetServerFake& server, const std::string& file) {
    std::string json = "{";
    if (const auto labels = server.labels.find(file); labels != server.labels.end()) {
        for (const std::string& label : labelOrder(server, labels->second)) {
            json += (json.size() > 1 ? ", " : "") + jsonText(label) + ": " + std::to_string(*labels->second.at(label).rbegin());
        }
    }
    return json + "}";
}

std::string revisionJson(const AssetServerFake& server, const std::string& file, const AssetServerFake::Published& one) {
    std::string json = "{\"revision\": " + std::to_string(one.number) + ", \"time\": \"" + isoDate(kModified + one.number) +
                       "\", \"by\": " + jsonText(one.by) + ", \"note\": " + jsonText(one.note) + ", \"labels\": [";
    bool first = true;
    if (const auto labels = server.labels.find(file); labels != server.labels.end()) {
        for (const std::string& label : labelOrder(server, labels->second)) {
            if (!labels->second.at(label).count(one.number)) continue;
            json += (first ? "" : ", ") + jsonText(label);
            first = false;
        }
    }
    return json + "]}";
}

// `<file>@<pin>` made a copy of `from`.
void copyFile(const fs::path& from, const fs::path& to) {
    std::error_code error;
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, error);
}

// `path` without the pin after its name.
std::string unpinnedPath(const std::string& path) {
    const size_t slash = path.rfind('/');
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    return isPinnedName(name) ? path.substr(0, path.rfind('@')) : path;
}

// Publishes the file `path` (no slashes around it), with the server's mutex held: its next
// revision, or nothing when it's what its last one was.
std::optional<AssetServerFake::Published> publishFile(AssetServerFake& server, const std::string& path, const std::string& note) {
    const fs::path file = server.root / usdcc::assets::fromUtf8(path);
    std::vector<AssetServerFake::Published>& all = server.published[path];
    if (!all.empty() && fileText(file) == fileText(server.root / usdcc::assets::fromUtf8(path + "@" + std::to_string(all.back().number)))) {
        return std::nullopt;
    }
    AssetServerFake::Published one;
    one.number = int(all.size()) + 1;
    one.by = server.user;
    one.note = note;
    copyFile(file, server.root / usdcc::assets::fromUtf8(path + "@" + std::to_string(one.number)));
    all.push_back(one);
    return one;
}

// `<file>@<label>` made what a path pinned to the label reads: the newest revision with it, or
// nothing when none has it.
void copyLabelled(AssetServerFake& server, const std::string& path, const std::string& label) {
    const fs::path labelled = server.root / usdcc::assets::fromUtf8(path + "@" + label);
    const std::set<int>& on = server.labels[path][label];
    std::error_code error;
    if (on.empty()) {
        fs::remove(labelled, error);
    } else {
        copyFile(server.root / usdcc::assets::fromUtf8(path + "@" + std::to_string(*on.rbegin())), labelled);
    }
}

// /revisions/<file> and /labels/<label>/<file> (docs/done/FILE_REVISIONS.md §3.3).
ServerResponse serveRevisions(AssetServerFake& server, const ServerRequest& request, const std::string& call) {
    const bool isLabels = call.rfind("/labels/", 0) == 0;
    std::string path = usdcc::assets::percentDecode(call.substr(isLabels ? 8 : 11));
    std::string label;
    if (isLabels) {
        const size_t slash = path.find('/');
        label = path.substr(0, slash);
        path = slash == std::string::npos ? std::string() : path.substr(slash + 1);
    }
    while (!path.empty() && path.back() == '/') path.pop_back();
    path = unpinnedPath(path);
    const std::lock_guard<std::mutex> lock(server.mutex);
    std::error_code error;
    const fs::path at = server.root / usdcc::assets::fromUtf8(path);
    if (!isLabels && request.method == "GET") {
        if (fs::is_directory(at, error)) return refusal(400, "not_a_file", "'" + path + "' is a folder: revisions are a file's");
        if (!fs::is_regular_file(at, error) && !server.published.count(path)) {
            return refusal(404, "not_found", "The library '" + server.library + "' has nothing at '" + path + "'");
        }
        std::string json = "{\"file\": " + jsonText(path) + ", \"revisions\": [";
        const std::vector<AssetServerFake::Published>& all = server.published[path];
        for (auto one = all.rbegin(); one != all.rend(); ++one) json += (one == all.rbegin() ? "" : ", ") + revisionJson(server, path, *one);
        json += "], \"labels\": {";
        bool first = true;
        for (const std::string& name : labelOrder(server, server.labels[path])) {
            json += (first ? "" : ", ") + jsonText(name) + ": [";
            const std::set<int>& on = server.labels[path][name];
            for (auto number = on.rbegin(); number != on.rend(); ++number) json += (number == on.rbegin() ? "" : ", ") + std::to_string(*number);
            json += "]";
            first = false;
        }
        return jsonAnswer(json + "}}");
    }
    if (!isLabels && request.method == "POST") {
        if (!server.mayWrite) return refusal(403, "not_allowed", "'" + server.user + "' may not write to the library '" + server.library + "'");
        const PXR_NS::JsValue asked = PXR_NS::JsParseString(request.body);
        std::string note;
        std::set<std::string> named;
        if (asked.IsObject()) {
            const PXR_NS::JsObject& with = asked.GetJsObject();
            if (with.count("note") && with.at("note").IsString()) note = with.at("note").GetString();
            if (with.count("files") && with.at("files").IsArray()) {
                for (const PXR_NS::JsValue& name : with.at("files").GetJsArray()) {
                    if (name.IsString()) named.insert(name.GetString());
                }
            }
        }
        std::vector<std::string> files;
        if (fs::is_regular_file(at, error)) {
            files.push_back(path);
        } else if (fs::is_directory(at, error)) {
            // The files directly in the folder, or those named.
            for (const fs::directory_entry& each : fs::directory_iterator(at, error)) {
                const std::string name = usdcc::assets::toUtf8(each.path().filename());
                if (!each.is_regular_file(error) || name.front() == '.' || isPinnedName(name)) continue;
                if (!named.empty() && !named.count(name)) continue;
                files.push_back(path.empty() ? name : path + "/" + name);
            }
            std::sort(files.begin(), files.end());
        } else {
            return refusal(404, "not_found", "The library '" + server.library + "' has nothing at '" + path + "'");
        }
        std::string published;
        std::string unchanged;
        for (const std::string& file : files) {
            if (const std::optional<AssetServerFake::Published> one = publishFile(server, file, note)) {
                std::string made = revisionJson(server, file, *one);
                made.insert(1, "\"file\": " + jsonText(file) + ", ");
                published += (published.empty() ? "" : ", ") + made;
            } else {
                unchanged += (unchanged.empty() ? "" : ", ") + jsonText(file);
            }
        }
        return jsonAnswer("{\"published\": [" + published + "], \"unchanged\": [" + unchanged + "]}", published.empty() ? 200 : 201);
    }
    if (!isLabels) return refusal(405, "not_this_way", "GET or POST");
    if (!isPinText(label) || std::isdigit(static_cast<unsigned char>(label.front()))) return refusal(400, "bad_label", "'" + label + "' can't be a label");
    // A server from before a library had a list: any name is a label, on one revision.
    const AssetServerFake::Kind any{label, "", true};
    const AssetServerFake::Kind* kind = server.hasLabelList ? kindOf(server, label) : &any;
    const std::map<std::string, std::string> query = queryOf(request.target);
    if (request.method == "DELETE") {
        if (!hasRight(server, kind ? kind->needs : "labels")) {
            return refusal(403, "not_allowed", "'" + server.user + "' may not take '" + label + "' off in the library '" + server.library + "'");
        }
        std::set<int>& on = server.labels[path][label];
        const int number = query.count("revision") ? std::stoi(query.at("revision")) : 0;
        if (on.empty() || (number && !on.count(number))) return refusal(404, "not_found", "'" + path + "' has no label '" + label + "'");
        if (number) {
            on.erase(number);
        } else {
            on.clear();
        }
        copyLabelled(server, path, label);
        ServerResponse response;
        response.code = 204;
        return response;
    }
    if (request.method != "PUT") return refusal(405, "not_this_way", "PUT or DELETE");
    if (!kind) return refusal(400, "unknown_label", "The library '" + server.library + "' has no label '" + label + "'");
    if (!hasRight(server, kind->needs)) {
        return refusal(403, "not_allowed", "'" + server.user + "' may not put '" + label + "' on in the library '" + server.library + "'");
    }
    if (kind->retired) return refusal(409, "retired", "'" + label + "' is retired: it isn't put on a revision any more");
    const PXR_NS::JsValue asked = PXR_NS::JsParseString(request.body);
    const int number = asked.IsObject() && asked.GetJsObject().count("revision") && asked.GetJsObject().at("revision").IsInt()
                           ? asked.GetJsObject().at("revision").GetInt()
                           : 0;
    if (number < 1 || number > int(server.published[path].size())) {
        return refusal(404, "no_revision", "'" + path + "' has no revision " + std::to_string(number));
    }
    std::set<int>& on = server.labels[path][label];
    std::string moved;
    if (kind->unique) {
        if (!on.empty() && !on.count(number)) moved = ", \"moved_from\": " + std::to_string(*on.begin());
        on.clear();
    }
    on.insert(number);
    copyLabelled(server, path, label);
    return jsonAnswer("{\"file\": " + jsonText(path) + ", \"label\": " + jsonText(label) + ", \"revision\": " + std::to_string(number) +
                      ", \"by\": " + jsonText(server.user) + ", \"time\": \"" + isoDate(kModified) + "\"" + moved + "}");
}

// GET and PUT /labels: the library's list (docs/done/REVISION_LABELS.md §3.2).
ServerResponse serveLabelList(AssetServerFake& server, const ServerRequest& request) {
    const std::lock_guard<std::mutex> lock(server.mutex);
    const auto answer = [&server]() {
        std::string json = "{\"labels\": [";
        for (size_t i = 0; i < server.kinds.size(); ++i) json += (i ? ", " : "") + kindJson(server.kinds[i]);
        ServerResponse response = jsonAnswer(json + "], \"etag\": \"list-" + std::to_string(server.listVersion) + "\", \"listed\": true}");
        response.headers.push_back({"ETag", "list-" + std::to_string(server.listVersion)});
        return response;
    };
    if (request.method == "GET") return answer();
    if (request.method != "PUT") return refusal(405, "not_this_way", "GET or PUT");
    if (!server.isAdmin) return refusal(403, "not_allowed", "'" + server.user + "' may not change the labels of the library '" + server.library + "'");
    const std::string base = headerOf(request, "if-match");
    if (!base.empty() && base != "list-" + std::to_string(server.listVersion)) {
        return refusal(412, "changed", "The labels of '" + server.library + "' were changed meanwhile");
    }
    const PXR_NS::JsValue asked = PXR_NS::JsParseString(request.body);
    if (!asked.IsObject() || !asked.GetJsObject().count("labels") || !asked.GetJsObject().at("labels").IsArray()) {
        return refusal(400, "bad_request", "'labels': a list");
    }
    std::vector<AssetServerFake::Kind> kinds;
    for (const PXR_NS::JsValue& value : asked.GetJsObject().at("labels").GetJsArray()) {
        if (!value.IsObject()) continue;
        const PXR_NS::JsObject& one = value.GetJsObject();
        const auto text = [&one](const char* key, const char* fallback) {
            return one.count(key) && one.at(key).IsString() ? one.at(key).GetString() : std::string(fallback);
        };
        const auto flag = [&one](const char* key) { return one.count(key) && one.at(key).IsBool() && one.at(key).GetBool(); };
        AssetServerFake::Kind kind{text("name", ""), text("description", ""), flag("unique"), text("needs", "labels"), text("color", ""),
                                   flag("retired")};
        if (!isPinText(kind.name) || std::isdigit(static_cast<unsigned char>(kind.name.front())) || kind.name == "newest" ||
            kind.name == "latest") {
            return refusal(400, "bad_label", "'" + kind.name + "' can't be a label");
        }
        kinds.push_back(std::move(kind));
    }
    // One that's gone and still on a revision, and one made unique that's on several of a file.
    for (const auto& [file, labels] : server.labels) {
        for (const auto& [name, on] : labels) {
            if (on.empty()) continue;
            const auto kept = std::find_if(kinds.begin(), kinds.end(), [&name](const AssetServerFake::Kind& kind) { return kind.name == name; });
            if (kept == kinds.end() && kindOf(server, name)) {
                return refusal(409, "in_use", "'" + name + "' is on a revision of '" + file + "': retire it instead");
            }
            if (kept != kinds.end() && kept->unique && on.size() > 1) {
                return refusal(409, "not_unique", "'" + name + "' is on " + std::to_string(on.size()) + " revisions of '" + file + "'");
            }
        }
    }
    server.kinds = std::move(kinds);
    ++server.listVersion;
    return answer();
}

}  // namespace

void AssetServerFake::heard() {
    const std::lock_guard<std::mutex> lock(mutex);
    before.clear();
}

void AssetServerFake::label(const std::string& file, const std::string& label, int number) {
    const std::lock_guard<std::mutex> lock(mutex);
    const Kind* kind = kindOf(*this, label);
    std::set<int>& on = labels[file][label];
    if (kind && kind->unique) on.clear();
    on.insert(number);
    copyLabelled(*this, file, label);
}

ServerResponse serveAssetServerApi(AssetServerFake& server, const ServerRequest& request) {
    if (server.down) {
        ServerResponse response;
        response.code = 503;
        return response;
    }
    // Outside the API the server's router answers, and asks for no token: what it is at "/",
    // and its framework's 404 everywhere else.
    const std::string asked = request.target.substr(0, request.target.find('?'));
    if (asked == "/") return jsonAnswer("{\"name\": \"usdcc-assetserver\", \"api\": \"/api/v1\"}");
    if (asked != "/api/v1" && asked.rfind("/api/v1/", 0) != 0) return refusal(404, "not_found", "Not Found");
    const std::string authorization = headerOf(request, "authorization");
    // A user and password (Basic) is no token to it.
    if (authorization.rfind("Bearer ", 0) != 0) {
        ServerResponse response = refusal(401, "no_token", "This server needs a token: Authorization: Bearer <token>");
        response.headers.push_back({"WWW-Authenticate", "Bearer"});
        return response;
    }
    if (authorization != "Bearer " + server.token) {
        ServerResponse response = refusal(401, "bad_token", "That token isn't one this server knows");
        response.headers.push_back({"WWW-Authenticate", "Bearer"});
        return response;
    }
    const std::string target = request.target.substr(0, request.target.find('?'));
    const std::string base = "/api/v1/libraries/" + server.library;
    if (target == "/api/v1") {
        std::string rights = "\"read\"";
        if (server.mayWrite) rights += ", \"write\"";
        if (server.mayLabel) rights += ", \"labels\"";
        if (server.isAdmin) rights += ", \"admin\"";
        const std::string address = server.publicUrl.empty() ? "http://" + headerOf(request, "host") : server.publicUrl;
        std::string libraries = "{\"name\": " + jsonText(server.library) + ", \"url\": " + jsonText(address + base) + ", \"rights\": [" +
                                rights + "]}";
        for (const auto& [name, may] : server.alsoListed) {
            libraries += ", {\"name\": " + jsonText(name) + ", \"url\": " + jsonText(address + "/api/v1/libraries/" + name) +
                         ", \"rights\": [" + may + "]}";
        }
        return jsonAnswer("{\"name\": \"usdcc-assetserver\", \"user\": " + jsonText(server.user) + ", \"libraries\": [" + libraries + "]}");
    }
    if (target.rfind(base + "/", 0) != 0) return refusal(404, "no_library", "There's no such library");
    const std::string call = target.substr(base.size());
    if (call == "/uploads") return signUploads(server, request);
    if (call == "/labels") {
        // A server from before the list has no such call: its router's answer.
        if (!server.hasLabelList) return jsonAnswer("{\"detail\": \"Not Found\"}", 404);
        return serveLabelList(server, request);
    }
    if (call.rfind("/revisions/", 0) == 0 || call.rfind("/labels/", 0) == 0) return serveRevisions(server, request, call);
    const bool isTree = call == "/tree" || call.rfind("/tree/", 0) == 0;
    if (!isTree && call.rfind("/files/", 0) != 0) return refusal(404, "not_found", "Not found");

    // As the server has paths: no slash at either end.
    std::string path = usdcc::assets::percentDecode(call.substr(isTree ? 5 : 6));
    while (!path.empty() && path.front() == '/') path.erase(0, 1);
    while (!path.empty() && path.back() == '/') path.pop_back();
    if (path.find('\\') != std::string::npos) return refusal(400, "bad_path", "'" + path + "' can't be a path in a library");
    const fs::path file = server.root / usdcc::assets::fromUtf8(path);
    std::error_code error;
    // With the index behind, a folder is one the index has a file in.
    const bool isFolder = fs::is_directory(file, error) && indexedFolder(server, path, file);
    const bool isFile = fs::is_regular_file(file, error);
    const std::map<std::string, std::string> query = queryOf(request.target);

    if (isTree) {
        if (request.method != "GET") return refusal(405, "not_this_way", "GET");
        if (isFile) return refusal(400, "not_a_folder", "'" + path + "' is a file");
        if (!isFolder) return refusal(404, "not_found", "The library '" + server.library + "' has no folder '" + path + "'");
        // By name, folders whose name begins with a dot left out. A page is what's after a name.
        std::vector<std::pair<std::string, bool>> names;
        std::map<std::string, std::pair<uint64_t, std::string>> facts;
        for (const fs::directory_entry& each : fs::directory_iterator(file, error)) {
            const std::string name = usdcc::assets::toUtf8(each.path().filename());
            const bool folder = each.is_directory(error);
            if ((folder && name.front() == '.') || (!folder && isPinnedName(name))) continue;
            // As the index has it, which may be a moment behind.
            const std::string below = path.empty() ? name : path + "/" + name;
            if (folder && !indexedFolder(server, below, each.path())) continue;
            if (!folder && !indexed(server, below, each.path(), &facts[name].first, &facts[name].second)) continue;
            // ?label=: the files with it on a revision, and every folder.
            if (!folder && server.hasLabelList && query.count("label")) {
                const std::lock_guard<std::mutex> lock(server.mutex);
                const auto labels = server.labels.find(below);
                if (labels == server.labels.end() || !labels->second.count(query.at("label")) || labels->second.at(query.at("label")).empty()) {
                    continue;
                }
            }
            names.push_back({name, folder});
        }
        std::sort(names.begin(), names.end());
        const bool whole = query.count("whole") != 0;
        size_t limit = static_cast<size_t>(server.folderLimit.load());
        if (!whole && query.count("limit")) limit = std::min(limit, static_cast<size_t>(std::stoul(query.at("limit"))));
        size_t first = 0;
        if (!whole && query.count("after")) {
            const std::string& after = query.at("after");
            if (after.empty() || (after.front() != '0' && after.front() != '1')) {
                return refusal(400, "bad_request", "'after': that isn't a place in a listing");
            }
            while (first < names.size() && names[first].first <= after.substr(1)) ++first;
        }
        const size_t last = std::min(names.size(), first + limit);
        if (whole && last < names.size()) {
            return refusal(400, "too_many", "'" + path + "' has more than " + std::to_string(limit) + " entries, which is the most that are listed at once");
        }
        std::string json = "{\"folder\": " + jsonText(path) + ", \"entries\": [";
        for (size_t i = first; i < last; ++i) {
            if (i > first) json += ", ";
            json += "{\"name\": " + jsonText(names[i].first) + ", \"folder\": " + (names[i].second ? "true" : "false");
            if (!names[i].second) {
                const std::pair<uint64_t, std::string>& listed = facts[names[i].first];
                json += ", \"size\": " + std::to_string(listed.first) + ", \"time\": \"" + isoDate(kModified) + "\", \"etag\": " +
                        jsonText(listed.second);
                if (server.hasLabelList) {
                    const std::lock_guard<std::mutex> lock(server.mutex);
                    const std::string labels = labelsJson(server, path.empty() ? names[i].first : path + "/" + names[i].first);
                    if (labels.size() > 2) json += ", \"labels\": " + labels;
                }
            }
            json += "}";
        }
        json += "]";
        if (last < names.size()) json += ", \"next\": " + jsonText((names[last - 1].second ? "0" : "1") + names[last - 1].first);
        json += "}";
        ServerResponse response;
        response.headers.push_back({"Content-Type", "application/json"});
        response.body = std::move(json);
        return response;
    }

    if (request.method == "HEAD") {
        ServerResponse response;
        if (isFolder) {
            response.headers.push_back({"x-usdcc-kind", "folder"});
            return response;
        }
        if (!isFile) return refusal(404, "not_found", "The library '" + server.library + "' has no file '" + path + "'");
        // As the index has it. A file the index doesn't know is asked of the store, as it is.
        uint64_t size = 0;
        std::string etag;
        if (!indexed(server, path, file, &size, &etag)) {
            size = fs::file_size(file, error);
            etag = etagOf(file);
        }
        response.headers.push_back({"x-usdcc-kind", "file"});
        response.headers.push_back({"x-usdcc-size", std::to_string(size)});
        response.headers.push_back({"ETag", etag});
        response.headers.push_back({"Last-Modified", usdcc::assets::formatHttpDate(kModified)});
        return response;
    }
    if (request.method != "GET") return refusal(405, "not_this_way", "GET or HEAD");
    if (isFolder) return refusal(400, "not_a_file", "'" + path + "' is a folder");
    if (!isFile) return refusal(404, "not_found", "The library '" + server.library + "' has no file '" + path + "'");
    // A URL of the store's, for this one key.
    const std::string key = server.library + "/" + path;
    std::string signature = signatureOf(server, key);
    if (server.runOut > 0) {
        --server.runOut;
        signature = "run-out";
    }
    ServerResponse response;
    response.code = 307;
    response.headers.push_back({"Location", server.storeUrl + "/" + usdcc::assets::percentEncodeStrict(key, true) +
                                                "?X-Amz-Algorithm=AWS4-HMAC-SHA256&X-Amz-Expires=300&X-Amz-SignedHeaders=host&X-Amz-Signature=" +
                                                signature});
    response.headers.push_back({"Cache-Control", "no-store"});
    return response;
}

ServerResponse serveAssetServerStore(AssetServerFake& server, const ServerRequest& request) {
    if (server.down) {
        ServerResponse response;
        response.code = 503;
        return response;
    }
    // As S3: a request that's signed in its URL and carries a login too is refused.
    if (request.headers.count("authorization")) {
        ++server.withLogin;
        return s3Error(400, "InvalidArgument", "Only one auth mechanism allowed");
    }
    const std::string key = usdcc::assets::percentDecode(request.target.substr(1, request.target.find('?') - 1));
    const std::map<std::string, std::string> query = queryOf(request.target);
    const auto signature = query.find("X-Amz-Signature");
    const bool isPut = request.method == "PUT";
    // A PUT's signature is over its headers too: one that's changed or left out isn't what was signed.
    const std::string checksum = headerOf(request, "x-amz-checksum-sha256");
    std::string condition;
    if (request.headers.count("if-none-match")) condition = "if-none-match: " + headerOf(request, "if-none-match");
    if (request.headers.count("if-match")) condition = "if-match: " + headerOf(request, "if-match");
    const std::string expected =
        isPut ? uploadSignatureOf(server, key, checksum, condition, headerOf(request, "x-amz-meta-by")) : signatureOf(server, key);
    if (signature == query.end() || signature->second != expected) {
        if (signature == query.end() || signature->second != "run-out") ++server.unsignedRequests;
        return s3Error(403, signature == query.end() ? "AccessDenied" : "SignatureDoesNotMatch", "Access Denied");
    }
    if (!isPut && request.method != "GET" && request.method != "HEAD") return s3Error(405, "MethodNotAllowed", "Not allowed");
    if (key.rfind(server.library + "/", 0) != 0) return s3Error(404, "NoSuchBucket", "No such bucket");
    const std::string path = key.substr(server.library.size() + 1);
    const fs::path file = server.root / usdcc::assets::fromUtf8(path);
    std::error_code error;
    if (isPut) {
        if (!conditionsHold(request, file, true)) {
            return s3Error(412, "PreconditionFailed", "At least one of the pre-conditions you specified did not hold");
        }
        if (checksumOf(usdcc::assets::sha256Hex(request.body)) != checksum) {
            return s3Error(400, "BadDigest", "The SHA256 you specified did not match the calculated checksum.");
        }
        if (server.indexBehind) {
            // What the index goes on answering until it hears.
            const std::lock_guard<std::mutex> lock(server.mutex);
            if (!server.before.count(path)) {
                AssetServerFake::Before before;
                before.there = fs::is_regular_file(file, error);
                if (before.there) {
                    before.size = fs::file_size(file, error);
                    before.etag = etagOf(file);
                }
                server.before[path] = before;
            }
        }
        fs::create_directories(file.parent_path(), error);
        writeBody(file, request.body);
        ServerResponse response;
        response.headers.push_back({"ETag", etagOf(file)});
        return response;
    }
    if (!fs::is_regular_file(file, error)) return s3Error(404, "NoSuchKey", "The specified key does not exist.");
    ServerResponse response;
    const std::string etag = etagOf(file);
    response.headers.push_back({"ETag", etag});
    response.headers.push_back({"Last-Modified", usdcc::assets::formatHttpDate(kModified)});
    if (headerOf(request, "if-none-match") == etag) {
        response.code = 304;
        return response;
    }
    response.body = readFile(file);
    return response;
}

int unusedPort() {
    int port = 0;
    const SocketHandle listener = listenOnFreePort(&port);
    closeSocket(listener);
    return port;
}

}  // namespace usdcc::test
