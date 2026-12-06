# Asset Browser (plan)

One panel to find and use models, materials, textures and HDRIs: from folders, from libraries (the
user's own, a studio's, a linked one, an online one), with thumbnails. The same view gives the
Open Asset / Stage dialog an icons mode. A "material library" is this panel filtered to materials.

**Status:** planned 2026-12-06. Nothing is built. "Checked" below means read in this repository;
"checked online" means read on the live site or API on 2026-12-06; everything else is an
assumption until it's tried.

## 1. Decisions

- **One panel, the Asset Browser,** with kind filters (All, Models, Materials, Textures, HDRIs).
  No separate material library panel. Other places open it filtered: the Material Editor on
  Materials.
- **Three layers,** each usable without the next (§3): a thumbnail service, a browser view with a
  details mode and an icons mode, and the models that feed it (a folder's listing, a library's
  index).
- **The Open Asset / Stage dialog uses the same view** (§6): the details it has today, and icons.
- **Folders and libraries side by side.** A folder is browsable as it is. A library adds an index,
  categories, tags and thumbnails of its own (§8).
- **Libraries, as elsewhere in usdcc:** the user's own, which can be changed; and read-only ones
  from a folder, from a link (`https://`), or from the studio config. **Copy to Mine** makes an
  editable copy.
- **Generated thumbnails go in a local cache only,** never next to the files (§4.3). A library
  carries its own.
- **Files on servers show only thumbnails that come with them,** and are rendered on request
  (§4.5).
- **Renderer variants are the file's business** (§9.1): one `UsdShadeMaterial` with an output per
  render context. The browser reads which contexts an item has, and shows and filters by them.
- **Adding to a stage** (§7.3): a reference for an item of a studio or folder library; a copy,
  with its textures next to the stage, for an item of a personal or online library.
- **A category is the folder path inside the library.** Tags are free text. No catalog file (§8.4).
- **Online sources are on by default,** and a studio config can turn them off (§10).
- **Peers:** first Send To for one item; a library shared in a room later (§11).
- **The order** (§13): thumbnails and the icons view in the Open dialog first, the panel next,
  libraries and materials after that.

## 2. What exists today

All checked.

- **No library of assets, materials or HDRIs, no thumbnail grid, no thumbnail renderer.**
  [MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) §1 and §7 say "not planned: thumbnails or swatches",
  which stays true for the node graph and its palette; this plan is about files.
- **The library pattern has no shared class.** Workspaces
  ([workspace_library.h](../src/cpp/ui/include/usdcc/ui/workspace_library.h)), validation profiles
  and themes each implement the same stack: the user's folder, a folder list in the settings, the
  studio config's folders, an environment variable, plugins, what's shipped.
- **Asset Sources is the one with a link** ([ASSET_SOURCES.md](ASSET_SOURCES.md)): a source from a
  path or an `https://` URL, a kept copy with its ETag, a refresh at start and hourly, studio
  sources that can't be removed, and Copy to Mine in its dialog.
- **The Open dialog** ([ASSET_PICKER.md](ASSET_PICKER.md),
  [asset_picker.cpp](../src/cpp/usd/src/asset_picker.cpp)) lists folders on disk and on servers
  through `AssetSource`. An entry has a name, a size, a modified time and where it came from. Its
  list is a `QTreeWidget` of hand-built items, so a second view of the same entries needs a model
  first. Its §8 #2 defers "thumbnails or a preview of the chosen file".
- **Rendering off screen:** `HydraFinalRenderer`
  ([hydra_final_renderer.h](../src/cpp/usd/include/usdcc/usd/render/hydra_final_renderer.h)) runs
  any Hydra delegate and returns its AOVs; Storm gets an offscreen context of its own.
- **A material on a shape under an HDRI:** `ShadingPreviewStage` and `ShadingPreviewWidget`
  ([shading_preview.h](../src/cpp/usd/include/usdcc/usd/shading_preview.h)), with six shipped
  shapes (a shader ball among them) and 14 HDRIs in `resources/preview`.
- **A stage opened on a worker, without payloads:** `loadPreviewStage()`
  ([preview_stage.h](../src/cpp/usd/include/usdcc/usd/preview_stage.h)).
- **EXR:** [linear_exr.h](../src/cpp/usd/include/usdcc/usd/linear_exr.h) reads and writes. No
  reader for `.hdr` was found outside Hydra.
- **Peers:** `PeersController::SendItem` and `registerReceiver()`
  ([peers_controller.h](../src/cpp/ui/include/usdcc/ui/peers_controller.h)) send a kind of thing
  with its files and say what the receiver does with it.
- **Downloads:** `usdcc::assets::httpRequest()` and `DiskCache`.
- **What a browser needs and isn't there:** a New Material or Assign Material command (a binding
  is only a relationship row in the Attribute Editor), and drops onto the viewport and the
  Outliner ([FILE_DROP.md](FILE_DROP.md), planned).

## 3. The layers

| Layer | What it does | Used by |
|---|---|---|
| **Thumbnail service** (§4) | A file and its version in, an image out; cached on disk; a queue with what's visible first | Everything below |
| **Browser view** (§5) | One widget over a model: details (columns) or icons (thumbnails), a size slider, selection, drag, a context menu | The Open dialog, the panel |
| **Models** | A folder's listing over `AssetSource`; a library's items over its index (§8.2) | The view |

Three hosts sit on them: the Open dialog (§6), the Asset Browser panel (§7), and the libraries
shown in that panel (§8).

## 4. Thumbnails

### 4.1 Where one comes from

In this order, the first that exists:

1. **The library's index** names one (§8.2).
2. **A sidecar** next to the file: `thumbnail.png` or `thumbnail.jpg` in an item's folder, or
   `<name>.png` beside `<name>.<ext>`.
3. **The file's own:** a USD file's `AssetPreviewsAPI` default thumbnail
   (`assetInfo.previews.thumbnails.default.defaultImage`), read from the default prim without
   composing the stage.
4. **The cache** (§4.3).
5. **A generator** (§4.2), whose result goes into the cache.

### 4.2 Generators

| Kind | How | Notes |
|---|---|---|
| **Texture** | The image scaled down. EXR and HDR are tone-mapped with the view transform | `.hdr` needs a reader (§14 #1). Formats Qt can't read get an icon |
| **HDRI** | As a texture; a lat-long map is recognised by a 2:1 size and an HDR format | |
| **Model** (a USD file) | Opened without payloads on a worker, framed by its bounds, lit by one shipped HDRI, rendered with Storm off screen | A file over a size limit, or one that takes too long, gets an icon and **Render Thumbnail** |
| **Material** | On the shader ball under one fixed HDRI, with Storm | The same shape and light for every material, so a library looks uniform |
| **Anything else** | An icon by file type | |

- **512 px, PNG.** The view scales down.
- **A material Storm can't evaluate** (only `outputs:vray:surface`, MDL, RenderMan) gets an icon
  with its context badges, and **Render Thumbnail with <renderer>** for the current renderer.
- **One render at a time:** Storm's offscreen context is one for the process, and final renders
  use it too. A final render comes first.

### 4.3 The cache

- **In the user's data folder,** as the asset cache is. Never beside the files: a studio's
  library and a server are read-only, and a user's folders shouldn't fill with files usdcc made.
- **Keyed by** the file's logical path or URL, its size and its modified time, and the generator's
  version. `AssetListEntry` already has size and time, so a listing needs no request more.
- **A size limit,** oldest out first, and **Clear Thumbnail Cache** in the settings.
- **A library's own thumbnails aren't in it:** they belong to the library (§8.2).

### 4.4 The queue

- **What's visible first,** then what's near. Scrolling away drops what hasn't started.
- **On workers.** The view shows a placeholder and gets the image when it's there.
- **A failure is remembered** for that version of the file, so a broken file isn't tried on
  every scroll.

### 4.5 Files on servers

Rendering a USD file from WebDAV or S3 means downloading it and what it references.

- **By default only what comes with the file:** the index's, a sidecar (one small request), or
  one already in the cache.
- **Render Thumbnail,** for the selection or the folder, does the rest on request.
- **Textures under a size limit** are fetched and scaled, as that's one file.

## 5. The view

One widget, `AssetBrowserView`, over a `QAbstractItemModel`.

- **Details:** the columns the Open dialog has today (Name, Size, Modified, From), sorted by a
  click.
- **Icons:** a thumbnail, the name under it, and badges (a material's render contexts, a lock for
  read-only). A slider sets the size.
- **Both keep** the selection, the sort order and the position when switching.
- **It asks the thumbnail service** for the rows on screen, nothing else.
- **Roles** a model gives: name, kind, size, modified, origin, path or URL, version, badges,
  whether it's a folder.
- **Dragging out** carries the path and the kind, for the drops in [FILE_DROP.md](FILE_DROP.md).
- **Its mode, size and sort order are kept per host:** the dialog's aren't the panel's.

## 6. The Open dialog

- **Its entry list becomes a model** (`AssetEntryModel`): the same listings, `..`, the busy row,
  Show More, an error in place of the list, Log In. Nothing else about the dialog changes: Places,
  favourites, the path bar, filters, the save mode.
- **A Details / Icons button** beside the path bar.
- **Thumbnails follow §4.5,** so a server's folder isn't downloaded for being looked at.
- **Later: a preview pane** on the right for the chosen file (§7.4), which answers
  [ASSET_PICKER.md](ASSET_PICKER.md) §8 #2.
- **Later: libraries in Places,** so a texture for `inputs:file` can be picked from one (§14 #2).

The dialog's tests ([asset_picker_test.cpp](../tests/asset_picker_test.cpp)) go through
`entriesView()`, a `QTreeWidget` today, and change with it.

## 7. The panel

A side panel, not bound to a stage; it acts on the current one.

### 7.1 Layout

```
+--------------------------------------------------------------------------+
| [ search                    ] (All)(Models)(Materials)(Textures)(HDRIs)  |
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
  library when nothing is.
- **Filters:** the kinds; "renders in <current renderer>"; favourites. Favourites and recently
  used items are the user's, kept in the settings, so they work for read-only libraries.
- **The strip at the bottom** shows what's selected and its actions.

### 7.2 Kinds and what they do

| Kind | Recognised by | Double-click | Other actions |
|---|---|---|---|
| **Model** | `.usd*` whose default prim isn't a Material; a mesh format [MESH_IMPORT.md](MESH_IMPORT.md) reads | Add as a reference | Add as a payload, Open as Stage |
| **Material** | A USD file whose default prim is a Material, `.mtlx`, a texture set (§9.3) | Assign to the selection | Add to Stage, Open in the Material Editor |
| **Texture** | An image format | Set on the asset field that has the focus | Build a material from the set |
| **HDRI** | §4.2 | Create a dome light, or set the selected one's | Use for the Material Editor's preview |

- **A library's index says the kind.** In a plain folder it's the extension, and for a USD file
  its default prim, read once and kept with the thumbnail (§14 #3).
- **A selection of several kinds** offers only what they share.
- **Every action is one undo step.**
- **Dragging** onto the viewport or the Outliner does what [FILE_DROP.md](FILE_DROP.md) says for
  the file; a material dropped on a prim is bound to it. Until that's built, the buttons and the
  context menu are the way.

### 7.3 Adding to a stage

| The item is from | What's written |
|---|---|
| A studio library, a folder library, Places | A **reference** to the file, by the path the Open dialog would give (relative or logical) |
| A personal library, an online source, a peer | A **copy**: the material's network or the model's file next to the stage, its textures in a folder beside it |

- **Why:** a studio's library is where everyone can read it, and a reference follows its
  updates. A personal folder and a download cache exist on one machine only, and a stage that
  points there breaks everywhere else.
- **A stage that was never saved** has nowhere for a copy: the item is referenced from where it
  is, with a note, and collected on the first save (§14 #4).
- **A modifier or the context menu** chooses the other one.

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
| **More of the user's** | Any folder the user makes one, on a shared or synced drive too | Yes |
| **Folders** | The `Libraries/folders` setting, `USDCC_LIBRARY_PATH` | No |
| **Studio** | The studio config's `libraries` (§8.5) | No, and can't be removed |
| **Linked** | An `https://` URL of an index (§8.6) | No |
| **Plugins** | A plugin's `libraries/` | No |
| **Shipped** | `resources/libraries`: MaterialX's example materials, measured presets (§10) | No |

Nothing shadows anything: an item's id is `<library>/<id>`, as an asset source's is, and every
library is shown.

### 8.2 On disk

```
Show/
  library.json
  Metal/
    Brushed Steel/
      Brushed Steel.usda
      textures/
      thumbnail.png
  Props/
    Crate/
      Crate.usd
      thumbnail.png
```

- **One folder per item,** named as the item, holding its file, what the file needs, and
  `thumbnail.png`. The layout the ASWF's asset guidelines and Houdini's asset gallery use.
- **Files usdcc writes are whole on their own:** the thumbnail through `AssetPreviewsAPI`, and
  the title, tags, licence and where it came from in the layer's metadata, as ambientCG's USD
  files have them (checked online). Another application reads them without `library.json`.
- **`library.json`** is the index:

```json
{
  "format": "usdcc-library",
  "version": 1,
  "name": "show",
  "label": "Show library",
  "items": [
    {
      "id": "metal/brushed-steel",
      "kind": "material",
      "name": "Brushed Steel",
      "category": "Metal",
      "tags": ["metal", "anisotropic"],
      "file": "Metal/Brushed Steel/Brushed Steel.usda",
      "thumbnail": "Metal/Brushed Steel/thumbnail.png",
      "contexts": ["", "mtlx", "vray"],
      "license": "CC0",
      "files": [{ "path": "Metal/Brushed Steel/textures/steel_basecolor.png", "size": 4194304, "sha256": "..." }]
    }
  ]
}
```

- **Paths are relative to the index.** `files` lists everything the item needs, so a linked or a
  peer's library can fetch exactly that. Unknown keys are ignored.
- **A folder without `library.json` is scanned,** and what the scan finds is kept in the user's
  data folder in the same format. Its thumbnails are generated (§4).
- **One format, three ways to get it:** a folder's scan, a URL, a room (§11).
- **Read when** usdcc starts, a setting changes, something is saved, or on Reload. Not when the
  panel opens: an offline share would hang it, as [WORKSPACES.md](WORKSPACES.md) §5 found.
- **A studio's tool:** a Python command that writes `library.json` and the thumbnails for a
  folder, so a library is prepared once, not on every artist's machine.

### 8.3 Managing them

- **Save to Library...** on a Material prim (the Outliner, the Material Editor), on a prim with
  a model under it, on a file in Places: asks for the library, the category, the name and tags;
  copies the files; renders the thumbnail on a worker, with a placeholder until it's there.
- **In a library of the user's:** rename, move to another category, edit tags, Render Thumbnail,
  remove (to the trash).
- **In any other:** **Copy to Mine**.
- **Manage Libraries,** as the Asset Servers dialog is built: the list on the left with what
  each is (personal, folder, studio, link), Add Folder, Add Link, New Library, Remove, Reload.
  A studio's can't be removed and says which config it's from.

### 8.4 Categories and tags

- **A category is the item's folder path** inside the library: `Metal`, `Props/Crates`. It works
  on any share and needs no file of its own. Moving an item to another category moves its folder.
- **Tags** are free text, per item.
- **What the browser works out itself:** the kind, a material's render contexts and shading model
  (OpenPBR, Standard Surface, UsdPreviewSurface, MDL), whether it has textures and at what
  size, the licence, the library.
- **Not planned:** a catalog file that separates categories from folders, as Blender's
  `blender_assets.cats.txt` does. An item can be in one category either way, and tags cover the
  rest.

### 8.5 The studio config

A new section, beside `workspaces` and `validation` ([STUDIO_CONFIG.md](STUDIO_CONFIG.md) §3):

```json
"libraries": {
  "folders": ["//nas/library/show", "../libraries/shared"],
  "links": [{ "name": "vendor", "url": "https://assets.example.com/vendor/library.json" }],
  "online": false
}
```

- **`folders`** as the other sections' are: relative to the config's file, and none relative in
  a config that came from a URL.
- **`links`** as an asset source's URL.
- **`online: false`** turns the online sources (§10) off and hides them.

### 8.6 A linked library

`library.json` on any web server, with its items beside it.

- **The URL's rules are an asset source's** ([ASSET_SOURCES.md](ASSET_SOURCES.md) §7): `https://`
  only, no login in it, redirects on the same host, a kept copy with its ETag, a refresh at
  start and hourly, a login asked for when the server refuses.
- **Thumbnails are fetched for what's on screen; an item's files when it's used,** into the
  asset cache, checked against `files`' hashes.
- **Read-only.** An item used from one is a copy (§7.3).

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
| MDL | Later. The catalog and RTX exist ([MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) §3.5); Storm can't show it |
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
  mesh import does ([MESH_IMPORT.md](MESH_IMPORT.md) §6), and shares its code.
- **Takes care of:** the OpenGL normal map over the DirectX one, packed ARM and ORM maps, colour
  space (sRGB for colour, raw for data), displacement's scale and midpoint, UDIMs, the size in
  the name.

### 9.4 Thumbnails

§4.2: the shader ball, one HDRI, Storm, 512 px. On Save to Library, and for a library that has
none.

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

- **Send To > Library Item** ([PEERS.md](PEERS.md) §10.3): a new kind for `SendItem`, with the
  item's folder as its files. The receiver's button is **Add to My Library**. Nothing arrives
  before the receiver's yes, as with every kind.
- **Later, a library shared in a room:** the sharer's index goes to the room, and the others see
  "Anna's library" among theirs for as long as both are in it: read-only, thumbnails and items
  by transfer when they're needed, Copy to Mine.
- **Without Peers:** a personal library in a shared or synced folder is already shared.

## 12. Code

| Piece | Where | Qt |
|---|---|---|
| The index, a library, the stack of libraries | `usdcc_usd`, beside `asset_sources.h` | No |
| An online source | An interface there; Poly Haven and ambientCG as its first two, on `usdcc::assets::httpRequest()` | No |
| The thumbnail service: cache, queue, generators | `usdcc_usd`; the generators that render, beside `HydraFinalRenderer` | Images as bytes below, `QImage` at the view |
| `AssetBrowserView`, `AssetEntryModel`, `LibraryItemModel` | `usdcc_usd`'s UI, beside `asset_picker.h` | Yes |
| The panel | A `SidePanel`, registered in `panel_types.cpp` | Yes |
| The studio config's section | `StudioConfig`'s `parse()` and `merge()` | No |
| Python | `usdcc.libraries`: list, find, add an item, build an index | |

## 13. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Thumbnails of images** | The service, its cache and queue (§4.3, §4.4); sidecar and `AssetPreviewsAPI` thumbnails; the texture generator with EXR and HDR | A cache hit and a miss; a changed file renders again; a failure isn't retried; the order of the queue |
| **2. The view in the Open dialog** | `AssetEntryModel` in place of the `QTreeWidget`; `AssetBrowserView` with details and icons (§5, §6) | The dialog's tests on the model; switching modes keeps the selection and the order; nothing fetched for a server's folder |
| **3. Thumbnails of USD files** | The model and material generators with Storm (§4.2); Render Thumbnail; the limits | A cube's thumbnail isn't empty; a material's differs from the plain ball's; a final render goes first |
| **4. The panel over folders** | §7.1 with Places only; kinds; the actions of §7.2 by button and menu; Assign Material and Add as Reference as commands | Each action and its undo; a mixed selection |
| **5. Libraries** | §8: the index, Mine, folders, the scan, Save to Library, Manage Libraries, Copy to Mine, the studio config's section, the Python command | A library read from a folder with and without an index; read-only refused; a studio's can't be removed; reference or copy by library (§7.3) |
| **6. Materials** | §9.3's texture sets; the context badges and filter; the UsdPreviewSurface offered on saving | Each naming convention builds the same material; a packed map |
| **7. Linked and online** | §8.6; Poly Haven and ambientCG; the shipped libraries; `online: false` | On a local test server: a listing, a fetch checked by hash, a failure showing the cache; nothing requested when off |
| **8. Peers and the preview pane** | §11's Send To; §7.4 | Sending and adding on two instances |

Phases 1 and 2 give the Open dialog its icons and are useful alone. [FILE_DROP.md](FILE_DROP.md)
phase 1 gives the panel its drags whenever it comes.

## 14. Open questions

1. **Reading `.hdr`:** OpenUSD's Hio reads it for Hydra. Use Hio for every format Qt can't read,
   or add a small reader? Hio, if its plugins are found off the render thread. To be tried.
2. **A library's item picked in the Open dialog** for a path that goes into a layer: an online
   or personal item has no path another machine can read. Copy it next to the layer first, as
   §7.3 does? Recommended, with the dialog saying so.
3. **Telling a model from a material in a plain folder** means opening each USD file's root
   layer. Cheap for one, not for a folder of thousands on a server. Do it with the thumbnail,
   only for what's on screen, and show "USD file" until then.
4. **A copy into a stage that was never saved** (§7.3): reference now and collect on the first
   save, or ask to save first? The first, recommended.
5. **How long a Storm thumbnail takes,** and whether one offscreen context can serve thumbnails
   and a final render in turn without rebuilding. To be measured in phase 3, before its limits
   are set.
6. **An index of a very large library:** one file, or pages as Blender's remote libraries have
   them? One file until a real library is too big for it.
7. **The Material Editor's shape and HDRI folders** (`Materials/previewShapePaths`,
   `Materials/previewHdriPaths`): keep as they are, or make them libraries of their kind? Later,
   once libraries exist.
8. **The shader ball's credit:** the shipped Standard USD Shader Ball is reported as CC BY 4.0.
   Check that the credits name it before thumbnails of it are shipped in a library.
9. **USDZ:** read in place as a package, or unpacked when an item is copied into a stage?
   Unpacked for a copy, in place for a reference.

## 15. Not planned

- **Thumbnails written beside files** usdcc doesn't own (§4.3).
- **A catalog file** for categories (§8.4).
- **Shadowing between libraries:** ids are qualified (§8.1).
- **Browsing a store that has no API** (Fab, Substance, Cosmos), or one whose terms forbid it.
- **`.sbsar`, AxF, `.ass`** (§9.2).
- **Swatches in the Material Editor's node graph or palette:** as
  [MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) says.
- **Uploading** to an online source.
