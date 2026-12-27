# Copying Prims and Flattening Stages (plan)

Tools that move USD content from where it is to somewhere else: copy and paste prims within a
stage or between stages (and between usdcc windows), Duplicate, Make Local, Extract to File, and
four ways of making a stage self-contained, one of which keeps variant sets switchable. They
share a few building blocks (§3), so they're planned together.

**Status:** planned 2026-11-30. Built: the snapshot, the copy and the fix-ups of §3
(`usdcc/usd/prim_copy.h`), and §4's Copy, Cut, Paste and Duplicate
(`usdcc/usd/prim_clipboard.h`). [CROSS_STAGE.md](CROSS_STAGE.md) §11.1 says what they do and
where they differ from this page. Import's Copy into the stage is built too, 2026-12-25, on
its own code ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §3.1), still to move onto `copyPrims()`; §2
says what was built apart from the plan. Make Local (§5.1), Flatten Variant Set (§6.4) and
flattening that keeps variants (§6, as File > Export Flattened...) are built, 2026-12-25, in
`usdcc/usd/flatten_actions.h` on `usdcc/usd/variant_flatten.h`: §9 says what they do and where
they differ from this page. Extract to File (§5.2) is not built. "Checked" below means read in
this repository or in OpenUSD 26.08's headers; everything else is an assumption until it's tried.

## 1. Decisions

- **One copy operation for everything that copies prims:** `copyPrims()` (§3.2). Paste, Duplicate,
  drag between Outliners, Make Local and import's "Copy into stage" ([MESH_IMPORT.md](../done/MESH_IMPORT.md))
  all call it, with a different source.
- **Copy takes a snapshot at once** (§3.1): the prims go into an anonymous clipboard layer, their
  asset paths made absolute. A paste after the source stage has changed or closed still pastes
  what was copied.
- **Two kinds of copy:** *as authored* (the stage's own layers merged, references to other
  files kept; the default, within a stage and between two) and *as composed* (the prim as shown,
  flattened; only when asked for). *Decided 2026-12-18,* [CROSS_STAGE.md](CROSS_STAGE.md) §4.1.
- **Only the target changes,** as one undo step in its edit target. A source is never edited,
  except by Extract to File and Make Local, whose source is the target.
- **What OpenUSD has is used as it is:** `UsdUtilsFlattenLayerStack`, `UsdUtilsLocalizeAsset`,
  `UsdUtilsCreateNewUsdzPackage`, `UsdStage::Flatten`. usdcc writes only what they don't do:
  the fix-ups of §3.3 and flattening that keeps variants (§6).
- **The existing peers code is the starting point**, not a second copy of it: `share::primsAsUsda()`
  and `share::pasteUsda()` (§2) become the snapshot and the paste, generalised.

## 2. What there is

*Checked:*

- **Send To > Selected Prims** (docs/done/PEERS.md §10.3): `share::primsAsUsda()` (`share/prim_text.h`)
  flattens the *whole* stage (`UsdStage::Flatten(false)`), then `SdfCopySpec`s the selected prims
  into a USDA layer, each at its own path under `over`s for its parents. `share::pasteUsda()`
  copies such text into a stage's edit target at the same paths, the next free name on a clash
  ("Hero_1"), as one undo step.
- **Send To > Stage with Everything It Uses** and render jobs (docs/done/FINAL_RENDER.md §7.3):
  `render::writeSceneBundle()` writes a flattened snapshot as `scene.usdc` and gathers every
  file it uses beside it with `UsdUtilsLocalizeAsset`, the paths made relative.
- **Import** ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §4): `mesh_import::convert()` writes a plugin's layer
  out with its textures and asset paths rewritten; `assetPathFor()` makes a path relative to a
  layer where it can.
- **OpenUSD 26.08** has `UsdUtilsFlattenLayerStack()` (with a callback for asset paths,
  `UsdUtilsFlattenLayerStackResolveAssetPath`), `UsdUtilsLocalizeAsset()`,
  `UsdUtilsComputeAllDependencies()` and `UsdUtilsCreateNewUsdzPackage()`.
- **Not there:** Extract to File. Duplicate, Copy, Cut, Paste and Make Local are built (the
  status above).
- **Built since, apart from this plan:** the Layers panel's Flatten Sublayers and Flatten to
  File..., on `UsdUtilsFlattenLayerStack`, and File > Package Stage..., which collects a stage's
  files into a folder ([STAGE_PACKAGE.md](STAGE_PACKAGE.md) §10).

*Checked since:* `UsdStage::Flatten()` anchors relative asset paths to the layer they were
written in (`prim_copy_rewrites_asset_paths` in `tests/prim_copy_test.cpp`). *Not checked yet:*
how `primsAsUsda()` handles a prim inside an instance, and a binding to a material outside the
copied prims.

## 3. The building blocks

### 3.1 The snapshot: `copySnapshot(stage, paths, mode)`

Writes the prims at `paths` into a new anonymous layer, each under its own name at the root
(`/Hero`, `/Chair`), the source's metadata kept beside them: `upAxis`, `metersPerUnit`, the
source's identifier, and the paths they had.

- **As composed:** from the stage's flattened prims, as `primsAsUsda()` does now, but flattening
  only those prims' subtrees on a population-masked stage, not the whole stage, so copying one
  prop out of a big set stays quick.
- **As authored:** from the root layer stack merged for those paths (`UsdUtilsFlattenLayerStack`
  on a masked stage), so references and payloads to other files stay arcs and variant sets stay
  switchable.
- **Asset paths** are made absolute (§3.3), so the snapshot means the same thing wherever it's
  pasted.
- **Outside references** (§3.3) are recorded in the snapshot's metadata, for the paste to offer.
- **On the system clipboard** as USDA text too, under its own MIME type
  (`application/x-usdcc-usda`) and as plain text. Another usdcc window pastes it; a text editor
  shows it.

### 3.2 The copy: `copyPrims(source, sourcePaths, stage, parent, options)`

Copies prims from any layer (a snapshot, a plugin's layer, a file) under `parent` in `stage`'s
edit target, as one undo step, and returns the new paths. `pasteUsda()` becomes a call to it.

- **Names** unique under `parent`, as Create and import make them.
- **Paths inside the copy** are remapped: a relationship target, a connection, a material binding
  or an internal arc pointing at a copied prim points at its copy.
- **Units and axis:** when the source's and the stage's differ, the same correction op as import
  (`xformOp:transform:importCorrection`, [MESH_IMPORT.md](../done/MESH_IMPORT.md) §5) goes on each copied
  root. An option, on by default.
- **Instances** stay instances: a copied `instanceable` prim keeps its arcs; as composed, its
  prototype comes along once.
- **Where it can't go:** the same checks as Create and Move (`whyNotCreateUnder()`).

### 3.3 The fix-ups

Shared by the snapshot, the copy, import and the flatten tools, in one place (`asset_paths.h`
or beside `mesh_import`'s), each tested on its own:

| Fix-up | What | Why |
|---|---|---|
| **Asset paths** | Every `SdfAssetPath` value (defaults, time samples, arrays) and arc asset path, anchored to the layer it was written in, then written for the target: relative to it where both are local files, else absolute | `SdfCopySpec` copies `./textures/base.png` as it is, which then means a file beside the *target* |
| **Internal paths** | `SdfCopySpec`'s path remapping, extended to `SdfPathListOp`s of relationships and connections and to internal references, inherits and specializes | A binding to `/Looks/Red` must follow `/Looks/Red` when both are copied |
| **Outside references** | Paths into prims not copied: listed, and per paste either also copied ("also copy 2 materials it uses"), left pointing at the target's prim of the same path, or cleared | A copied prop bound to `/Looks/Wood`, pasted into a stage that has no `/Looks/Wood` |
| **Time offsets** | A reference's or sublayer's offset and scale applied to time samples when they're baked | Flattening an arc with an offset must keep the animation where it was |
| **Units and axis** | §3.2 | A Y-up metre asset into a Z-up centimetre shot |

## 4. The tools

| Tool | Where | Source → target | Built on |
|---|---|---|---|
| **Copy, Cut, Paste** | Edit menu and the Outliner's menu, Ctrl/Cmd+C/X/V; Paste under the one selected prim, else the default prim | selection → snapshot → `copyPrims` | §3.1, §3.2 |
| **Paste Flattened** | Edit > Paste Special | the snapshot's "as composed" form | §3.1 |
| **Duplicate** | Outliner, Ctrl/Cmd+D | the prims → their parent, renamed | `copyPrims` from the edit target, or as composed when they're from elsewhere |
| **Drag prims between Outliners** | Two stages' Outliners ([CROSS_STAGE.md](CROSS_STAGE.md) §6.2) | as Paste | §3.1, §3.2 |
| **Copy into the stage** *(built)* | File > Import's third mode ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §3.1) | a plugin's layer → the edit target; textures still written out, as only a `.usdz` holds images | `mesh_import::authorCopy()` for now; §3.2, §3.3 |
| **Make Local** *(built, §9.1)* | A reference's or payload's ⋮ menu in the Attribute Editor, and its entry in the Outliner's Composition submenu (§5.1) | the arc's contents → a prim under a class of the layer, the arc pointed at it | §6's engine |
| **Extract to File** | Outliner (§5.2) | prims → a new layer, referenced back | §3.1 in reverse |
| **Flatten Layer Stack** | Layers panel | the root layer stack → one layer, arcs and variants kept | `UsdUtilsFlattenLayerStack` |
| **Flatten Variant Set** *(built, §9.2)* | The prim menu's Variants submenu, under each set | one set baked at its selection, the others kept | §6, one set |
| **Flatten Keeping Variants** *(built, §9.3)* | File > Export Flattened... (§6) | the stage → one self-contained layer, variant sets switchable | §6 |
| **Collect Files / Package** | File > Package Stage... ([STAGE_PACKAGE.md](STAGE_PACKAGE.md)) | the stage and every file it uses → a folder, a `.zip` or a `.usdz` | `UsdUtilsComputeAllDependencies`, `UsdUtilsModifyAssetPaths`, `writeSceneBundle()`, `UsdUtilsCreateNewUsdzPackage` |

## 5. Make Local and Extract to File

### 5.1 Make Local

Replaces a reference or payload with what it brings in, so the prim no longer needs the file:

- **As composed** (default): the arc's contribution flattened into the prim, at reference strength
  (§6.2's internal reference) so the prim's own overrides still win.
- **Keeping variants:** variant sets that come from the file stay switchable (§6).
- **What it can't keep:** a payload's loadability, unless it's made an internal payload (§6.2).
  A re-import link ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §7) is gone.
- **Size:** the dialog says how big the copy will be first; above a limit (a setting, 20 MB) it
  suggests a `.usdc` edit target.

### 5.2 Extract to File

The reverse: the selected prims are written to a new file (a `.usdc` or `.usda`, through the
asset picker's save mode), removed from the edit target, and referenced back at the same paths, as
one undo step. What points into them from the rest of the stage keeps working, as the paths don't
change. Turns a prop made in a shot into an asset.

## 6. Flattening that keeps variants

`UsdStage::Flatten()` bakes every variant set at its current selection; the other variants are
gone. `UsdUtilsFlattenLayerStack()` keeps variants, but keeps references and payloads too. A
**self-contained** layer whose variant sets still switch needs this:

### 6.1 Each variant on its own

USD composes only the selected variant: the others aren't in the prim index. So for each prim
with variant sets, and each variant of each set, a temporary session layer selects that variant,
the prim is composed, and what that variant contributes (its node's subtree in the prim index) is
written into `prim{set=variant}` in the output. Sets nested inside a variant, and sets that come
from a referenced file, are handled by recursing into each variant.

### 6.2 Strength order

USD's order is Local, Inherits, **V**ariants, References, Payloads, Specializes. Baking a
reference's opinions into the prim makes them *local*, stronger than the variants, and a variant
that changes a colour the reference also sets would stop working. So:

- **Local and inherited opinions** (stronger than variants) go into the prim itself.
- **References' and specializes' opinions** (weaker) go into a prim of their own in the same layer,
  `/__Flattened/<path>`, which the prim **references internally**. An internal reference has
  reference strength, so the variants still win over it, and the layer needs no other file.
- **Payloads** become internal payloads the same way, so loading and unloading still work.
- The prims under `/__Flattened` are **`class`** prims: an internal reference may target a class,
  and a class is never traversed or rendered. A `def` there would also be drawn at its own path.

### 6.3 What it costs

- **Size:** each variant holds what it changes. A prop with five colours holds five colours; a
  model with 3 LODs × 4 looks where each LOD is its own file holds all 3 geometries once each,
  and nested sets multiply. The tool says the size before it writes.
- **Time:** one composition per variant. A stage with thousands of variant prims takes a while,
  off the UI thread with progress.
- **Not kept:** value clips are baked; relocates are applied; a variant selection authored in the
  stage stays as the selection.

### 6.4 One set only

**Flatten Variant Set** bakes one set at its current selection, e.g. `lod = high`, and leaves
the rest: the set's chosen variant goes into the prim (at variant strength, §6.2), the set's
other variants and its `variantSet` entry go. A step towards §6.1 and useful alone, as the smallest
way to drop LODs or looks a delivery doesn't need.

## 7. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. The fix-ups** | §3.3: asset paths, internal paths, outside references, time offsets, in one module | Each on a small layer: a relative texture into another folder, a binding inside and outside the copy, an offset reference baked |
| **2. Copy and paste** | §3.1 and §3.2; `primsAsUsda()`/`pasteUsda()` on top of them; Edit > Copy, Cut, Paste, Paste as Authored, the system clipboard; Duplicate | Within a stage, between stages, after the source closed, between two clipboards' worth of text; names; units; undo |
| **3. Import's Copy into stage, drag between Outliners** | [MESH_IMPORT.md](../done/MESH_IMPORT.md) and [FILE_DROP.md](../done/FILE_DROP.md) calling §3.2. The import's mode is built ahead of §3.2 ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §3.1) | An import with no `.usdc`; a drag from one Outliner to another |
| **4. Flatten Layer Stack, Collect Files, USDZ** (built: §2, and [STAGE_PACKAGE.md](STAGE_PACKAGE.md) for the `.usdz`) | The OpenUSD functions with §3.3, as commands | A stage with three sublayers into one; a folder that opens on another machine; a `.usdz` that opens in usdview |
| **5. Make Local, Extract to File** (Make Local built, §9.1; Extract to File not) | §5 | A reference made local keeps the prim's overrides; extracted prims come back at the same paths |
| **6. Flatten Variant Set** (built, §9.2) | §6.4 | One set baked, the others still switch |
| **7. Flatten Keeping Variants** (built, §9.3) | §6.1–6.3 | Every variant of a prop with two sets and a nested one shows the same as before flattening; a variant overriding a referenced value still wins |

## 8. Open questions

1. **Cut across stages:** a Cut in one stage and a Paste in another is a move between files. Allowed,
   as two undo steps (one per stage)? Recommended: **yes**, and say so in the notification.
   *Decided 2026-12-18: yes* ([CROSS_STAGE.md](CROSS_STAGE.md) §1).
2. **Paste as composed or as authored by default?** Recommended: **as composed** between stages,
   **as authored** within one stage (where the arcs still resolve). *Decided 2026-12-18: as
   authored everywhere,* flattened only when asked for ([CROSS_STAGE.md](CROSS_STAGE.md) §4.1).
3. **Where `/__Flattened` lives** (§6.2): a hidden root scope, or under each prim? Recommended: one
   root scope, as prototypes are kept. *Built so:* one root `class`, which Make Local writes
   into (§9.1). The export needs none (§9.3).
4. **Peers:** Send To > Selected Prims and a shared stage's paste ([SHARED_STAGE.md](../done/SHARED_STAGE.md))
   move to the snapshot format. Recommended: **yes**, in phase 2, with the old text still read.

## 9. What is built of §5 and §6

`usdcc/usd/variant_flatten.h` is the engine: a stage, or one prim of it, as one layer whose
variant sets still switch. `usdcc/usd/flatten_actions.h` holds the three commands on it. Tests:
`tests/variant_flatten_test.cpp` and `tests/flatten_actions_test.cpp`.

### 9.1 Make Local

**Make Local...** is in a reference's or payload's ⋮ menu in the Attribute Editor and in the
arc's entry of the Outliner's Composition submenu, for an arc to a file that the edit target
writes on the prim itself. Greyed out, with why, for any other.

- The arc is composed alone, with the variants the prim and the prims below it select, and
  flattened. The result is written under the root class `/__Flattened` of the
  edit target's layer, named after the prim's path (`/__Flattened/World_Chair`), and the arc is
  pointed at it **in its place in the list**: an internal reference, or an internal payload.
  Whatever was stronger or weaker than the file still is, the prim's own overrides included,
  and a payload still loads and unloads.
- The arc keeps its layer offset and custom data. The file's time is scaled to the edit target
  layer's frame rate, and its asset paths are written for that layer's folder.
- **When the file brings variant sets,** a question asks whether to keep them switchable or to
  bake what is selected. A second box says how many prims and how much text is written and into
  which layer; above 20 MB (`flatten/largeMegabytes` in the settings file) into a `.usda` it
  suggests a `.usdc` edit target.
- What is written keeps the file's own specifier and isn't a `class` itself, as §6.2 has it: a prim
  that is only an `over` would become a class through the arc, and no longer be drawn. Being
  under a class is enough for it not to be drawn at its own path.
- One undo step, "Make Reference Local on Chair".
- **Differs from §5.1:** the content is not merged into the prim's own spec. That would make it
  stronger than the prim's other arcs and than weaker layers, which the internal arc avoids.

### 9.2 Flatten Variant Set

**Flatten Variant Set** is under each set in the prim menu's Variants submenu. It needs the set
to be written in the edit target's layer and nowhere else: a set a file brings, or one another
layer adds to, is greyed out with why (make the file local first).

- What the selected variant says goes into the prim's spec, **only where it is what the stage
  shows.** A value that something stronger than the variant sets (a weaker layer's own opinion,
  an inherited class) is not written, and neither is one the prim's spec already has. So the
  stage shows the same after it. §6.4's "at variant strength" can't be had as such: a baked
  opinion is the layer's own, stronger than a variant's.
- A set nested in the variant becomes a set of the prim. The set, its other variants, its name
  in `variantSets` and its selection in this layer go.
- A child the variant held keeps its place among the prim's children.
- One undo step, "Flatten Variant Set lod on Chair".

### 9.3 Export Flattened

**File > Export Flattened...** writes the current stage as it shows (session layer, load rules
and muted layers included) into one `.usdc`, `.usda` or `.usd` that names no other layer. With
variant sets in the stage it asks first whether to keep them switchable.

**How the variants are kept differs from §6.1 and §6.2.** Each prim with variant sets is composed
on a stage of its own once per variant, and what comes out is compared:

- What every variant has, with the same value, is written into the prim.
- What a variant has of its own, or says differently, is written into that variant.
- So a property is never in the prim and in a variant at once, and nothing has to be put at the
  right strength: there are no `/__Flattened` prims and no internal references in the file.
  A variant that changes a value a reference sets still wins, and so does the prim's own
  override over a variant, because each is simply what that composition showed.
- An attribute's default and its time samples count as one value.
- A prim with several sets is composed once per **combination**, and the inner sets are written
  inside the outer set's variants where they differ. That is exact for every combination and
  costs their product: 3 LODs × 4 looks are 12 compositions, not 7. Past 4096 compositions the
  sets still to come are baked at their selection, and the notification says how many.
- The order of a prim's children is written (`reorder nameChildren`) where a variant holds one.

It runs on the UI thread, a composition at a time, with a progress dialog that can cancel. The
notification afterwards says how many sets still switch and how big the file is.

### 9.4 Not built

- **Extract to File** (§5.2).
- **Flatten Variant Set in the Variant editor:** it is in the prim menu only.
- **Off the UI thread** (§6.3): the layers a stage reads can be reloaded or edited under a
  worker, so it stays on the UI thread and handles events between compositions.
- **The size before it writes** (§6.3): Make Local says it; the export says the file's size
  once it is written.
- **A set with nothing selected** shows, with nothing selected, only what its variants agree on:
  a value one of them changes has no place that is weaker than a variant and inside the prim.
  The notification counts such sets.
- **Instances:** one below a prim with variant sets becomes a plain prim, as its prototype
  would be composed once per variant. A set inside an instance elsewhere is baked.
- A Python function for any of the three.

### 9.5 Not checked

- A large production asset: how long the compositions take, and how big the file gets.
- Export Flattened to a server, and on a stage with unloaded payloads (they are left out, as
  the stage has them).
- The three dialogs on screen: the tests answer them offscreen.
- Value clips and relocates: §6.3 says what `UsdStage::Flatten()` is expected to do with them, and
  no test has either.
- Windows and Linux, until the pull request builds.
