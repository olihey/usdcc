# Primvar Visualizers

Status: **phases 1 and 2 are built** (the registry and matching: §2 and §3; normals on a Mesh
drawn in the viewport: §4 and §5). Phases 3 and 4 are §6.

A visualizer draws one primvar of one kind of prim in the viewport as lines. Which visualizers
a primvar offers depends on the prim's type, the primvar's name or role, and its
interpolation: normals on a Mesh are lines from its points, face corners or face centres; the
same normals on BasisCurves, once a visualizer for them is added, would be drawn at the curve
vertices. It is the "vector lines" that [PRIMVAR_VIEWER.md](PRIMVAR_VIEWER.md) §11 left for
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
| Primvars only, or schema attributes too? | Both. `normals`, `velocities` and `accelerations` of a PointBased prim are drawn as their primvars are |
| Which prims? | The selected ones and those under them. An option draws every prim that has it |
| Behind the scene? | Hidden where the scene is in front, with X-ray as an option |
| Per viewport, or per stage? | Per viewport, as Color By is |
| How long is a line? | One length, in scene units, the same for every prim, that the user changes. The first is 1.5% of the selection's bounds |
| Python visualizers? | Phase 4 |

**No scene index.** The lines are drawn by the viewport's own GL pass after Hydra has rendered,
as gizmos and overlays are. They never go through the HVT scene index chain
([HYDRA_VIEWPORT_TOOLBOX.md](HYDRA_VIEWPORT_TOOLBOX.md)), so viewports of one stage keep
sharing one render index with visualizations on, unlike Color By. Hiding them behind the scene
only needs the depth Hydra's frame already left in the viewport's framebuffer.

## 2. Subjects

A **subject** is one thing on a prim that can be drawn (`visualizerSubjects()` in
`usdcc/usd/primvar_visualizers.h`):

| Source | What | Interpolation |
|---|---|---|
| Primvar | Every `primvars:*` with a value on the prim itself | As authored |
| Attribute | `normals`, `velocities`, `accelerations` of a PointBased prim, where authored and no primvar of that name hides it (`primvars:normals` wins over `normals`, as Hydra has it) | `normals`: `GetNormalsInterpolation()`; the others vertex |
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

## 4. Normals

`buildNormalLines()`:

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
| 3. More built-ins | Tangent frames (tangent red, bitangent green, normal blue), velocities and accelerations as arrows (a length per time code), rest offsets (`rest`, `Pref` to `points`), curve normals, point widths | |
| 4. Plugins and Python | `Host::addPrimvarVisualizer()`; `usdcc.primvars.register_visualizer()` whose `build` returns numpy arrays, run on the main thread when its input changes (never per frame or on Hydra's threads); `Viewport.primvar_visualizations()` and `set_primvar_visualizations()`; an example beside the histogram's | |
| Later | A PointInstancer's orientations and scales as frames; skin weights per joint (a colorizer, §17 of the viewer); a vertex buffer kept between frames instead of the lines handed to the overlay renderer each frame | |

## 7. Checked

`primvar_visualizer_subjects`, `primvar_visualizer_matching`, `primvar_visualizer_normal_lines`,
`primvar_visualizer_default_length` (`tests/primvar_visualizers_test.cpp`),
`viewport_visualizers_prims`, `viewport_visualizers_toggled`, `viewport_visualizers_lines`
(`tests/viewport_visualizers_test.cpp`) and `viewport_visualize` (`tests/primvars_panel_test.cpp`:
the menu, Show in Viewports, the HUD, X-ray, sessions, Duplicate, Clear).

**Not tried yet:** the lines in the app on Storm and Embree, a mesh of a million faces against
the budget, native instances and point instancers, time samples while playing.
