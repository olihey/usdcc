# Primvar Visualizers

Status: **every phase is built** (§6): the registry and matching (§2, §3), the built-in
visualizers (§4), the viewport (§5), and visualizers from plugins, in C++ with an example that
draws the normals of basis curves (§8) and in Python with one that draws numbers as spikes (§9).

A visualizer draws one primvar of one kind of prim in the viewport as lines. Which visualizers
a primvar offers depends on the prim's type, the primvar's name or role, and its
interpolation: normals on a Mesh are lines from its points, face corners or face centres; the
same normals on BasisCurves are drawn at the curve vertices by the example plugin (§8). It is the "vector lines" that [PRIMVAR_VIEWER.md](PRIMVAR_VIEWER.md) §11 left for
later, made general.

It sits beside two things the Primvar Viewer built, and is neither:

- **Color By** ([PRIMVAR_VIEWER.md](PRIMVAR_VIEWER.md) §17) colours every prim of the stage by
  a value type, through a Hydra scene index filter.
- **Viewport overlays** (§16 there) draw lines for every frame, but know nothing of primvars.

Colour stays with Color By. A visualizer draws what a colour can't: a direction, an offset, a
size.

## 1. Decisions

Settled with the plan, on 2026-12-13:

| Question | Decision |
|---|---|
| Primvars only, or schema attributes too? | Both. `normals`, `velocities`, `accelerations` and `widths` of a PointBased prim are drawn as their primvars are |
| Which prims? | The selected ones and those under them. An option draws every prim that has it |
| Behind the scene? | Hidden where the scene is in front, with X-ray as an option |
| Per viewport, or per stage? | Per viewport, as Color By is |
| How long is a line? | One length, in scene units, the same for every prim, that the user changes. The first is 1.5% of the selection's bounds |
| Python visualizers? | Phase 4 |

**No scene index.** The lines are drawn by the viewport's own GL pass after Hydra has rendered,
as gizmos and overlays are. They never go through the HVT scene index chain
([HYDRA_VIEWPORT_TOOLBOX.md](../in-progress/HYDRA_VIEWPORT_TOOLBOX.md)), so viewports of one stage keep
sharing one render index with visualizations on, unlike Color By. Hiding them behind the scene
only needs the depth Hydra's frame already left in the viewport's framebuffer.

## 2. Subjects

A **subject** is one thing on a prim that can be drawn (`visualizerSubjects()` in
`usdcc/usd/primvar_visualizers.h`):

| Source | What | Interpolation |
|---|---|---|
| Primvar | Every `primvars:*` with a value on the prim itself | As authored |
| Attribute | `normals`, `velocities`, `accelerations` and `widths` of a PointBased prim, where authored and no primvar of that name hides it (`primvars:normals` wins over `normals`, as Hydra has it) | Their `interpolation` metadata, as `GetNormalsInterpolation()` and `GetWidthsInterpolation()` read it; vertex without it |
| Computed | `faceNormals` on every Mesh: a normal for each face from its points | uniform |

Inherited constant primvars aren't subjects: they have nothing of the prim to be drawn on.

## 3. Matching

A visualizer (`PrimvarVisualizer`) says what it is for, as data the menus read without
running it:

| Field | Meaning |
|---|---|
| `primTypes` | `TfType`s; each matches its schema and every schema derived from it. Empty: any prim |
| `names`, `roles` | Subject names and value roles (`Normal`, `Vector`); one of either is enough. Both empty: any |
| `types` | Value types, compared as their scalar's C++ type: `normal3f`, `vector3f` and `float3` are one |
| `interpolations` | The ones it can place. Empty: any |
| `sources` | Primvar, Attribute, Computed. Empty: a primvar or an attribute, never a computed subject |
| `alsoReads` | Other primvars or attributes `build` needs beside the subject, read into `VisualizerInput::also` where the prim has them: Tangent Frames reads `normals` and `bitangents` |
| `applies(prim, subject)` | A last check in code, on the main thread |
| `build(input, output)` | The lines for one prim, on a worker: it must only read its input |

**Which one comes first.** `PrimvarVisualizers::matching()` returns every visualizer that
can draw a subject, the closest first: the deepest matching prim type, then a name match over a
role match, then the order they were added in. A studio's visualizer for its own Mesh-derived
schema comes before the built-in one for Mesh, and one for any PointBased prim after it.

**Built in:**

| Id | Label | For |
|---|---|---|
| `usdcc.normals` | Normals as Lines | A Mesh's `normals` or any normal-role subject of three numbers, any interpolation |
| `usdcc.faceNormals` | Face Normals as Lines | A Mesh's computed `faceNormals` |
| `usdcc.vectors` | Vectors as Arrows | A PointBased prim's `velocities`, `accelerations` or any vector-role subject of three numbers; vertex, varying or constant |
| `usdcc.restOffsets` | Rest Offsets as Lines | A PointBased prim's `rest`, `Pref` or `pref`, one for each point |
| `usdcc.tangentFrames` | Tangent Frames | A Mesh's `tangents` or `tangent`, any interpolation |
| `usdcc.widths` | Widths as Crosses | A PointBased prim's `widths`; vertex, varying or constant |

## 4. The built-in visualizers

**Normals** (`buildNormalLines()`):

- **Where each line starts**, by interpolation: vertex and varying at each point; faceVarying at
  each face corner, 15% of the way towards its face's centre so the corners of one point stay
  apart; uniform at each face's centre; constant at each face's centre, all one direction.
- **Indexed** normals are read flattened (`UsdGeomPrimvar::ComputeFlattened()`). Indices outside
  their values leave nothing to draw for that prim, and the HUD counts it as not drawn.
- **Length**: the visualization's, in world units, whatever the normal's own length. **Scale
  by Value** makes each line its vector times the length instead, so unnormalized normals show.
- **Space**: points by the prim's local-to-world matrix, directions by its inverse transpose, so
  a non-uniform scale tilts them as it tilts the surface.
- **Mark Flipped Normals** (on by default): a normal that points against its own face's normal
  is drawn red and counted. A point's own normal is the sum of its faces', each as long as twice
  the face's area.
- **Face normals** are each face's fan of cross products about its centre, flipped for
  `orientation = leftHanded`, so they point where a renderer takes the front to be.
- **What can't be drawn says why**, a sentence each: a count that isn't the interpolation's
  ("5 normals for 6 face corners."), an element size other than 1, values that aren't three
  numbers, an interpolation it can't place.

**The others** place their values as normals are, and say why in the same way when they can't:

- **Vectors as Arrows** (`buildVectorArrows()`): a line from each point along its velocity or
  acceleration with a head at its end, three lines an arrow. Directions go by the local-to-world
  matrix itself, not its inverse transpose. With Scale by Value and a length of one frame's time
  (1/24 at 24 frames a second), each arrow ends where its point would be a frame later.
- **Rest Offsets as Lines** (`buildRestOffsets()`): a line from each point's rest position to
  where it is now, for a point that moved. The length doesn't apply.
- **Tangent Frames** (`buildTangentFrames()`): the tangent in red, and where the mesh has as
  many normals and bitangents as tangents, the normal in blue and the bitangent in green. A
  mesh without bitangents gets the normal crossed with the tangent.
- **Widths as Crosses** (`buildWidthCrosses()`): three lines along the prim's own axes through
  each point, each as long as its width.

Plugins build theirs from the same pieces (§8): `planVisualizerLines()` for the budget,
`addVisualizerLine()` for a line of the length the options say, `addVisualizerArrowhead()`, and
`visualizerVectors()` to read any three-number type.

## 5. In the viewport

- **State**: `PrimvarVisualizations` on each viewport (`HydraViewportWindow::setPrimvarVisualizations()`,
  `ViewportViewPanel::setPrimvarVisualizations()`): a list of subject, visualizer and options,
  and whether every prim is drawn. Several at once: normals and face normals together.
- **Building** (`ViewportVisualizers`, `usdcc/usd/viewport_visualizers.h`): a change of the
  stage, the time, the selection or the visualizations asks for new lines 30 ms later, so a
  burst asks once. The prims' subjects and data are read on the main thread as owned arrays,
  the lines built on a worker (`core::runOnWorker()`), and only the latest request's answer is
  kept. Until it's back, the last lines are drawn. Edits come from the panel's change
  notices (`refreshPrimvarVisualizations()`).
- **Which prims**: the selected ones and every geometry prim under them, instance proxies
  included, or every geometry prim of the stage; at most `kMaxPrims` (1,000).
- **The budget**: at most `kMaxLines` (250,000) lines in a viewport, shared between every prim
  of every visualization. Past a prim's share every n-th element is drawn, and the HUD says
  "1 in n".
- **Drawn** with the overlay renderer after the overlays, one batch for each visualization, at
  the light gizmos' line width: depth-tested against Hydra's frame, or over everything with
  X-ray.
- **The options menu, Visualize**: what the selected prims can draw, a "subject: visualizer"
  entry for each pair their types have, checkable; then Length..., Scale by Value, X-ray, Mark
  Flipped Normals (for all of them at once), Every Prim, Not Only the Selected, and Clear. A
  visualization added takes the options of those already shown; the first gets 1.5% of the
  diagonal of the bounds of the prims it's drawn on.
- **The Primvars panel**: a row's menu has Show in Viewports, with the visualizers the selected
  prims' types have for that primvar, and Stop Showing in Viewports. Every viewport on the stage
  takes it.
- **The HUD**: under Color By's legend, or on a plate of its own titled "Visualized", a row for
  each visualization in its lines' colour: "normals · Normals as Lines · 4,812 lines (1 in 2) ·
  3 flipped", or "nothing selected has it", or why nothing was drawn.
- **Sessions and Duplicate** keep them (`"visualize"`: `shown`, each with `subject`,
  `visualizer`, `length` and the switches that aren't their defaults, and `allPrims`).

## 6. Phases

| Phase | Contents | State |
|---|---|---|
| 1. Registry | `primvar_visualizers.h`: subjects, the registry, matching and ranking, the input reader | Built |
| 2. Mesh normals end to end | The two normals visualizers, the worker and budget, depth-tested drawing, Visualize, Show in Viewports, sessions, HUD | Built |
| 3. More built-ins | Tangent frames (tangent red, bitangent green, normal blue), velocities and accelerations as arrows, rest offsets (`rest`, `Pref` to `points`), point widths (§4). Curve normals are the example plugin's (§8) | Built |
| 4. Plugins and Python | `Host::addPrimvarVisualizer()` and the curve normals example (§8); `usdcc.primvars.register_visualizer()`, run on the main thread when its input changes (never per frame or on Hydra's threads), `Viewport.primvar_visualizations()` and `set_primvar_visualizations()`, and the spikes example (§9) | Built |
| Later | A PointInstancer's orientations and scales as frames; skin weights per joint (a colorizer, §17 of the viewer); a vertex buffer kept between frames instead of the lines handed to the overlay renderer each frame | |

## 7. Checked

`primvar_visualizer_subjects`, `primvar_visualizer_matching`, `primvar_visualizer_normal_lines`,
`primvar_visualizer_default_length`, `primvar_visualizer_more_lines` (`tests/primvar_visualizers_test.cpp`),
`curve_normals_example_matching`, `curve_normals_example_lines` (`tests/curve_normals_example_test.cpp`),
`plugin_example` (`tests/plugin_extensions_test.cpp`: the spikes example loads, is offered for a
float vertex primvar of a mesh and not for an int, and builds its lines through Python),
`viewport_visualizers_prims`, `viewport_visualizers_toggled`, `viewport_visualizers_lines`
(`tests/viewport_visualizers_test.cpp`) and `viewport_visualize` (`tests/primvars_panel_test.cpp`:
the menu, Show in Viewports, the HUD, X-ray, sessions, Duplicate, Clear).

**Not tried yet:** the lines in the app on Storm and Embree, a mesh of a million faces against
the budget, native instances and point instancers, time samples while playing.

## 8. Writing one in C++

[src/plugins/curve_normals_example](../../src/plugins/curve_normals_example) is a plugin that adds
one visualizer, Curve Normals as Lines, and is the place to start. Its
[README](../../src/plugins/curve_normals_example/README.md) walks through it. In short:

1. **Say what it's for**, as data: a `PrimvarVisualizer` with an id, a label, the prim types,
   names or roles, value types and interpolations it can draw (§3). The menus read these
   without running any of it, so a viewport only offers it where it fits.
2. **Build the lines** in `build(input, output)`. It runs on a worker, so it reads only its
   `VisualizerInput`: the subject's values flattened, the points, the topology, the transforms
   and the options. `planVisualizerLines()` keeps to the budget, `addVisualizerLine()` takes a
   line into world space at the length the options give, and `output.problem` says in a
   sentence why nothing was drawn.
3. **Register it** in `usdcc_plugin_activate()` with `host.addPrimvarVisualizer()`, and remove
   it in `usdcc_plugin_deactivate()` with `PrimvarVisualizers::instance().remove(id)`.

Keeping the visualizer out of `plugin.cpp` lets the tests build it without loading the plugin,
as `tests/curve_normals_example_test.cpp` does.

## 9. Writing one in Python

[src/plugins/primvar_spikes_example](../../src/plugins/primvar_spikes_example) draws a number on
each point of a mesh as a spike along the point's normal, and is the place to start:

```python
import usdcc.primvars

def build(given):                         # a usdcc.primvars.VisualizerInput
    values, points = given.values(), given.points()
    if len(values) != len(points):
        return f"{len(values)} values for {len(points)} points."   # why nothing was drawn
    stride = given.stride(len(points))    # keep to the line budget
    anchors = points[::stride]
    directions = [(0, value, 0) for value in values[::stride]]
    return given.lines(anchors, directions, scaled=True)            # world space

def activate(plugin):
    usdcc.primvars.register_visualizer(plugin.id + ".up", "Values Upwards", build,
                                       prim_types=["Mesh"], types=["float"], interpolations=["vertex"])
```

- **What it can draw** is data, as in C++ (§3): `prim_types` are schema names ("Mesh",
  "BasisCurves", "PointBased"), `names` or `roles` ("Normal", "Vector", "Point", "Color"),
  `types` ("float3" stands for "normal3f" and the arrays too), `interpolations`, `sources`
  ("primvar", "attribute", "computed"), and `applies(prim, subject)` for the rest.
- **`build(input)` runs on the main thread**, once for each prim each time the lines are rebuilt
  (a change of the stage, the time, the selection or the visualization), never for each frame,
  and not on a worker as C++ ones are: Python can't run beside the app's other threads without
  the GIL. It may read the stage. Its `VisualizerInput` has the `prim`, the `subject` (a
  `VisualizerSubject`: name, source, type, interpolation, element size), the `time`, `length`,
  `scale_by_value` and `max_lines`, and `values()`, `points()`, `local_to_world()`,
  `stride(elements)` and `lines(anchors, directions, normals=False, scaled=None)`, which does
  what `addVisualizerLine()` does.
- **It returns** the lines in world space: (start, end) pairs, a numpy array of shape (n, 2, 3),
  or a `Lines` with colours too (one for all, or one for each line) and how many elements it
  could have drawn; a str saying why it drew nothing; or None. An exception is logged, and the
  HUD says the Python code failed.
- **Viewports from scripts**: `Viewport.primvar_visualizations()` and
  `set_primvar_visualizations([{"subject": "normals", "visualizer": "usdcc.normals"}])`, with
  `length` (0 or left out picks one), `scale_by_value`, `xray` and `mark_flipped` in each, and
  `all_prims`. `usdcc.primvars.visualizers()` lists the ids.

A plugin's visualizer goes when the plugin reloads, and all of Python's when Python stops.
