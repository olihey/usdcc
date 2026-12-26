# Revision Labels

A label is a name on a revision of a file on the asset server: `Props/Crate/Crate.usd@approved`.
Today the server takes any name, a label sits on one revision at a time, and usdcc has one command
for `approved` and a dialog where any other name can be typed. This plan gives each library a list
of the labels it has, lets a label be unique or shared between revisions, and shows labels in the
Open Asset / Stage dialog, with a filter. It changes the asset server
([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6, [FILE_REVISIONS.md](FILE_REVISIONS.md) §3) and usdcc's
side of it ([ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) §4.4,
[ASSET_PICKER.md](../in-progress/ASSET_PICKER.md) §3).

**Status:** planned and built 2026-12-15, steps 1 to 5 of §6; §8 says what was built otherwise
than planned, and what was checked. The decisions in §1 and the answers in §7 are the user's,
from that day. "Checked" means read in this repository.

## 1. Decisions

- **The word stays "label".** The API, the right and the docs use it. "Tags" are the Asset
  Browser's free text on an item ([ASSET_BROWSER.md](../planned/ASSET_BROWSER.md) §8.2), another thing.
- **A library has a list of labels, kept by the server.** A label that isn't on it can't be put on
  a revision, and usdcc offers only those of the list: nobody types a new one. A show is a
  library here (`usdcc://show/...`), so the list is the show's.
- **A label is unique or shared.** A unique one (`approved`) is on one revision of a file at a
  time, and putting it on another moves it. A shared one can be on several revisions of a file.
- **`file.usda@label` reads the newest revision that has the label.** For a unique label that's
  the only one.
- **A library without a list has `approved`, unique.** So a library made before this behaves as
  it did, without the typed labels.
- **The Open dialog shows labels and filters by them:** a column, and a filter for the folder
  shown. No filter shows everything. With a filter, a chosen file is written pinned to that label
  unless the user picks otherwise.
- **Taking a label off warns** what the paths pinned to it will read afterwards.
- **A revision with a label is never deleted.** Nothing deletes a revision today (§2); when
  something does, it refuses a labelled one, and the label is taken off first.
- **The list is in the store,** with the library, not in the server's own state (§3.1).
- **A label's color is a name from a fixed set,** not a value, so usdcc picks the shade for its
  theme (§3.1). Drawing it comes later.
- **Every change of a file's labels says who made it and when** (§3.3), so the store's versions of
  that file are the record of what was taken off.
- **One menu for every label, Label ▸,** on one file or on several at once (§4.2). Approve This
  Revision goes: a show may not have `approved`.

## 2. What exists today

Checked 2026-12-15.

- **Server, labels:** [revisions.py](../../src/usdcc_assetserver/usdcc_assetserver/revisions.py). A
  label is a lowercase letter, then up to 63 letters, digits, `_` and `-` (`_LABEL`). A file's
  labels are `labels.json` beside its manifests, format `usdcc-labels` version 1, one revision for
  each name. `set_label()` moves, `remove_label()` takes away, both written on the file's ETag.
  `resolve()` reads the label, then that revision's manifest. The server knows no label by name:
  `approved` is as any other.
- **Server, API:** [api/revisions.py](../../src/usdcc_assetserver/usdcc_assetserver/api/revisions.py):
  `PUT labels/<label>/<file>` `{revision}`, `DELETE labels/<label>/<file>`, both with the right
  `labels`; `GET revisions/<file>` answers the revisions, each with its `labels`, and a map of
  label to revision.
- **Server, rights:** `read`, `write`, `meta`, `labels`, `admin` per library
  ([auth.py](../../src/usdcc_assetserver/usdcc_assetserver/auth.py)). One right for every label.
- **Server, listing:** `GET tree/<folder>` answers name, size, time, ETag and SHA-256 of each
  file ([api/files.py](../../src/usdcc_assetserver/usdcc_assetserver/api/files.py), `models.Entry`).
  The index ([index/sqlite.py](../../src/usdcc_assetserver/usdcc_assetserver/index/sqlite.py)) has
  every file, the `labels.json` files too, but not what's in them.
- **Server, deleting:** `DELETE files/<file>` leaves a marker in the store over the file's
  versions, which stay, and its revisions and labels stay with them. A pinned path is never
  deleted (`400 pinned`). No call removes a revision, and "what's kept"
  ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6) isn't built.
- **usdcc, the protocol:**
  [assetserver_protocol.cpp](../../src/plugins/assetserver/src/assetserver_protocol.cpp). `call()` has
  `move_label` and `remove_label`; `revisions()` reads each revision's `labels` and not the map;
  `rights()` reads the library's rights from `GET /api/v1`.
- **usdcc, a label on several revisions is read already:** a `Revision` has a list of labels,
  and `revisionFor()` ([versioning.cpp](../../src/cpp/assets/src/versioning.cpp)) takes the first
  revision with the label, newest first. `fillRevisionMenu()` and the Open dialog's revision choice
  show a label once, at the newest revision that has it.
- **usdcc, the commands:** [asset_path_menu.cpp](../../src/cpp/usd/src/asset_path_menu.cpp).
  **Approve This Revision** (`usdcc.approve`) puts `approved` on the path's revision. **Move
  Label...** (`usdcc.move_label`) asks for a label in an editable list, which has `approved` and
  the labels this file has, and a revision. Nothing in the menus takes a label away.
- **usdcc, the Open dialog:** [asset_picker.cpp](../../src/cpp/usd/src/asset_picker.cpp). Columns
  Name, Size, Modified and From, from `Transport::listPage()`'s `Entry` (name, folder, size,
  time, ETag). A file-type filter. For one chosen file with revisions, a **Revision:** choice
  filled from that file's history: Newest, its labels, its revisions.
- **Labels made by typing** may be in a library already, on files where someone used Move
  Label... with a new name.

## 3. The asset server

### 3.1 A library's list of labels

- **Where:** in the store, as everything the server knows of a library is: `.asset_info/labels.json`
  in the library's own folder. A backup of the store has it, and two servers on one store agree.
  - **Changed around the server** (with the store's own keys), it's read again as a file's labels
    are (§3.4): by an event or a scan that tells of another ETag.

```json
{
  "format": "usdcc-label-list",
  "version": 1,
  "labels": [
    { "name": "review",   "description": "Ready for the lead to look at", "needs": "write" },
    { "name": "approved", "description": "What shots use", "unique": true, "needs": "labels",
      "color": "green" },
    { "name": "client",   "retired": true }
  ]
}
```

- **`name`** by today's rule. `newest` and `latest` can't be one: they'd read as no pin.
- **`unique`:** on one revision of a file at a time. Left out, the label is shared.
- **`needs`:** the right to put it on or take it off: `write`, `labels` (when left out) or
  `admin`. So "anyone who saves may ask for a review, a lead approves" needs no new right.
- **`description`** for a tooltip. Optional.
- **`color`:** `green`, `amber`, `red`, `blue` or `grey`. Optional. A name and not a value, so
  it reads well on a dark and a light theme. Nothing draws it yet (§7 #5); the label's name is
  always there as text.
- **`retired`:** still read where it's on a revision, and can be taken off, but not put on. A
  label leaves the menus this way, as stages have `@client` in their paths.
- **The order** is the order usdcc shows them in.
- **No file:** the list is `approved`, unique, needing `labels`.
- **A label on a file that isn't on the list** (typed before this) is as a retired one.
- **No renaming:** a new name is a new label, for the same reason as retiring.

### 3.2 The list's API

| Call | Right | What |
|---|---|---|
| `GET <library>/labels` | `read` | The list, with the ETag of its file |
| `PUT <library>/labels` | `admin` | The whole list, written only if it's still what was read (`If-Match`) |

- **Refused changes:**
  - A name that can't be one, or twice (`400 bad_label`).
  - A color that isn't one of the set (`400 bad_color`).
  - An entry taken out while a revision in the library has the label (`409 in_use`): retire it.
  - A shared label made unique while a file has it on more than one revision (`409 not_unique`,
    naming the first of those files): take it off the others first.
- **Both checks ask the index** (§3.4), which knows every label in the library.
- **`GET /api/v1`'s `can`** gets `labels`, so a client knows the server has a list.
- **On the command line,** beside `users`: `usdcc-assetserver labels` with `list`, `add`,
  `retire` and `remove`, and `--library <name>`, through the same checks.

### 3.3 Unique and shared

- **A file's `labels.json`, version 2:** each name has a list, and the file says who changed it
  last.

```json
{ "format": "usdcc-labels", "version": 2,
  "changed": { "by": "lea", "time": "2026-12-15T10:02:11.000Z" },
  "labels": { "approved": [ { "revision": 7, "by": "lea", "time": "2026-12-15T10:02:11.000Z" } ],
              "review":   [ { "revision": 8, "by": "wim", "time": "..." },
                            { "revision": 7, "by": "wim", "time": "..." } ] } }
```

- **`changed`** is written with every change, a label taken off too. The store keeps each
  version of the file ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §1), so those versions, in order, say
  who put what on and took what off, and what `@approved` read on a given day. Nothing reads
  them back yet (§7 #6).
  - **A file with no label left** is written with none, not deleted: a marker in the store
    would say when, and not who.
- **Version 1 is read** as each label on its one revision, and written as version 2 at the
  file's next change. No migration.
- **`PUT labels/<label>/<file>` `{"revision": n}`** puts the label on revision `n`. A unique one
  comes off the revision it was on in the same write, and the answer says which (`moved_from`). A
  shared one is added. On it already: `200`, nothing written.
- **`DELETE labels/<label>/<file>?revision=n`** takes it off that revision; without `revision`,
  off every revision of the file. `404` when it isn't there.
- **Refusals, new:** `400 unknown_label` for a name not on the list, `409 retired` for a put of a
  retired one, `403 not_allowed` by the label's `needs`.
- **`resolve()`:** the highest revision in the label's list.
- **`GET revisions/<file>`:** each revision's `labels` as now; the map becomes label to revisions,
  newest first. usdcc doesn't read the map (§2).
- **`HEAD`** of `file@label` as now: `x-usdcc-revision`, never `immutable`.

### 3.4 Labels in a folder's listing

- **The index gets the labels,** as a table of library, file, label and revision, with the ETag
  of the `labels.json` each file's rows were read from.
  - **Filled when the server writes** a `labels.json`, at once.
  - **And from the store,** by an event or a scan that tells of a `labels.json` with another
    ETag than the rows have: the file is read and its rows replaced. One that's gone takes its
    rows along. So a move, which takes the revisions' folder with it, is followed, and so is a
    change made around the server.
- **`GET tree/<folder>`:** a file with labels has `"labels": {"approved": 7, "review": 8}`, each
  label and the newest revision that has it, which is what a pin reads. One query for a page.
- **`GET tree/<folder>?label=approved`:** only the files of the folder that have it. Folders are
  listed as without the filter, and pages work as they do.
- **A deleted file** isn't in a listing, whatever labels its revisions have.

### 3.5 Deleting

- **Nothing changes now:** no call deletes a revision (§2).
- **Whatever removes revisions later** (a call, or "keep the last N" of
  [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6) leaves a labelled one, and a call refuses it
  (`409 labelled`). The label is taken off first, which is where the warning is (§4.2).

### 3.6 Server tests

- **The list:** none gives `approved`; `GET` and `PUT` with rights and `If-Match`; `in_use`,
  `not_unique`, `bad_label`, `bad_color`; the command line; a list written around the server and
  a scan.
- **`changed`:** who and when after a put and after a delete; the last label taken off leaves
  the file, with none.
- **Putting:** a label not on the list, a retired one, each `needs`; a unique label moves and
  says from where; a shared one is on two revisions, and `@label` reads the newer; taken off the
  newer, it reads the older; taken off one revision and off all.
- **Version 1** `labels.json` read, and written as 2.
- **The listing:** labels of a folder's files, the filter, pages under it; after a move; after a
  `labels.json` written around the server and a scan.

## 4. usdcc

### 4.1 What a protocol says

- **`Versioning::labels(endpoint)`,** new and optional: the list, each with its name, description,
  unique, needs, color and retired. `NotSupported` unless overridden. Kept as the rights are
  ([server_calls.h](../../src/cpp/assets/include/usdcc/assets/server_calls.h)): asked on a worker,
  for ten minutes, forgotten with them.
- **`Entry` gets `labels`:** label and the revision id it reads, by name; whoever shows them
  puts them in the list's order. Empty for every other protocol. It changes the struct's
  layout, so a protocol plugin is built again for that release, as for any release
  ([PLUGIN_SDK.md](../PLUGIN_SDK.md): a plugin only works with the build it was made for).
- **`Transport::listLabelled()` is `listPage()` with a label to filter by.** The asset server's
  sends `?label=`; a protocol that doesn't override it gets the page filtered by
  `Entry::labels`. `listFolderPage()` and `listUriPage()` take the label.
- **`call()`:** `put_label` (`{"label", "revision"}`), with `move_label` kept as another name for
  it so a script goes on working; `remove_label` gets an optional `revision`; `labels` answers
  the list, and `set_labels` (`{"labels", "etag"}`) writes it.

### 4.2 The menus

In [asset_path_menu.cpp](../../src/cpp/usd/src/asset_path_menu.cpp), for a protocol with the list:

- **Label ▸** replaces Approve This Revision and Move Label.... A submenu filled when the
  menu is, as Revision ▸ is: the list's labels in order, without the retired ones the revision
  doesn't have. Each is checked when the path's revision has it, and has its description as the
  tooltip. Its id is `usdcc.label`; `usdcc.approve` and `usdcc.move_label` aren't offered for
  such a protocol, so a script that runs one of them there is told so.
  - **An unchecked one** puts it on, after asking, in words that say what `@label` reads then:
    "approved moves from revision 5 to 7. Paths pinned to @approved read 7 from now on." For a
    shared one: "review goes on revision 8 too. Paths pinned to @review read 8 from now on", or
    "... still read 9" when a newer revision has it.
  - **A checked one** takes it off, after the warning. Unique, or the last revision with it:
    "Paths pinned to @approved will stop reading." Shared, with another left: "Paths pinned to
    @review will read revision 5 instead."
  - **Greyed out with why:** the user hasn't the label's `needs`; nothing is published. A
    retired label is in the menu only where a revision has it, and only comes off.
- **Several files at once** (several Dependencies rows): Label ▸ when every one of them is in
  the same library, so there's one list. A set of files is approved this way, as revisions are
  each file's own.
  - **A label is checked** when every file's revision has it. Picking one that isn't puts it on
    each file's revision that hasn't; picking a checked one takes it off them all.
  - **One question:** "approved goes on the revisions of 10 files. On 4 of them it moves from
    another revision." The same warnings as for one file, counted.
  - **One request for each file,** not all or nothing. One toast at the end: "approved is on 7
    of 10 files", then each file that was refused, with why.
  - **Greyed out** when any file's would be, with that file's name before the reason, as the
    other commands are ([ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) §5.7).
- **Show History...** gets the same Label ▸ on each row, for that revision. That's how a label
  goes on a revision the path isn't at, which Move Label...'s second list did.
- **Revision ▸, the asset field, Dependencies' Revision column:** as now. A label reads its
  newest revision already (§2).
- **A protocol without the list** (a resolver of someone else's with `move_label`) keeps today's
  two commands.

### 4.3 The Open dialog

In [asset_picker.cpp](../../src/cpp/usd/src/asset_picker.cpp):

- **A Labels column** after Modified: `approved → 7, review → 8`, in the list's order. Hidden
  when no row has a label, as From is.
- **A label filter** beside the file-type one: **Any Label**, then the list's labels. Shown only
  where the folder's server has a list. Changing it lists the folder again with the filter.
  Folders stay, to go on from; the status line says "3 files with approved".
- **Any Label shows everything,** and is what the dialog opens with.
- **With a filter on, a chosen file is pinned to that label:** the Revision choice starts at it
  instead of Newest, and can be changed. Several files chosen at once are each written with it.
  Not in the save mode, which has neither.
- **The Asset Browser,** when it's built, takes the same column and filter from the same
  listing.

### 4.4 Python

- **`usdcc.assets.labels(path)`:** the list of the library `path` is in.
- **`usdcc.assets.call(path, "put_label", {...})`,** `remove_label` with `revision`.
- **The picker's options** get `label`, to open with a filter: `AssetPickerOptions::label`.
  The picker has no Python of its own yet.
- **A versioning written in Python** may have `labels(server)`, and then has the Label menu.
- The stubs, [assets.py](../../src/python/usdcc/assets.py) and
  [bind_assets.cpp](../../src/cpp/usd/python/src/bind_assets.cpp).

### 4.5 Managing the list

- **First on the command line** (§3.2) and with `PUT labels`.
- **Manage Labels...** as a server command ([ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) §5.8
  names it already): the list in a dialog, add, retire, reorder
  ([manage_labels_dialog.h](../../src/cpp/usd/include/usdcc/usd/manage_labels_dialog.h)). Anyone who
  reads the library sees the list there; changing it needs `admin`, and the dialog says so. A
  save is based on the list as read, so one changed meanwhile isn't written over.

### 4.6 usdcc tests

- **The fake server** ([assets_test_server.cpp](../../tests/assets_test_server.cpp)) gets the list,
  unique and shared labels, and labels in its listing.
- **Protocol** (`usdcc_assets_tests`): the list read and kept; `put_label` of a unique and a
  shared one; `@label` at the newest; a listing's labels and the filter. The real-server case
  again.
- **Menus** (`usdcc_ui_tests`): Label ▸ checked and greyed as §4.2 says, each question's words,
  the history rows' menu; several files, with one refused.
- **The Open dialog** (`usdcc_ui_tests`): the column, the filter, the pin a chosen file gets.
- **Python** (`usdcc_python_tests`): `labels()`, the calls.

## 5. Docs

- [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6 (a label), §5 (the calls) and §12 (a label's `needs`).
- [FILE_REVISIONS.md](FILE_REVISIONS.md) §3.1: `labels.json` version 2.
- [ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) §4.1 and §4.4: `labels()`, the commands.
- [ASSET_PICKER.md](../in-progress/ASSET_PICKER.md) §3: the column and the filter.
- [guides/ASSET_SERVER.md](../guides/ASSET_SERVER.md) §8.3: setting up a show's labels.
- The server's README and its routes' descriptions; [SCRIPTING.md](SCRIPTING.md).
- This page's status, as each step is built.

## 6. Steps

Each a pull request. The server goes first: usdcc as it is now works against it, but for typed
labels, which is the point.

1. **Server, the list and the two kinds** (§3.1 to §3.3): the list's file, its calls and
   command line, `labels.json` version 2 with `changed`, what a put and a delete check,
   `resolve()`.
2. **Server, labels in the listing** (§3.4): the index's table, `tree`'s `labels` and `label=`,
   and the list's `in_use` and `not_unique` checks, which need it.
3. **usdcc, the list and the menus** (§4.1, §4.2, §4.4): `Versioning::labels()`, the calls,
   Label ▸ for one file and for several, the history rows, Python, the fake server.
4. **usdcc, the Open dialog** (§4.3): `Entry::labels`, the filter in `listPage()`, the column and
   the filter.
5. **Manage Labels...** (§4.5).

## 7. Questions, answered

Answered by the user, 2026-12-15. "Later" is something left out on purpose, not forgotten.

| # | Question | Answer |
|---|---|---|
| 1 | The list in the store, or in the server's `--state` beside `users.json`? | The store (§3.1): it's about the library's content and is backed up with it. `users.json` is logins, which aren't |
| 2 | A label at publish ("publish as `review`")? | Later. Publish, then Label ▸. It'd be a field of the publish call, which must check both rights before it makes anything, and say what happens for a file that didn't change |
| 3 | A label on several files at once, from Dependencies? | Yes, in step 3 (§4.2): one request for each file, one question and one toast |
| 4 | Keep Approve This Revision as an entry of its own, beside Label ▸? | No: one place for every label, and a show may not have `approved` |
| 5 | A label's `color`: a value or a name, and is it drawn? | A name from a fixed set (§3.1). Drawn later, with the Asset Browser |
| 6 | A record of who took a label off, and when? | Each write of a file's `labels.json` says who and when (§3.3), and the store keeps every version. A view that reads them back is later |
| 7 | Does a protocol plugin built before `Entry::labels` still load? | Not a question: a plugin only works with the build it was made for ([PLUGIN_SDK.md](../PLUGIN_SDK.md)), and the manifest's `built_for` says which |
| 8 | The filter for everything below a folder, as a flat list? | Later (§1: the folder shown). It's a search call of its own, with the Asset Browser's search |

## 8. As built

Built 2026-12-15, in the order of §6, as one change.

- **Otherwise than planned:**
  - **The filter is a call of its own,** `Transport::listLabelled()`, not a parameter of
    `listPage()`, so no protocol's `listPage()` changes (§4.1).
  - **Manage Labels... is there for everyone,** read only without `admin` (§4.5): a menu must
    not wait for the server to say what the user may do, and the list is worth reading.
  - **A retired label that only some of several files have** comes off those. It's never put on.
  - **A label's color is drawn in Manage Labels... only,** where it's chosen. The menus and the
    Open dialog don't draw it yet (§7 #5).
  - **The server's index is rebuilt once** when it starts with this version: its schema has the
    labels' tables (§3.4), so it scans each library again.
- **An older server,** from before the list: usdcc gives it `approved`, unique, so Label ▸ works
  there as Approve did; its listing says no labels, so the column stays hidden and a filter
  finds nothing.
- **Checked here:** the server's tests (`test_api_labels.py` and the others, 179, of which the
  22 against a real store were left out for want of one); `usdcc_assets_tests`
  (`assets_assetserver_revisions_publish_pin_and_label` with the list, shared and unique
  labels, the listing's labels and the filter, an older server, the list written);
  `usdcc_ui_tests` (`asset_path_menu_labels`, `asset_picker_labels`, `manage_labels_dialog`);
  `usdcc_python_tests` (`python_assets_revisions` with `labels()`).
- **Not checked here:** against a real asset server and store. The real-server case
  (`assets_assetserver_revisions_on_a_real_server`) has the new calls and runs in the Linux job
  of `build.yml`.
