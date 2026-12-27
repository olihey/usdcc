# Packaging a Stage

**File > Package Stage…** writes a stage and every file it uses into a folder, a `.zip` or a
`.usdz` that opens on another machine with nothing else. It is the *Collect Files / Package* row
of [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) §4 (phase 4 there), planned here in detail.

**Status:** planned 2026-12-04; phases 1 and 2 built 2026-12-18, the rest on 2026-12-25: all
five phases (§10), but for the MCP tool: it can be added now that the server ([MCP.md](MCP.md)) has
tools that write. "Checked" means read in this repository or in OpenUSD's sources (26.08, and 26.11
for `.usdz`); everything else is an assumption until it's tried.

## 1. Decisions

- **Our own packager, built on OpenUSD's parts.** `UsdUtilsComputeAllDependencies` finds the
  files, `ArResolver::OpenAsset` reads them (so `s3://`, `webdav://` and `http://` assets are
  downloaded through our resolvers), `UsdUtilsModifyAssetPaths` rewrites the layers that need it,
  on copies. `UsdUtilsLocalizeAsset` alone can't keep the folder layout (§2).
- **The package root is the closest folder holding every local file the stage uses** (usually
  the project folder), not the root layer's folder. Relative paths between files under it stay as
  they are.
- **Two layouts, chosen in the dialog (§4):** *Stage on top* (the default) and *Keep project
  structure*, for when the exact folder structure matters.
- **A package is made for the strictest target** (§5), whatever OS writes it: it opens on Linux,
  Windows, macOS, S3 and inside a `.usdz` alike.
- **Nothing is written until the scan is seen** (§6), and a package is written into a temporary
  sibling folder and renamed when done: a cancel or a crash leaves no half package.

## 2. What there is

*Checked:*

- `render::writeSceneBundle()` ([render_bundle.cpp](../../src/cpp/usd/src/render/render_bundle.cpp)):
  the stage flattened into `scene.usdc`, its assets beside it (`UsdUtilsLocalizeAsset`). Render
  jobs and *Send To > Stage with Everything It Uses* use it.
- `share::packStage()` ([stage_files.cpp](../../src/cpp/usd/src/share/stage_files.cpp)): the layers
  as authored, through `UsdUtilsLocalizeAsset`.
- `render::keepWhatResolves()`: leaves out a file that doesn't resolve, rather than failing the
  whole package, and takes a package (`.usdz`, an FBX's embedded images) whole.
- **How `UsdUtilsLocalizeAsset` places files** (`assetLocalizationPackage.cpp`): rooted at the
  root layer's folder. A relative path inside it is kept; anything else (`../`, an absolute path,
  a search path, a URI) goes into an invented folder, `0/`, `1/`…, on purpose, so that a `.usdz`
  doesn't show the paths it came from. A shot at `shots/sh010/shot.usda` using `../../assets/…`
  loses its whole structure.
- It evaluates variable expressions in asset paths with the layers' own `expressionVariables`,
  handles UDIMs and value clip templates, and skips a folder given as a dependency.
- `usdMtlx` doesn't report a MaterialX document's own dependencies.

*Not checked yet:* whether the Python resolver ([PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md)) breaks
`OpenAssetForWrite` on a local destination; what usdcc writes into session layers.

## 3. Output

| Content | |
|---|---|
| **As authored** (default) | Layers, sublayers, references, payloads and every variant kept; still editable |
| **Flattened** | One `.usdc` and its assets, as `writeSceneBundle()`: smaller, unselected variants gone |

| Container | |
|---|---|
| **Folder** (default) | Opens as it is |
| **.zip** | The folder zipped, for handing over; unpacked before it opens |
| **.usdz** | Opens as it is; only some file types may be inside it (§7) |

## 4. Layout

An option in the dialog, **Layout**, remembered between exports:

### 4.1 Stage on top (default)

```
sh010_package/
  sh010.usda                     the root layer, its original name and format
  package.json
  resources/
    shots/sh010/anim.usda        the project structure, below the package root
    assets/chair/chair.usd
    assets/chair/tex/wood_<UDIM>.png
    _external/library/hdri/sky.exr
```

- **Only the root layer is rewritten:** files under `resources/` keep their places relative to
  each other, so their paths don't change. `../../assets/chair/chair.usd` in the root layer
  becomes `resources/assets/chair/chair.usd`; `./anim.usda` becomes
  `resources/shots/sh010/anim.usda`.
- **Paths back to the root layer** (another layer referencing the shot file) point at the
  root layer's new place.
- **The name:** the root layer's own (`sh010.usda`). *Name it stage.usd* is a checkbox under
  the layout, for pipelines that look for a fixed name.
- **`resources/`** doesn't clash with a project folder called `assets/`, which goes inside it.
- **Flattened** packages always have this layout: `sh010.usdc` on top, its assets in `resources/`.

### 4.2 Keep project structure

```
sh010_package/
  package.json
  shots/sh010/shot.usda          the root layer where it was, below the package root
  shots/sh010/anim.usda
  assets/chair/chair.usd
  _external/library/hdri/sky.exr
```

- For when the folder structure is what matters: a pipeline or tool that finds files by where
  they are in the project, or a package unpacked over a copy of the project.
- **No layer is rewritten** except for files outside the package root (§4.3) and case fixes (§5).
- `package.json` names the root layer (`"stage": "shots/sh010/shot.usda"`), and the dialog shows
  where it will be.

### 4.3 Both layouts

- **Files outside the package root** (another drive, a library, a server) go into `_external/`,
  their path below it made from where they were: `D:/library/hdri/sky.exr` →
  `_external/library/hdri/sky.exr`, `s3://studio-bucket/props/cup.usd` →
  `_external/s3/studio-bucket/props/cup.usd`. *Hide original paths* (an option, off) uses
  `_external/0/`, `_external/1/`… instead, as OpenUSD does, so the package doesn't show user
  names or project names in its folders.
- **The package root** is found (§1) and shown; it can be set to a folder above it, never below.
- **`.usdz`** has the *Stage on top* layout only: it opens as one file, its root layer must come
  first, and nobody browses its inside. The option is disabled with that reason as its tooltip.

## 5. File names

| Where | Case |
|---|---|
| Linux (ext4, xfs) | Matters |
| macOS (APFS, default) | Ignored but kept; Unicode normalisation ignored too |
| Windows (NTFS) | Ignored, unless turned on for a folder |
| S3 | Matters |
| HTTP, WebDAV | The server's choice |
| `.zip`, `.usdz` | Matters: entries are found by their exact name |

So a package is written for the strictest of them:

- **A path whose case differs from the file** (`Wood.png` for `wood.png`), which resolves on
  Windows and macOS but not on Linux, S3 or in a `.usdz`: the file is copied under its name on
  disk (`GetFinalPathNameByHandle`, `F_GETPATH`, or listing its folder) and the path rewritten to
  match. The report lists it as *case fixed*.
- **Two files whose names differ only in case** (`Tex.png`, `tex.png` from S3 or Linux): names in
  the package are compared ignoring case; the second becomes `tex_1.png` and its paths are
  rewritten.
- **The same file by two names** (`Wood.png` and `wood.png` on a case-insensitive disk) is copied
  once: files are told apart by what they are (inode, file id), not by their path.
- **Unicode:** names written NFC.
- **Windows:** no reserved names (`CON`, `AUX`, `NUL`…), no `<>:"|?*`, no trailing dot or
  space; a warning for a path near 260 characters.

Each rename is in `package.json` and the report.

## 6. The dialog

1. **Scan**, off the UI thread ([PANEL_BUSY.md](../done/PANEL_BUSY.md)), nothing written: every file,
   where it is, where it will go, its size and its state (✓, missing, remote, outside the package
   root, renamed, not allowed in `.usdz`). Totals, and the free space at the destination.
2. **Options:** destination and container; as authored or flattened; **Layout** (§4) and *Name
   it stage.usd*; the package root; remote assets downloaded or left as links; missing files
   listed and skipped, or stop; *Hide original paths*. Changing an option updates the
   destinations in the list.
3. **Write**, with progress and Cancel. A file on the same disk is hard-linked or cloned (APFS,
   ReFS) where it can be, as `stage_files` already does.
4. **Done:** a notification ("Packaged 312 files, 4.2 GB, 2 missing") with *Reveal*, *Open
   Package* and *Show Report*. *Open Package* opens it with no search paths and no asset
   environment, and checks that every file resolves inside it.

Python (`usdcc.usd.package_stage(stage, destination, layout="stage_on_top" | "project", …)`) and
MCP take the same options, for deliveries nobody watches.

## 7. Problems

- **Unsaved edits** are packaged as they are in memory, which the dialog says. The session layer
  isn't, unless asked. Unsaved layers are copied on the UI thread before the worker starts.
- **Unloaded payloads and muted layers** are included: dependencies are found in the layers, not
  in what's composed.
- **Search paths and asset environments** (`webdav://server1` per environment,
  [ASSET_SOURCES.md](ASSET_SOURCES.md)) are resolved under the stage's resolver context and
  written relative.
- **Variable expressions** are evaluated with the layers' variables only, which may differ from
  what the app shows.
- **Files USD doesn't look into:** MaterialX includes and textures, MDL and OSL modules, OBJ
  `.mtl`, glTF `.bin`, an FBX's external textures, OCIO configs, paths in `string` attributes,
  `####` or `$F` sequences. Copied, but what they use is missed. The scan looks into MaterialX
  documents and `string` attributes itself (phase 5, §10); the others are still missed.
- **`.usdz`** takes usd/usda/usdc, png, jpg, exr, avif and audio only; `.tx`, `.tif`, `.hdr`,
  `.ktx` and `.vdb` are flagged. It isn't compressed: as big as the folder. And it is 4 GB at
  most, one file in it too: OpenUSD writes Zip32 (§10).
- **Size and servers:** packages of gigabytes, slow downloads, a login that's missing (a warning
  for that file, not a failure). A destination inside a folder being packaged is refused;
  overwriting a package asks first.
- **Elsewhere:** the package opens fully only where the plugins it needs are (the FBX file
  format, schemas, render delegates, resolvers for links kept). `package.json` lists them.

## 8. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Folder, as authored** | The packager (§1), both layouts (§4), `_external/`, file names (§5), `package.json` | A shot using `../../assets` in each layout; a texture on another drive; `Wood.png` for `wood.png`; `Tex.png` and `tex.png`; a reference back to the root layer; every package opened with no search paths |
| **2. The dialog** | §6 | Options change the destinations; cancel leaves nothing |
| **3. `.zip`, `.usdz`** (built) | Zipping the folder; `.usdz` with `SdfZipFileWriter` (§10) | A `.usdz` that opens in usdview; a `.tif` flagged |
| **4. Flattened** (built) | `UsdStage::Flatten()` in the *Stage on top* layout (§10) | Same picture as the stage |
| **5. Deeper discovery** (built) | MaterialX documents, `string` attributes | A MaterialX texture packaged |

## 9. Open questions

1. **Default layout:** *Stage on top*, with the last choice remembered? Recommended: **yes**.
2. **Repeated deliveries:** skip files whose hash in an existing `package.json` is the same?
   Recommended: **later**, after phase 3.

## 10. What is built

Phases 1 and 2, for #228 (merged as #336):

- **`usdcc/usd/stage_package.h`**: `scanPackage()` (writes nothing), `writePackage()` (into a
  temporary sibling, renamed when done) and `checkPackage()` (the package opened with an empty
  `ArDefaultResolverContext`; what resolves outside it, or not at all, but for the missing files
  `package.json` lists). Tests: `stage_package_test.cpp`, every §8 phase 1 case but two files
  whose names differ only in case, which a Mac's disk can't hold.
- **File > Package Stage...** (`package_stage_dialog.h`): modal, so that the scan and the
  writing can read the layers on a worker while nothing edits them. The layout, *Name it
  stage.usd* and *Hide original paths* are remembered. When done, the dialog itself shows what
  was written and what `checkPackage()` found, with *Reveal* and *Open Package*: it is the
  report, and no notification is needed.
- **A package on a server:** the destination may be a folder on any server usdcc can write to
  (`usdcc://`, `webdav://`, `s3://`), chosen with the asset picker or typed. The package is
  written on disk first and then uploaded through the resolvers, `package.json` last. A server
  has no rename, so an upload that stops halfway leaves files without `package.json`, which
  marks it incomplete; replacing a package there overwrites its files and leaves any others.
  `checkPackage()` opens it with the server's own context. Test: `package_stage_server_test.cpp`,
  against a WebDAV server inside the test program, both ways.
- **File > Package Stage...** sits below Save Stage As.
- **`usdcc.usd.package_stage()`**, in the app only (its packager is in `usdcc_usd_ui`, which a
  plain python's `_usd` module doesn't link).

Decided while building:

- **The package root found is never too high.** The closest folder holding every file is
  refused when it is a drive, a folder right below one (`/Users`, `/Volumes`, `C:/Users`) or the
  home folder or above it. Then the closest folder holding every layer is tried, then the root
  layer's folder; files outside it go into `_external/`.
- **A file is cloned (APFS) or copied, never hard-linked:** a hard link would let an edit in the
  package change the project's file.
- **A layer is copied byte for byte** when none of its paths change and it has no unsaved edits;
  otherwise it is exported from a copy whose paths `UsdUtilsModifyAssetPaths` rewrote. A `.usd`
  keeps its underlying format (usda or usdc). A path that already finds its file from the layer's
  new place is left as authored.
- **A layer in a format OpenUSD can't write** (FBX, MaterialX) is copied as it is, with a warning
  when a path in it would have changed.
- **A variable expression is written as it evaluates** with the layer's own variables, and the
  scan warns about it.

### The `.usdz` of phase 3

*Written as:* **Folder**, **USDZ file** or **ZIP file**, in the dialog;
`PackageOptions::Container` in `stage_package.h`.

- **Our packager, not `UsdUtilsCreateNewUsdzPackage`:** that one places files as
  `UsdUtilsLocalizeAsset` does (§2), with no scan and no cancel. The scan, the destinations and
  the rewritten layers are the folder's; only the writing differs.
- **Written with `SdfZipFileWriter`,** the root layer first, which makes it the stage. Layers and
  files from servers are written into a temporary sibling folder; a file on disk goes into the
  archive from where it is, so the package isn't copied twice. The writer makes the archive
  beside the destination and puts it there when saved: a cancel leaves what was there.
- **Always *Stage on top*** (§4.3): the layout option is disabled and shows it, and the one
  chosen for folders comes back with *Folder*.
- **No `package.json`:** OpenUSD's `FileExtensionValidator`, which `usdchecker` runs, takes a
  `.json` in a package for an error. So `checkPackage()` is told the missing files
  (`PackagePlan::missingDests()`) where a folder's `package.json` lists them, and the renames
  and warnings are in the dialog and in what `package_stage()` returns only.
- **Types a `.usdz` isn't meant to hold** (anything but usd, usda, usdc, usdz, png, jpg, jpeg,
  exr, avif, m4a, mp3, wav: that validator's list) are flagged in the scan's State column and
  in one warning, and written all the same: usdcc and usdview read them, a reader that keeps
  to the format may not.
- **4 GB at most:** `SdfZipFileWriter` writes Zip32, `UINT32_MAX` bytes for one file and for
  the archive. The scan refuses a bigger package; one whose size it can't know (files on a
  server) fails when written, with OpenUSD's reason.
- **The root layer must be `.usd`, `.usda` or `.usdc`:** a stage that is a `.usdz` itself, or
  one in a format of a plugin, is refused for a `.usdz` and packaged into a folder as before.
- **On a server** the `.usdz` is one upload, so there is no half package to mark.
- **`usdcc.usd.package_stage()`** writes a `.usdz` when the destination ends in `.usdz`, or
  with `container="usdz"`.
- Tests: `stage_package_test.cpp` (`stage_package_usdz`: stored, aligned to 64 bytes, the root
  layer first, opened from inside itself, a `.tif` flagged, a missing file, a cancel),
  `package_stage_dialog_test.cpp`, `stage_package_python_test.cpp`,
  `package_stage_server_test.cpp`.
- *Not checked:* UDIM textures drawn from inside a `.usdz`; a package near 4 GB; Windows.
- *Left for later:* the Apple (AR Quick Look) kind of `.usdz`, which is one flattened `.usdc`
  (phase 4, below, writes that) with textures of the types and sizes it takes, which nothing
  checks; saving a `.usdz` that was opened and edited (`#227`).

### The `.zip` of phase 3

- **The folder in one file:** the same files at the same places, `package.json` among them, at
  the top of the archive with no folder around them. The layout is a choice, as for a folder.
- **Our own writer** (`usdcc/usd/zip_archive.h`, on zlib, which curl already brings):
  `SdfZipFileWriter` stores without compressing and stops at 4 GB. Ours deflates, but for the
  files that are compressed already (`.usdc`, `.usdz`, png, jpg, exr, avif, `.tx`, `.vdb`, audio
  and video), which are stored, and writes Zip64 where a file, the archive or the number of
  files is past what 32 and 16 bits hold.
- **Written as a `.usdz` is:** layers and files from servers into a temporary sibling folder, a
  file on disk into the archive from where it is, the archive under another name beside its
  place and moved there when complete. A cancel leaves what was there.
- **Checked by unpacking it** into a temporary folder (`unzip()`, which refuses an archive with
  a name that leads out of the folder, and a file whose checksum is wrong). *Open Package* isn't
  offered for a `.zip`: unpacking it is for whoever gets it.
- **On a server** it is one upload, as a `.usdz`.
- **`usdcc.usd.package_stage()`** writes a `.zip` when the destination ends in `.zip`, or with
  `container="zip"`.
- Tests: `stage_package_test.cpp` (`zip_archive_round_trip`: deflated and stored, an empty file,
  a name beyond ASCII, read by `unzip` where there is one, a damaged file and a name leading
  out refused; `stage_package_zip`), `package_stage_dialog_test.cpp`,
  `stage_package_python_test.cpp` (read with python's `zipfile`).
- *Checked once by hand, not by a test:* Zip64, with 70 000 files and with a 4.5 GB file
  deflated and stored, unpacked again and read by `unzip -t`.
- *Not checked:* a `.zip` on a server; Windows; the archive opened by Windows' Explorer or
  macOS's Archive Utility.

### Flattened (phase 4)

*Content:* **As authored** or **Flattened**, in the dialog; `PackageOptions::Content`.

- **`UsdStage::Flatten()`, not `writeSceneBundle()`:** the bundle places files as
  `UsdUtilsLocalizeAsset` does (§2). The flattened layer takes the root layer's place in the
  scan instead, so that the files it uses go where the *Stage on top* layout has them, with the
  same names, `_external/`, `package.json` and check as any package.
- **One `.usdc` on top,** named after the root layer (`sh010.usdc`), or `stage.usd` with *Name
  it stage.usd*, binary all the same. The layout isn't a choice (§4.1).
- **The stage as it shows:** the variants chosen, the session layer's opinions, the layers that
  aren't muted. A payload that isn't loaded isn't in it, and the scan warns with how many.
- **Any container:** a folder, a `.zip`, or a `.usdz`, whose first file it then is. That `.usdz`
  isn't the Apple (AR Quick Look) kind for that alone: its textures aren't checked for it.
- **`usdcc.usd.package_stage(..., content="flattened")`.**
- Tests: `stage_package_test.cpp` (`stage_package_flattened`: one layer, no arcs left, what the
  sublayer, the payload and the session layer bring, the textures resolving inside, `stage.usd`
  binary in a `.usdz`, an unloaded payload warned about), the dialog's and python's tests.
- *Not checked:* the picture in the viewport against the stage's (the test compares prims and
  resolved paths); a stage with value clips; a big stage's time and memory, since the layer is
  copied once more to rewrite its paths.

### Deeper discovery (phase 5)

Two kinds of file that no asset path names, found by the scan after OpenUSD's own walk. A file
found this way says what names it (`PackageFile::foundIn`, the dialog's State column, and
`foundIn` in `package.json`).

- **MaterialX documents:** every `.mtlx` among the files, whether a layer references it or an
  asset attribute names it, is read as XML for its `xi:include`s and for every value of
  `type="filename"`, with the `fileprefix` of the elements around it in front and a `<UDIM>`
  set as its tiles on disk. A path is taken from the document's folder. An included document is
  read in turn. A texture that isn't there is listed as missing; an include that isn't there is
  left out, since MaterialX finds its libraries by a search path.
- **A document is copied as it is,** so its paths hold only where its files keep their places
  beside it. For the others (a full path, a file outside the package root) the scan warns, per
  document, with how many.
- **`string` attributes:** in every layer OpenUSD can write, a `string` attribute whose default
  value has the form of a path (one line, an extension, no character a file name can't have)
  and names a file that is there, from the layer's folder or by its full path. Only the default
  value, no time samples, no arrays, no `token`.
- **A string is rewritten** like an asset path, relative to its layer in the package, where its
  file's place changes. The scan warns that it does so, with how many: the program that reads
  the string may take it from somewhere else than the layer's folder.
- **In a flattened package** only a string's full path counts: the layer it came from is gone,
  and with it the folder a relative one was taken from.
- Tests: `stage_package_test.cpp` (`stage_package_looks_into_materialx_and_strings`).
- *Not built:* the other files of §7 (MDL, OSL, `.mtl`, glTF `.bin`, FBX textures, OCIO,
  `####` and `$F` sequences); MaterialX's search path; a UDIM set of a document on a server;
  rewriting a document's paths.
- *Not checked:* a MaterialX material rendered from a package.
