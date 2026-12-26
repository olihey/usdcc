# Python Resolver (plan)

A studio's own asset system (a database such as MongoDB or Postgres, a tracking tool's API) is
easiest to reach from Python. This plan lets a usdcc plugin answer asset paths in Python, while
everything that runs often or on many threads stays in C++: the resolver itself, the cache of
answers, the disk cache, and reading files.

**Status:** planned 2026-11-30, nothing built. The question it depended on, whether Python on
OpenUSD's worker threads deadlocks on the GIL, was answered by a spike on 2026-11-27 (§9.1): it
doesn't, with two rules for the C++ side (§6.2). It replaces the sketch that was
[REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §11.1. The caching, the servers, environments and the disk
cache are the shared library's, in [REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md); this document is what
Python adds. "Checked" means run in the spike, or read in the local OpenUSD source (26.08);
everything else is an assumption.

## 1. What it is

A resolver has two jobs, and Python can take either:

| Job | Question | Python's answer | Who reads the file |
|---|---|---|---|
| **1. Lookup** | Which file does `asset://hero/model.usd?version=latest` mean? | A path (`Z:/assets/hero/v012/model.usd`) or a URL another resolver handles (`webdav://studio/hero/v012/model.usd`) | That path's own resolver: the file system, or a protocol of [REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) |
| **2. Transport** | Does this file exist, which version is it, and what are its bytes? | `stat()` and `fetch()`, as a C++ transport ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §6) | usdcc, from its disk cache, after `fetch()` wrote the file there |

- **Job 1 is what most studios need.** The database knows where a published file is; the file sits
  on a share or a server usdcc can already open. Python answers one small question, once per asset.
- **Job 2 is for files only the studio's system can deliver:** MongoDB's GridFS, a vendor's storage
  SDK, an API with its own login. It is §11.1's plan, moved here (§4).
- **Python is never an `ArResolver`.** OpenUSD calls a C++ resolver; it calls Python only when its
  cache doesn't know the answer. Reading a file (`ArAsset::Read`), called most often and from many
  threads at once, never runs Python.
- **Compared with [VFX-UsdAssetResolver](https://github.com/LucaScheller/VFX-UsdAssetResolver):**
  its `PythonResolver` calls Python for every resolver call with no cache; its `CachedResolver`
  has the shape of job 1, but holds one global lock across the Python call and keeps the GIL
  while waiting for it, which the spike showed deadlocks and makes slow lookups take turns (§9.1).

## 2. Decisions

- **A plugin's Python registers a scheme's lookup or transport;** usdcc's C++ resolver does the
  rest. No C++ in the studio's plugin, so nothing to build against the exact OpenUSD.
- **The scheme is the plugin's.** `asset://`, `tracker://`, whatever the studio writes in its
  layers, declared in the plugin's manifest (§5). This isn't the neutral scheme
  [REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §16 rejected: that was one scheme standing for every
  protocol; here the scheme means the plugin's lookup.
- **The resolved path of a lookup is its answer** (§3.3), so the file is opened, cached and
  anchored by the resolver that owns the answer.
- **In usdcc's interpreter first,** on the thread that resolves (§6). A separate Python process is
  the later option for isolation (§9, phase P5).
- **No lock held across a Python call, and the GIL released on the way in.** The two rules the
  spike found (§6.2).

## 3. Job 1: lookups

### 3.1 The Python side

```python
import usdcc.assets

def lookup(path, environment):
    """'asset://hero/model.usd?version=latest' -> where the file is, or None."""
    ...

usdcc.assets.register_lookup("asset", lookup, keep=60)
```

- **`path`** is the identifier, normalized (§3.5). **`environment`** is the stage's asset
  environment ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §4), empty when there is none: TEST and PROD
  can answer differently.
- **`keep`** is how many seconds an answer is used without asking again, outside a stage open
  (§3.4). Default 60.
- **Any callable,** a function or an object with `__call__`. Called from any thread, so it must be
  thread-safe (§6.3).
- **Registered in the plugin's `activate()`,** and taken back by its `deactivate()` or a reload
  ([PLUGIN_DEV.md](../done/PLUGIN_DEV.md)).

### 3.2 What an answer is

| Python returns or raises | Means | Remembered |
|---|---|---|
| A path: `"Z:/assets/hero/v012/model.usd"` | The file is there | For `keep` seconds |
| A URL with another resolver's scheme: `"webdav://studio/hero/v012/model.usd"`, `"https://…"` | That resolver has it; it's resolved through it, with the stage's context | For `keep` seconds |
| `None` | No such asset: the reference is missing, as a missing local file is | For `keep` seconds |
| An exception | The asset system couldn't be asked: the resolve fails with a warning naming the scheme and the exception, and the traceback goes to the Log | A few seconds (§3.4) |
| A URL of its own scheme, or anything not a string | An error, as an exception is | A few seconds |

Unreachable isn't missing, as for servers ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §5): a tracker
that's down must not look like an asset that was deleted.

### 3.3 The resolved path is the answer

`_Resolve("asset://hero/model.usd?version=latest")` returns the answer's own resolved path:
`Z:/assets/hero/v012/model.usd`, or for a URL, what its resolver's `Resolve()` returns
(`webdav://studio~7c21/hero/v012/model.usd`).

- **Opening goes to the answer's resolver.** *Checked in OpenUSD's source:* the dispatching
  resolver picks the resolver for `OpenAsset`, `GetModificationTimestamp` and writes by the
  *resolved* path's scheme (`ar/resolver.cpp`, `_GetResolver(resolvedPath)`). So the lookup's
  resolver never opens a file, and the disk cache, offline mode, mirrors and logins of a server's
  answer are its protocol's, unchanged.
- **Relative references anchor against the real file.** USD anchors a layer's relative paths
  against its resolved path, so `./textures/albedo.png` in `model.usd` is the file beside it on the
  share, or on the server through its stack. That's where a published asset's textures are.
- **The file format comes from the answer.** *Checked in source:* Sdf finds a layer's format from
  its resolved path when there is one (`SdfLayer::_ComputeInfoToFindOrOpenLayer`), so an asset path
  without an extension still opens. Tools that look only at the identifier don't (§3.5).
- **What's saved stays the asset path.** The layer that references `asset://hero/model.usd` keeps
  that text; only the answer changes when a new version is published.
- **Writing** goes to the answer's resolver too, so saving a looked-up layer writes the published
  file, if that resolver can write. Whether that's wanted is §11 question 4.

### 3.4 Remembering answers

The C++ resolver keeps answers in memory, keyed by the environment and the identifier.

- **In a cache scope** (a stage open, a recomposition: `_BeginCacheScope`), an answer is fixed, so
  one composition sees one state, as listings are ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §7).
- **Outside one,** it's used for `keep` seconds, then asked again on the next resolve.
- **One question per path at a time.** Two threads missing the same path make one Python call; the
  second waits for it. The wait is per path, never a lock around all lookups (§6.2).
- **Answers given on the way** (`usdcc.assets.remember(path, answer, environment)`): a lookup that
  fetched a whole shot's assets from the database in one query hands over the rest, so they cost
  no further calls. OpenUSD asks one path at a time; this is how one round trip answers many.
- **A failure is remembered briefly:** the path for 5 seconds, and after a timeout the whole scheme
  for 5 seconds, failing at once with the same message. Without that, a tracker that's down
  makes each of a stage's hundreds of resolves wait for its own timeout (§9.1: 818 Python calls
  for a 401-prim stage).
- **Forgotten** by `RefreshContext`, by `usdcc.assets.forget(scheme)` from the plugin, and when
  the plugin is reloaded. That name is taken since this was written: `usdcc.assets.forget(paths,
  environment=None)` forgets what servers answered about paths
  ([ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md) §7.1), so P2 needs another name or argument. usdcc's Reload doesn't call `RefreshContext` today; P1 makes it, so
  `version=latest` is asked again on Reload.
- **Not on disk.** Answers can change at any time, and a lookup costs one query. Offline mode
  without the database is §11 question 2.

### 3.5 Identifiers and extensions

- **`_CreateIdentifier`** keeps an absolute asset path as it is but for the scheme, lowercased;
  the rest is the plugin's own syntax. A relative path anchored against an `asset://` path is
  joined to its path part, the query dropped: `./model.usd` beside `asset://hero/a.usd?version=3`
  is `asset://hero/model.usd`. Rare: relative paths inside a looked-up file anchor against the
  answer (§3.3), not the asset path.
- **An asset path should end in its file's extension** (`asset://hero/model.usd`), before any
  query. Sdf finds the format from the answer anyway (§3.3), but the asset picker's filters,
  `UsdStage::IsSupportedFile`, dependency scans and "is this a layer or a texture" checks look at
  the identifier. `_GetExtension` of a path without one looks the path up and takes the answer's:
  a Python call on a miss.

## 4. Job 2: a transport in Python

From [REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §11.1, unchanged but for the GIL, which the spike
settled.

```python
class TrackerStorage:
    def stat(self, endpoint, path, cancel): ...            # Entry, or None when missing
    def fetch(self, endpoint, path, into, known_etag, progress, cancel): ...   # writes `into`
    def list(self, endpoint, folder, cancel): ...           # optional: makes it browsable
    def put(self, endpoint, path, source, known_etag, progress, cancel): ...   # optional: writable

usdcc.assets.register_transport("tracker", TrackerStorage())
```

- **The scheme is a protocol like WebDAV's.** `tracker://store/8f3a/model.usd`: `store` is a name
  from the configuration, with endpoints, environments and TEST over PROD
  ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §4), resolved by `CachingResolver`. Each endpoint's
  `url` and `options` are passed to Python.
- **Python fills the disk cache.** `fetch()` writes the whole file to the path it's given; usdcc
  renames it into the cache, and opens it from there. Downloading once per version, revalidating
  by the version `stat()` returned, and sharing a download between threads and processes are
  `usdcc_assets`' ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §7).
- **The version is the script's job.** `stat()` must return what tells versions apart (a checksum,
  a version number), or the cache serves stale files or downloads again.
- **Logins are the script's.** `usdcc.assets` gives out no password or token
  ([assets.py](../../src/python/usdcc/assets.py)), so the endpoint's `credential` id is passed as a
  name only. §11 question 3.
- **Cancel and progress** are objects with `cancelled()` and `advanced(done, total)`. A transport
  that never checks `cancelled()` still works, but cancelling a stage open waits for its fetch.
- **`stat` returns an `Entry`** with what it knows (size, time, version), its name and origin left
  out. **`None` means missing; raising means unreachable,** as for lookups.
- **A lookup and a transport combine:** a lookup answers `tracker://store/<id>/model.usd` for files
  that are only in the tracker, and a share's path for the rest.

## 5. Schemes, plugins and startup

OpenUSD collects its URI resolvers once, at the first `ArGetResolver()`, from `plugInfo.json`
files: a scheme must be registered before then, by a C++ type ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md)
§11). Python starts later. So:

- **The manifest names the schemes:**

  ```json
  "python": { "module": "studio_assets", "requires": ["pymongo>=4"] },
  "assets": { "lookups": ["asset"], "transports": ["tracker"] }
  ```

- **One resolver library for every scripted scheme,** shipped by usdcc
  (`plugins/scripted_assets/usd/`, type `UsdccScriptedResolver`). It hands each call to its
  scheme's part: the lookup cache (§3) or a `CachingResolver` (§4).
- **Its `plugInfo.json` is written at startup.** `PluginManager::scan()` collects the schemes of
  every enabled plugin, writes a `plugInfo.json` listing them for that one type into the profile's
  data folder, and registers it with the `usd/` folders, before any stage. *Checked in source:*
  one resolver type may list several schemes and gets one instance for all of them
  (`_InitializeURIResolvers`); an absolute `LibraryPath` is taken as it is (`plug/info.cpp`), so the
  file can point at the app's library from anywhere. A scheme another resolver already has is
  refused by OpenUSD with a warning; the manifest check says so first, naming both.
- **Enabling or disabling such a plugin takes effect at the next start,** as for any plugin's
  `usd/` folder ([PLUGINS.md](../done/PLUGINS.md) §3.4). Reloading its Python registers its lookup again.
- **Until its plugin is activated, a scheme answers "not ready"** (unreachable, with the plugin's
  name), not missing.
- **The stage on the command line waits for activation** when its path uses a scripted scheme.
  Today it opens before plugins are activated ([PLUGINS.md](../done/PLUGINS.md) §3.3, `main.cpp`), and
  waiting on the main thread for Python that runs on the main thread would never end. Sessions
  already load after activation.
- **Outside usdcc** (`usdcat`, a farm's plain Python, `usdcc_node render`): §11 question 1.

## 6. Threads and the GIL

### 6.1 What happens

OpenUSD resolves on its worker threads (TBB) during composition, and on Hydra's threads for
textures. On a cache miss, that thread takes the GIL and calls Python. *Checked (§9.1):* Python
ran on 32 worker threads during one stage open.

- **No deadlock from OpenUSD's own waits.** A script that calls `Usd.Stage.Open()` holds the GIL,
  and composition then waits for worker threads that need it. OpenUSD releases the GIL before such
  waits: `TF_PY_ALLOW_THREADS_IN_SCOPE` in `PcpCache`, `SdfLayer`'s open, find and reload,
  `UsdStage`'s composition and destruction, plugin loading, Hydra's render index and
  `UsdImagingGLEngine`, and `WorkWithScopedParallelism` by default. *Checked in source, and run:*
  open, load, reload, find-or-open, flatten, export, adding references, dependency scans, asset
  attributes, and four Python threads opening stages at once, all from plain Python.
- **Network and database calls overlap.** Python releases the GIL while it waits on a socket, so
  32 threads each have a query in flight. *Checked:* 818 HTTP calls of 20 ms each took 0.75 s;
  one after another they'd take 16 s. Database drivers (`pymongo`, `psycopg`) release it the same
  way by their documentation; not run here.
- **Python's own work takes turns.** Parsing a big answer, or a script spinning in the console,
  holds the GIL. *Checked:* a pure-Python loop on another thread made a stage open take 1.27 s
  instead of 0.17 s. Slower, not stuck.

### 6.2 Rules for the C++ side

1. **Release the GIL on the way in** (`TF_PY_ALLOW_THREADS_IN_SCOPE`), before any lock or wait of
   the resolver's own. A Python thread calling `Ar.GetResolver().Resolve()` holds the GIL; if it
   then waits for a lock held by a thread that's inside Python, both wait for ever. *Checked:* that
   is the one deadlock the spike found, and releasing on entry ended it.
2. **Never hold a lock across the Python call.** Waits are per path (§3.4). *Checked:* with one
   lock around the call, slow lookups took turns: 818 calls of 5 ms took 4.5 s instead of 0.25 s,
   and of 20 ms over HTTP, 17 s instead of 0.75 s.
3. **Check the interpreter is alive before taking the GIL** (`Py_IsInitialized`, and not
   finalizing): stages can be destroyed during Python's shutdown or after it. The call then fails
   as unreachable.
4. **Catch everything.** A Python exception becomes an error result with its traceback logged
   through `usdcc.log`; no C++ exception may leave a call made on a TBB task, as that ends the
   process.

### 6.3 Rules for the script

Written in the plugin documentation, with the example (§8):

- **One client or pool for all threads, made once:** a `requests.Session` with a pool of about 32,
  a `pymongo.MongoClient` (already a thread-safe pool), a `psycopg_pool.ConnectionPool`. Not one
  per thread: Python's thread state on OpenUSD's threads lasts one call, so `threading.local`
  doesn't keep anything. *Checked:* a connection kept in `threading.local` was made again for 781
  of 818 calls; a shared pool needed 32.
- **A timeout on every call.** C++ can't interrupt a Python call; a server that never answers
  holds that resolve, and the stage open, for ever. `requests` has no timeout by default.
- **No locks of its own around the query,** for the reason of §6.2 rule 2.
- **Don't open USD content of the plugin's own scheme inside a lookup.** It resolves through the
  lookup again, and a path waiting for its own answer never gets it. Other USD calls are safe
  (*checked:* `Usd.Stage.Open` and `Sdf.Layer.FindOrOpen` on plain files inside a lookup).
- **Certificates:** `requests` uses its own certificate bundle, not Windows' store, so a company
  CA fails unless the plugin requires `truststore` and calls `truststore.inject_into_ssl()`.
- **A server's limits:** 32 requests at once can trip a rate limit. `register_lookup()` takes
  `max_calls` to cap how many run at once (default: no cap).

## 7. What the user sees

- **A failed lookup** is a warning in the Log naming the scheme, the asset path and the exception,
  with the traceback under `python.exception`, and the stage's reference shows as unresolved, as a
  server that's down does ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §10).
- **Where a path comes from:** wherever usdcc shows a resolved path (Attribute Editor, Dependencies
  panel, USDA view), a looked-up one shows the asset path and its answer, and for a server's answer,
  the endpoint too.
- **View > Side Panels > Plugins** lists a plugin's schemes, and says when one was refused (taken
  by another resolver) or isn't ready.

## 8. Example

A plugin for a tracker with a REST API. Job 1 answers a share's path, or for files only the
tracker holds, a `tracker://` URL that job 2 downloads. The API names are this plan's; the tracker
is invented.

```python
"""studio_assets: assets from the studio's tracker.

    asset://hero/model.usd?version=latest      what artists write in USD files
"""
import os
import requests
import usdcc.assets

API = "https://tracker.studio.local/api"
TIMEOUT = (5, 60)  # seconds: to connect, and between two pieces of data

# One session for all threads, made once. OpenUSD asks from about 32 threads at a time.
session = requests.Session()
session.headers["Authorization"] = "Bearer " + os.environ["TRACKER_TOKEN"]
session.mount("https://", requests.adapters.HTTPAdapter(pool_maxsize=32))


# ---- Job 1: which file does an asset path mean? -------------------------------------------

def lookup(asset_path, environment):
    """'asset://hero/model.usd?version=latest' -> where the file is. Called on a cache miss only."""
    path, _, query = asset_path.removeprefix("asset://").partition("?")
    name = path.split("/")[0]
    version = query.removeprefix("version=") or "latest"

    answer = session.get(f"{API}/assets/{name}/versions/{version}",
                         params={"environment": environment}, timeout=TIMEOUT)
    if answer.status_code == 404:
        return None                      # no such asset: the reference is missing
    answer.raise_for_status()            # anything else: the tracker is unreachable
    info = answer.json()

    if info.get("path"):                 # the file is on a share: usdcc opens it itself
        return info["path"]              # "Z:/assets/hero/v012/model.usd"
    return f"tracker://store/{info['file_id']}/{path}"   # only the tracker has it: job 2


# ---- Job 2: the bytes of a file only the tracker can deliver ------------------------------

class TrackerStorage:
    def stat(self, endpoint, path, cancel):
        """Does the file exist, and which version is it? `path` is '/8f3a/hero/model.usd'."""
        file_id = path.split("/")[1]
        answer = session.get(f"{API}/files/{file_id}", timeout=TIMEOUT)
        if answer.status_code == 404:
            return None
        answer.raise_for_status()
        info = answer.json()
        return usdcc.assets.Entry(size=info["size"], modified=info["modified"], etag=info["checksum"])

    def fetch(self, endpoint, path, into, known_etag, progress, cancel):
        """Write the file to `into`. Called once per version; after that the cache has it."""
        file_id = path.split("/")[1]
        with session.get(f"{API}/files/{file_id}/content", stream=True, timeout=TIMEOUT) as answer:
            answer.raise_for_status()
            total = int(answer.headers.get("Content-Length", 0))
            done = 0
            with open(into, "wb") as out:
                for chunk in answer.iter_content(1 << 20):   # 1 MB at a time
                    if cancel.cancelled():                   # the user cancelled the stage open
                        return None
                    out.write(chunk)
                    done += len(chunk)
                    progress.advanced(done, total)
        return self.stat(endpoint, path, cancel)


def activate(plugin):
    usdcc.assets.register_lookup("asset", lookup, keep=60)       # job 1
    usdcc.assets.register_transport("tracker", TrackerStorage())  # job 2
```

When a stage references `@asset://hero/model.usd?version=latest@`:

1. OpenUSD asks `UsdccScriptedResolver` to resolve it, on a worker thread.
2. The answer isn't remembered, so it releases the GIL, takes it again for the call, and calls
   `lookup()`. Python asks the tracker and returns a path or a `tracker://` URL.
3. A path on a share: that's the resolved path. OpenUSD opens it through the file system, and
   relative textures in it are found beside it.
4. A `tracker://` URL: resolved through the `tracker` transport. `stat()` says which version; if
   the disk cache has it, nothing is downloaded, else `fetch()` writes it there. OpenUSD opens it
   from the cache.
5. Every other reference to the same asset in this stage open is answered from memory, without
   Python, and for 60 seconds after.

## 9. Phases

| Phase | Builds | Done when |
|---|---|---|
| **P0. Spike** | A throwaway resolver calling Python from OpenUSD's threads | **Done** (§9.1). No deadlock from OpenUSD's waits; the one found is fixed by §6.2 rule 1 |
| **P1. Lookups** | §3, §5 and §6: `UsdccScriptedResolver`, the lookup cache, `register_lookup()`, the manifest's schemes, the generated `plugInfo.json`, the command-line stage waiting | A test plugin's lookup over a folder answers a stage's references; relative textures open beside the answer; a raising lookup fails the resolve with its traceback in the Log; a lookup reaching a `webdav://` answer goes through the test server; `version=latest` changes after Reload |
| **P2. Answers given on the way** | `remember()`, `forget()`, `max_calls`, failures remembered per scheme | One Python call for a shot whose 50 assets one query answered; a lookup that times out fails the rest of the stage open at once |
| **P3. Transports** | §4: `PythonTransport`, `register_transport()` | A Python transport over a folder serves a stage in the tests, TEST over PROD; a cancelled open stops its fetch |
| **P4. In usdcc** | §7, the plugin documentation with §6.3's rules and §8's example | A plugin's scheme shows in View > Side Panels > Plugins; a looked-up path shows its answer in the Attribute Editor |
| **Later, P5. Its own process** | The plugin's Python in a process of its own, over a pipe | A crashing lookup doesn't end usdcc; lookups run in parallel with a script holding the GIL |

### 9.1 What the spike found

A throwaway resolver for `spike:` paths that calls a Python function for every resolve and open,
with switches for remembering answers in C++, a lock across the call, and releasing the GIL on
entry. Driven from plain `python.exe` 3.13.12 with the local OpenUSD (26.08, oneTBB), so the
calling thread always held the GIL: the worst case. A root layer with 8 sublayers and 200
references, each with a payload and an asset attribute, 818 resolver calls per open. Each run in
its own process, killed after 40 s. Not run in usdcc itself, nor with a viewport. Run 2026-11-27.

| From Python | Result |
|---|---|
| `Usd.Stage.Open`, `stage.Load()`, `stage.Reload()` with `Sdf.Layer.ReloadLayers`, `Flatten`, `ExportToString`, adding references in a change block, `UsdUtils.ComputeAllDependencies`, asset attributes' `Get()`, `Sdf.Layer.FindOrOpen` | No hang, with and without a lock around the call; Python ran on 32 worker threads |
| Four Python threads each opening a stage | No hang |
| A pure-Python loop on another thread during an open | No hang: 1.27 s instead of 0.17 s |
| A lookup opening USD content (plain files) inside the call | No hang |
| A lock across the Python call, a second Python thread resolving while the first is inside Python | **Deadlock**: the second holds the GIL and waits for the lock, the first holds the lock and waits for the GIL |
| The same, with the GIL released on entry | No hang |

Cost and overlap, 4,001 prims and 8,018 resolver calls per open: 0.74 to 0.78 s with a Python
call each, 0.76 to 0.88 s with none, so a cheap lookup costs nothing measurable.

| 818 lookups that each wait | Time |
|---|---|
| 5 ms each (`time.sleep`) | 0.25 s |
| 5 ms each, one lock across the call | 4.5 s |
| 20 ms HTTP each (`http.client`, a local server), a new connection per call | 0.96 s |
| The same, the connection kept in `threading.local` | 0.97 s (781 connections) |
| The same, one shared pool | 0.75 s (32 connections) |
| The same pool, one lock across the call | 17.1 s |
| Reload with 2,245 resolver calls, answers remembered in C++ | 2.1 s (818 Python calls) |
| The same, nothing remembered | 31.9 s |

`requests` itself wasn't installed, so `http.client`, which it and `urllib3` sit on, stood in.

## 10. Testing

- **In `usdcc_python_tests`**, as `usdcc.assets`' tests are
  ([assets_python_test.cpp](../../tests/assets_python_test.cpp)): a test plugin whose lookup answers
  from a folder, with switches for slow, raising, missing and answering a `fake://` URL; stages
  through `Usd.Stage.Open` from Python and from C++; Reload picking up a changed answer; the
  deadlock case of §9.1 (two Python threads, one inside a lookup) finishing.
- **A Python transport** over a folder, through the tests' `fake://` configuration, TEST over
  PROD, with cancel and progress.
- **The startup order:** a command-line stage with a scripted scheme opens once its plugin is
  active, in the app (offscreen, a test profile).
- **The cost** of §9.1 as a benchmark run by hand, not in CI: timings on CI runners vary too much.

## 11. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | Should scripted schemes work outside usdcc (`usdcat`, a farm's plain Python, `usdcc_node render`)? | Yes for `usdcc_node` and a plain Python that imports the plugin's module, which can register the lookup; the generated `plugInfo.json` has to be on `PXR_PLUGINPATH_NAME`. Not for C++ tools without Python. Decide in P4 |
| 2 | Offline: should answers be saved, so a stage opens without the database? | Not at first. Answers change, and the disk cache already covers a transport's files. Later, last answers per profile, used only in offline mode |
| 3 | Should a transport get usdcc's saved logins? | Not at first: `usdcc.assets` gives out no secret. The script uses its own (an environment variable, `keyring`) |
| 4 | Should saving a looked-up layer write the published file? | No by default: a lookup's answers are read-only unless `register_lookup(..., writable=True)`. Writing to a published version is rarely right |
| 5 | Two asset paths with one answer (`version=latest` and `version=12`): one layer or two? | One: Sdf finds a layer by its resolved path too. To check in P1, and that the layer's identifier is then whichever opened first |
| 6 | In usdcc's interpreter, or a process of its own? | usdcc's (§2). Its own process (P5) when a studio's lookup must not be able to take the app down, or when lookups must run while scripts hold the GIL for long |

## 12. Not planned

- **An `ArResolver` written in Python.** Every resolver call through Python, with no cache in C++:
  the slow and fragile shape (§1).
- **Python 3.13's free-threaded build.** OpenUSD's Python modules, pybind11 extensions and PySide
  don't support it.
- **Sub-interpreters with their own GIL.** The same: `pxr` can't be imported into one.
- **Reading part of a file in Python.** `fetch()` writes whole files; the disk cache then serves
  reads in C++.
