# File Revisions (plan)

Revisions on the asset server belong to a file, not to the folder it's in. Today an item (a
folder) is published as a whole and a path pins the folder: `usdcc://show/oli@approved/test.usda`.
This plan changes that to a pin on the file itself: `usdcc://show/oli/test.usda@approved`, with
revisions, labels and history per file. It changes the asset server
([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6) and usdcc's side of it
([ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) §4.4).

**Status:** planned and built 2026-12-14. The decisions in §1 are the user's, from that day.
[ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6 and [ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) §4.4
now say what was built; §8 here says where it differs from the plan.

## 1. Decisions

- **A revision is a file's.** Each file has its own numbers from 1, its own labels and its own
  history. There are no items in the revision sense any more: no folder has revisions, and no
  path pins a folder. (Items stay what the Asset Browser shows, [ASSET_BROWSER.md](../in-progress/ASSET_BROWSER.md)
  §8.2: a kind, a name, tags, a thumbnail. They just don't carry revisions.)
- **Made on Publish,** as now: a deliberate step with a note. A save changes the newest only.
  Publishing one file, or several at once, makes a revision of each that changed since its last
  revision.
- **The pin follows the whole name:** `oli/test.usda@3`, `oli/test.usda@approved`. A name whose
  `@` is followed by a dot or by nothing that's a pin (`me@studio.txt`, `wood@2.png`) is a plain
  file, as now.
- **A pinned file's references get the newest.** `./geo.usdc` in `oli/test.usda@3` is
  `oli/geo.usdc`, the newest, unless the reference is pinned itself (`./geo.usdc@4`). Nothing reads
  USD on the server.
- **The folder revisions there are now are dropped,** with no migration: they are test data. The
  manifests in `.asset_info/revisions/` of an item stop being read, and `item@n/` paths stop
  resolving. They can be deleted by hand; the server doesn't.

## 2. What exists today

Checked 2026-12-14.

- **Server, model:** [revisions.py](../../src/usdcc_assetserver/usdcc_assetserver/revisions.py).
  `split_pin()` finds the pin on a folder, `Revisions.publish()` writes a manifest of every file of
  the item to `<item>/.asset_info/revisions/<n>.json`, labels are `<item>/.asset_info/revisions/labels.json`,
  `item_of()` says which item a path is in, `resolve()` turns `item@n/inside` into a file of the
  manifest.
- **Server, API:** [api/revisions.py](../../src/usdcc_assetserver/usdcc_assetserver/api/revisions.py):
  `POST revisions/<item>` publishes, `GET revisions/<path>` is the history of the item a path is
  in, `PUT`/`DELETE labels/<label>/<item>` move and remove a label; `refuse_pinned()` stops writes
  into a revision. [api/files.py](../../src/usdcc_assetserver/usdcc_assetserver/api/files.py) serves
  a pinned path (`GET`, `HEAD` with `x-usdcc-revision`), lists a pinned folder (`_pinned_tree()`),
  and signs a whole pinned item at once in `POST /urls`.
  [api/uploads.py](../../src/usdcc_assetserver/usdcc_assetserver/api/uploads.py) calls
  `refuse_pinned()` for upload, delete and move.
- **Server, tests:** [test_api_revisions.py](../../src/usdcc_assetserver/tests/test_api_revisions.py),
  six cases, all about items.
- **usdcc, the pin:** [versioning.h](../../src/cpp/assets/include/usdcc/assets/versioning.h) has
  `parseFolderPin()`/`withFolderPin()`; `Versioning::parse()`/`withPin()` are per protocol.
- **usdcc, the protocol:** [assetserver_protocol.cpp](../../src/plugins/assetserver/src/assetserver_protocol.cpp).
  `AssetServerVersioning` learns which folder is the item from the server's answers
  (`learn()`, `knownItem()`) to pin `Props/Crate/tex/wood.png` on `Crate`; `call()` sends
  `publish`, `move_label` and `remove_label` to the item `itemOf()` finds, and refuses a file
  directly in the library.
- **usdcc, the menus:** [asset_path_menu.cpp](../../src/cpp/usd/src/asset_path_menu.cpp): Publish...
  ("The item %1 is in ... becomes its next revision"), Approve This Revision, Move Label...,
  Show History..., Copy Link to This Revision, and Revision ▸ / Pin to This Revision / Use Newest,
  all through `Versioning` and `call()`.
- **usdcc, Python:** `usdcc.assets.parse_folder_pin()`/`with_folder_pin()`
  ([assets.py](../../src/python/usdcc/assets.py), [bind_assets.cpp](../../src/cpp/usd/python/src/bind_assets.cpp),
  the stubs).
- **usdcc, extensions:** the resolver has no `_GetExtension()`, so OpenUSD takes the extension
  from the path's text. `DiskCache`'s `extensionOf()` does the same for the cached copy's name.
  Both see `usda@3` in `test.usda@3`, which is why the pin was never on the file's name.
- **usdcc, tests:** `assets_assetserver_revisions_publish_pin_and_label` and the real-server case
  in [assets_net_test.cpp](../../tests/assets_net_test.cpp), the fake server's revisions in
  [assets_test_server.cpp](../../tests/assets_test_server.cpp), `asset_path_menu_server_revisions`
  in [asset_path_menu_test.cpp](../../tests/asset_path_menu_test.cpp), the folder pins in
  [assets_test.cpp](../../tests/assets_test.cpp) and [assets_python_test.cpp](../../tests/assets_python_test.cpp).

## 3. The asset server

Yes, the server changes: its revisions are where the folder is built in.

### 3.1 Where a file's revisions are kept

Beside the file, in the folder's `.asset_info`, one folder per file name:

```
oli/test.usda
oli/.asset_info/revisions/test.usda/1.json
oli/.asset_info/revisions/test.usda/2.json
oli/.asset_info/revisions/test.usda/labels.json
```

- **A manifest is one file's:** format `usdcc-revision`, version 2, with `file` (its path in the
  library when published) instead of `item`, and that one file's size, SHA-256, ETag, time and
  store version at the top level, not in a `files` map. Who, when and the note as before.
- **`publish` (optional):** an id shared by the files one Publish made, so a history can say
  "published together with geo.usdc@4". Not needed for anything else.
- **Labels** are the file's `labels.json`, written on its ETag as now. Since
  [REVISION_LABELS.md](REVISION_LABELS.md) it's version 2: each label with the list of the
  revisions it's on, newest first, and who changed the file last. Version 1 is still read.
- **Numbers** are taken in turn with `If-None-Match: *` as now, per file.
- **Version 1 manifests** (an item's) are not read: §1, dropped.

### 3.2 What a pinned path is

- **`split_pin()`** looks at the last name only: `test.usda@3` and `test.usda@approved` are
  pinned, a folder's `@` is part of its name. A number or a label after the last `@`, and only
  when what's before it has a dot (`test.usda`), so `me@studio.txt` and `v@2` stay plain.
- **`resolve()`** reads the file's manifest (or its label, then the manifest) and gives the store
  version to sign, as now for a file of an item.
- **A pinned folder is no more:** `_pinned_tree()` goes, and `oli@3/` is a folder named `oli@3`.
- **`HEAD`** keeps `x-usdcc-revision`, and `Cache-Control: immutable` for a number.
- **`POST /urls`** signs each pinned file it's given; the "whole item at once" case goes (a stage
  asks for its files, pinned or not, as it does for unpinned ones).

### 3.3 The API

| Now (item) | After (file) |
|---|---|
| `POST revisions/<item>` `{note}` | `POST revisions/<file>` `{note}`: that file. `POST revisions/<folder>` `{note, files?}`: every file in the folder (not below it) that changed, or those named. Answers with each revision made, and the files that hadn't changed |
| `GET revisions/<path>` (the item's) | `GET revisions/<file>`: the file's revisions and labels, newest first. `item` in the answer goes; `file` comes |
| `PUT labels/<label>/<item>` `{revision}` | `PUT labels/<label>/<file>` `{revision}` |
| `DELETE labels/<label>/<item>` | `DELETE labels/<label>/<file>` |

- **Rights stay:** `write` to publish, `labels` to move or remove a label, `read` to see a history.
- **Refusals that go:** `in_an_item`, `has_items`, `not_a_folder` (a loose file can be published
  now, which was "not yet"). **Stays:** `no_version` (the store has no version of the file),
  `pinned` (a pinned path is never written).

### 3.4 What happens to a file's revisions

- **Save:** nothing. The newest changes; a revision is only made by Publish.
- **Publish of an unchanged file:** no new revision (the SHA-256 is the last revision's). For one
  file that's an answer saying so, not an error.
- **Move or rename through the server's `move`:** the file's `.asset_info/revisions/<name>/`
  moves with it, and a manifest still finds its store versions under the key it names (as a
  version 1 manifest does after an item moves). A folder's move takes its `.asset_info` already.
- **Delete:** the revisions stay, and a pinned path still reads (history isn't deleted with the
  newest). Publishing a file of that name again goes on from the last number.
- **Written by an S3 tool or a drive:** no revision, as now. A rename that way loses the link to the
  revisions, which stay under the old name.
- **Keeping:** every revision by default; "the last N" or "newer than" per library, as planned in
  §6 of [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md), now counted per file. A labelled one is always kept.

### 3.5 Server tests

`test_api_revisions.py` is rewritten for files: publish one file and pin it; publish a folder
and get one revision per changed file and none for the others; labels per file; the history of a
file; a pinned path never written (upload, delete, move); a loose file in the library published;
two publishes of one file at once get two numbers; a move keeps the revisions; a delete keeps
pinned reads; `oli@3/x` is a plain path.

## 4. usdcc

### 4.1 The pin

- **`parseFilePin()`/`withFilePin()`** in `versioning.h` replace the folder ones: the pin after the
  last name, by the same rule as the server's `split_pin()` (§3.2). Relative stays relative.
- **`AssetServerVersioning`** becomes text only: no `learn()`/`knownItem()`, as a file's path is its
  own key. `revisions()` asks `GET revisions/<file>`.
- **`call()`** sends `publish`, `move_label` and `remove_label` for the file, and a publish of
  several files as one request to their folder when they share one (`files` named), else one per
  file. A file directly in the library is no longer refused.

### 4.2 The extension

The one piece the folder pin avoided:

- **`CachingResolver::_GetExtension()`**, new: for a path of a scheme with versioning, the
  extension of `parse(path).base`, so `test.usda@3` is `usda` to Sdf. For any other path, as
  OpenUSD does.
- **`DiskCache`'s `extensionOf()`:** the same, so the cached copy is `…@<version>.usda` and a
  program opening the local file (`localFile()`: the USDA view, a renderer, a texture reader)
  still sees `.usda`.
- **To check first (§6, step 1):** that Sdf picks a file format through `ArGetResolver().GetExtension()`
  for both `UsdStage::Open()` and a sublayer or reference; that Hio and Storm's texture
  loading, MaterialX and OSL nodes, and the render bundles
  ([render_bundle.cpp](../../src/cpp/usd/src/render/render_bundle.cpp)) take a texture's format from
  the resolver or from the local file, not from `wood.png@3` itself. Anything that reads the text
  of the path needs the base, or the local file.

### 4.3 The menus

- **Publish...:** "test.usda, as it is now, becomes its next revision"; for several files
  (Dependencies with a selection, the Open dialog) one note for all, through `run_many`, and a
  toast saying which got a revision and which hadn't changed.
- **Approve This Revision, Move Label..., Show History..., Copy Link to This Revision,
  Revision ▸, Pin to This Revision, Use Newest:** unchanged in form, now on the file. Show
  History lists that file's revisions; its "with" column shows what was published together (the
  `publish` id), when the server says.
- **Open dialog:** browsing `oli@3/` goes; a file's menu has its revisions.
- **Copy Link** pins the file: `usdcc://show/oli/test.usda@12`.

### 4.4 Python

`usdcc.assets.parse_file_pin()`/`with_file_pin()` replace `parse_folder_pin()`/`with_folder_pin()`,
in [assets.py](../../src/python/usdcc/assets.py), [bind_assets.cpp](../../src/cpp/usd/python/src/bind_assets.cpp)
and the stubs. `revisions()` and `call()` are unchanged in form. No deprecation shim: §1 drops
the folder form.

### 4.5 usdcc tests

- **Resolver and protocol** (`usdcc_assets_tests`): the fake server's revisions per file; publish,
  pin with a number and a label, open a stage at `test.usda@1` whose `./geo.usdc` reads the
  newest; `_GetExtension()` of pinned paths of each kind; the cached copy keeps its extension;
  `me@studio.txt` and `oli@3/x.usda` are plain paths. The real-server case
  (`USDCC_ASSETSERVER_E2E`) again, per file.
- **Menus** (`usdcc_ui_tests`): `asset_path_menu_server_revisions` on a file; Publish of two
  files with one unchanged.
- **Python** (`usdcc_python_tests`): the file pin functions.
- **A textured stage on screen,** pinned, with a renderer pack linked into a test profile: the
  texture check of §4.2 can't be done offscreen.

## 5. Docs

- [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6 rewritten for files; §16 #1's decision (publishing is a
  step) stays.
- [ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) §4.1 (folder pins as an example) and §4.4.
- [guides/ASSET_SERVER.md](../guides/ASSET_SERVER.md): "An item is a folder" and "A revision is a
  path" become the file form.
- The server's README and its OpenAPI descriptions (the routes' `summary`/`description`).
- This page's status, as each step is built.

## 6. Steps

Each a pull request; the server and usdcc change together at step 3, as old clients and the new
server (or the reverse) don't agree on what a pin is.

1. **Spike, the extension** (usdcc only, no behaviour change): `_GetExtension()` and
   `extensionOf()` for a pin after the name, behind the protocol's `Versioning`; a test that opens
   `test.usda@3` and a texture `wood.png@3` from the fake server, offscreen and on screen with
   Storm and one renderer. Says whether §4.2's list is right before anything else moves.
2. **Server, file revisions** (§3): the new manifests and labels, `split_pin()` on the last name,
   the routes, move and delete, tests. The item code and `_pinned_tree()` go.
3. **usdcc, file pins** (§4.1, §4.3, §4.4): the protocol, the menus, Python, the fake server and
   the tests; the e2e case against the server of step 2.
4. **Docs** (§5), with step 3 or after it.

## 7. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | Publishing a folder: only the files directly in it, or everything below? | Directly in it. Below is a selection in the Open dialog |
| 2 | Should a file's revision say which revisions of the files it references were newest then? | No (§1: references get the newest). The `publish` id covers "what went together" |
| 3 | A label on several files at once ("approve this set")? | Not now: one request per file, from `run_many` |
| 4 | Does `.asset_info/revisions/<name>/` need escaping for some file names? | No: a file's name is already a valid key, and a folder of that name can't clash inside `.asset_info` |

## 8. As built

*Built 2026-12-14.*

- **The server** answers a publish with `201` when a revision was made and `200` when none was,
  a folder's too. Every write to a pinned path is refused (`400 pinned`), whether or not there's a
  revision there, so no file can hide one. A move to a name with revisions of its own is refused
  (`409 exists`), so two histories never mix. `tree` on a pinned path is `404`.
- **A pinned path is looked up with a stat,** not in its folder's listing, which has only the
  newest. Found when a stage at `crate.usda@1` didn't open.
- **UsdMtlx** takes a file's extension with `TfGetExtension` and not from the resolver, so a
  pinned `.mtlx` (`wood.mtlx@3`) isn't read as MaterialX. Sdf and Hio ask the resolver and are
  fine.
- **Tests:** the server's `test_api_revisions.py` (160 tests in the suite, 19 skipped without a
  real store); `assets_file_pins` and `assets_assetserver_revisions_publish_pin_and_label` here,
  against the fake server, which has per-file revisions now. The real-server case
  `assets_assetserver_revisions_on_a_real_server` was rewritten and runs in the Linux job of
  `build.yml`; it hasn't run here.
