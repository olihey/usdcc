# RTX Render

RTX Render is an optional C++ plugin using NVIDIA ovrtx and ovstage. It displays
images through CUDA/Vulkan interop, supports camera navigation, and highlights
selection made elsewhere in usdcc. It has no picking or gizmos, and no ground grid;
it doesn't use the viewport background color ([VIEWPORT_GRID.md](VIEWPORT_GRID.md) §2). The Python RTX
plugin and helper have been removed; V-Ray and generic Python panels remain.

## Setup

The initial platform is Windows x64 with an RTX GPU. Validation used Windows 11,
RTX 4090, driver 621.14, OpenUSD 26.08, Qt 6.11.1, MSVC 19.44 and CUDA toolkit
12.8. Other GPU/driver combinations require validation; Linux is not implemented.
Missing runtimes, unsupported drivers and CUDA/Vulkan device mismatches produce
an error in the panel and Log.

Exact SDK builds and loader SHA-256 hashes are pinned in
[deps/rtx-native.json](../../deps/rtx-native.json). Both CMake and runtime loading
check identity; the public version alone is insufficient. Use complete matching
native SDK packages, containing bin, headers/import libraries for building, and
`<name>-build-info.json`. Loading is deferred until Render. RTX requests no
Python packages.

```powershell
python tools/build.py --usd-install C:\usd\install --with-rtx `
  --ovrtx-root C:\sdk\ovrtx --ovstage-root C:\sdk\ovstage
python tools/run.py --usd-install C:\usd\install
```

Options remain in the CMake cache. run.py adds build/plugins to the plugin search
path when native RTX is enabled. Direct executable launches need
`--plugin-path <repo>\build\plugins`. `--without-rtx` disables native RTX and GPU
tests. Fresh default builds omit RTX and need no vendor SDK or CUDA toolkit.

Runtime roots resolve in this order: `USDCC_RTX_OVRTX_ROOT` and
`USDCC_RTX_OVSTAGE_ROOT`; then runtime.json beside usdcc-plugin.json; then
runtime/ovrtx and runtime/ovstage beneath the plugin folder. Roots point at the
package directory, not bin. Example runtime.json:

```json
{"ovrtx": "C:/sdk/ovrtx", "ovstage": "C:/sdk/ovstage"}
```

### Libraries of the same name

ovrtx brings libraries that usdcc has others of under the same name. Windows gives a library that
asks for `openvdb.dll` the one the process already has, and ovrtx's needs functions only its own
has: `ovrtx_initialize` then fails with "Failed to load CRenderApi shared library". Two are kept
apart, each in its own way:

| Library | How | Why not the other way |
|---|---|---|
| `openvdb.dll` | An activation context around the worker's ovrtx calls (`OwnLibraries` in [rtx_engine.cpp](../../src/plugins/rtx_render_native/src/rtx_engine.cpp)) names ovrtx's copy by its path. Both are loaded, and each side has its own | Cycles, usdcc Render, OpenImageIO and Hydra share one, so it can't be linked into them |
| `draco.dll` | usdcc has none: on Windows [a patch](../../deps/patches/windows/build_usd-draco-static.patch) links Draco into OpenUSD's `usdDraco` and Adobe's `usdGltf` | `ov_25.11usd_ms.dll`, which asks for it, has a manifest inside, and Windows then uses that in place of the context |

The other names in both (Alembic, Imath, oneTBB) are shared without harm.
[tests/rtx_library_names_test.py](../../tests/rtx_library_names_test.py) fails when OpenUSD, a pack or
a new ovrtx brings another. An OpenUSD older than the patch has a `draco.dll`, and RTX Render
doesn't start with it.

## Using the view

Open RTX Render from the stage view menu and press Render. Real-Time, Path Tracing
and Minimal are available. Path Tracing starts with one sample and refines toward
its sample budget; the other modes use a frame budget. Cold
shader compilation can take minutes. Status and Log report progress while Qt
continues processing events.

With its own camera exposure, ovrtx renders lights about 1/1134 as bright as Storm.
**Match Storm light intensities** (on by default) gives the RTX
camera unit exposure instead, with **Intensity multiplier** on top. Turn it off for scenes
lit for Omniverse. Lights themselves aren't changed, so distant and normalized sphere
lights still differ ([RTX_LIGHT_INTENSITY.md](../in-progress/RTX_LIGHT_INTENSITY.md)).

The toolbar has the app's icons (▶/■, ⟳, 💾, ⚙); everything else is in the options
menu (☰), as [RENDER_VIEW_PANEL.md](RENDER_VIEW_PANEL.md) §1 describes.

| Control | Where | Behavior |
|---|---|---|
| Render / Stop | ▶ / ■ | Start or prevent new submissions; retain the latest image and queued changes |
| Refresh | ⟳ | Replace the snapshot with the current app stage |
| Save Image | 💾 | Read back the completed clean GPU frame without selection outlines: through the view transform for PNG, JPEG or TIFF, linear for OpenEXR (not with RTX Tonemap) |

A viewport broadcast of the view reads each shown frame back too, on a worker thread and only
while it watches ([VIEWPORT_BROADCAST.md](VIEWPORT_BROADCAST.md) §11.10).
| Settings | ⚙ | Settings > RTX |
| Camera | Options | Follow the viewport, choose a scene camera, or use a panel-local Free Camera |
| Resolution | Options | Fit the panel or use a fixed output size |
| Update on Edits | Options | Follow edits elsewhere; unsupported incremental edits reload the snapshot |
| View Transform | Options | The OCIO view the linear `HdrColor` frame is shown with (the app's; [COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) §5) |
| Render Settings | Options | The panel's own Mode, budgets, light matching and RTX Tonemap (below); a change reloads |
| Fit to View | Options, or the Fit to view shortcut (F) over the image | Frame the whole scene |
| Reset Camera | Options, or Home over the image | Restore the default orbit pose |
| Orbit | Left drag, or the navigation scheme's (Alt+left) | [NAVIGATION.md](NAVIGATION.md): Settings > Navigation's scheme, as in the viewport |
| Pan | The scheme's (middle drag) | |
| Zoom | Wheel, a pinch, or the scheme's (Alt+right drag) | |

**Render Settings** ([RENDER_VIEW_PANEL.md](RENDER_VIEW_PANEL.md) §9) are each panel's own.
Settings > RTX gives their defaults, and a value left at its default follows a change there.
Sessions and Duplicate keep the values set.

| Setting | Key | Default |
|---|---|---|
| Mode | `rtx:mode`: Real-Time, Path Tracing or Minimal | Settings > RTX > Mode |
| Real-Time / Minimal frames | `rtx:frames`, 1–4096 | Settings > RTX's frame budget |
| Path Tracing samples | `rtx:samples`, 1–4096 | Settings > RTX's sample budget |
| Match Storm light intensities | `omni:rtx:usdcc:matchStormLights`, as final renders' | Settings > RTX > Lighting |
| Intensity multiplier | `omni:rtx:usdcc:lightMultiplier`, as final renders' | Settings > RTX > Lighting |
| RTX Tonemap | `rtx:tonemap`: ovrtx's own tonemapped `LdrColor`, as Omniverse shows it, instead of `HdrColor` through the view transform | Off |

Navigation switches to Free Camera. It never edits authored cameras, moves the
followed viewport, changes selection or creates undo entries. Duplicate panels
own independent viewing cameras. Letterbox bars ignore input; logical coordinates
avoid applying display scale twice.

Selection synchronization is one-way: app selection becomes orange renderer-only
outlines. Selected containers expand to renderable descendants, including instance
proxies. Highlights refresh after Done and with Update on Edits off; Stop/hiding
retain the newest selection until rendering resumes. Paths absent from the
snapshot are excluded until reload. With a selection, each frame is rendered once,
with its outlines; the clean GPU companion Save writes is rendered once more only
for the converged frame. Save while stopped after that reads the companion without
submitting another render; Save before it renders one then (while rendering; stopped,
the frame shown is saved with its outlines).

## Final renders

The plugin also adds RTX as a final renderer ([FINAL_RENDER.md](FINAL_RENDER.md) §3.2), in
[rtx_final.cpp](../../src/plugins/rtx_render_native/src/rtx_final.cpp). It's a `SceneFileRenderer`:
the app writes each task's scene, and RTX adds its own touches:
- **Light matching:** emission is scaled, as the panel does.
- **The camera:** a private camera at `/__usdccRtxFinal/Camera`, from the task's camera prim at
  the frame. The panel's light matching sets its exposure.
- **The product:** its `omni:rtx:rendermode`, `omni:rtx:pt:samplesPerPixel` 1 for path tracing,
  and an `HdrColor` var only.

**The engine:**
- **Each task gets a `RtxEngine` of its own** on the shared native worker.
- **No window:** its bridge is CUDA only ([headless_bridge.cpp](../../src/plugins/rtx_render_native/src/headless_bridge.cpp)).
  It copies each frame from the GPU to the CPU, where the task reads it as linear floats
  (`GpuFrame::readLinear()`).
- **When it's done:** at the budget, as the panel's Done (path tracing's samples, or the other
  modes' frames), or at the job's time limit with the latest frame. Then the engine is closed.

| Setting | Attribute | Default |
|---|---|---|
| Mode | `omni:rtx:rendermode`: PathTracing, RealTimePathTracing, MinimalRendering | PathTracing |
| Samples / frames | `omni:rtx:usdcc:samples` | Settings > RTX > sample budget (128) |
| Match Storm light intensities | `omni:rtx:usdcc:matchStormLights` | Settings > RTX's |
| Intensity multiplier | `omni:rtx:usdcc:lightMultiplier` | Settings > RTX's |

Its namespace is `omni`: `UsdRenderComputeSpec` matches a namespace by its first part only.

**Limits:**
- **Whole frames only.** Whether ovrtx honours the product's `dataWindowNDC` hasn't been checked
  on a GPU, so tiles are off.
- **Color only.**
- **The frame's time:** the scene's start and end time code. Whether ovstage evaluates time
  samples there hasn't been checked either.
- **What the tests cover:** the controller, scene and settings are tested with a fake engine
  (`rtx_native_final`). The headless bridge and a real final render need the GPU validation
  above.

## MDL materials

ovrtx 0.6 has no setting for MDL search folders, so usdcc's (Settings > Materials > MDL) reach it this way
([MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) §3.5, milestone B): the snapshot names each module they have by its
file, and `MDL_USER_PATH` is set to them before ovrtx starts, for their imports. The plugin also adds the runtime's
own `bin/library/mdl` to the Material Editor's folders, so its OmniPBR is offered. A module neither has is left to
ovrtx's own library, and Log says which. Not yet validated on Windows.

## Architecture and limits

[rtx_render_native](../../src/plugins/rtx_render_native) derives from the shared
[RenderViewPanel](RENDER_VIEW_PANEL.md). rtx_panel.cpp owns the controller; engine
and presentation interfaces allow SDK-independent tests. RtxEngine serializes
vendor API work on a persistent worker. The UI supplies owned snapshots and
copied values, never app-stage pointers. Scene/view/selection revisions reject
obsolete frames.

The bridge flattens unsaved/session opinions under the resolver context on the UI
thread (`takeSnapshotSource()`); on a worker (`finishSnapshot()`) it scales emission,
anchors assets, creates collision-free private camera/product prims only in the
snapshot, finds the geometry that can be highlighted, and writes the file. A reload
asked for meanwhile drops the snapshot being made; camera moves and live edits made
meanwhile are given again once it is there. Camera, size, transforms and the values
of lights' numeric inputs (intensity, color…, when only the value changed:
`liveEdits()`) update in place; other edits or failed writes replace the snapshot. Rendering uses the panel's time, which follows the timeline ([ANIMATION.md](ANIMATION.md) §6.6).

```text
ovrtx CUDA output -> shared Vulkan buffer -> Vulkan image/blit -> Qt QWindow
```

CUDA/Vulkan devices are matched by UUID. A bounded ring retains frames until GPU
consumers finish; only Save and diagnostics read pixels to the CPU. The custom
Vulkan window keeps vendor/CUDA/Vulkan dependencies out of the app core.

The renderer runs inside usdcc, so a native SDK/driver crash can affect the app.
Stop cannot cancel a call already executing inside the SDK. Deletion retires
resources after their users finish. App close drains SDK/GPU work with a
responsive progress dialog; cancelling close keeps the app available. C++ does
not remove material translation cost.

**Unresolved content:** the reported omniverse_preview.usda scene, with roughly
1,550 MDL shaders, produced no frame in a bounded ten-minute Python diagnostic at
512 x 512 and one sample. Stacks were in MDL translation. The native cutover does
not establish that this scene renders successfully. Broader MDL/MaterialX fidelity,
relative assets, alpha/color and long-running stability still need acceptance.
Portable fixtures do not prove every production scene.

## Deployment and upgrades

```powershell
# Native plugin using external runtime roots on the target:
python tools/deploy.py
# Explicit local portable bundle with native runtime bins and licenses:
python tools/deploy.py build\rtx-package --bundle-rtx-runtime
# Omit RTX even when it was built:
python tools/deploy.py build\without-rtx --omit-rtx
```

Deploy copies only the built native artifact into plugins/rtx_render, excluding
the development runtime.json, Python RTX bindings and duplicate RTX examples.
SDK files remain external by default. Explicit bundling copies native bin trees,
identity metadata, LICENSE and THIRD-PARTY-NOTICES. Bundling is a packaging
capability, not a statement that redistribution rights were reviewed; consult
the supplied SDK terms for the intended distribution. Target machines need no
CUDA/Vulkan development tools. Disabled builds ignore stale RTX build artifacts.

Plugin ID `org.usdcc.rtx-render` and panel ID `org.usdcc.rtx-render.view` are
preserved for layout restoration. RtxRender/maxFrames seeds the new frame/sample
budgets once; existing new values win. Mode/edit delay retain their keys. Mode, the budgets
and light matching are now the defaults of each panel's Render Settings: a panel that leaves
one at its default follows a change in Settings, where Mode used to be read once, by new panels. Retired
Python copies with this plugin ID are ignored before duplicate resolution and
package planning, including higher-priority user copies. Remove obsolete copies;
they cannot serve as a fallback. Deploy replacement removes stale deploy files.
Previously installed shared Python packages remain because user scripts may use
them.

### Licensing: ship the plugin, not the runtime

Checked on 2026-11-08 against what NVIDIA publishes online. This is not legal advice, and the LICENSE
in the pinned ovrtx 0.6.0 package wasn't read, as no copy was on the machine; GitHub's current one was.

- **The plugin** is usdcc's own code under its BSD-3-Clause licence, and ships with every deploy.
- **ovrtx and ovstage** are NVIDIA's. PyPI marks ovrtx `LicenseRef-NvidiaProprietary` and Alpha; its
  LICENSE points to the NVIDIA Software License Agreement and the Product Specific Terms for AI Products.
  ovstage states no licence of its own. Those terms allow distribution only "as part of a Customer
  Product", and with conditions:
  - the grant is "subject to the Part Number or Order Form and payment of fees", and it isn't clear that
    covers a free download with no order;
  - end users need terms "at least as protective as" NVIDIA's, which usdcc's BSD licence isn't;
  - Omniverse software is "licensed solely to run on systems with NVIDIA Platforms";
  - no modifying the runtime or removing its notices, and NVIDIA may ask for usage reports, up to monthly;
  - pre-release software is "not intended for use in business-critical systems".
- **The Omniverse MDL files** that come with ovrtx haven't been reviewed (MATERIAL_EDITOR.md §6, 7).

So a public deploy omits the runtime, as the default deploy does, and each user installs ovrtx and accepts
NVIDIA's terms themselves. Don't publish a `--bundle-rtx-runtime` deploy without NVIDIA's written agreement
that free ovrtx can be redistributed inside a BSD-licensed app, and on which end-user terms.

Sources: [ovrtx on PyPI](https://pypi.org/project/ovrtx/),
[its LICENSE](https://github.com/NVIDIA-Omniverse/ovrtx/blob/main/LICENSE),
[NVIDIA Software License Agreement](https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-software-license-agreement/),
[Product Specific Terms for AI Products](https://www.nvidia.com/en-us/agreements/enterprise-software/product-specific-terms-for-ai-products/).

## Validation and milestone record

M1-M4 supplied the native plugin, presentation, stage bridge, navigation and
highlighting. M5 adds SDK-independent scheduler/stage/runtime/controller tests,
explicit GPU tests and packaged-app validation. M6 removes Python RTX source,
tests and package declarations, switches deployment, handles legacy user copies,
and updates documentation. Generic Python package/index tests and V-Ray remain.

M5's automated coverage and deploy checks and M6's implementation cutover are
complete. Broader production-content acceptance remains open as recorded below.

Normal CI uses --without-rtx. The real native controller, stage bridge and navigation
tests still build without vendor headers, DLLs, CUDA, Vulkan or a GPU. The native
activation/layout/migration test additionally runs when the plugin is built and
checks missing roots without initializing a GPU.

```powershell
python tools/build.py --with-rtx --rtx-gpu-tests
cmake --build build --config RelWithDebInfo --target rtx_gpu_test_bins
ctest --test-dir build -C RelWithDebInfo -L gpu --output-on-failure
ctest --test-dir build -C RelWithDebInfo -LE gpu --output-on-failure --timeout 900
python tools/ci/rtx_smoke_test.py --deploy build\rtx-package
```

GPU tests are opt-in, labeled gpu/rtx, serialized and bounded. They use the
repository-owned test_data/rtx_native_m1.usda in all three modes, compare outlined
and clean output, and verify exact CUDA/Vulkan transfer, resize/hide/show and
retirement with Vulkan validation. The host must supply the validation layer.
The manual rtx-gpu.yml workflow requires a prepared self-hosted Windows RTX
runner; hosted CI skipping GPU work does not count as GPU validation.

The packaged test uses a fresh profile, Windows-only PATH, no development locator
or RTX Python packages. It verifies DLLs load inside the package, a frame and
clean save complete, the source stays unchanged, no Python RTX imports occur,
and app exit drains normally. Use --mode MissingRuntime for an external-root
deploy with no roots, or --mode Omitted for an --omit-rtx deploy. Artifacts remain
under build/rtx-packaged-smoke by default.

Validation record, 2026-11-07, on the environment above:

| Area | Result / remaining acceptance |
|---|---|
| GPU | Four labeled tests passed: three modes and interop; zero Vulkan validation errors |
| Earlier app coverage | 18 navigation/selection/lifecycle scenarios passed with Storm; source, selection, undo and followed viewport unchanged |
| Regression | Full non-GPU suite passed: 328 test cases across core, UI and Python/plugin executables; final targeted native run passed 91 checks |
| Build without RTX | Separate build with native target off and both SDK roots empty passed 7 native tests / 68 checks, including the real Qt controller |
| Packaged native render | Fresh pre-startup test profile, Windows-only PATH and bundled native SDKs: 1280 x 720 frame, clean Save while stopped, unchanged source, no Python RTX imports and normal exit |
| Missing runtime / omission | Both isolated packaged-app checks passed; replacing a deploy with --omit-rtx removed stale native files |
| Upgrades | Tests passed settings migration, valid/malformed legacy-copy exclusion, old saved-layout restoration, independent duplicate cameras and deferred GPU initialization |
| Difficult MDL content | Open; ten-minute first-frame failure above |
| Content/driver matrix | Broader materials, alpha/color, multi-GPU, stability and additional drivers unverified |

The implementation cutover does not close remaining content acceptance items.
Record additional evidence here as runs complete.
