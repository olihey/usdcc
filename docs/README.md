# usdcc documentation

Every page in this folder and its subfolders, by subject. Most pages began as the plan for a feature and were
kept up to date as it was built, so a page says both what a feature does and why it was built
that way. Its first lines say how much of it exists.

## Where a page is

A page about a feature, or about any other piece of work, is in a folder by how much of its
plan is built:

| Folder | What is in it |
|---|---|
| [done](done) | Every phase is built. Ideas for later and things not tried yet don't count against it |
| [in-progress](in-progress) | Some of it is built. [In progress](#in-progress) says what is missing |
| [planned](planned) | **Nothing is built yet.** [Planned](#planned) lists them |

The rest isn't a plan and stays in this folder: building, CI, releases, conventions, reviews,
the plugin SDK, the protocol of rooms and the project's own [plan](PLAN.md).

When a plan's state changes, `git mv` its page to the other folder, and change the links to it
and the comments that name it. `python tools/comments.py --all --rule doc-ref` finds the C++
comments that still name the old folder. A few files name a page as `docs/NAME.md`, without its
folder: their text is part of what names a prebuilt OpenUSD, PySide6, vcpkg port or renderer
pack, or starts the workflow that builds one, so they are only changed along with something else.

## Guides

Step by step, in [guides](guides/README.md):

| Guide | For |
|---|---|
| [guides/ASSET_SERVER.md](guides/ASSET_SERVER.md) | Installing and running the asset server: the store, logins, usdcc, backups |

## Using usdcc

### Stages, layers and composition

| Page | What it covers |
|---|---|
| [CURRENT_STAGE.md](done/CURRENT_STAGE.md) | Several stages open at once, and which one a command acts on |
| [LAYER_EDITOR.md](done/LAYER_EDITOR.md) | The layer stack: add, reorder, mute, save, and pick the edit target |
| [COMPOSITION_ARCS.md](done/COMPOSITION_ARCS.md) | References, payloads, inherits and specializes on a prim, and the assets a stage uses |
| [VARIANT_EDITOR.md](done/VARIANT_EDITOR.md) | Variant sets and variants, and editing into a variant |
| [USDA_VIEW.md](in-progress/USDA_VIEW.md) | A layer or the flattened stage as USDA text, to read and to edit |
| [SHOW_PRIMS.md](done/SHOW_PRIMS.md) | A look into a file's prims without opening it as a stage |
| [VALIDATION.md](done/VALIDATION.md) | Checking a stage with OpenUSD's validators and rules written in Python |
| [COPY_AND_FLATTEN.md](in-progress/COPY_AND_FLATTEN.md) | Copy, Cut, Paste and Duplicate of prims; Make Local, Flatten Variant Set and File > Export Flattened, which keeps variant sets switchable; Extract to File is planned |
| [CROSS_STAGE.md](in-progress/CROSS_STAGE.md) | Prims between two open stages: the clipboard, with a Cut pasted elsewhere a move; dragging into another Outliner, viewport or the Attribute Editor as a copy, a reference or a move; Paste Special. Scripting and the workflows are planned |
| [STAGE_DIFF.md](in-progress/STAGE_DIFF.md) | What differs between two stages or two layers: the Stage Diff panel, `usdcc_node diff` and Python |
| [STAGE_PACKAGE.md](in-progress/STAGE_PACKAGE.md) | File > Package Stage: a stage and all its files in one folder, `.zip` or `.usdz`, as authored or flattened |

### Prims and attributes

| Page | What it covers |
|---|---|
| [CREATE_MENU.md](done/CREATE_MENU.md) | The Create menu: every prim type USD knows |
| [OUTLINER_CONTEXT_MENU.md](done/OUTLINER_CONTEXT_MENU.md) | Activate, show, load payloads and pick variants from the Outliner |
| [OUTLINER_REPARENT.md](done/OUTLINER_REPARENT.md) | Reordering and reparenting prims by dragging |
| [OUTLINER_NAMES.md](done/OUTLINER_NAMES.md) | What the colours of prim names mean |
| [PRIM_ICONS.md](done/PRIM_ICONS.md) | The icon of each prim type, and setting your own |
| [PRIM_DELETE.md](done/PRIM_DELETE.md) | Deleting prims, and deactivating the ones that can't be deleted |
| [SELECTION_MENU.md](done/SELECTION_MENU.md) | Edit > Selection |
| [ATTRIBUTE_EDITOR.md](done/ATTRIBUTE_EDITOR.md) | The Attribute Editor |
| [APPLIED_SCHEMAS.md](done/APPLIED_SCHEMAS.md) | Applying and removing API schemas on a prim |
| [RELATIONSHIPS.md](done/RELATIONSHIPS.md) | Relationship targets in the Attribute Editor |
| [VALUE_CLIPBOARD.md](done/VALUE_CLIPBOARD.md) | Copy and paste of attribute values in every editor, converted when the types differ; animation, connections and relationship targets too |
| [SCHEMAS.md](done/SCHEMAS.md) | The Schemas panel, the Schema Editor and Promote to Schema |
| [PRIMVAR_VIEWER.md](done/PRIMVAR_VIEWER.md) | Primvars: values, overlays, Color By, the UV View, editing |
| [PRIMVAR_VISUALIZERS.md](done/PRIMVAR_VISUALIZERS.md) | Primvars drawn as lines in the viewport, by prim type: normals and face normals |

### Viewport

| Page | What it covers |
|---|---|
| [NAVIGATION.md](done/NAVIGATION.md) | Orbit, pan and zoom, in usdcc's, Maya's, Blender's or 3ds Max's scheme |
| [VIEWPORT_CAMERA.md](done/VIEWPORT_CAMERA.md) | Looking through a stage's camera, the resolution gate, safe frames |
| [VIEWPORT_DISPLAY.md](done/VIEWPORT_DISPLAY.md) | Display options: shading modes, purposes, lights |
| [VIEWPORT_SELECTION.md](done/VIEWPORT_SELECTION.md) | How the selection is drawn: solid or outline |
| [VIEWPORT_LIGHTS.md](done/VIEWPORT_LIGHTS.md) | Lights drawn as wireframes that can be picked |
| [VIEWPORT_GRID.md](done/VIEWPORT_GRID.md) | The ground grid and the background |
| [VIEWPORT_HUD.md](done/VIEWPORT_HUD.md) | The text and controls in the viewport's corners |
| [COLOR_MANAGEMENT.md](done/COLOR_MANAGEMENT.md) | OpenColorIO in the viewport, the render views and the color pickers |
| [HYDRA_VIEWPORT_TOOLBOX.md](in-progress/HYDRA_VIEWPORT_TOOLBOX.md) | Moving the viewport onto Autodesk's Hydra Viewport Toolbox |
| [VIEWPORT_LAYERS.md](in-progress/VIEWPORT_LAYERS.md) | Several render delegates in one viewport, drawn over each other |
| [VIEWPORT_IN_STAGE.md](in-progress/VIEWPORT_IN_STAGE.md) | A viewport's camera, renderer, settings and layers saved in the stage, as prims the root layer names |

### Animation and physics

| Page | What it covers |
|---|---|
| [ANIMATION.md](done/ANIMATION.md) | The timeline, keyframes, the Dope Sheet and the Curve Editor |
| [PHYSICS.md](done/PHYSICS.md) | Simulating UsdPhysics rigid bodies and joints with Jolt, and baking the result |
| [AUDIO.md](in-progress/AUDIO.md) | Playing a stage's `SpatialAudio` prims with the timeline, a waveform, and sound in playblasts; heard from their places in the scene |
| [AUDIO_IMPLEMENTATION.md](in-progress/AUDIO_IMPLEMENTATION.md) | How that is built: phases 1 and 2 as pull requests |

### Materials

| Page | What it covers |
|---|---|
| [MATERIAL_EDITOR.md](done/MATERIAL_EDITOR.md) | The node graph for UsdShade networks |
| [CYCLES_NODES.md](done/CYCLES_NODES.md) | Cycles' shader nodes in the Material Editor |

### Rendering

| Page | What it covers |
|---|---|
| [VIDEO.md](done/VIDEO.md) | A playblast as one video with sound |
| [FINAL_RENDER.md](done/FINAL_RENDER.md) | Rendering frames to files with any renderer |
| [RENDER_PASSES.md](in-progress/RENDER_PASSES.md) | Render passes: choosing which objects each render has, in the Render Settings panel, final renders and the viewport |
| [RENDER_NODE.md](in-progress/RENDER_NODE.md) | `usdcc_node`: rendering and validating without a window, and its queue |
| [RENDER_VIEW_PANEL.md](done/RENDER_VIEW_PANEL.md) | The panel a renderer that isn't a Hydra delegate draws into |
| [RENDERER_HINTS.md](done/RENDERER_HINTS.md) | A render delegate's settings in groups: the hints file, where it comes from, Cycles' from Blender, Arnold's by hand, RenderMan's options from its schema, PrismRT's from its labels, MoonRay's and Gatling's by hand |
| [USD_PLUGINS.md](in-progress/USD_PLUGINS.md) | Renderer and file format packs: Arnold, Cycles, MoonRay, Gatling, Adobe's file formats |
| [MOONRAY.md](done/MOONRAY.md) | The MoonRay pack |
| [PRISMRT.md](in-progress/PRISMRT.md) | The PrismRT pack |
| [ARNOLD_CI.md](in-progress/ARNOLD_CI.md) | How the Arnold pack is built |
| [VRAY_RENDER.md](done/VRAY_RENDER.md) | The V-Ray Render plugin |
| [RTX_RENDER.md](done/RTX_RENDER.md) | The optional RTX Render plugin, which the release downloads don't have |
| [RTX_LIGHT_INTENSITY.md](in-progress/RTX_LIGHT_INTENSITY.md) | Matching RTX's brightness to Storm's |

### Importing and mesh editing

| Page | What it covers |
|---|---|
| [MESH_IMPORT.md](done/MESH_IMPORT.md) | File > Import for glTF, OBJ, PLY, STL, FBX and Alembic |
| [FILE_DROP.md](done/FILE_DROP.md) | Dropping files onto a viewport, the Outliner, the Attribute Editor or the Layer Editor: a reference, an import, an arc, a path, a sublayer; the ⌥ drop menu |
| [BLENDER_MESH_TOOLS.md](done/BLENDER_MESH_TOOLS.md) | The Mesh menu, in builds from source |

### Assets on servers

| Page | What it covers |
|---|---|
| [REMOTE_ASSETS.md](in-progress/REMOTE_ASSETS.md) | Loading assets from servers: the cache, server names, environments |
| [HTTP_RESOLVER.md](done/HTTP_RESOLVER.md) | `http://` and `https://` asset paths |
| [WEBDAV_RESOLVER.md](done/WEBDAV_RESOLVER.md) | `webdav://` asset paths, reading and writing |
| [S3_RESOLVER.md](done/S3_RESOLVER.md) | `s3://` asset paths |
| [ASSET_SERVER.md](in-progress/ASSET_SERVER.md) | The asset server, and `usdcc://` asset paths into its libraries (§15.1). Metadata, events, tasks and virtual assets are planned (§15). Setting one up: [guides/ASSET_SERVER.md](guides/ASSET_SERVER.md) |
| [ASSET_SERVER_IMPLEMENTATION.md](in-progress/ASSET_SERVER_IMPLEMENTATION.md) | How that server is built, pull request by pull request, and what's built so far |
| [ASSET_SERVER_WEB.md](done/ASSET_SERVER_WEB.md) | The web page the asset server serves: libraries, labels, uploads, and managing users and libraries |
| [FILE_REVISIONS.md](done/FILE_REVISIONS.md) | Revisions per file on the asset server, pinned as `test.usda@3` |
| [REVISION_LABELS.md](done/REVISION_LABELS.md) | A list of labels per library on the asset server, unique and shared ones, and labels in the Open dialog with a filter |
| [ASSET_PATH_ACTIONS.md](done/ASSET_PATH_ACTIONS.md) | A resolver's own actions on asset paths, in every menu of a path: picking a revision, labels, its other commands |
| [ASSET_PICKER.md](in-progress/ASSET_PICKER.md) | The dialog that browses local files and servers |
| [ASSET_BROWSER.md](in-progress/ASSET_BROWSER.md) | Thumbnails in that dialog; a panel of models, materials, textures, HDRIs and sounds with libraries is planned |
| [ASSET_SOURCES.md](in-progress/ASSET_SOURCES.md) | Several asset configurations at once, one per studio |

### The application

| Page | What it covers |
|---|---|
| [WORKSPACES.md](done/WORKSPACES.md) | Named panel layouts for one kind of work |
| [SESSIONS.md](done/SESSIONS.md) | Saving and restoring the open stages, panels and scripts |
| [SETTINGS.md](done/SETTINGS.md) | Preferences, and reading them from Python |
| [THEMES.md](done/THEMES.md) | The color themes |
| [LOGGING.md](done/LOGGING.md) | The Log panel |
| [NOTIFICATIONS.md](done/NOTIFICATIONS.md) | Toast notifications |
| [PANEL_BUSY.md](done/PANEL_BUSY.md) | How a panel shows that it's working |
| [USD_RUNTIME.md](done/USD_RUNTIME.md) | What Help says about the OpenUSD in use, and Settings > USD |
| [UPDATES.md](done/UPDATES.md) | The installer, and how usdcc updates itself |
| [STUDIO_CONFIG.md](done/STUDIO_CONFIG.md) | One file a studio hosts to lock settings and add plugins for every seat |

### Working together

| Page | What it covers |
|---|---|
| [PEERS.md](done/PEERS.md) | Rooms that usdcc instances and other programs join, with chat |
| [PEERS_PROTOCOL.md](PEERS_PROTOCOL.md) | The wire protocol of rooms |
| [SHARED_STAGE.md](done/SHARED_STAGE.md) | Several people editing one stage; built, not yet tried on two machines |
| [VIEWPORT_BROADCAST.md](done/VIEWPORT_BROADCAST.md) | A web link that shows a viewport live |

## Scripting and plugins

| Page | What it covers |
|---|---|
| [SCRIPTING.md](done/SCRIPTING.md) | The Script Editor, the `usdcc` Python package, startup scripts |
| [EDITORS.md](EDITORS.md) | Writing, running and debugging scripts from VS Code: the guide |
| [VSCODE.md](done/VSCODE.md) | How the VS Code link works |
| [MCP.md](in-progress/MCP.md) | An MCP server in the app, so an AI client such as Claude Code can see the open stages and the viewport, and edit and use the menu where the user allows it |
| [PLUGINS.md](done/PLUGINS.md) | Writing a plugin |
| [PLUGIN_DEV.md](done/PLUGIN_DEV.md) | Developing a Python plugin inside the app |
| [PLUGIN_SDK.md](PLUGIN_SDK.md) | Writing a C++ plugin |
| [PYTHON_PACKAGES.md](done/PYTHON_PACKAGES.md) | Python packages a plugin needs, installed by the app |

## Building and contributing

| Page | What it covers |
|---|---|
| [BUILDING.md](BUILDING.md) | Building from source, the tools, deploying |
| [MACOS.md](MACOS.md) | The macOS build |
| [LINUX_WSL.md](LINUX_WSL.md) | The Linux build, and WSL 2 |
| [BUILD_OPTIONS.md](in-progress/BUILD_OPTIONS.md) | Leaving a feature out of a build; compiler warnings |
| [CI.md](CI.md) | The GitHub Actions workflows |
| [RELEASE.md](RELEASE.md) | Versions, releases, licences, pull requests and the changelog |
| [ARM64_RELEASES.md](done/ARM64_RELEASES.md) | PySide6 on Linux, and the arm64 releases |
| [CLANG_TIDY.md](CLANG_TIDY.md) | clang-tidy's checks |
| [COMMENTS.md](COMMENTS.md) | How comments are written, and the check for their form |
| [STABILITY.md](in-progress/STABILITY.md) | Sanitizers, and the plan for a more stable app |
| [CODE_ASSESSMENT.md](CODE_ASSESSMENT.md) | A review of the C++ code, December 2026 |
| [PERFORMANCE_BASELINE.md](PERFORMANCE_BASELINE.md) | Where time goes on large stages |
| [PLAN.md](PLAN.md) | The original project plan and its milestones |

### The Blender mesh tools' licence

The Mesh menu links Blender code, so a build with it is under the GPL
([RELEASE.md](RELEASE.md) §6). These pages are the reviews and the source instructions for
distributing such a build.

| Page | What it covers |
|---|---|
| [BLENDER_DISTRIBUTION_REVIEW.md](BLENDER_DISTRIBUTION_REVIEW.md) | The Windows review |
| [BLENDER_LINUX_DISTRIBUTION_REVIEW.md](BLENDER_LINUX_DISTRIBUTION_REVIEW.md) | The Linux review |
| [BLENDER_SOURCE_BUILD.md](BLENDER_SOURCE_BUILD.md) | Building from the accompanying source, Windows |
| [BLENDER_LINUX_SOURCE_BUILD.md](BLENDER_LINUX_SOURCE_BUILD.md) | Building from the accompanying source, Linux |
| [GPL_CONFIGURATION_RENEWAL.md](planned/GPL_CONFIGURATION_RENEWAL.md) | The plan for renewing both reviews |

## In progress

What isn't built yet of the pages in [in-progress](in-progress):

| Page | What is missing |
|---|---|
| [ARNOLD_CI.md](in-progress/ARNOLD_CI.md) | The question to Autodesk (phase 4); the workflow copying its packs to the OpenUSD release (phase 5) |
| [ASSET_BROWSER.md](in-progress/ASSET_BROWSER.md) | The panel, libraries, materials, online sources (phases 4 to 9) |
| [ASSET_PICKER.md](in-progress/ASSET_PICKER.md) | Dragging, completion while typing, and the Python API (§9) |
| [ASSET_SERVER.md](in-progress/ASSET_SERVER.md) | Metadata and search, events, tasks, virtual assets, other tools, a cloud's store (§15) |
| [ASSET_SERVER_IMPLEMENTATION.md](in-progress/ASSET_SERVER_IMPLEMENTATION.md) | The same, as pull requests |
| [ASSET_SOURCES.md](in-progress/ASSET_SOURCES.md) | Signing in (phase 6), planned in [ACCOUNTS.md](planned/ACCOUNTS.md) |
| [AUDIO.md](in-progress/AUDIO.md) | Playing a stage's `SpatialAudio` prims with the timeline. They play in Real Time, with a speaker button, a waveform in the rulers and sound while scrubbing, and sound files can be dropped, M4A too on macOS and Windows; a sound is heard from its place in the scene; a playblast writes the sound beside its images or into a video; not yet checked by ear |
| [AUDIO_IMPLEMENTATION.md](in-progress/AUDIO_IMPLEMENTATION.md) | The same, as pull requests: all of it is built, the check by ear is left |
| [BUILD_OPTIONS.md](in-progress/BUILD_OPTIONS.md) | Leaving Peers out of a build (phase 4) |
| [COPY_AND_FLATTEN.md](in-progress/COPY_AND_FLATTEN.md) | Extract to File (phase 5), and what §9.4 lists |
| [CROSS_STAGE.md](in-progress/CROSS_STAGE.md) | Scripting, and the workflows of §7 (phases 6 to 8) |
| [HYDRA_VIEWPORT_TOOLBOX.md](in-progress/HYDRA_VIEWPORT_TOOLBOX.md) | HVT's outline in place of usdcc's own: it is behind a setting until it matches (phase 3) |
| [MCP.md](in-progress/MCP.md) | Claude Desktop, through a bridge that starts usdcc (phase 4) |
| [PRISMRT.md](in-progress/PRISMRT.md) | PrismRT's cache folder in usdcc (phase 4) |
| [REMOTE_ASSETS.md](in-progress/REMOTE_ASSETS.md) | The parts of phase 4 marked *not built* in §10 |
| [RENDER_NODE.md](in-progress/RENDER_NODE.md) | Running as a service (phase 5) |
| [RENDER_PASSES.md](in-progress/RENDER_PASSES.md) | A look at each renderer pack (step 6) |
| [RTX_LIGHT_INTENSITY.md](in-progress/RTX_LIGHT_INTENSITY.md) | Scaling lights by type (phase 2) and the GPU check (phase 4) |
| [STABILITY.md](in-progress/STABILITY.md) | Crash reports from the field, coverage, structure (phases 2, 4 and 5) |
| [STAGE_DIFF.md](in-progress/STAGE_DIFF.md) | The MCP tool: [MCP.md](in-progress/MCP.md)'s server is there, so it can be added |
| [STAGE_PACKAGE.md](in-progress/STAGE_PACKAGE.md) | The MCP tool: [MCP.md](in-progress/MCP.md)'s server has tools that write now, so it can be added |
| [USDA_VIEW.md](in-progress/USDA_VIEW.md) | Checks while typing (§11.6, phase 4) |
| [USD_PLUGINS.md](in-progress/USD_PLUGINS.md) | Publishing Gatling, Aurora, and MoonRay on a GPU (phases 3, 6 and 11) |
| [VIEWPORT_IN_STAGE.md](in-progress/VIEWPORT_IN_STAGE.md) | Saving and loading in the app, applying a setup when a stage opens, and the final render's commands (phases 2 to 4): so far setups can only be read and written from C++ |
| [VIEWPORT_LAYERS.md](in-progress/VIEWPORT_LAYERS.md) | All phases are built and ran on macOS. Windows and Linux are still to run, where the layers share the viewport's GL arena |

## Planned

Nothing on these pages is built. [FEATURE_GAPS.md](FEATURE_GAPS.md) lists what usdcc lacks
next to Houdini, Maya and Blender, in the order to add it.

| Page | What it plans |
|---|---|
| [BLENDER_IMPORT.md](planned/BLENDER_IMPORT.md) | Importing `.blend` files |
| [PYTHON_RESOLVER.md](planned/PYTHON_RESOLVER.md) | Answering asset paths from a studio's own system, in Python |
| [ACCOUNTS.md](planned/ACCOUNTS.md) | One sign-in per studio for its servers |
| [DIRECTORY.md](planned/DIRECTORY.md) | The asset server's users as the studio's list of who may submit to a queue, join a hub room or use the relay |
| [STAGE_WEB_VIEWER.md](planned/STAGE_WEB_VIEWER.md) | A web link that shows a stage in 3D |
| [VIEWPORT_PRESETS.md](planned/VIEWPORT_PRESETS.md) | Named setups for a viewport: yours, usdcc's and the studio's; waits for viewport layers |
| [REMOTE_SUPPORT.md](planned/REMOTE_SUPPORT.md) | Letting a colleague see and work in your usdcc |
| [PLUGIN_REGISTRY.md](planned/PLUGIN_REGISTRY.md) | Installing plugins from a registry; parked |
