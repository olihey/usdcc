# usdcc documentation

Every page in this folder, by subject. Most pages began as the plan for a feature and were
kept up to date as it was built, so a page says both what a feature does and why it was built
that way. Its first lines say how much of it exists.

Pages under [Planned](#planned) describe things that are **not built yet**.

## Guides

Step by step, in [guides](guides/README.md):

| Guide | For |
|---|---|
| [guides/ASSET_SERVER.md](guides/ASSET_SERVER.md) | Installing and running the asset server: the store, logins, usdcc, backups |

## Using usdcc

### Stages, layers and composition

| Page | What it covers |
|---|---|
| [CURRENT_STAGE.md](CURRENT_STAGE.md) | Several stages open at once, and which one a command acts on |
| [LAYER_EDITOR.md](LAYER_EDITOR.md) | The layer stack: add, reorder, mute, save, and pick the edit target |
| [COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) | References, payloads, inherits and specializes on a prim, and the assets a stage uses |
| [VARIANT_EDITOR.md](VARIANT_EDITOR.md) | Variant sets and variants, and editing into a variant |
| [USDA_VIEW.md](USDA_VIEW.md) | A layer or the flattened stage as USDA text, to read and to edit |
| [SHOW_PRIMS.md](SHOW_PRIMS.md) | A look into a file's prims without opening it as a stage |
| [VALIDATION.md](VALIDATION.md) | Checking a stage with OpenUSD's validators and rules written in Python |
| [COPY_AND_FLATTEN.md](COPY_AND_FLATTEN.md) | Copy, Cut, Paste and Duplicate of prims; Make Local, Flatten Variant Set and File > Export Flattened, which keeps variant sets switchable; Extract to File is planned |
| [CROSS_STAGE.md](CROSS_STAGE.md) | Prims between two open stages: the clipboard, with a Cut pasted elsewhere a move; dragging into another Outliner, viewport or the Attribute Editor as a copy, a reference or a move; Paste Special. Scripting and the workflows are planned |
| [STAGE_DIFF.md](STAGE_DIFF.md) | What differs between two stages or two layers: the Stage Diff panel, `usdcc_node diff` and Python |
| [STAGE_PACKAGE.md](STAGE_PACKAGE.md) | File > Package Stage: a stage and all its files in one folder, `.zip` or `.usdz`, as authored or flattened |

### Prims and attributes

| Page | What it covers |
|---|---|
| [CREATE_MENU.md](CREATE_MENU.md) | The Create menu: every prim type USD knows |
| [OUTLINER_CONTEXT_MENU.md](OUTLINER_CONTEXT_MENU.md) | Activate, show, load payloads and pick variants from the Outliner |
| [OUTLINER_REPARENT.md](OUTLINER_REPARENT.md) | Reordering and reparenting prims by dragging |
| [OUTLINER_NAMES.md](OUTLINER_NAMES.md) | What the colours of prim names mean |
| [PRIM_ICONS.md](PRIM_ICONS.md) | The icon of each prim type, and setting your own |
| [PRIM_DELETE.md](PRIM_DELETE.md) | Deleting prims, and deactivating the ones that can't be deleted |
| [SELECTION_MENU.md](SELECTION_MENU.md) | Edit > Selection |
| [ATTRIBUTE_EDITOR.md](ATTRIBUTE_EDITOR.md) | The Attribute Editor |
| [APPLIED_SCHEMAS.md](APPLIED_SCHEMAS.md) | Applying and removing API schemas on a prim |
| [RELATIONSHIPS.md](RELATIONSHIPS.md) | Relationship targets in the Attribute Editor |
| [VALUE_CLIPBOARD.md](VALUE_CLIPBOARD.md) | Copy and paste of attribute values in every editor, converted when the types differ; animation, connections and relationship targets too |
| [SCHEMAS.md](SCHEMAS.md) | The Schemas panel, the Schema Editor and Promote to Schema |
| [PRIMVAR_VIEWER.md](PRIMVAR_VIEWER.md) | Primvars: values, overlays, Color By, the UV View, editing |
| [PRIMVAR_VISUALIZERS.md](PRIMVAR_VISUALIZERS.md) | Primvars drawn as lines in the viewport, by prim type: normals and face normals |

### Viewport

| Page | What it covers |
|---|---|
| [NAVIGATION.md](NAVIGATION.md) | Orbit, pan and zoom, in usdcc's, Maya's, Blender's or 3ds Max's scheme |
| [VIEWPORT_CAMERA.md](VIEWPORT_CAMERA.md) | Looking through a stage's camera, the resolution gate, safe frames |
| [VIEWPORT_DISPLAY.md](VIEWPORT_DISPLAY.md) | Display options: shading modes, purposes, lights |
| [VIEWPORT_SELECTION.md](VIEWPORT_SELECTION.md) | How the selection is drawn: solid or outline |
| [VIEWPORT_LIGHTS.md](VIEWPORT_LIGHTS.md) | Lights drawn as wireframes that can be picked |
| [VIEWPORT_GRID.md](VIEWPORT_GRID.md) | The ground grid and the background |
| [VIEWPORT_HUD.md](VIEWPORT_HUD.md) | The text and controls in the viewport's corners |
| [COLOR_MANAGEMENT.md](COLOR_MANAGEMENT.md) | OpenColorIO in the viewport, the render views and the color pickers |
| [HYDRA_VIEWPORT_TOOLBOX.md](HYDRA_VIEWPORT_TOOLBOX.md) | Moving the viewport onto Autodesk's Hydra Viewport Toolbox, in progress |

### Animation and physics

| Page | What it covers |
|---|---|
| [ANIMATION.md](ANIMATION.md) | The timeline, keyframes, the Dope Sheet and the Curve Editor |
| [PHYSICS.md](PHYSICS.md) | Simulating UsdPhysics rigid bodies and joints with Jolt, and baking the result |

### Materials

| Page | What it covers |
|---|---|
| [MATERIAL_EDITOR.md](MATERIAL_EDITOR.md) | The node graph for UsdShade networks |
| [CYCLES_NODES.md](CYCLES_NODES.md) | Cycles' shader nodes in the Material Editor |

### Rendering

| Page | What it covers |
|---|---|
| [FINAL_RENDER.md](FINAL_RENDER.md) | Rendering frames to files with any renderer |
| [RENDER_PASSES.md](RENDER_PASSES.md) | Render passes: choosing which objects each render has, in the Render Settings panel, final renders and the viewport |
| [RENDER_NODE.md](RENDER_NODE.md) | `usdcc_node`: rendering and validating without a window, and its queue |
| [RENDER_VIEW_PANEL.md](RENDER_VIEW_PANEL.md) | The panel a renderer that isn't a Hydra delegate draws into |
| [RENDERER_HINTS.md](RENDERER_HINTS.md) | A render delegate's settings in groups: the hints file, where it comes from, Cycles' from Blender, Arnold's by hand, RenderMan's options from its schema, PrismRT's from its labels, MoonRay's and Gatling's by hand |
| [USD_PLUGINS.md](USD_PLUGINS.md) | Renderer and file format packs: Arnold, Cycles, MoonRay, Gatling, Adobe's file formats |
| [MOONRAY.md](MOONRAY.md) | The MoonRay pack |
| [PRISMRT.md](PRISMRT.md) | The PrismRT pack |
| [ARNOLD_CI.md](ARNOLD_CI.md) | How the Arnold pack is built |
| [VRAY_RENDER.md](VRAY_RENDER.md) | The V-Ray Render plugin |
| [RTX_RENDER.md](RTX_RENDER.md) | The optional RTX Render plugin, which the release downloads don't have |
| [RTX_LIGHT_INTENSITY.md](RTX_LIGHT_INTENSITY.md) | Matching RTX's brightness to Storm's |

### Importing and mesh editing

| Page | What it covers |
|---|---|
| [MESH_IMPORT.md](MESH_IMPORT.md) | File > Import for glTF, OBJ, PLY, STL, FBX and Alembic |
| [FILE_DROP.md](FILE_DROP.md) | Dropping files onto a viewport, the Outliner, the Attribute Editor or the Layer Editor: a reference, an import, an arc, a path, a sublayer; the ⌥ drop menu |
| [BLENDER_MESH_TOOLS.md](BLENDER_MESH_TOOLS.md) | The Mesh menu, in builds from source |

### Assets on servers

| Page | What it covers |
|---|---|
| [REMOTE_ASSETS.md](REMOTE_ASSETS.md) | Loading assets from servers: the cache, server names, environments |
| [HTTP_RESOLVER.md](HTTP_RESOLVER.md) | `http://` and `https://` asset paths |
| [WEBDAV_RESOLVER.md](WEBDAV_RESOLVER.md) | `webdav://` asset paths, reading and writing |
| [S3_RESOLVER.md](S3_RESOLVER.md) | `s3://` asset paths |
| [ASSET_SERVER.md](ASSET_SERVER.md) | The asset server, and `usdcc://` asset paths into its libraries (§15.1). Metadata, events, tasks and virtual assets are planned (§15). Setting one up: [guides/ASSET_SERVER.md](guides/ASSET_SERVER.md) |
| [ASSET_SERVER_IMPLEMENTATION.md](ASSET_SERVER_IMPLEMENTATION.md) | How that server is built, pull request by pull request, and what's built so far |
| [ASSET_SERVER_WEB.md](ASSET_SERVER_WEB.md) | The web page the asset server serves: libraries, labels, uploads, and managing users and libraries |
| [FILE_REVISIONS.md](FILE_REVISIONS.md) | Revisions per file on the asset server, pinned as `test.usda@3` |
| [REVISION_LABELS.md](REVISION_LABELS.md) | A list of labels per library on the asset server, unique and shared ones, and labels in the Open dialog with a filter |
| [ASSET_PATH_ACTIONS.md](ASSET_PATH_ACTIONS.md) | A resolver's own actions on asset paths, in every menu of a path: picking a revision, labels, its other commands |
| [ASSET_PICKER.md](ASSET_PICKER.md) | The dialog that browses local files and servers |
| [ASSET_SOURCES.md](ASSET_SOURCES.md) | Several asset configurations at once, one per studio |

### The application

| Page | What it covers |
|---|---|
| [WORKSPACES.md](WORKSPACES.md) | Named panel layouts for one kind of work |
| [SESSIONS.md](SESSIONS.md) | Saving and restoring the open stages, panels and scripts |
| [SETTINGS.md](SETTINGS.md) | Preferences, and reading them from Python |
| [THEMES.md](THEMES.md) | The color themes |
| [LOGGING.md](LOGGING.md) | The Log panel |
| [NOTIFICATIONS.md](NOTIFICATIONS.md) | Toast notifications |
| [PANEL_BUSY.md](PANEL_BUSY.md) | How a panel shows that it's working |
| [USD_RUNTIME.md](USD_RUNTIME.md) | What Help says about the OpenUSD in use, and Settings > USD |
| [UPDATES.md](UPDATES.md) | The installer, and how usdcc updates itself |
| [STUDIO_CONFIG.md](STUDIO_CONFIG.md) | One file a studio hosts to lock settings and add plugins for every seat |

### Working together

| Page | What it covers |
|---|---|
| [PEERS.md](PEERS.md) | Rooms that usdcc instances and other programs join, with chat |
| [PEERS_PROTOCOL.md](PEERS_PROTOCOL.md) | The wire protocol of rooms |
| [SHARED_STAGE.md](SHARED_STAGE.md) | Several people editing one stage; built, not yet tried on two machines |
| [VIEWPORT_BROADCAST.md](VIEWPORT_BROADCAST.md) | A web link that shows a viewport live |

## Scripting and plugins

| Page | What it covers |
|---|---|
| [SCRIPTING.md](SCRIPTING.md) | The Script Editor, the `usdcc` Python package, startup scripts |
| [EDITORS.md](EDITORS.md) | Writing, running and debugging scripts from VS Code: the guide |
| [VSCODE.md](VSCODE.md) | How the VS Code link works |
| [PLUGINS.md](PLUGINS.md) | Writing a plugin |
| [PLUGIN_DEV.md](PLUGIN_DEV.md) | Developing a Python plugin inside the app |
| [PLUGIN_SDK.md](PLUGIN_SDK.md) | Writing a C++ plugin |
| [PYTHON_PACKAGES.md](PYTHON_PACKAGES.md) | Python packages a plugin needs, installed by the app |

## Building and contributing

| Page | What it covers |
|---|---|
| [BUILDING.md](BUILDING.md) | Building from source, the tools, deploying |
| [MACOS.md](MACOS.md) | The macOS build |
| [LINUX_WSL.md](LINUX_WSL.md) | The Linux build, and WSL 2 |
| [BUILD_OPTIONS.md](BUILD_OPTIONS.md) | Leaving a feature out of a build; compiler warnings |
| [CI.md](CI.md) | The GitHub Actions workflows |
| [RELEASE.md](RELEASE.md) | Versions, releases, licences, pull requests and the changelog |
| [ARM64_RELEASES.md](ARM64_RELEASES.md) | PySide6 on Linux, and the arm64 releases |
| [CLANG_TIDY.md](CLANG_TIDY.md) | clang-tidy's checks |
| [COMMENTS.md](COMMENTS.md) | How comments are written, and the check for their form |
| [STABILITY.md](STABILITY.md) | Sanitizers, and the plan for a more stable app |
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
| [GPL_CONFIGURATION_RENEWAL.md](GPL_CONFIGURATION_RENEWAL.md) | The plan for renewing both reviews |

## Planned

Nothing on these pages is built. [FEATURE_GAPS.md](FEATURE_GAPS.md) lists what usdcc lacks
next to Houdini, Maya and Blender, in the order to add it.

| Page | What it plans |
|---|---|
| [ASSET_BROWSER.md](ASSET_BROWSER.md) | A panel of models, materials, textures and HDRIs, with thumbnails and libraries |
| [BLENDER_IMPORT.md](BLENDER_IMPORT.md) | Importing `.blend` files |
| [PYTHON_RESOLVER.md](PYTHON_RESOLVER.md) | Answering asset paths from a studio's own system, in Python |
| [ACCOUNTS.md](ACCOUNTS.md) | One sign-in per studio for its servers |
| [DIRECTORY.md](DIRECTORY.md) | The asset server's users as the studio's list of who may submit to a queue, join a hub room or use the relay |
| [MCP.md](MCP.md) | An MCP server, so an AI client can see and drive the app |
| [STAGE_WEB_VIEWER.md](STAGE_WEB_VIEWER.md) | A web link that shows a stage in 3D |
| [REMOTE_SUPPORT.md](REMOTE_SUPPORT.md) | Letting a colleague see and work in your usdcc |
| [PLUGIN_REGISTRY.md](PLUGIN_REGISTRY.md) | Installing plugins from a registry; parked |
