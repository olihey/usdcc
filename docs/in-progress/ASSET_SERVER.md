# Asset Server (plan)

A small server for the libraries of [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md): assets kept in an S3
store and read and written through URLs the server signs, metadata edited through its API,
revisions, a feed of changes, tasks that run when something changes, and assets that are made on
request from other data. In a studio it's two programs on one machine, the store and the server.
In a cloud it's the same server on the cloud's store.

**Status:** planned 2026-12-06, rewritten around an S3 store on 2026-12-08. Being built as
[ASSET_SERVER_IMPLEMENTATION.md](ASSET_SERVER_IMPLEMENTATION.md) says: so far the package, its
signing, its side of the store, the server for reading, the `usdcc://` protocol in usdcc,
reading (2026-12-11, §15.1), and of phase 2 the server's uploads, delete and move, and saving
from usdcc. Of phase 3, the server's revisions: publishing, labels and pinned paths (§6, as
built 2026-12-12, per file since 2026-12-14). And a page the server serves, with its users and
libraries managed there ([ASSET_SERVER_WEB.md](../done/ASSET_SERVER_WEB.md), 2026-12-16).
Setting one up, step by step: [guides/ASSET_SERVER.md](../guides/ASSET_SERVER.md).
"Checked" below means read in this repository; "checked online" means read on the live page on
the day §18 gives; "tried" means run against RustFS on 2026-12-08 (§2.2); everything else is an
assumption until it's tried. §16 lists what isn't decided; where the text describes one of those,
it's the recommendation.

## 1. Decisions

- **A server of our own, in Python,** not in Go (§17 says why).
- **In this repository, as its own package** beside `src/usdcc_peers`, importing nothing from the
  rest of the repository, and not part of the Peers package (§14).
- **The files are in an S3 store,** not in a folder the server serves (2026-12-08). In a studio
  that's RustFS on the same machine, in a cloud the cloud's own. The server uses only what S3
  itself defines, so the store can be another one (§4.1).
- **The server never passes a file's bytes.** "Get this file" and "let me save this file" are
  answered with a URL it has signed, good for minutes, and the client talks to the store (§5).
- **One login.** usdcc and scripts log in to the server only. The store's keys stay on the
  server's machine, in a studio as in a cloud.
- **The store says what changed:** every write and delete there is posted to the server,
  whoever made it (§8.1). No watcher.
- **The store keeps the versions.** The server keeps what they mean: revisions, labels, who and
  why (§6).
- **A bucket is laid out like a library folder** ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.2): the
  same paths, with `.asset_info` beside the files. Copied out with any S3 tool it's a library on
  a disk, and a folder copied in is a library on the server.
- **The server's index is derived:** one SQLite file, built again from the bucket when it's lost
  (§3).
- **The small setup in the studio is the reference** (§4). Every feature works there first. A
  cloud never shapes the API (§13).
- **Standard pieces where there are any** (§5): S3 for the files, HTTP's own rules for ranges,
  ETags and conditions, JSON Merge Patch, server-sent events, CloudEvents' fields, Standard
  Webhooks' signatures.
- **Files over 4 GB aren't expected for now** (2026-12-07): one upload per file (§5.2).
- **Folders of 100,000 entries exist** (2026-12-07): every listing is in pages (§5.3).

What this replaced: until 2026-12-08 the server served a plain folder, at first over an API of
its own and then over WebDAV. Gone with that are the folder as the truth, one process with
nothing beside it, the watcher, and a store of old revisions of our own (§17).

## 2. What exists today

### 2.1 In usdcc

All checked.

- **usdcc reads and writes servers already** ([REMOTE_ASSETS.md](REMOTE_ASSETS.md)): `http`,
  `webdav` and `s3` protocols, each a plugin on one interface
  ([transport.h](../../src/cpp/assets/include/usdcc/assets/transport.h)): `stat`, `list` and
  `listPage`, `fetch` with a known ETag, `put` with a known ETag. A new protocol is a plugin, with
  no change to the app.
- **Its `s3` protocol needs the store's keys** on the artist's machine
  ([S3_RESOLVER.md](../done/S3_RESOLVER.md)), which is what this plan avoids. It isn't what talks to this
  server.
- **Opening a stage lists the folder of each file it resolves,** one answer for every file in it.
  A protocol with no such listing is asked about each file. The Open dialog shows a folder page
  by page where the protocol has pages.
- **What a protocol gets for nothing:** logical names and environments, a stack of servers, the
  disk cache, offline mode, the Open dialog's browsing and its save mode, logins in the OS's
  store.
- **The disk cache keeps every version of a file side by side,** keyed by its ETag
  ([disk_cache.h](../../src/cpp/assets/include/usdcc/assets/disk_cache.h)), with a size limit and
  the last-used version for offline mode.
- **A save is conditional:** `If-Match` with the ETag the file was opened at, and a conflict is
  reported, never merged.
- **What the client doesn't have:**
  - No way to name a version in an asset path.
  - No delete, move or rename, and no metadata calls. An entry is a name, a size, a time and an
    ETag.
  - No notice of a change on a server: a change is seen at the next resolve or Reload.
  - No conditional fetch: the resolver passes no ETag
    ([caching_resolver.cpp](../../src/cpp/assets/src/caching_resolver.cpp)). The `usdcc://`
    protocol's own fetch sends the one it has since it was built
    ([ASSET_SERVER_IMPLEMENTATION.md](ASSET_SERVER_IMPLEMENTATION.md) §5.3).
  - No certificate authority of a studio's own: nothing in
    [http_client.cpp](../../src/cpp/assets/src/http_client.cpp) sets one, so a self-signed server
    is unreachable.
  - No single sign-on ([ACCOUNTS.md](../planned/ACCOUNTS.md), planned).
- **A Python server is already shipped from here:** `src/usdcc_peers`, with its own
  `pyproject.toml` and Dockerfile, a wheel built by CI with every release
  ([RELEASE.md](../RELEASE.md)), and a hub with an HTTP side (`POST /notify`, `POST /state`).
- **`usdcc_node`** ([RENDER_NODE.md](RENDER_NODE.md)) renders without the app: `render`,
  `renderers`, `validate`, `serve`, `queue`. No command renders a thumbnail or converts a mesh.
  Storm needs an OpenGL context, which a Linux machine with no display and a Windows service don't
  have; CPU renderers work anywhere.
- **Lookups and transports written in Python** ([PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md)) are
  planned, not built. A transport there is `stat`, `fetch`, and optionally `list` and `put`.
- **`usdcc://` is Peers' invite links** ([PEERS.md](../done/PEERS.md) §5.3), and only as
  `usdcc://join/…` and `usdcc://join?…`: every other name after `usdcc://` is free.

### 2.2 Tried on RustFS

On 2026-12-08: RustFS 1.0.7, the macOS build of its release, one process on one disk, driven with
the AWS SDK for Python and plain HTTP requests.

| What | Result |
|---|---|
| Versioning in a bucket on one disk | Three versions of a file; an old one read by its id; a delete that leaves a marker; the marker removed; one version removed for good |
| A conditional upload the SDK signs | `If-None-Match: *` and `If-Match: <ETag>` obeyed, `412` otherwise |
| The same through a presigned URL | Obeyed. The condition is one of the signed headers: left out or changed, `403` |
| Sixteen uploads at once with one `If-Match` | One `200` and fifteen `412`, in each of five rounds |
| A SHA-256 fixed in a presigned URL | Other content: `400`, and nothing stored. The promised content: stored, and the hash read back |
| A condition, a hash and a metadata field in one URL | All three hold |
| 1 GB in one upload through a presigned URL | 1.8 s on the same machine, the hash checked. A range of it read through a presigned URL |
| An upload in parts | The parts through presigned URLs, conditions obeyed at the end. Its hash is S3's hash of the parts' hashes; one of the whole file is refused |
| Events to a webhook | 27 changes, 27 posts, one each, with a bearer token. Each has the key, size, ETag and version, the store's user, and the metadata and hash that were sent |
| The webhook's receiver stopped | Four events kept on the store's disk, and delivered in order within 10 s of its return |
| The store's own disk | A folder per file, with a metadata file of the store's. Not a library folder |

- **An ETag there is the content's MD5** for one upload, and something else for an upload in
  parts. It's never the SHA-256.
- **Not tried:** more than one disk, a crash, a full event queue, a listing of 100,000 keys,
  RustFS's WebDAV side, short-lived logins from it, and any other store. AWS documents the same
  conditions, checksums and presigned URLs for its own (checked online).
- **A few minutes on one machine,** which says nothing about how it lasts.
- **The scripts** are the start of the package's test of a store (§14).

## 3. The shape

```
                  log in, ask                    index   one SQLite file
 usdcc, scripts ----------------> server ------> queue   the process itself
       |                           ^   |
       | a signed URL       events |   | its own signed calls
       v                           |   v
       +------- the bytes -------> store         RustFS in a studio, S3 in a cloud
                                     ^
 S3 tools, mounted drives -----------+           with a login of the store's (§11)

 workers <-- jobs -- server -- events --> hooks, webhooks
```

| Part | Holds | In the studio | In a cloud (§13) |
|---|---|---|---|
| **Store** | The library as [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.2 lays it out, every version of every file, and the revisions' manifests (§6) | RustFS, a bucket per library | The cloud's S3 |
| **Index** | What's in the library, for listings and search; the log of changes; logins | One SQLite file on the server's own disk | The same file, on a disk that stays |
| **Queue** | Jobs waiting for a worker | In the process, kept in the SQLite file | The same |

- **The index is derived.** Deleted, it's built again from a listing of the bucket and the
  manifests in it.
- **Only the log of changes and the logins aren't derived.** A lost log makes every client ask
  for everything once (§7).

## 4. In the studio

```
rustfs server /srv/library-data
usdcc-assetserver setup --store http://127.0.0.1:9000 --library show
usdcc-assetserver serve --store http://127.0.0.1:9000 --port 8443 --state /var/lib/assetserver
```

- **Two processes, each one file to install.** No database server, no message broker, no account
  anywhere. The package has a compose file with both.
- **`setup`** makes the library's bucket, turns its versioning on and asks for its events: three
  S3 calls (tried). Where the store posts events to is the store's own configuration, which the
  README gives.
- **`--state`** holds the SQLite file. The store's keys come from a file only the server reads.
- **Both must be reachable from the artists' machines.** A signed URL names the store by the
  address they see it at (checked online). Two ports, or one proxy in front of both: §16 #7.
- **HTTPS for both,** with certificates the studio gives them, or plain HTTP behind the studio's
  own proxy. The client needs to accept a studio's certificate authority (§10).
- **A folder of assets that exists** is copied into the bucket with any S3 tool, and the events
  do the rest. `usdcc-assetserver import <folder>` does the same and sends the hashes with it.
- **A backup is the store's:** its replication, or a copy of the bucket with its versions. A
  plain copy out of the bucket is the newest of everything, as a library folder.
- **Useful with no worker at all:** usdcc renders the thumbnail when an artist saves to a library
  ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.3). A worker (§8.5) is for what arrives another way.
- **A task can be a script on the same machine** (§8.4).
- **Logins** are a file of users and tokens (§12).
- **Several libraries:** one server, one store, a bucket each.

### 4.1 What a store must do

All tried on RustFS 1.0.7 (§2.2), except where it says:

- URLs presigned for reading and for writing, with Signature Version 4.
- `If-Match` and `If-None-Match` on a write, also when signed into a URL.
- Versions of a file, a delete that leaves them, and one version removed by its id.
- A SHA-256 sent with a write, checked, and kept.
- Its events posted to an HTTP address, and kept while that's away.
- Listings in pages, ranges, and a copy made inside the store (checked online, not tried).

RustFS is what's tried, and what the README sets up. It's young: 1.0 in September 2026, and a
critical flaw fixed while it was an alpha (checked online). So a release of it is pinned, and
nothing of RustFS's own is in our code: a store that does this list can take its place (§16 #5).

## 5. The API

JSON over HTTPS, under `/api/v1`. The paths below are a sketch. Those that are built are fixed:
every call of a library is under `/api/v1/libraries/<name>`, and the package's README has them
with their fields.

| Call | What |
|---|---|
| `GET /api/v1` | The server's name, version, libraries, and what it can do (revisions, events, search) |
| `GET /tree/<path>` | A folder's entries, in pages: name, folder or not, size, time, ETag, SHA-256, and for an item its kind, name, tags and thumbnail |
| `GET /files/<path>` | A redirect to a signed URL for the file (§5.1) |
| `HEAD /files/<path>` | Its size, time, ETag and SHA-256, with no redirect |
| `POST /urls` | The same for many paths at once: what each file is, and a signed URL for it |
| `POST /uploads` | Asks to write one or several files (§5.2). Answers with a signed URL for each, and the headers to send with it |
| `DELETE /files/<path>`, `POST /move` | Remove (the versions stay in the store), rename, move |
| `GET /meta/<path>` | The item's or folder's entry of `assets.json`, with the folder tags it has from above |
| `PATCH /meta/<path>` | Changes it: a JSON Merge Patch (RFC 7386) |
| `GET /search` | Items by text, tag, kind, folder |
| `GET /revisions/<file>` | A file's revisions and labels (§6) |
| `POST /revisions/<file or folder>` | Publishes a file, or the changed files of a folder (§6) |
| `PUT /labels/<label>/<file>` | Puts a label of the library's list on a revision; a unique one moves (§6) |
| `DELETE /labels/<label>/<file>` | Takes a label off every revision of the file, or with `?revision=<n>` off that one |
| `GET /labels`, `PUT /labels` | The library's list of labels; writing it needs `admin` ([REVISION_LABELS.md](../done/REVISION_LABELS.md) §3.2) |
| `GET /changes?since=<n>` | What changed after sequence `n` (§7) |
| `GET /events` | The same as it happens, as server-sent events |
| `POST /jobs/lease`, `POST /jobs/<id>/done` | A worker's (§8.5) |
| `GET /library.json` | The index of [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.6, made on request |
| `POST /store-events` | The store's, not a client's (§8.1) |

- **A bearer token on every call** (§12), except the store's, which has one of its own.
- **`library.json` for nothing:** every server is also a linked library to a usdcc that knows
  only that.
- **Errors** are HTTP's status and a JSON body with a code and a sentence for the user.

### 5.1 Reading

- **`GET /files/<path>` answers `307`** with a URL signed for that one file, good for minutes.
  `Range` and `If-None-Match` go to the store with the request (a range: tried).
- **A revision is read the same way,** by its path (§6): the URL is signed for that version.
- **The store needs no login and gets none:** usdcc doesn't send one on to another host
  ([REMOTE_ASSETS.md](REMOTE_ASSETS.md) §8).
- **A URL that has run out** is refused by the store with `403`, and the client asks the server
  again.
- **`POST /urls` for a stage:** every file of a folder or an item in one call, not a call for
  each texture.

### 5.2 Writing

1. usdcc asks: `POST /uploads` with the path, the size, the content's SHA-256, and what the file
   is based on (the ETag it was opened at, or "must not exist").
2. The server checks that the user may. It answers with a URL signed for that key, that hash,
   that condition and that user: `x-amz-checksum-sha256`, `If-Match` or `If-None-Match: *`, and
   `x-amz-meta-by`.
3. usdcc sends the bytes to the store with those headers. The store answers `200` with the new
   ETag and version; `412` when someone saved in between; `400` when the content isn't what was
   promised; `403` when a header was changed or the URL has run out.
4. The store posts its event (§8.1). The server updates the index and runs the rules (§8.4).
   A save makes no revision: a publish does (§6).

- **No call to finish an upload.** The store takes a whole file or none, and decides between two
  writers by itself (tried, sixteen at once). A reader never sees half a file.
- **A client can't drop the condition or send other content** (tried).
- **A file that's there already** by its SHA-256 isn't sent: the answer says so.
- **Several files asked for in one call** are one revision once all have arrived (§6).
- **The index is a moment behind the store.** usdcc has the new ETag from the store's own answer
  and doesn't wait for it.
- **One upload per file,** which S3 allows up to 5 GB (an assumption for RustFS). An upload in
  parts is for later (§16 #15): it works (tried), but its hash isn't one of the whole file.
- **Two names for a file's content:**
  - The **ETag** is the store's: the MD5 for one upload (tried). usdcc's cache uses it as it
    uses any ETag.
  - The **SHA-256** is fixed at the upload and kept by the server. It's what says two files are
    the same, in a revision, in a job's name, and across stores.
  - A file that arrived around the API without one (§11) gets it from a job (§8.5).
- **`assets.json` is a file like any other, and the server isn't its only writer** (2026-12-18).
  usdcc's Asset Browser needs no server of this kind
  ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §3.1), so it writes `assets.json`, thumbnails and
  converted files into `.asset_info` as files, on a disk and on any protocol alike. Here that's
  `/uploads`, whose condition ("only if it's still the version I read") is what keeps two people
  tagging at once from losing each other's change
  ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.3). An S3 tool or a drive can write them too (§11).
  The server hears of each as of any write (§8.1) and reads an `assets.json` into its index.
- **`PATCH /meta` is the same change made by the server,** for a script or a page that would
  rather send one tag than a file. It reads the file, applies the patch and writes with `If-Match`
  itself, again when it's refused. To the browser it's an extra
  ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.8), not the way.
- **What the server keeps for itself in `.asset_info`** is its revisions and labels only:
  `.asset_info/revisions/` and `.asset_info/labels.json` (§6). A client writes, removes and moves
  nothing there.
- **Built so** (2026-12-18; until then every folder whose name begins with a dot was the
  server's). A `.asset_info` isn't moved by itself and nothing is moved to that name, so no move
  makes a revision; removed as a folder, it keeps what's the server's.
- **A `.asset_info` isn't among its folder's entries,** and it's listed when it's asked for by
  its own path: a folder's thumbnails are known in one call.
- **A move is a copy and a delete in the store,** file by file, started by the server: S3 has no
  rename. No bytes pass through the server. A folder of 100,000 files is 100,000 of each.

### 5.3 Folders of 100,000 entries

- **Every listing is in pages:** `/tree` from the index, and the store's own for a scan (checked
  online).
- **usdcc's Open dialog** shows a folder page by page already (§2.1).
- **usdcc opening a stage** asks about the files it needs, with `POST /urls`, and never lists
  their folder. The protocol offers no listing for resolving (§2.1, §10).
- **How fast** the store lists 100,000 keys, and `/tree` pages through them: not tried. Phase 1.
- **A drive of the OS's on the store's WebDAV side** doesn't manage them: §11.
- **Thumbnails and metadata in such a folder** aren't settled: §16 #13.

## 6. Revisions

Decided 2026-12-12 (§16 #1): a revision is made when someone publishes. Decided 2026-12-14: a
revision is a file's, not a folder's ([FILE_REVISIONS.md](../done/FILE_REVISIONS.md), as built that day).

- **A file has revisions,** numbered from 1, with its own labels and history. No folder has
  revisions. Items stay what [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.2 says, without revisions.
- **Publishing makes one:** `POST <library>/revisions/<file>`, with a note, by someone who may
  write: the file as it is now, unless it's what its last revision was (the same SHA-256). On a
  folder, `{"note", "files"?}`: each file directly in it that changed, or those named. The answer
  is `{"published": [...], "unchanged": [...]}`, `201` when a revision was made, `200` when none
  was. A save changes the newest only. A write from an S3 tool or a drive makes no revision either,
  until someone publishes. A file directly in the library is published as any other.
- **A revision is a manifest** of that one file: who, when, the note, its hash and its version in
  the store, and the id of the publish it was part of (`publish`), so a history can say what went
  together. A file the store has no version of (`version` empty: a library made before versioning
  was on) can't be published (`409 no_version`).
- **Numbers are taken in turn:** the manifest is written only if its key isn't there
  (`If-None-Match: *`), and the next number is tried when it is. Two who publish one file at once
  get two numbers.

```json
{
  "format": "usdcc-revision",
  "version": 2,
  "revision": 12,
  "file": "Props/Crate/Crate.usd",
  "time": "2026-12-14T14:03:11Z",
  "by": "anna",
  "note": "darker varnish",
  "publish": "6f1c...",
  "size": 48211, "sha256": "9f2c...", "etag": "\"...\"", "versionId": "23c2aa8b-..."
}
```

- **Where they are:** beside the file, in its folder's `.asset_info/revisions/<file name>/`:
  `<n>.json` and `labels.json`, written by the server. The content is the store's own versions.
  Manifests of version 1 (an item's, before 2026-12-14) aren't read.
- **The newest is the plain key,** as a library folder has it.
- **A revision is a path:** `Props/Crate/Crate.usd@12`. Only the last name takes a pin, and only a
  name with an extension: `me@studio.txt`, `wood@2.png` and a folder's `@` are plain names.
  Relative paths in a pinned file get the newest of what they name, unless pinned themselves
  (`./geo.usd@4`). `Props/Crate/Crate.usd` is always the newest.
- **A label is a name on a revision:** `Props/Crate/Crate.usd@approved`.
  `PUT <library>/labels/<label>/<file>` with `{"revision": n}` puts one on, `DELETE` takes it
  away. A label is a lowercase letter, then letters, digits, `_` and `-`, written on the labels
  file's ETag.
- **A library has a list of its labels** ([REVISION_LABELS.md](../done/REVISION_LABELS.md) §3), and only
  those are put on a revision. Each is **unique** (on one revision of a file at a time: put on
  another, it moves) or **shared** (on as many as it's put on; `@label` reads the newest of
  them), and says which right puts it on and takes it off: `write`, `labels` or `admin` (§12).
  A library without a list has `approved`, unique. A folder's listing has each file's labels,
  and `?label=` lists the files with one.
- **A pinned path is read only:** an upload, a delete or a move to or from one is refused
  (`400 pinned`), whether or not there's a revision there, so no file can hide one.
- **`HEAD` says which revision a path is** (`x-usdcc-revision`). A number's never changes, and
  says so (`Cache-Control: immutable`); a label's does.
- **The server resolves `@12`:** it reads the manifest and signs a URL for that version of the
  file. usdcc only has to keep `@12` in the path. A pinned stage needs the server, or the cache
  (§7). A folder's listing has the newest of each file, never its revisions.
- **Kept:** every revision. A labelled one is always kept.
- **The store's own rules for old versions stay off:** they'd remove what a manifest names.
- **A delete leaves a marker in the store** and the versions under it (tried). The file's
  revisions stay, and its pinned paths still read. Publishing that name again goes on from its
  last number.
- **A move through the server** takes the file's `.asset_info/revisions/<name>/` with it; a
  manifest still finds its version under the key it was published at. A move to a name that has
  revisions of its own is refused (`409 exists`). A rename around the server leaves the revisions
  under the old name.

## 7. Caching on the client

- **A revision's files never change,** so the disk cache keeps them and usdcc never asks about
  them again. It already keeps versions side by side by ETag.
- **The newest is asked about** when a stage opens: one `POST /urls` for a folder's or an item's
  files, which answers with their ETags. What the cache has isn't fetched.
- **A signed URL is never kept:** the cache knows a file by its path and ETag.
- **The change feed makes that cheap and prompt.** usdcc keeps the sequence number it last saw,
  per server. `GET /changes?since=<n>` says what changed, and `GET /events` says it as it happens.
  usdcc forgets its answers for those paths and offers "A new revision of Crate. Reload?".
- **A feed the server can't continue** (its log was lost, `n` is too old) says so, and usdcc asks
  about everything once.
- **One request for several files:** `POST /urls` signs each file it's given, pinned or not,
  so usdcc can fetch what a stage needs together. A manifest is of one file since revisions
  are per file ([FILE_REVISIONS.md](../done/FILE_REVISIONS.md) §3), so there is no item to fetch whole.
- **Offline:** a pinned revision whose answers and files are in the cache opens with no server.
- **Client work this needs** (§10): answers can be forgotten from outside the resolver.

## 8. Events and tasks

### 8.1 From the store to the server

- **The store posts every write and delete** in the library's buckets to `POST /store-events`,
  in S3's own event format, with a token the server checks (tried). It also asks `HEAD /` of the
  server to see that it's there (checked online).
- **Whoever made the change:** an upload the server signed, an S3 tool, a mounted drive (§11).
- **An event can come twice** (checked online). The server knows one by its key, version and
  sequence, and does nothing the second time.
- **While the server is away** the store keeps them on its disk and sends them after (tried).
- **A scan** compares the bucket's listing with the index: at start, on request and every night,
  for what a full queue dropped.
- **What the server wrote itself** into `.asset_info` (a manifest, `assets.json`) is known by its
  metadata and isn't a change of the library's.

### 8.2 Events

Every change gets the next sequence number and one entry in the server's log.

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
- **`origin`** says how: an upload the server signed, a write around it, a task. Rules use it
  (§8.6).

### 8.3 Who hears them

| Listener | How |
|---|---|
| usdcc and other clients | `GET /events`, `GET /changes` (§7) |
| Scripts on the server's machine | Hooks (§8.4) |
| Other services | Webhooks, signed as Standard Webhooks says, tried again on failure |
| Workers | Jobs (§8.5) |
| Artists | A rule can post to a Peers hub's `/notify` ([PEERS.md](../done/PEERS.md) §10.5), for a toast in a room |

### 8.4 Rules and hooks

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

### 8.5 Workers

- **A worker asks for a job, gets signed URLs for what it reads, and writes the result back
  through `/uploads`,** like any client. It needs to reach the server and the store, never the
  other way round, so it runs anywhere.
- **`usdcc_node worker --server <url>`** is the one that has USD and the renderers
  ([RENDER_NODE.md](RENDER_NODE.md)). New there: rendering a thumbnail as
  [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §4.2 says, converting a mesh, describing a file.
- **Jobs to start with:**
  - `thumbnail`: renders `<file name>.png` into `.asset_info`.
  - `describe`: reads the asset and writes what it finds under `derived` in its metadata: a
    material's render contexts and shading model, whether it's transparent or metallic, texture
    sizes; a model's bounds and counts. Kept apart from what people typed, and overwritten each
    time.
  - `convert`: `<file name>.usdc` for a glTF, FBX or OBJ file.
  - `hash`: the SHA-256 of a file that arrived without one (§5.2). It needs no USD.
- **Without a GPU** a worker renders with a CPU renderer; Storm needs a machine with a session
  (§2.1, §16 #2).
- **A job that fails** is tried again a few times, then listed as failed with what it said.

### 8.6 No loops, nothing twice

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

- **To a client of the API it's a folder of the library:** listed, searched, tagged by the
  provider, opened like any file.
- **`version`** is whatever changes when the result would: a row's version and the provider's
  own. The server makes the file once per version, puts it into a bucket of its own beside the
  library's, and signs a URL for it. Its size and ETag are known from then.
- **Made at the first `stat`,** not at the listing, so a folder of ten thousand rows lists
  without making ten thousand files.
- **It can use OpenUSD** (`pxr`, which installs with pip) to write real layers.
- **A search kept as a folder** is one more provider: `by-tag/plastic/`.
- **The same shape as a Python transport** in [PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md) §4, so one
  script can run in the server, for everyone, or in usdcc, for one user.
- **Not in the library's bucket:** an S3 tool or a mounted drive (§11) doesn't show them.

## 10. The client

- **A protocol plugin for this API,** on the transport interface (§2.1): `stat` is
  `HEAD /files`, `listPage` is `/tree`, `fetch` is `GET /files` and the redirect it answers,
  `put` is `POST /uploads` and the upload to the store.
- **No listing for resolving:** a stage's files are asked about with `POST /urls` (§5.3).
- **With that alone** a server is browsed in the Open dialog, stages open from it and save to it,
  the cache and offline mode work, and its login is kept with the others.
- **It follows a redirect to another host,** which a protocol must ask for
  ([REMOTE_ASSETS.md](REMOTE_ASSETS.md) §8), and sends no login there.
- **It hashes a file before it's saved:** one more read of it (§16 #9).
- **Its scheme is `usdcc://`** (2026-12-11), shared with Peers' invite links: no library is
  named `join` ([ASSET_SERVER_IMPLEMENTATION.md](ASSET_SERVER_IMPLEMENTATION.md) §3.1).
- **More, as the phases come:**
  - **Revisions:** `@<n>` and `@<label>` kept in a path, which the server resolves (§6).
  - **The feed:** a listener per server; answers forgotten for what changed; the offer to reload.
  - **The ETag it has sent with a fetch,** so a file that didn't change isn't sent (an
    assumption: the store's answer to `If-None-Match` through a signed URL isn't tried).
  - **Delete and move.**
  - **A certificate authority of the studio's,** for the server and the store, in the settings
    and the studio config.
- **In the panels that show a path** ([ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md)): the
  protocol plugin says how `@<n>` and `@<label>` sit in a path, and usdcc builds the revision
  button, column and menus from that; Approve, Move Label and Show History are its commands,
  calling the server through the protocol so the token stays in C++.
- **The Asset Browser** ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md)) asks nothing of this server that
  it doesn't ask of a folder on a disk: a library is a folder at an address, here
  `usdcc://show/Library`, listed, read and written through this protocol as through any other
  (§5.2). What the server has beyond that, the browser uses where it's there
  ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.8): its search in place of the browser's own index,
  kind, tags and thumbnail in a listing, `/meta`, the feed, thumbnails a worker made (§8.5), and
  an item's revisions and labels in its strip, where Add to Stage offers the newest or the
  revision shown.

## 11. Without usdcc

| Way | For | Needs |
|---|---|---|
| **A Python client** in the package, with a command line | Pipelines and scripts | The package, and a token of the server's |
| **Any HTTP library** | The same | Two requests for a file: ask the server, then follow the URL |
| **The store's S3 side:** rclone (also as a mounted drive), Cyberduck, Mountain Duck, any S3 library | Pipeline machines; an artist who needs a drive | A login of the store's, made by the studio's administrator |
| **The store's WebDAV side** (RustFS has one, checked online, not tried) | The OS's own drives | The same login. Limits below |

- **A change made that way is still known:** the store posts it (§8.1) and versions it, and
  the server's index follows. Tried with the SDK. It makes no revision until someone publishes
  the file (§6).
- **What that way doesn't have:**
  - It sees the bucket as it is: `.asset_info` is there, virtual assets and revision paths
    aren't. Old versions are reached by S3's own means.
  - No conflict check, unless the tool sends a condition itself.
  - Its permissions are the store's, not the server's (§12).
- **It's a second login.** Whether the server can hand out a short-lived one for the store:
  §16 #3.
- **A sync** is `rclone sync` against the store.
- **The OS's own WebDAV drives** (checked online, on other servers): Windows lists about 1,000
  files of a folder until a registry value is raised, and Finder is slow from some hundred files
  on. rclone's drive needs WinFsp on Windows, and macFUSE or FUSE-T on macOS.

## 12. Logins and permissions

- **A file of users,** each with tokens that can be taken back. A token is what usdcc keeps in
  the OS's store.
- **Per library, a user may:** read; write; edit metadata; move labels; administer. Which of
  them a label needs is the label's own, in the library's list (§6); an administrator writes
  the list.
- **Permissions are in what the server signs:** a URL is good for one file, one action and some
  minutes. Nothing else reaches the store through the server.
- **The store's keys:** one account for the server, allowed the libraries' buckets and nothing
  else. It never leaves the server's machine.
- **Other accounts in the store** (§11) are the administrator's, with the store's own policies.
  The server's permissions don't hold for them.
- **A worker has a token of its own,** which may write generated files and `derived`, nothing
  else.
- **Single sign-on** when [ACCOUNTS.md](../planned/ACCOUNTS.md) is built, not before.
- **The same users for the render queue, the hub and the relay,** with peer keys tied to users:
  planned in [DIRECTORY.md](../planned/DIRECTORY.md).
- **What's logged:** who changed what is in every event (§8.2).

## 13. In a cloud

Later. The same server and the same API; nothing in them is a cloud's.

| Part | Is |
|---|---|
| Store | The cloud's S3, with versioning on |
| Server | The same program as one small container or machine. It passes no bytes, so it needs little |
| Index, queue | Its SQLite file on a disk that stays |
| The store's events | Posted to the same address by the cloud's own means. The envelope differs (an assumption) |

- **A signed URL ends** with the time it was given, and with the session of what signed it
  (checked online). Short times, and a client that asks again.
- **No GPU there:** workers run elsewhere and reach in (§8.5).
- **More than one server,** functions in place of a process, a table and a queue service: only
  when one small server isn't enough. They'd change the index and the queue, not the API.

## 14. Code

```
src/usdcc_assetserver/
  pyproject.toml
  Dockerfile
  compose.yaml      the server and RustFS
  README.md
  usdcc_assetserver/
    api/          the calls of §5
    store.py      S3: signing, its own few calls, the store's events
    index/        the interface, and SQLite
    queue/        the interface, and the process's own
    revisions.py  manifests, labels, what's kept
    events.py     the log, the feed, rules, hooks, webhooks
    providers.py  virtual assets
    client.py     for scripts
    __main__.py   serve, setup, scan, import, users
  tests/
    store/        what a store must do (§4.1), from the scripts of §2.2
```

- **Nothing imported from the rest of the repository,** so it can move to one of its own with its
  history, when its API is settled and others run it.
- **A wheel with every release,** as `usdcc_peers` has ([RELEASE.md](../RELEASE.md)), and a
  container image.
- **CI:** a job of its own that runs when this folder changes, against RustFS in a container; the
  client's protocol tests run against the real server and store.
- **Few dependencies:** FastAPI for the API, and for S3 the signing written here (§16 #6).
- **The worker** is in `src/cpp/node`; the protocol plugin in `src/plugins`.

## 15. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Read** | `setup` and `serve` against a store; the store's events and the scan into the index; `/api/v1`, `/tree`, `/files`, `/urls`; tokens; `library.json`; the client's protocol plugin, reading | A stage opens from the server; a range; a wrong token; a URL that ran out is asked for again; a file copied into the bucket with an S3 tool appears; 100,000 keys listed and timed; the index built again from the bucket |
| **2. Write and metadata** | `/uploads` with its condition and hash; delete, move; `/meta` and its patch; `/search`; saving from usdcc | Two writers, one refused; content that isn't what was promised, refused; a file that's there already, not sent; two taggers, both kept |
| **3. Revisions** | Manifests, the store's versions, `@<n>`, labels, what's kept; the browser's revision strip | A pinned stage is unchanged after a save; a texture stored once; a write around the server has its revision; a deleted item brought back |
| **4. Events** | The log, `/changes`, `/events`, rules, hooks, webhooks; usdcc's listener and reload offer; a studio's certificate authority | A feed continued and one that can't be; a hook run once for a save of ten files; a signature checked; the server stopped during writes, and nothing missed after |
| **5. Tasks** | The queue; `usdcc_node worker` with `thumbnail`, `describe`, `convert`, `hash`; `derived` | A changed material gets a thumbnail and no second job; a failed job listed |
| **6. Virtual assets** | Providers, their bucket, searches as folders | Rows listed without being made; a changed row makes a new file |
| **7. Other tools** | The Python client and its command line; the ways of §11 written down and tried on the three systems | A script that reads, saves and tags; a file saved through an S3 tool and through a drive, each with its revision |
| **8. In a cloud** | §13 | The same tests against a cloud's store |

Phases 1 and 2 are a library server already. Each later one adds to it without changing them.

### 15.1 Phase 1 as built

Written on 2026-12-11 in three pull requests
([ASSET_SERVER_IMPLEMENTATION.md](ASSET_SERVER_IMPLEMENTATION.md) §5, which has what each one
found). What there is:

| Part | Where |
|---|---|
| The server: `setup`, `serve`, `scan`, `users` | [src/usdcc_assetserver](../../src/usdcc_assetserver), with its own README |
| Its tests, and the S3 store in memory they run on | `src/usdcc_assetserver/tests` |
| The store and the server on one machine | `src/usdcc_assetserver/compose.yaml` |
| The protocol in usdcc | [src/plugins/assetserver](../../src/plugins/assetserver) |
| Its tests, and the server made up for them | `tests/assets_net_test.cpp`, `tests/assets_test_server.cpp` |

**In usdcc** a library is a server of the protocol `usdcc`, as a WebDAV share is one of `webdav`
([REMOTE_ASSETS.md](REMOTE_ASSETS.md) §4):

1. **Edit > Asset Servers > Add from Server**, with the server's address
   (`https://assets.studio.local:8443`) and a credential: the server is asked for the libraries
   that login may read (`GET /api/v1`), and each becomes a server here, under its name. Or
   **Add Server** for one library, with the protocol `usdcc` and the library's URL, which ends
   in the library's name: `https://assets.studio.local:8443/api/v1/libraries/show`.
2. **A credential** for it, and under **Logins** the token `usdcc-assetserver users add` printed.
   Every asset server needs one, and a user and password isn't one: **Test** says so.
3. **A name in an environment** that has the server in its stack. The name is what paths say:
   `usdcc://show/Props/Crate/Crate.usd`.

Or the same in the configuration:

```json
{
  "environment": "prod",
  "endpoints": {
    "show": { "scheme": "usdcc", "url": "https://assets.studio.local:8443/api/v1/libraries/show", "credential": "assets" }
  },
  "environments": {
    "prod": { "usdcc": { "show": ["show"] } }
  }
}
```

After that the Open dialog browses it, stages open from it, and the cache, offline mode and
several servers behind one name work as for the other protocols: nothing of that is this
plugin's.

**What differs from the sections above:**

- **Resolving lists a folder whole,** and asks file by file when the server says the folder has
  too many (1,000 unless the server is told otherwise). The server answers `POST /urls` (§5.3,
  §10), and usdcc doesn't ask it yet.
- **`/tree` has no metadata and no thumbnails,** and there's no `/meta`, `/search` or
  `library.json` yet.
- **A file's bytes are checked by nothing but TLS:** the SHA-256 the server knows isn't compared
  after a download.
- **Not there yet:** writing (phase 2), revisions in a path, the feed, a studio's certificate
  authority, and the Asset Browser's Add Server.
- **`usdcc://join…`** is refused by the resolver with a sentence that names Peers, and no server
  is asked.

**What ran, and what didn't.** The server's tests run in CI against RustFS 1.0.7. The protocol's
tests run against a server made up in the test program, and one of them against the real server:
that passes against the server on RustFS in the Linux build of CI. An https server whose store
is plain http is refused, which no test asks. The app's own dialogs weren't tried by hand.

## 16. Open questions

1. ~~**A revision for every change, or publishing as a deliberate step?**~~ Decided 2026-12-12:
   publishing (§6). A save is the newest, and a revision is what someone says is one. A write
   from an S3 tool or a drive has no revision of its own.
2. **Who renders thumbnails on the server's side:** `usdcc_node` workers only, or also artists'
   usdcc that opt in, which have a GPU and are often idle? Workers first; the second is cheap to
   add, as a worker only needs to reach the server and the store.
3. **Logins for drives and S3 tools** (§11): accounts the administrator makes in the store, or
   short-lived ones the server hands out for a token of its own? The first needs nothing from
   us. The second is one login for everything; whether RustFS can do it isn't tried.
4. **Names.** Decided 2026-12-11: the package is `usdcc_assetserver` (`usdcc_assets` is the C++
   library the protocols are built on), and the scheme of its paths is `usdcc://`.
5. **Which stores are promised:** RustFS, tried. A cloud's S3, by its documentation, and tried in
   phase 8. Any other only once it passes the package's test of a store (§14).
6. **The web framework and the S3 library.** Decided 2026-12-11: FastAPI, and no S3 library.
   The signing and the dozen calls are written here, and give the same URLs as the AWS SDK for
   Python does ([ASSET_SERVER_IMPLEMENTATION.md](ASSET_SERVER_IMPLEMENTATION.md) §3.3, §3.4).
7. **One address or two** (§4): the store on a port of its own, or one proxy in front of both.
   And whether a studio wants the store reachable from outside at all.
8. **How fast listings are** (§5.3): the store's, of 100,000 keys, and `/tree`'s. To be measured
   in phase 1 before anything is built to help it.
9. **Hashing before an upload:** usdcc reads a file once more to know its SHA-256. Measured
   (2026-12-11): 2.3 seconds for a file of 1 GB, 440 MB a second, with the plain SHA-256 of
   `usdcc_assets` on one x64 desktop. A file of some GB may still want it done while it's
   written, or with the processor's own SHA instructions, which are several times as fast.
10. **How close to NVIDIA's Omniverse Storage APIs?** They split the same way (files with
    versions, notifications, permissions, thumbnails), are in beta, and have no tags or search
    (checked online). Read them before §5 is fixed; follow them where it costs nothing.
11. **A renderer for thumbnails with no GPU:** which CPU renderer, and how unlike Storm's its
    thumbnails look beside those usdcc made.
12. **Permissions per folder,** or per library only? Per library first. Per folder is a check
    before signing; it wouldn't hold for the store's own accounts (§12).
13. **Folders of 100,000 files in the Asset Browser** (§5.3): a thumbnail for each makes 100,000
    files in one `.asset_info`, and [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) has no numbered sequence
    shown as one item. What these folders hold decides it.
14. **A plain folder as the store, later?** For a studio that won't run a store, or wants its
    library on a share as it is. It would bring back what §17 lists. Not before someone asks.
15. **Files over 5 GB:** uploads in parts, which continue after a dropped connection. Their hash
    in the store isn't one of the whole file (tried), so the server's SHA-256 would be the
    client's word, or a `hash` job's.
16. **How RustFS lasts:** more than one disk, a crash during a write, a full event queue, an
    upgrade. Tried before a studio's library is put into it.

## 17. Not planned

- **Go.** A single binary and faster transfers, against: providers and hooks are written by
  people who write Python, OpenUSD is there in Python, and this repository ships a Python server
  already. With no bytes passing through the server, speed is no reason either.
- **Adopting a server for all of it** (checked online): OpenCloud has a desktop client but no
  place for virtual assets; SFTPGo is AGPL; lakeFS is under the Business Source License since
  September 2026; MinIO's repository is archived. The store is adopted, the server isn't.
- **A plain folder as the store,** for now (§16 #14). It was the plan until 2026-12-08. It needs
  what a store gives for nothing: passing files with ranges and large uploads, a watcher for what
  was written around the server, a store of old revisions, and deciding between two writers.
- **Passing bytes ourselves:** a WebDAV, S3 or SMB side of the server's own. The store has those.
- **A sync command.** `rclone sync` against the store.
- **A mount client of our own.** FUSE is part of Linux only: Windows needs WinFsp installed, macOS
  needs macFUSE or FUSE-T (checked online), the same drivers rclone's drive needs.
- **Anything of RustFS's own** in our code: its console's or its administration's calls. Only S3.
- **The store's keys on an artist's machine** through usdcc.
- **Locks.** A conflict is detected and reported, as today.
- **Branches.** Revisions are a line, and labels point into it.
- **Deltas of files,** or chunks shared between them: whole files, a version each.
- **A database as the truth** ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.4).

## 18. Sources

Checked online on 2026-12-06:

- NVIDIA: [Omniverse's legacy tools](https://developer.nvidia.com/omniverse/legacy-tools),
  [Storage APIs](https://docs.omniverse.nvidia.com/ovstorage/ovstorage-guide/latest/index.html),
  [Nucleus' checkpoints](https://docs.omniverse.nvidia.com/nucleus/latest/config-and-info/version_control.html)
- Servers looked at: [copyparty](https://github.com/9001/copyparty),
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

Checked online on 2026-12-07 and 2026-12-08:

- RustFS: [its S3 side](https://docs.rustfs.com/administration/protocols/s3),
  [event notifications](https://docs.rustfs.com/operations/event-notifications),
  [its WebDAV side](https://docs.rustfs.com/administration/protocols/webdav),
  [release 1.0.7](https://github.com/rustfs/rustfs/releases/tag/1.0.7),
  [1.0 in September 2026](https://dev.to/ethan-carter/rustfs-10-is-ga-after-25-years-whats-actually-production-ready-and-what-isnt-15go),
  [the flaw fixed in its alpha](https://nvd.nist.gov/vuln/detail/CVE-2025-68926)
- AWS, for its own store: [conditional writes](https://docs.aws.amazon.com/AmazonS3/latest/userguide/conditional-writes.html),
  [what ends a presigned URL](https://docs.aws.amazon.com/AmazonS3/latest/userguide/using-presigned-url.html)
- Windows' WebDAV drive: [about 1,000 files listed per folder](https://support.microsoft.com/kb/912152)
- Finder's: [what it asks for](https://sabre.io/dav/clients/finder/),
  [a vendor on its speed](https://www.qnap.com/en/how-to/faq/article/why-is-mac-finder-slow-when-accessing-nas-shared-folders-via-webdav)
- FUSE: [macFUSE 5.1](https://macfuse.github.io/2025/10/30/macfuse-5.1.0.html),
  [FUSE-T](https://github.com/macos-fuse-t/fuse-t), [WinFsp](https://winfsp.dev/)
