# Curve Normals Example

A C++ plugin that adds one primvar visualizer: **Curve Normals as Lines**, which draws the
normals of `BasisCurves` prims in the viewport. The app's own visualizers only draw normals on
meshes, so this one fills a real gap, and it is small enough to read in one sitting.
[docs/done/PRIMVAR_VISUALIZERS.md](../../../docs/done/PRIMVAR_VISUALIZERS.md) explains visualizers in
general, and [docs/PLUGIN_SDK.md](../../../docs/PLUGIN_SDK.md) explains C++ plugins.

## Trying it

Open a stage with basis curves that have `normals` (the schema attribute or
`primvars:normals`), select the curves, and pick **Visualize > normals: Curve Normals as
Lines** in a viewport's options menu. The Primvars panel's **Show in Viewports** offers it too.
Length..., Scale by Value, X-ray and Every Prim in the same menu apply to it as they do to the
built-in visualizers.

## The files

| File | What it does |
|---|---|
| `src/curve_normals.h`, `src/curve_normals.cpp` | The visualizer: what it matches, and `buildCurveNormals()`, which makes its lines |
| `src/plugin.cpp` | The plugin's entry points: register the visualizer when the plugin loads, remove it at quit |
| `CMakeLists.txt` | `usdcc_add_plugin()`, inside the app's build or against a deployed app's SDK |

The visualizer is kept out of `plugin.cpp` so that the tests can build it without loading a
plugin (`tests/curve_normals_example_test.cpp`).

## How it works

**1. Say what it's for.** `curveNormalsVisualizer()` fills in a `PrimvarVisualizer`:

- `primTypes`: `UsdGeomBasisCurves`, and any schema derived from it.
- `names` and `roles`: `normals`, or any primvar whose value role is `Normal`.
- `types`: `float3`, `double3` or `half3` (`normal3f` counts as `float3`).
- `interpolations`: vertex, varying, uniform and constant.

The menus read these fields without running any code, so a viewport offers the visualizer
only on prims and primvars it can draw. Where the fields aren't enough, `applies(prim,
subject)` can turn a prim down.

**2. Build the lines.** `buildCurveNormals(input, output)` runs on a worker thread, so it reads
only `input`, which owns a copy of everything it needs: the normals flattened through their
indices (`input.values`), the points, the curve vertex counts, the transforms and the
viewport's options. It places one line at each point for vertex and varying normals, and one
at the middle point of each curve for uniform and constant ones. Three helpers from
`usdcc/usd/primvar_visualizers.h` do the rest:

- `visualizerVectors()` reads the values whatever their three-number type is.
- `planVisualizerLines()` keeps to the viewport's line budget. On a huge prim it returns a
  stride, and only every n-th normal is drawn.
- `addVisualizerLine()` takes a line into world space. With `VisualizerDirection::Normal` the
  direction goes by the inverse transpose of the prim's transform, as normals must. The line is
  as long as the options say, or the normal's own length times that with Scale by Value.

When nothing can be drawn, `output.problem` says why in a sentence ("4 normals for 6
points."), and the viewport's HUD shows it.

**3. Register it.** `usdcc_plugin_activate()` calls `host.addPrimvarVisualizer()`, which also
lists the visualizer in the Plugin Manager. `usdcc_plugin_deactivate()` removes it by its id.

## Left out on purpose

Varying normals on cubic curves come one per segment end, not one per point. This example
reports their count as a problem instead of placing them. A full version would read the
curves' `type`, `basis` and `wrap` (add them to `alsoReads`, and they arrive in `input.also`)
and work out where each segment ends.
