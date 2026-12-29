# Viewport Selection Style

The Hydra viewport draws what's selected in one of three **selection styles**:

| Style | Looks like |
|---|---|
| **Solid** | The prim filled with the selection color (the look before this feature) |
| **Outline** (the default) | The prim keeps its shading; a line in the selection color runs around its silhouette |
| **Wireframe** | The prim keeps its shading; its edges are drawn on it in the selection color, inside a line around its silhouette |

The style, the selection **color** and the line **width** are Settings > Viewport defaults
that each viewport can override, like the grid and background
([VIEWPORT_GRID.md](VIEWPORT_GRID.md) §3, §4).

§2 was researched in November 2026 against the OpenUSD 0.26.08 this app builds with
(`USD_INSTALL`), using the Hydra 2.0 (scene index) engine path, which is the
default (`USDIMAGINGGL_ENGINE_ENABLE_SCENE_INDEX`).

## 1. The styles

- **Color.** All three styles use the selection color, `#ffa600` (orange) by default. It is
  opaque: Solid always fills fully, and the line styles draw at full strength.
- **Width.** Outline and Wireframe draw their silhouette lines this many pixels wide: 1 to
  8, default 2, scaled with the UI scale and the screen's pixel ratio. Wireframe's edges are
  always 1 pixel. Solid has no lines, so it ignores the width.
- **Solid:** Storm tints the prim in its shaders, in the selection color.
- **Outline**
  - The line is the width wide and runs outside the silhouette, so it doesn't cover the
    prim's edge pixels.
  - Where the selected prim is **visible**, the line is drawn at full strength.
  - Where it is **hidden** behind other geometry, the line is drawn at 35% opacity, so a
    selected prim behind a wall can still be found. See decision 3.
  - The line follows the combined silhouette of everything selected: two selected prims
    that overlap get one outline around both, because it is built from one mask.
- **Wireframe**
  - The edges Storm draws for the selected prims (`DRAW_WIREFRAME`, at the viewport's refine
    level) are drawn in the selection color. Implicit shapes (cube, sphere, cone) get the
    edges of their tessellation.
  - The edges are 1 pixel wide, whatever the width, so a dense mesh seen from afar keeps
    them apart as long as it can.
  - The **contour** is Outline's line, the width wide, around the part of the selection
    that is visible: no faint line where it is hidden.
  - Edges on the far side of the prim, or behind other geometry, are not drawn.
- **Native instances** work in every style: selecting one instance draws only that one.
- **Picking and tools** don't change. Only the drawing of the selection changes.
- **No hover highlight.** A prim under the cursor is not highlighted, in any style. The
  engine's locate color stays unused.
- **No selection in the Material Editor's preview.** The preview viewport (preview mode)
  draws no selection, whatever the style, color or width (`params.highlight` is off there).
  It never creates an overlay engine, and it has no options menu, so it takes no overrides.

## 2. What Hydra offers

- **Storm draws selection inside its shaders.** `HdxSelectionTask` uploads a selection
  buffer, and every Storm shader mixes the selection color into the selected fragments
  (`ApplySelectionColor`, `hdx/shaders/selection.glslfx`), by the color's alpha, after the
  render's `overrideColor` (`ApplyColorOverrides`, `hdSt/shaders/renderPass.glslfx`).
- **Hydra has an outline, but not for Storm.** `HdxColorizeSelectionTask` can draw an
  outline (`enableOutline`, `outlineRadius`) from the primId AOV. The task controller
  creates that task only for renderers other than Storm, though, and in the Hydra 2.0
  path `UsdImagingGLEngine` exposes neither the task nor its outline settings. Only
  `SetSelectionColor()` reaches them.
- **Wireframe is a draw mode for the whole scene.** `UsdImagingGLRenderParams::drawMode`
  and `wireframeColor` apply to every prim the render draws, not to the selection only.
- **A render can be limited to some paths.** `UsdImagingGLEngine::PrepareBatch()` and
  `RenderBatch(paths, params)` draw only the prims under `paths` (the task controller's
  collection).
- **Native instances' geometry isn't under the instance.** In Hydra 2.0 their prototypes are
  propagated to `/UsdNiPropagatedPrototypes/...` (`UsdImagingTokens->niPropagatedPrototypesScope`)
  and drawn by an instancer there, so a collection rooted at the instance holds nothing.
- **A GeomSubset is highlighted through its mesh's faces.** UsdImaging's selection scene index
  marks only gprims (OpenUSD 26.11), so a selected subset marks nothing. A Hydra selection can
  name faces (`HdSelection::AddElements()`), and `HdxSelectionTracker` draws one set with
  `SetSelection()` together with the scene's. So the viewport's frame pass and the overlay's
  engine are given the faces of the selected face subsets (`prim_selection::subsetFaces()`),
  and the overlay's mask draws the subset's mesh, whose other faces stay black. Not for a
  subset in a native instance: its mesh in Hydra is the prototype's, which every instance
  shares.

So both line styles need a pass of our own.

## 3. How it's drawn

**A selection overlay pass** (`SelectionOverlay`, `src/cpp/usd/src/selection_overlay.cpp`,
private to `HydraViewportWindow`). Each viewport using a line style gets a second
`UsdImagingGLEngine`, the **overlay engine**. It renders a mask of the selection into a
framebuffer of its own, and two shader passes of ours turn the mask into lines over the
viewport's frame.

```
renderNow()
  main engine:    Render(pseudo root)                -> viewport FBO (color + depth)
                  (a selection change asks for a frame, scheduleFrame(): drawn at the next
                  update, one for the whole change)
                  highlight off in Outline / Wireframe: no tint
  drawGrid()
  drawSelectionOverlay()
    overlay engine: PrepareBatch + RenderBatch(roots) -> mask FBO (color + depth)
                    unlit, overrideColor black, selection white:
                    selected pixels are white, anything else drawn is black
                    Outline: DRAW_SHADED_FLAT
                    Wireframe: DRAW_WIREFRAME_ON_SURFACE, wireframeColor (0,0,0,0.5):
                    selected edges grey, other edges stay black
    depth copy:     the viewport FBO's depth, blitted into a texture
    shown:          where a renderer other than Storm shows something selected, by its
                    ids, as a texture
    pass 1:         per pixel, the horizontal distance to the nearest "strong" and
                    "weak" mask pixel (-> RG16F)
    pass 2:         the 2D distance from pass 1's rows (an exact distance transform in
                    two passes), and the line from it, blended onto the viewport FBO
  drawGizmo()
```

- **Strong and weak pixels.** A mask pixel is selected when it's white, or grey (a selected
  edge, below 0.75, in Wireframe). It is *visible* when
  its overlay depth is within 0.3% (of the distance from the camera) of the viewport's depth
  there: the same surface drawn by both engines, or a wire lying on it.
  - Outline: strong = selected and visible, weak = selected. The ring is drawn where a
    strong pixel is within the width, or at 35% where only a weak one is, and only outside
    the selection.
  - Wireframe: strong = selected and visible, for the contour, drawn as Outline's ring;
    weak = a selected, visible edge pixel, drawn as it is (1 pixel, not widened). The
    edges lie on the mask's own faces, so the depth test compares surface to surface.
- **A renderer whose surfaces aren't Storm's.** The mask is Storm's, at the viewport's
  complexity. Another renderer can draw the same prim elsewhere: usdcc Line draws a
  subdivision surface smooth whatever the complexity, in front of the coarse one in places
  and behind it in others. By the depth alone, the ring around a ball that nothing hides is
  faint except at the corners of its coarse shape. So a selected mask pixel is
  also visible where the viewport's renderer itself shows something selected there:
  `ViewportHydra::selectedPixels()` reads the renderer's prim, instance and element ids of
  the last frame against Hydra's selection, as `HdxColorizeSelectionTask` does for Solid
  (`selected_pixels.h`), and the overlay samples the result in pass 1. It is worked out
  again when the frame or the selection changes. Not for Storm, whose surfaces are the
  mask's, nor while the viewport's own renderer is off under its layers. What hides a
  selected prim is still told by the depth: a pixel that shows something else is visible
  only if the mask is in front there.
- **The render roots.** `SelectionOverlay::renderRoots()`: the selected paths, plus
  `/UsdNiPropagatedPrototypes` when the selection is, holds or sits inside a native
  instance. Which instances are selected is then told apart by the engine's own selection
  (`SetSelected()`, resolved per instance by Hydra's selection scene index), which is why
  the mask is drawn black with the selection white rather than everything white.
- **The scene.** The render roots limit what Storm draws, not what it holds: it syncs every
  piece of geometry in its render index and uploads it to the GPU, whatever collection a
  render is limited to (`HdDirtyList` gathers prims by render tag and repr, not by the
  collection's paths). So the overlay engine's scene has a filter, `SelectionSceneFilter`
  (`src/cpp/usd/src/selection_scene_filter.h`), that leaves geometry out, by emptying its
  prim type as Hydra's own pruning scene indices do, unless the mask draws it.
  - **What it keeps**, `SelectionOverlay::maskScope()`: the geometry under the selected
    paths, and, for a selection that is, holds or sits inside a native instance, the
    propagated copies of those instances' prototypes only. For an instance in an instance
    that is the outermost one's prototype: Hydra puts the copies of the nested ones under
    it. So under `/UsdNiPropagatedPrototypes` the mask draws fewer prims than before the
    filter, which drew every prototype of the stage there.
  - **What it leaves out of the meshes it keeps:** their normals and face-varying primvars
    (but an opacity). The mask is flat and unlit, and Storm uploads both for every mesh, also
    where it shares the points of equal ones. With all 9,729 meshes of a LEGO model selected
    (206 million triangles, 258 distinct meshes, 2 to 6 sets of texture coordinates) they
    were most of the 16 GB an outline took.
  - **A selection change** gives the filter its scope before `PrepareBatch()`. It tells
    Hydra of the geometry that comes and goes, and walks only the prims under the paths
    that changed, not the stage.
  - **How it gets there.** `UsdImagingGLEngine` takes no scene index from its owner. The
    one way in is `HdSceneIndexPluginRegistry`, which every Storm render index asks, the
    viewports' own too: the filter is registered there once, and goes only to the engine
    `SelectionOverlay::makeEngine()` is making at that moment. Any other render index gets
    its scene back as it is. Should Hydra make the engine without asking, the overlay logs
    a warning once and draws as before, holding the whole stage.
  - **Select All** still holds all of it: the mask draws every prim then.
- **The paths Hydra gets.** Not the selection itself but
  `prim_selection::highlightCover()` of it, for the render roots and for `SetSelected()`,
  the overlay engine's and the main one's alike: the fewest paths Hydra highlights the
  same. A path under another selected one is left out, and a prim whose children are all
  selected stands in for them (an instance for its proxies), unless it draws something of
  its own (geometry, or a model draw mode such as cards). Hydra works each path out on its
  own, and every proxy of thousands of instances took it many minutes (#212); Select All
  now gives it one path. The cover depends on the stage's namespace, so it is worked out
  again when prims are resynced (`HydraViewportWindow::namespaceSerial()`), not on every
  edit. `selection_cover_test.cpp` checks, against Hydra's own selection scene index, that
  the cover highlights the same rprims and instances and that the mask draws the same.
- **Engine.** The overlay engine is always Storm, whatever renderer the viewport uses. It
  is created the first time a line style draws a selection, kept while the selection is
  empty (so selecting again doesn't repopulate), and freed when the style goes back to
  Solid, with the main engine, or in preview mode. A new stage gives it a new engine
  (Hydra populates from one stage only). The selection is set after `PrepareBatch()`: one
  set before the engine has populated is lost.
- **What it costs.**
  - The overlay engine populates its own scene index and render index from the stage.
    The scene index reads the stage lazily, and Storm syncs, and builds GPU buffers for,
    the geometry the scene's filter keeps ("The scene" above): the selection's, so a second
    copy of what is selected and no more.
  - Measured in December 2026 on an RTX 4090 with a stage of 1,994 parts (1.05 million
    prims, none instanced, 8 GB on the GPU), selecting one mesh: a stall of 0.19 s for the
    first selection and under 0.1 s for each after it, and about 40 MB more on the GPU.
    Before the filter the first selection stalled for 3.3 to 4.3 s and took 14 GB more, 7 GB
    of it kept while the overlay engine lived. Selecting the root prim still does that (3.9 s,
    14 GB more), and the memory is back once less is selected.
  - A frame does one extra render, of the roots only, when the mask has changed, and two
    full-screen passes, each reading 2 × (radius + 1) + 1 pixels per pixel, every time. The
    mask is kept until the stage (any edit, counted from `UsdNotice::ObjectsChanged`), the
    selection, the camera, the time, the size, the style or the params' geometry (purposes,
    complexity, culling) change: a frame drawn for something else (the HUD, a gizmo, the
    grid) only runs the passes, against its own depth. The render roots are kept the same
    way, as finding them walks every prototype's instances.
  - Measured in November 2026 on an RTX 4090 at 1343×650 with 900 spheres (8.3M quads),
    two selected, GPU-finished frame times: Solid 5.0–5.3 ms, Outline 5.4 ms, Wireframe
    5.5 ms. Switching to a line style drew its first frame in under 4 ms.
- **GL state.** The passes use their own program, VAO and textures, and leave program 0,
  no textures, blending off and depth test on, for the gizmo's fixed-function drawing.
- **Color and width.** The main engine's `SetSelectionColor()` takes the selection color.
  The composite takes the color and the width in device pixels as uniforms, so changing
  either only redraws.

**Alternatives considered:**

- **A. The primId AOV, decoded on the CPU.** Read the main render's primId AOV, use
  `DecodeIntersection()` to find which ids are selected, and outline those pixels.
  Rejected: it reads the whole id buffer back every frame, and native instances need the
  instanceId resolved per instance as well.
- **B. A scene index that changes the selected prims' repr.** Register a filtering scene
  index for Storm (`HdSceneIndexPluginRegistry::RegisterSceneIndexForRenderer()` with a
  callback). It would set `legacyDisplayStyle.reprSelector = refinedWireOnSurf` on the
  selected prims, and Storm would draw their edges itself, exactly on the surface.
  Rejected:
  - it covers Wireframe only, not Outline;
  - it works with Storm only;
  - a native instance's prims are its prototype's, so selecting one instance would put the
    wireframe on every instance of that prototype.

  Worth trying if the depth tolerance in Wireframe shows artifacts.
- **C. `RenderBatch()` on the main engine.** One engine renders the scene, then renders the
  selection. Rejected: the collection would switch twice every frame, and Storm rebuilds
  its draw batches on each switch.
- **D. Patch OpenUSD.** Create `HdxColorizeSelectionTask` for Storm and expose its outline
  on `UsdImagingGLEngine`. Rejected: it means keeping a fork of OpenUSD, and it still
  gives no Wireframe.

## 4. Settings and per-viewport overrides

| Key | Type | Default |
|---|---|---|
| `Viewport/selectionStyle` | Choice: `Solid`, `Outline`, `Wireframe` | `Outline` |
| `Viewport/selectionColor` | Color | `#ffa600` |
| `Viewport/selectionWidth` | Int 1–8 (px) | 2 |

- **Definition.** `defineViewportDisplaySettings()` (`usdcc/usd/viewport_display.h`) defines
  the keys, beside the grid and background ones, under the Selection heading. Their labels
  are "Selection style", "Selection color" and "Selection line width".
- **Display options.** `HydraViewportWindow::DisplayOptions` has `selectionStyle` (an
  `enum class SelectionStyle { Solid, Outline, Wireframe }`), `selectionColor` and
  `selectionWidth`. `selectionStyleName()` / `selectionStyleFromName()` /
  `selectionStyleLabel()` convert a style to and from its session name and its label.
- **Overrides.** `ViewportDisplayOverrides` has `std::optional` `selectionStyle`,
  `selectionColor` and `selectionWidth`. They follow the same rules as the other values:
  the viewport follows a setting until it overrides it, and then keeps its own value. Each
  is overridden on its own, so a viewport can change only the color.
- **The options menu** has a **Selection** submenu with Solid, Outline and Wireframe as
  radio entries. Choosing one overrides the style for that viewport. Color and width are in
  the dialog only. Use Settings Defaults drops these overrides too.
- **The dialog**, **Display...** ("Viewport Display - <panel>", formerly Grid &
  Background...), has three rows for the selection, each with its own Reset button:
  - Selection: a combo box.
  - Selection color: a swatch that opens the color picker. The viewport follows the picker
    live, and Cancel puts the color back, as the Background row does.
  - Line width: a spin box, 1–8 px. It is disabled while the style is Solid.
- **Sessions** save the overrides under `"display"`:

  ```json
  "display": {"selectionStyle": "outline", "selectionColor": "#33ccff", "selectionWidth": 3}
  ```

  A style that isn't one of the three, a color that isn't one, or a width that isn't a
  whole number from 1 to 8 is ignored.
- **Duplicate** copies the overrides with the others.

## 5. Phases

| Phase | Work | Status |
|---|---|---|
| **1. Settings and plumbing** | The three settings, style, color and width in `DisplayOptions` and the overrides, JSON, the Selection submenu, the dialog's rows and its rename | Done, with tests in `viewport_display_test.cpp` |
| **2. Overlay engine and Outline** | `SelectionOverlay`: the overlay engine and its roots, the depth copy, the two passes with visible/hidden opacity, highlight off in the main engine | Done. Seen in the app around a cube, a mesh, `/World` and one of two native instances, faint behind another prim, from the first frame |
| **3. Wireframe** | The overlay engine with `DRAW_WIREFRAME`, the depth-tested composite and widening to the width | Done. Seen on a cube, a cone instance and a sphere, back and hidden edges left out |
| **4. Docs and checks** | VIEWPORT_GRID.md §4, SETTINGS.md §4, the frame-time check (§3) | Done |

Not yet checked: the line styles with a Hydra renderer other than Storm in the viewport,
and whether Wireframe's lines flicker while orbiting.

## 6. Decisions

1. **One mechanism for both styles:** the overlay engine (§3). Alternative B stays the
   fallback for Wireframe.
2. **Outline is the default**: a selected prim keeps its shading and materials visible.
   Solid was the default at first, so that nothing changed until a user picked another
   style. A user who never chose a style gets Outline now; a style saved in Settings or in
   a viewport's overrides stays.
3. **An outline behind other geometry is drawn faint (35%)**, not left out. *Open:* draw only
   the visible part, as Blender does, or offer both.
4. **The overlay engine is always Storm**, so the styles don't depend on the viewport's
   renderer. RTX Render and the render view panels have their own presentation and aren't
   affected ([RTX_RENDER.md](RTX_RENDER.md)).
5. **Color and width are options**, globally and per viewport, like the style. The color is
   opaque, and the width is one value for both line styles.
6. **No hover highlight**, in any style, by default. *Reopened for HVT's outline
   (2026-12-05, [HYDRA_VIEWPORT_TOOLBOX.md](../in-progress/HYDRA_VIEWPORT_TOOLBOX.md) §6 "Phase 4"):*
   with `Viewport/hvtOutline`, `Viewport/hoverHighlight` (off by default) outlines the prim
   under the resting cursor, and the last of two or more selected prims, the lead, is drawn
   in `Viewport/leadColor`. SelectionOverlay has neither.
7. **No selection in the Material Editor's preview**, in any style.
8. **The overlay is drawn after the grid**, before the gizmo, so grid lines don't cross the
   outline and the gizmo stays on top.

## 7. Not done

- A separate width for Outline and Wireframe, and a translucent Solid (a color alpha).
  Either can be added on top of §4 later.
- A selected prim in front of a non-selected one that the overlay also draws (another
  instance of the same prototype, under `/UsdNiPropagatedPrototypes`) can have its mask, and
  so its outline, cut where that one covers it. HVT's outline, behind the setting
  `Viewport/hvtOutline` (Storm, Outline style), outlines it whole; it differs from the
  overlay's in other ways ([HYDRA_VIEWPORT_TOOLBOX.md](../in-progress/HYDRA_VIEWPORT_TOOLBOX.md) §6
  "Phase 3").

## 8. Tests

| Suite | File | Covers |
|---|---|---|
| `usdcc_tests` | `selection_cover_test.cpp` | the pixels that show something selected, from a renderer's ids and Hydra's selection offsets: a prim, one instance, one face, and offsets that end early |
| `usdcc_ui_tests` | `viewport_display_test.cpp` | the three settings and their defaults, style names, the overrides' JSON (and what's ignored), the Selection submenu, the dialog's rows and Reset buttons, the Display rename |

The drawing itself needs a GL context, which the test platform (offscreen) doesn't have; it
was checked in the app (§5).
