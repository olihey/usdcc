# Hydra Viewport Toolbox

**Removed on 2027-01-02.** usdcc used HVT from 2026-12-04 until then. The viewport draws through
OpenUSD's own tasks ([VIEWPORT_HYDRA.md](VIEWPORT_HYDRA.md), whose §4 says why), and ambient
occlusion, FXAA, HVT's outline, the lead colour and the hover outline are gone. The sharing of a
render index (§6 "Phase 5") stays, without HVT. What follows is the record of how it came in, as it was
written then: the folders `cmake/hvt`, `tools/hvt_spike` and `external/hydra-viewport-toolbox` are
gone too, and `tools/hvt_frames` is `tools/viewport_frames`.

Status: **decided on 2026-12-03: route B is the goal** (§9). **Phase 0 runs on macOS,
Windows and Linux** (2026-12-03, §6 "Phase 0 results"). Its two failures on Windows and
Linux are a bug in OpenUSD's Embree, not HVT's, tracked apart in
[#223](https://github.com/olihey/usdcc/issues/223) (§8 item 14). Extended the same day on
Windows and Linux with windows on screen, several viewports and a large stage, and on macOS
on 2026-12-04: all pass, and HVT keeps up with the engine (§6 "Phase 0, extended"). **Phase 1, the engine replaced, is
mapped** call by call, with its order of work (§6 "Route B: the engine's calls in HVT").
**Phase 1 is done on Windows, Linux and macOS (2026-12-04): the viewport draws through HVT only**,
and `UsdImagingGLEngine` has gone from it (§6 "Step 7: the engine goes"). Before it went,
Storm's frames through HVT matched the engine's byte for byte in every shading mode, display
option and view transform, and a grid of clicks picked the same prims, instances included
(§6 "Step 3: drawing", "Steps 4 to 6"). **Phase 2, ambient occlusion and FXAA as display
options, is built and checked on Windows, Linux and macOS** (2026-12-04, §6 "Phase 2").
**Phase 3, HVT's outline behind a setting, is built and checked on Windows, Linux and macOS**
(2026-12-04 and 05, §6 "Phase 3"): a native instance's outline is whole. On macOS it needed a
fix to HVT, which `cmake/hvt` carries. **Phase 4, a lead colour and a hover outline with HVT's
outline, is built and checked on macOS** (2026-12-05, §6 "Phase 4"). **Phase 5, viewports of one
stage sharing a render index, is built and checked on macOS** (2026-12-05, §6 "Phase 5"); its
OpenGL path (Windows and Linux) isn't checked yet. The rest is research and a draft plan (2026-12-02; more of HVT's sources read and an assessment added on
2026-12-03): where it isn't backed by the spike, a claim comes from HVT's sources and docs.

Autodesk's [Hydra Viewport Toolbox](https://github.com/Autodesk/hydra-viewport-toolbox)
(HVT) is a C++ library of Hydra tasks and viewport plumbing. It could give usdcc's viewport
ambient occlusion, anti-aliasing and a better selection outline, and it could replace
`SelectionOverlay`. It can't be added to the viewport as it is built today, because
`UsdImagingGLEngine` hides the render index HVT needs (§5). The draft in §6 works around
that first and replaces the engine only later, if the first step proves the library.

## 1. What it is

- **Two halves.** One simplifies driving Hydra without `UsdImagingGLEngine`: a `FramePass`
  owns a camera, a task list, render buffers and lights, and several passes can be layered,
  from different render delegates if wanted. The other adds rendering features Hydra
  doesn't have.
- **Dependencies:** OpenUSD only. The library links `hd`, `hdx`, `hdSt` and `usdImaging`.
  Vulkan is optional and off by default. Tests need gtest, glew and SDL2, which we wouldn't
  build.
- **OpenUSD version:** its CMake project is version 0.26.08.0 and its vcpkg manifest pins
  OpenUSD 26.8, the release usdcc builds with. `-DOPENUSD_INSTALL_PATH=<install>` builds it
  against an existing install.
- **Language and build:** C++17, CMake 3.26+, a shared library by default
  (`BUILD_SHARED_LIBS`), warnings as errors by default (`ENABLE_WARNINGS_AS_ERRORS`).
- **Backends:** its tasks are written against Hgi, so they follow Storm's backend: OpenGL
  on Windows and Linux, Metal on macOS.

## 2. Maintenance and licence

Read from the repository on 2026-12-02.

| | |
|---|---|
| Owner | Autodesk; the top contributors' handles are Autodesk's |
| Created | 2025-04-02 |
| Last commit | 2026-11-27 |
| Commits | 279 in total; 8 to 26 a month in the months sampled, 17 in November 2026 |
| Contributors | 31 |
| Pull requests merged | 198 |
| Tags | `v0.25.11.0`, `v0.26.05.0`; none for 26.08; one GitHub release (2026-01-21) |
| Public issues | 2, both open |
| Stars | 38 |

- **Actively maintained**, and following OpenUSD's development branch: recent commits add
  guards for `HD_API_VERSION >= 111`, while our 26.08 install has 103.
- **Older releases are kept working.** The sources guard on `PXR_VERSION <= 2508` and on
  `HD_API_VERSION < 112` (`framePass.cpp`), so 26.08 is inside the range `main` handles
  today. How long that lasts is Autodesk's choice.
- **No tag for 26.08.** The tags stop at `v0.26.05.0`, although the CMake project says
  0.26.08.0. We would pin a commit on `main`.
- **Pre-1.0.** The API still changes: a commit of 2026-11-09 removed the static `New()`
  factories. Pin a commit and expect work at each bump.
- **Little use outside Autodesk is visible.** Two public issues in twenty months, and the
  commit messages carry Autodesk's internal ticket numbers. Part of the code serves "Flash",
  a render delegate that isn't public.
- **Some paths need Autodesk's OpenUSD fork** (`ENABLE_ADSK_OPENUSD_PENDING`, off by
  default). It appears in the frame pass, the Hgi instance, the render index proxy, task
  creation, geometry and the SSAO task. Read on 2026-12-03, what is lost without it:
  - **SSAO: nothing that matters.** One line differs, the depth texture's declaration with
    its type and format.
  - **Presenting through `HgiPresent`**, straight to a window or to an interop handle.
    Without the fork HVT presents with the stock `HdxPresentTask` (`dstApi`,
    `dstFramebuffer`), the task `UsdImagingGLEngine` uses.
  - **The depth compare function when layers are composited** (`_GetDepthCompositing`).
  - **`SetFraming()` and `SetCameraPath()` on the render index**, which stock OpenUSD
    doesn't have.
  - **Smaller things:** `Hgi::CreatePlatformDefaultHgi()` (without it OpenGL on Windows and
    Linux and Metal on macOS, by name, which is what we use), a screen size for the OIT
    resolve task, the AOV visualisation's link to the present task, one argument of a
    material data source, and a way to hand Hgi to a render delegate before 26.08.

  By this reading route A loses nothing, and route B loses the two middle items.
- **Contributing needs a signed CLA**, sent by email. Fixes we need upstream cost that
  once.

**Licence: Apache-2.0**, for the code, the shaders and the one bundled image (`matcap.png`,
with its own Apache-2.0 notice). There is no `NOTICE` file.

- It fits the standard BSD-3-Clause release, as qwindowkit and Cycles do.
- It fits the GPL-3.0 configuration: Apache-2.0 is compatible with GPL-3.0.
- It needs what every dependency needs: the licence text in `licenses/`, an entry in
  `SOURCES.txt`, and a line in both audits.

Not legal advice: the reading is ours, from the texts.

## 3. What usdcc's viewport does today

- **One `UsdImagingGLEngine` per viewport window**, drawing into an OpenGL framebuffer of a
  `QWindow` ([hydra_viewport_window.cpp](../../src/cpp/usd/src/hydra_viewport_window.cpp)).
  On macOS Storm renders with Metal and Hydra composites into that framebuffer
  ([MACOS.md](../MACOS.md) §3).
- **No Hydra tasks of our own.** Everything Hydra draws comes from the engine's fixed task
  list.
- **The selection's Outline and Wireframe styles** are `SelectionOverlay`: a second,
  Storm-only engine draws the selection into a mask, and two OpenGL shader passes turn the
  mask into lines ([VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md) §3). About 500 lines. It
  populates the stage a second time, and an outline can be cut where another instance of
  the same prototype covers it (§7 there).
- **Hidden Line** is two engine renders.
- **The grid, gizmos and HUD** are our own shaders, drawn after Hydra.
- **Not there:** ambient occlusion, anti-aliasing, shadows, a hover highlight (decided
  against), bounding boxes (decided against).
- **Two more engines** exist outside the viewport: the Material Editor's preview, which is
  a `HydraViewportWindow` too, and `HydraFinalRenderer`.

## 4. What HVT offers

| HVT feature | usdcc today | Use for usdcc |
|---|---|---|
| **Selection outline** (`OutlineManager`): edges from prim-ID buffers; separate colours for selected, lead, hover and on-top prims; per-instance outlines; soft edges and an optional blur | `SelectionOverlay` | **Replaces it.** Adds a lead colour, hover and outlines for single instances. Its line width is bounded by a 3×3 or 5×5 kernel, where ours is a free width in pixels. Storm only: the tasks turn themselves off on other delegates |
| **Ambient occlusion** (`SSAOTask`): amount, sample radius, sample count, blur | Nothing | **New.** The largest visible gain for Storm |
| **FXAA** (`FXAATask`) | Nothing | **New.** Cheap anti-aliasing after the render |
| **MSAA** switches (`enableMultisampling`, `msaaSampleCount`) | Not reachable through the engine | New, but only once HVT drives the main pass (§6 route B) |
| **Weighted blended transparency** (`WbOitRenderTask`) | Storm's linked-list OIT | An optional faster mode. No volumes, no MSAA |
| **Shadows** (`SetEnableShadows`, `SetShadowParams`) | Nothing | New with route B. A subclass of our engine can reach the same switch without HVT (§8 item 6) |
| **Layered frame passes**, from different render delegates | Only the selection overlay, by hand | With route B: Storm's guides, wireframe and outline over Cycles, Arnold or MoonRay. Planned in [VIEWPORT_LAYERS.md](../in-progress/VIEWPORT_LAYERS.md), blended by usdcc instead |
| **Several views on one render index** (`PickViewParams`) | Each viewport window populates the stage again | With route B: one population for all viewports of a stage. Matters on the 100k-prim stages the Outliner work targeted |
| **Scene index filters**: bounding box, wireframe, display style override | Shading modes through `drawMode` | Heavy prims as boxes; wireframe for the selection only. Scene indices need no frame pass, but our engine has no hook to append one |
| **Tiled rendering** (`TileIterator`) with margins for screen effects | Nothing | Storm images larger than a render buffer, for playblasts |
| **Matcap** shader and image | Nothing | A possible shading mode. Only the resources were seen; how it is switched on was not checked |
| **AOV visualisation** (`VisualizeAovTask`) | The options menu's AOV ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §8) | Depth, normals and IDs in the viewport. Not used: our own `AovPictureTask` draws them, §8 there says why |
| **Pageable buffers** | Nothing | Paging geometry to disk. Not needed now |
| **Gizmo and grid helpers** (`CreateGrid`, `CreateAxisTripod`, manipulator files) | Our own | Not needed: ours are further along |
| **Flash picking and outline tags** | — | For Autodesk's own delegate. Not for us |

## 5. Why it can't simply be added

HVT's entry point is `FramePassDescriptor::renderIndex`, an `HdRenderIndex*`. Every task it
creates lives in that render index.

In OpenUSD 26.08 `UsdImagingGLEngine` no longer has a render index a caller or a subclass
can reach. It holds an `HdPluginRendererUniqueHandle`, whose `HdRenderer` interface has no
accessor for it, and the adapter behind it keeps `_renderIndex` private
(`hd/renderDelegateAdapterRenderer.h`). A subclass reaches the task controller scene index
and `_Execute(params, taskPaths)`, which is enough to run a different list of the engine's
own tasks, but not to add HVT's.

So HVT's tasks can't join the engine's pipeline. Either they run in a render index of our
own beside it, or HVT replaces the engine.

## 6. Integration draft

### Route A: a post pass beside the engine (recommended first)

Keep `UsdImagingGLEngine` for the beauty pass. Replace `SelectionOverlay`'s second engine
with a Storm render index we own, and run an HVT `FramePass` on it.

- **Sharing the GPU device.** Both get the same Hgi, through
  `UsdImagingGLEngine::Parameters::driver`, so textures can pass between them.
- **Inputs.** The engine's colour and depth, as `HgiTextureHandle`s from
  `GetAovTexture()`, handed to the frame pass as `RenderBufferBindings`
  (`GetRenderTasks(inputAOVs)`). The engine's own presentation is turned off.
- **Tasks of the pass:** the outline's prim-ID passes over the selection, SSAO, FXAA,
  present into the viewport's framebuffer.
- **Unchanged:** renderer switching, renderer settings, picking, colour management, the
  grid, gizmos and HUD, the Material Editor's preview and the final renderer.
- **Cost that stays:** the stage is populated a second time, as it is for the overlay
  today. SSAO and FXAA only read textures, so they may not need the population at all,
  only the outline does. Not checked.
- **Draw order.** The outline is drawn inside the pass, so before the grid and the light
  and camera gizmos, where `SelectionOverlay` draws after the grid (§8 item 9).
- **For other renderers:** the pass is Storm, so the outline still works over Cycles or
  Arnold. SSAO over a path tracer's image makes no sense and is switched off there.

### Route B: HVT instead of the engine (decided, §9)

`HydraViewportWindow` drives `hvt::ViewportEngine` and one or more frame passes directly.

- **Gained:** MSAA, shadows, layered passes over other renderers, one render index for all
  viewports of a stage, a place to append our own scene indices.
- **To rebuild**, all of which the engine does for us now: switching the renderer plugin,
  renderer settings and commands, pause and resume, the render settings prim, purposes,
  complexity and draw modes, picking resolved back to USD paths and instances, dome light
  visibility, the OCIO view, render stats, and the Metal-to-OpenGL composite on macOS. The
  viewport window calls 26 different methods of the engine.
- **Not a small step.** It touches the 2,500-line viewport window and every doc under
  `VIEWPORT_*.md`.

### Route B and the gizmos, grid and HUD

Read from `hydra_viewport_window.cpp`, `viewport_overlay_renderer.h` and HVT's
`framePass.h` and `taskCreationHelpers.cpp` on 2026-12-03.

- **Their drawing stays as it is, in OpenGL.** The tools' gizmos, the light and camera
  gizmos, colliders, overlays, peer presence, the grid and the HUD are lines and triangles
  built on the CPU, drawn by `ViewportOverlayRenderer` into the viewport's OpenGL
  framebuffer after Hydra's frame. None of it calls the engine.
- **They need Hydra's colour and depth in that framebuffer.** The grid and the light and
  camera gizmos depth-test against the scene, and `drawnDepthAt()` reads the depth back.
  HVT presents with the stock `HdxPresentTask`, as the engine does, so both should arrive
  the same way, the Metal-to-OpenGL composite on macOS included. Phase 0 shows it.
- **Picking is rebuilt.** `pickPrim()` calls `TestIntersection()` and compares the hit
  point's depth with a light or camera gizmo's. `FramePass::Pick()` runs the stock
  `HdxPickTask`, which gives a hit point too, so the comparison can stay. The tools only
  call `ToolContext::pickPrim` and don't change.
- **The effects don't reach them.** Ambient occlusion, FXAA and MSAA run inside the pass.
  The gizmos aren't darkened, and get no more anti-aliasing than today.
- **The depth they test against has to be chosen** once passes are layered (§8 item 10),
  and Hidden Line's two renders with a pushed-back depth are rebuilt.
- **Several views on one render index don't touch them:** each window builds its gizmos
  from the stage.
- **OpenGL stays.** Route B removes neither the OpenGL framebuffer nor, on macOS, the
  composite into it. Leaving OpenGL would mean the overlay drawing rewritten against Hgi
  and a Metal or Vulkan surface for the window; HVT's path for presenting to a window is
  behind the fork flag (§2).
- **Not planned:** the gizmos as a frame pass of their own in Hydra. It would give them
  MSAA, and cost a rewrite of working code, the faint pass through geometry and the
  constant pixel widths included.

### Route B: the engine's calls in HVT

Phase 1's map, made on 2026-12-03 from `hydra_viewport_window.cpp`, `selection_overlay.cpp`,
`viewport_render_params.cpp`, OpenUSD 26.08's `usdImagingGL/engine.h` and HVT's
`framePass.h`, `basicLayerParams.h`, `viewportEngine.h`, `renderIndexProxy.cpp` and
`taskCreationHelpers.cpp`. Read, not built: each line is what to write, not what works.

**Who owns what.** Per viewport: a `RenderIndexProxy` (render delegate and render index,
made by `ViewportEngine::CreateRenderer()`), the scene index chain on it, and one
`FramePass`. The stage's scene index is ours to make, so it is the natural place for our own
filters. Anything HVT doesn't wrap goes straight to the render delegate,
`GetRenderIndex()->GetRenderDelegate()`.

| The viewport calls on the engine | With route B |
|---|---|
| `UsdImagingGLEngine(Parameters{rendererPluginId})`, `SetRendererPlugin`, `GetCurrentRendererId` | `CreateRenderer()` with the plugin's name; a switch makes the proxy, scene index and pass anew (the engine does the same inside). We keep the id |
| `GetRendererPlugins`, `GetRendererDisplayName` | `HdRendererPluginRegistry` directly, as the engine does |
| `Render(root, params)`, once a stage is populated | `UpdateUSDSceneIndex(stageSceneIndex, time)`, then `FramePass::Render()`. **The population bug goes** (the comment in `setStage()`): `UsdImagingStageSceneIndex::SetStage()` swaps the stage without making the engine anew |
| `SetRenderBufferSize`, `SetRenderViewport` | `FramePassParams::renderBufferSize` and `viewInfo.framing`. Render scale stays ours |
| `SetCameraState(view, projection)` | `viewInfo.viewMatrix`, `projectionMatrix`, `cameraPosition` |
| `SetLightingState(lights, material, ambient)` | `viewInfo.lights`, `material`, `ambient`; HVT's `LightingManager` makes them Sprims as the engine does |
| `params.drawMode` (the shading modes) | `FramePassParams::collection`'s repr (`refined`, `wire`, `wireOnSurf`, `points`, flat or smooth), as the engine maps them |
| `params.complexity` | The refine level in a display style scene index of our chain: OpenUSD's `HdsiLegacyDisplayStyleOverrideSceneIndex` (the engine's) or HVT's `DisplayStyleOverrideSceneIndex` |
| `params.showGuides`, `showProxy`, `showRender` (purposes) | `FramePassParams::renderTags` |
| `params.cullStyle`, `enableLighting`, `enableSceneMaterials`, `wireframeColor`, `overrideColor` | `FramePassParams::renderParams`, an `HdxRenderTaskParams`: the same fields the engine fills |
| `params.enableSceneLights` | A light pruning scene index in our chain, as the engine has (`HdsiPrimTypeAndPathPruningSceneIndex`) |
| `params.clearColor` | `backgroundColor`, `clearBackgroundColor`, `clearBackgroundDepth` (Phase 0) |
| `params.colorCorrectionMode`, `ocioDisplay`, `ocioView`, `ocioColorSpace` | `FramePassParams::colorspace` for the mode. **HVT leaves OCIO's display, view and colour space empty** and its commit function sets only the mode and the AOV, so we set them on the colour correction task through `TaskManager` and they stay. The present task's colour spaces follow the mode (`taskCreationHelpers.cpp`), which is where the brighter frame of §6 "Phase 0, extended" is to look for |
| `params.highlight`, `SetSelectionColor`, `SetSelected` | `enableSelection`, `selectionColor`; the selection into the `UsdImagingSelectionSceneIndex` that `CreateUSDSceneIndex()` returns, as the engine does on scene indices |
| `SetRendererAov(color)`, `GetAovRenderBuffer` | `visualizeAOV` / `renderOutputs`; `FramePass::GetRenderBuffer()` for `checkColorBuffer()` |
| `TestIntersection(pickParams, …)` | `FramePass::Pick()` with `resolveNearestToCamera`. **Hits come back as render index paths:** we map them to USD paths and instances ourselves, from the hit prim's `HdPrimOriginSchema`, as the engine does inside. About 50 lines, and the one place a mistake picks the wrong prim |
| `SetRendererSetting`, `GetRendererSetting`, `domeLightCameraVisibility` | The render delegate's `SetRenderSetting` / `GetRenderSetting` |
| `GetRendererCommandDescriptors`, `InvokeRendererCommand` | The render delegate's `GetCommandDescriptors` / `InvokeCommand` |
| `Pause`/`Resume`/`Stop`/`RestartRenderer`, `Is…Supported` | The render delegate's, by the same names |
| `IsConverged` | Our `enabledTasksConverged()` (Phase 0: HVT's never says yes for Storm) |
| `GetRenderStats` | The render delegate's `GetRenderStats()` |

**What gets simpler.**

- **Color By** (`primvar_color_filter.h`) now reaches the engine's render index through
  `HdSceneIndexPluginRegistry`'s callback and a thread-local claim. With our own chain it is
  appended where the chain is made, and the claim goes.
- **A new stage** no longer makes the engine anew (above), and neither does the shader
  cache workaround that follows it in the same file, if `SetStage()` empties that cache too
  (to check).
- **`SelectionOverlay`'s second engine** becomes a second `FramePass` on the same render
  index, then `OutlineManager` (phase 3); no second population.

**What stays an engine for now.** `HydraFinalRenderer` (render settings prim, several
AOVs, framing, no window) works and needs none of route B's gains. It moves last, if at all.

**Order of the work** (route B, phase 1):

1. **HVT in usdcc's build** on all five CI platforms: the submodule question first (§8
   item 13), the output directory variables, the shaders shipped beside the program, the
   licence files. No code uses it yet.
2. **A class of ours over HVT** (`ViewportHydra`, say) with the methods the window uses,
   so `HydraViewportWindow` changes in one place. Behind an environment variable
   (`USDCC_VIEWPORT_HVT=1`) while both paths exist.
3. **Drawing:** stage, time, camera, lights, shading modes, purposes, complexity, culling,
   background, render scale. Done when the window's image tests pass with it, and a frame of
   each shading mode matches the engine's.
4. **Colour:** sRGB and OCIO the same as the engine's; the display-referred check. Done
   when engine and HVT frames compare within a pixel's rounding.
5. **Selection and picking**, instances included: VIEWPORT_SELECTION.md's tests.
6. **Renderers:** switching, settings, commands, pause and resume, stats, convergence; Color
   By in the chain.
7. **The engine goes from the viewport**, and the variable with it.

### Step 2: ViewportHydra

Done on 2026-12-03 on Windows, and on 2026-12-04 on Linux (WSL).

- **`src/cpp/usd/src/viewport_hydra.h`**: `ViewportHydra`, the window's calls on Hydra.
  There are two kinds, made by `makeViewportHydra()`:
  - `UsdImagingGLEngine`, every call passed on. This is the default.
  - HVT, when `USDCC_VIEWPORT_HVT` was 1 (read once; gone with the engine in step 7). It owns its own Hgi, a render index
    (`CreateRenderer`), UsdImaging's scene indices (`CreateUSDSceneIndex`, made at the first
    frame, as the engine populates at its first `Render()`; since step 3 the engine's chain
    instead) and one frame pass.
  
  `HydraViewportWindow` changed only where it called the engine. Its member keeps the name
  `m_engine`. Plugin lists and display names stay the engine's static functions.
- **The same Hydra params as the engine.** The engine's render params become Hydra's (the
  repr, the render tags, the render task's params) through `UsdImagingGLEngine`'s own static
  helpers. They are protected, so they are reached through a class derived from the engine
  that is never made. So both kinds get the same params from the same input.
- **HVT's frame pass**, frame by frame:
  - It presents into whichever framebuffer is bound, read from `GL_DRAW_FRAMEBUFFER_BINDING`.
  - It clears colour to `params.clearColor` and depth to 1.
  - It takes the colour correction mode from the params, and sets OCIO's display, view,
    colour space and look on HVT's colour correction task, which leaves them empty.
  - Selection goes through UsdImaging's selection scene index. Picking uses
    `FramePass::Pick` with `resolveNearestToCamera`; the scene index sits at the render
    index's root, so the hit paths are the stage's.
  - It counts as converged when its enabled tasks have converged.
  - Renderer settings, commands, pause and stats go straight to the render delegate.
  - A renderer switch remakes the render index; the scene index and the frame pass follow at
    the next frame.
- **Checked on Windows (RTX 4090):**
  - All 466 headless tests pass on both paths. They have no GL, so they don't draw.
  - The app ran on both paths with a check script. It opened `cube_and_sphere.usda`, saved
    the viewport's frame, selected the ball, clicked on the box, and switched to Embree and
    back.
  - With HVT, **Storm's frames are byte-identical to the engine's**, with and without the
    selection.
  - The click picks `/World/Box` on both paths, and the renderer switches both ways.
- **Checked on Linux (WSL, Ubuntu 24.04, GCC 13; the RTX 4090 through Mesa's d3d12):**
  - It builds with no warnings.
  - `usdcc_tests` passes on both paths, under Xvfb.
  - The same check ran in the app on WSLg's display, without the click. The Linux build
    has no PySide, so the script waits by calling `QCoreApplication::processEvents`
    through ctypes.
  - Storm's frames with HVT are again byte-identical to the engine's, with and without the
    selection, and the renderer switches both ways. The same coding error is logged at the
    switch.
- **Found, for the next steps:**
  - **Embree's lights (step 3).** The engine's Embree is lit by the stage's distant light;
    HVT's is lit by the viewport's default lights. Grid lines over Embree's geometry show
    on both paths, where the ground plane is in front of it (the test stage's prims sit
    centred on the ground). Not #223, which hides the grid over Embree's background.
  - **A coding error on each renderer switch (step 6):** "Did not find appSceneIndices
    instance". Once any `UsdImagingGLEngine` exists in the process (the line-style
    `SelectionOverlay` has one), the scene index plugin it registers runs for every new
    render index, HVT's too, and finds no engine for it. It is harmless, but it is logged as
    an error.
  - **Not done yet** (complexity, dome lights, Hidden Line and Embree's lights were then
    done in step 3, these two and the coding error in steps 5 and 6):
    - instance picking (step 5);
    - Color By in HVT's render index. It should arrive the way it does for the engine, since
      the render index is made inside the window's `PrimvarColorClaim`, but this is not
      checked yet (step 6).
- **Checked on macOS (Apple silicon, Storm on Metal composited into OpenGL), 2026-12-04:**
  - It builds with no compiler warnings, HVT included.
  - `usdcc_tests` (466) and `usdcc_ui_tests` (403, offscreen) pass on both paths.
  - The same check as on Windows ran in the app on screen, with a test profile: Storm's
    frames with HVT are **byte-identical** to the engine's, with and without the selection
    and after switching back from Embree. The click picks `/World/Box` on both paths, the
    renderer switches both ways, and HVT's shaders are found.
  - The same coding error is logged once per renderer switch. Embree with HVT is lit by
    the default lights, as on the other platforms.

### Step 3: drawing

Done on Windows, on Linux (WSL) and on macOS on 2026-12-04.

- **The engine's scene index chain, not `CreateUSDSceneIndex`.** HVT's function makes
  UsdImaging's chain with no display style, and it draws unloaded prims as boxes.
  `HvtHydra::createScene()` now chains the scene indices as OpenUSD 26.08's engine does
  (`engine.cpp`):
  - UsdImaging's chain (`UsdImagingCreateSceneIndices`), unloaded prims hidden as the
    engine hides them;
  - after the stage scene index, an `HdsiPrimTypeAndPathPruningSceneIndex` on the light
    types, for Scene Lights;
  - after the chain, `HdsiLegacyDisplayStyleOverrideSceneIndex` (complexity's refine level,
    the cull style), `HdsiDomeLightCameraVisibilitySceneIndex` and
    `HdsiSceneMaterialPruningSceneIndex` (Scene Materials).

  Before each frame, `applySceneParams()` sets on them what the engine sets:
  - the refine level, from the engine's complexity table;
  - the cull style;
  - scene materials on or off;
  - the light predicate, when Scene Lights changes;
  - the dome light's camera visibility, from the delegate's render setting.

  Left out, because the viewport doesn't use them: the engine's prefix path pruning (no
  excluded paths), its root overrides (no root transform), its legacy render settings, and
  its scene globals (no render settings prim; the camera is the window's).
- **The skydome task for Storm.** HVT can make `HdxSkydomeTask` but leaves it out of its
  default tasks. Without it, a dome light lit the scene but its texture wasn't drawn behind
  the geometry. `createFramePass()` makes the frame pass as `ViewportEngine::CreateFramePass`
  does and, for Storm, inserts the skydome task before the first render task. That is where
  the engine's task controller puts it.
- **Built-in lights for other renderers.** For a renderer other than Storm, both make the
  viewport's lights distant lights with intensity 15000, angle 0.53 and no shadow. The
  engine gives them the light's own transform. HVT multiplies it by the camera's
  (`UpdateCameraLightTransform`), so its lights turned with the camera and Embree was lit
  differently. `HvtHydra` multiplies each one by the view matrix first, which cancels the
  camera's.
- **Checked on Windows (RTX 4090):**
  - A check script opened a stage made for it. The stage has:
    - a Catmull-Clark cube;
    - a cube with a material;
    - two single-sided planes, one facing away;
    - guide, proxy and render prims;
    - a distant light.
  - The stage and the script are in [`tools/hvt_frames`](../../tools/viewport_frames/README.md);
    `run.py` runs both paths and compares them.
  - The script set each option through the viewport's own options menu. It arms a timer
    before clicking the menu button; the timer triggers the entry by its objectName, then
    closes the menu. After each option it saved a frame on each path. Each option was
    checked to change the frame.
  - **Storm with HVT: 19 frames out of 19 are byte-identical to the engine's.** They cover:
    - the base frame;
    - the four other shading modes (Flat, Wireframe on Shaded, Wireframe, Hidden Line);
    - complexity Medium, High and Very High;
    - each purpose;
    - Scene Lights, Camera Light and Dome Light;
    - Scene Materials;
    - Cull Backfaces;
    - render scale 50 %;
    - a selection;
    - the base frame again after all of these.
  - **Embree with HVT: 5 frames** (base, Scene Lights, Scene Materials, guides, complexity
    High) each differ from the engine's in at most 155 pixels. All of them lie along one
    grid line where it meets the subdivided cube's edge: where the ground plane cuts
    through geometry, the line's depth nearly equals Embree's, and its dotted pieces land
    on different pixels in each run. Not #223: that hides the grid over Embree's
    background, on both paths alike, so it doesn't show in this comparison. The macOS run,
    where #223 doesn't occur, differs in the same place (below). Before the light fix,
    700,000 pixels differed.
  - `usdcc_tests` and `usdcc_ui_tests` (403 tests, 5447 checks) pass on both paths. The
    window's tests run offscreen, without GL, so they don't compare images. The frame
    check above is the image comparison.
  - The window has to be the same size in both runs. The check script sets the window's
    geometry before it opens the stage; otherwise the saved layout made the viewport 60
    pixels taller in one run than in the other.
- **Checked on Linux (WSL, Ubuntu 24.04, GCC 13; the RTX 4090 through Mesa's d3d12):**
  - **The first build failed with GCC:** OpenUSD's `hd/retainedDataSource.h` doesn't compile
    as C++20 there (a constructor written as `HdRetainedTypedSampledDataSource<bool>(…)`).
    The light pruning's input args now use usdcc's `fixed_data_sources.h`, as the rest of
    usdcc does. After that it builds with no warnings.
  - `usdcc_tests` and `usdcc_ui_tests` pass on both paths, under Xvfb.
  - The frame check needs PySide, so the WSL clone got the Linux PySide and libclang that
    `tools/build_pyside.py` had built earlier in another clone there. It ran on WSLg's
    display with `QT_QPA_PLATFORM=xcb`. **Storm: 19 frames out of 19 are byte-identical to
    the engine's.** Embree's 5 differ from the engine's in at most 132 pixels, on the same
    grid line as on Windows (the grid meeting geometry, not #223). Each option changes the frame here too.
- **Checked on macOS (Apple silicon, Storm on Metal composited into OpenGL), at the Linux
  fix's commit:**
  - It builds with no compiler warnings.
  - `usdcc_tests` (466) and `usdcc_ui_tests` (403, offscreen) pass on both paths.
  - The frame check ran on screen as on Windows; `compare_frames.py` ran from a Python with
    Pillow and NumPy, which the system's Python lacks. **Storm: 19 frames out of 19 are
    byte-identical to the engine's.** Each option changes the frame, and the base frame
    after all of them is the first one again.
  - **Embree's 5 frames** differ from the engine's in at most 195 pixels (10 for complexity
    High). They are the grid's axis lines and one grid line where the ground plane cuts
    through the subdivided cube: dotted pieces of line whose depth nearly equals Embree's,
    which land on different pixels in each run. The geometry and its lighting match, so the
    light fix holds on Metal too. On macOS #223 is hidden (§8 item 14): the grid shows over
    Embree's background. The difference is in the same place as on Windows and Linux.
  - In the logs: the known "appSceneIndices" error at each renderer switch on the HVT path,
    and one "Calling method on HdChangeTracker that requires emulation" error on the
    engine's path, not HVT's.
- **Hidden Line's frame matches**, so its two passes need nothing from HVT. The items left
  open then (instance picking, Color By, the coding error at a renderer switch) were done
  in steps 5 and 6.

### Steps 4 to 6: colour, selection and picking, renderers

Done on Windows and on Linux (WSL) on 2026-12-04, in the last commit with both paths
("steps 4 to 6"), and on macOS the same day.

- **Colour (step 4) needed no code of its own.** Step 2 already gave HVT's colour
  correction task the engine's mode and OCIO's display, view, colour space and look. The
  check (below) shows each view transform the same as the engine's, and the display-referred
  check (`checkColorBuffer()`) reads the colour AOV's format from the frame pass as it read
  it from the engine.
- **Picking instances (step 5).** A pick hit's path was the render index's: for a native
  instance, the prototype's prim under the instancer; for a point instancer's prototype,
  the prototype. The engine resolves it with `HdxPrimOriginInfo::FromPickHit()` on the
  terminal scene index and takes its full path. `HvtHydra::pick()` now does the same, so a
  click picks what it picked with the engine: the instance proxy for a native instance
  (`/World/InstA/Geo`), the prototype for a point instancer (`/World/Scatter/Protos/Ball`).
  What usdcc's selection then makes of it is VIEWPORT_SELECTION.md's. The highlight of a
  selected instance, native or point, was already the same.
- **Picking with a renderer other than Storm.** Storm draws the pick region again
  (`HdxPickTask`), with the matrices the pick gives. Any other renderer is picked in the id
  and depth AOVs of its last frame (`HdxPickFromRenderBufferTask`), which finds the pick
  region in them through the camera and the framing in the pass's render params. The frame
  pass puts those in when it draws, so `preparePass()` keeps them when it fills the render
  params from the engine's, which have neither: without the camera the task hits nothing,
  and a click selected nothing with any of them (fixed 2026-12-10; a 7 by 7 grid of clicks
  then picked the same with Embree as with Storm).
- **Renderers (step 6).**
  - Switching, settings, commands, pause, stats and convergence go to the render delegate,
    as since step 2. The check reads Embree's settings through the viewport's Python API
    on both paths: the same keys and values.
  - **Color By** is in HVT's render index as it was in the engine's: the window makes the
    render index inside its `PrimvarColorClaim`, and the scene index plugin registry adds
    the filter there (phase 5 made it the last index of the viewport's own chain and dropped
    the claim: "Phase 5" below). Checked with a float primvar on a ramp and with `displayColor`, on
    Storm and on Embree.
  - **The coding error at a renderer switch** ("Did not find appSceneIndices instance",
    step 2) is caught: `makeRenderer()` holds a `TfErrorMark` around `CreateRenderer()` and
    erases that error only. Any other error made there is still reported.
- **The check** (`tools/hvt_frames`, extended): the stage has two native instances, a point
  instancer of three spheres and a float primvar on the Catmull-Clark cube. The script opens
  another stage first, so the frames are drawn after a change of stage, and then adds to
  step 3's frames: each view transform the options menu offers, the two instancers
  selected, a 16 × 10 grid of clicks with what each one selected, Color By on two primvars,
  and with Embree two view transforms, Color By and its renderer settings. Run with the
  default OCIO config and again without one (Hydra's sRGB).
- **Checked on Windows (RTX 4090), engine against HVT, before step 7:**
  - **Storm: 28 frames out of 28 are byte-identical** with the default OCIO config. Besides
    step 3's 19: the other stage's, the three other view transforms (ACES 1.0 SDR Video,
    Un-tone-mapped, Raw), both instancers selected, Color By on both primvars, and the base
    frame at the end. **Without a config, 25 out of 25:** sRGB offers only Raw besides the
    default, and that run had no other stage first.
  - **The clicks: 160 out of 160 select the same**, 34 of them on a prim (each kind of prim
    on the stage, the instances included).
  - **Embree:** its 20 renderer settings are the same. Its 8 frames differ from the
    engine's in at most 184 pixels, where the grid cuts through geometry, as in step 3
    (not #223).
- **Checked on Linux (WSL, the same GPU through Mesa's d3d12), with OCIO:** the same 28
  Storm frames byte-identical, the 160 clicks the same, Embree's settings the same, and its
  frames within 134 pixels on the grid line.
- **Checked on macOS (Apple silicon, Storm on Metal composited into OpenGL):**
  - It builds with no compiler warnings.
  - `usdcc_tests` (466) and `usdcc_ui_tests` (403, offscreen) pass on both paths.
  - **With OCIO:**
    - **Storm: 28 frames out of 28 are byte-identical** to the engine's.
    - **The clicks: 160 out of 160 select the same**, 23 of them on a prim.
    - **Embree's 20 settings are the same.**
  - **Without a config: the 26 Storm frames are byte-identical.** That is Windows' 25 plus
    the other stage's frame, which this run had.
  - **Embree:** its 8 frames differ from the engine's in at most 198 pixels, where the grid
    cuts through geometry. One of them, on the red axis line beside the sphere, differs by
    182 levels; the rest by 31 at most.
  - **Seen only at this commit: HVT's Embree didn't converge.** In each of the three runs
    without OCIO, one or more Embree frames never reported converged, so the script's
    90 s wait ran out on them. Two of the runs hit `run.py`'s 420 s timeout.
    - The engine's path never did this, and HVT's run with OCIO didn't either.
    - Started fresh and switched to Embree, all four combinations converged in 4 to 6 s.
    - It didn't happen in four runs at step 7's commit (below). No cause was found. One
      candidate: the fork's Embree restarts a pass whenever another pass has used the same
      renderer in between (`passActivated` in `hdEmbree/delegate/renderPass.cpp`).
- **Fixed in the check script:** the viewport shows the current stage; a second stage opened
  beside the first doesn't become it, so the script makes it current and closes the first.
  It also takes the viewport that shows the stage rather than the active one: the test
  profile had kept a second viewport, hidden in a tab, where nothing draws.

### Step 7: the engine goes

Done on 2026-12-04.

- `EngineHydra` and `USDCC_VIEWPORT_HVT` are gone; `makeViewportHydra()` makes `HvtHydra`.
  `UsdImagingGLEngine` stays in the viewport's code only for its static helpers (the render
  params, the plugin list and names, the default renderer) and in `SelectionOverlay`'s mask
  pass and `HydraFinalRenderer`, which are not the viewport's frame.
- **A new stage keeps Hydra.** The engine populated from a stage once, so `setStage()` made
  a new one, render delegate and all. `HvtHydra::preparePass()` now sees that the stage
  isn't the one its scene shows, removes that scene from the render index and makes one for
  the new stage. The renderer stays, with what it has loaded (Storm's shaders, say). Color
  By's filter stays in the render index; `setStage()` gives it the new stage's range.
- **Checked on Windows and on Linux (WSL):**
  - It builds with no warnings on both.
  - `usdcc_tests` and `usdcc_ui_tests` pass, on Linux under Xvfb.
  - The frame check of the build without the engine (`run.py --only hvt`), against the
    engine's frames from the "steps 4 to 6" build on the same machine, gives the same
    results as before. All Storm frames are byte-identical: 28 with OCIO, and on Windows
    also 25 without it. That includes the frame
    after the change of stage, which now keeps Hydra. The clicks and Embree's settings are
    the same; Embree's frames differ only where the grid cuts through geometry.
  - Running the check while other UI tests ran beside it failed: an options menu closes
    when another window takes the focus. Run it alone.
- **Checked on macOS** the same way, against the engine's frames of the "steps 4 to 6"
  build:
  - It builds with no compiler warnings, and `usdcc_tests` and `usdcc_ui_tests` pass.
  - With OCIO, all 28 Storm frames are byte-identical, the 160 clicks the same, and
    Embree's settings the same. Without a config, the 26 Storm frames are byte-identical.
  - Embree's frames differ only where the grid cuts through geometry.
  - Every frame converged, in one run with OCIO and three without (two of them with
    temporary logging). The stall seen at the "steps 4 to 6" commit didn't come back.

### Phase 2: ambient occlusion and FXAA

Built and checked on 2026-12-04 on Windows, Linux (WSL) and macOS.

- **Two display options**, as [VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §4 adds them:
  - `ambientOcclusion` and `fxaa` in `DisplayOptions` and `ViewportDisplayOverrides`;
  - Settings > Viewport > Display defaults, `Viewport/ambientOcclusion` and `Viewport/fxaa`, both off;
  - in the options menu, Ambient Occlusion and Anti-aliasing (FXAA), below Cull Backfaces;
  - rows in the Display... dialog;
  - the session keys `"ambientOcclusion"` and `"fxaa"`.
- **Two switches, not §7's Anti-aliasing submenu.** With FXAA the only kind, a submenu
  would hold Off and one entry. When MSAA comes, `fxaa` can become one value of a choice.
- **HVT's tasks in our frame pass** (`HvtHydra::addEffectTasks()`), added once per pass and
  turned on and off with `TaskManager::EnableTask()`:
  - `SSAOTask` goes before the colour correction, on the linear colour, as HVT's how-to 05
    adds it;
  - `FXAATask` goes before the present, on the display's colour, as how-to 06 adds it.
- **Ambient occlusion's look is fixed for now:** amount 1, 16 samples, and a radius of 5%
  of the frame's width. A share of the frame rather than scene units gives the same look
  whatever the stage's scale and the camera's distance. Settings for amount and radius can
  follow if someone asks.
- **Only in the shaded modes.** Wireframe and Hidden Line would get dark smudges where wires
  run close. FXAA is on in every mode. Hidden Line's first pass, for depth only, runs with
  neither.
- **On any renderer.** Both read only the colour and depth AOVs, which a frame pass has for
  Embree too.
- **The grid, gizmos and selection outline are drawn after Hydra**, as before (§6 "Route B
  and the gizmos, grid and HUD"): no occlusion, no FXAA. Ambient occlusion doesn't change
  the depth, so they test against the same depth as without it.
- **The final renderer** (`HydraFinalRenderer`) is still an engine and has neither.

**How it's checked.** `usdcc_ui_tests` has no GL, so `viewport_effects_options` checks the
options only: Settings, menu, dialog, overrides, session. The frames are checked by
`tools/hvt_frames`. At the end of a run, `frame_check.py` opens `effects_stage.usda`, which
has a ground, a wall and things standing on it. The stage of steps 3 to 6 has nearly nothing
for ambient occlusion: its things float or meet at convex corners, and only 7 pixels got
darker there. `frame_check.py` saves frames without and with each effect, on Storm and on
Embree, and `effects_check.py` (called by `run.py`) compares them:

| Check | Windows, 2026-12-04 | Linux (WSL), 2026-12-04 | macOS, 2026-12-04 |
|---|---|---|---|
| Storm, ambient occlusion: darker where things meet, nothing brighter, background unchanged | 94,165 px changed, none brighter | 61,600 px, none brighter | 168,108 px, none brighter |
| Storm, FXAA: edge pixels only, both ways, background unchanged | 5,745 px (0.24%) | 4,628 px | 14,768 px (0.35%) |
| Storm, both: FXAA over the occlusion | 5,339 px | 4,288 px | 14,575 px |
| Storm, Wireframe with ambient occlusion on: the frame without | identical | identical | identical |
| Storm, both off again: the first frame | identical | identical | identical |
| Embree, ambient occlusion | 27,943 px changed, none brighter | 18,207 px, none brighter | 48,394 px, none brighter |
| Embree, FXAA | 2,837 px | 2,263 px | 13,398 px |

The Linux window is smaller (WSLg's screen) and the macOS frames larger, so their counts are
too.

**Checked on Windows and Linux (WSL):**
- **Effects off, nothing else changed.** The same runs' frames of steps 3 to 6 compare as
  phase 1's did, against the engine's frames of the "steps 4 to 6" build on the same machine:
  - all 28 Storm frames are byte-identical;
  - the 160 clicks select the same;
  - Embree's settings are the same;
  - Embree's frames differ only where the grid cuts through geometry.
- **Tests.** `usdcc_tests` and `usdcc_ui_tests` pass on both platforms; on Linux under Xvfb.
  Both builds have no compiler warnings.

**Checked on macOS** (Apple silicon, Storm on Metal composited into OpenGL):
- It builds with no compiler warnings. `usdcc_tests` (466) and `usdcc_ui_tests` (404,
  `viewport_effects_options` included) pass.
- The 7 checks above pass with the default OCIO config and without one. A look at the
  ambient occlusion frame: contact shading under the things on the ground, along the wall's
  corner and behind the cube and the cylinder.
- **With both effects off, the frames are still the engine's.** Against engine frames made
  with a build of the "steps 4 to 6" commit on the same machine: with OCIO, 28 Storm frames
  out of 28 byte-identical, the 160 clicks and Embree's 20 settings the same; without, the
  26 Storm frames byte-identical. Embree's frames differ only where the grid cuts through
  geometry.
- Every frame converged; the Embree stall seen at the "steps 4 to 6" commit didn't come
  back.
- One run without OCIO failed with two options menus "NOT FOUND" and six Storm frames in a
  row not converged: a window in front of the viewport (README, Limits). Its effect frames
  still passed, and the rerun was clean.

A build before phase 2 has no effect entries in the menu: `frame_check.py` skips the
section, and `effects_check.py` says so and doesn't count it as a failure.

### Phase 3: the outline

Built and checked on 2026-12-04 on Windows and on 2026-12-05 on Linux (WSL) and macOS. macOS
needed a fix to HVT ("The outline a frame late on macOS" below).

- **A setting, off by default:** `Viewport/hvtOutline`, "Outline drawn by HVT (preview)" in
  Settings > Viewport > Selection, with a per-viewport override and the session key
  `"hvtOutline"` (`DisplayOptions::hvtOutline`). It has no menu entry and no row in Display...
  while it is a preview.
- **Where it applies:** the Outline style, on Storm, outside the Material Editor's preview.
  There `HvtHydra` draws the outline inside the frame and `SelectionOverlay` isn't made.
  Wireframe, Solid and every other renderer are as before: HVT's outline is Storm's only
  (its tasks disable themselves on other delegates), and it has no Wireframe.
- **HVT's `OutlineManager`** is installed in each Storm frame pass (`HvtHydra::
  createFramePass()`), just before the present: after the view transform and FXAA, so the
  selection colour is drawn as it is shown, as the overlay draws it. With the outline off,
  its inputs are empty and its five tasks skip their work.
- **The selection as HVT wants it** (`HvtHydra::outlineInputs()`): an
  `HdxSelectionSceneIndexObserver` on the render index lists the prims that UsdImaging's
  selection scene index marked for the window's highlight cover. A prim selected whole goes
  into `selectedPaths`. A native instance, or a prim in one, is marked on its prototype's
  prims, with the instancers and instance indices it selects: it becomes an `OutlineTarget`
  with those instance levels. The indices are already the instancer-wide ones a target asks
  for. The observer is made when the outline is first on, and the inputs are worked out
  again only when its version changes.
- **Width.** HVT's line is bounded by its mask's kernel. Up to 1.5 device pixels: the 3x3
  mask and no blur; up to 2.5: 3x3 and its 3x3 blur; wider: the 5x5 mask and the blur. The
  setting's 1–8 px therefore stops at about 2 px each side of the edge.
- **How it differs from the overlay**, why the setting stays off for now:
  - each prim and instance gets its own outline, with a line where two selected prims meet,
    where the overlay draws one line around them all;
  - the line runs on both sides of the edge, and is softer and, at the default width, a
    little thinner;
  - a part hidden behind other geometry is outlined at full strength, not at 35% (decision 3
    of VIEWPORT_SELECTION.md): HVT's mask has no test against the scene's depth;
  - it's inside Hydra's frame, so the grid is drawn over it (decision 8 has the overlay
    after the grid);
  - with a render scale below 100%, it is drawn at Hydra's size and scaled up with the frame.
- **What it fixes:** VIEWPORT_SELECTION.md §7's cut outline. A selected instance in front of
  another instance of the same prototype lost its outline where that one covered it,
  because the overlay drew both into its mask. HVT draws only the instances a target keeps,
  and discards the others before they can hide it.

**How it's checked.** `viewport_hvt_outline_option` in `usdcc_ui_tests` checks the setting,
its override, JSON and that a viewport follows it. The frames are checked by
`tools/hvt_frames`: `frame_check.py` draws six selections on `frames_stage.usda` in Solid,
with the overlay and with HVT, and InstA again with InstB switched off. `outline_check.py`
checks where each outline is, as the two don't look alike: nothing selected gives the same
frame whatever the setting; no pixel of HVT's outline is away from the selected prims (the
Solid frame's tint, the overlay's line or the frame alone); every part of the overlay's line
is near one of HVT's; and InstA, behind InstB, is outlined whole. `run.py --only-outline` runs
this part alone.

| Check | Windows, 2026-12-04 | Linux (WSL), 2026-12-05 | macOS, 2026-12-05 |
|---|---|---|---|
| Nothing selected: the setting changes nothing | identical | identical | identical |
| InstA (native instance behind another): no other prim outlined | 1,579 px, 0 away | 1,271 px, 0 away | 2,898 px, 0 away |
| InstA: outlined whole, InstB in front | 1,641 px alone, all drawn with InstB in front | 1,321 px alone, all drawn | 2,981 px alone, all drawn |
| Scatter (point instancer), Box, Box and Subdiv, /World: no other prim outlined | 0 px away each | 0 px away each | 0 px away each, but /World 316 of 46,451 (the limit is 1 in 50) |
| The same: every prim the overlay outlines, HVT does too | 0 px away each | 0 px away each | 0 px away each |

On both, `usdcc_tests` and `usdcc_ui_tests` pass (on Linux under Xvfb), with no compiler
warnings. Linux is master after #233's merge, built in WSL with the GPU through Mesa's d3d12
driver; the frames were checked with `outline_check.py` on Windows, as the WSL Python has no
NumPy. macOS is master after #235, on Apple silicon (Storm on Metal composited into OpenGL),
with `cmake/hvt`'s fix; its frames are larger, so its counts are.

**The outline a frame late on macOS.** Without the fix, macOS passed 4 of the 11 checks: the
first frame after a selection changed showed the previous selection's outline, the next one
the right one. On Metal Storm converges in that one frame, so the viewport draws no other,
and the old outline stayed until something else redrew it, whether the selection came from
the hierarchy or a click in the viewport. Windows and Linux showed no lag (checked on
2026-12-05: their first frame was already right). The cause is in HVT's `OutlineMaskTask`:
its compute shader writes the mask texture, but binds it without `HgiTextureBindDesc::
writable`. HgiMetal then declares the texture read-only to Metal (`useResource:usage:`
without `MTLResourceUsageWrite`), so Metal doesn't order the overlay task's read after the
write, and the overlay drew the mask still there from the frame before. GL ignores the flag.
How it was found: the outline tasks' inputs, enable flags and params were all right and on
time in that first frame (logged per frame); a visibility change showed in the first frame,
so the frame as a whole wasn't late; selecting InstA, then nothing, then Scatter drew InstA's
outline on Scatter's first frame, so the old mask stayed in its texture; and waiting for the
mask's compute before the overlay removed the lag. Setting `writable` does the same without
the wait: the lag is gone and the 11 checks pass. `cmake/hvt` compiles HVT's
`outlineMaskTask.cpp` from a copy with that one line added ("How it is built"). Reported to
Autodesk on 2026-12-05 as
[hydra-viewport-toolbox#251](https://github.com/Autodesk/hydra-viewport-toolbox/issues/251);
the copy goes once HVT has the fix.

### Phase 4: lead and hover

Built and checked on macOS on 2026-12-05. Decided the same day: a lead colour with a setting,
a hover outline as an option that is off, and both drawn by HVT's outline only. The current
SelectionOverlay draws neither, until HVT's outline becomes the default.

- **The lead** is the last selected prim, when two or more are: one prim alone keeps the
  selection colour. Selections keep their order, and a shift-click appends, so the last is
  the one picked last. Its colour is `Viewport/leadColor`, "Lead selection color" in
  Settings > Viewport > Selection, `#ffd380` (the selection colour halfway to white), with a
  per-viewport override, a row in Display... ("Lead color", enabled where HVT draws the
  outline) and the session key `"leadColor"`.
- **The hover**: `Viewport/hoverHighlight`, "Outline the prim under the cursor", off, with
  a per-viewport override and the session key `"hoverHighlight"`. Once the cursor has rested
  for 60 ms the window picks what a click there would select (`pickPrim()`, as the HUD's
  rollover does after 400 ms) and outlines it: an unselected prim in the selection colour at
  half strength, a selected one (or one under a selected path) in its colour halfway to
  white. It goes when the cursor leaves the viewport or a button goes down.
- **In HVT's terms** (`HvtHydra::applyOutline()`): `OutlineInputs::leadTargets` and
  `hoverTargets`, and `isHoverSelected`; the colours are `OutlineStyle`'s
  `selectionLeadColor`, `selectedHoverColor`, `selectionLeadHoverColor` and
  `unselectedHoverColor`.
- **The lead's and the hover's prims** come from the same place as the selection's: the
  `selections` data source UsdImaging's selection scene index puts on the render index's
  prims. For one path, `targetsFor()` selects it alone for a moment, reads that back, and
  puts the selection back, so a native instance or a point instance is the same instances a
  click selects. Worked out again only when the path or the selection changes.

**How it's checked.** `viewport_hvt_lead_and_hover_options` in `usdcc_ui_tests` checks both
settings, their overrides and JSON, that a viewport follows them, and the Display dialog's
lead colour row. On screen, on `frames_stage.usda` with `Viewport/hvtOutline` on, a script
selected Box, then Box and Scatter, then hovered InstA, the large cube, the lead and the
background, with synthetic mouse moves: one prim in the selection colour, the lead (Scatter)
in the lead colour, each hovered prim outlined faintly, the hovered lead brighter, and nothing
hovered over the background.

### How it is built

In usdcc's build since 2026-12-03 (phase 1, step 1). The viewport could use it from step 2
(with `USDCC_VIEWPORT_HVT=1`), and has used only it since step 7 (`viewport_hydra.cpp`).

- **A git submodule at a pinned commit**, `external/hydra-viewport-toolbox`, as qwindowkit
  is. Added on 2026-12-03 at `87dde8a` (HVT's `main` of 2026-11-27).
- **Checked out without recursion** (§8 item 13): HVT's own submodule is a second vcpkg
  (`externals/vcpkg`) that we don't use, and none of our submodules needs its own. CI's
  checkouts say `submodules: true`, `tools/build.py` and `tools/wsl.py` run
  `git submodule update --init`, and the readme and MACOS.md say the same.
- **Through a directory of ours, `cmake/hvt`**, which `add_subdirectory()`s HVT after
  OpenUSD is found. HVT's `CMakeLists.txt` is written to be the top-level project: what it
  finds undefined it defines as a cache variable, which then applies to all of usdcc (the
  output folders, so every program of ours would land in HVT's `bin/`; `BUILD_SHARED_LIBS`;
  the build type; the install prefix, forced; and its options with generic names such as
  `ENABLE_TESTS`). `cmake/hvt` sets them first as normal variables of its own directory,
  which HVT's `set_if_not_defined()` and `option()` (policy CMP0077) leave alone, so they
  stay there. Checked: usdcc's cache has none of them.
- **Its options there:** static (`BUILD_SHARED_LIBS=OFF`: no library of its own to deploy
  and sign), no tests, test framework, benchmarks, Vulkan or compiler cache of its own,
  warnings not errors, no Autodesk OpenUSD fork, and `OPENUSD_INSTALL_PATH` at the OpenUSD
  FindUSD found (without it HVT takes OpenUSD from vcpkg's folder, because our build uses
  vcpkg's toolchain). It still generates `include/hvt/namespace.h` into its own source
  folder, which its git ignores.
- **No precompiled headers for HVT with MSVC.** Every usdcc library on Windows exports all
  its symbols (`usdcc_export_library()`), and CMake's generated list always has an entry
  `__`, its reading of the precompiled header's marker symbol (`__@@_PchSym_@00@…`). The
  linker matches it to the one marker in the library; HVT's own precompiled header brought
  a second, and `usdcc_usd_ui` failed to link (`LNK2001: unresolved external symbol __`).
  Elsewhere they stay on. With GCC, HVT's files get `-Wno-deprecated`, for the one
  OpenUSD header (`tf/hashset.h`) that includes libstdc++'s deprecated `<ext/hash_set>`.
- **Our fixes to HVT**, until Autodesk's code has them, without touching the submodule:
  `usdcc_patch_hvt_source()` in `cmake/hvt` has an HVT target compile one of its files from
  a copy in the build folder, with one piece of text replaced. A replacement that no longer
  finds its text exactly once stops the configure, so a newer HVT shows whether the fix is
  in it. Three so far:
  - `OutlineMaskTask` marks its output texture writable (§6 "Phase 3", "The outline a frame
    late on macOS"; upstream as
    [hydra-viewport-toolbox#251](https://github.com/Autodesk/hydra-viewport-toolbox/issues/251));
  - `RenderIndexProxy`'s destructor looks whether the delegate has a resource registry before
    it collects its garbage (§6 "A renderer without a resource registry"; not reported
    upstream yet);
  - `LightingPrimSIBackend` gives the camera light its shader network under the material
    schema too, where a delegate fed by a scene index reads it, with the diffuse and specular
    OpenUSD gives it: without it RenderMan's viewport has no camera light (#264; not reported
    upstream yet).
- **Linked privately into `usdcc_usd_ui`**, where the viewport is: plugins built against
  the SDK see none of it.
- **Shaders:** HVT reads them from a resource folder, by default beside the running
  program, and its tasks keep the paths they first get. `hvtResourceFolder()`
  (`hvt_resources.h`) finds `resources/hvt` beside `bin/` when deployed, else the
  submodule's `include/hvt/resources`, as the Material Editor's preview finds its files;
  `useHvtResources()` hands it to `hvt::SetResourceDirectory()`, before the first task is
  made. `tools/deploy.py` copies the folder on all three platforms. Without it the outline
  tasks fail with "Shader file not found".
- **Licence:** `tools/deploy.py` puts HVT's `LICENSE` in `licenses/HydraViewportToolbox`;
  `matcap.png`'s own notice goes with the shaders. **Still open:** the GPL configuration's
  source package (`tools/blender_mesh_package.py`, `blender_linux_source_package.py`)
  bundles our submodules by name, vcpkg and qwindowkit, and its reviewed baseline checks
  exactly those two (`tools/blender_distribution.py`). Once HVT is in the build it belongs
  in that package too, which changes the baseline and needs the renewed review of
  [GPL_CONFIGURATION_RENEWAL.md](../planned/GPL_CONFIGURATION_RENEWAL.md). Not done here.

### Phases

| Phase | What | Done when |
|---|---|---|
| **0. Spike** | Aimed at route B (2026-12-03): `tools/hvt_spike`, a program that draws a stage through HVT frame passes into a framebuffer made as the viewport's is, and checks colour, depth, picking, Embree with Storm layered over it, SSAO, FXAA and the outline | The spike passes on all three platforms. **Done (2026-12-03):** macOS 30 of 30, Windows and Linux 28 of 30, the two failures Embree's (#223) |
| **1. The engine replaced** | Route B in the viewport: HVT in the build, a class of ours over it, then drawing, colour, picking and renderers, in the order of "Route B: the engine's calls in HVT" above | The viewport's tests pass with HVT and frames match the engine's; then the engine goes from the viewport. **Done (2026-12-04)** on Windows, Linux and macOS |
| **2. Ambient occlusion and FXAA** | Two display options, with defaults in Settings > Viewport, per-viewport overrides and session keys, as [VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §4 adds options. Before the outline: they add, where it replaces (§9) | A frame with and without each, compared in a test. **Built and checked on Windows, Linux and macOS (2026-12-04)** (§6 "Phase 2") |
| **3. Outline** | `OutlineManager` in place of `SelectionOverlay`, behind a setting until it matches | [VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md) §8's tests pass with it; an instance's outline is whole. **Built and checked on Windows (2026-12-04), Linux and macOS (2026-12-05)**, behind `Viewport/hvtOutline` (§6 "Phase 3"; macOS with a fix to HVT in `cmake/hvt`); the setting stays off until the look matches |
| **4. Lead and hover** | A lead colour for the last selected prim; hover reopens decision 6 of VIEWPORT_SELECTION.md | Decided first. **Decided and built (2026-12-05)**, checked on macOS: a lead colour setting and a hover outline (off), with HVT's outline only (§6 "Phase 4") |
| **5. Viewports share a population** | Viewports of one stage on the same renderer draw from one render index, each through its own frame pass (§6 "Phase 5") | Opening a second viewport loads nothing again; each viewport still has its own camera, display options and picks; a viewport on another renderer has its own index. **Built and checked on macOS (2026-12-05)**: on Storm, for viewports with the same scene options; Windows and Linux (OpenGL) not checked yet |

The phases were route A's until 2026-12-03 (outline first, the route decided last). With
route B decided, the engine is replaced first and route A isn't built.

### Phase 5: viewports share a population

Built on 2026-12-05 and checked on macOS (below). This is what HVT's "management of multiple viewports" amounts
to for usdcc: several frame passes on one render index, so each viewport has its own camera,
tasks, buffers and lights but the stage is loaded only once. HVT doesn't manage windows,
docking or Qt; that stays ours.

**Before it** each `HydraViewportWindow` called `makeViewportHydra()`, so each viewport had
its own `HvtHydra`, `RenderIndexProxy` and frame pass. Phase 1 swapped the engine for HVT one
for one and kept this. With three viewports on one stage, Hydra loaded the stage three times:
three copies of the meshes, textures and materials on the GPU, and every edit to the stage was
processed three times.

**What HVT gives**

- A `RenderIndexProxyPtr` can be passed to several frame passes (`FramePassDescriptor::
  renderIndex`). Each pass puts its tasks, buffers and lights under its own uid, so passes
  don't collide (HVT's `docs/framepass.md`).
- `FramePass::Pick(..., PickViewParams)` picks through the clicked view's own camera and
  framing, not the last view drawn.
- Measured in the phase 0 spike ("Phase 0, extended" above): two windows on one render index
  work on all three platforms. The first view, which loads the stage, took 22.5 ms on
  Windows; the second took 10.0 ms because nothing was loaded again. On the 64,000-cube
  stage the first frame takes about 2.6 s, most of it loading, and each further viewport
  would skip that.

**What it needs from usdcc**

1. **A render index per stage and renderer**, held outside the window and shared by
   reference count. A viewport switched to another renderer (Embree, Cycles, ...) leaves the
   shared index for one of its own, and rejoins when it switches back.
2. **Per-view settings out of the shared scene index chain.** Complexity, culling, Color By's
   filter and dome light visibility are set up per render index today. To differ per
   viewport they must move into the frame pass (collections, render tags, task params);
   otherwise one viewport's change shows in all.
3. **Selection** is the stage's and can stay shared. Overlays per view (hover, the outline,
   phases 3 and 4) live in each frame pass.
4. **One Hgi in one GL share group** for the viewports that share. The spike did this; the
   window code makes a context per viewport today.
5. **Picking** through `Pick(..., PickViewParams)` everywhere.

**Done when** opening a second viewport on a loaded stage loads nothing again (timed, as in
the spike), the frame check (`tools/hvt_frames`) and the 160 clicks still match with two
viewports open with different cameras and display options, and closing either viewport
leaves the other drawing.

**What was built** (`viewport_hydra.cpp`; the window changed only for Color By):

- **`SharedScene`**: a render index with its delegate and, from a viewport's first frame of a
  stage, the stage's scene: the scene index chain phase 1 made per viewport, selection
  included, with Color By's filter last. Held by the viewports drawing from it and freed with
  the last. Each `HvtHydra` keeps its own frame pass, outline, effects, camera and lights.
- **Who shares.** At each frame a viewport's scene is looked for by its stage, renderer and
  *scene options*: complexity, cull style, scene materials and scene lights, the settings
  that live in the chain; and the delegate's settings the viewport sets (its renderer setting
  overrides, and the dome light's camera visibility, a display option Storm reads as a
  render setting), since the delegate is the render index's. A viewport keeps those itself
  and sets them on its render index's delegate when it draws, never on a shared one: one
  viewport's override can't show in another. A viewport joins another's scene when they all match, the renderer
  is Storm and Color By is off. Otherwise it keeps a scene of its own: one it has alone
  changes in place as before (complexity, a new Color By range); one it shares it leaves
  for a new render index. So a viewport that turns on
  Color By, or another complexity, loads the stage again, and joins back when its options
  match again. This is item 2 of the list above done the cheap way: the settings stay in
  the chain, and a viewport whose settings differ doesn't share. Moving them into the frame
  pass would let such viewports share too; not needed yet.
- **Only Storm shares.** A progressive renderer (Embree, Cycles, ...) renders on one thread
  per delegate: two cameras on one delegate would restart each other and never converge.
- **One Hgi** for all viewports, made with the first and freed with the last. The contexts
  already share (since phase 1, for HgiGL's garbage). HgiGL keeps framebuffer objects, which
  contexts don't share, in an arena: each viewport makes one for its context
  (`viewport_gl_arena.cpp`) and makes it current while it draws, picks or frees its pass.
  Metal has no such state.
- **Lights.** HVT puts a pass's built-in lights under its uid, and Storm's light task takes
  every light in the render index (`HdxSimpleLightTask`): without care each viewport would be
  lit by the others' camera lights too. A pass's excluded light paths
  (`FramePassDescriptor::excludedLightPaths`) are given once, when it is made, so the uids
  nest: the n-th pass on a render index is `/usdccViewport{/next × n}/view` and leaves out the
  passes before it that still draw and `{/next × n+1}`, under which every later pass goes.
- **Selection** is the stage's (`StageManager`), so the scene keeps one, and the window's
  selection goes to it from any viewport. The lead's and hover's targets (phase 4) select a
  path alone for a moment and put the selection back, in whichever viewport asks.
- **Picking** stays `FramePass::Pick()` with the pick region's matrices: each viewport has its
  own pass and pick task, so `PickViewParams` (for one pass drawn into several views) isn't
  needed.
- **Color By's filter** moved from the scene index plugin registry (the window's
  `PrimvarColorClaim`) into the chain, as the last index before a delegate's own, where the
  registry put it. The claim is gone; the window passes the state with
  `ViewportHydra::setPrimvarColoring()`.
- The log says when a viewport joins or leaves a shared render index, and how long the
  stage's first frame took in each viewport.
- No UI change was needed: each viewport's display options and renderer settings are its
  own and are what it draws with; nothing is kept in sync between viewports.

**Checked on macOS** (2026-12-05, Storm on Metal; scripts in the git-ignored `build/`):

- **Two viewports on screen** (the second floated beside the first), on the frame check's
  stage: the second joins the first's render index. Their frames are the same pixel for pixel
  with the same camera, and the first's frame doesn't change when the second joins (lights
  not doubled). Color By in the second leaves the first as it was, and the second rejoins
  when it is off; Embree in the second leaves the first on Storm, and it rejoins on Storm.
  With two prims selected both draw the lead colour.
- **Loading once:** on 64,000 cubes the first viewport's first frame took 920 ms (loading),
  the second's 94 ms.
- **Renderer settings stay per viewport:** Storm's `maxLights` set to 1 in the second of two
  sharing viewports (on the frame check's stage with a textured dome light) moved it to a
  render index of its own. The first's frame didn't change and its setting stayed 16; resetting
  the override rejoined the shared index with the frame as before. The same with dome light
  textures turned off in the second (`Viewport.set_display_overrides()` from Python): its
  dome went, the first's frame didn't change, and turning it on again rejoined with the
  frame as before.
- **Closing:** the first viewport (the one that made the scene) closed, the second draws on
  and follows the selection; a third joins the scene the second kept, with its own camera;
  closing the second leaves the third drawing.
- The outline frame check passes 11 of 11; its frames are the phase 3 run's but for the
  two-prim selection, which now shows the lead colour (phase 4). `usdcc_tests` (469) and
  `usdcc_ui_tests` (407, offscreen) pass; the offscreen tests have no GL, so they don't reach
  the shared scene. The two-viewport check, closes included (`deleteDockWidget()`, as a
  workspace change deletes panels), is clean under Guard Malloc. Closing a panel's tab only
  hides it: its viewport keeps its pass in the shared render index until the panel is deleted.

**Not checked yet:**

- **OpenGL (Windows, Linux).** The per-context arena only does something with HgiGL, which
  macOS doesn't use for Storm. Two viewports there, and a viewport closed while another
  draws, are what to try first.
- Two viewports with different display modes that are frame pass params (shading, wireframe,
  AO, FXAA): they should share, as they aren't scene options; seen only for Color By and
  renderers.
- The 160 clicks with two viewports open (the frame check runs one viewport).

### A renderer without a resource registry

Found and fixed on 2026-12-10, on Windows. In the 26.12.3 release.

- **The crash.** A viewport on Cycles crashed the app when it switched to another renderer.
  Its render index is freed there, as it is when the viewport's panel is deleted and when the
  app quits; before the fix only the switch was run. An access violation reading address 0:

  ```
  usd_hd!HdResourceRegistry::GarbageCollect
  HVT_NS::RenderIndexProxy::~RenderIndexProxy     source/engine/renderIndexProxy.cpp:131
  SharedScene::~SharedScene                       viewport_hydra.cpp
  HvtHydra::makeRenderer
  ```

- **The cause is in HVT.** `RenderIndexProxy`'s destructor frees Storm's buffers and, for any
  other delegate, calls `_renderDelegate->GetResourceRegistry()->GarbageCollect()` without
  looking whether there is a registry. `HdRenderDelegate::GetResourceRegistry()` returns a
  shared pointer, and Cycles' delegate returns an empty one
  (`HdCyclesDelegate::GetResourceRegistry()`, `src/hydra/render_delegate.cpp`, read at the
  pack's commit `3eb35f8`). OpenUSD's own `hd`, `hdx` and `usdImagingGL` only pass that pointer
  on, which is why the engine never crashed with Cycles. Embree returns a registry.
- **Nothing in our code can avoid the call:** `SharedScene` holds the
  `hvt::RenderIndexProxyPtr`, and the call is in its destructor. So the fix is the second of
  `cmake/hvt`'s ("How it is built"): `renderIndexProxy.cpp` is compiled from a copy where the
  call is made only when the pointer isn't empty. HVT's `main` still had the line on
  2026-12-10, and no issue or pull request there mentions it.
- **A stage change doesn't free the render index** (step 7: the scene goes, the delegate
  stays), so a new stage in a viewport on Cycles never reached this.
- **Checked on Windows (RTX 4090)**, with the release's Cycles pack (5.3) copied into a test
  profile and a check script in the app, on `tools/hvt_frames`' two stages:
  - **Before the fix:** Storm, Cycles, then Storm again: the app ends with exit code
    -1073741819 at the second switch, and the dump has the stack above.
  - **After it:** Storm, Cycles, Storm, Cycles, Embree, Cycles: a converged frame after each
    switch. Then, with every viewport on Cycles: a second stage opened and drawn, a second
    viewport of the first stage opened, switched to Cycles and deleted
    (`deleteDockWidget()`), both stages closed, a stage opened again in the viewport that was
    left on Cycles, and a switch back to Storm. Exit code 0.
  - The app quit by closing its main window with the viewport on Cycles: exit code 0.
  - `usdcc_ui_tests` passes. It runs offscreen, without GL and without Cycles, so it doesn't
    reach this; the check above does.
- **Not checked:** Linux and macOS (the change is one line of plain C++), and Arnold, whose
  pack needs an Arnold install this machine's test profile doesn't name.

### Phase 0 results (macOS)

Run on 2026-12-03 on Apple silicon, macOS, OpenGL 4.1 Core through Qt, Storm on Metal,
against our OpenUSD install (26.08 then), with HVT at `87dde8a`. 30 checks, all
pass; clean under Guard Malloc. How to build and run it is at the top of
`tools/hvt_spike/CMakeLists.txt`.

**The setup is the viewport's:** a `QOpenGLContext` with the app's format, an RGBA8
`QOpenGLFramebufferObject` with depth and stencil, cleared before each frame as
`HydraViewportWindow` clears its own, and the frame pass presenting into it
(`RenderBufferManager::SetPresentationOutput(HgiTokens->OpenGL, <its GL name>)`). The stage
is a cube and a sphere made in code.

| What | Result |
|---|---|
| **Build** | HVT builds against our OpenUSD with no errors and no compiler warnings, standalone and through `add_subdirectory()` |
| **Colour and depth into our framebuffer** | Both arrive, through the stock `HdxPresentTask` (Metal to OpenGL here). The depth on the cube's face is its distance to 3 decimals, the background is the far plane. HVT's code calls this path "unused and untested"; it works |
| **Picking** (`FramePass::Pick()` with a frustum narrowed to one pixel) | The right prim, a hit point within 0.01, nothing on the background |
| **Embree, presented the same way** | Colour and depth arrive; converges in about 0.7 s |
| **Storm's wireframe over Embree** (`GetRenderBufferBindingsForNextPass()`) | Embree's image with Storm's lines over it, depth unchanged. The overlays over other renderers that route B is for |
| **SSAO** | Contact shadows under the cube and the sphere; the background untouched. Its radius is in scene units by default |
| **FXAA** | Works on Metal, although HVT skips its own FXAA how-to there |
| **Outline** (`OutlineManager`, the cube selected) | Lines around the cube only. Only with the tasks placed before the present task (below) |
| **Speed** | Storm's first image after 2 frames, about 80 ms with its start-up |

Found on the way, each with a way around it:

- **A Storm pass never reports itself converged.** `TaskManager::IsConverged()` also asks
  disabled tasks, and a Storm pass's `colorizeSelectionTask` is never enabled (HVT colours
  the selection that way for other renderers only), so it never runs and never says it's
  done. The viewport would redraw forever. Our wrapper asks only the enabled tasks, as the
  spike's `enabledTasksConverged()` does. The fix upstream is to skip disabled tasks.
- **`OutlineManager::Install()` without a position appends its tasks after the present
  task.** The outline is then drawn into a buffer that has already gone to our framebuffer,
  and nothing shows. HVT's own tests read the buffer directly, so they don't see it. Give
  `Install()` the present task and `insertBefore`.
- **The cache variables and the resource folder** under "How it is built" above.

### Phase 0 results (Windows)

Run on 2026-12-03 on Windows 11, MSVC 19.44 (Visual Studio 2022 generator), OpenGL 4.6
Compatibility through Qt on an NVIDIA RTX 4090, Storm on OpenGL in the spike's own context,
against the OpenUSD install of the current pin (`deps/usd.json`, oneTBB) and vcpkg's Qt. Same
HVT commit, same program. **28 of 30 checks pass**; the two that fail are one problem.

| What | Result |
|---|---|
| **Build** | No errors and no compiler warnings, through `add_subdirectory()`. HVT warns once at configure time that there is no debug OpenUSD install and uses the release one; harmless for a release build |
| **Storm, colour and depth** | As on macOS: depth exact to 3 decimals, background at the far plane. Storm's first image after 2 frames |
| **Picking** | As on macOS |
| **SSAO, FXAA, outline** | As on macOS; the same pixel counts within a few percent |
| **Embree** | Colour right, depth on geometry right, **depth on the background 0 instead of 1** (§8 item 14). So in the framebuffer the background is in front of everything: a depth-tested grid or gizmo would vanish wherever Embree hit nothing |
| **Storm's wireframe over Embree** | Lines over Embree's image; the background depth stays 0, as Embree's does |
| **Shared GL garbage lists** (§8 item 4) | Nothing seen with five render indices and one Hgi in one context |

Found on the way:

- **The spike released its GL context before the passes were destroyed**, so Storm freed its
  resources with no context current: a stream of HgiGL "invalid operation" errors at exit.
  Harmless on Metal, which is why macOS didn't show it. The spike's own bug, fixed (the
  context stays current until everything else is gone). The app must do the same: a
  viewport's frame passes go before its GL context.
- **`FramePassParams::clearBackgroundDepth` is off by default** in HVT. Storm fills its
  depth regardless; a ray tracer writes depth only where a ray hits. The spike now sets it
  on the first pass and off on passes layered over another. Not enough for Embree (§8 item
  14), but it is what the API asks for.
- **HVT's CMake puts the spike's program in its own output folder** (`hvt/bin/<config>`,
  beside `hvt.dll`), the cache variables of "How it is built" at work. Not since 2026-12-26: the spike
  takes HVT through `cmake/hvt`, static and with our fixes, as usdcc does.

### Phase 0 results (Linux)

Run on 2026-12-03 in WSL 2 on the same Windows machine: Ubuntu 24.04, GCC 13.3, Ninja,
Qt on X11 through WSLg (`QT_QPA_PLATFORM=xcb`), Mesa 25.2's d3d12 driver on the RTX 4090
(`GALLIUM_DRIVER=d3d12`, `MESA_D3D12_DEFAULT_ADAPTER_NAME=NVIDIA`, as
[LINUX_WSL.md](../LINUX_WSL.md) §3 sets up the app), OpenGL 4.6 Compatibility, against a Linux
OpenUSD install of the current pin and vcpkg's Qt 6.11. **28 of 30 checks pass, the same
two as on Windows** (Embree's background depth, §8 item 14); everything else matches the
Windows run to within a few pixels. Nothing on stderr. Not run on a native Linux machine or
another driver.

- **Build:** no errors. One compiler warning, and it is OpenUSD's: `pxr/base/tf/hashset.h`
  includes libstdc++'s deprecated `<ext/hash_set>`. It shows once, in HVT's precompiled
  header, which includes OpenUSD's headers without marking them as system headers. HVT's
  own sources warn about nothing.
- **The spike had asked for a forward-compatible context.** Qt sets
  `GLX_CONTEXT_FORWARD_COMPATIBLE_BIT` unless the format has
  `QSurfaceFormat::DeprecatedFunctions`; Mesa then answers a compatibility request with a
  Core profile, and Storm drew nothing amid thousands of GL errors. The app already sets
  the option (`startup.cpp`, LINUX_WSL.md); the spike now does too. No HVT problem.

### Phase 0, extended: windows, several viewports, a large stage

Added on 2026-12-03 and run on Windows and Linux (WSL) as above, and on macOS on
2026-12-04 (below the table). The
spike's second argument picks sections (`basic,window,multi,shared,large`), the third the
large stage's side. All the new checks pass on both, with no Hydra errors (a
`TfDiagnosticMgr` delegate counts them per section).

| What | Result |
|---|---|
| **A window on screen** | A `QWindow` with its own context in the share group, drawn as `HydraViewportWindow` draws: the frame pass into the framebuffer, blitted to the window's, then swapped. Right at 125 % scaling (640×640 device pixels), and again after a resize to 875×525: the framebuffer is remade at the new size, colour and depth right |
| **Three viewports, each with its own context, Hgi and render index** | Taking turns, each draws its own camera. One frees its pass without drawing and comes back with a new one, another closes; the others draw on. This is the case §8 item 4 left open (HgiGL's shared garbage lists): nothing seen |
| **Two windows on one render index** | One context, one Hgi, one population; the second `FramePass` made on the first's render index. Each view has its own camera. First view with population 22.5 ms (Windows) / 289 ms (Linux), the second 10.0 / 15.6 ms: the population is shared, as §7's last line hopes |
| **A large stage** (64,000 cubes, Sdf specs in one change block) | HVT and `UsdImagingGLEngine`, the same stage, camera and light. First frame with population: HVT 2637 ms, the engine 2507 ms (Windows); 2052 / 1863 ms (Linux). Then a frame: HVT 2.1 ms, the engine 3.3 ms (Windows); 3.2 / 3.1 ms (Linux). No cost to HVT |
| **Colour** | HVT's frame is brighter than the engine's with the same light, its background lighter too: its present path converts to sRGB where the engine's, as the viewport sets it up, doesn't, or not the same way. Phase 1 must match the engine's colour pipeline before the swap is invisible |

**On macOS** (Apple silicon, OpenGL 4.1 Core through Qt, Storm on Metal), 2026-12-04: 62
of 63 checks pass.

- **A window on screen:** right at 200 % scaling (1024×1024 device pixels) and after a
  resize to 1400×840, colour and depth; the screen grab works.
- **Three viewports** and **two windows on one render index:** all pass. The first view with
  population 10.6 ms, the second 6.0 ms.
- **A large stage** (64,000 cubes): first frame HVT 856 ms, the engine 750 ms; then a frame
  HVT 4.5 ms, the engine 6.0 ms.
- **Embree's background depth reads as the far plane** (raw 1.0) on macOS, as in phase 0.
  #223's bug is there too, but hidden by the Metal composite (§8 item 14).
- **The one failure is the environment's:** "no Hydra errors" in the basic section counts 16,
  all from Adobe's glTF and OBJ file-format plugins in the OpenUSD install, which can't load
  `libpython3.13.dylib` outside the app. Not HVT's.
- **A spike bug, fixed:** the large section's engine first drew nothing on macOS. On Metal
  `UsdImagingGLEngine` presents nothing into the framebuffer unless the colour AOV is asked
  for. The viewport asks (`requestColorAov()`), so the app isn't affected; the spike now
  asks too.

Found on the way:

- **Under WSLg a GL window can't be screen-grabbed.** `QScreen::grabWindow()` returns an
  all-black image of the right size for every window, whatever it shows. Reading the
  window's own framebuffer back after the blit (before the swap) shows the frame is there,
  so the spike checks that on every platform and reports the screen grab as skipped where
  it comes back empty. On Windows both pass. A limit of the grab, not of HVT or the
  drawing.

Not covered yet:

- Cycles, Arnold and MoonRay (Embree stood in); renderer
  settings and commands; MSAA; shadows.
- **Not a CI test:** the test platform has no OpenGL (`QT_QPA_PLATFORM=offscreen`), so it
  runs as a program on a machine with a GPU.

## 7. What the app could offer

With route A:

```
Selection             ▸  Solid / Outline / Wireframe
                         Lead Color...            the last selected prim's own colour
                         ☐ Highlight on Hover
                         ☑ Soft Edges
☐ Ambient Occlusion      Amount, Radius in Display...
Anti-aliasing         ▸  Off / FXAA
```

With route B as well:

```
Anti-aliasing         ▸  Off / FXAA / MSAA 4x
☐ Shadows
Transparency          ▸  Accurate / Fast
Show As               ▸  Shaded / Bounding Box          per prim or for the selection
☐ Overlays on other renderers                           wireframe and guides over Cycles, Arnold, MoonRay
Display AOV           ▸  Color / Depth / Normals / Prim ID
```

And without a menu entry: several viewports of one stage sharing one population (phase 5,
§6).

## 8. Risks and open questions

1. **Does it build against our OpenUSD?** Ours is Pixar's 26.11.1 (`deps/usd.json`); it was
   26.08 when these were checked. HVT pins stock 26.8. **macOS: yes**, with no errors and no
   compiler warnings (§6 "Phase 0 results"), and again with 26.11 on 2026-12-18. **Windows:
   yes**, the same. **Linux (WSL): yes**; one warning from an OpenUSD header.
2. **Do an engine's textures work as a frame pass's inputs?** The binding takes a texture
   handle, a render buffer and a renderer name. Whether a handle alone is enough, and
   whether the engine's colour is before or after its colour correction, is to try.
   Ambient occlusion belongs before the view transform.
3. **macOS.** Storm is Metal there and the viewport's framebuffer is OpenGL. HVT's present
   task has to make the same composite the engine does. **Answered on 2026-12-03: it
   does**, colour and depth (§6 "Phase 0 results").
4. **Two Hgi users in one context group.** HgiGL's garbage lists are static and shared; the
   viewport already works around that for several engines (the comment at
   `hydra_viewport_window.cpp` line 104). A frame pass of ours joins that. On Windows the
   spike saw no problem with five render indices on one Hgi in one context (§6), nor, on
   Windows and Linux, with three viewports each with its own context, Hgi and render index
   in one share group, one of them freeing its pass without drawing (§6 "Phase 0,
   extended").
5. **Outline width.** Ours is a free width in pixels, HVT's is bounded by its kernel. If
   the widest setting can't be matched, either the setting's range shrinks or
   `SelectionOverlay` stays for wide lines.
6. **Shadows without HVT.** A subclass of `UsdImagingGLEngine` reaches
   `_taskControllerSceneIndex->SetEnableShadows()`. If that is all that's wanted from
   route B's list, it is far cheaper. Untested.
7. **API churn.** Pre-1.0, driven by Autodesk's products. Each OpenUSD bump of ours needs a
   matching HVT commit, and the canary run of [USD_PLUGINS.md](../in-progress/USD_PLUGINS.md) §9 should
   build it too.
8. **What `ENABLE_ADSK_OPENUSD_PENDING` takes away** when off, in the SSAO task above all.
   Answered by reading (§2): nothing for SSAO; for route B, presenting to a window and
   the depth compare between layers.
9. **The outline under the grid.** Decision 8 of
   [VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md) draws the overlay after the grid, so grid
   lines don't cross the outline. HVT's outline is drawn inside the pass, before
   everything of ours, in both routes: grid lines would cross it just outside the
   silhouette. Accept it, or find a way to draw the outline later.
10. **Whose depth is presented with layered passes.** With Storm's overlays over Cycles or
    Arnold, the grid and gizmos test against the depth that reaches the framebuffer.
    Choosing the compare function between layers needs the fork (§2).
11. **No tag for our OpenUSD release** (§2): the pin is a commit on `main`, which follows
    OpenUSD's development branch.
12. **HVT's defaults assume Autodesk's setup.** Phase 0 found two: a Storm pass that never
    reports itself converged, and an outline installed after the present task (§6
    "Phase 0 results"). Both have a way around them in our code. Expect more of the kind:
    the paths we use are the ones Autodesk's tests use least. One more on 2026-12-10: a
    render delegate is assumed to have a resource registry, and Cycles has none (§6 "A
    renderer without a resource registry").
13. **HVT has a vcpkg submodule of its own** (`externals/vcpkg`). `tools/build.py` and every
    CI checkout initialised submodules recursively, so with HVT as a submodule they also
    cloned a second vcpkg, which we don't use. **Settled on 2026-12-03:** no recursion
    anywhere (§6 "How it is built"); none of our submodules needs its own. A clone made
    with `--recursive` by habit still works; it only fetches the unused vcpkg too.
14. **Embree's background depth is 0** in the OpenUSD fork we pinned then (NVIDIA's, at 26.08;
    the pin is Pixar's 26.11.1 since #322, where this hasn't been looked at again): it
    ignores the depth
    clear value, so the spike's two Embree checks fail on Windows and Linux (§6). Not HVT's,
    and not part of this work: today's viewport has the same bug (no grid with Embree), and
    it is tracked and fixed on its own in
    [#223](https://github.com/olihey/usdcc/issues/223). Once that fix is in our OpenUSD
    build, the spike's Embree checks should pass unchanged. **On macOS the bug is there but
    hidden** (found 2026-12-04): Embree's own buffer holds 0 where no ray hits, but OpenUSD's
    Metal-to-OpenGL interop (`hgiInterop/metal.mm`, the `copyDepth` kernel, a workaround
    for AMD Vega GPUs) turns a depth of exactly 0 into `1 - FLT_EPSILON`. So the spike's
    checks pass there and the grid shows. The fix can't be seen on a Mac.

## 9. Assessment and decision

**Decision (2026-12-03): route B.** HVT is to drive the viewport in place of
`UsdImagingGLEngine` (§6).

- **Phase 4 is answered** before phases 1 to 3, not after them.
- **HVT is taken on as a dependency**, if phase 0 shows it builds and runs against our
  OpenUSD.
- **"Without route B" below is not pursued.**
- **Open: whether route A stays the first step.** §6 drafted it as one, to prove the
  library before the engine is replaced. With route B decided, what only route A needs
  (the engine's textures as a frame pass's inputs, §8 item 2) would be written to be
  removed again.

The assessment the decision was taken on, written on 2026-12-03 from the above:

**HVT is worth its cost only if route B is a goal.**

- **For it:**
  - It is the ready-made way past `UsdImagingGLEngine`'s fixed task list (§5): MSAA,
    shadows, overlays over other renderers and one population for all viewports need an
    engine of our own, and HVT is one.
  - Its tasks are written against Hgi, where our own post passes are tied to the OpenGL
    framebuffer.
  - It is actively maintained, the outline most recently, and keeps older OpenUSD
    releases working.
  - Apache-2.0 fits both configurations.
  - SSAO works without the fork.
- **Against it:**
  - Route A uses the least of it at nearly the full cost: two fullscreen shaders and the
    outline tasks, for a third submodule, a build on three platforms, the licence audits,
    and an HVT bump with every OpenUSD bump.
  - No tag for 26.08; pre-1.0; driven by Autodesk's products; fixes upstream need a CLA.
  - The fork-only parts sit where route B wants them (§2).
  - Ambient occlusion probably lands after the view transform (§8 item 2).
  - The outline swap replaces working code: the width (§8 item 5), the draw order (§8
    item 9), hover (decision 6).
- **Without route B:** FXAA and SSAO as two passes of our own in `ViewportOverlayRenderer`,
  which already draws after Hydra on all three platforms, and the instance outline fixed
  on its own. No dependency.
- **With route B:** phase 0, time-boxed. Then ambient occlusion and FXAA before the
  outline, the other way round from §6's phases 1 and 2: they add, where the outline
  replaces.

## 10. Sources

- [Hydra Viewport Toolbox](https://github.com/Autodesk/hydra-viewport-toolbox): `README.md`,
  `CMakeLists.txt`, `vcpkg.json`, `docs/framepass.md`, `docs/outline.md`, `docs/wboit.md`,
  `docs/build.md`, and the headers under `include/hvt/`; on 2026-12-03 also
  `source/tasks/ssaoTask.cpp`, `source/engine/framePass.cpp`, `taskCreationHelpers.cpp`,
  `hgiInstance.cpp` and `renderIndexProxy.cpp`, `source/geometry/geometry.cpp`, and the
  repository's tags
- OpenUSD 26.08's `usdImagingGL/engine.h`, `hdx/taskControllerSceneIndex.h`,
  `hd/renderer.h` and `hd/renderDelegateAdapterRenderer.h`, from the install usdcc builds
  with
