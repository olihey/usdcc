# usdcc_assetserver

The asset server of [usdcc](https://github.com/olihey/usdcc): libraries of assets kept in an S3
store, read and written through URLs the server signs. The plan is
[docs/in-progress/ASSET_SERVER.md](https://github.com/olihey/usdcc/blob/master/docs/in-progress/ASSET_SERVER.md), and how
it's built
[docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md](https://github.com/olihey/usdcc/blob/master/docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md).
Setting one up from an empty machine, step by step:
[docs/guides/ASSET_SERVER.md](https://github.com/olihey/usdcc/blob/master/docs/guides/ASSET_SERVER.md).
This page is the reference.

**So far it serves libraries for reading and for writing.** A client lists folders, asks about
files, and is sent to the store for a file with a URL signed for that one file. A save is the
same the other way: the server signs a URL for one file's content, and the client sends the
bytes to the store. Metadata and search come next. usdcc reads a library and saves to it
through `usdcc://` paths (below); `curl` and any HTTP library are clients too. In a browser the
server shows a page of its own (below), with the same files and the server's administration.

Python 3.13 or newer. It depends on FastAPI, uvicorn and httpx, and no S3 library.

In short, with the store running (below):

```
usdcc-assetserver setup --store http://127.0.0.1:9000 --library show --events <the store's webhook>
usdcc-assetserver users add anna --state /var/lib/assetserver --library show
usdcc-assetserver serve --store http://127.0.0.1:9000 --library show --state /var/lib/assetserver
```

## A library

A library is one bucket of the store, with its versions kept and its changes reported.

```
usdcc-assetserver setup --store http://127.0.0.1:9000 --library show \
    --store-keys /etc/usdcc-assetserver/keys.json \
    --events arn:rustfs:sqs:us-east-1:primary:webhook
```

- **`--store`** is the store's S3 address as this machine reaches it: a scheme, a host and
  maybe a port, with no path. A signed URL signs the store's own path, so the store needs a
  host name or a port to itself.
- **`--library`** is 3 to 63 lowercase letters, digits and `-`. It's the bucket's name and the
  name in a path: `usdcc://show/Props/Crate/Crate.usd`. Not `join`, which is an invite link of
  Peers.
- **`--store-keys`** is a JSON file only the server's user can read:
  `{"access_key": "…", "secret_key": "…"}`. Without it the keys are read from
  `USDCC_ASSETSERVER_STORE_ACCESS_KEY` and `USDCC_ASSETSERVER_STORE_SECRET_KEY`. They're never
  an argument.
- **`--events`** is the store's own name for where it posts changes. Without it a new bucket
  reports nothing.
- **`--origin`** is the server's address as a browser has it, `https://assets.studio.local:8443`:
  the store then takes uploads from the server's page there. Once for each address it's opened
  at. The rules the bucket has already stay.
- Doing it again changes nothing: a library made before keeps where it reports to when
  `--events` is left out. What `setup` says at the end is what the store answers, not what was
  asked of it.

## Logins

```
usdcc-assetserver users add anna --state /var/lib/assetserver --library show --may read
usdcc-assetserver users list --state /var/lib/assetserver
usdcc-assetserver users remove anna --state /var/lib/assetserver
```

- **`add` prints a token, once.** The server keeps only its SHA-256, in `users.json` in
  `--state`, so the token can't be shown again: `add` once more makes another for the same user.
- **`--may`** is what the user may do in `--library`, with commas: `read`, `write`, `meta`,
  `labels`, `admin` (which is all of them). `read` when it's left out. `--library '*'` is every
  library. `read`, `write`, `labels` and `admin` are asked for so far: `admin` sets the list of a
  library's labels, and each label says which of `write`, `labels` and `admin` it needs.
- **`admin` in every library** (`--library '*' --may admin`) is running the server: that user
  manages users and libraries on the server's page. The first one is made here.
- **`remove`** takes the user and every token of theirs.
- **The server sees a change at once,** with no restart.

## Labels

```
usdcc-assetserver labels list --store http://127.0.0.1:9000 --library show
usdcc-assetserver labels add review --store http://127.0.0.1:9000 --library show \
    --state /var/lib/assetserver --needs write --description "Ready for the lead to look at"
usdcc-assetserver labels add approved --store … --library show --state … --unique --color green
usdcc-assetserver labels retire client --store … --library show --state …
usdcc-assetserver labels remove client --store … --library show --state …
```

A label is a name on a revision of a file: `Props/Crate/crate.usda@approved`. A library has a
list of the labels it knows, and only those can be put on a revision.

- **The list is in the store,** with the library: `.asset_info/labels.json` in its own folder.
  A library that was given none has `approved`, unique.
- **`add`** puts a label at the end of the list, or changes the one of that name in what's given
  only. A retired one comes back.
  - **`--unique`:** on one revision of a file at a time, so putting it on another moves it.
    `--shared`, as a new one is: on as many as it's put on, and `<file>@<label>` reads the newest.
    A label that's on two revisions of a file isn't made unique.
  - **`--needs`:** the right to put it on and take it off: `write`, `labels` (when left out) or
    `admin`. So anyone who saves may ask for a review, and a lead approves.
  - **`--color`:** `green`, `amber`, `red`, `blue` or `grey`, or `none`.
- **`retire`:** the label stays where it is and is read there, and can be taken off, but isn't
  put on any more. Stages have `@client` in their paths, so a label leaves this way.
- **`remove`** takes one off the list that no revision has. A name is never changed: another
  name is another label.
- **A change scans the store first,** so what it asks about the library's revisions is true
  now. `PUT <library>/labels` does the same change over the API, by the server's index.

## The server

```
usdcc-assetserver serve --store http://127.0.0.1:9000 --library show --state /var/lib/assetserver
```

| Option | |
|---|---|
| `--library` | A library to serve. Once for each. Those added on the page are served too, and it may be left out |
| `--state` | A folder for the index (`index.sqlite`), the logins (`users.json`) and the libraries added on the page (`libraries.json`) |
| `--events` | As for `setup`: where a library made on the page reports its changes |
| `--port`, `--host` | `8443`, and every address |
| `--store-public-url` | The store's address as artists' machines reach it, when it isn't `--store`. It's what signed URLs name |
| `--public-url` | The server's own address as clients reach it, when a proxy is in front |
| `--events-token-file` | A file with the token the store sends with its events. Or `USDCC_ASSETSERVER_EVENTS_TOKEN` |
| `--certfile`, `--keyfile` | For HTTPS without a proxy |
| `--folder-limit` | The most entries of a folder in one answer: `1000` |
| `--scan-hours` | How often the store is scanned for what no event told of: `24`. `0` is never |
| `--log-level` | `info` |

- **Two addresses reach artists' machines:** the server's, and the store's. A signed URL signs
  the store's host and path, so the store needs a host name or a port to itself, and a proxy in
  front of it must pass requests through unchanged.
- **Both https, or both http.** usdcc won't go from an https server to an http store.
- **The index is derived.** Delete `index.sqlite` and the server scans the store when it starts.
  `usdcc-assetserver scan` with the same `--store`, `--library` and `--state` does it now.
- **Without a token for the store's events** the server takes none, and its index only follows
  the store by scans. It says so when it starts.
- **A key that isn't a path** (`a//b`, `folder/`, a name with a backslash) is no file of the
  library: it's in the store, and the server doesn't list it.

## The page

`http://<the server>:8443/` in a browser, or `/ui/`
([docs/done/ASSET_SERVER_WEB.md](https://github.com/olihey/usdcc/blob/master/docs/done/ASSET_SERVER_WEB.md)).
It asks for a token, and keeps it until the tab is closed.

- **Libraries:** folders, files and their revisions; download, upload, remove, publish, and labels,
  each where the token may.
- **Admin > Users:** rights and tokens, for who has `admin` in every library.
- **Admin > Libraries:** new ones, those the store has, scans, and each one's labels. Who has
  `admin` in one library has that one's labels and scan.
- **Uploads go from the browser to the store,** which must allow the page's address: `setup
  --origin`, or **Allow Uploads From This Page** in the menu of a library's row. The store's key must
  be one that may set that on a bucket. With RustFS, `RUSTFS_CORS_ALLOWED_ORIGINS` with the
  page's address is the other way, for every bucket.
- **It's plain files** in `usdcc_assetserver/web`, with nothing to build and nothing loaded from
  another site.

## The API

Under `/api/v1`, with `Authorization: Bearer <token>` on every call. `/docs` on the server is
the same, made from the code, with every field; `/openapi.json` is that for a program.

| Call | Answers |
|---|---|
| `GET /api/v1` | The server's name and version, and each library the caller may use, with its URL and their rights |
| `GET <library>/tree/<folder>` | The folder's entries by name: `name`, `folder`, and for a file `size`, `time`, `etag`, `sha256`, and `labels` when its revisions have some: each label and the newest revision with it. `next` when there are more |
| `…?after=<next>&limit=<n>` | The next page. A page is never more than the server's folder limit |
| `…?whole=1` | Every entry at once, or `400 too_many` when the folder has more than the limit |
| `…?label=<label>` | Only the files with that label on a revision. The folders are all listed |
| `HEAD <library>/files/<path>` | `x-usdcc-kind` (`file` or `folder`), `x-usdcc-size`, `ETag`, `Last-Modified`, `x-usdcc-sha256` |
| `GET <library>/files/<path>` | `307` to a URL of the store's that reads that one file, for five minutes |
| `POST <library>/urls` | For `{"paths": […]}` or `{"folder": "…"}` (every file in it and below): each file's facts and such a URL. With `"download": true`, which goes with `paths`, a browser saves the file under its name, also one the index hasn't heard of yet |
| `POST <library>/uploads` | For `{"files": [{"path", "size", "sha256", "base"}]}`: for each a `url` and `headers` to `PUT` the bytes to the store with, or `exists` when the file is that content already |
| `DELETE <library>/files/<path>` | Removes a file. Its versions stay in the store, under a marker whose `version` is answered |
| `POST <library>/remove` | `{"paths": […]}`, files and folders: removes them (`202`, with an `id`). A folder's revisions stay, and pinned paths go on reading |
| `GET <library>/removes/<id>` | How far that is: `state`, `files`, `removed`, `failed` |
| `POST <library>/move` | `{"from": "…", "to": "…"}`: renames or moves a file (`200`) or a folder (`202`, with an `id`) |
| `GET <library>/moves/<id>` | How far a folder's move is: `state`, `files`, `copied`, `removed`, `failed` |
| `POST <library>/revisions/<file>` | `{"note": "…"}`: publishes the file as its next revision, unless it's as its last one has it. Answers `published`, each revision made (`file`, `revision`, `time`, `by`, `note`, `publish`, `labels`), and `unchanged`, the files that got none: `201` when one was made, `200` when none was |
| `POST <library>/revisions/<folder>` | `{"note": "…", "files": […]}`: publishes every file directly in the folder (not below it, not a name with a dot first) that changed, or only those `files` names. Each gets a revision of its own; they share `publish` |
| `GET <library>/revisions/<file>` | The file's revisions (`file` pinned or not), newest first, each with its labels; `labels`, each label's revisions, newest first; and `file`. None for a file never published; `400 not_a_file` for a folder |
| `PUT <library>/labels/<label>/<file>` | `{"revision": n}`: puts a label of the library's list on that revision. A unique one comes off the revision it was on, which `moved_from` says. Needs the right the label names |
| `DELETE <library>/labels/<label>/<file>` | Takes a label off every revision of the file (`204`), or with `?revision=<n>` off that one. `404` when it wasn't there |
| `GET <library>/labels` | The library's labels in the order they're shown: `name`, `description`, `unique`, `needs`, `color`, `retired`. `etag`, and `listed`, `false` while the library has no list of its own |
| `PUT <library>/labels` | `{"labels": […]}`: the whole list, with `If-Match: <etag>` when there is one already. Needs `admin` |
| `POST <library>/scan` | Starts a scan. Needs `admin` |

And for who runs the server, with `admin` in every library:

| Call | Answers |
|---|---|
| `GET /api/v1/users` | Each user's rights and tokens: `id`, `note`, `made`. Never a token |
| `POST /api/v1/users` | `{"name", "libraries": {"show": ["read"]}, "note"}`: a new user, and their `token`, this once |
| `PUT …/users/<name>/libraries` | `{"libraries": {…}}`: all they may do |
| `POST …/users/<name>/tokens` | `{"note"}`: one more `token`, this once |
| `DELETE …/users/<name>/tokens/<id>` | Takes that one back |
| `DELETE …/users/<name>` | Removes the user and every token of theirs |
| `GET /api/v1/libraries` | Each library's files, last scan, and whether the store reports its changes. With `?origin=<address>`, also whether a page there may upload |
| `POST /api/v1/libraries` | `{"name", "existing", "origin"}`: makes a library, or with `existing` takes a bucket the store has |
| `DELETE <library>` | Takes it off the server. Its bucket stays as it is |
| `POST <library>/allow-uploads` | `{"origin"}`: has the store take uploads from a page at that address |

The last user with `admin` in every library can't be removed or lose it: `409 last_admin`. A
library named with `--library` is taken off there: `409 fixed`.

```
curl --oauth2-bearer "$TOKEN" https://assets.studio.local:8443/api/v1/libraries/show/tree/Props
curl --oauth2-bearer "$TOKEN" -L -O https://assets.studio.local:8443/api/v1/libraries/show/files/Props/Crate/Crate.usd
```

- **The store is asked with no login,** only the URL. `curl -L` leaves the token behind when it
  follows the redirect, as it should: the store refuses a signed URL that comes with one.
- **A URL that has run out** is refused by the store with `403`. Ask the server again.
- **A revision is a file's,** with its own numbers from 1, its own labels and its own history,
  kept beside it in `<folder>/.asset_info/revisions/<name>/`. Only publishing makes one: a save
  changes the newest. A move through `move` takes a file's revisions along; a delete leaves them,
  and publishing that name again goes on from the last number.
- **A pinned path,** `Props/Crate/crate.usda@3` or `…/crate.usda@approved`, reads that revision
  in `files` and `urls`. `HEAD` says which in `x-usdcc-revision`. Only the file's own name is
  pinned, and only a name with a dot before the `@`: `oli@3/x.usda`, `me@studio.txt` and `v@2`
  are plain paths. A pinned path is never written: `400 pinned`. A label on several revisions
  reads the newest of them.
- **A file's labels** are `labels.json` beside its revisions, each label with the revisions that
  have it, and `changed`: who wrote the file last, and when. The store keeps every version of
  it, so those versions are the record of what was put on and taken off. A file with no label
  left is written with none, not deleted.
- **A refusal** is the HTTP status and `{"code": "…", "message": "…"}`, the message a sentence
  for the user: `no_token`, `bad_token`, `not_allowed`, `no_library`, `not_found`, `too_many`,
  `bad_path`, `bad_request`, and for writing `not_a_file`, `not_a_folder`, `too_large`, `exists`,
  `busy`, for revisions `no_revision`, `pinned`, `bad_label`, `empty`, `no_version`, and for
  labels `unknown_label`, `retired`, `bad_color`, `in_use`, `not_unique`, `changed` (`412`).
- **Folders whose name begins with a dot,** as `.asset_info`, aren't among their folder's
  entries. One is listed when it's asked for by its own path, and what's in it is read by path.
- **The SHA-256 is left out while it isn't known:** a file that reached the store without one,
  and that nobody has asked about with `HEAD` yet.

## Saving

The calls above that write need `write` in the library (`users add … --may read,write`).

```
curl --oauth2-bearer "$TOKEN" https://assets.studio.local:8443/api/v1/libraries/show/uploads \
    --json '{"files": [{"path": "Props/Crate/Crate.usd", "size": 1482, "sha256": "<64 hex digits>", "base": "none"}]}'
curl -T Crate.usd -H "<each of the headers answered>" "<the url answered>"
```

- **`base` is what the save is based on:** the ETag the file was opened at, `none` for a file
  that must not be there yet, or `any` to write over whatever is.
- **The bytes go to the store, with no login:** the `url`, and every one of the `headers`
  exactly as answered. They're part of the signature.
- **The store decides.** `200` with the new `ETag` when it took the file. `412` when the file
  isn't at `base` any more: someone saved in between, and nothing was written. `400` when the
  bytes aren't the SHA-256 that was promised. `403` when a header was changed or left out, or the
  URL has run out.
- **Nothing is called afterwards.** The store takes a whole file or none, and tells the server
  of it as it tells of any change.
- **`exists`** is answered in place of a URL when the store has that content at that path
  already, unless `base` is `none`.
- **One upload is up to 5 GiB,** which is what S3 takes in one. An upload in parts isn't signed
  yet: `too_large`.
- **A folder's `.asset_info` is a client's to write,** as any folder is: metadata, thumbnails,
  converted files, each saved with its `base` like any file. Two things in it are the server's
  own, and nothing is written, removed or moved there by a client (`bad_path`):
  - `.asset_info/revisions` of any folder, and everything under it.
  - `.asset_info/labels.json` of the library's own folder.
- **A `.asset_info` goes with its folder only:** it isn't moved by itself, nothing is moved to
  that name, and no file has it. Removed as a folder, it keeps what's the server's.
- **A delete leaves a marker** over the file's versions, and answers its `version`. Removing
  that marker in the store, which any S3 tool can, brings the file back.
- **A move is a copy and a delete in the store for every file.** No bytes pass through the
  server, and S3 has no rename.
  - `to` must be a path nothing has: `409 exists` otherwise.
  - A folder goes with everything under it, the `.asset_info` beside its files too.
  - Every file is copied before any is removed. A copy that fails stops the move, with the
    source as it was and the copies taken back. A delete that fails leaves that file in both
    places, and `failed` names it.
  - A folder's move is kept in the server's memory: a server stopped in the middle leaves what
    it had copied in both places, and the move is asked for again.
  - Files written into the folder while it's being moved stay where they were written.
- **The listing is a moment behind:** the server learns of a save, a delete and a move from the
  store's events. `HEAD` and `GET` of a file ask the store when the index hasn't it yet, so a
  file is read by its path at once; one that was just removed can still be listed for some
  seconds.
- **Who may write to the bucket with an S3 tool still can** (below): the server's permissions
  are for what the server signs.

## From usdcc

A library is a server of the protocol `usdcc` in **Edit > Asset Servers**:

- **Its URL** is the server's address and the library:
  `https://assets.studio.local:8443/api/v1/libraries/show`.
- **Add from Server** there takes the server's address alone, `https://assets.studio.local:8443`,
  and adds every library the token may read, each under its name.
- **Its credential** has the token `users add` printed, under **Logins**. usdcc sends it to the
  server only: the store gets the signed URL and no login.
- **A name in an environment** with that server in its stack is what paths begin with:
  `usdcc://show/Props/Crate/Crate.usd`.

Then File > Open browses the library, and a stage opens from it and from usdcc's cache after
that. A folder with more entries than `--folder-limit` still opens stages, with a question to
the server for each file in it, where a smaller one takes one listing.

Saving a layer that was opened from the library, and saving a stage or a layer to a new path
in it, writes to the library when the login has `write`:

- **A save replaces the version that was opened, and no other.** When someone saved the file in
  between, usdcc says the file changed on the server and writes nothing: reload it, and make
  the changes again. The store decides that, so two people saving at the same moment can't
  both win.
- **A login that may only read finds out when it saves:** the server's refusal is the message.
- **What was saved opens at once,** though the server's listing has it a moment later: usdcc
  goes by the store's own answer to the upload until the server has heard.
- **A file is read twice to save it,** once for its SHA-256 and once to send it. The hash took
  2.3 seconds for a file of 1 GB where it was measured.
- **Delete and move** aren't in usdcc yet: the API has them (above).

## The store

Any S3 store that does what
[docs/in-progress/ASSET_SERVER.md §4.1](https://github.com/olihey/usdcc/blob/master/docs/in-progress/ASSET_SERVER.md)
lists. [RustFS](https://github.com/rustfs/rustfs) 1.0.7 is the one this is tried with, and
`compose.yaml` here starts it. Nothing of RustFS's own is in the code.

What RustFS needs set for its changes to reach the server, as environment variables when it
starts (`primary` is a name of your choosing, and part of `--events`):

| Variable | Value |
|---|---|
| `RUSTFS_NOTIFY_ENABLE` | `true` |
| `RUSTFS_NOTIFY_WEBHOOK_ENABLE_PRIMARY` | `on` |
| `RUSTFS_NOTIFY_WEBHOOK_ENDPOINT_PRIMARY` | `http://<the server>:8443/store-events` |
| `RUSTFS_NOTIFY_WEBHOOK_AUTH_TOKEN_PRIMARY` | A token of your making, which the server is given too (`--events-token-file`) |
| `RUSTFS_OUTBOUND_ALLOW_ORIGINS` | `http://<the server>:8443` |

The last one is easy to miss: RustFS posts to no address on its own machine or network unless
its origin is in that list, and says nothing when it doesn't.

## Tests

```
python -m unittest discover -s tests
```

- **With nothing else,** they run against an S3 store in memory (`tests/fake_store.py`) and
  AWS's published signatures. The API is called as a server calls it, with no socket; `serve`
  is also started once for real, on a port of this machine.
- **With `boto3` installed** (`pip install -r tests/requirements.txt`), the signed URLs are also
  compared with the AWS SDK's.
- **With a store named,** the same tests of the store run against it too, each in a bucket of
  its own that's removed after:

  | Variable | Value |
  |---|---|
  | `USDCC_ASSETSERVER_TEST_STORE` | `http://127.0.0.1:9000` |
  | `USDCC_ASSETSERVER_TEST_STORE_ACCESS_KEY`, `…_SECRET_KEY` | An account that may make and remove buckets |
  | `USDCC_ASSETSERVER_TEST_EVENTS` | `arn:rustfs:sqs:us-east-1:primary:webhook` |
  | `USDCC_ASSETSERVER_TEST_EVENTS_PORT` | The port the store's webhook posts to on this machine |

  The last two are for the tests of the store's events; without them those are skipped. With
  `USDCC_ASSETSERVER_TEST_EVENTS_TOKEN` too, the token that webhook sends, the server itself is
  run on that port and the store reports to it.
- **A store that isn't RustFS** can hold libraries once these pass against it.
- **usdcc's side** is tested in usdcc's own test program (`tests/assets_net_test.cpp` in the
  repository), against a server made up there and, where `USDCC_ASSETSERVER_E2E` and
  `USDCC_ASSETSERVER_E2E_TOKEN` name a library's URL and a token, against this one.

- **The page** is tried in Chrome, with Playwright, against a running server and a store:
  `tests/page/try_page.py` says how.

`ruff check` and `ruff format --check` in this folder, with the settings in `pyproject.toml`.

`tests/store/time_keys.py` isn't a test: it times a folder of 100,000 files on a store and on
the server's index. The workflow runs it when it's started by hand with "time_keys" ticked.
