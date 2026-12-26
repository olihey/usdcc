# A Shared Stage

Several people editing one stage at once, each seeing the others' edits, selections and cameras.
One use of [PEERS.md](PEERS.md), and the largest.

**Status:** planned 2026-11-16 as part of PEERS.md, moved here 2026-11-17. The phase 0 spike is
done (2026-11-21, §10.1), and phases A to C are built (2026-11-22, §10.2), tested in one process;
not yet tried on two machines. "Checked" means looked at in this repository, "Measured" means the
spike tried it. Where what was built differs from the plan above, §10.2 says so. Phase C's
shortfalls, and the plan for a peer that lacks files, are §13 (2026-12-01); its phases D to F are
built (2026-12-01, §13.13), tested in one process as the rest is. A stage on a server
(`webdav://`) gets its own handling of those three things in §13.14 (2026-12-08).

## 1. What it is, and what it uses

The host of a room picks an open stage and **shares** it. Every member opens the same stage and
edits it; the edits appear on everyone's.

It needs nothing from `usdcc_peers` that a plugin couldn't use too:

| Need | From [PEERS.md](PEERS.md) |
|---|---|
| Edits, in one order for everyone | An ordered channel, `stage/<id>` (§7.1) |
| A joiner getting the edits so far | The channel's own snapshot (§7.2) |
| Selections and cameras | Per-peer state (§7.2) |
| A drag's values while it moves | A latest-only channel (§7.1) |
| Files a peer doesn't have | A transfer (§7.3) |
| View-only members | Who may send on the channel (§6) |

## 2. The live layer

Each member's stage gets one more layer on top: the **live layer**, anonymous and in memory, the
strongest sublayer of the session layer. While the stage is shared it is everyone's edit target.
Every edit is an opinion in it, and it is the only thing kept in sync.

Omniverse's live sessions work this way (a `.live` layer in the session layer, merged by the owner
at the end), which is the nearest prior art.

- **No file changes under anyone.** The layers below are read as they are on disk.
- **One layer to sync,** not a layer stack.
- **Leaving is clean.** Dropping the live layer gives back the stage as it was.

The cost is that edits are overrides. The rules are those of editing on any stronger layer:

- **Deleting** a prim that comes from a layer below deactivates it ([PRIM_DELETE.md](PRIM_DELETE.md)).
- **Renaming and reparenting** a prim that comes from below are refused while sharing. They would
  rewrite the layers below, or need `relocates`, which [OUTLINER_REPARENT.md](OUTLINER_REPARENT.md)
  found fragile. Prims created in the live layer move freely.
- **The edit target can't be changed** while sharing. The Layer Editor shows the live layer and why.

## 3. Everyone needs the same stage

The layers below the live layer must be equal on every peer.

- **The same path or URL for everyone** (a shared drive, or `webdav://` and `https://` assets,
  whose URLs mean the same on every machine: [REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md)). On joining,
  the host sends each used layer's identifier and a hash of its content. Differences are listed,
  and the joiner decides.
- **Different folders** on each machine: the root is located once, as an imported session's files
  are ([SESSIONS.md](SESSIONS.md) §5.1).
- **Not there at all:** the host sends the files (phase C), packed with `UsdUtilsLocalizeAsset`.
  *Not tried.* Built (§10.2 #8), then replaced: the files go as they are, into a copy the
  member keeps, and packed only where that can't be done (§13).
- **Unsaved edits** in the stage's file layers: sharing asks to save first. An in-memory stage
  sends its root layer as USDA text, as a session keeps it.

## 4. What is sent

The undo recorder already sees every primitive change to a layer, before it is applied.
*Checked:* `EditRecorder` in [undo_manager.cpp](../../src/cpp/usd/src/undo_manager.cpp) is the
layer's `SdfLayerStateDelegate` and gets nine calls: set field, set dictionary value, set time
sample, create, delete and move spec, push and pop child. Today it keeps the inverse of each, for
undo. For the live layer it also keeps the call itself.

- **An op** is one of those calls with its arguments.
- **A batch** is what one undo step recorded: one `apply()`, or one edit session. It is sent when
  the step ends, as an ordered message.
- **During a drag** the values so far go out as latest-only messages, at most 20 a second, so the
  others see the prim move. The batch at the end is what counts.
- **It catches everything.** The recorder sits on the layer, so edits from scripts, plugins and
  tools are sent too, whether or not they went through `UndoManager`.

**Values.** An op's value is any `VtValue`, of any of the types the Attribute Editor handles. The
plan is to let USD serialize it: the batch's fields are written to a scratch layer and sent in
that layer's file format. USDA text handles every type but is slow and large for a mesh's points;
crate is compact but is written to a file. *Measured* (§10.1): both carry every value the spike
tried exactly, and USDC is the format, six times faster to encode and thirty times faster to decode
than USDA on a million points. Tokens, token lists and path lists go in the batch's header
instead, since a children field in a scratch layer would name children it hasn't got.

## 5. Order and conflicts

The host numbers every batch. That order is the truth.

1. A peer applies its own batch at once and sends it to the host.
2. The host numbers it and sends it to everyone, the sender too, as the acknowledgement.
3. A peer that gets someone else's batch while its own are still unacknowledged applies it, then
   applies again those of its own ops that touch the same spec and field. The host will number
   them later, so they win.

Everyone ends with the same live layer. For one field of one spec, the last writer in the host's
order wins. An op on a spec that no longer exists is dropped. It is the rule of a shared map
([PEERS.md](PEERS.md) §7.2), with a spec's field in place of a key.

- **The unit is the field.** Anna moving a prim while Ben changes its color is no conflict. Both
  moving it is: the later one stays. A whole array, a mesh's points, is one field.
- **No locks and no merging of values** in the first version. Presence (§8) shows who is working
  on what, which avoids most collisions before they happen.
- **A remote batch is applied in one change block** with recording off: `Stage::changed` fires
  once, every panel refreshes as for a local edit, and nothing lands on the local undo stack.
- **A check.** When the room is quiet the host sends a hash of its live layer. A peer whose hash
  differs logs a warning and takes a fresh snapshot.

## 6. Undo

Each peer's undo stack holds its own steps only, as today (one `QUndoStack` per stage).

- **Undo is an edit.** Playing a step's inverses is recorded and sent like any batch.
- **Undoing under someone else's later change** puts the old value back anyway: last writer wins,
  as for any edit (§12).
- **An inverse for a spec someone else deleted** is dropped.

## 7. Joining late

The channel's snapshot is the live layer as USDA text, with the number of the last batch in it.
The joiner applies it and then every batch after that number. A reconnect too far behind does the
same.

## 8. Presence

Per-peer state, a few updates a second:

- **Selection:** a dot in each peer's color beside the prims they have selected in the Outliner,
  and an outline in that color in the viewport.
- **Camera:** where each peer is looking, drawn as a small frustum, and **Follow Anna**, which
  takes over the view and the current frame until the user moves.
- **Dragging:** which prim a peer has in a gizmo right now.

Each peer keeps its own selection, time, cameras, muted layers, load rules and session layer.
None of them is shared, only shown.

## 9. Ending

The host owns the files, so the host decides:

- **Merge** the live layer into the root layer, the layer that was the edit target, or a new
  layer file. Then it is an ordinary unsaved change, and Save writes it.
- **Keep** it as `<stage>.live.usda` beside the stage, to share again later.
- **Discard** it.

A member who leaves, or whose host left, can keep a copy of the live layer as a local sublayer.

## 10. Phases

They need [PEERS.md](PEERS.md) phases 1a and 1b, and nothing after them.

| Phase | Builds | Done when |
|---|---|---|
| **0. Spike** (done) | A recorder that replays one layer's ops onto another: `tests/stage_sync_spike_test.cpp` | It answers: whether replaying the recorded ops gives an identical layer; how to serialize an op's value, timed on a mesh of a million points. Answered in §10.1 |
| **A. Same files** (built) | The live layer, ops, order, the snapshot, undo, view-only members, merge | Two instances move different prims of one stage and each sees both; both move the same prim and end equal; undo on one side undoes only its own step; a third joins late and is equal; Merge and Save write the result |
| **B. Presence** (built) | Selections, cameras, Follow | A peer's selection and camera show in the other's Outliner and viewport |
| **C. Sending the stage** (built) | Packing and sending the files to a peer who doesn't have them | A peer with none of the files joins a shared stage |
| **D to F** (built) | Checking assets as well as layers, sending the files as they are, files added while sharing | §13.9, and §13.13 for what was built |
| **Later** | Locks per prim | |

### 10.1 What the spike found

What the plan believed, and what `tests/stage_sync_spike_test.cpp` found (2026-11-21, Release
build, OpenUSD 26.08, Windows). Run it with `usdcc_tests stage_sync`.

The spike's `OpRecorder` is a layer state delegate, as `EditRecorder` is, that keeps each call
as an op instead of its inverse. A second layer that started equal gets the ops through its own
`OpRecorder`'s public calls (`SetField`, `CreateSpec`, `PushChild`, ...), in one change block. The
two layers are then compared spec by spec, field by field, and as USDA text.

1. **Replaying the ops gives an identical layer. Yes.** The edits were made through `UsdStage`
   as the app makes them: prims, a mesh, values of many types (matrix, half quaternion, string
   array, asset path, uniform token, doubles and floats that don't print short), time samples set,
   replaced and cleared, dictionary keys set and erased, layer metadata, references, payloads,
   inherits, API schemas, a shader connection, relationship targets, a variant set with prims
   inside a variant, rename and reparent (Sdf namespace edits), child reordering, a prim and a
   property deleted, a prim deactivated. Once on an empty layer (190 ops) and once on a scene the
   other side already had (10 ops). All equal: in memory, through USDA and through USDC.
2. **Whole-layer calls are recorded too.** `TransferContent` on a layer with a state delegate
   turns into ordinary ops (98 for a small scene), and `Clear` into the deletes (6). Both replay
   to an identical layer. So a script that replaces the live layer's content is shared like any
   edit.
3. **A new attribute's `custom` comes before its `typeName`.** Sdf sets the fields in that order
   when it creates an attribute, so when `custom` is recorded the spec has no type yet, and the
   scratch layer can't make an attribute to hold it. The `typeName` op always follows in the same
   batch, and the encoder takes the type from there. Phase A's recorder must do the same.
4. **USDA and USDC both round-trip every value exactly,** fallback values included (`custom = false`
   isn't lost), and so do 17-digit doubles. The header carries tokens, token lists and path lists
   itself; everything else goes in a scratch layer that mirrors the spec. A field set twice in one
   batch needs a second scratch layer (the new scene took 3).
5. **A million points** (`point3f[]`, 12 MB raw):

   | | Encode | Decode | Size |
   |---|---|---|---|
   | Raw copy (the floor) | 4 ms, out and back | | 11.4 MB |
   | USDC, through a temporary file | 80 ms | 18 ms | 11.4 MB |
   | USDA text | 500 ms | 600–690 ms | 33.2 MB |

   Recording the op costs nothing (0.1 ms: `VtArray` shares its data), and neither does applying
   it. **USDC for every batch**, then, not only the large ones: there is no size at which USDA
   wins, and the small batches above are a kilobyte either way. Reading USDC from memory needs an
   `ArAsset` of our own instead of the temporary file; that is phase A's work, not a question.

### 10.2 Phases A to C as built

The parts, all in `usdcc_usd_ui` under `share/`:

| Part | What it does |
|---|---|
| `layer_ops.h` | The ops, their encoding (a JSON header and USDC scratch layers), and `applyOps()`, which drops an op that no longer fits the layer |
| `undo_manager.h` | `UndoManager::observeLayer()`: the undo recorder also reports each change as an op. `changeUnrecorded()`: a peer's ops, applied without undo or reporting |
| `stage_sync.h` | `StageSync`: one live layer kept equal, knowing nothing of rooms (§4–§7) |
| `shared_stages.h` | `SharedStages`: sharing, opening, leaving, stopping, who may edit, presence and files, over a chat room |
| `stage_files.h` | The list of a stage's files, the check of it on a member's disk, the member's copy, the pack (§13) |
| `shared_stages_section.h` | The Peers panel's section: Share Current Stage, Open, Leave, Stop Sharing, Who May Edit, Follow |
| `presence.h` | `PresenceHub`: the others' selections, views and frames, for the Outliner, the viewport and Follow |
| `live_layers.h` | Which stages are shared, for the rule that only prims made in the live layer move (§2) |

The channels of a share are `stage/<id>` (ordered), `stage/<id>/drag` (latest only),
`stage/<id>/ask` (direct, a member's requests to the host) and `stage/<id>/files` (transfers),
with the per-peer state `stage/<id>/presence` and the room's map `stages`, which only the host
writes.

**Where it differs from the plan:**

1. **Conflicts (§5) by rebuilding, not by applying again.** Each peer keeps a confirmed layer, the
   live layer in the host's order. When a peer's batch arrives while this peer's own are still on
   the way, the live layer is rebuilt as the confirmed one plus its own batches. That gives the
   same result as the plan's rule for one field, and holds for the specs too (created, deleted,
   moved), which re-applying field by field would not have. With nothing of its own on the way,
   a peer's batch is applied directly.
2. **A child list is sent as its changes.** Sdf records a parent's first child as a set of the
   whole list, which would drop a child another peer added meanwhile. Such a set goes out as the
   children added or taken out; only a reorder is sent as the list. Undoing one puts back the
   children it took out where they were, takes out those it added, and keeps a peer's since.
3. **A batch is numbered by its sender** as well as by the host, and a number seen before is
   ignored, so a peer can send its unconfirmed batches again after a snapshot without doubling them.
4. **The snapshot (§7) is USDC,** not USDA. One over 8 MB goes as a file (a transfer) the joiner
   asks for. A room sends a channel's snapshot only to members who join after the channel opened,
   so a member opening a stage shared earlier asks the host for one (`stage/<id>/ask`). A member
   that may only watch can still ask: requests have a channel of their own.
5. **A batch over 12 MB can't be sent** (the history and queues of a room aren't made for it):
   the change is taken back, and the user told. A drag's previews are sent only while under 1 MB.
6. **Presence's viewport outline is a box** around each prim a peer has selected, in its color,
   drawn as the collider overlay is, not Hydra's outline. Follow takes the peer's view into the
   orbit camera, and its frame; any move of the view stops it.
7. **Merge (§9) stitches** the live layer over the target layer (`UsdUtilsStitchLayers`), as one
   undo step, an unsaved change. Stop Sharing offers Merge into the root layer, Keep Beside the
   Stage (`<name>.live.usda`, offered again on the next share) and Discard.
8. **Phase C packs the stage, not a flattened copy:** `UsdUtilsLocalizeAsset` copies every layer
   and asset the root needs, with paths relative to it, once per share, under
   `<AppLocalData>/shared/<id>/`. Flattening would have lost the variants and layers that edits
   in the live layer refer to. The member opens the root from its inbox.
9. **A stage closed while shared** ends the share: the host's edits are kept beside the stage (or
   discarded, for a stage only in memory); a member's go with the stage.

**Not done yet:** the Layer Editor doesn't mark the live layer; whether a session
([SESSIONS.md](SESSIONS.md)) saved while sharing keeps the live layer's name in the session layer
isn't checked; peers' selections in Hydra's own outline; locks (§12 #2); two machines by hand
(§11). What a member lacks besides the root, and files added while sharing, are built since
(§13.13).

## 11. Testing

*As built:* `tests/stage_sync_test.cpp` (usdcc_tests) joins three and four `StageSync`s by a pipe
that orders like a host and delivers at random: 30 seeds of random edits from every side, with a
late joiner, end equal; and last writer wins, a large snapshot sent as a file, undo on one side
only (and after a peer deleted the spec), a watcher refused, a drag's previews and its batch, the
check. `tests/shared_stages_test.cpp` (usdcc_ui_tests) runs three instances' `SharedStages` in a
real room on 127.0.0.1: share, open late, edits both ways, the rename rule, presence and Follow,
files sent to a member who hasn't them, a watcher, and Merge with undo.

The plan: `tests/stage_sync_test.cpp`: two stages in one process, their live layers joined by a pipe that
delays and reorders. Random edits from both sides must end in identical layers. Also the snapshot,
undo, an op for a deleted spec, and a view-only member's edit refused. By hand: two instances with
two test profiles on one machine, then two machines.

## 12. Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | Undo under someone else's later change: put the old value back, or skip? | Put it back, as for any edit. Change it if it surprises people in use |
| 2 | Locks ("Anna is editing this prim")? | Not in the first version. Presence shows it; a soft warning before a hard lock |
| 3 | May a member edit a layer other than the live layer? | No, in the first version. It is what keeps files safe and the sync small |
| 4 | Can a hub ([PEERS.md](PEERS.md) §9) host a shared stage, so it outlives any one artist? | Later. It would need the Python package to hold a live layer, which means OpenUSD on the hub |
| 5 | Can someone without usdcc watch a shared stage? | Planned: Share Web View, a page a `usdcc_node` hosts, sent there by an instance that has the stage open ([STAGE_WEB_VIEWER.md](../planned/STAGE_WEB_VIEWER.md)) |

## 13. Files a peer doesn't have

Planned 2026-12-01, after reading what phase C built and what rendering with peers does
([FINAL_RENDER.md](FINAL_RENDER.md) §7.3), and built the same day: §13.1 to §13.12 are the plan,
§13.13 what was built and where it differs. "Checked" means read in this repository, "Read" means
read in OpenUSD's source (26.08) and not run.

### 13.1 What phase C does, and where it falls short

A member whose machine can't open the root layer is asked, and may take the files from the host.
The host packs the stage with `UsdUtilsLocalizeAsset` and sends the folder as one transfer
(`SharedStages::sendFiles()`). A packaged render job is sent the same way, after flattening.

| # | Shortfall | Where |
|---|---|---|
| 1 | **The files are offered only when the root is missing.** With the root here and other layers missing or different, the choice is Open Anyway or Cancel | *Checked:* `findOrOpenStage()` |
| 2 | **Only layers are compared.** Textures, volumes and every other asset that isn't a layer are never looked at, so a member joins with grey textures and no word of it | *Checked:* `stageLayers()` takes `GetUsedLayers()` |
| 3 | **A path authored while sharing is absolute.** The live layer is anonymous, so the asset picker has no folder to make a path relative to. The reference names one machine's disk, and Merge writes that into the root layer. A file brought in while sharing is sent to nobody | *Checked:* `layerFolder()` is empty for an anonymous layer, and `assetPathForFile()` then returns the absolute path |
| 4 | **One texture missing on the host and nobody gets the files.** The pack fails when a single asset that isn't a layer can't be copied; a missing layer is only skipped. A packaged render job has the same weakness | *Read:* `UsdUtils_AssetLocalizationPackage::Write()` |
| 5 | **No resolver context is bound while packing,** which OpenUSD asks of the caller. `writeSceneBundle()` binds the stage's; `sendFiles()` binds none, so what is on a named server ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md)) isn't found | *Checked,* and *Read:* `localizeAsset.h` |
| 6 | **The host's window stands still** while every file is copied and then hashed, at the moment a member asks, not one the host picked | *Checked:* both on the room's thread, which is the UI's |
| 7 | **All or nothing, and twice on disk.** The host keeps a full copy until Stop Sharing; the member's copy in the inbox is never removed. A bundle is named by the hash of its whole manifest, so one changed texture sends the stage again | *Checked:* `m_packed`, `TransferManifest::hash()` |
| 8 | **The packed stage isn't laid out as the host's.** A file outside the root's folder, or named by an absolute path or a URL, goes to a numbered folder (`0/`, `1/`), and the layers that name it are rewritten. Nothing maps a host's path to a member's | *Read:* `_ProcessAssetPath()`, `UsdUtils_DirectoryRemapper` |
| 9 | **Nobody asks the host.** Any member, one that may only watch too, gets every file the stage reaches by asking for it | *Checked:* the `files` request on `stage/<id>/ask` |
| 10 | **A stage only in memory** that references files can't send them | *Checked:* `requestFiles()` |

### 13.2 What rendering has that sharing can use

Rendering sends a scene in two ways. Neither fits as it is; one half of each does.

- **Packaged** is a flattened snapshot. Not for a shared stage (§10.2 #8): a flattened copy has no
  variants to switch and no payloads to unload, so an edit in the live layer means something else
  on it, and the host's session layer is baked into everyone's stage. Without the flattening it is
  what phase C does already.
- **Shared** opens the stage from the same paths. Its check is what phase C lacks:
  `captureSharedScene()` lists every layer *and asset* with its size
  (`UsdUtilsComputeAllDependencies`, under the stage's context), and `sharedSceneProblems()` says
  on the other machine what is missing, of another size, or behind a URI scheme with no resolver
  there. A node with problems gets the
  bundle instead, without anyone choosing.
- **Its unsaved layers as text are not for sharing.** `openSharedScene()` puts the sender's text
  into the receiver's layers of the same names and reloads them when the snapshot is made. A member
  works in the stage for hours, and Save would write the host's unsaved text over its own files.
  Sharing keeps asking to save first (§3).

`usdcc_usd_ui` links `usdcc_render` (*Checked*), so `share/` can call both functions as they are.

### 13.3 The list

What the stage needs, made once by the host when it shares.

- **One walk:** `UsdUtilsComputeAllDependencies` with a processing function, which gets each asset
  path as its layer wrote it. That gives the files, what doesn't resolve, and whether any layer
  names a file by an absolute path (§13.6).
- **An entry** is `{path, rel, size, sha256, kind}`: the host's path, the path relative to the
  **base** (the deepest folder that holds every file of the list), and `layer`, `asset` or `url`.
- **What doesn't resolve** on the host is in the list as missing. Share says so ("3 files this
  stage names aren't here") and goes on. Nothing fails for it.
- **Hashes** are made on a worker thread and remembered by path, size and modified time, so the
  second share of a stage costs nothing. A member that asks before they are done waits, and the
  Peers panel says *Preparing files*.
- **It doesn't fit the `stages` map** (256 KB a value, *Checked:* `StateMap::kMaxValueBytes`). A
  member asks for it on `stage/<id>/ask` and gets it directly, as it gets the snapshot (§10.2 #4).
  The map's `layers` go, and with them "The stage uses too many layers to share".

### 13.4 The check

On Open, the member checks each entry where the stage is on its machine: at the host's path, or
under the folder it located the root in (§3).

- **A file** must be there with the same size, and a layer with the same hash, as today.
- **A URL** must have a resolver and resolve, by `sharedSceneProblems()`'s rules, under the host's
  asset environment when it is known here.
- **All there:** the stage opens, with no question.
- **Otherwise** the dialog says how much: "14 files (1.2 GB) aren't here, 2 are different", the
  first twelve by name, and **Get Them from Anna**, **Open Anyway**, **Locate…** when the root is
  missing, and Cancel. That is one dialog for every case of §13.1 #1 and #2.
- **Hashing the member's layers** moves to a worker thread too, with the panel's progress.

### 13.5 Sending the files as they are

The host's files go out from where they are, and the member keeps them in a folder that outlasts
the share.

- **No pack.** The manifest of a transfer is made from the list: `path` is the entry's `rel`,
  `source` the host's own file, `sha256` the list's. Nothing is copied on the host and no layer is
  rewritten. *Checked:* a `TransferFile` has its `source` apart from its `path`, and the snapshot's
  transfer names its file that way already.
- **Relative paths keep working,** `../` too, since the folders under the base are the host's.
- **The member's copy** is `<AppLocalData>/shared/from/<key>/`, where `<key>` is a short hash of
  the host's fingerprint and its root layer's path. `files/` holds the tree, `index.json` each
  file's size and hash, and `incoming/` is the transfer inbox, on the same volume so that a file
  that arrived is moved, not copied.
- **Only what is needed is sent.** For each entry: in the copy with the list's hash, nothing; on
  this machine where the check found it, a hard link into the copy (a copy when that fails, on
  another volume); otherwise it goes into `need`, which the member sends on `stage/<id>/ask`. The
  host sends exactly those, and refuses a path that isn't in the list.
- **The stage opens from the copy** whenever anything was fetched. Nothing is ever written into
  the member's own folders.
- **Sharing the stage again** sends what changed since.
- **A URL isn't sent.** The member resolves it itself, as the check made sure it can.
- **A file that changed on the host** after it was hashed fails its check on the member
  ([PEERS.md](PEERS.md) §7.3). The host hashes it again, updates the list and sends it once more.
- **Copies not used for 30 days** go at start. Settings > Peers says how long, and clears them (§13.13).

### 13.6 When that can't be done

Three cases can't be laid out under one base as they are:

- a layer names a file by an absolute path, which no folder on the member answers to (the app has
  resolvers of its own only for URI schemes; plain paths are `ArDefaultResolver`'s, *Checked*);
- the files are on more than one drive;
- two names differ only in their case, which a manifest refuses.

For these the host packs as phase C does, with what §13.1 found put right:

- the stage's resolver context bound (#5);
- a processing function that leaves out a dependency that doesn't resolve, so a missing texture
  costs that texture and not the pack (#4). The same for `writeSceneBundle()`;
- on a worker thread (#6). *Not tried:* OpenUSD reads the layers the open stage uses; with
  `editLayersInPlace` off it copies those it must change. The layers under the live layer don't
  change while the stage is shared;
- the pack removed whenever the share ends, not only on Stop Sharing, and the member's bundle in
  the inbox when it leaves (#7).

A packed member's folders aren't the list's, so no path of its own is "in the list": every file
it references while sharing goes through the share's folder (§13.7), which is beside the root in
a pack as well.

### 13.7 A file added while sharing

Two things are missing: a path that means the same on every machine, and the file.

**The path.** The live layer gets a name in the root's folder instead of being anonymous, so a
relative path in it is anchored there on every peer: the host's own folder, a member's own, or a
member's copy. The asset picker then writes relative paths without knowing about sharing, and
Merge into the root layer leaves them right. This needs a spike first:

1. Does a layer made with `SdfLayer::New()` under a path with no file anchor relative paths
   there, and does the stage compose it as a sublayer of the session layer?
2. Save All and the unsaved-changes question must pass it by.
3. Its name must not be `<stage>.live.usda`, which Keep writes (§9) and `FindOrOpen` would open.
4. Merge into a layer in another folder must re-anchor the paths (`UsdUtilsModifyAssetPaths`).
5. A stage only in memory has no folder: its live layer stays anonymous, and its paths absolute.

**The file.** When one of this peer's own batches ends, before it is sent, its asset paths are
looked at in one place (`SharedStages`), which also covers scripts and plugins:

- **In the list:** nothing to do.
- **On the host, under the base:** the host adds it to the list.
- **Anywhere else,** and every file a member brings: it is copied into the **share's folder**,
  `<stage>.shared/` beside the root (in a member's copy, the same place), and the path in the
  batch is changed to that. A member's file goes to the host as a transfer, and the host adds it
  to the list.
- **A change to the list** is an ordered message, and everyone fetches what they lack (§13.5).
- **The batch may arrive before the file.** The reference doesn't resolve until then, and the
  stage must look again when the transfer lands. *Not tried:* whether a resolver-changed notice
  is enough, or the layers that name it must be reloaded.
- **When sharing ends,** Merge and Keep leave the share's folder, since the root now names files
  in it. Discard removes what came into it during this share.

### 13.8 Who may have the files

- **Share says what the stage reaches:** how many files, how many bytes, and by name those
  outside the root's folder, which are the ones that surprise (a reference image under Pictures).
- **The host is asked once for each member:** "Ben asks for shot.usda's files (1.2 GB)", with
  Send, Always for Ben and Decline, as a render node is asked about a job. Always trusts Ben's
  fingerprint.
- **A member that may only watch** may have them: it has to see the stage.

### 13.9 Phases

| Phase | Builds | Done when |
|---|---|---|
| **D. The check, and the pack put right** (built) | The list (§13.3) and the check (§13.4), still sending phase C's pack; §13.6's four repairs; asking the host (§13.8) | A member with every layer and no textures is told so and gets them; a texture missing on the host doesn't stop it; the host's window keeps drawing while it packs |
| **E. The files as they are** (built) | §13.5, with the pack only for §13.6's cases | A member with nothing gets a stage whose assets are beside and above the root's folder; one with all but three files gets three; after one texture changes, sharing again sends one file |
| **F. Files added while sharing** (built) | The spike, then §13.7 | The host and a member each bring a texture from elsewhere; everyone sees both; after Merge and Save the host's stage opens with both, on a machine that was never in the room |

D stands alone and removes the surprises. E is what makes a large stage practical. F is the only
one that changes how the live layer is made.

### 13.10 Tests

In `tests/shared_stages_test.cpp`, three instances in one room as now, on a stage with a texture
beside the root, a reference reached by `../`, and a file that isn't there:

- a member with nothing; one with the layers and no texture; one whose texture is of another size;
- the file missing on the host is reported, and stops nothing;
- the same share again, and again after one file changed: the bytes sent are none, and that file's;
- a layer with an absolute path takes the pack, and the member is told;
- a `need` naming a path outside the list is refused;
- Decline on the host: the member is told, and nothing is sent;
- phase F: a file from another folder on each side, an op that arrives before its file, Merge,
  then the merged stage opened alone.

By hand, as §11 still owes: two machines, one of them on another system.

### 13.11 Open questions

| # | Question | Recommendation |
|---|---|---|
| 1 | Compare a member's assets by hash, or by size as rendering does? | Size. A layer by its hash, as today. Hashing 50 GB of textures to join a room is worse than a rare miss |
| 2 | A member with most of the files: link them into the copy, or write the missing ones into its own folders? | Link. The app never writes into a project because of someone else's stage |
| 3 | Is Always for Ben (§13.8) the render's Trusted peers list, or one of its own? | The same list, to start with. One place to look |
| 4 | An absolute path in a layer: pack, or refuse and say which layer? | Pack. Refusing would make the first share of many stages fail |
| 5 | If the spike of §13.7 fails? | Paths in a batch are written relative to the root's folder when sent and made absolute when applied. The live layers then differ by peer, and the check of §5 must hash them in the sent form |

### 13.12 Not planned

- **A resolver that fetches from the host as USD asks** (`peer://`). The nicest end: only what is
  loaded is fetched, and [REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md)'s cache, progress and cancel are
  there. But a room lives on the UI's thread and a stage is opened on it, so a fetch during
  composition would wait for the thread that is waiting for it (*Checked:* nothing moves a room
  to another thread). It needs peers on a thread of their own first.
- **Uploading the stage to a server** from the Share button. A studio with a server puts the stage
  there, and both resolve it ([PEERS.md](PEERS.md) §10.3).

### 13.13 Phases D to F as built

In `usdcc_usd_ui` under `share/`: `stage_files.h` (the list, the check, the copy, the pack, none
of it knowing of rooms) and `shared_stages.h` (who asks whom). `keepWhatResolves()` is in
`render_bundle.h`, for both packers.

**What goes over the room.** A member's requests on `stage/<id>/ask`, the host's answers to that
member alone on `stage/<id>`, and files as transfers on `stage/<id>/files`:

| From a member | From the host |
|---|---|
| `list` | `files-preparing` while it hashes, then `files-list {part, parts}` with the list as compressed JSON, 512 KB a part |
| `need {paths}` or `need {all}` | A transfer of those files, each under its `rel`; or `files-failed {error}` |
| `files` (the stage, packed) | A transfer of the pack; or `files-failed {error}` |
| A transfer of files it brought, each under its `rel` in the share's folder | `files-added {files}`, ordered, to everyone: the list grew |

**Opening is not one call any more.** `open()` asks for the list and returns; the stage opens when
the check is done, and `status()` says what it waits for (the Peers panel shows it on the stage's
row, with Cancel). `requestFiles()` takes the host's files into the copy whatever is on this
machine, which is also how the tests reach the copy in one process.

**Where it differs from the plan:**

1. **Share asks only when there is something to say** (§13.8): files outside the root's folder,
   or files that aren't there. Otherwise the count and size go to the Log.
2. **The list is walked on the UI thread** when the stage is shared, and only hashed on a worker.
   `UsdUtilsComputeAllDependencies` opens every layer the stage names, those behind unloaded
   payloads too.
3. **Five reasons to pack, not three** (§13.6): a full path, a path found by a search path, more
   than one drive, names that differ only in case, and a file that is a link or has a name a
   transfer refuses.
4. **A stage on a server** has a list of URLs and no files. A member checks that it resolves
   them and opens the stage by its name, as before. What it does with the files on the host's
   disk, the live layer and Keep is §13.14.
5. **A member that checked its files and lacks some** gets a copy with links to what it has
   (§13.11 #2 as recommended), by size for assets and by hash for layers (#1 as recommended).
   What is written outside the copy is only ever the share's folder.
6. **Trusted is the render's list** (§13.11 #3 as recommended): `FinalRender/trusted`.
7. **The live layer's name** (§13.7's spike) is `<stage>.shared-<share id>-<peer>.usda` in the
   root's folder, made with `SdfLayer::New()`. It anchors relative paths and composes as a
   sublayer of the session layer with no file behind it; `unsavedLayers()` and `saveLayer()` pass
   it by (`isSharedEditsLayer()`), and with them Save All and the unsaved-changes questions. Each
   peer's has its own name: the tests' instances share one process, and would otherwise ask for
   one layer.
8. **Paths are put right when a batch is about to go** (`StageSyncOptions::aboutToSend`), by an
   ordinary edit of the live layer that joins that batch. So scripts are covered, undo and redo
   too, and nothing in the ops is rewritten.
9. **A layer brought in comes with what it uses,** packed into a folder of its own in the share's
   folder. A file that is there already under the same name and content is used again; another of
   that name gets a number.
10. **The host takes a member's files** only from members who may edit, only into the share's
    folder, and never over a file of other content. A member takes from the host only what it
    asked for.
11. **A file that arrived is found by reloading the stage.** A resolver-changed notice doesn't
    try a missing reference again (*Read:* `PcpChanges::DidChangeAssetResolver`, and the test
    failed with it alone); `UsdStage::Reload()` does. It also takes an unsaved layer back to its
    file, so a stage with one is not reloaded, and the Log says the files show when it is
    reopened. The notice is sent as well, for textures.
12. **A member's pack** goes when its stage is closed, not when it leaves: the stage is still
    open from it.
13. **An older usdcc.** Its host doesn't answer `list`: after 15 s the member is told so. Its
    member asks for `files` as before, and a newer host answers with the pack, after its yes
    (*Checked* in the code, not run against an older build).

**Settings > Peers > Shared stages** (built 2026-12-02), for the copies of §13.5:

- **Keep unused copies for (days),** 30 by default: a copy not opened that long goes when usdcc
  starts (`Peers/sharedStageCopiesDays`).
- **Clear Copies…** asks first, saying how many there are, what removing them frees and where
  they are, then removes them on a worker and says what it removed in a toast. A copy a stage
  is open from, or on its way here into, stays (`SharedStages::copiesInUse()`).
- **What is freed** is what is counted: a file of the copy that is a hard link to one of the
  member's own (§13.5) frees nothing, and isn't counted (`sizeOfCopies()`).
- The size isn't on the page itself, as the Assets page's cache size isn't: it is measured when
  the button is pressed.

**Not built:**

- A stage only in memory still can't send the files it references (§13.1 #10).
- A UDIM set or a clip template brought in while sharing stays as it was written: only a path
  that resolves to one file is looked at.
- Progress while a member's files are checked or linked: the row says what is happening, not how
  far.

**Tests** (`tests/shared_stages_test.cpp`, in `usdcc_ui_tests`):

| What | Test |
|---|---|
| The list of a stage with a sublayer, a reference reached by `../`, a texture and a texture that isn't there; a member that has the stage opens it with nothing asked or sent | `shared_stage_two_instances` |
| A member takes all of it into its copy; the root layer there is the host's file byte for byte; the host is asked once | the same |
| A `need` naming a path outside the list is refused | the same |
| A texture from elsewhere on the host, and a layer with a texture from elsewhere on a member: the path is relative, the files reach everyone, and the merged stage finds them when opened alone | the same |
| Shared again after one file changed: only what changed is sent | the same |
| The host declines: the member is told and gets nothing | the same |
| A layer names a file by its full path: the stage comes packed, a missing texture doesn't stop it, and both packs go when they should | `shared_stage_packed` |
| What of a list is on a disk (missing, another size, a layer of the same size and other content), what the copy takes from there, and what it needs after a file changed; a copy of hard links frees only its index | `shared_stage_files_check_and_copy` |
| Clear Copies keeps the copy a stage is open from and frees what the other took | `shared_stage_two_instances` |
| The two settings are on the Peers page | `shared_stage_copies_settings` |

*Not tested:* the question a member is asked and its Locate… and Open Anyway; merging into a
layer in another folder than the root's (§13.7 #4, which rewrites the paths); two files of one
name brought in; a stage on a server; packing on a worker while the stage is edited (§13.6); and,
as before, two machines.

### 13.14 A stage on a server

Built 2026-12-08. A stage opened from a server (`webdav://nas1/shots/still.usd`) is opened by
every peer from there, through its own servers and cache; nothing of it goes over the room
but the list. Three things §13.13 left out for such a stage, found by tracing the code:

| # | Was | Now |
|---|---|---|
| 1 | The live layer was anonymous: a relative path written while sharing had no folder, and a file from a peer's disk was written by its full path and sent to nobody (`fixAssetPaths()` stopped at once) | The live layer is named beside the root on the server, and a file from a peer's disk goes to the server |
| 2 | Files on the host's disk that the stage names by their full paths were dropped from the list, so a member without them opened with no word | The list has them apart, and both sides are told |
| 3 | Keep's `<stage>.live.usda` was looked for with `QFileInfo::exists()` on a path made from the URL, so it was never offered again; whether Keep could write it wasn't known | Keep writes it beside the root on the server, and the next share offers it |

**The list.** `StageFileList::localFiles`: every file on the host's disk the stage reaches, with
its size and hash, kept apart from `files` (whose every entry has a `rel`) so that an older
usdcc, which would refuse an entry without one, ignores them.

- **Share** asks when there are any: "It names 2 files on this disk by their full paths. The
  others see them only if they have them at the same paths", with the first eight.
- **A member** checks each at the host's path: there, the same size, a layer the same hash
  (`StageFileCheck::localMissing`, `localDifferent`). If not, the question lists them, with Open
  Anyway and Cancel only. Get Them from the host isn't offered for a stage on a server at all:
  the host has nothing to send, and the app never writes into a member's own folders.

**The live layer** is `<stage>.shared-<share id>-<peer>.usda` beside the root on the server
(`webdav://nas1/shots/still.shared-….usda`), made with `SdfLayer::New()` under the stage's
context, as one on disk is (§13.13 #7). Nothing is ever written there; Save passes it by. It is
named even on a read-only server, since naming writes nothing. Where it can't be named, it is
anonymous as before, and the Log says why.

**A file brought in while sharing** (`fixAssetPathsOnServer()`, `putOnServer()`):

- **What counts:** a path in a batch that resolves to a file on this disk. A relative path is
  anchored on the server already, and one of the list's `localFiles` stays as it is.
- **Where it goes:** `<stage>.shared/` beside the root on the server, written through the
  resolver to the first server of the stack that isn't read-only, as a save goes. The path in
  the batch becomes `./still.shared/brick.png`, which every peer resolves, and which Merge
  leaves right in the root layer.
- **A layer that uses other files** is packed with them (`packStage()`) and goes in a folder of
  its own, `still.shared/table/`.
- **A file of that name there already** is used again when its content is the same, else the
  new one gets a number (`brick-2.png`).
- **Who writes it:** the peer that brings it, with its own login: the host, or a member who may
  edit. A member that may only watch writes nothing, since its edits are refused anyway. No
  transfer, no `files-added`: the server is where everyone looks.
- **When it can't be written** (read-only, offline, no login), a toast says the others won't see
  it, and the path stays as it was written.

**Keep** writes `<stage>.live.usda` beside the root on the server (`keptEditsPath()`), under the
stage's context, and reloads it if it is open. The next share looks for it by resolving it.

**Not done:**

- The upload runs on the UI thread, as the copy into a share's folder on disk does (§13.7).
- Discard leaves what was uploaded on the server: OpenUSD's resolver has no way to delete.
- *Not tried:* a peer whose resolver listed `still.shared/` a moment before the file arrived may
  not find it until that answer expires (a few seconds, `assets::setLookupLifetime()`).
- What a URL resolves to isn't compared between peers. Two machines whose `nas1` is a different
  server, or a different stack, open different files; the toast about the asset environment
  (§13.13) is all that says so.

**Tests:** `shared_stage_on_a_server` ([shared_stages_server_test.cpp](../../tests/shared_stages_server_test.cpp),
in `usdcc_ui_tests` when WebDAV is built), against a WebDAV server inside the test program:
Anna is told of her two files, Ben opens from the server with no transfer and is told of the one
he lacks with no Get button, both live layers are named on the server, Anna's texture and Ben's
layer with its texture reach the server and each other, Keep writes the edits there and the next
share takes them, and Merge and Save leave a root that finds the brought-in texture.
