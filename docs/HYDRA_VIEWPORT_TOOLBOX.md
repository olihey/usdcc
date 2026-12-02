# Hydra Viewport Toolbox

Status: **research and a draft plan** (2026-12-02). Nothing was built or run: every claim
about HVT comes from its sources and docs, and every claim about fitting usdcc is unproven
until phase 0 (§7).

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
| Tags | `v0.25.11.0`, `v0.26.05.0`; one GitHub release (2026-01-21) |
| Public issues | 2, both open |
| Stars | 38 |

- **Actively maintained**, and following OpenUSD's development branch: recent commits add
  guards for `HD_API_VERSION >= 111`, while our 26.08 install has 103.
- **Pre-1.0.** The API still changes: a commit of 2026-11-09 removed the static `New()`
  factories. Pin a commit and expect work at each bump.
- **Little use outside Autodesk is visible.** Two public issues in twenty months, and the
  commit messages carry Autodesk's internal ticket numbers. Part of the code serves "Flash",
  a render delegate that isn't public.
- **Some paths need Autodesk's OpenUSD fork** (`ENABLE_ADSK_OPENUSD_PENDING`, off by
  default). It appears in the frame pass, the Hgi instance, the render index proxy, task
  creation, geometry and the SSAO task. What is lost without it was not checked.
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
  `QWindow` ([hydra_viewport_window.cpp](../src/cpp/usd/src/hydra_viewport_window.cpp)).
  On macOS Storm renders with Metal and Hydra composites into that framebuffer
  ([MACOS.md](MACOS.md) §3).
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
| **Layered frame passes**, from different render delegates | Only the selection overlay, by hand | With route B: Storm's guides, wireframe and outline over Cycles, Arnold or MoonRay |
| **Several views on one render index** (`PickViewParams`) | Each viewport window populates the stage again | With route B: one population for all viewports of a stage. Matters on the 100k-prim stages the Outliner work targeted |
| **Scene index filters**: bounding box, wireframe, display style override | Shading modes through `drawMode` | Heavy prims as boxes; wireframe for the selection only. Scene indices need no frame pass, but our engine has no hook to append one |
| **Tiled rendering** (`TileIterator`) with margins for screen effects | Nothing | Storm images larger than a render buffer, for playblasts |
| **Matcap** shader and image | Nothing | A possible shading mode. Only the resources were seen; how it is switched on was not checked |
| **AOV visualisation** (`VisualizeAovTask`) | The colour AOV only | Depth, normals and IDs in the viewport. Hydra's own task does most of this |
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
  today.
- **For other renderers:** the pass is Storm, so the outline still works over Cycles or
  Arnold. SSAO over a path tracer's image makes no sense and is switched off there.

### Route B: HVT instead of the engine (later, only if A holds up)

`HydraViewportWindow` drives `hvt::ViewportEngine` and one or more frame passes directly.

- **Gained:** MSAA, shadows, layered passes over other renderers, one render index for all
  viewports of a stage, a place to append our own scene indices.
- **To rebuild**, all of which the engine does for us now: switching the renderer plugin,
  renderer settings and commands, pause and resume, the render settings prim, purposes,
  complexity and draw modes, picking resolved back to USD paths and instances, dome light
  visibility, the OCIO view, render stats, and the Metal-to-OpenGL composite on macOS. The
  viewport window calls 26 different methods of the engine.
- **Not a small step.** It touches the 2,300-line viewport window and every doc under
  `VIEWPORT_*.md`.

### How it is built

- **A git submodule at a pinned commit**, `external/hydra-viewport-toolbox`, as qwindowkit
  and ufbx are. Its CMake detects when it isn't the top-level project, so
  `add_subdirectory()` should work.
- **Options:** `ENABLE_TESTS=OFF`, `HVT_BUILD_TEST_FRAMEWORK=OFF`,
  `ENABLE_WARNINGS_AS_ERRORS=OFF`, `HVT_ENABLE_VULKAN=OFF`, and `pxr` found from our
  `USD_INSTALL`.
- **Shared or static:** static would avoid one more library to deploy and sign. Whether
  its shader resources, found beside the library, still load then is to check.
- **Only in `usdcc_usd`'s UI part**, behind one class of ours, so a bump of HVT touches one
  file.

### Phases

| Phase | What | Done when |
|---|---|---|
| **0. Spike** | Build HVT against our OpenUSD asset on Windows, Linux and macOS, with its how-tos 05, 06 and 21. Then a frame pass in a test, fed a colour and depth texture from a `UsdImagingGLEngine` | The how-tos render on all three, and the test shows SSAO over the engine's image. This decides everything below |
| **1. Outline** | `OutlineManager` in place of `SelectionOverlay`, behind a setting until it matches | [VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md) §8's tests pass with it; an instance's outline is whole |
| **2. Ambient occlusion and FXAA** | Two display options, with defaults in Settings > Viewport, per-viewport overrides and session keys, as [VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §4 adds options | A frame with and without each, compared in a test |
| **3. Lead and hover** | A lead colour for the last selected prim; hover reopens decision 6 of VIEWPORT_SELECTION.md | Decided first |
| **4. Decide on route B** | With phases 1 to 3 in use for a while | A written decision |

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

And without a menu entry: several viewports of one stage sharing one population.

## 8. Risks and open questions

1. **Does it build against our OpenUSD?** Ours is NVIDIA's fork at 26.08
   (`deps/usd.json`). HVT pins stock 26.8. Phase 0.
2. **Do an engine's textures work as a frame pass's inputs?** The binding takes a texture
   handle, a render buffer and a renderer name. Whether a handle alone is enough, and
   whether the engine's colour is before or after its colour correction, is to try.
   Ambient occlusion belongs before the view transform.
3. **macOS.** Storm is Metal there and the viewport's framebuffer is OpenGL. HVT's present
   task has to make the same composite the engine does.
4. **Two Hgi users in one context group.** HgiGL's garbage lists are static and shared; the
   viewport already works around that for several engines (the comment at
   `hydra_viewport_window.cpp` line 104). A frame pass of ours joins that.
5. **Outline width.** Ours is a free width in pixels, HVT's is bounded by its kernel. If
   the widest setting can't be matched, either the setting's range shrinks or
   `SelectionOverlay` stays for wide lines.
6. **Shadows without HVT.** A subclass of `UsdImagingGLEngine` reaches
   `_taskControllerSceneIndex->SetEnableShadows()`. If that is all that's wanted from
   route B's list, it is far cheaper. Untested.
7. **API churn.** Pre-1.0, driven by Autodesk's products. Each OpenUSD bump of ours needs a
   matching HVT commit, and the canary run of [USD_PLUGINS.md](USD_PLUGINS.md) §9 should
   build it too.
8. **What `ENABLE_ADSK_OPENUSD_PENDING` takes away** when off, in the SSAO task above all.

## 9. Sources

- [Hydra Viewport Toolbox](https://github.com/Autodesk/hydra-viewport-toolbox): `README.md`,
  `CMakeLists.txt`, `vcpkg.json`, `docs/framepass.md`, `docs/outline.md`, `docs/wboit.md`,
  `docs/build.md`, and the headers under `include/hvt/`
- OpenUSD 26.08's `usdImagingGL/engine.h`, `hdx/taskControllerSceneIndex.h`,
  `hd/renderer.h` and `hd/renderDelegateAdapterRenderer.h`, from the install usdcc builds
  with
