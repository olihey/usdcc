# Remote Assets (plan)

Loading USD assets from servers instead of the local disk: a shared library that does the caching,
the server names and the TEST-over-PROD overlays, and one small resolver plugin per protocol on top
of it. The first two protocols are plain HTTP ([HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md)) and WebDAV
([WEBDAV_RESOLVER.md](../done/WEBDAV_RESOLVER.md)); the asset picker that browses servers is in
[ASSET_PICKER.md](ASSET_PICKER.md). Several configurations at once are planned in
[ASSET_SOURCES.md](ASSET_SOURCES.md), and lookups and transports written in Python in
[PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md).

**Status:** planned 2026-11-16. **Phases 0 to 4 are done:** the spike (§13.1), the shared library
`usdcc_assets` (§13.2), the HTTP and WebDAV protocols with mirrors, offline mode, the cache's
limit, `RefreshContext`, progress and cancel (§13.3), and usdcc itself (§13.4): stages open in an
environment, the panels show servers' paths, sessions keep both, and the deploy ships it all.
Phase 4 left out parts of the plan, each marked *not built* in §10. **Phase 5.1, the Asset Servers
editor (§10.1), is built** (2026-11-22). So are phase 5, the asset picker
([ASSET_PICKER.md](ASSET_PICKER.md), but for dragging, completion and Python), phase 6, writing
(§13.6, for WebDAV and S3), and the S3 protocol ([S3_RESOLVER.md](../done/S3_RESOLVER.md), not yet run
against AWS itself). Not built: more backends through OpenDAL (§13.5) and lookups in Python
([PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md)). "Checked" below means run in the spike or the tests,
or looked at in this repository or the local OpenUSD build (26.08); everything else is still an
assumption.

## 1. Decisions

- **A shared library, `usdcc_assets`, holds everything that isn't a protocol.** The cache, the server
  names, environments, credentials, the HTTP client and the resolver base class. A protocol adds a
  *transport*: four calls (§6). The S3 plugin ([S3_RESOLVER.md](../done/S3_RESOLVER.md)) reuses all of it.
- **One resolver per protocol, each with its own scheme.** `http://` and `https://` for plain HTTP,
  `webdav://` for WebDAV, `s3://` for S3 ([S3_RESOLVER.md](../done/S3_RESOLVER.md)). A neutral scheme (`asset://`) was
  considered and rejected (§16).
- **The name in the URL is logical.** `webdav://studio/chars/hero.usd`: `studio` is a name, never a
  hostname. A configuration maps it to real servers (§4). No hostnames or secrets are written into
  layers. Plain HTTP is the exception: its URLs are real addresses (§5.1). WebDAV takes an address
  too, when the name isn't configured ([WEBDAV_RESOLVER.md](../done/WEBDAV_RESOLVER.md) §2.1).
- **A name maps to a stack of servers.** The first one that has a file wins, per file. This is how
  a TEST server overrides single assets of PROD (§5).
- **The resolved path stays a URI, and names the stack.** Never the cache file, and never one
  server (§5).
- **Each protocol ships as a usdcc plugin with only a `usd/` folder** (§11). It has no usdcc code:
  the settings page, login dialog and browsing are the app's, written once for every protocol.
- **Read-only first.** Writing is the last phase (built 2026-11-22, §13.6).

## 2. The parts

| Part | Where | Holds |
|---|---|---|
| `usdcc_assets` (DLL, no Qt) | `src/cpp/assets/`, in the app's `bin/` and in the SDK | Config and environments, stacks, the context, the cache, credentials, the HTTP client, `CachingResolver`, the transport registry |
| A protocol plugin | `src/plugins/http/`, `src/plugins/webdav/`, `src/plugins/s3/`, `src/plugins/assetserver/` | An `ArResolver` subclass of `CachingResolver`, its transport and its `plugInfo.json` |
| usdcc | `usdcc_usd`, `usdcc_usd_ui` | Binding a context to each stage, the Assets settings page, the login dialog, download progress, the asset picker |

`usdcc_assets` is a DLL and not a static library, because the credential provider, the stack
registry and the transport registry must exist once in the process. It depends on OpenUSD (`ar`,
`tf`, `plug`, `js`) and not on Qt or `usdcc_core`, so `usdcat` and `usdview` can load a protocol
plugin with only `bin/` on the library path. It reports through `TF_WARN` and `TF_DEBUG`, which
usdcc already shows in its Log ([LOGGING.md](../done/LOGGING.md)).

## 3. Asset paths

```
webdav://studio/chars/hero/hero.usd     name "studio", path /chars/hero/hero.usd
chars/hero/tex/albedo.png               relative, anchored against the layer that contains it
```

- **Names** are lowercase letters, digits, `-`, `_` and `.`. An empty name (`webdav:///…`) is an
  error.
- **Identifiers** (`_CreateIdentifier`) are normalized: scheme and name lowercased, `.` and `..`
  collapsed, slashes deduplicated, percent-encoding made canonical. Two spellings of one asset give
  one identifier, as Sdf's layer registry needs.
- **Relative paths** never escape above the name's root. A `..` past it is an error.
- **An identifier is always logical.** USD anchors a relative path against the resolved path of
  the layer it's in, which carries a stack id (§5). The identifier made from it drops the id.
- **`_GetExtension`** comes from the path, never from a query string.
- **`_IsContextDependentPath`** is `true` for a logical path, because the same name can mean
  different servers in different contexts.

## 4. Endpoints, environments and stacks

An **endpoint** is one real server location. An **environment** says, for each name, which
endpoints make up its stack, top first. Environments are optional: each endpoint is also reached by
its id, with or without one (§4.1).

```json
{
  "environment": "prod",
  "endpoints": {
    "prod": { "scheme": "webdav", "url": "https://dav.studio.local/assets",
              "credential": "studio-dav", "readOnly": true,
              "mirrors": ["https://dav2.studio.local/assets"] },
    "test": { "scheme": "webdav", "url": "https://dav-test.studio.local/assets",
              "credential": "studio-dav-test" }
  },
  "environments": {
    "prod": { "webdav": { "studio": ["prod"] } },
    "test": { "webdav": { "studio": ["test", "prod"] } }
  }
}
```

- **A stack holds endpoints of one protocol.** `webdav://studio` can only stack WebDAV endpoints.
- **`mirrors`** are other URLs with the same content, tried when the first is unreachable. This is
  failover, and is separate from the stack (§5).
- **`readOnly`** endpoints are skipped when saving (§5).
- **`optional`** (default `false`) lets a stack carry on when that endpoint is unreachable.

**Several configurations at once:** the file can list others (`"sources"`), such as a studio's,
read-only, whose servers, environments and logins are named with an alias in front
(`studio-a/prod`). Mixed environments take names from them. See
[ASSET_SOURCES.md](ASSET_SOURCES.md) §3 to §5.

**Where the configuration comes from:** the file named by `USDCC_ASSETS_CONFIG`, or else
`assets.json` in the user's usdcc data folder (`%LOCALAPPDATA%/usdcc_config` on Windows). usdcc's settings
page writes that file, so tools outside usdcc see the same servers.

**Which environment is used:** `USDCC_ASSET_ENV`, or else the file's `"environment"`. usdcc can
also pick one per stage (§10), and switch it from the status bar
([ASSET_SOURCES.md](ASSET_SOURCES.md) §10.2). `usdcc_node render` and `validate` take
`--asset-env`.

A direct protocol (§5.1) has no endpoints or environments here. Plain HTTP keeps its hosts'
credentials and its allow list in an `"http"` section of the same file
([HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md) §4).

**The context.** One context type for every protocol, `usdcc::assets::Context`
(`AR_DECLARE_RESOLVER_CONTEXT`): the environment's name and its stacks. It is made three ways,
all giving the same context:

1. **By default**, when nothing else is given (`_CreateDefaultContext`): from the configuration
   above. This is what makes `usdcat webdav://studio/shot.usd` work.
2. **From a string** (`CreateContextFromString("webdav", "env=test")`), for scripts and tests.
3. **Explicitly**, from C++ or Python, which is how usdcc does it.

Contexts are hashed, compared, printed and saved in sessions, so they hold credential ids and never
secrets (§8). `_RefreshContext` reloads the file and drops what was remembered for that context.

### 4.1 A server is a name by itself

*Built 2026-11-27.* A small setup, one NAS say, needs no environment. **Each server is a name by
itself: its id.** With no environment, and in every environment of its configuration.

```json
{
  "endpoints": {
    "nas": { "scheme": "webdav", "url": "https://nas.local:5006/assets", "credential": "nas" }
  }
}
```

That file is complete: `webdav://nas/chars/hero.usd` resolves, and `nas` is in the picker's Places.
A server is added on the editor's Servers tab (§10.1), saved, and used.

- **With no environment:** the configuration names no default (`"environment"`), and nothing else
  chose one (§10). The context's environment is then empty and its names are the servers' ids. The
  status bar's button and Open Stage's options show nothing while no environment is configured.
- **In an environment:** its names, and beside them each server by its id. With `nas1` and
  `nas1_test`, and a `test` environment whose only name is `"nas1": ["nas1_test", "nas1"]`, the
  picker has `webdav://nas1/` (TEST over PROD) and `webdav://nas1_test/` (that server alone).
  *First built for no environment only; changed the same day:* a server defined but missing from
  the picker read as a bug.
- **A name the environment gives wins** over a server's id: `webdav://nas1/` above is the stack in
  `test`, and the one server in `prod`. So environments can be added later without touching the
  files written so far: every id keeps meaning its server until an environment stacks more on it.
- **A one-server stack** under the server's id, with a stack id as any other (§5): relative
  references, the cache, saving (unless the server is `readOnly`) and logins work as they do for a
  name an environment gives.
- **Only an id a path can spell** (§3: lowercase letters, digits, `-`, `_`, `.`). `NAS` isn't
  reachable by itself; the editor says which aren't.
- **Each configuration's servers in its own environments** (`ownName()`,
  [sources.h](../../src/cpp/assets/include/usdcc/assets/sources.h)). A source's environment
  (`studio-a/prod`, [ASSET_SOURCES.md](ASSET_SOURCES.md)) has that source's servers by their ids
  and none of yours, so it still resolves the same for everyone using it, and as it does for the
  studio that uses the file directly. Yours, mixed ones too, have yours and none of a source's: a
  source's server gets a name in a mixed environment. With no environment, yours.
- **An environment that isn't configured** still has no names: a job naming one this machine lacks
  fails rather than render other files.
- **Settings > Assets > Environment naming one that's gone** isn't used
  (`defaultAssetEnvironment()`): stages open in the configuration's own choice, and the Log says
  so. *Found 2026-11-27:* with both environments removed in the editor and the setting still
  `test`, the picker had no server at all, and said only that `test` has none named `nas1`.
- **A name wins over an address and a bucket.** A server `nas.local` is the name, not the host
  (§5.1); an S3 server's id is never taken for a bucket on AWS, in any environment
  ([S3_RESOLVER.md](../done/S3_RESOLVER.md) §3.2).
- **The offer for an unknown name** ([ASSET_SOURCES.md](ASSET_SOURCES.md) §4) counts a server's id
  as a name of its configuration's environments (`environmentsWithName()`).
- **An older usdcc** reads the same file and finds only the environments' names in it.

**In the code:** `Context`'s constructor ([context.cpp](../../src/cpp/assets/src/context.cpp)), which
everything asks for names: the resolvers, the picker, `usdcat`, Python. Tests:
`assets_servers_are_names_by_themselves` ([assets_test.cpp](../../tests/assets_test.cpp)) and
`asset_servers_editor_servers_need_no_environment`
([asset_servers_editor_test.cpp](../../tests/asset_servers_editor_test.cpp)).

*Not built:* a server alone under an id its environment gives a stack (PROD's `nas1` by itself
while in `test`): open the stage in `prod`, or give the server another name there.

## 5. Resolving through a stack

`_Resolve` asks each endpoint of the stack, top first, whether it has the path. The first that does
wins. If none does, the result is empty, as for a missing local file.

**The resolved path names the stack:** `webdav://studio~7c21/chars/hero/hero.usd`. `7c21` is a short
hash of the stack's endpoints, in order. A process-wide registry maps it back, filled whenever a
context is made. Two reasons:

- **Relative references go through the whole stack again.** USD anchors a layer's relative
  references against its resolved path. Naming one server there would pin them to it, and TEST
  could not override a single texture beside a PROD layer. *Checked:* a `hero.usda` taken from TEST
  got its sibling `geo.usda` from PROD.
- **Opening works with no context bound.** Hydra loads textures on worker threads with no context,
  so the resolved path alone must say where to look. *Checked* that a resolved path opens with no
  context bound; *not checked* in a viewport.

**The id is only ever in a resolved path.** Identifiers stay logical (§3), so a referenced layer is
`webdav://studio/chars/hero.usd` to Sdf, resolved through whichever context is bound. *Checked:*

- **A context is bound whenever USD resolves an identifier:** during composition, on its worker
  threads too, and when an asset-valued attribute is read.
- **Two stages on the same root in two environments coexist.** Sdf keeps two layers with one
  identifier and different resolved paths, and each stage composes its own.
- **Keeping the id in identifiers leaks it into files.** With it, `usdcat --flatten` wrote
  `@webdav://studio~7c21/chars/tex.png@` for a relative asset path; with logical identifiers it
  writes `@webdav://studio/chars/tex.png@`.

One place still shows the id: `UsdStage::Flatten()` puts the root layer's resolved path in the
result's `doc` string. usdcc's Flatten to File rewrites it. usdcc strips the id wherever it shows a
resolved path.

| Operation | Behaviour |
|---|---|
| Resolve | The first endpoint that has the file wins, decided per file |
| Relative references | Resolved through the whole stack |
| Folder listing | The union of all endpoints, the upper one winning, each entry marked with its origin |
| Open | Downloads from the winner into the cache (§7) and returns an `ArFilesystemAsset` on that file |
| Save (phase 6, built) | Goes to the first endpoint not marked `readOnly`. Saving a layer that came from PROD writes a copy to TEST. Only if the file there is still the version it was opened at, or, when it came from another endpoint, only if there is none; otherwise it's an error saying the file changed on that server (§13.6) |
| Timestamp | Changes whenever the winner or its ETag changes, so `SdfLayer::Reload` notices a file that appears in TEST |
| Asset info | The version is the ETag; the repository path is the logical path (`webdav://studio/a.usdz`), and which endpoint delivered it is the resolver info. *Changed 2026-11-17:* the plan had the server's real URL as the repository path, but Sdf anchors the relative paths inside a package (a `.usdz`'s textures) against it, so they went to the plain HTTP resolver |

**Unreachable is not missing.** A 404 moves on to the next endpoint. A network error does not: it
tries the endpoint's mirrors, and if none answers the resolve fails with a warning naming the
endpoint. Falling through would silently hand out PROD assets while TEST is down. `optional`
endpoints are the exception.

**The origin is shown.** Wherever usdcc shows a resolved path it also says which endpoint delivered
it (§10).

**Limits of the first version:** an upper endpoint can add and replace files but not hide a lower
one's; and changing the environment of an open stage means reopening it.

### 5.1 Direct protocols

A protocol can skip names and stacks, and take the URL as the real address. Plain HTTP does
([HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md)): `https://assets.example.com/chars/hero.usd` means that
host. `CachingResolver` asks its subclass for the stack of a path; a named protocol answers from
the context, a direct one with a single endpoint made from the URL.

| | Named (`webdav://`) | Direct (`https://`) |
|---|---|---|
| The authority is | A logical name | The real host |
| Environments and overlays | Yes | No |
| Resolved path | The identifier with a stack id | The identifier |
| Context-dependent | Yes | No |
| Credentials | Per endpoint | Per host, in the configuration; anonymous by default |
| Which hosts may be contacted | The configured endpoints | An allow list ([HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md) §4) |

`webdav://` with an address in place of a name (`webdav://192.168.1.5:5000/a.usd`) is direct in
the same way ([WEBDAV_RESOLVER.md](../done/WEBDAV_RESOLVER.md) §2.1).

The cache, offline mode, progress and cancel are the same for both.

## 6. The transport

What a protocol implements. Every call gets the endpoint (URL, credential) and a cancel token, may
be called from any thread, and reports unreachable separately from missing.

```cpp
namespace usdcc::assets {

struct Entry {
    std::string name;
    bool isFolder = false;
    uint64_t size = 0;
    double modified = 0;      // seconds since the epoch
    std::string etag;         // or the nearest thing the server has
};

class Transport {
public:
    virtual ~Transport();
    virtual Result<Entry> stat(const Endpoint&, const std::string& path, Cancel&) = 0;
    // "Not supported" unless overridden: plain HTTP can't list.
    virtual Result<std::vector<Entry>> list(const Endpoint&, const std::string& folder, Cancel&);
    // Writes to `file`. With `knownEtag`, "not modified" is a result and nothing is written.
    virtual Result<Entry> fetch(const Endpoint&, const std::string& path, const std::filesystem::path& file,
                                const std::string& knownEtag, Progress&, Cancel&) = 0;
    // Phase 6: only if the file is the version `knownEtag` names (If-Match); empty means "only if
    // it doesn't exist yet" (If-None-Match: *), "*" any version. Otherwise Status::Conflict.
    virtual Result<Entry> put(const Endpoint&, const std::string& path, const std::filesystem::path& file,
                              const std::string& knownEtag, Progress&, Cancel&);
    virtual bool canPut() const;  // false unless overridden: the protocol is read-only
};

}  // namespace usdcc::assets
```

`CachingResolver` implements every `ArResolver` method from these four. A protocol's resolver
subclass only says which scheme and which transport. Only `stat` and `fetch` are required: without
`list`, resolve asks `stat` per file; without `put`, it is read-only.

**Browsing goes a page at a time** (added 2026-11-20): `listPage(endpoint, folder, from)` returns
a page and where the next starts, and is what the asset picker lists with (`listUriPage()`), so a
folder of thousands shows its first entries while the rest waits for Show More. Unless a transport
overrides it, it's the whole of `list` as one page; S3 overrides it, and doesn't support `list` at
all (S3_RESOLVER.md §5). `canList()` says whether `listPage` lists, which is what makes a protocol
browsable.

**Calls of the protocol's own** (added 2026-12-12, [ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md)
§6 and §7.1): `call(endpoint, path, operation, json, cancel)` runs a named operation with JSON in
and out, `operations()` names them, and `rights(endpoint, cancel)` says what the user may do on
that server. Each is "not supported" unless overridden, and scripts reach them through
`usdcc.assets.call()` and `rights()`.

**Revisions** (added 2026-12-12, [ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md) §4): a protocol
whose server keeps revisions registers a `Versioning` for its scheme beside its transport
(`registerVersioning()`). It reads and writes the pin in a path and lists a file's revisions;
the asset field, the menus of a path, Dependencies and the Open dialog do the rest. A resolver
written in Python registers one with `usdcc.assets.register_versioning()`.

A transport registers itself with `usdcc_assets` when its library loads. USD loads a resolver's
library lazily, so to browse a server before anything was resolved, `usdcc_assets` loads the plugin
of every resolver type whose `plugInfo.json` entry says `"usdccAssetsProtocol": true`
(`PlugRegistry::GetDataFromPluginMetaData`).

## 7. The cache

**Listings are what resolve asks for.** One listing of a folder answers "does it exist" for every
file in it, with its ETag, time and size. Composition asks about many siblings and UDIM asks about
tiles that don't exist, so a listing per folder is far fewer round trips than a request per file.
The asset picker uses the same call. A folder over a size limit (to be measured) falls back to
`stat` per file, which is also all a protocol without `list` has. Those answers, missing ones too,
are remembered the same way.

- **In a scope** (`_BeginCacheScope`/`_EndCacheScope`, which a stage open or recomposition makes),
  listings and winners are fixed, so one composition sees one consistent state.
- **Outside a scope** they are remembered for a few seconds (configurable).

**Files on disk are stored per version, named by hashes:**

```
<cache>/v2/<endpoint id>/3f/3f9a1c2e7b04d8aa@7c21aa04.usd        the bytes
<cache>/v2/<endpoint id>/3f/3f9a1c2e7b04d8aa@7c21aa04.usd.meta   path, ETag, modified time, size
```

- **`v2`:** the layout. Copies of the earlier one, named after the server's path, go at the next
  trim (only files with a record beside them).
- **The endpoint id** is a hash of its scheme, URL and credential id.
- **The path hash** (16 hex digits) is of the exact path on the server, case and all. Its first two
  digits are the folder, so none holds more than a 256th of an endpoint's files.
- **The version hash** (8 hex digits) is of the ETag, or of the modified time and size without one.
- **The extension** is the path's, when it's letters and digits; it's for people and tools that
  look at the file. USD goes by the URL.
- **The record** (`.meta`) says which path a file is, and its time is the version's last use.

Nothing of the server's path is in a name, so none of it can trip the file system:

- Linux servers tell `Hero.usd` from `hero.usd`, and Apache's and nginx's ETags come from the size
  and the time, which two copies of one file share. Windows and macOS don't tell the names apart.
- Windows drops a trailing dot (`chars./`) and refuses device names (`con`, `aux`, `nul`, `com1`).
- Windows limits a path to 260 characters. A name is the same length however long the server's
  path: about 90 characters after the cache's folder.

Offline mode (below) lists the path hash's folder and checks each record's path, so two paths with
one hash can't be mixed up there. The price: the cache can't be read in Explorer; the records say
what each file is.

A new version is a new file, never an overwrite:

- Windows can't replace a file the `.usdc` reader has memory-mapped.
- An open layer keeps the bytes it loaded until Reload.
- TEST's and PROD's versions of one path sit side by side, so switching environment downloads
  nothing twice.

- **Revalidation:** before a cached version is used, its ETag is compared with the listing's. Equal
  means no request at all; different means a conditional fetch.
- **Downloads** go to a temporary file renamed when complete. However many threads of a process
  want one version, it downloads once. Another process wanting it waits: a lock folder beside the
  file, which its holder touches every few seconds, and which is taken over when nobody has for
  half a minute (a crash).
- **Location:** `USDCC_ASSET_CACHE`, or else `asset-cache` in the user's usdcc data folder. Shared
  by every usdcc process and tool on the machine, not between machines: the locks go by file times,
  and a network share's clock isn't the machine's.
- **Size limit:** least recently used first, checked after every 64 MB downloaded. A version
  handed out in the last minute stays, as its path may not be opened yet; an open one is safe
  anyway (Windows refuses to remove it, and elsewhere its bytes stay until it's closed).
  - **Which limit:** Settings > Assets > Cache size when it's changed from its default of 20 GB;
    else the configuration's `"cacheLimitGB"`; else 20 GB. Reading the configuration again
    doesn't take back the setting's value (`DiskCache::setLimit` and `setConfigLimit`).
  - **A lower limit** makes the next download trim, however little it adds. The app also trims in
    the background once at start and a moment after the setting changes, so a smaller cache
    doesn't wait for downloads.
- **Clear Cache** (Settings > Assets, `DiskCache::clear()`): removes every version and its record,
  and parts of downloads cut off over half a minute ago. It asks first and says what it removed.
  Versions open in some process stay, as do ones handed out in the last minute; a loaded layer
  keeps its bytes, and the next resolve downloads again. Folders and download locks stay.
- **Offline mode** (`"offline": true`, or the settings page): resolve and open from the cache
  only, each path as the version of it used last. What isn't cached is missing, and nothing can be
  browsed.

## 8. HTTP and credentials

**libcurl,** with Windows' own TLS (Schannel) there and OpenSSL elsewhere. Schannel trusts the
Windows certificate store, company CAs included, with nothing to configure, and brings no second
OpenSSL into a process that already has PySide6's (§12). One handle per thread, which keeps its
connections between requests. A thread that ends leaves its handle to the next (2026-11-24): cleaned
up as the thread ended, with Windows' loader lock held, it could wait for ever for libcurl's name
lookup.
Timeouts: 5 s to connect, 60 s with no data, both configurable. Redirects only on the same host,
unless the protocol says otherwise, as plain HTTP does; credentials never follow one to another host.
Proxies come from the system or the usual environment variables. No Qt Network: resolver calls come
from any thread and from tools without an event loop. `USDCC_CURL_VERBOSE` set writes libcurl's
trace of every request to stderr, Authorization headers included: for looking at a server by hand.

libcurl signs S3 requests itself (`CURLOPT_AWS_SIGV4`), which is most of what an S3 transport
needs: the S3 plugin is built on it, not on an AWS SDK ([S3_RESOLVER.md](../done/S3_RESOLVER.md) §2).
Tried against rclone's S3 server and Garage; not yet against AWS.

**Credentials.** The configuration names a credential id. A provider turns it into a user and
password or a token. Providers are tried in order:

1. **A callback the host registers.** usdcc uses it to show a login dialog after a 401 (§10).
2. **The OS credential store:** Windows Credential Manager (target `usdcc-assets:<id>`), or the
   Linux desktop's keyring ([ASSET_SOURCES.md](ASSET_SOURCES.md) §10.5); on macOS the Keychain (§10.6).
3. **Environment variables:** `USDCC_ASSETS_<ID>_USER`, `_PASSWORD`, `_TOKEN`, for CI and tools.

A server named by its address (§5.1) has its address as its credential id: `host:port` when a
login is known under that, else `host`. A 401 says whether no login is saved under the id or the
server refused the one that is.

A user and password go as Basic authentication with the first request, a token as a bearer token.
Digest and the Windows schemes aren't built.

Secrets are never logged, never in a context's hash or debug string, never in a session. A 401 or
403 names the credential id that failed.

## 9. Threads, progress and cancel

- **Any thread.** USD resolves and opens from worker threads. Everything in `usdcc_assets` is
  thread-safe.
- **Progress.** A listener gets "download started, bytes so far, finished" for each file. usdcc
  shows it in the stage opener's progress dialog and the status bar ([PANEL_BUSY.md](../done/PANEL_BUSY.md)).
- **Files from the cache.** The listener also hears of each file opened from the cache with no
  download (`fromCache()`). The status bar counts them in the same summary as the downloads:
  "Downloading: 3 files done, 2 running (12.0 MB), 205 from the cache, Bowl.usd", and at the end
  "Downloaded 12 files (63.0 MB), 205 from the cache", or "Opened 205 files from the cache" when
  nothing was downloaded. A layer USD still holds isn't opened again, so isn't counted.
- **Cancel.** Every transport call takes a token. Cancelling a stage open stops its downloads.
- **Not on the UI thread.** See §10.

## 10. usdcc integration

Built in phase 4 (§13.4) but for what is marked *not built*.

- **A context per stage.** `StageManager::loadUsdStage()` opens every stage with
  `UsdStage::Open(path, context)` ([stage_manager.cpp](../../src/cpp/usd/src/stage_manager.cpp)): the
  environment's servers first, then whatever OpenUSD's own resolvers give the asset, so a local
  file's folder still counts. *Checked* in the spike that `UsdStage::Open(path)` alone would
  resolve the root before any context is bound. The default environment is **Settings > Assets >
  Environment**, else the configuration's; **Open Stage's options**
([WORKSPACES.md](../done/WORKSPACES.md) §8) offer the others when
  there is more than one, so two open stages can differ. Helpers in
  [asset_servers.h](../../src/cpp/usd/include/usdcc/usd/asset_servers.h).
- **Resolving outside composition.** These bind the stage's context:
  - [composition_arcs.cpp](../../src/cpp/usd/src/composition_arcs.cpp) (resolved paths of arcs)
  - [dependencies.cpp](../../src/cpp/usd/src/dependencies.cpp) (Dependencies panel)
  - [property_editors.cpp](../../src/cpp/usd/src/properties/property_editors.cpp) (the asset field's
    second line: `EditorHints::resolverContext`)
  - [usda_view.cpp](../../src/cpp/usd/src/usda_view.cpp) (following links, and a linked file)

  None of them waits for a server (below).
- **Paths as shown.** A resolved path on a server carries a stack id (§5); everything the UI shows
  goes through `displayAssetPath()`, without it. `usdcc::usd::displayPath()`
  ([asset_settings.h](../../src/cpp/usd/include/usdcc/usd/asset_settings.h)) also keeps
  `webdav://` from becoming `webdav:\\` where the panels show Windows separators: Dependencies,
  Layer Editor, USDA view, the close dialog and Open Recent.
- **Places that assume a local file.** The session's missing-file check and the session dialog
  skip a path with a scheme. The Reveal buttons were already off for a path `QFileInfo` doesn't
  find, which a server's is; Copy Path copies the server's path. The USDA view opens a server's
  texture from its copy in the cache (`usdcc::assets::localFile()`). `layer_actions.cpp` already
  left URIs alone.
- **Showing the origin.** The asset field's second line names the endpoint that delivered the
  file: `Resolved · test · webdav://studio/chars/hero/tex/albedo.png`, and in its tooltip. The
  Dependencies panel has it in State ("from test"), the Layer Editor in the layer's tooltip, the
  Composition rows and menus beside the path.
- **Panels don't wait for servers** *(built 2026-11-25)*. Planned as a helper in the panels; built
  below them, as `SdfLayer::Find()` and reading an asset attribute resolve too: under
  `usdcc::assets::NoWait` ([no_wait.h](../../src/cpp/assets/include/usdcc/assets/no_wait.h)) a thread's
  resolving gets what servers last answered to anyone in the process. What isn't known doesn't
  resolve *yet* (`NoWait::unanswered()`), is asked on up to four workers, and shows as
  "Resolving..."; `AssetAnswers::changed` then refreshes the Attributes, the asset fields,
  Dependencies, the Layer Editor, and opens a clicked USDA link. Workers have strings and the
  stack's endpoints, never prims or layers; a context of another environment has other stacks, so
  an old answer isn't one of its. Answers older than five seconds are used and asked again.
  Local paths, and offline, resolve as before. Opening a file (Show USDA, a stage) still downloads
  on the UI thread. Tests: `asset_answers_*` in `usdcc_ui_tests`, with a server that takes three
  seconds.
- **Settings > Assets** ([asset_settings.cpp](../../src/cpp/usd/src/asset_settings.cpp)): the
  default environment, Work offline, Allowed hosts for plain HTTP, the cache's size, and a
  Clear Cache button (§7). The settings dialog builds its pages from typed settings and has no
  tables, so **the servers and environments are edited in the Asset Servers editor** (§10.1),
  which an **Edit Asset Servers...** button on the page opens; the page names the file.
- **Login.** The **Logins** tab of Edit > Asset Servers (§10.2) saves a credential id's user and password, or a token,
  in Windows Credential Manager (`usdcc-assets:<id>`), which the library reads (§8). A 401 says
  in the Log which credential the server refused. *Changed from the plan:* no dialog pops up on a
  401. The library asks for credentials on whichever thread resolves, which may be one the UI
  thread is waiting for, so a question there could hang the app. The asset picker, where the user
  is browsing, offers **Log In as <credential>...** under a refused listing instead
  ([ASSET_PICKER.md](ASSET_PICKER.md) §9), and lists again once one is saved.
- **Allowed hosts.** For the same reason a stage asking for an HTTP host that isn't allowed
  doesn't get a question: the host is refused, and a toast says how to allow it.
- **Downloads** show in the status bar while they run, as one summary (files done and running, their
  size, the latest name) refreshed five times a second, however many files there are.
- **Sessions** ([SESSIONS.md](../done/SESSIONS.md)) save a stage's root on a server by its logical path,
  and its environment (`"assetEnvironment"`), and one it's to be reopened in
  (`"pendingAssetEnvironment"`). One the configuration no longer has opens in the default, with a
  toast. No secrets.
- **Opening:** **File > Open Stage from URL...** takes a typed or pasted `webdav://`, `http://` or
  `https://` path. Browsing is [ASSET_PICKER.md](ASSET_PICKER.md).
- **Renderers.** *Checked:* Storm renders a texture from a server, through the resolver on
  Hydra's own threads with no context bound: a quad textured from TEST in the test environment,
  from PROD in prod (§13.4). *Not checked:* the RTX and V-Ray plugins, and Alembic, which don't
  read through `ArAsset`. `usdcc::assets::localFile()` is there for them.
  Arnold doesn't either: its pack is patched to open the cached copy
  ([USD_PLUGINS.md](USD_PLUGINS.md) §3).
- **Python** *(built 2026-11-25):* `usdcc.assets`, in the app and in a plain python.
  `context(environment)` is the context for `Usd.Stage.Open` (`ArWrapResolverContextForPython`),
  `environments()` and `default_environment()` name them, `list(path)` and `stat(path)` ask the
  servers. They release the GIL; OpenUSD's own calls aren't ours to change (§11.1). Tests:
  `python_assets_*` in `usdcc_python_tests`. A protocol written in Python is §11.1.

### 10.1 The Asset Servers editor

*Planned 2026-11-17, built 2026-11-22* (§10.2 says how it came out). A dialog for what the configuration file (§4) holds, so nobody
has to edit its JSON by hand: the servers, the environments and their stacks, and the hosts of
plain HTTP. In the picker ([ASSET_PICKER.md](ASSET_PICKER.md)), the roots a protocol lists are the
names an environment has; this is where they're made.

**Opened from** **Edit > Asset Servers...**, a server's context menu in the picker's Places
(**Edit Servers...**), and the description on Settings > Assets. A dialog of its own: the settings
dialog builds its pages from typed values, and has no tables or buttons.

```
+--------------------------------------------------------------------------+
| Asset Servers                     C:/Users/.../usdcc/assets.json        |
+--------------------------------------------------------------------------+
| [Servers] [Environments] [Web hosts]                                     |
|                                                                          |
| Id      Protocol  URL                               Credential  Flags    |
| prod    webdav    https://dav.studio.local/assets   studio-dav  read-only|
| test    webdav    https://dav-test.studio.local/... studio-dav           |
|                                                                          |
| [+] [-]  Mirrors: [ https://dav2.studio.local/assets  ] [+] [-]          |
|          [Test] [Login...]   prod: answered in 84 ms, 12 entries         |
+--------------------------------------------------------------------------+
| Default environment: [ prod v ]                    [Save] [Cancel]       |
+--------------------------------------------------------------------------+
```

**Servers** (the configuration's `"endpoints"`): a table of id, protocol, URL, credential id,
**read-only** and **optional**, with the selected one's mirrors below it.

- **Protocol** is a dropdown of the protocols `usdcc_assets` has a transport for: the named ones
  (`webdav` and `s3`), not plain HTTP, which has no servers (§5.1).
- **Test** asks the server for its root folder's listing, on a worker thread, through the same
  transport and credentials a stage would use, and says what came back: answered (with the time
  and how many entries), not allowed (naming the credential, with **Login...** beside it), missing,
  or unreachable (and which of its URLs, mirrors included). Nothing is saved first: it tests what
  the table says.
- **Login...** opens the login form on the row's credential id.
- **Add from Server...** (*added 2026-12-13*) is for a server that holds several: an asset
  server's libraries ([ASSET_SERVER.md](ASSET_SERVER.md) §10). It asks for the protocol, the
  server's address and a credential, asks the server what it holds for that login
  (`Transport::endpointsOf()`), and adds each as a server, under the server's name for it. A
  server here already, under any id, is left as it is, and so is an id that names another: the
  line beside **Test** says what became of each. Only there with a protocol whose servers say.
- **An id that's in use** by an environment can't be removed without saying where; renaming one
  renames it in the stacks too.
- **What a path names** is a line under the table (*added 2026-11-27*, §4.1): each server's own
  path (`webdav://nas/`), the ids the default environment gives a stack of its own, and the ids
  that can't be in a path. Not shown for a source.

**Environments** (`"environments"`): the environments on the left, and the selected one's names
on the right, each with its stack of servers in order, top first.

- **Adding a name** asks for the name and its first server. Names follow §3's rule (lowercase
  letters, digits, `-`, `_`, `.`), checked as they're typed.
- **A stack is reordered by dragging** its servers: TEST over PROD is TEST dragged above PROD.
  Only servers of the name's protocol can be added, as a stack holds one protocol (§4).
- **Duplicate** makes a new environment from the selected one, which is how a test environment
  usually starts: the production one, with a test server dragged on top.
- **The default environment** (`"environment"`) is the dropdown at the bottom; Settings > Assets
  can still override it for this user.

**Web hosts** (`"http"`): the hosts of plain HTTP, each with its credential id and **insecure**,
and the allow list. The user's own Allowed hosts stay in Settings > Assets; this is the
configuration's, which tools outside usdcc read too.

**Saving:**

- **Checked first,** with `Config::parse()` on what would be written: every problem it names is
  shown at its row, and **Save** stays off until there are none.
- **Written as JSON the way the file has it,** keys in a fixed order, with any key the editor
  doesn't know kept as it was, so a newer usdcc's settings survive an older one's save.
- **Changed on disk meanwhile?** If the file changed since the dialog read it (someone else, or a
  text editor), saving asks first, offering to reload it instead.
- **Applies at once,** as `RefreshContext` does: the configuration is read again and what servers
  answered is forgotten. **Open stages keep the servers they were opened with** (their context
  holds the stacks); the dialog says how many are open in an environment that changed, and
  reopening them uses the new servers. Save Stage As goes by the new ones already, as the file it
  writes opens as a stage of its own ([ASSET_PICKER.md](ASSET_PICKER.md) §9.1).
- **No secrets** are ever in the file or the dialog's tables: a credential is an id, and its
  password lives in the system's store (§8).

**A studio's file is read-only here.** When the configuration comes from `USDCC_ASSETS_CONFIG` and
can't be written, or the user can't write it, the dialog shows it, with Test and Login working, and
says where it comes from. **Save a copy as mine** writes it to the user's own `assets.json` and
uses that from then on (the studio's variable still wins when set, so the dialog says that too).
Layering a user's file over a studio's is open question 1.

**Not in it:** the user's own Settings > Assets (environment override, offline, allowed hosts, cache
size), which stay settings; and anything about one stage, which is in Open Stage's options.

**Testing** (`tests/asset_servers_editor_test.cpp`): the model round-trips a configuration file
unchanged, unknown keys included; adding, renaming and removing a server updates the stacks or is
refused; a stack reordered by dragging is written in that order; Duplicate; each problem
`Config::parse()` names shown at its row with Save off; a file changed on disk is noticed; a
read-only one opens read-only; Test against the tests' own WebDAV server answering, refusing a
missing login (naming the credential) and unreachable; and saving reloads the library's
configuration, an open stage keeping its servers.

### 10.2 The Asset Servers editor as built

Built 2026-11-22, as §10.1 has it but for what follows.

- **Where it is.** The editing itself is Qt-free, in `usdcc_assets`:
  [config_editor.h](../../src/cpp/assets/include/usdcc/assets/config_editor.h) (`ConfigEditor`, and
  `testEndpoint()` for the Test button), with `Config::toJson()` and `Config::save()` in
  [config.h](../../src/cpp/assets/include/usdcc/assets/config.h). The dialog is
  [asset_servers_editor.cpp](../../src/cpp/usd/src/asset_servers_editor.cpp). It opens from **Edit >
  Asset Servers...**, **Edit Servers...** on a server in the picker's Places, and the **Edit Asset
  Servers...** button on Settings > Assets.
- **The file as written:** indented JSON, keys sorted (`JsObject`'s order, which is fixed). Keys this
  version doesn't know are kept at the top, in `"http"`, in each web host and in each server: a
  server's other scalar keys are its options (`region`, `bucketInHost`) and keep their JSON type
  while unchanged; objects and arrays stay as they were. Written through a temporary file beside it.
- **A protocol's fields** are those it describes (`Transport::optionFields()`,
  [ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md) §8.1), shown for its servers; every other key is
  in Other options, a key/value list. S3's are Region and Bucket in the host name. The bucket and
  its prefix are the URL itself (`s3://bucket/prefix`, `https://host/bucket/prefix`), as the
  configuration already has them, so there are no separate fields for them.
- **Ids** of servers and environments take no spaces, quotes or slashes. Environments can also be
  renamed (the default environment follows).
- **Problems** are listed under the tabs, and a server or environment a problem names is marked,
  with the problem as its tooltip. Save stays off while there are any, and while nothing changed.
- **A file that doesn't parse** opens read-only, saying why: the editor would otherwise write back
  only what it understood. It is fixed in a text editor, then **Reload**.
- **Test** tries the URL, then each mirror in turn while one is unreachable, without marking any down
  (resolving's own marks are left alone). A protocol that can't list is asked for the root's stat.
  **Login...** is off for `aws` and `aws:<profile>` credentials, which come from AWS's own files.
- **Logins** (2026-11-24, [ASSET_SOURCES.md](ASSET_SOURCES.md) phase 1) is a fourth tab: every saved
  login and every credential id the configuration names, with its user, status and uses, never a
  secret. **Add Login...**, **Change...** and **Forget...** (which asks) apply at once. Servers have
  a Login column, and the credential cells offer the known ids. It replaced the menu's Asset Server
  Login. In the form, an empty password or token keeps the saved one, and is refused for a new
  login. `knownLogins()` ([logins.h](../../src/cpp/assets/include/usdcc/assets/logins.h)) lists them;
  the store behind is replaceable (`CredentialStore`), which tests use.
- **Saving applies at once** with `reloadDefaultConfig()`, which also forgets what servers answered.
  No `ResolverChanged` notice is sent: open stages keep their stacks, so nothing of theirs resolves
  differently. The dialog says how many open stages are in an environment the save changed
  (`AssetServersDialog::setStageManager()`, set by the app).
- **Tests:** `assets_config_writes_what_it_read`, `assets_config_editor_edits_servers_and_stacks` and
  `assets_config_editor_saves_and_notices_changes` ([assets_test.cpp](../../tests/assets_test.cpp)),
  `assets_editor_test_button_asks_a_server` against the tests' WebDAV server
  ([assets_net_test.cpp](../../tests/assets_net_test.cpp)), and the dialog in
  [asset_servers_editor_test.cpp](../../tests/asset_servers_editor_test.cpp).

## 11. A protocol as a plugin

```
webdav/
  usdcc-plugin.json            "usd": ["usd"], no "native", no "python"
  usd/
    plugInfo.json
    webdavResolver.dll
```

- **Registration already happens early enough for schemas.** `plugins.scan()` in
  [setup_core.cpp](../../src/cpp/app/src/setup_core.cpp) registers every plugin's `usd/` folder with
  `PlugRegistry::RegisterPlugins()`, before the window and before any stage
  ([PLUGINS.md](../done/PLUGINS.md) §3.1). *Checked.*
- **Its `plugInfo.json` says three things** beyond its scheme: `"implementsContexts": true`,
  `"implementsScopedCaches": true` (§13.2) and `"usdccAssetsProtocol": true` (§6).
- **A resolver needs it before the first `ArGetResolver()` call,** because OpenUSD collects its URI
  resolvers once. *Checked:* a resolver in a plugin's `usd/` folder, found through `--plugin-path`,
  had its scheme registered and opened the stage given on the command line.
- **The library must match the app's OpenUSD exactly,** as any C++ plugin must. The `built_for`
  check only covers a plugin's native library today. A manifest gains an optional `usd_built_for`
  (platform, compiler, OpenUSD version), and `scan()` doesn't register a `usd/` folder that was
  built for another, saying why in View > Side Panels > Plugins.
- **Turning it off** in View > Side Panels > Plugins works like any plugin: at the next start, its folder isn't
  registered and `webdav://` paths don't resolve.
- **Outside usdcc:** `PXR_PLUGINPATH_NAME=<plugin>/usd`, with usdcc's `bin/` on the library path.
- **Not covered:** the crash marker only protects `activate()`. A resolver library that crashes
  when USD loads it isn't caught.
- **Other resolvers.** A resolver that isn't built on `usdcc_assets` still works as a `usd/`
  folder. It gets no settings page, and browsing only if its plugin registers an asset source
  itself ([ASSET_PICKER.md](ASSET_PICKER.md) §2).

### 11.1 A protocol in Python

*Moved 2026-11-30 to [PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md).* A studio's own asset system (a
database, a tracking tool's API) is easiest to reach from Python. A usdcc plugin registers, for a
scheme its manifest names, a **lookup** (which file an asset path means: a path, or a URL another
resolver handles) or a **transport** (`stat` and `fetch` in Python, behind `CachingResolver`). Python
runs only on a cache miss; reading files stays in C++.

- **The GIL doesn't deadlock OpenUSD.** *Checked* in a spike (PYTHON_RESOLVER.md §9.1): OpenUSD
  releases the GIL before it waits for its worker threads (composition, layer open and reload,
  `WorkWithScopedParallelism`), so a script calling `Usd.Stage.Open()` while a lookup runs on 32
  worker threads finishes. This section's earlier plan assumed it didn't.
- **Two rules for the C++ side:** release the GIL on the way in, and hold no lock across the Python
  call (PYTHON_RESOLVER.md §6.2). The one deadlock the spike found broke the first.
- **Network and database calls overlap,** as Python releases the GIL while it waits on a socket:
  818 HTTP calls of 20 ms each took 0.75 s.
## 12. Build and deploy

- **vcpkg:** `curl` (default features off, `ssl` on: Schannel on Windows, OpenSSL elsewhere) and
  `pugixml`, for the XML that WebDAV listings come in. New licences: curl and pugixml, both
  MIT-style; `tools/deploy.py` collects them.
- **No static linking, which the plan had.** It was to keep a second `libcrypto-3-x64.dll` out of a
  process with PySide6's. With Schannel there is no OpenSSL in libcurl on Windows at all, and making
  OpenSSL static in vcpkg would have rebuilt Qt. `libcurl.dll` and `z.dll` go beside
  `usdcc_assets.dll`, and `pugixml.dll` where the WebDAV plugin finds it (phase 4, with the deploy).
- **Worktrees:** a new vcpkg port needs a private install root until it is on master, as the
  shared install tree is reset by other checkouts.
- **CMake:** `usdcc_add_asset_protocol()` builds a resolver library into a plugin folder with its
  manifest and `plugInfo.json`, beside `usdcc_add_plugin()`
  ([UsdccPlugin.cmake](../../cmake/modules/UsdccPlugin.cmake)).
- **Deploy:** `bin/usdcc_assets.dll` with `libcurl.dll`, `z.dll` and `pugixml.dll` beside it (not
  beside a plugin: §13.4), `plugins/http/`, `plugins/webdav/`, and the headers and import library
  in `sdk`. *Done.*

## 13. Phases

| Phase | Builds | Done when |
|---|---|---|
| **0. Spike** | A dummy URI resolver in a plugin's `usd/` folder | **Done** (§13.1). It resolves a path given on the command line, and a relative reference inside a layer it delivered is anchored against the resolved path with its stack id |
| **1. `usdcc_assets`** | Configuration, environments, stacks, the context, the cache, `CachingResolver`, credentials from the environment | **Done** (§13.2). Its tests pass with a fake transport and no network: overlay order, unreachable against missing, versions side by side, one download for two threads |
| **2. HTTP, then WebDAV, read-only** | Both transports and plugins. HTTP first ([HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md)): it is the least code that puts `usdcc_assets` on a real network. Then WebDAV ([WEBDAV_RESOLVER.md](../done/WEBDAV_RESOLVER.md)) | **Done** (§13.3). `usdcat http://localhost:<port>/shot.usda` prints a shot with a relative reference, from the test server; `usdcat webdav://studio/shot.usda` prints one whose model comes from PROD and one texture from TEST |
| **3. Robustness** | Mirrors, offline mode, the size limit, `RefreshContext`, progress and cancel | **Done** (§13.3), but for one thing: offline is a switch, and a network that goes away does not turn it on. Reopening a stage makes no downloads |
| **4. usdcc** | Everything in §10 but the picker | **Done** (§13.4), with gaps marked in §10. A stage opened from WebDAV shows correct resolved paths and origins in the Attribute Editor, Dependencies panel and USDA view, renders in Storm, and comes back from a session |
| **5. Asset picker** | [ASSET_PICKER.md](ASSET_PICKER.md), with favourites and the scheme dropdown | **Done** (ASSET_PICKER.md §9), but for dragging, completion and Python. A reference to a file on the server is added by browsing to it |
| **5.1 Asset Servers editor** | §10.1 | **Done** (§10.2). A test environment is made from production in the dialog (Duplicate, a test server dragged on top), Test answers for both servers, and a stage opened in it takes a file from TEST, with no JSON edited by hand |
| **6. Writing** | `put`, `_CanWriteAssetToPath`, `_OpenAssetForWrite`, Save in the picker | **Built** (§13.6) for WebDAV and S3, with Save in the picker (ASSET_PICKER.md §9.1). Save on a layer from PROD, in the test environment, writes it to TEST; saving over a file changed meanwhile is a clear error |
| **S3** | An S3 plugin, [S3_RESOLVER.md](../done/S3_RESOLVER.md) §8 (phases S3.0 to S3.4) | **Built** (S3_RESOLVER.md §8.2), reading, but for a run against AWS itself. It needed no change to `usdcc_assets` beyond what S3 itself forces (S3_RESOLVER.md §6) |
| **Later** | More storage backends through Apache OpenDAL (§13.5): one plugin, one transport per scheme | A stage opens from a second backend (Azure Blob or SFTP, say) through the same plugin, and the deploy ships the full notice list for its Rust dependencies |
| **Later** | Lookups and transports in Python (§11.1): [PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md) §9 (phases P1 to P5) | A plugin's Python lookup answers a stage's references, and a Python transport over a folder serves a stage in the tests |

### 13.1 What the spike found

A throwaway resolver for `spike://`, 200 lines, with two folders on disk standing in for TEST and
PROD and a log of every call USD made. Run on 2026-11-16 with `usdcat --flatten` from the local
OpenUSD build, and in usdcc's Release build (offscreen, a test profile) with the plugin on
`--plugin-path`, a `spike://` stage on the command line and a script reading the result. The spike
isn't in the repository; phase 1's tests cover the same ground with the fake transport.

| Question | Result |
|---|---|
| Is a resolver in a usdcc plugin's `usd/` folder registered in time? | Yes (§11) |
| Does USD anchor relative paths against the resolved path? | Yes, with the stack id in it |
| Does the overlay work per file? | Yes: the shot from PROD, its model from TEST, the model's sublayer from PROD again |
| Should an anchored identifier keep the stack id? | **No, a change to the plan:** it leaks into flattened files. Identifiers are logical, and the id is only in resolved paths (§3, §5) |
| Is a context bound when a logical identifier is resolved? | Yes, during composition (worker threads included) and when reading asset attributes. **Not for the root layer** with `UsdStage::Open(path)`: usdcc has to pass the context (§10) |
| Can two stages use two environments at once? | Yes, on the same root file too |
| Does `ArGetResolver().Resolve()` with no context bound, as usdcc's UI does today, work? | It answers from the default environment, so those call sites must bind the stage's context (§10) |

**Not checked:** textures loaded by Hydra in a viewport, which needs a real OpenGL window; and
anything about the network, the cache or credentials, which the spike has none of.

### 13.2 Phase 1 as built

[src/cpp/assets](../../src/cpp/assets): `usdcc_assets`, a DLL linking only OpenUSD's `ar`, `plug`,
`js`, `vt`, `tf` and `arch`.

| Header | Holds |
|---|---|
| [uri.h](../../src/cpp/assets/include/usdcc/assets/uri.h) | Parsing, normalizing and anchoring asset paths (§3) |
| [config.h](../../src/cpp/assets/include/usdcc/assets/config.h) | The configuration file, with every problem in it named (§4) |
| [context.h](../../src/cpp/assets/include/usdcc/assets/context.h) | `Context`, stacks and their ids, the default configuration (§4, §5) |
| [transport.h](../../src/cpp/assets/include/usdcc/assets/transport.h) | `Transport`, `Endpoint`, `Entry`, the registry of transports by scheme (§6) |
| [lookup.h](../../src/cpp/assets/include/usdcc/assets/lookup.h) | Finding a file in a stack, listing a folder as the union of one, and what servers answered (§5, §7) |
| [disk_cache.h](../../src/cpp/assets/include/usdcc/assets/disk_cache.h) | The disk cache, a file per version (§7) |
| [credentials.h](../../src/cpp/assets/include/usdcc/assets/credentials.h) | The host's callback, then environment variables (§8) |
| [caching_resolver.h](../../src/cpp/assets/include/usdcc/assets/caching_resolver.h) | `CachingResolver`, the `ArResolver` a protocol derives from |

**Found while building it:**

- **A protocol's `plugInfo.json` must say `"implementsScopedCaches": true`.** Without it OpenUSD
  never tells a URI resolver about a cache scope, and every resolve during composition asks the
  server again. A test caught it: four files of one folder cost six listings, not two.
- **The timestamp** is the file's time in whole seconds with the winning endpoint and the version
  in the fraction, so a file that appears on TEST with PROD's time still reads as changed.
- **A transport is registered for a scheme,** not owned by a resolver. The tests' transport lives in
  the test program, where its switches are, while the resolver for `fake://` is a plugin of its own.

**Not in phase 1,** all planned for later: the HTTP client and any real protocol (phase 2), direct
protocols (§5.1, with HTTP), mirrors, offline mode, the size limit, `RefreshContext`, the
cross-process download lock (phase 3), the OS credential store, and writing. `Progress` and
`Cancel` are in the transport's calls but nothing passes real ones yet.

**Known gaps:**

- **Two threads asking about one folder at once both ask the server.** Answers are shared once
  one arrives, but the requests aren't joined, as downloads are. Fixed since (#202): a listing
  is fetched once for all threads (`assets_threads_share_one_listing_of_a_folder`).
- **Only run on Windows.** On Linux it builds (CI, GCC 13), but its tests haven't run there
  (§13.3). Since then CI's Linux and macOS jobs run them.
- **The app doesn't link it and the deploy doesn't carry it** until phase 4.

### 13.3 Phases 2 and 3 as built

| Part | Where |
|---|---|
| The HTTP client, over libcurl | [http_client.h](../../src/cpp/assets/include/usdcc/assets/http_client.h) |
| Downloads as the host sees them, cancelling, offline mode, the HTTP host list | [activity.h](../../src/cpp/assets/include/usdcc/assets/activity.h) |
| Mirrors, in `withMirrors()` | [lookup.h](../../src/cpp/assets/include/usdcc/assets/lookup.h) |
| The cache's limit, lock and "any version" lookup | [disk_cache.h](../../src/cpp/assets/include/usdcc/assets/disk_cache.h) |
| Direct protocols, through `CachingResolver::_Locate()` | [caching_resolver.h](../../src/cpp/assets/include/usdcc/assets/caching_resolver.h) |
| The HTTP protocol | [src/plugins/http](../../src/plugins/http) |
| The WebDAV protocol | [src/plugins/webdav](../../src/plugins/webdav) |
| `usdcc_add_asset_protocol()` | [UsdccPlugin.cmake](../../cmake/modules/UsdccPlugin.cmake) |

Both protocols build into `build/plugins/http` and `build/plugins/webdav`, each a usdcc plugin
with only a `usd/` folder.

**Checked by hand, with `usdcat --flatten` and no usdcc** (2026-11-17):

- **`http://`** against Python's own `http.server`: a shot, its reference and a file with a space
  in its name. The second run sent three `HEAD`s and no `GET`. With `USDCC_HTTP_ALLOW` unset the
  host was refused, by name.
- **`webdav://`** against two `rclone serve webdav` servers (rclone 1.72), PROD behind a password
  and TEST without: in the test environment the model came from TEST and its sublayer from PROD,
  in prod everything from PROD; a second run downloaded nothing; a wrong password gave "the server
  'prod' is not allowed: HTTP 401".

**Differs from the plan:**

- **TLS and linking,** as §8 and §12 now say.
- **`RefreshContext` reloads the configuration** and forgets what servers answered, then sends
  `ArNotice::ResolverChanged`. A context a stage was opened with keeps the stacks it was made
  with, so a changed environment still means reopening the stage (§5).
- **A mirror is tried when the endpoint's own URL doesn't answer,** and a URL that didn't is tried
  after the others for half a minute. An endpoint with no mirror is asked again each time.
- **The tests' servers are inside the test program** (§14), not WsgiDAV and `http.server` started
  beside it: no Python, no install, and switches for what real servers do wrong.

**Not checked, or not built:**

- **`https://`.** Every test and both checks by hand used `http://` on this machine. The TLS path
  (Schannel, certificates, a company CA) has never run. Since then `https://` ran on Windows
  (2026-11-22, [HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md)); a company CA still hasn't.
- **Other WebDAV servers:** Apache `mod_dav`, nginx, Nextcloud, WsgiDAV. Their replies differ in
  ways the parser is written for but hasn't met.
- **Linux.** Phase 1 compiles and links there, in CI. Nothing of it has run: CI's Linux build
  stops at a link error in the physics tests (`typeinfo for JPH::GroupFilter`), which is not this
  work's and has failed every build since 2026-11-16. Phases 2 and 3, where the HTTP client uses
  OpenSSL instead of Schannel, haven't been built there yet. Since then CI's Linux and macOS
  jobs build all of it and run its tests.
- **A folder too big to list** still gets listed: the fallback to `stat` per file (§7) is only
  taken for a protocol that can't list.
- **Two threads asking about one folder at once** both ask the server, as in phase 1. Fixed
  since (#202).
- **`usd_built_for`** (§11): a protocol built for another OpenUSD is registered and then fails to
  load, with OpenUSD's message.
- **Redirects on a WebDAV server** aren't followed, not even on the same host (§8).

### 13.4 Phase 4 as built

What §10 describes, in [asset_servers.h](../../src/cpp/usd/include/usdcc/usd/asset_servers.h)
(Qt-free, in `usdcc_usd`) and [asset_settings.h](../../src/cpp/usd/include/usdcc/usd/asset_settings.h)
(in `usdcc_usd_ui`), with `usdcc_usd` now linking `usdcc_assets`. Beside it:

- **The protocols load as shipped plugins.** `usdcc_add_asset_protocol()` copies each beside the
  app, where `PluginManager::shippedFolder()` looks, as the physics plugin is; the deploy ships them
  in `plugins/http` and `plugins/webdav`.
- **Their libraries go in `bin`.** OpenUSD loads a plugin's library with plain `LoadLibraryW`,
  which doesn't look beside the plugin: `pugixml.dll` there wasn't found. So `usdcc_assets.dll`,
  `libcurl.dll`, `zlib`'s `z.dll` and `pugixml.dll` sit beside every program that loads
  `usdcc_usd`, and in the deploy's `bin`. A tool outside usdcc (`usdcat`, `usdview`, a script)
  needs usdcc's `bin` on `PATH`.
- **The SDK** has `usdcc/assets` headers and `usdcc_assets.lib`, and
  `usdcc_add_asset_protocol()` builds against it.
- **Credentials** in Windows Credential Manager (`storedCredential()`, `storeCredential()`), and
  `localFile()` for a resolved path's downloaded copy, in the library.

**Checked, 2026-11-17:**

- **In the app** (Release build, offscreen, a test profile), with two `rclone serve webdav`
  servers, PROD behind a password from environment variables: a `webdav://` stage given on the
  command line opened in the test environment, the model from TEST and its sublayer from PROD; the
  Attribute Editor's asset lines read `Resolved · test · webdav://studio/chars/hero.usda` and
  `… wood grain.txt`; the Dependencies panel listed `webdav://studio/chars/geo.usda`; with
  Settings > Assets > Environment set to prod, the same root opened again with PROD's model; a
  session saved both, closed them, and loaded them back, each in its own environment.
- **The same in a deploy** (`tools/deploy.py`), run with only Windows' own folders on `PATH`.
- **Storm,** outside the app: OpenUSD's `FrameRecorder` with Storm on a textured quad on the
  servers. The texture came from TEST in the test environment and from PROD in prod, read through
  the resolver on Hydra's threads.
- **Windows Credential Manager:** store, read back, replace with a token, forget, in
  `usdcc_assets_tests` (32 tests, 225 checks).
- **Every test program** of the build passes.

**Not checked:** the app's own viewport drawing a server's texture (offscreen has no OpenGL; the
Storm check above was outside it); the login dialog, Open Stage from URL, the environment choice
in Open Stage's options, the status bar and the host toast, which were built but not clicked; `https://`;
Linux; and a 401 in the app.

### 13.5 Later: more storage backends through OpenDAL

*Not tried; written down 2026-11-18 so it isn't lost.* There are far more network and cloud stores
than we want to write transports for. **Apache OpenDAL** puts about 50 behind one API: S3 and the
S3-compatible stores (MinIO, Ceph, R2, Wasabi), GCS, Azure Blob/Data Lake/Files, HDFS, SFTP, FTP,
WebDAV, HTTP, Swift, Aliyun OSS, Tencent COS, Huawei OBS, B2, Dropbox, Google Drive, OneDrive.

- **It fits the transport (§6) almost call for call.** `stat` gives size, modified time and ETag
  (an `Entry`); `list`; `read` with `if_none_match` for `fetch`'s `knownEtag`; `write` with
  `if_match` / `if_not_exists` for `put`. Not every backend has ETags or conditional writes;
  `versionKey()` already falls back to time and size.
- **One plugin, many schemes.** It registers a transport for each scheme it is built with
  (`s3://`, `gcs://`, `azblob://`, `sftp://` …) and turns an `Endpoint` and its credential into
  OpenDAL's key/value options for that service. Names, stacks, the cache, offline mode and the
  picker work unchanged. HTTP and WebDAV stay ours: they have mirrors and addresses (§5.1).
- **S3 doesn't need it.** libcurl's SigV4 (§8) covers S3 and every S3-compatible store with
  no new dependency ([S3_RESOLVER.md](../done/S3_RESOLVER.md)). OpenDAL is for when Azure, SFTP or consumer clouds are wanted too.
- **Build.** The core is Rust: the build needs a Rust toolchain, and OpenDAL needs its own overlay
  port (it isn't in vcpkg as far as we know). We'd use its C binding or the newer C++ one, both less
  mature than the Rust API: check first that they build on Windows and expose the ETag and
  conditional options. Build only the services wanted (Cargo features); that also keeps the
  dependency tree small. TLS: no second OpenSSL in the process (§12).
- **Licence.** OpenDAL is Apache-2.0: fine to ship with usdcc's BSD-3 code, closed or open. We must
  ship its licence text and the contents of its `NOTICE`, mark any files we patch, and not use
  its trademarks to suggest endorsement.
- **Its Rust dependencies are the real work.** Every crate is linked into the one DLL, so we
  distribute dozens to a few hundred of them, depending on the services. Most are MIT, Apache-2.0,
  BSD, ISC, Zlib or Unicode and only want their notices shipped. A few have unusual licences: the TLS
  stack's (CDLA-Permissive-2.0 root certificates, `ring`'s ISC/OpenSSL-style terms), and possibly
  an MPL-2.0 crate, whose source we must point to (the upstream crate, if unchanged).
  `cargo about generate` writes the notice file for the exact build; `cargo deny check licenses`
  with an allow list fails the build when a GPL, LGPL or AGPL crate comes in. The deploy puts
  `LICENSE`, `NOTICE` and that output in `licenses/opendal/`, and inside the plugin's own package
  if it is ever shipped alone.
- **The services' own terms.** The licence covers the code, not the services. Google Drive, Dropbox
  and OneDrive need an OAuth app registered with them under their developer terms; S3, Azure, GCS
  and SFTP take the user's own keys.
- **Not chosen instead:** rclone (about 70 providers, but a Go runtime in the process and its own
  credential system; better as a mount the default resolver reads); Arrow's `arrow::fs` (only S3,
  GCS, Azure and HDFS, and all of Arrow); one vendor SDK per provider (what this is meant to avoid).

### 13.6 Phase 6 as built

*Built 2026-11-22,* for WebDAV and S3. Plain HTTP stays read-only: its endpoints are `readOnly`
and its transport has no `put`.

- **`_ResolveForNewAsset`** locates the path and returns the stack's resolved path
  (`webdav://studio~7c21/a.usda`), there or not.
- **`_CanWriteAssetToPath`** is false, with the reason, when every endpoint of the stack is
  `readOnly` (it names them), when the protocol can't write (`Transport::canPut()`), and offline.
  The old answer, "read-only in this version", is gone.
- **`_OpenAssetForWrite`** returns an `ArWritableAsset` that writes to a file of its own under
  `<cache>/writes`. Its `Close()` puts that file to the stack's first endpoint that isn't
  `readOnly`, through its mirrors. `Update` (a `.usdc` saved over itself) starts from the
  version that was opened.
- **Which version it replaces.** Beside the file each resolved path was opened as, the resolver
  remembers the endpoint and the ETag. Writing to that same endpoint sends `If-Match` with that
  ETag (`*` when it had none); writing elsewhere (a layer from PROD saved into TEST) sends
  `If-None-Match: *`. A 412, or S3's `PreconditionFailed` and 409, is `Status::Conflict`:
  `Close()` returns false, and the error says the file changed on the server, by its id, since it
  was opened. Nothing is written.
- **After a write** the new version goes into the cache as if downloaded, what the servers said
  about that path and its folders is forgotten, and the next write replaces that version.
- **HTTP:** `HttpRequest::uploadFrom` streams a file as the body, with its size sent ahead, no
  `Expect: 100-continue`, and progress counting what went up. Signed with SigV4, the body is
  `x-amz-content-sha256: UNSIGNED-PAYLOAD`.
- **WebDAV** (WEBDAV_RESOLVER.md §3): `MKCOL` for each missing folder (405 is one that's there),
  then `PUT`. A weak ETag is never sent in `If-Match`: it is compared with a `PROPFIND` first,
  and the `PUT` then says `If-Match: *`. A reply without an ETag is followed by a `PROPFIND`.
- **S3** (S3_RESOLVER.md §5): a signed `PUT /<key>` with the same conditions, its errors with
  S3's code, a 403 naming `s3:PutObject`; a `HEAD` afterwards for the new version's time.

**Checked:** `usdcc_assets_tests` ([assets_net_test.cpp](../../tests/assets_net_test.cpp),
`assets_webdav_writes`, `assets_s3_writes`, `assets_webdav_put_compares_a_weak_etag_itself` and
`assets_http_refuses_to_write`, 90 checks) against the test servers, which now take `PUT` and
`MKCOL` with the conditions: a new file and its folders; a PROD layer saved in the test
environment landing in TEST, PROD untouched and the path resolving from TEST afterwards; a second
save; a conflict both ways (changed on TEST, and made on TEST meanwhile); a read-only stack and
offline refusing, with their reasons; `SdfLayer::Save()`, `Export()` to `.usda` and
`.usdc`, and a `.usdc` saved over itself; a refused `PUT`; HTTP refusing. **Not checked:** a
real WebDAV server or S3 bucket. The picker's save mode (ASSET_PICKER.md §9.1) brings it to the
app's Save Stage As, New Layer File, Save Layer As and Flatten to File, tested offscreen in
`usdcc_ui_tests`.
## 14. Testing

- **`usdcc_assets`** ([assets_test.cpp](../../tests/assets_test.cpp), 18 tests, in a program of its
  own, `usdcc_assets_tests`, with no Qt: the protocol has to be registered before anything asks
  OpenUSD for its resolver). A fake transport over folders on disk, with switches for
  "unreachable", "slow" and "can't list", and the resolver for `fake://` as a real plugin
  ([assets_fake_protocol.cpp](../../tests/assets_fake_protocol.cpp)). Identifier normalization and
  anchoring, configuration parsing, context equality and hashing, the overlay rules of §5 through
  `UsdStage::Open`, two stages in two environments, the cache's versions, one download for many
  threads, cache scopes, and that no secret reaches a debug string.
- **The protocols and phase 3** ([assets_net_test.cpp](../../tests/assets_net_test.cpp), 13 tests in
  the same program): a small HTTP server inside the test program
  ([assets_test_server.h](../../tests/assets_test_server.h)), on 127.0.0.1 at a free port, serving a
  folder as a web server and as a WebDAV server, with switches: no ETags, no `HEAD`, a 503, a
  delay, a password, redirects. Stages through `UsdStage::Open` over both protocols, the host
  list, credentials and where they aren't sent, mirrors, offline mode, the cache's limit and lock,
  `RefreshContext`, progress and cancel. See [HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md) §7 and
  [WEBDAV_RESOLVER.md](../done/WEBDAV_RESOLVER.md) §6.
- **In usdcc:** stages through `UsdStage::Open`, textures opened with no context bound, as Hydra
  does, and the UI call sites with a slow transport, to show the UI doesn't wait.
- **CI** ([CI.md](../CI.md)): no external network.

## 15. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | One configuration file, or a studio's file with the user's on top? | Start with one. A studio sets `USDCC_ASSETS_CONFIG`; layering can come when someone needs it. Planned now: [ASSET_SOURCES.md](ASSET_SOURCES.md) |
| 2 | Should an unreachable overlay endpoint fail the resolve, or warn and carry on? | Fail, unless the endpoint is `optional` (§5) |
| 3 | Can an upper endpoint hide a lower one's file? | Not in the first version. A marker file could do it later |
| 4 | How big may a folder be before resolve stops listing it? | Measure in phase 2 against a folder of 10,000 files |
| 5 | Range requests, to read part of a large `.usdc` without downloading all of it? | Later. Whole files first: the usdc reader maps a local file |
| 6 | Which authentication? | Per protocol; see [WEBDAV_RESOLVER.md](../done/WEBDAV_RESOLVER.md) §7 |
| 7 | May a stage contact any HTTP host? | No: an allow list. A host the user opens a stage on is allowed for the session; any other refused, with a toast saying how to allow it ([HTTP_RESOLVER.md](../done/HTTP_RESOLVER.md) §4) |
| 8 | A Python transport in usdcc's interpreter, or in a process of its own? | In usdcc's: the GIL doesn't deadlock OpenUSD (checked). Its own process later, for isolation ([PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md) §11 question 6) |
| 9 | Should the Asset Servers editor write the studio's file when the user can? | Only when it's the file in use and writable. A studio that wants it locked makes it read-only; the dialog then offers a copy of the user's own (§10.1) |
| 10 | Should Test run when the dialog opens, for every server? | No: on request. A server that's down would slow the dialog's opening, as an unchecked favourite in the picker doesn't |

## 16. Not planned

- **NVIDIA Nucleus.** Dropped. It has no documented protocol, only NVIDIA's client library.
- **A neutral scheme** (`asset://studio/…`, with the protocol only in the configuration). Rejected:
  the scheme stays the protocol's. The cost is that moving a library from WebDAV to another
  protocol means rewriting the absolute URLs in its layers. Relative references are unaffected.
- **A stack mixing protocols.** Follows from the above.
- **WebDAV `LOCK`,** or any other locking between users.
