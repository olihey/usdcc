# PrismRT

Building [PrismRT](https://github.com/joaovbs96/prism-rt), a path tracer for OpenUSD with
MaterialX materials on the CPU and the GPU, as a USD plugin pack. The pack framework is
[USD_PLUGINS.md](USD_PLUGINS.md).

**Status (2026-12-21):** the pack builds and passes its check on CI, a frame rendered on the
CPU included, for Windows x64 (§9, §11), Linux x64 (§12) and macOS arm64 (§13). The pin says
`"publish": true`: it is a download of the next usdcc release on all three (§10). On Windows
and Linux it has the CPU and the Vulkan device, on macOS the CPU and the Metal device. Vulkan is
tried on one Windows machine with an RTX 4090 (§11) and Metal on one Mac (§14), through OpenUSD
and in usdcc's viewport; Vulkan on Linux isn't tried. usdcc names MaterialX's libraries,
vk_oidn's networks, DXC and the MDL SDK for PrismRT at start-up (§4.1) and knows nothing else of
it. Still to do of §6: PrismRT's cache folder in usdcc. What is marked *read, not tried* comes
from PrismRT's documentation and source at `v1.0.1`.

## 1. Short answers

| Question | Answer |
|---|---|
| Can a release have it? | Yes by licence. As a **separate download** (`optional` set), as Cycles is |
| Licence | Apache-2.0, with a `NOTICE`. usdcc stays BSD-3-Clause (§3) |
| Platforms | Upstream builds Windows x64, Linux x64 and macOS arm64. Here all three: Windows x64 (§6), Linux x64 (§12) and macOS arm64 (§13) |
| Devices | CPU (Embree), Vulkan (ray queries), Metal. The Windows and Linux packs have the CPU and Vulkan (§11, §12), the macOS pack the CPU and Metal (§13, §14); a hosted runner checks the CPU |
| Does it build against our OpenUSD? | Yes, on Windows: against the asset, with MSVC and Python 3.13, in about 2 minutes (§8.1). On Linux with GCC 14 (§12), on macOS with Apple clang (§13) |
| Does it render here? | Yes, on the CPU, on Vulkan and on Metal: UsdPreviewSurface and a MaterialX `standard_surface`, through OpenUSD and in usdcc's viewport (§8.2, §8.4, §11, §14), and the viewport denoised on both GPU devices |
| Patches | Two: a configure check that fails on an install like our asset, and Open Image Denoise loaded by the name its build gave it (§2.3, §2.4). hdPrism needs no patched OpenUSD and brings its own scene index for implicit shapes |
| Nodes in the Material Editor | Nothing to add: it renders MaterialX (`mtlx`) and UsdPreviewSurface, which the editor has |
| Size | Windows: 143 MB zipped, 222 MB installed: `libmdl_sdk.dll` 108 MB, Open Image Denoise 46 MB, vk_oidn's networks 19 MB, DXC 18 MB (§11). Linux: 126 MB zipped, 231 MB installed, `libmdl_sdk.so` 138 MB of it (§12). macOS: 113 MB zipped, 200 MB installed, `libmdl_sdk.so` 113 MB of it (§14) |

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
| DXC | The GPU devices compile their kernels with it when a scene is prepared, as a program of its own | **In the pack** (§11): Microsoft's release `v1.8.2505.1`, `dxc.exe` and `dxcompiler.dll` in `bin`. On macOS built from source (§14). Not needed for the CPU |
| Vulkan headers | The Vulkan device. PrismRT loads the system's Vulkan itself | **Build only** (§11): the headers and an import library made from the loader's list of its functions, both at the tag of Vulkan SDK 1.4.321.0. The pack brings no loader |
| Open Image Denoise | The denoiser of the CPU device and of the Metal device, and the Vulkan device's when it can't use its own | **In the pack** (§11): 2.5.1, its CPU device only and on macOS its Metal device too (§13), built against the asset's oneTBB under a name of its own (§2.4) |
| vk_oidn | Denoising on Vulkan; a prebuilt static library, Windows only | **Compiled in** (§11): NVIDIA's package `v0.2.0`, with Open Image Denoise's prefilter networks packed beside the delegate |
| SPIRV-Cross | The Metal device, linked statically | **Compiled in**, macOS only (§14): static, built by the hook |
| libktx | KTX2 textures in glTF | Left out (`-DPRISM_ENABLE_KTX=OFF`): part of it has no open-source licence unless built without ETC unpacking |

**The MDL SDK.** The same version and build that Gatling's pin downloads from NVIDIA
(`2026.0.2`, `391700.2276`). NVIDIA's Windows binary imports `nvcuda.dll`, so it only loads on
a machine with an NVIDIA driver. The hook builds the same source with
`MDL_ENABLE_GPU_BAKER=OFF`, as upstream does (`tools/ci/build_mdl_sdk.ps1`): with clang 12.0.1,
taken out of LLVM's installer with 7-Zip, and Boost's headers, in 3 GB of work folder. Its
image plugin links the asset's OpenImageIO. The pack takes the two files PrismRT loads,
`libmdl_sdk.dll` and `nv_openimageio.dll`, as upstream's own package does.

### 2.3 The pin and the hook

`deps/usd-plugins/prismrt.json` (`win64` and `linux-x64`, `optional`, `"publish": true`) with
`"hook": "prismrt.py"`, since the build isn't one CMake project. The pin names the two
submodules PrismRT's core compiles in (`external/tinygltf`, `external/tinyobj`), two patches, and
zstd, Boost, DXC, Open Image Denoise's source, ISPC and vk_oidn's package as downloads, each per
platform; vk_oidn's is `null` on Linux. The hook, on Windows (Linux in §12):

1. Builds zstd, static.
2. Builds the MDL SDK (§2.2). A build that is there already is kept: it depends on nothing of
   PrismRT.
3. Fetches the Vulkan headers and the Vulkan loader at the tag of Vulkan SDK 1.4.321.0, and makes
   an import library for `vulkan-1.dll` from the loader's `vulkan-1.def` with the toolset's
   librarian. No Vulkan SDK: its installer has no part that can be taken alone.
4. Builds Open Image Denoise with its CPU device only, against the asset's oneTBB and with ISPC,
   as `prismrt_OpenImageDenoise` (§2.4). A build that is there already is kept.
5. Copies vk_oidn's package into the work folder and packs Open Image Denoise's four prefilter
   networks into it with vk_oidn's `pack_weights.py`, which the hook downloads by its hash.
6. Configures PrismRT against the OpenUSD install: `-DPRISM_BUILD_HYDRA=ON`,
   `-DPRISM_BUILD_PYTHON=OFF`, `-DPRISM_STRICT_DEPENDENCY_VERSIONS=OFF`,
   `-DPRISM_EMBED_BUILD_PATHS=OFF` (no folder of the build machine in the library),
   `-DPRISM_INSTALL_USDVIEW_PLUGIN=OFF`, `-DPRISM_ENABLE_KTX=OFF`, `-DMDL_SDK_DIR=<the SDK>`,
   the Python the script runs on, `-DPRISM_ENABLE_VULKAN=ON` with the headers, the import
   library and DXC, and both denoisers on. `-DPRISM_CHECK_SHADERS=OFF`: a test of the build's.
7. Builds `hdPrism` only: not the `PrismRT` command, the tests or the Python package.
8. Lays the files out as a pack, by hand: PrismRT's own install wants every target built.

   ```text
   plugin/usd/hdPrism/resources/plugInfo.json   as upstream writes it (Root "..", LibraryPath
                                                "plugin/hdPrism.dll"), with priority 100
   plugin/usd/hdPrism/plugin/hdPrism.dll
   plugin/usd/hdPrism/resources/vk_oidn/        the four prefilter networks (.vkoidnw)
   bin/                                         prism.dll, prism_usd.dll, libmdl_sdk.dll,
                                                nv_openimageio.dll, dxc.exe, dxcompiler.dll,
                                                prismrt_OpenImageDenoise.dll, its _core and
                                                _device_cpu
   ```

   Not DXC's `dxil.dll`, which signs DXIL: SPIR-V has no use for it. On Linux the libraries go
   in `plugin/usd/hdPrism/lib`, never in `lib/` (USD_PLUGINS.md §10.3), and `dxc` in
   `plugin/usd/hdPrism/bin` (§12).

**The networks** are where PrismRT doesn't look without help: it reads them from `vk_oidn/`
beside `prism.dll`, and a deploy has no place for a folder in a pack's `bin`. So they are with
the delegate's resources, and usdcc names them with `PRISM_VK_OIDN_WEIGHTS` (§4.1).

**The patch,** `patches/prismrt-shared-include-folder.patch`. PrismRT's configure checks that
its core library `prism` reaches nothing of OpenUSD (`cmake/PrismCoreWithoutUsd.cmake`), by
include folder among other things. In our asset OpenUSD's headers and those of oneTBB,
OpenImageIO and MaterialX are in one `include`, so the check fails, and no option turns it
off. The patch takes the call out of `cmake/PrismModules.cmake`: one line, in a file the pack
doesn't ship. PrismRT then calls itself `a108569-dirty` in its log.

**The second patch,** `patches/prismrt-oidn-library-name.patch`. PrismRT delay-loads Open Image
Denoise under the name of the file its CMake found, but its source loads it as
`OpenImageDenoise.dll`, so a build under another name (§2.4) can't denoise on the CPU. The patch
hands the found name from `cmake/PrismCore.cmake` to `src/device/denoiser.cpp` as a definition;
without one, the source's own name stands. Four lines, each marked `usdcc:`.

**The priority.** Upstream's `plugInfo.json` says 0, which is Storm's. The order is ascending,
and MoonRay with 0 became the default renderer of a fresh profile
([MOONRAY.md](../done/MOONRAY.md) §2.1). As built, PrismRT is listed before Storm (§8.2). The hook
writes 100.

**On `PATH`.** Upstream's build copies `prism.dll` and `prism_usd.dll` beside `hdPrism.dll`.
OpenUSD doesn't find them there (§8.2): they have to be on `PATH`, which a pack's `bin` is.
PrismRT finds `libmdl_sdk.dll` the same way, with no variable set (§9).

**None of PrismRT's `resources`** goes along. The shader ball and the preview stage are for its
own program's material preview. Its default dome is for its own program too: through Hydra the
delegate lights an unlit stage with the dome light the application's engine brings, and an
unlit stage renders the same with PrismRT's dome beside `prism.dll` and without (§10).

### 2.4 Library names shared with other packs

USD_PLUGINS.md §2: two DLLs with one name can't both load in a process.

- **Open Image Denoise.** The Cycles pack has `OpenImageDenoise.dll`, `_core` and `_device_cpu`
  (2.5.0, Blender's build) in its `bin`. PrismRT pins 2.5.1. Under the same names, with both
  packs installed, the one loaded first would serve both. Open Image Denoise's build takes a
  name for its files (`OIDN_LIBRARY_NAME`), which its core also uses for the device module it
  loads, so the hook builds it as `prismrt_OpenImageDenoise`: three files no other pack has.
  PrismRT's CMake delay-loads it by the name the build gave it.
- **The MDL SDK.** Gatling's pack has `libmdl_sdk.dll` too, NVIDIA's build, in its own folder.
  Gatling isn't published and is only for the GPL-3.0 configuration (USD_PLUGINS.md §5), so no
  release has both today. PrismRT takes a `libmdl_sdk.dll` that the process has loaded already,
  before it looks for its own (`src/material/mdl/loader.cpp`, *read, not tried*): after Gatling
  has rendered, it would use Gatling's.
- `prism.dll` and `prism_usd.dll` are names nothing else has.

## 3. Licence

The gate is the same as for every pack: nothing is published until the collected list is read
(USD_PLUGINS.md §5). **Read on the pack built here, 2026-12-21**, against upstream's
`THIRD_PARTY_NOTICES.md` and the list its own Windows package is made from
(`tools/package_windows.ps1`):

- Three notices of code compiled into `prism.dll` were missing, and the hook adds them as
  upstream's package has them: NVIDIA's OptiX samples (BSD-3-Clause) and embree-tinyobj-example
  (MIT), which PrismRT keeps as files, and nlohmann/json's (MIT), cut from the top of the
  header tinygltf brings.
- The rest of upstream's list is not in this pack: Embree, oneTBB, OpenImageIO, OpenColorIO,
  OpenEXR, MaterialX, OpenSubdiv and OpenUSD are the asset's, with their licences in usdcc's
  own; KTX, the Vulkan loader, the Python package, the scene plugins and usdview aren't
  built. DXC, Open Image Denoise and vk_oidn are in the pack since phase 3, with their licences
  (below and §11).
- No asset of PrismRT's is in the pack: not its default dome (CC0), and not the Standard
  Shader Ball that its `NOTICE` names (CC BY 4.0).
- The only mentions of the GPL are in upstream's list: zstd's other licence, and libraries of
  packages this pack doesn't have.

- PrismRT is Apache-2.0: the pack needs its `LICENSE` and `NOTICE`, and a file our patches
  change marked as changed. The first patch changes a CMake file, which isn't in the pack; the
  second a CMake file and `src/device/denoiser.cpp`, which is compiled into `prism.dll`. Its
  changed lines say `usdcc:` and the patch is in this repository, as Cycles' is (§2.3).
- The pack as built has, under `licenses/usd-plugins/prismrt/`: PrismRT's `LICENSE` and
  `NOTICE`, its `THIRD_PARTY_NOTICES.md`, tinygltf's and tinyobjloader's licences, the MDL SDK's
  three licence files, Boost's and zstd's BSD licence (not its GPL one), and the three notices
  above.
- What the pack ships: the MDL SDK (BSD-3-Clause, with Boost headers compiled in, BSL-1.0),
  zstd (BSD-3-Clause; dual-licensed with GPL-2.0, the BSD option taken, as for Cycles), DXC
  (`LICENSE-LLVM.txt`, the University of Illinois/NCSA licence with LLVM's exceptions, and
  on Windows `LICENSE-MIT.txt`, which the Linux release doesn't have; not `LICENSE-MS.txt`,
  which is `dxil`'s, left out), Open Image Denoise (Apache-2.0, with its lists of third-party
  programs, which the hook names `LICENSE-third-party-programs*.txt`: the pack's licence
  collector takes only files named as licences, and dropped them under their own names), vk_oidn (Apache-2.0 with a `NOTICE`) and
  the networks, Open Image Denoise's (Apache-2.0).
- Build only: the Vulkan headers (Apache-2.0 or MIT; both texts go along, as the headers are
  compiled in), the loader's list of functions, ISPC.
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
library. `prismrt_runtime` (`usdcc/usd/prismrt_runtime.h`), beside `arnold_runtime` and
`prman_runtime`, sets them in-process before any renderer is asked for, on by default as the
pack needs no SDK of the user's. **Built: `PRISM_MATERIALX_LIBRARY_PATH`**, from the folders
OpenUSD's own usdMtlx reads (`UsdMtlxStandardLibraryPaths()`), the first with the MDL modules.
With the pack built here and none of PrismRT's variables set by hand, usdcc's viewport shows
the check scene's materials; with the variable naming a folder that isn't there, which wins,
the same scene is magenta. **Built too: `PRISM_VK_OIDN_WEIGHTS`**, after the plugin scan, from
the registered hdPrism plugin (§11), **`PRISM_DXC`**, the same way (§12, §14), and on macOS
**`PRISM_MDL_SDK_LIBRARY`** (§13). The other rows
are the plan:

| Variable | Set to |
|---|---|
| `PRISM_MATERIALX_LIBRARY_PATH` | MaterialX's `libraries` in the deploy: `usd/usdMtlx/resources/libraries` beside OpenUSD's libraries. Its `mdl` subfolder is found from there. **Needed:** PrismRT looks nowhere else, and without it draws every picture magenta (§9) |
| `MDL_SDK_ROOT` | Nothing: the MDL SDK is in the pack's `bin`, and found on `PATH` (§9). `PRISM_MDL_SDK_ROOT` wouldn't do it (§8.2) |
| `PRISM_MDL_SDK_LIBRARY` | **Built, macOS:** `libmdl_sdk.so` in the `lib` folder beside the registered hdPrism plugin's resources, which `dlopen()` doesn't search (§13). Linux finds it through `libprism.so`'s RUNPATH (§12), and the variable names the same file there. Nothing on Windows |
| `PRISM_DXC` | **Built:** `bin/dxc` beside the registered hdPrism plugin's resources, if it is there: the Linux and macOS packs' (§12, §14). On Windows nothing: `dxc.exe` is in the pack's `bin`, on `PATH` (§11) |
| `PRISM_VK_OIDN_WEIGHTS` | **Built:** the `vk_oidn` folder in the registered hdPrism plugin's resources (`PlugPlugin::GetResourcePath()`), if it has all four networks (§2.3) |
| `PRISM_CACHE_DIR` | A folder in usdcc's own cache (§4.3) |
| `PRISM_DEVICE` | Nothing: the device is one of the delegate's own settings (§4.2) |
| `PRISM_HYDRA_SETTINGS` | `basic`, if the full list is too long for the viewport's settings (§4.2) |

PrismRT warns once, on the first render, that these libraries "are not the ones this build's
MaterialX repairs were checked against". Its digest of the folder covers every file, and
OpenUSD's copy beside usdMtlx leaves out MaterialX's `README.md`: the `.mtlx` and `.mdl` files
are the same as in the install's `libraries`, with which it doesn't warn.

A variable the user set wins, as `CYCLES_DEVICE` does. On Windows the pack's `bin` is on `PATH`
already (USD_PLUGINS.md §10.2), so `prism.dll` is found, and PrismRT loads what it delay-loads
from beside `prism.dll` first.

### 4.2 Settings

- **The device needs no setting of usdcc's.** `prism:device:type` (auto, cpu, vulkan, metal) is
  among the settings the delegate lists, so the viewport's Renderer Settings show it; a change
  prepares the scene again. Its default is upstream's `auto`: the Vulkan device where the GPU
  has ray queries and DXC is found, the CPU otherwise. `PRISM_DEVICE`, which a user may set,
  changes that default.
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
  statistics say so; a final render ([FINAL_RENDER.md](../done/FINAL_RENDER.md)) should read them before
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
  "libraries": ["prism", "prism_usd", "libmdl_sdk", "nv_openimageio", "dxcompiler",
                "prismrt_OpenImageDenoise", "prismrt_OpenImageDenoise_core",
                "prismrt_OpenImageDenoise_device_cpu"],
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
  and `RV_RENDERER=HdPrismRendererPlugin` (§11). On a hosted runner, which has no Vulkan
  driver, the check renders on the CPU as it says and loads the delegate all the same: PrismRT
  delay-loads `vulkan-1.dll`.

## 6. Phases

1. **A local trial on Windows, CPU only. Done: §8.** The current OpenUSD asset in a new folder;
   NVIDIA's MDL SDK binary; no Vulkan, no denoiser. hdPrism built by hand, registered through
   `PXR_PLUGINPATH_NAME`, and `tests/renderer_viewport_check.py` in usdcc's viewport. It answers
   whether PrismRT builds against the asset at all, whether it renders here, and §7's items 1
   to 4.
2. **The pin, the hook and the check scene. Done: §9.** `deps/usd-plugins/prismrt.json`
   (`win64`, `optional`), `prismrt.py` with the MDL SDK from source, and
   the check of §5. CI builds a pack that passes its check, rendering included.
3. **Vulkan on Windows: done, §11.** The Vulkan headers and DXC, DXC in the pack, checked on a
   machine with a ray tracing GPU; Open Image Denoise and vk_oidn.
4. **usdcc:** `prismrt_runtime` and the pack's entry in `deps/packs.json` (**done**, §4.1 and
   §10); no Device setting is needed (§4.2); the cache folder, and this page rewritten from
   plan to what was built.
5. **Linux x64: done, §12,** with `g++-14` and Microsoft's Linux DXC, checked on the CPU on CI.
   **macOS arm64: done, on the CPU (§13) and Metal (§14),** with DXC built from source, which
   Microsoft doesn't publish for macOS, and SPIRV-Cross. Upstream targets macOS 14.
6. **The licence list read** on the built packs (§3), then `"publish": true`. **Done for
   Windows x64, ahead of phases 3 and 5: §10; for Linux x64: §12.** Each further platform's
   pack is read as it is built.

## 7. Open questions

| # | Question | Answer, or the assumption until tried |
|---|---|---|
| 1 | Does hdPrism build against the asset, with MSVC and our Python 3.13? | **Yes** (§8.1), with the strict version check off and one configure check patched out (§2.3); with Open Image Denoise, a second patch (§2.3) |
| 2 | hdPrism registers two `UsdImagingAPISchemaAdapter`s: one for `MaterialXConfigAPI`, and one with an empty schema name, which applies to every prim. UsdImaging's adapters aren't per renderer. Do they change what Storm and the other renderers see? | **Not in what was tried** (§8.3): Storm's pictures are the same byte for byte. hdPrism is loaded for every renderer, though. A stage with `MaterialXConfigAPI` or a light color space isn't tried |
| 3 | Is the pack's folder too deep? PrismRT reports an install path near Windows' 260 characters, since MDL's files are deep, and a pack is in `<user data>/packs/<version>-<platform>/prismrt/` | **No** (§8.5): the pack's own files aren't deep. The longest paths are in the cache, 72 characters below its folder |
| 4 | Does usdcc's grid draw correctly over PrismRT's picture? Arnold's depth didn't fit (#8) | **Yes** (§8.4): shapes hide the grid as with Storm. Over a floor in the grid's own plane the grid shows, which it doesn't with Storm |
| 5 | The cache: budgets as settings, and does usdcc's own cache size count it? | usdcc's folder, PrismRT's default budgets |
| 6 | Open Image Denoise beside the Cycles pack (§2.4) | **Under a name of its own** (§2.4), so the two never meet |
| 7 | How long does the MDL SDK take to build on a hosted runner, on every rebuild of the pack? | **The whole pack builds in 45 minutes** on `windows-2022`, the MDL SDK most of it, and the job takes 55 (§9); 59 and 69 since Vulkan and the denoisers (§11). On every change of the pin or the hook. As an asset of its own, built once per version, it would be minutes |
| 8 | The MDL SDK twice in one process, with Gatling (§2.4) | Not a release's problem today |
| 9 | Upstream is new and moves fast. Does a bump break the hook often? | Pin tags only, and bump on purpose |
| 10 | Without the MDL SDK PrismRT still renders, every material magenta, and the frame recorder reports success (§8.2). How does the pack check tell? | **By color** (§5): `min_green_over_red` on a scene with a green material |
| 11 | The default is 2048 samples a pixel, adaptive, and a full viewport on the CPU isn't converged after a minute (§8.4). Does usdcc set a lower count for the viewport? | PrismRT's default, until it is used for a while |
| 12 | The check's frame takes 29 s on 32 threads. How long on a hosted runner's four? | **442 s** (§9). It passes, but most of it is samples nobody looks at: a `RenderSettings` prim with fewer in the check scene, not tried |
| 13 | Does the pack's MDL SDK load on a machine without an NVIDIA driver? | **Yes:** the hosted runner, which has no GPU, renders the green material (§9) |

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
- **The pack** (as of then, with PrismRT's dome; §10 has it as published)**:** 19 files, 118 MB, 58 MB zipped. `libmdl_sdk.dll` 108 MB, `prism.dll` 5.2 MB,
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
- **On CI** (`deps-usd-plugins.yml`, started by hand for this pack on its branch, runner image
  `windows-2022`): the job passes in 55 minutes. The build takes 45, the check 8, of which the
  frame is 442 s on 4 threads, with the same mean and the same green over red as here. The zip
  is 57 MB and kept with the run, not attached to a release.
- The first CI run failed at once: the pin had the hash of GitHub's tarball of zstd's tag, not
  of the release archive it names. The build here had found that file in its work folder and
  never asked the URL. A pin's hash is taken from a download of its own URL.
- The pack in usdcc's viewport, and the licence list read: §10.

## 10. Published

*2026-12-21.* The pin says `"publish": true`, so the pack is one of the optional set's
downloads: `usdcc-<version>-windows-x64-pack-prismrt.zip` on a usdcc release, installed from
the app (USD_PLUGINS.md §10). What that took, beyond the flag:

- **`deps/packs.json`** has the pack's entry: the title, description, homepage and renderer
  name the release's pack index and the app's list show.
- **usdcc names MaterialX's libraries** (§4.1). Without it an installed pack draws magenta, and
  nothing in a release's checks would say so: `check_pack_install.py` loads the plugin and
  lists the renderer, and doesn't render.
- **The licence list read** (§3), and the three notices it found missing added by the hook.
- **PrismRT's default dome out of the pack.** A release's deploy has a place for the files
  directly in a pack's `bin`, not for a folder there, and failed on
  `bin/resources/default_dome/`: found by running the deploy's own functions on the pack, which
  the pack workflow doesn't. The dome isn't needed (§2.3): an unlit stage through OpenUSD's
  frame recorder gives the same picture, byte for byte, with it and without.
- **Tried here**, with the pack rebuilt as it is now (20 files, 118 MB):
  - `check_usd_plugin.py`: all ok, the frame in 34 s with a mean of 0.457 and 4.66 times as
    much green as red.
  - `tests/renderer_viewport_check.py` in a usdcc built from this tree, with the pack's plugin
    registered through `PXR_PLUGINPATH_NAME`, its `bin` on `PATH` and no `PRISM_*` or `MDL_*`
    variable but `PRISM_DEVICE=cpu` and a cache folder: all six steps, the checker texture and
    the red material as they should be, exit 0.
  - A release's steps, by hand: the folder `deploy.py` writes for an optional pack on Windows,
    then `pack_index.py`: a 58 MB zip and an index entry with the catalogue's title, licence
    and renderer.
  - `check_pack_install.py --usdcc` with that index and the usdcc built here: the pack
    installs, its plugin registers from the packs folder and loads, the renderer is listed,
    and the pack is removed again.
- **Not tried:** a release build's deploy as a whole, and its usdcc with the pack, which only
  a release makes; a machine without an NVIDIA driver, beyond CI's runner.

The order that a release depends on: this change on `master` starts `deps-usd-plugins.yml`,
which builds the pack (an hour) and attaches it to the OpenUSD asset's release, as it does
only from `master` for a published pack. `release.yml` asks for every published optional pack
(`fetch_usd.py --require-packs --optional`) and fails without it, so a release is tagged after
that run has passed.

What a user got at first: the CPU device only, 2048 adaptive samples a pixel by default, and
no cache folder of usdcc's (PrismRT's own, under the user's local application data). Phase 3
(§11) adds the Vulkan device and the denoisers.

## 11. Vulkan and the denoisers (2026-12-21)

Phase 3 of §6, on the machine of §8 (an RTX 4090, its driver's Vulkan loader, no Vulkan SDK and
no DXC of the system's).

**What the pin and the hook add** (§2.2, §2.3): DXC, Open Image Denoise's source, ISPC and
vk_oidn's package as downloads, with their hashes; the Vulkan headers and loader fetched at the
Vulkan SDK's tag, the loader only for the list of its functions. No Vulkan SDK on the build
machine: the import library for `vulkan-1.dll` is made from that list.

- **The build passes at the first try** with each addition.
- **The pack:** 38 files, 222 MB installed, 143 MB zipped. Next to §9's: `dxcompiler.dll`
  17 MB and `dxc.exe` 1.2 MB; `prismrt_OpenImageDenoise_core.dll` 45 MB, Open Image Denoise's
  own networks compiled in; vk_oidn's four networks 19 MB; `prism.dll` 27 MB with the Vulkan
  device, 5 MB without. `prism.dll` delay-loads `vulkan-1.dll` and
  `prismrt_OpenImageDenoise.dll`; Open Image Denoise's CPU device imports the asset's
  `tbb12.dll`.
- **The check passes** as in §9, on the CPU: the same mean, 0.457, and green over red, 4.66.

**On Vulkan:**

- Through OpenUSD's frame recorder with `PRISM_DEVICE=vulkan`: "rendering on vulkan device:
  NVIDIA GeForce RTX 4090", and a picture with the CPU's mean and green over red. The kernel
  for the check scene compiles in 6 to 10 s on the first render.
- **Without `dxc.exe`** PrismRT warns that no DXC was found and renders on the CPU, the picture
  right.
- **Installed as a user gets it:** the release's steps by hand (`deploy.py`'s folder,
  `pack_index.py`), then `usdcc --install-packs prismrt` into a test profile, with no `PRISM_*`,
  `MDL_*` or `PXR_*` variable but `PRISM_DEVICE=vulkan`, and no DXC or Vulkan SDK of the
  system's. `tests/renderer_viewport_check.py` renders on the RTX 4090, all six steps pass,
  and `--remove-packs` removes it again. `check_pack_install.py` passes with the same index.
- **How much faster than the CPU isn't measured:** a game held the GPU at full load
  throughout, so the times say nothing.

**The denoisers:**

- **vk_oidn on Vulkan.** In the installed run above, with no variable set by hand, PrismRT
  "denoising on the GPU with vk_oidn 0.2.0", the viewport's picture clean: usdcc's
  `PRISM_VK_OIDN_WEIGHTS` found the networks. Without that variable PrismRT looks beside
  `prism.dll`, finds nothing, says so, and denoises with Open Image Denoise on the CPU.
- **Open Image Denoise on the CPU.** The first build, with Open Image Denoise under its own
  names, couldn't denoise: PrismRT's source names `OpenImageDenoise.dll`. With the second patch
  (§2.4) a denoised render on the CPU loads `prismrt_OpenImageDenoise_device_cpu.dll`, and a
  raw one doesn't.
- **Beside the Cycles pack:** both packs over one copy of the asset, Cycles rendering and then
  PrismRT denoising, in one process. Cycles loads Blender's `OpenImageDenoise.dll` and
  `_core`, PrismRT its own `prismrt_OpenImageDenoise*.dll` with its CPU device, and both
  render.
- The frame recorder reads the raw colour, not the denoised one (upstream's Hydra notes say so
  too), so the pack check's picture isn't denoised, and what the denoisers do is seen in the
  viewport only.

**On CI** (`deps-usd-plugins.yml`, started by hand for this pack on its branch, runner image
`windows-2022`, no GPU): the job passes in 69 minutes. The build takes 59, 14 more than §9's,
and finds the Vulkan headers and the import library the hook makes. The check passes as here:
38 files, no DLL name twice, the delegate loads without a Vulkan driver, and the frame renders
on the CPU in 482 s on 4 threads, with the same mean and green over red. The zip is 142 MB and
kept with the run.

**Not tried:** a GPU without ray queries; the Vulkan device anywhere but on this machine.

## 12. Linux x64 (2026-12-21)

Phase 5 of §6, for Linux. Built and checked on CI only (`deps-usd-plugins.yml`, runner image
`ubuntu-24.04`, no GPU); this machine has no Linux to build on.

**What the hook does differently** (`deps/usd-plugins/prismrt.py`):

- **GCC 14 and Ninja,** as for Cycles: PrismRT is C++20, and GCC 13 refuses a constructor in
  OpenUSD's headers there. The workflow installs `g++-14` for both packs. Every build has
  `-ffile-prefix-map` for the work folder, so no path of the runner's is in the binaries.
- **clang 12.0.1 for the MDL SDK** from LLVM's archive, by the SHA-512 PrismRT's
  `tools/deps.json` gives for it, only `clang-12` and its headers unpacked. It links
  `libtinfo.so.5`, which Ubuntu 24.04 doesn't have: the hook takes it from Ubuntu 22.04's
  `libtinfo5` package, by its hash, unpacks it beside clang without installing it, and gives
  clang a RUNPATH to it. Build only.
- **DXC** is Microsoft's Linux release: it needs glibc 2.29, and the runner has 2.39. Upstream
  builds DXC from source only because its own build image is older.
- **The Vulkan device without a loader to link:** off Windows PrismRT opens `libvulkan.so.1`
  itself and links only the headers. CMake's FindVulkan wants a library all the same, and gets
  an empty file, which nothing links.
- **No vk_oidn**, which is for Windows only: on Linux the Vulkan device denoises with Open Image
  Denoise on the CPU.
- **Open Image Denoise under its own name still:** the Cycles pack for Linux has
  `libOpenImageDenoise.so.2` too (§2.4). On Linux PrismRT links it by its soname, so the second
  patch (§2.3) changes nothing there.
- **usdcc sets `PRISM_DXC`** (§4.1): on Linux a pack's `bin` isn't on `PATH`, and PrismRT
  otherwise looks for `dxc` only there.

**The layout:** on Linux an installed pack's `lib` is a link to usdcc's own libraries
(USD_PLUGINS.md §10.3), so everything is in the delegate's folder:

```text
plugin/usd/hdPrism/resources/plugInfo.json   as on Windows, LibraryPath "plugin/hdPrism.so"
plugin/usd/hdPrism/plugin/hdPrism.so         RUNPATH $ORIGIN/../lib and OpenUSD's lib
plugin/usd/hdPrism/lib/                      libprism.so, libprism_usd.so, libmdl_sdk.so,
                                             nv_openimageio.so, libdxcompiler.so,
                                             libprismrt_OpenImageDenoise.so.2.5.1 with its
                                             links, its _core and _device_cpu
plugin/usd/hdPrism/bin/dxc                   RUNPATH $ORIGIN/../lib
```

The libraries' RUNPATH is `$ORIGIN` and OpenUSD's `lib`, four folders up. PrismRT finds
`libmdl_sdk.so` by its plain name, through `libprism.so`'s RUNPATH, and the MDL SDK's image
plugin beside it.

**On CI** the pack builds at the second try: the first stopped before compiling, as the pin had
no Linux entry for vk_oidn's download. The build takes 44 minutes and the check 7. The check
passes as on Windows: 32 files, the delegate loads with no Vulkan driver, and the frame renders
on the CPU in 394 s on 4 threads, mean 0.457 and green over red 4.66. 231 MB installed, 126 MB
zipped; `libmdl_sdk.so` is 138 MB of it, and the binaries have no debug sections.

**The licence list read,** on the pack from CI: as on Windows (§3) without vk_oidn's and DXC's
MIT text, which the Linux release doesn't have. Open Image Denoise's lists of third-party
programs were missing on both platforms; the hook adds them since (§3), and the next run's
packs have them: 41 files on Windows, 35 on Linux, both checks passing. Then `"publish": true`
again, for both platforms.

The same run built the Windows pack with the hook as changed for Linux: 38 files, and its
check passes as in §11.

**Not tried:** the Vulkan device on Linux, which needs a machine with a ray tracing GPU; the pack installed on Linux from a release by
`usdcc --install-packs`.

## 13. macOS arm64 (2026-12-21)

Phase 5 of §6, for macOS: one machine with Apple silicon, Xcode 26 with its Metal toolchain,
Rosetta 2, and the current OpenUSD asset for `macos-arm64` (26.11).

**What the pin and the hook add.** The pin lists `macos-arm64`, with the same zstd and Open
Image Denoise sources as on Windows, Boost's `.tar.xz` release and ISPC's macOS archive; no
DXC and no vk_oidn there (`null`). The hook, on macOS:

- **The MDL SDK** from the same source and options, with Ninja and Apple clang. Its LLVM 12
  bitcode is compiled by clang 12.0.0 from LLVM's `x86_64-apple-darwin` archive, which the hook
  downloads by its hash and runs under Rosetta 2, as upstream's macOS build does: LLVM 12 has no
  arm64 archive for macOS, and no 12.0.1. The hash was checked against the SHA-512 in
  PrismRT's `tools/deps.json`. The build takes about 6 minutes here.
- **Open Image Denoise** with its CPU and Metal devices, as `prismrt_OpenImageDenoise` against
  the asset's oneTBB: the Metal device needs Xcode's Metal toolchain, which the hook asks for.
- **hdPrism** with Open Image Denoise and no Vulkan device: no Mac driver has the ray queries
  it needs. The Metal device: §14. `-DFMT_CONSTEVAL=`, as for Cycles: Apple clang 21 refuses a
  `consteval` call of the `fmt` in OpenImageIO's headers.
- **The layout:** the libraries in `plugin/usd/hdPrism/lib`, not in a `bin` (USD_PLUGINS.md
  §10.3), with `hdPrism.dylib` given an rpath to it; `tools/build_usd_plugin.py` adds the ones
  to OpenUSD's `lib`.

  ```text
  plugin/usd/hdPrism/plugin/hdPrism.dylib
  plugin/usd/hdPrism/resources/plugInfo.json   priority 100, as on Windows
  plugin/usd/hdPrism/lib/                      libprism.dylib, libprism_usd.dylib,
                                               libmdl_sdk.so, nv_openimageio.so, Open Image
                                               Denoise and its CPU and Metal devices
  ```

**The MDL SDK's name.** On macOS the SDK's libraries end in `.so`, and PrismRT asks for
`libmdl_sdk.so` (`src/material/mdl/loader.h`), by that name alone: `dlopen()` looks for it in
`DYLD_LIBRARY_PATH`, the working folder and `DYLD_FALLBACK_LIBRARY_PATH`, never in an rpath
of the pack's. So usdcc sets `PRISM_MDL_SDK_LIBRARY` to the file in the registered plugin's
`lib` folder (§4.1), unless the environment has it, and the pin's check sets it for its
frame. Without it every material is magenta, as without MaterialX's libraries.

**The pack:** 27 files, 171 MB installed, 102 MB zipped: `libmdl_sdk.so` 113 MB, Open Image
Denoise's core 45 MB, `libprism.dylib` 6.3 MB, `hdPrism.dylib` 3.1 MB, `libprism_usd.dylib`
2 MB.

**The check passes,** against a copy of the asset made relocatable with
`tools/ci/relocate_usd.py` (a copy that isn't loads the original's libraries and reads its
plugins): the files, the plugin found and loaded from the copy, the renderer listed, and the
frame on the CPU in 51 s on 18 threads, with a mean of 0.457 and 4.66 times as much green as
red, as on Windows. No folder of the build's in the binaries.

**In usdcc's viewport,** with a usdcc built from this tree against the same asset, the pack laid
out as an installed one (its `lib` a link to OpenUSD's libraries) and registered through
`PXR_PLUGINPATH_NAME`, a test profile, and no `PRISM_*` or `MDL_*` variable but a cache folder:
`tests/renderer_viewport_check.py` passes all six steps, the switch to Storm and back included,
with the checker texture, the red material and the display colors right. PrismRT loads
`libmdl_sdk.so` from the path usdcc names. Not converged after 90 s a step on the CPU, as on
Windows (§7 item 11).

**Not tried:** a release's deploy and `--install-packs` on macOS.

**On CI** (`deps-usd-plugins.yml`, runner image `macos-15`, Xcode 16.4, no GPU): the first run
stopped in DXC's build (§14). AppleClang 17 doesn't know `-Wno-invalid-specialization`, and
SPIRV-Tools' `-Werror` made the unknown option an error; with `-Wno-unknown-warning-option`
beside it the second run passes. The build takes about 45 minutes and the check 13: 39 files,
the frame on the CPU in 756 s on 3 threads, mean 0.457 and green over red 4.66. The zip is
112 MB. clang 12 runs under the runner's Rosetta 2. The same run passes on Windows (41 files)
and Linux (35).

## 14. Metal (2026-12-21)

The macOS pack of §13 with PrismRT's Metal device, on the same machine (an Apple M5 Pro).

PrismRT's Metal device compiles its kernel when a scene is prepared: its HLSL, compiled into
`libprism.dylib`, goes through DXC to SPIR-V, and SPIRV-Cross translates that into Metal's
language, which Metal compiles. Apple's Metal shader converter is the other path upstream
has; it can't be redistributed, and its packages are built without it, as this one is
(`-DPRISM_METAL_SHADER_CONVERTER=OFF`).

**What the pin and the hook add:**

- **DXC, built from source** at the commit Vulkan SDK 1.4.321.0 ships (`8f55958`, the one
  PrismRT's `tools/deps.json` names), with its submodules and the SDK's own options
  (`cmake/caches/PredefinedParams.cmake`, no LLVM tools): Microsoft publishes no DXC for
  macOS, and the Vulkan SDK's installer has no part that can be taken alone. `dxc` and
  `libdxcompiler.dylib` only. Apple clang 21 refuses a specialisation in this LLVM's
  `StringRef.h` unless `-Wno-invalid-specialization` says otherwise, and older clang, such as
  CI's (§13), needs `-Wno-unknown-warning-option` beside it. About 70 s and
  450 MB of work folder here; a build of the same commit is kept.
- **SPIRV-Cross**, static, from the archive of its tag `vulkan-sdk-1.4.321.0` (the pin's
  download, its SHA-256 taken after its SHA-512 matched PrismRT's), with the parts upstream
  builds: core, GLSL, MSL and the C API. Without git, so that its version doesn't come from
  usdcc's checkout around the work folder.
- **The licences:** DXC's (LLVM's), those of SPIRV-Tools, SPIRV-Headers and DirectX-Headers,
  which are compiled into it, and SPIRV-Cross's.
- **The layout:** `libdxcompiler.dylib` in `plugin/usd/hdPrism/lib` and `dxc` in
  `plugin/usd/hdPrism/bin`, with the one rpath `@loader_path/../lib`. The library's own is
  `@loader_path`, in place of the `@executable_path/../lib` DXC's build gives it, which names
  a folder outside the app and stops a deploy's check. A release ships a macOS
  pack as a `.tar.xz`, which keeps its executable bit (USD_PLUGINS.md §10.2).

**Finding DXC.** PrismRT runs `dxc` from `PRISM_DXC`, else from `PATH`, and on macOS no folder
of the pack is on `PATH`. usdcc sets `PRISM_DXC` to the registered plugin's `bin/dxc` (§4.1),
unless the environment has it. Without it PrismRT says that no GPU device is available and
renders on the CPU.

**The pack:** 39 files, 200 MB installed, 113 MB zipped: §13's, `libdxcompiler.dylib` 26 MB,
`dxc` 0.5 MB, `libprism.dylib` 9.4 MB with the Metal device, and the licences: DXC's, those of
what is compiled into it (named `LICENSE-<submodule>-…`, as `tools/build_usd_plugin.py` takes
only licence names), SPIRV-Cross's, and Open Image Denoise's lists of third-party programs
(§12). Built again after the Linux pack was merged in, it passes the check as below and renders
on Metal.

**Tried:**

- `check_usd_plugin.py` passes as in §13, on the CPU as the pin asks, and lists the devices
  as "cpu, metal".
- Through OpenUSD's frame recorder with `PRISM_DEVICE=metal`: "rendering on metal device:
  Apple M5 Pro". The kernel compiles in about 2 s with DXC and 0.1 s with SPIRV-Cross, and
  the pipeline in 2.6 s, once per set of materials; the frame takes 30 s in all, against 56 s
  on the CPU. The picture is the CPU's: the grey sphere before the green wall and ground.
- In usdcc's viewport as in §13, with no `PRISM_DEVICE` and no `PRISM_DXC` set:
  `tests/renderer_viewport_check.py` passes all six steps. PrismRT takes the Metal device by
  itself, runs the pack's `dxc` from the path usdcc names, and denoises "on the GPU with OIDN
  2.5.1 Metal". One step converged, in 54 s; the others not in 90 s, at the default 2048
  samples.

**Not tried:** a Mac without Apple silicon's GPU, which the pack doesn't target; how much
faster than the CPU on a converged frame, beyond the one above.
