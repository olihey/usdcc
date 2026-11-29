# Importing Meshes from Other Formats (plan)

Bring a glTF, GLB, OBJ, PLY or STL file into a stage, with its materials and textures. usdcc
already ships the readers. This plan covers what an import makes, where it puts the files, and
how it is asked for. Dropping a file from Finder or Explorer, for any file type including USD, is
planned separately in [FILE_DROP.md](FILE_DROP.md), which calls the import described here.

**Status:** planned 2026-11-29. Nothing is built. "Checked" below means read in this repository;
everything else is an assumption until it's tried.

## 1. Decisions

- **The readers are OpenUSD file format plugins, not usdcc's own.** Adobe's pack reads the
  formats (§2). usdcc adds no parser for any format the pack covers.
- **Two modes, Import (convert) by default:**
  - **Import:** the file is converted to `.usdc` in the project, its textures are written out as
    files, and the stage references the converted file.
  - **Reference:** the stage references the source file itself, through the plugin.
- **The stage's units and axis are fixed on the prim holding the reference,** never inside the
  converted file. That file stays a faithful copy of the source.
- **One undo step per import,** however many files it brings in.
- **File filters come from the registry.** Every file dialog that takes a stage or a reference
  lists what `SdfFileFormat::FindAllFileFormatExtensions()` returns. A new format plugin shows up
  with no change to usdcc.
- **FBX through ufbx** (MIT) in a plugin of usdcc's own, later (§8). `usdfbx` stays local-only,
  as [USD_PLUGINS.md](USD_PLUGINS.md) §5 decided.
- **PLAN.md's question 9** (non-USD formats, "out of scope until explicitly requested") is
  answered by this plan.

## 2. What there is

*Checked:*

- **The readers ship.** The `adobe-fileformats` pack (Adobe's USD-Fileformat-plugins 2026.07,
  Apache-2.0) is in the standard package on all four platforms: `usdGltf`, `usdObj`, `usdPly`,
  `usdStl` and `usdSpz` ([USD_PLUGINS.md](USD_PLUGINS.md) §3, §5;
  [ARM64_RELEASES.md](ARM64_RELEASES.md)). `test_data/formats/` has one triangle in each of
  `.gltf`, `.obj`, `.ply` and `.stl`, and the pack check opens each with one Mesh.
- **Materials.** By default the plugins write each material twice: as a `UsdPreviewSurface`
  network and as an OpenPBR MaterialX one. usdcc keeps that default
  ([USD_PLUGINS.md](USD_PLUGINS.md) §8, question 7).
- **Textures in a `.glb`.** `usdGltf` registers a package resolver for `.gltf` and `.glb`, so a
  texture inside the file has an asset path into the package.
- **Arcs.** `prim_actions::addArc()` adds a reference or payload as one undo step
  ([COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) §4), and `createPrim()` makes the prim that holds
  it ([CREATE_MENU.md](CREATE_MENU.md) §3).
- **The gaps:**
  - Every file dialog hard-codes `*.usd *.usda *.usdc *.usdz`: File > Open Stage
    (`main.cpp:794` and `:1448`), the asset field (`property_sheet.cpp:1344`) and the asset
    picker's filters (`asset_picker.h:40`).
  - Nothing converts, extracts textures, or adjusts units.

*Not checked yet:* what the plugins write for `upAxis`, `metersPerUnit` and `defaultPrim`; how
complete OBJ's `.mtl` materials are; how `.glb` textures' asset paths are spelled. §11 phase 0
checks all three.

## 3. The two modes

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

A USD file is never converted. Importing a `.usd` just adds a reference to it, so both modes do
the same thing.

## 4. Converting

1. **Open the source** with `SdfLayer::FindOrOpen()`. The plugin reads it into one layer.
2. **Choose the output folder** (§5) and check it's free. If `Helmet.usdc` is already there,
   ask: **Replace**, **Keep Both** (`Helmet1`), or **Cancel**.
3. **Write out the textures.** Every `SdfAssetPath` value that resolves into the source (a
   package path such as `Helmet.glb[texture_0.png]`, or a path relative to an `.obj`) is opened
   with `ArGetResolver().OpenAsset()` and written to `textures/<name>`. A file's own name is
   kept when it has one; otherwise it's `<material>_<input>.<ext>`.
4. **Rewrite the asset paths** to `./textures/<name>`, relative to the new layer.
5. **Set the layer's metadata:**
   - `defaultPrim`, if the plugin left it empty (the first root prim)
   - `upAxis` and `metersPerUnit`, from the source format's convention when the plugin left them
     out (glTF: Y-up, metres)
   - `customLayerData["usdcc:import"]`: the source's path, its size and modification time, its
     SHA-256, the mode, and the options used (§7)
6. **Materials:** keep the networks the import options name (§6), and delete the others.
7. **Save** with `SdfLayer::Export()` to `<stem>.usdc`.
8. **Make the prim and add the reference** on the stage (§5), as one undo step.

All of it runs off the UI thread with progress, as `StageOpener` does. A failure leaves nothing
behind: files are written to a temporary folder and moved into place at the end, and only then
is the stage edited.

## 5. Where things go

**The files.** Next to the edit target's layer: `<layer folder>/imported/<stem>/`, holding
`<stem>.usdc` and `textures/`.
- The folder name is a setting. A studio config can lock it ([STUDIO_CONFIG.md](STUDIO_CONFIG.md) §5).
- An anonymous, never-saved layer has no folder. In that case, ask where to save, with the
  source's folder as the default.

**The prim.** Called by the file's stem, made valid (`TfMakeValidIdentifier`) and unique among its
siblings (`Helmet`, `Helmet1`).
- An Xform with `kind = component`, holding the reference.
- Where it goes depends on how the import was asked for:
  - **File > Import…:** under the selected prim, or at the stage's default prim when nothing or
    several prims are selected. The dialog's first line names the parent, as the Create menu
    does ([CREATE_MENU.md](CREATE_MENU.md) §3).
  - **A drop:** where [FILE_DROP.md](FILE_DROP.md) §3 says.

**Units and axis.** OpenUSD doesn't convert either across a reference. So when the converted
layer's `upAxis` or `metersPerUnit` differs from the stage's, the import puts the correction on
the new prim as one `xformOp:transform:importCorrection`:
- Y-up into Z-up: +90° about X
- metres into centimetres: ×100

It's an op of its own, so the user's own translate, rotate and scale stay clean, and the
Attribute Editor shows the correction under a name that says what it is. The import dialog can
turn it off.

## 6. Materials and textures

- **Which networks to keep,** an import option and a setting:

  | Option | Keeps | Readers |
  |---|---|---|
  | **Both**, the default | `UsdPreviewSurface` and OpenPBR MaterialX | Everything |
  | Preview surface | `UsdPreviewSurface` | Storm, the web viewer ([STAGE_WEB_VIEWER.md](STAGE_WEB_VIEWER.md) §7), usdz, most DCCs |
  | MaterialX | OpenPBR | Renderers with MaterialX: Arnold, Cycles, RTX |

- **Colour spaces.** Base colour and emissive textures are sRGB. Normal, roughness, metallic,
  occlusion and opacity are raw. The import sets `inputs:sourceColorSpace` on each
  `UsdUVTexture` where the plugin didn't, and checks the same for MaterialX `colorspace`.
- **glTF's packed textures** (metallic in B, roughness in G of one image) stay one file, read by
  two channels. That's how both networks already wire them.
- **OBJ:** `.mtl` maps to a preview surface as far as its few parameters go (`Kd`, `Ks`, `Ns`,
  `d`, `map_Kd`, `map_Bump`). A material the plugin can't map gets a grey preview surface, and
  the import reports it rather than failing.
- **PLY and STL** have no materials. Vertex colours come in as `displayColor`, and the
  import binds no material.
- **Material names:** `/Helmet/Looks/<name>`, the plugin's own scope if it makes one. They stay
  inside the referenced file, so two imports never collide.

## 7. Re-import

The converted layer records where it came from (§4 step 5), so:

- **Re-import** in the prim's Composition menu and in the Dependencies panel
  ([COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) §7) converts the source again with the same options,
  over the same files. The stage's own edits (`over`s on the referenced prims, material
  bindings, the correction op) stay, because they're in the stage, not in the converted file.
- **The Dependencies panel** shows an imported file's source in a column of its own, and marks
  it **changed** when the source's size or modification time differs. It checks the hash only
  when those two match but the user asks for a re-import anyway.
- A source that has moved or is missing leaves Re-import disabled, with the path it looked for.

## 8. Formats

| Format | Reader | State | What's missing |
|---|---|---|---|
| glTF, GLB | `usdGltf` (Adobe) | Ships | Draco-compressed meshes: `--draco` in the OpenUSD build, then Draco in Adobe's pack ([ARM64_RELEASES.md](ARM64_RELEASES.md): "Can ship", one OpenUSD rebuild). Many `.glb` files on the web use it, so this comes early (§11 phase 4) |
| OBJ | `usdObj` (Adobe) | Ships | Check `.mtl` (§6) |
| PLY, STL | `usdPly`, `usdStl` (Adobe) | Ship | Nothing: geometry and vertex colours only |
| SPZ (Gaussian splats) | `usdSpz` (Adobe) | Ships | Out of scope here. It isn't a mesh, but the registry-driven filters list it anyway |
| Alembic | OpenUSD's `usdAbc` | Can ship: `--alembic` without HDF5, BSD, the same rebuild as Draco | Alembic is usually referenced live, not converted: it's often big and animated. Its default mode is **Reference**. Converting stays possible |
| FBX | **ufbx** (MIT, one C file) behind `usdcc_fbx`, a file format plugin of usdcc's own | Later (§11 phase 5) | All of it. §8.1 |
| Others (DAE, 3DS, …) | — | Not planned | Assimp could read them, but it would be a second, weaker reader for glTF and OBJ too. Only worth it if someone asks for one of them |

### 8.1 FBX through ufbx

FBX is the format most often asked for, and `usdfbx` can't ship because it links Autodesk's SDK
statically. ufbx reads FBX itself, with no SDK, including materials, embedded textures, skinning,
blend shapes and animation. A plugin of usdcc's own:

- registers `fbx` as an `SdfFileFormat`, read-only, like Adobe's plugins
- writes meshes (with normals, UVs, vertex colours and subsets), the transform hierarchy, and
  materials as `UsdPreviewSurface`, following FBX's Phong/Lambert/PBR properties as Blender's
  importer does
- adds skinning and animation later, as `UsdSkel`. They're the hard part, and static meshes
  cover most uses
- builds on all four platforms, MIT, and ships in the standard package

It's a plugin, so referencing an `.fbx` live works as it does for glTF, and the converter in §4
needs no change.

## 9. Asking for it

- **File > Import…** opens a file dialog filtered by the registry (§1), then the options dialog:

  ```
  Import "Helmet.glb"
    Into        /World                          (the parent, §5)
    Mode        (•) Import (convert)  ( ) Reference
    Save to     ./imported/Helmet/              [📂]
    Materials   [Both ▾]
    Fix units and axis  [☑]   (Y-up, 1 m → Z-up, 1 cm)
                                  [Import]  [Cancel]
  ```

  Several files at once share one dialog, with one "Save to" folder per file.
- **Settings > Import:** the default mode, the folder name, the materials option, and the
  units/axis fix. A studio config can set and lock each one.
- **Drops** use the settings' defaults without a dialog ([FILE_DROP.md](FILE_DROP.md)).
- **File > Open Stage** lists the formats too. It opens a `.glb` as a stage through the plugin,
  read-only in effect: saving would need writing glTF, which is the export's job, not this one's.
- **A notification** after each import says what came in (meshes, materials, textures, the
  correction it applied) and any warnings, through [NOTIFICATIONS.md](NOTIFICATIONS.md).

## 10. Scripting and MCP

```python
import usdcc
prim = usdcc.import_asset("Helmet.glb", parent="/World", mode="convert",
                          materials="both", fix_units=True, folder=None)
```

`usdcc.import_asset()` returns the new prim's path, raises on failure with the reason, and is
one undo step, the same code path as the dialog. The MCP server ([MCP.md](MCP.md)) exposes it as
`import_asset`, so an agent can bring in a file and then check what came in.

## 11. Phases

| Phase | Work | Tests |
|---|---|---|
| **0. Spike** | Import `test_data/formats/*` and a textured, PBR `.glb` by hand. Record what the plugins write for `upAxis`, `metersPerUnit` and `defaultPrim`, how `.glb` textures' asset paths look, and what OBJ's `.mtl` gives. Update §2 and §6 with the answers | None: a note in this file |
| **1. The registry's formats everywhere** | `usdcc::usd::fileFormatFilters()` from `SdfFileFormat::FindAllFileFormatExtensions()`, used by Open Stage, the asset field and the asset picker. Reference (live) mode through the Composition section's + | The filters list the pack's extensions; a `.glb` opens as a stage and as a reference |
| **2. Import (convert)** | §4 and §5: `usdcc::usd::importAsset()` in `usdcc_usd`, off the UI thread; File > Import… with the options dialog; Settings > Import; the notification; `usdcc.import_asset()` | Each test file converts; textures are files with relative paths; the correction op for Y-up into Z-up and for metres into centimetres; Replace / Keep Both; a failure leaves no files and no edit; undo and redo |
| **3. Re-import** | §7: the provenance in `customLayerData`, Re-import in the Composition menu and the Dependencies panel, the "changed" state | The stage's overs survive a re-import; a changed source shows; a missing one disables it |
| **4. Draco and Alembic** | `--draco --alembic` in `deps/usd.json`, the pack rebuilt with Draco | A Draco `.glb` imports; an `.abc` references live |
| **5. FBX** | §8.1: `usdcc_fbx` with ufbx, static meshes and materials first | An FBX with two materials and an embedded texture converts like a `.glb` |

The test files: what's in `test_data/formats/`, plus a small textured PBR `.glb` made for these
tests (a cube with base colour, normal and metallic-roughness maps), so no sample asset's licence
needs reading.

## 12. Open questions

1. **Payload or reference for the converted file?** Recommended: **reference**, and Shift on a
   drop for a payload ([FILE_DROP.md](FILE_DROP.md) §4). A setting could make large files
   (above N MB) payloads by default. Decide after phase 2, with real files.
2. **Instancing the same file twice?** Two imports of one `.glb` could share one converted file
   and be marked `instanceable`. Recommended: **share the file** (Keep Both makes a second copy
   only when asked), and leave `instanceable` to the user.
3. **Texture formats:** keep the source's (PNG, JPEG, KTX2), or convert KTX2, which Storm can't
   read? Recommended: **keep them**, and warn about KTX2 until Storm reads it.
4. **Exporting** to glTF is the other direction. [STAGE_WEB_VIEWER.md](STAGE_WEB_VIEWER.md)
   already exports through the same plugin. A File > Export… for one prim is a plan of its own.
