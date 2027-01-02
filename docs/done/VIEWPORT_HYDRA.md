# How the viewport draws with Hydra

Status: **built on 2027-01-02, checked on macOS only.** The viewport draws through OpenUSD's own tasks.
Autodesk's Hydra Viewport Toolbox (HVT), which drew it from 2026-12-04 until then, is gone, and
with it ambient occlusion, FXAA and HVT's outline (§4). How HVT came in, and what was measured with
it, is in [HYDRA_VIEWPORT_TOOLBOX.md](HYDRA_VIEWPORT_TOOLBOX.md).

## 1. The parts

| Part | Where | What it does |
|---|---|---|
| `ViewportHydra` | `src/cpp/usd/src/viewport_hydra.h` | What a viewport, or a layer over it, asks of Hydra: a camera, lights, options, a frame, a pick |
| `SharedScene` | `viewport_hydra.cpp` | A render delegate, its render index, and the stage's scene indices. Viewports on Storm that show the same scene hold the same one |
| `ViewportFramePass` | `viewport_frame_pass.h` | One viewport's camera, lights, render buffers and tasks in a render index. Each viewport has its own |
| `GlArena` | `viewport_gl_arena.h` | The framebuffer objects HgiGL keeps for one GL context |

**Why not `UsdImagingGLEngine`:** it owns its render index, so each viewport would load the stage
again. On 64,000 cubes the first viewport's first frame takes 920 ms and a second one's, from the same
render index, 94 ms
([HYDRA_VIEWPORT_TOOLBOX.md](HYDRA_VIEWPORT_TOOLBOX.md) §6 "Phase 5", which also says who shares and
when a viewport leaves).

## 2. The frame pass

`ViewportFramePass` is built on `HdxTaskControllerSceneIndex`, the scene index
`UsdImagingGLEngine` takes its tasks from too. It makes the camera, the lights, the render
buffers and the tasks as Hydra 2 prims under a path of the pass's own, so several passes live in one
render index. The pass gives it a frame's values (`setFrame()`) and runs its tasks with an `HdEngine`.

Some tasks are usdcc's own, in a retained scene index beside the controller's:

| Task | Why |
|---|---|
| `HdxSimpleLightTask`, in place of the controller's | It takes every light in the render index. The controller can't leave any out, so a viewport would be lit by the others' camera lights too. Ours has the other passes' paths in `lightExcludePaths` |
| `HdxAovInputTask`, in place of the controller's | Only with usdcc NPR's lines in mirrors apart: an AOV other than color is shown as the color ([VIEWPORT_LAYERS.md](../in-progress/VIEWPORT_LAYERS.md)) |
| `MirrorLinesTask` | Puts layers' lines into the picture's mirrors, before the color correction |
| `AovPictureTask` | The picture of an AOV other than color, before the present ([VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) §8) |

## 3. Worth knowing

- **The order of the calls matters.** `SetRenderBufferSize()` comes before `SetFraming()`, as the
  part of the framebuffer presented into is worked out from both.
- **Several render outputs unset the viewport's.** `SetRenderOutputs()` with more than one AOV leaves the
  controller with none to show, so the pass says color afterwards.
- **A light of a renderer other than Storm** is a prim of the scene, where its transform is the
  light's place in the world. The camera light is given in the camera's space, so the pass
  turns it. Storm's task has the lights as they are.
- **The delegate is told of the Hgi** when it's made (`HdRendererCreateArgsSchema`). Without it Storm
  asks the platform's default one whether it can run.
- **Of two scene indices in a render index, the one inserted first is the stronger.** The controller's
  camera has an f-stop of 0 and a place, so a camera's lens and shutter
  ([VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) §3) go in before the controller, or there is no depth of
  field and no motion blur of the camera's.
- **A render index goes before its delegate,** and both before the Hgi.

## 4. Why HVT went

HVT's frame pass did what OpenUSD's task controller does. What it had besides was ambient occlusion,
FXAA, and an outline behind a setting, which never replaced usdcc's own. Against that stood a
submodule pinned to a commit, three fixes of ours to its sources (the outline a frame late on macOS, a
crash with Cycles, no camera light with RenderMan), shaders to deploy, and work at each OpenUSD
version.

What went with it:

| | |
|---|---|
| Ambient Occlusion, Anti-aliasing (FXAA) | The display options, their settings (`Viewport/ambientOcclusion`, `Viewport/fxaa`), and `usdcc:viewport:ambientOcclusion` and `fxaa` in a viewport saved in the stage. Storm's multisampling stays |
| HVT's outline | `Viewport/hvtOutline`, with the lead's color (`Viewport/leadColor`) and the outline under the cursor (`Viewport/hoverHighlight`), which only it had |

A session, settings file or stage that still has one of them loads as before, and it's ignored.

**What the outline did better:** a native instance behind another of the same prototype was
outlined whole ([VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md) §7). usdcc's own cuts it there.

## 5. Checks

Run on 2027-01-02 on macOS (Apple silicon, Metal, OpenUSD 26.11), a build with HVT against one without:

- **Storm: the same, byte for byte,** in 90 pictures: shading modes, complexity, the display options, the
  view transforms and no OCIO, AOVs, selections, instances, layers, Color By, and two viewports that share
  a render index. usdcc NPR's 14 are the same too.
- **Embree and Cycles** differ by their noise only, Embree's as much as two runs of one build do.
- **Clicks:** 126 on a grid, on Storm, Embree, Cycles, usdcc Render and usdcc NPR. All pick the same prims.
- **usdcc Render is lit by the viewport's lights now.** With HVT its camera light and dome light never
  reached it: a stage with a light of its own was black where that light didn't shine.
- **Depth of field** in Cycles and usdcc Render, the resolution gate (`tests/viewport_gate_check.py`) and
  lines in mirrors (`tests/viewport_mirror_lines_check.py`) are as before.
- **Motion blur** of a moving stage camera shows in usdcc Render, and in Cycles with its setting
  `cycles:integrator:motion_blur` on, which is off at first.
- **Guard Malloc** finds nothing while stages and layers change, or a viewport switches to Cycles or usdcc
  NPR and back. With Embree the app crashes under it at the first frame, with HVT too: Embree reads past the
  end of a mesh's points, which `hdEmbree` hands it without the padding it wants.

**Not run:** Windows and Linux, where Storm draws with OpenGL. Two viewports there, and one closed while
the other draws, are what to try first. Arnold and RenderMan.

To compare two builds again: [tools/viewport_frames](../../tools/viewport_frames/README.md).
