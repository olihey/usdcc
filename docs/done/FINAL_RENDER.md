# Final Render

Renders a stage's frames to files: one frame, or a frame range, with any renderer usdcc has.
Every Hydra render delegate is one (Storm, Embree, Arnold, ...). Plugins add others: RTX and
V-Ray do (§3.2).

- **What to render:** the stage's own `UsdRenderSettings` prim, which is also where the
  settings are kept, so they go with the file.
- **The work:** jobs in a queue, each frame whole or in tiles, rendered while the app stays
  usable.

| | |
|---|---|
| **Code** | [src/cpp/usd/include/usdcc/usd/render](../../src/cpp/usd/include/usdcc/usd/render): `usdcc_render` without widgets (RENDER_NODE.md §3.2), the menu and panels in `usdcc_usd_ui` |
| **Menu** | Render > Render Frame (F12), Render Animation (Ctrl+F12), Render Settings, Render Queue |
| **Python** | `usdcc.render` ([render.py](../../src/python/usdcc/render.py)) |
| **Plugins** | `Host::addFinalRenderer()` ([plugin.h](../../src/cpp/plugin_sdk/include/usdcc/plugin/plugin.h)) |

## 1. Rendering

1. Open **Render > Render Settings** and press **New**. That makes `/Render/Settings`, a product
   `/Render/Products/Main` with a `color` RenderVar, and names the prim in the root layer's
   `renderSettingsPrimPath`. It's one undo step.
2. Pick the renderer, the camera, the size, the frames and the output, and the renderer's own
   settings on its tab.
3. Press **Render Frame** or **Render Animation**. The **Render Queue** shows the job.

A stage without a RenderSettings prim renders too:
- the settings come from Settings > Final Render's defaults (§5.4);
- the camera is the active viewport's, when it shows the stage.

## 2. The RenderSettings prim

### 2.1 Which prim

[render_spec.h](../../src/cpp/usd/include/usdcc/usd/render/render_spec.h)

- **The stage's default:** the prim its `renderSettingsPrimPath` metadata names, else the first
  RenderSettings prim. The Render Settings panel can show any of them.
- **What's read:** `UsdRenderComputeSpec()` reads the prim:
  - its camera, resolution and pixel aspect, and its products with their RenderVars;
  - its `includedPurposes`;
  - the attributes in the renderer's namespaces.
- **The first product decides the image.** Its own resolution and camera win over the settings'.
- **An unauthored resolution** is Settings > Final Render's, not UsdRender's built-in 2048 × 1080.

### 2.2 A renderer's settings

Each renderer lists its settings (`FinalRenderer::settingsSchema()`), and each is an attribute
in the renderer's namespace:

| Renderer | Namespace | Example |
|---|---|---|
| A Hydra delegate | Its plugin id without `Hd` and `RendererPlugin` | `embree:convergedSamplesPerPixel`, `storm:maxLights`, `arnold:AA_samples` |
| V-Ray | `vray` | `vray:noiseThreshold`, `vray:engine` |
| RTX | `omni` | `omni:rtx:rendermode` (ovrtx's own), `omni:rtx:usdcc:samples` |

- A key already in the namespace stays as it is (`arnold:AA_samples`); any other key gets the
  namespace in front.
- **Only authored values reach the renderer**, converted to the type of its default.
- **A Hydra delegate starts from Settings > Renderers' values** ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md)
  §7), the same ones its viewports use.

**Roles: settings that renderers share.** Some settings mean the same to every renderer that has
them. A field can name one as its `role` (C++ `RenderSettingField::role`, Python
`usdcc.render.setting(role=...)`, the list in `usdcc.render.ROLES`), and then:

| Role | Means | Kept as | Taken by |
|---|---|---|---|
| `samples` | samples (paths) per pixel at most | `usdcc:render:samples`, int | V-Ray panel's Max samples, RTX panel's Path Tracing samples; a Hydra delegate's `…convergedSamplesPerPixel` / `…samplesToConvergence`; Cycles' `cycles:samples` |
| `noiseThreshold` | stop refining a pixel below this noise | `usdcc:render:noiseThreshold`, float | V-Ray's Noise threshold (panel and final); a Hydra delegate's `…convergedVariance` |
| `maxBounces` | ray depth at most | `usdcc:render:maxBounces`, int | a Hydra delegate's `…maxBounces` (Embree has none); Cycles' `cycles:integrator:max_bounce` |
| `timeLimit` | seconds at most, 0: none | `usdcc:render:timeLimit`, double: the job's time limit (§2.3) | V-Ray panel's Max time, in minutes (`role_scale=60`) |

- **A renderer's own attribute comes first.** Where the prim doesn't set it, the role's
  attribute is taken, converted to the field's units (divided by `roleScale`; an int is rounded)
  and type. That holds for final renders (`rendererValues()`), a render view panel's Load from
  Stage, and the Render Settings panel, which shows the role's value as the field's.
- **Writing:** a render view panel's Save to Stage, and a change in the Render Settings panel,
  write the role's attribute along with the renderer's own (times `roleScale`). ↺ in the Render
  Settings panel clears both, so the field is back at its default.
- **So a value carries over:** samples saved from the RTX panel are what the V-Ray panel loads,
  and what an Embree or V-Ray final render takes, unless the prim sets their own.
- **Only numbers have roles,** and a Hydra delegate's settings get theirs by name, as Hydra's
  `HdRenderSettingsTokens` and the delegates usually call them. Cycles has names of its own, which are
  matched whole (`hydraSettingRole()`): its limits for one kind of ray, such as
  `cycles:integrator:max_diffuse_bounce`, are no role.
- **Not tagged:** RTX's final Samples / frames, which is frames in Real-Time and Minimal, so a
  shared sample count would set a frame count there. V-Ray's GI depth and subdivs, which aren't
  the same thing as a ray depth or a sample count.

### 2.3 usdcc's options

These live on the same prim, as custom attributes:

| Attribute | Type | Default |
|---|---|---|
| `usdcc:render:renderer` | string, a renderer's id | Settings > Final Render > Renderer |
| `usdcc:render:frameStart`, `frameEnd` | double | the stage's start and end time codes |
| `usdcc:render:frameStep` | double | 1 |
| `usdcc:render:output` | string, a file pattern (§4.3) | the product's `productName`, else `<stage>_<settings>` |
| `usdcc:render:format` | token: `exr` or `png` | Settings > Final Render > Format |
| `usdcc:render:tiles` | int2 | 1 × 1 |
| `usdcc:render:timeLimit` | double, seconds per task | Settings > Final Render > Time limit |

Where a job goes (this instance, peers, which rooms) isn't the stage's: it is chosen at the
bottom of the Render Settings panel (§5.1, §7). Stages that still have the older
`usdcc:render:distribute` and `usdcc:render:delivery` attributes keep them, unread.

### 2.4 How Hydra draws: the viewport's display

A frame is drawn as the viewport draws the stage ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md)):
the active viewport's display options when it shows the stage, else Settings > Viewport's.
A RenderSettings prim can set any of them for itself; what it doesn't set follows the viewport
as it changes. **Purposes are the exception:** they're the prim's `includedPurposes`, else
UsdRender's default, `default` and `render`, whatever the viewport shows. The Render Settings panel's **Display** tab shows both (§5.1).

| Option | On the prim | What a final frame does with it |
|---|---|---|
| Shading | `usdcc:render:display:shading`, token | Storm only, as in a viewport. Hidden Line draws its wires alone |
| Complexity | `usdcc:render:display:complexity`, token | the refinement level |
| Purposes | UsdRender's `includedPurposes` | guide, proxy and render; `default` always. Not the viewport's: unauthored, the render purpose |
| Scene materials | `usdcc:render:display:sceneMaterials`, bool | the stage's materials, or Hydra's fallback |
| Cull backfaces | `usdcc:render:display:cullBackfaces`, bool | leaves out back faces of gprims that aren't `doubleSided`; in delegates that take Hydra's cull style (Storm; not Embree, as in its viewport) |
| Scene lights | `usdcc:render:display:sceneLights`, bool | the stage's lights |
| Camera light | `usdcc:render:display:cameraLight`, bool | a light at the render camera |
| Dome light | `usdcc:render:display:domeLight`, bool | Hydra's default dome |
| Dome light map | `usdcc:render:display:domeLightTextures`, bool | a dome's map seen behind the stage (`domeLightCameraVisibility`), under what the prim's renderer settings say |
| View transform | `usdcc:render:display:colorView`, string | the view PNGs go through; EXRs stay linear |

- **A frame nothing would light** (no camera light, no dome, and no scene lights shown or none in
  the stage, or in the render pass, [RENDER_PASSES.md](../in-progress/RENDER_PASSES.md) §4.3) gets Hydra's dome, as final renders always had.
- **The viewport's only things** (the HUD, grid, gizmos, selection, colliders, background, the
  resolution gate) aren't part of a frame.
- **Without a viewport or Settings** (`usdcc_node`'s `render`, a job made in Python with
  `makeRenderJob()` and no display): `RenderDisplay`'s own defaults, a final render's look until
  now: materials and scene lights, no camera light, culling nothing.
- **Renderers that read a USD file** (§3.2) get the purposes; the rest is Hydra's.

## 3. Renderers

[final_renderer.h](../../src/cpp/usd/include/usdcc/usd/render/final_renderer.h):
`FinalRenderer` and the `FinalRenderers` registry.

A renderer has:
- an `id()`, a `name()`, and `setupProblem()`: why it can't render here, or nothing;
- capabilities: `tiles` (it renders a region on its own);
- its namespaces and `settingsSchema()`;
- `aovNames()`: the AOVs it renders, by RenderVar source name, which the Render Settings panel
  offers (§5.1). Empty means it doesn't say, and any name may be asked for. By default it's
  `color` alone for a renderer without the `aovs` capability. A Hydra delegate's are read from a
  delegate made for the purpose with its settings (`rendererFinalAovs()`,
  [renderer_settings.h](../../src/cpp/usd/include/usdcc/usd/renderer_settings.h)): `color`, then
  `primId`, `depth`, `normal`, `Neye`, `primvars:st`, `cameraDepth`, `albedo` and the Cryptomatte
  layers (§4.3) where the delegate has a format for them. Storm has `color`, `primId`, `depth` and `Neye`, not `normal`;
- `start(task, callbacks)`, which reports progress, then images for each AOV the size of the
  task's region, or a failure.

A plugin adds one with `Host::addFinalRenderer()` and removes it when it's turned off.

### 3.1 Hydra

[hydra_final_renderer.h](../../src/cpp/usd/include/usdcc/usd/render/hydra_final_renderer.h)

- **One per delegate:** `registerHydraFinalRenderers()` makes one for each of
  `UsdImagingGLEngine::GetRendererPlugins()`, at start, after Arnold is set up.
- **A task gets an engine of its own** on the UI thread. It's driven by a timer:
  - Storm draws a frame each turn of the event loop;
  - other delegates render in their own threads and are asked how they're doing every 20 ms.
- **When it stops:** once the delegate says it has converged (Storm after three frames, so what
  the first one found has loaded), or at the time limit.
- **Storm** renders in an offscreen OpenGL context. **Every other delegate runs without the GPU**
  (`gpuEnabled = false`), so it needs no OpenGL. That's how the tests render with Embree.
- **The engine is set up as follows:**
  - the camera is the job's camera prim (`SetCameraPath`);
  - the render buffer is the whole image, and the framing's data window is the task's region,
    so a tile renders only its pixels;
  - AOVs: `SetRendererAovs` with all that were asked for, color first. The delegate is asked for
    each by name, so light path expressions and any primvar work where it knows them. One it has
    no format for is left out, with a warning;
  - color correction is off, so the images are linear;
  - the task's display (§2.4): draw mode (Storm), complexity, purposes, materials, scene lights,
    cull style (`CULL_STYLE_BACK_UNLESS_DOUBLE_SIDED` when it culls), and the camera light and
    dome;
  - delegates other than Storm get `SetActiveRenderSettingsPrimPath`, for those that read the
    prim themselves.
- **Tiles:** every delegate but MoonRay's, which renders the whole view at a tile's size; its jobs
  render whole frames ([MOONRAY.md](MOONRAY.md) §7.8).
- **A frame nothing would light** gets Hydra's dome (§2.4).
- **Read back:** each AOV's render buffer is mapped and turned into float RGBA. Hydra's rows run
  bottom to top. One-channel AOVs (depth) have the value in R, G and B.

### 3.2 Renderers that read a USD file

[scene_file_renderer.h](../../src/cpp/usd/include/usdcc/usd/render/scene_file_renderer.h)

Plugins don't share code with each other, so what RTX and V-Ray both need is here.
`exportRenderScene()` writes a task's scene to a folder:
- **The content:** a copy of the job's snapshot, so a task's changes don't reach the others.
- **The RenderSettings:** the stage's own prim, kept and named in the layer's
  `renderSettingsPrimPath`. Without one, `/__usdccRender/Settings` is made, beside the job's
  private camera.
- **On the settings and their first product:**
  - the task's camera, resolution and pixel aspect (a product is made if there's none);
  - the tile, as `dataWindowNDC`;
  - a `color` RenderVar, if the product has none.
- **Time:** the frame, as the layer's start and end time code.
- **The renderer's own touches**, last.

`SceneFileRenderer` is a `FinalRenderer` base built on it:
- **A subclass implements** `customizeScene()` and `renderFile(task, scene, callbacks)`.
- **The base** gives each task a temporary folder, removed with the task.
- **Whole frames for a tile** are cut down to the tile, so a renderer that can't render a region
  still fits.
- **A Python renderer** gets the same export from `task.export_scene()` (§6.1).

| | RTX ([RTX_RENDER.md](RTX_RENDER.md)) | V-Ray ([VRAY_RENDER.md](VRAY_RENDER.md) §10) |
|---|---|---|
| Built on | `SceneFileRenderer`, C++ | `usdcc.render.FinalRenderer`, Python |
| Its touches | Emission scaled for light matching; a private camera from the task's camera at the frame; the product's `omni:rtx:rendermode`; an `HdrColor` var only | V-Ray shaders' list counts filled in |
| Renders with | An engine of its own per task, with a CUDA-only bridge that reads the frame back; done at the sample or frame budget | The V-Ray helper, kept between tasks, in production mode (`final` command) |
| Tiles | No: whole frames, until ovrtx's handling of `dataWindowNDC` has been checked | Yes: V-Ray's render region |
| Settings | Mode, samples or frames, light matching, multiplier | Engine, noise threshold, min and max subdivs, GI |
| AOVs | Color (HdrColor) | Color |

## 4. Jobs

### 4.1 The snapshot

[render_job.h](../../src/cpp/usd/include/usdcc/usd/render/render_job.h)

- **`makeRenderJob()` runs on the UI thread** when the job is submitted.
- **It flattens the stage** under its resolver context: unsaved edits and the session layer
  are included, and asset paths are anchored. The copy is opened as a stage of its own.
- **Edits after that** don't reach the job.
- **No camera named:** the active viewport's is added to the copy, at the image's aspect, as
  `/__usdccRender/Camera`. The stage itself gets nothing.
- **The display** (§2.4) is the viewport's at that moment, with the prim's own options over it.
  It and the purposes it gives travel with the job's spec and tasks to queues and peers.

### 4.2 Tasks and tiles

- **A task is a frame, or a tile of one.** Tiles are a grid (`usdcc:render:tiles`). Each grows
  by 8 pixels where it meets another, so the pixel filter has room, and only its own part goes
  into the frame.
- **A renderer without `tiles`** renders whole frames: the grid is ignored.

### 4.3 Output files

`outputPath()` builds each file's name from a pattern:
- **Where the pattern comes from:** `usdcc:render:output`, else the product's `productName`,
  else `<stage>_<settings>` (`_<pass>` added with a render pass, `_<product>` when there are
  several products).
- **Tokens:** `<stage>` (the root layer's name), `<settings>`, `<pass>` (empty without one), `<product>`, `<aov>`,
  `<renderer>`, `<job>` (the job's own folder name, below), and `<frame>`, `####`, `$F4` or `$F` for the frame. Frames have 4 digits; a
  fractional one is written `0012.500`.
- **A range without a frame token** gets `.<frame>` before the extension.
- **Folders:** a relative pattern is in Settings > Final Render > Output folder (Pictures/usdcc
  renders by default). Missing folders are made.
- **A folder for each job:** a relative pattern goes in the job's own folder under the output
  folder, `<stage>_<settings>_<yyyyMMdd-HHmmss>` (`-2`, `-3`... when the name is taken), so one
  render never overwrites another's files. `<job>` in a pattern says where that folder goes
  instead. An absolute pattern isn't changed. A render queue server puts it under its output
  root the same way; a folder name from a job that isn't one plain name is dropped.
  `FinalRender/jobFolders` off: everything straight in the output folder, as before.
- **RenderVars:** a var's `sourceType` gives its AOV's Hydra name: `lpe` is `lpe:<sourceName>`
  and `primvar` is `primvars:<sourceName>`.
- **OpenEXR:** a file for each product, with a part for each AOV, named after it. A product with
  one AOV is an ordinary one-part file. The first part has the plain R, G, B and A channels, and
  the others are `<aov>.R`, ... (`<aov>.Y` for one channel). A program that reads only a file's
  first part sees the first AOV. Values
  are linear, with Rec.709/D65 chromaticities (`writeLinearExrLayers()`, [linear_exr.h](../../src/cpp/usd/include/usdcc/usd/linear_exr.h)).
- **Cryptomatte:** a RenderVar whose source is `cryptoObject`, `cryptoMaterial` or `cryptoAsset`
  becomes three AOVs, `cryptoObject00` to `cryptoObject02`: six ids a pixel, with how much of it
  each covers. They are in one part named after the layer, and their values are written as they
  are, since an id is a float's bits. The names behind the ids, which a renderer gives in its
  render stats (`aovMetadata`, as usdcc Render does), are in that part's header and the first
  part's (`FloatImage::metadata`). Use them with OpenEXR: PNG's 8 bits lose the ids.
- **PNG:** a file for each AOV. The first goes through the view transform
  ([COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md)); the others are saved as they are, with
  `_<aov>` added to their names.

### 4.4 The queue

[render_scheduler.h](../../src/cpp/usd/include/usdcc/usd/render/render_scheduler.h)

- **Order:** jobs run in the order they came. Each worker takes the next waiting task it can
  render, one at a time. This instance is one worker (`LocalWorker`).
- **Reports** come back through the event loop, whatever thread the renderer calls from.
- **A finished task's images** go into its frame. Once every tile is in, the frame is written
  and shown in the Render Queue.
- **A failed task** is tried again, up to three tries in all. Then the job fails and its
  other tasks stop. A sticky toast says why.
- **Cancel** stops the running tasks; frames already written stay.
- **Retry** queues the failed and cancelled tasks again, with the tiles of their frames.
- **Quitting** asks first while something renders, then cancels it.

## 5. The UI

### 5.1 Render Settings panel

[render_settings_view_panel.h](../../src/cpp/usd/include/usdcc/usd/render/render_settings_view_panel.h)
is a view panel, opened from the Render or Stages menu.

- **At the top:** the render pass, None at first ([RENDER_PASSES.md](../in-progress/RENDER_PASSES.md) §5); the
  RenderSettings prim and **New**; the renderer. A renderer that can't render here shows why.
- **Tabs:**
  - **Pass:** which objects it renders, only while a pass is shown (RENDER_PASSES.md §5.2).
  - **Output:** the camera (or the active viewport's), the resolution with common sizes, and the
    pixel aspect; then the frame range (the stage's, or its own) and step, the output pattern
    with an example name, the format, the tiles, and the time limit. The resolution and camera
    are written to the first product when it has its own, else to the settings.
  - **Display:** how Hydra draws (§2.4). Each option shows the active viewport's value until
    it's changed here, which keeps it in the prim; ↺ follows the viewport again, and **Follow
    Viewport for All** clears them all. It follows the active viewport as it changes. Purposes
    show the render purpose until set, and their ↺ goes back to it.
  - **Renderer:** the renderer's settings, made from its list. Authored values are bold, and ↺
    clears one back to its default. A renderer with hints ([RENDERER_HINTS.md](RENDERER_HINTS.md)),
    as Cycles, has them in collapsible sections, one for each group, and **Show in groups**
    above them, which gives the plain list back (Settings > Renderers > Group settings).
    An option from a schema the hints name, as RenderMan's, is saved as the attribute of its
    own name (`ri:hider:minsamples`), not in the renderer's namespace, and is the renderer's
    own while it isn't authored (RENDERER_HINTS.md §7).
  - **AOVs:** the products' RenderVars. **Add** makes one under the first product from an AOV
    the renderer has (`aovNames()`, §3); for a renderer that doesn't say, it offers Hydra's
    common ones and takes any name. **Remove** (or Delete in the list) takes the selected ones
    away, as one undo step; it's off while none is selected. Right-click: **Add AOV** with the
    renderer's AOVs, and **Remove**; a right-click on an AOV that isn't selected selects it
    alone. Selecting a row does nothing else. A RenderVar the renderer can't render is shown in the
    warning color, as its renders leave it out. Light path expressions and primvars are never
    marked: no renderer lists those. The AOVs are the final render's only: the viewport always shows color.
- **Edits:** each one is an undo step on the stage's edit target.
- **Render** box, at the bottom: where jobs go, for every stage. It is app state
  (`RenderNetwork::dispatch()`, kept in usdcc.ini as `FinalRender/distribute`, `delivery` and
  `rooms`), and Render Frame and Render Animation from the menu use it too.
  - **Render on:** this instance, this instance and peers, or peers only.
  - **Scene:** how peers get it, packaged or shared (§7.3).
  - **Rooms:** the render queue rooms whose instances may take the job: all of them, or some.
  - Who can take a share now, and the **Render Frame** and **Render Animation** buttons, for the pass
    shown; above them **Render All Passes**, when the stage has any.
- **Sessions** keep which prim and which pass the panel shows.

### 5.2 Render Queue

[render_queue_panel.h](../../src/cpp/usd/include/usdcc/usd/render/render_queue_panel.h) is a side
panel. It opens when a render is queued.

- **The list:** each job, then its tasks, with their status, progress, worker and time.
- **The preview:** the newest frame, through the view transform, while **Follow newest** is on.
  Double-clicking a frame (or a tile of it) reads it from its file into the preview and turns
  Follow newest off; double-clicking a job shows its newest written frame. EXRs are read on
  another thread (`readLinearExr()`) and go through the view transform; PNGs show as they are.
- **The preview's AOV:** with more than one AOV, a list beside the frame's name picks which
  shows (by product too, when there are several). The first is what the render hands over; any
  other is read from its file: a PNG of its own, or the EXR's layer of that name (`aovSource()`).
  A product's first AOV goes through the view transform; the others are data and show without
  it, their values spread from lowest to highest over black to white when they leave 0 to 1
  (`dataDisplayImage()`). The pick stays for the frames that follow, double-clicked ones too,
  and for the next job with an AOV of that name.
- **A job's menu:** Show Newest Frame, Open in Explorer (its folder), Copy Folder Path, Cancel,
  Retry, Remove, Remove and Delete Files… (asks, then moves its files to the recycle bin and
  removes its folder once empty), Clear Ended. A queue's job: Open Output Folder (when this
  machine reaches it), Copy Output Path, Cancel, Retry, Remove.
- **A frame's menu:** Show in Preview, Show in Explorer (the file picked), Open in Default App,
  Open in Viewer (`FinalRender/imageViewer`), Copy Path, Copy Image (an EXR through the view
  transform, a PNG as it is), and **Share** (§5.5). With several files (products, PNG AOVs)
  the Open, Copy Path and Copy Image entries list each.
- **Buttons:** Cancel, Retry, Remove, Clear Ended, and Open Folder.
- **When a job is done** a toast says how many frames and how long it took ("1 h 12 m"), and its
  **Open in Explorer** (Finder, File Manager) opens the job's folder.

### 5.5 Share

A frame's **Share** lists the open chat rooms ([PEERS.md](PEERS.md) §10.1), with Everyone and
each person in them. Its dialog takes a message and whether to include the original file (its
size, and what it adds up to for a whole room, are shown). A preview always goes: the frame
through the view transform, JPEG, at most 2048 px. A file on a network drive also sends its
path. Each receiver accepts or declines before anything is downloaded.

### 5.3 Render menu

[render_menu.h](../../src/cpp/usd/include/usdcc/usd/render/render_menu.h)

| Entry | What it does |
|---|---|
| Render Frame (F12) | The current stage's default settings, at the frame the timeline shows |
| Render Animation (Ctrl+F12) | The same, for the frame range |
| Render All Passes | The frame range of each of the stage's render passes, a job for each |
| Render Settings | Opens a Render Settings panel for the current stage |
| Render Queue | Shows the Render Queue |
| Swarm | Shows the Swarm panel (§7.5) |

### 5.4 Settings > Final Render

| Key | Default |
|---|---|
| `FinalRender/renderer` | `HdStormRendererPlugin` |
| `FinalRender/outputFolder` | empty: Pictures/usdcc renders |
| `FinalRender/format` | `exr` |
| `FinalRender/width`, `FinalRender/height` | 1920 × 1080 |
| `FinalRender/timeLimit` | 0 s: until done |
| `FinalRender/node` | off: in a render queue room it joins, this instance doesn't take jobs until switched on there (Swarm panel) |
| `FinalRender/trusted` | empty: fingerprints of peers whose jobs start without asking |
| `FinalRender/askUntrusted` | on: other peers' jobs ask with a notification; off: they're declined |
| `FinalRender/jobFolders` | on: a folder for each job (§4.3) |
| `FinalRender/imageViewer` | empty: no Open in Viewer; else a program and its arguments, `{file}` and `{sequence}` (#### for the frame) filled in, the file last without either |

## 6. Python

```python
import usdcc.render as render
render.renderers()                    # [Renderer('HdStormRendererPlugin', 'GL'), ...]
job_id = render.render_frame()        # the current stage, the frame shown
render.render_animation(stage, settings="/Render/Settings", renderer="HdEmbreeRendererPlugin")
render.render_passes()                # [Sdf.Path('/Render/characters'), ...]
render.render_frame(render_pass="/Render/characters")
render.job(job_id).status             # "queued", "running", "done", "failed", "cancelled"
render.cancel(job_id)
```

The calls raise RuntimeError with the reason a job can't be made (no camera, a renderer that
can't render here). The settings themselves are attributes, set with `Usd` as any others.

With Render on set to a queue server ([RENDER_NODE.md](../in-progress/RENDER_NODE.md) §4.4), the job is the
queue's, but `render.job(job_id)` still finds it by the same id: `job.queue` names the queue,
`status` is the queue's ("queued" while it's sent, "failed" with the reason when refused),
`files` are the frames fetched here, and `cancel()` cancels it on the queue once it's queued.

### 6.1 A renderer in Python

```python
class MyRenderer(render.FinalRenderer):
    id = "com.example.my-renderer"
    name = "My Renderer"
    namespaces = ("my",)
    tiles = False
    aov_names = ("color", "depth")            # what the panel offers; () for any name

    def settings_schema(self):
        return [render.setting("my:samples", "Samples", "int", 64, minimum=1, maximum=4096)]

    def start(self, task):
        scene = task.export_scene()           # Scene: file, settings, product, camera
        ...                                   # later, on the UI thread:
        task.finished({"color": qimage})      # a float QImage per AOV; or task.failed(why)

    def cancel(self, task):
        ...

render.register_renderer(MyRenderer())        # unregister_renderer(id) in deactivate()
```

- **`task`:**
  - `frame`, `resolution`, `pixel_aspect`;
  - `region` (x, y, width, height from the top left);
  - `camera`, `render_settings`, `aovs`, `time_limit`;
  - `settings` (the authored ones, by key);
  - `render_pass`, the pass's path, empty without one;
  - `progress(fraction, state)`;
  - `active`, False once it has ended or been cancelled.
- **Images:** a whole-frame image for a tile is cut to the tile.
- **Settings:** `setting()` types are `bool`, `int`, `float`, `string`, `choice` and `color`.
- **Hosting:** [scripted_final_renderer.cpp](../../src/cpp/scripting/src/scripted_final_renderer.cpp)
  hosts the instance. Renderers from Python are removed before Python stops.

## 7. Rendering with peers

usdcc instances in the same render queue rooms ([PEERS.md](PEERS.md) §5.5: rooms of type
`render_queue`) render each other's frames and tiles. The code is
[render_network.h](../../src/cpp/usd/include/usdcc/usd/render/render_network.h); the app (`app/render_network_setup.cpp`) makes
one `RenderNetwork` and gives it every render queue room (`addRoom()` ignores chat and
broadcast rooms). An instance may be in several render queues at once.

1. **A room:** Render > **Swarm** > **Host…** a render queue, and the others **Join…** it (its
   link, or double-click it where it is found).
2. **On the render node:** tick **Takes jobs** on the room's row in the Swarm panel (Settings >
   Final Render > **Render for peers** ticks it for rooms joined from then on), and add the
   submitter's fingerprint to **Trusted peers**, or answer the notification when a job comes.
3. **On the submitting instance:** at the bottom of Render Settings, set **Render on** to
   *This instance and peers* or *Peers only*, and pick the **Rooms**. It lists who can take a share.
4. **Render:** the Render Queue's Worker column names who renders each task; the Swarm panel
   shows each instance rendering it.

### 7.1 Nodes

- **Advertising:** each instance says in each room what it can do and is doing, in the PeerState
  `org.usdcc.render/node`:
  `{renderers: [{id, name, tiles}], node, busy, schemes, passes, current?}`.
  - `passes`: it knows render passes. An older one doesn't say so, and would render the full scene.
  - `node`: whether it takes jobs in that room (its switch there).
  - `current`: `{title, scene, renderer, from, frame, fraction, startedMs, forPeer}`, the task it
    renders, a peer's (`forPeer`, `from` its name) or one of its own jobs; `busy` is whether it
    has one. Progress goes out at most twice a second; viewers count the time from `startedMs`.
  - It says it again when renderers come or go, a switch changes, or a task starts, moves or ends.
- **Workers:** each peer that says `node: true` in any room becomes one `PeerWorker` of the
  render queue, however many rooms it shares with this instance, and stops being one when it
  says otherwise everywhere or leaves them all.
- **Which tasks a node gets:** `canRun()` gives it a job's tasks only when:
  - the job may use peers;
  - in one of the job's rooms (`JobOptions::rooms`; none named: all), the node takes jobs, has
    the job's renderer and renders tiles, when the job has them, and says `passes`, when the job
    has a render pass; the tasks go through that room;
  - it hasn't declined the job.
- **Peers only:** the queue gives this instance (`LocalWorker`) none of the job's tasks, so the
  user keeps working. Such a job waits while no node can take it.

### 7.2 The protocol

Messages go on the Direct channel `org.usdcc.render/jobs`, each to one member. Files go as
transfers ([PEERS_PROTOCOL.md](../PEERS_PROTOCOL.md) §9) on `org.usdcc.render/files`.

| From the submitter | From the node |
|---|---|
| `offer {job, renderer, title, scene, frames, shared?}`: before a job's first task | `accept {job, delivery, problems?}` or `decline {job, reason}` |
| `bundle {job, hash}`, then the bundle's transfer (packaged) | `progress {job, index, fraction, state}`, at most 4 a second |
| `task {job, index, frame, resolution, region, camera, settings, aovs, values, purposes, timeLimit, display, pass?}` | `result {job, index, hash}`, then the images' transfer |
| `cancel {job, index?}`, `end {job}` | `failed {job, index, error}` |

- **Trust:** a node takes an offer without asking when it takes jobs in that room and the
  sender's verified fingerprint is trusted. Otherwise it asks with a sticky notification:
  Render, Always for *name* (which trusts the fingerprint), or Decline. In a room where it
  doesn't take jobs it declines.
- **Declining:** a declined task goes back to the queue without counting as a try
  (`TaskCallbacks::declined`). That node doesn't get the job again.
- **What travels:** a task's settings travel typed (bool, int, float, string, token, color).
  The images come back as one `.rawz` file per AOV: zlib of width, height and float RGBA,
  then the image's metadata as JSON when it has any.
- **A node that leaves:** its running task goes back to the queue, for another worker. So do
  the tasks that went through a room it left, or that closed, even while it is still a worker
  through another room.
- **On the node:** it renders one task at a time, from any submitter, with its own renderers.
  Tasks for a job whose scene hasn't arrived wait.
- **When a job ends:** the submitter sends `end`, and the node lets go of the job's scene.

### 7.3 The scene

[render_bundle.h](../../src/cpp/usd/include/usdcc/usd/render/render_bundle.h)

- **Packaged** (the default):
  - **Making it:** `writeSceneBundle()` writes the job's snapshot as `scene.usdc`, and
    `UsdUtilsLocalizeAsset` gathers every layer and asset it uses beside it, with relative
    paths. That's done once a job. An asset that doesn't resolve is left out
    (`keepWhatResolves()`, since 2026-12-01): OpenUSD fails the whole bundle when one file
    can't be copied.
  - **Sending it:** a transfer. The node's inbox keeps it by its hash, so a bundle it has already
    isn't sent again.
- **Shared:** `captureSharedScene()`, at submit, records the root layer's path, the session layer
  and the unsaved layers as USDA, and every layer and asset the stage uses, with their sizes.
  - **Checking it:** the node checks each one (`sharedSceneProblems()`):
    - a file must be there with the same size;
    - a server's asset must resolve;
    - its URI scheme must have a resolver.
  - **Opening it:** if all is well, `openSharedScene()` opens the stage from those paths, puts
    the unsaved layers' text in, flattens it as a job's snapshot is, and reloads the edited
    layers from disk.
  - **Falling back:** a node that can't use it says why in `accept`'s `problems` and gets the
    bundle instead. So does a node with one of the unsaved layers open itself, which it won't
    overwrite.
  - **Not possible:** a stage that was never saved, or that uses an anonymous layer, is always
    packaged.

### 7.4 Room types

A render queue is a peers room whose host said `type: render_queue` (PEERS.md §5.5). Its
members are usdcc instances; it has no chat in the Peers panel, which lists chat rooms only.
Debug > Peer Rooms shows every room with its raw state, this PeerState included.

### 7.5 Swarm panel

[swarm_panel.h](../../src/cpp/usd/include/usdcc/usd/render/swarm_panel.h), Render > Swarm, a side
panel.

- **Buttons:** Host…, Join…, Leave (Close for a room hosted here), Copy Link.
- **The list:** each render queue this instance is in, with its **Takes jobs** switch for this
  instance; under it, every instance in it, this one first:
  - the renderers it has (▦: renders tiles), and whether it takes jobs there;
  - Idle, or what it renders: the scene, frame, renderer and for whom, a progress bar, and the
    time it has been at it.
  - a **queue server** (RENDER_NODE.md §4.4) reads *Queue* under Takes jobs: jobs are submitted
    to it with Render on, it never takes a peer's job. Its status says whether its own machine
    renders its jobs too (`usdcc_node queue --render`) or only the nodes in the room do, and one
    that only hands jobs out lists no renderers. A queue that doesn't say reads *Queue* alone
    (`RenderQueueInfo::renders`, `SwarmSidePanel::setQueues()`; `render_queue_swarm_panel`).
- **Found:** render queues on this machine and network that this instance isn't in;
  double-click one to join. While the panel shows, usdcc looks for them on the network, as the
  Peers panel does.

### 7.6 Not done yet

- **Surviving a restart:** the queue isn't saved, and a node doesn't keep results for a
  submitter that went away; that submitter's tasks go back to its queue.
- **Output on a shared path:** nodes always send the images back; they never write the outputs
  themselves.
- **One node, one task:** a node renders one task at a time, whatever its cores or GPUs.
- **A node without a window:** every node was a usdcc instance with its window open. Built
  since: `usdcc_node`, a program of its own for machines with no screen, with a queue server
  that keeps jobs when their submitter closes and writes their frames
  ([RENDER_NODE.md](../in-progress/RENDER_NODE.md)). The two points above still hold for the app's own queue
  and for a node without that server.

## 8. Tests

`final_render_test.cpp`, in `usdcc_tests`:

| Test | What it checks |
|---|---|
| `final_render_tiles` | The tiles cover the image once; how overlaps grow and are clipped |
| `final_render_spec` | Defaults without a prim; New's prims and metadata; resolution from the settings and from the product; namespace filtering; usdcc's options; values converted to the renderer's types; setting and clearing a field |
| `final_render_roles` | Roles (§2.2): the list; writing a role in its type and the field's units (minutes as the job's seconds); reading it back in another field's type; a renderer's own attribute first; `rendererValues()` falling back to roles; clearing |
| `final_render_output_names` | Patterns, tokens, frame numbers, PNG AOV names, `productName` |
| `final_render_exr_parts` | RenderVars' `sourceType` as Hydra's names; a Cryptomatte var as its ranks; a part per AOV, read back bit for bit |
| `final_render_scheduler_tiles` | 3 frames × 6 tiles with a gradient renderer, stitched exactly; the snapshot isolated from later edits; the renderer's settings; the EXR files |
| `final_render_scheduler_retry_and_fail` | Two failures, then success; failing after three tries; Retry; Cancel; Clear Ended |
| `final_render_job_errors` | An unknown renderer; no camera; the viewport's camera added to the snapshot only; the viewport's display in every task, but the render purpose, not its purposes; the prim's display options and `includedPurposes` over it; a renderer without tiles |
| `final_render_pass_job` | A job with a render pass: its settings, renderer, names and files; the errors; the snapshot and the exported file the same as without |
| `final_render_pass_embree` | Embree leaves out what a pass removes, lit though it removes every light |
| `final_render_embree` | Embree renders a frame (with a depth AOV) without a GPU, the right way up; the same frame in 2 × 2 tiles matches it |
| `final_render_scene_export` | The stage's RenderSettings kept and named; its renderer settings; the product's size, camera and tile as `dataWindowNDC`; the frame as the time range; the renderer's touches; the snapshot left alone; settings, product and var made when there are none |
| `final_render_scene_file_renderer` | A renderer that renders whole frames from the file, in 2 × 2 tiles: cut, stitched exactly, at the frame's time; the files removed with their tasks |

Also:
- **`render_settings_panel`** (usdcc_ui_tests, [render_settings_panel_test.cpp](../../tests/render_settings_panel_test.cpp)):
  New as one undo step; the width written; Embree's settings tab written and reset; undo;
  the Render Queue listing a job and its cancelling.
- **`render_settings_panel_pass`** (usdcc_ui_tests): a characters-only pass made, listed, given its own
  renderer and settings, shown in two viewports, and undone.
- **`render_settings_panel_display`** (usdcc_ui_tests): the Display tab shows Settings >
  Viewport's values without a viewport, and the render purpose; a change is written to the
  prim, purposes as `includedPurposes`; ↺ and Follow Viewport for All clear them.
- **`render_settings_cull_backfaces_storm`** (usdcc_ui_tests): Storm renders a single-sided quad
  seen from behind, gone with Cull Backfaces, back when `doubleSided`, and kept when it faces the
  camera; the dome's map hidden, so what nothing covers is transparent. Skipped without OpenGL
  (as offscreen).
- **`python_render_api`** (usdcc_python_tests): `renderers()`; the errors; a job queued from
  settings made by script, and cancelled.
- **`rtx_native_final`, `rtx_native_final_scene`** (usdcc_python_tests,
  [rtx_native_final_test.cpp](../../tests/rtx_native_final_test.cpp)): RTX with a fake engine:
  - the prim's mode, budget and light matching reach the engine;
  - the frame read back;
  - the scene file's `omni:rtx:rendermode`, `HdrColor` var, private camera and RenderSettings;
  - a missing runtime, and an engine error;
  - a camera at a frame.
- **`vray_final_render`** (usdcc_python_tests, [vray_render_plugin_test.cpp](../../tests/vray_render_plugin_test.cpp)):
  V-Ray with the helper's fake renderer:
  - the renderer added and removed with the plugin;
  - its settings list;
  - two tiles rendered as regions by one helper and stitched exactly, with the prim's noise
    threshold.

`render_network_test.cpp`, in `usdcc_tests`: two instances in one process, joined in a room on
127.0.0.1:

| Test | What it checks |
|---|---|
| `render_network_wire_formats` | A task and its typed settings to JSON and back; an image packed and unpacked; rubbish refused |
| `render_network_bundle_and_shared` | A bundle with the scene and the texture it uses; a saved stage captured with its dependencies; a different file, a missing one and an unknown scheme found; an unsaved new stage refused; the stage opened from its paths; an unsaved layer travelling as text, and not overwritten where it's open |
| `render_network_packaged` | The node becomes a worker; 2 frames × 4 tiles, peers only, all rendered by the node from the bundle with the prim's settings, stitched exactly; no question for a trusted peer |
| `render_network_shared` | Shared: rendered with no bundle sent; with an unsaved edit, the fallback to packaged, the edit in the scene |
| `render_network_passes` | A job with a render pass goes to a node that says `passes`, and never to one that leaves it out |
| `render_network_trust_and_leaving` | An untrusted peer asks, and declined, the task waits without a try; asked and accepted, it renders; a peer that stops rendering for others leaves the queue and comes back; a node that leaves mid-task: the task goes back to the queue |

Two machines haven't been tried: the tests' instances share one process, its layers and its
renderers.

A real ovrtx or V-Ray render hasn't been checked: neither SDK is on this machine.

Storm's offscreen path needs OpenGL, which the tests' platform lacks; it was checked by hand
in the app (F12 on `test_data/materials.usda`).

## 9. Limits

- **One task at a time on this instance**, and on each node. Renderers keep their own threads busy.
- **Storm on the UI thread:** a big Storm frame holds the app up while it draws.
- **The snapshot is a flattened copy.** Big stages take a while to flatten when submitted.
- **Motion blur and shutter** come from the renderer's own settings. usdcc gives a frame's time only.
- **A failed write** fails the job; the folder must be writable.
