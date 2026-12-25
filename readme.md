# usdcc

[![Latest release](https://img.shields.io/github/v/release/olihey/usdcc)](https://github.com/olihey/usdcc/releases/latest)
[![Build](https://github.com/olihey/usdcc/actions/workflows/build.yml/badge.svg)](https://github.com/olihey/usdcc/actions/workflows/build.yml)
[![License: BSD-3-Clause](https://img.shields.io/badge/license-BSD--3--Clause-blue)](LICENSE)

A content creation tool built on OpenUSD. The stage is the scene: usdcc has no scene format of
its own, so everything you edit is a USD edit, into the layer you choose, and every file it
writes opens in any other USD application. It runs on Windows, macOS and Linux.

![usdcc with a stage open: the Outliner, a Hydra viewport, the Attribute Editor and the timeline](docs/images/usdcc.png)

## Download

Get the [latest release](https://github.com/olihey/usdcc/releases/latest). An installed usdcc
updates itself.

| Platform | Download |
|---|---|
| Windows x64 | [Installer](https://github.com/olihey/usdcc/releases/latest/download/usdcc-win-Setup.exe), or the 7z on the release page |
| Windows arm64 | [Installer](https://github.com/olihey/usdcc/releases/latest/download/usdcc-win-arm64-Setup.exe), or the 7z on the release page |
| macOS 14 or later, Apple Silicon | The disk image (`.dmg`) on the [release page](https://github.com/olihey/usdcc/releases/latest) |
| Linux x64 | [AppImage](https://github.com/olihey/usdcc/releases/latest/download/usdcc-linux-x64.AppImage), or the tar.xz on the release page |
| Linux arm64 | [AppImage](https://github.com/olihey/usdcc/releases/latest/download/usdcc-linux-arm64.AppImage), or the tar.xz on the release page |

The downloads aren't signed by a publisher yet, so the first start needs one more step:

- **Windows:** SmartScreen warns about an unknown publisher. Choose More info > Run anyway.
- **macOS:** move usdcc to the Applications folder and open it once. macOS refuses. Then
  choose System Settings > Privacy & Security > Open Anyway.

The Linux builds are made on Ubuntu 24.04. [CHANGELOG.md](CHANGELOG.md) says what each
release changed.

## What it does

### Stages, layers and composition

- **Several stages open at once**, each with its own viewports and panels.
- **[Layer Editor](docs/done/LAYER_EDITOR.md):** add, reorder, mute and save layers, and pick the
  layer your edits go to.
- **[Composition arcs](docs/in-progress/COMPOSITION_ARCS.md):** see and edit a prim's references,
  payloads, inherits and specializes, open a referenced file as a stage, and list every asset
  a stage uses.
- **[Variants](docs/done/VARIANT_EDITOR.md):** create variant sets, and edit into a variant with
  the same tools you use everywhere else.
- **[USDA view](docs/in-progress/USDA_VIEW.md):** any layer, or the flattened stage, as text you can
  read and edit, with asset paths as links.
- **[Validation](docs/in-progress/VALIDATION.md):** check a stage with OpenUSD's validators and with
  rules you write in Python, go to what's wrong, and fix what can be fixed.
- **Undo for every edit**, from the UI or from a script.

### Prims, attributes and schemas

- **Outliner:** [icons per prim type](docs/done/PRIM_ICONS.md), name colours that show instances
  and composition, drag to [reorder and reparent](docs/done/OUTLINER_REPARENT.md), and a
  [menu](docs/done/OUTLINER_CONTEXT_MENU.md) for activation, visibility, payloads and variants.
- **[Create menu](docs/done/CREATE_MENU.md)** with every prim type USD knows, from plugins too.
- **[Attribute Editor](docs/done/ATTRIBUTE_EDITOR.md)** with an editor for each value type,
  [applied schemas](docs/done/APPLIED_SCHEMAS.md) as a list you add to and remove from, and
  [relationship targets](docs/done/RELATIONSHIPS.md) you can pick.
- **[Schemas](docs/done/SCHEMAS.md):** browse every schema USD has registered, and write your own
  codeless schemas in the Schema Editor.
- **[Primvars](docs/done/PRIMVAR_VIEWER.md):** view and edit their values, draw them over the
  viewport, colour geometry by them, see UVs in a UV view, and
  [draw normals as lines](docs/done/PRIMVAR_VISUALIZERS.md).

### Viewport

- **Hydra viewports**, with Storm or any other render delegate, and Select, Move, Rotate
  and Scale tools.
- **[Cameras](docs/done/VIEWPORT_CAMERA.md):** look through a stage's camera, with a resolution
  gate and safe frames.
- **[Lights](docs/done/VIEWPORT_LIGHTS.md)** drawn as wireframes you can click, a
  [ground grid](docs/done/VIEWPORT_GRID.md), a [HUD](docs/done/VIEWPORT_HUD.md), and the selection as
  an [outline](docs/done/VIEWPORT_SELECTION.md).
- **[Navigation](docs/done/NAVIGATION.md)** as in Maya, Blender or 3ds Max, or usdcc's own.
- **[Color management](docs/done/COLOR_MANAGEMENT.md)** with OpenColorIO, the same in the
  viewport, the render views and the color pickers.

### Animation and physics

- **[Animation](docs/done/ANIMATION.md):** a timeline, keyframes, a dope sheet and a curve editor
  on USD's splines.
- **[Physics](docs/done/PHYSICS.md):** simulate UsdPhysics rigid bodies and joints with Jolt, and
  bake the result as time samples.

### Materials

- **[Material Editor](docs/done/MATERIAL_EDITOR.md):** a node graph for UsdShade networks, with a
  live preview. It has the nodes of UsdPreviewSurface, MaterialX and MDL, and those of
  [Cycles](docs/done/CYCLES_NODES.md) and [MoonRay](docs/done/MOONRAY.md) when their pack is installed.

### Rendering

| Renderer | How you get it |
|---|---|
| Storm, Embree | In every download |
| Cycles | A pack usdcc downloads: View > Side Panels > Plugins > Packs. Windows x64, Linux x64, macOS |
| MoonRay | A pack, as Cycles. Linux x64, macOS |
| Arnold | A pack, as Cycles, with the plugins only: it needs your own Arnold. Windows x64, Linux x64, macOS |
| V-Ray | The [V-Ray Render](docs/done/VRAY_RENDER.md) plugin is in every download. It needs your own V-Ray App SDK and licence |
| RTX | The [RTX Render](docs/done/RTX_RENDER.md) plugin, only in a build from source. Windows x64 with an RTX GPU |

- **[Final render](docs/done/FINAL_RENDER.md):** render a frame or a frame range to files with
  any of them. The settings are a `UsdRenderSettings` prim, so they go with the stage.
- **[Render node](docs/in-progress/RENDER_NODE.md):** `usdcc_node` renders and validates without a
  window, for a farm manager to run, and has a queue of its own.

### Import

- **[File > Import](docs/in-progress/MESH_IMPORT.md)** converts or references glTF, GLB, OBJ, PLY, STL,
  FBX and Alembic files, with their materials and textures.

### Assets on servers

- **[Remote assets](docs/in-progress/REMOTE_ASSETS.md):** load assets through `https://`,
  [`webdav://`](docs/done/WEBDAV_RESOLVER.md) and [`s3://`](docs/done/S3_RESOLVER.md) paths, with a
  cache on disk. WebDAV can be written to as well.
- **[Asset server](docs/in-progress/ASSET_SERVER.md):** usdcc's own small server on an S3 store, read through
  and saved to through `usdcc://` paths. Being built: metadata and search come next.
- **[Asset picker](docs/in-progress/ASSET_PICKER.md):** one dialog that browses local files and servers.

### The application

- **[Workspaces](docs/done/WORKSPACES.md):** panel layouts for one kind of work, such as Look Dev,
  Layering and Scripting, and your own.
- **[Sessions](docs/done/SESSIONS.md):** save the open stages, panels and scripts, and get them
  back later or on another machine.
- **[Themes](docs/done/THEMES.md)** and [settings](docs/done/SETTINGS.md), which scripts can read
  and change.
- **[Studio configs](docs/done/STUDIO_CONFIG.md):** one file a studio hosts to lock settings and
  add plugins, workspaces and asset servers for every seat.

### Working together

- **[Peers](docs/done/PEERS.md):** rooms that usdcc instances join, on the local network or
  through a relay, with chat. Other programs join with the `usdcc_peers` Python package:
  [how to install and use it](src/usdcc_peers/README.md), with its hub and relay.
- **[Viewport Broadcast](docs/done/VIEWPORT_BROADCAST.md):** a web link that shows a viewport
  live in a browser.
- **[Shared stage](docs/done/SHARED_STAGE.md):** several people editing one stage. Built, but not
  yet tried between two machines.

## Scripting and plugins

usdcc embeds Python, with OpenUSD's own `pxr` modules and a `usdcc` package for the app. The
Script Editor runs code in the running app, and so does
[VS Code](docs/EDITORS.md), with completion and a debugger.

```python
import usdcc.app, usdcc.usd
from pxr import UsdGeom


def add_cube():
    stage = usdcc.usd.current_stage()
    cube = UsdGeom.Cube.Define(stage, "/World/Cube")
    usdcc.usd.select([cube.GetPrim()])


usdcc.app.add_menu_action("My Tools/Add Cube", add_cube, shortcut="Ctrl+Shift+C")
```

This adds a menu entry. Choosing it is one undo step.

A plugin is a folder with a `usdcc-plugin.json`, holding Python, USD plugins or a C++
library. It can add panels, tools, menu entries, renderers and schemas.

- [Scripting](docs/done/SCRIPTING.md): the Script Editor and the `usdcc` package
- [Plugins](docs/done/PLUGINS.md), and [C++ plugins](docs/PLUGIN_SDK.md)
- [Developing a plugin inside the app](docs/done/PLUGIN_DEV.md)

## Building from source

You need Git, CMake, a C++20 compiler (Visual Studio on Windows, Xcode on macOS, GCC 13 on
Linux) and Python 3.13, the version the prebuilt OpenUSD is built for.

```
git clone https://github.com/olihey/usdcc
cd usdcc
git submodule update --init
python tools/fetch_usd.py ../usd                  # the prebuilt OpenUSD that CI uses
python tools/build.py --usd-install ../usd
python tools/run.py --scene test_data/cube_and_sphere.usda
```

Not `--recursive` for the submodules. The first build compiles Qt through vcpkg, which takes
a while.

[docs/BUILDING.md](docs/BUILDING.md) has the rest: building OpenUSD yourself, the Python UI
bindings, the tests, sanitizers and packaging. [macOS](docs/MACOS.md) and
[Linux](docs/LINUX_WSL.md) each have a page for what they need installed first.

## Documentation

[docs/README.md](docs/README.md) lists every page by subject. Most began as the plan for a
feature and were kept up to date as it was built. They are in folders by state:
[done](docs/done), [in-progress](docs/in-progress) and [planned](docs/planned).

## What's next

[docs/FEATURE_GAPS.md](docs/FEATURE_GAPS.md) lists what usdcc still lacks next to Houdini,
Maya and Blender, such as transforming several prims at once, and copy and paste of prims.
Work in progress is in the [issues](https://github.com/olihey/usdcc/issues).

## License

usdcc is under the [BSD 3-Clause license](LICENSE). A download has the licences of the
libraries it ships in its `licenses` folder.

A build from source also has the Mesh menu, which links Blender code. That makes such a
build a GPL work if you distribute it, so the release downloads are built without it
([docs/RELEASE.md](docs/RELEASE.md) §6).
