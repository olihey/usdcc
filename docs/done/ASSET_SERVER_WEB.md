# Asset Server: the web page

A page the asset server serves itself: browse its libraries, put labels on revisions, upload and
remove files, and for an administrator the users and the libraries. It looks like usdcc.

**Status:** planned and built 2026-12-16, all of §7. Tried by hand in a browser built on Chromium
against RustFS 1.0.7 (§6). It replaces
[ASSET_SERVER_IMPLEMENTATION.md](../in-progress/ASSET_SERVER_IMPLEMENTATION.md) §3.8 and §6.4, which had a smaller
page: no uploads, no administration, and only after metadata and search. Using it:
[guides/ASSET_SERVER.md](../guides/ASSET_SERVER.md) §6.1.

## 1. Decisions

- **Served by the asset server,** from its own package. Nothing more to install or run.
- **One more client of `/api/v1`.** Whatever the page can do, a script can do. No calls of its own.
- **Plain HTML, CSS and JavaScript modules. No framework and no build step,** as the render queue's
  page ([src/cpp/node/web](../../src/cpp/node/web)). Several files instead of its one: this page is
  larger, and scripts in files allow a stricter `Content-Security-Policy`.
- **The token is the login,** kept in `sessionStorage`: for the tab, gone when it's closed. No
  cookie, so no other site can act with it.
- **The server still never passes a file's bytes.** The browser sends to and reads from the store
  with signed URLs, as usdcc does.
- **An administrator of the server is who has `admin` on `*`.** No new right. `admin` on one
  library stays what it is: its label list.
- **Taking a library off the server never deletes its bucket.** Deleting one is done in the store.
- **usdcc Dark,** from the stylesheet the other web pages use. Light comes later, for all of them.
- **Not waiting for metadata, search or thumbnails,** which aren't built. The listing is a list, as
  in the Open dialog. They join when they exist.

## 2. What there was, and what it took

| Wanted | Was there | Added |
|---|---|---|
| Browse libraries | `GET /api/v1` (libraries and rights), `/tree` in pages with labels and a filter, `/urls` | The page. A download under the file's name (§5.1) |
| Log in with a token | Bearer tokens, `users.json` | The page |
| Labels on files | `GET revisions/…`, `PUT` and `DELETE labels/…`, `GET` and `PUT labels` | The page |
| Upload | `POST /uploads` signs a `PUT` to the store | The bucket must allow the browser (§5.2). A SHA-256 made in the browser |
| Remove | `DELETE files/…`, one file | Several files or a folder in one call (§5.3) |
| Manage users | The command line: `users add`, `list`, `remove` | An API. Changing rights without a new token, taking back one token (§5.4) |
| Manage libraries | `setup`, and `--library` given when the server starts | An API, and libraries that can change while it runs (§5.5) |
| The look | `usdcc.css`, held equal to the app's theme by `theme_css_test` | Dialogs, menus, a tree, label dots |

Three things that shape the page:

- **A label is on a revision, and an upload isn't one.** A file that was never published can't have
  a label. So the page has **Publish**, and the upload offers it.
- **The index is a moment behind the store,** and with no store events set up it only follows by the
  nightly scan. The page shows what it just wrote or removed itself until the listing agrees.
- **A published file that's removed keeps its revisions,** in `.asset_info` beside it. A
  folder with nothing else in it isn't listed (§5.3).

## 3. The page

### 3.1 Login

The server's address, one field for the token, **Log In**. The page asks `GET /api/v1`: a `401`
shows the server's own sentence. A `401` later, when a token was taken back, returns here.

### 3.2 Browse

```
┌──────────────────────────────────────────────────────────────────────────────┐
│ usdcc assets   Libraries   Admin                            anna    Log Out  │  header
├──────────────┬──────────────────────────────────────┬────────────────────────┤
│ show         │ show / Props / Crate    [Any Label ▾]│ Crate.usd              │
│ ▾ Props      │ [Upload…] [Publish…] [Remove] [⟳]    │ 2.1 MB · 14 Dec 10:15  │
│   ▸ Barrel   ├──────────────────────────────────────┤ [Download] [Copy Path] │
│   ▾ Crate    │ Name         Size   Modified  Labels │────────────────────────│
│ ▸ Chars      │ ▸ tex                                │ Revisions              │
│ matlib       │ ■ Crate.usd  2.1 MB 14 Dec    ● appr…│ 7  anna  ● approved  ⋯ │
│              │   Crate.mtlx 4 KB   12 Dec    ● revi…│ 6  wim   ● review    ⋯ │
│              │                          [Show More] │ 5  anna              ⋯ │
├──────────────┴──────────────────────────────────────┴────────────────────────┤
│ 1 folder, 2 files                                        Uploading 3 of 10 ▓░│  status
└──────────────────────────────────────────────────────────────────────────────┘
```

- **Left:** the libraries the token may read, and their folders, loaded as they're opened.
- **Middle:** the Open dialog's columns and words: Name, Size, Modified, Labels, **Any Label**,
  **Show More**. Folders of 100,000 files are in pages, as there.
- **Right:** the file chosen, its revisions with who, when and note, and a Label menu on each.
- **The address has the place:** `#/show/Props/Crate?file=Crate.usd`. Back works, and a link can be
  sent. The token is never in it.
- **Copy Path** gives `usdcc://show/Props/Crate/Crate.usd`, or with `@7` or `@approved` for a revision.
- **What the token may not do isn't offered.** The server checks it all the same.
- **On a narrow window** the tree folds away and the file chosen is shown below. Phones can read;
  nothing more is promised there.

### 3.3 Labels

As the app's Label menu ([REVISION_LABELS.md](REVISION_LABELS.md) §4.2), with its wording:

- The library's labels in its order, each with its dot and description, checked when it's on.
- **It asks before a change,** and says what happens to pins: "approved moves from revision 5 to 7.
  Paths pinned to @approved read 7 from now on."
- A label whose right the user lacks is greyed out with why. A retired one only comes off.
- **Several files chosen:** a label goes on the newest revision of each. One question, then a
  summary of any that were refused.
- **Never published:** the revisions area says so, and offers **Publish…**.

### 3.4 Upload

- **Upload…, or files and folders dropped on the list.** A dropped folder keeps its structure.
- **A dialog lists them first:** path, size, and **New**, **Replaces** or **Unchanged**. Replacing
  is said before anything is sent.
- **Publish as a revision,** with a note, is a checkbox there, and on by default.
- **A new file is sent with `base: none`, a replacement with the ETag it was listed at.** Someone
  who saved in between is never overwritten: the store answers `412`, and the page asks again.
- **Progress for each file, Cancel, and Retry** for the ones that failed. Four at a time. **Stop** ends what's
  on its way; what got there stays.
- **URLs are asked for just before each file is sent.** They're good for five minutes, and a long
  queue would outlive them.
- **Over 5 GB** is refused in the dialog, as the server does.

### 3.5 Remove

- For the files and folders chosen, after a question that has the count and names the labels on
  them: "Crate.usd has approved on revision 7. Paths pinned to a revision still read."
- **What it is:** the newest is gone from the listing, and the store keeps every version. Bringing
  one back is done in the store, as today. An Undo is for later (§8).

### 3.6 Admin

Shown to who has `admin` somewhere. **Users** and **Libraries** are for the server's administrators;
someone who runs one library gets its **Labels** only.

- **Users:** a list with each one's tokens and rights.
  - **Add User…:** a name and the rights. The token is shown once, with **Copy**.
  - **Rights:** a table, libraries down and `read`, `write`, `labels`, `admin` across, with a row
    for every library (`*`). `meta` is left out until something uses it, and kept where it's set.
  - **Tokens:** what each is for, when it was made, **New Token…**, **Take Back**.
  - **Remove User.** The last administrator can't be removed or lose `admin`.
- **Libraries:** name, files, last scan, whether the store reports its changes, whether the browser
  may upload.
  - **New Library…** makes the bucket. **Add Existing…** takes one that's there.
  - **Scan Now**, **Labels…**, **Take Off This Server**.
- **Labels** of a library: what Manage Labels… has in the app, with the same words.

## 4. The look

- **[usdcc.css](../../src/cpp/ui/resources/theme/usdcc.css) is the base:** its tokens, 11 px type, 20 px
  controls, bars, tables, tabs. `theme_css_test` holds it to usdcc Dark already.
- **A copy in the package.** The server's package takes nothing from the rest of the repository,
  and its Docker image is built from its folder alone. `theme_css_test` gets a check that the two
  are the same, so a change to one can't be forgotten in the other.
- **What's new is in `app.css`,** made of the same tokens: dialogs, menus, the tree, toasts.
- **Icons** are the app's own line icons, drawn as [gen_theme_icons.py](../../tools/gen_theme_icons.py)
  draws them, and the app's icon in the header and the tab.
- **The five label colors** are the app's (`labelColor()`), in the same test.
- **The same words as the app** for the same things: Any Label, Show More, Publish, Manage Labels.
- **The font** is the system's unless Inter is installed, as in the app. No font from another site.

## 5. The server

### 5.1 Serving it

- **`/ui/`,** from `usdcc_assetserver/web/`. `/` sends a browser (`Accept: text/html`) there and
  answers JSON to everyone else, so the store's check and scripts see no difference.
- **`Content-Security-Policy`:** scripts, styles and workers from the page's own address only;
  connections also to the store's public one; no frames. With `nosniff` and `no-referrer`.
- **Everything from the server is put in as text,** never as HTML: file names, notes, users.
- **Downloads** keep their name: `POST /urls` takes `download: true`, which signs S3's
  `response-content-disposition` into the URL. Without it a `.usda` opens as text.

### 5.2 Letting the browser upload

- **The browser asks the store whether the page may send to it** (CORS), as it's another address.
  It must allow `PUT` with `content-type`, `x-amz-checksum-sha256`, `x-amz-meta-by`, `if-match` and
  `if-none-match`, and show the answer's `ETag`.
- **Set on the bucket,** with S3's `PutBucketCors`, by `setup`, by New Library, and for a library
  that's there already by an **Allow Uploads** in its row. It works on every store that has the call.
- **Tried on RustFS 1.0.7** (2026-12-16, macOS, from a page in Chromium with URLs this package signed):

| The store | Uploads from the page | Another site's page |
|---|---|---|
| As it comes | Blocked by the browser | Blocked |
| `PutBucketCors` on the bucket | Work | Refused, `403` |
| `RUSTFS_CORS_ALLOWED_ORIGINS` | Work | Not allowed |

- **Another site's page** was tried as the browser's question alone (the preflight), not from a page.
- **"Work" is all of it:** a new file is taken and its `ETag` read by the page, the same again is
  `412`, other bytes than promised `400`, a replacement at its ETag is taken and at an old one `412`.
  The page can read each of those statuses, so it can say what happened.
- **RustFS's own setting is the way around** for a store whose key may not change a bucket. It allows
  every method and header on every bucket, so the bucket's own rule is the better one.
- **The address allowed is the page's:** `--origin` for `setup`, and from the page its own. A wrong
  one looks like a store that's away, so the page's message names both.
- **`PutBucketCors` replaces the rules that are there.** The bucket's are read first, and ours is
  added beside another's.
- **The SHA-256** is made in a worker, piece by piece, by a small script of our own. The browser's
  own needs the whole file in memory, and isn't there at all on a plain `http://` address.
- **Both https or both http.** A browser refuses an http store from an https page, as usdcc does.

### 5.3 Removing more than one

- **`POST <library>/remove` `{"paths": […]}`,** files and folders. Answers `202` and an id, and
  `GET <library>/removes/<id>` says how far it is. It runs as a move does.
- **A folder's `.asset_info` revisions are left,** so pinned paths go on reading.
- **A folder with nothing but hidden files under it isn't listed.** The index counts what's shown
  beside what's there. Its schema changes, so it scans once at the first start, as with labels.

### 5.4 Users

All need `admin` on `*`.

| Call | What |
|---|---|
| `GET /users` | Names, rights, tokens (id, note, made). Never a hash |
| `POST /users` | A new user with rights, and their first token, answered once |
| `PUT /users/<name>/libraries` | Their rights, whole |
| `POST /users/<name>/tokens` | One token more, with a note |
| `DELETE /users/<name>/tokens/<id>` | That one taken back |
| `DELETE /users/<name>` | The user and all tokens |

- **`users.json` gains an optional `id` and `note` for a token.** Files from before are read as they
  are; a token without an id gets one at the next write.
- **Two programs write that file,** the server and the command line, and each reads, changes and
  writes it whole. A lock file around the change, so neither loses the other's.
- **What the file refuses is a proper answer** over the API, with a status and a code (`BadUsers`).
- **The first administrator** comes from the command line:
  `users add oli --library '*' --may admin`.
- **Every change is logged** with who made it. Never the token.
- **A token taken back** works no more at once, but a URL it was given is good for up to five minutes.

### 5.5 Libraries

| Call | Right | What |
|---|---|---|
| `GET /libraries` | `admin` on `*` | The list of §3.6 |
| `POST /libraries` `{"name", "existing"}` | `admin` on `*` | Makes a bucket, or takes one that's there |
| `DELETE /libraries/<name>` | `admin` on `*` | Off the server. The bucket stays |
| `POST <library>/scan` | `admin` there | A scan now |

- **`POST <library>/allow-uploads` `{"origin"}`,** for who runs the server, is **Allow Uploads From
  This Page** (§5.2). `GET /libraries?origin=` says for each whether that address may.
- **`libraries.json` in `--state`** has those added here. Those of `--library` are served as well,
  shown as set on the command line, and can't be taken off here. `--library` becomes optional.
- **`Libraries` can change while it runs:** a new one is
  scanned in the background and says so until it's done.
- **Making never takes an existing bucket.** `setup` does, and turns on versions and replaces where
  its changes are reported. So `POST` refuses a bucket that's there (`409 exists`) unless
  `existing` says it's meant, and the page says what will be changed.
- **`serve` gets `--events`,** as `setup` has, so a library made here reports its changes.
- **The store's key must be allowed to make buckets.** The design has one that may only use the
  libraries' own ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §12). With such a key New Library says so, and the administrator makes the bucket and uses Add Existing.
- **Rights outlive a library** taken off, and apply again if it's put back. The page says so.

## 6. Code and tests

```
src/usdcc_assetserver/usdcc_assetserver/
  web/            index.html, usdcc.css (the copy), app.css, icons
    js/           app (the address, the login), browse, labels, upload, admin, login
                  api, state, recent (what the listing hasn't heard of), ui, dom
                  sha256, hash_worker
  api/web.py      serving it, and its headers
  api/users.py    §5.4
  api/manage.py   §5.5
  added.py        libraries.json
  removes.py      §5.3
tests/page/try_page.py  the page in Chrome
```

- **In the wheel and the image:** `package-data` in `pyproject.toml`, and `peers_wheel.py` checks that
  the page is in it.
- **Server tests** as the package has them, against the store in memory: every new call with and
  without its right, the last administrator, the two writers of `users.json`, an old `users.json`, a
  library added and taken off while running, the headers, `/` for a browser and for a program.
- **In a browser,** `tests/page/try_page.py`, with Playwright and the CI machine's Chrome against
  RustFS. CORS only shows itself there: log in, upload, publish, put a label on, replace a file
  somebody else saved meanwhile, remove, add a user, use that user's token. A file named
  `<img onerror=…>` is shown as that name.
- **The SHA-256** against the browser's own around every block boundary, in the same script.
- **Tried by hand** (2026-12-16, macOS, Chromium, RustFS 1.0.7 with its reports): what the script
  does, and a dropped folder, a label on several files, the label list, a library made, taken off
  and added again, a token taken back while it was used, and uploads from an address the store
  didn't allow, then did.
- **Not tried:** the script itself, which first runs in CI; Firefox and Safari; https; a store that
  posts no events; files of several gigabytes. Hashing ran at 294 MB a second on that machine.

## 7. Steps

| Step | What | Size | Needs |
|---|---|---|---|
| **0** | Try CORS on RustFS 1.0.7: a signed `PUT` from a page, both ways of §5.2 | Small | |
| **1** | The page: login, browse, download, revisions, labels, publish. `/ui/`, the look, the browser test | Large | |
| **2** | Upload and remove. CORS in `setup`, `compose.yaml` and the guide | Large | 0, 1 |
| **3** | Admin: users, and a library's label list | Medium | 1 |
| **4** | Admin: libraries | Medium | 3 |

All of them are built, in one go.

## 8. Open questions

Built as recommended.

| # | Question | Recommended |
|---|---|---|
| 1 | Who manages users? | `admin` on `*` only. Someone who runs one library giving out rights in it is easy to add later, harder to take back |
| 2 | Stay logged in after the tab is closed? | No. A choice for it would keep the token on the disk, readable by anyone at that machine |
| 3 | Delete a bucket from the page? | No. One wrong click would be a whole library with every version |
| 4 | Publish on by default when uploading? | Yes. Without it a new file can't have a label, and that surprises |

**Later:** Undo for a removal, rename and move (the API has it), tags, search and thumbnails with
phase 2's metadata, changes shown live with phase 4, the light theme, single sign-on with
[ACCOUNTS.md](../planned/ACCOUNTS.md), uploads over 5 GB.

**Not planned:** a 3D view of an asset here ([STAGE_WEB_VIEWER.md](../planned/STAGE_WEB_VIEWER.md) is about that).
