# Viewport Display Options

Status: **done** (§5), with the choices in §6.

usdview's viewport has a **Display** menu with options that change how Hydra draws the
stage, and a **Lights** menu next to it. This looks at each one, says which usdcc's Hydra
viewport has too, and how they're built. Color management and the HUD are left out: they
are planned separately.

Researched in November 2026 against usdview's `mainWindowUI.ui`, `stageView.py` and
`viewSettingsDataModel.py`, and Hydra's `taskControllerSceneIndex.cpp` (OpenUSD 26.03), and
usdcc's `HydraViewportWindow`, `SelectionOverlay` and `ViewportViewPanel`.

## 1. usdview's menus

### 1.1 Display

| Entry | What it does in usdview |
|---|---|
| Shading Mode | Wireframe, WireframeOnSurface, Smooth Shaded, Flat Shaded, Points, Geom Only, Geom Smooth, Geom Flat, Hidden Surface Wireframe. `params.drawMode`, except Hidden Surface Wireframe, which is two passes (§3.1) |
| Complexity | Low, Medium, High, Very High: `params.complexity` 1.0, 1.1, 1.2, 1.3, the subdivision refine level. `+` / `-` keys step it |
| Bounding Box | Show Bounding Boxes, Axis-Aligned, Oriented, During Playback, Use Extents Hints. The selection's box, passed as `params.bboxes` and drawn dashed by Hydra |
| Display Purposes | Guide, Proxy, Render: `params.showGuides`, `showProxy`, `showRender` |
| Heads-Up Display | *Out of scope* |
| Selection Highlighting | Never, Only when paused, Always; Highlight Color: Yellow, White, Cyan |
| Show Rollover Prim Info | A tooltip with the prim under the cursor: path, type, material |
| Enable Scene Materials | `params.enableSceneMaterials`. Off: everything in the fallback material |
| Default Material Settings... | The fallback material's ambient and specular (`GlfSimpleMaterial`) |
| Color Management | *Out of scope* |
| Background Color | Black, Grey (Dark), Grey (Light), White |
| Cull Backfaces (GL) | `params.cullStyle` = `CULL_STYLE_BACK_UNLESS_DOUBLE_SIDED` |
| Show Dome Light Textures | `domeLightCameraVisibility`: a dome light's map behind the scene |

### 1.2 Lights

| Entry | Default | What it does in usdview |
|---|---|---|
| Enable Scene Lights | on | `params.enableSceneLights`. Off: the stage's own lights are pruned from the render (Hydra's light pruning scene index), so only the default lights below light it |
| Enable Default Camera Light | on | A `GlfSimpleLight` at the camera, passed to `SetLightingState()` |
| Enable Default Dome Light | off | A `GlfSimpleLight` with `isDomeLight`, passed the same way. Hydra gives it its packaged default texture (`HdxPackageDefaultDomeLightTexture()`); usdview rotates it 90° about X on a Z-up stage |

usdview adds the default lights only in shaded modes: wireframe and points get none.

## 2. What usdcc had already

- **Background color**, with a color picker instead of four presets ([VIEWPORT_GRID.md](VIEWPORT_GRID.md)).
- **Selection highlighting**: Solid, Outline and Wireframe, any color, a line width
  ([VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md)). usdview's Never / Only when paused / Always
  are about playback, which usdcc doesn't have.
- **Dome light visibility**: `HydraViewportWindow::setDomeLightVisible()`, used only by the
  Material Editor's preview.
- **The pattern to add options with**: `DisplayOptions` (what the window draws),
  `ViewportDisplayOverrides` (what one panel sets, saved in sessions and copied by Duplicate),
  Settings > Viewport defaults, the options menu and the Display... dialog.

`HydraViewportWindow::renderNow()` hard-coded `DRAW_SHADED_SMOOTH`, complexity 1.0, proxy
purpose only, scene materials on, no culling, and the lighting: always a camera light, always
the stage's lights, no default dome, and a 0.15 scene ambient (usdview: 0.01). Picking used a
blank `UsdImagingGLRenderParams`, and Fit to View's bounds hard-coded default + proxy.

## 3. What usdcc has now

### 3.1 The options

1. **Purposes: Guide, Proxy, Render.** Default Proxy on only (Hydra's and usdview's). What's
   drawn, picked, outlined and framed agree:
   - `pickPrim()` tests intersections with the frame's params (purposes, draw mode,
     complexity, culling); Hidden Line picks its surfaces, which hide what's behind them.
   - `SelectionOverlay` draws the selection with the frame's purposes, complexity and
     culling, in its own draw mode and colors.
   - `measuredBounds()` (Fit to View) takes the purposes the viewport draws (`viewportPurposes()`).
2. **Lights: Scene Lights, Camera Light, Dome Light**, usdview's three, with its defaults.
   - **Scene Lights** is `params.enableSceneLights`. With it off and both default lights off
     the frame is black, as in usdview: it's what was asked for.
   - **Camera Light** is the light usdcc always had, made optional. Embree draws no distant
     lights, so it has no camera light; the entry says "Storm only" in its tooltip.
   - **Dome Light** is a `GlfSimpleLight` with `SetIsDomeLight(true)` and Hydra's packaged
     texture, turned 90° about X on a Z-up stage, as usdview does.
   - **Unlike usdview, the default lights stay in the line modes.** Storm shades a wire as it
     would the surface it's on, so without them Wireframe and Hidden Line were near black
     (seen in the app: only the stage's red key light lit the wires).
   - The **Material Editor's preview** keeps its own lighting (no default lights, its HDRIs,
     its stage's lights).
   - The 0.15 ambient goes with the default lights: with the camera light or the dome on it fills
     the shadows; with both off it is usdview's 0.01, so the stage's lights are seen as they are.
     HVT passes an ambient on only along with lights, so `viewport_hydra.cpp` hands it over itself:
     without that Storm kept 0.15 after the lights were switched off, and a new viewport had 0.01.
     `tests/viewport_lights_off_check.py` compares the two on screen.
   - **Light Gizmos** is not a light of the frame: it draws the stage's lights as wireframes
     built from their attributes, which a click can select ([VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md)).
     Off, Selected Only or On, the default, whatever Scene Lights is.
3. **Shading**, a curated list rather than usdview's nine:

   | usdcc | `drawMode` | Notes |
   |---|---|---|
   | Smooth Shaded | `DRAW_SHADED_SMOOTH` | The default |
   | Flat Shaded | `DRAW_SHADED_FLAT` | Facets, for checking topology |
   | Wireframe on Shaded | `DRAW_WIREFRAME_ON_SURFACE` | |
   | Wireframe | `DRAW_WIREFRAME` | |
   | Hidden Line | two passes | usdview's Hidden Surface Wireframe, below |

   **Hidden Line**: `DRAW_GEOM_ONLY` first, for the depth (its color is cleared to the
   background again), then `DRAW_WIREFRAME`, which Hydra's composite depth-tests against that
   depth, so the edges behind a surface are left out. usdview pushes the surfaces back with
   `glPolygonOffset()`, which doesn't reach Hydra's own pipeline; here the depth pass renders
   with a projection that adds 0.0005 to every NDC depth (`kHiddenLineDepthBias`). Without
   it a wire and its own surface tie and the wire comes out dashed.

   **Only Storm draws them.** Any other renderer is drawn Smooth Shaded
   (`effectiveShading()`), and the Shading submenu is greyed out with a tooltip.

   Geom Only / Geom Smooth / Geom Flat are left out: they are "shaded without materials", which
   Scene Materials (5.) covers more clearly. Points too: §6 q2.
4. **Complexity: Low, Medium, High, Very High** (1.0-1.3), from the menu only: no shortcuts. Low
   (1.0) draws a subdivision surface's cage, as usdview does; the overlay uses the same value.
5. **Scene Materials.** For "is it the material or the geometry?" and for heavy scenes.
6. **Cull Backfaces.** `CULL_STYLE_BACK_UNLESS_DOUBLE_SIDED`. Finds flipped normals.
   **Color By** (added with [PRIMVAR_VIEWER.md](PRIMVAR_VIEWER.md) §17) colours the geometry by a primvar, with
   a legend in the HUD.
   **Render Pass** (added with [RENDER_PASSES.md](../in-progress/RENDER_PASSES.md) §6) draws the stage as one of its
   render passes, with the pass's name in the HUD.
   **Overlays** (added with [PRIMVAR_VIEWER.md](PRIMVAR_VIEWER.md) §16) switches each registered overlay,
   such as Primvar Elements, on or off for the viewport.
   **Show Colliders** (added with [PHYSICS.md](PHYSICS.md) phase 4) draws the stage's physics
   colliders and joint frames as wireframes over the render, where the simulation has them.
   **Camera Gizmos** draws the stage's cameras as wireframes, which a click can select
   ([VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §11). Off, Selected Only or On, the default.
7. **Dome Light Textures.** The display options' `domeLightTextures`;
   `setDomeLightVisible()` sets it, for the Material Editor's preview.
8. **Ambient Occlusion and Anti-aliasing (FXAA)**, both off by default. Added with
   [HYDRA_VIEWPORT_TOOLBOX.md](../in-progress/HYDRA_VIEWPORT_TOOLBOX.md) §6 "Phase 2": HVT's screen-space
   tasks in the viewport's frame pass. Ambient occlusion darkens contacts and creases, in the
   shaded modes only; FXAA smooths the stage's edges in every mode. Neither reaches the grid,
   the gizmos or the selection outline, which are drawn after Hydra.

### 3.2 Not doing

- **No additional selection highlight options**: no bounding boxes for the selection, no
  Never highlight, no highlight color presets. Solid, Outline and Wireframe with a color stay
  what the viewport offers.
- **No keys for Complexity.**
- **Show Rollover Prim Info.** A pick per mouse move and a tooltip: a feature of its own, and
  [VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md) chose no hover highlight.
- **Default Material Settings.** Rarely touched.
- **Use Extents Hints, Show During Playback.** usdcc always uses extents hints for bounds, and
  has no playback.
- **Background presets.** The color picker covers them.

## 4. How it's built

- **`HydraViewportWindow::DisplayOptions`** has `shading` (`ShadingMode`), `complexity`
  (`Complexity`), `showGuides` / `showProxy` / `showRender`, `sceneMaterials`,
  `cullBackfaces`, `domeLightTextures`, `ambientOcclusion`, `fxaa`, `sceneLights`,
  `cameraLight`, `domeLight`, and
  `lightGizmos` and `cameraGizmos` (`GizmoDisplay`: Off, Selected Only, On).
- **`viewport_render_params.h`**: `viewportRenderParams()` builds the
  `UsdImagingGLRenderParams` for the frame, picking and the overlay; `effectiveShading()`,
  `drawModeFor()`, `complexityValue()` and `viewportPurposes()` go with it.
- **`ViewportDisplayOverrides`** has an optional for each. Settings > Viewport has defaults for
  complexity, the purposes, culling, ambient occlusion, FXAA and the lights (groups Display
  and Lights); shading, scene
  materials and dome textures have none, so without an override a viewport shows the built-in
  value, and the dialog's Reset button says "Reset to the built-in value" for them.
- **Sessions** save them under the viewport's `"display"` key, only what's set:

  ```json
  "display": {"shading": "hiddenLine", "complexity": "high", "showGuides": true,
              "sceneMaterials": false, "domeLight": true}
  ```

  `shading` is `smooth`, `flat`, `wireframeOnShaded`, `wireframe` or `hiddenLine`;
  `complexity` is `low`, `medium`, `high` or `veryHigh`; the switches are bools.
  `colorView` is an OCIO view's name ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §3.3).
- **The options menu**, below the renderer:

  ```
  Renderer              ▸
  ─────────────────────────
  Shading               ▸  Smooth Shaded / Flat Shaded / Wireframe on Shaded / Wireframe / Hidden Line
  Complexity            ▸  Low / Medium / High / Very High
  View Transform        ▸  Default (Un-tone-mapped) / Raw / ACES 1.0 - SDR Video / Un-tone-mapped
  Purposes              ▸  ☐ Guide  ☑ Proxy  ☐ Render
  Lights                ▸  ☑ Scene Lights  ☑ Camera Light  ☐ Dome Light  ─  Light Gizmos ▸ Off / Selected Only / On
  ☑ Scene Materials
  ☐ Cull Backfaces
  ☐ Ambient Occlusion
  ☐ Anti-aliasing (FXAA)
  ☐ Show Colliders
  Camera Gizmos         ▸  Off / Selected Only / On
  ☑ Dome Light Textures
  ─────────────────────────
  ☑ Show Grid
  Selection             ▸
  Display...
  Use Settings Defaults
  ```

- **The Display... dialog** has the same rows below the selection's, each with its Default
  button. View transform comes after Complexity ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §3.3);
  its Default goes back to Settings > Color Management's view.
- **Python** has no access to a viewport's display options yet (nor to the grid's).
- **Off screen** — its dock tab behind another, its panel closed, or the main window minimized
  (`HydraViewportWindow::isOnScreen()`) — a viewport renders nothing, and a progressive renderer's
  own threads (Embree, a path tracer) pause with `PauseRenderer()`, or `StopRenderer()` where it
  can't pause. Back on screen, it resumes and renders at once with whatever changed meanwhile.
  Minimizing needs watching the top-level window: it doesn't take its native children's exposure.

## 5. Phases

| Phase | Contents | Verified |
|---|---|---|
| **1. Shared params** | `viewportRenderParams()`; `pickPrim()` and `SelectionOverlay` use it | Tests: the params for each option |
| **2. Purposes** | The three toggles, through picking, the overlay and `sceneBounds()` | Tests: bounds with guides; in the app: Proxy off, Render and Guide on shows the render cube and guide cone, not the proxy sphere |
| **3. Lights** | Scene, Camera and Dome Light, the Z-up turn | In the app: camera light off leaves the stage's red key; dome only; no lights is black |
| **4. Shading and complexity** | The draw modes, Hidden Line's passes and depth bias, the non-Storm greying, complexity | In the app: each mode; Hidden Line drops back edges and hides the grid behind surfaces, with Outline selection on top; Very High rounds the subdivided cube |
| **5. Toggles** | Scene Materials, Cull Backfaces, Dome Light Textures | Tests: menu, dialog, overrides |

Each has its Settings key (where it has one), override, session JSON, Duplicate, menu, dialog
and `viewport_display_test` cases. The app was checked by loading sessions with each mode's
overrides and reading back the session previews (`HydraViewportWindow::grabFrame()`), on Storm.
Not checked in the app: Cull Backfaces, Scene Materials and Dome Light Textures (the test stage
had nothing to show them), and Embree.

## 6. Decisions

1. **Settings defaults for some.** Taken: **purposes, complexity, cull backfaces and the three
   lights** have Settings > Viewport defaults; **shading, scene materials and dome textures**
   are per viewport only. All are saved in sessions and copied by Duplicate.
2. **Points shading mode?** Taken: **no**, until someone has point clouds to look at.
3. **Per viewport or per stage?** Taken: **per viewport**, so one panel can show proxies and
   another render geometry of the same stage.
4. **The default dome light's texture.** Taken: **Hydra's packaged one**, as usdview. The
   Material Editor preview's HDRIs (`resources/preview/hdri`) would be the next step if it's wanted.

## 7. Renderer settings

Each Hydra render delegate lists settings of its own (`HdRenderDelegate::GetRenderSettingDescriptors()`:
a key, a name and a default), and some have one-shot commands. usdcc shows both, on the
Display options' model: app-wide defaults with a viewport's own overrides.

- **What a delegate offers** (`renderer_settings.h`): `rendererSettings(pluginId)` reads them from a
  delegate made for the purpose, as `renderDelegateShading()` does (no GPU or GL context), and keeps
  them. Bools, numbers and strings are shown (an unsigned as an Int, a token or asset path as a
  String); other types are left out, as is `domeLightCameraVisibility`, which Display's Dome Light
  Textures sets. Here: Storm 7, Embree 6, Gatling 15.
- **Groups** ([RENDERER_HINTS.md](RENDERER_HINTS.md)): a delegate gives a flat list. Where a plugin
  carries a hints file for the renderer, as the Cycles pack does, the list comes group by group, with
  a description and a range for a setting, and the three places below show the groups. Without one
  they show the plain list, as they do for every renderer while **Group settings**, first on
  Settings > Renderers, is off; the Viewport Renderer panel and the Renderer tab have the same switch as
  **Show in groups**. Hints can also name a schema with the renderer's options, as RenderMan's
  do: those join the list, and the delegate is handed one only once it isn't at its default
  (RENDERER_HINTS.md §7).
- **Settings > Renderers:** a group per delegate, and with hints one for each of its groups
  (`Cycles / Light Paths / Max Bounces`), keyed `Renderers/<pluginId>/<key>`, defaulting to the
  delegate's own default, so Reset gives its value back. Defined when needed, not at start: making a
  delegate to list them takes Gatling about 0.7 s (its MDL runtime), Storm and Embree about 10 ms.
  A viewport defines its renderer's as it starts using it (so the saved values apply), and all of them
  are defined before the Settings dialog opens (`SettingsDialog::setBeforeShow()`, set in `setup_core.cpp`).
- **Kept between runs:** what each delegate lists (settings and AOVs) is written to
  `renderer-settings.json` in the cache folder (`ui::userCacheFolder()`), so a later run lists them
  without making a delegate. Making one loads the renderer: here, with the Arnold, Cycles, MoonRay
  and RenderMan packs, the first Settings dialog of a run took about 3 s for that and 0.3 s for the
  dialog itself. A list holds for the usdcc version, the plugin library's path, size and time, and
  the renderers the packs found (`noteRendererRuntime()`: the Arnold and RenderMan a folder in
  Settings names); when one of them differs the delegate is asked again and its list replaced. So
  the wait comes once after a pack or usdcc is installed or updated.
  - **A delegate that can't be made** (RenderMan without a licence: four plugins, about 0.6 s each
    to fail) is kept as that, for the same things. The pass before the Settings dialog leaves it
    out; what uses the renderer (a viewport, a final render, `renderer_settings_info()`) asks again,
    and a delegate that starts then has its list kept and its settings defined. So after a licence
    is put right, the renderer's settings appear once it has been used.
  - **A default that follows an environment variable** (`HDEMBREE_SAMPLES_TO_CONVERGENCE`) is the
    one read when the list was written: delete the file to have it read again.
  - Only the app sets the file (`setRendererSettingsFile()`); tests and other programs keep nothing.
- **A viewport's overrides:** per renderer, kept for a renderer that isn't in use. The viewport hands
  the current renderer's values to `HydraViewportWindow::setRendererSettings()`, which sets those that
  differ from the delegate's, and again whenever the engine gets a new delegate (a new stage, a switch
  of renderer), which starts from its defaults. A value it doesn't override follows its setting.
- **The Viewport Renderer panel** (`viewport_renderer_view_panel.h`, type `viewportRenderer`): a row per
  setting of a viewport's renderer, with a Reset button, enabled while it's overridden; made again for
  another renderer. With hints the rows are in collapsible sections, one for each group, unless **Show in
  Groups** in its options menu is off. It is a view panel, so there can be several, side by side.
  - **Showing**, beside the Stage dropdown, says whose settings: **Last Used Viewport**, of those open on
    the panel's stage, or a viewport or one of its layers ([VIEWPORT_LAYERS.md](../in-progress/VIEWPORT_LAYERS.md)
    §6), picked. Viewports of the same title are numbered.
  - **It starts** with Follow Current Stage on, unless it's made for another stage than the current one, so a
    click in a viewport shows that one's settings, whatever its stage.
  - **A picked one stays,** whatever else is used. The panel stops following the current stage and goes along
    when that viewport is switched to another. Last Used Viewport, picked, lets go of it, and the panel
    follows the current stage again if it did before; so does Follow Current Stage.
  - **What goes away** never closes the panel, as that would move the panels around it: a removed layer gives
    way to its viewport's own renderer, a closed viewport to the one used last until it's open again, and a
    deleted one for good. With no open viewport on its stage it says so.
  - **Settings in Viewport Renderer** in the Renderer menu (the options menu's and the HUD's), in a layer's
    submenu and in the Viewport Layers panel brings forward a panel that shows those settings already; else it sets one that
    is on Last Used Viewport; else it opens one (`ViewportRendererViewPanel::showFor()`). A viewport can use it
    without a stage.
  - **Sessions** keep the viewport picked, by its panel's name, and the layer. A plain restart brings the
    panel back on Last Used Viewport.
- **Commands** (`GetCommandDescriptors()`): listed under it in the Renderer menu, and a layer's renderer's in
  the layer's submenu. One with arguments asks for them first ([RENDERER_HINTS.md](RENDERER_HINTS.md) §2.1):
  usdcc NPR's Write SVG for the file. Gatling has Print Licenses. From Python nothing asks:
  `run_renderer_command("writeSvg", file=path)`, on a `Viewport` or a `ViewportLayer`.
- **Sessions** keep the overrides as `"rendererSettings": {"HdEmbreeRendererPlugin": {"ambientOcclusionSamples": 8}}`;
  a renderer this installation hasn't keeps its values for the next save. Duplicate copies them.
- **Python** (`usdcc.app`, [SCRIPTING.md](SCRIPTING.md) §4.1): `viewports()` and `active_viewport()` give
  `Viewport` handles, by `ViewportViewPanel::id()`. A `Viewport` reads and switches its renderer and
  reads, overrides and resets its renderer's settings, as the panel does, with `renderer=` for one
  it isn't using; values are bools, ints, floats and strs, checked against the setting's type (an
  int does for a float). `renderer_settings_info(renderer)` lists a renderer's settings and defines
  their defaults, which `usdcc.settings` then reads and changes by `settings_key`. The
  `"viewport_renderer_settings_changed"` event (`usdcc.app.connect()`) calls back with the `Viewport`
  when its renderer, the values that renderer gets, or its overrides of any renderer change
  (`ViewportViewPanel::anyRendererSettingsChanged()`). Only for a real change: each viewport
  remembers what it last told, as a Settings change reaches every viewport whether or not it
  uses that renderer or overrides that setting.

  ```python
  import usdcc.app
  viewport = usdcc.app.active_viewport()
  viewport.set_renderer("HdEmbreeRendererPlugin")
  viewport.set_renderer_setting("ambientOcclusionSamples", 4)
  viewport.renderer_settings()["ambientOcclusionSamples"]  # 4
  viewport.reset_renderer_setting("ambientOcclusionSamples")  # back to Settings > Renderers' value
  ```
- **Not done:** ranges and choices (delegates don't publish them), argument dialogs for commands,
  and `UsdRenderSettings` prims in viewports. Final renders read and write those
  ([FINAL_RENDER.md](FINAL_RENDER.md) §2), starting from these Settings > Renderers values.
- **Tests:** `renderer_settings_test` (Embree's list and types, the conversions, the Settings
  defaults, the file kept between runs, overrides through a duplicate and a session, the panel's rows), `viewport_renderer_panel_test` (whose settings the panel shows) and
  `viewport_renderer_python_test` (the Python API, its errors, another renderer's overrides, a
  closed viewport, and the event: what calls it, what doesn't, and disconnecting). What reaches the engine is checked in the app.

## 8. AOVs

The options menu's **AOV** submenu picks which of the renderer's AOVs the viewport shows, in
place of color. While it isn't color, the HUD has a label for it beside the shading's, which
opens the same menu.

- **What's listed:** the AOVs the delegate has a format for among `color`, `primId`, `depth`,
  `normal`, `Neye` and `primvars:st` (`delegateAovs()`). Final renders offer more
  ([FINAL_RENDER.md](FINAL_RENDER.md) §3). Storm has Color, Prim ID, Depth and Eye Normal. A
  renderer's own AOVs (light groups, cryptomattes) aren't listed.
- **Per viewport:** a display option without a Settings default, as Shading is: an override
  (`"aov": "depth"`) kept in sessions, copied by Duplicate, dropped by Use Settings Defaults, and
  set from Python with `Viewport.set_display_overrides()`.
- **A renderer without the picked AOV** shows color, and the menu says so. The pick stays for
  when the viewport is back on a renderer that has it (`HydraViewportWindow::shownAov()`).
- **How it's drawn:** the frame renders the AOV beside the color, and `AovPictureTask` puts its
  picture (`aovPicture()`, [aov_picture.h](../../src/cpp/usd/include/usdcc/usd/aov_picture.h)) in the
  color's place just before the present. Depth goes from black at the nearest surface to white at
  the farthest, an id is a color of its own, a normal's -1..1 is 0..1, and the UVs are red and green.
  Where nothing was hit, the viewport's background shows. Storm keeps `Neye` in an unsigned
  format, so its negative components are 0. Embree leaves old depths and normals where a ray hits
  nothing, so its are masked by its prim ids.
- **Cost:** the buffer is read back and converted on the CPU, for each frame drawn. Picking an AOV, or
  color again, starts a progressive renderer over: the buffers are made anew, with one sample a
  pixel for an AOV, as an average of two ids or depths is neither.
- **Not HVT's `visualizeAOV`:** it presents no depth, so the grid and the gizmos would show through
  the scene; leaves a renderer other than Storm without the ids a click is looked up in; and got
  four pictures wrong on macOS (Storm's ids were garbage, Embree's three component normals were
  skewed, its prim 1 had the background's color, and its depth, 0 where nothing was hit, was flat white).
- **It's data, so the picture's options leave it alone:** no view transform, ambient occlusion
  or FXAA. The Solid selection style fills the color AOV only, so it doesn't show; Outline and
  Wireframe do, drawn by `SelectionOverlay`.
- **The line modes** draw it Smooth Shaded: an AOV is of surfaces.
- **Tests:** `aov_picture_test` (the pictures), `viewport_aov_option` (the menu, the fallback, the HUD,
  sessions), and `tests/aov_viewport_check.py`, run by hand on a screen, for the frames and for
  clicks in them.

## 9. Without a stage

A viewport switched to no stage goes back to how a new one is (`ViewportViewPanel::resetToDefaults()`),
so the next stage opened in it has nothing of the last one's.

- **What goes:** the orbit camera's place and field of view, the display and renderer settings it
  overrides, the renderer (Settings > Viewport's again), the layers, the hidden overlays, the render
  pass, Color By and Visualize.
- **What stays:** the camera its workspace gave it ([WORKSPACES.md](WORKSPACES.md) §3.5), put back where
  it starts, and whether it follows the current stage.
- **Closing the stage** does it too, whatever closes it. File > Close Stage does it also for the
  viewports it switches to another stage, and a following viewport has it happen on the way to the
  stage that's current next.
- **What doesn't:** switching from one open stage to another, and Save Stage As, keep everything but the
  stage's own cameras and passes. What is set while the viewport has no stage is for the next one.
- **Tests:** `viewport_reset_test`.
