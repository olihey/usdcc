# Building usdcc

How to build usdcc from source, run it, and package it. The short path is in the
[README](../readme.md#building-from-source); this page has the rest. Each platform has a page
of its own for what is particular to it:

| Platform | Page |
|---|---|
| Windows | this one |
| macOS (Apple Silicon) | [MACOS.md](MACOS.md) |
| Linux, and WSL 2 | [LINUX_WSL.md](LINUX_WSL.md), and §7 here |

## 1. What it is built with

- C++20, CMake
- Qt6 (UI), Qt Advanced Docking System
- QWindowKit (custom frameless title bar; git submodule at `external/qwindowkit`)
- OpenUSD / Hydra, and the Hydra Viewport Toolbox (git submodule at
  `external/hydra-viewport-toolbox`)
- Python scripting and plugin support
  - Shiboken6 for Qt/UI bindings
  - `pxr_boost::python` for OpenUSD bindings
  - pybind11 for other C++ bindings
- vcpkg (as a git submodule at `external/vcpkg`)

## 2. The steps

The submodules (vcpkg, QWindowKit, the Hydra Viewport Toolbox) need to be cloned, and vcpkg
bootstrapped, once. Not recursively: the toolbox's own submodule is a second vcpkg that usdcc
doesn't use.

```
git submodule update --init
external/vcpkg/bootstrap-vcpkg.bat   # bootstrap-vcpkg.sh on Linux/macOS
```

Mesh tools are built and enabled in every build. Python 3.12+ builds the pinned
private Blender backend before configuring usdcc. `python tools/build.py` handles
both builds; for manual builds (Windows/Visual Studio shown; use Ninja on Linux):

```
python tools/build_blender_mesh.py --fetch
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config RelWithDebInfo --parallel 4
```

The **Mesh** menu offers triangulate, merge, dissolve, normals, decimate and bevel.
See [the mesh tools plan](done/BLENDER_MESH_TOOLS.md) for supported inputs, build
results and the separate combined-distribution license/source requirements. The release
downloads are built without them ([RELEASE.md](RELEASE.md) §6).

`--parallel` builds several projects at once; each compiles its files in parallel too.
The main libraries and tests use precompiled headers for OpenUSD and Qt
(`cmake/pch/`). `-DUSDCC_USE_PCH=OFF` turns them off, which is worth a build now and then
to check that every file still includes what it uses.

The first configure builds Qt6 and pybind11 from source via vcpkg, which can
take significant time without a populated binary cache.

## 3. OpenUSD

OpenUSD is not fetched by vcpkg — vcpkg's own `usd` port hardcodes Python bindings
off, which the spec requires (see [PLAN.md](PLAN.md) §6 item 11). Pass
`-DUSD_INSTALL=<path-to-usd-install>` (the directory containing `pxrConfig.cmake`)
to enable USD-dependent targets. Until then the app shell builds without it.

There are two ways to get one:

- **Download CI's.** `python tools/fetch_usd.py C:\deps\usd` downloads the OpenUSD CI builds
  usdcc against, with the USD plugins a release ships (glTF, OBJ, PLY, STL and SPZ file
  formats) unzipped over it ([USD_PLUGINS.md](in-progress/USD_PLUGINS.md)). Then
  `python tools/build.py --usd-install C:\deps\usd`. [MACOS.md](MACOS.md) §3 says what a
  downloaded OpenUSD needs from the Python on a Mac.
- **Build it.** [tools/build_usd.py](../tools/build_usd.py) builds the commit `deps/usd.json`
  pins, with the Python version the pin names.

## 4. Convenience scripts

[tools/build.py](../tools/build.py) and [tools/run.py](../tools/run.py) wrap the
steps above (including the one-time vcpkg bootstrap):

```
python tools/build.py              # configure + build
python tools/run.py                # configure + build + launch
python tools/run.py --scene test_data\cube_and_sphere.usda   # ...and open a stage on launch
python tools/run.py --without-tests  # ...skipping the usdcc_tests executable
```

Both accept `--configuration`, `--generator`, `--arch`, `--usd-install`, `--scene`,
`--without-tests`, and `--clean`; `build.py` additionally takes `--run` (which is what `run.py` wraps).
`--usd-install` only needs to be passed once — it's cached by CMake and reused by
later `--run`/`run.py` invocations automatically. See each script's help
(`python tools/build.py --help`) for details. `--without <feature>` leaves a feature out of
the build ([BUILD_OPTIONS.md](in-progress/BUILD_OPTIONS.md)).

The scripts in `tools/` are Python (3.9 or later, standard library only), so they
aren't tied to Windows. `build.py` and `run.py` pick Ninja and vcpkg's dynamic
triplet on Linux and macOS ([MACOS.md](MACOS.md)); `deploy.py` and
`build_pyside.py` know Windows, Linux and macOS.

`python tools/tidy.py` runs clang-tidy's bug checks on the C++ files a branch changes
([CLANG_TIDY.md](CLANG_TIDY.md)).

`python tools/format.py` formats the C++ files a branch changes with clang-format and the
root `.clang-format`; `--check` only says which aren't, as CI does for a pull request. It
wants the clang-format the config is pinned to: `pip install clang-format==22.1.8`.
The one reformat is in `.git-blame-ignore-revs`; `git config blame.ignoreRevsFile
.git-blame-ignore-revs` makes `git blame` skip it.

`python tools/comments.py` checks the form of the comments on the lines a branch changes
([COMMENTS.md](COMMENTS.md)), as CI does for a pull request. It needs only Python.

## 5. Python bindings (`usdcc.ui`)

`SidePanel` is exposed to Python via Shiboken6, so scripts can add their own side
panels (`usdcc.app.add_side_panel()`) and view panel types
(`usdcc.app.register_view_panel()`, [SCRIPTING.md](done/SCRIPTING.md) §8).
This requires PySide6 and Shiboken6 built **from source against usdcc's own vcpkg
Qt**, for OpenUSD's Python. A pip-installed PySide6 ships a different,
independently-compiled Qt, and loading both in one process causes intermittent
DLL-load crashes (see [PLAN.md](PLAN.md) §6 item 11). After a first
`tools/build.py`, build it once with:

```
python tools/build_pyside.py
```

It downloads libclang (~700 MB) and pyside-setup and takes 20+ minutes. The result
lands in `external/pyside-install`, where the next CMake configure finds it
(`USDCC_PYSIDE_DIR`) and builds `usdcc.ui`. Without it, everything else builds and
scripts just can't make panels.

## 6. Python bindings (`usdcc.usd`)

`StageManager` is exposed to Python via pybind11 as `usdcc.usd.StageManager`, once
`USD_INSTALL` is set. Its Python-facing methods (`open_stage`, `stage_cache_ids`,
`current_stage_cache_id`, `set_current_stage`, `close_stage`) exchange USD stages
as plain integer ids from `UsdUtilsStageCache::Get()`, not real `Usd.Stage` objects
— passing those directly across the pybind11⇄`pxr_boost::python` boundary corrupts
unrelated USD Python state (see [PLAN.md](PLAN.md) §5 item 11). Retrieve
the actual stage with USD's own bindings:

```python
from pxr import Usd, UsdUtils
import usdcc.usd

manager = usdcc.usd.StageManager()
cache_id = manager.open_stage("scene.usda")
stage = UsdUtils.StageCache.Get().Find(Usd.StageCache.Id.FromLongInt(cache_id))
```

In the running app, `usdcc.usd.open_stage()`, `current_stage()` and `stages()` do this and
return `Usd.Stage` objects ([SCRIPTING.md](done/SCRIPTING.md)).

## 7. Linux (and WSL 2)

usdcc builds, runs and passes its tests on Ubuntu 24.04, so far in WSL 2 on Windows
([LINUX_WSL.md](LINUX_WSL.md) has the packages to install and what was found).
OpenUSD comes from [tools/build_usd.py](../tools/build_usd.py), which builds the commit
`deps/usd.json` pins. Run it with a Python 3.13, the version the pin names; Ubuntu 24.04's
own is 3.12, and Linux hasn't been built again since the pin moved to 3.13:

```
python3.13 tools/build_usd.py ~/deps/usd        # about 40 minutes
python3 tools/build.py --usd-install ~/deps/usd
ctest --test-dir build --output-on-failure
```

From Windows, [tools/wsl.py](../tools/wsl.py) does the same in a clone on WSL's own disk:
it copies this working tree there first, so edits are built without committing them.

```
python tools/wsl.py setup     # once: the clone, its submodules and vcpkg
python tools/wsl.py usd       # once: OpenUSD into ~/deps/usd
python tools/wsl.py build
python tools/wsl.py run --scene test_data/cube_and_sphere.usda
python tools/wsl.py test      # --headless: under Xvfb; --software: without the GPU
```

Under WSLg, OpenGL needs `GALLIUM_DRIVER=d3d12` and `MESA_D3D12_DEFAULT_ADAPTER_NAME=<GPU>`
to use the GPU (`tools/wsl.py` sets both); without them Mesa renders in software. PySide6,
for `usdcc.ui` and Python-made panels, needs a build of its own after the first one, as on
Windows (§5; [LINUX_WSL.md](LINUX_WSL.md) §4).

## 8. Sanitizers

`python tools/build.py --sanitize` (or `-DUSDCC_SANITIZE=address;undefined` for a build
folder of its own) builds usdcc and its tests with AddressSanitizer and
UndefinedBehaviorSanitizer, on Linux and macOS. The tests then fail on a read of freed
memory or on undefined behaviour, not only on a wrong value
([STABILITY.md](in-progress/STABILITY.md) §2.1). The next build without the option is a
normal one again; both rebuild everything.

## 9. Compiler warnings

usdcc's own code builds with `-Wall -Wextra -Wshadow` and a few more (`/W4` on MSVC), and
without warnings. `python tools/build.py --warnings-as-errors` (or
`-DUSDCC_WARNINGS_AS_ERRORS=ON`) makes a warning fail the build, as it does in CI on every
platform ([BUILD_OPTIONS.md](in-progress/BUILD_OPTIONS.md) §13).

## 10. When usdcc crashes

Windows saves a dump of every crash in `%LOCALAPPDATA%\CrashDumps`.
[tools/analyze_crash.py](../tools/analyze_crash.py) reads the newest one with WinDbg's `cdb`
(`winget install Microsoft.WinDbg`, once) and prints the crashing and main threads'
stacks and the end of that run's log:

```
python tools/analyze_crash.py              # the newest usdcc.exe dump
python tools/analyze_crash.py --list       # all of them, test programs' too
```

Release and RelWithDebInfo both make PDBs (Release's code is unchanged by it). Each
build of everything copies its new PDBs and binaries into
`%USERPROFILE%\.usdcc-symbols\builds` (the last 5 of each file;
[tools/symbol_store.py](../tools/symbol_store.py), off with `-DUSDCC_ARCHIVE_SYMBOLS=OFF`),
so a dump still gets names after a rebuild.

For a full dump, which also holds the objects the stacks point to, run once in an
administrator PowerShell (about the app's memory use per dump, the last 5 kept):

```
reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\usdcc.exe" /v DumpType /t REG_DWORD /d 2 /f
reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\usdcc.exe" /v DumpCount /t REG_DWORD /d 5 /f
```

## 11. Deploying

[tools/deploy.py](../tools/deploy.py) copies a build and everything it needs to run
(OpenUSD's DLLs and plugins, Qt, the Python OpenUSD was built with, and the usdcc, pxr
and PySide6 packages) into one folder that runs on a machine without the dev
environment. Zip it to distribute; start it with `usdcc.exe` (`usdcc.cmd` in a build
without Velopack) or `bin\usdcc.exe`. Releases also come with an installer, made from the
same folder, that updates itself, and on Linux with an AppImage that does
([UPDATES.md](done/UPDATES.md)).

```
python tools/deploy.py                       # into .\deploy
python tools/deploy.py D:\dist\usdcc         # into another folder
python tools/deploy.py --configuration Release
python tools/deploy.py --usd-install C:\usd\install   # OpenUSD from there instead of the build's
python tools/deploy.py D:\dist\usdcc --clean # delete the folder first, whatever it holds
```

Build first. An earlier deploy in the folder is replaced; any other non-empty folder is
refused, unless `--clean` says to delete it first.

### usdcc, usdcc-render and usdcc-line-render together (macOS, Windows)

[tools/build_deploy.py](../tools/build_deploy.py) updates the three repositories, builds what
changed and deploys a usdcc with every pack, so changes in all of them can be tried without a
release. It works in a folder of its own, with its own clones, as it switches their branches; in
any other clone it refuses to run.

```
python3 tools/build_deploy.py --init ~/usdcc_deploy     # once
cd ~/usdcc_deploy
./build_deploy.py --run                                 # the latest main of each, then start it
./build_deploy.py --branch usdcc-render=feat/x          # a pushed branch of one of them
./build_deploy.py --no-update                           # what is checked out there
```

The first run builds vcpkg's packages too, which takes half an hour. The deploy is
`deploy/usdcc.app`, with settings of its own: an installed usdcc isn't touched.

On Windows the workspace has a `build_deploy.cmd`, with the same options:

```
python tools\build_deploy.py --init C:\usdcc_deploy
cd C:\usdcc_deploy
.\build_deploy --run
.\build_deploy --ovrtx-root C:\sdk\ovrtx --ovstage-root C:\sdk\ovstage   # with RTX Render
```

- **Start it with `deploy\usdcc.cmd`**, which gives it its own settings
  (`%LOCALAPPDATA%\qttest\usdcc-test-deploy_config`). `deploy\usdcc\bin\usdcc.exe` started by
  itself uses an installed usdcc's.
- **RTX Render** needs NVIDIA's ovrtx and ovstage packages, unpacked from their GitHub releases
  ([RTX_RENDER.md](done/RTX_RENDER.md)), and a CUDA 12 toolkit. The script remembers their
  folders, and the deploy uses them where they are. `--without-rtx` forgets them.
- **Not for distribution:** the deploy has the GPL-covered Blender mesh tools beside RTX Render,
  V-Ray Render and Arnold's and RenderMan's plugins, which no release has together
  ([RELEASE.md](RELEASE.md) §6).
- **A short path** for the workspace, near the root of the drive, keeps the deepest source trees
  within Windows' 260 characters.
- While the deployed usdcc runs, or a terminal is in one of its folders, the deploy waits.

## 12. Repository layout

```
CMakeLists.txt, vcpkg.json   the build
CHANGELOG.md                 what changed in each release
cmake/                       CMake modules, triplets, precompiled headers
deps/                        pins: OpenUSD, the USD plugin packs, Blender
docs/                        plans and guides (README.md there is the index)
editors/                     the VS Code extension
external/                    submodules: vcpkg, QWindowKit, the Hydra Viewport Toolbox
resources/                   the built-in workspaces, the material preview scene
src/
  cpp/                       app, core, ui, usd, tools, scripting, assets, peers, node,
                             launcher, plugin_sdk
  python/usdcc/              the usdcc Python package
  plugins/                   the plugins usdcc ships, and the examples
test_data/                   small stages the tests and examples open
tests/
tools/                       build, run, deploy, CI and release scripts
```

Each folder of `src/cpp` has its sources in `src/` and, when other folders or the tests include
any of its headers, those in `include/usdcc/<folder>/`, included as `"usdcc/<folder>/name.h"`. A
header private to the folder can stay in `src/`, beside its sources. What isn't C++ has a folder of
its own beside them: `resources/`, `web/`, `python/`.

A C++ plugin in `src/plugins` has its sources and its headers in `src/`. It has no `include/`, as
nothing builds against a plugin: only the tests include some of its headers, from there.
