# Viewport Presets (plan)

A name for how a viewport is set up: its renderer and that renderer's settings, the layers over it,
the shading, lights, guides and HUD. Choosing a preset sets a viewport up in one click. Users save
their own, usdcc ships a few, and a studio hands out its own through its config.

**Status:** planned 2026-12-26. Nothing is built, and it waits for viewport layers (§2). What is said
about the code was read that day at `b8cde6ee`.

## 1. Decisions

- **A preset is a small JSON file in a folder,** as a workspace is, found in the same places in the
  same order (§5). Sharing one is copying a file.
- **What the file names is set. What it leaves out stays as it is** (§3.2). So a preset can be about
  everything, or only about the renderer, and "Cycles Draft" needn't touch anyone's grid.
- **It covers everything the viewport's options offer,** in parts that are picked when saving (§3.1).
- **Nothing tied to one stage unless asked for.** The camera and the render pass are off in the save
  dialog. A camera is saved as a view, never as a position.
- **Applying copies the values.** The viewport isn't linked to the preset afterwards: changing the file
  later changes no open viewport.
- **Applying can be taken back** (§4), since it replaces what was set by hand.
- **Not a lock.** A studio's preset is a starting point. What must hold is locked in the studio
  config, as now.

## 2. Why it waits for layers

Viewport layers, several render delegates in one viewport, are planned and being built
([olihey/usdcc#371](https://github.com/olihey/usdcc/pull/371), `VIEWPORT_LAYERS.md` there).

- **Both change the same code:** `ViewportViewPanel::saveSessionState()`, `restoreSessionState()`,
  `duplicate()` and the options menu.
- **A layer is what a preset is most useful for:** "wireframe over whatever I render with" is a lot of
  clicks and one preset.

| Layers' phase | What it gives presets |
|---|---|
| **1. One layer** | The list of layers and how it's written in a session. **Presets can start once this is in `master`** |
| **2. Several, and editing them** | Settings, a blend and a pass per layer. Until then a layer's renderer uses Settings > Renderers' values, and a preset has no settings of its own for it |

So presets don't need to wait for phase 2: the layer's entry gets more keys then, and older files stay
valid.

## 3. The file

```json
{
  "format": "usdcc-viewport-preset",
  "version": 1,
  "id": "cycles-draft",
  "name": "Cycles Draft",
  "description": "Few samples at half size, with the edges over it.",
  "group": "Rendering",
  "order": 40,
  "viewport": {
    "renderer": "HdCyclesPlugin",
    "rendererSettings": { "HdCyclesPlugin": { "cycles:samples": 32 } },
    "layers": [ { "id": "1", "renderer": "HdStormRendererPlugin", "shading": "hiddenLine", "opacity": 0.5 } ],
    "display": { "renderScale": 50, "sceneLights": true, "showGrid": false }
  }
}
```

(The plugin's id and its setting's key are examples.)

`format`, `version`, `id`, `name`, `description`, `group` and `order` mean what they do in a workspace
file ([WORKSPACES.md](../done/WORKSPACES.md) §3.2). `viewport` has the keys a session has for a viewport
([SESSIONS.md](../done/SESSIONS.md) §2.4), written and read by the same functions, except for `camera`
(§3.1). Unknown keys are ignored.

### 3.1 The parts

What the save dialog has a check box for:

| Part | Keys | Ticked |
|---|---|---|
| **Renderer** | `renderer`, its entry of `rendererSettings`; of `display`: `aov`, `renderScale` | Yes |
| **Layers** | `layers`, with their settings once they have them (§2) | Yes |
| **Picture** | Of `display`: shading, complexity, purposes, materials, culling, lights, dome light textures, ambient occlusion, FXAA, view transform | Yes |
| **Guides and HUD** | Of `display`: grid, background, selection, highlight, gizmos, colliders, HUD; and `hiddenOverlays` | Yes |
| **Framing** | Of `display`: resolution and its cap, gate mask, whether the scene around the gate is rendered, safe frames, camera navigation | Yes |
| **Primvars** | `colorBy`, `visualize` | If something is shown |
| **Camera** | `camera`, as a workspace's (WORKSPACES.md §3.5.1): view, projection and field of view, without a position or a prim path | No |
| **Render pass** | `renderPass`, a prim path | No |

The parts are only for saving. The file doesn't name them: what counts is which keys it has.

### 3.2 What a value means

- **A `display` value there is** becomes the viewport's own, as if picked in its options.
- **`null`** drops the viewport's own value, so it follows Settings > Viewport again.
- **A key left out** changes nothing.
- **`layers`, `hiddenOverlays`, `colorBy` and `visualize`** are replaced whole. `"layers": []`
  removes them all.
- **A renderer's settings are replaced whole too.** One the preset doesn't list goes back to its value in
  Settings > Renderers. Otherwise samples set by hand an hour ago would stay in "Cycles Draft".
  Renderers it doesn't name keep theirs.

### 3.3 What saving writes

- **`display`: every value of the ticked parts, as shown,** whether the viewport's own or from Settings.
  The preset then looks the same for someone with other Settings.
- **`rendererSettings`: those that differ from the renderer's own defaults,** also when the difference is
  from Settings > Renderers. Writing all would fix a hundred values of one version of Cycles, and hide
  the three that matter.
- **What follows from that:** a setting left out because it was at the renderer's default is taken from
  the Settings of whoever applies it. If a studio finds that surprising, it can add the value by hand.

## 4. Using it

- **Options menu > Preset**, the first entry. The menu lists the presets grouped, as the workspace
  menu does, then:
  - **Back to Before "Cycles Draft"**: one step, until the next preset is applied or the panel closes. It
    puts back everything the preset changed, also what was changed by hand since.
  - **Save as Preset...**: the name, the group and the parts. If you have one of that name, it asks
    whether to replace it: that is how a preset is updated.
  - **Rename...** and **Delete** for your own; Delete moves the file to the bin. **Reset to "Studio A"**
    for your copy of someone else's.
  - **Open Preset Folder**, **Reload Presets**, **Preset Folders...**
- **The tick** is on the preset applied last, until the viewport is changed. It isn't kept in a session, which
  keeps the values.
- **A renderer that isn't installed:** the entry's tooltip says so. Choosing it applies the rest, keeps
  the renderer there is, and says so in one toast. A layer with one is kept switched off, as in a session.
- **A second RenderMan viewport** is refused as it is when picked in the Renderer menu.
- **A viewport that hasn't drawn yet** gets the renderer and the camera with its first frame, as a
  session's does.

## 5. Where presets come from

Looked in from the top; the first file holding an id wins, as with workspaces (WORKSPACES.md §5):

1. **Yours:** `<AppLocalData>/viewport-presets/`, where saving writes.
2. **Settings > Files > Viewport Presets > Preset folders** (`Viewport/presetFolders`).
3. **The studio configs'** `"viewportPresets": { "folders": [...] }`
   ([STUDIO_CONFIG.md](../done/STUDIO_CONFIG.md) §7). A usdcc without presets ignores the key.
4. **`USDCC_VIEWPORT_PRESET_PATH`.**
5. **Plugins' `viewport-presets/` folders.** So a renderer's pack can bring "Draft" and "Final" for
   its renderer, which usdcc itself can't assume is there.
6. **Shipped with usdcc:** `resources/viewport-presets/`.

**Shipped,** for Storm or for any renderer:

| Name | Sets |
|---|---|
| **Modeling** | Storm, Wireframe on Shaded, the camera light, grid on, no layers |
| **Lighting** | The scene's lights and materials, light gizmos on, camera light off. Leaves the renderer |
| **Clean** | No grid, gizmos, colliders, overlays or HUD. Leaves the rest |
| **Edges on Top** | One layer: Storm, Hidden Line. Leaves the rest |

## 6. The preset a viewport starts with

- **Settings > Viewport > Start with preset:** None by default. It applies to a viewport the user opens;
  not to a duplicate, one a session restores, or the Material Editor's preview.
- **A studio** sets it as any setting, in its config's `defaults`, so `viewportPresets` needs no
  `default` of its own.
- **It wins over Settings > Viewport > Renderer** if it has a renderer. `HD_DEFAULT_RENDERER` wins over
  both, as now.
- **A workspace's viewport entry** can name one, `"preset": "clean"`. Its `state`, if any, is applied
  after it. A viewport reused from before keeps what it has.

## 7. Python

On `usdcc.app`, as workspaces are:

```python
usdcc.app.viewport_presets()          # [{"id", "name", "group", "description", "path"}]
usdcc.app.reload_viewport_presets()
viewport = usdcc.app.active_viewport()
viewport.apply_preset("cycles-draft")
viewport.save_preset("My Look", parts=["renderer", "layers", "picture"])  # gives its id
```

## 8. Code

| Part | Where |
|---|---|
| The file: reading, checking, writing | New `viewport_preset.h` in `src/cpp/usd` |
| A viewport's state by parts | `ViewportViewPanel::presetState(parts)` and `applyPreset()`. The functions between a value and its JSON in `viewport_view_panel.cpp` move out to be shared with the session's |
| Folders, order, shadowing, saving, the bin | `WorkspaceLibrary` has all of it in 255 lines, for workspaces only. Its general half becomes a class both use, rather than a copy |
| The menu and the save dialog | `populateOptionsMenu()`; a new `viewport_preset_dialog.cpp` |
| Studio config | `StudioConfig::viewportPresetFolders`, beside `workspaceFolders` |
| Shipping the folder | Wherever `resources/workspaces` is copied: `tools/deploy.py`, `src/cpp/ui/CMakeLists.txt` |

**One thing to watch:** reading a renderer's settings from JSON asks the renderer which it has
(`rendererSettings()`). When that isn't cached yet, it loads the renderer, which can take seconds. So
only the preset being applied is converted, never the list for the menu.

## 9. Phases

| Phase | What | Done when |
|---|---|---|
| **1. Your own** | The file, the library, the Preset menu with saving, the way back, the four shipped ones. After layers' phase 1 | A preset saved from one viewport gives another the same picture, with a layer, also after a restart. One without a part leaves that part alone. The session tests pass unchanged |
| **2. The studio's** | The folders setting, the studio config, the variable, plugins' folders, Python | A config's preset is listed and can be shadowed and reset; the Python tests pass |
| **3. To start with** | Settings > Start with preset, a workspace's `preset` | A studio's default gives a new viewport its look, and a session still restores its own |
| **4. Per layer** | A layer's own settings, blend and pass. After layers' phase 2 | A preset with two renderers, each with settings of its own, comes back whole |

The tests of phases 1 to 3 run offscreen: they compare the state of viewports, not pictures.

## 10. Open questions

1. **A shortcut per preset,** as each workspace has? Easy with the shared class, but it is one more list in
   Settings. Not until someone asks.
2. **Sharing one in a room** ([PEERS.md](../done/PEERS.md)): sending a preset to a colleague. The file
   can be sent by any other means.
3. **Final renders.** A preset's renderer settings could fill a `UsdRenderSettings` prim. Another feature:
   those belong to the stage. [VIEWPORT_IN_STAGE.md](../in-progress/VIEWPORT_IN_STAGE.md) plans that, and saving
   a viewport's setup in the stage.
