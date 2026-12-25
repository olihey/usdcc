# Cycles Nodes in the Material Editor

Cycles' own shader nodes (`principled_bsdf`, `image_texture`, `math`, `mix_closure`, ...) in the
Material Editor's palette, with their inputs in the parameters and their connections in the graph,
so that a material built there renders with Cycles. This is the Cycles part of
[MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) phase 6. The Cycles pack is in [USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §3.

**Status (2026-11-30): all four phases built, checked on macOS arm64 only (§8).** Planned the
same day. Cycles' source was read at the pack's pin, `blender/cycles` `3eb35f8`
(`src/hydra/material.cpp`, `src/hydra/node_util.cpp`, `src/graph/node_type.*`,
`src/scene/shader_nodes.cpp`, `src/scene/shader_graph.cpp`), and usdcc's on master at `b41f4da`.
"Checked" means read in one of those. Windows and Linux packs, and CI, hadn't built it then.
Since then the pack's build writes the definitions on all three platforms, and its check renders
`test_data/cycles/nodes.usda` on each (`deps/usd-plugins/cycles.json`). In the app it is still
checked on macOS only.

**Not in scope:** standalone Cycles and its XML scenes, OSL nodes (the pack is built without OSL),
world and light shaders, and a ramp or curve widget.

## 1. Decisions

| Question | Decision |
|---|---|
| Where do the definitions come from? | A small C++ program, built and run with the Cycles pack, writes `ccl::NodeType`'s shader nodes as JSON; `tools/cycles_shaders.py` turns that into `cycles_shaders.usda` in the pack (§3). The definitions then always match the hdCycles they ship with, and the part with the decisions is testable without Cycles |
| Who registers them? | usdcc, in C++: `enableCycles()` beside `enableMoonray()`, when it finds the hdCycles plugin and the file (§4.1) |
| Identifier | `cycles:<node type>`, e.g. `cycles:principled_bsdf`. hdCycles takes `cycles:` and `cycles_` (checked) |
| Material terminals | `outputs:cycles:surface`, `:displacement`, `:volume` (checked: hdCycles prefers the `cycles` network and falls back to the universal one) |
| Property names | Inputs and plain outputs by the socket's `name`; closure outputs by its UI name (§2) |
| Groups, labels, contexts | Written into the file by the generator: groups and labels from a table that follows Blender's Add menu, so the profile needs no group table; each node's context as `sdrMetadata`'s `usdccContext`, which `shaderContextOf()` reads (§3.3) |
| Cycles' implicit conversions | A profile flag lets the editor connect a float to a colour, as Cycles does (§4.3) |
| Texture-mapping sockets (`tex_mapping.*`) | Left out: their names aren't USD names. Use a Mapping node (§3.2) |

## 2. What hdCycles reads (checked)

`HdCyclesMaterial::BuildShaderGraph()` turns a Hydra material network into a Cycles `ShaderGraph`:

- **The node:** an id starting with `cycles:` or `cycles_` loses that prefix and goes to
  `NodeType::find()`. Anything else is UsdPreviewSurface, UsdUVTexture or a UsdPrimvarReader, which
  it remaps, or an error.
- **A value** goes to the input whose socket `name` matches, ignoring case, or whose `ui_name`
  matches exactly. An enum takes its name as a token or string, or an int. A string takes an asset
  path, resolved.
- **A connection** finds the input and the upstream output by socket `name` only, ignoring case.
  With more than one connection on an input, it takes the first and warns.
- **A terminal** connects the upstream node's output to the graph's Surface, Displacement or
  Volume. It looks that output up with `ShaderNode::output()`, which compares the **UI name,
  exactly** (`ShaderInput::name()` returns `socket_type.ui_name`). With no output named, it
  uses `BSDF`, or `Closure` for add/mix closure, or `Emission`.
- **If nothing reaches a terminal,** the material becomes a default Principled BSDF. A broken
  network renders off-white and doesn't disappear, which a render check has to tell apart (§5).

**So the generated names must be:**

- **Inputs:** `inputs:<name>`, e.g. `inputs:base_color`. That works for values and connections.
- **Non-closure outputs:** `outputs:<name>`. 42 of Cycles' 190 outputs differ from their UI
  name by more than case: `is_camera_ray` is "Is Camera Ray", `r` is "Red", `index` is "Random".
  Only the `name` connects.
- **Closure outputs:** `outputs:<ui_name>` (`BSDF`, `Emission`, `Closure`, `BSSRDF`, `Volume`).
  Only the UI name works on a terminal, and between nodes the name matches the UI name when case
  is ignored. The generator checks that this holds for every closure output and fails if it
  doesn't.

## 3. The generator

### 3.1 Where it builds and runs

- **Two parts.** `deps/usd-plugins/cycles/cycles_nodes_json.cpp` (with its `CMakeLists.txt`)
  writes every node type of kind `SHADER` as JSON: each socket's name, UI name, type, flags,
  default and enum values, nothing decided. `tools/cycles_shaders.py` makes the decisions
  (§3.2, §3.3) and writes the `.usda`; `tests/cycles_shaders_test.py` tests it on
  `test_data/cycles/cycles_nodes.json`, a few of the real nodes' JSON.
- **In Cycles' build:** the pack hook (`deps/usd-plugins/cycles.py`) copies the folder to
  `src/usdcc_nodes` in the checkout and adds it to `src/CMakeLists.txt`, after the checkout is
  reset and patched, so the patch doesn't change. The program, `usdcc_cycles_nodes`, links
  what Cycles' standalone program links (`cycles_device`, `cycles_kernel`, `cycles_scene`, ...),
  and lands in the build's `bin/`.
- **Static registration:** each node type is registered by a static bool from `NODE_DEFINE`
  (`NodeType::register_on_init`). A static library's object file that nothing references is
  dropped, and its types with it, so the tool references a symbol from `shader_nodes.cpp`, such as
  `PrincipledBsdfNode::get_node_type()`. It then checks the count (§5).
- **Run** by the hook after the install step, with OpenUSD's and Open Image Denoise's libraries
  on the library path. The `.usda` goes to `plugin/usd/hdCycles/resources/cycles_shaders.usda`
  in the pack, next to the kernel sources the Metal build ships there. The hook fails with fewer
  than 80 nodes or no `principled_bsdf`, and prints the nodes in no group and a summary of the
  sockets left out. It's a native build on each platform, so no cross-compiling.
- **Not shipped:** the executable itself. Only the `.usda` goes in the pack.

### 3.2 What it writes

One `def Shader "<type>"` per node type, modelled on V-Ray's `shaders.py` and usdShaders'
`shaderDefs.usda`:

```usda
def Shader "principled_bsdf" (
    sdrMetadata = { string role = "Shader"  string label = "Principled BSDF" }
)
{
    uniform token info:id = "cycles:principled_bsdf"
    uniform token info:implementationSource = "sourceAsset"
    uniform asset info:cycles:sourceAsset = @./cycles_shaders.usda@
    color3f inputs:base_color = (0.8, 0.8, 0.8) ( sdrMetadata = { string label = "Base Color" } )
    uniform token inputs:distribution = "multiscatter_ggx" (
        connectability = "interfaceOnly"
        sdrMetadata = { string label = "Distribution"  string options = "ggx|multiscatter_ggx" }
    )
    token outputs:BSDF
}
```

- **Which nodes:** `NodeType::type_names()` with `type == NodeType::SHADER`, minus `output`,
  `convert_*` and `mix_closure_weight`, which a graph makes for itself. 98 nodes at the pin
  (164 types of kind `SHADER`, most of them `convert_*`).
- **Types:**

  | Cycles socket | USD |
  |---|---|
  | `BOOLEAN` | `bool` |
  | `FLOAT` | `float` |
  | `INT`, `UINT` | `int` |
  | `COLOR` | `color3f` |
  | `VECTOR`, `POINT`, `NORMAL` | `vector3f`, `point3f`, `normal3f` |
  | `POINT2` | `float2` |
  | `CLOSURE` | `token` (as UsdPreviewSurface's `outputs:surface`) |
  | `STRING` | `string`; `asset` for `filename` |
  | `ENUM` | `token`, with `options` from `enum_values`; the default by name |
  | `TRANSFORM` | `matrix4d` |
  | `*_ARRAY` | the array of the above (ramps, curves, image tiles) |
  | `NODE`, `UINT64` | left out |

- **Left out:** sockets flagged `INTERNAL` (e.g. `surface_mix_weight`), and sockets whose name
  isn't a USD identifier. That's the twelve `tex_mapping.*` sockets on each texture node.
  hdCycles could set their values by UI name (`inputs:Translation`), but nothing could connect
  them. A Mapping node does the same job.
- **Connectability:** an input without the `LINKABLE` flag is `uniform` and `interfaceOnly`,
  so the editor offers no port for it (enums, filenames, ramps).
- **Help:** Cycles has no descriptions. Where an unconnected input has a default link
  (`LINK_TEXTURE_UV`, `LINK_NORMAL`, ...), the help says what it uses instead: "Unconnected:
  the UV map".

### 3.3 Groups and labels

The generator holds a table taken from Blender's Add menu. The pack's licence is Apache-2.0 and
the table holds only names, written for us.

- **`role`:** Shader, Volume, Input, Texture, Color, Vector, Converter, Output, as Blender's menu
  has them (the displacement nodes are in Vector there). A node missing from the table goes to
  "Other", and the hook lists it, so a Cycles update shows what's new. At the pin, none is.
- **`usdccContext`:** `surface` for a node with a closure output, `volume` for one of those in
  the Volume group, `displacement` for `displacement` and `vector_displacement`, else `pattern`.
  The palette sorts by context first, as it does MaterialX's, and colours nodes by it. Sdr's
  parser gives every `.usda` node the context `usda`, and from OpenUSD 26.11 writes it over a
  `context` in `sdrMetadata` too, so it goes in `sdrMetadata` under a key of usdcc's own, which
  `shaderContextOf()` reads.
- **`label`:** Blender's name, where `shaderDisplayName()` wouldn't produce it: `mix_closure`
  is "Mix Shader", `add_closure` "Add Shader", `rgb_ramp` "Color Ramp", `hsv`
  "Hue/Saturation/Value", `rgb_to_bw` "RGB to BW", `color` "RGB", `uvmap` "UV Map".

## 4. In usdcc

### 4.1 Registering

- **`enableCycles()`** in `shader_node_catalog.cpp`, called beside `enableMoonray()` in
  `configurePluginUsd()`. When `PlugRegistry` has the `hdCycles` plugin and its resource folder
  has `cycles_shaders.usda`, it:
  1. opens the file as an `SdfLayer` and lists each Shader prim's `info:id`;
  2. registers each one with `SdrRegistry::AddDiscoveryResult()`: discovery type `usda`, shading
     system `cycles`, URI the file, subIdentifier the prim name (required, MATERIAL_EDITOR.md §3.4);
  3. parses them all inside a `TfDiagnosticTrap` that drops the "Invalid prim name 'cycles:"
     warnings;
  4. sets the profile (§4.2) and calls `notifyChanged()`.

  It's the C++ form of V-Ray's `shaders.register()`. If V-Ray later wants it, it can become a shared
  `registerGeneratedDefinitions(file, system)`. Without the pack or the file, nothing happens apart
  from one info line in the log.
- **When:** `configurePluginUsd()` calls `enableCycles()` and `enableMoonray()` after the plugin
  scan, which registers a downloaded pack's plugins. Before it, as `enableMoonray()` once was, a
  pack's parser isn't registered yet: its nodes are in the palette, but without a profile a
  Material offers none of its terminals.
- **Which renderer reads them:** hdCycles lists no shading systems (it doesn't override
  `GetShaderSourceTypes()`), and only `cycles` as a material context. Neither matters: the
  palette and the Shader Nodes dialog call `tree()` without a filter, so every system's nodes
  show whatever the renderer, and the preview's "can't draw this material" check goes by the
  context, which `cycles` is. Nothing needed changing.

### 4.2 The profile

`cyclesRendererProfile()`, built in like Arnold's and MoonRay's:

- system `cycles`, display name "Cycles", terminal prefix `cycles`;
- default surface node `cycles:principled_bsdf`; terminals `surface`, `displacement`, `volume`;
- hidden nodes: `cycles:background_shader` (world), `cycles:ies_light` (lights),
  `cycles:aov_output`, and `cycles:mix`, the old MixRGB, which `mix_color`, `mix_float` and
  `mix_vector` replace in Blender.

### 4.3 Connections that Cycles converts

`typesMatch()` (`shade_connections.cpp`) lets a connection through only when both ends have the
same value type. `color3f`, `vector3f`, `point3f` and `normal3f` are all `GfVec3f`, so those
already connect. A float can't drive a colour, though, and in Cycles that's everyday work (a
noise's `fac` into a mix factor, a colour into a float). Cycles adds its own conversion nodes.

- A new profile field, `convertsTypes`. When both ends' nodes belong to a system whose profile
  sets it, any of `bool`, `int`, `float`, `float2` and the `GfVec3f` types connect to each other.
  A closure (`token`) connects only to a closure.
- `connectionPossible()` and `whyNotSource()` both ask through one function, so the graph
  and the "Connect from..." paths agree. `register_renderer_profile()` gets the argument too.
- USD itself doesn't care: a connection between different types is valid. Only usdcc's editor
  refuses it today.

### 4.4 Previewing a selected node (MATERIAL_EDITOR.md §7.6)

A Cycles branch next to the MaterialX and glslfx ones: a closure output goes straight to
`outputs:cycles:surface`. Anything else drives the `color` input of a hidden `cycles:emission`,
whose `Emission` output goes to the terminal. Cycles converts a float to grey on its own, so there
are no converter nodes, unlike MaterialX.

## 5. Tests and checks

- **The pack's build** (the hook) fails with fewer than 80 nodes or without `principled_bsdf`, or
  where a closure output's name and UI name differ by more than case (§2).
- **The pack's check** (`deps/usd-plugins/cycles.json`) renders `test_data/cycles/nodes.usda` as well
  as `check.usda`: a sphere whose material is all `cycles:` nodes (a noise scaled by a math node
  mixes a red emission with a Principled BSDF on a red checker). Mean brightness can't tell this
  from the off-white fallback (§2), so `tools/ci/check_usd_plugin.py` has a colour test,
  `"min_red_over_green"`: 2.0 here.
- **`tests/cycles_shaders_test.py`** (ctest `usdcc_cycles_shaders`): the generator on
  `test_data/cycles/cycles_nodes.json`, eleven of the real nodes' JSON (names, closure outputs,
  enums, assets, default links, contexts, labels, values, a closure that would break). Two drift
  checks: `test_data/cycles/cycles_shaders.usda` is exactly what the tool writes for that JSON, and
  every input and output `nodes.usda` sets is in it, with its type.
- **`usdcc_tests`** on that `.usda` (no pack needed): `shader_catalog_cycles_nodes` (registration,
  twice, a missing file, the profile, groups, contexts, hidden nodes, no two names alike),
  `shade_connections_cycles_converts` (the type rule, and through `whyNotSource()`), and
  `shading_preview_shows_a_cycles_output` (a float through an emission, a closure straight on, and
  back).
- **In the app**, with the pack installed (macOS first, Metal or CPU): build the `nodes.usda`
  material in the editor from scratch, set the viewport to Cycles, compare with the check's render.

## 6. Phases

| Phase | Work | Done when |
|---|---|---|
| **1. Generator** | `cycles_nodes_json.cpp` and `tools/cycles_shaders.py`, the hook and patch changes, the file in the pack, `nodes.usda` and the colour check | CI builds the pack on Windows x64, Linux x64 and macOS arm64, each with the same `cycles_shaders.usda`, and both renders pass |
| **2. Registration and profile** | `enableCycles()`, `cyclesRendererProfile()`, the palette's delegate filter for Cycles, unit tests with the fixture | With the pack, the palette shows Cycles' groups while Cycles is the viewport's renderer. A material built in the editor renders like `nodes.usda` |
| **3. Editor** | `convertsTypes` in the profile, the connection rule, Python's argument; the node preview's Cycles branch | A noise's `fac` connects to a colour input; selecting a texture node previews it in Cycles |
| **4. Docs and release** | MATERIAL_EDITOR.md §3.3/§3.4/§5, USD_PLUGINS.md's Cycles notes, CHANGELOG; a new pack version published | A release finds the new pack and shows the nodes; an older pack without the file gives no nodes and no errors |

Phase 1 is the only one that needs the pack build. Phases 2 and 3 can start on the test
fixture in parallel with it. All four were done together (§8); CHANGELOG.md is written when a
release is made, so phase 4 left it alone.

## 7. Open questions

1. **Texture mapping:** leave out `tex_mapping.*` (planned), or expose its values under
   their UI names, which hdCycles would set but nothing could connect?
2. **Ramps and curves** (`rgb_ramp`, `rgb_curves`, `vector_curves`, `float_curve`): their points
   are arrays, which the parameters show as plain lists. Is that enough at first?
3. **Colour space** on `image_texture` is a free string. Should its options come from the
   OCIO config usdcc uses ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md))?
4. **New Material:** `RendererProfile::defaultSurfaceNode` is stored, but nothing in usdcc's C++
   read it then. `defaultSurfaceIdentifier()` reads it since (`shader_node_catalog.cpp`).
   Per-renderer "New Material" is still MATERIAL_EDITOR.md phase 6 for every
   renderer, so Cycles gets it when the others do.
5. **Storm and Cycles in one material:** a material with only a `cycles` network is plain in
   Storm. Should the editor offer to add a UsdPreviewSurface fallback on the universal terminal?
6. **Later:** an Sdr discovery and parser plugin patched into hdCycles itself would give every
   USD application Cycles' nodes, with no file. That's more patch to maintain, and Sdr would load
   hdCycles at discovery. Worth it only if the generated file falls short.

## 8. Results (2026-11-30, macOS arm64)

- **The pack builds with it.** `python tools/build_usd_plugin.py cycles` against the local OpenUSD
  (`~/deps/usd-onetbb`, 26.08), about 10 minutes from scratch: `usdcc_cycles_nodes` finds 164
  shader node types, and 98 go into `cycles_shaders.usda`. None is ungrouped. Left out: the
  eleven `tex_mapping.*` sockets on each of the 12 texture nodes that have them, nothing else.
  The pack has 302 files, one more than before.
- **Sdr reads all 98** (registered as `enableCycles()` does, through Python's `pxr.Sdr`): none
  invalid, no warning left once the "Invalid prim name" ones are dropped.
- **Renders.** `test_data/cycles/nodes.usda` renders red with hdCycles from the new pack: red is
  2.76 times green, mean 0.345. With its terminal pointed at an output that isn't there, hdCycles
  says "Could not get a material network" and draws its default, at 1.00 times green. The check
  wants 2.0. `check.usda` still renders (mean 0.519).
- **The pack's check script itself didn't run its renders here.** A local OpenUSD build has its
  install folder compiled in, so a copy of it finds its plugins in the original folder, which has
  no Cycles: "OpenUSD finds the plugin hdCycles" fails before any render. The renders above were
  made with the same calls (`UsdAppUtils.FrameRecorder`, 320 wide) on the copy, with
  `PXR_PLUGINPATH_NAME` set to its plugin folder. CI checks against the relocatable published
  asset, where this doesn't happen.
- **In the app**, started with the pack's plugin folder on `PXR_PLUGINPATH_NAME` and a test
  profile: `usdcc.shading.catalog()` has 94 Cycles nodes (98 less the 4 the profile hides): Surface
  > Shader 18, Volume > Volume 4, Displacement > Vector 2, and under Pattern: Input 21, Converter 20,
  Texture 12, Vector 9, Color 7, Volume 1 (Volume Info). Building a material by hand in the editor
  and rendering it in the viewport wasn't done.
- **Tests:** `tests/cycles_shaders_test.py` (15), and in `usdcc_tests`
  `shader_catalog_cycles_nodes`, `shade_connections_cycles_converts` and
  `shading_preview_shows_a_cycles_output`.
- **Not done:** Windows and Linux packs, CI, and publishing a new pack version, which is what
  gets the nodes to users (phase 4's last step).
