# Importing Meshes from Other Formats

Bring a glTF, GLB, OBJ, PLY, STL, FBX or Alembic file into a stage, with its materials and
textures. OpenUSD file format plugins read them: Adobe's pack and OpenUSD's own, and usdcc's
FBX plugin. This plan covers what an import makes, where it puts the files, and
how it is asked for. Dropping a file from Finder or Explorer, for any file type including USD, is
[FILE_DROP.md](FILE_DROP.md)'s, which calls the import described here.

**Status:** phases 0–5 built, 2026-11-29 and -30 (§11): File > Import... converts or references
one file or several, with their textures, the units/axis correction and Settings > Import;
`usdcc.usd.import_asset()` does the same from Python; re-import; Draco-compressed glTF and
Alembic; FBX through usdcc's own plugin with ufbx. Phase 6, 2026-12-25: Copy into the stage,
which builds the file's prims in the stage itself (§3.1), and 2026-12-26 the MCP tool (§10). "Checked" below means read in this repository or a dependency's source, "measured" means
tried on macOS arm64 with OpenUSD 26.08 and Adobe's 2026.07 pack.

## 1. Decisions

- **The readers are OpenUSD file format plugins.** Adobe's pack reads glTF, OBJ, PLY and STL,
  OpenUSD's `usdAbc` reads Alembic (§2). usdcc adds no parser for a format they cover; FBX is
  the one it adds (§8.1).
- **Three modes, Import (convert) by default:**
  - **Import:** the file is converted to `.usdc` in the project, its textures are written out as
    files, and the stage references the converted file.
  - **Reference:** the stage references the source file itself, through the plugin.
  - **Copy into the stage:** the file's meshes and materials are built in the layer being
    edited, with no `.usdc`; only its textures are written out as files (§3.1).
- **The stage's units and axis are fixed on the prim holding the reference,** never inside the
  converted file. That file stays a faithful copy of the source.
- **One undo step per import,** however many files it brings in.
- **File filters come from the registry.** Every file dialog that takes a stage or a reference
  lists what `SdfFileFormat::FindAllFileFormatExtensions()` returns. A new format plugin shows up
  with no change to usdcc.
- **FBX through ufbx** (MIT or public domain) in a plugin of usdcc's own (§8.1). `usdfbx` stays
  local-only, as [USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §5 decided.
- **PLAN.md's question 9** (non-USD formats, "out of scope until explicitly requested") is
  answered by this plan.

## 2. What there is

*Checked:*

- **The readers ship.** The `adobe-fileformats` pack (Adobe's USD-Fileformat-plugins 2026.07,
  Apache-2.0) is in the standard package on all four platforms: `usdGltf`, `usdObj`, `usdPly`,
  `usdStl` and `usdSpz` ([USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §3, §5;
  [ARM64_RELEASES.md](ARM64_RELEASES.md)). `test_data/formats/` has one triangle in each of
  `.gltf`, `.obj`, `.ply` and `.stl`, and the pack check opens each with one Mesh.
- **Materials.** By default the plugins write each material twice: as a `UsdPreviewSurface`
  network and as an OpenPBR MaterialX one. usdcc keeps that default
  ([USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §8, question 7).
- **Textures in a `.glb`.** `usdGltf` registers a package resolver for `.gltf` and `.glb`, so a
  texture inside the file has an asset path into the package.
- **Arcs.** `prim_actions::addArc()` adds a reference or payload as one undo step
  ([COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) §4), and `createPrim()` makes the prim that holds
  it ([CREATE_MENU.md](CREATE_MENU.md) §3).
- **The gaps, before phase 1:** every file dialog hard-coded `*.usd *.usda *.usdc *.usdz`, and
  nothing converted, wrote textures out, or adjusted units.

*Measured* (phase 0), with `test_data/formats/`:

| File | `defaultPrim` | `upAxis` | `metersPerUnit` | Materials |
|---|---|---|---|---|
| `.glb`, `.gltf` | the file's stem | `Y` | 1 | Both networks, interface inputs on the Material, colour spaces set (`sRGB` / `raw` on each `UsdUVTexture`, `colorSpace` on the asset inputs) |
| `.obj` with `.mtl` | the stem | none | none | Both networks; `Kd`'s texture comes through |
| `.ply` | the stem | `Y` | 1 | None |
| `.stl` | the stem | `Z` | none | None |

- **Every texture is a package path,** even one beside an `.obj` or a `.gltf`:
  `/abs/textured_cube.glb[base.png]`, `/abs/tri.obj[direct-checker.png]`. So one way of writing
  them out (`ArResolver::OpenAsset()`) covers every format.
- **`SdfLayer::OpenAsAnonymous()` doesn't work for these.** The plugins then name the default
  prim `_` and write the textures' paths without the package. `convert()` reads with
  `FindOrOpen()` and a format argument of its own, which the plugins ignore, so a file read
  before is read again.

## 3. The modes

| | Import (convert), the default | Reference (live) |
|---|---|---|
| What the stage gets | A reference to `imported/Helmet/Helmet.usdc` | A reference to `Helmet.glb` |
| Textures | Files in `imported/Helmet/textures/` | Read from inside the source file |
| Readers that need the plugin | Only usdcc, once, at import | Every reader, on every open: the render node, the web viewer, peers, other DCCs, a usdz |
| When the source changes | **Re-import** (§7) | Shows on the next reload |
| Good for | Anything that goes into a shot or an asset | Checking a file, iterating while someone re-exports it |

Import is the default because a stage that references a `.glb` breaks wherever the pack isn't
installed, and that's most places outside usdcc. The mode is a setting (§9), and the import
dialog and the drop menu ([FILE_DROP.md](FILE_DROP.md)) can choose the other one each time.

A USD file is never converted. Importing a `.usd` just adds a reference to it, so every mode
does the same thing.

### 3.1 Copy into the stage

The third mode has no file between the source and the stage: what a reference to the converted
`.usdc` would bring in is written into the edit target instead.

| | Copy into the stage |
|---|---|
| What the stage gets | The meshes and materials themselves, as specs of the layer being edited |
| Textures | Files in `imported/Helmet/textures/`, as an image can't live in a layer |
| Readers that need the plugin | Only usdcc, once, at import |
| When the source changes | Import it again: there's no link back, so no Re-import (§7) |
| Good for | A mesh to edit in place, a stage that should be one file, a stage not saved yet |

- **Converting** is §4's steps 1 to 6, without the provenance: `convert()` with `Mode::Copy`
  reads the file, writes the textures, keeps the networks the options name, and hands the
  layer back in memory (`Conversion::layer`) rather than saving it.
- **Placing** (`authorCopy()`): the layer's default prim is copied with `SdfCopySpec` onto the
  new prim, which is then what §5 says: an Xform (the file's own type, when that can take a
  transform), `kind = component`, the correction first in `xformOpOrder`. Material bindings,
  connections and other paths inside the copy point at the copy. It's one undo step, and
  Undo leaves the textures, as it leaves a conversion's files.
- **Animation** keeps its speed, as through a reference: the copied times are scaled when the
  file's `timeCodesPerSecond` differs from the stage's (`prim_copy::retime()`), and moved for an
  edit target with a layer offset. A glTF's times are in seconds, one time code per second, so
  10 seconds become 240 frames at 24.
- **Textures** are named as the edit target's layer names a file: relative to it when it's
  saved (`./imported/Helmet/textures/base.png`), else absolute. A texture that can't be written
  out (a UDIM set, one that can't be read) is named by its absolute path, since the copy isn't
  beside the source.
- **The folder** is the one a conversion would use, and only `textures/` in it is written.
  Replace replaces `textures/` and leaves what else is there, such as an earlier conversion's
  `.usdc`. A file with no textures writes nothing, so a PLY or an STL goes into a stage never
  saved; one with textures is refused there until a folder is chosen. The picker finds out
  as Import is pressed (`hasTexturesToWrite()`, which reads the file through its plugin, so
  it takes a moment for a big one) and stays open, saying which files need the folder.
- **What a reference does and a copy doesn't:**
  - Root prims beside the default prim aren't copied. A reference wouldn't show them
    either, but an internal reference to one would have worked. The notification says so.
  - There's no payload to unload: **As a payload** is off for a copy.
- **Size.** The geometry is in the layer being edited. In a `.usda` that is text: a big mesh
  makes a big, slow file, where a conversion's `.usdc` stays small. Not checked for yet.
- **A USD file and Alembic.** A USD file is referenced in this mode too: copying one, with its
  own arcs and relative paths, is `copyPrims()`'s job ([COPY_AND_FLATTEN.md](../in-progress/COPY_AND_FLATTEN.md)
  §3.2). An Alembic file still starts on Reference (§8).

## 4. Converting

1. **Open the source** with `SdfLayer::FindOrOpen()`, with a format argument that makes it a
   fresh read (§2). The plugin reads it into one layer, which is copied into an anonymous
   `.usdc` layer.
2. **Choose the output folder** (§5) and check it's free. If `Helmet.usdc` is already there,
   ask: **Replace**, **Keep Both** (`Helmet1`), or **Cancel**.
3. **Write out the textures.** Every `SdfAssetPath` value that resolves into the source (a
   package path such as `Helmet.glb[texture_0.png]`, or a path relative to an `.obj`) is opened
   with `ArGetResolver().OpenAsset()` and written to `textures/<name>`. The name is the package's
   inner file name (`base.png`), without Adobe's `direct-` prefix; two different textures of one
   name become `base.png` and `base_1.png`. A UDIM set (`<UDIM>`) is left where it is, with a
   warning. With no textures, there's no `textures/` folder.
4. **Rewrite the asset paths** to `./textures/<name>`, relative to the new layer.
5. **Set the layer's metadata:**
   - `defaultPrim`, if the plugin left it empty (the first root prim)
   - `upAxis` and `metersPerUnit`, from the source format's convention when the plugin left them
     out (glTF: Y-up, metres)
   - `customLayerData["usdcc:import"]`: `source` (absolute), `size`, `modified`, `sha256`,
     `materials` and `imported` (when), for re-import (§7)
6. **Materials:** keep the networks the import options name (§6), and delete the others.
7. **Save** with `SdfLayer::Export()` to `<stem>.usdc`.
8. **Make the prim and add the reference** on the stage (§5), as one undo step.

File > Import... runs steps 1–7 (`mesh_import::convert()`) on a thread of its own, with a busy
dialog that shows only if it takes a while, and step 8 (`mesh_import::place()`) back on the UI
thread. A failure leaves nothing behind: files are written to a temporary folder beside the
target (`.Helmet.importing-<id>`) and moved into place at the end, and only then is the stage
edited. Undo takes the prim away but leaves the files, as there's no telling whether something
else uses them by then.

## 5. Where things go

**The files.** Next to the edit target's layer: `<layer folder>/imported/<stem>/`, holding
`<stem>.usdc` and `textures/`.
- The folder name is a setting. A studio config can lock it ([STUDIO_CONFIG.md](STUDIO_CONFIG.md) §5).
- An anonymous, never-saved layer has no folder. Save to is then empty and Import refuses,
  saying why, until one is chosen or the file is referenced (§9); `import_asset()` raises unless it's given `folder`.

**The prim.** Called by the file's stem, made valid (`TfMakeValidIdentifier`, keeping a leading
digit: `2 chairs` is `_2_chairs`) and unique among its siblings (`Helmet`, `Helmet1`).
- An Xform with `kind = component`, holding the reference.
- Where it goes depends on how the import was asked for:
  - **File > Import…:** under the selected prim, or at the stage's default prim when nothing or
    several prims are selected. The picker's title names the parent, as the Create menu
    does ([CREATE_MENU.md](CREATE_MENU.md) §3).
  - **A drop:** where [FILE_DROP.md](FILE_DROP.md) §3 says.

**Units and axis.** OpenUSD doesn't convert either across a reference. So when the converted
layer's `upAxis` or `metersPerUnit` differs from the stage's, the import puts the correction on
the new prim as one `xformOp:transform:importCorrection`:
- Y-up into Z-up: +90° about X
- metres into centimetres: ×100

It's an op of its own, so the user's own translate, rotate and scale stay clean, and the
Attribute Editor shows the correction under a name that says what it is. It's first in
`xformOpOrder`, the outermost, applied to the file's whole contents. The import's options can turn it
off.

The units a file has when it doesn't say: glTF, OBJ and PLY are Y-up in metres, STL is Z-up in
millimetres (as CAD and 3D printing write it), and a USD file has USD's own fallbacks (Y-up,
centimetres). A stage that doesn't say is Y-up in centimetres too, as USD has it, so a glTF into a
fresh stage is scaled ×100.

**The stage's range.** A stage with no start and no end time code gets the file's, in whole frames
at the stage's frame rate, so the timeline plays all of the animation: a 10-second glTF gives a new
stage frames 0 to 240. Every mode does it, and the notification says so.
- A stage with a range of its own keeps it, and a file with no animation sets none.
- What the file plays is its own start to end time code, else its first to last time sample
  (`animatedRange()`).
- Several files imported at once give the range that holds them all.
- USD reads the range from the root layer, so it goes there whatever the edit target is, or to the
  session layer for an import into that. It's part of the import's one undo step.

## 6. Materials and textures

- **Which networks to keep,** an import option and a setting:

  | Option | Keeps | Readers |
  |---|---|---|
  | **Both**, the default | `UsdPreviewSurface` and OpenPBR MaterialX | Everything |
  | Preview surface | `UsdPreviewSurface` | Storm, the web viewer ([STAGE_WEB_VIEWER.md](../planned/STAGE_WEB_VIEWER.md) §7), usdz, most DCCs |
  | MaterialX | OpenPBR | Renderers with MaterialX: Arnold, Cycles, RTX |

- **Colour spaces.** Base colour and emissive textures are sRGB. Normal, roughness, metallic,
  occlusion and opacity are raw. *Measured:* the glTF plugin already sets both
  `inputs:sourceColorSpace` and `colorSpace`, so the import leaves them as they are.
- **glTF's packed textures** (metallic in B, roughness in G of one image) stay one file, read by
  two channels. That's how both networks already wire them.
- **OBJ:** `.mtl` maps to a preview surface as far as its few parameters go (`Kd`, `Ks`, `Ns`,
  `d`, `map_Kd`, `map_Bump`). A material the plugin can't map gets a grey preview surface, and
  the import reports it rather than failing.
- **Emission.** *Checked* in Adobe's source: the glTF and OBJ readers (`gltfImport.cpp`,
  `objImport.cpp`) put the file's emissive colour, strength included, into OpenPBR's
  `emission_color`, and set `emission_luminance` to a fixed 1000 nits, for a physical camera.
  glTF and OBJ have no physical unit for emission, so the 1000 is the reader's, not the file's.
  OpenPBR's graph multiplies the two. Storm asks for a material's `glslfx` network, then its
  `mtlx` one, and uses the universal `outputs:surface` only when neither is there, so it draws the
  OpenPBR network: an emissive glTF (many Sketchfab models are black with an emissive texture)
  came out bright white. *Measured* on 2026-11-29 with a 25 MB Sketchfab `.glb`.

  The **Emission** option (`Options::emission`, the `Import/emission` setting):

  | Choice | Does | For |
  |---|---|---|
  | **As the file shows it**, the default | Every luminance of exactly 1000 becomes 1, so OpenPBR shows what the preview surface network and glTF viewers show | Storm, the web viewer, renderers without a camera exposure |
  | Physical (1000 nits) | Leaves the reader's 1000 | Physically lit scenes: a 100,000-lux sun and an exposure, where 1 nit is invisible |

  It applies to glTF, GLB and OBJ only (`hasAdobeEmission()`), and only to values of exactly
  1000. FBX's reader can carry a file's own `emission_luminance` (from an OpenPBR material in
  Maya), so an FBX's values always stay. The choice is recorded in the provenance (`emission:
  "file"` or `"physical"`), and the notification says how many were changed. Reference mode
  can't change the plugin's values, so a referenced emissive glTF is still white in Storm.
- **Toon outlines.** Many toon models (Sketchfab, VRoid) draw their outlines as an "inverted
  hull": a slightly bigger copy of each mesh, single-sided (`doubleSided = 0`) and facing inward,
  which only shows as a rim when back faces are culled. usdcc's viewport draws back faces unless
  **Cull Backfaces** is on (`Viewport/cullBackfaces`), so the hull covers the model in the outline
  colour. *Measured* on 2026-11-29 with the same Sketchfab `.glb`. The import is right; turn on
  Cull Backfaces to see it. Decided 2026-11-30: the viewport's default stays off, so flipped
  normals stay visible ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md)). Path tracers that render
  single-sided meshes from both sides show the hull in a final render too. Tools > Sketchfab >
  Remove outlines takes the hull out ([OUTLINE_HULLS.md](OUTLINE_HULLS.md)).
- **Dropping a network** removes the Material's outputs for it (`outputs:surface` and
  `outputs:displacement` for the preview surface, `outputs:mtlx:*` for MaterialX) and the
  Material's children only those outputs lead into. The Material's own inputs stay.
- **PLY and STL** have no materials. Vertex colours come in as `displayColor`, and the
  import binds no material.
- **Material names:** `/Helmet/Looks/<name>`, the plugin's own scope if it makes one. They stay
  inside the referenced file, so two imports never collide.

## 7. Re-import

The converted layer records where it came from (§4 step 5): `mesh_import::provenance()` reads it,
`sourceState()` compares the source's size and modification time (Unchanged, Changed, Missing).

- **Re-import** is in a reference's or payload's ⋮ menu in the Attribute Editor's Composition
  section and in the Dependencies panel's menu ([COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) §4,
  §7), for a file that is a conversion. `mesh_import::reimport()` converts the source again with
  the materials and emission it was converted with, over the same folder (Replace), off the UI
  thread; then the layer is reloaded (`reloadConverted()`) and a notification says what came in.
  The stage's own edits (`over`s on the referenced prims, material bindings, the correction op)
  stay, because they're in the stage, not in the converted file. It isn't an undo step: it
  changes files, not the stage.
- **The Dependencies panel's State** says **source changed** when the source's size or
  modification time differs. The SHA-256 is recorded, not compared yet.
- A source that has moved or is missing leaves Re-import disabled, its tooltip saying where it
  was looked for.
- *Not checked:* on Windows, replacing a `.usdc` a stage has open may fail, as the file can be
  in use; the notification then says so. A renamed source writes a file of another name, which
  the reference doesn't name; the notification warns.

## 8. Formats

| Format | Reader | State | What's missing |
|---|---|---|---|
| glTF, GLB | `usdGltf` (Adobe) | Ships, Draco-compressed meshes included (§8.2) | |
| OBJ | `usdObj` (Adobe) | Ships | `.mtl` works (§2) |
| PLY, STL | `usdPly`, `usdStl` (Adobe) | Ship | Nothing: geometry and vertex colours only |
| SPZ (Gaussian splats) | `usdSpz` (Adobe) | Ships | Out of scope here. It isn't a mesh, but the registry-driven filters list it anyway |
| Alembic | OpenUSD's `usdAbc` | Ships: OpenUSD has been built with `--alembic` (Ogawa only) since PR #65 | Alembic is usually referenced live, not converted: it's often big and animated. Its default mode is **Reference** (`suggestedMode()`), whatever Settings > Import says. Converting stays possible, animation included |
| FBX | **ufbx** v0.23.1 in `usdccFbx`, a file format plugin of usdcc's own (§8.1) | Ships | Skinning, blend shapes, animation, cameras and lights |
| Blender (`.blend`) | `bpy` from PyPI in a worker process, through an import converter | Planned in [BLENDER_IMPORT.md](../planned/BLENDER_IMPORT.md) | Everything: Import mode only, with Cycles node networks when the Cycles pack is installed |
| Others (DAE, 3DS, …) | — | Not planned | Assimp could read them, but it would be a second, weaker reader for glTF and OBJ too. Only worth it if someone asks for one of them |

### 8.1 FBX through ufbx

FBX is the format most often asked for, and `usdfbx` can't ship because it links Autodesk's SDK
statically. ufbx reads FBX itself, with no SDK. `src/plugins/fbx/` is a usdcc plugin with only a
`usd/` part, as the remote asset protocols are (`usdcc_add_file_format()` in
`cmake/modules/UsdccPlugin.cmake`; the `FBX` build feature, `USDCC_BUILD_FBX`, on by default):

- **`UsdccFbxFileFormat`** registers `fbx` as an `SdfFileFormat`, read-only; written out, a layer
  prints as `.usda`. ufbx (`external/ufbx`, v0.23.1, commit `26a482a`, MIT or public domain, its
  licence in the plugin's `licenses/ufbx/`) is compiled into it, as C++.
- **What it writes** (`fbx_reader.cpp`): a root Xform named after the file (the default prim,
  `kind = component`), the node hierarchy as Xforms with `xformOp:transform`, each mesh with its
  face-varying normals, UV sets (`st`, `st1`, ...) and vertex colours (`displayColor`), and a
  GeomSubset per material. Materials are `UsdPreviewSurface` from ufbx's PBR view of FBX's
  Phong, Lambert and PBR properties: base colour, metallic, roughness, emission, opacity and
  the normal map, each a value or a `UsdUVTexture`.
- **Axes and units:** ufbx turns the file into Y-up, right-handed, in the geometry and
  transforms (`UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY`), and the file's units are
  `metersPerUnit`. The import's correction (§5) then only has to turn Y-up into the stage's.
- **Textures:** a file beside the FBX or where it says, by absolute path; an embedded one as
  `<file>.fbx[<name>]`, which **`UsdccFbxPackageResolver`**, an `ArPackageResolver` in the same
  plugin, serves from the FBX (read once per file and kept while it's unchanged). A conversion
  writes both out (§4).
- **Not yet:** skinning and blend shapes (`UsdSkel`), animation, cameras and lights. Static
  meshes cover most uses.
- **Measured** on `test_data/formats/two_materials.fbx`, an ASCII FBX that `make_fbx_cube.py`
  writes: Z-up in centimetres, a node moved 50 cm up, two Phong materials on three faces each,
  one texture beside the file and one embedded. It reads as Y-up, `metersPerUnit = 0.01`, the
  move along +Y, two subsets, and both textures resolve. *Not tried:* a binary FBX from Maya,
  3ds Max or Blender.

### 8.2 Draco

*Checked* in Adobe's source: `USD_FILEFORMATS_ENABLE_DRACO=ON` didn't decode anything. A fetched
tinygltf is a static library with the implementation in it, so the plugin's own `tinygltf.cpp`
isn't compiled, and `TINYGLTF_ENABLE_DRACO`, set only on `usdGltf`, never reaches the code that
parses: `KHR_draco_mesh_compression` was silently ignored and the mesh's points read as zeros.
`deps/usd-plugins/patches/adobe-fileformats-draco.patch` gives the tinygltf target the define and
Draco. With it the pack is built with `-DUSD_FILEFORMATS_ENABLE_DRACO=ON -Ddraco_ROOT={usd}`, on
OpenUSD's own `libdraco` (not a copy: [USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §2), and
`test_data/formats/draco_cube.glb`, which `make_draco_cube.py` writes with OpenUSD's
`draco_encoder`, is in the pack's check. *Measured* on macOS arm64; CI builds the pack again
for every platform, as the pin changed.

## 9. Asking for it

- **File > Import…** (`mesh_import::importInteractively()`), enabled when a stage is current,
  opens the asset picker filtered by the registry (§1), titled **Import into /World**, with the
  options in its Options section ([ASSET_PICKER.md](../in-progress/ASSET_PICKER.md) §3.3), open by default:

  ```
  ▼ Options
    Mode        (•) Import (convert)  ( ) Reference the file  ( ) Copy into the stage
    Save to     [/show/shot/imported/Helmet          ][…]
    Materials   [Both ▾]
    Emission    (•) As the file shows it  ( ) Physical (1000 nits)
                [☑] Fix units and axis, to the stage's Z-up, 1 cm
                [ ] As a payload, which can be unloaded
                                  [Cancel]  [Import]
  ```

  Until 2026-12-07 this was a dialog of its own after the picker. In the picker the options
  follow the files as they are chosen (`ImportOptionsPanel`):
  - **Emission** shows for glTF, GLB and OBJ only (§6), and while nothing is chosen.
  - **Mode:** a USD file has only Reference, and an Alembic file starts on it. A mode the user
    picked stands for whatever is chosen next, where it can. With **Copy into the stage**
    (§3.1), Save to is where the textures go and As a payload is off.
  - **Save to** is the chosen file's folder, `imported/Helmet`. A folder typed for one file stays
    while that file is chosen, and another file gets its own again. One chosen with **…** is where
    every import then goes, each in a folder of its own.
  - **A stage never saved** has no folder beside it: a warning above the buttons says so and
    Import is off, until a folder is chosen or the file is referenced. A copy needs one only
    for a file with textures: Import reads the files to see, then warns, naming those that
    have them, and is off until there's a folder ([ASSET_PICKER.md](../in-progress/ASSET_PICKER.md) §3.3).

  When Save to holds files already (for a copy, its `textures/`), it asks **Keep Both**,
  **Replace** or **Cancel**, after the picker has closed.
- **Several files at once:** the picker takes several (`pickAssets()`, Shift and Ctrl/Cmd in its
  list). The options are for all of them, Save each in naming the
  folder each gets a folder of its own in; USD files among them are referenced. They're
  converted one after another on one worker thread, then placed as one undo step ("Import 3
  Files", `placeAll()`), selected, with one notification; a file that fails is listed in it,
  and the others still go in.
- **Settings > Import:** `Import/mode` (any of the three), `Import/folderName`,
  `Import/materials`, `Import/emission` and `Import/fixUnits` ([SETTINGS.md](SETTINGS.md) §4). A studio config can set and lock each one.
- **Drops** use the settings' defaults without a dialog ([FILE_DROP.md](FILE_DROP.md)).
- **File > Open Stage** lists the formats too. It opens a `.glb` as a stage through the plugin,
  read-only in effect: saving would need writing glTF, which is the export's job, not this one's.
- **The Composition section's +** (Add Reference, Add Payload) lists the formats too, and adds
  the file through its plugin, as Reference mode does.
- **A notification** after each import says what came in ("textured_cube.glb →
  /World/textured_cube: 3 textures, Y-up, 1 m → Z-up, 1 cm") and any warnings, and the new prim
  is selected.

## 10. Scripting and MCP

```python
import usdcc.usd
result = usdcc.usd.import_asset("Helmet.glb", "/World", mode="convert", materials="both",
                                emission="file", fix_units=True, payload=False, folder=None, existing="keep_both")
result["prim"]        # "/World/Helmet"; also asset_path, layer, textures, correction,
                      # emission_scaled, warnings
```

`mode` is `"convert"`, `"reference"` or `"copy"` (§3.1); a copy's `asset_path` and `layer` are
empty, and it needs `folder` only when the stage isn't saved and the file has textures.

`usdcc.usd.import_asset()` raises `ValueError` with the reason when it can't, and is one undo
step, the same code path as the dialog (`UndoManager.import_asset` in the app module). Without
`parent` it goes where File > Import... would; the options left out come from Settings > Import.
It converts on the calling thread. An Alembic file is referenced unless `mode` says otherwise.

The MCP tool `import_asset` ([MCP.md](../in-progress/MCP.md) §13) calls it for an AI client that has Full
access, with what isn't given as Settings > Import has it.

## 11. Phases

| Phase | Work | Tests |
|---|---|---|
| **0. Spike** *(done)* | Import `test_data/formats/*` and a textured, PBR `.glb` by hand. Record what the plugins write for `upAxis`, `metersPerUnit` and `defaultPrim`, how `.glb` textures' asset paths look, and what OBJ's `.mtl` gives. Update §2 and §6 with the answers | None: §2's table |
| **1. The registry's formats everywhere** *(done)* | `mesh_import::fileFilters()` from `SdfFileFormat::FindAllFileFormatExtensions()` (`mesh_import.h`), used by Open Stage and the Composition section's + (Reference mode) | `mesh_import_filters_come_from_the_registry` |
| **2. Import (convert)** *(done)* | §4 and §5: `mesh_import::convert()` (`mesh_import.h`) and `importAsset()`/`place()` (`mesh_import_actions.h`), both in `usdcc_usd_ui`; File > Import… with the options dialog; Settings > Import; the notification; `usdcc.usd.import_asset()` | `mesh_import_test.cpp` (usdcc_tests): the `.glb` and the `.obj` convert with their textures, relative paths that resolve, the material options, Keep Both / Replace / Fail, nothing left after a failure, the correction, the prim, one undo step and redo. `mesh_import_python_test.cpp` (usdcc_python_tests): `import_asset()` into a Z-up centimetre stage, Reference mode, the errors |
| **2b. Several files** *(done)* | §9: `pickAssets()` and `AssetPickerOptions::multiple`, the dialog for several, `placeAll()` | `mesh_import_several_files` (one undo step, a failure among them); `asset_picker_several_files` (usdcc_ui_tests) |
| **3. Re-import** *(done)* | §7: `provenance()`, `sourceState()`, `reimport()`, `reloadConverted()`; Re-import in the arc's ⋮ menu and the Dependencies panel; "source changed" | `mesh_import_reimport`: a changed source seen, converted again over the same file, the stage shows it, its own edit stays, a missing source refused |
| **4. Draco and Alembic** *(done)* | §8.2: Draco on in Adobe's pin with the patch; OpenUSD already had `--draco --alembic`. Alembic referenced by default (`suggestedMode()`) | `mesh_import_draco_and_alembic`: the Draco cube decodes (skipped with a line where the plugin can't); an animated `.abc` converts with its animation |
| **5. FBX** *(done, static meshes)* | §8.1: `usdccFbx` with ufbx | `mesh_import_fbx`: axes, units, the node's move, UVs and normals, a subset per material, both textures written out |
| **6. Copy into the stage** *(done)* | §3.1: `Mode::Copy` in `convert()`, `authorCopy()`, the third Mode in the picker and in Settings > Import, `mode="copy"` in Python | `mesh_import_copies_into_the_stage`: no `.usdc`, the mesh in the stage's layer, textures relative to it, the binding inside the copy, one undo step, Keep Both / Replace / Fail on `textures/`. `mesh_import_copies_into_an_unsaved_stage`: a PLY with no folder, a textured `.glb` refused without one (by the panel while the picker is open, and by `convert()`) and absolute with one. `mesh_import_copy_keeps_the_speed`: the same motion as a reference to the file, at another frame rate and under a layer offset. `mesh_import_gives_the_stage_a_range`: every rule of §5's range. The panel and Python tests |

The test files, all made for these tests, so no sample asset's licence needs reading:
`textured_cube.glb` and `checker.png` (`make_textured_cube.py`), `textured_triangle.obj` with its
`.mtl`, `draco_cube.glb` (`make_draco_cube.py`), `animated_cube.abc` (`make_animated_cube.py`) and
`two_materials.fbx` (`make_fbx_cube.py`), beside the pack check's triangles.

Asset fields (a texture's file, say) list every file already, so they needed nothing.

## 12. Open questions

1. **Payload or reference for the converted file?** Recommended: **reference**, and Shift on a
   drop for a payload ([FILE_DROP.md](FILE_DROP.md) §4). A setting could make large files
   (above N MB) payloads by default. Decide after phase 2, with real files.
2. **Instancing the same file twice?** Two imports of one `.glb` could share one converted file
   and be marked `instanceable`. Recommended: **share the file** (Keep Both makes a second copy
   only when asked), and leave `instanceable` to the user.
3. **Texture formats:** keep the source's (PNG, JPEG, KTX2), or convert KTX2, which Storm can't
   read? Recommended: **keep them**, and warn about KTX2 until Storm reads it.
4. **Copy into the stage** was this question: built as §3.1, with `SdfCopySpec` rather than
   [COPY_AND_FLATTEN.md](../in-progress/COPY_AND_FLATTEN.md)'s `copyPrims()`, which isn't there yet. Still open:
   should a big copy into a `.usda` layer warn, or suggest a `.usdc` edit target, as Make Local
   plans to (§5.1 there)?
5. **Exporting** to glTF is the other direction. [STAGE_WEB_VIEWER.md](../planned/STAGE_WEB_VIEWER.md)
   already exports through the same plugin. A File > Export… for one prim is a plan of its own.
