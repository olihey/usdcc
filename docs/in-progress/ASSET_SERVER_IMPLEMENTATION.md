# Asset Server: implementation plan

How [ASSET_SERVER.md](ASSET_SERVER.md) gets built: what's decided and what isn't, then phases 1
and 2 as pull requests with their files and tests, then phases 3 to 8 in outline. The design
itself isn't repeated here; "the design's §n" is a section of that page.

**Status:** written 2026-12-11, revised the same day after a first review. PR 1 is merged (§5.1,
#266): the package, its signing and its side of the store, tested against a store in memory and,
in CI, against RustFS 1.0.7. PR 2 is merged too (§5.2, #268): the index and the API for
reading, tested against the store in memory and, in CI, against RustFS 1.0.7. PR 3 is merged as
well (§5.3, #270): the `usdcc://` protocol in usdcc, tested against a server made up in the test
program and, in CI, against the real server on RustFS 1.0.7. PR 4 is merged like them (§6.1,
#273): uploads, a delete and a move on the server, tested against the store in memory and, in
CI, against RustFS 1.0.7. PR 5 is merged as well (§6.2, #277): saving from usdcc, tested
against a server made up in the test program and, in CI, against the real server on RustFS
1.0.7. PR 6 (§6.3: metadata, search and `library.json`) isn't built. PR 7, the page, was built
larger than planned here, as [ASSET_SERVER_WEB.md](../done/ASSET_SERVER_WEB.md) says (#308). Of phase 3,
revisions and labels are built ([FILE_REVISIONS.md](../done/FILE_REVISIONS.md),
[REVISION_LABELS.md](../done/REVISION_LABELS.md)); phases 4 to 8 are not. "Checked" means read in this
repository on that day,
"checked online" means read on the live page; everything else is an assumption until it's tried.

## 1. Decided

On 2026-12-11:

- **The scheme is `usdcc://`.** Peers' invite links are `usdcc://join/…` and `usdcc://join?…`
  and nothing else (checked: [room.cpp](../../src/cpp/peers/src/room.cpp),
  [frame.py](../../src/usdcc_peers/usdcc_peers/frame.py)), so the two share it when no library is
  named `join`. What follows from it: §3.1.
- **Python 3.13 and up.** It's the Python the build already has (checked,
  [UsdccPython.cmake](../../cmake/modules/UsdccPython.cmake)), so the tests run on it with nothing
  added. What it costs: §3.2.
- **A linter for Python: Ruff,** checking and formatting, set up in the package's own
  `pyproject.toml` and run in its workflow. §3.2.
- **FastAPI** for the API (§3.3), **no S3 library** (§3.4), and **a page the server serves
  itself**, no tray tool (§3.8).

By this plan, unless you say otherwise:

- **setuptools and a pinned `requirements.txt`,** as `usdcc_peers` has (checked).
- **Tests are `unittest`,** as `usdcc_peers`' are, but inside the package (the design's §14),
  since it has to be able to leave the repository.

## 2. To confirm

Each has a recommendation, and the rest of this page assumes them. Those since decided say so
and keep their number.

| # | Question | Recommended | Why |
|---|---|---|---|
| 1 | **Where the library is in a path** | An endpoint is one library: its URL is `https://host:8443/api/v1/libraries/show`, and a path is `usdcc://show/Props/Crate/Crate.usd` | Environments and stacks then work per library (a test library over the production one), and a relative path can't leave its bucket. An endpoint's options aren't part of its cache id (checked, [transport.h](../../src/cpp/assets/include/usdcc/assets/transport.h)), so the library has to be in the URL |
| 2 | **Web framework** (the design's §16 #6) | Decided: FastAPI, served by uvicorn | §3.3 |
| 3 | **S3 library** (the design's §16 #6) | Decided: none. The signing and the dozen calls are written here | §3.4 |
| 4 | **Resolving in a small folder** | One listing when the folder holds up to 1,000 files, a question per file when it holds more | §3.5 |
| 5 | **One address or two** (the design's §16 #7) | Two ports in the README and the compose file; two host names behind the studio's proxy as the other way. Nothing in the code depends on it | §3.6 |
| 6 | **A page in the browser, or a tray tool** | Decided: a page the server serves itself, after phase 2. No tray tool. Built 2026-12-16, before it ([ASSET_SERVER_WEB.md](../done/ASSET_SERVER_WEB.md)) | §3.8 |
| 7 | **`library.json`, and kind, tags and thumbnail in `/tree`** | Phase 2, with `/meta`, not phase 1 | Nothing of the Asset Browser is built (checked: no code reads `.asset_info`), so in phase 1 nothing would ask for them |
| 8 | **Issues and branches** | #250 stays the list of phases; each pull request below gets an issue of its own | A pull request says `Closes #<n>`, and one branch per issue is the rule of [CLAUDE.md](../../CLAUDE.md). Phase 1 alone is three pull requests |
| 9 | **The trial's scripts** (the design's §2.2) | Done: written again from that section's table, as the store's tests of PR 1 | They aren't in the repository (checked), and the design calls them the start of the store's test |
| 10 | **A container image** (the design's §14) | The Dockerfile and compose file now; publishing an image with a release later | No workflow pushes an image today (checked), and `usdcc_peers` ships a Dockerfile only |
| 11 | **Beside issue #263** (asset path actions, in progress on its own branch) | Phases 1 and 2 don't change `transport.h`; `GET /api/v1` reports the user's rights from the start | #263 adds `Transport::call`, `rights` and `Versioning` to that header, and expects the rights from this server. Its phase 4 is this server's commands |

## 3. The decisions, explained

### 3.1 `usdcc://` for assets and for invite links

- **A library can't be named `join`.** `setup` refuses it, and the plugin answers a path that
  starts `usdcc://join` with "that's an invite link of Peers, not a file: Join… in the Peers
  panel takes it".
- **Pasted text is told apart by that word:** Peers' Join dialog takes what starts with
  `usdcc://join/` already (checked,
  [peers_side_panel.cpp](../../src/cpp/ui/src/peers_side_panel.cpp) line 1154); File > Open gets
  everything else.
- **A link that opens.** Once `usdcc://` is registered with the OS, which
  [PEERS.md](../done/PEERS.md) has as "later", one handler sends `join` to Peers and anything else to
  File > Open. The Copy Link of #263 then gives a link a colleague can click.
- **In Asset Servers the protocol is listed as `usdcc`,** beside `webdav` and `s3`.
- **The design says "taken" in three places** (its §2.1, §10 and §16 #4). They're corrected
  with PR 1.
- **Unchanged:** the package is `usdcc_assetserver`, the plugin's folder
  `src/plugins/assetserver`, the build option `USDCC_BUILD_ASSETSERVER`.

### 3.2 Python 3.13 and Ruff

- **The Dockerfile** is `python:3.13-slim`, as the Peers one already is (checked).
- **A studio's own Linux often has an older Python** (Ubuntu 24.04 has 3.12). The README
  installs the server with the container or with `uv tool install`, which brings a Python.
- **The client for scripts** (phase 7, `client.py`) is in the same package, and pipeline
  scripts run inside other programs' Pythons, some older than 3.13 (an assumption: the VFX
  Reference Platform was at 3.11 until 2026). Decided in phase 7: the client may need to be a
  small package of its own with a lower floor. It uses `urllib` only.
- **Ruff** in `src/usdcc_assetserver/pyproject.toml`: `ruff check` and `ruff format --check`
  in the workflow of §4.1, at the release the Script Editor bundles (0.17.1, checked,
  [UsdccRuff.cmake](../../cmake/modules/UsdccRuff.cmake)), so the repository has one Ruff. The
  newest is 0.17.7 (checked online); both move together.
  - **Rules:** pycodestyle, Pyflakes, import order, bugbear, pyupgrade, simplify, async, and
    Bandit's (`S`), which is worth having for a server.
  - **Lines of 120 columns.**
  - **Only this package.** `usdcc_peers` has lines up to 176 columns and has never been
    checked (checked); it, `tools/` and `src/python` are a change of their own, if wanted.

### 3.3 Why FastAPI

The first version of this plan said aiohttp, for one reason: the design asks for few
dependencies, and aiohttp is a server and a client in one install. That reason is weaker than
what FastAPI gives here:

| | aiohttp | FastAPI |
|---|---|---|
| **Installs** (checked online) | aiohttp 3.14 and seven small packages | FastAPI 0.167 with Starlette, Pydantic (its core is compiled, with wheels for 3.13 on the three systems), anyio and four small ones; and uvicorn to serve it, with two more |
| **The API written down** | By hand | `openapi.json` and a page at `/docs`, made from the code |
| **Bodies checked** | By hand | By the types the handlers name: `POST /uploads`, `POST /urls`, `POST /move` |
| **The token check** | A middleware | A dependency a route names, so a route without one is visible in the code |
| **Server-sent events** (phase 4) | A streamed response, written here | Its own `EventSourceResponse`, since 0.135 (checked online) |
| **An HTTP client,** for the store and for webhooks | Its own | `httpx`, one more package, which FastAPI's tests need anyway |

- **The API is the product.** The design's §11 offers it to "any HTTP library", and #263 and
  the page of §3.8 are two more clients. A description that can't drift from the code is worth
  more than three packages.
- **It runs in a container or a `uv` install,** not inside usdcc, so the size of its
  dependencies is paid once on one machine.
- **`usdcc-assetserver serve` starts uvicorn itself,** with `--certfile` and `--keyfile` as the
  hub has: still one command.
- **What stays as it was:** `sqlite3` is synchronous, so the index runs on a thread either way.

### 3.4 Why no S3 library

- **boto3 is 22 MB unpacked,** 20 of them botocore's descriptions of every AWS service (checked
  online, 1.44.23). The server needs one service and about a dozen of its calls.
- **MinIO's client is small, but it can't make the one URL the design rests on** (checked
  online, in its source):
  - Its presigned URLs sign the `host` header and nothing else: the list is fixed in
    `signer.py`, in the release and on its main branch. The upload URL of the design's §5.2
    signs the condition, the hash and the user as headers, which is what stops a client from
    leaving them out (tried, the design's §2.2).
  - Its released `put_object` (7.2.20) can send neither `If-Match` nor a SHA-256, which the
    server needs for its own write of `assets.json`. Its main branch can, but nothing has been
    released since November 2025.
  - It has what's plain: versioning, the bucket's events, versions in a listing.
  - MinIO's server repository is archived (the design's §17); the client's isn't.
- **So: written here.** Signature Version 4 is HMAC-SHA256 over a canonical request, about a
  hundred lines on `hashlib` and `hmac`. The calls are plain HTTPS with `httpx`, and their
  answers are XML that `xml.etree` reads. About 500 lines in all, no dependency, and
  asynchronous like the rest.
- **This repository does it already, in C++:** the `s3://` protocol is HTTP and XML by hand,
  with libcurl signing ([s3_protocol.cpp](../../src/plugins/s3/src/s3_protocol.cpp), checked).
- **What it costs:** the trial of the design's §2.2 was made with boto3, so "tried" has to be
  earned again for our own requests. That's exactly what the store's test of PR 1 is, and it's
  the first thing written.
- **boto3 in the tests only,** as the second opinion: the store's test makes each signed URL
  both ways and compares what the store says. Not installed with the server.

### 3.5 Resolving in a small folder

What happens today, for every protocol (checked,
[lookup.cpp](../../src/cpp/assets/src/lookup.cpp)): when OpenUSD asks whether
`…/Crate/textures/wood.png` exists and which version it is, usdcc lists the folder `textures`
once and keeps the answer. The next forty textures in that folder cost nothing. Only a
protocol that says "I can't list" is asked about each file by itself.

The design says this protocol never lists for resolving (its §5.3), because of the folders
with 100,000 entries: a hundred pages to learn about one file. Taken literally that makes the
usual case slow:

| A stage that uses | Never list | List when small |
|---|---|---|
| 200 items of about 10 files each, in two folders per item | 2,000 requests | 400 requests |
| One file out of a folder of 100,000 | 1 request | 2 requests |

So, in the plugin only:

1. usdcc asks the server for the folder: `GET …/tree/<folder>?whole=1`.
2. Up to 1,000 files: the server answers with all of them, and usdcc has its listing. One
   request for the folder.
3. More than that: the server answers "too many", with no entries. The plugin says "I can't
   list", usdcc remembers that for the folder, and asks about each file it needs with
   `HEAD …/files/<path>`. Each is one row of the index.

- **The 1,000 is the server's setting,** not usdcc's.
- **Where it's worse:** a stage that uses one file of a folder of 900 gets 900 entries, some
  100 KB, to learn about one.
- **The numbers above are arithmetic, not measurements.** A test in PR 3 counts the requests
  of a stage; the 100,000 keys of PR 2 time the other end.
- **Later:** a pinned revision's manifest names every file of the item (the design's §7), so
  phase 3 needs neither for a pinned item.

### 3.6 One address or two

A signed URL names the store, so an artist's machine talks to two programs: the server, and
then the store at whatever address the URL says. That address is signed, so it must be the one
the artist's machine really uses. The server therefore has two settings: `--store`, where it
reaches the store itself (`http://127.0.0.1:9000`), and `--store-public-url`, what it writes
into URLs.

| Setup | Artists reach | For | Against |
|---|---|---|---|
| **Two ports** | `assets.studio.local:8443` and `assets.studio.local:9000` | Nothing else to install: the compose file as it is | Two ports open, and a certificate set up in two programs |
| **Two names, one proxy** | `assets.studio.local` and `store.studio.local`, both on 443 | One port, certificates in one place, which a studio with a proxy has anyway | The proxy must pass requests to the store unchanged: host and path are signed |
| **One name, a path each** (`/store/…`) | One address | It looks simplest | The path is signed. A proxy that removes `/store` breaks every URL. Not offered |

- **Nothing in the code decides between the first two.** The plugin makes the second request
  itself and sends no login with it (§5.3), so both work.
- **Both https or both http.** usdcc refuses to go from an https server to an http store, and
  a browser doesn't show a thumbnail from an http store on an https page (§3.8).
- **Outside the studio:** the question behind the design's §16 #7. Everything the store
  answers is behind a signature, but RustFS is a year old (the design's §4.1), and its S3 port
  on the internet is a second thing to keep patched. Recommended: the server and the store
  inside the studio's network, artists outside over the studio's VPN. A cloud (phase 8) is the
  setup for people who aren't.
- **The store reports to the server** on the machine itself, on neither of these addresses.

### 3.7 What the API hands out

Yes: a URL of the store's own S3 API, signed by the server. The server never passes the file.

```
GET https://assets.studio.local:8443/api/v1/libraries/show/files/Props/Crate/Crate.usd
Authorization: Bearer <the user's token>

307 Temporary Redirect
Location: https://assets.studio.local:9000/show/Props/Crate/Crate.usd
            ?X-Amz-Algorithm=AWS4-HMAC-SHA256
            &X-Amz-Credential=<the server's key id>/20261211/us-east-1/s3/aws4_request
            &X-Amz-Date=20261211T101500Z&X-Amz-Expires=300
            &X-Amz-SignedHeaders=host&X-Amz-Signature=<64 hex digits>
```

- **It's an S3 `GetObject`** of one key in the library's bucket, good for five minutes. Anyone
  who has the URL can make that one request and no other.
- **The store's secret isn't in it,** only the id of the server's key. The user's token isn't
  sent to the store.
- **For a save it's an S3 `PutObject`,** with headers the client must send exactly as given
  (the design's §5.2).
- **`POST /urls`** answers the same URLs as JSON, many at once, for a client that doesn't want
  a redirect.
- **An old revision** is the same URL with `versionId=` (phase 3).

### 3.8 A page in the browser, or a tray tool

Recommended: a page, and no tray tool. The page is built as
[ASSET_SERVER_WEB.md](../done/ASSET_SERVER_WEB.md) says, with uploads and administration, and before
phase 2's metadata: where this section differs, that page holds.

- **Who it's for:** people without usdcc open. A supervisor who wants to see what's in the
  library, a pipeline developer checking what a script did, the administrator.
- **A page costs little.** The server serves one `index.html` with no build step, as
  `usdcc_node`'s queue page is one file ([src/cpp/node/web](../../src/cpp/node/web), checked).
  Nothing to install on any machine, the same on the three systems, and it's only another
  client of the API.
- **What it does, as the phases come:** folders, search, thumbnails, downloads, tags (after
  phase 2); an item's revisions, and moving a label (3); new items as they arrive (4); jobs
  that failed (5).
- **What it doesn't do at first:** uploads. A browser needs the store's permission to send a
  file to another address (CORS, set on the bucket), and has no SHA-256 for a file it can't
  hold in memory. Thumbnails and downloads need neither: an image and a link.
- **The login** is a token typed once and kept for the tab. Single sign-on comes with
  [ACCOUNTS.md](../planned/ACCOUNTS.md).
- **A tray tool is a second program to build, sign, notarize and update on three systems,**
  as usdcc itself is. What it would add over a page:
  - **Dragging an asset into another program.** That needs the file on a disk, which the
    mounted drive of the design's §11 gives with rclone, with nothing built here.
  - **A toast when something changed.** Peers has that (the design's §8.3).
  - **Browsing with thumbnails.** That's the Asset Browser panel (#248), inside usdcc.
- **If one is wanted later,** the cheap way is the Asset Browser's own code as a small window
  of its own, once that panel exists. Not before.

## 4. What the code says that the design didn't know

All checked.

- **Resolving lists a folder, and asks about one file only when the protocol says "not
  supported"** ([lookup.cpp](../../src/cpp/assets/src/lookup.cpp), `lookUp`). That answer is kept
  per folder. So §3.5 needs no change outside the plugin.
- **There's no call for many files at once** in the transport. `POST /urls` has no caller in
  usdcc until a prefetch is built, which is phase 3's "one request for an item" (the design's
  §7).
- **Following the redirect with libcurl isn't enough.** `followRedirects` never goes from https
  to http, and a login is only held back from *another host*
  ([http_client.h](../../src/cpp/assets/include/usdcc/assets/http_client.h)). With one proxy in
  front of both, the bearer token would go to the store with the signed URL. The plugin makes
  the two requests itself.
- **A bearer token is a login already:** a credential with a token is sent as
  `Authorization: Bearer`, and the login form takes one.
- **A new scheme shows up in Asset Servers by itself:** its list is the registered transports
  ([asset_servers_editor.cpp](../../src/cpp/usd/src/asset_servers_editor.cpp) line 122). The Test
  button asks for the root folder through the transport.
- **`usdcc_assets` has no SHA-256.** Qt's is used in the app and Peers, but the protocols don't
  link Qt. Phase 2 adds one.
- **The cache and "saved since I opened it" compare ETags as text.** The store's header has
  quotes around it, its event doesn't. The server answers every ETag as the store's header has
  it, and the plugin never changes one.
- **JSON in a protocol** is OpenUSD's `pxr/base/js`, as
  [config.cpp](../../src/cpp/assets/src/config.cpp) uses.
- **A protocol's tests run against a server inside the test program**
  ([assets_test_server.h](../../tests/assets_test_server.h)). No workflow starts a container today.
- **`assets.json` is two files:** the user's list of servers
  ([config.cpp](../../src/cpp/assets/src/config.cpp) line 412) and, as planned, a library's
  metadata in `.asset_info`. Only the name is shared.
- **This checkout's remote is `origin`,** where [CLAUDE.md](../../CLAUDE.md) says `github`.

## 5. Phase 1: Read

Done when a stage opens in usdcc from a server on RustFS, and a file copied into the bucket with
an S3 tool appears in the Open dialog.

### 5.1 PR 1: the package and the store

No API yet. Written on 2026-12-11 and merged the same day (#266); its issue is #265. Done when
`usdcc-assetserver setup` makes a library on RustFS and the store's tests pass in CI.

```
src/usdcc_assetserver/
  pyproject.toml    with Ruff's settings
  requirements.txt  README.md  Dockerfile  compose.yaml
  usdcc_assetserver/
    __init__.py     __version__, stamped by the wheel script
    __main__.py     setup
    sigv4.py        signing: a URL, and a request of the server's own
    store.py        the one module that knows S3
    library.py      what a library can be called
  tests/
    fake_store.py   an S3 store in memory
    real_store.py   a real one, named by the environment
    test_sigv4.py           against AWS's published examples
    test_sigv4_boto3.py     against the AWS SDK's URLs
    test_store_contract.py  what a store must do, on the fake and on a real one
    test_store_only.py      what only a real one can show
    test_main.py            the command
    requirements.txt        the tests': boto3
.github/workflows/assetserver.yml
```

**What's shown, and how:**

| What | How | Result |
|---|---|---|
| The signing is S3's | The five requests AWS publishes with their signatures | The same signatures |
| Our signed URLs are what was tried in the design's §2.2 | boto3's URL for the same key, second and headers, for reading, a version, and an upload with its hash, condition and user | The same URLs, to the last character |
| The store's side: versions, conditions, hashes, pages, a copy, events, URLs that run out, sixteen writers | 13 tests on the fake | Pass |
| The same on RustFS | The same 13 tests, and 2 more, in CI | 14 passed on the first run; the 15th after the parser read the event as RustFS posts it |
| The command | Against the fake, and installed from its wheel | Pass |
| Ruff | `ruff check`, `ruff format --check` | Clean |

**As built, where it differs from what this section first said:**

- **The fake is an S3 store, not a second class with the same methods.** It answers HTTP as a
  store does, behind httpx's transport for tests: it checks signatures, obeys conditions and
  hashes, keeps versions and hands out events. So the server's real `Store` is what's tested
  everywhere, request by request, and there's one class to keep right.
- **`store.py`** as planned: `sign_get`, `sign_put`, `list_keys` in pages, `versions`, `head`,
  `get_small`, `put_small`, `copy`, `delete`, `make_library`, and `parse_events` for the store's
  posts. A write's base is an ETag, `"none"` or `"any"`, as `POST /uploads` will have it (§6.1).
- **What a user is called goes into the store's metadata escaped:** a header is ASCII.
- **A store's address has no path** (§3.6): `Store` refuses one with a sentence that says why.
- **A library's name** is 3 to 63 lowercase letters, digits and `-`, which is what a bucket and a
  name in a path both allow, and not `join` (§3.1).
- **The store's keys** come from `--store-keys`, a JSON file, or from two environment
  variables, never from an argument. On Linux and macOS a file others can read is warned about.
- **The tests are flat in `tests/`,** not in `tests/store/`: unittest doesn't look into a
  folder that isn't a package. The timing script of §5.2 is what goes into `tests/store/`.
- **The wheel isn't in a release yet:** that's PR 3's, with the script both packages share.

**What was found out about RustFS** (checked online, at its tag 1.0.7; none of it run here):

- **1.0.7 is the newest release,** from 2026-11-26. The image is `rustfs/rustfs:1.0.7`, for
  Linux on x86-64 and ARM, S3 on port 9000. It starts with environment variables alone, which
  is what a service container of a workflow needs.
- **There's a Windows build,** which its documentation calls for development only, and a macOS
  one for Apple Silicon only.
- **Its webhook is five variables** (the package's README has them). The fifth is easy to
  miss: RustFS posts to no address on its own machine or network unless
  `RUSTFS_OUTBOUND_ALLOW_ORIGINS` lists it, and says nothing when it doesn't.
- **The webhook's name in a bucket's settings** is `arn:rustfs:sqs:us-east-1:primary:webhook`,
  which is what `setup --events` takes.
- **A post is one event:** the key escaped as in a form, the ETag without quotes, no size or
  ETag for a delete. Seen in CI on 2026-12-11, and not documented: what a user sent as
  `x-amz-meta-by` is under `userMetadata` by its bare name, `by`; and the SHA-256 isn't with
  the file at all, only among the headers of the request that wrote it, under
  `requestParameters`. `parse_events` reads both. The server's own key and signature are
  blanked there by RustFS.
- **It asks `HEAD /` of the webhook's address** before it posts, and takes any answer.

**CI's first run against RustFS** (2026-12-11): 14 of the 15 tests passed as written. The one
that didn't was the event's metadata and hash, as above; the store did what was asked, and
the parser looked in the wrong place.

- **The container reaches the runner** at `host.docker.internal`, with the origin listed in
  `RUSTFS_OUTBOUND_ALLOW_ORIGINS`.
- **Events kept while the receiver is away** arrive once it's back, well inside the minute the
  test allows.
- **`setup` works against it,** twice over. Its second run showed a fault of our own: made
  again without `--events`, it said the library's changes weren't reported while the store
  still reported them. It now asks the store and says what it answers.
- **`If-Match` on a key that isn't there, a URL that ran out, a dropped signed header, a wrong
  hash:** all refused as the fake refuses them.

**Still not run:**

- **`compose.yaml` and the Dockerfile.**
- **The CTest entry** in [tests/CMakeLists.txt](../../tests/CMakeLists.txt): this worktree has no
  build.

### 5.2 PR 2: the index and the API

Written on 2026-12-11, on top of PR 1, and merged the same day (#268; its issue is #267). Done when `curl` with a token lists a
folder, follows `/files` to the store, and sees a file that an S3 tool put there a second ago:
the workflow has a step that does exactly that, and it passed on RustFS 1.0.7, with the file
listed some seconds after it was put, not one (below).

```
usdcc_assetserver/
  index/__init__.py   the interface
  index/sqlite.py
  library.py          which keys are paths; the store's events and a scan into the index
  auth.py             the users file, tokens, rights
  api/app.py          the application, the token check, how a refusal is said
  api/files.py        info, tree, files, urls
  api/store_events.py
  api/models.py       what goes in and out, as types
  __main__.py         + serve, scan, users
tests/
  api_server.py       a server on the S3 store in memory, for the tests below
  test_index.py  test_auth.py  test_api.py  test_api_events.py  test_main_server.py
  test_server_on_store.py   the server on a real store, which reports to it itself
  test_time_keys.py  store/time_keys.py   100,000 files, timed
```

**The calls,** all under the library's URL, `/api/v1/libraries/<name>`, except the first and
the last two. The package's README has each with its fields.

| Call | Answers |
|---|---|
| `GET /api/v1` | Name, version, what it can do, and each library with its URL and the caller's rights |
| `GET …/tree/<folder>?after=<token>&limit=<n>` | `entries` (name, folder or not, size, time, ETag, SHA-256) and `next`. With `whole=1`: all of them, or `too_many` (§3.5) |
| `HEAD …/files/<path>` | Kind, size, time, ETag and SHA-256, as headers |
| `GET …/files/<path>` | `307` to a signed URL, good for five minutes (§3.7) |
| `POST …/urls` | For a list of paths, or a folder with everything below it: each file's entry and a signed URL |
| `POST /store-events` | The store's, with its own token |
| `GET /docs`, `GET /openapi.json` | The API, described from the code |

**What's shown, and how:**

| What | How | Result |
|---|---|---|
| A folder of 2,500 files pages to the end, by a scan of three of the store's pages | On the store in memory | Pass |
| `whole=1` at the limit and one over | The same | Pass |
| A missing, a wrong and a taken-back token; a library the user may not read | The same | Pass |
| No call of a client's answers without a token | Every call the API describes of itself is asked without one | Pass |
| An event twice, and one that comes late | The same | Pass |
| A delete, and a version brought back by removing the delete's marker | The same | Pass |
| The index deleted and built again equal | Events into one index, a scan into another, compared | Pass |
| A signed URL names the public address, and the store takes it with no login and refuses it with one | The same | Pass |
| `serve` as the command runs it | Started on a port of the machine, asked over HTTP, stopped | Pass |
| The server on RustFS 1.0.7: a file put into the store is listed and read; nothing missed while the server is stopped | `test_server_on_store.py`, in CI | Pass: 126 tests, none skipped |
| `curl` with a token lists a folder, follows `/files` to the store, sees a file boto3 just put there | A step of the workflow, the server run as a process | Pass |
| 100,000 files, timed | `tests/store/time_keys.py`, by hand from the workflow | **Not run.** The script runs on 1,234 files in memory |

**What the first run on RustFS showed:**

- **RustFS sends its webhook's token as `Authorization: Bearer <token>`,** which is what the
  server checks.
- **What the store kept while nothing listened comes at once** when the server starts, also for
  buckets the server doesn't serve. It answers those `200` and applies nothing.
- **A write was listed 4.4 seconds after it was made,** in the one run that shows it, where the
  server had started a second before. Whether a store whose receiver was never away is quicker
  isn't measured. A file is read by its path at once all the same: `/files` asks the store
  for what the index hasn't.
- **A file put by an S3 tool with no checksum has no SHA-256,** in the listing or anywhere:
  the store never had one. Phase 2's upload always sends it.

**As built, where it's more than or other than what this section first said:**

- **The index,** one SQLite file in `--state`, in WAL mode, as planned: `files`, `folders` with
  both counts, `seen_events`, `state`. A file of another schema is emptied and scanned again.
- **An event that's older than what's known of its file is dropped,** not only one that comes
  twice. `seen_events` keeps the last sequencer applied per file, and a delete leaves its row
  there for a day, so a write that arrives after the delete that followed it doesn't bring the
  file back.
- **A delete's event doesn't say what's left.** It's a marker over the file, or one version
  gone, and then an older one is the newest again. The server asks the store with one `HEAD`.
  While the store can't be asked the event is answered `502` or `503`, and the store posts it
  again.
- **A scan beside events:** what an event has told of since the scan began is left as the
  event said, by a page of the scan and by its sweep at the end. The tests caught the sweep
  removing a file whose event came in the clock's same moment as the scan began.
- **A scan doesn't know versions or hashes:** a listing has neither. A file whose size and ETag
  are as the index has them keeps what an event said of it.
- **A key that's no path is no file of the library:** `a//b`, `folder/`, `../a`, a name with a
  backslash or a control character. It stays in the store and isn't listed.
- **A page's token** is the last entry's name with whether it was a folder, since the store
  allows a file and a folder of one name. Folders come before files of that name.
- **`HEAD /files` has the size in `x-usdcc-size`,** not `Content-Length`: the `GET` of the same
  path is a redirect with no body, and a proxy may hold a `HEAD` to that.
- **A file the index hasn't heard of yet** is asked of the store, for `GET` and `HEAD` of
  `/files`: the index is a moment behind (§9). `/tree` and `/urls` answer from the index alone.
- **A hash the index hasn't** is asked of the store by `HEAD /files`, once per file and content.
- **`too_many` is a `400`** with that code. A status of its own would say less.
- **`/` answers anyone** with the server's name and where its API is: the store asks `HEAD /`
  before it posts.
- **Logins:** `users.json` in `--state`, as planned; `users add`, `list`, `remove`. `add` prints
  the token alone, so a script can take it. The server reads the file again when it changes.
- **A user with no right in a library** isn't told it exists by `GET /api/v1`; asked for by
  name, it's `403`.
- **`serve --library`** names what's served, once for each: the store's keys may open other
  buckets. `--public-url` is the server's own address behind a proxy, for the URLs of
  `GET /api/v1`.
- **The first scan is done before the port opens,** so no client sees half an index. The store
  keeps its events meanwhile.
- **`usdcc-assetserver scan`** is another process on the same index file, so the scan's number
  is kept in the file.
- **The store's own words don't reach a client:** a refusal by the store is `502` with a
  sentence of ours, and the store's goes to the log.
- **`/docs` loads its page's script from a CDN,** as FastAPI's does. On a network with no way
  out it's blank; `/openapi.json` is all there.
- **Not done here:** the nightly scan is every `--scan-hours` from the start, not at night.

### 5.3 PR 3: the protocol in usdcc

Written on 2026-12-11, on top of PR 2, and merged on 2026-12-12 (#270; its issue is #269). Done
when File > Open browses the server, a stage with textures opens from it, opens again from the
cache with no download, and the same works against the real server and RustFS in CI.

- **`src/plugins/assetserver/`:** `CMakeLists.txt` with `usdcc_add_asset_protocol` and
  `SCHEMES usdcc`, and `assetserver_protocol.cpp`. Named servers only, no address form: every
  server needs a login.
- **In [CMakeLists.txt](../../CMakeLists.txt):** a `usdcc_feature(ASSETSERVER …)` after S3's (line
  322) and its `add_subdirectory` (line 392). In
  [tests/CMakeLists.txt](../../tests/CMakeLists.txt): its directory for `usdcc_assets_tests` (line
  604).
- **The transport:**

| Call | Does |
|---|---|
| `stat` | `HEAD …/files/<path>` |
| `listPage`, `canList` | `GET …/tree/<folder>`, a page each; `next` is the token |
| `list` | `GET …/tree/<folder>?whole=1`. "Too many": "not supported", and resolving asks `stat` (§3.5) |
| `fetch` | `GET …/files/<path>` with the token and no redirect followed; then the `Location` with no login, into the file. A `403` from the store: the server is asked once more |
| `put`, `canPut` | Phase 2 (§6.2) |

- **The store gets no login in any setup:** the second request is built without one, so both
  setups of §3.6 work.
- **An https server that signs an http store** is refused with a sentence that says so, not
  followed.
- **`usdcc://join…`** is answered as §3.1 says, and never sent to a server.
- **Tests, in the test program:** `AssetServerFake` in `assets_test_server`: the API over a
  folder on one port, the store on another. The store refuses a request that carries an
  `Authorization` header or no signature. Cases: a stage through `UsdStage::Open`; a folder of
  1,500 files resolves by `stat` and one of 10 by one listing, with the requests counted; a URL
  that ran out is asked for again once; a wrong token is "not allowed"; a second open downloads
  nothing; an invite link; an entry in Asset Servers and its Test button.
- **Tests against the real thing:** a few of the same cases run when `USDCC_ASSETSERVER_E2E` is
  set. The Linux job of `build.yml` starts the compose file, imports a folder of `test_data` and
  sets it.
- **The wheel:** [tools/ci/peers_wheel.py](../../tools/ci/peers_wheel.py) takes the package as an
  argument (it names `usdcc_peers` and its two commands today), and `release.yml` gets a second
  job like `peers-wheel`, on Python 3.13. [RELEASE.md](../RELEASE.md) §4 says so.
- **Docs:** "Phase 1 as built" in the design, as [REMOTE_ASSETS.md](REMOTE_ASSETS.md) §13 has;
  the scheme in [docs/README.md](../README.md) and [PEERS.md](../done/PEERS.md) §5.3; the changelog.

**As built (2026-12-11, issue #269), where it's more than or other than what this section first said:**

- **The plugin's id is `org.usdcc.assetserver`,** its option `USDCC_BUILD_ASSETSERVER`, on
  unless turned off, and its folder `plugins/assetserver`. It needed no change in `usdcc_assets`
  and none in the Asset Servers editor, which offers every protocol that has a transport.
- **A refusal is read from the server's JSON,** not only from its status: `too_many` is "not
  supported", which is what makes resolving ask file by file (§3.5); `not_a_folder`,
  `not_a_file` and `bad_path` are "missing"; anything else goes by its status, with the server's
  own sentence as the message. A `401` also says which of the two it is: the server has no
  credential in Asset Servers, or nothing is saved under the one it has.
- **An answer that isn't an asset server's** (a `200` where a redirect belongs, a listing with no
  `entries`) is an error that asks whether the URL is a library's.
- **The store's errors name the store,** by its address without the signed query: a signature
  never reaches a log or a message.
- **`fetch` sends `If-None-Match` to the store** when it has an ETag, and takes the entry it
  returns from the store's own answer.
- **The tests are in `tests/assets_net_test.cpp`,** not a file of their own, for the fixtures
  that are local to it. Seven: listing, `stat` and `fetch` with the refusals; a stage that opens,
  opens again from the cache with no download and no URL asked for, and downloads the one file
  that changed; resolving a folder of ten by one listing and one of 1,500 by a refused listing and
  a `HEAD` per file, with the requests counted, and browsing the 1,500 in two pages; a URL that
  ran out, asked for again once, and one refused twice; invite links, with no request made; the
  editor's Test button; and the one against a real server. Sending the token to the store on
  purpose makes nine of their checks fail, so they'd notice.
- **Against the real thing:** `assets_assetserver_against_a_real_server` runs when
  `USDCC_ASSETSERVER_E2E` (a library's URL) and `USDCC_ASSETSERVER_E2E_TOKEN` are set, on the
  library of [test_data/assetserver](../../test_data/assetserver). The Linux x64 job of `build.yml`
  brings up the compose file, makes a login, puts that folder into the bucket with `aws s3 cp`
  (around the server, so it's also the store's events that are tried) and sets the two. On the
  machine this was written on it passed against the real server on the tests' S3 store in
  memory, served on a port. `assetserver.yml` has a `compose` job too, which also takes the
  stack down and up again and looks for the login.
- **The pull request's first run (2026-12-11, RustFS 1.0.7):** all of it passed. The compose
  file came up, for the first time anywhere. The five files put into the bucket with `aws s3 cp`
  were listed by the server, and the protocol's test read them from usdcc on Linux: the listing,
  `stat`, a fetch through a signed URL, `304` from the store for the ETag it has, a wrong token,
  and a stage that opens in five downloads and again in none. clang-tidy found nothing in the
  five files it checked.
- **Not tested: an https server that signs an http store.** The refusal is written, and the test
  program has no server with TLS to ask.
- **Not tried by hand:** File > Open and the Asset Servers dialog in the app. The same calls are
  what the tests make.
- **The wheel:** `tools/ci/peers_wheel.py --package usdcc_assetserver`, and `usdcc_peers` when
  none is named. `release.yml` has `assetserver-wheel`; `assetserver.yml` builds and checks the
  wheel on every change of the package, as `build.yml` does for `usdcc_peers`. Both wheels were
  built and installed with it on Windows.
- **No line in the changelog:** its sections are written when a release is made, from the pull
  requests merged since ([RELEASE.md](../RELEASE.md) §8).

### 5.4 Not in phase 1

Saving, metadata, search, `library.json`, the page of §3.8, revisions and `@<n>`, the change
feed, a studio's certificate authority (on Windows a CA in the system's store is trusted
already, never tried), `POST /urls` from usdcc.

## 6. Phase 2: Write and metadata

Done when Save in usdcc writes to the server, a second writer is refused, and a tag set through
the API is in the bucket's `assets.json`.

### 6.1 PR 4: uploads, delete and move on the server

Written on 2026-12-11, on top of PR 3, and merged on 2026-12-12 (#273; its issue is #272).

- **`api/uploads.py`:** `POST …/uploads` with a list of `{path, size, sha256, base}`. `base` is an
  ETag, "none" or "any". The answer per file: `{url, headers}`, or `{exists: true}` when the
  index has that hash at that path.
- **Rights:** `write` is checked before anything is signed.
- **`DELETE …/files/<path>` and `POST …/move`:** the server's own calls to the store, file by
  file. A move of a folder answers at once with a job's id and reports as it goes: 100,000 files
  are 100,000 copies (the design's §5.2).
- **The index learns of all of it from the store's events,** not from the call that caused it:
  one path for a save from usdcc and a copy with an S3 tool.
- **Tests:** two uploads on one base, one `412`; content that isn't what was promised; a changed
  header; a file that's there already; a user without `write`; a delete brought back by removing
  its marker.

**As built (2026-12-11, issue #272), where it's more than or other than what this section first said:**

- **`POST …/uploads` takes `{"files": […]}`** and answers `{"files": […], "expires": 300}`, one
  answer per file in the order asked. Everything is checked before anything is signed: one file
  that can't be written refuses the call.
- **`exists` is the store's word, not the index's.** The index says the hash is there, and the
  store is then asked: the index is a moment behind, and a file that someone changed since
  would otherwise be called saved when it isn't. It comes with the file's ETag, which a client's
  cache wants. Not for `base: "none"`: a file that must not be there yet is the store's to
  refuse.
- **`size` isn't signed.** It's checked against 5 GiB, the most S3 takes in one upload, and
  that's all: the hash already holds the client to the content.
- **A file where a folder is, or under a file,** is refused (`not_a_file`, `not_a_folder`), by
  the index. S3 would take both keys, and a library is laid out like a folder.
- **The server's own in a `.asset_info`** is the folder `revisions` and, in the library's own
  folder, `labels.json`: no upload, delete or move by a client into, out of or of those
  (`labels.is_own`). The rest of a `.asset_info`, and any other folder whose name begins with a
  dot, is written as any folder is (2026-12-18; until then all of them were the server's). A
  `.asset_info` isn't moved by itself and nothing is moved to that name, or a move would make
  revisions; inside a folder that's moved, it moves with it. A remove of one leaves what's the
  server's.
- **`DELETE` is for a file,** asked of the store and not the index, and answers the marker's
  version. A folder isn't removed by one call: nothing in usdcc asks for that yet, and it's a
  job as a move is.
- **`POST …/move` takes `{"from", "to"}`.** A file is moved before the answer. A folder's move
  answers `202` with an id, and `GET …/moves/<id>` reports `state`, `files`, `copied`, `removed`
  and `failed`. The name is `moves` and not `jobs`, which are the workers' (the design's §8.5).
- **Every file is copied before any is removed,** eight at once. A copy that fails stops the
  move, takes the copies back and leaves the source as it was. A delete that fails leaves that
  file in both places and says which.
- **`to` must be free,** asked of the store: `409 exists`. Two moves that touch the same paths
  don't run at once: `409 busy`.
- **Moves are in memory.** A server stopped in the middle fails its moves, and what was copied
  stays in both places. Written down in the README; a move that survives a restart is with the
  job queue of phase 5.
- **A copy keeps who wrote the file** (`x-amz-meta-by`), as S3 copies metadata. Who moved it is
  nowhere yet: the events of phase 4 are where that belongs.
- **`can` in `GET /api/v1` has `write`.**
- **Tests:** 19 on the store in memory (`tests/test_api_writing.py`), the plan's six among them,
  and a folder's move held at its first copy so a running one can be asked about. Two more run
  on a real store (`tests/test_server_on_store.py`), and the workflow's curl step saves, reads
  back, renames and removes a file. With real `curl` against the server on the store in memory,
  on the machine this was written on: other content `400`, the content `200`, once more `412`.
- **The pull request's first run (2026-12-11, RustFS 1.0.7):** all 147 tests passed with none
  skipped, the two on the real store among them, and so did the curl step.
- **The CI step waits for a `404`** after a move and a delete: the index answers for a removed
  file until the store's event comes, some seconds (§5.2's first run).

### 6.2 PR 5: saving from usdcc

- **A SHA-256 in `usdcc_assets`:** a small one of our own in `hash.h`, read from the file in
  blocks. Timed on a file of 1 GB (the design's §16 #9).
- **`put` in the plugin:** hash, `POST …/uploads`, then the upload to the store with the headers
  it was given and no login. `412` is a conflict, which usdcc reports already
  ([caching_resolver.cpp](../../src/cpp/assets/src/caching_resolver.cpp) line 180). The new ETag is
  the store's answer, unchanged.
- **Tests:** in the fake, and against the real server: save, save again, save over someone
  else's change, save a new file where one appeared.
- **Not here:** delete and move in usdcc. The transport has no call for them, and the first
  place that needs them is the Asset Browser.

**As built (2026-12-11, issue #276), where it's more than or other than what this section first said:**

- **`hash.h` in `usdcc_assets`:** `Sha256`, `sha256Hex` and `sha256HexOfFile`, which reads in
  blocks of 1 MB and can be cancelled. Plain C++, with no instructions of one processor's.
  **Timed:** 2.3 seconds for a file of 1 GB (440 MB a second) on the x64 desktop this was
  written on, twice over. Tested against FIPS 180-4's examples and Python's `hashlib` around
  the edges of a block.
- **`put` is two requests,** as `fetch` is: `POST …/uploads` with the login, then the `PUT` to
  the store with the URL and every header the server answered, and no login. A URL the store
  refuses with `403` is asked for again, once.
- **`knownEtag` is `base` as it is:** empty is `none`, `*` is `any`, anything else the ETag,
  unchanged. The ETag `put` returns is the store's answer to the `PUT`, unchanged.
- **`exists`** is a save with nothing sent: the answer's ETag is the new version.
- **What a refusal becomes.** The store's `412` and `409` are a conflict, with its own code in
  the message. A login without `write` is "not allowed", in the server's sentence. A path that
  can't be saved to (`bad_path`, `not_a_file`, `not_a_folder`, `too_large`) is an error, in the
  server's sentence. A `404` or `405` for `/uploads` is "not supported": a server from before
  it took saves.
- **`canPut` is true for the protocol,** not for a login: a user who may only read is told
  when they save, not before. The transport has no way to ask per server, and `GET /api/v1`
  doesn't say what a token may do yet.
- **The index a moment behind (§9), and what was done about it.** After a save usdcc forgets
  its answers for the path and asks again, and the server's listing still has the file as it
  was, or not at all: a stage saved and reloaded would have opened the version before, from the
  cache. So the plugin remembers what it saved (`Saved`), and corrects what the server says of
  that file:
  - The ETag from before the save, or no file where a new one was saved: the server hasn't
    heard, and the answer is what was saved. A folder that only exists through such a file is
    there too.
  - The ETag that was saved, in a listing: the server has heard, and the save is forgotten.
    Not when a file is asked about by itself: the server answers a file its index doesn't know
    from the store, which says nothing about the index.
  - Any other ETag: someone saved after, and the server's word stands.
  - For a minute at most. A store's event that never comes is repaired by the server's scan
    (§9), and isn't covered up for longer.
  - In this process only: another usdcc, and usdcc started again, see the listing as it is.
  - In a folder listed in several pages, a new file appears when the server has heard: there's
    no telling which page a name belongs to.
- **Someone else's save while the server hasn't heard** isn't seen until it has, as before. It
  can't be saved over: the store holds the save to the version usdcc has.
- **Tests, in the test program:** `AssetServerFake` signs uploads and its store takes them: it
  refuses a `PUT` whose headers aren't the ones signed, whose condition doesn't hold and whose
  body isn't the content promised, and its index can be held a moment behind. Three tests on
  it: the transport's `put` with every refusal; layers saved, exported and saved over
  themselves, with the checks WebDAV and S3 share; and saving while the server hasn't heard.
  The SHA-256 has one of its own.
- **Do the tests notice?** With what was saved never remembered, 11 checks fail; with the login
  sent to the store, 45; with the condition left out, 21.
- **Against the real thing:** `assets_assetserver_saves_to_a_real_server`, when
  `USDCC_ASSETSERVER_E2E` is set: save, open at once, save again, save over a version it isn't,
  save over someone else's change, save a new file where one appeared, other content than was
  promised, the server's own listing once it has heard, and a layer exported and saved over
  itself. The login the Linux job makes has `write` now. On the machine this was written on it
  passed against the real server on the tests' S3 store in memory, served on a port, its events
  delivered a second late. **It hasn't run against RustFS.**
- **Not run where this was written:** clang-tidy, and the build on Linux and macOS. CI runs
  them.
- **Not tried by hand:** File > Save in the app. `ArWritableAsset` is what the tests write
  through, as Sdf does.

### 6.3 PR 6: metadata, search, `library.json`

- **The index gains `items`:** what [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.2 calls an item, its
  kind, name and tags, read from each `.asset_info/assets.json` when its event comes.
- **`GET` and `PATCH …/meta/<path>`:** the patch is a JSON Merge Patch. The server reads the
  file, applies it, writes with `If-Match`, and does it again on a `412`.
- **`GET …/search`:** by text, tag, kind and folder, with SQLite's full-text index where the
  Python has it (an assumption) and `LIKE` where it doesn't.
- **`/tree` entries gain** kind, name, tags and thumbnail for an item.
- **`GET …/library.json`:** [ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.6 describes it in words only.
  Its format is fixed here, in that page, before it's answered.
- **Tests:** two taggers at once, both kept; a tag from a folder above; an `assets.json` edited
  with an S3 tool is in the index.

### 6.4 PR 7: the page

Built before PR 6 and larger than this, by [ASSET_SERVER_WEB.md](../done/ASSET_SERVER_WEB.md): a list in
place of thumbnails, no tags and no search until PR 6 has them, and uploads, labels and
administration. What was planned here:

- **`usdcc_assetserver/web/index.html`,** one file: its script and styles inside it, nothing
  loaded from another site. Served at `/`, and in the wheel.
- **What it shows:** the libraries the token may read; a folder as a grid of thumbnails, page by
  page; search; an item with its files, tags and a download link; tags edited where the token
  may.
- **Thumbnails and downloads** are signed URLs from `POST …/urls`, used as an image's address
  and a link's.
- **The token** is typed into the page and kept for the tab only. A `Content-Security-Policy`
  that allows the page's own script and images from the store, nothing else.
- **Tests:** the page is served with that header; a script in CI opens it in a headless browser
  against the fake, lists a folder and edits a tag.

## 7. Phases 3 to 8

One or two pull requests each, planned in detail when the one before is merged.

| Phase | Server | usdcc | Before it starts |
|---|---|---|---|
| **3. Revisions** | `revisions.py`: a manifest per published file (per item as first written, per file since [FILE_REVISIONS.md](../done/FILE_REVISIONS.md)), in `.asset_info/revisions/`; labels; `@<n>` and `@<label>` resolved in `/files`, `/tree`, `/urls`; what's kept. Written 2026-12-12 but for what's kept (below) | `@<n>` kept in a path; a pinned file is never asked about again; an item's files fetched together with `POST /urls` | How `@` is written (below); #263's `Versioning`, which is where the plugin says how a pin sits in a path; the design's §16 #1 |
| **4. Events** | `events.py`: the log (not derived, so its own table), `/changes`, `/events`, rules, hooks, webhooks | A listener per server; answers forgotten from outside the resolver; the offer to reload; a studio's CA in settings and the studio config | Whether the listener is in `usdcc_assets` (no Qt) or in `usdcc_usd` |
| **5. Tasks** | `queue/`: jobs in the SQLite file, leases, retries, a job's name (the design's §8.6) | `usdcc_node worker` in [src/cpp/node](../../src/cpp/node): `hash` first (needs no USD), then `thumbnail`, `describe`, `convert` | The Asset Browser's thumbnail generator ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §4.2), which the worker shares; the design's §16 #2, #11 |
| **6. Virtual assets** | `providers.py`, their bucket, made at the first `stat` | Nothing | [PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md) §4, for the shape both share |
| **7. Other tools** | `client.py` and its command line, on `urllib` alone, and which Pythons it runs on (§3.2); the design's §11 tried on the three systems | Nothing | The design's §16 #3 |
| **8. In a cloud** | The store's test against a cloud's S3; the other envelope of its events | Nothing | An account to try it in |

- **`@` in an asset path:** a `.usda` file writes a path that contains `@` between `@@@`, not
  `@` (an assumption from OpenUSD's file format, to be tried in a layer, a reference and a
  texture path). It's legal, but it's what every artist who opens the file in a text editor
  sees. Tried before the design's §6 is final.
- **Phase 3 as written** (#250): publishing is deliberate (the design's §16 #1), so no timer.
  `POST revisions/<item>` writes the manifest from the index's rows (each file's `versionId`,
  `sha256` from a `HEAD` where the index has none); `GET revisions/<item>` lists them, newest
  first, with the labels. `PUT`/`DELETE labels/<label>/<item>` need the `labels` right. A path
  is pinned at its first segment `name@<n>` or `name@<label>` whose plain folder isn't there;
  `/tree`, `HEAD` and `GET /files`, and `/urls` read the manifest for it (cached; a manifest
  doesn't change). Uploads, delete and move refuse one. Not yet: what's kept, and a revision
  strip on the page. Tests: `tests/test_api_revisions.py`, on the store in memory.
- **usdcc's side** (#263's phase 4): `GET revisions/<path>` takes a file or folder anywhere in
  an item, and answers which item it is, so the client pins where the server reads. The
  protocol's `Versioning`, its calls and its rights, and the app's Publish, Approve, Move Label,
  Show History and Copy Link: [ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md) §4.4.
- **Phase 4's hooks and phase 5's jobs both wait for quiet.** The timer is built in phase 4, as
  phase 3 needed none.
- **The page of §6.4 grows with each:** revisions and labels with 3, live with 4, jobs with 5.

## 8. Order and size

| PR | What | Size | Needs |
|---|---|---|---|
| 1 | The package and the store | Medium | Written (§5.1) |
| 2 | The index and the API | Large | Written (§5.2) |
| 3 | The protocol in usdcc | Medium | Written (§5.3) |
| 4 | Uploads, delete, move | Medium | Written (§6.1) |
| 5 | Saving from usdcc | Small | Written (§6.2) |
| 6 | Metadata, search, `library.json` | Medium | PR 2 |
| 7 | The page | Large | Written ([ASSET_SERVER_WEB.md](../done/ASSET_SERVER_WEB.md)) |

PRs 3 and 4 don't touch the same files and can be worked on at the same time, as can 5 and 6.

## 9. What could go wrong

- **RustFS is young** (the design's §4.1, §16 #16). The store's test is what notices a release
  that behaves differently, so the pinned release only moves when it passes.
- **Our own signing is wrong in a way one store forgives and another doesn't.** AWS's published
  examples are in `test_sigv4.py`, boto3 is the second opinion in the store's test (§3.4), and
  phase 8 runs both against a cloud's store.
- **An event that never comes.** The nightly scan is the only repair. Until phase 4 nothing
  else depends on events being prompt.
- **The index a moment behind the store** (the design's §5.2): usdcc saves, then lists, and
  doesn't see its file. The plugin already has the new ETag from the store; a test in PR 5 saves
  and reopens at once. Done in §6.2: the plugin answers for what it saved until the server has
  heard.
- **Clocks:** a signed URL is good from the server's clock, checked by the store's. On one
  machine they're one clock; on two, five minutes leaves little room.
- **A proxy that rewrites the path** in front of the store breaks every signature (§3.6). The
  README says to give the store a host name of its own.
