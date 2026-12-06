# Asset Server (plan)

A small server for the libraries of [ASSET_BROWSER.md](ASSET_BROWSER.md): assets read and written
over an API, metadata edited through it, revisions, a feed of changes, tasks that run when
something changes, and assets that are made on request from other data. One command on a machine
in the studio, serving one folder. Later the same server on a cloud's storage.

**Status:** planned 2026-12-06. Nothing is built. "Checked" below means read in this repository;
"checked online" means read on the live page on 2026-12-06 (§18); everything else is an assumption
until it's tried. §16 lists what isn't decided; where the text describes one of those, it's the
recommendation.

## 1. Decisions

- **A server of our own, in Python,** not an adopted one and not in Go (§17 says why).
- **In this repository, as its own package** beside `src/usdcc_peers`, importing nothing from the
  rest of the repository, and not part of the Peers package (§14).
- **The library folder stays the truth.** The server serves the layout of
  [ASSET_BROWSER.md](ASSET_BROWSER.md) §8.2: plain files, and `.asset_info` beside them. Stop the
  server and the folder is still a library, readable from a share.
- **The small server in the studio is the reference** (§4). Every feature works there first. A
  cloud backend comes late (§13), may lack something, and never shapes the API.
- **usdcc talks only to the server's API** (§5). "Get this file" answers with the bytes, or with a
  redirect to where they are. In a cloud that's a presigned URL: an artist's machine never holds
  the cloud's credentials.
- **Three small interfaces behind the API: files, index, queue** (§3). The studio's versions are a
  folder, one SQLite file, and the process itself.
- **Every change is known to the server:** made through it, or seen by a watcher when someone
  wrote to the folder around it (§8).
- **Standard pieces where there are any** (§5): HTTP's own rules for ranges, ETags and conditions,
  JSON Merge Patch, server-sent events, CloudEvents' fields, Standard Webhooks' signatures.

## 2. What exists today

All checked.

- **usdcc reads and writes servers already** ([REMOTE_ASSETS.md](REMOTE_ASSETS.md)): `http`,
  `webdav` and `s3` protocols, each a plugin on one interface
  ([transport.h](../src/cpp/assets/include/usdcc/assets/transport.h)): `stat`, `list` and
  `listPage`, `fetch` with a known ETag, `put` with a known ETag. A new protocol is a plugin, with
  no change to the app.
- **What a protocol gets for nothing:** logical names and environments, a stack of servers, the
  disk cache, offline mode, the Open dialog's browsing and its save mode, logins in the OS's
  store.
- **The disk cache keeps every version of a file side by side,** keyed by its ETag
  ([disk_cache.h](../src/cpp/assets/include/usdcc/assets/disk_cache.h)), with a size limit and
  the last-used version for offline mode.
- **A save is conditional:** `If-Match` with the ETag the file was opened at, and a conflict is
  reported, never merged.
- **What the client doesn't have:**
  - No way to name a version in an asset path, and no S3 `versionId`.
  - No delete, move or rename, and no metadata calls. An entry is a name, a size, a time and an
    ETag.
  - No notice of a change on a server: a change is seen at the next resolve or Reload.
  - No conditional fetch: the resolver passes no ETag
    ([caching_resolver.cpp](../src/cpp/assets/src/caching_resolver.cpp)).
  - No certificate authority of a studio's own: nothing in
    [http_client.cpp](../src/cpp/assets/src/http_client.cpp) sets one, so a self-signed server
    is unreachable.
  - No single sign-on ([ACCOUNTS.md](ACCOUNTS.md), planned).
- **A Python server is already shipped from here:** `src/usdcc_peers`, with its own
  `pyproject.toml` and Dockerfile, a wheel built by CI with every release
  ([RELEASE.md](RELEASE.md)), and a hub with an HTTP side (`POST /notify`, `POST /state`).
- **`usdcc_node`** ([RENDER_NODE.md](RENDER_NODE.md)) renders without the app: `render`,
  `renderers`, `validate`, `serve`, `queue`. No command renders a thumbnail or converts a mesh.
  Storm needs an OpenGL context, which a Linux machine with no display and a Windows service don't
  have; CPU renderers work anywhere.
- **Lookups and transports written in Python** ([PYTHON_RESOLVER.md](PYTHON_RESOLVER.md)) are
  planned, not built. A transport there is `stat`, `fetch`, and optionally `list` and `put`.
- **`usdcc://` is taken** by Peers' invite links ([PEERS.md](PEERS.md) §5.3).

## 3. The shape

```
 usdcc ----+
 sync -----+--> API --+--> files   a folder            | a bucket
 scripts --+          +--> index   one SQLite file     | a table service
                      +--> queue   the process itself  | a queue service
 workers <-- jobs ----+
 hooks, webhooks <-- events
```

| Interface | Holds | In the studio | In a cloud (§13) |
|---|---|---|---|
| **Files** | The library as [ASSET_BROWSER.md](ASSET_BROWSER.md) §8.2 lays it out, and the store of older revisions (§6) | The folder | A bucket |
| **Index** | What's in the library, for search and listings; the log of changes; logins | One SQLite file on the server's own disk | A table service |
| **Queue** | Jobs waiting for a worker | In the process, kept in the SQLite file | A queue service |

- **The index is derived.** Deleted, it's built again from the folder. It's on the server's disk,
  never on the share: SQLite's locking isn't reliable there
  ([ASSET_BROWSER.md](ASSET_BROWSER.md) §8.4).
- **Only the log of changes and the logins aren't derived.** A lost log makes every client ask
  for everything once (§7).

## 4. The server in the studio

```
usdcc-assetserver serve /srv/library --port 8443 --state /var/lib/assetserver
```

- **One process, one folder.** No database server, no message broker, no account anywhere.
- **`--state`** holds the SQLite file and what's being uploaded. Everything else is in the
  folder, so a backup of the folder is a backup of the library with its revisions.
- **The folder may be shared over SMB as well.** A watcher sees what's written there, and a full
  scan at start and on request catches what the watcher missed.
- **Useful with no worker at all:** usdcc renders the thumbnail when an artist saves to a library
  ([ASSET_BROWSER.md](ASSET_BROWSER.md) §8.3). A worker (§8.4) is for what arrives another way.
- **A task can be a script on the same machine** (§8.3).
- **Logins** are a file of users and tokens (§12).
- **HTTPS** with a certificate the studio gives it, or plain HTTP behind the studio's own proxy.
  The client needs to accept a studio's certificate authority (§10).
- **Several libraries:** one server, a folder each, each with a name.

## 5. The API

JSON over HTTPS, under `/api/v1`. The paths below are a sketch that phase 1 fixes.

| Call | What |
|---|---|
| `GET /api/v1` | The server's name, version, libraries, and what it can do (revisions, events, search) |
| `GET /tree/<path>` | A folder's entries, in pages: name, folder or not, size, time, ETag, and for an item its kind, name, tags and thumbnail |
| `GET /files/<path>` | The file: its bytes, or a redirect to them. `Range`, `If-None-Match` |
| `HEAD /files/<path>` | Its size, time and ETag |
| `POST /uploads` | Starts an upload of `path`, saying what it's based on (an ETag, or "must not exist"). Answers with where to send the bytes |
| `POST /uploads/<id>/commit` | Finishes it. The file is in the library from here, and not before. `409` when the base is no longer current |
| `DELETE /files/<path>`, `POST /move` | Remove (kept as a revision), rename, move |
| `GET /meta/<path>` | The item's or folder's entry of `assets.json`, with the folder tags it has from above |
| `PATCH /meta/<path>` | Changes it: a JSON Merge Patch (RFC 7386) |
| `GET /search` | Items by text, tag, kind, folder |
| `GET /revisions/<item>` | An item's revisions and labels (§6) |
| `GET /revisions/<item>/<n>` | One revision's manifest |
| `PUT /labels/<item>/<label>` | Moves a label to a revision |
| `GET /changes?since=<n>` | What changed after sequence `n` (§7) |
| `GET /events` | The same as it happens, as server-sent events |
| `POST /jobs/lease`, `POST /jobs/<id>/done` | A worker's (§8.4) |
| `GET /library.json` | The index of [ASSET_BROWSER.md](ASSET_BROWSER.md) §8.6, made on request |

- **An ETag is the content's SHA-256,** the same on every backend, so a file moved between a
  folder and a bucket keeps it.
- **Upload, then commit.** A reader never sees half a file. A large upload can go on after a
  dropped connection. Several files committed together are one revision (§6).
- **The server is the one writer of `assets.json`,** so two people tagging at once don't lose
  each other's change, which a shared folder alone can only approximate
  ([ASSET_BROWSER.md](ASSET_BROWSER.md) §8.3).
- **`library.json` for nothing:** every server is also a linked library to a usdcc that knows
  only that.
- **Errors** are HTTP's status and a JSON body with a code and a sentence for the user.
- **A bearer token** on every call (§12). A redirect's target needs none, and gets none: usdcc
  doesn't send a login on to another host ([REMOTE_ASSETS.md](REMOTE_ASSETS.md) §8).

## 6. Revisions

Recommended; §16 #1 asks whether publishing should be a deliberate step.

- **An item has revisions,** numbered from 1. An item is what
  [ASSET_BROWSER.md](ASSET_BROWSER.md) §8.2 says: an item folder with everything in it, or one
  loose file.
- **Every change makes one.** Writes to one item within a few seconds are one revision, as are
  files committed together.
- **A revision is a manifest:** who, when, and every file of the item with its hash.

```json
{
  "format": "usdcc-revision",
  "version": 1,
  "revision": 12,
  "time": "2026-12-06T14:03:11Z",
  "by": "anna",
  "note": "darker varnish",
  "files": {
    "Crate.usd":          { "size": 48211,   "sha256": "9f2c..." },
    "textures/wood.png":  { "size": 4194304, "sha256": "41ab..." }
  }
}
```

- **Where they are:** the manifests in the item's `.asset_info/revisions/`, the content in a
  store at the library's root, `.asset_info/store/<2 hex>/<sha256>`. A texture that didn't change
  between revisions is stored once.
- **The newest revision is also the plain files,** as ever. The folder reads the same with the
  server stopped.
- **A revision is a path:** `Props/Crate@12/Crate.usd`. Relative paths inside the item
  (`textures/wood.png`) stay in revision 12, with nothing special in USD. `Props/Crate/` is always
  the newest.
- **A label is a name for a revision that can move:** `Props/Crate@approved/`. Who may move one is
  a permission (§12).
- **usdcc resolves `@12` itself,** from the manifest: each file by its hash. So revisions work the
  same over a folder, the server and a bucket, and a stopped server doesn't make pinned stages
  unreadable from the share.
- **What a revision doesn't cover:** a reference that leaves the item (`../Shared/wood.mtlx`) gets
  the newest of what it points at.
- **Kept:** every revision by default; a library can keep the last N, or those newer than a
  time. A labelled revision is always kept. Removing a revision removes store files nothing else
  names.
- **A write around the server** (over SMB) is seen after it happened. The content before it is
  still in the store only if the store has its own copy of the newest revision: a clone on
  filesystems that have them (APFS, Btrfs, XFS, ReFS), a real copy elsewhere. A hard link would be
  changed with the file. §16 #7.

## 7. Caching on the client

- **A revision's files never change,** so the disk cache keeps them and usdcc never asks about
  them again. It already keeps versions side by side by ETag.
- **The newest is asked about** when a stage opens, as today: one listing per folder.
- **The change feed makes that cheap and prompt.** usdcc keeps the sequence number it last saw,
  per server. `GET /changes?since=<n>` says what changed, and `GET /events` says it as it happens.
  usdcc forgets its answers for those paths and offers "A new revision of Crate. Reload?".
- **A feed the server can't continue** (its log was lost, `n` is too old) says so, and usdcc asks
  about everything once.
- **One request for an item:** the manifest says every file and hash, so usdcc knows what it
  already has and fetches the rest together, before a stage needs them.
- **Offline:** a pinned revision whose manifest and files are in the cache opens with no server.
- **Client work this needs** (§10): the resolver sends the ETag it has; answers can be forgotten
  from outside the resolver.

## 8. Events and tasks

### 8.1 Events

Every change gets the next sequence number and one entry in the log.

```json
{
  "specversion": "1.0",
  "id": "4711",
  "source": "/libraries/show",
  "type": "org.usdcc.asset.revised",
  "time": "2026-12-06T14:03:11Z",
  "subject": "Materials/Metal/Brushed Steel",
  "data": { "revision": 12, "kind": "material", "by": "anna",
            "changed": ["Brushed Steel.usda"], "origin": "upload" }
}
```

- **The fields are CloudEvents'.**
- **Types:** an item added, revised, removed, moved; its metadata changed; a label moved; a
  generated file written.
- **`origin`** says how: an upload, the watcher, a task. Rules use it (§8.5).

### 8.2 Who hears them

| Listener | How |
|---|---|
| usdcc and other clients | `GET /events`, `GET /changes` (§7) |
| Scripts on the server's machine | Hooks (§8.3) |
| Other services | Webhooks, signed as Standard Webhooks says, tried again on failure |
| Workers | Jobs (§8.4) |
| Artists | A rule can post to a Peers hub's `/notify` ([PEERS.md](PEERS.md) §10.5), for a toast in a room |

### 8.3 Rules and hooks

A file beside the server says what follows from what:

```json
{
  "rules": [
    { "on": "org.usdcc.asset.revised", "where": { "kind": "material" }, "job": "thumbnail" },
    { "on": "org.usdcc.asset.revised", "where": { "kind": "material" }, "job": "describe" },
    { "on": "org.usdcc.asset.added",   "run": ["python3", "notify_leads.py"] },
    { "on": "org.usdcc.label.moved",   "where": { "label": "approved" }, "webhook": "https://tracker.example/hooks/usdcc" }
  ]
}
```

- **`job`** queues work for a worker. **`run`** starts a program on the server's machine with
  the event on its standard input. **`webhook`** posts it.
- **Waits for quiet:** a rule runs once an item has been still for a few seconds, not for every
  file of a save.

### 8.4 Workers

- **A worker asks for a job, does it, and writes the result back through the API.** It needs to
  reach the server, never the other way round, so it runs anywhere.
- **`usdcc_node worker --server <url>`** is the one that has USD and the renderers
  ([RENDER_NODE.md](RENDER_NODE.md)). New there: rendering a thumbnail as
  [ASSET_BROWSER.md](ASSET_BROWSER.md) §4.2 says, converting a mesh, describing a file.
- **Jobs to start with:**
  - `thumbnail`: renders `<file name>.png` into `.asset_info`.
  - `describe`: reads the asset and writes what it finds under `derived` in its metadata: a
    material's render contexts and shading model, whether it's transparent or metallic, texture
    sizes; a model's bounds and counts. Kept apart from what people typed, and overwritten each
    time.
  - `convert`: `<file name>.usdc` for a glTF, FBX or OBJ file.
- **Without a GPU** a worker renders with a CPU renderer; Storm needs a machine with a session
  (§2, §16 #2).
- **A job that fails** is tried again a few times, then listed as failed with what it said.

### 8.5 No loops, nothing twice

- **Generated files never trigger a rule:** what's written into `.asset_info` by a task has
  `origin: task`, and rules skip it unless they ask for it.
- **A job is named by the item, its content's hash, the task and the task's version.** One that
  was already done for that name isn't queued again.

## 9. Virtual assets

Assets that aren't files: rows of a database, entries of a tracker, made into USD when someone
asks. Read-only.

A provider is a Python class, named in the server's configuration with the folder it appears as:

```python
class Products:
    def list(self, path):            # entries of a folder: name, folder or not, version
        ...
    def stat(self, path):            # one entry, with its version
        ...
    def open(self, path, into):      # write the asset's file to `into`
        ...
    def meta(self, path):            # optional: name, tags, kind, thumbnail
        ...
```

- **To every client it's a folder of the library:** listed, searched, tagged by the provider,
  opened like any file.
- **`version`** is whatever changes when the result would: a row's version and the provider's
  own. The server makes the file once per version and keeps it; its size and ETag are known from
  then.
- **Made at the first `stat`,** not at the listing, so a folder of ten thousand rows lists
  without making ten thousand files.
- **It can use OpenUSD** (`pxr`, which installs with pip) to write real layers.
- **A search kept as a folder** is one more provider: `by-tag/plastic/`.
- **The same shape as a Python transport** in [PYTHON_RESOLVER.md](PYTHON_RESOLVER.md) §4, so one
  script can run in the server, for everyone, or in usdcc, for one user.
- **Not in the folder:** a share or a bucket read around the server doesn't show them.

## 10. The client

- **A protocol plugin for this API,** on the transport interface (§2). It maps one to one: `stat`
  and `list` to `/tree` and `HEAD /files`, `fetch` to `GET /files`, `put` to an upload and its
  commit.
- **With that alone** a server is browsed in the Open dialog, stages open from it and save to it,
  the cache and offline mode work, and its login is kept with the others.
- **It follows a redirect to another host,** which a protocol must ask for
  ([REMOTE_ASSETS.md](REMOTE_ASSETS.md) §8), and sends no login there.
- **Its scheme's name is open** (§16 #4): `usdcc://` is taken.
- **More, as the phases come:**
  - **Revisions:** `@<n>` and `@<label>` in a path, resolved through the manifest.
  - **The feed:** a listener per server; answers forgotten for what changed; the offer to reload.
  - **The resolver sends the ETag it has.**
  - **Delete and move.**
  - **A certificate authority of the studio's,** in the settings and the studio config.
- **The Asset Browser** ([ASSET_BROWSER.md](ASSET_BROWSER.md)): a server is a library. Manage
  Libraries gets **Add Server**. Its tags are edited through `/meta` where the user may; search is
  the server's; thumbnails come with the listing. An item's revisions and labels are in its strip,
  and Add to Stage offers the newest or the revision shown.

## 11. Without usdcc

Recommended; §16 #3.

| Way | For | Needs |
|---|---|---|
| **`usdcc-assetserver sync`** | An artist with another application | The Python package. Brings a folder of the library to disk and takes changes back, with the same conflict check as usdcc |
| **A Python client** in the package | Pipelines and scripts | The package |
| **SMB on the same folder** | Everyone inside the studio's network | Samba or Windows' own sharing, beside the server |
| **The bucket itself** (§13) | Pipelines in a cloud, with roles of their own | Nothing from us |

- **No mounted drive at first.** What an OS mounts by itself is SMB, which works inside a network
  and not across the internet, and WebDAV, whose client Windows has deprecated and whose Finder
  one is slow (checked online). Everything else is a tool to install on every machine.
- **Later, if artists away from the studio need one:** a WebDAV side of the server for the tools
  that speak it, or a drive in usdcc built on the placeholder files of Windows' Cloud Files API
  and macOS' File Provider, which is a large piece of work.

## 12. Logins and permissions

- **A file of users,** each with tokens that can be taken back. A token is what usdcc keeps in
  the OS's store.
- **Per library, a user may:** read; write; edit metadata; move labels; administer.
- **A worker has a token of its own,** which may write generated files and `derived`, nothing
  else.
- **Single sign-on** when [ACCOUNTS.md](ACCOUNTS.md) is built, not before.
- **What's logged:** who changed what is in every event (§8.1).

## 13. A cloud backend

Later, and written against AWS first.

| Part | Is |
|---|---|
| Files | A bucket, with the same layout and its versioning on |
| Index, log, queue | A table service and a queue service |
| The API | The same Python code as functions |
| Changes around the server | The bucket's events |
| Events for others | The cloud's event bus, beside webhooks |

What that platform imposes (checked online):

- **A function passes at most 6 MB** each way, so files never go through one: `GET /files`
  redirects to a presigned URL, and an upload gets one to send to.
- **A presigned URL ends** with the time it was given, and with the session of what signed it.
  Short times, and a client that asks again.
- **No push from a function:** clients ask `/changes` on a timer.
- **No GPU in a function:** thumbnails need a CPU renderer or a container service.
- **A virtual asset's file** is made into a part of the bucket kept for that, and redirected to.
- **The bucket's own versions** are the store of §6: a manifest names an object's version beside
  its hash.

## 14. Code

```
src/usdcc_assetserver/
  pyproject.toml
  Dockerfile
  README.md
  usdcc_assetserver/
    api/          the calls of §5
    files/        the interface, and the folder
    index/        the interface, and SQLite
    queue/        the interface, and the process's own
    revisions.py  manifests, the store, labels
    events.py     the log, the feed, rules, hooks, webhooks
    providers.py  virtual assets
    watcher.py
    client.py     for scripts and for sync
    __main__.py   serve, sync, scan, users
  tests/
```

- **Nothing imported from the rest of the repository,** so it can move to one of its own with its
  history, when its API is settled and others run it.
- **A wheel with every release,** as `usdcc_peers` has ([RELEASE.md](RELEASE.md)), and a
  container image.
- **CI:** a job of its own that runs when this folder changes; the client's protocol tests run
  against the real server.
- **Few dependencies.** Which web framework, or none as the hub has none: §16 #6.
- **The worker** is in `src/cpp/node`; the protocol plugin in `src/plugins`.

## 15. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Read** | `serve` on a folder; `/api/v1`, `/tree`, `/files` with ranges and ETags; tokens; `library.json`; the client's protocol plugin, reading | A stage opens from the server; a range; an unchanged file isn't sent again; a wrong token |
| **2. Write and metadata** | Uploads and commit, conflicts, delete, move; `/meta` and its patch; the SQLite index, `/search`; the watcher and the scan; saving from usdcc | Two writers, one refused; two taggers, both kept; a file put there over SMB appears; the index built again from nothing |
| **3. Revisions** | Manifests, the store, `@<n>`, labels, what's kept; usdcc resolving them; the browser's revision strip | A pinned stage is unchanged after a save; a texture stored once; a write around the server keeps the content before it |
| **4. Events** | The log, `/changes`, `/events`, rules, hooks, webhooks; usdcc's listener and reload offer; a studio's certificate authority | A feed continued and one that can't be; a hook run once for a save of ten files; a signature checked |
| **5. Tasks** | The queue; `usdcc_node worker` with `thumbnail`, `describe`, `convert`; `derived` | A changed material gets a thumbnail and no second job; a failed job listed |
| **6. Virtual assets** | Providers, their cache, searches as folders | Rows listed without being made; a changed row makes a new file |
| **7. Without usdcc** | `sync` and the Python client | A folder brought down, changed, taken back; a conflict |
| **8. A cloud backend** | §13 | The same tests against the platform's local stand-ins |

Phases 1 and 2 are a library server already. Each later one adds to it without changing them.

## 16. Open questions

1. **A revision for every change, or publishing as a deliberate step?** Every change, with labels
   for what's deliberate (§6): a write over SMB or from another application can't publish, and
   would otherwise have no history. Recommended.
2. **Who renders thumbnails on the server's side:** `usdcc_node` workers only, or also artists'
   usdcc that opt in, which have a GPU and are often idle? Workers first; the second is cheap to
   add, as a worker only needs to reach the server.
3. **Without usdcc** (§11): `sync` and SMB, with a mounted drive left for later? Recommended.
4. **Names:** the package (`usdcc_assets` is the C++ library the protocols are built on;
   `usdcc_assetserver` here) and the scheme of its paths.
5. **A WebDAV side in the studio:** usdcc doesn't need it. Only for other tools, and then with
   virtual assets and revisions shown as folders. Later.
6. **The web framework:** the hub uses none. Ranges, large uploads and server-sent events are
   more than it does. To be chosen in phase 1, for few dependencies.
7. **The store's copy of the newest revision** (§6): a clone where the filesystem has them, a real
   copy elsewhere, which doubles the newest revision's size. Or no copy, and a write around the
   server loses what was there before? A setting, on by default.
8. **How fast Python serves large files** from a folder. To be measured in phase 1 before
   anything is built to help it.
9. **Hashing large files:** SHA-256 of some GB on every upload, and on every file the watcher
   sees. Hashed by the client and checked by the server; measured in phase 2.
10. **How close to NVIDIA's Omniverse Storage APIs?** They split the same way (files with
    versions, notifications, permissions, thumbnails), are in beta, and have no tags or search
    (checked online). Read them before §5 is fixed; follow them where it costs nothing.
11. **A renderer for thumbnails with no GPU:** which CPU renderer, and how unlike Storm's its
    thumbnails look beside those usdcc made.
12. **Permissions per folder,** or per library only? Per library first.

## 17. Not planned

- **Go.** A single binary and faster transfers, against: providers and hooks are written by
  people who write Python, OpenUSD is there in Python, and this repository ships a Python server
  already.
- **Adopting a server** (checked online): OpenCloud has a desktop client but no place for virtual
  assets; SeaweedFS doesn't keep plain files; Versity Gateway serves a folder over S3 with no
  metadata; MinIO's repository is archived; SFTPGo is AGPL; lakeFS is under the Business Source
  License since September 2026.
- **Speaking S3 or SMB ourselves.**
- **WebDAV's versioning (DeltaV):** no client uses it.
- **Locks.** A conflict is detected and reported, as today.
- **Branches.** Revisions are a line, and labels point into it.
- **Deltas of files,** or chunks shared between them: whole files, stored once per content.
- **A cloud's credentials on an artist's machine.**
- **A database as the truth** ([ASSET_BROWSER.md](ASSET_BROWSER.md) §8.4).

## 18. Sources

Checked online on 2026-12-06:

- NVIDIA: [Omniverse's legacy tools](https://developer.nvidia.com/omniverse/legacy-tools),
  [Storage APIs](https://docs.omniverse.nvidia.com/ovstorage/ovstorage-guide/latest/index.html),
  [Nucleus' checkpoints](https://docs.omniverse.nvidia.com/nucleus/latest/config-and-info/version_control.html)
- Microsoft: [deprecated features](https://learn.microsoft.com/en-us/windows/whats-new/deprecated-features)
  (the WebDAV client), [SMB over QUIC](https://learn.microsoft.com/windows-server/storage/file-server/smb-over-quic)
- AWS: [response streaming and the 6 MB limit](https://docs.aws.amazon.com/lambda/latest/dg/configuration-response-streaming.html),
  [CloudFront's allowed methods](https://docs.aws.amazon.com/cloudfront/latest/APIReference/API_AllowedMethods.html)
  (no WebDAV methods, one reason §5 isn't WebDAV)
- Servers looked at: [copyparty](https://github.com/9001/copyparty),
  [wsgidav's virtual provider](https://github.com/mar10/wsgidav/blob/master/wsgidav/samples/virtual_dav_provider.py),
  [OpenCloud](https://docs.opencloud.eu/docs/admin/configuration/storage/storage-posix),
  [SeaweedFS](https://github.com/seaweedfs/seaweedfs),
  [Versity Gateway](https://github.com/versity/versitygw),
  [SFTPGo](https://github.com/drakkan/sftpgo),
  [lakeFS' licence](https://github.com/treeverse/lakeFS/blob/master/LICENSE),
  [MinIO](https://github.com/minio/minio)
- Standards: [Standard Webhooks](https://github.com/standard-webhooks/standard-webhooks/blob/main/spec/standard-webhooks.md),
  [CloudEvents](https://cloudevents.io), [OCFL](https://ocfl.io), whose versioned manifests §6
  borrows from
- Pinning in USD: [usdResolverExample](https://github.com/PixarAnimationStudios/OpenUSD/tree/release/extras/usd/examples/usdResolverExample),
  [AYON's resolver](https://github.com/ynput/ayon-usd-resolver)
