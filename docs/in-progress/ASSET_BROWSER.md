# Asset Browser

One panel to find and use models, materials, textures and HDRIs: from folders, from libraries (the
user's own, a studio's, one on a server, an online one), with thumbnails. It works on whatever
usdcc can list and read: local files, and every protocol and resolver that browses in the Open
dialog. No one server is needed for any of it. The same view gives the
Open Asset / Stage dialog an icons mode. A "material library" is this panel filtered to materials.

**Status:** planned 2026-12-06, and the same day revised: metadata and generated files in a hidden
`.asset_info` folder (§8.2). Revised 2026-12-18, with the asset server
([ASSET_SERVER.md](ASSET_SERVER.md)) running: the browser stands on what every source has, and a
server's own abilities are extras (§3.1, §8.8); a library is a folder at any address (§8.1); and
item folders follow rules that can be set (§8.7). The same day: thumbnails are made on request and
kept on the user's machine unless a setting or the library says otherwise (§4.6). Revised
2026-12-28: the open questions gone through and decided, but for those that need measuring (§14).
Phases 1 to 3 of §13 were built the same day: thumbnails of images, the Open dialog's icons, and
thumbnails of models and materials (§16). The rest is a plan. "Checked" below means read in this repository; "checked online" means
read on the live site or API on 2026-12-06; everything else is an assumption until it's tried.

## 1. Decisions

- **One panel, the Asset Browser,** with kind filters (All, Models, Materials, Textures, HDRIs,
  Sounds).
  No separate material library panel. Other places open it filtered: the Material Editor on
  Materials.
- **Three layers,** each usable without the next (§3): a thumbnail service, a browser view with a
  details mode and an icons mode, and the models that feed it (a folder's listing, a library's
  index).
- **The Open Asset / Stage dialog uses the same view** (§6): the details it has today, and icons.
- **Folders and libraries side by side.** A folder is browsable as it is. A library adds metadata,
  categories, tags and thumbnails of its own, in `.asset_info` (§8).
- **It depends on no one server or protocol** (§3.1). Listing is `AssetSource`'s, reading and
  writing are the resolver's: what local files, WebDAV, S3, the asset server and a plugin's
  resolver all have. What one source can do beyond that (search on the server, a feed of changes,
  revisions) is an extra the browser uses when it's there and never needs (§8.8).
- **A library is a folder at any address a source lists** (§8.1): a path on disk, `webdav://`,
  `s3://`, `usdcc://`, a plugin's scheme. The user's own can be changed; a studio's can't be
  removed; one that can't be written is read-only, and **Copy to Mine** makes an editable copy.
- **An item folder is one the metadata names, or one a rule matches** (§8.7). The rules are a
  list that can be set per folder, per library, by the studio and in the settings: "a folder
  with `asset.usd*` at its top is an item".
- **The folder says what exists; `.asset_info` describes it** (§8.2). Each folder of a library
  has a hidden `.asset_info` with what usdcc adds: the metadata people type (`assets.json`: names,
  tags, licence), thumbnails, converted files. The assets stay as they were delivered, and a file
  no metadata names is still an item.
- **Outside libraries nothing is written beside the files.** Generated thumbnails of any other
  folder go in a local cache with the same layout (§4.3).
- **Thumbnails are made on request, and kept on the user's machine** (§4.6). Only an image on
  this machine or a share is scaled down without asking, as that renders nothing. Two settings
  change that: when usdcc makes them (never, on request, by itself for local files, by itself
  everywhere) and whether they're stored in libraries. A library says both for itself in its
  root's `assets.json`, on any source and without a studio config, so one whose thumbnails are
  made another way has usdcc make and store none.
- **Files on servers show only thumbnails that come with them,** whatever is set for local
  files, until the setting says everywhere (§4.5).
- **Renderer variants are the file's business** (§9.1): one `UsdShadeMaterial` with an output per
  render context. The browser reads which contexts an item has, and shows and filters by them.
- **Adding to a stage** (§7.3): a reference for an item every machine reads by the same path (a
  studio's library, a folder on a share, a library on a server); a copy, with its textures next
  to the stage, for one of an online source. For an item of a personal library on this machine
  usdcc asks which, and can remember the answer. No stage references a file in `.asset_info`.
- **A category is the folder path inside the library.** Tags come from the library's own list,
  which is edited in Manage Libraries, and a folder's tags apply to everything in it. No catalog
  file, no database (§8.4).
- **Your tags on a library you can't write to** go in a file of your own, from the same list
  (§8.4).
- **Online sources are on by default,** and a studio config can turn them off (§10).
- **Peers:** first Send To for one item; a library shared in a room later (§11).
- **The order** (§13): thumbnails and the icons view in the Open dialog first, the panel next,
  libraries and materials after that.

## 2. What existed before

All checked, before phase 1.

- **No library of assets, materials or HDRIs, no thumbnail grid, no thumbnail renderer.**
  [MATERIAL_EDITOR.md](../done/MATERIAL_EDITOR.md) §1 and §7 say "not planned: thumbnails or swatches",
  which stays true for the node graph and its palette; this plan is about files.
- **The library pattern has no shared class.** Workspaces
  ([workspace_library.h](../../src/cpp/ui/include/usdcc/ui/workspace_library.h)), validation profiles
  and themes each implement the same stack: the user's folder, a folder list in the settings, the
  studio config's folders, an environment variable, plugins, what's shipped.
- **Asset Sources is the one with a link** ([ASSET_SOURCES.md](ASSET_SOURCES.md)): a source from a
  path or an `https://` URL, a kept copy with its ETag, a refresh at start and hourly, studio
  sources that can't be removed, and Copy to Mine in its dialog.
- **The Open dialog** ([ASSET_PICKER.md](ASSET_PICKER.md),
  [asset_picker.cpp](../../src/cpp/usd/src/asset_picker.cpp)) lists folders on disk and on servers
  through `AssetSource`. An entry has a name, a size, a modified time and where it came from. Its
  list is a `QTreeWidget` of hand-built items, so a second view of the same entries needs a model
  first. Its §8 #2 defers "thumbnails or a preview of the chosen file".
- **Rendering off screen:** `HydraFinalRenderer`
  ([hydra_final_renderer.h](../../src/cpp/usd/include/usdcc/usd/render/hydra_final_renderer.h)) runs
  any Hydra delegate and returns its AOVs; Storm gets an offscreen context of its own.
- **A material on a shape under an HDRI:** `ShadingPreviewStage` and `ShadingPreviewWidget`
  ([shading_preview.h](../../src/cpp/usd/include/usdcc/usd/shading_preview.h)), with six shipped
  shapes (a shader ball among them) and 14 HDRIs in `resources/preview`.
- **A stage opened on a worker, without payloads:** `loadPreviewStage()`
  ([preview_stage.h](../../src/cpp/usd/include/usdcc/usd/preview_stage.h)).
- **EXR:** [linear_exr.h](../../src/cpp/usd/include/usdcc/usd/linear_exr.h) reads and writes.
- **`.hdr`, and what else Qt can't read:** OpenUSD's `HioImage`. Tried 2026-12-28 on macOS, in a
  program of its own, on a worker thread: a 1024 x 512 `.hdr`, a 2048 x 2048 `.exr` and a PNG were
  read, whole and scaled down to 512, in 7 to 66 ms. `.hdr` needs none of its plugins.
- **Peers:** `PeersController::SendItem` and `registerReceiver()`
  ([peers_controller.h](../../src/cpp/ui/include/usdcc/ui/peers_controller.h)) send a kind of thing
  with its files and say what the receiver does with it.
- **Downloads:** `usdcc::assets::httpRequest()` and `DiskCache`.
- **Protocols that list and write** (checked 2026-12-18): WebDAV, S3 and the asset server's
  `usdcc://` ([transport.h](../../src/cpp/assets/include/usdcc/assets/transport.h)), each with a save
  that's refused when the file changed in between. A file's revisions and labels are a protocol's
  own to offer, through `Versioning`
  ([versioning.h](../../src/cpp/assets/include/usdcc/assets/versioning.h)).
- **An asset server runs** ([ASSET_SERVER.md](ASSET_SERVER.md)): listings, files, uploads,
  revisions and labels. No metadata, search, thumbnails in a listing, feed or jobs yet.
- **What real libraries look like** (read on that server, 2026-12-18): loose `.usdz` files; item
  folders whose main file is `asset.usda`, `scene.usdc` or `robot.usdc`, not named as the
  folder; thumbnails other tools left, in Omniverse's `.thumbs` and as `preview_thumb.png`.
- **A plugin can register a source only in C++,** against the registry itself:
  `Host::addAssetSource()` and Python's `usdcc.usd.register_asset_source()` aren't built
  ([ASSET_PICKER.md](ASSET_PICKER.md) §9).
- **Drops** onto a viewport, the Outliner, the Attribute Editor, the Layer Editor and the
  timeline's ruler ([FILE_DROP.md](../done/FILE_DROP.md)), for files dragged from the file manager,
  sounds among them.
- **What a browser needs and isn't there:** a New Material or Assign Material command (a binding
  is only a relationship row in the Attribute Editor), and a material dropped on a prim.

## 3. The layers

| Layer | What it does | Used by |
|---|---|---|
| **Thumbnail service** (§4) | A file and its version in, an image out; cached on disk; a queue with what's visible first | Everything below |
| **Browser view** (§5) | One widget over a model: details (columns) or icons (thumbnails), a size slider, selection, drag, a context menu | The Open dialog, the panel |
| **Models** | A folder's listing over `AssetSource`; a library's items over the local index of it (§8.4) | The view |

Three hosts sit on them: the Open dialog (§6), the Asset Browser panel (§7), and the libraries
shown in that panel (§8).

### 3.1 What it stands on

Three things every source has, and nothing else:

| Need | Through | Who has it |
|---|---|---|
| A folder's entries | `AssetSource` ([asset_sources.h](../../src/cpp/usd/include/usdcc/usd/asset_sources.h)) | Local files, WebDAV, S3, the asset server, a plugin that registers one |
| A file's content | `ArResolver`: resolve and open | Every resolver |
| Writing a file | `ArResolver`: can write, open for write, as the Open dialog's save mode asks | Every resolver that saves |

- **Metadata and thumbnails are files** in `.asset_info` (§8.2), read and written like any other.
  No call of a server's own is needed to list a library, tag an item or show its thumbnail.
- **A source that lists but can't be written** is a read-only library: its generated files go to
  the local cache (§4.3) and the user's tags to a file of their own (§8.4).
- **A resolver with no source** can't be browsed, as in the Open dialog today. Its plugin
  registers one (§13, phase 4), or the library is published with an index (§8.6).
- **More than this is an extra** (§8.8), asked of the source and never assumed.

## 4. Thumbnails

### 4.1 Where one comes from

In this order, the first that exists:

1. **`.asset_info`:** `<file name>.png` in the `.asset_info` of the file's folder, or for an item
   folder in its own (§8.2), read through the resolver wherever the folder is. For a linked
   library, the one its index names (§8.6).
2. **The file's own:** a USD file's `AssetPreviewsAPI` default thumbnail
   (`assetInfo.previews.thumbnails.default.defaultImage`), read from the default prim without
   composing the stage.
3. **What other tools leave:** `thumbnail.png` or `thumbnail.jpg` in an item folder (ASWF's
   guidelines, Houdini); `.thumbs/256x256/<file name>.png` beside the file (Omniverse); a
   `*thumb*.png` or `preview.png` in an item folder; `<name>.png` beside `<name>.<ext>`.
4. **The local cache** (§4.3).
5. **A generator** (§4.2), when it's asked for or allowed to run by itself (§4.6). Its result
   goes into the library's `.asset_info` when the library stores them and can be written, else
   into the local cache.

### 4.2 Generators

| Kind | How | Notes |
|---|---|---|
| **Texture** | The image scaled down. EXR and HDR are tone-mapped with the view transform | Read by `HioImage` where Qt can't (§2). A format neither reads gets an icon |
| **HDRI** | As a texture; a lat-long map is recognised by a 2:1 size and an HDR format | |
| **Model** (a USD file) | Opened with its payloads, framed as below, lit by one shipped HDRI, rendered with Storm on a thread of its own | A file over a size limit gets an icon and **Render Thumbnail** |
| **Model** (glTF, FBX, OBJ and what else an import reads) | Read by its plugin into memory, with the import's corrections of units and emission ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §5, §6), then as a USD file | Nothing is written for it. In a library a converted file is kept in `.asset_info` (§8.2, phase 5), for the preview pane and for copies into a stage |
| **Material** | On the shader ball under one fixed HDRI, with Storm | The same shape and light for every material, so a library looks uniform |
| **Sound** | An icon at first, its waveform later | The timeline's rulers draw one already ([AUDIO.md](AUDIO.md)) |
| **Anything else** | An icon by file type | |

- **One size, 512 px, PNG.** It covers the largest tile (about 256 logical pixels) on a high-DPI
  screen. Smaller tiles are scaled down from it, and the scaled copies are kept in memory (§16).
  PNG, because a model's thumbnail has a transparent background and sits on
  the tile's own colour in both themes.
- **More sizes can come later without a change of format:** `<file name>.128.png` beside
  `<file name>.png`. A reader takes the smallest size at least as large as the tile and falls back
  to `<file name>.png`, so libraries with and without them work in either version. Square, so one
  number. Worth it only for linked libraries over the internet, where 1,000 thumbnails at 512 px
  are a few hundred MB (§14.2).
- **A material Storm can't evaluate** (only `outputs:vray:surface`, MDL, RenderMan) gets an icon
  with its context badges, and **Render Thumbnail with <renderer>** for the current renderer.
- **Payloads are loaded.** A published asset often has its geometry behind one: without it there is
  nothing to draw, and no bounds to frame.
- **The size limit** counts the file with the layers it brings in: 200 MB to start with, to be set
  with real files (§14.2). A call to Storm can't be stopped halfway, so the limit is on what goes
  in, not on the time it takes.
- **The view:** the camera the file's `RenderSettings` name, else its only camera. With neither, one
  fixed three-quarter view of its bounds: there a small subject on a large ground is a speck, as the
  shipped shader ball is between its floor and panels, which is why its camera goes first.
- **The light** is the HDRI alone. The file's own lights are off, so that a file is never black for
  want of a light Storm draws, and a folder looks like one.
- **On a thread of its own,** with an OpenGL context of its own, one render at a time. A shader
  Storm hasn't seen before is compiled in the first call for 2 to 4 s, and on the UI thread, where
  final renders are, the app would stand still for that long. None is started while a final render
  runs on this machine.
- **With layers of its own.** OpenUSD has one layer per file for the whole app, so a stage opened on
  the thread would change under it when the user edits the same file. Every layer is read again into
  a copy without a name ([private_stage.h](../../src/cpp/usd/include/usdcc/usd/private_stage.h)),
  which also means that a thumbnail shows the file as it is saved.

**Measured** 2026-12-28 on macOS (Apple M5 Pro, Metal), with other builds running, in a program of
its own: 512 x 512, one HDRI, an engine for each file, from opening the file to the pixels.

| What | Time |
|---|---|
| A cube | 0.05 s |
| One mesh of 1, 5 and 20 million quads (11, 57 and 229 MB) | 0.1, 0.3 and 1 s |
| 2,000 and 20,000 small meshes | 0.15 and 1.1 s |
| The shipped shader ball: the first time, then again | 4.5 s, then 0.5 to 0.9 s |
| A material on a ball that stays loaded, its shader known | 0.05 s, at most 0.2 s |
| The first UsdPreviewSurface, MaterialX surface and MaterialX noise | 2.2, 3.5 and 3.7 s |

- **In turn with a final render** (1920 x 1080) in one context, nothing had to be rebuilt: its frames
  took about as long as before and its pixels were the same.
- **On a thread beside a view that kept drawing,** three runs of 40 thumbnails: the view's longest
  frame was 0.17 s. The pictures were those of the main thread, but for 7 pixels of the shader ball
  by 3 of 255, which differ now and then on the main thread too.

### 4.3 Where generated files go

| Folder | Where |
|---|---|
| A library the user can write to, on disk or on a server, that stores them (§4.6) | Its `.asset_info` (§8.2), written through the resolver |
| A library that doesn't store them | The local cache |
| A library that's read-only | Its `.asset_info`, filled by whoever may write: the studio's command when it publishes (§8.2), or a colleague's usdcc. What's missing there goes to the local cache |
| Any other folder, on disk or on a server | The local cache |

- **Outside libraries nothing is written beside the files.** Browsing Downloads or a project
  folder in the Open dialog mustn't leave hidden folders on the disk and the shares.
- **The local cache** is in the user's cache folder, as the asset cache is, and has the same
  layout: `<cache>/<host and path>/.asset_info/<file name>.png`. One reader serves both.
- **Each generated file records what it was made from:** the source's size and modified time, and
  the generator's version. `AssetListEntry` already has size and time, so a listing needs no
  request more to tell that one is stale.
- **The local cache has a size limit,** 1 GB, those made longest ago out first, and
  **Clear Thumbnail Cache** in the settings.

### 4.4 The queue

For thumbnails usdcc makes by itself (§4.6). One that's asked for goes first.

- **What's visible first,** then what's near. Scrolling away drops what hasn't started.
- **On workers.** The view shows a placeholder and gets the image when it's there.
- **A failure is remembered** for that version of the file, so a broken file isn't tried on
  every scroll.

### 4.5 Files on servers

Rendering a USD file from WebDAV or S3 means downloading it and what it references.

- **By default only what comes with the file:** one in `.asset_info` or the index (§8.2,
  §8.6), one another tool left beside it, or one already in the local cache. Two listings per
  folder, of `.asset_info` and `.thumbs/256x256`, say which files have one, not a request each.
- **Render Thumbnail,** for the selection or the folder, does the rest on request.
- **In a library that stores them and can be written, what it renders is saved into
  `.asset_info`,** so one person's rendering is everyone's thumbnail. No server has to make
  them; one that does is an extra (§8.8), and says that usdcc makes none (§4.6).
- **An image on a server is fetched and scaled by itself only under `always`** (§4.6), and
  then only under a size limit, as that's one file. A larger one waits for Render Thumbnail.

### 4.6 When they're made, and where they're kept

Two settings:

| Setting | Values | Default |
|---|---|---|
| `Thumbnails/create` | `never`, `request`, `local`, `always` | `request` |
| `Thumbnails/storeInLibraries` | `on`, `off`, `never` | `off` |

`Thumbnails/storeInLibraries` comes with phase 5: before there are libraries to store in, it would
change nothing.

- **`never`:** usdcc makes none, with any generator of §4.2, and Render Thumbnail is disabled.
  What's there already is still shown: the first four of §4.1.
- **`request`:** what has to be rendered, a model or a material, only when asked. That's
  Render Thumbnail, for the selection or the folder, and the box in Save to Library (§8.3).
- **An image on this machine or a share is scaled by itself under `request` too,** for what's
  on screen (§4.4): it's a picture already, nothing is rendered or downloaded for it, and a
  folder of textures shows as pictures as it does in a file manager. One on a server waits to
  be asked for, as a model does. `never` stops this as well, in the settings and in a library.
- **`local`:** as `request`, and by itself for what's on screen (§4.4) when the file is on this
  machine or a share.
- **`always`:** by itself for files on servers too, which downloads each one and what it
  references (§4.5).
- **Stored in libraries, off:** everything usdcc makes is kept in the local cache (§4.3), and
  nothing of it is written into a library, unless the library asks for it (below). **On:** into
  the `.asset_info` of a library that can be written. **Never:** as off, and no library can ask.
- **Converted files go where thumbnails go** (§8.2): one rule for everything usdcc generates.
- **A studio** locks either, or gives it another default, as it does any setting
  ([STUDIO_CONFIG.md](../done/STUDIO_CONFIG.md) §5).

**A library says both for itself,** in the `assets.json` of its root (§8.2):

```json
{
  "format": "usdcc-assetinfo",
  "version": 1,
  "thumbnails": { "create": "never", "store": false }
}
```

- **For the whole library.** A folder below the root can't set its own.
- **Either key can be left out,** and the settings hold for it.
- **`"create": "never"`** is for a library whose thumbnails are made another way, by its server
  or by a job on the farm: usdcc makes none there and shows what it's given, an icon otherwise.
- **`"store": true`** is for a team's library that wants to collect them: the first person to
  render one has rendered it for everyone.
- **Written by whoever may write to the library,** in Manage Libraries (§8.3). It needs no
  studio config and no code, and holds on a disk, WebDAV, S3 and a server alike.

**Who says it,** the first that says anything:

| Where | For |
|---|---|
| The source's protocol (§8.8) | Its libraries: a server that makes thumbnails itself |
| `"thumbnails"` in the root's `assets.json` | That library, on any source |
| The library's entry in a studio config (§8.5) | A library the studio can't write to |
| The two settings, locked or defaulted by a studio or neither | A library that says nothing, and every other folder |

- **`store` is the first one found,** except that a user's `never` holds everywhere. A library turns
  it on for a user who left it off, and off for one who turned it on. Outside libraries nothing is
  stored beside the files, whatever is set (§4.3).
- **`create` is the lowest of all that say it,** in the order `never`, `request`, `local`,
  `always`. A library can hold usdcc back and can't make a user's machine render: a user's
  `never` holds everywhere, and so does a library's.
- **It's a rule usdcc keeps,** not one a source can count on from other tools. A server that
  wants no thumbnail but its own refuses the write.

## 5. The view

One widget, `AssetBrowserView`, over an `AssetEntryModel`.

- **Details:** the columns the Open dialog has today (Name, Size, Modified, From), sorted by a
  click.
- **Icons:** a thumbnail, the name under it, and badges (a material's render contexts, a lock for
  read-only). A slider sets the size.
- **Both keep** the selection, the sort order and the position when switching.
- **It asks the thumbnail service** for the rows on screen, nothing else.
- **An entry** of the model has a name, a kind, a size, a modified time, an origin, labels and a
  path or URL. Badges join them with materials.
- **Dragging out** carries the path and the kind, for the drops in [FILE_DROP.md](../done/FILE_DROP.md).
- **Its mode, size and sort order are kept per host:** the dialog's aren't the panel's.

## 6. The Open dialog

- **Its entry list is a model** (`AssetEntryModel`): the same listings, `..`, the busy row,
  Show More, an error in place of the list, Log In. Nothing else about the dialog changes: Places,
  favourites, the path bar, filters, the save mode.
- **A Details / Icons button** beside the path bar.
- **Thumbnails follow §4.5,** so a server's folder isn't downloaded for being looked at.
- **Later: a preview pane** on the right for the chosen file (§7.4), which answers
  [ASSET_PICKER.md](ASSET_PICKER.md) §8 #2.
- **Later: libraries in Places,** so a texture for `inputs:file` can be picked from one. An item
  other machines can't read is copied or asked about as §7.3 says.

The dialog's tests ([asset_picker_test.cpp](../../tests/asset_picker_test.cpp)) go through
`entriesView()`, the `AssetBrowserView`.

## 7. The panel

A side panel, not bound to a stage; it acts on the current one.

### 7.1 Layout

```
+--------------------------------------------------------------------------+
| [ search            ] (All)(Models)(Materials)(Textures)(HDRIs)(Sounds)  |
|                               [Renders in Storm] [Favourites] [= | ::] * |
+----------------+---------------------------------------------------------+
| Libraries      |  [ ]      [ ]      [ ]      [ ]      [ ]                |
|   Mine         |  name     name     name     name     name               |
|     Metal      |  usd mtlx mtlx     usd vray                             |
|     Fabric     |                                                         |
|   Show (lock)  |  [ ]      [ ]      [ ]                                  |
|   Vendor (url) |  name     name     name                                 |
| Online         |                                                         |
|   Poly Haven   |                                                         |
|   ambientCG    |                                                         |
| Places         |                                                         |
|   Favourites   |                                                         |
|   This PC      |                                                         |
|   webdav://    |                                                         |
+----------------+---------------------------------------------------------+
| (o) Brushed steel    Mine / Metal, OpenPBR, 4k      [Add to Stage] [Assign] |
+--------------------------------------------------------------------------+
```

- **The tree:** libraries with their categories, online sources, then the Open dialog's Places
  (favourites, This PC, servers). `*` opens **Manage Libraries** (§8.3).
- **Search** is over names, tags and categories of what the tree has selected, or of every
  library when nothing is, in the local index (§8.4).
- **Filters:** the kinds; "renders in <current renderer>"; favourites. Favourites and recently
  used items are the user's, kept in the settings, so they work for read-only libraries.
- **The strip at the bottom** shows what's selected and its actions.

### 7.2 Kinds and what they do

| Kind | Recognised by | Double-click | Other actions |
|---|---|---|---|
| **Model** | `.usd*` whose default prim isn't a Material; a mesh format [MESH_IMPORT.md](../done/MESH_IMPORT.md) reads | Add as a reference | Add as a payload, Open as Stage |
| **Material** | A USD file whose default prim is a Material, `.mtlx`, a texture set (§9.3) | Assign to the selection | Add to Stage, Open in the Material Editor |
| **Texture** | An image format | Set on the asset field that has the focus | Build a material from the set |
| **HDRI** | §4.2 | Create a dome light, or set the selected one's | Use for the Material Editor's preview |
| **Sound** | An audio format usdcc plays | Add a `SpatialAudio` that plays it, as a drop onto a viewport does | |

- **`.asset_info` says the kind** where it's known (§8.2). Otherwise it's the extension, and for a
  USD file its default prim, read once and kept with the thumbnail (§14.1).
- **A selection of several kinds** offers only what they share.
- **Every action is one undo step.**
- **Dragging** onto the viewport or the Outliner does what [FILE_DROP.md](../done/FILE_DROP.md) says for
  the file; a material dropped on a prim is bound to it.

### 7.3 Adding to a stage

| The item is from | What's written |
|---|---|
| A library every machine reads by the same path: a studio's, a folder on a share, one on a server (`webdav://`, `s3://`, `usdcc://`); Places | A **reference** to the file, by the path the Open dialog would give (relative or logical) |
| An online source, a peer | A **copy**: the material's network or the model's file next to the stage, its textures in a folder beside it |
| A personal library on this machine | What the user answers: a **copy**, or the file's path as it is. The question says that no other machine can read the path, and has a box to remember the answer (`Libraries/personalItems`: `ask`, `copy`, `path`; `ask` by default) |

- **Why:** a studio's library is where everyone can read it, and a reference follows its
  updates. A personal folder and a download cache exist on one machine only, and a stage that
  points there breaks everywhere else.
- **The same holds in the Open dialog** (§6), when an item is picked for a path that goes into a
  layer: the same question, the same answer remembered. The copy goes next to that layer.
- **A stage that was never saved** has nowhere for a copy: usdcc asks to save it first, and
  Cancel there adds nothing.
- **A `.usdz`** is copied as the one file it is when it's a model, and unpacked when it's a
  material, whose network goes into the stage. A reference reads it in place.
- **A modifier or the context menu** chooses the other one, without a question.
- **Where the source has revisions** (§8.8), Add to Stage offers the newest or the revision or
  label the strip shows, as [ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md) writes them in a path.
- **No stage references a file in `.asset_info`.** It's usdcc's working space, and sooner or
  later someone deletes it as a cache. A converted file there (§8.2) is what a copy starts from,
  into `imported/<stem>/` beside the layer as [MESH_IMPORT.md](../done/MESH_IMPORT.md) §5 has it. A
  reference points at the original, `guy.gltf`, through its file-format plugin, as the import's
  Reference mode does.

### 7.4 The preview pane

Later. A larger, live view of what's selected, in the panel and in the Open dialog:

- **A model:** a small viewport to orbit, from `loadPreviewStage()`.
- **A texture:** the image, with exposure and channels.
- **A material:** `ShadingPreviewWidget`.

## 8. Libraries

### 8.1 Where they come from

| Library | Where | Can be changed |
|---|---|---|
| **Mine** | `libraries/Mine` in the user's data folder | Yes |
| **More of the user's** | Any folder the user makes one, at any address a source lists: a disk, a share, `webdav://`, `s3://`, `usdcc://`, a plugin's scheme | Where the source writes and the login may |
| **Folders** | The `Libraries/folders` setting, `USDCC_LIBRARY_PATH`: paths and addresses | As above |
| **Studio** | The studio config's `libraries` (§8.5) | As above, and can't be removed |
| **Linked** | An `https://` URL of an index (§8.6), for what can't be listed | No |
| **Plugins** | A plugin's `libraries/` | No |
| **Shipped** | `resources/libraries`: MaterialX's example materials, measured presets (§10) | No |

- **An address is what the Open dialog shows for the folder:** `usdcc://show/Props`,
  `webdav://studio/library`. Its server, login and environment are the Asset Servers editor's
  ([REMOTE_ASSETS.md](REMOTE_ASSETS.md) §4), not the browser's.
- **Every server of a protocol that lists is offered as a library** in Manage Libraries (§8.3),
  so a library added with Add from Server ([ASSET_SERVER.md](ASSET_SERVER.md) §15.1) is one
  click away. None is made a library unasked.
- **Whether it can be changed** is asked of the resolver for the library's root when it's read,
  and again when a write is refused.

Nothing shadows anything: an item's id is `<library>/<id>`, as an asset source's is, and every
library is shown.

### 8.2 On disk

```
Plastics/
  red_plastic.mtlx
  smoke_clear.mtlx
  guy.gltf
  guy_diffuse.png
  Crate/                    an item folder: Crate/Crate.usd
    Crate.usd
    textures/
    .asset_info/
      assets.json           describes Crate itself
      Crate.usd.png
  .asset_info/
    assets.json             the folder's tags, and its loose files' entries
    red_plastic.mtlx.png
    smoke_clear.mtlx.png
    guy.gltf.png
    guy.gltf.usdc           converted; its textures point at ../guy_diffuse.png
```

**What exists is what the folder holds.** Every file in a format the browser knows is an item,
whether or not any metadata names it. One without an entry has no tags of its own: its kind comes
from its extension (and a USD file's default prim), and it has its folder's tags.

**An item folder is one item.** Everything in it belongs to the item and is listed only as its
files: `Crate/textures/wood.png` isn't a texture of its own in the grid. A folder is an item:

- **when its `assets.json` says so,** naming the main file (`"item": "Brushed Steel.usda"`).
  `"item": false` says it isn't, whatever a rule would say;
- **or when an item rule matches it** (§8.7): by default a USD or `.mtlx` file with the folder's
  own name (`Crate/Crate.usd`, as ASWF's asset guidelines and Houdini's gallery have it), a file
  named `asset`, `scene`, `root` or `main`, or a single USD file at its top.

**`.asset_info` holds everything usdcc adds,** so the assets stay as they were delivered and a
folder looks clean to anyone without usdcc:

| File | What | If it's deleted |
|---|---|---|
| `assets.json` | The metadata people type: names, tags, licence, where it came from | Lost |
| `<file name>.png` | The thumbnail, 512 px; more sizes later as `<file name>.<size>.png` (§4.2) | Rendered again |
| `<file name>.usdc` | A glTF, FBX or OBJ file converted by the mesh import (§4.2) | Converted again |
| `<file name>.textures/` | Textures embedded in a `.glb`, written out for its converted file | Converted again |

- **The full file name plus a suffix,** so `guy.gltf` and a `guy.usd` beside it don't collide.
- **A loose file is described by its folder's `.asset_info`; an item folder by its own,** so an
  item takes its tags and thumbnail along when it's moved or copied.
- **A converted file doesn't copy textures.** It points at the originals beside the source
  (`../guy_diffuse.png`), so a library doesn't double in size.
- **The browser never lists `.asset_info`** as content, nor any other folder whose name starts
  with a dot.
- **On Windows** a leading dot doesn't hide a folder: usdcc sets the hidden attribute when it
  creates one.
- **On a shared folder** it's created with the parent folder's group and permissions, so the next
  person can still tag.
- **Clear Generated Files** removes thumbnails and conversions and keeps `assets.json`. Each
  generated file records what it was made from (§4.3), so a stale one is made again, as the mesh
  import's `provenance()` and `sourceState()` already do for its converted files.
- **No stage references anything in `.asset_info`** (§7.3).

`assets.json` in a folder of loose files:

```json
{
  "format": "usdcc-assetinfo",
  "version": 1,
  "folder": { "tags": ["plastic"] },
  "items": {
    "red_plastic.mtlx": { "name": "Red plastic", "tags": ["red", "glossy"] },
    "smoke_clear.mtlx": { "tags": ["transparent", "grey"], "license": "CC0" },
    "guy.gltf":         { "kind": "model", "tags": ["character"] }
  }
}
```

and in an item folder:

```json
{
  "format": "usdcc-assetinfo",
  "version": 1,
  "item": "Crate.usd",
  "kind": "model",
  "tags": ["wood", "prop"],
  "license": "CC0",
  "source": "ambientCG"
}
```

- **A folder's tags apply to everything below it;** an item's own tags add to them.
- **The root's `assets.json` has what's for the whole library:** `"thumbnails"` (§4.6), the list
  of its tags (`"tagList": ["glossy", "metal", "plastic"]`, §8.4), and the item rules every folder
  below starts from (§8.7).
- **Unknown keys are ignored.**
- **An entry whose file is gone** is ignored and listed among the library's problems, not deleted:
  a share half synced or a checkout in progress may bring the file back. **Clean Up** removes such
  entries, and offers to move one that looks renamed (a new file of the same size and extension in
  that folder).
- **What a file carries itself is read when it has no entry:** the title and keywords ambientCG
  puts in its USD files' layer metadata, a USD file's `assetInfo`. It's never written: changing a
  tag in usdcc never rewrites an asset (§15).
- **Read when** usdcc starts, a setting changes, something is saved, or on Reload. Not when the
  panel opens: an offline share would hang it, as [WORKSPACES.md](../done/WORKSPACES.md) §5 found. A
  library's items are kept in the user's data folder between runs (the local index, §8.4), and a
  reload reads again only the `assets.json` files whose modified time or ETag changed, which the
  folder listings already give.
- **A studio's tool:** a Python command that fills a library's `.asset_info` folders (kinds,
  thumbnails, conversions) and writes `library.json` for a library published on a web server
  (§8.6). A library is prepared once, not on every artist's machine.

### 8.3 Managing them

- **Save to Library...** on a Material prim (the Outliner, the Material Editor), on a prim with
  a model under it, on a file in Places: asks for the library, the category, the name and tags
  (from the library's list);
  copies the files; writes its `assets.json`. **Render Thumbnail** is a box in the dialog, on
  unless thumbnails are never made there (§4.6): rendered on a worker, with a placeholder until
  it's there, and kept where that library's thumbnails are kept.
- **In a library of the user's:** rename, move to another category, edit tags, Render Thumbnail,
  remove (to the trash). Renaming and moving take the item's entry and generated files along.
- **Writing `assets.json`** reads it fresh, applies only this change (one tag added to one item),
  and writes it so that two people tagging different items of one folder don't overwrite each
  other:
  - **on disk,** through a temporary file and a rename;
  - **through a protocol with a conditional save** (WebDAV, S3, the asset server), only if the
    file is still the version that was read, and once more from the start when it isn't;
  - **through any other resolver,** read again just before the write: the best there is.
- **On a folder:** **Treat as Item**, **Open as Folder** and **Set Main File** write the folder's
  explicit entry; **Subfolders Are Items When They Contain...** edits its item rules (§8.7).
- **Clean Up** and **Clear Generated Files** (§8.2), per library.
- **In any other:** **Copy to Mine**.
- **Manage Libraries,** as the Asset Servers dialog is built: the list on the left with what each is
  (personal, folder, server, studio, link), Add Folder, Add Address (with the Open dialog to choose
  the folder, on a server too), Add Link, New Library, Remove, Reload, the library's item rules, its
  list of tags (§8.4), and its thumbnails: when they're made and whether they're stored in it
  (§4.6), with who said so when it isn't the library. A studio's can't be removed and says which
  config it's from.

### 8.4 Categories and tags

- **A category is the item's folder path** inside the library: `Metal`, `Props/Crates`. It works
  on any share and needs no file of its own. Moving an item to another category moves its folder.
- **Tags come from the library's list,** `"tagList"` in the `assets.json` of its root. A folder's
  tags apply to everything below it; an item's own add to them (§8.2).
  - **The list is edited in Manage Libraries only** (§8.3), by whoever may write to the library.
    Tagging offers what's in it and takes nothing else. Where there's no list there's nothing to
    choose from, and the tag field says where one is made.
  - **A tag that isn't in the list** can still be in a file: another tool wrote it, or it was
    taken off the list. It's kept, shown and found, and listed among the library's problems, where
    it can be added to the list or removed from the items.
- **Your tags on a library you can't write to** go in a file in the user's data folder, keyed by
  library and item id, beside favourites and recently used items. They're from that library's list
  too, so one without a list can't be tagged by those who only read it. The browser shows them with
  the library's, marked as yours. An online source's list is the tags its API has.
- **Search runs on a local index** of each library, in the user's data folder: every item's
  name, kind, tags and category, built in the background from the listings and the `assets.json`
  files, and read again where a folder's modified time or ETag changed. It needs nothing from
  the source but listing and reading. A source that searches itself is asked in its place
  (§8.8).
- **A library on a server is indexed up to 20,000 items,** in the background. Beyond that, search
  is over the folder shown and what's been visited, and says so.
- **What the browser works out itself:** the kind, a material's render contexts and shading model
  (OpenPBR, Standard Surface, UsdPreviewSurface, MDL), whether it has textures and at what
  size, the licence, the library.
- **Not planned:** a catalog file that separates categories from folders, as Blender's
  `blender_assets.cats.txt` does. An item can be in one category either way, and tags cover the
  rest.
- **Not planned either: a database.** Houdini keeps its gallery in SQLite. SQLite's file locking
  isn't reliable on network shares, where studio libraries live, and a database can't be read or
  merged by hand.

### 8.5 The studio config

A new section, beside `workspaces` and `validation` ([STUDIO_CONFIG.md](../done/STUDIO_CONFIG.md) §3):

```json
"libraries": {
  "folders": [
    "//nas/library/show",
    "../libraries/shared",
    { "path": "usdcc://vendor/Library", "thumbnails": { "create": "never" } }
  ],
  "links": [{ "name": "vendor", "url": "https://assets.example.com/vendor/library.json" }],
  "itemRules": [{ "file": "{folder}.usd*" }, { "file": "asset.usd*" }],
  "online": false
}
```

- **`folders`** as the other sections' are: relative to the config's file, and none relative in
  a config that came from a URL. An address (`usdcc://`, `webdav://`, `s3://`) is taken as it is,
  and means the server the stage's environment has under that name.
- **An entry of `folders` can be an object,** with `path` and `thumbnails`: what §4.6 has a
  library say for itself, for one the studio can't write to.
- **The two thumbnail settings** are locked or defaulted as any setting is, in the config's
  `settings` and `defaults`, and aren't repeated here.
- **`itemRules`** are the rules for every library that sets none (§8.7).
- **`links`** as an asset source's URL.
- **`online: false`** turns the online sources (§10) off and hides them.

### 8.6 A linked library

`library.json` on any web server, with the library's folders beside it: the way to browse what
can't be listed, plain `https://` first of all.

- **The index is the only list there is,** because a web server can't list a folder: a file it
  doesn't name doesn't exist for the browser. It's generated by the studio's command (§8.2) from
  the folders and their `.asset_info`, never edited, so it holds every file that was there when
  the command ran.
- **What it holds:** every folder's `assets.json`, every item's files with their size and
  SHA-256, and the `.asset_info` files.

- **The URL's rules are an asset source's** ([ASSET_SOURCES.md](ASSET_SOURCES.md) §7): `https://`
  only, no login in it, redirects on the same host, a kept copy with its ETag, a refresh at
  start and hourly, a login asked for when the server refuses.
- **Thumbnails are fetched for what's on screen; an item's files when it's used,** into the
  asset cache, checked against the index's hashes.
- **Read-only.** An item used from one is a copy (§7.3).
- **A library that's written to over the network** is a folder on a protocol that writes (§8.1):
  WebDAV, S3, or an asset server's ([ASSET_SERVER.md](ASSET_SERVER.md)).

### 8.7 Item rules

A rule says: a folder is an item when a file matching this is directly in it, and that file is
its main one.

```json
"itemRules": [
  { "file": "{folder}.usd*" },
  { "file": "{folder}.mtlx", "kind": "material" },
  { "file": "asset.usd*" },
  { "file": "scene.usd*" },
  { "file": "root.usd*" },
  { "file": "main.usd*" },
  { "file": "*.usd*", "onlyOne": true }
]
```

That list is the one shipped.

- **`file`** is a name with `*` for any characters. `{folder}` is the folder's own name:
  `{folder}.usd*` matches `Crate/Crate.usd`.
- **`kind`,** optional, says what the item is (§7.2). Without it the main file says.
- **`onlyOne`** has the rule hold only when one file matches: "the single USD file at its top".
- **In order, the first that matches:** which also says which file is the main one when several
  could be. `asset.usd*` before the last rule picks `asset.usda` in a folder that also has
  `arnold_preview.usda`.
- **Only files directly in the folder,** with no difference between capitals and small letters.
- **Items don't nest:** nothing inside an item is looked at.
- **A folder whose name starts with a dot** is never an item, nor looked into.

**Where they're set,** the nearest first:

| Where | For |
|---|---|
| A folder's own `"item"` in its `assets.json` (§8.2) | That folder, whatever the rules say |
| `"itemRules"` in a folder's `assets.json` | Every folder below it, down to one that sets its own |
| The same at the library's root | The library |
| The user's own file (§8.4) | A library that can't be written |
| The studio config's `libraries.itemRules` (§8.5) | Every library that sets none; locked or a default as its settings are |
| The `Libraries/itemRules` setting | Everything else, Places too |

- **`"itemRules": []`** turns the rules off below a folder: `Textures/` stays a tree of files.
- **A list replaces the one above it,** it doesn't add to it: what holds for a folder is one
  list, to be read in one place.
- **In the browser:** **Subfolders Are Items When They Contain...** on a folder opens its list;
  on a file it starts with that file's name. Manage Libraries has the library's, the settings
  the default (§8.3).
- **Telling costs a listing of each subfolder.** They're asked for the tiles on screen first and
  kept in the local index (§8.4) until the folder changes; a source that says what's an item in
  its own listing is believed (§8.8). What a folder of 100,000 subfolders does: §14.2.

### 8.8 What a source can add

Each of these is asked of a protocol as `Versioning` is today
([versioning.h](../../src/cpp/assets/include/usdcc/assets/versioning.h)): it says what it has, and
the browser does without where it has nothing.

| Extra | Without it | With it |
|---|---|---|
| **Search** of the library | The local index (§8.4), up to its limit | The source's, for a library of any size |
| **Metadata in a listing:** kind, name, tags, thumbnail, what's an item | `assets.json` and a listing more per folder | None more |
| **Changing metadata by a call** | `assets.json` written as §8.3 says | The source merges it |
| **A feed of changes** | Reload | What's shown follows |
| **Thumbnails, conversions and descriptions made by the source** | Made by usdcc when asked or set to (§4.6) | There already, and the source says that usdcc makes and stores none |
| **Revisions and labels** (`Versioning`, built) | Not shown | In the item's strip, and in Add to Stage (§7.3) |

- **The asset server is the first that would have them** ([ASSET_SERVER.md](ASSET_SERVER.md)
  §5, §8), as its own phases come. Nothing here waits for one of them, and a plugin's protocol
  can have the same.
- **A source never has to write `assets.json` for the browser.** usdcc writes it as a file
  (§8.3), and a server that keeps an index hears of that as of any other write. For the asset
  server that takes "the server is the one writer of `assets.json`" out of its §5.2.

## 9. Materials

### 9.1 Renderer variants

The file handles them.

- **One `UsdShadeMaterial`, an output per render context:** `outputs:surface` for
  UsdPreviewSurface, `outputs:mtlx:surface`, `outputs:vray:surface`, `outputs:ri:surface`,
  `outputs:mdl:surface`. SimReady, Solaris and Katana do the same (checked online). Variant sets
  are for looks (a colourway, a wear level), not renderers.
- **The browser only reads the contexts:** badges on the tile, and the "renders in <renderer>"
  filter.
- **Save to Library keeps every output** the material has.
- **A material with one context only** can get a UsdPreviewSurface beside it on saving, from the
  values that map across (base colour, roughness, metalness, normal), so every renderer shows
  something. Offered, not done unasked.

### 9.2 Formats

| Format | Plan |
|---|---|
| USD and USDZ with a Material | First |
| `.mtlx` | First, referenced through UsdMtlx. It ignores `fileprefix` (checked online, OpenUSD's docs), so a document that relies on it needs its texture paths written out |
| A folder or zip of PBR textures | First: §9.3 |
| Measured presets (PhysicallyBased) | Shipped as OpenPBR materials (§10) |
| MDL | Later. The catalog and RTX exist ([MATERIAL_EDITOR.md](../done/MATERIAL_EDITOR.md) §3.5); Storm can't show it |
| glTF's materials | Later, through the mesh import |
| V-Ray `.vrmat` | Only as an item the V-Ray plugin adds, if at all |
| `.sbsar` | No: whether Adobe's SDK may be shipped with another application couldn't be confirmed |
| AxF, Arnold `.ass` | No |

### 9.3 A material from a texture set

What users have on disk, and what every online source delivers.

- **By the files' suffixes.** The ones seen (checked online): ambientCG `_Color`, `_Roughness`,
  `_NormalGL`, `_NormalDX`, `_Displacement`, `_Opacity`; Poly Haven `_diff_`, `_rough_`,
  `_nor_gl_`, `_nor_dx_`, `_disp_`, `_arm_`, `_ao_`; GPUOpen `_basecolor`, `_normal`, `_height`,
  `_ORM`.
- **Writes OpenPBR on `outputs:mtlx:surface` and UsdPreviewSurface on `outputs:surface`,** as the
  mesh import does ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §6), and shares its code.
- **Takes care of:** the OpenGL normal map over the DirectX one, packed ARM and ORM maps, colour
  space (sRGB for colour, raw for data), displacement's scale and midpoint, UDIMs, the size in
  the name.

### 9.4 Thumbnails

§4.2: the shader ball, one HDRI, Storm, 512 px. From Save to Library when its box is on (§8.3),
and from Render Thumbnail for a library that has none. Kept where §4.6 says.

## 10. Online sources

Checked online on 2026-12-06 unless it says otherwise.

| Source | What | Plan |
|---|---|---|
| **Poly Haven** | Textures (874), HDRIs and models. CC0. An API without a key; `.mtlx` per size, with every file's URL and hash | Yes |
| **ambientCG** | About 2,900 assets, 2,000 of them materials; HDRIs and models too. CC0. An API without a key; a zip holds the maps, a `.mtlx` and a `.usdc` | Yes |
| **PhysicallyBased** | 122 measured materials as values, no textures. CC0 | Shipped, as OpenPBR materials; refreshed with usdcc's releases |
| **MaterialX's examples** | About 50 `.mtlx` files. Apache-2.0 | Shipped |
| **AMD GPUOpen MaterialX Library** | 454 materials, an open API | Optional, off by default: nothing new since August 2023, and its licence reads "MIT Public Domain", which is neither |
| Fab and Megascans, Substance 3D Assets, NVIDIA vMaterials | No API to browse, no redistribution | Only files the user downloaded, through Places |
| Chaos Cosmos | Not checked; from memory, only inside Chaos' products | As above |
| ShareTextures, Textures.com, Poliigon, FreePBR | Their terms forbid it | No |

- **An online source is a library** to the browser: categories and tags from its API, thumbnails
  by URL, an item's files fetched when it's used, at a size the user picks.
- **Poly Haven's terms** ask for a User-Agent that names the application, and a visible "Powered
  by Poly Haven" where its content is shown. Both are done.
- **ambientCG** has no terms for its API and one person behind it: listings are kept for a day,
  and a failure shows what's cached.
- **`.mtlx` from these is not trusted to load as it is** (§9.2): the material is built from the
  texture set (§9.3), and the source's own file is kept beside it.
- **Nothing is sent** but the request itself: no account, no identifier of the user.
- **`online: false`** in a studio config, or the `Libraries/online` setting, turns them off.

## 11. Peers

- **Send To > Library Item** ([PEERS.md](../done/PEERS.md) §10.3): a new kind for `SendItem`, with the
  item's folder as its files. The receiver's button is **Add to My Library**. Nothing arrives
  before the receiver's yes, as with every kind.
- **Later, a library shared in a room:** the sharer's index goes to the room, and the others see
  "Anna's library" among theirs for as long as both are in it: read-only, thumbnails and items
  by transfer when they're needed, Copy to Mine.
- **Without Peers:** a personal library in a shared or synced folder is already shared.

## 12. Code

| Piece | Where | Qt |
|---|---|---|
| `.asset_info` and `assets.json`, `library.json`, a library, the stack of libraries, the user's own tags | `usdcc_usd`, beside `asset_sources.h` | No |
| An online source | An interface there; Poly Haven and ambientCG as its first two, on `usdcc::assets::httpRequest()` | No |
| Finding a thumbnail that comes with a file (`thumbnail_sources.h`) | `usdcc_usd` | No |
| The thumbnail service: cache, queue, the image generator (`thumbnail_service.h`, `thumbnail_cache.h`, `thumbnail_picture.h`) | `usdcc_usd`'s UI | Yes: `QImage` reads and scales |
| A file as a stage with layers of its own (`private_stage.h`), and what its thumbnail shows (`thumbnail_scene.h`) | `usdcc_usd` | No |
| The render thread (`render/thumbnail_renderer.h`) | `usdcc_render`, beside `HydraFinalRenderer` | Yes: its OpenGL context, `QImage` |
| `AssetBrowserView`, `AssetEntryModel`, `LibraryItemModel` | `usdcc_usd`'s UI, beside `asset_picker.h` | Yes |
| The panel | A `SidePanel`, registered in `panel_types.cpp` | Yes |
| Item rules (§8.7) and the local index (§8.4) | `usdcc_usd`, with the library | No |
| What a source can add (§8.8) | Interfaces in `usdcc_assets`, beside `versioning.h`; a protocol's plugin registers what it has | No |
| A plugin's own source | `Host::addAssetSource()`, and Python's `usdcc.usd.register_asset_source()` ([ASSET_PICKER.md](ASSET_PICKER.md) §6) | No |
| The studio config's section | `StudioConfig`'s `parse()` and `merge()` | No |
| Python | `usdcc.libraries`: list, find, add an item, build an index | |

## 13. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Thumbnails of images** (built, §16) | The service, its local cache and queue (§4.3, §4.4); `Thumbnails/create` (§4.6); reading `.asset_info`'s, other tools' and `AssetPreviewsAPI` thumbnails through the resolver; the texture generator with EXR and HDR | A cache hit and a miss; a changed file renders again; a failure isn't retried; the order of the queue; nothing written beside a folder that isn't a library; a thumbnail read from a test server's `.asset_info` and from `.thumbs` |
| **2. The view in the Open dialog** (built, §16) | `AssetEntryModel` in place of the `QTreeWidget`; `AssetBrowserView` with details and icons (§5, §6) | The dialog's tests on the model; switching modes keeps the selection and the order; nothing fetched for a server's folder |
| **3. Thumbnails of USD files** (built, §16) | The model and material generators with Storm on a thread of its own (§4.2); glTF, FBX and OBJ with the import's corrections; Render Thumbnail; `local` in `Thumbnails/create` (§4.6); the limits | A cube's thumbnail isn't empty; an asset's behind a payload isn't either; a file's camera is used, else the fixed view; a file over the limit keeps its icon; a material's differs from the plain ball's; a final render goes first |
| **4. The panel over folders** | §7.1 with Places only; kinds; the actions of §7.2 by button and menu; dragging out of it, and a material dropped on a prim; Assign Material and Add as Reference as commands; `Host::addAssetSource()` and Python's `register_asset_source()`, so a plugin's resolver is browsed | Each action and its undo; a mixed selection; a source registered from Python is listed |
| **5. Libraries** | §8: a library at an address; `.asset_info` and `assets.json` through the resolver; `Thumbnails/storeInLibraries`, and thumbnails saved into the `.asset_info` of a library that stores them and can be written, on a server too; item folders, their rules (§8.7) and their thumbnails (§4.1); the local index and search (§8.4); Mine, tags and the user's own, Save to Library, Manage Libraries with the list of tags, a library's own `thumbnails` (§4.6), Copy to Mine, Clean Up and Clear Generated Files, converted files kept, the studio config's section, the Python command | The same tests on a folder on disk and on a test server: a rendered thumbnail is there afterwards; a file without an entry is listed; an item folder's files aren't; each shipped rule, a folder's own list, an empty one, and an explicit entry over a rule; a missing file's entry is kept; two writers to one `assets.json`, on disk and with a conditional save; read-only refused; a tag outside the list refused, and one found in a file kept; a studio's can't be removed; reference, copy or the question by library (§7.3), and the answer remembered; a stage never saved asked for first; nothing stored under `never`; nothing referenced in `.asset_info` |
| **6. What a source can add** | §8.8's interfaces; revisions and labels in the strip and in Add to Stage, from `Versioning`; the others used where a protocol has them | A source with none behaves as phase 5 left it; one made up for the test is asked for its search and its listing's metadata |
| **7. Materials** | §9.3's texture sets; the context badges and filter; the UsdPreviewSurface offered on saving | Each naming convention builds the same material; a packed map |
| **8. Linked and online** | §8.6; Poly Haven and ambientCG; the shipped libraries; `online: false` | On a local test server: a listing, a fetch checked by hash, a failure showing the cache; nothing requested when off |
| **9. Peers and the preview pane** | §11's Send To; §7.4 | Sending and adding on two instances |

No phase needs an asset server. Phases 1 to 5 use only §3.1.

Phases 1 to 3 give the Open dialog its icons and are useful alone. [FILE_DROP.md](../done/FILE_DROP.md)
is built, so the panel has its drags from phase 4 on.

## 14. Questions

### 14.1 Decided

On 2026-12-28, but for the first, which was tried (§2).

| Question | Decision |
|---|---|
| How `.hdr` is read | OpenUSD's `HioImage`, for every format Qt can't read (§4.2) |
| An item only this machine can read, picked in the Open dialog or added to a stage | Ask: copy it, or use its path. The answer can be remembered (§7.3) |
| A copy into a stage that was never saved | Ask to save it first (§7.3) |
| A `.usdz` copied into a stage | A model stays one file, a material is unpacked (§7.3) |
| Which tags there are | Only those of the library's list, edited in Manage Libraries; the user's own tags too (§8.4) |
| How much of a library on a server is indexed for search | Up to 20,000 items, in the background (§8.4) |
| A library that wants thumbnails stored, and a user who wants nothing written | The library decides, unless the user's setting is `never` (§4.6) |
| Sounds | A fifth kind, with the panel in phase 4 (§7.2) |
| Where the thumbnails of USD files are rendered | On a thread of their own, not in a process of their own nor on the UI thread (§4.2) |
| Payloads, for a thumbnail | Loaded, up to a size limit (§4.2) |
| How a model is framed | By the file's own camera, else one fixed view of its bounds (§4.2) |
| Telling a model from a material in a plain folder | With the thumbnail, for what's on screen: it means opening the file's root layer, too much for a folder of thousands on a server. The tile says "USD file" until then. In a library, `.asset_info` keeps the answer |
| The `library.json` of a very large linked library | One file, not pages as Blender's remote libraries have them, until a real library is too big for it |
| Two people tagging in the same second, through a resolver that isn't one of usdcc's protocols | One change can be lost, as such a resolver has no conditional save (§8.3). The plugin documentation says so |
| The shader ball's credit | The shipped Standard USD Shader Ball is CC BY 4.0, by the licence file beside it. Thumbnails of it that are shipped in a library name it (phase 8) |

### 14.2 To be measured

1. **Storm on a thread of its own on Windows,** where it draws with OpenGL (§4.2). It needs a
   machine with a GPU: the hosted runners' OpenGL is too old, and the test says so there. On Linux
   it draws, in CI with Mesa's software OpenGL.
2. **The size limit of a model's thumbnail** (§4.2), with real files and a slower GPU.
3. **Item rules in a folder of very many subfolders** (§8.7): a listing for each. Only for
   what's on screen, and such a folder shown as folders until then? In phase 5, on a server.
4. **Smaller thumbnails for linked libraries** (§4.2): what the grid of a real linked library
   downloads. In phase 8; the studio's command also writes `<file name>.128.png` if it's too much.

### 14.3 Later

1. **The Material Editor's shape and HDRI folders** (`Materials/previewShapePaths`,
   `Materials/previewHdriPaths`): keep them as they are, or make them libraries of their kind?
   Once libraries exist.
2. **Tags worked out from the file:** transparent from a material's opacity or transmission,
   metal from its metalness, a dominant colour from the thumbnail. Shown as filters, not stored.
3. **Writing tags into a USD file** on request, for a file leaving usdcc for another tool. Not
   until someone asks.

## 15. Not planned

- **A dependency on the asset server,** or on any one protocol (§3.1).
- **Anything written beside files outside a library** (§4.3), or outside `.asset_info` in one.
- **Tags written into asset files** (§8.2): changing a tag never rewrites an asset.
- **A database** for metadata (§8.4).
- **A catalog file** for categories (§8.4).
- **Shadowing between libraries:** ids are qualified (§8.1).
- **Browsing a store that has no API** (Fab, Substance, Cosmos), or one whose terms forbid it.
- **`.sbsar`, AxF, `.ass`** (§9.2).
- **Swatches in the Material Editor's node graph or palette:** as
  [MATERIAL_EDITOR.md](../done/MATERIAL_EDITOR.md) says.
- **Uploading** to an online source.

## 16. As built

Phases 1 to 3, built 2026-12-28. The code: [thumbnail_service.h](../../src/cpp/usd/include/usdcc/usd/thumbnail_service.h),
[thumbnail_sources.h](../../src/cpp/usd/include/usdcc/usd/thumbnail_sources.h),
[asset_browser_view.h](../../src/cpp/usd/include/usdcc/usd/asset_browser_view.h) and
[asset_entry_model.h](../../src/cpp/usd/include/usdcc/usd/asset_entry_model.h).

### 16.1 Thumbnails

- **`Thumbnails/create`** is `never`, `request` (the default), `local` or `always`, on Settings >
  Assets with **Clear Thumbnail Cache**.
- **A picture `<name>.png` beside a file** isn't taken as its thumbnail when the file is an
  everyday picture itself (PNG, JPEG, BMP, WebP): `wood.jpg` and `wood.png` are two pictures.
- **`AssetPreviewsAPI`** is read from the file's root layer. On a server that needs the file, so
  it's only looked for under `always`. A text layer over 32 MB isn't parsed for it.
- **EXR and HDR** go through the default display and view (`Color/display`, `Color/view`), and are
  made again when those change.
- **Limits:** four files at once; 64 MB for an image on a server under `always`; 1.5 GB decoded
  for one `HioImage` reads. What is over a limit has an icon.
- **In memory,** up to 256 MB, are copies of 128, 256 or 512 px, by the size of the tiles.
- **The record** of what a cached file was made from (path, size, modified time, generator) is a
  text of the PNG itself, so there is no second file to lose.

### 16.2 Models and materials

- **Render Thumbnail** is in a file's menu with icons shown, for the selection when the file is in
  it, and makes them again whatever their size and wherever they are. **Render Missing Thumbnails**
  is in the menu beside the files, for the folder. A tile has three dots in its corner until its
  picture is there. What can't be made is said once, when the last one is done.
- **A thumbnail that comes with a file stays its thumbnail,** also after Render Thumbnail.
- **Limits under `local` and `always`:** 200 MB for the file with every layer it names, those of
  variants that aren't chosen too; on a server also 64 MB for the file itself.
- **A material** is what the file's default prim is, or the first one in a file with nothing else to
  show. It is on the Standard USD Shader Ball under `studio_wizja_02_1k`, whatever the Material
  Editor's preview is set to. One without a surface for Storm keeps its icon.
- **A file with only proxies** shows those, and an animated one its first frame.
- **Without a GPU** a file takes most of a minute, as Storm works out the HDRI's light for each
  one. With one it isn't noticed.
- **Quitting waits** for the call to Storm that is running: up to a few seconds while it compiles a
  shader.
- **Warnings about these files** are in the Log at Debug level only.
- **Not noticed:** a change to a file that the thumbnail's file references. Render Thumbnail makes it
  again. Value clips, and references with file format arguments, still share the app's layers.

### 16.3 The view

- **The button** right of the path bar's star switches to icons and back; a slider beside it, there
  with icons only, sets their size, as Ctrl and the wheel do. The dialog keeps mode and size for
  the next time.
- **A long name** takes two lines and is shortened in the middle, as its end says what the file is.
- **A tile's tooltip** says what the other columns of the details do.
- **The busy bar, Show More, Log In and an error** have a line of their own among the icons.

### 16.4 Checked

By the tests ([thumbnails_test.cpp](../../tests/thumbnails_test.cpp),
[thumbnails_server_test.cpp](../../tests/thumbnails_server_test.cpp),
[asset_browser_view_test.cpp](../../tests/asset_browser_view_test.cpp),
[private_stage_test.cpp](../../tests/private_stage_test.cpp),
[thumbnail_render_test.cpp](../../tests/thumbnail_render_test.cpp)), the second on the
tests' own WebDAV server. In the app on macOS, looked at in both built-in themes: a folder of 70
files, with PNG, HDR, a broken PNG and a USD file with a thumbnail in `.asset_info`; and one of 24
with models, six materials, glTF, OBJ, STL, FBX, Alembic and a broken file, under `local` and with
Render Thumbnail. The longest the UI thread stood still in the second was 0.07 s, and quitting while
it rendered went well.

On Linux the tests draw with Mesa.

**Not checked:** in the app, a folder on a real server, Windows and Linux; a material's thumbnail
with a renderer other than Storm (§4.2) isn't built.
