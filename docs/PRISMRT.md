# PrismRT (plan)

Building [PrismRT](https://github.com/joaovbs96/prism-rt), a path tracer for OpenUSD with
MaterialX materials on the CPU and the GPU, as a USD plugin pack. The pack framework is
[USD_PLUGINS.md](USD_PLUGINS.md).

**Status (2026-12-21):** the first two phases of §6, on one Windows machine. Built by hand,
PrismRT renders on the CPU through OpenUSD and in usdcc's viewport (§8). The pin, its hook and
the check scene are written, and the pack they build passes its check, rendering included
(§9). CI hasn't built it, and usdcc itself knows nothing of PrismRT yet (§4). What is marked
*read, not tried* comes from PrismRT's documentation and source at `v1.0.1`.

## 1. Short answers

| Question | Answer |
|---|---|
| Can a release have it? | Yes by licence. As a **separate download** (`optional` set), as Cycles is |
| Licence | Apache-2.0, with a `NOTICE`. usdcc stays BSD-3-Clause (§3) |
| Platforms | Upstream builds Windows x64, Linux x64 and macOS arm64. Here Windows x64 first (§6) |
| Devices | CPU (Embree), Vulkan (ray queries), Metal. CPU first, since a hosted runner can check it |
| Does it build against our OpenUSD? | Yes, on Windows: against the asset, with MSVC and Python 3.13, in about 2 minutes (§8.1) |
| Does it render here? | Yes, on the CPU: UsdPreviewSurface and a MaterialX `standard_surface`, through OpenUSD and in usdcc's viewport (§8.2, §8.4) |
| Patches | One, to its CMake files and none to its source: a configure check that fails on an install like our asset (§2.3). hdPrism needs no patched OpenUSD and brings its own scene index for implicit shapes |
| Nodes in the Material Editor | Nothing to add: it renders MaterialX (`mtlx`) and UsdPreviewSurface, which the editor has |
| Size | 58 MB zipped, 118 MB installed, 108 of them `libmdl_sdk.dll` (§9) |

## 2. The build

Baseline: PrismRT `v1.0.1` (2026-12-17, commit `a108569c`), two days after its first release.
One author, and `main` moves daily, so the pin names a tag.

Upstream's own packages can't be used: their hdPrism is built against a stock OpenUSD 26.08 with
Python 3.12 and its own oneTBB 2022.2, not against our asset.

### 2.1 Versions

PrismRT's configure fails below a hard minimum and warns below the oldest version it is tested
with (`tools/deps.json`, `cmake/PrismDeps.cmake`).

| Library | Our asset | PrismRT: hard minimum, its own pin | |
|---|---|---|---|
| OpenUSD | 26.11.1 | 26.08, 26.08 | Upstream tried 26.11.1; it needs OpenColorIO on `CMAKE_PREFIX_PATH`, which the asset has |
| MaterialX | 1.39.5 | 1.39.3, 1.39.5 | The same version, which matters: PrismRT's material repairs are written for it |
| oneTBB | 2021.12 | 2021.3, 2022.2 | |
| Embree | 4.3.3 | 4.0, 4.4.0 | |
| OpenImageIO | 3.1.8 | 2.5, 3.1.14 | |
| OpenEXR | 3.3.6 | 3.2, 3.5.2 | Below the tested 3.5.2: a warning |
| OpenColorIO | 2.4.2 | 2.2, 2.6.0 | Below the tested 2.5: a warning, and no ACES 2.0 views |
| OpenSubdiv | 3.6.1 | 3.5.1, 3.6.1 | |
| Python | 3.13 | none, 3.12 | Only the version check |

- On Windows the configure also fails when a version differs from PrismRT's own pin. The build
  passes `-DPRISM_STRICT_DEPENDENCY_VERSIONS=OFF`, which upstream has for a host that brings its
  own libraries.
- **An OpenUSD from before the 26.11.1 pin can't be used:** its OpenEXR 3.1 is below the hard
  minimum. A local trial needs the current asset in a new folder (`tools/fetch_usd.py`).
- PrismRT needs MaterialX's MDL generator and the `libraries/mdl` folder. The asset has both
  (`MaterialXGenMdl.dll`, and `libraries/mdl` beside the other MaterialX libraries).
- The versions in the table's second column are read from the fetched asset.

### 2.2 What the pack brings

What PrismRT needs and the asset doesn't have:

| Library | For | Plan |
|---|---|---|
| NVIDIA's MDL SDK 2026.0.2 | Every material, on the CPU too | Built from source without CUDA, as upstream does (below) |
| zstd | Its texture files; a CMake package, which the asset has none of | Static, built by the hook |
| DXC | The GPU devices compile their kernels with it when a scene is prepared, as a program of its own | Shipped with the pack once a GPU device is built (phase 3). Not needed for the CPU |
| Vulkan headers | The Vulkan device. PrismRT loads the system's Vulkan itself | A download, build only |
| Open Image Denoise | The denoiser, on by default upstream | Optional. Off at first (§2.4) |
| vk_oidn | Denoising on Vulkan; a prebuilt static library, Windows only | Optional, after Open Image Denoise |
| SPIRV-Cross | The Metal device, linked statically | macOS, phase 5 |
| libktx | KTX2 textures in glTF | Left out (`-DPRISM_ENABLE_KTX=OFF`): part of it has no open-source licence unless built without ETC unpacking |

**The MDL SDK.** The same version and build that Gatling's pin downloads from NVIDIA
(`2026.0.2`, `391700.2276`). NVIDIA's Windows binary imports `nvcuda.dll`, so it only loads on
a machine with an NVIDIA driver. The hook builds the same source with
`MDL_ENABLE_GPU_BAKER=OFF`, as upstream does (`tools/ci/build_mdl_sdk.ps1`): with clang 12.0.1,
taken out of LLVM's installer with 7-Zip, and Boost's headers, in 3 GB of work folder. Its
image plugin links the asset's OpenImageIO. The pack takes the two files PrismRT loads,
`libmdl_sdk.dll` and `nv_openimageio.dll`, as upstream's own package does.

### 2.3 The pin and the hook

`deps/usd-plugins/prismrt.json` (`win64`, `optional`, `"publish": false`) with
`"hook": "prismrt.py"`, since the build isn't one CMake project. The pin names the two
submodules PrismRT's core compiles in (`external/tinygltf`, `external/tinyobj`), one patch, and
zstd and Boost as downloads. The hook:

1. Builds zstd, static.
2. Builds the MDL SDK (§2.2). A build that is there already is kept: it depends on nothing of
   PrismRT.
3. Configures PrismRT against the OpenUSD install: `-DPRISM_BUILD_HYDRA=ON`,
   `-DPRISM_BUILD_PYTHON=OFF`, `-DPRISM_STRICT_DEPENDENCY_VERSIONS=OFF`,
   `-DPRISM_EMBED_BUILD_PATHS=OFF` (no folder of the build machine in the library),
   `-DPRISM_INSTALL_USDVIEW_PLUGIN=OFF`, `-DPRISM_ENABLE_KTX=OFF`, `-DMDL_SDK_DIR=<the SDK>`,
   the Python the script runs on, and no Vulkan and no denoiser. `-DPRISM_CHECK_SHADERS=OFF`
   while no GPU device is built.
4. Builds `hdPrism` only: not the `PrismRT` command, the tests or the Python package.
5. Lays the files out as a pack, by hand: PrismRT's own install wants every target built.

   ```text
   plugin/usd/hdPrism/resources/plugInfo.json   as upstream writes it (Root "..", LibraryPath
                                                "plugin/hdPrism.dll"), with priority 100
   plugin/usd/hdPrism/plugin/hdPrism.dll
   bin/                                         prism.dll, prism_usd.dll, libmdl_sdk.dll,
                                                nv_openimageio.dll
   bin/resources/default_dome/                  beside prism.dll, where PrismRT looks
   ```

   Later `dxc.exe` and `dxcompiler.dll` in `bin`; on Linux and macOS the libraries in
   `plugin/usd/hdPrism/lib`, never in `lib/` (USD_PLUGINS.md §10.3).

**The patch,** `patches/prismrt-shared-include-folder.patch`. PrismRT's configure checks that
its core library `prism` reaches nothing of OpenUSD (`cmake/PrismCoreWithoutUsd.cmake`), by
include folder among other things. In our asset OpenUSD's headers and those of oneTBB,
OpenImageIO and MaterialX are in one `include`, so the check fails, and no option turns it
off. The patch takes the call out of `cmake/PrismModules.cmake`: one line, in a file the pack
doesn't ship. PrismRT then calls itself `a108569-dirty` in its log.

**The priority.** Upstream's `plugInfo.json` says 0, which is Storm's. The order is ascending,
and MoonRay with 0 became the default renderer of a fresh profile
([MOONRAY.md](MOONRAY.md) §2.1). As built, PrismRT is listed before Storm (§8.2). The hook
writes 100.

**On `PATH`.** Upstream's build copies `prism.dll` and `prism_usd.dll` beside `hdPrism.dll`.
OpenUSD doesn't find them there (§8.2): they have to be on `PATH`, which a pack's `bin` is.
PrismRT finds `libmdl_sdk.dll` the same way, with no variable set (§9).

**Of PrismRT's `resources`** only the default dome goes along. The shader ball and the preview
stage are for its own program's material preview.

### 2.4 Library names shared with other packs

USD_PLUGINS.md §2: two DLLs with one name can't both load in a process.

- **Open Image Denoise.** The Cycles pack has `OpenImageDenoise.dll`, `_core` and `_device_cpu`
  (2.5.0, Blender's build) in its `bin`. PrismRT pins 2.5.1 and accepts 2.3 or newer, under the
  same names. With both packs installed, the one loaded first serves both. So PrismRT starts
  without it, and gets it once both packs carry the same build, or once the check that is still
  to come (no DLL name shared with another pack) says what it allows.
- **The MDL SDK.** Gatling's pack has `libmdl_sdk.dll` too, NVIDIA's build, in its own folder.
  Gatling isn't published and is only for the GPL-3.0 configuration (USD_PLUGINS.md §5), so no
  release has both today. PrismRT takes a `libmdl_sdk.dll` that the process has loaded already,
  before it looks for its own (`src/material/mdl/loader.cpp`, *read, not tried*): after Gatling
  has rendered, it would use Gatling's.
- `prism.dll` and `prism_usd.dll` are names nothing else has.

## 3. Licence

*Read from upstream's `THIRD_PARTY_NOTICES.md`, not from a built pack.* The gate is the same as
for every pack: nothing is published until the collected list is read (USD_PLUGINS.md §5).

- PrismRT is Apache-2.0: the pack needs its `LICENSE` and `NOTICE`, and a file our patches
  change marked as changed. The one patch changes a CMake file, which isn't in the pack (§2.3).
- The pack as built has, under `licenses/usd-plugins/prismrt/`: PrismRT's `LICENSE` and
  `NOTICE`, its `THIRD_PARTY_NOTICES.md`, tinygltf's and tinyobjloader's licences, the MDL SDK's
  three licence files, Boost's and zstd's BSD licence (not its GPL one). Not read yet, and not
  compared with upstream's list.
- What the pack would ship: the MDL SDK (BSD-3-Clause, with Boost headers compiled in, BSL-1.0),
  zstd (BSD-3-Clause; dual-licensed with GPL-2.0, the BSD option taken, as for Cycles), DXC
  (University of Illinois/NCSA), later Open Image Denoise and vk_oidn (Apache-2.0).
- Compiled in: tinygltf with nlohmann/json and stb (MIT, public domain), tinyobjloader (MIT), and
  code derived from NVIDIA's OptiX samples (BSD-3-Clause), OpenImageIO (Apache-2.0), OpenUSD and
  others, each with its notice in upstream's list.
- No GPL code in that list. The MDL SDK built from source is the pack's own build, so the
  question of NVIDIA's binary matching its source (USD_PLUGINS.md §5, Gatling) doesn't come up.
- Not shipped: Apple's Metal shader converter, which can't be redistributed. Upstream's packages
  render on Metal through SPIRV-Cross without it.
- The usdview plugin, the Python package and upstream's two scene plugins (pbrt, Mitsuba) aren't
  in the pack.

## 4. In usdcc

### 4.1 Turning it on

PrismRT finds its data through `PRISM_*` variables, or a `prism-runtime.json` beside its
library. A `prismrt_runtime` beside `arnold_runtime` and `prman_runtime` sets them in-process
before any renderer is asked for, on by default as the pack needs no SDK of the user's:

| Variable | Set to |
|---|---|
| `PRISM_MATERIALX_LIBRARY_PATH` | MaterialX's `libraries` in the deploy: `usd/usdMtlx/resources/libraries` beside OpenUSD's libraries. Its `mdl` subfolder is found from there. **Needed:** PrismRT looks nowhere else, and without it draws every picture magenta (§9) |
| `MDL_SDK_ROOT` | Nothing: the MDL SDK is in the pack's `bin`, and found on `PATH` (§9). `PRISM_MDL_SDK_ROOT` wouldn't do it (§8.2) |
| `PRISM_DXC` | The pack's `dxc`, once a GPU device ships |
| `PRISM_CACHE_DIR` | A folder in usdcc's own cache (§4.3) |
| `PRISM_DEVICE` | The Device setting (§4.2), unless the variable is set already |
| `PRISM_HYDRA_SETTINGS` | `basic`, if the full list is too long for the viewport's settings (§4.2) |

A variable the user set wins, as `CYCLES_DEVICE` does. On Windows the pack's `bin` is on `PATH`
already (USD_PLUGINS.md §10.2), so `prism.dll` is found, and PrismRT loads what it delay-loads
from beside `prism.dll` first.

### 4.2 Settings

- **Settings > Renderers > PrismRT > Device:** Automatic, CPU, Vulkan (Windows, Linux), Metal
  (macOS). Only once a GPU device ships.
- The delegate lists its render settings to Hydra (`prism:*`, in nine groups), so the
  viewport's renderer settings show them without code here. With `PRISM_HYDRA_SETTINGS=basic`
  it lists the everyday ones only: samples, device, denoising, backdrop, exposure.
- A `prism:*` attribute on the stage's `RenderSettings` prim applies too; a setting the host
  sets wins over it.

### 4.3 The cache

PrismRT keeps prepared textures, compiled materials and shaders on disk: by default in
`%LOCALAPPDATA%\PrismRT` (`~/.cache/PrismRT`, `~/Library/Caches/PrismRT`), with a budget of 4 to
16 GiB for scenes and 2 to 8 GiB for shaders, by the size of the drive. It trims itself, and
never a file a running PrismRT uses.

In usdcc it goes under usdcc's cache folder, so that clearing usdcc's cache clears it. Whether
the budgets become settings, or usdcc counts the folder among its own, is open (§7).

### 4.4 What to expect of it

From upstream's Hydra notes, each to check in the viewport:

- **No curves, points or volumes.** Media inside closed meshes render.
- **`Execute` works in short slices:** a large scene needs several calls, and every edit at least
  one. The viewport has to keep asking until `IsConverged()`, as it does for other path tracers.
- **A converged render can be a failed one.** The `renderError` and `snapshotError` render
  statistics say so; a final render ([FINAL_RENDER.md](FINAL_RENDER.md)) should read them before
  it saves a picture.
- **While a GPU prepares, the CPU renders a preview,** so the first picture comes from the CPU.
  The first render of a scene compiles its materials and takes longer.
- `IsStopped` and `IsPaused` aren't implemented and answer false.
- Hydra doesn't carry the stage's `metersPerUnit`; a host sets `prism:materials:metersPerUnit`.
- Its id AOVs pick prims, instances and faces; not edges or points.

## 5. The check

The CPU device needs no GPU, so the pack check renders a frame on a hosted runner, as it does
for Cycles and MoonRay:

```json
"check": {
  "plugins": ["hdPrism"],
  "renderers": ["HdPrismRendererPlugin"],
  "libraries": ["prism", "prism_usd", "libmdl_sdk", "nv_openimageio"],
  "environment": {
    "win64": {"PRISM_DEVICE": "cpu", "PRISM_CACHE": "off", "PRISM_MATERIALX_LIBRARY_PATH": "{usd}/libraries"}
  },
  "render": [
    {"file": "test_data/prismrt/check.usda", "renderer": "HdPrismRendererPlugin", "min_mean": 0.05, "min_green_over_red": 1.5}
  ]
}
```

- `test_data/prismrt/check.usda`: a sphere with a grey UsdPreviewSurface before a wall and on a
  ground of a green MaterialX `standard_surface`, a dome and a distant light.
- **`min_green_over_red`,** new in `tools/ci/check_usd_plugin.py`. A PrismRT that can't compile
  materials (no MDL SDK, no MaterialX libraries) still renders, and the frame recorder reports
  success: one flat magenta picture, brighter than the right one. Magenta is as red as any red,
  so `min_red_over_green` can't tell. The right picture has 4.66 times as much green as red,
  the magenta one none.
- **`{usd}` in `environment`,** new too: the OpenUSD install the pack is copied into. PrismRT
  has to be told where MaterialX's libraries are (§4.1).
- The GPU devices are tried on a machine with a GPU, with `tests/renderer_viewport_check.py`
  and `RV_RENDERER=HdPrismRendererPlugin`.

## 6. Phases

1. **A local trial on Windows, CPU only. Done: §8.** The current OpenUSD asset in a new folder;
   NVIDIA's MDL SDK binary; no Vulkan, no denoiser. hdPrism built by hand, registered through
   `PXR_PLUGINPATH_NAME`, and `tests/renderer_viewport_check.py` in usdcc's viewport. It answers
   whether PrismRT builds against the asset at all, whether it renders here, and §7's items 1
   to 4.
2. **The pin, the hook and the check scene. Written, and built here: §9.**
   `deps/usd-plugins/prismrt.json` (`win64`, `optional`, `"publish": false`), `prismrt.py` with
   the MDL SDK from source, and the check of §5. Done when CI builds a pack that passes its
   check, rendering included: that run is still to come.
3. **Vulkan on Windows:** the Vulkan headers and DXC as the pin's `downloads`, DXC in the pack,
   checked on a machine with a ray tracing GPU. Then Open Image Denoise (§2.4) and vk_oidn.
4. **usdcc:** `prismrt_runtime`, the Device setting, the cache folder, the pack's entry in
   `deps/packs.json`, and this page rewritten from plan to what was built.
5. **Linux x64, then macOS arm64.** Linux probably needs `g++-14`, as Cycles does, since PrismRT
   is C++20; DXC there is Microsoft's Linux release, if it runs on the runner's glibc, or built
   from source as upstream does. macOS starts CPU only;
   Metal needs DXC, which Microsoft doesn't publish for macOS (the Vulkan SDK for macOS has it),
   and SPIRV-Cross. Upstream targets macOS 14.
6. **The licence list read** on the built packs (§3), then `"publish": true`.

## 7. Open questions

| # | Question | Answer, or the assumption until tried |
|---|---|---|
| 1 | Does hdPrism build against the asset, with MSVC and our Python 3.13? | **Yes** (§8.1), with the strict version check off and one configure check patched out (§2.3) |
| 2 | hdPrism registers two `UsdImagingAPISchemaAdapter`s: one for `MaterialXConfigAPI`, and one with an empty schema name, which applies to every prim. UsdImaging's adapters aren't per renderer. Do they change what Storm and the other renderers see? | **Not in what was tried** (§8.3): Storm's pictures are the same byte for byte. hdPrism is loaded for every renderer, though. A stage with `MaterialXConfigAPI` or a light color space isn't tried |
| 3 | Is the pack's folder too deep? PrismRT reports an install path near Windows' 260 characters, since MDL's files are deep, and a pack is in `<user data>/packs/<version>-<platform>/prismrt/` | **No** (§8.5): the pack's own files aren't deep. The longest paths are in the cache, 72 characters below its folder |
| 4 | Does usdcc's grid draw correctly over PrismRT's picture? Arnold's depth didn't fit (#8) | **Yes** (§8.4): shapes hide the grid as with Storm. Over a floor in the grid's own plane the grid shows, which it doesn't with Storm |
| 5 | The cache: budgets as settings, and does usdcc's own cache size count it? | usdcc's folder, PrismRT's default budgets |
| 6 | Open Image Denoise beside the Cycles pack (§2.4) | Off at first |
| 7 | How long does the MDL SDK take to build on a hosted runner, on every rebuild of the pack? | Under an hour. If not, it becomes an asset of its own, built once per version. Here, on 32 threads, the whole pack takes 11 minutes (§9) |
| 8 | The MDL SDK twice in one process, with Gatling (§2.4) | Not a release's problem today |
| 9 | Upstream is new and moves fast. Does a bump break the hook often? | Pin tags only, and bump on purpose |
| 10 | Without the MDL SDK PrismRT still renders, every material magenta, and the frame recorder reports success (§8.2). How does the pack check tell? | **By color** (§5): `min_green_over_red` on a scene with a green material |
| 11 | The default is 2048 samples a pixel, adaptive, and a full viewport on the CPU isn't converged after a minute (§8.4). Does usdcc set a lower count for the viewport? | PrismRT's default, until it is used for a while |
| 12 | The check's frame takes 29 s on 32 threads. How long on a hosted runner's four? | Minutes, which is fine. If not, the check scene gets a `RenderSettings` prim with fewer samples |
| 13 | Does the pack's MDL SDK load on a machine without an NVIDIA driver? | Yes by its imports (§9). The hosted runner will say |

## 8. The trial (2026-12-21)

Phase 1 of §6, on one machine: Windows 11, Visual Studio 2022 (MSVC 14.44), Python 3.13, 32
threads, an NVIDIA GPU with its driver (NVIDIA's MDL SDK binary imports `nvcuda.dll`). PrismRT
`v1.0.1` with its submodules, the OpenUSD asset `usd-96c198916-71920da2-win64-py313` in a new
folder (`tools/fetch_usd.py`), zstd 1.5.7 built static, NVIDIA's MDL SDK 2026.0.2 binary. CPU
only: no Vulkan, no denoiser, no KTX.

### 8.1 The build

- The configure fails once, on the check §2.3 describes. With that one call taken out it passes
  with §2.3's options, and warns about OpenEXR 3.3.6 and OpenColorIO 2.4.2 as §2.1 expects.
- The `hdPrism` target builds in about 2 minutes, with warnings and no error, and no change to
  PrismRT's source: `hdPrism.dll` 2.1 MB, `prism.dll` 5.5 MB, `prism_usd.dll` 1.7 MB.
- Of NVIDIA's MDL SDK, `libmdl_sdk.dll` is 109 MB and its image plugin `nv_openimageio.dll`
  11 MB, with an OpenImageIO of its own linked in. Which other files of its `bin` PrismRT needs
  isn't looked at.

### 8.2 Through OpenUSD

`UsdAppUtils.FrameRecorder`, as the pack check uses it, 480 pixels wide, in an environment with
the asset, the build and Python only.

- OpenUSD lists `HdPrismRendererPlugin` **before** Storm: the priority 0 of §2.3.
- `hdPrism.dll` doesn't load ("The specified module could not be found") until the folder with
  `prism.dll` and `prism_usd.dll` is on `PATH`, although upstream's build puts copies beside it.
- With `PRISM_MDL_SDK_ROOT` naming the SDK, the MDL SDK isn't found. PrismRT's loader reads
  `MDL_SDK_ROOT` (`lib` and `bin` below it), `PRISM_MDL_SDK_LIBRARY` (the library's file), and
  then the system's search path. With `MDL_SDK_ROOT` it loads.
- **Without the MDL SDK it renders all the same:** one message on stderr, every material
  magenta, and `Record` returns true.
- `test_data/cycles/check.usda` (a sphere with a UsdPreviewSurface, a cube, a floor, a dome and
  a distant light) comes out right, in 24 s for the first frame, materials compiled and nothing
  cached. The same scene with a MaterialX `standard_surface` gold on the cube: gold, in 23 s.
- It says on every start that OpenColorIO 2.4.2's built-in config lacks the display and view it
  asks for first, and falls back to the config's own. With `PRISM_CACHE=off` it warns that the
  caches are off.

### 8.3 Other renderers, with hdPrism registered

- **hdPrism is loaded whichever renderer draws.** After a frame recorded with Embree, OpenUSD
  reports the `hdPrism` plugin as loaded, very likely for its two adapters (§7, 2). So with the
  pack installed, `hdPrism.dll`, `prism.dll` and `prism_usd.dll` load in every session that
  draws a stage. The MDL SDK isn't loaded by that. The Embree frame takes 1.3 s instead of
  0.9 s.
- Embree's picture differs no more with hdPrism registered than between two runs without it
  (Embree's own noise), so that comparison says little.
- **Storm's pictures don't change.** `tests/renderer_viewport_check.py` with Storm, in usdcc,
  with and without hdPrism registered: the six pictures are the same byte for byte. The scene
  has a distant and a dome light and UsdPreviewSurface materials. What the adapters are written
  for, `MaterialXConfigAPI` and a color space on a light, isn't in it.

### 8.4 In usdcc's viewport

usdcc built against the same asset (`tools/build.py --usd-install`), hdPrism registered through
`PXR_PLUGINPATH_NAME`, a test profile, `RV_RENDERER=HdPrismRendererPlugin`.

- "PrismRT" is in the viewport's renderer list, and the check's six steps all pass: the first
  picture, a moved camera, an edited color and transform, a resized window, to Storm and back.
  usdcc ends with exit code 0.
- The pictures are right: the textured floor, soft shadows, the dome as the backdrop, and the
  `Sphere` prim as a smooth sphere, where Storm draws its coarse mesh.
- **It is slow to converge on the CPU.** At 883 x 735 pixels a picture isn't converged after
  the check's 60 s; at 583 x 535 it is after 35 s. PrismRT's default is 2048 samples a pixel,
  adaptive. How soon the first picture shows isn't measured.
- **The grid fits.** Shapes hide the grid and the axis lines as they do with Storm, and the
  camera's and lights' guides draw over the picture. One difference: the check's floor lies in
  the grid's plane, and there the grid shows through with PrismRT and not with Storm.
- Not tried: the renderer settings in the viewport, picking and selection, AOVs, a final
  render, a stage of any size.

### 8.5 Paths

- The pack's own files aren't deep: three libraries, and the MDL SDK's DLLs flat in `bin`.
  MaterialX's `libraries/mdl` is usdcc's own and 29 characters at its longest below `libraries`.
- The cache is the deep part: `v2/materials/fingerprints/<40 characters>.txt`, 72 characters
  below the cache folder. After the viewport check it holds 10 files, 22 KB.

## 9. The pack (2026-12-21)

Phase 2 of §6, on the machine of §8, which has 7-Zip:

```text
python tools/build_usd_plugin.py prismrt --usd-install <the asset> --work <a short folder>
python tools/ci/check_usd_plugin.py prismrt --usd <a copy of the asset> --pack-dir <work>/pack --forbid <work>
```

- **The build passes at the first try, in 11 minutes** from an empty work folder with the
  archives downloaded: zstd, Boost's headers, the MDL SDK and hdPrism. The work folder is 6 GB,
  3 of them the MDL SDK's.
- **The pack:** 19 files, 118 MB, 58 MB zipped. `libmdl_sdk.dll` 108 MB, `prism.dll` 5.2 MB,
  `hdPrism.dll` 2.1 MB, `prism_usd.dll` 1.6 MB, `nv_openimageio.dll` 0.3 MB, the dome 0.5 MB.
- **The MDL SDK built here imports no `nvcuda.dll`:** `libmdl_sdk.dll` imports Windows' own
  libraries only, and `nv_openimageio.dll` the asset's OpenImageIO. The hook fails the build
  if either names it. This machine has an NVIDIA driver, so that it loads without one isn't
  seen here.
- **The check passes:** the pack's files as listed, none of them the asset's and no DLL name
  twice, the plugin found and loaded, the renderer listed, and the frame rendered in 29 s with
  a mean of 0.457 and 4.66 times as much green as red. PrismRT finds the MDL SDK in `bin` with
  no variable set.
- **And fails when it should:** without `PRISM_MATERIALX_LIBRARY_PATH` the frame is magenta
  (mean 0.667, no green), and the check says so and fails.
- Not done: a CI run, the pack in usdcc's viewport (§8.4 was the build by hand, with NVIDIA's
  MDL SDK), the licence list read (§3).
