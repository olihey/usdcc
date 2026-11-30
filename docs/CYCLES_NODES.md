# Cycles Nodes in the Material Editor (plan)

Cycles' own shader nodes (`principled_bsdf`, `image_texture`, `math`, `mix_closure`, ...) in the
Material Editor's palette, with their inputs in the parameters and their connections in the graph,
so that a material built there renders with Cycles. This is the Cycles part of
[MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) phase 6. The Cycles pack is in [USD_PLUGINS.md](USD_PLUGINS.md) §3.

**Status:** planned 2026-11-30. Nothing is built. Cycles' source was read at the pack's pin,
`blender/cycles` `3eb35f8` (`src/hydra/material.cpp`, `src/hydra/node_util.cpp`,
`src/graph/node_type.*`, `src/scene/shader_nodes.cpp`, `src/scene/shader_graph.cpp`). usdcc's
code was read on master at `b41f4da`. "Checked" means read in one of those. Nothing has been run.

**Not in scope:** standalone Cycles and its XML scenes, OSL nodes (the pack is built without OSL),
world and light shaders, and a ramp or curve widget.

## 1. Decisions

| Question | Decision |
|---|---|
| Where do the definitions come from? | A small C++ generator, built and run with the Cycles pack, reads `ccl::NodeType` and writes `cycles_shaders.usda` into the pack (§3). The definitions then always match the hdCycles they ship with |
| Who registers them? | usdcc, in C++: `enableCycles()` beside `enableMoonray()`, when it finds the hdCycles plugin and the file (§4.1) |
| Identifier | `cycles:<node type>`, e.g. `cycles:principled_bsdf`. hdCycles takes `cycles:` and `cycles_` (checked) |
| Material terminals | `outputs:cycles:surface`, `:displacement`, `:volume` (checked: hdCycles prefers the `cycles` network and falls back to the universal one) |
| Property names | Inputs and plain outputs by the socket's `name`; closure outputs by its UI name (§2) |
| Groups and labels | Written into the file by the generator, from a table that follows Blender's Add menu, so the profile needs no group table (§3.3) |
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

- **Source** in this repository, `deps/usd-plugins/cycles/cycles_sdr_defs.cpp`, about 300
  lines. The pack hook (`deps/usd-plugins/cycles.py`) adds it to Cycles' CMake build as an
  executable, through `cycles-usdcc.patch` or a `CMAKE_PROJECT_INCLUDE`, whichever is smaller.
  It links what hdCycles links (`cycles_scene`, `cycles_graph`, `cycles_util`, ...).
- **Static registration:** each node type is registered by a static bool from `NODE_DEFINE`
  (`NodeType::register_on_init`). A static library's object file that nothing references is
  dropped, and its types with it, so the tool references a symbol from `shader_nodes.cpp`, such as
  `PrincipledBsdfNode::get_node_type()`. It then checks the count (§5).
- **Run** by the hook after the install step. It writes
  `<install>/hdCycles/resources/cycles_shaders.usda`, next to the kernel sources the Metal build
  already ships there. It's a native build on each of the pack's three platforms, so no
  cross-compiling. The file should be identical on all three, and the check compares it.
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
  `convert_*` and `mix_closure_weight`, which a graph makes for itself. About 95 nodes at the pin.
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

- **`role`:** Shader, Input, Texture, Color, Vector, Converter, Volume, Displacement. A node
  missing from the table goes to "Other", and the check lists it, so a Cycles update shows what's
  new.
- **`label`:** Blender's name, where `shaderDisplayName()` wouldn't produce it: `mix_closure`
  is "Mix Shader", `add_closure` "Add Shader", `rgb_ramp` "Color Ramp", `hsv`
  "Hue/Saturation/Value", `rgb_to_bw` "RGB to BW", `color` "RGB", `uvmap` "UV Map".

## 4. In usdcc

### 4.1 Registering

- **`enableCycles()`** in `shader_node_catalog.cpp`, called beside `enableMoonray()` in
  `usd_environment.cpp`. When `PlugRegistry` has the `hdCycles` plugin and its resource folder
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
- **Which renderer reads them:** `renderDelegateShading()` asks the delegate.
  hdCycles doesn't override `GetShaderSourceTypes()`, so it lists no shading systems. Its
  `GetMaterialRenderContexts()` lists only `cycles`, although it reads the universal network too
  (checked). Phase 2 has to check what the palette does with that when Cycles is the
  viewport's renderer. If it hides the Cycles nodes, the profile names its render delegate
  (`HdCyclesPlugin`).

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

- **The pack's check** (`deps/usd-plugins/cycles.json`):
  - The file exists and holds at least 90 nodes, among them `principled_bsdf` (with
    `base_color` as `color3f`, default 0.8), `math` (`math_type`, a token whose options include
    `add`) and `image_texture` (`filename` as `asset`). The generator prints nodes it couldn't
    group and sockets it left out, and the build log keeps that list.
  - A second render, `test_data/cycles/nodes.usda`: a sphere whose material is all `cycles:`
    nodes (checker texture → mix shader of a red emission and a Principled BSDF → terminal).
    Mean brightness can't tell this apart from the off-white fallback (§2), so the check needs
    a colour test: a `min_ratio` of red to green (or something like it) in
    `tools/ci/check_usd_plugin.py`.
  - A test that every `inputs:`/`outputs:` in `nodes.usda` exists in the generated file, so the
    scene and the generator can't drift apart.
- **usdcc's tests** (no pack needed): a small hand-written `test_data/cycles/cycles_shaders.usda`
  in the generator's format. `enableCycles()` from a given path registers its nodes. The
  catalog groups them by `role` and hides the profile's nodes. `convertsTypes` lets float→color
  through for Cycles and nothing else. The node preview builds the emission wrapper.
- **In the app**, with the pack installed (macOS first, Metal or CPU): build the `nodes.usda`
  material in the editor from scratch, set the viewport to Cycles, compare with the check's render.

## 6. Phases

| Phase | Work | Done when |
|---|---|---|
| **1. Generator** | `cycles_sdr_defs.cpp`, the hook and patch changes, the file in the pack, `nodes.usda` and the colour check | CI builds the pack on Windows x64, Linux x64 and macOS arm64, each with the same `cycles_shaders.usda`, and both renders pass |
| **2. Registration and profile** | `enableCycles()`, `cyclesRendererProfile()`, the palette's delegate filter for Cycles, unit tests with the fixture | With the pack, the palette shows Cycles' groups while Cycles is the viewport's renderer. A material built in the editor renders like `nodes.usda` |
| **3. Editor** | `convertsTypes` in the profile, the connection rule, Python's argument; the node preview's Cycles branch | A noise's `fac` connects to a colour input; selecting a texture node previews it in Cycles |
| **4. Docs and release** | MATERIAL_EDITOR.md §3.3/§3.4/§5, USD_PLUGINS.md's Cycles notes, CHANGELOG; a new pack version published | A release finds the new pack and shows the nodes; an older pack without the file gives no nodes and no errors |

Phase 1 is the only one that needs the pack build. Phases 2 and 3 can start on the hand-written
fixture in parallel with it.

## 7. Open questions

1. **Texture mapping:** leave out `tex_mapping.*` (planned), or expose its values under
   their UI names, which hdCycles would set but nothing could connect?
2. **Ramps and curves** (`rgb_ramp`, `rgb_curves`, `vector_curves`, `float_curve`): their points
   are arrays, which the parameters show as plain lists. Is that enough at first?
3. **Colour space** on `image_texture` is a free string. Should its options come from the
   OCIO config usdcc uses ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md))?
4. **New Material:** `RendererProfile::defaultSurfaceNode` is stored, but nothing in usdcc's C++
   reads it yet. Per-renderer "New Material" is still MATERIAL_EDITOR.md phase 6 for every
   renderer, so Cycles gets it when the others do.
5. **Storm and Cycles in one material:** a material with only a `cycles` network is plain in
   Storm. Should the editor offer to add a UsdPreviewSurface fallback on the universal terminal?
6. **Later:** an Sdr discovery and parser plugin patched into hdCycles itself would give every
   USD application Cycles' nodes, with no file. That's more patch to maintain, and Sdr would load
   hdCycles at discovery. Worth it only if the generated file falls short.
