# Importing Blender Files

Bring a `.blend` file into a stage through File > Import..., as [MESH_IMPORT.md](../in-progress/MESH_IMPORT.md) does
for glTF, OBJ and FBX: meshes with their modifiers applied, cameras, lights, materials and textures.
Each material gets a UsdPreviewSurface and a MaterialX network, as Blender's USD exporter writes them,
and, when the Cycles pack is installed, a third one of Cycles' own nodes translated from the Blender
node tree, so that Cycles renders it as Blender does.

**Status (2026-11-30): planned, with a spike on Windows x64 (§2).** Nothing is built. Blender's source
was read at the mesh tools' pin (5.2.4, `cd5dc428`): `source/blender/io/usd/`,
`source/blender/editors/io/io_usd.cc`, `intern/cycles/blender/shader.cpp`. "Measured" means tried in
the spike; "checked" means read in that source or this repository.

**Depends on** the Cycles shader definitions ([CYCLES_NODES.md](../done/CYCLES_NODES.md)), which are on
`master` since #152, and on a Cycles pack built with them for each platform.
Everything up to phase 4 (§10) works without them.

**Not in scope:** exporting to `.blend`, opening a `.blend` as a stage, live references to a
`.blend`, animation (phase 6 at the earliest), Grease Pencil, and Blender's world and light node
trees beyond what its exporter already writes.

## 1. Decisions

| Question | Decision |
|---|---|
| What reads the file? | **Blender itself, as the `bpy` module from PyPI**, in a process of its own (§3). Not a reader of our own: a `.blend` only makes sense after Blender's versioning code has run, and modifiers and Geometry Nodes only after its depsgraph has evaluated them. Not a Blender installation the user points at: `bpy` is pinned, installed by usdcc, and works with the studio and offline package settings |
| In usdcc's process? | **Never.** `bpy` brings its own OpenUSD, `pxr`, TBB and MaterialX under the same DLL names as usdcc's; importing it there fails (§2) |
| Which `bpy`? | **`bpy==5.2.4`**, the version the mesh tools pin (`deps/blender.json`), so one Blender version is read for both. It needs CPython 3.13 (§4) |
| Where does `bpy` go? | A **worker environment** of its own, never the shared package folder: that one is on the app's `sys.path` (§4) |
| What writes the USD? | **Blender's USD exporter** (`wm.usd_export`): geometry, transforms, cameras, lights, UVs, colours, the preview surface and MaterialX networks, textures written out. usdcc adds nothing it already does |
| How is it asked for? | **File > Import..., Import mode only** (§5). A `.blend` can't be referenced: every reader would need `bpy` |
| Who translates the shading? | A **hook inside Blender** writes each material's node tree, flattened, as JSON (§6.1). **usdcc translates** that into Cycles nodes (§6.2), in the plugin's Python, testable without `bpy` |
| Where does it live? | One usdcc plugin, `org.usdcc.blender-import` in `src/plugins/blender_import/`, built and shipped with every app like the FBX one, plus two small additions to the app: import converters (§5) and worker environments (§4) |

## 2. What the spike found

*Measured* on 2026-11-30, Windows 11 x64, `bpy` 5.2.4 from PyPI, CPython 3.13.12, usdcc's OpenUSD
26.08 (`usdcc_usd_flags`). The scripts were not committed; this section is what they showed.

- **Installing:** usdcc's bundled uv installed `bpy==5.2.4` in 27 s: a 324 MB download that unpacks
  to 671 MB in 2,769 files. It also pulls in numpy, Cython, requests, zstandard and a few smaller
  packages. Wheels exist for Windows x64 and arm64, Linux x64 (`manylinux_2_28`) and macOS arm64,
  for CPython 3.13 only (5.1 and later; 5.0 was 3.11).
- **The test file:** made with `bpy`. The default cube with Bevel (3 segments) and Subdivision
  modifiers, a material with a noise texture (texture mapping scaled), a Color Ramp, a node group
  (Hue/Saturation, Gamma) with a value set on the group node, an image file through a UV Map node,
  a Mix in Multiply, Math, Bump, a muted Invert and a reroute in the way; a sphere with a Mix Shader
  of Glass and Emission and a packed image; a text block set to run on load.
- **Converting** in a worker (`python -I worker.py file.blend out.usdc`) took **0.92 s**: 0.64 s
  importing `bpy`, 0.1 s factory settings, 0.18 s exporting. Peak working set 321 MB.
- **The script in the file didn't run:** `open_mainfile(use_scripts=False)` logged "scripts disabled
  ... skipping 'autorun.py'".
- **What usdcc's OpenUSD read** from the `.usdc`:
  - default prim `/root`, `upAxis` Z, `metersPerUnit` 1;
  - the camera, the light, a DomeLight for the world colour (its texture written as
    `textures/color_0C0C0C.exr`);
  - the cube's mesh with the Bevel applied but the Subdivision kept as `subdivisionScheme =
    catmullClark`, which is the exporter's default (`export_subdivision = BEST_MATCH`);
  - Blender's UV map `UVMap` written as `primvars:st`;
  - `checker.png` and the packed image written to `textures/`, with relative paths that resolve.
- **Materials:** the cube's has both `outputs:surface` (UsdPreviewSurface) and `outputs:mtlx:surface`
  (OpenPBR, 19 MaterialX nodes). The Glass/Emission one has **only MaterialX**: the exporter writes a
  preview surface only from a Principled BSDF.
- **The hook** (`USDHook.on_material_export`) wrote each material's flattened graph in 2–3 ms: the
  group inlined as `Group/Gamma` and so on, the value set on the group node carried to the input
  inside, the muted node and reroute resolved (the image now feeds the Mix directly), the Color Ramp
  as a 256-entry table, the image's exported path and colour space, the texture mapping.
- **Socket names:** the Cycles sync's rules (§6.2) applied to the 13 nodes the Cycles definitions'
  test fixture has resolved **66 of 68 sockets**, among them `Shader`/`Shader_001` → `closure1`/
  `closure2`, `A_Color` → `a`, `Value_001` → `value2`. The two misses are the same unconnected
  `Thickness` input on Material Output, which Blender 5.x has and Cycles' `output` node at the pack's
  pin doesn't. Six node types weren't in the fixture, so weren't checked.
- **In usdcc's process it fails:** with usdcc's `pxr` imported first, `import bpy` failed with
  `0xC0000139` (entry point not found). usdcc's `tbb12.dll`, `MaterialXCore.dll` and
  `MaterialXFormat.dll` were loaded by then, and `bpy` ships its own under those names. 17 of `bpy`'s
  60 DLLs share a name with usdcc's or its OpenUSD's.
- **The worker's environment:** with usdcc's DLL folders first on `PATH`, `bpy` still loaded its own
  (Python loads an extension's DLLs from its own folder, not `PATH`), and the result matched. With
  usdcc's `PXR_PLUGINPATH_NAME` inherited, Blender's OpenUSD read usdcc's plugin manifests and
  printed type-registration errors. The export still worked, but the worker must not inherit it.
- **Not tried:** macOS, Linux, a `.blend` from another Blender version or from a real production,
  Float/RGB/Vector Curves, the translator itself, and any render.

## 3. The worker

A Python process, started for each import, with nothing of usdcc's in it:

```
<worker python> -I -X utf8 usdcc_blend_worker.py --env <worker env> --request <request.json>
```

- **`-I`** ignores `PYTHONPATH` and the user site. The script puts the worker environment (§4) on
  `sys.path` itself.
- **The environment it's given** is usdcc's minus `PXR_PLUGINPATH_NAME`, `PXR_*`, `PYTHON*`,
  `OCIO`, and on Linux `LD_LIBRARY_PATH`, which would beat `bpy`'s own RUNPATH. `TMP` points into the
  conversion's temporary folder.
- **The request** (JSON): the `.blend`, the output `.usdc` in the conversion's temporary folder, the
  export options (§5), and whether to dump node graphs.
- **What the script does:**
  1. `import bpy`; register the hook (§6.1);
  2. `wm.read_factory_settings(use_empty=True)`, so no user preferences or add-ons;
  3. `wm.open_mainfile(filepath, load_ui=False, use_scripts=False)`;
  4. compare `bpy.data.version` with `bpy.app.version_file`, and warn about a file saved by a newer
     Blender: data the older version doesn't know is dropped;
  5. `wm.usd_export(...)`;
  6. print one `USDCC_RESULT {json}` line: warnings, counts, timings, Blender's reports.
- **Exit codes:** 0 done, 1 failed with a message in the result, anything else a crash. A crash
  takes down only the worker; the import says so and leaves nothing behind, as other failed
  imports do.
- **Cancel** kills the process. **Timeout:** a setting (§9), 10 minutes by default. Linked libraries
  and heavy Geometry Nodes can take a while; the progress shows Blender's own report lines.
- **Linked `.blend` libraries** resolve as Blender resolves them, relative to the file. A missing one
  is a warning from Blender's reports, passed on.
- **Licence:** the worker script imports `bpy`, so it's GPL-2.0-or-later, like a Blender add-on, in a
  file of its own with that header (§8).

## 4. Installing `bpy`: worker environments

The shared package folder ([PYTHON_PACKAGES.md](../done/PYTHON_PACKAGES.md)) is on the app's `sys.path`, so a
`bpy` there would be one `import bpy` away from taking usdcc down (§2). It goes elsewhere:

- **A manifest names worker requirements** apart from its own:

  ```jsonc
  "python": {
    "module": "usdcc_blender_import",
    "workers": { "blender": { "requires": ["bpy==5.2.4"], "python": "3.13" } }
  }
  ```

- **The app installs each into a folder of its own** under the packages folder
  (`workers/<plugin>/<name>-<hash>/`), with the same uv, the same settings (index, wheels folder,
  offline), the same "new folder, never edited in place" rule, and the same consent: the install
  dialog lists it, with its size ("bpy 5.2.4, 324 MB download, for Blender Import"). It is never on
  `sys.path`, and its packages never meet the shared folder's in a resolve.
- **The plugin asks for it** with `usdcc.plugins.worker("blender")`, which gives the interpreter, the
  folder and a clean environment (§3), or why there's none ("not installed", "needs Python 3.13").
- **The interpreter** is the deploy's own `python` (3.13, the one uv already uses) while its version
  matches the requirement. When usdcc moves to another Python, the worker gets a uv-managed CPython of
  the version it names, downloaded with it, so `bpy` isn't tied to the app's Python.
- **`bpy` joins `_NEVER_INSTALLED`** for the shared folder, beside `usd-core`, with the error naming
  the worker mechanism.
- **Without it,** File > Import still lists `.blend`. Choosing one offers **Install Blender support**
  (the download above) instead of the options dialog.

`--install-plugin-packages` installs worker environments too, for farm machines and studio images.

## 5. Converting

A `.blend` isn't a file format OpenUSD can read, so the import gets one new idea: **an import
converter**, which turns a file into a temporary `.usdc` that the rest of `mesh_import::convert()`
then treats as the source.

- **`mesh_import::registerConverter(extension, description, fn)`**, also in Python as
  `usdcc.usd.register_import_converter("blend", "Blender", fn)`. `fn(source, temp_folder, options)`
  returns the intermediate layer's path and warnings, or raises. `importExtensions()` and
  `fileFilters()` list the converter's extensions beside the registry's, so the dialogs need no
  change.
- **`convert()`** calls the converter first (step 1 of [MESH_IMPORT.md](../in-progress/MESH_IMPORT.md) §4), then
  goes on as for any other file: textures, metadata, materials, `customLayerData["usdcc:import"]`
  with the `.blend` as the source, so **Re-import** works. Its `Conversion` gains the converter's
  warnings. The converter runs on the import's worker thread; it holds the GIL only while calling
  the plugin's function, not while the process runs.
- **Mode:** Import only. `suggestedMode()` says Convert, and the dialog hides Reference, as it hides
  Convert for a USD file. Open Stage and Add Reference don't list `.blend`.
- **What the exporter is asked for:**

  | Option | Value | Why |
  |---|---|---|
  | `root_prim_path` | `/<stem>` | The default prim named after the file, as other imports have it |
  | `convert_orientation` | off | The import's correction op handles Z-up and metres (MESH_IMPORT.md §5) |
  | `evaluation_mode` | `RENDER` | Render-time modifier settings, as Cycles would see them; an import option |
  | `export_subdivision` | `BEST_MATCH` | A last Subdivision modifier stays a `catmullClark` mesh, which Storm and Cycles subdivide; an import option offers `TESSELLATE` |
  | `generate_preview_surface`, `generate_materialx_network` | on | The other two networks |
  | `export_textures_mode` | `NEW` | Textures written beside the output, packed images included |
  | `relative_paths` | on | So the textures move with the folder |
  | `export_animation` | off | Static first (§10, phase 6) |
  | `export_custom_properties` | on | Custom properties as `userProperties:` attributes |

- **Units:** a `.blend` is Z-up in metres (`metersPerUnit` from the scene's unit scale). The
  converted file keeps that and the stage gets the correction op, as for any import.
- **Materials option:** Both / Preview surface / MaterialX as today, plus **Cycles** (on by default
  when the Cycles definitions are registered), stored in the provenance like the others.

## 6. Shading

### 6.1 The hook: Blender's node tree as JSON

`on_material_export(context, bl_material, usd_material)` writes `customData["usdcc:blenderNodes"]`
on the Material: one JSON document, version 1.

- **Flattened as Cycles' sync flattens it** (`inline_shader_node_tree`, which Python can't call):
  - groups inlined, nodes named by their path (`Tint/Gamma`), links through Group Input and Output
    rewired, an unconnected group input given the group node's value;
  - reroutes followed; muted nodes replaced by their internal links, or their input's value;
  - frames dropped; muted links dropped;
  - the Material Output that's active for `ALL` or `CYCLES`; nodes that don't reach it dropped.
- **Each node:** its `bl_idname`, its own RNA properties (enums by identifier, numbers, strings,
  vectors), each enabled input's value or link by socket **identifier**, its outputs' identifiers.
- **What only Blender can work out**, done in the hook:
  - Color Ramp and Float/RGB/Vector Curves sampled to 256 entries, as Cycles' sync does
    (`colorramp_to_array`, `curvemapping_to_array`);
  - images through `context.export_texture(image)`, so the path is the exporter's, packed images
    included, with the image's colour space, alpha mode, source (file, sequence, tiled, movie);
  - texture mapping (translation, rotation, scale, type, per-axis mapping);
  - the UV map and attribute names as the exporter wrote them: the active render UV map is `st`.
- **Kept in the converted file.** It's small, and it lets the Cycles network be translated again,
  without Blender, after the pack is installed or the translator improves (**Translate Materials
  Again** in the material's menu).
- **Unsupported, reported per material:** Script (OSL, which the pack is built without), repeat zones
  and closures in shader trees, nodes the table doesn't know.

### 6.2 The translator: JSON to Cycles nodes

Plain Python in the plugin (`usdcc_blender_import/cycles.py`, BSD-3-Clause), with usdcc's `pxr`,
working on the converted layer before it's saved. It reads the Cycles definitions Sdr has registered
(`cycles:` identifiers, with each input's label = Cycles' UI name), so it writes only what the
installed pack's hdCycles has.

- **Rules ported from `intern/cycles/blender/shader.cpp`** (Apache-2.0, as all of Cycles):
  - **the node:** a table of the 94 Blender node types the sync handles to Cycles types, with the
    ones that depend on a property (`ShaderNodeMix` → `mix_float`, `mix_color`, `mix_vector` or
    `mix_vector_non_uniform` by `data_type` and `factor_mode`);
  - **an input:** the Blender socket identifier is Cycles' **UI name**
    (`ShaderNode::input()` compares `ui_name`), with the sync's renames: `Shader` → `Closure`; the
    Mix node's `Factor_Float`, `A_Color`, ... suffixes dropped; then `_001`/`.001` → `2`,
    `_002`/`.002` → `3`, else `1` appended. The USD name is that socket's `name`
    (`inputs:base_color`);
  - **an output:** the same, without the numbering; a closure output by its UI name (`outputs:BSDF`),
    as [CYCLES_NODES.md](../done/CYCLES_NODES.md) §2 requires;
  - **properties:** each node's RNA properties to its Cycles enum or value inputs, by a table per
    node (Math's `operation` `MULTIPLY` → `math_type` `multiply`, ...), taken from the sync's
    `add_node()`.
- **Texture mapping:** a non-identity mapping on a texture node becomes a `cycles:mapping` node in
  front of its vector input, since the definitions leave `tex_mapping.*` out.
- **Ramps and curves:** the sampled tables go into the array inputs (`ramp` and `ramp_alpha` on
  `rgb_ramp`, `curves` on the RGB and Vector Curves, `curve` on Float Curve).
- **Images:** `filename` the written texture's path (rewritten with the others by `convert()`),
  `colorspace` Blender's name for it, `interpolation`, `extension`, `projection`, `alpha_type`. A
  UDIM set stays as the other imports leave it, with a warning.
- **UV Map and Attribute nodes** name the primvars the exporter wrote (`UVMap` → `st`).
- **Terminals:** `outputs:cycles:surface`, `:volume`, `:displacement` on the Material, beside the
  other networks. hdCycles prefers the `cycles` one; Storm keeps using MaterialX or the preview
  surface.
- **Partial graphs aren't written.** When a node or socket can't be translated, the material gets no
  Cycles network and keeps the other two, with a warning naming it. hdCycles then renders the
  MaterialX network, which is a fair approximation, rather than a wrong Cycles one.
- **Material settings** that are Cycles' and not nodes (`displacement_method`, `use_transparent_shadow`,
  volume sampling) are recorded on the Material as `cycles:` attributes, for the hdCycles patch to read
  later. Today hdCycles ignores them.

## 7. Colour

Blender names colour spaces from its own OCIO config ("sRGB", "Non-Color", "Linear Rec.709", "AgX Base
sRGB", ...). The preview surface and MaterialX networks get the exporter's mapping to `sRGB`/`raw`.
The Cycles `colorspace` input gets Blender's name, which Cycles in usdcc resolves through the OCIO
config usdcc uses ([COLOR_MANAGEMENT.md](../done/COLOR_MANAGEMENT.md)). Names that config doesn't have are
mapped by a small table (Non-Color → raw, ...) and reported. *Not checked* yet which config hdCycles
sees in usdcc.

## 8. Licensing

- **`bpy` is GPL** and runs only in its own process, started with a command line and talking through
  files: separate programs, not one combined work. usdcc doesn't distribute it: the user's machine
  downloads it from PyPI (or the studio's index) when asked.
- **The worker script is GPL-2.0-or-later** (it uses `bpy`'s API, as an add-on does), in a file of its
  own with that header and Blender's licence beside it in the plugin's `licenses/`.
- **The rest of the plugin is BSD-3-Clause**, like usdcc. The translator ports rules from Cycles'
  `shader.cpp`, which is Apache-2.0; its notice goes in `licenses/` too.
- This is a different arrangement from the mesh tools, which link Blender code into usdcc's process
  and so ship as a separate GPL package ([BLENDER_MESH_TOOLS.md](../done/BLENDER_MESH_TOOLS.md) §9). Have it
  reviewed with the next licence review.

## 9. Settings and scripting

- **Settings > Import > Blender:** `Import/blender/evaluation` (Render, Viewport),
  `Import/blender/subdivision` (Keep as subdivision surface, Apply), `Import/blender/cycles` (on),
  `Import/blender/timeout` (minutes). A studio config can lock each one.
- **`usdcc.usd.import_asset("shot.blend", ...)`** works as for other formats, with the options above
  as keyword arguments.
- **The worker, from scripts:** `usdcc.plugins.worker("blender")` (§4) lets a script run its own
  `bpy` jobs the same way, for a pipeline that wants more than the import.

## 10. Phases

| Phase | Work | Done when |
|---|---|---|
| **1. Worker environments** | §4: `workers` in the manifest, the install dialog's line, `usdcc.plugins.worker()`, `bpy` in `_NEVER_INSTALLED`, `--install-plugin-packages` | A test plugin's worker environment installs from a local wheels folder, isn't on `sys.path`, and its interpreter imports what it named |
| **2. Import converters** | §5: `registerConverter()` and its Python form, filters, the Import-only mode, provenance and re-import through a converter | A test converter that writes a `.usdc` imports, re-imports and fails cleanly, in `mesh_import_test.cpp` |
| **3. The Blender converter** | §3 and §5: the plugin, the worker script, the exporter options, warnings, cancel, timeout, Settings | `test_data/blender/*.blend` (made by a script with `bpy`, as the spike did) import on Windows, Linux and macOS with their textures; a script in the file doesn't run; cancel and a crashing worker leave nothing |
| **4. The node graph dump** | §6.1, and its JSON fixtures in `test_data/blender/` | Groups, reroutes, muted nodes, ramps, curves, packed images and texture mapping come out as the spike's did, checked against the fixtures |
| **5. The Cycles translation** | §6.2 and §7, against the Cycles definitions | Every node type Blender's Add menu offers for Cycles translates, or is listed as unsupported. The test files render with hdCycles in usdcc close to `bpy`'s own Cycles render of the same `.blend` (both from the same pinned Cycles where possible), by an image difference with a threshold, as the pack's check does |
| **6. Later** | Animation (`export_animation`, frame range), Translate Materials Again, Cycles material settings in hdCycles, a persistent worker for several files | As asked for |

Phases 1 and 2 are app changes useful beyond Blender. Phases 3 and 4 need no Cycles pack and give
Storm, Arnold and RTX users `.blend` import with preview and MaterialX materials. Phase 5 waits for the
Cycles definitions to be on master and in published packs.

**The render check (phase 5)** is the real test of the translation: `bpy` includes Cycles, so the
worker can render the same file Blender's way (`bpy.ops.render.render(write_still=True)`, CPU, fixed
samples and seed) as the reference, and the app renders the import with hdCycles. Blender 5.2.4's
Cycles and the pack's (`3eb35f8`) differ in version, so the threshold allows for that, and a failure
first compares the networks node by node.

## 11. Open questions

1. **Which `bpy` version?** 5.2.4 matches the mesh tools. Following each Blender release reads newer
   files but changes node identifiers now and then, which the translator's tables then follow.
   Recommended: pin, and move it with the mesh tools' pin.
2. **The Cycles version gap.** Blender 5.2.4's node trees against a Cycles pack at `3eb35f8` (5.3
   development): the spike's one gap was `Thickness`. Should the Cycles pack pin the Cycles that
   matches the `bpy` pin instead?
3. **macOS:** can the signed app's bundled Python load `bpy`'s unsigned libraries (library
   validation), or does the worker need a uv-managed Python from the start?
4. **Subdivision:** keep `BEST_MATCH` as the default? The mesh tools refuse subdivision cages
   ([BLENDER_MESH_TOOLS.md](../done/BLENDER_MESH_TOOLS.md) §4), so a user who wants to edit an imported mesh
   needs Apply.
5. **Several scenes, view layers and collections:** the exporter writes the active scene and view
   layer. Should the dialog offer a choice of scene or collection (`collection` is an exporter
   option)?
6. **Disk:** 671 MB installed for `bpy`, per platform. Fine as an opt-in download, but worth saying in
   the install dialog.
7. **Materials Blender can't express in Cycles terms** (EEVEE-only settings, viewport display
   colours): ignored, or kept as `blender:` attributes for a round trip back to Blender later?
